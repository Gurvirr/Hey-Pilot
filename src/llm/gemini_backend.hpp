#pragma once
#include <memory>
#include <string>
#include "llm/llm_backend.hpp"

namespace pilot::llm {

class GeminiBackend : public ILlmBackend {
public:
    explicit GeminiBackend(std::string api_key, std::string model = "gemini-2.5-flash-lite")
        : api_key_(std::move(api_key)), model_(std::move(model)) {}
    ToolCall complete(const LlmContext& ctx) override;
    const char* name() const override { return model_.c_str(); }
private:
    std::string api_key_;
    std::string model_;
};

}  // namespace pilot::llm
