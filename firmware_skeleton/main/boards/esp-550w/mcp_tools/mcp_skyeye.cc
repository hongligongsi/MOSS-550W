// ============================================================================
// 文件：mcp_tools/mcp_skyeye.cc
// 模块：天眼视频 MCP 工具（4 个）
// 职责：注册 self.SkyEye.start/stop/get_status/get_ip，调用 SkyEyeStreamServer 启停 MJPEG 服务，并联动天眼红灯。
// 依据：反编译 FUN_42020610：推流成功 setRedBreathLevel(...,2)，失败/停止 (...,0)；MossStreamServer 提供视频流。
// 依赖：mcp_server.h、../skyeye_stream.h、../ws2812_led.h。
// 注意：MCP 与 Web 后台共享同一服务单例和摄像头指针；启动失败不能点亮红灯，也不能上报运行中。
// ============================================================================
#include "mcp_skyeye.h"
#include "mcp_server.h"
#include "mcp_error.h"
#include "../mcp_log.h"
#include "../action_guard.h"
#include "../skyeye_stream.h"
#include "../person_track.h"
#include "../ws2812_led.h"

#include <esp_log.h>
#include <cstdio>
#include <string>

// V2.1 激活看门狗：受限模式下拒绝所有非激活 MCP 工具调用
extern "C" bool IsRestrictedMode();
extern "C" const char* GetRestrictedReason();
#define CHECK_RESTRICTED() if (IsRestrictedMode()) return std::string(GetRestrictedReason());

#define TAG "McpSkyEye"

namespace {
Ov2640Camera* g_skyeye_camera = nullptr;
}

void SetSkyEyeCamera(Ov2640Camera* camera) {
    g_skyeye_camera = camera;
}

bool IsSkyEyeRunning() {
    return SkyEyeStreamServer::GetInstance().IsRunning();
}

bool SetSkyEyeRunning(bool running) {
    auto& stream = SkyEyeStreamServer::GetInstance();

    if (running) {
        if (stream.IsRunning()) {
            // 幂等：已在运行时确保隐私提示灯仍处于常亮状态。
            MossLedStrip::GetInstance().SetRedBreathLevel(2);
            return true;
        }
        if (g_skyeye_camera == nullptr) {
            ESP_LOGE(TAG, "cannot start SkyEye: camera is not available");
            return false;
        }
        // 动作互斥：本地 OTA 等独占动作进行中时拒绝启动天眼
        if (!ActionGuard::GetInstance().Acquire("skyeye")) {
            ESP_LOGW(TAG, "SkyEye blocked by exclusive action: %s",
                     ActionGuard::GetInstance().Owner().c_str());
            return false;
        }

        // 默认 80 端口；帧率与画质由 SkyEyeStreamServer 从 CameraConfig 读取。
        // 若配网 portal 已占用 80，Start 会返回错误，
        // 此时保持停止状态和红灯熄灭，避免“假运行”。
        esp_err_t err = stream.Start(g_skyeye_camera, 80, 100);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "MossStreamServer start failed: 0x%x", err);
            ActionGuard::GetInstance().Release("skyeye");
            MossLedStrip::GetInstance().SetRedBreathLevel(0);
            return false;
        }

        // 对应 FUN_42020610 成功路径：摄像头开始工作，红灯常亮。
        MossLedStrip::GetInstance().SetRedBreathLevel(2);
        ESP_LOGI(TAG, "MossStreamServer started at %sstream",
                 stream.GetAccessUrl().c_str());
        return true;
    }

    // 停止操作幂等；即使已经停止，也确保红灯不会残留。
    // V2.1 新增：若还有网页连在 MJPEG 流上（client_count > 0），
    // 不能强行 Stop，否则 httpd 断 socket 时摄像头 fb 可能半写状态。
    // 原修复文案："未关闭网页无法关闭天眼的提醒"。
    if (stream.IsRunning() && stream.GetClientCount() > 0) {
        ESP_LOGW(TAG, "refusing to stop SkyEye: %zu client(s) still connected",
                 stream.GetClientCount());
        // 不 Stop、不灭红灯；返回字符串让 MCP 层直接回复用户
        return false;
    }
    stream.Stop();
    ActionGuard::GetInstance().Release("skyeye");
    MossLedStrip::GetInstance().SetRedBreathLevel(0);
    ESP_LOGI(TAG, "MossStreamServer stopped");
    return true;
}

void RegisterSkyEyeTools() {
    auto& mcp = McpServer::GetInstance();

    mcp.AddTool("self.SkyEye.start",
        "开启天眼服务，启动后可通过 http://moss-admin.local 在局域网网页查看实时画面",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            if (!SetSkyEyeRunning(true)) {
                McpLogCall("self.SkyEye.start", "failed");
                return mcp_err::Format(mcp_err::kConflict,
                    "天眼启动失败：请确认摄像头正常、80 端口未被配网服务占用，且没有 OTA 等独占动作正在进行");
            }
            auto& stream = SkyEyeStreamServer::GetInstance();
            McpLogCall("self.SkyEye.start", "started");
            return std::string("天眼服务已启动，请在浏览器打开 ") +
                   stream.GetAccessUrl() + "stream";
        });

    mcp.AddTool("self.SkyEye.stop",
        "关闭天眼服务，释放摄像头资源。若还有网页在访问天眼视频流，需要先关闭浏览器页面",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            // V2.1 新增：未关闭网页无法关闭天眼 —— client_count > 0 时拒绝停止
            auto& stream = SkyEyeStreamServer::GetInstance();
            if (stream.IsRunning() && stream.GetClientCount() > 0) {
                char buf[128];
                snprintf(buf, sizeof(buf),
                    "还有 %zu 个客户端正在观看天眼视频流，请先关闭浏览器页面（http://moss-admin.local）再重试关闭",
                    stream.GetClientCount());
                return std::string(buf);
            }
            if (!SetSkyEyeRunning(false)) {
                return mcp_err::Format(mcp_err::kBusy, "天眼关闭失败，请稍后重试");
            }
            McpLogCall("self.SkyEye.stop", "stopped");
            return std::string("天眼服务已关闭");
        });

    mcp.AddTool("self.SkyEye.get_status",
        "查询天眼服务当前是否在运行，以及视频流客户端数量",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            auto& stream = SkyEyeStreamServer::GetInstance();
            if (!stream.IsRunning()) return mcp_err::Format(mcp_err::kNotRunning, "已停止");
            return std::string("运行中，当前客户端 ") +
                   std::to_string(stream.GetClientCount());
        });

    mcp.AddTool("self.SkyEye.get_ip",
        "获取天眼视频流的局域网访问地址",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            auto& stream = SkyEyeStreamServer::GetInstance();
            if (!stream.IsRunning()) {
                return std::string("天眼未运行，请先调用 self.SkyEye.start");
            }
            return stream.GetAccessUrl() + "stream";
        });

    // ---- 人形追踪：本地 YOLO 行人检测 + 卡尔曼跟踪 + PID 云台 ----
    mcp.AddTool("self.vision.track_person",
        "开启或关闭人形追踪。开启后摄像头本地检测行人并驱动云台自动跟随（约6fps，占用CPU，不联网）。action=1开启，0关闭；可选kp_x10调PID比例",
        PropertyList({
            Property("action", kPropertyTypeInteger, 1),
            Property("kp_x10", kPropertyTypeInteger, 60),
        }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            int action = p["action"].value<int>();
            auto& track = PersonTrack::GetInstance();
            if (action == 1) {
                esp_err_t err = track.Start();
                if (err != ESP_OK) return std::string("追踪启动失败：摄像头不可用或检测器初始化失败");
                int kp = p["kp_x10"].value<int>();
                if (kp > 0) track.SetPidGains(kp / 10.0f, 0.0f, 1.5f, 0.06f);
                McpLogCall("self.vision.track_person", "start");
                return std::string("人形追踪已开启，云台将自动跟随画面中的行人");
            } else {
                track.Stop();
                McpLogCall("self.vision.track_person", "stop");
                return std::string("人形追踪已关闭");
            }
        });

    ESP_LOGI(TAG, "天眼 4 个工具 + 人形追踪 1 个工具已注册");
}
