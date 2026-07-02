#pragma once

#include <string>

namespace pilot::action {

enum class ActionKind {
    None,
    // Media
    MediaPlayPause, MediaNext, MediaPrev,
    VolumeUp, VolumeDown, Mute, SetVolume,
    // Apps / windows
    LaunchApp, WebSearch, TypeText, Speak,
    FocusWindow, MinimizeAll, MinimizeWindow, CloseApp,
    // Tiling
    SnapLeft, SnapRight, SnapFullscreen, FocusOnly,
    // Shortcuts
    Copy, Paste, Undo, NewTab, CloseTab,
    // System
    LockScreen,
    // Dictation (handled in state machine, not OsDriver)
    StartDictation,
};

struct Action {
    ActionKind kind = ActionKind::None;
    std::string arg;  // volume level, window title, text, etc.
};

inline const char* to_string(ActionKind k) {
    switch (k) {
        case ActionKind::MediaPlayPause: return "MediaPlayPause";
        case ActionKind::MediaNext:      return "MediaNext";
        case ActionKind::MediaPrev:      return "MediaPrev";
        case ActionKind::VolumeUp:       return "VolumeUp";
        case ActionKind::VolumeDown:     return "VolumeDown";
        case ActionKind::Mute:           return "Mute";
        case ActionKind::SetVolume:      return "SetVolume";
        case ActionKind::LaunchApp:      return "LaunchApp";
        case ActionKind::WebSearch:      return "WebSearch";
        case ActionKind::TypeText:       return "TypeText";
        case ActionKind::Speak:          return "Speak";
        case ActionKind::FocusWindow:    return "FocusWindow";
        case ActionKind::MinimizeAll:    return "MinimizeAll";
        case ActionKind::MinimizeWindow: return "MinimizeWindow";
        case ActionKind::CloseApp:       return "CloseApp";
        case ActionKind::SnapLeft:       return "SnapLeft";
        case ActionKind::SnapRight:      return "SnapRight";
        case ActionKind::SnapFullscreen: return "SnapFullscreen";
        case ActionKind::FocusOnly:      return "FocusOnly";
        case ActionKind::Copy:           return "Copy";
        case ActionKind::Paste:          return "Paste";
        case ActionKind::Undo:           return "Undo";
        case ActionKind::NewTab:         return "NewTab";
        case ActionKind::CloseTab:       return "CloseTab";
        case ActionKind::LockScreen:     return "LockScreen";
        case ActionKind::StartDictation: return "StartDictation";
        case ActionKind::None:           return "None";
    }
    return "None";
}

}  // namespace pilot::action
