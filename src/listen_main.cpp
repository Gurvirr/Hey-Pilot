#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "audio/wasapi_capture.hpp"
#include "core/audio_frame.hpp"
#include "input/ptt_hook.hpp"
#include "sherpa-onnx/c-api/cxx-api.h"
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

    // Feed in 480-sample chunks like the live pipeline, then flush.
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

// ---- Live ingestion: wake word + PTT bypass + VAD endpointing ---------------
static int run_live(const std::string& kws_dir, const char* keywords,
                    const char* vad_model, int ptt_vk, double run_seconds) {
    // Wake word
    pilot::wake::SherpaKwsConfig kc;
    kc.encoder = join(kws_dir, "encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    kc.decoder = join(kws_dir, "decoder-epoch-12-avg-2-chunk-16-left-64.onnx");
    kc.joiner = join(kws_dir, "joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    kc.tokens = join(kws_dir, "tokens.txt");
    kc.keywords_file = keywords;
    kc.num_threads = 2;
    auto kws = pilot::wake::SherpaKws::Create(kc);
    if (!kws) return 1;

    // VAD
    pilot::vad::VadConfig vc;
    vc.model = vad_model;
    vc.min_silence = 0.4f;
    auto vad = pilot::vad::SileroVad::Create(vc);
    if (!vad) return 1;

    // PTT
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

    std::printf("Ingestion live. Say \"Pilot\"/\"Hey Pilot\", or hold PTT key (vk=0x%02X).%s\n",
                ptt_vk, run_seconds > 0 ? "" : " Ctrl+C to quit.");

    enum class State { Idle, WakeCapture, PttCapture };
    State state = State::Idle;
    std::vector<float> ptt_buf;
    auto cap_start = std::chrono::steady_clock::now();
    const auto start = std::chrono::steady_clock::now();

    auto report = [&](const char* src, std::size_t nsamples) {
        std::printf("[%.2fs] >> UTTERANCE (%s): %.0f ms (%zu samples)\n",
                    now_s(start), src,
                    static_cast<double>(nsamples) * 1000.0 / pilot::core::kSampleRate,
                    nsamples);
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
                    if (ptt_down) {  // PTT bypass takes priority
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
                        report("PTT", ptt_buf.size());
                        state = State::Idle;
                    }
                    break;

                case State::WakeCapture:
                    vad->accept(frame);
                    if (vad->poll(utt)) {
                        report("WAKE+VAD", utt.samples.size());
                        state = State::Idle;
                    } else if (now_s(cap_start) > 8.0) {  // no speech after wake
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
        int ptt_vk = (argc >= 6) ? static_cast<int>(std::strtol(argv[5], nullptr, 0)) : 0x77;  // F8
        double seconds = (argc >= 7) ? std::atof(argv[6]) : 0.0;
        return run_live(kws_dir, keywords, vad_model, ptt_vk, seconds);
    }

    std::printf(
        "Usage:\n"
        "  pilot_listen vadtest <silero_vad.onnx> <wav>\n"
        "  pilot_listen live <kws_model_dir> <keywords_file> <silero_vad.onnx> [ptt_vk_hex] [seconds]\n");
    return 2;
}
