#include "llm/orchestrator.hpp"

#include <cstdio>
#include <string>

#include <windows.h>

#include "capture/screen_capture.hpp"
#include "llm/llm_backend.hpp"

namespace pilot::llm {

static std::string active_window_title() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return "";
    wchar_t buf[256];
    int n = GetWindowTextW(hwnd, buf, 256);
    if (n <= 0) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, buf, n, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, n, s.data(), len, nullptr, nullptr);
    return s;
}

// Heuristic: does this command need visual context?
static bool needs_screenshot(const std::string& t) {
    for (const char* kw : {"screen", "click", "see", "show", "what", "read",
                            "window", "button", "tab", "page", "summarize"}) {
        if (t.find(kw) != std::string::npos) return true;
    }
    return false;
}

action::Action Orchestrator::run(const std::string& transcript, bool force_screenshot) {
    LlmContext ctx;
    ctx.transcript   = transcript;
    ctx.window_title = active_window_title();

    const bool want_vis = force_screenshot || needs_screenshot(transcript);

    // Only attach screenshot if Gemini is available (it has vision; Groq doesn't).
    if (want_vis && gemini_) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ctx.screenshot_b64 = capture::capture_foreground_jpeg();
        if (ctx.screenshot_b64.empty()) {
            std::fprintf(stderr, "[capture] screenshot failed, sending text-only\n");
        } else {
            std::printf("[capture] screenshot attached (%zu b64 chars)\n",
                        ctx.screenshot_b64.size());
        }
    }

    ToolCall tc;
    if (gemini_) {
        tc = gemini_->complete(ctx);
        if (tc.valid) {
            std::printf("[llm:%s] %s(%s)\n", gemini_->name(), tc.name.c_str(), tc.arg.c_str());
        }
    }
    if (!tc.valid && groq_) {
        ctx.screenshot_b64.clear();  // Groq is text-only
        tc = groq_->complete(ctx);
        if (tc.valid) {
            std::printf("[llm:%s] %s(%s)\n", groq_->name(), tc.name.c_str(), tc.arg.c_str());
        }
    }
    if (!tc.valid) return {};
    return tool_to_action(tc);
}

action::Action tool_to_action(const ToolCall& tc) {
    using K = action::ActionKind;
    static const struct { const char* n; K k; } kMap[] = {
        {"open_app",        K::LaunchApp},
        {"web_search",      K::WebSearch},
        {"type_text",       K::TypeText},
        {"focus_window",    K::FocusWindow},
        {"minimize_window", K::MinimizeWindow},
        {"minimize_all",    K::MinimizeAll},
        {"media_play_pause",K::MediaPlayPause},
        {"media_next",      K::MediaNext},
        {"media_prev",      K::MediaPrev},
        {"volume_up",       K::VolumeUp},
        {"volume_down",     K::VolumeDown},
        {"mute",            K::Mute},
    };
    for (const auto& m : kMap) {
        if (tc.name == m.n) return {m.k, tc.arg};
    }
    return {};
}

}  // namespace pilot::llm
