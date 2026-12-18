#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
apply_provisioning_ui.py —— 把 MOSS 550W 定制版配网页面写回小智框架。

背景：
    esp-wifi-connect 是通过 idf_component.yml 从组件仓库拉取的 managed component，
    位于 xiaozhi-esp32/managed_components/78__esp-wifi-connect/，被 .gitignore 忽略。
    直接修改它的 assets/*.html 在 `idf.py fullclean` 或换机器重新拉组件后会丢失。

用法：
    在项目根目录（MOSS-550W/）执行：
        python firmware_skeleton/apply_provisioning_ui.py

脚本做三件事：
    1. 把 firmware_skeleton/main/boards/esp-550w/provisioning/ 下的两个品牌化 HTML
       复制到 managed component 的 assets/ 目录；
    2. 重算这两个文件的 SHA-256 与字节数，写回组件的 CHECKSUMS.json，避免
       IDF 组件管理器在构建时校验失败、把文件还原成上游原版；
    3. 打印结果供人工核对。

幂等：可重复执行；只覆盖配网相关文件，不动上游其它资源。
"""

import hashlib
import json
import os
import shutil
import sys

# 组件目录与资源文件（相对本仓库根目录的路径）
COMPONENT_DIR = os.path.join(
    "xiaozhi-esp32", "managed_components", "78__esp-wifi-connect"
)
SOURCE_DIR = os.path.join(
    "firmware_skeleton", "main", "boards", "esp-550w", "provisioning"
)
HTML_FILES = ("wifi_configuration.html", "wifi_configuration_done.html")


def sha256_of(path):
    """返回文件的 SHA-256 十六进制摘要与字节数。"""
    with open(path, "rb") as fp:
        data = fp.read()
    return hashlib.sha256(data).hexdigest(), len(data)


def main():
    # 从脚本所在位置推断仓库根目录，避免依赖调用时的工作目录
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    comp_abs = os.path.join(repo_root, COMPONENT_DIR)
    src_abs = os.path.join(repo_root, SOURCE_DIR)
    checksums_path = os.path.join(comp_abs, "CHECKSUMS.json")

    if not os.path.isdir(comp_abs):
        print("[错误] 找不到组件目录：%s" % comp_abs)
        print("       请先执行一次 idf.py build 让组件管理器拉取依赖。")
        return 1
    if not os.path.isfile(checksums_path):
        print("[错误] 找不到 CHECKSUMS.json：%s" % checksums_path)
        return 1

    # 读取 CHECKSUMS.json（保持紧凑格式最小化改动）
    with open(checksums_path, "r", encoding="utf-8") as fp:
        checks = json.load(fp)

    updated = {}
    for name in HTML_FILES:
        src = os.path.join(src_abs, name)
        dst = os.path.join(comp_abs, "assets", name)
        if not os.path.isfile(src):
            print("[错误] 缺少权威副本：%s" % src)
            return 1
        shutil.copy2(src, dst)
        digest, size = sha256_of(dst)
        updated["assets/" + name] = (digest, size)
        print("[写入] %s  (%d 字节, sha256=%s)" % (dst, size, digest[:12]))

    # 同步校验记录：遍历 files 数组，命中则更新 size/hash
    found = set()
    for entry in checks.get("files", []):
        rel = entry.get("path")
        if rel in updated:
            entry["hash"], entry["size"] = updated[rel]
            found.add(rel)
    missing = set(updated) - found
    if missing:
        print("[错误] CHECKSUMS.json 中缺少条目：%s" % ", ".join(sorted(missing)))
        return 1

    with open(checksums_path, "w", encoding="utf-8") as fp:
        json.dump(checks, fp, ensure_ascii=False, separators=(",", ":"))
    print("[完成] CHECKSUMS.json 已更新，配网页面定制已生效。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
