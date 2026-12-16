#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
编译警告门禁（Roadmap 第六阶段「增加编译警告门禁」）

解析 idf.py build 日志，统计属于本板型目录（main/boards/esp-550w）的编译器警告，
超过允许数量（默认 0）时以非零退出码失败，用于 CI 门禁。

用法：
  python tools/check_warnings.py build.log [--max 0]
  idf.py build 2>&1 | tee build.log && python tools/check_warnings.py build.log
"""
import argparse
import re
import sys
from pathlib import Path

# 匹配形如: /path/main/boards/esp-550w/xxx.cc:123:45: warning: message
WARN_RE = re.compile(
    r"^(?P<file>[^:\r\n]+):(?P<line>\d+):(?P<col>\d+):\s*warning:\s*(?P<msg>.*)$"
)
BOARD_MARK = "boards/esp-550w"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("log", help="idf.py build 输出日志路径")
    parser.add_argument("--max", type=int, default=0, help="允许的最大警告数（默认 0）")
    args = parser.parse_args()

    log_path = Path(args.log)
    if not log_path.exists():
        print(f"[FAIL] 日志文件不存在: {log_path}")
        return 1

    warnings = []
    for line in log_path.read_text(encoding="utf-8", errors="ignore").splitlines():
        m = WARN_RE.match(line.strip())
        if not m:
            continue
        if BOARD_MARK.replace("/", "\\") in m.group("file") or BOARD_MARK in m.group("file"):
            warnings.append(f"{m.group('file')}:{m.group('line')}: {m.group('msg')}")

    if len(warnings) > args.max:
        print(f"[FAIL] board warnings={len(warnings)} (max={args.max}):")
        for w in warnings:
            print("  - " + w)
        return 1

    print(f"[OK] board warnings={len(warnings)} (max={args.max})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
