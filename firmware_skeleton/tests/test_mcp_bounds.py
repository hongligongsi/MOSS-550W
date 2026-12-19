#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
MCP 工具参数边界与占位静态检查（Roadmap 第五/六阶段）

不依赖 ESP-IDF，直接解析源码做回归校验：
  1) mcp_tools 下不应再出现「骨架占位」回调
  2) 电机角度参数边界为 1..360，方向为 -1..1，转速为 0..15
  3) 关键工具回调使用统一错误码前缀 [E_XXX]
  4) 本地 OTA 具备上传校验/进度/回滚相关实现
用法：python tests/test_mcp_bounds.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOARD = ROOT / "main" / "boards" / "esp-550w"
TOOLS = BOARD / "mcp_tools"

failures = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        failures.append(msg)


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="ignore")


def main() -> int:
    # 1) 占位检查
    for p in TOOLS.glob("*.cc"):
        text = read(p)
        check("骨架占位" not in text, f"{p.name} 仍含骨架占位回调")

    # 2) 参数边界检查（mcp_stepper.cc）
    stepper = read(TOOLS / "mcp_stepper.cc")
    # angle 属性声明：Property("angle", kPropertyTypeInteger, 1, 360)
    angle_bounds = re.findall(
        r'Property\("angle",\s*kPropertyTypeInteger,\s*(\d+),\s*(\d+)\)', stepper
    )
    check(len(angle_bounds) >= 2, "rotate_horizontal/vertical 缺少 angle 边界声明")
    for lo, hi in angle_bounds:
        check(lo == "1" and hi == "360", f"angle 边界应为 1..360，实际 {lo}..{hi}")

    dir_bounds = re.findall(
        r'Property\("direction",\s*kPropertyTypeInteger,\s*(-?\d+),\s*(-?\d+)\)', stepper
    )
    check(len(dir_bounds) >= 2, "缺少 direction 边界声明")
    for lo, hi in dir_bounds:
        check(lo == "-1" and hi == "1", f"direction 边界应为 -1..1，实际 {lo}..{hi}")

    check('Property("rpm", kPropertyTypeInteger, 5, 0, 15)' in stepper,
          "set_speed_both 的 rpm 边界应为 0..15")

    # 回调内再做一次越界校验（Property 边界只是提示，模型仍可能越界）
    check("角度无效：必须为 1-360" in stepper, "缺少角度越界运行时校验")
    check("转速无效：必须为0-15RPM" in stepper, "缺少转速越界运行时校验")

    # 3) 错误码使用
    check("mcp_err::" in stepper, "mcp_stepper.cc 未使用统一错误码 mcp_err")
    for name in ("mcp_stepper.cc", "mcp_skyeye.cc", "mcp_motion.cc", "mcp_local_ota.cc"):
        text = read(TOOLS / name)
        check("mcp_err::" in text, f"{name} 未使用统一错误码")
        check("McpLogCall" in text, f"{name} 未记录工具调用日志")

    # 4) OTA 关键能力
    ota = read(TOOLS / "mcp_local_ota.cc")
    for needle, desc in [
        ("ParseImageHeader", "镜像头解析"),
        ("SizeFits", "大小校验"),
        ("CompareVersions", "版本校验"),
        ("X-Firmware-SHA256", "整包 SHA256 校验"),
        ("esp_ota_set_boot_partition", "设置启动分区"),
        ("esp_ota_abort", "失败回滚(abort)"),
        ("HandleRollback", "/rollback 路由"),
        ("ota_percent", "进度上报"),
        ("OTA_CHANNEL_NAME", "自定义 OTA 通道标识"),
    ]:
        check(needle in ota, f"mcp_local_ota.cc 缺少 {desc} ({needle})")
    for needle in ("LocalOtaSessionBegin", "LocalOtaSessionWrite", "LocalOtaSessionFinish",
                   'HTTP_OPTIONS, HandleOtaOptions', '"/*"'):
        check(needle in ota, f"mcp_local_ota.cc 缺少共享会话/CORS 能力 ({needle})")

    admin = read(BOARD / "admin_server.cc")
    for endpoint in ("/api/ota/upload", "/api/ota/url", "/api/ota/status"):
        check(endpoint in admin, f"admin_server.cc 缺少 {endpoint}")
    page = read(BOARD / "admin_page.html")
    check('id="otaCard"' in page and "固件升级" in page,
          "admin_page.html 缺少固件升级卡")
    hosted = read(ROOT.parent / "ota_host" / "index.html")
    for needle in ("推送到设备", "crypto.subtle.digest", "X-Firmware-SHA256", "'/upload'"):
        check(needle in hosted, f"ota_host/index.html 缺少推送能力 ({needle})")

    if failures:
        print("[FAIL] MCP/OTA 静态检查：")
        for f in failures:
            print("  - " + f)
        return 1
    print("[OK] MCP 参数边界与 OTA 能力静态检查通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
