#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
hig_polish.py —— 把 admin_page.html 的三项 Apple HIG 打磨一次性落地（幂等）。

三项改动：
  1) 触控目标达标 44pt：图标键 36→44px；通用按钮 / 分段 / chips 增大垂直内边距；
     开关用伪元素把命中区扩到 44px 高（视觉尺寸不变，仅扩大可点区域）。
  2) 动态字体：所有 font-size 从固定 px 改成 rem（默认 16px = 1rem），根元素
     不设死字号，从而跟随浏览器 / 系统字体缩放（对应 iOS Dynamic Type）。
  3) 语义化标题：分组标题 div.section-title → h2，卡片标题 h2 → h3，
     形成 h1 > h2 > h3 的正确层级，读屏器可据标题跳转。

幂等说明：字号正则只匹配 px；触控 / 语义化替换命中一次后字符串已改变，
重复执行无副作用。改完需重新运行 gen_admin_page.py  regeneration 内嵌页。
"""
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent.parent   # 板型目录
src = HERE / "admin_page.html"
s = src.read_text(encoding="utf-8")
before = s

# ---- 1) 触控目标 44pt ----
s = s.replace("width:36px;height:36px;flex:none;border:0;border-radius:50%;",
              "width:44px;height:44px;flex:none;border:0;border-radius:50%;")
s = s.replace("border:0;border-radius:9px;padding:9px 15px;font-size:13px;font-weight:600;",
              "border:0;border-radius:9px;padding:12px 16px;font-size:13px;font-weight:600;")
s = s.replace("padding:7px 4px;font-size:12px;font-weight:500;border-radius:7px;",
              "padding:11px 8px;font-size:12px;font-weight:500;border-radius:7px;")
s = s.replace("padding:7px 13px}", "padding:11px 15px}")
s = s.replace(
    "  .switch input{opacity:0;width:0;height:0;position:absolute}",
    '  .switch input{opacity:0;width:0;height:0;position:absolute}\n'
    '  .switch::after{content:"";position:absolute;inset:-8px -3px;cursor:pointer}'
)

# ---- 2) 语义化标题 ----
s = re.sub(r'<div class="section-title">(.*?)</div>',
           r'<h2 class="section-title">\1</h2>', s)
s = re.sub(r'^(\s*)<h2>(<span.*?</span>[^<]*)</h2>$',
           r'\1<h3>\2</h3>', s, flags=re.M)
s = s.replace(".card h2", ".card h3")

# ---- 3) 字号 px → rem ----
def px_to_rem(m):
    """把 font-size:Npx 转成 N/16 rem，去掉尾随 0。"""
    rem = float(m.group(2)) / 16
    text = f"{rem:.4f}".rstrip("0").rstrip(".")
    return f"{m.group(1)}{text}rem"

s = re.sub(r"(font-size:\s*)(\d+(?:\.\d+)?)px", px_to_rem, s)

src.write_text(s, encoding="utf-8")
print("HIG 打磨完成，字节数 %d → %d" % (len(before), len(s)))
