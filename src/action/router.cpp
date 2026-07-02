#include "action/router.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <vector>

namespace pilot::action {
namespace {

struct Phrase {
    const char* text;
    ActionKind kind;
};

// Fixed (no-argument) commands. Multiple phrasings map to one action.
constexpr std::array<Phrase, 43> kFixed = {{
    {"play", ActionKind::MediaPlayPause},
    {"play music", ActionKind::MediaPlayPause},
    {"resume", ActionKind::MediaPlayPause},
    {"pause", ActionKind::MediaPlayPause},
    {"pause music", ActionKind::MediaPlayPause},
    {"stop", ActionKind::MediaPlayPause},
    {"stop music", ActionKind::MediaPlayPause},
    {"next", ActionKind::MediaNext},
    {"next track", ActionKind::MediaNext},
    {"next song", ActionKind::MediaNext},
    {"skip", ActionKind::MediaNext},
    {"previous", ActionKind::MediaPrev},
    {"previous track", ActionKind::MediaPrev},
    {"previous song", ActionKind::MediaPrev},
    {"go back", ActionKind::MediaPrev},
    {"volume up", ActionKind::VolumeUp},
    {"louder", ActionKind::VolumeUp},
    {"turn it up", ActionKind::VolumeUp},
    {"volume down", ActionKind::VolumeDown},
    {"quieter", ActionKind::VolumeDown},
    {"turn it down", ActionKind::VolumeDown},
    {"mute", ActionKind::Mute},
    {"unmute", ActionKind::Mute},
    {"minimize everything", ActionKind::MinimizeAll},
    {"minimize all", ActionKind::MinimizeAll},
    {"show desktop", ActionKind::MinimizeAll},
    // Tiling
    {"snap left", ActionKind::SnapLeft},
    {"snap right", ActionKind::SnapRight},
    {"fullscreen", ActionKind::SnapFullscreen},
    {"maximize", ActionKind::SnapFullscreen},
    // Shortcuts
    {"copy", ActionKind::Copy},
    {"copy that", ActionKind::Copy},
    {"paste", ActionKind::Paste},
    {"paste that", ActionKind::Paste},
    {"undo", ActionKind::Undo},
    {"undo that", ActionKind::Undo},
    {"new tab", ActionKind::NewTab},
    {"close tab", ActionKind::CloseTab},
    // Dictation
    {"start dictating", ActionKind::StartDictation},
    {"dictate", ActionKind::StartDictation},
    {"start dictation", ActionKind::StartDictation},
    // System
    {"lock screen", ActionKind::LockScreen},
    {"lock my screen", ActionKind::LockScreen},
}};

struct Prefix {
    const char* text;
    ActionKind kind;
};

// Parameterized commands: prefix + remainder becomes the action argument.
// Longer prefixes are listed first so they win.
constexpr std::array<Prefix, 19> kPrefixes = {{
    {"search for ", ActionKind::WebSearch},
    {"search ", ActionKind::WebSearch},
    {"google ", ActionKind::WebSearch},
    {"look up ", ActionKind::WebSearch},
    {"switch to ", ActionKind::FocusWindow},
    {"focus ", ActionKind::FocusWindow},
    {"go to ", ActionKind::FocusWindow},
    {"only show ", ActionKind::FocusOnly},
    {"show only ", ActionKind::FocusOnly},
    {"launch ", ActionKind::LaunchApp},
    {"open ", ActionKind::LaunchApp},
    {"start ", ActionKind::LaunchApp},
    {"type ", ActionKind::TypeText},
    {"snap ", ActionKind::FocusOnly},  // "snap X left/right" handled by verb fuzzy
    {"set volume to ", ActionKind::SetVolume},
    {"minimize ", ActionKind::MinimizeWindow},
    {"close ", ActionKind::CloseApp},
    {"quit ", ActionKind::CloseApp},
    {"exit ", ActionKind::CloseApp},
}};

// Canonical command verbs for fuzzy first-word matching (handles STT errors
// like "hype"->type, "minimise"->minimize without per-word hardcoding).
struct Verb {
    const char* word;
    ActionKind kind;
    bool strip_arg_filler;
};
constexpr std::array<Verb, 10> kVerbs = {{
    {"open", ActionKind::LaunchApp, true},
    {"launch", ActionKind::LaunchApp, true},
    {"start", ActionKind::LaunchApp, true},
    {"close", ActionKind::CloseApp, true},
    {"quit", ActionKind::CloseApp, true},
    {"type", ActionKind::TypeText, false},
    {"focus", ActionKind::FocusWindow, true},
    {"minimize", ActionKind::MinimizeWindow, true},
    {"search", ActionKind::WebSearch, false},
    {"google", ActionKind::WebSearch, false},
}};

std::size_t levenshtein(const std::string& a, const std::string& b) {
    const std::size_t n = a.size(), m = b.size();
    std::vector<std::size_t> prev(m + 1), cur(m + 1);
    for (std::size_t j = 0; j <= m; ++j) prev[j] = j;
    for (std::size_t i = 1; i <= n; ++i) {
        cur[0] = i;
        for (std::size_t j = 1; j <= m; ++j) {
            const std::size_t cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        std::swap(prev, cur);
    }
    return prev[m];
}

bool starts_with(const std::string& s, const char* prefix) {
    const std::size_t n = std::char_traits<char>::length(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

// Remove a leading wake word ("hey pilot", "pilot", ...) from normalized text.
std::string strip_wake(std::string n) {
    auto strip_one = [&](const std::string& w) -> bool {
        if (n == w) { n.clear(); return true; }
        if (starts_with(n, (w + " ").c_str())) { n = n.substr(w.size() + 1); return true; }
        return false;
    };
    if (!strip_one("hey pilot") && !strip_one("okay pilot") &&
        !strip_one("ok pilot")) {
        strip_one("pilot");
    }
    return n;
}

// Strip leading filler words from a name argument ("the notepad" -> "notepad").
std::string strip_filler(std::string a) {
    static const char* kFiller[] = {"the ", "a ", "an ", "my ", "on ", "to "};
    bool changed = true;
    while (changed) {
        changed = false;
        for (const char* f : kFiller) {
            if (starts_with(a, f)) { a = a.substr(std::char_traits<char>::length(f)); changed = true; break; }
        }
    }
    return a;
}

}  // namespace

std::string Router::command_after_wake(const std::string& text) {
    return strip_wake(normalize(text));
}

std::string Router::normalize(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    bool prev_space = true;  // collapse + trim leading
    for (char c : text) {
        unsigned char u = static_cast<unsigned char>(c);
        if (std::isspace(u)) {
            if (!prev_space) { out.push_back(' '); prev_space = true; }
        } else if (std::isalnum(u) || c == '+' || c == '-') {
            out.push_back(static_cast<char>(std::tolower(u)));
            prev_space = false;
        } else {
            // drop punctuation (periods, commas, etc. from STT output)
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

Action Router::route(const std::string& text) const {
    std::string norm = strip_wake(normalize(text));
    if (norm.empty()) return {};

    // 1) Exact fixed phrase first (so "minimize everything" beats "minimize <X>").
    for (const auto& f : kFixed) {
        if (norm == f.text) return {f.kind, ""};
    }

    // 2) Parameterized prefixes.
    for (const auto& p : kPrefixes) {
        if (starts_with(norm, p.text)) {
            std::string arg = norm.substr(std::char_traits<char>::length(p.text));
            if (p.kind == ActionKind::LaunchApp || p.kind == ActionKind::FocusWindow ||
                p.kind == ActionKind::MinimizeWindow || p.kind == ActionKind::CloseApp ||
                p.kind == ActionKind::FocusOnly) {
                arg = strip_filler(arg);
            }
            if (!arg.empty()) return {p.kind, arg};
        }
    }

    // 3) Fuzzy verb match: first word within 1 edit of a command verb.
    if (const std::size_t sp = norm.find(' '); sp != std::string::npos) {
        const std::string w0 = norm.substr(0, sp);
        std::string rest = norm.substr(sp + 1);
        if (w0.size() >= 3 && !rest.empty()) {
            for (const auto& v : kVerbs) {
                if (levenshtein(w0, v.word) <= 1) {
                    std::string arg = v.strip_arg_filler ? strip_filler(rest) : rest;
                    if (!arg.empty()) return {v.kind, arg};
                }
            }
        }
    }

    // 4) Bounded fuzzy match (distance <= 1) for fixed phrases. Kept tight
    //    to avoid false positives like "test" -> "next".
    ActionKind best = ActionKind::None;
    std::size_t best_dist = 2;  // require distance < 2, i.e. <= 1
    if (norm.size() >= 4) {
        for (const auto& f : kFixed) {
            const std::size_t fl = std::char_traits<char>::length(f.text);
            if (fl < 4) continue;
            const std::size_t d = levenshtein(norm, f.text);
            if (d < best_dist) {
                best_dist = d;
                best = f.kind;
            }
        }
    }
    return {best, ""};
}

}  // namespace pilot::action
