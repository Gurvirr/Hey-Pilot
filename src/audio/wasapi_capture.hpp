#pragma once

#include <atomic>
#include <cstdint>
#include <thread>

#include "core/audio_frame.hpp"
#include "core/ring_buffer.hpp"

namespace pilot::audio {

// Ring sized to hold ~7.6 s of 30 ms frames. Power of two for the SPSC ring.
inline constexpr std::size_t kRingCapacity = 256;
using AudioRing = core::SpscRing<core::AudioFrame, kRingCapacity>;

// Event-driven WASAPI shared-mode capture of the default input device.
// Runs a dedicated, MMCSS-boosted thread that converts the device format to
// 16 kHz mono float32, packs it into fixed AudioFrames, and pushes them into
// the supplied ring. The hot path performs no heap allocation.
class WasapiCapture {
public:
    explicit WasapiCapture(AudioRing& ring) : ring_(ring) {}
    ~WasapiCapture();

    WasapiCapture(const WasapiCapture&) = delete;
    WasapiCapture& operator=(const WasapiCapture&) = delete;

    // Launches the capture thread and blocks briefly until initialization
    // succeeds or fails. Returns false on initialization failure.
    bool start();

    // Signals the capture thread to stop and joins it. Idempotent.
    void stop();

    // Diagnostics (safe to read from any thread).
    std::uint64_t dropped_frames() const { return dropped_.load(std::memory_order_relaxed); }
    std::uint32_t device_sample_rate() const { return device_rate_.load(std::memory_order_relaxed); }
    std::uint16_t device_channels() const { return device_channels_.load(std::memory_order_relaxed); }

private:
    void run();  // capture thread body

    AudioRing& ring_;
    std::thread thread_;

    std::atomic<bool> running_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> failed_{false};

    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<std::uint32_t> device_rate_{0};
    std::atomic<std::uint16_t> device_channels_{0};
};

}  // namespace pilot::audio
