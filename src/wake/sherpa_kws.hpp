#pragma once

#include <memory>
#include <string>

#include "wake/wake_word.hpp"

namespace pilot::wake {

// Paths and tuning for the sherpa-onnx keyword-spotting backend.
struct SherpaKwsConfig {
    std::string encoder;
    std::string decoder;
    std::string joiner;
    std::string tokens;
    std::string keywords_file;   // BPE-tokenized keywords (see models/pilot_keywords.txt)
    float keywords_threshold = 0.25f;
    float keywords_score = 1.0f;
    int num_threads = 1;
    std::string provider = "cpu";  // "cpu" now; "cuda" once GPU EP is wired
};

// Wake-word detector backed by sherpa-onnx's streaming KeywordSpotter.
// The sherpa headers are confined to the .cpp via PIMPL.
class SherpaKws : public IWakeWord {
public:
    // Returns nullptr on initialization failure (e.g. missing model files).
    static std::unique_ptr<SherpaKws> Create(const SherpaKwsConfig& cfg);
    ~SherpaKws() override;

    bool process(const core::AudioFrame& frame, WakeEvent& out) override;
    void reset() override;

private:
    struct Impl;
    explicit SherpaKws(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace pilot::wake
