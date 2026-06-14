#pragma once

#include <string>

namespace pilot::stt {

// Result of transcribing one utterance.
struct Transcript {
    std::string text;
    double infer_ms = 0.0;  // wall-clock decode time
};

// Backend-agnostic speech-to-text. Implementations transcribe a complete,
// endpointed utterance (16 kHz mono float in [-1, 1]) in one shot.
class ISttBackend {
public:
    virtual ~ISttBackend() = default;

    // Transcribe `n` samples at `sample_rate`. Returns false on failure.
    virtual bool transcribe(const float* samples, int n, int sample_rate,
                            Transcript& out) = 0;
};

}  // namespace pilot::stt
