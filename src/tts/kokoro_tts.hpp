#pragma once
#include <memory>
#include <string>

namespace pilot::tts {

struct KokoroConfig {
    std::string model;      // model.int8.onnx
    std::string voices;     // voices.bin
    std::string tokens;     // tokens.txt
    std::string data_dir;   // not needed for int8 kokoro; leave empty
    int   speaker_id = 0;   // 0=af_heart (warm female), see voices.bin
    float speed      = 1.0f;
    int   num_threads = 2;
};

// Synthesize text to audio and play it immediately via the default output
// device (WinMM waveOut). Blocks until playback completes.
class KokoroTts {
public:
    static std::unique_ptr<KokoroTts> Create(const KokoroConfig& cfg);
    ~KokoroTts();

    // Synthesize `text` and play it. Returns false on synthesis failure.
    bool speak(const std::string& text);

    // Stop playback immediately (call from another thread to interrupt).
    void stop();

private:
    struct Impl;
    explicit KokoroTts(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace pilot::tts
