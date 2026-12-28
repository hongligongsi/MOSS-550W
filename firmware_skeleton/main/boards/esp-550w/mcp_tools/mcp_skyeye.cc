// ============================================================================
// 文件：mcp_tools/mcp_skyeye.cc
// 模块：天眼视频 MCP 工具（4 个）+ 人形追踪（1 个）
// 职责：注册 self.SkyEye.start/stop/get_status/get_ip 与 self.vision.track_person，
//       调用 SkyEyeStreamServer 启停 MJPEG 服务，并联动天眼红灯 / 行人追踪。
// 依据：反编译 FUN_42020610：推流成功 setRedBreathLevel(...,2)，失败/停止 (...,0)；MossStreamServer 提供视频流。
// 依赖：mcp_server.h、mcp_error.h、../mcp_logic.h、mcp_log.h、../action_guard.h、../skyeye_stream.h。
// 注意：MCP 与 Web 后台共享同一服务单例和摄像头指针；启动失败不能点亮红灯，也不能上报运行中。
// ============================================================================
#include "mcp_skyeye.h"
#include "mcp_server.h"
#include "mcp_error.h"
#include "../mcp_logic.h"
#include "../mcp_log.h"
#include "../action_guard.h"
#include "../skyeye_stream.h"
#include "../skyeye_presets.h"
#include "../camera_config.h"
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
std::string g_skyeye_last_error;
// 防止模型/客户端在短时间内高频重复切换天眼（资源开销大）
mcp_logic::Cooldown g_skyeye_toggle_cooldown(300);
}

void SetSkyEyeCamera(Ov2640Camera* camera) {
    g_skyeye_camera = camera;
}

bool IsSkyEyeRunning() {
    return SkyEyeStreamServer::GetInstance().IsRunning();
}

const std::string& GetSkyEyeLastError() {
    return g_skyeye_last_error;
}

bool SetSkyEyeRunning(bool running) {
    auto& stream = SkyEyeStreamServer::GetInstance();

    if (running) {
        if (stream.IsRunning()) {
            // 幂等：已在运行时确保隐私提示灯仍处于常亮状态。
            MossLedStrip::GetInstance().SetRedBreathLevel(2);
            g_skyeye_last_error.clear();
            return true;
        }
        if (g_skyeye_camera == nullptr) {
            g_skyeye_last_error = "摄像头未初始化或不可用";
            ESP_LOGE(TAG, "cannot start SkyEye: camera is not available");
            return false;
        }
        // 动作互斥：本地 OTA 等独占动作进行中时拒绝启动天眼
        if (!ActionGuard::GetInstance().Acquire("skyeye")) {
            g_skyeye_last_error = "其它独占动作正在进行：" + ActionGuard::GetInstance().Owner();
            ESP_LOGW(TAG, "SkyEye blocked by exclusive action: %s",
                     ActionGuard::GetInstance().Owner().c_str());
            return false;
        }

        // 默认 80 端口；帧率与画质由 SkyEyeStreamServer 从 CameraConfig 读取。
        // 若配网 portal 已占用 80，Start 会返回错误，
        // 此时保持停止状态和红灯熄灭，避免“假运行”。
        esp_err_t err = stream.Start(g_skyeye_camera, 80, 100);
        if (err != ESP_OK) {
            g_skyeye_last_error = "推流服务启动失败（80 端口可能被配网/HTTP 服务占用）";
            ESP_LOGE(TAG, "MossStreamServer start failed: 0x%x", err);
            ActionGuard::GetInstance().Release("skyeye");
            MossLedStrip::GetInstance().SetRedBreathLevel(0);
            return false;
        }

        // 对应 FUN_42020610 成功路径：摄像头开始工作，红灯常亮。
        g_skyeye_last_error.clear();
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
        char buf[128];
        snprintf(buf, sizeof(buf),
                 "仍有 %zu 个客户端正在观看天眼视频流，请先关闭浏览器页面",
                 stream.GetClientCount());
        g_skyeye_last_error = buf;
        ESP_LOGW(TAG, "refusing to stop SkyEye: %zu client(s) still connected",
                 stream.GetClientCount());
        // 不 Stop、不灭红灯；返回 false 让 MCP/Web 层提示用户
        return false;
    }
    stream.Stop();
    ActionGuard::GetInstance().Release("skyeye");
    MossLedStrip::GetInstance().SetRedBreathLevel(0);
    g_skyeye_last_error.clear();
    ESP_LOGI(TAG, "MossStreamServer stopped");
    return true;
}

void RegisterSkyEyeTools() {
    auto& mcp = McpServer::GetInstance();

    mcp.AddTool("self.SkyEye.start",
        "开启天眼服务，启动后可通过 http://moss-admin.local 在局域网网页查看实时画面；"
        "启动失败时会返回具体原因与处理建议",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            if (!g_skyeye_toggle_cooldown.TryAcquire(static_cast<uint64_t>(t0))) {
                return mcp_err::WithHint(mcp_err::kBusy, "天眼刚被操作过，请稍后再试",
                                         "等待约 0.3 秒后重试，避免高频重复启停");
            }
            if (!SetSkyEyeRunning(true)) {
                const std::string reason = g_skyeye_last_error.empty()
                    ? "摄像头不可用或 80 端口被占用" : g_skyeye_last_error;
                McpLogCall("self.SkyEye.start", "failed: " + reason, false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kConflict, "天眼启动失败：" + reason,
                    "请确认摄像头正常；若本地 OTA 正在运行，请先调用 self.LocalOTA.stop");
            }
            auto& stream = SkyEyeStreamServer::GetInstance();
            McpLogCall("self.SkyEye.start", "started", true,
                       static_cast<int>(McpUptimeMs() - t0));
            return std::string("天眼服务已启动，请在浏览器打开 ") +
                   stream.GetAccessUrl() + "stream";
        });

    mcp.AddTool("self.SkyEye.stop",
        "关闭天眼服务，释放摄像头资源。若还有网页在访问天眼视频流，需要先关闭浏览器页面",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            if (!g_skyeye_toggle_cooldown.TryAcquire(static_cast<uint64_t>(t0))) {
                return mcp_err::WithHint(mcp_err::kBusy, "天眼刚被操作过，请稍后再试",
                                         "等待约 0.3 秒后重试");
            }
            // V2.1 新增：未关闭网页无法关闭天眼 —— client_count > 0 时拒绝停止
            auto& stream = SkyEyeStreamServer::GetInstance();
            if (stream.IsRunning() && stream.GetClientCount() > 0) {
                char buf[160];
                snprintf(buf, sizeof(buf),
                    "还有 %zu 个客户端正在观看天眼视频流，请先关闭浏览器页面（http://moss-admin.local）再重试关闭",
                    stream.GetClientCount());
                McpLogCall("self.SkyEye.stop", "clients still connected", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kBusy, buf,
                                         "关闭所有天眼观看页面后重新调用 self.SkyEye.stop");
            }
            if (!SetSkyEyeRunning(false)) {
                const std::string reason = g_skyeye_last_error.empty()
                    ? "未知原因" : g_skyeye_last_error;
                McpLogCall("self.SkyEye.stop", "failed: " + reason, false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kBusy, "天眼关闭失败：" + reason,
                                         "请稍后重试，或检查 Web 后台是否仍有流连接");
            }
            McpLogCall("self.SkyEye.stop", "stopped", true,
                       static_cast<int>(McpUptimeMs() - t0));
            return std::string("天眼服务已关闭");
        });

    mcp.AddTool("self.SkyEye.get_status",
        "查询天眼服务当前是否在运行，以及视频流客户端数量",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            auto& stream = SkyEyeStreamServer::GetInstance();
            if (!stream.IsRunning()) return std::string("天眼已停止（未运行）");
            return std::string("天眼运行中，当前客户端 ") +
                   std::to_string(stream.GetClientCount());
        });

    mcp.AddTool("self.SkyEye.get_ip",
        "获取天眼视频流的局域网访问地址",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            auto& stream = SkyEyeStreamServer::GetInstance();
            if (!stream.IsRunning()) {
                return mcp_err::WithHint(mcp_err::kNotRunning, "天眼未运行",
                                         "请先调用 self.SkyEye.start，再用本工具获取视频地址");
            }
            return stream.GetAccessUrl() + "stream";
        });

    // ---- 天眼五档清晰度（极速 / 流畅 / 跟随同档 / 高清 / 超清），随时切换 ----
    mcp.AddTool("self.SkyEye.set_quality",
        "切换天眼图传清晰度档位（立即生效并保存）。preset 可选：fast/极速(0) 帧率最高省带宽、"
        "smooth/流畅(1) 日常均衡、follow/跟随同档(2) 跟随摄像头配置、hd/高清(3)、ultra/超清(4) 画质最好",
        PropertyList({ Property("preset", kPropertyTypeString, std::string("")) }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            const std::string name = mcp_logic::Trim(p["preset"].value<std::string>());
            int id = -1;
            if (!skyeye_presets::Parse(name, id)) {
                McpLogCall("self.SkyEye.set_quality", "invalid: " + name, false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "清晰度档位无效：" + name,
                    "可选 fast(极速) / smooth(流畅) / follow(跟随同档) / hd(高清) / ultra(超清)");
            }
            auto& stream = SkyEyeStreamServer::GetInstance();
            esp_err_t err = stream.SetQualityPreset(id);
            const bool ok = err == ESP_OK;
            McpLogCall("self.SkyEye.set_quality",
                       std::string(skyeye_presets::Key(id)) + "#" + std::to_string(id),
                       ok, static_cast<int>(McpUptimeMs() - t0));
            if (!ok) {
                return mcp_err::WithHint(mcp_err::kInternal, "清晰度切换失败",
                                         "摄像头可能被其它任务占用，请稍后重试");
            }
            const auto eff = skyeye_presets::Resolve(id, CameraConfig::GetInstance().Get());
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "已切换到清晰度「%s」：分辨率档 %d，%d fps，JPEG 质量 %d%s",
                     skyeye_presets::Label(id), eff.resolution, eff.fps, eff.quality,
                     stream.IsRunning() ? "（立即生效）" : "（天眼未运行，下次开启生效）");
            return std::string(buf);
        });

    // ---- 人形追踪：本地 YOLO 行人检测 + 卡尔曼跟踪 + 闭环 PID 云台 ----
    // 闭环链路：检测框 → 视线角误差 → 速度式 PID（角速度指令）→ 单帧角度增量
    //           → 以电机实际角度为反馈的绝对目标角 → RotateToAngles。
    mcp.AddTool("self.vision.track_person",
        "开启或关闭人形追踪。开启后摄像头本地检测行人并驱动云台闭环自动跟随（约6fps，占用CPU，不联网）。"
        "action=1开启，0关闭；PID 增益可选：kp_x100（10-500，默认150即1.5/s）、"
        "ki_x100（0-500，默认15）、kd_x100（0-500，默认12）；tilt=1/0 开关垂直轴跟随（默认1）",
        PropertyList({
            Property("action", kPropertyTypeInteger, 1, 0, 1),
            Property("kp_x100", kPropertyTypeInteger, 150, 10, 500),
            Property("ki_x100", kPropertyTypeInteger, 15, 0, 500),
            Property("kd_x100", kPropertyTypeInteger, 12, 0, 500),
            Property("tilt", kPropertyTypeInteger, 1, 0, 1),
        }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            int action = p["action"].value<int>();
            if (!mcp_logic::IsValidTrackAction(action)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "action 参数无效：必须为 0（关闭）或 1（开启）",
                    "例如 action=1 开启追踪，action=0 关闭追踪");
            }
            int kp_x100 = p["kp_x100"].value<int>();
            int ki_x100 = p["ki_x100"].value<int>();
            int kd_x100 = p["kd_x100"].value<int>();
            int tilt = p["tilt"].value<int>();
            if (!mcp_logic::IsValidKpX100(kp_x100) ||
                !mcp_logic::IsValidGainX100(ki_x100) ||
                !mcp_logic::IsValidGainX100(kd_x100)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "PID 增益参数无效：kp_x100 需 10-500，ki_x100/kd_x100 需 0-500",
                    "默认 kp_x100=150、ki_x100=15、kd_x100=12；值越大响应越快但更易过冲");
            }
            auto& track = PersonTrack::GetInstance();
            if (action == mcp_logic::kTrackOn) {
                bool already = track.IsRunning();
                esp_err_t err = track.Start();
                if (err != ESP_OK) {
                    McpLogCall("self.vision.track_person", "start failed", false,
                               static_cast<int>(McpUptimeMs() - t0));
                    return mcp_err::WithHint(mcp_err::kConflict,
                        "追踪启动失败：摄像头不可用或检测器初始化失败",
                        "请确认摄像头已初始化、未被天眼独占，并稍后重试");
                }
                // 保留后台设定的死区，只更新 PID 增益与垂直轴开关（任务每帧同步生效）
                float dz = track.GetStatus().deadzone;
                track.SetPidGains(kp_x100 / 100.0f, ki_x100 / 100.0f, kd_x100 / 100.0f, dz);
                track.SetTiltEnabled(tilt != 0);
                McpLogCall("self.vision.track_person",
                           std::string(already ? "update gains" : "start") +
                           " kp=" + std::to_string(kp_x100) +
                           " ki=" + std::to_string(ki_x100) +
                           " kd=" + std::to_string(kd_x100), true,
                           static_cast<int>(McpUptimeMs() - t0));
                return std::string(already
                    ? "人形追踪已在运行，已更新闭环 PID 参数"
                    : "人形追踪已开启，云台将以闭环 PID 自动跟随画面中的行人");
            }
            if (!track.IsRunning()) {
                McpLogCall("self.vision.track_person", "already stopped", true,
                           static_cast<int>(McpUptimeMs() - t0));
                return std::string("人形追踪未开启，无需关闭");
            }
            track.Stop();
            McpLogCall("self.vision.track_person", "stop", true,
                       static_cast<int>(McpUptimeMs() - t0));
            return std::string("人形追踪已关闭");
        });

    ESP_LOGI(TAG, "天眼 4 个工具 + 人形追踪 1 个工具已注册");
}
