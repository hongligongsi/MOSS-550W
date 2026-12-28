// ============================================================================
// 文件：mcp_tools/mcp_stepper.cc
// 模块：姿态控制 MCP 工具（14 个：7 基础 + 状态 + 停止 + 回零 + 4 预设）
// 职责：注册 get_both_angles / rotate_horizontal / rotate_vertical / rotate_both /
//       save_current_as_reset / save_current_as_wake / set_speed_both /
//       get_status / stop / go_to_reset / save_preset / list_presets / apply_preset /
//       delete_preset。
// 依据：反编译 FUN_4201f5a8 与字符串："转速无效：必须为0-15RPM"、
//       "水平旋转电机正忙，请稍后再试"、"已将当前位置设为复位基准点 (水平: ... , 垂直: ...)"。
// 依赖：mcp_server.h、mcp_error.h、../mcp_logic.h、mcp_log.h、../stepper_motor.h。
// 注意：工具名前缀 self.motion. 必须与小智云端智能体配置一致，改名会导致云端调用失败；
//       返回体统一用 [E_XXX] 错误码前缀，便于日志与自动化测试识别；
//       旋转类工具异步立即返回"已启动"，实际转动由 esp_timer 在后台完成。
// ============================================================================
#include "mcp_stepper.h"
#include "mcp_server.h"
#include "mcp_error.h"
#include "../mcp_logic.h"
#include "../mcp_log.h"
#include "../stepper_motor.h"
#include <esp_log.h>

#include <cstdio>
#include <string>

namespace {
int ElapsedMs(int64_t start_ms) {
    int64_t d = McpUptimeMs() - start_ms;
    if (d < 0) d = 0;
    if (d > 0x7FFFFFFF) d = 0x7FFFFFFF;
    return static_cast<int>(d);
}
}  // namespace

// ============================================================================
// 姿态控制 MCP 工具 —— 对应反编译 FUN_4201f5a8
// ----------------------------------------------------------------------------
// 从伪代码与字符串还原的真实参数规则（报告第 7.3 节）：
//   set_speed_both:   rpm = 1-15  ("转速无效：必须为0-15RPM")
//   水平旋转:         angle=1-360, direction: -1=向右, +1=向左
//   垂直旋转:         angle=1-360, direction: -1=向下, +1=向上
//   忙检测:           "水平旋转电机正忙，请稍后再试" / "有电机正忙，请稍后再试"
//   基准保存:         "已将当前位置设为复位基准点 (水平: ... , 垂直: ...)"
// ============================================================================
void RegisterStepperTools() {
    auto& mcp = McpServer::GetInstance();
    auto& motor = StepperMotor::GetInstance();

    // 1. get_both_angles —— 读取当前水平/垂直角度
    mcp.AddTool("self.motion.get_both_angles",
        "获取云台当前的水平和垂直角度，返回角度数值",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            float h = 0, v = 0;
            motor.GetAngles(h, v);
            char buf[64];
            snprintf(buf, sizeof(buf), "水平角度: %.1f°, 垂直角度: %.1f°", h, v);
            return std::string(buf);
        });

    // 2. rotate_horizontal —— 水平旋转（仅检查水平轴占用，允许与垂直轴并发）
    mcp.AddTool("self.motion.rotate_horizontal",
        "让云台水平旋转指定角度。direction=-1向右，direction=1向左；异步启动，可调用 get_status 查询进度",
        PropertyList({
            Property("angle", kPropertyTypeInteger, 1, 360),
            Property("direction", kPropertyTypeInteger, -1, 1),  // 方向范围 [-1,+1]
        }),
        [&motor](const PropertyList& p) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            int angle = p["angle"].value<int>();
            int dir = mcp_logic::NormalizeDirection(p["direction"].value<int>());
            if (!mcp_logic::IsValidAngle(angle)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam, "角度无效：必须为 1-360",
                                         "angle 取 1-360 整数，direction 取 -1(向右) 或 1(向左)");
            }
            if (motor.IsAxisBusy(StepperMotor::Axis::Horizontal)) {
                return mcp_err::WithHint(mcp_err::kMotorBusy, "水平旋转电机正忙，请稍后再试",
                                         "可调用 self.motion.get_status 查看状态，或 self.motion.stop 停止");
            }
            bool ok = motor.RotateAxis(StepperMotor::Axis::Horizontal, angle, dir);
            McpLogCall("self.motion.rotate_horizontal",
                       "angle=" + std::to_string(angle) + " dir=" + std::to_string(dir) +
                       (ok ? " ok" : " fail"), ok, ElapsedMs(t0));
            if (!ok) {
                return mcp_err::WithHint(mcp_err::kInternal, "水平旋转失败",
                                         "请检查电机是否被占用或电源是否正常");
            }
            char buf[80];
            snprintf(buf, sizeof(buf), "水平旋转已启动（目标 %d°，方向 %s）",
                     angle, dir < 0 ? "向右" : "向左");
            return std::string(buf);
        });

    // 3. rotate_vertical —— 垂直旋转
    mcp.AddTool("self.motion.rotate_vertical",
        "让云台垂直旋转指定角度。direction=-1向下，direction=1向上；异步启动，可调用 get_status 查询进度",
        PropertyList({
            Property("angle", kPropertyTypeInteger, 1, 360),
            Property("direction", kPropertyTypeInteger, -1, 1),
        }),
        [&motor](const PropertyList& p) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            int angle = p["angle"].value<int>();
            int dir = mcp_logic::NormalizeDirection(p["direction"].value<int>());
            if (!mcp_logic::IsValidAngle(angle)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam, "角度无效：必须为 1-360",
                                         "angle 取 1-360 整数，direction 取 -1(向下) 或 1(向上)");
            }
            if (motor.IsAxisBusy(StepperMotor::Axis::Vertical)) {
                return mcp_err::WithHint(mcp_err::kMotorBusy, "垂直旋转电机正忙，请稍后再试",
                                         "可调用 self.motion.get_status 查看状态，或 self.motion.stop 停止");
            }
            bool ok = motor.RotateAxis(StepperMotor::Axis::Vertical, angle, dir);
            McpLogCall("self.motion.rotate_vertical",
                       "angle=" + std::to_string(angle) + " dir=" + std::to_string(dir) +
                       (ok ? " ok" : " fail"), ok, ElapsedMs(t0));
            if (!ok) {
                return mcp_err::WithHint(mcp_err::kInternal, "垂直旋转失败",
                                         "请检查电机是否被占用或电源是否正常");
            }
            char buf[80];
            snprintf(buf, sizeof(buf), "垂直旋转已启动（目标 %d°，方向 %s）",
                     angle, dir < 0 ? "向下" : "向上");
            return std::string(buf);
        });

    // 4. rotate_both —— 双轴按各自角度同时旋转
    mcp.AddTool("self.motion.rotate_both",
        "让云台水平和垂直轴同时旋转各自指定的角度（异步启动）",
        PropertyList({
            Property("horizontal_angle", kPropertyTypeInteger, 1, 360),
            Property("vertical_angle", kPropertyTypeInteger, 1, 360),
        }),
        [&motor](const PropertyList& p) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            int h = p["horizontal_angle"].value<int>();
            int v = p["vertical_angle"].value<int>();
            if (!mcp_logic::IsValidAngle(h) || !mcp_logic::IsValidAngle(v)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam, "角度无效：必须为 1-360",
                                         "horizontal_angle 与 vertical_angle 均需为 1-360 整数");
            }
            if (motor.IsBusy()) {
                return mcp_err::WithHint(mcp_err::kMotorBusy, "有电机正忙，请稍后再试",
                                         "可调用 self.motion.get_status 查看双轴状态，或 self.motion.stop 停止");
            }
            bool ok = motor.RotateDual(h, 1, v, 1);
            McpLogCall("self.motion.rotate_both",
                       "h=" + std::to_string(h) + " v=" + std::to_string(v) +
                       (ok ? " ok" : " fail"), ok, ElapsedMs(t0));
            if (!ok) {
                return mcp_err::WithHint(mcp_err::kInternal, "双轴旋转启动失败",
                                         "请检查电机状态与电源后重试");
            }
            char buf[96];
            snprintf(buf, sizeof(buf), "双轴旋转已启动（水平 %d°，垂直 %d°）", h, v);
            return std::string(buf);
        });

    // 5. stop —— 立即停止双轴（幂等）
    mcp.AddTool("self.motion.stop",
        "立即停止云台水平与垂直两个步进电机，可随时调用（幂等）",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            motor.StopMotor(StepperMotor::Axis::Both);
            McpLogCall("self.motion.stop", "stopped", true, ElapsedMs(t0));
            float h = 0, v = 0;
            motor.GetAngles(h, v);
            char buf[80];
            snprintf(buf, sizeof(buf), "已停止双轴电机（当前 H=%.1f°, V=%.1f°）", h, v);
            return std::string(buf);
        });

    // 6. save_current_as_reset —— 保存当前位置为复位基准
    mcp.AddTool("self.motion.save_current_as_reset",
        "将云台当前位置设置为复位基准点，之后可用 go_to_reset 转回该位置",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            motor.SaveAsReset(StepperMotor::Axis::Both);
            float h = 0, v = 0;
            motor.GetAngles(h, v);
            char buf[96];
            snprintf(buf, sizeof(buf), "已将当前位置设为复位基准点 (水平: %.1f, 垂直: %.1f)", h, v);
            McpLogCall("self.motion.save_current_as_reset", buf);
            return std::string(buf);
        });

    // 7. save_current_as_wake —— 保存唤醒姿态
    mcp.AddTool("self.motion.save_current_as_wake",
        "将云台当前位置设置为唤醒时的姿态",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            motor.SaveAsWake(StepperMotor::Axis::Both);
            float h = 0, v = 0;
            motor.GetAngles(h, v);
            char buf[96];
            snprintf(buf, sizeof(buf), "已将当前位置设为唤醒姿态 (水平: %.1f, 垂直: %.1f)", h, v);
            McpLogCall("self.motion.save_current_as_wake", buf);
            return std::string(buf);
        });

    // 8. go_to_reset —— 移动到已保存的复位基准
    mcp.AddTool("self.motion.go_to_reset",
        "让云台旋转回已保存的复位基准点（可用 save_current_as_reset 重新保存）",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            std::string error;
            auto res = motor.GoToReset(error);
            switch (res) {
                case StepperMotor::PresetResult::kOk: {
                    float rh = 0, rv = 0;
                    motor.GetResetAngles(rh, rv);
                    McpLogCall("self.motion.go_to_reset", "started", true, ElapsedMs(t0));
                    char buf[100];
                    snprintf(buf, sizeof(buf),
                             "正在转到复位基准点（水平 %.1f°，垂直 %.1f°）", rh, rv);
                    return std::string(buf);
                }
                case StepperMotor::PresetResult::kAtTarget:
                    McpLogCall("self.motion.go_to_reset", "at target", true, ElapsedMs(t0));
                    return std::string("云台已在复位基准点附近，无需移动");
                case StepperMotor::PresetResult::kBusy:
                    McpLogCall("self.motion.go_to_reset", "busy", false, ElapsedMs(t0));
                    return mcp_err::WithHint(mcp_err::kMotorBusy, error,
                                             "请等待当前旋转结束，或先调用 self.motion.stop");
                default:
                    McpLogCall("self.motion.go_to_reset", "failed", false, ElapsedMs(t0));
                    return mcp_err::WithHint(mcp_err::kInternal, error,
                                             "请检查电机状态后重试");
            }
        });

    // 9. set_speed_both —— 设置双轴转速
    mcp.AddTool("self.motion.set_speed_both",
        "设置两个步进电机的转速，范围 0-15 RPM（0 按最低 1 RPM 执行）",
        PropertyList({ Property("rpm", kPropertyTypeInteger, 5, 0, 15) }),
        [&motor](const PropertyList& p) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            int rpm = p["rpm"].value<int>();
            if (!mcp_logic::IsValidRpm(rpm)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam, "转速无效：必须为0-15RPM",
                                         "rpm 取 1-15 的整数，0 等效于 1 RPM");
            }
            bool ok = motor.SetSpeed(static_cast<uint8_t>(rpm));
            McpLogCall("self.motion.set_speed_both", "rpm=" + std::to_string(rpm),
                       ok, ElapsedMs(t0));
            if (!ok) {
                return mcp_err::WithHint(mcp_err::kInternal, "转速设置失败",
                                         "请检查参数范围 0-15 并确认 NVS 可用");
            }
            char buf[80];
            snprintf(buf, sizeof(buf), "转速已设置为 %u RPM%s",
                     static_cast<unsigned>(motor.GetSpeed()),
                     rpm == 0 ? "（输入 0 按最低 1 RPM 执行）" : "");
            return std::string(buf);
        });

    // 10. get_status —— 电机占用状态（双轴忙闲 + 当前角度 + 转速 + 复位基准）
    mcp.AddTool("self.motion.get_status",
        "获取云台电机状态：水平/垂直是否在转动、当前角度、转速和复位基准点",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            float h = 0, v = 0, rh = 0, rv = 0;
            motor.GetAngles(h, v);
            motor.GetResetAngles(rh, rv);
            char buf[200];
            snprintf(buf, sizeof(buf),
                     "水平%s (%.1f°)，垂直%s (%.1f°)，转速 %u RPM，复位基准 (%.1f°, %.1f°)",
                     motor.IsAxisBusy(StepperMotor::Axis::Horizontal) ? "转动中" : "空闲", h,
                     motor.IsAxisBusy(StepperMotor::Axis::Vertical) ? "转动中" : "空闲", v,
                     static_cast<unsigned>(motor.GetSpeed()), rh, rv);
            return std::string(buf);
        });

    // 11. save_preset —— 保存当前姿态为命名预设
    mcp.AddTool("self.motion.save_preset",
        "把云台当前角度保存为姿态预设（名称 1-15 个字符，最多 8 个预设，同名会覆盖）",
        PropertyList({ Property("name", kPropertyTypeString, std::string("")) }),
        [&motor](const PropertyList& p) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            std::string name = mcp_logic::Trim(p["name"].value<std::string>());
            if (!mcp_logic::IsValidPresetName(name)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "预设名称无效：长度需为 1-15 个字符且不含控制字符",
                    "请换一个简短的名称（如 home、left90），最多 15 个字节");
            }
            if (!motor.SavePreset(name)) {
                McpLogCall("self.motion.save_preset", "fail " + name, false, ElapsedMs(t0));
                return mcp_err::WithHint(mcp_err::kInternal,
                    "预设保存失败（可能已达 8 个上限或 NVS 不可用）",
                    "可先调用 self.motion.list_presets 查看并删除旧预设");
            }
            McpLogCall("self.motion.save_preset", name, true, ElapsedMs(t0));
            return std::string("姿态预设已保存：" + name);
        });

    // 12. list_presets —— 列出所有预设
    mcp.AddTool("self.motion.list_presets",
        "列出已保存的全部姿态预设及其角度（JSON 数组）",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            return motor.ListPresetsJson();
        });

    // 13. apply_preset —— 应用预设（旋转到预设角度）
    mcp.AddTool("self.motion.apply_preset",
        "让云台旋转到指定名称的姿态预设（异步启动）",
        PropertyList({ Property("name", kPropertyTypeString, std::string("")) }),
        [&motor](const PropertyList& p) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            std::string name = mcp_logic::Trim(p["name"].value<std::string>());
            if (!mcp_logic::IsValidPresetName(name)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "预设名称无效：长度需为 1-15 个字符且不含控制字符",
                    "可先调用 self.motion.list_presets 查看已保存预设名称");
            }
            std::string error;
            auto res = motor.ApplyPreset(name, error);
            switch (res) {
                case StepperMotor::PresetResult::kOk:
                    McpLogCall("self.motion.apply_preset", name, true, ElapsedMs(t0));
                    return std::string("正在应用姿态预设：" + name);
                case StepperMotor::PresetResult::kAtTarget:
                    McpLogCall("self.motion.apply_preset", name + " at target", true, ElapsedMs(t0));
                    return std::string("云台已在预设姿态附近，无需移动：" + name);
                case StepperMotor::PresetResult::kBusy:
                    McpLogCall("self.motion.apply_preset", name + " busy", false, ElapsedMs(t0));
                    return mcp_err::WithHint(mcp_err::kMotorBusy, error,
                                             "请等待当前旋转结束，或先调用 self.motion.stop");
                case StepperMotor::PresetResult::kInvalidName:
                    McpLogCall("self.motion.apply_preset", "invalid name", false, ElapsedMs(t0));
                    return mcp_err::WithHint(mcp_err::kInvalidParam, error,
                                             "名称长度需为 1-15 个字符");
                case StepperMotor::PresetResult::kNotFound:
                default:
                    McpLogCall("self.motion.apply_preset", name + " not found", false, ElapsedMs(t0));
                    return mcp_err::WithHint(mcp_err::kNotFound, error,
                                             "可先调用 self.motion.list_presets 查看已保存预设");
            }
        });

    // 14. delete_preset —— 删除预设
    mcp.AddTool("self.motion.delete_preset",
        "删除指定名称的姿态预设",
        PropertyList({ Property("name", kPropertyTypeString, std::string("")) }),
        [&motor](const PropertyList& p) -> ToolResult {
            std::string name = mcp_logic::Trim(p["name"].value<std::string>());
            if (!mcp_logic::IsValidPresetName(name)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "预设名称无效：长度需为 1-15 个字符且不含控制字符",
                    "可先调用 self.motion.list_presets 查看已保存预设名称");
            }
            if (!motor.DeletePreset(name)) {
                McpLogCall("self.motion.delete_preset", name + " not found", false);
                return mcp_err::WithHint(mcp_err::kNotFound, "未找到该预设",
                                         "可先调用 self.motion.list_presets 查看已保存预设");
            }
            McpLogCall("self.motion.delete_preset", name);
            return std::string("姿态预设已删除：" + name);
        });

    // 15. set_align_threshold —— 设置双轴对准自动停转阈值（官方内测版：阈值可调）
    // 当目标角度差小于阈值时视为已对准：跳过该轴并断电，避免电机空转抖动。
    mcp.AddTool("self.motion.set_align_threshold",
        "设置云台双轴对准自动停转阈值（度）。目标角度差小于该阈值时视为已对准，自动停止该轴并断电防空转；"
        "threshold_x100 为阈值×100，范围 5-200（即 0.05°-2.0°，默认 25 = 0.25°）",
        PropertyList({ Property("threshold_x100", kPropertyTypeInteger, 25, 5, 200) }),
        [&motor](const PropertyList& p) -> ToolResult {
            const int64_t t0 = McpUptimeMs();
            const float deg = p["threshold_x100"].value<int>() / 100.0f;
            motor.SetAlignThresholdDeg(deg);
            McpLogCall("self.motion.set_align_threshold",
                       "deg=" + std::to_string(deg), true, ElapsedMs(t0));
            char buf[96];
            snprintf(buf, sizeof(buf),
                     "对准自动停转阈值已设为 %.2f°（已保存，重启保持）", motor.GetAlignThresholdDeg());
            return std::string(buf);
        });

    ESP_LOGI("McpStepper", "姿态控制 15 个工具已注册");
}
