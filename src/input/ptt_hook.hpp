#pragma once

#include <memory>

namespace pilot::input {

// Global hold-to-talk hotkey using a low-level Windows keyboard hook
// (WH_KEYBOARD_LL). Hooking is global by necessity (Pilot need not be focused),
// but this implementation ONLY compares each event's virtual-key code against
// the configured PTT key. It does not log, store, or transmit any keystrokes.
//
// Virtual-key codes: e.g. 0x77 = F8, 0xA3 = Right Ctrl. See MSDN VK_* list.
class PttHook {
public:
    explicit PttHook(int vk_code);
    ~PttHook();

    PttHook(const PttHook&) = delete;
    PttHook& operator=(const PttHook&) = delete;

    bool start();              // install hook on a dedicated message-pump thread
    void stop();               // uninstall and join
    bool is_active() const;    // true while the PTT key is held down
    int vk() const;

private:
    void run();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace pilot::input
