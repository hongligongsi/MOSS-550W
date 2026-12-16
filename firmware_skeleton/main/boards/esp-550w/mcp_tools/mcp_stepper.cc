// ============================================================================
// 文件：mcp_tools/mcp_stepper.cc
// 模块：姿态控制 MCP 工具（7 个基础 + 1 个状态 + 4 个预设）
// 职责：注册 get_both_angles / rotate_horizontal / rotate_vertical / rotate_both /
//       save_current_as_reset / save_current_as_wake / set_speed_both /
//       get_status / save_preset / list_presets / apply_preset / delete_preset。
// 依据：反编译 FUN_4201f5a8 与字符串："转速无效：必须为0-15RPM"、
//       "水平旋转电机正忙，请稍后再试"、"已将当前位置设为复位基准点 (水平: ... , 垂直: ...)"。
// 依赖：mcp_server.h、mcp_error.h、mcp_log.h、../stepper_motor.h。
// 注意：工具名前缀 self.motion. 必须与小智云端智能体配置一致，改名会导致云端调用失败；
//       返回体统一用 [E_XXX] 错误码前缀，便于日志与自动化测试识别。
// ============================================================================
#include "mcp_stepper.h"
#include "mcp_server.h"
#include "mcp_error.h"
#include "../mcp_log.h"
#include "../stepper_motor.h"
#include <esp_log.h>

#include <cstdio>
#include <string>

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
            float h, v;
            motor.GetAngles(h, v);
            char buf[64];
            snprintf(buf, sizeof(buf), "水平角度: %.1f°, 垂直角度: %.1f°", h, v);
            return std::string(buf);
        });

    // 2. rotate_horizontal —— 水平旋转
    mcp.AddTool("self.motion.rotate_horizontal",
        "让云台水平旋转指定角度。direction=-1向右，direction=1向左",
        PropertyList({
            Property("angle", kPropertyTypeInteger, 1, 360),
            Property("direction", kPropertyTypeInteger, -1, 1),  // 方向范围 [-1,+1]
        }),
        [&motor](const PropertyList& p) -> ToolResult {
            int angle = p["angle"].value<int>();
            int dir = p["direction"].value<int>() < 0 ? -1 : 1;
            if (angle < 1 || angle > 360) {
                return mcp_err::Format(mcp_err::kInvalidParam, "角度无效：必须为 1-360");
            }
            if (motor.IsBusy()) {
                return mcp_err::Format(mcp_err::kMotorBusy, "水平旋转电机正忙，请稍后再试");
            }
            bool ok = motor.RotateAxis(StepperMotor::Axis::Horizontal, angle, dir);
            McpLogCall("self.motion.rotate_horizontal",
                       "angle=" + std::to_string(angle) + " dir=" + std::to_string(dir) +
                       (ok ? " ok" : " fail"));
            return ok ? std::string("水平旋转完成")
                      : mcp_err::Format(mcp_err::kInternal, "水平旋转失败");
        });

    // 3. rotate_vertical —— 垂直旋转
    mcp.AddTool("self.motion.rotate_vertical",
        "让云台垂直旋转指定角度。direction=-1向下，direction=1向上",
        PropertyList({
            Property("angle", kPropertyTypeInteger, 1, 360),
            Property("direction", kPropertyTypeInteger, -1, 1),
        }),
        [&motor](const PropertyList& p) -> ToolResult {
            if (motor.IsBusy()) {
                return mcp_err::Format(mcp_err::kMotorBusy, "有电机正忙，请稍后再试");
            }
            int angle = p["angle"].value<int>();
            int dir = p["direction"].value<int>() < 0 ? -1 : 1;
            if (angle < 1 || angle > 360) {
                return mcp_err::Format(mcp_err::kInvalidParam, "角度无效：必须为 1-360");
            }
            bool ok = motor.RotateAxis(StepperMotor::Axis::Vertical, angle, dir);
            McpLogCall("self.motion.rotate_vertical",
                       "angle=" + std::to_string(angle) + " dir=" + std::to_string(dir) +
                       (ok ? " ok" : " fail"));
            return ok ? std::string("垂直旋转完成")
                      : mcp_err::Format(mcp_err::kInternal, "垂直旋转失败");
        });

    // 4. rotate_both —— 双轴同时旋转
    mcp.AddTool("self.motion.rotate_both",
        "让云台水平和垂直同时旋转指定角度",
        PropertyList({
            Property("horizontal_angle", kPropertyTypeInteger, 1, 360),
            Property("vertical_angle", kPropertyTypeInteger, 1, 360),
        }),
        [&motor](const PropertyList& p) -> ToolResult {
            if (motor.IsBusy()) {
                return mcp_err::Format(mcp_err::kMotorBusy, "有电机正忙，请稍后再试");
            }
            int h = p["horizontal_angle"].value<int>();
            int v = p["vertical_angle"].value<int>();
            if (h < 1 || h > 360 || v < 1 || v > 360) {
                return mcp_err::Format(mcp_err::kInvalidParam, "角度无效：必须为 1-360");
            }
            motor.RotateAxis(StepperMotor::Axis::Horizontal, h, 1);
            motor.RotateAxis(StepperMotor::Axis::Vertical, v, 1);
            McpLogCall("self.motion.rotate_both",
                       "h=" + std::to_string(h) + " v=" + std::to_string(v));
            return std::string("双轴旋转完成");
        });

    // 5. save_current_as_reset —— 保存当前位置为复位基准
    mcp.AddTool("self.motion.save_current_as_reset",
        "将云台当前位置设置为复位基准点",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            motor.SaveAsReset(StepperMotor::Axis::Both);
            float h, v; motor.GetAngles(h, v);
            char buf[96];
            snprintf(buf, sizeof(buf), "已将当前位置设为复位基准点 (水平: %.1f, 垂直: %.1f)", h, v);
            McpLogCall("self.motion.save_current_as_reset", buf);
            return std::string(buf);
        });

    // 6. save_current_as_wake —— 保存唤醒姿态
    mcp.AddTool("self.motion.save_current_as_wake",
        "将云台当前位置设置为唤醒时的姿态",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            motor.SaveAsWake(StepperMotor::Axis::Both);
            McpLogCall("self.motion.save_current_as_wake", "saved");
            return std::string("已将当前位置设为唤醒姿态");
        });

    // 7. set_speed_both —— 设置双轴转速
    mcp.AddTool("self.motion.set_speed_both",
        "设置两个步进电机的转速，范围 0-15 RPM",
        PropertyList({ Property("rpm", kPropertyTypeInteger, 5, 0, 15) }),
        [&motor](const PropertyList& p) -> ToolResult {
            int rpm = p["rpm"].value<int>();
            if (rpm < 0 || rpm > 15) {
                return mcp_err::Format(mcp_err::kInvalidParam, "转速无效：必须为0-15RPM");
            }
            bool ok = motor.SetSpeed(static_cast<uint8_t>(rpm));
            McpLogCall("self.motion.set_speed_both", "rpm=" + std::to_string(rpm));
            return ok ? std::string("转速已设置")
                      : mcp_err::Format(mcp_err::kInternal, "转速设置失败");
        });

    // 8. get_status —— 电机占用状态（双轴忙闲 + 当前角度 + 转速）
    mcp.AddTool("self.motion.get_status",
        "获取云台电机的占用状态：水平/垂直是否在转动、当前角度和转速",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            float h = 0, v = 0;
            motor.GetAngles(h, v);
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "水平%s (%.1f°)，垂直%s (%.1f°)，转速 %u RPM",
                     motor.IsAxisBusy(StepperMotor::Axis::Horizontal) ? "转动中" : "空闲", h,
                     motor.IsAxisBusy(StepperMotor::Axis::Vertical) ? "转动中" : "空闲", v,
                     static_cast<unsigned>(motor.GetSpeed()));
            return std::string(buf);
        });

    // 9. save_preset —— 保存当前姿态为命名预设
    mcp.AddTool("self.motion.save_preset",
        "把云台当前角度保存为姿态预设（名称 1-15 个字符，最多 8 个预设）",
        PropertyList({ Property("name", kPropertyTypeString, std::string("")) }),
        [&motor](const PropertyList& p) -> ToolResult {
            std::string name = p["name"].value<std::string>();
            if (name.empty() || name.size() > 15) {
                return mcp_err::Format(mcp_err::kInvalidParam,
                                       "预设名称无效：长度需为 1-15 个字符");
            }
            if (!motor.SavePreset(name)) {
                return mcp_err::Format(mcp_err::kInternal,
                                       "预设保存失败（可能已达 8 个上限或 NVS 不可用）");
            }
            McpLogCall("self.motion.save_preset", name);
            return std::string("姿态预设已保存：" + name);
        });

    // 10. list_presets —— 列出所有预设
    mcp.AddTool("self.motion.list_presets",
        "列出已保存的全部姿态预设及其角度",
        PropertyList(),
        [&motor](const PropertyList&) -> ToolResult {
            return motor.ListPresetsJson();
        });

    // 11. apply_preset —— 应用预设（旋转到预设角度）
    mcp.AddTool("self.motion.apply_preset",
        "让云台旋转到指定名称的姿态预设",
        PropertyList({ Property("name", kPropertyTypeString, std::string("")) }),
        [&motor](const PropertyList& p) -> ToolResult {
            std::string name = p["name"].value<std::string>();
            std::string error;
            if (!motor.ApplyPreset(name, error)) {
                return mcp_err::Format(mcp_err::kNotFound, error);
            }
            McpLogCall("self.motion.apply_preset", name);
            return std::string("正在应用姿态预设：" + name);
        });

    // 12. delete_preset —— 删除预设
    mcp.AddTool("self.motion.delete_preset",
        "删除指定名称的姿态预设",
        PropertyList({ Property("name", kPropertyTypeString, std::string("")) }),
        [&motor](const PropertyList& p) -> ToolResult {
            std::string name = p["name"].value<std::string>();
            if (!motor.DeletePreset(name)) {
                return mcp_err::Format(mcp_err::kNotFound, "未找到该预设");
            }
            McpLogCall("self.motion.delete_preset", name);
            return std::string("姿态预设已删除：" + name);
        });

    ESP_LOGI("McpStepper", "姿态控制 12 个工具已注册");
}
