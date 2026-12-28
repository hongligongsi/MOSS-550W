// ============================================================================
// 文件：skyeye_stream.h
// 模块：天眼 MJPEG 推流服务声明
// 职责：声明独立 HTTP 推流服务，提供 MJPEG 视频流、JPEG 快照、状态 JSON 与简易观看页。
// 依据：反编译 FUN_42020610 中的 MossStreamServer 与 mDNS 服务；OV2640 直出 JPEG，适合 MJPEG。
// 依赖：camera_ov2640.h、esp_http_server.h、esp_err.h。
// 注意：默认监听 80 端口，与后台管理 :8080 分离；同一时间最多允许 2 个推流客户端，避免占满 PSRAM 与 WiFi。
// ============================================================================
#ifndef SKYEYE_STREAM_H
#define SKYEYE_STREAM_H

#include "camera_ov2640.h"
#include "skyeye_presets.h"
#include <esp_err.h>
#include <esp_http_server.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

class SkyEyeStreamServer {
public:
    static SkyEyeStreamServer& GetInstance();

    // 启动推流服务。camera 必须已完成初始化；port 默认 80。
    // frame_interval_ms 为相邻 JPEG 帧的最小间隔，默认 100ms（约 10fps）。
    esp_err_t Start(Ov2640Camera* camera, uint16_t port = 80,
                    uint32_t frame_interval_ms = 100);

    // 停止服务并断开所有客户端。线程安全，可从 MCP 或 Web 后台调用。
    void Stop();

    // ---- 五档清晰度（极速 / 流畅 / 跟随同档 / 高清 / 超清）----
    // 运行时切换立即生效并写入 NVS；未启动时调用仅保存，下次 Start 生效。
    // preset 取值见 skyeye_presets::Preset（0..4），越界返回 ESP_ERR_INVALID_ARG。
    esp_err_t SetQualityPreset(int preset);
    int GetQualityPreset() const { return preset_.load(std::memory_order_acquire); }
    // 当前实际帧间隔（毫秒）
    uint32_t GetFrameIntervalMs() const {
        return frame_interval_ms_.load(std::memory_order_acquire);
    }
    // 当前有效采集帧率：无人观看（clients=0）时不抓帧，返回 0（自动降速至停采）
    int GetEffectiveFps() const;

    bool IsRunning() const { return running_.load(std::memory_order_acquire); }
    size_t GetClientCount() const { return client_count_.load(std::memory_order_acquire); }
    uint16_t GetPort() const { return port_; }

    // 返回当前最佳访问地址；未获取到 IP 时回退到 http://moss-admin.local/。
    std::string GetAccessUrl() const;

    // 完整状态 JSON（/status 与后台 /api/status 共用）
    std::string BuildStatusJson() const;

private:
    SkyEyeStreamServer() = default;
    ~SkyEyeStreamServer() = default;
    SkyEyeStreamServer(const SkyEyeStreamServer&) = delete;
    SkyEyeStreamServer& operator=(const SkyEyeStreamServer&) = delete;

    static esp_err_t HandleRoot(httpd_req_t* req);
    static esp_err_t HandleStream(httpd_req_t* req);
    static esp_err_t HandleSnapshot(httpd_req_t* req);
    static esp_err_t HandleStatus(httpd_req_t* req);
    static esp_err_t HandleQuality(httpd_req_t* req);

    // 把档位应用到摄像头并更新帧间隔（调用方须持 preset_mutex_）
    esp_err_t ApplyPresetLocked(int preset);
    void LoadSavedPreset();
    void SavePreset(int preset) const;

    httpd_handle_t server_ = nullptr;
    Ov2640Camera* camera_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<size_t> client_count_{0};
    uint16_t port_ = 80;
    std::atomic<uint32_t> frame_interval_ms_{100};
    std::atomic<int> preset_{skyeye_presets::kDefaultPreset};
    mutable std::mutex preset_mutex_;   // 保护摄像头参数切换与资源应用
    uint64_t frames_sent_ = 0;          // 成功发出的帧计数（/status 统计）
    uint64_t stale_reclaims_ = 0;       // 自动回收的僵死/断开连接数
    bool mdns_service_added_ = false;
};

#endif // SKYEYE_STREAM_H
