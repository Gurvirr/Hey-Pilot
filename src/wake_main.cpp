#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "audio/wasapi_capture.hpp"
#include "core/audio_frame.hpp"
#include "sherpa-onnx/c-api/cxx-api.h"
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

bool ends_with(const std::string& s, const char* suffix) {
    const std::size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}
}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_sigint);

    if (argc < 3) {
        std::printf(
            "Usage: pilot_wake <model_dir> <keywords_file> [wav_file | seconds]\n"
            "  file mode: pass a .wav to feed it through the detector\n"
            "  live mode: pass seconds (or nothing) to listen on the mic\n");
        return 2;
    }

    const std::string model_dir = argv[1];
    pilot::wake::SherpaKwsConfig cfg;
    cfg.encoder = join(model_dir, "encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    cfg.decoder = join(model_dir, "decoder-epoch-12-avg-2-chunk-16-left-64.onnx");
    cfg.joiner = join(model_dir, "joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    cfg.tokens = join(model_dir, "tokens.txt");
    cfg.keywords_file = argv[2];
    cfg.num_threads = 2;

    auto kws = pilot::wake::SherpaKws::Create(cfg);
    if (!kws) {
        std::fprintf(stderr, "Failed to create wake-word detector.\n");
        return 1;
    }
    std::printf("Wake-word detector ready (keywords: %s)\n", cfg.keywords_file.c_str());

    // ---- File mode ---------------------------------------------------------
    if (argc >= 4 && ends_with(argv[3], ".wav")) {
        sherpa_onnx::cxx::Wave wave = sherpa_onnx::cxx::ReadWave(argv[3]);
        if (wave.samples.empty()) {
            std::fprintf(stderr, "Failed to read wav: %s\n", argv[3]);
            return 1;
        }
        const int repeat = (argc >= 5) ? std::atoi(argv[4]) : 1;
        const bool excise = (argc >= 6) && std::strcmp(argv[5], "excise") == 0;
        std::printf("Feeding %s x%d%s (%zu samples @ %d Hz)...\n", argv[3], repeat,
                    excise ? " [excise: stop feeding after each detection]" : "",
                    wave.samples.size(), wave.sample_rate);

        pilot::core::AudioFrame frame{};
        std::size_t fill = 0;
        int hits = 0;
        pilot::wake::WakeEvent evt;
        for (int r = 0; r < repeat; ++r) {
            fill = 0;
            for (float s : wave.samples) {
                frame.samples[fill++] = s;
                if (fill == static_cast<std::size_t>(pilot::core::kFrameSamples)) {
                    fill = 0;
                    if (kws->process(frame, evt)) {
                        std::printf("  >> DETECTED (pass %d): \"%s\"\n", r + 1,
                                    evt.keyword.c_str());
                        ++hits;
                        // Mimic live: once woken, the rest of this audio is routed
                        // to the VAD, not the wake detector -> stop feeding it here.
                        if (excise) break;
                    }
                }
            }
        }
        std::printf("Done. %d detection(s) over %d pass(es).\n", hits, repeat);
        return 0;
    }

    // ---- Live mic mode -----------------------------------------------------
    double run_seconds = (argc >= 4) ? std::atof(argv[3]) : 0.0;

    pilot::audio::AudioRing ring;
    pilot::audio::WasapiCapture capture(ring);
    if (!capture.start()) {
        std::fprintf(stderr, "Failed to start audio capture.\n");
        return 1;
    }
    std::printf("Listening on mic (%u Hz, %u ch). Say \"Pilot\" or \"Hey Pilot\".%s\n",
                capture.device_sample_rate(), capture.device_channels(),
                run_seconds > 0 ? "" : " Ctrl+C to quit.");

    pilot::core::AudioFrame frame;
    pilot::wake::WakeEvent evt;
    const auto start = std::chrono::steady_clock::now();
    while (!g_quit.load()) {
        bool got = false;
        while (ring.try_pop(frame)) {
            got = true;
            if (kws->process(frame, evt)) {
                const auto t = std::chrono::duration<double>(
                                   std::chrono::steady_clock::now() - start)
                                   .count();
                std::printf("[%.2fs] >> WAKE: \"%s\"\n", t, evt.keyword.c_str());
                std::fflush(stdout);
            }
        }
        if (run_seconds > 0.0) {
            const auto elapsed = std::chrono::duration<double>(
                                     std::chrono::steady_clock::now() - start)
                                     .count();
            if (elapsed >= run_seconds) break;
        }
        if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    capture.stop();
    std::printf("Stopped.\n");
    return 0;
}
