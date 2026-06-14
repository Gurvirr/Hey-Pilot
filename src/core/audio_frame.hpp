#pragma once

#include <array>
#include <cstdint>

namespace pilot::core {

// Target audio format for the whole downstream pipeline (wake word, VAD, STT).
inline constexpr int kSampleRate = 16000;   // Hz, mono
inline constexpr int kFrameMs = 30;          // frame duration
inline constexpr int kFrameSamples = kSampleRate * kFrameMs / 1000;  // 480

// A fixed-size, trivially-copyable block of audio that flows through the
// SPSC rings. Mono, 32-bit float, normalized to roughly [-1, 1].
struct AudioFrame {
    std::array<float, kFrameSamples> samples{};
    std::uint64_t sequence{0};  // monotonically increasing frame index
};

static_assert(sizeof(AudioFrame) == kFrameSamples * sizeof(float) + sizeof(std::uint64_t),
              "AudioFrame is expected to be tightly packed");

}  // namespace pilot::core
