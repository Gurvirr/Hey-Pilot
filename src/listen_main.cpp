#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "audio/wasapi_capture.hpp"
#include "action/os_driver.hpp"
#include "action/router.hpp"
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

// ---- VAD file test: simulates the live streaming endpoint path -------------
// Streams the wav in frames, polling during the stream (like the live loop),
// appends trailing silence to trigger a natural endpoint, and repeats for
// `passes` with reset() between — mirroring repeated wake captures.
static int run_vadtest(const char* vad_model, const char* wav, int passes) {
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
    std::printf("VAD test: %s (%zu samples @ %d Hz), %d pass(es), streaming+natural endpoint\n",
                wav, wave.samples.size(), wave.sample_rate, passes);

    const int step = pilot::core::kFrameSamples;
    const std::vector<float> silence(step, 0.0f);  // one frame of silence
    const int silence_frames = 30;                  // ~0.9 s trailing silence

    int total = 0;
    pilot::vad::Utterance u;
    for (int pass = 1; pass <= passes; ++pass) {
        vad->reset();
        int segments = 0;

        // Stream the speech, polling after each frame (no flush).
        for (std::size_t i = 0; i < wave.samples.size(); i += step) {
            int n = static_cast<int>(std::min<std::size_t>(step, wave.samples.size() - i));
            vad->accept(wave.samples.data() + i, n);
            while (vad->poll(u)) { ++segments;
                std::printf("  pass %d seg %d: %.0f ms\n", pass, segments, u.duration_ms()); }
        }
        // Trailing silence to trigger a natural endpoint (NO flush).
        for (int s = 0; s < silence_frames; ++s) {
            vad->accept(silence.data(), step);
            while (vad->poll(u)) { ++segments;
                std::printf("  pass %d seg %d: %.0f ms\n", pass, segments, u.duration_ms()); }
        }

        std::printf("  pass %d: %d segment(s) via streaming endpoint\n", pass, segments);
        total += segments;
    }
    std::printf("Done. %d total segment(s) across %d pass(es).\n", total, passes);
    return total >= passes ? 0 : 3;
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

    pilot::action::Router router;
    pilot::action::OsDriver driver;

    auto report = [&](const char* src, const float* s, std::size_t n) {
        std::printf("[%.2fs] >> UTTERANCE (%s): %.0f ms\n", now_s(start), src,
                    static_cast<double>(n) * 1000.0 / pilot::core::kSampleRate);
        if (stt && n > 0) {
            pilot::stt::Transcript t;
            if (stt->transcribe(s, static_cast<int>(n), pilot::core::kSampleRate, t)) {
                std::printf("           text: \"%s\"  (%.0f ms)\n", t.text.c_str(), t.infer_ms);
                pilot::action::Action act = router.route(t.text);
                if (act.kind != pilot::action::ActionKind::None) {
                    const bool ok = driver.execute(act);
                    std::printf("           action: %s%s%s  [%s]\n",
                                pilot::action::to_string(act.kind),
                                act.arg.empty() ? "" : " -> ", act.arg.c_str(),
                                ok ? "ok" : "failed");
                } else {
                    std::printf("           (no matching command)\n");
                }
            }
        }
        std::fflush(stdout);
    };

    pilot::core::AudioFrame frame;
    pilot::wake::WakeEvent evt;
    pilot::vad::Utterance utt;
    long idle_frames = 0;
    double idle_sumsq = 0.0;
    bool spoke = false;  // saw speech during the current wake capture

    auto to_idle = [&]() {
        state = State::Idle;
        idle_frames = 0;
        std::printf("[%.2fs] re-armed: listening for wake\n", now_s(start));
        std::fflush(stdout);
    };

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
                    } else {
                        double ss = 0.0;
                        for (float v : frame.samples) ss += static_cast<double>(v) * v;
                        idle_sumsq += ss;
                        const bool fired = kws->process(frame, evt);
                        if (fired) {
                            std::printf("[%.2fs] WAKE: \"%s\" -> capturing\n", now_s(start),
                                        evt.keyword.c_str());
                            std::fflush(stdout);
                            vad->reset();
                            spoke = false;
                            cap_start = std::chrono::steady_clock::now();
                            state = State::WakeCapture;
                            idle_sumsq = 0.0;
                        } else if (++idle_frames % 150 == 0) {
                            double rms = std::sqrt(idle_sumsq /
                                                   (150.0 * pilot::core::kFrameSamples));
                            std::printf("[%.2fs] (idle: %ld frames, mic rms=%.4f)\n",
                                        now_s(start), idle_frames, rms);
                            std::fflush(stdout);
                            idle_sumsq = 0.0;
                        }
                    }
                    break;

                case State::PttCapture:
                    if (ptt_down) {
                        ptt_buf.insert(ptt_buf.end(), frame.samples.begin(), frame.samples.end());
                    } else {
                        report("PTT", ptt_buf.data(), ptt_buf.size());
                        to_idle();
                    }
                    break;

                case State::WakeCapture: {
                    vad->accept(frame);
                    if (!spoke && vad->is_speaking()) {
                        spoke = true;
                        std::printf("[%.2fs]   (speech detected, capturing command...)\n",
                                    now_s(start));
                        std::fflush(stdout);
                    }
                    bool emitted = false;
                    while (vad->poll(utt)) {
                        report("WAKE+VAD", utt.samples.data(), utt.samples.size());
                        emitted = true;
                    }
                    if (emitted) {
                        to_idle();
                    } else if (now_s(cap_start) > 8.0) {
                        std::printf("[%.2fs] (wake capture timed out, spoke=%d)\n",
                                    now_s(start), spoke ? 1 : 0);
                        to_idle();
                    }
                    break;
                }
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
        int passes = (argc >= 5) ? std::atoi(argv[4]) : 1;
        return run_vadtest(argv[2], argv[3], passes < 1 ? 1 : passes);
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
