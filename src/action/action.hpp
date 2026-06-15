#pragma once

#include <string>

namespace pilot::action {

enum class ActionKind {
    None,
    MediaPlayPause,
    MediaNext,
    MediaPrev,
    VolumeUp,
    VolumeDown,
    Mute,
    LaunchApp,
    WebSearch,
    TypeText,
    FocusWindow,
    MinimizeAll,
    MinimizeWindow,
};

// A resolved command ready for native execution. `arg` carries the parameter
// for parameterized actions (app name, search query, text, window title).
struct Action {
    ActionKind kind = ActionKind::None;
    std::string arg;
};

inline const char* to_string(ActionKind k) {
    switch (k) {
        case ActionKind::MediaPlayPause: return "MediaPlayPause";
        case ActionKind::MediaNext:      return "MediaNext";
        case ActionKind::MediaPrev:      return "MediaPrev";
        case ActionKind::VolumeUp:       return "VolumeUp";
        case ActionKind::VolumeDown:     return "VolumeDown";
        case ActionKind::Mute:           return "Mute";
        case ActionKind::LaunchApp:      return "LaunchApp";
        case ActionKind::WebSearch:      return "WebSearch";
        case ActionKind::TypeText:       return "TypeText";
        case ActionKind::FocusWindow:    return "FocusWindow";
        case ActionKind::MinimizeAll:    return "MinimizeAll";
        case ActionKind::MinimizeWindow: return "MinimizeWindow";
        case ActionKind::None:           return "None";
    }
    return "None";
}

}  // namespace pilot::action
