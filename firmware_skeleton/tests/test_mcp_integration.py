#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
MCP 工具集成契约测试（不依赖 ESP-IDF / 开发板）

把 mcp_tools/*.cc 当作待集成固件源码，做静态契约校验：
  1) 35 个专有工具全部注册、名称唯一、无拼写回归、与框架内置工具不冲突；
  2) 每个工具都有非空描述与 ToolResult 回调；
  3) 参数边界（角度/方向/转速/追踪 action/kp/阈值）符合约定；
  4) 所有工具模块使用统一错误码 [E_XXX] 与 WithHint 引导；
  5) 关键功能点存在：双轴独立启动、停止/回零、天眼错误原因、OTA 自动关天眼、
     结构化工具日志（ok/ms）、NVS/编译宏签名 key 注入（不硬编码）。
用法：python tests/test_mcp_integration.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOARD = ROOT / "main" / "boards" / "esp-550w"
TOOLS = BOARD / "mcp_tools"

EXPECTED_TOOLS = {
    # 姿态控制 14
    "self.motion.get_both_angles",
    "self.motion.rotate_horizontal",
    "self.motion.rotate_vertical",
    "self.motion.rotate_both",
    "self.motion.stop",
    "self.motion.save_current_as_reset",
    "self.motion.save_current_as_wake",
    "self.motion.go_to_reset",
    "self.motion.set_speed_both",
    "self.motion.get_status",
    "self.motion.save_preset",
    "self.motion.list_presets",
    "self.motion.apply_preset",
    "self.motion.delete_preset",
    # 天眼与视觉 5
    "self.SkyEye.start",
    "self.SkyEye.stop",
    "self.SkyEye.get_status",
    "self.SkyEye.get_ip",
    "self.vision.track_person",
    # 本地 OTA 3
    "self.LocalOTA.start",
    "self.LocalOTA.stop",
    "self.LocalOTA.rollback",
    # 激活管理 2
    "self.SysKeyManager.check_device_activation",
    "self.SysKeyManager.activate_device",
    # 其他 3
    "self.system.announce_time",
    "self.system.verifyUserPwd",
    "self.system.set_wake_word",
    # v3.2.0 官方内测能力：对准阈值 / 天眼清晰度 / 屏幕灯光总开关 / 人脸跟随 5
    "self.motion.set_align_threshold",
    "self.SkyEye.set_quality",
    "self.device.set_av",
    "self.FaceFollow.start",
    "self.FaceFollow.stop",
    "self.FaceFollow.get_status",
    "self.FaceFollow.set_params",
    "self.FaceFollow.reset_params",
}

BUILTIN_TOOLS = {
    "self.audio_speaker.set_volume",
    "self.screen.set_brightness",
    "self.screen.set_theme",
    "self.camera.take_photo",
}

failures = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        failures.append(msg)


def read(p: Path) -> str:
    return p.read_text(encoding="utf-8", errors="ignore")


def main() -> int:
    tool_files = sorted(TOOLS.glob("*.cc"))
    check(len(tool_files) == 6, f"应存在 6 个 MCP 工具源文件，实际 {len(tool_files)}")

    found = []
    for p in tool_files:
        text = read(p)
        names = re.findall(r'AddTool\(\s*"([^"]+)"', text)
        found.extend((n, p.name) for n in names)
        # 描述与回调完整性：每个 AddTool 后面应能匹配到 -> ToolResult
        calls = list(re.finditer(r'AddTool\(\s*"([^"]+)"', text))
        for m in calls:
            # 描述可能较长（新增工具描述含多行参数说明），窗口放宽到 2200 字符
            tail = text[m.start():m.start() + 2200]
            check("-> ToolResult" in tail, f"{m.group(1)} 缺少 ToolResult 回调")
            check("）-> ToolResult" in tail or ") -> ToolResult" in tail,
                  f"{m.group(1)} 回调格式异常")
        # 统一错误码、引导与日志
        check("mcp_err::" in text, f"{p.name} 未使用统一错误码 mcp_err")
        check("mcp_err::WithHint" in text, f"{p.name} 未使用带引导的错误格式 WithHint")
        check("McpLogCall" in text, f"{p.name} 未记录工具调用日志")
        check("骨架占位" not in text, f"{p.name} 仍含骨架占位回调")
        check("TODO" not in text, f"{p.name} 仍含 TODO 占位")

    names = [n for n, _ in found]
    check(len(names) == len(set(names)), "存在重复注册的 MCP 工具名")
    actual = set(names)
    missing = EXPECTED_TOOLS - actual
    extra = actual - EXPECTED_TOOLS
    check(not missing, f"缺少预期工具: {sorted(missing)}")
    check(not extra, f"出现未预期工具: {sorted(extra)}")
    check(not (actual & BUILTIN_TOOLS), "板型工具与框架内置工具重名")

    stepper = read(TOOLS / "mcp_stepper.cc")
    skyeye = read(TOOLS / "mcp_skyeye.cc")
    ota = read(TOOLS / "mcp_local_ota.cc")
    motion = read(TOOLS / "mcp_motion.cc")
    syskey = read(TOOLS / "mcp_syskey.cc")
    log_cc = read(BOARD / "mcp_log.cc")

    # 参数边界
    check('Property("action", kPropertyTypeInteger, 1, 0, 1)' in skyeye,
          "track_person action 边界应为 0..1")
    check('Property("kp_x100", kPropertyTypeInteger, 150, 10, 500)' in skyeye,
          "track_person kp_x100 边界应为 10..500")
    check('Property("ki_x100", kPropertyTypeInteger, 15, 0, 500)' in skyeye
          and 'Property("kd_x100", kPropertyTypeInteger, 12, 0, 500)' in skyeye,
          "track_person ki/kd_x100 边界应为 0..500")
    check("RotateToAngles(" in read(BOARD / "person_track.cc"),
          "人形追踪应使用 RotateToAngles 闭环下发目标角")
    # 开机 0 度 + 唤醒姿态
    stepper_src = read(BOARD / "stepper_motor.cc")
    board_src = read(BOARD / "esp_550w_board.cc")
    check("RotateToWakeAngle" in stepper_src and "RotateToWakeAngle()" in board_src,
          "唤醒时应调用 StepperMotor::RotateToWakeAngle 转到唤醒姿态")
    check("开机姿态固定为 0 度" in stepper_src,
          "LoadFromNvs 应固定开机角度为 0 度（不恢复断电前角度）")
    check("Property(\"threshold\", kPropertyTypeInteger" in motion and ", 1, 99)" in motion,
          "set_wake_word threshold 边界应为 1..99")

    # 关键功能与修复
    check("RotateDual(" in stepper and "RotateDual(" in read(BOARD / "stepper_motor.cc"),
          "缺少双轴独立旋转 RotateDual 实现/调用")
    check("self.motion.stop" in stepper and "self.motion.go_to_reset" in stepper,
          "缺少 stop / go_to_reset 工具")
    check("PresetResult::kAtTarget" in stepper,
          "apply_preset 应区分已在目标附近的情况")
    check("GetSkyEyeLastError" in skyeye and "GetSkyEyeLastError" in read(TOOLS / "mcp_skyeye.h"),
          "天眼工具应能返回具体启动/停止失败原因")
    check("IsSkyEyeRunning()" in ota and "SetSkyEyeRunning(false)" in ota,
          "LocalOTA.start 应先关闭天眼释放端口")
    check("LoadHmacSecret" in syskey and "hmac_secret" in syskey,
          "签名 key 应支持 NVS/编译宏注入")
    check('"ok"' in log_cc and '"ms"' in log_cc,
          "MCP 调用日志应包含结构化 ok/ms 字段")
    check("mcp_logic::Cooldown" in skyeye and "class Cooldown" in read(BOARD / "mcp_logic.h"),
          "高频切换天眼应带 Cooldown 防抖")
    check("mcp_logic::IsValidAngle" in stepper and "mcp_logic::IsValidPresetName" in stepper,
          "姿态工具应复用 mcp_logic 参数校验")
    check("IsAxisBusy" in read(BOARD / "stepper_motor.cc"),
          "电机应按轴判断忙闲，允许水平/垂直并发")

    # ---- 时间 / 屏幕 / MQTT 配置接口静态契约 ----
    admin_cc = read(BOARD / "admin_server.cc")
    admin_html = read(BOARD / "admin_page.html")
    for route in ('"/api/time"', '"/api/display"', '"/api/mqtt"'):
        check(admin_cc.count(route) >= 2, f"后台路由 {route} 应同时注册 GET 与 POST")
    check("HandleTimeGet" in admin_cc and "HandleTimePost" in admin_cc,
          "缺少时间校准时区接口实现")
    check("HandleDisplayGet" in admin_cc and "HandleDisplayPost" in admin_cc,
          "缺少 OLED 方向/熄屏接口实现")
    check("HandleMqttGet" in admin_cc and "HandleMqttPost" in admin_cc,
          "缺少 MQTT 配置接口实现")
    check("TimeSync::GetInstance().Init()" in board_src,
          "板级构造应初始化 TimeSync")
    check("MossMqtt::GetInstance().Init()" in board_src,
          "板级构造应初始化 MossMqtt")
    check("time_logic::BuildPosixTz" in read(BOARD / "time_sync.cc"),
          "TimeSync 应通过 POSIX TZ 应用时区")
    check("IP_EVENT_STA_GOT_IP" in read(BOARD / "time_sync.cc"),
          "TimeSync 应在拿到 IP 后启动 SNTP")
    check("sntp_set_time_sync_notification_cb" in read(BOARD / "time_sync.cc"),
          "TimeSync 应注册 SNTP 同步回调")
    check("SetOrientation" in read(BOARD / "moss_oled_display.cc")
          and "SetIdleTimeoutSec" in read(BOARD / "moss_oled_display.cc"),
          "MossOledDisplay 应支持运行时方向与熄屏设置")
    mqtt_cc = read(BOARD / "moss_mqtt.cc")
    check("esp_mqtt_client_init" in mqtt_cc and "esp_mqtt_client_start" in mqtt_cc,
          "MossMqtt 应使用 esp-mqtt 客户端")
    check("MQTT_EVENT_DATA" in mqtt_cc and "PublishDiscovery" in mqtt_cc,
          "MossMqtt 应处理下行命令并发布 HA Discovery")
    for dom in ('id="tzSelect"', 'id="ntpServer"', 'id="autoSync"',
                'id="timeSave"', 'id="timeSyncNow"',
                'id="orientSeg"', 'id="idleTimeout"', 'id="displayApply"',
                'id="mqttEnabled"', 'id="mqttHost"', 'id="mqttPort"',
                'id="mqttPass"', 'id="mqttPrefix"', 'id="mqttSave"'):
        check(dom in admin_html, f"后台页面缺少控件 {dom}")
    # ---- v3.2.0 官方内测能力静态契约（后台接口 + 页面控件 + 持久化命名空间）----
    for route in ('"/api/face-follow"', '"/api/skyeye"', '"/api/motor"'):
        check(admin_cc.count(route) >= 2, f"后台路由 {route} 应同时注册 GET 与 POST（或 GET+POST）")
    for fn in ("HandleFaceFollowGet", "HandleFaceFollowPost", "HandleSkyEyeGet",
               "HandleMotorGet"):
        check(fn in admin_cc, f"缺少后台处理函数 {fn}")
    for ns in ('"moss_sw"', '"moss_face"'):
        check(ns in admin_cc, f"恢复出厂命名空间白名单缺少 {ns}")
    for dom in ('id="skyQualitySeg"', 'id="masterAv"', 'id="orientSeg"',
                'id="ffStart"', 'id="ffStop"', 'id="ffApply"', 'id="ffReset"',
                'id="alignThr"'):
        check(dom in admin_html, f"后台页面缺少控件 {dom}")
    check("DeviceSwitches::GetInstance().Init()" in board_src,
          "板级构造应初始化屏幕+灯光总开关")
    check("RegisterFaceFollowTools()" in board_src and "RegisterDeviceSwitchTools()" in board_src,
          "板级应注册人脸跟随与设备总开关 MCP 工具")
    check((BOARD / "face_follow.cc").exists() and (BOARD / "device_switches.cc").exists(),
          "缺少 face_follow / device_switches 实现文件")

    # 文档同步
    wiki = ROOT.parent / "wiki"
    rest_md = read(wiki / "REST-API.md")
    for ep in ("/api/time", "/api/display", "/api/mqtt", "/api/skyeye",
               "/api/face-follow", "/api/motor"):
        check(ep in rest_md, f"wiki/REST-API.md 缺少 {ep} 说明")
    check((wiki / "Home-Assistant.md").exists(), "缺少 Home Assistant 接入文档")

    if failures:
        print("[FAIL] MCP 集成契约测试：")
        for f in failures:
            print("  - " + f)
        return 1
    print(f"[OK] MCP 集成契约测试通过（{len(actual)} 个专有工具 + {len(BUILTIN_TOOLS)} 个框架内置）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
