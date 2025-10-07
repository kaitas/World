# ボイスチェンジャー（macOS, PortAudio）

マイク入力を取り込み、WORLD で分析 → ピッチ/フォルマント操作 → リアルタイム合成を行うデモです。RTF（実時間率）と推定レイテンシを表示し、実行中にホットキーで調整できます。

要件
- macOS, Xcode Command Line Tools
- Homebrew の PortAudio: `brew install portaudio`

ビルド
- 例を有効化してビルド:
  - `cmake -S . -B build -DWORLD_BUILD_EXAMPLES=ON`
  - `cmake --build build -j`
  - PortAudio が見つかれば `build/example_bin/voice_changer_live` が生成されます。

実行
- `./build/example_bin/voice_changer_live [pitch=1.0] [formant=1.0] [fs=48000] [buffer=64] [chunk_ms=60]`
- 例（男性→女性寄せ）: `./build/example_bin/voice_changer_live 1.35 1.15 48000 64 60`
- デバイス選択: 起動時に入力/出力デバイス番号を選択（Enterで既定）
- ホットキー: `q` 終了, `z/x` ピッチ↓/↑, `c/v` フォルマント↓/↑, `n/m` chunk_ms↓/↑, `b` バイパス, `i` 入力録音, `o` 出力録音, `r` リセット
- 表示: 1秒ごとに `RTF` と推定レイテンシ（chunk, 合成待ち, I/O, 入力キュー, chunk 処理時間）

チューニングの目安
- ピッチは半音換算で ratio=2^(semitone/12)。+6半音 ≒ 1.414。
- 自然寄り: `1.18 1.08`、標準: `1.35 1.15`、強め: `1.40 1.20`。
- ドロップ/プチプチ→ `buffer=128`、`chunk_ms=80–100`。遅延短縮→ `chunk_ms=40–60`（音質とトレードオフ）。

注意
- ハウリング防止のため必ずヘッドホンを使用してください。
- レイテンシは概算（`chunk_ms + 合成待ち + I/O`）。PortAudio の時刻情報が得られる場合は I/O 時間を反映します。
- 内部で `synthesisrealtime.h` の `WorldSynthesizer` を使用し、解析用ワーカースレッドと合成コールバックで動作します。
- 録音: `i`/`o` でON/OFF。終了時に `record_in.wav` / `record_out.wav` を保存します。
