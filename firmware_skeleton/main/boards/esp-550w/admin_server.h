// ============================================================================
// 文件：admin_server.h
// 模块：设备端后台 HTTP 服务器声明
// 职责：声明 AdminServer 单例与 Start(uint16_t)/Stop() 接口，对外暴露 :8080 管理后台与 mDNS 主机名 moss-admin.local。
// 依据：反编译确认原厂在 :80 跑 esp_http_server + mDNS（配网 /scan、/submit、/reboot 与本地 OTA 上传页 /Now），故本后台独立 :8080 避免冲突。
// 依赖：esp_http_server.h、mdns.h、cJSON.h（均 ESP-IDF 自带，mdns 需在 Kconfig 启用）。
// 注意：调试用途，当前未做鉴权；接入不可信网络前应加访问口令或限制来源 IP。
// ============================================================================
#ifndef ADMIN_SERVER_H
#define ADMIN_SERVER_H

// ============================================================================
// AdminServer —— 550W 设备端后台管理界面（HTTP + REST + mDNS）
// ----------------------------------------------------------------------------
// 与原厂网页端口隔离、互不冲突：
//   :80   小智框架配网 portal（/scan /submit /reboot）与本地 OTA（/Now）
//   :8080 本管理后台（moss-admin.local），专供复刻调试
//
// 路由（详见 admin_server.cc）：
//   GET  /                -> 内嵌单页管理界面
//   GET  /api/status      -> 设备状态/电量/IP/电机角度/天眼/灯效 的 JSON
//   POST /api/led         -> 灯效控制（effect/color/period/brightness）
//   POST /api/led/red     -> 天眼红色呼吸等级 setRedBreathLevel(0/1/2)
//   POST /api/motor       -> 电机旋转（axis/angle/direction/speed）
//   POST /api/motor/stop  -> 停止电机
//   POST /api/skyeye      -> 天眼 start/stop（联动红灯，复用 MCP 工具逻辑）
//   POST /api/reboot      -> 重启设备
//
// 反编译呼应：原厂固件确有 esp_http_server + mDNS（日志 "Web server started"、
// "Failed to init mDNS"、httpd_register_uri_handler），本模块是面向复刻调试的
// 独立增强，不是原厂代码的复制。
// ============================================================================

#include <esp_err.h>
#include <cstdint>

class AdminServer {
public:
    static AdminServer& GetInstance();

    // 启动服务器（幂等）。port 默认 8080，mDNS 主机名 moss-admin.local。
    esp_err_t Start(uint16_t port = 8080);

    // 停止服务器并释放 mDNS 服务（正常运行不需调用）
    void Stop();

    bool IsRunning() const { return running_; }

private:
    AdminServer() = default;
    ~AdminServer() = default;
    AdminServer(const AdminServer&) = delete;
    AdminServer& operator=(const AdminServer&) = delete;

    bool running_ = false;
    void* server_handle_ = nullptr;   // httpd_handle_t，避免头文件引入依赖
};

#endif // ADMIN_SERVER_H
