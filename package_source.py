#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
MOSS 550W 源码发布包生成脚本

由 release_build.ps1 自动调用，也可单独运行：
    python package_source.py -Version v3.0-moss

打包范围：仓库根文档、wiki/、firmware_skeleton/、工具脚本、xiaozhi-esp32 源码。
刻意排除：.git、.workbuddy、releases、xiaozhi-esp32/build、managed_components
（后两者体积大且可由 IDF 重新拉取/生成，不适合放进源码包）。
"""
import argparse
import os
import subprocess
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parent

# 顶层直接排除的目录
# .tools / ghidra_proj 是本机逆向分析工具与工程数据库（单个文件可达数百 MB），不是项目源码
SKIP_TOP = {
    '.git', '.workbuddy', 'releases', '__pycache__', '.pytest_cache',
    '.tools', 'ghidra_proj', 'node_modules', '.venv', 'venv',
}

# xiaozhi-esp32 工程内排除的目录（构建产物 / 可重新拉取的依赖）
SKIP_PROJECT_DIRS = {
    'build', 'managed_components', '.git', '__pycache__', '.pytest_cache'
}

# 不打包的文件类型
SKIP_SUFFIX = {'.pyc', '.obj', '.elf', '.log', '.tmp'}


def git_short_hash() -> str:
    """读取当前提交短号；非 git 环境时返回 unknown，不影响打包。"""
    try:
        return subprocess.check_output(
            ['git', 'rev-parse', '--short', 'HEAD'],
            cwd=str(REPO), text=True, stderr=subprocess.DEVNULL
        ).strip()
    except Exception:
        return 'unknown'


def main() -> None:
    parser = argparse.ArgumentParser(description='生成 MOSS 550W 源码发布包')
    parser.add_argument('-Version', dest='version', default='v3.0-moss',
                        help='版本号，进入包名')
    parser.add_argument('-OutDir', dest='outdir', default=None,
                        help='输出目录，默认 <仓库>/releases')
    args = parser.parse_args()

    out_dir = Path(args.outdir) if args.outdir else REPO / 'releases'
    out_dir.mkdir(parents=True, exist_ok=True)

    commit = git_short_hash()
    name = f'MOSS-550W-{args.version}-source-{commit}'
    zip_path = out_dir / f'{name}.zip'

    entries = []
    # 用 os.walk 并在原处裁剪 dirs，避免进入 build / managed_components 浪费时间
    for root, dirs, filenames in os.walk(str(REPO)):
        rel_root = Path(root).relative_to(REPO)

        if rel_root == Path('.'):
            # 仓库顶层：排除版本控制与发布产物目录
            dirs[:] = [d for d in dirs if d not in SKIP_TOP]
        elif rel_root.parts == ('xiaozhi-esp32',):
            # 编译工程顶层：排除构建产物与外部依赖
            dirs[:] = [d for d in dirs if d not in SKIP_PROJECT_DIRS]

        # 所有层级都排除 Python 缓存
        dirs[:] = [d for d in dirs if d not in {'__pycache__', '.pytest_cache'}]

        for fn in filenames:
            path = Path(root) / fn
            if path.suffix.lower() in SKIP_SUFFIX:
                continue
            entries.append((path, (rel_root / fn).as_posix()))

    readme = (
        f'MOSS 550W 源码发布包 {args.version}\n'
        f'对应提交：{commit}\n\n'
        '目录说明：\n'
        '  firmware_skeleton/   权威源码副本（板级代码、后台页面、补丁、工具）\n'
        '  xiaozhi-esp32/       编译工程（不含 build 与 managed_components）\n'
        '  wiki/                完整文档（烧录、API、硬件、MCP 等）\n'
        '  根目录 *.md / *.py / *.ps1   项目说明与辅助脚本\n\n'
        '编译发布：\n'
        '  在 ESP-IDF v6.1.1 环境运行 release_build.ps1，脚本会自动同步权威源码、\n'
        '  重新生成后台内嵌页、编译、收集 5 个 bin 并打包成可烧录固件包。\n\n'
        '注意：\n'
        '  firmware_skeleton/main/boards/esp-550w 是唯一权威副本；\n'
        '  直接改 xiaozhi-esp32 里的同名文件会在下次发布时被覆盖。\n'
    )

    with zipfile.ZipFile(zip_path, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zf.writestr(f'{name}/README.txt', readme)
        for path, rel in sorted(entries, key=lambda x: x[1]):
            zf.write(path, f'{name}/{rel}')

    print(f'源码包已生成：{zip_path}')
    print(f'包含 {len(entries)} 个文件')


if __name__ == '__main__':
    main()
