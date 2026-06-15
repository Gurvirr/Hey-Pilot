#pragma once
#include <memory>
#include <string>
#include "llm/llm_backend.hpp"

namespace pilot::llm {

class GeminiBackend : public ILlmBackend {
public:
    explicit GeminiBackend(std::string api_key) : api_key_(std::move(api_key)) {}
    ToolCall complete(const LlmContext& ctx) override;
    const char* name() const override { return "gemini-2.5-flash"; }
private:
    std::string api_key_;
};

}  // namespace pilot::llm
