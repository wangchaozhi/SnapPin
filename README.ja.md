<div align="center">

<img src="resources/icons/png/snappin-256.png" width="96" height="96" alt="SnipMacaron Logo" />

# SnipMacaron

**完全無料・オープンソースのネイティブ C++ / Qt 6 製 Snipaste & PixPin 代替ツール**  
スクリーンショット · ピン留め · 録画式スクロールキャプチャ · MP4/GIF 録画 · オフライン OCR ＆ 翻訳

[![Release](https://img.shields.io/github/v/release/wangchaozhi/SnipMacaron?color=007aff&label=Release)](https://github.com/wangchaozhi/SnipMacaron/releases)
[![CI](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml/badge.svg)](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20%7C%20Linux-brightgreen.svg)](https://github.com/wangchaozhi/SnipMacaron/releases)
[![Stars](https://img.shields.io/github/stars/wangchaozhi/SnipMacaron?style=flat&color=f59e0b)](https://github.com/wangchaozhi/SnipMacaron/stargazers)

[English](README.md) | [简体中文](README.zh-CN.md) | **日本語**

[最新版をダウンロード](https://github.com/wangchaozhi/SnipMacaron/releases/latest) · [主な機能](#主な機能) · [ショートカット](#デフォルトのショートカット) · [インストール](#インストール)

</div>

> Electron 不使用の軽量ネイティブ C++ / Qt 6 製。SnipMacaron が役に立ったら、ぜひ GitHub で ⭐ **Star** を押して応援してください！

## 他ツールとの比較

| 機能 | **SnipMacaron** | Snipaste | PixPin | Flameshot |
|---|:---:|:---:|:---:|:---:|
| 無料・オープンソース (GPL-3.0) | ✅ 完全無料・OSS | ❌ クローズド（有料Pro） | ❌ クローズド（有料） | ✅ OSS |
| Windows / macOS / Linux | ✅ 3 OS ネイティブ | ⚠️ Linux は Pro のみ | ❌ Linux 非対応 | ✅ 3 OS |
| ネイティブ軽量 (C++ / Qt 6) | ✅ | ✅ | ✅ | ✅ |
| ウィンドウ／要素検出 ＋ ピン留め | ✅ | ✅ | ✅ | ⚠️ 簡易ピン留め |
| 録画式スクロールキャプチャ | ✅ | ❌ | ✅ | ❌ |
| 画面録画（ハードウェア MP4 / GIF） | ✅ | ❌ | ✅ | ❌ |
| 内蔵オフライン OCR (PP-OCRv5) ＆ 翻訳 | ✅ | ❌ | ✅（一部有料） | ❌ |
| スポットライト / ガウスぼかし / 美化 | ✅ | ⚠️ 基本注釈 | ✅ | ⚠️ 基本注釈 |

## スクリーンショット

| キャプチャと選択範囲 | マカロン注釈ツールバー |
| :---: | :---: |
| ![キャプチャと選択範囲](docs/images/zhihu/2095581384370828615-01.jpg) | ![注釈ツール](docs/images/zhihu/2095581384370828615-02.jpg) |
| **オフライン OCR** | **ピン留めとコンテキストメニュー** |
| ![オフライン OCR](docs/images/zhihu/2095581384370828615-03.jpg) | ![ピン留めとコンテキストメニュー](docs/images/zhihu/2095581384370828615-04.jpg) |

## 主な機能

- **スクリーンショット**：トップレベルウィンドウを自動認識し、`Cmd`/`Ctrl` を押しながらボタン・入力欄・テキスト領域・アイコンなどの細かい UI 要素も認識（UI Automation に依存せず画像ピクセルのみから認識するため、リモートデスクトップや仮想マシン内でも動作）。ドラッグ時のエッジスナップ（`Alt` で一時解除）、ルーペ＆カラーピッカー、マルチディスプレイ / 混在 DPI、ディスプレイをまたいだ選択、Windows HDR トーンマッピングに対応。
- **注釈とビューティファイ**：四角形、楕円、直線、矢印、ペン、マーカー、モザイク（塗りつぶし ON でガウスぼかし切替）、スポットライト（周囲を暗くして注目箇所を強調）、消しゴム、テキスト、番号スタンプ；カラーパレット、塗りつぶし、ホイールで線の太さ調整、図形の選択移動・削除・スタイル変更、アンドゥ／リドゥ、`Ctrl+B` で角丸・影・グラデーション背景のワンクリック美化。
- **スクロールキャプチャ**：選択範囲内で上下にスクロールするだけで自動結合。固定ヘッダー／フッター、マルチペインアプリの固定サイドバー、サブピクセル揺れにも対応。
- **画面録画（MP4 / GIF）**：選択範囲下にフローティングバーを表示し、MP4 / GIF 切替、フレームレート、圧縮プリセット（高画質 / 標準 / 軽量）、カーソル録画＆クリック波紋ハイライト、3 秒カウントダウン、準備中の枠ドラッグによる範囲微調整、一時停止／再開に対応。録画完了後は自動保存＆クリップボードへコピー（macOS は AVFoundation ハードウェア H.264、Windows は Media Foundation H.264、GIF は外部依存ゼロのネイティブ GIF89a エンコーダー）。
- **画面にピン留め**：スクリーンショットやクリップボードの画像／テキストを最前面にフローティング表示。拡大縮小、不透明度、回転／反転、サムネイル化、クリックスルー、再編集、閉じたピンの復元に対応。
- **オフライン OCR ＆ 翻訳**：[PP-OCRv5](https://github.com/PaddlePaddle/PaddleOCR) モデルと ONNX Runtime を内蔵し、3 プラットフォーム共通でオフライン文字認識が可能。翻訳は macOS ネイティブのオフライン翻訳に加え、OpenAI 互換および Gemini ネイティブ API（モデル一覧の自動取得・プロバイダー別 API キー安全保存）に対応し、ピン留め画像上で `T` キーにより原文／訳文を切り替え可能。
- **履歴・設定・多言語対応**：キャプチャ履歴、グローバルショートカット、ログイン時自動起動、保存設定、システムトレイ、自動アップデート、およびシステム言語連動／設定切替（简体中文 / English / 日本語）に対応。

## デフォルトのショートカット

| ショートカット | 機能 |
|---|---|
| `F1` | スクリーンショット |
| `Alt+F1` | 画面録画 |
| `F3` | クリップボードからピン留め |
| `Shift+F3` | すべてのピンを表示 / 非表示 |
| `Ctrl+F3` | カーソル下のピンのクリックスルー切替（ピン外の場合はすべて解除） |

- **キャプチャ中**：ダブルクリック / `Enter` / `Ctrl+C` コピー、`Ctrl+S` 保存、`Ctrl+Shift+S` クイック保存（`Pictures/SnipMacaron`）、`Ctrl+T` ピン留め、`Ctrl+L` スクロールキャプチャ、`Ctrl+G` 画面録画、`Ctrl+R` OCR、`Ctrl+E` 翻訳、`Ctrl+B` ビューティファイ切替、`Esc` キャンセル；`Ctrl+A` 全画面、`,` / `.` 履歴領域切替；未選択時は `Shift` で色形式（RGB / HEX）切替、`C` で色コピー。
- **注釈中**：ホイールで線の太さ調整、`Shift` で正方形／正円・45° スナップ、`Delete` で選択図形を削除。
- macOS では上記の `Ctrl` は `Command` に置き換わります。
- **ピン留め画像上**：ホイールで拡大縮小、`Ctrl`+ホイールで不透明度、`0` で原寸、`1` / `2` で回転、`3` / `4` で左右／上下反転、`Shift`+ダブルクリックでサムネイル化、`Space` で再編集、`R` で OCR、`T` で翻訳切替、ダブルクリック / `Esc` で閉じる。

## インストール

### Windows
[Releases](https://github.com/wangchaozhi/SnipMacaron/releases) から `SnipMacaron-x.y.z-windows-x64.zip` をダウンロードし、展開して `SnipMacaron.exe` を実行します。内蔵アップデーターにより新バージョンを自動ダウンロード・置換・再起動できます。

### macOS
[Releases](https://github.com/wangchaozhi/SnipMacaron/releases) から `SnipMacaron-x.y.z-macos-arm64.dmg`（macOS 14 以降・Apple Silicon）をダウンロードし、`SnipMacaron.app` を「アプリケーション」フォルダへドラッグします。

固定の自己署名証明書（`SnapPin Release`）で署名されているため、初回起動時は「システム設定 > プライバシーとセキュリティ」から許可してください。以下の権限を使用します：
- **画面収録**：スクリーンショット・録画に必須。
- **アクセシビリティ**：任意。スクロールキャプチャ時のホイール制御に使用。

### Linux
`SnipMacaron-x.y.z-linux-x86_64.AppImage` をダウンロードし、`chmod +x` を付与して実行します。Wayland 環境ではデスクトップのキーボードショートカット設定で `/path/to/SnipMacaron.AppImage <action>` を割り当ててください（`capture`、`record_capture`、`ocr_capture`、`translate_capture`、`pin_clipboard`、`toggle_pins`、`history`）。

## ソースからのビルド

Qt 6.7 以降（`Widgets`, `Network`）と CMake 3.21 以降が必要です。初回構成時に ONNX Runtime と PP-OCRv5 モデル（約 30〜80 MB・SHA256 検証済み）が `build/_deps` に自動ダウンロードされます。

**Windows (MSVC):**
```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=<Qt-dir>/msvc2022_64
cmake --build build --config Release
ctest --test-dir build -C Release
```

**macOS (Homebrew Qt):**
```bash
brew install qt cmake ninja
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=$(brew --prefix qt)
cmake --build build
open build/SnipMacaron.app
```

**Linux (例: Ubuntu 26.04):**
```bash
sudo apt install build-essential cmake ninja-build qt6-base-dev libxcb1-dev libgl-dev
cmake -S . -B build -G Ninja
cmake --build build
```

## ディレクトリ構成

| ディレクトリ | 内容 |
|---|---|
| `src/platform` | プラットフォーム抽象化と各 OS 実装（Windows DXGI/GDI、macOS ScreenCaptureKit/CGWindowList/Carbon/CGEventTap、Linux X11/Wayland） |
| `src/capture` | キャプチャオーバーレイ、フローティングツールバー、スクロール結合 |
| `src/record` | 画面録画 UI、ゼロ依存 GIF89a エンコーダー、各 OS ネイティブ MP4 エンコーダー |
| `src/annotation` | 注釈図形・ツール・アンドゥスタック |
| `src/pin` | ピン留めウィンドウと管理 |
| `src/ocr` `src/translate` | オフライン PP-OCRv5 文字認識・翻訳 |
| `src/history` `src/update` `src/app` | 履歴・自動更新・設定・国際化（i18n）・アプリケーションコンテキスト |

## ライセンス

本プロジェクトは [GNU General Public License v3.0 (GPL-3.0)](LICENSE) の下で公開されています。

Copyright © 2025–2026 [wangchaozhi](https://github.com/wangchaozhi). 再配布および派生物には原作者の著作権・ライセンス表記と変更点の明記が必要であり、同様に GPL-3.0 で公開する必要があります。
