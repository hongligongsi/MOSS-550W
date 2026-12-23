// ============================================================================
// 文件：admin_auth.h
// 模块：Web 管理后台鉴权、会话、只读模式、来源限制与操作日志
// 职责：管理员口令（盐值 SHA256，存 NVS）、会话 token、来源 IP 判定、操作日志环形缓冲、
//       只读模式与仅局域网开关。
// 依据：Roadmap 第四阶段「Web 后台安全」。
// 依赖：nvs、mbedtls/md.h、esp_random.h、esp_timer.h；net_lan.h。
// 注意：口令只存加盐哈希；会话只在 RAM（重启即失效）；日志上限 64 条定长存储（见 wiki/Logs-and-Status.md）。
// ============================================================================
#ifndef ADMIN_AUTH_H
#define ADMIN_AUTH_H

#include <cstdint>
#include <mutex>
#include <string>

class AdminAuth {
public:
    static AdminAuth& GetInstance();

    // 初始化：加载 NVS 设置，首次启动用 ADMIN_DEFAULT_PASSWORD 生成口令哈希
    void Init();

    // 口令校验 / 修改
    bool CheckPassword(const std::string& password) const;
    bool ChangePassword(const std::string& old_password, const std::string& new_password);

    // 会话 token（32 位十六进制，30 分钟过期，滑动续期）
    std::string IssueToken();
    bool ValidateToken(const std::string& token);
    void RevokeToken(const std::string& token);

    // 只读模式：开启后所有写操作（POST）返回 403
    bool IsReadOnly() const;
    void SetReadOnly(bool read_only);

    // 仅局域网访问：开启后非私有网段来源返回 403
    bool IsLanOnly() const;
    void SetLanOnly(bool lan_only);

    // 私有/回环 IPv4 判定（委托 net_lan.h 纯逻辑）
    static bool IsLanIp(const std::string& ip);

    // 操作日志（最多 64 条，最新在前）
    void Log(const std::string& ip, const std::string& action,
             const std::string& detail, bool ok);
    std::string LogsToJson() const;

    // {"ok":true,"read_only":false,"lan_only":true,"sessions":n}
    std::string SettingsToJson() const;

private:
    AdminAuth() = default;
    AdminAuth(const AdminAuth&) = delete;
    AdminAuth& operator=(const AdminAuth&) = delete;

    struct Session {
        std::string token;
        int64_t expire_ms = 0;
    };
    struct LogEntry {
        int64_t uptime_ms = 0;
        char ip[40] = {};
        char action[32] = {};
        char detail[120] = {};
        bool ok = true;
    };

    bool LoadCredentials();
    bool SaveCredentials();
    void InitDefaultCredential();

    mutable std::mutex mutex_;
    std::string salt_;
    std::string hash_;
    bool read_only_ = false;
    bool lan_only_ = true;
    bool initialized_ = false;

    static constexpr int kMaxSessions = 4;
    Session sessions_[kMaxSessions];

    // 后台操作日志容量：与 wiki/Logs-and-Status.md 及运行日志缓冲保持 64 条一致
    static constexpr int kMaxLogs = 64;
    LogEntry logs_[kMaxLogs];
    int log_head_ = 0;
    int log_count_ = 0;
};

#endif // ADMIN_AUTH_H
