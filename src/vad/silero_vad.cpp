#include "vad/silero_vad.hpp"

#include <cstdio>
#include <utility>

#include "sherpa-onnx/c-api/cxx-api.h"

namespace pilot::vad {
namespace sc = sherpa_onnx::cxx;

struct SileroVad::Impl {
    sc::VoiceActivityDetector vad;
    explicit Impl(sc::VoiceActivityDetector v) : vad(std::move(v)) {}
};

std::unique_ptr<SileroVad> SileroVad::Create(const VadConfig& cfg) {
    sc::VadModelConfig c;
    c.silero_vad.model = cfg.model;
    c.silero_vad.threshold = cfg.threshold;
    c.silero_vad.min_silence_duration = cfg.min_silence;
    c.silero_vad.min_speech_duration = cfg.min_speech;
    c.silero_vad.max_speech_duration = cfg.max_speech;
    c.silero_vad.window_size = cfg.window_size;
    c.sample_rate = core::kSampleRate;
    c.num_threads = cfg.num_threads;
    c.provider = cfg.provider;

    sc::VoiceActivityDetector vad =
        sc::VoiceActivityDetector::Create(c, cfg.buffer_seconds);
    if (!vad.Get()) {
        std::fprintf(stderr, "[vad] failed to create VAD (check model path)\n");
        return nullptr;
    }
    return std::unique_ptr<SileroVad>(
        new SileroVad(std::make_unique<Impl>(std::move(vad))));
}

SileroVad::SileroVad(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SileroVad::~SileroVad() = default;

void SileroVad::accept(const core::AudioFrame& frame) {
    impl_->vad.AcceptWaveform(frame.samples.data(), core::kFrameSamples);
}

void SileroVad::accept(const float* samples, int n) {
    impl_->vad.AcceptWaveform(samples, n);
}

bool SileroVad::poll(Utterance& out) {
    if (impl_->vad.IsEmpty()) return false;
    sc::SpeechSegment seg = impl_->vad.Front();
    out.samples = std::move(seg.samples);
    out.start_sample = seg.start;
    impl_->vad.Pop();
    return true;
}

bool SileroVad::is_speaking() const { return impl_->vad.IsDetected(); }
void SileroVad::reset() { impl_->vad.Reset(); }
void SileroVad::flush() { impl_->vad.Flush(); }

}  // namespace pilot::vad
