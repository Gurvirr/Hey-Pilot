# Pilot

A bare-metal, ultra-low-latency, voice-to-action desktop assistant for Windows, written in modern C++.

Pilot listens (wake word "Pilot"/"Hey Pilot" or a global push-to-talk), transcribes locally, and executes actions natively. Commands that resolve locally execute in under 100ms with no network call. Anything more complex gets escalated to a multimodal LLM that can see your screen and speak back an answer.

---

## What it can do

**Local commands (instant)**
- Media: play/pause, next/prev, volume, mute
- Apps: open, focus, minimize by name or process
- Windows: snap left/right, fullscreen, minimize all, focus only one app
- Text: type anything via clipboard injection, dictation mode
- Shortcuts: copy, paste, undo, new tab, close tab
- System: lock screen, set exact volume level
- Reminders: "remind me in 5 minutes to check the build"

**LLM-powered (Gemini 2.5 Flash + Groq fallback, both free tier)**
- "What's the weather in Toronto?" -- spoken answer
- "Describe what's on my screen" -- takes a screenshot, speaks a description
- "Explain this error" -- screenshot + spoken plain-English explanation
- Anything the local dictionary doesn't cover

**Voice I/O**
- Wake word: say "Pilot" or "Hey Pilot"
- Push-to-talk: hold F8 (configurable) to bypass wake detection entirely
- TTS responses via Kokoro (local, natural-sounding, no API needed)

---

## Getting Started

**Requirements:** Windows 10/11, MSVC 2022 Build Tools, CMake 3.21+, Ninja, Git, Python 3.x.

```powershell
# Clone
git clone https://github.com/Gurvirr/pilot-engine.git
cd pilot-engine

# Download models and the sherpa-onnx runtime (~580 MB total)
./scripts/fetch_deps.ps1

# Optional: add a free Gemini API key for LLM features
cp pilot.cfg.example pilot.cfg
# Edit pilot.cfg, set gemini_api_key (get one free at https://aistudio.google.com)

# Build
./build.ps1

# Run
./build/pilot_listen.exe
```

Say **"Pilot"** followed by a command, or hold **F8** (push-to-talk).
See `ROADMAP.md` for planned features and `pilot.cfg.example` for all config options.

---

## How it works

```
Mic -> WASAPI -> lock-free ring -> Wake/VAD -> STT -> Router -> OS Driver
                                                          |
                                                   (no match)
                                                          |
                                                   LLM Orchestrator -> TTS
                                                   (+ screenshot if visual)
```

Every stage runs on its own thread. Audio capture and wake detection never block on each other. The hot path from wake trigger to action execution does zero heap allocation.

**Stack**

| Layer | Choice |
|---|---|
| Audio capture | WASAPI event-driven, shared mode |
| Wake word | sherpa-onnx KWS (GigaSpeech Zipformer, BPE) |
| VAD | Silero VAD via sherpa-onnx |
| STT | NVIDIA Parakeet-TDT-0.6B-v2 via sherpa-onnx (CPU int8 or CUDA fp32) |
| Command routing | Local FST/trie with Levenshtein fuzzy matching |
| LLM | Gemini 2.5 Flash (vision) + Groq Llama (text fallback) |
| TTS | Kokoro-82M int8 via sherpa-onnx |
| OS automation | Win32 / WinRT / Core Audio / WinHTTP |
| Screen capture | GDI + WIC JPEG encode |

---

## Milestones

### 1. Audio foundation
Native WASAPI event-driven capture, resampled to 16 kHz mono f32, packed into fixed 30 ms frames and pushed through a lock-free SPSC ring buffer with zero heap allocation in steady state.

```powershell
./build/pilot_audio.exe        # capture until Ctrl+C
./build/pilot_audio.exe 3      # capture for 3 s then exit
```

### 2. Wake word + VAD + push-to-talk
Streaming keyword spotting via sherpa-onnx (GigaSpeech Zipformer KWS). A backend-agnostic `IWakeWord` interface with a PIMPL'd sherpa backend detects "Pilot"/"Hey Pilot". Silero VAD handles endpointing. A global `WH_KEYBOARD_LL` hook provides push-to-talk that bypasses wake detection entirely.

### 3. STT (Parakeet-TDT-0.6B-v2)
Local speech-to-text via sherpa-onnx Parakeet (offline NeMo transducer). Runs ~0.05 RTF on CPU int8 (~20x real-time) with punctuation and casing. CUDA fp32 path available for ~140x real-time on a discrete GPU.

```powershell
$p = "models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8"
./build/pilot_transcribe.exe $p "$p/test_wavs/0.wav"
```

### 4. Action execution (Router + OS Driver)
Transcribed text routes through a local command dictionary with normalization, parameterized prefixes, and bounded Levenshtein fuzzy matching. The `OsDriver` executes via `SendInput`, `ShellExecute`, Core Audio, and `SetWindowPos`. No LLM required for the common case.

```powershell
./build/pilot_act.exe open notepad
./build/pilot_act.exe --dry "next track"   # route only, no execution
```

### 5. Agentic LLM + screen vision
Unmatched commands escalate to Gemini 2.5 Flash (vision) or Groq Llama (text fallback) via WinHTTP. A GDI screenshot is attached when the command sounds visual. Responses are spoken back via Kokoro TTS running locally.

---

## GPU acceleration (optional)

STT defaults to CPU (int8, ~235ms for a 3s clip, works on any machine). On a discrete NVIDIA GPU you can get ~53ms with the fp32 model.

```powershell
# Install CUDA 12 + cuDNN 9 runtime DLLs via pip wheels (no full Toolkit needed)
./scripts/setup_cuda.ps1

# Build against the CUDA sherpa package
$cuda = "third_party/sherpa-onnx-v1.13.2-cuda-12.x-cudnn-9.x-win-x64-cuda"
cmake -S . -B build-cuda -G Ninja -DCMAKE_BUILD_TYPE=Release -DSHERPA_DIR=$cuda
cmake --build build-cuda

# Run with GPU
./build-cuda/pilot_listen.exe --provider=cuda
```

Note: the int8 model is actually slower on GPU than CPU (it's a CPU optimization). Use the fp32 model for GPU. See `scripts/fp16_to_fp32.py` to convert.

---

## Configuration

Copy `pilot.cfg.example` to `pilot.cfg`. Key options:

```ini
[stt]
model_dir = models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8
provider  = cpu   # or cuda

[llm]
gemini_api_key =  # free at https://aistudio.google.com
groq_api_key   =  # free at https://console.groq.com

[tts]
speaker = 0  # 0=female, 3=male (adam), 4=male (michael)

[input]
ptt_key = 0x77  # F8
```

---

## Project structure

```
src/
  audio/      WASAPI capture, ring buffer
  wake/       Wake word interface + sherpa-onnx KWS backend
  vad/        Silero VAD wrapper
  stt/        STT interface + Parakeet backend
  action/     Action types, command router, Win32 OS driver
  llm/        Gemini + Groq backends, orchestrator, screen capture
  tts/        Kokoro TTS wrapper
  input/      Global PTT keyboard hook
scripts/
  fetch_deps.ps1    Download all models (run once after cloning)
  setup_cuda.ps1    Install CUDA runtime DLLs for GPU acceleration
  fp16_to_fp32.py   Convert Parakeet fp16 model to fp32 for GPU use
```

---

## Roadmap

See `ROADMAP.md` for planned features including voice macros, proactive alerts, calendar integration, virtual desktop management, and more.

---

## License

Source code: MIT.

Third-party models have their own licenses. Parakeet-TDT-0.6B-v2 is CC-BY-4.0 (attribution required). Kokoro-82M is Apache-2.0. sherpa-onnx is Apache-2.0. Silero VAD is MIT.
