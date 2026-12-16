// ============================================================================
// 文件：moss_mqtt.cc
// 模块：MQTT 客户端 + Home Assistant MQTT Discovery 实现
// 依赖：espressif__mqtt (esp-mqtt 1.x)、cJSON、NVS、各业务单例
// 约定：
//   - 所有客户端创建/销毁/发布/订阅仅在 worker 任务执行；
//   - 事件回调只更新原子状态、记录错误、把命令投递到队列；
//   - 配置更新由 HTTP 任务写 RAM/NVS 并 config_gen_++，worker 感知后重连。
// ============================================================================
#include "moss_mqtt.h"
#include "config.h"
#include "net_config_logic.h"
#include "application.h"
#include "board.h"
#include "power_manager.h"
#include "person_track.h"
#include "stepper_motor.h"
#include "ws2812_led.h"
#include "mcp_tools/mcp_skyeye.h"

#include <esp_log.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <cJSON.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define TAG "MossMqtt"

namespace {
const char* kNvsNamespace = "moss_mqtt";
const char* kKeyEnabled = "enabled";
const char* kKeyHost = "host";
const char* kKeyPort = "port";
const char* kKeyUser = "user";
const char* kKeyPass = "pass";
const char* kKeyClient = "client";
const char* kKeyPrefix = "prefix";
constexpr uint32_t kStatePeriodMs = 5000;

std::string Trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

bool ParseOnOff(const std::string& raw, bool& on) {
    const std::string s = Trim(raw);
    if (s == "ON" || s == "on" || s == "On" || s == "1" || s == "true" || s == "TRUE") {
        on = true;
        return true;
    }
    if (s == "OFF" || s == "off" || s == "Off" || s == "0" || s == "false" || s == "FALSE") {
        on = false;
        return true;
    }
    return false;
}

int ClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
float ClampFloat(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

}  // namespace

MossMqtt& MossMqtt::GetInstance() {
    static MossMqtt instance;
    return instance;
}

void MossMqtt::Init() {
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        LoadLocked();
        config_gen_ = 1;
    }

    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        ESP_LOGW(TAG, "read MAC failed, use zero suffix");
    }
    node_id_ = mqtt_logic::BaseTopic(mac);
    default_client_id_ = mqtt_logic::DefaultClientId(mac);
    avail_topic_ = node_id_ + "/availability";
    SyncColorsFromLed();

    cmd_queue_ = xQueueCreate(8, sizeof(Command));
    if (cmd_queue_ == nullptr) {
        ESP_LOGE(TAG, "create command queue failed");
        return;
    }
    TaskHandle_t handle = nullptr;
    if (xTaskCreate(&MossMqtt::TaskEntry, "moss_mqtt", 6144, this, 4, &handle) != pdPASS) {
        ESP_LOGE(TAG, "create worker task failed");
        return;
    }
    task_handle_ = handle;
    ESP_LOGI(TAG, "MQTT module ready: node=%s client=%s enabled=%d host=%s",
             node_id_.c_str(), default_client_id_.c_str(),
             config_.enabled ? 1 : 0, config_.host.empty() ? "(none)" : config_.host.c_str());
}

void MossMqtt::TaskEntry(void* arg) {
    static_cast<MossMqtt*>(arg)->WorkerLoop();
}

// ============================================================================
// 配置读写
// ============================================================================
void MossMqtt::LoadLocked() {
    config_ = MqttConfig();
    nvs_handle_t handle;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) return;

    uint8_t enabled = 0;
    if (nvs_get_u8(handle, kKeyEnabled, &enabled) == ESP_OK) config_.enabled = (enabled != 0);
    int32_t port = mqtt_logic::kDefaultPort;
    if (nvs_get_i32(handle, kKeyPort, &port) == ESP_OK && mqtt_logic::IsValidPort(port)) {
        config_.port = static_cast<int>(port);
    }

    auto read_str = [&handle](const char* key, size_t max_len, std::string& out) {
        size_t len = 0;
        if (nvs_get_str(handle, key, nullptr, &len) != ESP_OK || len <= 1 || len > max_len + 1) return;
        std::string buf(len, '\0');
        if (nvs_get_str(handle, key, &buf[0], &len) == ESP_OK) {
            buf.resize(std::strlen(buf.c_str()));
            out = buf;
        }
    };
    read_str(kKeyHost, mqtt_logic::kMaxHost, config_.host);
    read_str(kKeyUser, mqtt_logic::kMaxUsername, config_.username);
    read_str(kKeyPass, mqtt_logic::kMaxPassword, config_.password);
    read_str(kKeyClient, mqtt_logic::kMaxClientId, config_.client_id);
    read_str(kKeyPrefix, mqtt_logic::kMaxDiscoveryPrefix, config_.discovery_prefix);
    nvs_close(handle);

    // NVS 中值损坏时回退到默认值，避免启动后客户端参数非法
    if (!config_.host.empty() && !mqtt_logic::IsValidHost(config_.host)) config_.host.clear();
    if (!mqtt_logic::IsValidUsername(config_.username)) config_.username.clear();
    if (!mqtt_logic::IsValidPassword(config_.password)) config_.password.clear();
    if (!mqtt_logic::IsValidClientId(config_.client_id)) config_.client_id.clear();
    if (!mqtt_logic::IsValidDiscoveryPrefix(config_.discovery_prefix)) {
        config_.discovery_prefix = mqtt_logic::kDefaultDiscoveryPrefix;
    }
}

esp_err_t MossMqtt::SaveLocked() const {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_set_u8(handle, kKeyEnabled, config_.enabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_str(handle, kKeyHost, config_.host.c_str());
    if (err == ESP_OK) err = nvs_set_i32(handle, kKeyPort, config_.port);
    if (err == ESP_OK) err = nvs_set_str(handle, kKeyUser, config_.username.c_str());
    if (err == ESP_OK) err = nvs_set_str(handle, kKeyPass, config_.password.c_str());
    if (err == ESP_OK) err = nvs_set_str(handle, kKeyClient, config_.client_id.c_str());
    if (err == ESP_OK) err = nvs_set_str(handle, kKeyPrefix, config_.discovery_prefix.c_str());
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) ESP_LOGE(TAG, "nvs save failed: %s", esp_err_to_name(err));
    return err;
}

MqttConfig MossMqtt::GetConfig() const {
    std::lock_guard<std::mutex> lock(cfg_mutex_);
    return config_;
}

bool MossMqtt::ValidateConfig(const MqttConfig& raw, std::string& error) {
    MqttConfig cfg = raw;
    if (cfg.discovery_prefix.empty()) cfg.discovery_prefix = mqtt_logic::kDefaultDiscoveryPrefix;
    if (cfg.port == 0) cfg.port = mqtt_logic::kDefaultPort;

    if (cfg.enabled && cfg.host.empty()) {
        error = "启用 MQTT 时 broker 地址不能为空";
        return false;
    }
    if (!cfg.host.empty() && !mqtt_logic::IsValidHost(cfg.host)) {
        error = "broker 地址格式无效：仅填主机名或 IP，不要带 mqtt:// 或端口";
        return false;
    }
    if (!mqtt_logic::IsValidPort(cfg.port)) {
        error = "端口必须在 1~65535 之间";
        return false;
    }
    if (!mqtt_logic::IsValidUsername(cfg.username)) {
        error = "用户名过长或包含控制字符（≤32 字节）";
        return false;
    }
    if (!mqtt_logic::IsValidPassword(cfg.password)) {
        error = "密码过长或包含换行符（≤64 字节）";
        return false;
    }
    if (!mqtt_logic::IsValidClientId(cfg.client_id)) {
        error = "Client ID 只能包含字母数字 _ -，且不超过 32 字符";
        return false;
    }
    if (!mqtt_logic::IsValidDiscoveryPrefix(cfg.discovery_prefix)) {
        error = "Discovery 前缀只能包含字母数字 _ - /，且不能以 / 开头或结尾";
        return false;
    }
    error.clear();
    return true;
}

esp_err_t MossMqtt::ApplyConfig(const MqttConfig& raw, std::string& error) {
    MqttConfig cfg = raw;
    cfg.host = Trim(cfg.host);
    cfg.username = Trim(cfg.username);
    cfg.client_id = Trim(cfg.client_id);
    cfg.discovery_prefix = Trim(cfg.discovery_prefix);
    if (cfg.discovery_prefix.empty()) cfg.discovery_prefix = mqtt_logic::kDefaultDiscoveryPrefix;
    if (cfg.port == 0) cfg.port = mqtt_logic::kDefaultPort;
    if (!ValidateConfig(cfg, error)) return ESP_ERR_INVALID_ARG;

    esp_err_t err;
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        config_ = cfg;
        config_gen_++;
        err = SaveLocked();
    }
    // 无论 NVS 是否落盘都让内存配置生效并重连
    if (task_handle_ != nullptr) {
        xTaskNotifyGive(static_cast<TaskHandle_t>(task_handle_));
    }
    if (err != ESP_OK) error = std::string("配置已生效但 NVS 保存失败: ") + esp_err_to_name(err);
    ESP_LOGI(TAG, "config applied: enabled=%d host=%s:%d user=%s prefix=%s client=%s",
             cfg.enabled ? 1 : 0, cfg.host.c_str(), cfg.port,
             cfg.username.empty() ? "(none)" : cfg.username.c_str(),
             cfg.discovery_prefix.c_str(),
             cfg.client_id.empty() ? "(auto)" : cfg.client_id.c_str());
    return err;
}

std::string MossMqtt::GetResolvedClientId() const {
    std::lock_guard<std::mutex> lock(cfg_mutex_);
    return config_.client_id.empty() ? default_client_id_ : config_.client_id;
}

std::string MossMqtt::GetStatus() const {
    MqttConfig cfg = GetConfig();
    if (!cfg.enabled || cfg.host.empty()) return "disabled";
    switch (link_state_.load(std::memory_order_acquire)) {
        case 2: return "connected";
        case 3: return "error";
        default: return "connecting";
    }
}

std::string MossMqtt::GetLastError() const {
    std::lock_guard<std::mutex> lock(err_mutex_);
    return last_error_;
}

void MossMqtt::SetLastError(const std::string& err) {
    std::lock_guard<std::mutex> lock(err_mutex_);
    last_error_ = err;
}

// ============================================================================
// Worker：串行处理配置切换、命令、发现与状态上报
// ============================================================================
void MossMqtt::WorkerLoop() {
    uint32_t last_pub_ms = 0;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
        ApplyPendingConfig();

        bool handled_cmd = false;
        if (cmd_queue_ != nullptr) {
            Command cmd;
            while (xQueueReceive(static_cast<QueueHandle_t>(cmd_queue_), &cmd, 0) == pdTRUE) {
                HandleCommand(std::string(cmd.suffix), std::string(cmd.payload));
                handled_cmd = true;
            }
        }

        if (client_ != nullptr && connected_.load(std::memory_order_acquire)) {
            if (announce_needed_.exchange(false, std::memory_order_acq_rel)) {
                Announce();
            }
            const uint32_t now = static_cast<uint32_t>(esp_log_timestamp());
            if (handled_cmd || publish_requested_.exchange(false, std::memory_order_acq_rel) ||
                now - last_pub_ms >= kStatePeriodMs) {
                PublishState();
                last_pub_ms = now;
            }
        }
    }
}

void MossMqtt::ApplyPendingConfig() {
    MqttConfig cfg;
    uint32_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        gen = config_gen_;
        cfg = config_;
    }
    if (gen == applied_gen_) return;
    applied_gen_ = gen;

    StopClient();

    if (!cfg.enabled || cfg.host.empty()) {
        link_state_.store(0, std::memory_order_release);
        SetLastError("");
        ESP_LOGI(TAG, "MQTT disabled or broker empty, client stopped");
        return;
    }

    runtime_uri_ = "mqtt://" + cfg.host + ":" + std::to_string(cfg.port);
    runtime_client_id_ = cfg.client_id.empty() ? default_client_id_ : cfg.client_id;
    runtime_user_ = cfg.username;
    runtime_pass_ = cfg.password;
    runtime_prefix_ = cfg.discovery_prefix;

    StartClient();
}

void MossMqtt::StartClient() {
    esp_mqtt_client_config_t cfg = {};
    cfg.broker.address.uri = runtime_uri_.c_str();
    cfg.credentials.client_id = runtime_client_id_.c_str();
    cfg.credentials.username = runtime_user_.empty() ? nullptr : runtime_user_.c_str();
    cfg.credentials.authentication.password = runtime_pass_.empty() ? nullptr : runtime_pass_.c_str();
    cfg.session.keepalive = 30;
    cfg.session.last_will.topic = avail_topic_.c_str();
    cfg.session.last_will.msg = "offline";
    cfg.session.last_will.msg_len = 7;
    cfg.session.last_will.qos = 1;
    cfg.session.last_will.retain = 1;
    cfg.network.reconnect_timeout_ms = 5000;
    cfg.network.timeout_ms = 5000;
    cfg.task.stack_size = 6144;
    cfg.task.priority = 4;
    cfg.buffer.size = 2048;
    cfg.buffer.out_size = 2048;

    esp_mqtt_client_handle_t c = esp_mqtt_client_init(&cfg);
    if (c == nullptr) {
        link_state_.store(3, std::memory_order_release);
        SetLastError("MQTT 客户端初始化失败");
        ESP_LOGE(TAG, "esp_mqtt_client_init failed");
        return;
    }
    client_ = c;
    esp_mqtt_client_register_event(client_, MQTT_EVENT_ANY, &MossMqtt::EventHandler, this);
    esp_err_t err = esp_mqtt_client_start(client_);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_mqtt_client_start failed: %s", esp_err_to_name(err));
        esp_mqtt_client_destroy(client_);
        client_ = nullptr;
        link_state_.store(3, std::memory_order_release);
        SetLastError(std::string("MQTT 启动失败: ") + esp_err_to_name(err));
        return;
    }
    link_state_.store(1, std::memory_order_release);
    ESP_LOGI(TAG, "MQTT client starting: uri=%s client_id=%s", runtime_uri_.c_str(),
             runtime_client_id_.c_str());
}

void MossMqtt::StopClient() {
    if (client_ != nullptr) {
        if (connected_.load(std::memory_order_acquire)) {
            Publish(avail_topic_, "offline", 1, true);
        }
        esp_mqtt_client_stop(client_);
        esp_mqtt_client_destroy(client_);
        client_ = nullptr;
    }
    connected_.store(false, std::memory_order_release);
    announce_needed_.store(false, std::memory_order_release);
    publish_requested_.store(false, std::memory_order_release);
    link_state_.store(0, std::memory_order_release);
}

// ============================================================================
// MQTT 事件回调（运行在 esp-mqtt 任务；只置位、记录错误、入队）
// ============================================================================
void MossMqtt::EventHandler(void* arg, esp_event_base_t base, int32_t event_id, void* data) {
    (void)base;
    auto* self = static_cast<MossMqtt*>(arg);
    auto* ev = static_cast<esp_mqtt_event_handle_t>(data);
    if (self == nullptr || ev == nullptr) return;

    switch (event_id) {
        case MQTT_EVENT_CONNECTED:
            self->connected_.store(true, std::memory_order_release);
            self->link_state_.store(2, std::memory_order_release);
            self->SetLastError("");
            self->announce_needed_.store(true, std::memory_order_release);
            if (self->task_handle_ != nullptr) {
                xTaskNotifyGive(static_cast<TaskHandle_t>(self->task_handle_));
            }
            ESP_LOGI(TAG, "MQTT connected to %s", self->runtime_uri_.c_str());
            break;

        case MQTT_EVENT_DISCONNECTED:
            self->connected_.store(false, std::memory_order_release);
            if (self->link_state_.load(std::memory_order_acquire) == 2) {
                self->link_state_.store(1, std::memory_order_release);
            }
            ESP_LOGW(TAG, "MQTT disconnected, auto reconnect in 5s");
            break;

        case MQTT_EVENT_ERROR: {
            char buf[128] = "MQTT 连接错误";
            if (ev->error_handle != nullptr) {
                const auto* eh = ev->error_handle;
                if (eh->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
                    std::snprintf(buf, sizeof(buf), "broker 拒绝连接（code=%d，请检查账号密码）",
                                  static_cast<int>(eh->connect_return_code));
                } else if (eh->esp_tls_last_esp_err != 0) {
                    std::snprintf(buf, sizeof(buf), "TLS 错误 0x%x", eh->esp_tls_last_esp_err);
                } else if (eh->esp_transport_sock_errno != 0) {
                    std::snprintf(buf, sizeof(buf), "网络错误 errno=%d", eh->esp_transport_sock_errno);
                }
            }
            self->SetLastError(buf);
            if (!self->connected_.load(std::memory_order_acquire)) {
                self->link_state_.store(3, std::memory_order_release);
            }
            ESP_LOGW(TAG, "MQTT error: %s", buf);
            break;
        }

        case MQTT_EVENT_DATA: {
            if (ev->topic == nullptr || ev->data == nullptr) break;
            const std::string topic(ev->topic, static_cast<size_t>(ev->topic_len));
            const std::string prefix = self->node_id_ + "/";
            if (topic.compare(0, prefix.size(), prefix) != 0) break;
            const std::string suffix = topic.substr(prefix.size());
            if (ev->data_len != ev->total_data_len) {
                ESP_LOGW(TAG, "fragmented MQTT payload on %s ignored", topic.c_str());
                break;
            }
            Command cmd = {};
            if (suffix.size() >= sizeof(cmd.suffix) || ev->data_len >= static_cast<int>(sizeof(cmd.payload))) {
                ESP_LOGW(TAG, "MQTT command too long: %s", topic.c_str());
                break;
            }
            std::memcpy(cmd.suffix, suffix.c_str(), suffix.size());
            std::memcpy(cmd.payload, ev->data, static_cast<size_t>(ev->data_len));
            if (self->cmd_queue_ == nullptr ||
                xQueueSend(static_cast<QueueHandle_t>(self->cmd_queue_), &cmd, 0) != pdTRUE) {
                ESP_LOGW(TAG, "MQTT command queue full, dropped: %s", topic.c_str());
            }
            break;
        }

        default:
            break;
    }
}

// ============================================================================
// 发布与 HA Discovery
// ============================================================================
bool MossMqtt::Publish(const std::string& topic, const std::string& payload, int qos, bool retain) {
    if (client_ == nullptr) return false;
    const int id = esp_mqtt_client_publish(client_, topic.c_str(), payload.c_str(),
                                           static_cast<int>(payload.size()), qos, retain ? 1 : 0);
    if (id < 0) {
        ESP_LOGW(TAG, "publish failed: %s", topic.c_str());
        return false;
    }
    return true;
}

namespace {
// 为实体配置补齐 name / unique_id / 可用性 / 设备信息
void AddCommonEntity(cJSON* cfg, const char* node_id, const char* avail_topic,
                     const char* object_id, const char* name) {
    cJSON_AddStringToObject(cfg, "name", name);
    const std::string uid = std::string(node_id) + "_" + object_id;
    cJSON_AddStringToObject(cfg, "unique_id", uid.c_str());
    cJSON_AddStringToObject(cfg, "availability_topic", avail_topic);
    cJSON_AddStringToObject(cfg, "payload_available", "online");
    cJSON_AddStringToObject(cfg, "payload_not_available", "offline");

    cJSON* dev = cJSON_CreateObject();
    cJSON* ids = cJSON_CreateArray();
    cJSON_AddItemToArray(ids, cJSON_CreateString(node_id));
    cJSON_AddItemToObject(dev, "identifiers", ids);
    cJSON_AddStringToObject(dev, "name", "MOSS 550W");
    cJSON_AddStringToObject(dev, "manufacturer", "MOSS Replica");
    cJSON_AddStringToObject(dev, "model", "550W V3.0");
    cJSON_AddStringToObject(dev, "sw_version", FW_VERSION);
    cJSON_AddItemToObject(cfg, "device", dev);
}

std::string Topic(const std::string& node, const char* suffix) {
    return node + "/" + suffix;
}
}  // namespace

void MossMqtt::PublishDiscovery() {
    const char* prefix = runtime_prefix_.c_str();
    const char* node = node_id_.c_str();
    const char* avail = avail_topic_.c_str();

    auto publish_one = [this, prefix, node](const char* component, const char* object_id, cJSON* cfg) {
        const std::string topic = std::string(prefix) + "/" + component + "/" + node + "_" + object_id + "/config";
        char* json = cJSON_PrintUnformatted(cfg);
        if (json != nullptr) {
            Publish(topic, json, 1, true);
            free(json);
        } else {
            ESP_LOGW(TAG, "encode discovery failed: %s", object_id);
        }
        cJSON_Delete(cfg);
    };

    // ---- 1/2. 主灯链、副灯链（HA MQTT light json schema）----
    for (int i = 0; i < 2; ++i) {
        const bool is_sub = (i == 1);
        const char* object_id = is_sub ? "led_sub" : "led_main";
        cJSON* cfg = cJSON_CreateObject();
        AddCommonEntity(cfg, node, avail, object_id, is_sub ? "副灯链" : "主灯链");
        cJSON_AddStringToObject(cfg, "schema", "json");
        cJSON_AddStringToObject(cfg, "state_topic", Topic(node_id_, is_sub ? "led_sub/state" : "led_main/state").c_str());
        cJSON_AddStringToObject(cfg, "command_topic", Topic(node_id_, is_sub ? "led_sub/set" : "led_main/set").c_str());
        cJSON_AddBoolToObject(cfg, "brightness", true);
        cJSON_AddNumberToObject(cfg, "brightness_scale", 255);
        cJSON* modes = cJSON_CreateArray();
        cJSON_AddItemToArray(modes, cJSON_CreateString("rgb"));
        cJSON_AddItemToObject(cfg, "supported_color_modes", modes);
        cJSON_AddStringToObject(cfg, "icon", "mdi:led-strip-variant");
        publish_one("light", object_id, cfg);
    }

    // ---- 3~5. 开关：追踪 / 天眼 / 红灯 ----
    struct SwitchDef { const char* object_id; const char* name; const char* icon; };
    const SwitchDef switches[] = {
        {"tracking", "人形追踪", "mdi:account-search"},
        {"skyeye", "天眼推流", "mdi:cctv"},
        {"red_light", "天眼红灯", "mdi:alarm-light"},
    };
    for (const auto& sw : switches) {
        cJSON* cfg = cJSON_CreateObject();
        AddCommonEntity(cfg, node, avail, sw.object_id, sw.name);
        cJSON_AddStringToObject(cfg, "command_topic", Topic(node_id_, (std::string(sw.object_id) + "/set").c_str()).c_str());
        cJSON_AddStringToObject(cfg, "state_topic", Topic(node_id_, (std::string(sw.object_id) + "/state").c_str()).c_str());
        cJSON_AddStringToObject(cfg, "payload_on", "ON");
        cJSON_AddStringToObject(cfg, "payload_off", "OFF");
        cJSON_AddStringToObject(cfg, "state_on", "ON");
        cJSON_AddStringToObject(cfg, "state_off", "OFF");
        cJSON_AddStringToObject(cfg, "icon", sw.icon);
        publish_one("switch", sw.object_id, cfg);
    }

    // ---- 6/7. 云台绝对角度 number ----
    struct NumberDef { const char* object_id; const char* name; double min; double max; };
    const NumberDef numbers[] = {
        {"pan", "云台水平角度", -TRACK_PAN_LIMIT_DEG, TRACK_PAN_LIMIT_DEG},
        {"tilt", "云台垂直角度", -TRACK_TILT_LIMIT_DEG, TRACK_TILT_LIMIT_DEG},
    };
    for (const auto& nd : numbers) {
        cJSON* cfg = cJSON_CreateObject();
        AddCommonEntity(cfg, node, avail, nd.object_id, nd.name);
        cJSON_AddStringToObject(cfg, "command_topic", Topic(node_id_, (std::string(nd.object_id) + "/set").c_str()).c_str());
        cJSON_AddStringToObject(cfg, "state_topic", Topic(node_id_, (std::string(nd.object_id) + "/state").c_str()).c_str());
        cJSON_AddNumberToObject(cfg, "min", nd.min);
        cJSON_AddNumberToObject(cfg, "max", nd.max);
        cJSON_AddNumberToObject(cfg, "step", 1);
        cJSON_AddStringToObject(cfg, "mode", "box");
        cJSON_AddStringToObject(cfg, "unit_of_measurement", "°");
        cJSON_AddStringToObject(cfg, "icon", "mdi:angle-acute");
        publish_one("number", nd.object_id, cfg);
    }

    // ---- 8~13. 传感器 ----
    struct SensorDef {
        const char* object_id;
        const char* name;
        const char* unit;
        const char* device_class;   // nullptr 表示不填
        const char* state_class;
        const char* icon;
        bool diagnostic;
    };
    const SensorDef sensors[] = {
        {"battery", "电池电量", "%", "battery", "measurement", nullptr, false},
        {"battery_voltage", "电池电压", "mV", nullptr, "measurement", "mdi:battery", true},
        {"wifi_rssi", "WiFi 信号", "dBm", "signal_strength", "measurement", nullptr, true},
        {"chip_temp", "芯片温度", "°C", "temperature", "measurement", nullptr, true},
        {"free_heap", "空闲内存", "KB", nullptr, "measurement", "mdi:memory", true},
        {"uptime", "运行时间", "s", "duration", "measurement", "mdi:timer-outline", true},
    };
    for (const auto& sd : sensors) {
        cJSON* cfg = cJSON_CreateObject();
        AddCommonEntity(cfg, node, avail, sd.object_id, sd.name);
        cJSON_AddStringToObject(cfg, "state_topic", Topic(node_id_, (std::string(sd.object_id) + "/state").c_str()).c_str());
        cJSON_AddStringToObject(cfg, "unit_of_measurement", sd.unit);
        cJSON_AddStringToObject(cfg, "state_class", sd.state_class);
        if (sd.device_class != nullptr) cJSON_AddStringToObject(cfg, "device_class", sd.device_class);
        if (sd.icon != nullptr) cJSON_AddStringToObject(cfg, "icon", sd.icon);
        if (sd.diagnostic) cJSON_AddStringToObject(cfg, "entity_category", "diagnostic");
        publish_one("sensor", sd.object_id, cfg);
    }

    // ---- 14. 二进制传感器：是否锁定人形目标 ----
    {
        cJSON* cfg = cJSON_CreateObject();
        AddCommonEntity(cfg, node, avail, "tracking_locked", "锁定人形目标");
        cJSON_AddStringToObject(cfg, "state_topic", Topic(node_id_, "tracking_locked/state").c_str());
        cJSON_AddStringToObject(cfg, "payload_on", "ON");
        cJSON_AddStringToObject(cfg, "payload_off", "OFF");
        cJSON_AddStringToObject(cfg, "device_class", "occupancy");
        publish_one("binary_sensor", "tracking_locked", cfg);
    }

    // ---- 15/16. 按钮：重启 / 云台回中 ----
    struct ButtonDef { const char* object_id; const char* name; const char* icon; };
    const ButtonDef buttons[] = {
        {"reboot", "重启设备", "mdi:restart"},
        {"gimbal_center", "云台回中", "mdi:crosshairs-gps"},
    };
    for (const auto& bd : buttons) {
        cJSON* cfg = cJSON_CreateObject();
        AddCommonEntity(cfg, node, avail, bd.object_id, bd.name);
        cJSON_AddStringToObject(cfg, "command_topic",
                                Topic(node_id_, (std::string("button/") + bd.object_id + "/set").c_str()).c_str());
        cJSON_AddStringToObject(cfg, "payload_press", "PRESS");
        cJSON_AddStringToObject(cfg, "icon", bd.icon);
        publish_one("button", bd.object_id, cfg);
    }
}

void MossMqtt::Announce() {
    if (client_ == nullptr) return;
    Publish(avail_topic_, "online", 1, true);
    PublishDiscovery();
    const char* subs[] = {
        "led_main/set", "led_sub/set", "tracking/set", "skyeye/set", "red_light/set",
        "pan/set", "tilt/set", "button/reboot/set", "button/gimbal_center/set",
    };
    for (const char* sub : subs) {
        const std::string topic = Topic(node_id_, sub);
        const int id = esp_mqtt_client_subscribe(client_, topic.c_str(), 1);
        if (id < 0) ESP_LOGW(TAG, "subscribe failed: %s", topic.c_str());
    }
    PublishState();
    ESP_LOGI(TAG, "HA discovery published (prefix=%s, %d entities)", runtime_prefix_.c_str(),
             kEntityCount);
}

// ============================================================================
// 状态上报
// ============================================================================
bool MossMqtt::MainLightOn() const {
    auto& led = MossLedStrip::GetInstance();
    if (led.GetRedBreathLevel() > 0) return true;
    if (!led.IsOverlay()) return true;   // 自动状态灯效视为开
    return led.GetEffect() != MossLedEffect::Off;
}

bool MossMqtt::SubLightOn() const {
    auto& led = MossLedStrip::GetInstance();
    if (led.GetRedBreathLevel() > 0) return true;
    if (!led.IsSubOverridden()) return MainLightOn();
    return led.GetSubEffect() != MossLedEffect::Off;
}

void MossMqtt::SyncColorsFromLed() {
    auto& led = MossLedStrip::GetInstance();
    if (led.IsOverlay() && led.GetEffect() != MossLedEffect::Off) {
        main_color_ = led.GetEffectColor() & 0xFFFFFF;
    }
    if (led.IsSubOverridden() && led.GetSubEffect() != MossLedEffect::Off) {
        sub_color_ = led.GetSubColor() & 0xFFFFFF;
    }
}

void MossMqtt::PublishState() {
    if (client_ == nullptr || !connected_.load(std::memory_order_acquire)) return;

    auto& led = MossLedStrip::GetInstance();
    for (int i = 0; i < 2; ++i) {
        const bool is_sub = (i == 1);
        const bool on = is_sub ? SubLightOn() : MainLightOn();
        uint32_t color;
        uint8_t brightness;
        if (is_sub) {
            if (led.IsSubOverridden() && led.GetSubEffect() != MossLedEffect::Off) {
                sub_color_ = led.GetSubColor() & 0xFFFFFF;
            }
            color = led.IsSubOverridden() ? sub_color_ : main_color_;
            brightness = led.GetChainBrightness(LedTarget::Sub);
        } else {
            if (led.IsOverlay() && led.GetEffect() != MossLedEffect::Off) {
                main_color_ = led.GetEffectColor() & 0xFFFFFF;
            }
            color = main_color_;
            brightness = led.GetChainBrightness(LedTarget::Main);
        }
        cJSON* root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "state", on ? "ON" : "OFF");
        if (on) {
            cJSON_AddNumberToObject(root, "brightness", brightness);
            cJSON_AddStringToObject(root, "color_mode", "rgb");
            cJSON* c = cJSON_CreateObject();
            cJSON_AddNumberToObject(c, "r", (color >> 16) & 0xFF);
            cJSON_AddNumberToObject(c, "g", (color >> 8) & 0xFF);
            cJSON_AddNumberToObject(c, "b", color & 0xFF);
            cJSON_AddItemToObject(root, "color", c);
        }
        char* json = cJSON_PrintUnformatted(root);
        if (json != nullptr) {
            Publish(Topic(node_id_, is_sub ? "led_sub/state" : "led_main/state"), json, 0, true);
            free(json);
        }
        cJSON_Delete(root);
    }

    auto publish_text = [this](const char* suffix, const std::string& value) {
        Publish(Topic(node_id_, suffix), value, 0, true);
    };

    // 开关状态
    publish_text("tracking/state", PersonTrack::GetInstance().IsRunning() ? "ON" : "OFF");
    publish_text("skyeye/state", IsSkyEyeRunning() ? "ON" : "OFF");
    publish_text("red_light/state", led.GetRedBreathLevel() > 0 ? "ON" : "OFF");
    Publish(Topic(node_id_, "tracking_locked/state"),
            (PersonTrack::GetInstance().IsRunning() &&
             PersonTrack::GetInstance().GetStatus().has_target) ? "ON" : "OFF", 0, true);

    // 云台角度
    float h = 0.0f, v = 0.0f;
    StepperMotor::GetInstance().GetAngles(h, v);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", h);
    publish_text("pan/state", buf);
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    publish_text("tilt/state", buf);

    // 电池 / 电压
    int level = 0;
    bool charging = false, discharging = false;
    if (PowerManager::GetInstance().ReadBatteryLevel(level, charging, discharging)) {
        std::snprintf(buf, sizeof(buf), "%d", ClampInt(level, 0, 100));
        publish_text("battery/state", buf);
    }
    const int mv = PowerManager::GetInstance().ReadBatteryMv();
    if (mv > 0) {
        std::snprintf(buf, sizeof(buf), "%d", mv);
        publish_text("battery_voltage/state", buf);
    }

    // WiFi RSSI
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        std::snprintf(buf, sizeof(buf), "%d", ap.rssi);
        publish_text("wifi_rssi/state", buf);
    }

    // 芯片温度
    float temp = 0.0f;
    if (Board::GetInstance().GetTemperature(temp)) {
        std::snprintf(buf, sizeof(buf), "%.1f", temp);
        publish_text("chip_temp/state", buf);
    }

    // 空闲堆 / 运行时间
    std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(esp_get_free_heap_size() / 1024));
    publish_text("free_heap/state", buf);
    std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(esp_timer_get_time() / 1000000LL));
    publish_text("uptime/state", buf);
}

// ============================================================================
// 下行命令处理（worker 任务上下文）
// ============================================================================
void MossMqtt::HandleCommand(const std::string& suffix, const std::string& payload) {
    auto& led = MossLedStrip::GetInstance();
    ESP_LOGI(TAG, "command: %s payload=%.80s", suffix.c_str(), payload.c_str());

    if (suffix == "led_main/set") {
        HandleLightCommand(false, payload);
    } else if (suffix == "led_sub/set") {
        HandleLightCommand(true, payload);
    } else if (suffix == "tracking/set") {
        bool on = false;
        if (!ParseOnOff(payload, on)) return;
        if (on) {
            esp_err_t err = PersonTrack::GetInstance().Start();
            if (err != ESP_OK) ESP_LOGW(TAG, "tracking start failed: %s", esp_err_to_name(err));
        } else {
            PersonTrack::GetInstance().Stop();
        }
    } else if (suffix == "skyeye/set") {
        bool on = false;
        if (!ParseOnOff(payload, on)) return;
        if (!SetSkyEyeRunning(on)) {
            ESP_LOGW(TAG, "skyeye %s failed: %s", on ? "start" : "stop",
                     GetSkyEyeLastError().c_str());
        }
    } else if (suffix == "red_light/set") {
        bool on = false;
        if (!ParseOnOff(payload, on)) return;
        led.SetRedBreathLevel(on ? 2 : 0);
    } else if (suffix == "pan/set" || suffix == "tilt/set") {
        const std::string text = Trim(payload);
        char* end = nullptr;
        const float val = std::strtof(text.c_str(), &end);
        if (end == text.c_str() || !std::isfinite(val)) {
            ESP_LOGW(TAG, "invalid angle payload: %s", payload.c_str());
            return;
        }
        float h = 0.0f, v = 0.0f;
        StepperMotor::GetInstance().GetAngles(h, v);
        float new_h = h, new_v = v;
        if (suffix == "pan/set") {
            new_h = ClampFloat(val, -TRACK_PAN_LIMIT_DEG, TRACK_PAN_LIMIT_DEG);
        } else {
            new_v = ClampFloat(val, -TRACK_TILT_LIMIT_DEG, TRACK_TILT_LIMIT_DEG);
        }
        if (!StepperMotor::GetInstance().RotateToAngles(new_h, new_v)) {
            ESP_LOGW(TAG, "gimbal rotate failed/busy: H %.1f -> %.1f, V %.1f -> %.1f",
                     h, new_h, v, new_v);
        }
    } else if (suffix == "button/reboot/set") {
        if (Trim(payload) == "PRESS") {
            ESP_LOGW(TAG, "reboot requested via MQTT");
            Application::GetInstance().Schedule([]() { esp_restart(); });
        }
    } else if (suffix == "button/gimbal_center/set") {
        if (Trim(payload) == "PRESS") {
            if (!StepperMotor::GetInstance().RotateToAngles(0.0f, 0.0f)) {
                ESP_LOGW(TAG, "gimbal center failed/busy");
            }
        }
    }
}

void MossMqtt::HandleLightCommand(bool is_sub, const std::string& payload) {
    auto& led = MossLedStrip::GetInstance();
    const uint16_t period = 1000;

    bool has_state = false, want_on = false;
    bool has_brightness = false;
    int brightness = 0;
    bool has_color = false;
    uint32_t new_color = is_sub ? sub_color_ : main_color_;

    cJSON* root = cJSON_Parse(payload.c_str());
    if (root != nullptr) {
        cJSON* st = cJSON_GetObjectItemCaseSensitive(root, "state");
        if (cJSON_IsString(st) && st->valuestring != nullptr) {
            has_state = ParseOnOff(st->valuestring, want_on);
        }
        cJSON* br = cJSON_GetObjectItemCaseSensitive(root, "brightness");
        if (cJSON_IsNumber(br)) {
            brightness = ClampInt(static_cast<int>(std::lround(br->valuedouble)), 0, 255);
            has_brightness = true;
        }
        cJSON* col = cJSON_GetObjectItemCaseSensitive(root, "color");
        if (cJSON_IsObject(col)) {
            cJSON* r = cJSON_GetObjectItemCaseSensitive(col, "r");
            cJSON* g = cJSON_GetObjectItemCaseSensitive(col, "g");
            cJSON* b = cJSON_GetObjectItemCaseSensitive(col, "b");
            if (cJSON_IsNumber(r) && cJSON_IsNumber(g) && cJSON_IsNumber(b)) {
                const uint32_t rr = static_cast<uint32_t>(ClampInt(static_cast<int>(std::lround(r->valuedouble)), 0, 255));
                const uint32_t gg = static_cast<uint32_t>(ClampInt(static_cast<int>(std::lround(g->valuedouble)), 0, 255));
                const uint32_t bb = static_cast<uint32_t>(ClampInt(static_cast<int>(std::lround(b->valuedouble)), 0, 255));
                new_color = (rr << 16) | (gg << 8) | bb;
                has_color = true;
            }
        }
        cJSON_Delete(root);
    } else {
        bool on = false;
        if (ParseOnOff(payload, on)) {
            has_state = true;
            want_on = on;
        }
    }

    if (!has_state && !has_brightness && !has_color) {
        ESP_LOGW(TAG, "unsupported light command payload: %.80s", payload.c_str());
        return;
    }

    if (has_color) {
        if (is_sub) sub_color_ = new_color; else main_color_ = new_color;
    }
    const uint32_t color = is_sub ? sub_color_ : main_color_;
    const bool currently_on = is_sub ? SubLightOn() : MainLightOn();
    const bool target_on = has_state ? want_on : currently_on;

    if (is_sub) {
        if (has_state && want_on) {
            led.PlayEffectOn(LedTarget::Sub, MossLedEffect::Solid, color, period, true);
        } else if (has_state && !want_on) {
            led.PlayEffectOn(LedTarget::Sub, MossLedEffect::Off, color, period, true);
        } else if (has_color && target_on) {
            led.PlayEffectOn(LedTarget::Sub, MossLedEffect::Solid, color, period, true);
        }
        if (has_brightness) {
            led.SetChainBrightness(LedTarget::Sub, static_cast<uint8_t>(brightness));
        }
    } else {
        if (has_state && want_on) {
            led.PlayEffectOn(LedTarget::Main, MossLedEffect::Solid, color, period, true);
        } else if (has_state && !want_on) {
            led.PlayEffectOn(LedTarget::Main, MossLedEffect::Off, color, period, true);
        } else if (has_color && target_on) {
            led.PlayEffectOn(LedTarget::Main, MossLedEffect::Solid, color, period, true);
        }
        if (has_brightness) {
            led.SetChainBrightness(LedTarget::Main, static_cast<uint8_t>(brightness));
        }
    }
    // 当主灯链变灭时副链若镜像会自动跟随；若有独立覆盖则保持自己的状态
    publish_requested_.store(true, std::memory_order_release);
}
