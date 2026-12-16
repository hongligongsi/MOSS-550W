// ============================================================================
// 文件：time_sync.h
// 模块：SNTP 时间校准与时区配置
// 职责：
//   1) 从 NVS 加载时区偏移（分钟）/NTP 服务器/自动校时开关，并应用 POSIX TZ；
//   2) 注册 IP_EVENT_STA_GOT_IP：拿到 IP 后启动 lwIP SNTP（默认 ntp.aliyun.com），
//      每小时自动重同步一次；作为小智 OTA server_time 的兜底与离线局域网校时；
//   3) 后台 /api/time 可改时区/NTP/自动开关并"立即校准"；配置持久化到 NVS。
// 说明：系统时钟统一存 UTC，显示/格式化由 TZ 环境变量驱动（localtime_r 自动转本地）。
//       因此 ota.cc 里 server_time 不再手工加时区偏移（见 patches/time-sync.patch）。
// ============================================================================
#ifndef TIME_SYNC_H
#define TIME_SYNC_H

#include <esp_event.h>
#include <esp_err.h>

#include <mutex>
#include <string>

class TimeSync {
public:
    struct Config {
        int tz_offset_min = 480;                       // 默认 UTC+8
        std::string ntp_server = "ntp.aliyun.com";     // 默认阿里云 NTP
        bool auto_sync = true;                         // 联网自动 SNTP 校时
    };

    static TimeSync& GetInstance();

    // 板级构造时调用一次：加载 NVS、设置 TZ、注册 IP 事件（不阻塞）
    void Init();

    Config GetConfig() const;

    // 部分更新：has_* 为 false 时保留原值；成功后写 NVS 并立即生效
    // 返回 ESP_ERR_INVALID_ARG 表示参数不合法，ESP_ERR_NVS_* 表示持久化失败
    esp_err_t UpdateConfig(bool has_tz, int tz_offset_min,
                           bool has_ntp, const std::string& ntp_server,
                           bool has_auto, bool auto_sync);

    // 立即向 NTP 服务器发起一次同步（不受 auto_sync 开关限制）
    void RequestSync();

    // 系统时间是否已有效（大于 2020-09-13；用于区分 1970 未对时状态）
    bool IsSynced() const;

    // 当前本地时间字符串，例如 "2026-12-17 02:10:00"；未对时返回 "--"
    std::string GetLocalTimeString() const;

private:
    TimeSync() = default;

    void LoadLocked();
    esp_err_t SaveLocked() const;
    void ApplyTzLocked();
    void StartSntpLocked();
    void StopSntpLocked();

    static void OnSntpSync(struct timeval* tv);
    static void OnIpEvent(void* arg, esp_event_base_t base, int32_t id, void* data);

    mutable std::mutex mutex_;
    int tz_offset_min_ = 480;
    std::string ntp_server_ = "ntp.aliyun.com";
    bool auto_sync_ = true;
    bool sntp_started_ = false;
    bool ip_handler_registered_ = false;
    esp_event_handler_instance_t ip_handler_inst_ = nullptr;
};

#endif  // TIME_SYNC_H
