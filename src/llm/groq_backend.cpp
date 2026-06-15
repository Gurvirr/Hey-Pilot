#include "llm/groq_backend.hpp"

#include <cstdio>
#include <string>

#include "llm/json_util.hpp"
#include "llm/winhttp_post.hpp"

namespace pilot::llm {
namespace {

constexpr const char* kSystem = R"(You are Pilot, a voice-controlled desktop assistant.
Respond with EXACTLY one JSON object:
{"tool":"<name>","arg":"<value>"}
Tools: open_app, web_search, type_text, focus_window, minimize_window,
media_play_pause, media_next, media_prev, volume_up, volume_down, mute,
minimize_all, none.
Responses are spoken aloud: when using type_text, keep it to ONE short sentence.
No explanation. Only JSON.)";

std::string build_body(const LlmContext& ctx) {
    namespace j = json;
    const std::string user_text =
        "Active window: " + ctx.window_title + "\nUser said: " + ctx.transcript;

    return R"({"model":"llama-3.3-70b-versatile","temperature":0,"max_tokens":100,)"
           R"("messages":[{"role":"system","content":")" + j::esc(kSystem) + R"("},)"
           R"({"role":"user","content":")" + j::esc(user_text) + R"("}]})";
}

}  // namespace

ToolCall GroqBackend::complete(const LlmContext& ctx) {
    std::string resp;
    try {
        resp = https_post(L"api.groq.com", L"/openai/v1/chat/completions",
                          build_body(ctx),
                          "Authorization: Bearer " + api_key_);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[groq] request failed: %s\n", e.what());
        return {};
    }

    // OpenAI shape: {"choices":[{"message":{"content":"..."}}]}
    // json::str finds first "content" key — skip the system message by looking
    // past the first occurrence (which is in the request echo, not present in
    // Groq's response) by just grabbing the last message content.
    const std::string text = json::str(resp, "content");
    if (text.empty()) {
        std::fprintf(stderr, "[groq] empty content in: %.200s\n", resp.c_str());
        return {};
    }

    const std::string obj = json::object(text);
    if (obj.empty()) {
        std::fprintf(stderr, "[groq] no JSON object in: %s\n", text.c_str());
        return {};
    }

    ToolCall tc;
    tc.name  = json::str(obj, "tool");
    tc.arg   = json::str(obj, "arg");
    tc.valid = !tc.name.empty() && tc.name != "none";
    return tc;
}

}  // namespace pilot::llm
