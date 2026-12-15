#!/usr/bin/env python3
# ============================================================================
# 文件：board_verify.py
# 模块：出货质检工具（方案 A + B 联合验证）
# 功能：插 USB → 一键读出芯片 MAC + eFuse BLOCK3 里的批次标记 → 对比白名单
#       不需要在板子上跑固件，只要 esptool 能连上就行（ROM bootloader 模式）。
#       用于：出货前抽检、二手板拒收、白名单维护。
# 用法：
#   python board_verify.py               # 自动扫串口
#   python board_verify.py --port COM5   # 指定端口
#   python board_verify.py --batch MOSS550WV1   # 顺便校验批次是否匹配
#   python board_verify.py --whitelist whitelist.csv  # 白名单文件路径
# 依赖：esptool（pip install esptool）
# ============================================================================

import argparse
import csv
import subprocess
import sys
import re
import os
from pathlib import Path

ROOT = Path(__file__).parent

def run_esptool(args, timeout=30):
    """调用 esptool，返回 (returncode, stdout)"""
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32c3"] + args
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, encoding="utf-8", errors="replace")
        return r.returncode, (r.stdout + r.stderr)
    except Exception as e:
        return -1, str(e)


def list_ports():
    """列出所有 COM 口"""
    import serial.tools.list_ports
    ports = list(serial.tools.list_ports.comports())
    return [p.device for p in ports]


def chip_id(port):
    """读 MAC 和 Chip ID"""
    rc, out = run_esptool(["--port", port, "--baud", "460800", "chip_id"])
    if rc != 0:
        return None, None
    mac_m = re.search(r"MAC:\s*([0-9A-Fa-f:]+)", out)
    chip_m = re.search(r"Chip id:\s*([0-9A-Fa-f]+)", out)
    return (mac_m.group(1) if mac_m else None), (chip_m.group(1) if chip_m else None)


def read_efuse_block3(port):
    """读 eFuse BLOCK3 前 8 字节，返回 (hex, ascii)"""
    rc, out = run_esptool([
        "--port", port, "--baud", "460800",
        "efuse", "read_block_data", "--block", "3", "--offset", "0", "--size", "64"
    ])
    if rc != 0:
        return None, None
    # esptool v5 输出格式：0xXXXXXXXXXXXXXXXX
    hx = None
    for line in out.splitlines():
        m = re.search(r"0x([0-9A-Fa-f]{10,16})", line.strip())
        if m: hx = m.group(1); break
    if not hx: return None, None
    # 取前 8 字节（16 hex chars）
    hx = hx[:16]
    ascii_str = ""
    for i in range(0, len(hx), 2):
        try:
            c = chr(int(hx[i:i+2], 16))
            if 0x20 <= ord(c) <= 0x7E: ascii_str += c
            else: break
        except: break
    return hx, ascii_str


def load_whitelist(path):
    """加载白名单 CSV（每行 MAC,Batch）"""
    if not path or not Path(path).is_file(): return set(), {}
    macs = set(); batches = {}
    try:
        with open(path, newline="", encoding="utf-8") as f:
            for row in csv.reader(f):
                if not row or row[0].startswith("#"): continue
                mac = row[0].strip().upper().replace(":", "")  # 统一格式 A1B2C3D4E5F6
                batch = row[1].strip() if len(row) > 1 else ""
                macs.add(mac)
                batches[mac] = batch
    except Exception as e:
        print(f"⚠️  白名单文件解析失败: {e}")
    return macs, batches


def main():
    p = argparse.ArgumentParser(description="MOSS 550W 板子质检：MAC + eFuse 批次校验")
    p.add_argument("--port", help="指定 COM 口（空则自动扫）")
    p.add_argument("--batch", help="校验目标批次号（空则不校验）")
    p.add_argument("--whitelist", default=str(ROOT / "whitelist.csv"), help="白名单 CSV 路径")
    p.add_argument("--quick", action="store_true", help="只扫已连接的第一个端口")
    args = p.parse_args()

    # 1. 选端口
    if args.port:
        ports = [args.port]
    else:
        try:
            import serial.tools.list_ports  # noqa
            ports = list_ports()
        except ImportError:
            # fallback: 用 PowerShell 枚举
            rc, out = subprocess.run(["powershell", "-Command",
                "[System.IO.Ports.SerialPort]::GetPortNames()"],
                capture_output=True, text=True)
            ports = [x.strip() for x in out.splitlines() if x.strip()]
        if not ports:
            print("❌ 没找到任何 COM 口。插板后重试。")
            sys.exit(1)
        if args.quick: ports = ports[:1]

    print(f"发现 {len(ports)} 个端口：{ports}")

    # 2. 加载白名单
    wl_macs, wl_batches = load_whitelist(args.whitelist)

    results = []
    for port in ports:
        print(f"\n🔌 检测 {port} ...")
        mac, chip = chip_id(port)
        if not mac:
            print("   ❌ 连不上板子，跳过")
            continue
        hx, marker = read_efuse_block3(port)

        mac_norm = mac.replace(":", "").upper()
        in_whitelist = mac_norm in wl_macs

        print(f"   MAC          : {mac}")
        print(f"   Chip ID      : {chip}")
        print(f"   eFuse BLOCK3 : {marker or '(空)'}  raw={hx or '(未读)'}")
        print(f"   白名单       : {'✅ 在' if in_whitelist else '❌ 不在'}")

        status = "PASS"
        if not marker:
            print(f"   🚨 此板无 board_marker → 二手板 / 非官方出货 → 激活会被拒绝")
            status = "FAIL"
        if args.batch and marker != args.batch:
            print(f"   ❌ 批次不匹配：期望 {args.batch}，实际 {marker or '(空)'}")
            status = "FAIL"
        if not in_whitelist and wl_macs:
            print(f"   🚨 MAC 未登记白名单 → 服务端激活会被拒绝（需先登记）")
            status = "WARN"

        if status == "PASS":
            print(f"   🎉 PASS — 板子可以出货")
        results.append((port, mac, chip, marker, status))

    # 3. 汇总
    print("\n" + "="*50)
    ok = sum(1 for r in results if r[4] == "PASS")
    print(f"抽检 {len(results)} 块，其中 {ok} 块 PASS")
    for port, mac, chip, marker, st in results:
        print(f"  [{st}] {port}  MAC={mac}  Batch={marker or '-'}")
    print("="*50)

    return 0 if all(r[4] == "PASS" for r in results) else 1


if __name__ == "__main__":
    sys.exit(main())
