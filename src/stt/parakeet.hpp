#pragma once

#include <memory>
#include <string>

#include "stt/stt_backend.hpp"

namespace pilot::stt {

// Paths + tuning for the sherpa-onnx Parakeet-TDT-0.6B-v2 offline recognizer.
struct ParakeetConfig {
    std::string encoder;
    std::string decoder;
    std::string joiner;
    std::string tokens;
    int num_threads = 4;
    std::string provider = "cpu";  // "cpu" now; "cuda" once GPU EP is wired
};

// Offline transducer STT backend (model_type = "nemo_transducer").
// PIMPL keeps the sherpa headers confined to the .cpp.
class SherpaParakeet : public ISttBackend {
public:
    static std::unique_ptr<SherpaParakeet> Create(const ParakeetConfig& cfg);
    ~SherpaParakeet() override;

    bool transcribe(const float* samples, int n, int sample_rate,
                    Transcript& out) override;

private:
    struct Impl;
    explicit SherpaParakeet(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace pilot::stt
