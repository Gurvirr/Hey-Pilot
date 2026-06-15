#include "action/os_driver.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>
#include <shellapi.h>

namespace pilot::action {
namespace {

std::wstring to_wide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// Tap a virtual key (down + up).
void tap_vk(WORD vk, int times = 1) {
    for (int i = 0; i < times; ++i) {
        INPUT in[2] = {};
        in[0].type = INPUT_KEYBOARD;
        in[0].ki.wVk = vk;
        in[1].type = INPUT_KEYBOARD;
        in[1].ki.wVk = vk;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
    }
}

// Inject text reliably via the clipboard + Ctrl+V (synthetic keystrokes get
// mangled by some apps). Saves and restores the previous clipboard text.
bool paste_text(const std::wstring& text) {
    if (!OpenClipboard(nullptr)) return false;

    std::wstring saved;
    if (HANDLE h_old = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h_old))) {
            saved = p;
            GlobalUnlock(h_old);
        }
    }

    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h_mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!h_mem) { CloseClipboard(); return false; }
    std::memcpy(GlobalLock(h_mem), text.c_str(), bytes);
    GlobalUnlock(h_mem);
    SetClipboardData(CF_UNICODETEXT, h_mem);  // system takes ownership
    CloseClipboard();

    // Ctrl+V
    INPUT in[4] = {};
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_CONTROL;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = 'V';
    in[2].type = INPUT_KEYBOARD; in[2].ki.wVk = 'V';         in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].type = INPUT_KEYBOARD; in[3].ki.wVk = VK_CONTROL;  in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));

    // Let the paste land, then restore the previous clipboard text.
    Sleep(120);
    if (!saved.empty() && OpenClipboard(nullptr)) {
        EmptyClipboard();
        const std::size_t sb = (saved.size() + 1) * sizeof(wchar_t);
        if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, sb)) {
            std::memcpy(GlobalLock(h), saved.c_str(), sb);
            GlobalUnlock(h);
            SetClipboardData(CF_UNICODETEXT, h);
        }
        CloseClipboard();
    }
    return true;
}

// Win + <key> chord (e.g. Win+M to minimize all).
void win_chord(WORD vk) {
    INPUT in[4] = {};
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_LWIN;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = vk;
    in[2].type = INPUT_KEYBOARD; in[2].ki.wVk = vk;     in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].type = INPUT_KEYBOARD; in[3].ki.wVk = VK_LWIN; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

std::string url_encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

bool shell_open(const std::wstring& target) {
    HINSTANCE r = ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr,
                                SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

std::string lower_ascii(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Map common spoken app names to launch targets (App Paths keys or URI schemes).
std::wstring app_alias(const std::string& name) {
    static const std::pair<const char*, const wchar_t*> kAliases[] = {
        {"spotify", L"spotify:"},        {"chrome", L"chrome"},
        {"google chrome", L"chrome"},    {"edge", L"msedge"},
        {"microsoft edge", L"msedge"},   {"firefox", L"firefox"},
        {"vscode", L"code"},             {"vs code", L"code"},
        {"visual studio code", L"code"}, {"calculator", L"calc"},
        {"file explorer", L"explorer"},  {"explorer", L"explorer"},
        {"terminal", L"wt"},             {"command prompt", L"cmd"},
        {"task manager", L"taskmgr"},    {"settings", L"ms-settings:"},
        {"paint", L"mspaint"},           {"word", L"winword"},
        {"excel", L"excel"},             {"powerpoint", L"powerpnt"},
        {"steam", L"steam:"},            {"discord", L"discord:"},
        {"obsidian", L"obsidian:"},      {"photoshop", L"photoshop"},
    };
    const std::string key = lower_ascii(name);
    for (const auto& [k, v] : kAliases) {
        if (key == k) return v;
    }
    return L"";
}

bool launch_app(const std::string& name) {
    if (std::wstring alias = app_alias(name); !alias.empty()) {
        if (shell_open(alias)) return true;
    }
    const std::wstring w = to_wide(name);
    if (shell_open(w)) return true;            // on PATH / App Paths
    if (shell_open(w + L".exe")) return true;  // bare executable name
    return false;
}

std::wstring proc_base_name(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t buf[MAX_PATH];
    DWORD sz = MAX_PATH;
    std::wstring name;
    if (QueryFullProcessImageNameW(h, 0, buf, &sz)) {
        std::wstring full(buf, sz);
        std::size_t slash = full.find_last_of(L"\\/");
        name = (slash == std::wstring::npos) ? full : full.substr(slash + 1);
        // strip trailing .exe
        if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0)
            name = name.substr(0, name.size() - 4);
    }
    CloseHandle(h);
    return name;
}

// EnumWindows context for focus-by-title-or-process.
struct FocusCtx {
    std::wstring needle;  // lowercased
    HWND match = nullptr;
};

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(::towlower(c));
    return s;
}

BOOL CALLBACK focus_enum(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<FocusCtx*>(lp);
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;  // skip tool/owned windows

    wchar_t title[512];
    int n = GetWindowTextW(hwnd, title, 512);
    std::wstring t = (n > 0) ? lower(std::wstring(title, static_cast<std::size_t>(n))) : L"";

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring proc = lower(proc_base_name(pid));

    if ((!t.empty() && t.find(ctx->needle) != std::wstring::npos) ||
        (!proc.empty() && proc.find(ctx->needle) != std::wstring::npos)) {
        ctx->match = hwnd;
        return FALSE;  // stop
    }
    return TRUE;
}

HWND find_window(const std::string& needle_utf8) {
    FocusCtx ctx;
    ctx.needle = lower(to_wide(needle_utf8));
    EnumWindows(&focus_enum, reinterpret_cast<LPARAM>(&ctx));
    return ctx.match;
}

bool focus_window(const std::string& title) {
    HWND hwnd = find_window(title);
    if (!hwnd) return false;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    AllowSetForegroundWindow(ASFW_ANY);
    return SetForegroundWindow(hwnd) != 0;
}

bool minimize_window(const std::string& title) {
    HWND hwnd = find_window(title);
    if (!hwnd) return false;
    ShowWindow(hwnd, SW_MINIMIZE);
    return true;
}

}  // namespace

bool OsDriver::execute(const Action& a) {
    switch (a.kind) {
        case ActionKind::MediaPlayPause: tap_vk(VK_MEDIA_PLAY_PAUSE); return true;
        case ActionKind::MediaNext:      tap_vk(VK_MEDIA_NEXT_TRACK); return true;
        case ActionKind::MediaPrev:      tap_vk(VK_MEDIA_PREV_TRACK); return true;
        case ActionKind::VolumeUp:       tap_vk(VK_VOLUME_UP, 5); return true;
        case ActionKind::VolumeDown:     tap_vk(VK_VOLUME_DOWN, 5); return true;
        case ActionKind::Mute:           tap_vk(VK_VOLUME_MUTE); return true;
        case ActionKind::MinimizeAll:    win_chord('M'); return true;
        case ActionKind::MinimizeWindow: return minimize_window(a.arg);
        case ActionKind::LaunchApp:      return launch_app(a.arg);
        case ActionKind::WebSearch:
            return shell_open(to_wide("https://www.google.com/search?q=" + url_encode(a.arg)));
        case ActionKind::TypeText:       return paste_text(to_wide(a.arg));
        case ActionKind::FocusWindow:    return focus_window(a.arg);
        case ActionKind::None:           return false;
    }
    return false;
}

}  // namespace pilot::action
