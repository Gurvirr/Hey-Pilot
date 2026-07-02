#pragma once
#include <memory>
#include <string>
#include "action/action.hpp"
#include "llm/llm_backend.hpp"

namespace pilot::llm {

// Set to true to enable verbose diagnostic output.
extern bool g_debug;

// Routes an unmatched transcript to the best available LLM backend.
// Builds LlmContext (window title + optional screenshot) and maps the
// returned ToolCall back to an Action.
class Orchestrator {
public:
    // Both backends are optional (null = skip). Gemini used first (has vision);
    // Groq is the text-only fallback.
    Orchestrator(std::unique_ptr<ILlmBackend> gemini,
                 std::unique_ptr<ILlmBackend> groq)
        : gemini_(std::move(gemini)), groq_(std::move(groq)) {}

    // Returns ActionKind::None if no backend available or both fail.
    action::Action run(const std::string& transcript, bool want_screenshot = false);

    bool has_backend() const { return gemini_ || groq_; }

private:
    std::unique_ptr<ILlmBackend> gemini_;
    std::unique_ptr<ILlmBackend> groq_;
};

// Map an LLM tool call name to an Action.
action::Action tool_to_action(const ToolCall& tc);

}  // namespace pilot::llm
