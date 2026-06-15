#include "stt/parakeet.hpp"

#include <chrono>
#include <cstdio>
#include <utility>
#include <vector>

#include "sherpa-onnx/c-api/cxx-api.h"

namespace pilot::stt {
namespace sc = sherpa_onnx::cxx;

struct SherpaParakeet::Impl {
    sc::OfflineRecognizer recognizer;
    std::string provider;
    explicit Impl(sc::OfflineRecognizer r, std::string p)
        : recognizer(std::move(r)), provider(std::move(p)) {}
};

namespace {
sc::OfflineRecognizer build_recognizer(const ParakeetConfig& cfg,
                                       const std::string& provider) {
    sc::OfflineRecognizerConfig c;
    c.feat_config.sample_rate = 16000;
    c.feat_config.feature_dim = 80;
    c.model_config.transducer.encoder = cfg.encoder;
    c.model_config.transducer.decoder = cfg.decoder;
    c.model_config.transducer.joiner = cfg.joiner;
    c.model_config.tokens = cfg.tokens;
    c.model_config.num_threads = cfg.num_threads;
    c.model_config.provider = provider;
    c.model_config.model_type = "nemo_transducer";
    c.decoding_method = "greedy_search";
    return sc::OfflineRecognizer::Create(c);
}
}  // namespace

std::unique_ptr<SherpaParakeet> SherpaParakeet::Create(const ParakeetConfig& cfg) {
    // Resolve provider preference into an attempt order with CPU fallback.
    std::vector<std::string> order;
    if (cfg.provider == "auto" || cfg.provider == "cuda") {
        order = {"cuda", "cpu"};
    } else {
        order = {"cpu"};
    }

    for (const std::string& prov : order) {
        try {
            sc::OfflineRecognizer rec = build_recognizer(cfg, prov);
            if (rec.Get()) {
                std::fprintf(stderr, "[stt] using provider: %s\n", prov.c_str());
                return std::unique_ptr<SherpaParakeet>(
                    new SherpaParakeet(std::make_unique<Impl>(std::move(rec), prov)));
            }
            std::fprintf(stderr, "[stt] provider '%s' did not initialize; trying next\n",
                         prov.c_str());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[stt] provider '%s' unavailable (%s)\n", prov.c_str(), e.what());
        } catch (...) {
            std::fprintf(stderr, "[stt] provider '%s' unavailable\n", prov.c_str());
        }
    }
    std::fprintf(stderr, "[stt] failed to create Parakeet recognizer (check model paths)\n");
    return nullptr;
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
