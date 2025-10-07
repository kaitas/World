# ボイスチェンジャー（macOS, PortAudio）

マイク入力を取り込み、WORLD で分析 → ピッチ/フォルマント操作 → リアルタイム合成を行うデモです。RTF（実時間率）と推定レイテンシを表示し、実行中にホットキーで調整できます。

目的
- リアルタイム・ボイスチェンジの体験と調整（男性→女性プリセットなど）
- 遅延・安定性・音質のトレードオフ検証（chunk_ms / cap_ms / buffer）
- DIO と Harvest の F0 推定の速度・安定性比較（side-by-side 実行）

要件
- macOS, Xcode Command Line Tools
- Homebrew の PortAudio: `brew install portaudio`

ビルド
- 例を有効化してビルド:
  - `cmake -S . -B build -DWORLD_BUILD_EXAMPLES=ON`
  - `cmake --build build -j`
  - PortAudio が見つかれば `build/example_bin/voice_changer_live` が生成されます。

実行
- DIO 版: `./build/example_bin/voice_changer_live_dio [pitch=1.0] [formant=1.0] [fs=48000] [buffer=64] [chunk_ms=60] [cap_ms=300]`
- Harvest 版: `./build/example_bin/voice_changer_live_harvest [pitch=1.0] [formant=1.0] [fs=48000] [buffer=64] [chunk_ms=60] [cap_ms=300]`
- 例（男性→女性寄せ・安定重視）: `./build/example_bin/voice_changer_live_dio 1.35 1.15 48000 128 80 400`
- デバイス選択: 起動時に入力/出力デバイス番号を選択（Enterで既定）
- ホットキー: `q` 終了, `z/x` ピッチ↓/↑, `c/v` フォルマント↓/↑, `n/m` chunk_ms↓/↑, `g/h` cap_ms↓/↑, `a` オート調整, `b` バイパス, `i` 入力録音, `o` 出力録音, `r` リセット
- 表示: 1秒ごとに `RTF` と推定レイテンシ（chunk, 合成待ち, I/O, 入力キュー, chunk 処理時間）

チューニングの目安
- ピッチは半音換算で ratio=2^(semitone/12)。+6半音 ≒ 1.414。
- 自然寄り: `1.18 1.08`、標準: `1.35 1.15`、強め: `1.40 1.20`。
- ドロップ/プチプチ→ `buffer=128`、`chunk_ms=80–100`。遅延短縮→ `chunk_ms=40–60`（音質とトレードオフ）。

注意
- ハウリング防止のため必ずヘッドホンを使用してください。
- レイテンシは概算（`chunk_ms + 合成待ち + I/O`）。PortAudio の時刻情報が得られる場合は I/O 時間を反映します。
- 内部で `synthesisrealtime.h` の `WorldSynthesizer` と DIO（F0推定の既定）を使用し、解析用ワーカースレッドと合成コールバックで動作します。
- 録音: `i`/`o` でON/OFF。終了時に `record_in.wav` / `record_out.wav` を保存します。
- 遅延上限と終了時レポート: cap を `g/h` または引数で設定。`q` 終了時に平均RTF/遅延/バックログ、最大値、ドロップ回数などをまとめて表示し、簡単な評価と改善提案を出力します。
- 既定値: 起動時は `bypass=ON`、男性→女性向けのプリセット（`pitch≈1.35`, `formant≈1.15`）。

もっと高速にしたい人へ（TIPS）
- まずは `buffer` を 128、`chunk_ms` を 60–100 に上げてドロップを抑制。低遅延を狙う場合は `buffer=64`、`chunk_ms=40–60` で RTF≥1.0 を維持。
- CoreAudio（AudioUnit）＋ Accelerate(vDSP) FFT の採用でオーバーヘッド削減。オーディオコールバック内の動的確保は避け、事前確保・再利用。
- FFTプランの再利用、作業バッファのプーリング、App Nap 無効化なども有効。
- 解析側の負荷を下げる（frame_period をやや長く、fft_size を小さく）/ フレーム並列化の検討。

参考資料（読むべき資料）
- WORLD 公式: https://www.isc.meiji.ac.jp/~mmorise/world/index.html
- 実時間ボコーダの速度比較: https://speakerdeck.com/vrstudiolab/fftraiburariwodui-xiang-tositashi-shi-jian-vocodernosu-du-bi-jiao-number-asj2021a
- 実装TIPS（日本語）: https://note.com/reality_eng/n/nb9cf59fd9825
- Apple Accelerate in-place 1D real FFT: https://developer.apple.com/documentation/accelerate/in-place-functions-for-1d-real-fft

統計の読み方とオート調整
- 出力例
  
  [stats] RTF=1.00x, Lat≈1788.5ms (chunk=380ms, synthQ=1395.2ms, io=13.3ms, inQ=26.7ms, chunkLat=1715.0ms)
  [auto] increase chunk_ms -> 390
  [stats] RTF=1.00x, Lat≈1968.0ms (chunk=390ms, synthQ=1564.8ms, io=13.3ms, inQ=249.3ms, chunkLat=1704.7ms)
  …
  === Session Summary ===
  time=66.7s, avgRTF=1.00x, avgLat=1226.4ms, maxLat=2283.9ms, avgBacklog=985.6ms, maxBacklog=1870.6ms, cap=2000ms, drops=172, overcap=172
  評価: 遅延大（要改善）

- 各項目
  - RTF: 実時間率（1.1以上が目安）。Lat: 推定レイテンシ。
  - chunk: 解析チャンク、synthQ: 合成待ち、io: I/O 遅延、inQ: 入力FIFO、chunkLat: チャンクのキュー遅延。
  - auto 行は `chunk_ms`/`cap_ms` を自動調整したログ。
  - Session Summary は平均/最大指標と簡易評価・提案を出力します。

- 解釈の例
  - RTF≈1.00 かつ Lat≈1–2 秒 → 安定はしているが遅延が大きい（会話用途には不向き）。
  - 改善: まず `chunk_ms` を上げてドロップを抑制→RTFに余裕が出たら徐々に `chunk_ms` を下げる／解析負荷を下げる（frame_period長め、fft小さめ、fsを下げる）。
