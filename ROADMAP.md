# Pilot — Feature Roadmap

Last updated: 2026-06-14

---

## Shipped (Milestone 1–5)

- [x] Wake word ("Pilot" / "Hey Pilot") via sherpa-onnx KWS
- [x] Push-to-talk bypass (F8, configurable)
- [x] Silero VAD endpointing
- [x] Parakeet-TDT STT (local, int8-CPU / fp32-CUDA)
- [x] Lock-free SPSC audio ring buffer (zero-alloc hot path)
- [x] Local command router (exact + fuzzy + parameterized prefixes)
- [x] Media controls (play/pause, next, prev, volume up/down, mute)
- [x] Exact volume level (`set volume to 50`)
- [x] App launch with aliases (Spotify, Chrome, VSCode, …)
- [x] Window focus by title or process name
- [x] Window tiling: snap left/right/fullscreen, minimize-all-except, focus-only
- [x] Text injection via clipboard paste (any app)
- [x] Dictation mode (`start dictating` → `stop`)
- [x] Common shortcuts: copy, paste, undo, new tab, close tab
- [x] Lock screen
- [x] Reminder / timer (`remind me in 5 minutes to …`)
- [x] Web search
- [x] LLM orchestrator (Gemini 2.5 Flash vision + Groq Llama fallback)
- [x] Screen capture on demand (GDI + WIC JPEG)
- [x] Kokoro TTS (local, natural, instant)
- [x] `pilot.cfg` zero-arg launch
- [x] GPU acceleration path (fp32 + CUDA, optional)

---

## Near-term (quick wins)

### HUD overlay
**What:** A small translucent toast notification slides in from the screen edge when Pilot acts, showing the action taken ("Opened Spotify", "Reminder set for 5 min"), then fades out. A minimal always-on-top status dot in the corner shows the current state (idle, listening, transcribing, thinking). No persistent window, no clutter.
**Why:** Right now you have to watch a terminal to know what Pilot is doing. The overlay replaces that without adding any visible chrome during normal use.
**How:** Borderless layered Win32 window, GDI+ for rounded rect + text, timer-driven fade animation. Posts events from the existing state machine on action execution or state change.
**Effort:** Medium (~300-400 lines). No new dependencies.
**Status:** Not started.

---

### "Read this to me"
**What:** Ctrl+C → TTS reads whatever text is selected. Works in any app.
**Why:** Highest utility-to-effort ratio of anything left to build.
**How:** `SendInput(Ctrl+C)` → `Sleep(50ms)` → read clipboard → TTS speaks.
**Effort:** ~20 lines in OsDriver + one router phrase.
**Status:** Not started.

---

### `--debug` / `--quiet` flag
**What:** Hide diagnostic prints (`[capture]`, `[llm:...]`, `(listening)`) in normal use.
**How:** Global verbose flag, pass `--debug` to see internals.
**Effort:** ~10 lines.
**Status:** Not started.

---

### Startup / system tray
**What:** Pilot runs at Windows boot in the background with a tray icon. Right-click to quit/restart/mute.
**How:** Register in `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`. Shell_NotifyIcon for tray icon. Requires a message pump (already have one for PTT hook).
**Effort:** Medium (~200 lines).
**Status:** Not started.

---

### User-editable app aliases
**What:** `pilot.cfg` `[aliases]` section: `notes = obsidian`, `chat = discord`, etc.
**How:** Load alias map at startup, resolve before `ShellExecute`.
**Effort:** ~30 lines.
**Status:** Not started.

---

### Groq API key / fallback
**What:** Add `groq_api_key` to `pilot.cfg` for LLM fallback when Gemini is rate-limited.
**How:** Already wired in code, just needs a key.
**Effort:** User config only.
**Status:** Not started.

---

## Medium-term

### Voice macros / command chaining
**What:** Named sequences defined in `pilot.cfg`. "Pilot, work mode" → snap Chrome left, VS Code right, minimize Discord, set volume 30, open terminal. One phrase triggers a series of actions.
**How:** `[macro:work mode]` section in config, parse as ordered action list.
**Effort:** Medium (~150 lines parser + state machine extension).
**Status:** Not started.

### "Explain this error"
**What:** Say "Pilot, explain this" → screenshot → Gemini → spoken plain-English explanation in one sentence. Best for stack traces, cryptic error messages, unfamiliar UI.
**How:** Already works via the vision pipeline. Just needs a better system prompt trigger and possibly a dedicated `explain` route that forces vision.
**Effort:** Small (system prompt + router phrase).
**Status:** Not started.

### Conversation mode
**What:** "Pilot, let's talk" → enters a loop where each VAD segment is a turn in a conversation. No re-arming needed. "Done" exits.
**How:** New `Conversing` state in the live loop. Pass conversation history to LLM as a growing messages array.
**Effort:** Medium (~100 lines).
**Status:** Not started.

### Process monitoring
**What:** "Pilot, what's using the most CPU?" → reads process list, speaks top offender. "Pilot, kill Chrome" → terminates by name.
**How:** `EnumProcesses` + `GetProcessMemoryInfo` / `PDH` for CPU. `TerminateProcess` for kill.
**Effort:** Medium (~100 lines). Add to OsDriver.
**Status:** Not started.

### Virtual desktop management
**What:** "Pilot, new desktop", "switch to desktop 2", "move this window to desktop 3".
**How:** Undocumented but well-mapped Windows Virtual Desktop COM interfaces (`IVirtualDesktopManager`, `IVirtualDesktopManagerInternal`).
**Effort:** Medium-hard (COM interfaces, Windows version sensitivity).
**Status:** Not started.

### Multi-monitor support
**What:** "Pilot, move this to the other monitor" → `SetWindowPos` with second display coordinates.
**How:** `EnumDisplayMonitors` to get monitor rects, move foreground window.
**Effort:** Small (~40 lines in OsDriver).
**Status:** Not started.

---

## Ambitious / longer-term

### Proactive alerts (window title polling)
**What:** Background thread polls active window titles / process names for user-defined triggers. "Pilot, tell me when VS Code says build succeeded" → fires TTS when the condition is met.
**How:** Background `std::thread`, `GetWindowText` polling at ~500ms, configurable trigger patterns in `pilot.cfg`.
**Effort:** Medium (~120 lines + config section).
**Status:** Not started.

### "Draft a reply"
**What:** Screenshot of an email/message → Gemini → draft pasted into the focused reply field. "Pilot, draft a reply" while viewing an email.
**How:** Vision pipeline already works. System prompt for drafting. `type_text` to paste.
**Effort:** Small (system prompt + router phrase).
**Status:** Not started.

### Session memory / command log
**What:** Pilot keeps a rolling log of the last N commands and outcomes. "Pilot, what did you just open?" or "undo the last thing you did" works across multiple commands.
**How:** In-memory circular log of `(text, action)` pairs. Pass recent history to LLM context.
**Effort:** Medium (~80 lines).
**Status:** Not started.

### Focus / Pomodoro mode
**What:** "Pilot, focus mode for 25 minutes" → minimizes distracting apps (Discord, social), sets a timer, speaks "focus session complete" and restores apps when done.
**How:** Combination of existing `MinimizeWindow` + `Reminder` + a saved window-restore list.
**Effort:** Medium (~80 lines).
**Status:** Not started.

### "Clean my desktop" / auto-tiling
**What:** Pilot enumerates all visible windows and tiles them into a sensible layout automatically (2 windows = side by side, 3 = one large + two stacked, etc.).
**How:** `EnumWindows`, geometry math, `SetWindowPos`.
**Effort:** Medium (~100 lines).
**Status:** Not started.

### "Run this" (voice terminal)
**What:** "Pilot, run git pull" or "Pilot, run npm install" → opens a terminal and runs the command. Whitelist of safe commands in config.
**How:** `ShellExecute` with `wt.exe` or `cmd.exe /c`. Config whitelist for safety.
**Effort:** Small (~50 lines + config section).
**Status:** Not started.

### "What's on my calendar?"
**What:** "Pilot, what's my next meeting?" → Google Calendar API → spoken answer.
**How:** Google Calendar API (free, OAuth2). One background fetch, cache result.
**Effort:** Medium-hard (OAuth2 flow, token management).
**Status:** Not started.

### Custom wake word (personalized)
**What:** Train a wake word model on your voice specifically, reducing false triggers.
**How:** openWakeWord supports custom model training using synthetic audio data generated from TTS. Process: record ~10 samples of your own voice, augment with background noise, fine-tune.
**Effort:** Hard (offline training pipeline). High payoff if wake word false-positives become annoying.
**Status:** Not started.

### "Save this"
**What:** "Pilot, save this" → screenshot named by window title + timestamp saved to `~/Pilot/captures/`. Or "save this to my notes" → appends selected text + timestamp to a file.
**How:** Already have `capture_foreground_jpeg()`. `CreateFile` / `WriteFile` for save.
**Effort:** Small (~40 lines).
**Status:** Not started.

### "Translate this"
**What:** Selection or screenshot → Gemini → typed translation. "Pilot, translate this to Spanish."
**How:** Vision pipeline + system prompt for translation. `type_text` to paste result.
**Effort:** Small (system prompt + router phrase).
**Status:** Not started.

---

## Architecture improvements (non-feature)

- [ ] `--debug` / `--quiet` verbosity flag
- [ ] Move STT off the audio thread (utterances to a thread-safe queue, decoded by a worker)
- [ ] TTS queue (prevent overlapping speech when two responses fire close together)
- [ ] Graceful crash recovery / watchdog restart
- [ ] Persistent config validation and helpful error messages on bad config
- [ ] `pilot.cfg` hot-reload (change voice/model without restarting)
