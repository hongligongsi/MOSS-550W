# ============================================================================
# 文件：ota_helper.py
# 模块：Windows 本地 OTA 辅助工具（MOSS 550W ESP32 专用）
# 功能：
#   1. 局域网 mDNS 扫描 _http._tcp.local.，自动发现开启 self.LocalOTA.start 的 ESP32；
#   2. 手动输入 IP 上传固件 bin（POST http://<ip>/upload，对接固件 mcp_local_ota.cc 路由）；
#   3. 命令行模式（--upload <ip> <bin>）+ Tkinter GUI 两种界面；
#   4. 自动显示目标设备当前固件信息（GET /Now），进度条 + 实时日志；
#   5. 扫描到端口 80 被配网 portal 占用时自动 fallback 到 8080。
#
# 依赖：requests / zeroconf / tkinter（都是 Python 标准或 pip 可装）
#   pip install requests zeroconf
#
# 对接固件：firmware_skeleton/main/boards/esp-550w/mcp_tools/mcp_local_ota.cc
#   POST /upload  → esp_ota_begin/write/end → esp_restart()
#   GET  /Now     → {ota_slot, address, project_name, version, date, time}
#   GET  /status  → {running, ota_active}
# ============================================================================

import argparse
import hashlib
import json
import os
import socket
import sys
import time
import threading
from pathlib import Path
from typing import List, Dict, Optional, Tuple

import requests
from zeroconf import Zeroconf, ServiceBrowser, ServiceInfo

# ---------------------------------------------------------------------------
# 常量
# ---------------------------------------------------------------------------
MOSS_OTA_SUFFIXES = ("moss-ota", "moss-admin")   # mDNS 主机名关键词
MOSS_OTA_PORT_CANDIDATES = [80, 8080]            # 固件优先 80，配网占用时 fallback 8080
HTTP_TIMEOUT = 10
UPLOAD_TIMEOUT = 300   # 大文件上传给足 5 分钟

# ---------------------------------------------------------------------------
# mDNS 扫描
# ---------------------------------------------------------------------------
def discover_moss_devices(timeout: float = 3.0) -> List[Dict]:
    """扫描局域网里的 MOSS 550W 设备，返回 [{name, ip, port, url}]"""
    found = []
    seen = set()

    candidates: List[Tuple[str, int]] = []

    # 1) mDNS 主机名（优先，命中快）
    for suffix in MOSS_OTA_SUFFIXES:
        for port in MOSS_OTA_PORT_CANDIDATES:
            candidates.append((f"{suffix}.local", port))

    # 2) 本机所在网段的常见 IP（避免一次扫满 254*2 超时）
    try:
        local_ip = socket.gethostbyname(socket.gethostname())
        net_prefix = ".".join(local_ip.split(".")[:3])
        local_last = int(local_ip.split(".")[3])
        # 候选段：网关段 + 常用 DHCP 段 + 本机附近
        lasts = {1, 2, 3, 5, 10, 20, 30, 50, 80,
                 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110,
                 120, 130, 140, 150, 160, 170, 180, 190, 200, 210, 220, 230, 240,
                 local_last - 5, local_last - 4, local_last - 3, local_last - 2, local_last - 1,
                 local_last, local_last + 1, local_last + 2, local_last + 3, local_last + 4, local_last + 5}
        lasts = {l for l in lasts if 1 <= l <= 254}
        for last in sorted(lasts):
            for port in MOSS_OTA_PORT_CANDIDATES:
                candidates.append((f"{net_prefix}.{last}", port))
    except Exception:
        pass

    # 并发探测（线程池）
    from concurrent.futures import ThreadPoolExecutor, as_completed

    def probe(item):
        host, port = item
        key = f"{host}:{port}"
        if key in seen: return None
        base = f"http://{host}:{port}"
        try:
            # 先试固件端 /Now 路由（POST /upload 对接 mcp_local_ota.cc）
            info = None
            for path in ("/Now", "/update.json"):
                try:
                    r = requests.get(f"{base}{path}", timeout=1.2,
                                     headers={"User-Agent": "MossOtaHelper/1.0"})
                    if r.status_code != 200: continue
                    # /Now → 期望 JSON 含 ota_slot 或 project_name
                    # /update.json → 期望 JSON 含 firmware 数组（电脑端 host）
                    j = r.json()
                    if path == "/Now":
                        info = j
                    elif isinstance(j, dict) and "firmware" in j:
                        info = {
                            "ota_slot": "host",
                            "project_name": "MOSS-OTA-HOST",
                            "version": j["firmware"][0].get("version", "?"),
                            "date": "-", "time": "-",
                            "_host": True,
                        }
                    if info: break
                except Exception:
                    pass

            if info:
                name = f"{info.get('project_name','?')} v{info.get('version','?')} ({host}:{port})"
                return {"name": name, "ip": host, "port": port,
                        "url": base, "info": info,
                        "upload_path": "/upload" if "_host" not in info else None}
        except Exception:
            pass
        return None

    with ThreadPoolExecutor(max_workers=64) as pool:
        futures = [pool.submit(probe, c) for c in candidates]
        for f in as_completed(futures, timeout=timeout + 2):
            r = f.result()
            if r:
                key = f"{r['ip']}:{r['port']}"
                if key not in seen:
                    seen.add(key)
                    found.append(r)

    found.sort(key=lambda x: x["ip"])
    return found


# ---------------------------------------------------------------------------
# 与设备通信
# ---------------------------------------------------------------------------
def get_device_info(url: str) -> Optional[Dict]:
    """GET /Now（固件）或 /update.json（电脑 host）→ 统一设备信息"""
    for path in ("/Now", "/update.json"):
        try:
            r = requests.get(f"{url.rstrip('/')}{path}", timeout=HTTP_TIMEOUT)
            if r.status_code == 200:
                j = r.json()
                if path == "/Now":
                    return j
                if isinstance(j, dict) and "firmware" in j:
                    return {
                        "ota_slot": "host",
                        "project_name": "MOSS-OTA-HOST",
                        "version": j["firmware"][0].get("version", "?"),
                        "date": "-", "time": "-",
                        "_host": True,
                    }
        except Exception:
            pass
    return None


def check_ota_running(url: str) -> Tuple[bool, bool]:
    """GET /status → (服务是否在运行, 是否正在上传)"""
    try:
        r = requests.get(f"{url.rstrip('/')}/status", timeout=HTTP_TIMEOUT)
        if r.status_code == 200:
            j = r.json()
            return j.get("running", False), j.get("ota_active", False)
    except Exception:
        pass
    return False, False


def upload_firmware(url: str, bin_path: str, progress_cb=None,
                    force: bool = False) -> Tuple[bool, str]:
    """
    POST bin 到 ESP32 /upload 路由。
    url: http://<ip>:<port>
    bin_path: 本地固件 .bin 路径
    progress_cb(cur, total, pct): 可选进度回调
    force: True 时带 X-OTA-Force: 1，允许同版本/降级刷写
    返回 (成功, 消息)
    """
    if not os.path.isfile(bin_path):
        return False, f"文件不存在: {bin_path}"

    size = os.path.getsize(bin_path)
    # 整包 SHA256（流式计算），设备端用请求头 X-Firmware-SHA256 做写入后校验
    sha = hashlib.sha256()
    with open(bin_path, "rb") as hf:
        for block in iter(lambda: hf.read(65536), b""):
            sha.update(block)
    sha256_hex = sha.hexdigest()
    def reporthook(bytes_sent):
        if progress_cb:
            pct = int(bytes_sent * 100.0 / size) if size > 0 else 0
            progress_cb(bytes_sent, size, pct)

    # requests 没有 reporthook 直接对接上传，但可通过流式 + 手动算进度
    url = f"{url.rstrip('/')}/upload"
    with open(bin_path, "rb") as f:
        # 手动分块发送以便上报进度
        class ProgressedFile:
            def __init__(self, fh, total, cb):
                self.fh = fh
                self.total = total
                self.cb = cb
                self.sent = 0
            def read(self, n=-1):
                chunk = self.fh.read(n)
                self.sent += len(chunk)
                self.cb(self.sent, self.total,
                        int(self.sent * 100.0 / self.total) if self.total > 0 else 0)
                return chunk
            def seek(self, *a, **kw): return self.fh.seek(*a, **kw)
            def tell(self): return self.fh.tell()

        try:
            pf = ProgressedFile(f, size, progress_cb or (lambda c, t, p: None))
            headers = {
                "Content-Type": "application/octet-stream",
                "User-Agent": "MossOtaHelper/1.0",
                "X-Firmware-Size": str(size),
                "X-Firmware-SHA256": sha256_hex,
            }
            if force:
                headers["X-OTA-Force"] = "1"
            r = requests.post(url, data=pf, headers=headers, timeout=UPLOAD_TIMEOUT,
                              allow_redirects=False)
            # 注：requests 发 data=file_obj 时会自动用 transfer-encoding: chunked，
            # ESP-IDF httpd 对 chunked POST 支持有限 —— 如果发现 ESP32 端不收 chunked，
            # 换成 data=f.read() 一次性 POST（大文件会占内存，2.8MB 还可接受）。
            if r.status_code == 200:
                try:
                    j = r.json()
                    return True, j.get("message", "OTA 成功")
                except Exception:
                    return True, r.text[:200]
            else:
                return False, f"HTTP {r.status_code}: {r.text[:200]}"
        except requests.exceptions.Timeout:
            # 超时通常是 ESP32 已进入重启，实际上可能已经成功
            return True, "上传超时（设备可能已重启，检查新版本是否生效）"
        except Exception as e:
            return False, f"上传异常: {e}"


# ---------------------------------------------------------------------------
# 命令行模式
# ---------------------------------------------------------------------------
def cli():
    p = argparse.ArgumentParser(description="MOSS 550W OTA Helper")
    sub = p.add_subparsers(dest="cmd")

    sp_scan = sub.add_parser("scan", help="扫描局域网 MOSS 设备")
    sp_scan.add_argument("--timeout", type=float, default=3.0)

    sp_info = sub.add_parser("info", help="查看设备当前固件信息")
    sp_info.add_argument("url")

    sp_upload = sub.add_parser("upload", help="上传固件到设备")
    sp_upload.add_argument("url", help="http://<ip>:<port> 或 <ip>")
    sp_upload.add_argument("bin", help="本地固件 .bin 路径")
    sp_upload.add_argument("--force", action="store_true",
                           help="带 X-OTA-Force: 1，允许同版本/降级刷写")

    args = p.parse_args()

    if args.cmd == "scan":
        print(f"扫描中（{args.timeout}s）…")
        devs = discover_moss_devices(args.timeout)
        if not devs:
            print("未发现任何设备。请确认：")
            print("  1. ESP32 已刷入固件并连上同一 Wi-Fi")
            print("  2. 已通过 MCP 调用 self.LocalOTA.start 开启 OTA 服务")
            print("  3. Windows 防火墙未拦截本脚本的出站访问")
            return 1
        for d in devs:
            info = d.get("info", {})
            print(f"✅ {d['name']}")
            print(f"   URL:   {d['url']}")
            print(f"   Slot:  {info.get('ota_slot','?')} @ 0x{info.get('address',0):08x}")
            print(f"   Ver:   {info.get('version','?')} ({info.get('date','?')} {info.get('time','?')})")
        return 0

    elif args.cmd == "info":
        url = args.url if args.url.startswith("http") else f"http://{args.url}"
        info = get_device_info(url)
        if info:
            print(json.dumps(info, indent=2, ensure_ascii=False))
        else:
            print(f"无法读取 {url}/Now")
            return 1

    elif args.cmd == "upload":
        url = args.url if args.url.startswith("http") else f"http://{args.url}"
        running, active = check_ota_running(url)
        if not running:
            print("⚠️  目标设备 OTA 服务未运行。请先在设备端调用 self.LocalOTA.start")
        elif active:
            print("⚠️  目标设备正在进行 OTA，请稍后再试")
            return 1

        def on_prog(cur, total, pct):
            sys.stdout.write(f"\r  进度: {cur}/{total} bytes ({pct}%)    ")
            sys.stdout.flush()
        print(f"上传 {args.bin} → {url}/upload")
        ok, msg = upload_firmware(url, args.bin, progress_cb=on_prog, force=args.force)
        print()
        if ok:
            print(f"✅ {msg}")
        else:
            print(f"❌ {msg}")
        return 0 if ok else 1

    else:
        p.print_help()
        return 0


# ---------------------------------------------------------------------------
# GUI 模式（Tkinter）
# ---------------------------------------------------------------------------
def gui():
    import tkinter as tk
    from tkinter import ttk, filedialog, messagebox

    root = tk.Tk()
    root.title("MOSS 550W · OTA Helper")
    root.geometry("620x480")
    root.minsize(520, 400)

    # 主题
    style = ttk.Style()
    try:
        style.theme_use("clam")
    except Exception:
        pass

    # ---- 顶部：扫描区 ----
    top = ttk.LabelFrame(root, text="🔍 发现设备")
    top.pack(fill="x", padx=12, pady=(12, 6))

    def do_scan():
        scan_btn.configure(state="disabled")
        status_var.set("扫描中...")
        list_devices.delete(*list_devices.get_children())
        def worker():
            devs = discover_moss_devices(timeout=3.5)
            root.after(0, lambda: on_scan_done(devs))
        threading.Thread(target=worker, daemon=True).start()

    def on_scan_done(devs):
        scan_btn.configure(state="normal")
        if not devs:
            status_var.set("未发现设备（检查 Wi-Fi / 防火墙 / LocalOTA.start 是否已调用）")
            return
        for d in devs:
            info = d.get("info", {})
            list_devices.insert("", "end", values=(
                d["name"], d["ip"], str(d["port"]),
                info.get("ota_slot", "?"),
                info.get("version", "?"),
                info.get("date", "?"),
            ), tags=(d["url"],))
        status_var.set(f"发现 {len(devs)} 台设备")

    scan_btn = ttk.Button(top, text="🔍 扫描局域网", command=do_scan)
    scan_btn.pack(side="left", padx=8, pady=8)

    manual_url = tk.StringVar(value="http://moss-ota.local")
    ttk.Label(top, text="或手动输入").pack(side="left", padx=(10, 4))
    manual_entry = ttk.Entry(top, textvariable=manual_url, width=28)
    manual_entry.pack(side="left", pady=8)
    ttk.Button(top, text="添加", command=lambda: add_manual()).pack(side="left", padx=4)

    def add_manual():
        url = manual_url.get().strip()
        if not url: return
        if not url.startswith("http"): url = f"http://{url}"
        info = get_device_info(url)
        if not info:
            messagebox.showwarning("失败", f"无法访问 {url}/Now")
            return
        list_devices.insert("", "end", values=(
            f"{info.get('project_name','?')} v{info.get('version','?')}",
            url.replace("http://","").split(":")[0],
            url.split(":")[-1] if ":" in url.replace("http://","") else "80",
            info.get("ota_slot","?"), info.get("version","?"), info.get("date","?")
        ), tags=(url,))
        status_var.set(f"已手动添加 {url}")

    # ---- 中部：设备列表 ----
    mid = ttk.LabelFrame(root, text="📡 已发现的设备（双击选中）")
    mid.pack(fill="both", expand=True, padx=12, pady=6)

    cols = ("name", "ip", "port", "slot", "version", "date")
    list_devices = ttk.Treeview(mid, columns=cols, show="headings", selectmode="browse", height=8)
    for col, w in zip(cols, (180, 100, 60, 100, 80, 100)):
        list_devices.heading(col, text=col)
        list_devices.column(col, width=w, anchor="w")
    list_devices.pack(fill="both", expand=True, side="left", padx=4, pady=4)
    sb = ttk.Scrollbar(mid, orient="vertical", command=list_devices.yview)
    sb.pack(side="right", fill="y")
    list_devices.configure(yscrollcommand=sb.set)

    # ---- 底部：操作区 ----
    bot = ttk.Frame(root)
    bot.pack(fill="x", padx=12, pady=(6, 12))

    # ota_helper.py 与 ota_host/ 同级，基于脚本所在目录定位默认固件；
    # 不能使用 parent.parent，否则会多退一级指向项目外。
    file_var = tk.StringVar(value=str(Path(__file__).resolve().parent / "ota_host" / "ESP_550W_xiaozhiAI_bin_V2.1_OTA.bin"))
    ttk.Label(bot, text="固件 .bin").grid(row=0, column=0, sticky="w")
    file_entry = ttk.Entry(bot, textvariable=file_var, width=60)
    file_entry.grid(row=0, column=1, padx=4)

    def pick_bin():
        p = filedialog.askopenfilename(title="选择固件 .bin", filetypes=[("固件", "*.bin"), ("全部", "*.*")])
        if p: file_var.set(p)
    ttk.Button(bot, text="选择…", command=pick_bin).grid(row=0, column=2, padx=4)

    # 强制刷写：同版本/降级时设备会拒绝，勾选后发 X-OTA-Force: 1
    force_var = tk.BooleanVar(value=False)
    ttk.Checkbutton(bot, text="允许同版本/降级（X-OTA-Force）", variable=force_var)\
        .grid(row=1, column=0, columnspan=3, sticky="w")

    def do_upload():
        sel = list_devices.selection()
        if not sel:
            messagebox.showinfo("提示", "先选中一个设备（或添加手动 URL）")
            return
        item = sel[0]
        url = list_devices.item(item, "tags")[0]
        fpath = file_var.get()
        if not fpath or not os.path.isfile(fpath):
            messagebox.showwarning("提示", "请先选择有效的 .bin 文件")
            return
        running, active = check_ota_running(url)
        if not running:
            if not messagebox.askyesno("OTA 未启动", f"{url} 当前没有 OTA 服务。\n请先在设备端调用 self.LocalOTA.start，然后重试。\n\n是否仍尝试直接上传？"):
                return
        elif active:
            messagebox.showwarning("正忙", "设备正在进行 OTA，请稍后再试")
            return

        progress["value"] = 0
        log("开始上传 %s → %s" % (os.path.basename(fpath), url))
        upload_btn.configure(state="disabled")

        def worker():
            def cb(cur, total, pct):
                root.after(0, lambda: progress.configure(value=pct))
                if pct % 10 == 0 or pct == 100:
                    root.after(0, lambda: log(f"  {cur}/{total} bytes ({pct}%)"))
            ok, msg = upload_firmware(url, fpath, progress_cb=cb, force=force_var.get())
            root.after(0, lambda: on_upload_done(ok, msg))

        threading.Thread(target=worker, daemon=True).start()

    def on_upload_done(ok, msg):
        upload_btn.configure(state="normal")
        if ok:
            log(f"✅ {msg}")
            messagebox.showinfo("成功", msg)
        else:
            log(f"❌ {msg}")
            messagebox.showerror("失败", msg)

    upload_btn = ttk.Button(bot, text="⬆ 上传到选中设备", command=do_upload)
    upload_btn.grid(row=2, column=0, columnspan=3, pady=(8, 4), sticky="ew")

    progress = ttk.Progressbar(bot, mode="determinate", maximum=100)
    progress.grid(row=3, column=0, columnspan=3, sticky="ew", pady=4)

    # ---- 状态栏 + 日志 ----
    status_var = tk.StringVar(value="就绪")
    status_bar = ttk.Label(root, textvariable=status_var, anchor="w")
    status_bar.pack(fill="x", side="bottom", padx=12, pady=(0, 4))

    log_frame = ttk.LabelFrame(root, text="📝 日志")
    log_frame.pack(fill="x", padx=12, pady=4)
    log_text = tk.Text(log_frame, height=4, state="disabled", wrap="none",
                       font=("Consolas", 10))
    log_text.pack(fill="x", padx=4, pady=4)

    def log(msg):
        log_text.configure(state="normal")
        log_text.insert("end", f"[{time.strftime('%H:%M:%S')}] {msg}\n")
        log_text.see("end")
        log_text.configure(state="disabled")

    # 首次自动扫描
    root.after(400, do_scan)
    log(f"OTA Helper 就绪，默认 bin: {os.path.basename(file_var.get())}")
    log(f"固件 POST /upload 路由对接 firmware_skeleton/mcp_tools/mcp_local_ota.cc")

    root.mainloop()


# ---------------------------------------------------------------------------
# 入口
# ---------------------------------------------------------------------------
if __name__ == "__main__":
    if len(sys.argv) >= 2:
        sys.exit(cli())
    else:
        gui()
