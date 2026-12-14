#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
把 admin_page.html 转成固件可编译的 admin_page.h + admin_page.cc。

用法（在板型目录下）：
    python tools/gen_admin_page.py

为什么需要这一步：
  ESP-IDF 工程不自带 HTML 文件系统，UI 以 C++ raw string 常量编进固件最省事、
  零依赖。保留 .html 源文件方便用浏览器直接预览/修改，改完重新生成本脚本即可。

  生成物 admin_page.cc 在板型根目录，会被上游 main/CMakeLists.txt 的
  单层 file(GLOB boards/<dir>/*.cc) 自动收集，无需改 CMakeLists。
"""
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent   # 板型目录
SRC = HERE / "admin_page.html"
HDR = HERE / "admin_page.h"
SRC_CC = HERE / "admin_page.cc"
DELIM = "MOSS_HTML"   # raw string 分隔符，确保 HTML 里不出现该串


# ---------------------------------------------------------------------------
# 生成流程：
#   1) 读 admin_page.html，检查其中不含 raw string 分隔符 MOSS_HTML
#      （若出现会导致 C++ raw string 提前闭合，属致命错误，直接退出）
#   2) 写 admin_page.h：仅放 `extern const char ADMIN_PAGE_HTML[];` 声明
#   3) 写 admin_page.cc：用 R"MOSS_HTML( ... )MOSS_HTML" 包住整段 HTML
# 生成物放在板型根目录而非 tools/，因为上游 main/CMakeLists.txt 只对板型
# 目录做单层 file(GLOB boards/<dir>/*.cc)，子目录里的 .cc 不会自动参与编译。
# 幂等：每次运行都整体覆盖两个生成物，不产生增量脏数据。
# ---------------------------------------------------------------------------
def main() -> None:
    html = SRC.read_text(encoding="utf-8")
    if DELIM in html:
        raise SystemExit(f"错误：HTML 中出现了分隔符 {DELIM}，请更换分隔符")

    hdr = (
        "// 本文件由 tools/gen_admin_page.py 自动生成，请勿手改\n"
        "// 源文件：admin_page.html\n"
        "#ifndef ADMIN_PAGE_H\n"
        "#define ADMIN_PAGE_H\n\n"
        "extern const char ADMIN_PAGE_HTML[];\n\n"
        "#endif // ADMIN_PAGE_H\n"
    )
    cc = (
        "// 本文件由 tools/gen_admin_page.py 自动生成，请勿手改\n"
        "#include \"admin_page.h\"\n\n"
        f"const char ADMIN_PAGE_HTML[] = R\"{DELIM}(\n"
        f"{html}"
        f"\n){DELIM}\";\n"
    )
    HDR.write_text(hdr, encoding="utf-8")
    SRC_CC.write_text(cc, encoding="utf-8")
    print(f"生成 {HDR.name} ({len(hdr)} bytes) 与 {SRC_CC.name} ({len(cc)} bytes)")


if __name__ == "__main__":
    main()
