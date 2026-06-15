#pragma once
// Minimal JSON helpers: build request bodies and extract values from responses.
// Not a general parser — only what the LLM backends actually need.

#include <string>
#include <string_view>

namespace pilot::llm::json {

// Escape a string for embedding in JSON.
inline std::string esc(std::string_view s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n";  break;
            case '\r': o += "\\r";  break;
            case '\t': o += "\\t";  break;
            default:   o += c;
        }
    }
    return o;
}

// Extract the value of the first occurrence of "key": <value> where value is
// a JSON string. Returns "" if not found.
inline std::string str(std::string_view doc, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    auto pos = doc.find(needle);
    if (pos == std::string_view::npos) return "";
    pos += needle.size();
    // skip whitespace and colon
    while (pos < doc.size() && (doc[pos] == ' ' || doc[pos] == ':' || doc[pos] == '\n')) ++pos;
    if (pos >= doc.size() || doc[pos] != '"') return "";
    ++pos;  // skip opening quote
    std::string val;
    while (pos < doc.size() && doc[pos] != '"') {
        if (doc[pos] == '\\' && pos + 1 < doc.size()) {
            ++pos;
            switch (doc[pos]) {
                case '"': val += '"'; break;
                case '\\': val += '\\'; break;
                case 'n': val += '\n'; break;
                default: val += doc[pos];
            }
        } else {
            val += doc[pos];
        }
        ++pos;
    }
    return val;
}

// Find the first JSON object { ... } starting at or after pos (handles nesting).
inline std::string object(std::string_view doc, std::size_t start = 0) {
    auto beg = doc.find('{', start);
    if (beg == std::string_view::npos) return "";
    int depth = 0;
    bool in_str = false;
    for (std::size_t i = beg; i < doc.size(); ++i) {
        if (doc[i] == '"' && (i == 0 || doc[i-1] != '\\')) in_str = !in_str;
        if (in_str) continue;
        if (doc[i] == '{') ++depth;
        else if (doc[i] == '}') { if (--depth == 0) return std::string(doc.substr(beg, i - beg + 1)); }
    }
    return "";
}

}  // namespace pilot::llm::json
