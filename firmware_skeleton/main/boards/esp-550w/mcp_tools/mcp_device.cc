// ============================================================================
// 文件：mcp_tools/mcp_device.cc
// 模块：设备级 MCP 工具实现（屏幕+灯光总开关 / 人脸跟随服务）
// ----------------------------------------------------------------------------
// 1) self.device.set_av { on: 0|1 }
//    一键关闭 / 开启本机 OLED 屏幕与全部 WS2812 灯链（状态灯带 + 眼睛灯带），
//    状态写入 NVS（moss_sw/av_on）重启保持；只控本机，不影响智能家居灯光。
// 2) self.FaceFollow.start / stop / get_status / set_params / reset_params
//    TCP 18180 人脸跟随服务；PC 端识别并回传人脸归一化坐标，设备端用 GimbalPid
//    闭环驱动云台，丢脸 4~10 帧后平滑停下；参数写入 NVS（moss_face），可恢复默认。
// 依赖：mcp_server.h、mcp_error.h、../device_switches.h、../face_follow.h、
//       ../face_follow_logic.h、../mcp_logic.h、mcp_log.h。
// 注意：
//   - 失败统一返回 [E_XXX] 错误码前缀（mcp_err::WithHint），便于日志与自动测试；
//   - 人脸跟随与天眼推流 / 人形追踪互斥（FaceFollow::Start 内部经 ActionGuard 校验）；
//   - set_params 为全量覆盖：未传字段按 Property 默认值（= 出厂默认）处理，
//     仅想恢复默认可直接调用 reset_params。
// ============================================================================
#include "mcp_device.h"
#include "mcp_server.h"
#include "mcp_error.h"
#include "../device_switches.h"
#include "../face_follow.h"
#include "../face_follow_logic.h"
#include "../mcp_logic.h"
#include "../mcp_log.h"

#include <esp_log.h>

#include <cstdio>
#include <string>

// V2.1 激活看门狗：受限模式下拒绝所有非激活 MCP 工具调用
extern "C" bool IsRestrictedMode();
extern "C" const char* GetRestrictedReason();
#define CHECK_RESTRICTED() if (IsRestrictedMode()) return std::string(GetRestrictedReason());

#define TAG "McpDevice"

namespace {

// 把 FaceFollow::Start 的错误码翻译成用户可读提示
std::string StartErrorText(esp_err_t err) {
    switch (err) {
        case ESP_ERR_INVALID_STATE:
            return "摄像头被占用或其它独占动作正在运行（天眼 / 人形追踪 / 本地 OTA）";
        case ESP_ERR_INVALID_ARG:
            return "摄像头未初始化";
        case ESP_ERR_NO_MEM:
            return "内存不足，无法创建跟随后台任务";
        default:
            return "未知错误";
    }
}

// 人脸跟随 set_params 的 12 个整型参数表（名称 / 默认值 / 最小值 / 最大值）。
// 独立成静态表 + 循环注册，避免 12 个 Property 临时对象同时占据调用者栈帧
// （编译器开启了 -Werror=frame-larger-than=1536）。
struct FaceParamSpec {
    const char* name;
    int def;
    int min;
    int max;
};
constexpr FaceParamSpec kFaceParamSpecs[] = {
    {"kp_x100", 240, 10, 800},
    {"ki_x100", 10, 0, 200},
    {"kd_x100", 16, 0, 200},
    {"deadzone_x1000", 40, 0, 250},
    {"max_rate_dps", 60, 5, 180},
    {"max_step_x10", 80, 5, 150},
    {"limit_pan_deg", 120, 10, 180},
    {"limit_tilt_deg", 90, 10, 90},
    {"lost_frames", 6, 4, 10},
    {"preview_fps", 5, 1, 10},
    {"tilt", 1, 0, 1},
    {"mirror", 0, 0, 1},
};

// 逐项追加到 PropertyList，每次循环只有一个 Property 临时对象
void AppendFaceParamSpecs(PropertyList& props) {
    for (const auto& s : kFaceParamSpecs) {
        props.AddProperty(Property(s.name, kPropertyTypeInteger, s.def, s.min, s.max));
    }
}

// set_params 工具实现：把 12 个整型入参换算成 Params 后整份保存
ToolResult FaceFollowSetParams(const PropertyList& p) {
    auto& ff = FaceFollow::GetInstance();
    CHECK_RESTRICTED()
    const int64_t t0 = McpUptimeMs();
    face_follow_logic::Params np;
    np.kp = p["kp_x100"].value<int>() / 100.0f;
    np.ki = p["ki_x100"].value<int>() / 100.0f;
    np.kd = p["kd_x100"].value<int>() / 100.0f;
    np.deadzone = p["deadzone_x1000"].value<int>() / 1000.0f;
    np.max_rate_dps = static_cast<float>(p["max_rate_dps"].value<int>());
    np.max_step_deg = p["max_step_x10"].value<int>() / 10.0f;
    np.limit_pan_deg = static_cast<float>(p["limit_pan_deg"].value<int>());
    np.limit_tilt_deg = static_cast<float>(p["limit_tilt_deg"].value<int>());
    np.lost_frames = p["lost_frames"].value<int>();
    np.preview_fps = p["preview_fps"].value<int>();
    np.tilt_enabled = p["tilt"].value<int>() != 0;
    np.mirror = p["mirror"].value<int>() != 0;
    const bool ok = ff.SetParams(np);
    McpLogCall("self.FaceFollow.set_params",
               "kp=" + std::to_string(p["kp_x100"].value<int>()) +
               " kd=" + std::to_string(p["kd_x100"].value<int>()) +
               " lost=" + std::to_string(np.lost_frames), ok,
               static_cast<int>(McpUptimeMs() - t0));
    if (!ok) {
        return mcp_err::WithHint(mcp_err::kInternal, "参数保存失败",
                                 "请检查设备 NVS 是否可写，稍后重试");
    }
    char buf[160];
    snprintf(buf, sizeof(buf),
             "跟随参数已保存并生效：Kp=%.2f Ki=%.2f Kd=%.2f 死区=%.3f 单帧最大=%.1f° 丢脸=%d帧 预览=%dfps",
             np.kp, np.ki, np.kd, np.deadzone, np.max_step_deg,
             np.lost_frames, np.preview_fps);
    return std::string(buf);
}

}  // namespace

// ============================================================================
// 屏幕 + 灯光总开关
// ============================================================================
void RegisterDeviceSwitchTools() {
    auto& mcp = McpServer::GetInstance();

    mcp.AddTool("self.device.set_av",
        "一键关闭或开启本机屏幕与全部灯光（OLED + 状态灯带 + 眼睛灯带），重启后保持上次状态；"
        "只控制本机屏幕与灯光，不会关闭家里的智能灯具。on=0 关闭，on=1 开启",
        PropertyList({ Property("on", kPropertyTypeInteger, 1, 0, 1) }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            const bool on = p["on"].value<int>() != 0;
            const bool final_state = DeviceSwitches::GetInstance().SetEnabled(on);
            McpLogCall("self.device.set_av", on ? "on" : "off",
                       final_state == on, static_cast<int>(McpUptimeMs() - t0));
            if (final_state != on) {
                return mcp_err::WithHint(mcp_err::kInternal,
                    "屏幕与灯光总开关状态与请求不一致",
                    "请检查设备是否刚重启或 NVS 写入失败，稍后重试");
            }
            return std::string(on
                ? "已开启本机屏幕与全部灯光（状态已保存，重启后保持）"
                : "已关闭本机屏幕与全部灯光（状态已保存，重启后保持；智能家居灯不受影响）");
        });

    ESP_LOGI(TAG, "设备总开关 1 个工具已注册");
}

// ============================================================================
// 人脸跟随
// ============================================================================
void RegisterFaceFollowTools() {
    auto& mcp = McpServer::GetInstance();
    auto& ff = FaceFollow::GetInstance();

    mcp.AddTool("self.FaceFollow.start",
        "启动人脸跟随服务（TCP 端口 18180）。启动后 PC 端软件连接 moss-follow.local:18180，"
        "识别画面中的人脸并回传归一化坐标，设备端闭环驱动云台平滑跟随。"
        "与天眼推流、人形追踪互斥；默认开机不启动，待机时不跟随",
        PropertyList(),
        [&ff](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            if (ff.IsRunning()) {
                return std::string("人脸跟随服务已在运行，PC 端连接地址：") + ff.GetAccessUrl();
            }
            esp_err_t err = ff.Start();
            McpLogCall("self.FaceFollow.start", err == ESP_OK ? "started" : "failed", err == ESP_OK,
                       static_cast<int>(McpUptimeMs() - t0));
            if (err != ESP_OK) {
                return mcp_err::WithHint(mcp_err::kConflict,
                    "人脸跟随启动失败：" + StartErrorText(err),
                    "若天眼或人形追踪正在运行，请先停止它们再启动人脸跟随");
            }
            return std::string("人脸跟随服务已启动，PC 端请连接：") + ff.GetAccessUrl();
        });

    mcp.AddTool("self.FaceFollow.stop",
        "停止人脸跟随服务并释放摄像头与端口",
        PropertyList(),
        [&ff](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            if (!ff.IsRunning()) {
                McpLogCall("self.FaceFollow.stop", "already stopped", true,
                           static_cast<int>(McpUptimeMs() - t0));
                return std::string("人脸跟随服务未在运行");
            }
            ff.Stop();
            McpLogCall("self.FaceFollow.stop", "stopped", true,
                       static_cast<int>(McpUptimeMs() - t0));
            return std::string("人脸跟随服务已停止");
        });

    mcp.AddTool("self.FaceFollow.get_status",
        "查询人脸跟随服务状态：是否运行、PC 是否已连接、当前是否看到人脸",
        PropertyList(),
        [&ff](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            if (!ff.IsRunning()) return std::string("人脸跟随未运行（未启动）");
            const auto p = ff.GetParams();
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "人脸跟随运行中 · PC %s · 人脸 %s · 丢脸 %d/%d 帧 · 连接地址 %s · "
                     "Kp=%.2f Ki=%.2f Kd=%.2f",
                     ff.IsClientConnected() ? "已连接" : "未连接",
                     ff.HasFace() ? "已锁定" : "未检测到",
                     ff.MissedFrames(), p.lost_frames,
                     ff.GetAccessUrl().c_str(), p.kp, p.ki, p.kd);
            return std::string(buf);
        });

    // 参数清单由静态表逐项追加，回调在 FaceFollowSetParams 中实现（控制栈帧大小）
    PropertyList face_params;
    AppendFaceParamSpecs(face_params);
    mcp.AddTool("self.FaceFollow.set_params",
        "设置人脸跟随参数并保存到设备（立即生效，重启保持）。全部字段为全量覆盖，"
        "未指定的字段按 Property 默认值（= 出厂默认）写入；只恢复默认请用 self.FaceFollow.reset_params。"
        "kp_x100/ki_x100/kd_x100 为增益×100；deadzone_x1000 为死区×1000；"
        "max_rate_dps 最大角速度（度/秒）；max_step_x10 单帧最大转角×10（度）；"
        "limit_pan_deg/limit_tilt_deg 水平/垂直软限位；lost_frames 丢脸几帧后停止（4-10）；"
        "preview_fps 预览回传帧率（1-10）；tilt=1/0 开关垂直跟随；mirror=1/0 预览镜像",
        face_params,
        FaceFollowSetParams);

    mcp.AddTool("self.FaceFollow.reset_params",
        "把人脸跟随参数恢复为出厂默认值并保存到设备",
        PropertyList(),
        [&ff](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            const bool ok = ff.ResetParamsToDefault();
            McpLogCall("self.FaceFollow.reset_params", ok ? "reset" : "failed", ok,
                       static_cast<int>(McpUptimeMs() - t0));
            if (!ok) {
                return mcp_err::WithHint(mcp_err::kInternal, "恢复默认参数失败",
                                         "请检查设备 NVS 是否可写，稍后重试");
            }
            const auto d = face_follow_logic::Defaults();
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "已恢复出厂默认参数：Kp=%.2f Ki=%.2f Kd=%.2f 丢脸=%d帧 预览=%dfps",
                     d.kp, d.ki, d.kd, d.lost_frames, d.preview_fps);
            return std::string(buf);
        });

    ESP_LOGI(TAG, "人脸跟随 5 个工具已注册");
}
