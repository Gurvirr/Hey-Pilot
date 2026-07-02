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
- speak            arg = text to say aloud (for answers, descriptions, info)
- open_app         arg = app name
- web_search       arg = search query (only when you need live/external data)
- type_text        arg = text to type into active window
- focus_window     arg = window/app name
- minimize_window  arg = window/app name
- snap_left        arg = ""
- snap_right       arg = ""
- snap_fullscreen  arg = ""
- focus_only       arg = app to keep visible (minimizes all others)
- media_play_pause arg = ""
- media_next       arg = ""
- media_prev       arg = ""
- volume_up        arg = ""
- volume_down      arg = ""
- set_volume       arg = 0-100
- mute             arg = ""
- minimize_all     arg = ""
- copy             arg = ""
- paste            arg = ""
- undo             arg = ""
- new_tab          arg = ""
- close_tab        arg = ""
- none             arg = ""

Rules:
- You are a command executor, not a conversational assistant. Never introduce
  yourself, make small talk, or respond to statements that aren't commands.
- If the input is not a clear actionable request, return {"tool":"none","arg":""}.
- For answers, facts, descriptions: use speak with ONE short sentence (max 20 words).
- Use web_search only for live data you genuinely cannot answer directly.
- Respond ONLY with valid JSON. No markdown, no code blocks.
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
        "/v1beta/models/" + model_ + ":generateContent?key=" + api_key_;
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
    // The model may also return finishReason=SAFETY or empty candidates.
    std::string text = json::str(resp, "text");
    if (text.empty()) {
        // Try to find any JSON object in the response that has tool+arg keys.
        std::size_t pos = 0;
        while (pos < resp.size()) {
            const std::string obj = json::object(resp, pos);
            if (obj.empty()) break;
            if (obj.find("\"tool\"") != std::string::npos) {
                ToolCall tc;
                tc.name  = json::str(obj, "tool");
                tc.arg   = json::str(obj, "arg");
                tc.valid = !tc.name.empty() && tc.name != "none";
                if (tc.valid) return tc;
            }
            pos = resp.find('{', pos + 1);
            if (pos == std::string::npos) break;
        }
        // Log the first 300 chars of the response to help diagnose API errors.
        const std::string preview = resp.size() > 300 ? resp.substr(0, 300) + "..." : resp;
        std::fprintf(stderr, "[gemini] no usable response: %.300s\n", preview.c_str());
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
