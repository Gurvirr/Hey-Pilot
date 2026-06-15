#pragma once
// On-demand screen capture: foreground window -> JPEG bytes -> base64 string.
// Uses GDI (BitBlt) + WIC (IWICImagingFactory) for JPEG encoding.
// No new dependencies — both are in-box on Windows 10+.

#include <string>
#include <vector>
#include <cstdint>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#include <wrl/client.h>

namespace pilot::capture {

// Base64-encode raw bytes.
inline std::string base64(const std::vector<std::uint8_t>& data) {
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const uint32_t b = (data[i] << 16) |
                           (i + 1 < data.size() ? data[i+1] << 8  : 0) |
                           (i + 2 < data.size() ? data[i+2]       : 0);
        out += b64[(b >> 18) & 0x3F];
        out += b64[(b >> 12) & 0x3F];
        out += (i + 1 < data.size()) ? b64[(b >> 6) & 0x3F] : '=';
        out += (i + 2 < data.size()) ? b64[b & 0x3F]        : '=';
    }
    return out;
}

// Capture the foreground window (or full screen if no window) at reduced
// resolution (max 1280px wide) and return as base64 JPEG. Returns "" on error.
inline std::string capture_foreground_jpeg() {
    using Microsoft::WRL::ComPtr;

    // Find the foreground window's screen rect.
    HWND hwnd = GetForegroundWindow();
    RECT rc{};
    if (!hwnd || !GetWindowRect(hwnd, &rc)) {
        // Fall back to entire primary monitor.
        rc = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return "";

    // Scale down to max 1024 wide (smaller = faster upload + vision processing).
    const int max_w = 1024;
    const int sw = (w > max_w) ? max_w : w;
    const int sh = (w > max_w) ? (h * max_w / w) : h;

    // GDI capture.
    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc    = CreateCompatibleDC(screen_dc);
    HBITMAP bmp   = CreateCompatibleBitmap(screen_dc, sw, sh);
    HGDIOBJ old   = SelectObject(mem_dc, bmp);
    SetStretchBltMode(mem_dc, HALFTONE);
    StretchBlt(mem_dc, 0, 0, sw, sh, screen_dc, rc.left, rc.top, w, h, SRCCOPY);
    SelectObject(mem_dc, old);

    // Get raw pixels (BGRA).
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(bih);
    bih.biWidth = sw; bih.biHeight = -sh;  // top-down
    bih.biPlanes = 1; bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    std::vector<uint8_t> pixels(static_cast<std::size_t>(sw * sh * 4));
    GetDIBits(mem_dc, bmp, 0, sh, pixels.data(),
              reinterpret_cast<BITMAPINFO*>(&bih), DIB_RGB_COLORS);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);

    // Encode to JPEG via WIC. COM must already be initialized on this thread.
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic)))) {
        // COM not initialized or WIC unavailable — return empty (text-only fallback).
        return "";
    }

    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return "";

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))) return "";
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return "";

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&frame, &props))) return "";

    // Set JPEG quality ~75 (good enough for vision, small payload).
    PROPBAG2 pb{}; pb.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT v{}; v.vt = VT_R4; v.fltVal = 0.55f;
    props->Write(1, &pb, &v);
    if (FAILED(frame->Initialize(props.Get()))) return "";

    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetSize(sw, sh))) return "";
    if (FAILED(frame->SetPixelFormat(&fmt))) return "";

    // WIC expects BGRA stride = sw*4 (already what we have).
    if (FAILED(frame->WritePixels(sh, sw * 4, (UINT)pixels.size(), pixels.data()))) return "";
    if (FAILED(frame->Commit())) return "";
    if (FAILED(encoder->Commit())) return "";

    // Read the stream contents.
    HGLOBAL hg = nullptr;
    GetHGlobalFromStream(stream.Get(), &hg);
    const auto* ptr = static_cast<const uint8_t*>(GlobalLock(hg));
    const std::size_t size = GlobalSize(hg);
    std::vector<uint8_t> jpeg(ptr, ptr + size);
    GlobalUnlock(hg);

    return base64(jpeg);
}

}  // namespace pilot::capture
