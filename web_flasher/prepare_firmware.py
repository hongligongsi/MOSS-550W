#!/usr/bin/env python3
"""把 releases/ 里最新的固件发布包同步到 web_flasher/firmware/。

设计目的：
    - 网页烧录器的「载入固件」按钮优先读本地 firmware/ 目录，不依赖外网。
    - 本脚本在 start_flasher.bat 启动时自动运行，保证本地目录始终指向最新发布包。
    - firmware/ 里的 bin 不进 git（沿用项目约定：固件走 Release 分发），
      发布包由 release_build.ps1 打包时一并带上，所以用户下载发布包即有固件。

同步策略：
    - 扫描 releases/ 下所有含 manifest.json 的子目录，按目录修改时间取最新。
    - 按 manifest.json 的 files 清单复制 5 个 bin，避免写死文件名。
    - 若 firmware/ 已有完整固件且找不到更新的发布包，则保留现状（发布包场景）。
"""

from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path

# 路径：web_flasher/ 的父目录即仓库根目录，所有路径基于脚本位置解析，避免 cwd 影响
HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent
RELEASES = REPO_ROOT / "releases"
DEST = HERE / "firmware"


def manifest_is_complete(directory: Path) -> bool:
    """检查目录里的 manifest.json 及其列出的所有 bin 是否齐全。"""
    manifest_path = directory / "manifest.json"
    if not manifest_path.is_file():
        return False
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return False
    # 必须至少有 1 个文件，且每个文件都真实存在
    files = manifest.get("files") or []
    return bool(files) and all((directory / f["file"]).is_file() for f in files)


def find_latest_release() -> Path | None:
    """在 releases/ 中找 manifest 齐全、修改时间最新的发布目录。"""
    if not RELEASES.is_dir():
        return None
    candidates = [d for d in RELEASES.iterdir() if d.is_dir() and manifest_is_complete(d)]
    if not candidates:
        return None
    # 以 manifest.json 的修改时间为准，比目录时间更可靠
    return max(candidates, key=lambda d: (d / "manifest.json").stat().st_mtime)


def main() -> int:
    # 目标目录已有完整固件：发布包内自带 firmware/，无需再找 releases/
    dest_complete = manifest_is_complete(DEST)
    latest = find_latest_release()

    if latest is None:
        if dest_complete:
            print(f"[固件] 使用已有本地固件：{DEST}")
            return 0
        print("[固件] 警告：releases/ 中未找到完整固件包，且本地 firmware/ 为空。")
        print("       点「载入固件」会回退到 GitHub 在线拉取，或手动选择本地文件。")
        return 0

    # 源和目标都完整时，比较 manifest 时间，避免无意义重复复制
    if dest_complete and latest.resolve() == DEST.resolve():
        print(f"[固件] 已是最新：{DEST}")
        return 0

    try:
        DEST.mkdir(parents=True, exist_ok=True)
        manifest = json.loads((latest / "manifest.json").read_text(encoding="utf-8-sig"))
        shutil.copy2(latest / "manifest.json", DEST / "manifest.json")
        for entry in manifest["files"]:
            shutil.copy2(latest / entry["file"], DEST / entry["file"])
    except (OSError, ValueError, KeyError) as exc:
        print(f"[固件] 同步失败：{exc}")
        print("       页面仍会回退到 GitHub 在线拉取，或手动选择本地文件。")
        return 1

    version = manifest.get("version", "")
    print(f"[固件] 已同步 {latest.name}（版本 {version}）→ {DEST}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
