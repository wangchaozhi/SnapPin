#!/usr/bin/env python3
"""Check that every Chinese tr("...") string in src/ is translated in resources/i18n/*.json."""

import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TR_PAT = re.compile(r'\btr\s*\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)\)')
STR_PAT = re.compile(r'"((?:[^"\\]|\\.)*)"')


def unescape_c(s: str) -> str:
    return s.replace(r"\n", "\n").replace(r"\t", "\t").replace(r"\"", '"').replace(r"\\", "\\")


def collect_source_strings() -> set[str]:
    files = []
    for ext in ("*.cpp", "*.mm", "*.h"):
        files.extend(glob.glob(os.path.join(ROOT, "src", "**", ext), recursive=True))
    result = set()
    for path in files:
        with open(path, encoding="utf-8", errors="ignore") as f:
            text = f.read()
        for m in TR_PAT.finditer(text):
            full = unescape_c("".join(STR_PAT.findall(m.group(1))))
            if re.search(r"[\u4e00-\u9fff]", full):
                result.add(full)
    return result


def main() -> int:
    source_strings = collect_source_strings()
    locale_files = sorted(glob.glob(os.path.join(ROOT, "resources", "i18n", "*.json")))
    if not locale_files:
        print("FAIL: no locale JSON files found in resources/i18n/", file=sys.stderr)
        return 1

    ok = True
    for lf in locale_files:
        name = os.path.basename(lf)
        with open(lf, encoding="utf-8") as f:
            data = json.load(f)
        missing = sorted(source_strings - set(data.keys()))
        empty = sorted(k for k, v in data.items() if not isinstance(v, str) or not v.strip())
        if missing or empty:
            ok = False
            print(f"FAIL {name}: {len(missing)} missing, {len(empty)} empty")
            for s in missing:
                print(f"  MISSING: {s!r}")
            for s in empty:
                print(f"  EMPTY:   {s!r}")
        else:
            print(f"PASS {name}: {len(data)} entries (100% of {len(source_strings)} source strings covered)")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
