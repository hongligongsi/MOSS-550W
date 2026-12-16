// ============================================================================
// 文件：time_sync.cc
// 模块：SNTP 时间校准与时区配置实现
// 依赖：esp_sntp（lwIP）、esp_event、nvs、net_config_logic.h
// ============================================================================
#include "time_sync.h"
#include "net_config_logic.h"

#include <esp_log.h>
#include <esp_netif.h>
#include <esp_sntp.h>
#include <esp_wifi.h>
#include <nvs.h>
#include <nvs_flash.h>

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/time.h>

#define TAG "TimeSync"

namespace {
const char* kNvsNamespace = "moss_time";
const char* kKeyTz = "tz_min";
const char* kKeyNtp = "ntp";
const char* kKeyAuto = "auto";
// 2020-09-13 UTC：低于它说明还没对过时（芯片上电默认 1970）
constexpr time_t kValidEpochFloor = 1600000000;
constexpr uint32_t kResyncIntervalMs = 60 * 60 * 1000;   // 每小时重同步一次
}  // namespace

TimeSync& TimeSync::GetInstance() {
    static TimeSync instance;
    return instance;
}

void TimeSync::Init() {
    std::lock_guard<std::mutex> lock(mutex_);
    LoadLocked();
    ApplyTzLocked();

    // 与 WifiManager 相同：若默认事件循环已创建会返回 ESP_ERR_INVALID_STATE，忽略即可。
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "create default event loop failed: %s", esp_err_to_name(err));
    }
    if (!ip_handler_registered_) {
        err = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, &TimeSync::OnIpEvent, this,
            &ip_handler_inst_);
        if (err == ESP_OK) {
            ip_handler_registered_ = true;
        } else {
            ESP_LOGW(TAG, "register IP_EVENT handler failed: %s", esp_err_to_name(err));
        }
    }
    ESP_LOGI(TAG, "time config: tz=UTC%s%d:%02d ntp=%s auto=%d",
             tz_offset_min_ >= 0 ? "+" : "-",
             std::abs(tz_offset_min_) / 60, std::abs(tz_offset_min_) % 60,
             ntp_server_.c_str(), auto_sync_ ? 1 : 0);
}

void TimeSync::LoadLocked() {
    nvs_handle_t handle;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        tz_offset_min_ = time_logic::kDefaultTzOffsetMin;
        ntp_server_ = time_logic::kDefaultNtpServer;
        auto_sync_ = true;
        return;
    }
    int32_t tz = time_logic::kDefaultTzOffsetMin;
    if (nvs_get_i32(handle, kKeyTz, &tz) == ESP_OK && time_logic::IsValidTzOffset(tz)) {
        tz_offset_min_ = tz;
    }
    size_t len = 0;
    if (nvs_get_str(handle, kKeyNtp, nullptr, &len) == ESP_OK && len > 1 && len <= 64) {
        std::string buf(len, '\0');
        if (nvs_get_str(handle, kKeyNtp, &buf[0], &len) == ESP_OK) {
            buf.resize(std::strlen(buf.c_str()));
            if (time_logic::IsValidNtpServer(buf)) ntp_server_ = buf;
        }
    }
    uint8_t auto_sync = 1;
    if (nvs_get_u8(handle, kKeyAuto, &auto_sync) == ESP_OK) {
        auto_sync_ = (auto_sync != 0);
    }
    nvs_close(handle);
}

esp_err_t TimeSync::SaveLocked() const {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_set_i32(handle, kKeyTz, tz_offset_min_);
    if (err == ESP_OK) err = nvs_set_str(handle, kKeyNtp, ntp_server_.c_str());
    if (err == ESP_OK) err = nvs_set_u8(handle, kKeyAuto, auto_sync_ ? 1 : 0);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs save failed: %s", esp_err_to_name(err));
    }
    return err;
}

void TimeSync::ApplyTzLocked() {
    const std::string tz = time_logic::BuildPosixTz(tz_offset_min_);
    setenv("TZ", tz.c_str(), 1);
    tzset();
    ESP_LOGI(TAG, "timezone applied: offset=%d min TZ=%s", tz_offset_min_, tz.c_str());
}

TimeSync::Config TimeSync::GetConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Config cfg;
    cfg.tz_offset_min = tz_offset_min_;
    cfg.ntp_server = ntp_server_;
    cfg.auto_sync = auto_sync_;
    return cfg;
}

esp_err_t TimeSync::UpdateConfig(bool has_tz, int tz_offset_min,
                                 bool has_ntp, const std::string& ntp_server,
                                 bool has_auto, bool auto_sync) {
    if (has_tz && !time_logic::IsValidTzOffset(tz_offset_min)) return ESP_ERR_INVALID_ARG;
    if (has_ntp && !time_logic::IsValidNtpServer(ntp_server)) return ESP_ERR_INVALID_ARG;

    std::lock_guard<std::mutex> lock(mutex_);
    const int old_tz = tz_offset_min_;
    const std::string old_ntp = ntp_server_;
    const bool old_auto = auto_sync_;

    if (has_tz) tz_offset_min_ = tz_offset_min;
    if (has_ntp) ntp_server_ = ntp_server;
    if (has_auto) auto_sync_ = auto_sync;

    esp_err_t err = SaveLocked();
    if (old_tz != tz_offset_min_) ApplyTzLocked();

    const bool server_changed = (old_ntp != ntp_server_);
    if (has_auto && !auto_sync_ && old_auto) {
        // 关闭自动校时：停止周期轮询；手动"立即校准"仍可用
        StopSntpLocked();
    } else if (auto_sync_ && (server_changed || (has_auto && auto_sync_ && !old_auto))) {
        StartSntpLocked();
    } else if (has_auto && !auto_sync_ && server_changed) {
        // 自动已关：不启动，等手动触发
    }
    return err;
}

void TimeSync::RequestSync() {
    std::lock_guard<std::mutex> lock(mutex_);
    StartSntpLocked();
}

void TimeSync::StartSntpLocked() {
    if (ntp_server_.empty()) return;
    if (sntp_started_) {
        esp_sntp_stop();
        sntp_started_ = false;
    }
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, ntp_server_.c_str());
    sntp_set_time_sync_notification_cb(&TimeSync::OnSntpSync);
    sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);
    sntp_set_sync_interval(kResyncIntervalMs);
    esp_sntp_init();
    sntp_started_ = true;
    ESP_LOGI(TAG, "SNTP started: server=%s interval=%us", ntp_server_.c_str(),
             static_cast<unsigned>(kResyncIntervalMs / 1000));
}

void TimeSync::StopSntpLocked() {
    if (sntp_started_) {
        esp_sntp_stop();
        sntp_started_ = false;
        ESP_LOGI(TAG, "SNTP stopped (auto sync disabled)");
    }
}

void TimeSync::OnIpEvent(void* arg, esp_event_base_t base, int32_t id, void* data) {
    auto* self = static_cast<TimeSync*>(arg);
    if (base != IP_EVENT || id != IP_EVENT_STA_GOT_IP) return;
    std::lock_guard<std::mutex> lock(self->mutex_);
    if (!self->auto_sync_) return;
    // 每次重新拿到 IP 都重启 SNTP：换路由器/重连后立即校准
    self->StartSntpLocked();
}

void TimeSync::OnSntpSync(struct timeval* tv) {
    if (tv == nullptr) return;
    struct tm tm_info;
    localtime_r(&tv->tv_sec, &tm_info);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_info);
    ESP_LOGI(TAG, "SNTP synced: %s", buf);
}

bool TimeSync::IsSynced() const {
    return time(nullptr) >= kValidEpochFloor;
}

std::string TimeSync::GetLocalTimeString() const {
    const time_t now = time(nullptr);
    if (now < kValidEpochFloor) return "--";
    struct tm tm_info;
    localtime_r(&now, &tm_info);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_info);
    return std::string(buf);
}
