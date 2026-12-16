// ============================================================================
// 文件：ws2812_led.h
// 模块：WS2812 双灯链灯效状态机声明
// 职责：定义 MossLedEffect 七种效果、效果描述结构与 MossLedStrip 单例类，声明三层优先级（天眼红灯覆盖层 > 瞬态层 > 设备状态层）的全部接口。
// 依据：反编译 FUN_4201b418 = setRedBreathLevel：0=渐灭、1=呼吸、2=常亮，越界日志 "Unknown RedBreathLevel: %d"；上游 main/led/led.h 的 Led 基类只有 OnStateChanged() 一个虚函数。
// 依赖：框架 led/led.h、application.h、led_strip 驱动、esp_timer.h、mutex。
// 注意：同一时刻只有一个 50Hz esp_timer 算帧，所有状态切换在 mutex 保护下进行，禁止在中断上下文调用灯效接口。
// ============================================================================
#ifndef WS2812_LED_H
#define WS2812_LED_H

// ============================================================================
// MossLedStrip —— 流浪地球 550W (MOSS) 双灯链 WS2812 灯效状态机
// ----------------------------------------------------------------------------
// 继承小智框架 Led 基类（唯一虚函数 OnStateChanged），替换原骨架的 SingleLed 占位。
//
// 三层设计（优先级从高到低）：
//   1) 覆盖层：天眼红色呼吸等级 setRedBreathLevel(0/1/2)
//      —— 反编译 FUN_4201b418 实证，日志 "Unknown RedBreathLevel: %d"
//   2) 瞬态层：Pulse() / PlayEffect()，供电机转动等事件做一次性反馈
//   3) 设备状态层：OnStateChanged() 由框架驱动（启动/配网/ listening/speaking…）
//
// 反编译证据（550W固件V2.1完整反编译报告.md / all_pseudocode.c）：
//   - FUN_4201b418(this, level)：level=0 -> FUN_4201b108(this,1000) 渐灭；
//     level=1 -> 亮度 100 红色呼吸；level=2 -> 0xFF0000 红色常亮（0x1e=30 周期）
//   - 调用点：天眼启动成功 FUN_4201b418(...,2)；失败/停止 (...,0)
//   - FUN_4201b418 开头判断偏移 0x30 的标志：非 0 时打日志
//     "Device state LED effects..." 并忽略 —— 即设备状态优先模式
//   - s_led_strip / "Failed to refresh LED" 证实底层为 led_strip RMT 驱动
//
// 硬件（config.h，原理图 + 反编译双证据）：
//   主链 GPIO48 × 4 颗（4020 / V3.0 2020 三灯组）
//   子链 GPIO7  × 2 颗（1313 组）
// ============================================================================

#include "led/led.h"                 // 框架 Led 基类

#include <driver/gpio.h>
#include <led_strip.h>
#include <esp_timer.h>

#include <array>
#include <cstdint>
#include <mutex>

// 灯链容量上限（用于帧缓冲区；实际颗数由 Init() 传入）
static constexpr int MOSS_LED_MAX_PIXELS = 16;

// 灯效类型
enum class MossLedEffect : uint8_t {
    Off = 0,       // 全灭
    Solid,        // 常亮
    Blink,        // 闪烁（方波）
    Breath,       // 呼吸（余弦渐变）
    Rainbow,      // 彩虹流水（HSV 轮转）
    Chase,        // 跑马灯（一颗亮点移动）
    KnightRider,  // 来回扫描（科南巡逻车）
};

// 0xRRGGBB 颜色构造
inline constexpr uint32_t MossRgb(uint8_t r, uint8_t g, uint8_t b) {
    return (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) |
           static_cast<uint32_t>(b);
}

class MossLedStrip : public Led {
public:
    // 单例：板级通过 GetLed() 返回；天眼等模块通过同一实例联动红灯
    static MossLedStrip& GetInstance();

    // 初始化两条 RMT 灯链与动画定时器。可重复调用（幂等）。
    // 传入 GPIO_NUM_NC 时该链禁用，不影响另一条（降级运行）。
    void Init(gpio_num_t main_pin, int main_count,
              gpio_num_t sub_pin,  int sub_count);

    // ---- Led 基类接口：框架在设备状态变化时调用 ----
    void OnStateChanged() override;

    // ---- 天眼红灯（对应原厂 setRedBreathLevel）----
    // level: 0=关闭覆盖（1s 渐灭，恢复设备状态灯效）
    //        1=红色呼吸（亮度 100，周期 1s）
    //        2=红色常亮（0xFF0000，MossStreamServer 推流中）
    // 设备处于启动/配网/升级/激活等"状态独占"阶段时忽略，与原厂一致。
    void SetRedBreathLevel(int level);
    int  GetRedBreathLevel() const { return red_level_; }

    // ---- 通用效果覆盖 ----
    // persistent=true 时持续播放；false 时播放一个周期后自动回到状态灯效
    void PlayEffect(MossLedEffect effect, uint32_t color,
                    uint16_t period_ms = 1000, bool persistent = true);

    // 一次性脉冲（例如电机开始转动时闪一下琥珀色），duration_ms 后淡出
    void Pulse(uint32_t color, uint16_t duration_ms = 400);

    // 清除覆盖层，立即恢复设备状态灯效
    void ClearOverlay();

    // 全局亮度 0~255（默认 255）；会影响所有效果
    void SetBrightness(uint8_t brightness);
    uint8_t GetBrightness() const;

    // ---- 状态查询（供 /api/status、配置导出使用）----
    MossLedEffect GetEffect() const;
    uint32_t GetEffectColor() const;
    uint16_t GetEffectPeriodMs() const;
    bool IsOverlay() const;
    bool IsPersistent() const;
    static const char* EffectName(MossLedEffect type);

private:
    MossLedStrip() = default;
    ~MossLedStrip() override;
    MossLedStrip(const MossLedStrip&) = delete;
    MossLedStrip& operator=(const MossLedStrip&) = delete;

    // 一条灯效的完整描述（帧循环据此算帧）
//   type        七种效果枚举之一
//   color       0x00RRGGBB 基色
//   period_ms   效果周期；Solid/Off 用 0，帧循环会按 1 兜底防除零
//   brightness  0~255 效果自身亮度（还会再乘全局 brightness_）
//   persistent  true=常驻直到显式切换；false=播完自动回设备状态灯效
//   overlay     true=覆盖层，设备状态切换不会抢灯（用于天眼红灯/瞬态脉冲）
struct Effect {
        MossLedEffect type       = MossLedEffect::Off;
        uint32_t      color      = 0;
        uint16_t      period_ms  = 1000;
        uint8_t       brightness = 64;   // 效果内部亮度（0~255）
        bool          persistent = false;
        bool          overlay    = false; // true = 覆盖层（天眼/瞬态）
    };

    void OnTimer();                       // esp_timer 回调（约 50Hz）
    void RenderFrame();                   // 计算并写两条灯链（调用前须持锁）
    void SetEffectLocked(const Effect& e);// 内部：切换效果（调用前须持锁）
    void StartFadeLocked(uint32_t to, uint16_t duration_ms); // 渐隐/渐显
    void ApplyDeviceStateLocked();        // 按当前设备状态设置基础效果
    bool IsDeviceStateExclusive() const;  // 是否处于"设备状态优先"阶段

    void WriteStrip(led_strip_handle_t strip, int count,
                    const std::array<uint32_t, MOSS_LED_MAX_PIXELS>& pixels);
    static uint32_t HsvToRgb(uint8_t h, uint8_t s, uint8_t v);
    static uint32_t LerpColor(uint32_t a, uint32_t b, float t);
    static uint32_t ScaleColor(uint32_t color, int factor); // factor 0~255

    // ---- 灯链 ----
    led_strip_handle_t main_strip_ = nullptr;
    led_strip_handle_t sub_strip_  = nullptr;
    int main_count_ = 0;
    int sub_count_  = 0;

    // ---- 定时器 ----
    esp_timer_handle_t timer_ = nullptr;
    static constexpr uint16_t kTimerPeriodMs = 20;  // 50Hz，足够平滑且不抢 CPU

    // ---- 状态（均在 mutex_ 保护下访问）----
    mutable std::mutex mutex_;
    bool  initialized_   = false;
    int   last_state_    = -1;             // 最近一次设备状态（int 避免依赖枚举类型名）
    int   red_level_     = 0;              // 天眼红灯等级 0/1/2
    uint8_t brightness_  = 255;            // 用户全局亮度 0~255（默认不衰减）
    uint32_t last_main_color_ = 0;         // 上一帧主链首颗颜色，供渐灭起点用

    // ---- 输出帧缓存（脏帧检测：像素未变化时跳过 RMT 刷新，省 CPU 与总线时间）----
    std::array<uint32_t, MOSS_LED_MAX_PIXELS> out_main_{};
    std::array<uint32_t, MOSS_LED_MAX_PIXELS> out_sub_{};
    bool out_valid_ = false;               // false = 还没有成功刷过一帧
    Effect current_{};                     // 当前生效效果
    uint32_t elapsed_ms_ = 0;              // 当前效果已播放时长

    // 渐变（用于 level=0 的 1s 渐灭、Pulse 淡出）
    bool     fading_        = false;
    uint32_t fade_from_     = 0;
    uint32_t fade_to_       = 0;
    uint16_t fade_elapsed_  = 0;
    uint16_t fade_duration_ = 0;
};

#endif // WS2812_LED_H
