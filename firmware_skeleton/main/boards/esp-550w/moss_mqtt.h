// ============================================================================
// 文件：moss_mqtt.h
// 模块：MQTT 客户端 + Home Assistant MQTT Discovery
// 职责：
//   1) 后台 /api/mqtt 配置 Broker 地址/端口/账号密码/ClientID/Discovery 前缀，
//      持久化到 NVS（moss_mqtt），运行时可启停、自动重连（5s）；
//   2) 连接成功后向 <prefix>/<component>/<node_id>_<object>/config 发布
//      retained 自动发现配置，HA 自动出现设备 "MOSS 550W" 下的实体；
//   3) 实体：主/副灯链 light(json)、追踪/天眼/红灯 switch、云台 pan/tilt number、
//      电量/电压/RSSI/芯片温度/空闲内存/运行时间 sensor、锁定目标 binary_sensor、
//      重启/云台回中 button；状态每 5s 上报（识别到变化也会立即上报）。
// 说明：所有 esp-mqtt 客户端生命周期与发布/订阅都在独立 worker 任务中串行执行；
//       事件回调只置位/入队，避免在 MQTT 任务里做耗时操作或死锁。
// ============================================================================
#ifndef MOSS_MQTT_H
#define MOSS_MQTT_H

#include <esp_err.h>
#include "mqtt_client.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

struct MqttConfig {
    bool enabled = false;
    std::string host;
    int port = 1883;
    std::string username;
    std::string password;
    std::string client_id;                        // 空 = 按 MAC 自动生成 moss550w-xxxxxx
    std::string discovery_prefix = "homeassistant";
};

class MossMqtt {
public:
    static MossMqtt& GetInstance();

    // 板级构造时调用一次：加载 NVS、生成节点名、启动 worker 任务
    void Init();

    MqttConfig GetConfig() const;

    // 校验配置（enabled 时 host 必填；prefix 为空自动补默认值），失败时 error 给出原因
    static bool ValidateConfig(const MqttConfig& cfg, std::string& error);

    // 保存 NVS 并异步重连（worker 任务 200ms 内应用）；error 为失败原因
    esp_err_t ApplyConfig(const MqttConfig& cfg, std::string& error);

    bool IsConnected() const { return connected_.load(std::memory_order_acquire); }
    // disabled / connecting / connected / error
    std::string GetStatus() const;
    std::string GetLastError() const;
    // 实际生效的 ClientID（配置为空时返回自动生成的）
    std::string GetResolvedClientId() const;
    // 主题前缀 node_id，例如 moss550w_a1b2c3
    std::string GetBaseTopic() const { return node_id_; }

    static constexpr int kEntityCount = 16;

private:
    MossMqtt() = default;

    struct Command {
        char suffix[40];
        char payload[128];
    };

    static void TaskEntry(void* arg);
    static void EventHandler(void* arg, esp_event_base_t base, int32_t event_id, void* data);

    void LoadLocked();
    esp_err_t SaveLocked() const;
    void WorkerLoop();
    void ApplyPendingConfig();
    void StartClient();
    void StopClient();
    void Announce();
    void PublishDiscovery();
    void PublishState();
    void HandleCommand(const std::string& suffix, const std::string& payload);
    void HandleLightCommand(bool is_sub, const std::string& payload);
    bool Publish(const std::string& topic, const std::string& payload, int qos = 0, bool retain = false);
    void SetLastError(const std::string& err);
    void SyncColorsFromLed();
    bool MainLightOn() const;
    bool SubLightOn() const;

    // ---- 配置（HTTP 任务与 worker 之间用 cfg_mutex_ 保护）----
    mutable std::mutex cfg_mutex_;
    MqttConfig config_;
    uint32_t config_gen_ = 0;

    // ---- worker 私有状态 ----
    uint32_t applied_gen_ = 0;
    esp_mqtt_client_handle_t client_ = nullptr;
    std::string node_id_;
    std::string default_client_id_;
    std::string avail_topic_;
    std::string runtime_uri_;
    std::string runtime_client_id_;
    std::string runtime_user_;
    std::string runtime_pass_;
    std::string runtime_prefix_ = "homeassistant";
    uint32_t main_color_ = 0x00FFFF;
    uint32_t sub_color_ = 0x00FFFF;
    void* cmd_queue_ = nullptr;
    void* task_handle_ = nullptr;

    // ---- 跨任务共享的原子/状态 ----
    std::atomic<bool> connected_{false};
    std::atomic<int> link_state_{0};          // 0 停止/禁用 1 连接中 2 已连接 3 错误
    std::atomic<bool> announce_needed_{false};
    std::atomic<bool> publish_requested_{false};
    mutable std::mutex err_mutex_;
    std::string last_error_;
};

#endif  // MOSS_MQTT_H
