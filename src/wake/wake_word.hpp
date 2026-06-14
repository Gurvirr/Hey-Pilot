#pragma once

#include <string>

#include "core/audio_frame.hpp"

namespace pilot::wake {

// A wake-word / keyword trigger.
struct WakeEvent {
    std::string keyword;  // the phrase that fired, e.g. "PILOT"
};

// Backend-agnostic streaming wake-word detector. Audio is pushed one
// fixed-size frame at a time; process() returns true on the frame that
// completes a wake-word detection and fills `out`.
class IWakeWord {
public:
    virtual ~IWakeWord() = default;

    // Feed one 16 kHz mono frame. Returns true if a wake word fired.
    virtual bool process(const core::AudioFrame& frame, WakeEvent& out) = 0;

    // Clear detector state (e.g. after handling a trigger).
    virtual void reset() = 0;
};

}  // namespace pilot::wake
