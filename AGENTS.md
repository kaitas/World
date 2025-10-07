# Repository Guidelines

## プロジェクト構成とモジュール
- `src/` コアアルゴリズム(C++)。公開ヘッダは `src/world/`。
- `tools/` WAV I/O ユーティリティ（テスト/例で使用）。
- `test/` サンプルテスト（`test.cpp`, `ctest.c`, `vaiueo2d.wav`）。
- `examples/` 例アプリ。`WORLD_BUILD_EXAMPLES=ON` でビルド。
- `build/` ビルド成果物（CMake/Make が生成）。
- `doc/`, `visualstudio20xx/` ドキュメントと Windows 用プロジェクト。

## ビルド・テスト・開発コマンド
- CMake（推奨）
  - `cmake -S . -B build -DWORLD_BUILD_TESTS=ON -DWORLD_BUILD_EXAMPLES=ON`
  - `cmake --build build -j`
  - テスト実行: `./build/tests`（有効化時）。例は `build/example_bin/<サブディレクトリ>_<名前>`。
- Makefile（簡易）
  - `make` で `./build/libworld.a` とテストを生成。
  - 実行: `./build/test test/vaiueo2d.wav out.wav [f0] [spec]`
  - クリーニング: `make clean`

## コーディング規約と命名
- Google C++ Style Guide 準拠。必要に応じ C 互換を優先。
- 例外的に許容する名称: `x`, `y`, `fs`, `f0`, `t0`, `vuv`, `tmp_*`（`styleguide.txt` 参照）。
- 配置: ヘッダは `src/world/*.h`、実装は `src/*.cpp`。ファイル名は小文字。
- 例コードは `examples/` のみを変更し、`src/` の挙動を壊さない。

## テスト方針
- フレームワークなしの実行バイナリ型テスト。ソースは `test/` に配置。
- CMake: `-DWORLD_BUILD_TESTS=ON` で有効化後、`./build/tests` を実行。
- Makefile: 主バイナリは `./build/test`、入力は `test/vaiueo2d.wav`。
- 追加時は既存の命名/配置に倣い、必要に応じて `CMakeLists.txt`/`makefile` を更新。
- カバレッジ要件は特に定めませんが、再現用の入出力例を提示してください。

## コミット & プルリクエスト
- コミット: 命令形で簡潔に。`fix:`, `feat:`, `docs:`, `build:` 等の接頭辞＋スコープ（例: `src/d4c`）。
- PR: 目的/変更点、関連 Issue、ビルド/テスト手順と結果、プラットフォーム/コンパイラ情報を記載。
- 例追加は `examples/` 内で完結させ、無関係なリファクタは別 PR に分離。

## セキュリティ/設定のヒント
- 外部秘密情報・ネット依存は不要。サンプル音声は `test/` にバージョン管理。
- 再現性確保のため CMake を標準とし、環境依存フラグはドキュメント化。

