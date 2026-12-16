// ============================================================================
// 文件：wake_word_config.cc
// 模块：自定义唤醒词配置实现
// 职责：NVS 读写唤醒词，运行时经 AudioService 应用到 MultiNet 引擎，开机延迟应用。
// ============================================================================
#include "wake_word_config.h"
#include "application.h"

#include <esp_log.h>
#include <esp_err.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <esp_timer.h>
#include <cJSON.h>

#include <cstring>

static const char* TAG = "WakeWordCfg";

// 与 NVS 键名保持 ASCII，避免不同工具链下中文键编码差异
static const char* NVS_NAMESPACE = "moss_ww";
static const char* KEY_PINYIN = "pinyin";
static const char* KEY_DISPLAY = "display";
static const char* KEY_THRESHOLD = "threshold";

WakeWordConfig& WakeWordConfig::GetInstance() {
    static WakeWordConfig instance;
    return instance;
}

WakeWordConfig::WakeWordConfig() {
    Load();
}

void WakeWordConfig::Load() {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "No wake word config in NVS, use default: %s", DefaultDisplay());
        pinyin_ = DefaultPinyin();
        display_ = DefaultDisplay();
        threshold_ = DefaultThreshold();
        return;
    }

    // 拼音
    size_t len = 0;
    if (nvs_get_str(handle, KEY_PINYIN, nullptr, &len) == ESP_OK && len > 1) {
        std::string buf(len, '\0');
        nvs_get_str(handle, KEY_PINYIN, &buf[0], &len);
        buf.resize(len > 0 ? len - 1 : 0);
        if (!buf.empty()) pinyin_ = buf;
    }

    // 显示名
    len = 0;
    if (nvs_get_str(handle, KEY_DISPLAY, nullptr, &len) == ESP_OK && len > 1) {
        std::string buf(len, '\0');
        nvs_get_str(handle, KEY_DISPLAY, &buf[0], &len);
        buf.resize(len > 0 ? len - 1 : 0);
        if (!buf.empty()) display_ = buf;
    }

    // 阈值
    uint8_t th = 0;
    if (nvs_get_u8(handle, KEY_THRESHOLD, &th) == ESP_OK && th >= 1 && th <= 99) {
        threshold_ = th;
    }
    nvs_close(handle);

    ESP_LOGI(TAG, "Loaded wake word: %s (%s), threshold=%d", display_.c_str(), pinyin_.c_str(), threshold_);
}

bool WakeWordConfig::ApplyToEngine() {
    auto& svc = Application::GetInstance().GetAudioService();
    last_applied_ = svc.UpdateWakeWord(pinyin_, display_, threshold_);
    if (!last_applied_) {
        ESP_LOGW(TAG, "Apply skipped: MultiNet engine not active (need USE_CUSTOM_WAKE_WORD build)");
    }
    return last_applied_;
}

bool WakeWordConfig::SaveAndApply(const std::string& pinyin, const std::string& display,
                                  int threshold, bool& applied) {
    if (pinyin.empty()) return false;
    if (threshold < 1 || threshold > 99) threshold = DefaultThreshold();

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        applied = false;
        return false;
    }
    err = nvs_set_str(handle, KEY_PINYIN, pinyin.c_str());
    if (err == ESP_OK) err = nvs_set_str(handle, KEY_DISPLAY, display.c_str());
    if (err == ESP_OK) err = nvs_set_u8(handle, KEY_THRESHOLD, static_cast<uint8_t>(threshold));
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs save failed: %s", esp_err_to_name(err));
        applied = false;
        return false;
    }

    pinyin_ = pinyin;
    display_ = display.empty() ? pinyin : display;
    threshold_ = threshold;
    applied = ApplyToEngine();
    ESP_LOGI(TAG, "Wake word saved: %s (%s), applied=%d", display_.c_str(), pinyin_.c_str(), applied);
    return true;
}

std::string WakeWordConfig::GetJson() {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "pinyin", pinyin_.c_str());
    cJSON_AddStringToObject(root, "display", display_.c_str());
    cJSON_AddNumberToObject(root, "threshold", threshold_);
    cJSON_AddBoolToObject(root, "applied", last_applied_);
#ifdef CONFIG_USE_CUSTOM_WAKE_WORD
    cJSON_AddStringToObject(root, "engine", "multinet");
#else
    cJSON_AddStringToObject(root, "engine", "wakenet-fixed");
#endif
    cJSON_AddBoolToObject(root, "runtime_changeable",
#ifdef CONFIG_USE_CUSTOM_WAKE_WORD
        true
#else
        false
#endif
    );
    char* out = cJSON_PrintUnformatted(root);
    std::string result = out ? out : "{}";
    if (out) free(out);
    cJSON_Delete(root);
    return result;
}

void WakeWordConfig::ScheduleStartupApply() {
    // audio 引擎在 Board 构造之后才初始化，故延迟 3s 再应用 NVS 配置
    esp_timer_handle_t timer = nullptr;
    esp_timer_create_args_t args = {
        .callback = [](void*) {
            WakeWordConfig::GetInstance().ApplyToEngine();
        },
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "ww_startup_apply",
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&args, &timer) == ESP_OK) {
        esp_timer_start_once(timer, 3 * 1000 * 1000);
        // 定时器句柄无需回收：一次性触发后 esp_timer 会保留实例，设备生命周期内仅一个
    }
}
