#pragma once
// Minimal synchronous HTTPS POST via WinHTTP. No external dependencies.

#include <string>
#include <stdexcept>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

namespace pilot::llm {

// POST body_utf8 to https://host/path with bearer auth token (or empty).
// Returns the response body as UTF-8. Throws std::runtime_error on failure.
inline std::string https_post(const std::wstring& host, const std::wstring& path,
                              const std::string& body_utf8,
                              const std::string& auth_header = "") {
    auto widen = [](const std::string& s) {
        if (s.empty()) return std::wstring{};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(n, 0);
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
        return w;
    };

    HINTERNET session = WinHttpOpen(L"pilot/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) throw std::runtime_error("WinHttpOpen failed");

    struct Guard { HINTERNET h; ~Guard() { if (h) WinHttpCloseHandle(h); } };
    Guard gs{session};

    HINTERNET conn = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!conn) throw std::runtime_error("WinHttpConnect failed");
    Guard gc{conn};

    HINTERNET req = WinHttpOpenRequest(conn, L"POST", path.c_str(),
                                       nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       WINHTTP_FLAG_SECURE);
    if (!req) throw std::runtime_error("WinHttpOpenRequest failed");
    Guard gr{req};

    // Set a 30s timeout
    int to = 30000;
    WinHttpSetOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &to, sizeof(to));
    WinHttpSetOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &to, sizeof(to));

    std::wstring headers = L"Content-Type: application/json\r\n";
    if (!auth_header.empty()) headers += widen(auth_header) + L"\r\n";

    if (!WinHttpSendRequest(req, headers.c_str(), (DWORD)-1L,
                            (LPVOID)body_utf8.data(), (DWORD)body_utf8.size(),
                            (DWORD)body_utf8.size(), 0)) {
        throw std::runtime_error("WinHttpSendRequest failed");
    }
    if (!WinHttpReceiveResponse(req, nullptr))
        throw std::runtime_error("WinHttpReceiveResponse failed");

    std::string response;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
        std::string chunk(avail, '\0');
        DWORD read = 0;
        WinHttpReadData(req, chunk.data(), avail, &read);
        response.append(chunk.data(), read);
    }
    return response;
}

}  // namespace pilot::llm
