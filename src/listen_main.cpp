#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "audio/wasapi_capture.hpp"
#include "core/audio_frame.hpp"
#include "input/ptt_hook.hpp"
#include "sherpa-onnx/c-api/cxx-api.h"
#include "stt/parakeet.hpp"
#include "vad/silero_vad.hpp"
#include "wake/sherpa_kws.hpp"

namespace {
std::atomic<bool> g_quit{false};
void on_sigint(int) { g_quit.store(true); }

std::string join(const std::string& dir, const char* name) {
    if (dir.empty()) return name;
    char sep = dir.back();
    if (sep == '/' || sep == '\\') return dir + name;
    return dir + "\\" + name;
}

double now_s(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
}  // namespace

// ---- VAD file test: deterministic verification on a wav ---------------------
static int run_vadtest(const char* vad_model, const char* wav) {
    pilot::vad::VadConfig vc;
    vc.model = vad_model;
    vc.min_silence = 0.3f;
    auto vad = pilot::vad::SileroVad::Create(vc);
    if (!vad) return 1;

    sherpa_onnx::cxx::Wave wave = sherpa_onnx::cxx::ReadWave(wav);
    if (wave.samples.empty()) {
        std::fprintf(stderr, "Failed to read wav: %s\n", wav);
        return 1;
    }
    std::printf("VAD test: %s (%zu samples @ %d Hz)\n", wav, wave.samples.size(),
                wave.sample_rate);

    const int step = pilot::core::kFrameSamples;
    for (std::size_t i = 0; i < wave.samples.size(); i += step) {
        int n = static_cast<int>(std::min<std::size_t>(step, wave.samples.size() - i));
        vad->accept(wave.samples.data() + i, n);
    }
    vad->flush();

    int segments = 0;
    pilot::vad::Utterance u;
    while (vad->poll(u)) {
        ++segments;
        std::printf("  segment %d: start=%.2fs duration=%.0f ms\n", segments,
                    static_cast<double>(u.start_sample) / pilot::core::kSampleRate,
                    u.duration_ms());
    }
    std::printf("Done. %d speech segment(s) detected.\n", segments);
    return segments > 0 ? 0 : 3;
}

// ---- Live ingestion: wake word + PTT bypass + VAD endpointing + STT ---------
static int run_live(const std::string& kws_dir, const char* keywords,
                    const char* vad_model, const char* parakeet_dir,
                    int ptt_vk, double run_seconds) {
    pilot::wake::SherpaKwsConfig kc;
    kc.encoder = join(kws_dir, "encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    kc.decoder = join(kws_dir, "decoder-epoch-12-avg-2-chunk-16-left-64.onnx");
    kc.joiner = join(kws_dir, "joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    kc.tokens = join(kws_dir, "tokens.txt");
    kc.keywords_file = keywords;
    kc.num_threads = 2;
    auto kws = pilot::wake::SherpaKws::Create(kc);
    if (!kws) return 1;

    pilot::vad::VadConfig vc;
    vc.model = vad_model;
    vc.min_silence = 0.4f;
    auto vad = pilot::vad::SileroVad::Create(vc);
    if (!vad) return 1;

    // Optional STT (pass "-" to skip).
    std::unique_ptr<pilot::stt::SherpaParakeet> stt;
    if (parakeet_dir && std::strcmp(parakeet_dir, "-") != 0) {
        pilot::stt::ParakeetConfig pc;
        pc.encoder = join(parakeet_dir, "encoder.int8.onnx");
        pc.decoder = join(parakeet_dir, "decoder.int8.onnx");
        pc.joiner = join(parakeet_dir, "joiner.int8.onnx");
        pc.tokens = join(parakeet_dir, "tokens.txt");
        stt = pilot::stt::SherpaParakeet::Create(pc);
        std::printf(stt ? "STT enabled (Parakeet, cpu).\n"
                        : "STT init failed; continuing without transcription.\n");
    }

    pilot::input::PttHook ptt(ptt_vk);
    if (!ptt.start()) {
        std::fprintf(stderr, "Warning: PTT hook failed; continuing wake-only.\n");
    }

    pilot::audio::AudioRing ring;
    pilot::audio::WasapiCapture capture(ring);
    if (!capture.start()) {
        std::fprintf(stderr, "Failed to start audio capture.\n");
        return 1;
    }

    std::printf("Ingestion live. Say \"Pilot\"/\"Hey Pilot\", or hold PTT (vk=0x%02X).%s\n",
                ptt_vk, run_seconds > 0 ? "" : " Ctrl+C to quit.");

    enum class State { Idle, WakeCapture, PttCapture };
    State state = State::Idle;
    std::vector<float> ptt_buf;
    auto cap_start = std::chrono::steady_clock::now();
    const auto start = std::chrono::steady_clock::now();

    auto report = [&](const char* src, const float* s, std::size_t n) {
        std::printf("[%.2fs] >> UTTERANCE (%s): %.0f ms\n", now_s(start), src,
                    static_cast<double>(n) * 1000.0 / pilot::core::kSampleRate);
        if (stt && n > 0) {
            pilot::stt::Transcript t;
            if (stt->transcribe(s, static_cast<int>(n), pilot::core::kSampleRate, t)) {
                std::printf("           text: \"%s\"  (%.0f ms)\n", t.text.c_str(), t.infer_ms);
            }
        }
        std::fflush(stdout);
    };

    pilot::core::AudioFrame frame;
    pilot::wake::WakeEvent evt;
    pilot::vad::Utterance utt;

    while (!g_quit.load()) {
        bool got = false;
        while (ring.try_pop(frame)) {
            got = true;
            const bool ptt_down = ptt.is_active();

            switch (state) {
                case State::Idle:
                    if (ptt_down) {
                        ptt_buf.clear();
                        ptt_buf.insert(ptt_buf.end(), frame.samples.begin(), frame.samples.end());
                        state = State::PttCapture;
                        std::printf("[%.2fs] PTT down -> capturing\n", now_s(start));
                    } else if (kws->process(frame, evt)) {
                        std::printf("[%.2fs] WAKE: \"%s\" -> capturing\n", now_s(start),
                                    evt.keyword.c_str());
                        vad->reset();
                        cap_start = std::chrono::steady_clock::now();
                        state = State::WakeCapture;
                    }
                    break;

                case State::PttCapture:
                    if (ptt_down) {
                        ptt_buf.insert(ptt_buf.end(), frame.samples.begin(), frame.samples.end());
                    } else {
                        report("PTT", ptt_buf.data(), ptt_buf.size());
                        state = State::Idle;
                    }
                    break;

                case State::WakeCapture:
                    vad->accept(frame);
                    if (vad->poll(utt)) {
                        report("WAKE+VAD", utt.samples.data(), utt.samples.size());
                        state = State::Idle;
                    } else if (now_s(cap_start) > 8.0) {
                        std::printf("[%.2fs] (wake capture timed out)\n", now_s(start));
                        state = State::Idle;
                    }
                    break;
            }
        }

        if (run_seconds > 0.0 && now_s(start) >= run_seconds) break;
        if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    capture.stop();
    ptt.stop();
    std::printf("Stopped.\n");
    return 0;
}

int main(int argc, char** argv) {
    std::signal(SIGINT, on_sigint);

    if (argc >= 4 && std::strcmp(argv[1], "vadtest") == 0) {
        return run_vadtest(argv[2], argv[3]);
    }
    if (argc >= 5 && std::strcmp(argv[1], "live") == 0) {
        const std::string kws_dir = argv[2];
        const char* keywords = argv[3];
        const char* vad_model = argv[4];
        const char* parakeet_dir = (argc >= 6) ? argv[5] : "-";
        int ptt_vk = (argc >= 7) ? static_cast<int>(std::strtol(argv[6], nullptr, 0)) : 0x77;  // F8
        double seconds = (argc >= 8) ? std::atof(argv[7]) : 0.0;
        return run_live(kws_dir, keywords, vad_model, parakeet_dir, ptt_vk, seconds);
    }

    std::printf(
        "Usage:\n"
        "  pilot_listen vadtest <silero_vad.onnx> <wav>\n"
        "  pilot_listen live <kws_dir> <keywords> <silero_vad.onnx> [parakeet_dir|-] [ptt_vk_hex] [seconds]\n");
    return 2;
}
