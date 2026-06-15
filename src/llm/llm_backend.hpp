#pragma once

#include <string>

namespace pilot::llm {

// A structured tool call returned by the LLM.
// Maps directly to pilot::action::Action.
struct ToolCall {
    std::string name;   // e.g. "open_app", "web_search", "type_text"
    std::string arg;    // the argument value
    bool valid = false;
};

// Context supplied to the LLM with each request.
struct LlmContext {
    std::string transcript;       // what the user said
    std::string window_title;     // active window title (always present)
    std::string screenshot_b64;   // base64 JPEG, empty if not requested
};

class ILlmBackend {
public:
    virtual ~ILlmBackend() = default;
    // Send a request and return a parsed tool call. Returns invalid ToolCall on error.
    virtual ToolCall complete(const LlmContext& ctx) = 0;
    virtual const char* name() const = 0;
};

}  // namespace pilot::llm
