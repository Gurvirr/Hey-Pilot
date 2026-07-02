#include "llm/orchestrator.hpp"

#include <chrono>
#include <cstdio>
#include <string>

#include <windows.h>

#include "capture/screen_capture.hpp"
#include "llm/llm_backend.hpp"

namespace pilot::llm {

bool g_debug = false;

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
    for (const char* kw : {"on my screen", "on screen", "what's on", "whats on",
                            "click", "describe", "summarize", "read this",
                            "what do you see", "what can you see"}) {
        if (t.find(kw) != std::string::npos) return true;
    }
    return false;
}

action::Action Orchestrator::run(const std::string& transcript, bool force_screenshot) {
    LlmContext ctx;
    ctx.transcript   = transcript;
    ctx.window_title = active_window_title();

    const bool want_vis = force_screenshot || needs_screenshot(transcript);

    if (want_vis && gemini_) {
        const auto t0 = std::chrono::steady_clock::now();
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ctx.screenshot_b64 = capture::capture_foreground_jpeg();
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        if (ctx.screenshot_b64.empty()) {
            if (g_debug) std::fprintf(stderr, "[capture] screenshot failed, sending text-only\n");
        } else {
            if (g_debug) std::printf("[capture] %.0f ms, %zu b64 chars\n", ms,
                        ctx.screenshot_b64.size());
        }
    }

    ToolCall tc;
    if (gemini_) {
        const auto t0 = std::chrono::steady_clock::now();
        tc = gemini_->complete(ctx);
        const auto t1 = std::chrono::steady_clock::now();
        if (g_debug) std::printf("[llm:%s] %.0f ms -> %s(%s)\n", gemini_->name(),
                    std::chrono::duration<double, std::milli>(t1 - t0).count(),
                    tc.valid ? tc.name.c_str() : "(none)", tc.arg.c_str());
    }
    if (!tc.valid && groq_) {
        ctx.screenshot_b64.clear();
        const auto t0 = std::chrono::steady_clock::now();
        tc = groq_->complete(ctx);
        const auto t1 = std::chrono::steady_clock::now();
        if (g_debug) std::printf("[llm:%s] %.0f ms -> %s(%s)\n", groq_->name(),
                    std::chrono::duration<double, std::milli>(t1 - t0).count(),
                    tc.valid ? tc.name.c_str() : "(none)", tc.arg.c_str());
    }
    if (!tc.valid) return {};
    return tool_to_action(tc);
}

action::Action tool_to_action(const ToolCall& tc) {
    using K = action::ActionKind;
    static const struct { const char* n; K k; } kMap[] = {
        {"speak",           K::Speak},
        {"open_app",        K::LaunchApp},
        {"close_app",       K::CloseApp},
        {"web_search",      K::WebSearch},
        {"type_text",       K::TypeText},
        {"focus_window",    K::FocusWindow},
        {"minimize_window", K::MinimizeWindow},
        {"minimize_all",    K::MinimizeAll},
        {"snap_left",       K::SnapLeft},
        {"snap_right",      K::SnapRight},
        {"snap_fullscreen", K::SnapFullscreen},
        {"focus_only",      K::FocusOnly},
        {"media_play_pause",K::MediaPlayPause},
        {"media_next",      K::MediaNext},
        {"media_prev",      K::MediaPrev},
        {"volume_up",       K::VolumeUp},
        {"volume_down",     K::VolumeDown},
        {"set_volume",      K::SetVolume},
        {"mute",            K::Mute},
        {"copy",            K::Copy},
        {"paste",           K::Paste},
        {"undo",            K::Undo},
        {"new_tab",         K::NewTab},
        {"close_tab",       K::CloseTab},
    };
    for (const auto& m : kMap) {
        if (tc.name == m.n) return {m.k, tc.arg};
    }
    return {};
}

}  // namespace pilot::llm
