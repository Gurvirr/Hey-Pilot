#include "wake/sherpa_kws.hpp"

#include <cstdio>
#include <utility>

#include "sherpa-onnx/c-api/cxx-api.h"

namespace pilot::wake {
namespace sc = sherpa_onnx::cxx;

struct SherpaKws::Impl {
    sc::KeywordSpotter spotter;
    sc::OnlineStream stream;

    Impl(sc::KeywordSpotter sp, sc::OnlineStream st)
        : spotter(std::move(sp)), stream(std::move(st)) {}
};

std::unique_ptr<SherpaKws> SherpaKws::Create(const SherpaKwsConfig& cfg) {
    sc::KeywordSpotterConfig c;
    c.feat_config.sample_rate = core::kSampleRate;  // 16000
    c.feat_config.feature_dim = 80;
    c.model_config.transducer.encoder = cfg.encoder;
    c.model_config.transducer.decoder = cfg.decoder;
    c.model_config.transducer.joiner = cfg.joiner;
    c.model_config.tokens = cfg.tokens;
    c.model_config.num_threads = cfg.num_threads;
    c.model_config.provider = cfg.provider;
    c.keywords_file = cfg.keywords_file;
    c.keywords_threshold = cfg.keywords_threshold;
    c.keywords_score = cfg.keywords_score;

    sc::KeywordSpotter spotter = sc::KeywordSpotter::Create(c);
    if (!spotter.Get()) {
        std::fprintf(stderr, "[kws] failed to create KeywordSpotter (check model paths)\n");
        return nullptr;
    }
    sc::OnlineStream stream = spotter.CreateStream();
    if (!stream.Get()) {
        std::fprintf(stderr, "[kws] failed to create stream\n");
        return nullptr;
    }

    auto impl = std::make_unique<Impl>(std::move(spotter), std::move(stream));
    return std::unique_ptr<SherpaKws>(new SherpaKws(std::move(impl)));
}

SherpaKws::SherpaKws(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SherpaKws::~SherpaKws() = default;

bool SherpaKws::process(const core::AudioFrame& frame, WakeEvent& out) {
    impl_->stream.AcceptWaveform(core::kSampleRate, frame.samples.data(),
                                 core::kFrameSamples);
    while (impl_->spotter.IsReady(&impl_->stream)) {
        impl_->spotter.Decode(&impl_->stream);
    }
    sc::KeywordResult r = impl_->spotter.GetResult(&impl_->stream);
    if (!r.keyword.empty()) {
        out.keyword = r.keyword;
        // Re-arm with a FRESH stream rather than Reset(): guarantees clean,
        // contiguous streaming-encoder context for the next wake episode.
        impl_->stream = impl_->spotter.CreateStream();
        return true;
    }
    return false;
}

void SherpaKws::reset() { impl_->stream = impl_->spotter.CreateStream(); }

}  // namespace pilot::wake
