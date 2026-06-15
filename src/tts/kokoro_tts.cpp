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

bool KokoroTts::speak(const std::string& text) {
    if (text.empty()) return true;
    impl_->stopping.store(false);

    sc::GeneratedAudio audio = impl_->tts.Generate(text, impl_->cfg.speaker_id,
                                                    impl_->cfg.speed);
    if (audio.samples.empty()) {
        std::fprintf(stderr, "[tts] synthesis failed for: %.60s\n", text.c_str());
        return false;
    }

    // Convert float32 [-1,1] samples to int16 PCM.
    std::vector<int16_t> pcm(audio.samples.size());
    for (std::size_t i = 0; i < audio.samples.size(); ++i) {
        float v = audio.samples[i];
        if (v >  1.0f) v =  1.0f;
        if (v < -1.0f) v = -1.0f;
        pcm[i] = static_cast<int16_t>(v * 32767.0f);
    }

    // Play via WinMM waveOut (synchronous, blocks until done).
    WAVEFORMATEX wfx{};
    wfx.wFormatTag      = WAVE_FORMAT_PCM;
    wfx.nChannels       = 1;
    wfx.nSamplesPerSec  = static_cast<DWORD>(audio.sample_rate);
    wfx.wBitsPerSample  = 16;
    wfx.nBlockAlign     = 2;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * 2;

    HWAVEOUT hwo = nullptr;
    if (waveOutOpen(&hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        std::fprintf(stderr, "[tts] waveOutOpen failed\n");
        return false;
    }

    WAVEHDR hdr{};
    hdr.lpData         = reinterpret_cast<LPSTR>(pcm.data());
    hdr.dwBufferLength = static_cast<DWORD>(pcm.size() * sizeof(int16_t));
    waveOutPrepareHeader(hwo, &hdr, sizeof(hdr));
    waveOutWrite(hwo, &hdr, sizeof(hdr));

    // Poll until done or stop() is called.
    while (!(hdr.dwFlags & WHDR_DONE)) {
        if (impl_->stopping.load()) { waveOutReset(hwo); break; }
        Sleep(10);
    }

    waveOutUnprepareHeader(hwo, &hdr, sizeof(hdr));
    waveOutClose(hwo);
    return true;
}

void KokoroTts::stop() { impl_->stopping.store(true); }

}  // namespace pilot::tts
