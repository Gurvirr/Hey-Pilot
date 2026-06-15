#include "llm/gemini_backend.hpp"

#include <cstdio>
#include <string>

#include "llm/json_util.hpp"
#include "llm/winhttp_post.hpp"

namespace pilot::llm {
namespace {

constexpr const char* kSystem = R"(
You are Pilot, a voice-controlled desktop assistant.
The user's command could not be matched locally. Respond with EXACTLY one JSON
object and nothing else, using this schema:
{"tool":"<tool_name>","arg":"<argument>"}

Available tools:
- open_app        arg = app name to launch
- web_search      arg = search query
- type_text       arg = text to type into the active window
- focus_window    arg = window/app name to focus
- minimize_window arg = window/app name to minimize
- media_play_pause arg = ""
- media_next      arg = ""
- media_prev      arg = ""
- volume_up       arg = ""
- volume_down     arg = ""
- mute            arg = ""
- minimize_all    arg = ""
- none            arg = ""

Rules:
- Responses are SPOKEN aloud, so be extremely brief. When using type_text to
  answer/describe/summarize, use ONE short sentence (max ~20 words). Never write
  paragraphs or lists.
- If a screenshot is provided and the user asks about the screen, describe it in
  one short sentence via type_text.
- For things that need a web lookup, use web_search.
- Respond ONLY with valid JSON. No explanation, no markdown, no code blocks.
)";

std::string build_body(const LlmContext& ctx) {
    namespace j = json;
    std::string parts = "{\"text\":\"" +
        j::esc("Active window: " + ctx.window_title + "\nUser said: " + ctx.transcript) + "\"}";

    if (!ctx.screenshot_b64.empty()) {
        parts += ",{\"inline_data\":{\"mime_type\":\"image/jpeg\",\"data\":\""
              + ctx.screenshot_b64 + "\"}}";
    }

    return std::string(R"({"system_instruction":{"parts":[{"text":")") +
           j::esc(kSystem) + R"("}]},"contents":[{"role":"user","parts":[)" +
           parts + R"(]}],"generationConfig":{"temperature":0,"maxOutputTokens":512}})";
}

}  // namespace

ToolCall GeminiBackend::complete(const LlmContext& ctx) {
    const std::string path =
        "/v1beta/models/gemini-2.5-flash:generateContent?key=" + api_key_;
    std::string body = build_body(ctx);

    std::string resp;
    try {
        resp = https_post(L"generativelanguage.googleapis.com",
                          std::wstring(path.begin(), path.end()),
                          body);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[gemini] request failed: %s\n", e.what());
        return {};
    }

    // Extract the text content from Gemini's response.
    // Shape: {"candidates":[{"content":{"parts":[{"text":"..."}]}}]}
    const std::string text = json::str(resp, "text");
    if (text.empty()) {
        std::fprintf(stderr, "[gemini] empty text in response\n");
        return {};
    }

    // Parse the JSON tool call the model returned.
    const std::string obj = json::object(text);
    if (obj.empty()) {
        std::fprintf(stderr, "[gemini] no JSON object in: %s\n", text.c_str());
        return {};
    }

    ToolCall tc;
    tc.name  = json::str(obj, "tool");
    tc.arg   = json::str(obj, "arg");
    tc.valid = !tc.name.empty() && tc.name != "none";
    return tc;
}

}  // namespace pilot::llm
