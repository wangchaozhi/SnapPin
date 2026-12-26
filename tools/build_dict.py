#!/usr/bin/env python3
"""从开源 ECDICT（MIT 协议）StarDict 归档构建 SnapPin 内置紧凑英汉词典（resources/dict/ecdict.bin）。

用法：
    python3 tools/build_dict.py <stardict-ecdict-2.4.2 目录> [输出文件路径]

输出格式：4 字节大端解压长度 + zlib 压缩流（可直接用 Qt 的 qUncompress 读取），
解压后按小写词条字典序排列，每行字段以 Tab 分隔：
    word<TAB>phonetic<TAB>translation<TAB>tag
其中 translation 内部换行以 '|' 编码。
"""

import os
import re
import struct
import sys
import zlib

RE_HEADER = re.compile(r"^\*\[([^\]]+)\](?:\s+-([K]?)([1-5]?))?$")
RE_FOOTER = re.compile(r"^\(([^)\d-]*?)\s*(?:(\d+|-)/(\d+|-))?\)$")
RE_VALID_WORD = re.compile(r"^[a-z][a-z0-9'\-]{0,31}$")

TAG_MAP = {
    "中": "中考",
    "高": "高考",
    "四": "CET4",
    "六": "CET6",
    "研": "考研",
    "托": "TOEFL",
    "雅": "IELTS",
    "宝": "GRE",
}


def parse_entry(raw: str):
    lines = [ln.strip() for ln in raw.splitlines()]
    phonetic = ""
    oxford = False
    collins = 0
    tags = []
    bnc = 0
    frq = 0
    trans_lines = []

    idx = 0
    if lines:
        m = RE_HEADER.match(lines[0])
        if m:
            phonetic = m.group(1).strip()
            oxford = m.group(2) == "K"
            collins = int(m.group(3)) if m.group(3) else 0
            idx = 1

    while idx < len(lines):
        ln = lines[idx]
        idx += 1
        if not ln:
            continue
        if ln.startswith("[时态]") or ln.startswith("[原型]"):
            continue
        fm = RE_FOOTER.match(ln)
        if fm and idx == len(lines):
            raw_tags = fm.group(1).strip()
            for ch in raw_tags:
                if ch in TAG_MAP and TAG_MAP[ch] not in tags:
                    tags.append(TAG_MAP[ch])
            bnc = int(fm.group(2)) if (fm.group(2) and fm.group(2).isdigit()) else 0
            frq = int(fm.group(3)) if (fm.group(3) and fm.group(3).isdigit()) else 0
            continue
        if ln.startswith("[网络]"):
            continue
        trans_lines.append(ln)

    if oxford:
        tags.insert(0, "牛津")
    elif collins >= 3:
        tags.insert(0, f"柯林斯{collins}★")

    return phonetic, trans_lines, tags, oxford, collins, bnc, frq


def build(src_dir: str, out_path: str):
    idx_path = os.path.join(src_dir, "stardict-ecdict-2.4.2.idx")
    dict_path = os.path.join(src_dir, "stardict-ecdict-2.4.2.dict")
    idx_data = open(idx_path, "rb").read()
    dict_data = open(dict_path, "rb").read()

    records = {}
    i = 0
    n = len(idx_data)
    while i < n:
        nul = idx_data.index(0, i)
        word = idx_data[i:nul].decode("utf-8", "replace")
        off, sz = struct.unpack(">II", idx_data[nul + 1 : nul + 9])
        i = nul + 9

        lower = word.lower()
        if not RE_VALID_WORD.match(lower):
            continue
        # 优先保留纯小写词条，避免全大写缩写覆盖普通单词
        if lower in records and word != lower:
            continue

        raw = dict_data[off : off + sz].decode("utf-8", "replace")
        phonetic, trans_lines, tags, oxford, collins, bnc, frq = parse_entry(raw)
        if not trans_lines:
            continue

        has_cs = any(ln.startswith("[计]") for ln in trans_lines)
        has_core = oxford or collins >= 1 or bool(tags) or (0 < bnc <= 35000) or (0 < frq <= 35000)
        is_common_word = has_cs or (phonetic and len(lower) <= 18 and "-" not in lower and "'" not in lower and (bnc > 0 or frq > 0))
        if not (has_core or is_common_word):
            continue

        # 精简每条释义最多保留 4 行、160 字符以内，优先保留通用释义与 [计] 术语
        kept = []
        for ln in trans_lines:
            if len(kept) >= 4:
                break
            clean = ln.replace("\t", " ").replace("|", " / ").strip()
            if clean:
                kept.append(clean)
        if not kept:
            continue
        trans = "|".join(kept)
        if len(trans) > 180:
            trans = trans[:179] + "…"
        tag_str = " · ".join(tags[:4])
        phon = phonetic.replace("\t", " ").strip()
        records[lower] = (phon, trans, tag_str)

    # 补充常见 UI / 开发者高频词（若原库因词频漏选，从完整索引补录）
    extra_words = {
        "screenshot", "screenshots", "settings", "preferences", "clipboard", "toolbar", "hotkey",
        "hotkeys", "shortcut", "shortcuts", "plugin", "plugins", "overlay", "tooltip", "dropdown",
        "checkbox", "scrollbar", "sidebar", "menubar", "statusbar", "workspace", "repository",
        "commit", "merge", "branch", "refactor", "deprecated", "async", "await", "callback",
        "endpoint", "payload", "token", "tokenizer", "offline", "online", "proxy", "timeout",
        "retry", "resume", "pause", "cancel", "confirm", "apply", "export", "import", "preview",
        "thumbnail", "opacity", "blur", "mosaic", "spotlight", "annotate", "annotation", "undo",
        "redo", "zoom", "rotate", "flip", "resize", "crop", "stitch", "scrolling", "recording",
        "playback", "encoder", "decoder", "quantized", "inference", "download", "downloading",
        "downloaded", "update", "updater", "installer", "uninstall", "permission", "permissions",
        "accessibility", "autostart", "tray", "notification", "notifications", "language",
        "languages", "dictionary", "translate", "translation", "translated", "translator",
        "original", "recognize", "recognition", "ocr", "font", "serif", "monospace", "italic",
        "bold", "baseline", "pixel", "pixels", "retina", "hdr", "macos", "windows", "linux",
    }
    i = 0
    while i < n:
        nul = idx_data.index(0, i)
        word = idx_data[i:nul].decode("utf-8", "replace")
        off, sz = struct.unpack(">II", idx_data[nul + 1 : nul + 9])
        i = nul + 9
        lower = word.lower()
        if lower in extra_words and lower not in records:
            raw = dict_data[off : off + sz].decode("utf-8", "replace")
            phonetic, trans_lines, tags, *_ = parse_entry(raw)
            if trans_lines:
                kept = [ln.replace("\t", " ").replace("|", " / ").strip() for ln in trans_lines[:4] if ln.strip()]
                if kept:
                    records[lower] = (phonetic.replace("\t", " ").strip(), "|".join(kept)[:180], " · ".join(tags[:4]))

    lines_out = []
    for w in sorted(records.keys()):
        phon, trans, tag_str = records[w]
        lines_out.append(f"{w}\t{phon}\t{trans}\t{tag_str}\n")

    raw_bytes = "".join(lines_out).encode("utf-8")
    compressed = zlib.compress(raw_bytes, level=9)
    # Qt qUncompress 格式：4 字节大端原始长度 + zlib 流
    payload = struct.pack(">I", len(raw_bytes)) + compressed

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(payload)

    print(f"Built {out_path}: {len(records)} words, raw={len(raw_bytes)/1024/1024:.2f} MB, compressed={len(payload)/1024/1024:.2f} MB")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <stardict-ecdict-2.4.2 dir> [out.bin]")
        sys.exit(1)
    src = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) >= 3 else "resources/dict/ecdict.bin"
    build(src, out)
