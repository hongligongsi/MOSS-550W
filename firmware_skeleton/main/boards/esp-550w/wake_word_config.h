// ============================================================================
// 文件：wake_word_config.h
// 模块：自定义唤醒词配置（NVS 持久化 + 运行时应用）
// 职责：定义 WakeWordConfig 单例，管理唤醒词拼音/显示名/阈值的读取、保存与运行时应用。
// 依据：原版 V2.1 固件更新日志「唤醒词识别模型为 mn7_cn」；小智框架 CustomWakeWord/MultiNet 命令词机制。
// 依赖：application.h（GetAudioService().UpdateWakeWord）、nvs_flash。
// 注意：仅在 CONFIG_USE_CUSTOM_WAKE_WORD 下运行时改词有效；WakeNet 固定模型下 Apply 会返回 false。
// ============================================================================
#ifndef WAKE_WORD_CONFIG_H
#define WAKE_WORD_CONFIG_H

#include <string>

class WakeWordConfig {
public:
    static WakeWordConfig& GetInstance();

    // 默认唤醒词：MOSS（拼音 mo si）
    static const char* DefaultPinyin() { return "mo si"; }
    static const char* DefaultDisplay() { return "MOSS"; }
    static int DefaultThreshold() { return 20; }

    // 从 NVS 读取配置；无记录时返回默认值。开机/查询时调用。
    void Load();

    // 当前配置（Load 之后有效）
    const std::string& GetPinyin() const { return pinyin_; }
    const std::string& GetDisplay() const { return display_; }
    int GetThreshold() const { return threshold_; }

    // 保存新配置到 NVS，并尝试运行时应用到 MultiNet 引擎。
    // 返回 true 表示已写入 NVS；applied 输出是否已在引擎生效（WakeNet 模式为 false，需重启切引擎）。
    bool SaveAndApply(const std::string& pinyin, const std::string& display, int threshold, bool& applied);

    // 恢复默认并应用
    bool ResetToDefault(bool& applied) {
        return SaveAndApply(DefaultPinyin(), DefaultDisplay(), DefaultThreshold(), applied);
    }

    // 生成状态 JSON：{pinyin, display, threshold, applied, engine}
    std::string GetJson();

    // 开机延迟应用：在 audio 引擎就绪后把 NVS 中的唤醒词应用下去（内部用 esp_timer 一次性触发）
    void ScheduleStartupApply();

private:
    WakeWordConfig();
    // 真正调用 AudioService 应用；返回是否成功
    bool ApplyToEngine();

    std::string pinyin_ = DefaultPinyin();
    std::string display_ = DefaultDisplay();
    int threshold_ = DefaultThreshold();
    bool last_applied_ = false;
};

#endif // WAKE_WORD_CONFIG_H
