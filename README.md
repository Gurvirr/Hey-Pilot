# Pilot

A bare-metal, ultra-low-latency, voice-to-action desktop assistant for Windows, written in modern C++.

Pilot listens (wake word "Pilot"/"Hey Pilot" or a global push-to-talk), transcribes locally,
and executes actions natively — media controls, app/window management, text injection, scoped
web search, and screen-aware agentic commands.

## Getting Started (new users)

**Prerequisites:** Windows 10/11, MSVC 2022 Build Tools, CMake 3.21+, Ninja, Git, Python 3.x.

```powershell
# 1. Clone
git clone https://github.com/Gurvirr/pilot-engine.git
cd pilot-engine

# 2. Download all models and the sherpa-onnx runtime (~580 MB total)
./scripts/fetch_deps.ps1

# 3. (Optional) Add API keys for LLM + voice responses
cp pilot.cfg.example pilot.cfg
# Edit pilot.cfg — add gemini_api_key from https://aistudio.google.com (free)

# 4. Build
./build.ps1

# 5. Run
./build/pilot_listen.exe
```

Say **"Pilot"** followed by a command, or hold **F8** (push-to-talk).
See `ROADMAP.md` for planned features and `pilot.cfg.example` for all config options.

---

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

## Milestone 1 — Audio foundation

Native WASAPI event-driven capture, resampled to 16 kHz mono f32, packed into fixed
30 ms frames and pushed through a lock-free SPSC ring buffer with a zero-allocation
steady state. A demo consumer prints an RMS level meter and a dropped-frame counter.

### Run

```powershell
./build/pilot_audio.exe        # capture until Ctrl+C
./build/pilot_audio.exe 3      # capture for 3 s then exit
```

## Milestone 2 — Wake word (sherpa-onnx KWS)

Streaming keyword spotting via sherpa-onnx (English GigaSpeech Zipformer KWS model).
A backend-agnostic `IWakeWord` interface with a PIMPL'd sherpa backend detects
"Pilot" / "Hey Pilot" from the live audio ring. Keyword phrases are BPE-tokenized
in `assets/pilot_keywords.txt`.

### Fetch dependencies (not committed)

```powershell
./scripts/fetch_deps.ps1   # downloads sherpa-onnx prebuilt + KWS model
```

### Run

```powershell
$m = "models/sherpa-onnx-kws-zipformer-gigaspeech-3.3M-2024-01-01"
# live mic:
./build/pilot_wake.exe $m assets/pilot_keywords.txt
# file mode (deterministic test):
./build/pilot_wake.exe $m "$m/test_wavs/0.wav"  # detects "LIGHT UP" with bundled keywords
```

### Ingestion pipeline (wake + VAD + push-to-talk)

`pilot_listen` ties capture → wake word / PTT bypass → Silero VAD endpointing
together. Passive: say "Pilot" then speak a command (VAD bounds it). Bypass:
hold the PTT key (default F8) to stream until release.

```powershell
$m = "models/sherpa-onnx-kws-zipformer-gigaspeech-3.3M-2024-01-01"
# deterministic VAD test on a wav:
./build/pilot_listen.exe vadtest models/silero_vad.onnx "$m/test_wavs/1.wav"
# full live pipeline (PTT key = 0x77 = F8):
./build/pilot_listen.exe live $m assets/pilot_keywords.txt models/silero_vad.onnx 0x77
```

> The global PTT hook compares only the configured key code; it does not log keystrokes.

## Milestone 3 — STT (Parakeet-TDT-0.6B-v2)

Local speech-to-text via sherpa-onnx Parakeet (offline NeMo transducer). An
`ISttBackend` interface with a PIMPL'd Parakeet backend transcribes endpointed
utterances. On CPU int8 it runs ~0.05 RTF (≈20x real-time) with punctuation and
casing; the CUDA EP (later milestone) will be far faster.

```powershell
$p = "models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8"
# deterministic transcribe test:
./build/pilot_transcribe.exe $p "$p/test_wavs/0.wav"

# full live loop: wake/PTT -> VAD -> transcription (pass parakeet dir to enable STT):
$kws = "models/sherpa-onnx-kws-zipformer-gigaspeech-3.3M-2024-01-01"
./build/pilot_listen.exe live $kws assets/pilot_keywords.txt models/silero_vad.onnx $p
```

## Milestone 4 — Action execution (Router + Native OS Driver)

Transcribed text is routed to native Win32 actions in the local short-circuit
(no LLM): a command dictionary with normalization, parameterized prefixes, and
bounded fuzzy matching (so "paws" still pauses). The `OsDriver` performs the
action via SendInput / ShellExecute / window management.

Supported commands: media (play/pause, next, previous, volume up/down, mute),
`open <app>`, `search for <query>`, `type <text>`, `focus <window>`,
`minimize everything`.

```powershell
# route + execute a typed command:
./build/pilot_act.exe open notepad
./build/pilot_act.exe pause
./build/pilot_act.exe search for the weather today
# route only, no execution:
./build/pilot_act.exe --dry "next track"
```

When a Parakeet model is passed to `pilot_listen live`, recognized commands are
executed automatically after transcription.

## GPU acceleration (CUDA) — optional

STT runs on CPU by default (works everywhere, including the laptop). On an
NVIDIA GPU you can run the CUDA execution provider for much faster inference.
The provider is selectable as `cpu | cuda | auto` and **falls back to CPU
automatically** if the CUDA runtime is missing.

```powershell
# 1) Download the CUDA sherpa build (once):
#    third_party/sherpa-onnx-v1.13.2-cuda-12.x-cudnn-9.x-win-x64-cuda
# 2) Configure + build against it:
$cuda = "third_party/sherpa-onnx-v1.13.2-cuda-12.x-cudnn-9.x-win-x64-cuda"
cmake -S . -B build-cuda -G Ninja -DCMAKE_BUILD_TYPE=Release -DSHERPA_DIR=$cuda
cmake --build build-cuda
# 3) Install the CUDA 12.x + cuDNN 9.x runtime DLLs (one time):
./scripts/setup_cuda.ps1
# 4) Run with the GPU:
$p = "models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8"
./build-cuda/pilot_transcribe.exe $p "$p/test_wavs/0.wav" cuda
```

The CUDA build needs CUDA 12.x + cuDNN 9.x runtime DLLs (`cudart64_12`,
`cublas64_12`, `cublasLt64_12`, `cufft64_11`, `cudnn64_9`). `setup_cuda.ps1`
fetches these via NVIDIA pip wheels — no full Toolkit install required.

### Measured results (RTX 3060 Ti, 7.4 s clip, warm)

| Model | Provider | Correct | Decode |
|-------|----------|---------|--------|
| int8  | cpu      | yes     | ~235 ms (RTF 0.03) |
| int8  | cuda     | yes     | ~380 ms (int8 isn't GPU-optimized) |
| fp16  | cpu      | yes     | ~480 ms |
| fp16  | cuda     | **NO (garbage)** | ~26 ms |
| **fp32** | **cuda** | **yes** | **~53 ms (RTF 0.007, ~140x RT)** |

Findings: `int8` is a CPU optimization and runs *slower* on the GPU; `fp16` on
the plain CUDA EP is fast but produces **incorrect** output (fp16 overflow in
NeMo FastConformer). The winning GPU config is **fp32 on CUDA** — correct, ~4.5x
faster than int8-CPU, and the most accurate precision. No fp32 package is
published, so we up-convert the fp16 model once:

```powershell
python scripts/fp16_to_fp32.py `
    models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-fp16 `
    models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-fp32
```

**Recommended setup:** desktop (GPU) → fp32 + `cuda`; laptop (no GPU) → int8 +
`cpu`. Same binary; the provider toggle + auto-detect of model precision handle
both. The model directory is auto-scanned for `*.fp16.onnx` / `*.int8.onnx` /
`*.onnx`, so just point Pilot at the right folder.

## Requirements

- Windows 10/11, Windows SDK 10.0.22621.0+
- MSVC 14.3x (VS 2022 Build Tools), CMake 3.21+, Ninja
- (Later milestones) NVIDIA CUDA Toolkit + cuDNN, sherpa-onnx + ONNX Runtime

## License

Project code: TBD. Note third-party model licenses (e.g. Parakeet-TDT-0.6B-v2 is CC-BY-4.0,
requires attribution).
