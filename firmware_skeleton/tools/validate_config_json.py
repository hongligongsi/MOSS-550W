#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
板型 config.json 校验脚本（Roadmap 第六阶段「增加配置文件校验」）

校验内容：
  1) 顶层必需字段 type / target / builds
  2) target 必须为 esp32s3（ESP32-S3-WROOM-1-N16R8）
  3) type 必须与 config.h 的 ESP550W_BOARD_TYPE 一致（esp-550w）
  4) sdkconfig_append 每行必须为 KEY=VALUE 形式，且包含关键配置项
     （16MB Flash、PSRAM、自定义唤醒词）
  5) 唤醒词相关配置与 wake_word_config.h 默认值一致（pinyin / display / threshold）

用法：python tools/validate_config_json.py [路径]
退出码：0=通过，1=校验失败
"""
import json
import re
import sys
from pathlib import Path

BOARD_DIR = Path(__file__).resolve().parent.parent / "main" / "boards" / "esp-550w"
DEFAULT_JSON = BOARD_DIR / "config.json"
CONFIG_H = BOARD_DIR / "config.h"
WAKE_H = BOARD_DIR / "wake_word_config.h"

REQUIRED_KEYS = ["type", "target", "builds"]
REQUIRED_SDKLINES = [
    "CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y",
    "CONFIG_SPIRAM=y",
    "CONFIG_USE_CUSTOM_WAKE_WORD=y",
]
LINE_RE = re.compile(r"^[A-Za-z0-9_]+=.+$")


def validate(path: Path) -> list:
    """返回错误列表（空列表=通过）"""
    errors = []
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:  # noqa: BLE001
        return [f"JSON 解析失败: {exc}"]

    for key in REQUIRED_KEYS:
        if key not in data:
            errors.append(f"缺少顶层字段: {key}")

    if data.get("target") != "esp32s3":
        errors.append(f"target 应为 esp32s3，实际为 {data.get('target')!r}")

    # 与 config.h 的板型标识交叉校验
    if CONFIG_H.exists():
        text = CONFIG_H.read_text(encoding="utf-8", errors="ignore")
        m = re.search(r'#define\s+ESP550W_BOARD_TYPE\s+"([^"]+)"', text)
        if m and data.get("type") != m.group(1):
            errors.append(f"type={data.get('type')!r} 与 config.h 中 {m.group(1)!r} 不一致")

    builds = data.get("builds")
    if not isinstance(builds, list) or not builds:
        errors.append("builds 必须为非空数组")
        return errors

    sdk_lines = []
    for idx, build in enumerate(builds):
        if not isinstance(build, dict):
            errors.append(f"builds[{idx}] 不是对象")
            continue
        if not build.get("name"):
            errors.append(f"builds[{idx}] 缺少 name")
        append = build.get("sdkconfig_append", [])
        if not isinstance(append, list):
            errors.append(f"builds[{idx}].sdkconfig_append 必须为数组")
            continue
        for line in append:
            if not isinstance(line, str) or not LINE_RE.match(line):
                errors.append(f"builds[{idx}] 非法 sdkconfig 行: {line!r}")
            else:
                sdk_lines.append(line)

    for required in REQUIRED_SDKLINES:
        if required not in sdk_lines:
            errors.append(f"缺少必需 sdkconfig 配置: {required}")

    # 唤醒词一致性校验
    if WAKE_H.exists():
        wh = WAKE_H.read_text(encoding="utf-8", errors="ignore")
        pm = re.search(r'DefaultPinyin\(\)\s*\{\s*return\s*"([^"]*)"', wh)
        tm = re.search(r'DefaultThreshold\(\)\s*\{\s*return\s*(\d+)', wh)
        if pm:
            want = f'CONFIG_CUSTOM_WAKE_WORD="{pm.group(1)}"'
            if want not in sdk_lines:
                errors.append(f"唤醒词拼音与 wake_word_config.h 不一致，应为 {want}")
        if tm:
            want_t = f"CONFIG_CUSTOM_WAKE_WORD_THRESHOLD={tm.group(1)}"
            if want_t not in sdk_lines:
                errors.append(f"唤醒词阈值与 wake_word_config.h 不一致，应为 {want_t}")

    return errors


def main() -> int:
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_JSON
    errors = validate(path)
    if errors:
        print(f"[FAIL] {path}")
        for e in errors:
            print("  - " + e)
        return 1
    print(f"[OK] {path} 校验通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
