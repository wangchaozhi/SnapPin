<div align="center">

<img src="resources/icons/png/snappin-256.png" width="96" height="96" alt="SnipMacaron Logo" />

# SnipMacaron

**Free, Open-Source, Native C++ / Qt 6 Cross-Platform Alternative to Snipaste & PixPin**  
Screenshot · Pin to Screen · Scrolling Capture · MP4/GIF Recorder · Offline PP-OCRv5 & Translation

[![Release](https://img.shields.io/github/v/release/wangchaozhi/SnipMacaron?color=007aff&label=Release)](https://github.com/wangchaozhi/SnipMacaron/releases)
[![CI](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml/badge.svg)](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20%7C%20Linux-brightgreen.svg)](https://github.com/wangchaozhi/SnipMacaron/releases)
[![Stars](https://img.shields.io/github/stars/wangchaozhi/SnipMacaron?style=flat&color=f59e0b)](https://github.com/wangchaozhi/SnipMacaron/stargazers)

**English** | [简体中文](README.zh-CN.md) | [日本語](README.ja.md)

[Download Latest](https://github.com/wangchaozhi/SnipMacaron/releases/latest) · [Features](#features) · [Shortcuts](#default-shortcuts) · [Installation](#installation)

</div>

> Built with native C++ & Qt 6 (zero Electron bloat) and a signature pastel macaron toolbar. If SnipMacaron saves you time, a ⭐ **Star** helps more people discover it!

## Why SnipMacaron?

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

| Capture & Smart Selection | Macaron Annotation Toolbar |
| :---: | :---: |
| ![Capture & Selection](docs/images/zhihu/2095581384370828615-01.jpg) | ![Annotation Tools](docs/images/zhihu/2095581384370828615-02.jpg) |
| **Offline PP-OCRv5** | **Pinned Windows & Context Menu** |
| ![Offline OCR](docs/images/zhihu/2095581384370828615-03.jpg) | ![Pinned Images & Context Menu](docs/images/zhihu/2095581384370828615-04.jpg) |

## Features

- **Smart Screenshot**: Automatic top-level window detection; hold `Cmd`/`Ctrl` for fine-grained pixel-based UI element detection (works even inside remote desktops and VMs). Edge snapping while dragging (`Alt` to disable), magnifier & color picker, multi-monitor / mixed-DPI / cross-screen selection, and accurate Windows HDR / ACM tone mapping.
- **Annotations & Beautify**: Rectangle, ellipse, line, arrow, pen, highlighter, mosaic (toggle Fill for Gaussian Blur), Spotlight, eraser, text, and numbered steps; pastel macaron palette, scroll-wheel stroke width, select/move/restyle, full undo/redo, and one-click **Beautify (`Ctrl+B`)** with rounded corners, shadow, and gradient backdrop.
- **Recording-Style Scrolling Capture**: Continuous 30 FPS capture stream (`SCStream` on macOS, `X11RegionStream` on Linux) with zero-drift bridge stitching — scroll naturally with trackpad inertia, wheel, scrollbar, or keyboard with **no Accessibility permission required**; auto-detects sticky headers/footers and static sidebars; press `Esc` anytime to cancel.
- **Screen Recording (MP4 / GIF)**: Floating control bar to switch between hardware-accelerated H.264 MP4 (with BT.709 color accuracy & automatic software fallback on Windows) and zero-dependency native GIF89a, 30/60 FPS, compression presets (High / Standard / Compact), cursor & click-ripple highlight, 3s countdown, resizable ready frame, and pause/resume.
- **Pin to Screen**: Float screenshots or clipboard images/text always on top; zoom, opacity, rotate/flip, thumbnail mode, click-through, re-edit annotations, and restore closed pins from the tray.
- **Offline OCR & Translation**: Bundled [PP-OCRv5](https://github.com/PaddlePaddle/PaddleOCR) via ONNX Runtime for offline OCR across all 3 platforms; in-place translated overlay (`T` on a pinned image to toggle original/translation) powered by macOS native offline translation, OpenAI-compatible APIs, or native Gemini APIs.
- **Polish & Productivity**: Screenshot history, customizable global hotkeys, launch at startup, system tray, built-in auto-updater, and live-switching trilingual UI (English / 简体中文 / 日本語).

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
