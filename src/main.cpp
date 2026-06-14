#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "audio/wasapi_capture.hpp"
#include "core/audio_frame.hpp"

namespace {
std::atomic<bool> g_quit{false};
void on_sigint(int) { g_quit.store(true); }
}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_sigint);

    // Optional first arg: number of seconds to run before auto-exiting.
    double run_seconds = 0.0;  // 0 => run until Ctrl+C
    if (argc > 1) {
        run_seconds = std::atof(argv[1]);
    }

    pilot::audio::AudioRing ring;
    pilot::audio::WasapiCapture capture(ring);

    if (!capture.start()) {
        std::fprintf(stderr, "Failed to start WASAPI capture.\n");
        return 1;
    }

    std::printf("Pilot audio foundation running.\n");
    std::printf("Device: %u Hz, %u ch  ->  resampled to %d Hz mono, %d-sample (%d ms) frames\n",
                capture.device_sample_rate(), capture.device_channels(),
                pilot::core::kSampleRate, pilot::core::kFrameSamples, pilot::core::kFrameMs);
    if (run_seconds > 0.0) {
        std::printf("Auto-exit after %.1f s.\n\n", run_seconds);
    } else {
        std::printf("Speak into the mic. Ctrl+C to quit.\n\n");
    }

    pilot::core::AudioFrame frame;
    std::uint64_t consumed = 0;
    double rms_accum = 0.0;
    std::uint32_t rms_count = 0;

    const auto start_time = std::chrono::steady_clock::now();
    auto last_print = start_time;

    while (!g_quit.load()) {
        bool got = false;
        while (ring.try_pop(frame)) {
            got = true;
            ++consumed;
            double sumsq = 0.0;
            for (float s : frame.samples) sumsq += static_cast<double>(s) * s;
            rms_accum += sumsq;
            rms_count += pilot::core::kFrameSamples;
        }

        const auto now = std::chrono::steady_clock::now();
        if (now - last_print >= std::chrono::milliseconds(100)) {
            const double rms = (rms_count > 0) ? std::sqrt(rms_accum / rms_count) : 0.0;
            int bars = static_cast<int>(rms * 200.0);
            if (bars > 50) bars = 50;
            std::printf("\r[%-50s] rms=%.4f frames=%llu dropped=%llu   ",
                        std::string(static_cast<std::size_t>(bars), '#').c_str(), rms,
                        static_cast<unsigned long long>(consumed),
                        static_cast<unsigned long long>(capture.dropped_frames()));
            std::fflush(stdout);
            rms_accum = 0.0;
            rms_count = 0;
            last_print = now;
        }

        if (run_seconds > 0.0) {
            const std::chrono::duration<double> elapsed = now - start_time;
            if (elapsed.count() >= run_seconds) break;
        }

        if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    std::printf("\nStopping...\n");
    capture.stop();
    std::printf("Total frames consumed: %llu, dropped: %llu\n",
                static_cast<unsigned long long>(consumed),
                static_cast<unsigned long long>(capture.dropped_frames()));
    return 0;
}
