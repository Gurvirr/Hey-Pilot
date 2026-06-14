#include "stt/parakeet.hpp"

#include <chrono>
#include <cstdio>
#include <utility>

#include "sherpa-onnx/c-api/cxx-api.h"

namespace pilot::stt {
namespace sc = sherpa_onnx::cxx;

struct SherpaParakeet::Impl {
    sc::OfflineRecognizer recognizer;
    explicit Impl(sc::OfflineRecognizer r) : recognizer(std::move(r)) {}
};

std::unique_ptr<SherpaParakeet> SherpaParakeet::Create(const ParakeetConfig& cfg) {
    sc::OfflineRecognizerConfig c;
    c.feat_config.sample_rate = 16000;
    c.feat_config.feature_dim = 80;
    c.model_config.transducer.encoder = cfg.encoder;
    c.model_config.transducer.decoder = cfg.decoder;
    c.model_config.transducer.joiner = cfg.joiner;
    c.model_config.tokens = cfg.tokens;
    c.model_config.num_threads = cfg.num_threads;
    c.model_config.provider = cfg.provider;
    c.model_config.model_type = "nemo_transducer";
    c.decoding_method = "greedy_search";

    sc::OfflineRecognizer rec = sc::OfflineRecognizer::Create(c);
    if (!rec.Get()) {
        std::fprintf(stderr, "[stt] failed to create Parakeet recognizer (check model paths)\n");
        return nullptr;
    }
    return std::unique_ptr<SherpaParakeet>(
        new SherpaParakeet(std::make_unique<Impl>(std::move(rec))));
}

SherpaParakeet::SherpaParakeet(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SherpaParakeet::~SherpaParakeet() = default;

bool SherpaParakeet::transcribe(const float* samples, int n, int sample_rate,
                                Transcript& out) {
    sc::OfflineStream stream = impl_->recognizer.CreateStream();
    if (!stream.Get()) return false;

    stream.AcceptWaveform(sample_rate, samples, n);

    const auto t0 = std::chrono::steady_clock::now();
    impl_->recognizer.Decode(&stream);
    const auto t1 = std::chrono::steady_clock::now();

    sc::OfflineRecognizerResult res = impl_->recognizer.GetResult(&stream);
    out.text = res.text;
    out.infer_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

}  // namespace pilot::stt
