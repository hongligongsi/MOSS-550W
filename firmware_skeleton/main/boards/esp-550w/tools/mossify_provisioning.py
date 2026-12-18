#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
mossify_provisioning.py —— 配网页 MOSS 550W 科幻风换肤。

背景：
    配网门户（wifi_configuration.html / wifi_configuration_done.html）来自
    esp-wifi-connect 组件，上游是 Apple System Colors 双主题。本脚本把它们
    换肤为 MOSS 550W HUD：深空黑底 + 天眼红（品牌/危险）+ 荧光青（交互/数据）。

策略（关键）：
    只替换「设计令牌 + 品牌 Logo + 背景氛围层」，完全不动上游的 class 名、
    i18n 字典、WiFi 扫描与表单提交脚本——换肤零功能风险。因为组件 CSS 全部
    通过 var(--xxx) 取色，改令牌即可整页换肤。

用法（在项目根目录执行）：
    python firmware_skeleton/main/boards/esp-550w/tools/mossify_provisioning.py
    python firmware_skeleton/apply_provisioning_ui.py    # 写回组件 + 更新 CHECKSUMS

幂等：检测到 MOSS 标记即整体跳过，可安全重复执行。
"""

import os
import sys

# 权威副本目录（相对仓库根目录）
SRC_DIR = os.path.join(
    "firmware_skeleton", "main", "boards", "esp-550w", "provisioning"
)
HTML_FILES = ("wifi_configuration.html", "wifi_configuration_done.html")

# MOSS 换肤标记：已换肤的文件含此注释，避免二次替换把新值当旧值改坏
MOSS_MARK = "MOSS HUD"

# MOSS 之眼扫描弧：加在 </style> 前，呼应设备后台页首的旋转红色扫描线
SCAN_ARC_CSS = """
        /* MOSS 之眼扫描弧：Logo 外圈红色旋转扫描线，呼应设备后台页首身份元素 */
        .app-header .logo,.brand .logo{position:relative}
        .app-header .logo::before,.brand .logo::before{
            content:"";position:absolute;inset:-4px;border-radius:6px;pointer-events:none;
            background:conic-gradient(from 0deg,transparent 0 300deg,rgba(255,80,80,.9) 345deg,transparent 360deg);
            -webkit-mask:radial-gradient(farthest-side,transparent calc(100% - 2px),#000 calc(100% - 2px));
            mask:radial-gradient(farthest-side,transparent calc(100% - 2px),#000 calc(100% - 2px));
            animation:moss-scan 3.4s linear infinite;
        }
        @keyframes moss-scan{to{transform:rotate(360deg)}}
        @media (prefers-reduced-motion:reduce){
            .app-header .logo::before,.brand .logo::before{animation:none}
        }
"""

# 设计令牌映射：Apple 系统色 -> MOSS HUD 色
# 两文件变量集不同（done 页更精简），故逐条尝试、缺失即跳过。
TOKEN_REPLACEMENTS = [
    # 色彩模型：MOSS 只有一套深色
    ('content="light dark"', 'content="dark"'),
    ("color-scheme: light dark;", "color-scheme: dark;"),
    # 浅色主题令牌（:root）
    ("--accent: #007aff;", "--accent: #00e5ff;"),
    ("--accent-hover: #0071e3;", "--accent-hover: #5cf0ff;"),
    ("--accent-soft: rgba(0, 122, 255, 0.12);", "--accent-soft: rgba(0, 229, 255, 0.12);"),
    ("--bg-grad-1: #f2f2f7;", "--bg-grad-1: #04070d;"),
    ("--bg-grad-2: #f2f2f7;", "--bg-grad-2: #04070d;"),
    ("--surface: #ffffff;", "--surface: #0a111b;"),
    ("--surface-muted: #f2f2f7;", "--surface-muted: #0c1522;"),
    ("--border: rgba(60, 60, 67, 0.12);", "--border: rgba(0, 229, 255, 0.15);"),
    ("--border-strong: rgba(60, 60, 67, 0.24);", "--border-strong: rgba(0, 229, 255, 0.34);"),
    ("--text: #1d1d1f;", "--text: #d9e6f2;"),
    ("--text-muted: rgba(60, 60, 67, 0.60);", "--text-muted: rgba(127, 147, 168, 0.85);"),
    ("--danger: #ff3b30;", "--danger: #ff3b3b;"),
    ("--success: #34c759;", "--success: #2ee6a8;"),
    ("--radius: 16px;", "--radius: 4px;"),
    ("--radius-sm: 10px;", "--radius-sm: 4px;"),
    (
        "--shadow: 0 1px 2px rgba(0, 0, 0, 0.04), 0 6px 20px rgba(0, 0, 0, 0.05);",
        "--shadow: 0 0 0 1px rgba(0,0,0,.3), 0 10px 30px rgba(0,0,0,.35);",
    ),
    # 深色主题令牌（prefers-color-scheme: dark）——保留媒体查询以兼容系统设置
    ("--accent: #0a84ff;", "--accent: #00e5ff;"),
    ("--accent-hover: #3395ff;", "--accent-hover: #5cf0ff;"),
    ("--accent-soft: rgba(10, 132, 255, 0.18);", "--accent-soft: rgba(0, 229, 255, 0.16);"),
    ("--bg-grad-1: #000000;", "--bg-grad-1: #04070d;"),
    ("--bg-grad-2: #000000;", "--bg-grad-2: #04070d;"),
    ("--surface: #1c1c1e;", "--surface: #0a111b;"),
    ("--surface-muted: #2c2c2e;", "--surface-muted: #0c1522;"),
    ("--border: rgba(84, 84, 88, 0.48);", "--border: rgba(0, 229, 255, 0.15);"),
    ("--border-strong: rgba(120, 120, 128, 0.36);", "--border-strong: rgba(0, 229, 255, 0.34);"),
    ("--text: #ffffff;", "--text: #d9e6f2;"),
    ("--text-muted: rgba(235, 235, 245, 0.60);", "--text-muted: rgba(127, 147, 168, 0.85);"),
    ("--danger: #ff453a;", "--danger: #ff3b3b;"),
    ("--success: #30d158;", "--success: #2ee6a8;"),
    ("--shadow: none;", "--shadow: 0 0 0 1px rgba(0,0,0,.3), 0 10px 30px rgba(0,0,0,.35);"),
    # 品牌元素：Logo 从深灰方块改为 MOSS 之眼（红色径向渐变 + 红光）
    (
        "background: linear-gradient(145deg, #3a3a3c, #1d1d1f);",
        "background: radial-gradient(circle at 38% 34%, #ff7a66 0%, #e02222 45%, #550b0b 80%, #170303 100%);",
    ),
    (
        "box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.18), 0 2px 6px rgba(0, 0, 0, 0.16);",
        "box-shadow: 0 0 14px rgba(255,45,45,.5), inset 0 0 8px rgba(0,0,0,.5);",
    ),
    # HUD 直角风格：卡片/Logo 圆角收紧（done 页无 --radius 变量，需单独处理）
    ("border-radius: 18px;", "border-radius: 4px;"),
    ("border-radius: 11px;", "border-radius: 3px;"),
    # 背景氛围层：细网格 + 天眼红/荧光青双径向光晕
    (
        "background: linear-gradient(160deg, var(--bg-grad-1), var(--bg-grad-2));",
        "background:\n"
        "                repeating-linear-gradient(0deg,rgba(0,229,255,.025) 0 1px,transparent 1px 40px),\n"
        "                repeating-linear-gradient(90deg,rgba(0,229,255,.025) 0 1px,transparent 1px 40px),\n"
        "                radial-gradient(900px 420px at 80% -10%,rgba(255,59,59,.08),transparent 60%),\n"
        "                radial-gradient(700px 380px at 10% 12%,rgba(0,229,255,.06),transparent 60%),\n"
        "                linear-gradient(160deg, var(--bg-grad-1), var(--bg-grad-2));",
    ),
]


def mossify(path):
    """对单个 HTML 应用换肤，返回 (是否修改, 命中次数)。"""
    with open(path, "r", encoding="utf-8") as fp:
        raw = fp.read()

    if MOSS_MARK in raw:
        print("[跳过] 已换肤：%s" % os.path.basename(path))
        return False, 0

    text = raw
    hits = 0
    for old, new in TOKEN_REPLACEMENTS:
        count = text.count(old)
        if count:
            text = text.replace(old, new)
            hits += count

    # 品牌名染成天眼红并加红光（两文件类名一致，用前缀无关的最小匹配）
    brand_old = ".brand-name {"
    if brand_old in text:
        text = text.replace(
            brand_old,
            brand_old
            + "\n            color: #ff5a5a;\n            text-shadow: 0 0 14px rgba(255, 59, 59, .45);",
            1,
        )
        hits += 1

    if text == raw:
        print("[警告] 未命中任何替换：%s" % os.path.basename(path))
        return False, 0

    # 在 :root 前插入换肤标记与说明，便于幂等检测与后续维护
    marker = (
        "        /* " + MOSS_MARK + " · MOSS 550W 科幻风换肤"
        "（深空黑 + 天眼红 + 荧光青）；由 tools/mossify_provisioning.py 生成 */\n"
    )
    text = text.replace("        :root {", marker + "        :root {", 1)

    # 追加 MOSS 之眼扫描弧（幂等：已有则跳过）
    if "moss-scan" not in text and "</style>" in text:
        text = text.replace("</style>", SCAN_ARC_CSS + "    </style>", 1)
        hits += 1

    with open(path, "w", encoding="utf-8") as fp:
        fp.write(text)
    print("[换肤] %s：命中 %d 处替换" % (os.path.basename(path), hits))
    return True, hits


def main():
    # 从 tools/ 上溯 5 层到仓库根：tools → esp-550w → boards → main → firmware_skeleton → 根
    repo_root = os.path.abspath(
        os.path.join(os.path.dirname(__file__), "..", "..", "..", "..", "..")
    )
    src_abs = os.path.join(repo_root, SRC_DIR)
    total = 0
    for name in HTML_FILES:
        path = os.path.join(src_abs, name)
        if not os.path.isfile(path):
            print("[错误] 缺少权威副本：%s" % path)
            return 1
        changed, hits = mossify(path)
        total += hits
    print("[完成] 共应用 %d 处换肤；接着运行 apply_provisioning_ui.py 写回组件。" % total)
    return 0


if __name__ == "__main__":
    sys.exit(main())
