# SnipMacaron

[![Release](https://img.shields.io/github/v/release/wangchaozhi/SnipMacaron?color=007aff&label=Release)](https://github.com/wangchaozhi/SnipMacaron/releases)
[![CI](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml/badge.svg)](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20%7C%20Linux-brightgreen.svg)](https://github.com/wangchaozhi/SnipMacaron/releases)

**English** | [简体中文](README.zh-CN.md) | [日本語](README.ja.md)

**A free, open-source, native C++ / Qt 6 cross-platform alternative to [Snipaste](https://www.snipaste.com/) & PixPin** — combining screenshot, annotations & beautify, screen pinning, recording-style scrolling capture, MP4/GIF screen recording, and built-in offline PP-OCRv5 & translation (Windows / macOS / Linux, zero Electron bloat).

> If SnipMacaron saves you time, a ⭐ **Star** on GitHub helps more people discover it!

## Comparison

| Feature | **SnipMacaron** | Snipaste | PixPin | Flameshot |
|---|:---:|:---:|:---:|:---:|
| Free & Open Source (GPL-3.0) | ✅ 100% Free & OSS | ❌ Proprietary (Pro) | ❌ Proprietary (Paid) | ✅ Open Source |
| Windows / macOS / Linux | ✅ All 3 Platforms | ⚠️ Linux Pro only | ❌ No Linux | ✅ All 3 Platforms |
| Native Lightweight (C++ / Qt 6) | ✅ | ✅ | ✅ | ✅ |
| Smart Window/UI Detection & Pin | ✅ | ✅ | ✅ | ⚠️ Basic Pinning |
| Scrolling Capture (No Accessibility needed) | ✅ | ❌ | ✅ | ❌ |
| Screen Recording (Hardware MP4 / GIF) | ✅ | ❌ | ✅ | ❌ |
| Built-in Offline OCR (PP-OCRv5) & Translate | ✅ | ❌ | ✅ (Partially Paid) | ❌ |
| Spotlight / Gaussian Blur / Beautify | ✅ | ⚠️ Basic | ✅ | ⚠️ Basic |

## Screenshots

Images from the [Zhihu project showcase](https://zhuanlan.zhihu.com/p/2095581384370828615).

**Capture & Selection**

![Capture & Selection](docs/images/zhihu/2095581384370828615-01.jpg)

**Annotation Tools**

![Annotation Tools](docs/images/zhihu/2095581384370828615-02.jpg)

**Offline OCR**

![Offline OCR](docs/images/zhihu/2095581384370828615-03.jpg)

**Pinned Images & Context Menu**

![Pinned Images & Context Menu](docs/images/zhihu/2095581384370828615-04.jpg)

## Features

- **Screenshot**: Automatic top-level window detection; hold `Cmd`/`Ctrl` for fine-grained UI element detection (buttons, inputs, text blocks, icons detected purely from screenshot pixels without querying UI Automation — works even inside remote desktop / VMs). Edge snapping while dragging (hold `Alt` to disable temporarily), magnifier & color picker, multi-monitor / mixed-DPI support, cross-screen selection, and accurate HDR tone mapping on Windows.
- **Annotations**: Rectangle, ellipse, line, arrow, pen, highlighter, mosaic, eraser, text, and numbered steps; preset color palette, fill toggle (solid shapes / text background), scroll wheel to adjust stroke width; select existing shapes to move, delete, or restyle; full undo/redo.
- **Scrolling Capture**: Scroll up and down inside the selected region for automatic stitching, with support for sticky headers/footers, static sidebars in multi-pane desktop apps, and subpixel-tolerant alignment.
- **Screen Recording (MP4 / GIF)**: Floating control bar below the selected region to switch between MP4 video and GIF, frame rate, compression presets (High / Standard / Compact), and cursor recording toggle. Supports pause/resume, automatically saves and copies the file to the clipboard upon completion (hardware-accelerated H.264 via AVFoundation on macOS and Media Foundation on Windows; zero-dependency native GIF89a encoder on all platforms).
- **Pin to Screen**: Pin screenshots or clipboard images/text floating on top of all windows; supports zoom, opacity, rotation/flip, thumbnail mode, click-through mode, re-editing annotations, and restoring closed pins from the tray menu.
- **Offline OCR & Translation**: Recognize Chinese/English text from the capture toolbar, pin context menu, or global hotkeys, with editable/copyable results and in-place translated overlay rendering (press `T` on a pinned image to toggle original/translation). Bundles [PP-OCRv5](https://github.com/PaddlePaddle/PaddleOCR) models via ONNX Runtime for offline OCR across all three platforms; translation supports macOS native offline translation as well as OpenAI-compatible and native Gemini APIs (auto-fetched model list and per-provider secure API key storage).
- **History & Settings**: Screenshot history, customizable global hotkeys, launch at startup (also toggleable from the tray), capture backend selection, cursor inclusion, filename pattern / default format / JPG quality / quick-save directory, system tray, and built-in auto-updater.
- Each annotation tool remembers its last used color, stroke width, and fill state; copy an image file in Finder / File Explorer and press `F3` to pin it directly.

## Default Shortcuts

| Shortcut | Action |
|---|---|
| `F1` | Capture screenshot |
| `Alt+F1` | Record screen |
| `F3` | Pin from clipboard |
| `Shift+F3` | Hide / show all pins |
| `Ctrl+F3` | Toggle click-through for the pin under cursor (or clear all click-through pins if cursor is not over a pin) |

- **During capture**: Double-click / `Enter` / `Ctrl+C` to copy, `Ctrl+S` to save, `Ctrl+Shift+S` to quick-save to `Pictures/SnipMacaron` (no dialog), `Ctrl+T` to pin, `Ctrl+L` for scrolling capture, `Ctrl+G` for screen recording, `Ctrl+R` for OCR, `Ctrl+E` for translation, `Esc` to cancel; `Ctrl+A` for full screen, `,` / `.` to cycle previous capture regions; before selecting, press `Shift` to toggle color format (RGB / HEX) and `C` to copy color.
- **While annotating**: Scroll wheel adjusts stroke width (or selected shape's width), hold `Shift` for squares/circles and 45° snapping on lines/arrows, `Delete` removes selected shape.
- On macOS, `Ctrl` above corresponds to `Command`; `F` keys may require holding `fn` depending on keyboard settings.
- **Text tool**: `Enter` inserts a new line, `Ctrl+Enter` or clicking outside finishes editing, `Esc` cancels.
- **On a pinned image**: Scroll wheel to zoom, `Ctrl`+scroll for opacity, `0` for original size, `1` / `2` to rotate, `3` / `4` to flip horizontally/vertically, `Shift`+double-click for thumbnail mode, `Space` to edit, `R` for OCR, `T` to toggle translation, double-click / `Esc` to close.
- **Tray icon**: On Windows, left-click captures, middle-click pins clipboard, right-click opens menu; on macOS / Linux, clicking opens the menu.

## Installation

### Windows
Download `SnipMacaron-x.y.z-windows-x64.zip` from [Releases](https://github.com/wangchaozhi/SnipMacaron/releases), extract it, and run `SnipMacaron.exe`. Built-in auto-update downloads, replaces, and restarts the app automatically across all three platforms.

### macOS
Download `SnipMacaron-x.y.z-macos-arm64.dmg` (macOS 14+, Apple Silicon) from [Releases](https://github.com/wangchaozhi/SnipMacaron/releases) and drag `SnipMacaron.app` into **Applications**.
Because newer ONNX Runtime releases no longer provide Intel macOS binaries, Intel builds are discontinued starting from `0.2.41` (`0.2.40` and earlier universal builds will not auto-update to arm64 and require a one-time manual download).

The app is signed with a consistent self-signed certificate (`SnapPin Release`), so on first launch you may need to allow it under **System Settings > Privacy & Security**; granted permissions persist across future upgrades. Two permissions are used:
- **Screen Recording**: Required for capturing the screen (without it, only the desktop wallpaper is captured).
- **Accessibility**: Optional; used for scroll-wheel throttling during scrolling capture.

### Linux
Download `SnipMacaron-x.y.z-linux-x86_64.AppImage`, run `chmod +x`, and launch it. Auto-update replaces the AppImage in place. Support varies between X11 and Wayland:

| Feature | X11 | Wayland |
|---|---|---|
| Screen capture | ✅ | ✅ via `xdg-desktop-portal` |
| Window detection | ✅ | ❌ Compositor restricts reading other windows; manual selection only |
| Global hotkeys | ✅ | ❌ Bind custom shortcuts in system settings (see below) |
| Scrolling capture | ✅ | ❌ Not available |
| Control detection / scroll throttling | ❌ | ❌ |
| Free pin positioning | ✅ | ⚠️ Initial position decided by compositor; draggable afterward |
| Offline OCR | ✅ | ✅ |

On Wayland, bind custom keyboard shortcuts in your desktop settings to `/path/to/SnipMacaron.AppImage <action>`, where `<action>` can be `capture`, `record_capture`, `ocr_capture`, `translate_capture`, `pin_clipboard`, `toggle_pins`, or `history`.

## Building from Source

Requires Qt 6.7+ (`Widgets`, `Network`) and CMake 3.21+. During CMake configuration, ONNX Runtime and PP-OCRv5 models (~30–80 MB, SHA256-verified) are downloaded once into `build/_deps`.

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

To keep macOS Screen Recording and Accessibility permissions valid across local rebuilds, sign with a fixed local identity:
```bash
cmake -S . -B build -DSNAPPIN_CODESIGN_IDENTITY="SnapPin Release"
```

**Linux (e.g. Ubuntu 26.04):**
```bash
sudo apt install build-essential cmake ninja-build qt6-base-dev libxcb1-dev libgl-dev
cmake -S . -B build -G Ninja
cmake --build build
```

Pushing a `v*` tag triggers GitHub Actions to build and publish a Release.

## Project Structure

| Directory | Description |
|---|---|
| `src/platform` | Platform abstractions & implementations: Windows (DXGI / GDI capture, UI Automation, global hotkeys), macOS (ScreenCaptureKit, CGWindowList, Carbon hotkeys, CGEventTap), Linux (X11 EWMH / XGrabKey, Wayland xdg-desktop-portal) |
| `src/capture` | Capture overlay (State pattern), floating editor toolbar, scrolling stitcher & session |
| `src/record` | Region screen recorder UI, zero-dependency GIF89a encoder, and native MP4 encoders |
| `src/annotation` | Annotation shapes, tools (Strategy pattern), undo stack (Command pattern) |
| `src/pin` | Pinned image windows and lifecycle management |
| `src/ocr` `src/translate` | Offline PP-OCRv5 text recognition and screenshot translation |
| `src/history` `src/update` `src/app` | Capture history, auto-updater, settings, and application context |

## License

This project is licensed under the [GNU General Public License v3.0 (GPL-3.0)](LICENSE).

Copyright © 2025–2026 [wangchaozhi](https://github.com/wangchaozhi). Any redistribution or derivative work must retain the original copyright and license notice, state significant changes, and be distributed under GPL-3.0.
