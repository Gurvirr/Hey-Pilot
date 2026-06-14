#pragma once

#include <string>

#include "action/action.hpp"

namespace pilot::action {

// Maps a transcribed utterance to an Action using a local command dictionary:
// parameterized prefixes ("open X", "search for X", "type X", "focus X"),
// exact phrase matches, and bounded fuzzy matching for robustness to small
// transcription errors. Returns ActionKind::None when nothing matches (the
// caller may then escalate to the LLM, in a later milestone).
class Router {
public:
    Action route(const std::string& text) const;

    // Exposed for testing: normalize text (lowercase, trim, strip punctuation).
    static std::string normalize(const std::string& text);

    // Normalized text with any leading wake word ("pilot"/"hey pilot") removed.
    // Empty result means the utterance was only the wake word.
    static std::string command_after_wake(const std::string& text);
};

}  // namespace pilot::action
