#include "tts/kokoro_tts.hpp"

#include <atomic>
#include <cstdio>
#include <utility>
#include <vector>

#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

#include "sherpa-onnx/c-api/cxx-api.h"

namespace pilot::tts {
namespace sc = sherpa_onnx::cxx;

struct KokoroTts::Impl {
    sc::OfflineTts tts;
    KokoroConfig   cfg;
    std::atomic<bool> stopping{false};
    explicit Impl(sc::OfflineTts t, KokoroConfig c)
        : tts(std::move(t)), cfg(std::move(c)) {}
};

std::unique_ptr<KokoroTts> KokoroTts::Create(const KokoroConfig& cfg) {
    sc::OfflineTtsConfig c;
    c.model.kokoro.model     = cfg.model;
    c.model.kokoro.voices    = cfg.voices;
    c.model.kokoro.tokens    = cfg.tokens;
    c.model.kokoro.data_dir  = cfg.data_dir;
    c.model.num_threads      = cfg.num_threads;
    c.model.provider         = "cpu";

    sc::OfflineTts tts = sc::OfflineTts::Create(c);
    if (!tts.Get()) {
        std::fprintf(stderr, "[tts] failed to create Kokoro TTS engine\n");
        return nullptr;
    }
    return std::unique_ptr<KokoroTts>(
        new KokoroTts(std::make_unique<Impl>(std::move(tts), cfg)));
}

KokoroTts::KokoroTts(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
KokoroTts::~KokoroTts() { stop(); }

// Streaming context shared between the callback and the speak() caller.
struct StreamCtx {
    std::atomic<bool>* stopping;
    HWAVEOUT hwo{nullptr};
    // Two alternating PCM buffers so we can queue the next while the first plays.
    std::vector<int16_t> pcm[2];
    WAVEHDR hdr[2]{};
    int slot{0};
    bool opened{false};
};

static void submit_chunk(StreamCtx& ctx, const float* samples, int32_t n) {
    // Open waveOut on first chunk so we know the sample rate.
    if (!ctx.opened) {
        WAVEFORMATEX wfx{};
        wfx.wFormatTag      = WAVE_FORMAT_PCM;
        wfx.nChannels       = 1;
        wfx.wBitsPerSample  = 16;
        wfx.nBlockAlign     = 2;
        wfx.nSamplesPerSec  = 24000;   // Kokoro always outputs 24 kHz
        wfx.nAvgBytesPerSec = 24000 * 2;
        if (waveOutOpen(&ctx.hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
            return;
        ctx.opened = true;
    }

    const int s = ctx.slot & 1;

    // Wait for this slot's previous buffer to finish playing.
    if (ctx.hdr[s].dwFlags & WHDR_PREPARED) {
        while (!(ctx.hdr[s].dwFlags & WHDR_DONE)) {
            if (ctx.stopping->load()) return;
            Sleep(5);
        }
        waveOutUnprepareHeader(ctx.hwo, &ctx.hdr[s], sizeof(WAVEHDR));
    }

    // Fill buffer with converted PCM.
    ctx.pcm[s].resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        float v = samples[i];
        if (v >  1.0f) v =  1.0f;
        if (v < -1.0f) v = -1.0f;
        ctx.pcm[s][i] = static_cast<int16_t>(v * 32767.0f);
    }

    ctx.hdr[s] = {};
    ctx.hdr[s].lpData         = reinterpret_cast<LPSTR>(ctx.pcm[s].data());
    ctx.hdr[s].dwBufferLength = static_cast<DWORD>(ctx.pcm[s].size() * sizeof(int16_t));
    waveOutPrepareHeader(ctx.hwo, &ctx.hdr[s], sizeof(WAVEHDR));
    waveOutWrite(ctx.hwo, &ctx.hdr[s], sizeof(WAVEHDR));
    ++ctx.slot;
}

bool KokoroTts::speak(const std::string& text) {
    if (text.empty()) return true;
    impl_->stopping.store(false);

    StreamCtx ctx;
    ctx.stopping = &impl_->stopping;

    // Streaming TTS callback: each synthesized chunk is submitted to waveOut
    // immediately so audio starts playing before synthesis is complete.
    auto* impl_ptr = impl_.get();
    impl_->tts.Generate(text, impl_->cfg.speaker_id, impl_->cfg.speed,
        [](const float* samples, int32_t n, float, void* arg) -> int32_t {
            auto* c = static_cast<StreamCtx*>(arg);
            if (c->stopping->load()) return 0;
            submit_chunk(*c, samples, n);
            return 1;
        }, &ctx);

    if (!ctx.opened) return false;

    // Drain remaining buffers.
    for (int s = 0; s < 2; ++s) {
        if (ctx.hdr[s].dwFlags & WHDR_PREPARED) {
            while (!(ctx.hdr[s].dwFlags & WHDR_DONE)) {
                if (impl_ptr->stopping.load()) { waveOutReset(ctx.hwo); break; }
                Sleep(5);
            }
            waveOutUnprepareHeader(ctx.hwo, &ctx.hdr[s], sizeof(WAVEHDR));
        }
    }
    waveOutClose(ctx.hwo);
    return true;
}

void KokoroTts::stop() { impl_->stopping.store(true); }

}  // namespace pilot::tts
