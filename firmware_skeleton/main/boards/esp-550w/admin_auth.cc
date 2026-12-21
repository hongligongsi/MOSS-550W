// ============================================================================
// 文件：admin_auth.cc
// 模块：Web 后台鉴权实现
// 职责：加盐 SHA256 口令存储、RAM 会话表、日志环形缓冲、只读/仅局域网开关（NVS 持久化）。
// 依赖：admin_auth.h、config.h、net_lan.h、nvs.h、mbedtls/md.h、esp_random.h、esp_timer.h、cJSON.h。
// 注意：常量时间比较口令哈希，避免计时侧信道；token 使用硬件随机数。
// ============================================================================
#include "admin_auth.h"
#include "config.h"
#include "net_lan.h"

#include <cJSON.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <mbedtls/md.h>
#include <nvs.h>

#include <cstdio>
#include <cstring>

#define TAG "AdminAuth"

namespace {
constexpr const char* kNs = "admin";
constexpr const char* kKeySalt = "salt";
constexpr const char* kKeyHash = "hash";
constexpr const char* kKeyReadOnly = "readonly";
constexpr const char* kKeyLanOnly = "lan_only";
constexpr int64_t kTokenTtlMs = 30 * 60 * 1000;  // 会话 30 分钟
constexpr size_t kMinPasswordLen = 4;

std::string Sha256Hex(const std::string& input) {
    unsigned char digest[32];
    const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md(info, reinterpret_cast<const unsigned char*>(input.data()),
               input.size(), digest);
    char hex[65];
    for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return std::string(hex, 64);
}

bool ConstantTimeEquals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

int64_t NowMs() { return esp_timer_get_time() / 1000; }

std::string RandomHex(size_t bytes) {
    uint8_t buf[32];
    if (bytes > sizeof(buf)) bytes = sizeof(buf);
    esp_fill_random(buf, bytes);
    std::string out;
    out.reserve(bytes * 2);
    char tmp[3];
    for (size_t i = 0; i < bytes; ++i) {
        snprintf(tmp, sizeof(tmp), "%02x", buf[i]);
        out += tmp;
    }
    return out;
}
}  // namespace

AdminAuth& AdminAuth::GetInstance() {
    static AdminAuth instance;
    return instance;
}

void AdminAuth::Init() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) return;

    nvs_handle_t handle;
    if (nvs_open(kNs, NVS_READONLY, &handle) == ESP_OK) {
        uint8_t ro = 0, lo = 1;
        if (nvs_get_u8(handle, kKeyReadOnly, &ro) == ESP_OK) read_only_ = (ro != 0);
        if (nvs_get_u8(handle, kKeyLanOnly, &lo) == ESP_OK) lan_only_ = (lo != 0);
        nvs_close(handle);
    }

    if (!LoadCredentials()) {
        InitDefaultCredential();
    }
    initialized_ = true;
    ESP_LOGI(TAG, "Admin auth initialized (lan_only=%d read_only=%d)",
             lan_only_ ? 1 : 0, read_only_ ? 1 : 0);
}

bool AdminAuth::LoadCredentials() {
    nvs_handle_t handle;
    if (nvs_open(kNs, NVS_READONLY, &handle) != ESP_OK) return false;
    char salt[65] = {};
    char hash[65] = {};
    size_t salt_len = sizeof(salt);
    size_t hash_len = sizeof(hash);
    bool ok = nvs_get_str(handle, kKeySalt, salt, &salt_len) == ESP_OK &&
              nvs_get_str(handle, kKeyHash, hash, &hash_len) == ESP_OK;
    nvs_close(handle);
    if (!ok) return false;
    salt_ = salt;
    hash_ = hash;
    return !salt_.empty() && hash_.size() == 64;
}

bool AdminAuth::SaveCredentials() {
    nvs_handle_t handle;
    if (nvs_open(kNs, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed, credentials not persisted");
        return false;
    }
    nvs_set_str(handle, kKeySalt, salt_.c_str());
    nvs_set_str(handle, kKeyHash, hash_.c_str());
    esp_err_t err = nvs_commit(handle);
    nvs_close(handle);
    return err == ESP_OK;
}

void AdminAuth::InitDefaultCredential() {
    salt_ = RandomHex(8);
    hash_ = Sha256Hex(salt_ + ":" + ADMIN_DEFAULT_PASSWORD);
    SaveCredentials();
    ESP_LOGW(TAG, "Default admin password initialized (change it via /api/password)");
}

bool AdminAuth::CheckPassword(const std::string& password) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (salt_.empty()) return false;
    const std::string computed = Sha256Hex(salt_ + ":" + password);
    return ConstantTimeEquals(computed, hash_);
}

bool AdminAuth::ChangePassword(const std::string& old_password,
                               const std::string& new_password) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (new_password.size() < kMinPasswordLen) return false;
        const std::string computed = Sha256Hex(salt_ + ":" + old_password);
        if (!ConstantTimeEquals(computed, hash_)) return false;
        salt_ = RandomHex(8);
        hash_ = Sha256Hex(salt_ + ":" + new_password);
    }
    return SaveCredentials();
}

std::string AdminAuth::IssueToken() {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string token = RandomHex(16);  // 32 位十六进制
    const int64_t now = NowMs();
    // 优先复用空槽；否则替换最早过期的槽
    int slot = -1;
    for (int i = 0; i < kMaxSessions; ++i) {
        if (sessions_[i].token.empty() || sessions_[i].expire_ms <= now) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < kMaxSessions; ++i) {
            if (sessions_[i].expire_ms < sessions_[slot].expire_ms) slot = i;
        }
    }
    sessions_[slot].token = token;
    sessions_[slot].expire_ms = now + kTokenTtlMs;
    return token;
}

bool AdminAuth::ValidateToken(const std::string& token) {
    if (token.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    const int64_t now = NowMs();
    for (int i = 0; i < kMaxSessions; ++i) {
        if (!sessions_[i].token.empty() &&
            ConstantTimeEquals(sessions_[i].token, token)) {
            if (sessions_[i].expire_ms <= now) {
                sessions_[i].token.clear();
                return false;
            }
            sessions_[i].expire_ms = now + kTokenTtlMs;  // 滑动续期
            return true;
        }
    }
    return false;
}

void AdminAuth::RevokeToken(const std::string& token) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (int i = 0; i < kMaxSessions; ++i) {
        if (ConstantTimeEquals(sessions_[i].token, token)) {
            sessions_[i].token.clear();
            sessions_[i].expire_ms = 0;
            return;
        }
    }
}

bool AdminAuth::IsReadOnly() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return read_only_;
}

void AdminAuth::SetReadOnly(bool read_only) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        read_only_ = read_only;
    }
    nvs_handle_t handle;
    if (nvs_open(kNs, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u8(handle, kKeyReadOnly, read_only ? 1 : 0);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

bool AdminAuth::IsLanOnly() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lan_only_;
}

void AdminAuth::SetLanOnly(bool lan_only) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        lan_only_ = lan_only;
    }
    nvs_handle_t handle;
    if (nvs_open(kNs, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u8(handle, kKeyLanOnly, lan_only ? 1 : 0);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

bool AdminAuth::IsLanIp(const std::string& ip) {
    // 委托 net_lan：IPv4 RFC1918/回环 + IPv6 链路本地/唯一本地/映射地址
    return net_lan::IsPrivateIpText(ip);
}

void AdminAuth::Log(const std::string& ip, const std::string& action,
                    const std::string& detail, bool ok) {
    std::lock_guard<std::mutex> lock(mutex_);
    LogEntry& e = logs_[log_head_];
    e.uptime_ms = NowMs();
    snprintf(e.ip, sizeof(e.ip), "%s", ip.c_str());
    snprintf(e.action, sizeof(e.action), "%s", action.c_str());
    snprintf(e.detail, sizeof(e.detail), "%s", detail.c_str());
    e.ok = ok;
    log_head_ = (log_head_ + 1) % kMaxLogs;
    if (log_count_ < kMaxLogs) ++log_count_;
}

std::string AdminAuth::LogsToJson() const {
    std::lock_guard<std::mutex> lock(mutex_);
    cJSON* arr = cJSON_CreateArray();
    for (int i = 0; i < log_count_; ++i) {
        int idx = (log_head_ - 1 - i + kMaxLogs * 2) % kMaxLogs;
        const LogEntry& e = logs_[idx];
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "t", static_cast<double>(e.uptime_ms));
        cJSON_AddStringToObject(item, "ip", e.ip);
        cJSON_AddStringToObject(item, "action", e.action);
        cJSON_AddStringToObject(item, "detail", e.detail);
        cJSON_AddBoolToObject(item, "ok", e.ok);
        cJSON_AddItemToArray(arr, item);
    }
    char* text = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = text != nullptr ? text : "[]";
    if (text != nullptr) cJSON_free(text);
    return out;
}

std::string AdminAuth::SettingsToJson() const {
    std::lock_guard<std::mutex> lock(mutex_);
    int active = 0;
    const int64_t now = NowMs();
    for (int i = 0; i < kMaxSessions; ++i) {
        if (!sessions_[i].token.empty() && sessions_[i].expire_ms > now) ++active;
    }
    char buf[128];
    snprintf(buf, sizeof(buf),
             "{\"ok\":true,\"read_only\":%s,\"lan_only\":%s,\"sessions\":%d}",
             read_only_ ? "true" : "false",
             lan_only_ ? "true" : "false", active);
    return std::string(buf);
}
