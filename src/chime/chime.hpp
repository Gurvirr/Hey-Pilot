#pragma once
// Short audio chimes for wake and command-done events.
// Pure sine wave synthesis via WinMM waveOut — no external files or libs.

#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

namespace pilot::chime {

namespace {

// Generate a sine wave tone, with a short linear fade-in and fade-out to
// avoid clicks.
inline std::vector<int16_t> tone(float hz, int ms, int sample_rate = 22050,
                                  float amplitude = 0.25f) {
    const int n = sample_rate * ms / 1000;
    const int fade = (std::min)(n / 4, sample_rate * 15 / 1000);
    std::vector<int16_t> buf(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        float env = 1.0f;
        if (i < fade)     env = static_cast<float>(i) / fade;
        if (i > n - fade) env = static_cast<float>(n - i) / fade;
        float s = amplitude * env *
                  std::sin(2.0f * 3.14159265f * hz * static_cast<float>(i) / sample_rate);
        buf[static_cast<std::size_t>(i)] = static_cast<int16_t>(s * 32767.0f);
    }
    return buf;
}

// Concatenate two PCM buffers.
inline std::vector<int16_t> concat(std::vector<int16_t> a, const std::vector<int16_t>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// Play a PCM buffer synchronously via waveOut. Fire-and-forget: spawns a
// detached thread so the caller never blocks.
inline void play_async(std::vector<int16_t> pcm, int sample_rate = 22050) {
    std::thread([pcm = std::move(pcm), sample_rate]() {
        WAVEFORMATEX wfx{};
        wfx.wFormatTag      = WAVE_FORMAT_PCM;
        wfx.nChannels       = 1;
        wfx.nSamplesPerSec  = static_cast<DWORD>(sample_rate);
        wfx.wBitsPerSample  = 16;
        wfx.nBlockAlign     = 2;
        wfx.nAvgBytesPerSec = static_cast<DWORD>(sample_rate * 2);

        HWAVEOUT hwo = nullptr;
        if (waveOutOpen(&hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
            return;

        WAVEHDR hdr{};
        hdr.lpData         = reinterpret_cast<LPSTR>(const_cast<int16_t*>(pcm.data()));
        hdr.dwBufferLength = static_cast<DWORD>(pcm.size() * sizeof(int16_t));
        waveOutPrepareHeader(hwo, &hdr, sizeof(hdr));
        waveOutWrite(hwo, &hdr, sizeof(hdr));
        while (!(hdr.dwFlags & WHDR_DONE)) Sleep(5);
        waveOutUnprepareHeader(hwo, &hdr, sizeof(hdr));
        waveOutClose(hwo);
    }).detach();
}

}  // namespace

// Rising two-note chime: Pilot is armed and listening.
inline void play_wake() {
    play_async(concat(tone(880.0f, 70), tone(1047.0f, 90)));
}

// Soft falling note: command executed / window closed.
inline void play_done() {
    play_async(concat(tone(660.0f, 60), tone(523.0f, 80)));
}

}  // namespace pilot::chime
