#include "audio/wasapi_capture.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <utility>

// Windows / WASAPI
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <avrt.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace pilot::audio {
namespace {

// ---- Minimal scope guard for non-COM resources -------------------------------
template <typename F>
class ScopeGuard {
public:
    explicit ScopeGuard(F f) : f_(std::move(f)) {}
    ~ScopeGuard() { if (active_) f_(); }
    void dismiss() { active_ = false; }
    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;

private:
    F f_;
    bool active_{true};
};

template <typename F>
ScopeGuard<F> make_guard(F f) { return ScopeGuard<F>(std::move(f)); }

// ---- Streaming linear resampler (device rate -> 16 kHz, mono) -----------------
//
// Fed one input (mono) sample at a time, in order, across buffer boundaries.
// Emits interpolated output samples via the supplied callback. Phase state is
// carried between calls so packet boundaries introduce no discontinuity.
class LinearResampler {
public:
    void set_ratio(double input_samples_per_output) { step_ = input_samples_per_output; }

    template <typename Emit>
    void push(float cur, Emit&& emit) {
        if (!primed_) {
            prev_ = cur;
            primed_ = true;
            return;  // need two samples to span an interval
        }
        // Emit every output sample whose position falls in the interval
        // [prev_ (pos 0), cur (pos 1)). pos_ advances by step_ per output.
        while (pos_ < 1.0) {
            const float frac = static_cast<float>(pos_);
            emit(prev_ + (cur - prev_) * frac);
            pos_ += step_;
        }
        pos_ -= 1.0;  // shift origin to cur for the next interval
        prev_ = cur;
    }

private:
    double step_{1.0};
    double pos_{0.0};
    float prev_{0.0f};
    bool primed_{false};
};

}  // namespace

WasapiCapture::~WasapiCapture() { stop(); }

bool WasapiCapture::start() {
    if (running_.exchange(true)) {
        return false;  // already running
    }
    ready_.store(false);
    failed_.store(false);
    thread_ = std::thread(&WasapiCapture::run, this);

    // Wait up to ~1s for initialization to resolve.
    for (int i = 0; i < 200 && !ready_.load() && !failed_.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (failed_.load()) {
        stop();
        return false;
    }
    return ready_.load();
}

void WasapiCapture::stop() {
    running_.store(false);
    if (thread_.joinable()) {
        thread_.join();
    }
}

void WasapiCapture::run() {
    auto mark_failed = [&](const char* what, HRESULT hr) {
        std::fprintf(stderr, "[wasapi] %s failed (hr=0x%08lx)\n", what,
                     static_cast<unsigned long>(hr));
        failed_.store(true);
        running_.store(false);
    };

    // Boost this thread to pro-audio scheduling.
    DWORD task_index = 0;
    HANDLE h_task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);
    auto guard_task = make_guard([&] { if (h_task) AvRevertMmThreadCharacteristics(h_task); });

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = SUCCEEDED(hr);
    auto guard_com = make_guard([&] { if (com_owned) CoUninitialize(); });
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        mark_failed("CoInitializeEx", hr);
        return;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                          IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) { mark_failed("CoCreateInstance(MMDeviceEnumerator)", hr); return; }

    ComPtr<IMMDevice> device;
    hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
    if (FAILED(hr)) { mark_failed("GetDefaultAudioEndpoint", hr); return; }

    ComPtr<IAudioClient> client;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
    if (FAILED(hr)) { mark_failed("Activate(IAudioClient)", hr); return; }

    WAVEFORMATEX* mix_format = nullptr;
    hr = client->GetMixFormat(&mix_format);
    if (FAILED(hr)) { mark_failed("GetMixFormat", hr); return; }
    auto guard_fmt = make_guard([&] { if (mix_format) CoTaskMemFree(mix_format); });

    const std::uint32_t dev_rate = mix_format->nSamplesPerSec;
    const std::uint16_t dev_channels = mix_format->nChannels;
    const std::uint16_t block_align = mix_format->nBlockAlign;
    // Shared-mode mix format is virtually always 32-bit IEEE float. Fall back to
    // 16-bit PCM handling defensively based on the reported bit depth.
    const bool is_float = (mix_format->wBitsPerSample == 32);

    device_rate_.store(dev_rate, std::memory_order_relaxed);
    device_channels_.store(dev_channels, std::memory_order_relaxed);

    // Event-driven shared mode. Buffer duration of 0 lets WASAPI pick the
    // minimum period for the engine.
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                            0, 0, mix_format, nullptr);
    if (FAILED(hr)) { mark_failed("IAudioClient::Initialize", hr); return; }

    HANDLE h_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!h_event) { mark_failed("CreateEventW", HRESULT_FROM_WIN32(GetLastError())); return; }
    auto guard_event = make_guard([&] { CloseHandle(h_event); });

    hr = client->SetEventHandle(h_event);
    if (FAILED(hr)) { mark_failed("SetEventHandle", hr); return; }

    ComPtr<IAudioCaptureClient> capture;
    hr = client->GetService(IID_PPV_ARGS(&capture));
    if (FAILED(hr)) { mark_failed("GetService(IAudioCaptureClient)", hr); return; }

    // Output frame assembly + resampler state.
    LinearResampler resampler;
    resampler.set_ratio(static_cast<double>(dev_rate) / static_cast<double>(core::kSampleRate));

    core::AudioFrame frame{};
    std::size_t fill = 0;
    std::uint64_t seq = 0;
    auto emit = [&](float s) {
        frame.samples[fill++] = s;
        if (fill == static_cast<std::size_t>(core::kFrameSamples)) {
            frame.sequence = seq++;
            if (!ring_.try_push(frame)) {
                dropped_.fetch_add(1, std::memory_order_relaxed);
            }
            fill = 0;
        }
    };

    hr = client->Start();
    if (FAILED(hr)) { mark_failed("IAudioClient::Start", hr); return; }
    auto guard_stop = make_guard([&] { client->Stop(); });

    // Initialization succeeded.
    ready_.store(true);

    while (running_.load(std::memory_order_acquire)) {
        const DWORD wait = WaitForSingleObject(h_event, 200);
        if (wait != WAIT_OBJECT_0) {
            continue;  // timeout: re-check running_
        }

        UINT32 packet_len = 0;
        if (FAILED(capture->GetNextPacketSize(&packet_len))) break;

        while (packet_len != 0) {
            BYTE* data = nullptr;
            UINT32 num_frames = 0;
            DWORD flags = 0;
            hr = capture->GetBuffer(&data, &num_frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) { running_.store(false); break; }

            const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
            for (UINT32 i = 0; i < num_frames; ++i) {
                float mono = 0.0f;
                if (!silent && data) {
                    const BYTE* p = data + static_cast<std::size_t>(i) * block_align;
                    if (is_float) {
                        const float* f = reinterpret_cast<const float*>(p);
                        for (std::uint16_t c = 0; c < dev_channels; ++c) mono += f[c];
                        mono /= static_cast<float>(dev_channels);
                    } else {
                        const std::int16_t* s16 = reinterpret_cast<const std::int16_t*>(p);
                        int acc = 0;
                        for (std::uint16_t c = 0; c < dev_channels; ++c) acc += s16[c];
                        mono = static_cast<float>(acc) /
                               (static_cast<float>(dev_channels) * 32768.0f);
                    }
                }
                resampler.push(mono, emit);
            }

            hr = capture->ReleaseBuffer(num_frames);
            if (FAILED(hr)) { running_.store(false); break; }
            if (FAILED(capture->GetNextPacketSize(&packet_len))) { running_.store(false); break; }
        }
    }
    // guards run client->Stop(), free format, close event, uninit COM, revert MMCSS.
}

}  // namespace pilot::audio
