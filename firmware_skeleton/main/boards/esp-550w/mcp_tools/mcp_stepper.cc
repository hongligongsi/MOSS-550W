// ============================================================================
// 文件：mcp_tools/mcp_stepper.cc
// 模块：姿态控制 MCP 工具（7 个）
// 职责：注册 get_both_angles / rotate_horizontal / rotate_vertical / rotate_both / save_current_as_reset / save_current_as_wake / set_speed_both。
// 依据：反编译 FUN_4201f5a8 与字符串："转速无效：必须为0-15RPM"、"水平旋转电机正忙，请稍后再试"、"已将当前位置设为复位基准点 (水平: ... , 垂直: ...)"。
// 依赖：mcp_server.h、../stepper_motor.h。
// 注意：工具名前缀 self.motion. 必须与小智云端智能体配置一致，改名会导致云端调用失败。
// ============================================================================
#include "mcp_stepper.h"
#include "../stepper_motor.h"
#include "mcp_server.h"
#include <esp_log.h>

// ============================================================================
// 姿态控制 MCP 工具（7 个）—— 对应反编译 FUN_4201f5a8
// ----------------------------------------------------------------------------
// 从伪代码与字符串还原的真实参数规则（报告第 7.3 节）：
//   set_speed_both:   rpm = 1-15  ("转速无效：必须为0-15RPM")
//   水平旋转:         angle=1-360, direction: -1=向右, +1=向左
//   垂直旋转:         angle=1-360, direction: -1=向下, +1=向上
//   忙检测:           "水平旋转电机正忙，请稍后再试" / "有电机正忙，请稍后再试"
//   基准保存:         "已将当前位置设为复位基准点 (水平: ... , 垂直: ...)"
// ============================================================================

// ---------------------------------------------------------------------------
// 7 个工具的回调全部捕获 StepperMotor 单例引用，无内部状态。
// 约定：回调必须快速返回字符串（供云端 TTS 播报），
//       因此忙检测放在最前面，避免阻塞在电机动作里。
// 方向语义：direction<0 归一为 -1，>=0 归一为 +1，
//           由 StepperMotor 决定相序正读/反读。
// ---------------------------------------------------------------------------
void RegisterStepperTools() {
    auto& mcp = McpServer::GetInstance();
    auto& motor = StepperMotor::GetInstance();

    // 1. get_both_angles —— 读取当前水平/垂直角度
    mcp.AddTool("self.motion.get_both_angles",
        "获取云台当前的水平和垂直角度，返回角度数值",
        PropertyList(),
        [&motor](const PropertyList&) -> ReturnValue {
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
        [&motor](const PropertyList& p) -> ReturnValue {
            int angle = p["angle"].value<int>();
            int dir = p["direction"].value<int>() < 0 ? -1 : 1;
            if (motor.IsBusy()) {
                return std::string("水平旋转电机正忙，请稍后再试");
            }
            bool ok = motor.RotateAxis(StepperMotor::Axis::Horizontal, angle, dir);
            return ok ? std::string("水平旋转完成") : std::string("水平旋转失败");
        });

    // 3. rotate_vertical —— 垂直旋转
    mcp.AddTool("self.motion.rotate_vertical",
        "让云台垂直旋转指定角度。direction=-1向下，direction=1向上",
        PropertyList({
            Property("angle", kPropertyTypeInteger, 1, 360),
            Property("direction", kPropertyTypeInteger, -1, 1),
        }),
        [&motor](const PropertyList& p) -> ReturnValue {
            if (motor.IsBusy()) {
                return std::string("有电机正忙，请稍后再试");
            }
            int angle = p["angle"].value<int>();
            int dir = p["direction"].value<int>() < 0 ? -1 : 1;
            bool ok = motor.RotateAxis(StepperMotor::Axis::Vertical, angle, dir);
            return ok ? std::string("垂直旋转完成") : std::string("垂直旋转失败");
        });

    // 4. rotate_both —— 双轴同时旋转
    mcp.AddTool("self.motion.rotate_both",
        "让云台水平和垂直同时旋转指定角度",
        PropertyList({
            Property("horizontal_angle", kPropertyTypeInteger, 1, 360),
            Property("vertical_angle", kPropertyTypeInteger, 1, 360),
        }),
        [&motor](const PropertyList& p) -> ReturnValue {
            if (motor.IsBusy()) {
                return std::string("有电机正忙，请稍后再试");
            }
            int h = p["horizontal_angle"].value<int>();
            int v = p["vertical_angle"].value<int>();
            motor.RotateAxis(StepperMotor::Axis::Horizontal, h, 1);
            motor.RotateAxis(StepperMotor::Axis::Vertical, v, 1);
            return std::string("双轴旋转完成");
        });

    // 5. save_current_as_reset —— 保存当前位置为复位基准
    mcp.AddTool("self.motion.save_current_as_reset",
        "将云台当前位置设置为复位基准点",
        PropertyList(),
        [&motor](const PropertyList&) -> ReturnValue {
            motor.SaveAsReset(StepperMotor::Axis::Both);
            float h, v; motor.GetAngles(h, v);
            char buf[96];
            snprintf(buf, sizeof(buf), "已将当前位置设为复位基准点 (水平: %.1f, 垂直: %.1f)", h, v);
            return std::string(buf);
        });

    // 6. save_current_as_wake —— 保存唤醒姿态
    mcp.AddTool("self.motion.save_current_as_wake",
        "将云台当前位置设置为唤醒时的姿态",
        PropertyList(),
        [&motor](const PropertyList&) -> ReturnValue {
            motor.SaveAsWake(StepperMotor::Axis::Both);
            return std::string("已将当前位置设为唤醒姿态");
        });

    // 7. set_speed_both —— 设置双轴转速
    mcp.AddTool("self.motion.set_speed_both",
        "设置两个步进电机的转速，范围 0-15 RPM",
        PropertyList({ Property("rpm", kPropertyTypeInteger, 5, 0, 15) }),
        [&motor](const PropertyList& p) -> ReturnValue {
            int rpm = p["rpm"].value<int>();
            if (rpm < 0 || rpm > 15) {
                return std::string("转速无效：必须为0-15RPM");
            }
            return motor.SetSpeed(static_cast<uint8_t>(rpm))
                 ? std::string("转速已设置") : std::string("转速设置失败");
        });

    ESP_LOGI("McpStepper", "姿态控制 7 个工具已注册");
}
