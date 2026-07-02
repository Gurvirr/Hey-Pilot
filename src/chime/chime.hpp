#pragma once
// Subtle, modern UI chimes for wake and command-done events.
// Uses exponential-decay envelopes for a soft "tap" quality rather than
// the harsh sustained tones of classic beeps.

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

constexpr int kSR = 44100;

// A single "tap" tone: 3ms linear attack, exponential decay.
// Sounds like a soft piano key or a modern notification.
inline std::vector<int16_t> tap(float hz, int ms, float amp = 0.15f) {
    const int n = kSR * ms / 1000;
    const int attack_samps = kSR * 3 / 1000;  // 3ms attack
    std::vector<int16_t> buf(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        float env;
        if (i < attack_samps) {
            env = static_cast<float>(i) / static_cast<float>(attack_samps);
        } else {
            const float t = static_cast<float>(i - attack_samps) /
                            static_cast<float>(n - attack_samps);
            env = std::exp(-5.0f * t);
        }
        const float s = amp * env *
            std::sin(2.0f * 3.14159265f * hz * static_cast<float>(i) / kSR);
        buf[static_cast<std::size_t>(i)] = static_cast<int16_t>(s * 32767.0f);
    }
    return buf;
}

// Silent gap between notes.
inline std::vector<int16_t> gap(int ms) {
    return std::vector<int16_t>(static_cast<std::size_t>(kSR * ms / 1000), 0);
}

inline std::vector<int16_t> concat(std::vector<int16_t> a,
                                    const std::vector<int16_t>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

inline void play_async(std::vector<int16_t> pcm) {
    std::thread([pcm = std::move(pcm)]() {
        WAVEFORMATEX wfx{};
        wfx.wFormatTag      = WAVE_FORMAT_PCM;
        wfx.nChannels       = 1;
        wfx.nSamplesPerSec  = kSR;
        wfx.wBitsPerSample  = 16;
        wfx.nBlockAlign     = 2;
        wfx.nAvgBytesPerSec = kSR * 2;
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

// Wake: two soft ascending taps — like a gentle "ready" signal.
// E5 (659Hz) → G5 (784Hz), very short, quiet.
inline void play_wake() {
    auto pcm = concat(tap(659.0f, 55, 0.13f),
               concat(gap(18),
                      tap(784.0f, 70, 0.11f)));
    play_async(std::move(pcm));
}

// Done: single soft descending tap — like a satisfying "completed" click.
// G5 (784Hz) → E5 (659Hz), even shorter and quieter.
inline void play_done() {
    auto pcm = concat(tap(784.0f, 40, 0.10f),
               concat(gap(15),
                      tap(523.0f, 55, 0.08f)));
    play_async(std::move(pcm));
}

}  // namespace pilot::chime
