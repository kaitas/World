# Voice Changer (macOS, PortAudio)

This example captures microphone input and performs WORLD-based analysis → optional pitch/formant modification → real‑time synthesis.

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
- Example: `./build/example_bin/voice_changer_live 1.2 0.95 48000 64 60`
- Press ENTER to stop.

Notes
- This is a minimal demo (prototype) and not hard real‑time safe.
- Internally uses `synthesisrealtime.h` (`WorldSynthesizer`) and a worker thread to analyze small chunks.
- Latency is the sum of chunk size, analysis, and audio I/O buffering.

