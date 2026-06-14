#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/audio_frame.hpp"

namespace pilot::vad {

// Silero VAD tuning. Defaults match sherpa-onnx recommendations; tighten
// min_silence for snappier endpointing.
struct VadConfig {
    std::string model;            // path to silero_vad.onnx
    float threshold = 0.5f;       // speech probability threshold
    float min_silence = 0.5f;     // seconds of silence to end a segment
    float min_speech = 0.25f;     // minimum speech length to count
    float max_speech = 20.0f;     // forced split after this many seconds
    int window_size = 512;        // Silero window (samples @ 16 kHz)
    int num_threads = 1;
    std::string provider = "cpu";
    float buffer_seconds = 30.0f;  // internal circular buffer capacity
};

// A completed speech segment (endpointed utterance), 16 kHz mono.
struct Utterance {
    std::vector<float> samples;
    int start_sample = 0;
    double duration_ms() const {
        return static_cast<double>(samples.size()) * 1000.0 / core::kSampleRate;
    }
};

// Streaming voice-activity detector backed by sherpa-onnx + Silero. Feed audio
// frame-by-frame; poll() yields complete endpointed utterances. PIMPL keeps the
// sherpa headers out of the rest of the codebase.
class SileroVad {
public:
    static std::unique_ptr<SileroVad> Create(const VadConfig& cfg);
    ~SileroVad();

    void accept(const core::AudioFrame& frame);   // feed one 16 kHz frame
    void accept(const float* samples, int n);      // feed an arbitrary chunk
    bool poll(Utterance& out);                      // pop a completed segment
    bool is_speaking() const;                       // currently inside speech
    void reset();
    void flush();                                   // finalize trailing audio

private:
    struct Impl;
    explicit SileroVad(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace pilot::vad
