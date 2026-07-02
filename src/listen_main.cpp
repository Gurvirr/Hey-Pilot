#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <regex>
#include <string>
#include <thread>
#include <vector>

#include "audio/wasapi_capture.hpp"
#include "action/os_driver.hpp"
#include "action/router.hpp"
#include "capture/screen_capture.hpp"
#include "chime/chime.hpp"
#include "llm/gemini_backend.hpp"
#include "llm/groq_backend.hpp"
#include "llm/orchestrator.hpp"
#include "tts/kokoro_tts.hpp"
#include "core/audio_frame.hpp"
#include "input/ptt_hook.hpp"
#include "sherpa-onnx/c-api/cxx-api.h"
#include "stt/parakeet.hpp"
#include "vad/silero_vad.hpp"
#include "wake/sherpa_kws.hpp"

namespace {
std::atomic<bool> g_quit{false};
void on_sigint(int) { g_quit.store(true); }

std::string join(const std::string& dir, const char* name) {
    if (dir.empty()) return name;
    char sep = dir.back();
    if (sep == '/' || sep == '\\') return dir + name;
    return dir + "\\" + name;
}

double now_s(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
}  // namespace

// ---- VAD file test: simulates the live streaming endpoint path -------------
// Streams the wav in frames, polling during the stream (like the live loop),
// appends trailing silence to trigger a natural endpoint, and repeats for
// `passes` with reset() between — mirroring repeated wake captures.
static int run_vadtest(const char* vad_model, const char* wav, int passes) {
    pilot::vad::VadConfig vc;
    vc.model = vad_model;
    vc.min_silence = 0.3f;
    auto vad = pilot::vad::SileroVad::Create(vc);
    if (!vad) return 1;

    sherpa_onnx::cxx::Wave wave = sherpa_onnx::cxx::ReadWave(wav);
    if (wave.samples.empty()) {
        std::fprintf(stderr, "Failed to read wav: %s\n", wav);
        return 1;
    }
    std::printf("VAD test: %s (%zu samples @ %d Hz), %d pass(es), streaming+natural endpoint\n",
                wav, wave.samples.size(), wave.sample_rate, passes);

    const int step = pilot::core::kFrameSamples;
    const std::vector<float> silence(step, 0.0f);  // one frame of silence
    const int silence_frames = 30;                  // ~0.9 s trailing silence

    int total = 0;
    pilot::vad::Utterance u;
    for (int pass = 1; pass <= passes; ++pass) {
        vad->reset();
        int segments = 0;

        // Stream the speech, polling after each frame (no flush).
        for (std::size_t i = 0; i < wave.samples.size(); i += step) {
            int n = static_cast<int>(std::min<std::size_t>(step, wave.samples.size() - i));
            vad->accept(wave.samples.data() + i, n);
            while (vad->poll(u)) { ++segments;
                std::printf("  pass %d seg %d: %.0f ms\n", pass, segments, u.duration_ms()); }
        }
        // Trailing silence to trigger a natural endpoint (NO flush).
        for (int s = 0; s < silence_frames; ++s) {
            vad->accept(silence.data(), step);
            while (vad->poll(u)) { ++segments;
                std::printf("  pass %d seg %d: %.0f ms\n", pass, segments, u.duration_ms()); }
        }

        std::printf("  pass %d: %d segment(s) via streaming endpoint\n", pass, segments);
        total += segments;
    }
    std::printf("Done. %d total segment(s) across %d pass(es).\n", total, passes);
    return total >= passes ? 0 : 3;
}

// ---- Live ingestion: continuous VAD; wake word (or PTT) arms a command -----
static int run_live(const std::string& kws_dir, const char* keywords,
                    const char* vad_model, const char* parakeet_dir,
                    int ptt_vk, double run_seconds, const char* provider,
                    pilot::llm::Orchestrator* orch,
                    pilot::tts::KokoroTts* tts,
                    float kws_threshold = 0.15f, float kws_score = 1.5f,
                    bool debug = false) {
    pilot::wake::SherpaKwsConfig kc;
    pilot::llm::g_debug = debug;
    kc.encoder = join(kws_dir, "encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    kc.decoder = join(kws_dir, "decoder-epoch-12-avg-2-chunk-16-left-64.onnx");
    kc.joiner = join(kws_dir, "joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx");
    kc.tokens = join(kws_dir, "tokens.txt");
    kc.keywords_file = keywords;
    kc.num_threads = 2;
    kc.keywords_threshold = kws_threshold;
    kc.keywords_score     = kws_score;
    auto kws = pilot::wake::SherpaKws::Create(kc);
    if (!kws) return 1;

    pilot::vad::VadConfig vc;
    vc.model = vad_model;
    vc.min_silence = 0.15f;  // was 0.2s — deliver segments faster after speech ends
    vc.min_speech  = 0.1f;   // was 0.25s — don't require long speech before triggering
    auto vad = pilot::vad::SileroVad::Create(vc);
    if (!vad) return 1;

    std::unique_ptr<pilot::stt::SherpaParakeet> stt;
    if (parakeet_dir && std::strcmp(parakeet_dir, "-") != 0) {
        auto pick = [&](const char* base) -> std::string {
            for (const char* suf : {".fp16.onnx", ".int8.onnx", ".onnx"}) {
                std::string c = join(parakeet_dir, (std::string(base) + suf).c_str());
                if (sherpa_onnx::cxx::FileExists(c)) return c;
            }
            return join(parakeet_dir, (std::string(base) + ".onnx").c_str());
        };
        pilot::stt::ParakeetConfig pc;
        pc.encoder = pick("encoder");
        pc.decoder = pick("decoder");
        pc.joiner = pick("joiner");
        pc.tokens = join(parakeet_dir, "tokens.txt");
        pc.provider = (provider && *provider) ? provider : "cpu";
        stt = pilot::stt::SherpaParakeet::Create(pc);
    }
    if (!stt) {
        std::fprintf(stderr, "Note: no STT model -> commands cannot be routed. "
                             "Pass the Parakeet dir to enable.\n");
    }

    pilot::input::PttHook ptt(ptt_vk);
    if (!ptt.start()) {
        std::fprintf(stderr, "Warning: PTT hook failed; continuing wake-only.\n");
    }

    pilot::audio::AudioRing ring;
    pilot::audio::WasapiCapture capture(ring);
    if (!capture.start()) {
        std::fprintf(stderr, "Failed to start audio capture.\n");
        return 1;
    }

    std::printf("Ingestion live. Say \"Pilot <command>\" (one breath OK), or hold PTT (vk=0x%02X).%s\n",
                ptt_vk, run_seconds > 0 ? "" : " Ctrl+C to quit.");

    pilot::action::Router router;
    pilot::action::OsDriver driver;
    const auto start = std::chrono::steady_clock::now();
    std::string last_text_;

    auto transcribe = [&](const float* s, std::size_t n) -> std::string {
        if (!stt || n == 0) return "";
        pilot::stt::Transcript t;
        if (stt->transcribe(s, static_cast<int>(n), pilot::core::kSampleRate, t)) {
            last_text_ = t.text;
            return t.text;
        }
        return "";
    };
    // Reminder parser: "remind me in N minutes to X" or "timer N minutes"
    auto try_reminder = [&](const std::string& norm) -> bool {
        // Normalize spoken numbers.
        static const std::pair<const char*, const char*> kNums[] = {
            {"one","1"},{"two","2"},{"three","3"},{"four","4"},{"five","5"},
            {"six","6"},{"seven","7"},{"eight","8"},{"nine","9"},{"ten","10"},
            {"fifteen","15"},{"twenty","20"},{"thirty","30"},{"forty","40"},{"sixty","60"},
        };
        std::string s = norm;
        for (const auto& [w, d] : kNums) {
            std::size_t p = 0;
            while ((p = s.find(w, p)) != std::string::npos) {
                if ((p == 0 || !std::isalpha(s[p-1])) &&
                    (p + strlen(w) >= s.size() || !std::isalpha(s[p + strlen(w)]))) {
                    s.replace(p, strlen(w), d);
                }
                ++p;
            }
        }
        static const std::regex kRemind(
            R"((?:remind\s+me|timer).*?(\d+)\s*(minute|min|second|sec))",
            std::regex::icase);
        std::smatch m;
        if (!std::regex_search(s, m, kRemind)) return false;
        int val = std::atoi(m[1].str().c_str());
        bool is_sec = m[2].str().find("s") == 0;
        int total_secs = is_sec ? val : val * 60;
        // Extract message after "to" if present.
        std::string msg;
        const auto to_pos = norm.find(" to ");
        if (to_pos != std::string::npos) msg = norm.substr(to_pos + 4);
        const std::string unit_str = is_sec
            ? (val == 1 ? "second" : "seconds")
            : (val == 1 ? "minute" : "minutes");
        if (tts) std::thread([=]() mutable {
            tts->speak("Reminder set for " + std::to_string(val) + " " + unit_str + ".");
        }).detach();
        std::thread([total_secs, msg, tts_ptr = tts]() mutable {
            std::this_thread::sleep_for(std::chrono::seconds(total_secs));
            const std::string say = msg.empty() ? "Timer done." : msg;
            if (tts_ptr) tts_ptr->speak(say);
            else         std::printf("[TIMER] %s\n", say.c_str());
        }).detach();
        return true;
    };

    auto route_exec = [&](const pilot::action::Action& act_in) {
        pilot::action::Action act = act_in;

        if (act.kind == pilot::action::ActionKind::None && orch && orch->has_backend()) {
            if (tts) {
                std::thread([=, orch_ptr=orch, tts_ptr=tts, &driver]() mutable {
                    pilot::action::Action a = orch_ptr->run(last_text_);
                    if ((a.kind == pilot::action::ActionKind::TypeText ||
                         a.kind == pilot::action::ActionKind::Speak) && !a.arg.empty()) {
                        pilot::chime::play_done();
                        tts_ptr->speak(a.arg);
                    } else if (a.kind != pilot::action::ActionKind::None) {
                        const bool ok = driver.execute(a);
                        if (ok) {
                            pilot::chime::play_done();
                        } else if (tts_ptr) {
                            tts_ptr->speak("Sorry, that didn't work.");
                        }
                        if (debug) {
                            std::printf("[async] action: %s%s%s [%s]\n",
                                        pilot::action::to_string(a.kind),
                                        a.arg.empty() ? "" : " -> ", a.arg.c_str(),
                                        ok ? "ok" : "failed");
                            std::fflush(stdout);
                        }
                    } else {
                        tts_ptr->speak("I'm not sure how to help with that.");
                    }
                }).detach();
            } else {
                // No TTS — block as before.
                std::printf("           (escalating to LLM...)\n");
                std::fflush(stdout);
                act = orch->run(last_text_);
                if (act.kind != pilot::action::ActionKind::None) driver.execute(act);
            }
            return;
        }
        if (act.kind == pilot::action::ActionKind::TypeText && tts && !act.arg.empty()
                && act.arg.size() < 500) {
            // Local router produced a type_text (unusual, but speak it if TTS is on).
            std::printf("           speaking: \"%s\"\n", act.arg.c_str());
            std::fflush(stdout);
            tts->speak(act.arg);
        } else if (act.kind != pilot::action::ActionKind::None) {
            const bool ok = driver.execute(act);
            if (ok) {
                pilot::chime::play_done();
            } else if (tts && !act.arg.empty()) {
                tts->speak("I couldn't find " + act.arg + ".");
            }
            std::printf("           action: %s%s%s  [%s]\n",
                        pilot::action::to_string(act.kind),
                        act.arg.empty() ? "" : " -> ", act.arg.c_str(),
                        ok ? "ok" : "failed");
        } else {
            std::printf("           (no matching command)\n");
        }
        std::fflush(stdout);
    };

    // Wake state. KWS arms; the VAD segment overlapping/after the wake becomes
    // the command. If that segment is only the wake word, we expect the command
    // in the next segment (so "Pilot [pause] open X" also works).
    bool armed = false, expecting = false;
    double arm_time = 0.0, exp_time = 0.0;
    constexpr double kWindow = 2.5;

    // Dictation mode: VAD segments → clipboard-pasted until user says "stop"
    bool dictating = false;

    std::vector<float> ptt_buf;
    bool ptt_capturing = false;
    long hb = 0;

    pilot::core::AudioFrame frame;
    pilot::wake::WakeEvent evt;
    pilot::vad::Utterance utt;

    while (!g_quit.load()) {
        bool got = false;
        while (ring.try_pop(frame)) {
            got = true;
            const bool ptt_down = ptt.is_active();

            // --- Push-to-talk bypass (raw buffer, end on release) ---
            if (ptt_capturing) {
                if (ptt_down) {
                    ptt_buf.insert(ptt_buf.end(), frame.samples.begin(), frame.samples.end());
                } else {
                    std::printf("[%.2fs] >> PTT utterance: %.0f ms\n", now_s(start),
                                static_cast<double>(ptt_buf.size()) * 1000.0 / pilot::core::kSampleRate);
                    std::string text = transcribe(ptt_buf.data(), ptt_buf.size());
                    if (!text.empty()) std::printf("           text: \"%s\"\n", text.c_str());
                    const std::string norm = pilot::action::Router::normalize(text);
                    if (!try_reminder(norm))
                        route_exec(router.route(text));
                    ptt_capturing = false;
                    armed = expecting = false;
                    vad->reset();
                }
                continue;
            }
            if (ptt_down) {
                ptt_buf.clear();
                ptt_buf.insert(ptt_buf.end(), frame.samples.begin(), frame.samples.end());
                ptt_capturing = true;
                std::printf("[%.2fs] PTT down -> capturing\n", now_s(start));
                continue;
            }

            // --- Continuous VAD; consume completed speech segments ---
            vad->accept(frame);
            while (vad->poll(utt)) {
                const double secs = now_s(start);

                // Dictation mode: type everything until "stop"
                if (dictating) {
                    std::string text = transcribe(utt.samples.data(), utt.samples.size());
                    std::string norm = pilot::action::Router::normalize(text);
                    if (norm == "stop" || norm == "stop dictating" || norm == "stop dictation") {
                        dictating = false;
                        if (tts) std::thread([=]() mutable { tts->speak("Dictation stopped."); }).detach();
                        std::printf("[%.2fs] dictation stopped\n", secs); std::fflush(stdout);
                    } else if (!text.empty()) {
                        driver.execute({pilot::action::ActionKind::TypeText, text + " "});
                        std::printf("[%.2fs] dictated: \"%s\"\n", secs, text.c_str()); std::fflush(stdout);
                    }
                    continue;
                }

                const bool expecting_live = expecting && (secs - exp_time <= kWindow);
                if (!armed && !expecting_live) continue;

                std::string text = transcribe(utt.samples.data(), utt.samples.size());
                pilot::action::Action a = router.route(text);

                // Handle dictation start
                if (a.kind == pilot::action::ActionKind::StartDictation) {
                    dictating = true;
                    armed = expecting = false;
                    if (tts) std::thread([=]() mutable { tts->speak("Dictating. Say stop when done."); }).detach();
                    std::printf("[%.2fs] dictation started\n", secs); std::fflush(stdout);
                    continue;
                }

                if (armed && a.kind == pilot::action::ActionKind::None) {
                    armed = false;
                    const std::string stripped = pilot::action::Router::command_after_wake(text);
                    if (stripped.size() < 3) {
                        std::printf("[%.2fs] wake heard -> say your command\n", secs);
                    } else {
                        // Only escalate to LLM if the text looks like an actual command
                        // or question. Filter out ambient speech like "I just want a
                        // pilot one day" which has no actionable intent.
                        const std::string norm_s = pilot::action::Router::normalize(stripped);
                        static const char* kActionVerbs[] = {
                            "what","who","where","when","how","why","can","could","will",
                            "open","close","quit","start","stop","play","pause","search",
                            "find","show","tell","read","write","type","set","check",
                            "describe","summarize","translate","explain","remind","timer",
                            "volume","mute","snap","focus","minimize","maximize","switch",
                            nullptr
                        };
                        bool looks_like_command = false;
                        for (int i = 0; kActionVerbs[i]; ++i) {
                            if (norm_s.find(kActionVerbs[i]) != std::string::npos) {
                                looks_like_command = true;
                                break;
                            }
                        }
                        if (!looks_like_command) {
                            std::printf("[%.2fs] (ignored: not a command)\n", secs);
                        } else {
                            std::printf("[%.2fs] >> command: \"%s\"\n", secs, text.c_str());
                            const std::string norm = pilot::action::Router::normalize(text);
                            if (!try_reminder(norm)) route_exec(a);
                        }
                    }
                    std::fflush(stdout);
                } else if (armed || expecting_live) {
                    armed = false;
                    // Ignore trivially short text (noise, stray "Pilot.", etc.)
                    const std::string stripped = pilot::action::Router::command_after_wake(text);
                    if (stripped.size() < 3 && a.kind == pilot::action::ActionKind::None) {
                        expecting = false;
                        std::printf("[%.2fs] (ignored: too short)\n", secs); std::fflush(stdout);
                    } else {
                        // Require at least 2 meaningful words after stripping wake word
                        // before escalating to LLM. Single words like "yeah", "island",
                        // "okay" are almost never commands — they're ambient speech.
                        const std::string norm2 = pilot::action::Router::normalize(text);
                        int word_count = 0;
                        bool in_word = false;
                        for (char ch : stripped) {
                            if (ch == ' ') in_word = false;
                            else if (!in_word) { ++word_count; in_word = true; }
                        }
                        if (word_count < 2 && a.kind == pilot::action::ActionKind::None) {
                            // Too short and no local match — almost certainly not a command.
                            expecting = false;
                            std::printf("[%.2fs] (ignored: too few words)\n", secs);
                            std::fflush(stdout);
                        } else {
                            std::printf("[%.2fs] >> command: \"%s\"\n", secs, text.c_str());
                            const std::string norm = pilot::action::Router::normalize(text);
                            if (!try_reminder(norm)) route_exec(a);
                            // Reset the listen window — user can chain commands naturally.
                            expecting = true;
                            exp_time = secs;
                        }
                    }
                }
            }

            // --- Wake word detection ---
            if (kws->process(frame, evt)) {
                // Set both armed AND expecting immediately so any segment that
                // arrives after the wake (even before we process the wake segment)
                // is treated as a command. This closes the race window where the
                // command audio starts flowing before expecting is set.
                armed = true;
                expecting = true;
                arm_time = now_s(start);
                exp_time = arm_time;
                pilot::chime::play_wake();
                std::printf("[%.2fs] WAKE: \"%s\"\n", arm_time, evt.keyword.c_str());
                std::fflush(stdout);
            }

            // Expire stale arming.
            const double secs = now_s(start);
            if (armed && secs - arm_time > kWindow) armed = false;
            if (expecting && secs - exp_time > kWindow) expecting = false;
            if (++hb % 600 == 0) {
                if (debug) {
                    std::printf("[%.2fs] (listening)\n", secs);
                    std::fflush(stdout);
                }
            }
        }

        if (run_seconds > 0.0 && now_s(start) >= run_seconds) break;
        if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    capture.stop();
    ptt.stop();
    std::printf("Stopped.\n");
    return 0;
}

int main(int argc, char** argv) {
    std::signal(SIGINT, on_sigint);

    if (argc >= 4 && std::strcmp(argv[1], "vadtest") == 0) {
        int passes = (argc >= 5) ? std::atoi(argv[4]) : 1;
        return run_vadtest(argv[2], argv[3], passes < 1 ? 1 : passes);
    }
    if (argc >= 5 && std::strcmp(argv[1], "live") == 0) {
        const std::string kws_dir = argv[2];
        const char* keywords = argv[3];
        const char* vad_model = argv[4];
        const char* parakeet_dir = (argc >= 6) ? argv[5] : "-";
        int ptt_vk = (argc >= 7) ? static_cast<int>(std::strtol(argv[6], nullptr, 0)) : 0x77;
        double seconds = (argc >= 8) ? std::atof(argv[7]) : 0.0;
        const char* provider = (argc >= 9) ? argv[8] : "cpu";
        return run_live(kws_dir, keywords, vad_model, parakeet_dir, ptt_vk, seconds, provider, nullptr, nullptr);
    }

    // No subcommand — try loading pilot.cfg from the current directory.
    // Optional flag overrides: --provider=cpu|cuda|auto  --model=<dir>
    std::string flag_provider, flag_model;
    bool flag_debug = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--provider=", 0) == 0) flag_provider = a.substr(11);
        else if (a.rfind("--model=", 0) == 0) flag_model    = a.substr(8);
        else if (a == "--debug")              flag_debug    = true;
    }

    const char* cfg_path = "pilot.cfg";
    std::ifstream f(cfg_path);
    if (!f) {
        std::fprintf(stderr,
            "Usage:\n"
            "  pilot_listen                      (loads pilot.cfg from current dir)\n"
            "  pilot_listen vadtest <vad.onnx> <wav>\n"
            "  pilot_listen live <kws_dir> <keywords> <vad.onnx> [parakeet|-] [ptt_hex] [secs] [provider]\n");
        return 2;
    }

    // Minimal INI loader: [section] / key = value.
    std::map<std::string, std::string> cfg;
    std::string section, line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            section = line.substr(1, line.find(']') - 1);
        } else if (const auto eq = line.find('='); eq != std::string::npos) {
            auto trim = [](std::string s) {
                const auto a = s.find_first_not_of(" \t");
                const auto b = s.find_last_not_of(" \t\r");
                return (a == std::string::npos) ? "" : s.substr(a, b - a + 1);
            };
            cfg[section + "." + trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
        }
    }

    auto get = [&](const char* k, const char* def) -> std::string {
        auto it = cfg.find(k); return it != cfg.end() ? it->second : def;
    };

    const std::string kws_dir    = get("kws.model_dir", "");
    const std::string keywords   = get("kws.keywords",  "");
    const std::string vad_model  = get("vad.model",     "");
    std::string parakeet   = get("stt.model_dir", "-");
    std::string provider   = get("stt.provider",  "cpu");
    if (!flag_provider.empty()) provider = flag_provider;
    if (!flag_model.empty())    parakeet  = flag_model;
    const std::string ptt_str    = get("input.ptt_key", "0x77");
    const int ptt_vk = static_cast<int>(std::strtol(ptt_str.c_str(), nullptr, 0));

    // Build LLM backends from config.
    const std::string gemini_key = get("llm.gemini_api_key", "");
    const std::string groq_key   = get("llm.groq_api_key",   "");
    const std::string gemini_model = get("llm.gemini_model", "gemini-3.1-flash-lite");
    auto gemini = !gemini_key.empty()
        ? std::make_unique<pilot::llm::GeminiBackend>(gemini_key, gemini_model) : nullptr;
    auto groq   = !groq_key.empty()
        ? std::make_unique<pilot::llm::GroqBackend>(groq_key)     : nullptr;
    pilot::llm::Orchestrator orch(std::move(gemini), std::move(groq));
    if (!orch.has_backend())
        std::printf("Note: no LLM API keys set in pilot.cfg — unmatched commands will not escalate.\n");

    // Build TTS.
    std::unique_ptr<pilot::tts::KokoroTts> tts;
    {
        const std::string tts_model  = get("tts.model",   "");
        const std::string tts_voices = get("tts.voices",  "");
        const std::string tts_tokens = get("tts.tokens",  "");
        if (!tts_model.empty() && !tts_voices.empty()) {
            pilot::tts::KokoroConfig tc;
            tc.model      = tts_model;
            tc.voices     = tts_voices;
            tc.tokens     = tts_tokens;
            tc.data_dir   = get("tts.data_dir",
                                (tts_model.substr(0, tts_model.rfind('/') + 1) + "espeak-ng-data").c_str());
            tc.speaker_id = std::atoi(get("tts.speaker", "0").c_str());
            tc.speed      = static_cast<float>(std::atof(get("tts.speed", "1.0").c_str()));
            tts = pilot::tts::KokoroTts::Create(tc);
            if (tts) std::printf("TTS enabled (Kokoro).\n");
        }
    }

    std::printf("Loaded %s\n", cfg_path);
    const float kws_thr   = static_cast<float>(std::atof(get("kws.threshold", "0.15").c_str()));
    const float kws_score = static_cast<float>(std::atof(get("kws.score",     "1.5").c_str()));
    return run_live(kws_dir, keywords.c_str(), vad_model.c_str(),
                    parakeet.c_str(), ptt_vk, 0.0, provider.c_str(), &orch, tts.get(),
                    kws_thr, kws_score, flag_debug);
}
