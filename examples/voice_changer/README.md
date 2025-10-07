# Voice Changer (macOS, PortAudio)

This example captures microphone input and performs WORLD-based analysis → optional pitch/formant modification → real‑time synthesis. It also displays live real-time rate (RTF) and an estimated latency, and supports hotkeys to tune parameters while running.

Requirements
- macOS, Xcode Command Line Tools
- PortAudio via Homebrew: `brew install portaudio`

Build
- Enable examples and rebuild:
  - `cmake -S . -B build -DWORLD_BUILD_EXAMPLES=ON`
  - `cmake --build build -j`
  - Target appears as `build/example_bin/voice_changer_live` if PortAudio is found.

Run
- `./build/example_bin/voice_changer_live [pitch=1.0] [formant=1.0] [fs=48000] [buffer=64] [chunk_ms=60]`
- Example: `./build/example_bin/voice_changer_live 1.35 1.15 48000 64 60`
- Device selection: on start, pick input/output device numbers (Enter = defaults)
- Hotkeys: `q` quit, `z/x` pitch -/+, `c/v` formant -/+, `n/m` chunk_ms -/+, `b` bypass, `i` record-in, `o` record-out, `r` reset
- Stats: prints `RTF` (real-time factor) and latency estimate each second

Notes
- Prototype; not hard real‑time safe. Prefer headphones to avoid feedback.
- Uses `synthesisrealtime.h` (`WorldSynthesizer`), with a worker thread for analysis and a callback thread for synthesis.
- Latency estimate ~ `chunk_ms + synth backlog + I/O`. Device I/O time uses PortAudio time info when available.
- Recording: toggled via `i`/`o`; files saved as `record_in.wav` / `record_out.wav` on exit.
