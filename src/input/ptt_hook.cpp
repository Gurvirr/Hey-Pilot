#include "input/ptt_hook.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include <windows.h>

namespace pilot::input {

namespace {
// Shared state owned by the process-global low-level keyboard hook. Kept at
// file scope so the C callback never needs access to PttHook internals.
std::atomic<int> g_ptt_vk{-1};
std::atomic<bool> g_ptt_active{false};

LRESULT CALLBACK LowLevelKeyboardProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        // Inspect ONLY the key code to match the configured PTT key.
        if (static_cast<int>(kb->vkCode) == g_ptt_vk.load(std::memory_order_relaxed)) {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                g_ptt_active.store(true, std::memory_order_relaxed);
            } else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
                g_ptt_active.store(false, std::memory_order_relaxed);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}
}  // namespace

struct PttHook::Impl {
    int vk = 0;
    std::atomic<bool> running{false};
    std::atomic<bool> ready{false};
    std::atomic<bool> failed{false};
    std::thread thread;
    HHOOK hook = nullptr;
    DWORD thread_id = 0;
};

PttHook::PttHook(int vk_code) : impl_(std::make_unique<Impl>()) {
    impl_->vk = vk_code;
}

PttHook::~PttHook() { stop(); }

bool PttHook::start() {
    if (impl_->running.exchange(true)) return false;
    g_ptt_vk.store(impl_->vk, std::memory_order_relaxed);
    g_ptt_active.store(false, std::memory_order_relaxed);
    impl_->thread = std::thread(&PttHook::run, this);
    for (int i = 0; i < 200 && !impl_->ready.load() && !impl_->failed.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return impl_->ready.load();
}

void PttHook::stop() {
    if (!impl_->running.exchange(false)) {
        if (impl_->thread.joinable()) impl_->thread.join();
        return;
    }
    if (impl_->thread_id != 0) {
        PostThreadMessageW(impl_->thread_id, WM_QUIT, 0, 0);
    }
    if (impl_->thread.joinable()) impl_->thread.join();
}

void PttHook::run() {
    impl_->thread_id = GetCurrentThreadId();
    impl_->hook = SetWindowsHookExW(WH_KEYBOARD_LL, &LowLevelKeyboardProc,
                                    GetModuleHandleW(nullptr), 0);
    if (!impl_->hook) {
        std::fprintf(stderr, "[ptt] SetWindowsHookEx failed (err=%lu)\n",
                     GetLastError());
        impl_->failed.store(true);
        impl_->running.store(false);
        return;
    }
    impl_->ready.store(true);

    MSG msg;
    while (impl_->running.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    UnhookWindowsHookEx(impl_->hook);
    impl_->hook = nullptr;
}

bool PttHook::is_active() const {
    return g_ptt_active.load(std::memory_order_relaxed);
}

int PttHook::vk() const { return impl_->vk; }

}  // namespace pilot::input
