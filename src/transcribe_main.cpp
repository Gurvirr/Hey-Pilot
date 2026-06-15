#include <cstdio>
#include <cstring>
#include <string>

#include "sherpa-onnx/c-api/cxx-api.h"
#include "stt/parakeet.hpp"

namespace {
std::string join(const std::string& dir, const char* name) {
    if (dir.empty()) return name;
    char sep = dir.back();
    if (sep == '/' || sep == '\\') return dir + name;
    return dir + "\\" + name;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("Usage: pilot_transcribe <parakeet_model_dir> <wav> [provider=cpu|cuda|auto]\n");
        return 2;
    }

    const std::string dir = argv[1];
    pilot::stt::ParakeetConfig cfg;
    cfg.encoder = join(dir, "encoder.int8.onnx");
    cfg.decoder = join(dir, "decoder.int8.onnx");
    cfg.joiner = join(dir, "joiner.int8.onnx");
    cfg.tokens = join(dir, "tokens.txt");
    cfg.num_threads = 4;
    cfg.provider = (argc >= 4) ? argv[3] : "cpu";

    std::printf("Loading Parakeet (provider=%s)...\n", cfg.provider.c_str());
    auto stt = pilot::stt::SherpaParakeet::Create(cfg);
    if (!stt) {
        std::fprintf(stderr, "Failed to create STT backend.\n");
        return 1;
    }

    sherpa_onnx::cxx::Wave wave = sherpa_onnx::cxx::ReadWave(argv[2]);
    if (wave.samples.empty()) {
        std::fprintf(stderr, "Failed to read wav: %s\n", argv[2]);
        return 1;
    }
    const double audio_s = static_cast<double>(wave.samples.size()) / wave.sample_rate;

    pilot::stt::Transcript t;
    if (!stt->transcribe(wave.samples.data(), static_cast<int>(wave.samples.size()),
                         wave.sample_rate, t)) {
        std::fprintf(stderr, "Transcription failed.\n");
        return 1;
    }

    std::printf("audio   : %.2f s (%s)\n", audio_s, argv[2]);
    std::printf("decode  : %.0f ms  (RTF %.3f)\n", t.infer_ms,
                (t.infer_ms / 1000.0) / audio_s);
    std::printf("text    : %s\n", t.text.c_str());
    return t.text.empty() ? 3 : 0;
}
