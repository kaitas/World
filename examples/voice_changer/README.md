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
- DIO build: `./build/example_bin/voice_changer_live_dio [pitch=1.0] [formant=1.0] [fs=48000] [buffer=64] [chunk_ms=60] [cap_ms=300]`
- Harvest build: `./build/example_bin/voice_changer_live_harvest [pitch=1.0] [formant=1.0] [fs=48000] [buffer=64] [chunk_ms=60] [cap_ms=300]`
- Example (male→female, stable): `./build/example_bin/voice_changer_live_dio 1.35 1.15 48000 128 80 400`
- Device selection: on start, pick input/output device numbers (Enter = defaults)
- Hotkeys: `q` quit, `z/x` pitch -/+, `c/v` formant -/+, `n/m` chunk_ms -/+, `g/h` cap_ms -/+, `a` auto-tune, `b` bypass, `i` record-in, `o` record-out, `r` reset
- Stats: prints `RTF` (real-time factor) and latency estimate each second

Notes
- Prototype; not hard real‑time safe. Prefer headphones to avoid feedback.
- Uses `synthesisrealtime.h` (`WorldSynthesizer`) and DIO (default) for F0; a worker thread performs analysis and a callback thread handles synthesis.
- Latency estimate ~ `chunk_ms + synth backlog + I/O`. Device I/O time uses PortAudio time info when available.
- Recording: toggled via `i`/`o`; files saved as `record_in.wav` / `record_out.wav` on exit.
- Latency cap and exit report: set cap via `g/h` or arg. On quit (`q`), a session summary is printed (avg RTF/latency/backlog, max values, drops) with a short verdict and suggestions.
- Defaults: starts in `bypass=ON`, and uses a male→female preset (`pitch≈1.35`, `formant≈1.15`).

Faster Tips (for lower latency / higher stability)
- Prefer larger `buffer` (e.g., 128) and moderate `chunk_ms` (60–100) to reduce underruns; for lower latency, try `buffer=64` and `chunk_ms=40–60` and ensure RTF ≥ 1.0.
- Move to native CoreAudio (AudioUnit) and Apple Accelerate FFT (vDSP) for lower overhead; avoid dynamic allocations in audio callback.
- Pre-allocate working buffers, reuse FFT plans, and pin CPU frequency (disable App Nap).
- Consider simplifying analysis (longer frame_period, smaller fft_size) or multi-threading across frames.

Recommended Reading
- WORLD overview/site: https://www.isc.meiji.ac.jp/~mmorise/world/index.html
- Real-time vocoder speed comparison: https://speakerdeck.com/vrstudiolab/fftraiburariwodui-xiang-tositashi-shi-jian-vocodernosu-du-bi-jiao-number-asj2021a
- Engineering tips (Japanese): https://note.com/reality_eng/n/nb9cf59fd9825
- Apple Accelerate in-place real FFT: https://developer.apple.com/documentation/accelerate/in-place-functions-for-1d-real-fft

Understanding Stats and Auto‑Tune
- Sample log
  
  [stats] RTF=1.00x, Lat≈1788.5ms (chunk=380ms, synthQ=1395.2ms, io=13.3ms, inQ=26.7ms, chunkLat=1715.0ms)
  [auto] increase chunk_ms -> 390
  [stats] RTF=1.00x, Lat≈1968.0ms (chunk=390ms, synthQ=1564.8ms, io=13.3ms, inQ=249.3ms, chunkLat=1704.7ms)
  …
  === Session Summary ===
  time=66.7s, avgRTF=1.00x, avgLat=1226.4ms, maxLat=2283.9ms, avgBacklog=985.6ms, maxBacklog=1870.6ms, cap=2000ms, drops=172, overcap=172
  評価: 遅延大（要改善）

- Fields
  - RTF: real‑time factor (>=1.1 preferred). Lat: estimated latency.
  - chunk: analysis chunk size; synthQ: synthesis backlog; io: I/O delay; inQ: input FIFO; chunkLat: queueing latency per chunk.
  - auto lines show auto‑tune adjustments of chunk_ms/cap_ms.
  - Session Summary aggregates averages/max and prints a verdict with tips.

- Interpreting the example
  - RTF≈1.00 and Lat≈1–2 s → stable but high latency (not ideal for conversational feedback).
  - To improve: raise chunk_ms to reduce underruns, or lower analysis load (longer frame period, smaller fft, lower fs). If latency is too high, reduce chunk_ms gradually after RTF margin improves.
