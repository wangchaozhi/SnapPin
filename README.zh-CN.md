<div align="center">

<img src="resources/icons/png/snappin-256.png" width="96" height="96" alt="SnipMacaron 图标" />

# SnipMacaron

**完全免费开源、原生 C++ / Qt 6 打造的跨平台 Snipaste & PixPin 替代工具**  
截图 · 标注美化 · 贴图 · 录制式长截图 · MP4/GIF 录屏 · 离线 PP-OCRv5 与原地翻译

[![Release](https://img.shields.io/github/v/release/wangchaozhi/SnipMacaron?color=007aff&label=Release)](https://github.com/wangchaozhi/SnipMacaron/releases)
[![CI](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml/badge.svg)](https://github.com/wangchaozhi/SnipMacaron/actions/workflows/ci.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20%7C%20Linux-brightgreen.svg)](https://github.com/wangchaozhi/SnipMacaron/releases)
[![Stars](https://img.shields.io/github/stars/wangchaozhi/SnipMacaron?style=flat&color=f59e0b)](https://github.com/wangchaozhi/SnipMacaron/stargazers)

[English](README.md) | **简体中文** | [日本語](README.ja.md)

[下载最新版](https://github.com/wangchaozhi/SnipMacaron/releases/latest) · [功能亮点](#功能) · [快捷键](#快捷键默认) · [安装说明](#安装)

</div>

> 原生 C++ / Qt 6 编写（无 Electron 臃肿依赖），招牌马卡龙配色工具栏。如果觉得 SnipMacaron 好用，欢迎点个 ⭐ **Star** 支持开源开发！

## 对比同类工具

| 特性 | **SnipMacaron** | Snipaste | PixPin | Flameshot |
|---|:---:|:---:|:---:|:---:|
| 开源免费（GPL-3.0） | ✅ 完全免费开源 | ❌ 闭源（Pro 收费） | ❌ 闭源（会员收费） | ✅ 开源 |
| 跨平台（Win / macOS / Linux） | ✅ 原生三端 | ⚠️ Linux 仅 Pro | ❌ 暂无 Linux | ✅ 三端 |
| 原生轻量化（C++ / Qt 6） | ✅ | ✅ | ✅ | ✅ |
| 窗口/像素级元素识别 + 贴图 | ✅ | ✅ | ✅ | ⚠️ 贴图能力较弱 |
| 录制式长截图（无需辅助功能权限） | ✅ | ❌ | ✅ | ❌ |
| 屏幕录制（MP4 硬件编码 / GIF） | ✅ | ❌ | ✅ | ❌ |
| 内置离线 OCR（PP-OCRv5）+ 翻译 | ✅ | ❌ | ✅（部分收费） | ❌ |
| 聚光灯 / 高斯模糊 / 一键美化 | ✅ | ⚠️ 基础标注 | ✅ | ⚠️ 基础标注 |

## 项目截图

| 截图与智能选区 | 马卡龙标注工具栏 |
| :---: | :---: |
| ![截图与选区](docs/images/zhihu/2095581384370828615-01.jpg) | ![标注工具](docs/images/zhihu/2095581384370828615-02.jpg) |
| **内置离线 OCR** | **贴图与右键菜单** |
| ![离线 OCR](docs/images/zhihu/2095581384370828615-03.jpg) | ![贴图与右键菜单](docs/images/zhihu/2095581384370828615-04.jpg) |

## 功能

- **智能截图**：自动识别顶层窗口，按住 `Cmd`/`Ctrl` 可按截图像素细化识别按钮、输入框、文字块与图标（不依赖 UI Automation，远程桌面/虚拟机同样有效）；边缘吸附（`Alt` 暂禁）、放大镜取色、多屏/混合 DPI/跨屏选区，以及 Windows HDR / ACM 色彩准确映射。
- **标注与一键美化**：矩形、椭圆、直线、箭头、画笔、荧光笔、马赛克（勾选填充切换高斯模糊）、聚光灯、橡皮擦、文字、序号；马卡龙色板、滚轮调粗细、选中移动/改样式、撤销重做，支持 `Ctrl+B` 一键添加圆角、阴影与渐变背景美化导出。
- **录制式长截图**：macOS 原生 `SCStream` / Linux `X11RegionStream` 30 FPS 持续采帧 + 零漂移桥接拼接，**无需辅助功能权限**，触控板惯性、滚轮、拖滚动条、键盘翻页均可自然滚动，自动剔除吸顶栏与左右侧边栏，随时按 `Esc` 退出。
- **录屏（MP4 / GIF）**：悬浮控制条一键切换 MP4 硬件编码（BT.709 标准色彩，Windows 硬件失败自动回退软编）与零依赖原生 GIF89a，支持 30/60 FPS、三档压缩预设、鼠标指针与点击波纹动效、3 秒倒计时、准备态拖边微调与暂停/继续。
- **贴图**：截图或剪贴板图文置顶贴在屏幕上，支持缩放、透明度、旋转/翻转、缩略图、鼠标穿透、二次标注及托盘恢复。
- **离线 OCR 与原地翻译**：内置 [PP-OCRv5](https://github.com/PaddlePaddle/PaddleOCR) + ONNX Runtime 三端离线识字；支持 macOS 本机离线翻译、OpenAI 兼容及 Gemini 原生 API，贴图上按 `T` 键在原文与译文间一键切换。
- **效率与多语言**：截图历史、自定义全局快捷键、开机自启、系统托盘、自动更新，以及中 / 英 / 日三语界面实时热切换。

## 快捷键（默认）

| 快捷键 | 功能 |
|---|---|
| F1 | 截图 |
| Alt+F1 | 录屏 |
| F3 | 贴剪贴板 |
| Shift+F3 | 隐藏 / 显示所有贴图 |
| Ctrl+F3 | 光标下贴图的鼠标穿透开 / 关（光标不在贴图上时取消所有贴图的穿透） |

截图时：双击 / 回车 / Ctrl+C 复制，Ctrl+S 保存，Ctrl+Shift+S 快速保存到“图片/SnipMacaron”（不弹对话框），Ctrl+T 贴图，Ctrl+L 长截图，Ctrl+G 录屏，Ctrl+R 识别文字，Ctrl+E 截图翻译，Esc 取消；
Ctrl+A 全屏，`,` / `.` 切换到之前截过的区域；未选区时 Shift 切换颜色格式（RGB / HEX），C 复制颜色。
标注时：滚轮调粗细（选中已画的标注时调它的粗细），按住 Shift 画正方形 / 圆、直线和箭头吸附 45°，Delete 删除选中的标注。
macOS 上文中的 Ctrl 均为 Command；F 键在 Mac 键盘上可能需要按住 fn。
文字工具：回车换行，Ctrl+回车或点击别处完成，Esc 取消。
贴图上：滚轮缩放，Ctrl+滚轮透明度，0 原始大小，1 / 2 旋转，3 / 4 水平 / 垂直翻转，Shift+双击缩略图，空格编辑，R 识别文字，T 切换翻译，双击 / Esc 关闭；
右键菜单或 Ctrl+F3 设置鼠标穿透（光标移到贴图上再按 Ctrl+F3 恢复），托盘“恢复关闭的贴图”找回误关的贴图（可在设置里绑定快捷键）。
托盘图标：Windows 左键截图、中键贴剪贴板、右键菜单；macOS / Linux 单击只弹出菜单。

## 安装

从 [Releases](https://github.com/wangchaozhi/SnipMacaron/releases) 下载 `SnipMacaron-x.y.z-windows-x64.zip`，解压后运行 `SnipMacaron.exe`。
新版本发布后程序会提示更新，确认后自动下载、替换并重启（三个平台都支持，重启后会提示更新结果）。

macOS（14 及以上，Apple 芯片）下载 `SnipMacaron-x.y.z-macos-arm64.dmg`，打开后把 `SnipMacaron.app` 拖到“应用程序”。
文字识别用的 ONNX Runtime 新版不再提供 Intel 版 macOS 库，所以从 0.2.41 起不再发布 Intel 版本；
0.2.40 及更早的通用版（`macos-universal`）不会自动更新到 Apple 芯片版本，需要手动下载一次。
安装包用固定的自签名证书签名（不是苹果开发者证书），第一次打开需要在“系统设置 > 隐私与安全性”里允许；之后升级时已授予的权限保持有效。程序需要两项权限（系统设置 > 隐私与安全性）：

- **屏幕录制**：截屏必需，没有时只能截到桌面壁纸
- **辅助功能**：识别窗口内的控件、长截图时接管滚动；不授权时这两项退化为只识别窗口、直接滚动

自动更新会校验新版本的签名与当前程序一致后再替换 `SnipMacaron.app`，失败时保留原版本；`.app` 所在目录没有写权限（或直接从“下载”里打开）时改为打开发布页。

Linux 下载 `SnipMacaron-x.y.z-linux-x86_64.AppImage`，`chmod +x` 后直接运行。自动更新会原地替换这个 AppImage 文件（文件名不变，快捷键命令继续有效），放在没有写权限的目录时改为打开发布页。X11 和 Wayland 会话的支持程度不同：

| | X11 | Wayland |
|---|---|---|
| 截屏 | ✅ | ✅ 通过 xdg-desktop-portal，首次使用桌面会询问是否允许 |
| 识别窗口 | ✅ | ❌ 系统不允许读取其他窗口位置，只能手动框选 |
| 全局快捷键 | ✅ | ❌ 需要在系统设置里自己绑定（见下） |
| 长截图 | ✅ | ❌ 无法连续截屏和摆放选区边框，不提供 |
| 识别控件、长截图接管滚动 | ❌ | ❌ |
| 贴图自由摆放 | ✅ | ⚠️ 初始位置由合成器决定，之后可以拖动 |
| 识别文字 | ✅ | ✅ |

Wayland 下在系统设置的键盘快捷键里添加自定义快捷键，命令填 `/路径/SnipMacaron.AppImage capture`。
可用的动作：`capture`（截图）、`record_capture`（录屏）、`ocr_capture`（截图识字）、`translate_capture`（截图翻译）、`pin_clipboard`（贴剪贴板）、`toggle_pins`（隐藏 / 显示贴图）、`history`（截图历史）。
SnipMacaron 已在运行时，这条命令只会把动作交给正在运行的实例。

## 构建

需要 Qt 6.7+（Widgets、Network）和 CMake 3.21+。配置时会下载 ONNX Runtime 和 PP-OCRv5 模型（约 30～80MB，校验 SHA256），放在构建目录的 `_deps` 里，之后不再重复下载。

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=<Qt 安装目录>/msvc2022_64
cmake --build build --config Release
ctest --test-dir build -C Release
```

macOS 上可以用 Homebrew 的 Qt：

```bash
brew install qt cmake ninja
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=$(brew --prefix qt)
cmake --build build
open build/SnipMacaron.app
```

Linux（Ubuntu 26.04 为例）：

```bash
sudo apt install build-essential cmake ninja-build qt6-base-dev libxcb1-dev libgl-dev
cmake -S . -B build -G Ninja
cmake --build build
```

macOS 的屏幕录制、辅助功能权限跟签名绑定。默认的 ad-hoc 签名每次编译都会变，权限随之失效；
本机开发时用固定的签名身份编译，授权一次即可长期有效：

```bash
cmake -S . -B build -DSNAPPIN_CODESIGN_IDENTITY="SnapPin Release"
```

推送 `v*` 标签会触发 GitHub Actions 构建并发布 Release。

## 代码结构

| 目录 | 内容 |
|---|---|
| `src/platform` | 平台接口；Windows 实现（DXGI / GDI 截屏、UI Automation、全局快捷键）、macOS 实现（ScreenCaptureKit、CGWindowList + 辅助功能、Carbon 快捷键、CGEventTap）与 Linux 实现（X11：EWMH 窗口列表、XGrabKey；Wayland：xdg-desktop-portal 截屏） |
| `src/capture` | 截图遮罩（状态模式）、工具栏、长截图拼接 |
| `src/record` | 区域录屏会话、零依赖 GIF89a 编码器与各平台原生 MP4 编码器 |
| `src/annotation` | 标注图形、工具（策略模式）、撤销栈（命令模式） |
| `src/ocr` `src/translate` | 离线 PP-OCRv5 文字识别与截图翻译 |
| `src/pin` | 贴图窗口与管理 |
| `src/history` `src/update` `src/app` | 截图历史、自动更新、设置与应用上下文 |

## 开源协议

本项目基于 [GNU General Public License v3.0 (GPL-3.0)](LICENSE) 开源。

Copyright © 2025–2026 [wangchaozhi](https://github.com/wangchaozhi). 任何再分发或基于本项目的衍生作品均须保留原作者版权与协议声明、标明修改记录，并以 GPL-3.0 开源。
