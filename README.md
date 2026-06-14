# Pilot

A bare-metal, ultra-low-latency, voice-to-action desktop assistant for Windows, written in modern C++.

Pilot listens (wake word "Pilot"/"Hey Pilot" or a global push-to-talk), transcribes locally,
and executes actions natively — media controls, app/window management, text injection, scoped
web search, and screen-aware agentic commands.

## Architecture (target)

A pipeline of single-responsibility stages connected by lock-free SPSC ring buffers,
with a zero-allocation hot path:

```
Mic -> Audio Ingestion -> Wake/VAD -> Capture Gate -> STT -> Router --(local dict)--> OS Driver
                                                              \--(complex)--> LLM/MCP Orchestrator
Screen Capture Tracker (on demand) ---------------------------------------------^
```

### Selected stack

| Layer            | Choice                                                        |
|------------------|---------------------------------------------------------------|
| Audio capture    | WASAPI event-driven, shared mode                              |
| Wake word        | openWakeWord / sherpa-onnx KWS (free, local)                  |
| VAD              | Silero VAD (ONNX)                                             |
| STT              | NVIDIA Parakeet-TDT-0.6B-v2 via sherpa-onnx (CUDA / CPU int8) |
| LLM (vision)     | Gemini Flash / Flash-Lite (free tier)                         |
| LLM (text)       | Groq Llama (free tier, fastest tok/s)                         |
| OS automation    | Win32 / WinRT / UI Automation                                 |
| Screen capture   | Windows.Graphics.Capture (window) / DXGI (full screen)        |
| Tooling protocol | MCP (in-process tool server)                                  |

## Milestone 1 — Audio foundation (this commit)

Native WASAPI event-driven capture, resampled to 16 kHz mono f32, packed into fixed
30 ms frames and pushed through a lock-free SPSC ring buffer with a zero-allocation
steady state. A demo consumer prints an RMS level meter and a dropped-frame counter.

### Build (Windows, MSVC)

```powershell
# From a Developer PowerShell, or use the helper which loads vcvars automatically:
./build.ps1
```

### Run

```powershell
# Capture until Ctrl+C:
./build/pilot_audio.exe

# Capture for N seconds then auto-exit (useful for quick verification):
./build/pilot_audio.exe 3
```

## Requirements

- Windows 10/11, Windows SDK 10.0.22621.0+
- MSVC 14.3x (VS 2022 Build Tools), CMake 3.21+, Ninja
- (Later milestones) NVIDIA CUDA Toolkit + cuDNN, sherpa-onnx + ONNX Runtime

## License

Project code: TBD. Note third-party model licenses (e.g. Parakeet-TDT-0.6B-v2 is CC-BY-4.0,
requires attribution).
