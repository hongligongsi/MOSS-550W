#!/usr/bin/env python3
"""MOSS 550W 后台数据探测工具（在本机双击运行，走本机真实网络栈）。

背景：
    后台开启了 LAN-only 白名单，只接受来自内网 IP 的请求。若在某些受限执行环境里
    出站流量被代理/NAT 改写源 IP，会被 403 拒绝；此时请在本机直接双击
    「查看后台数据.bat」运行本脚本——本机请求的源 IP 就是内网地址，不会被拦。

功能：
    1. 自动扫描局域网内开放 8080 端口的设备（也可手动指定 IP）
    2. 用默认口令登录，换取会话 token
    3. 读取 status / time / display / mqtt / security / logs / runtime-log 等只读接口
       （其中 /api/runtime-log 是 v3.1.1 起新增的固件 esp_log 环形缓冲日志）
    4. 生成中文报告 board_report.txt，运行日志同时输出易读文本行，把关键字段打印到屏幕

用法：
    python board_probe.py                # 自动扫描
    python board_probe.py 192.168.31.74  # 指定设备 IP
"""

import json
import socket
import sys
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime

PORT = 8080
PASSWORD = "moss-550w"          # 来自 config.h 的 ADMIN_DEFAULT_PASSWORD
# 只读接口清单：路径 -> 中文名（只读取，不做任何写操作）
READ_ONLY_APIS = [
    ("/api/status",   "设备状态（电量/RSSI/堆内存/运行时长/云台角度等）"),
    ("/api/time",     "时间与时区"),
    ("/api/display",  "屏幕方向/亮度"),
    ("/api/mqtt",     "MQTT / HA 配置"),
    ("/api/wakeword", "唤醒词"),
    ("/api/track",    "人形追踪"),
    ("/api/led",      "灯效"),
    ("/api/security", "安全设置（LAN-only / 只读）"),
    ("/api/logs",     "后台操作日志"),
    # 固件运行日志（最近 64 条；limit 防响应过大，支持 since/level 过滤）
    ("/api/runtime-log?limit=64", "设备运行日志（esp_log 环形缓冲）"),
]


def local_subnet() -> str:
    """探测本机内网 IP，返回其 /24 网段前缀。"""
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("192.168.31.1", 80))  # 不会真的发包，只用于让系统选源 IP
        ip = s.getsockname()[0]
        s.close()
        if ip.startswith("127."):
            raise ValueError("loopback")
        return ".".join(ip.split(".")[:3]), ip
    except Exception:
        return "192.168.31", "未知"


def scan_device(subnet: str) -> str | None:
    """扫描网段内开放 8080 端口的主机。"""
    def alive(i: int) -> str | None:
        ip = f"{subnet}.{i}"
        s = socket.socket()
        s.settimeout(0.4)
        try:
            s.connect((ip, PORT))
            return ip
        except Exception:
            return None
        finally:
            s.close()

    with ThreadPoolExecutor(max_workers=64) as ex:
        found = [x for x in ex.map(alive, range(1, 255)) if x]
    return found[0] if found else None


def request(base: str, method: str, path: str,
            body: dict | None = None, token: str | None = None):
    """用 urllib 发起请求（走本机真实网络栈），返回 (状态码, 文本)。"""
    data = json.dumps(body).encode() if body is not None else None
    headers = {"Accept": "application/json"}
    if data is not None:
        headers["Content-Type"] = "application/json"
    if token:
        headers["X-Auth-Token"] = token
    req = urllib.request.Request(base + path, data=data, headers=headers, method=method)
    # 显式禁用代理，确保走本机网卡而非任何系统代理
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(req, timeout=8) as r:
            return r.status, r.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode("utf-8", "replace")
    except Exception as e:
        return 0, str(e)


def main():
    subnet, local_ip = local_subnet()
    print(f"本机 IP：{local_ip}    扫描网段：{subnet}.0/24\n")

    # 设备 IP：命令行指定优先，否则自动扫描
    device = sys.argv[1] if len(sys.argv) > 1 else scan_device(subnet)
    if not device:
        print("未找到设备。请确认板子已连上同一个路由器，或手动指定 IP：")
        print("  python board_probe.py 192.168.31.74")
        return
    base = f"http://{device}:{PORT}"
    print(f"设备后台：{base}\n")

    # 登录
    status, text = request(base, "POST", "/api/login", {"password": PASSWORD})
    print(f"[登录] HTTP {status}")
    if status != 200:
        print("登录失败：" + text[:200])
        return
    token = json.loads(text).get("token", "")
    if not token:
        print("未拿到 token：" + text[:200])
        return

    # 逐接口读取并汇总
    report = [f"MOSS 550W 后台数据报告", f"生成时间：{datetime.now():%Y-%m-%d %H:%M:%S}",
              f"设备 IP：{device}    本机 IP：{local_ip}", "=" * 60, ""]
    for path, name in READ_ONLY_APIS:
        status, text = request(base, "GET", path, token=token)
        print(f"[{path}] HTTP {status}")
        report.append(f"■ {name}  ({path})  HTTP {status}")
        try:
            parsed = json.loads(text)
            pretty = json.dumps(parsed, ensure_ascii=False, indent=2)
        except ValueError:
            parsed = None
            pretty = text[:2000]
        report.append(pretty)
        # 运行日志额外输出易读文本行，便于直接定位启动/WiFi/后台异常
        if path.startswith("/api/runtime-log") and isinstance(parsed, dict):
            entries = parsed.get("entries", [])
            if entries:
                report.append("--- 运行日志（易读视图）---")
                for e in entries:
                    report.append(f"  #{e.get('seq', 0):>4} [{e.get('t', 0):>9.0f}ms] "
                                  f"L{e.get('lvl', 2)} {e.get('tag', '')}: {e.get('msg', '')}")
                report.append(f"--- 缓冲总数 {parsed.get('count', len(entries))}，"
                              f"最新 seq {parsed.get('latest', 0)} ---")
        report.append("")

    out = "\n".join(report)
    with open("board_report.txt", "w", encoding="utf-8") as f:
        f.write(out)
    print(f"\n完整报告已写入 board_report.txt（{len(out)} 字符）")


if __name__ == "__main__":
    main()
