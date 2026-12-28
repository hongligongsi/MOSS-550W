// ============================================================================
// 文件：ws2812_led.cc
// 模块：WS2812 双灯链灯效状态机实现
// 职责：驱动主链 GPIO48×2（4020 红灯组）与子链 GPIO7×3（2020 灯组）两条独立 RMT 灯带；用 50Hz esp_timer 统一算帧，实现 7 种效果、设备状态映射、瞬态反馈与天眼红灯覆盖层。
// 依据：反编译 FUN_4201b418(setRedBreathLevel) / FUN_4201b108(1000ms 渐灭) / "Device state LED effects ..." 互斥日志；上游 single_led.cc 的 led_strip 驱动用法。
// 依赖：config.h、led/led.h、application.h、led_strip.h、esp_timer.h、esp_log.h。
// 注意：led_strip_refresh 失败不 panic，下一帧重试；红灯覆盖层优先级最高，设备状态控制标志非 0 时会忽略并记 Device state LED effects 日志。
// ============================================================================
#include "ws2812_led.h"
#include "application.h"
#include "config.h"

#include <esp_log.h>
#include <algorithm>
#include <cmath>

#define TAG "MossLedStrip"

namespace {
// 亮度基准沿用上游 SingleLed 的 0~255 尺度：WS2812 很亮，数值不必大。
constexpr uint8_t kDefaultBrightness = 4;
constexpr uint8_t kHighBrightness    = 16;
constexpr uint8_t kLowBrightness     = 2;

constexpr uint32_t COL_OFF   = 0x000000;
constexpr uint32_t COL_BLUE  = 0x0000FF;
constexpr uint32_t COL_RED   = 0xFF0000;
constexpr uint32_t COL_GREEN = 0x00FF00;
constexpr uint32_t COL_CYAN  = 0x00FFFF;

// ---------------------------------------------------------------------------
// 感知亮度整形表（perceptual shaping LUT）
// 人眼对 LED 亮度的感知接近 gamma 1/2.2：输出占空比 d 的感知亮度约等于 d^0.45。
// 直接按线性时间做呼吸/渐灭，观感是"前段骤降、后段拖沓"；先做 d = t^2.2 整形，
// 时间轴就变成感知线性的，明暗过渡明显更均匀。
// 附带收益：呼吸曲线改为查表后，50Hz 帧循环里不再每帧调用 cosf()。
// ---------------------------------------------------------------------------
constexpr int kShapeLutSize = 64;        // 64 级：20ms 帧间隔下肉眼无台阶
uint8_t g_breath_lut[kShapeLutSize + 1]; // 余弦呼吸 × 感知整形
uint8_t g_time_lut[kShapeLutSize + 1];   // 时间轴 × 感知整形（渐灭/渐显用）
bool g_shape_lut_ready = false;

void EnsureShapeLut() {
    if (g_shape_lut_ready) return;
    for (int i = 0; i <= kShapeLutSize; ++i) {
        const float t = static_cast<float>(i) / kShapeLutSize;
        // 呼吸：先余弦缓动（两端平滑），再做感知整形
        const float breath = (1.0f - std::cos(2.0f * 3.14159265f * t)) * 0.5f;
        const int bv = static_cast<int>(std::pow(breath, 2.2f) * 255.0f + 0.5f);
        g_breath_lut[i] = static_cast<uint8_t>(bv > 255 ? 255 : (bv < 0 ? 0 : bv));
        // 时间轴：纯感知线性
        const int tv = static_cast<int>(std::pow(t, 2.2f) * 255.0f + 0.5f);
        g_time_lut[i] = static_cast<uint8_t>(tv > 255 ? 255 : (tv < 0 ? 0 : tv));
    }
    g_shape_lut_ready = true;
}

// 按 0..1 相位取呼吸幅值（0~255）
inline int BreathAmp(uint32_t phase, uint32_t period) {
    int idx = static_cast<int>(phase * kShapeLutSize / (period ? period : 1));
    if (idx < 0) idx = 0;
    if (idx > kShapeLutSize) idx = kShapeLutSize;
    return g_breath_lut[idx];
}

// 按 0..1 进度取感知整形后的时间系数（0~255）
inline int TimeShape(float t) {
    if (t <= 0.0f) return 0;
    if (t >= 1.0f) return 255;
    int idx = static_cast<int>(t * kShapeLutSize + 0.5f);
    if (idx < 0) idx = 0;
    if (idx > kShapeLutSize) idx = kShapeLutSize;
    return g_time_lut[idx];
}
}  // namespace

// ============================================================================
// 单例与生命周期
// ============================================================================
MossLedStrip& MossLedStrip::GetInstance() {
    static MossLedStrip instance;
    return instance;
}

// ---------------------------------------------------------------------------
// 初始化两条灯链与动画定时器（板型构造函数经 InitializeLed() 调用一次）
// 参数：main_pin/count  主链引脚与颗数（GPIO48 × 2，4020 红灯组——原厂固件 FUN_4201b53c(0x30,2,0) 证实）
//       sub_pin/count   子链引脚与颗数（GPIO7 × 3，2020 灯组——BOM FMLED1-3，V3.0 新增）
// 流程：钳位颗数到 MOSS_LED_MAX_PIXELS → 各建一条 RMT 灯带 → 清屏
//       → 创建 50Hz 周期定时器 → 立刻套用当前设备状态灯效
// 设计：两条链各自独立 handle，但共用同一帧循环与同一份像素数组，
//       子链按 main_px[i % main_count] 映射，形成两链呼应的"眼睛"效果。
// 容错：任一链初始化失败只置空 handle 并打日志，另一条仍正常工作；
//       定时器创建失败则退化为静态灯效（不会崩系统）。
// ---------------------------------------------------------------------------
void MossLedStrip::Init(gpio_num_t main_pin, int main_count,
                        gpio_num_t sub_pin,  int sub_count) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) {
        return;
    }
    EnsureShapeLut();   // 预计算感知亮度表（只算一次）

    main_count_ = std::min(std::max(main_count, 0), MOSS_LED_MAX_PIXELS);
    sub_count_  = std::min(std::max(sub_count,  0), MOSS_LED_MAX_PIXELS);

    // --- 主链 GPIO48 ---
    if (main_pin != GPIO_NUM_NC && main_count_ > 0) {
        led_strip_config_t strip_config = {};
        strip_config.strip_gpio_num = main_pin;
        strip_config.max_leds = main_count_;
        strip_config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
        strip_config.led_model = LED_MODEL_WS2812;

        led_strip_rmt_config_t rmt_config = {};
        rmt_config.resolution_hz = 10 * 1000 * 1000;  // 10MHz，与上游 SingleLed 一致

        esp_err_t err = led_strip_new_rmt_device(&strip_config, &rmt_config, &main_strip_);
        if (err == ESP_OK) {
            led_strip_clear(main_strip_);
            ESP_LOGI(TAG, "Main strip ready: GPIO%d x %d", main_pin, main_count_);
        } else {
            ESP_LOGE(TAG, "Main strip init failed: 0x%x", err);
            main_strip_ = nullptr;
        }
    }

    // --- 子链 GPIO7 ---
    if (sub_pin != GPIO_NUM_NC && sub_count_ > 0) {
        led_strip_config_t strip_config = {};
        strip_config.strip_gpio_num = sub_pin;
        strip_config.max_leds = sub_count_;
        strip_config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
        strip_config.led_model = LED_MODEL_WS2812;

        led_strip_rmt_config_t rmt_config = {};
        rmt_config.resolution_hz = 10 * 1000 * 1000;

        esp_err_t err = led_strip_new_rmt_device(&strip_config, &rmt_config, &sub_strip_);
        if (err == ESP_OK) {
            led_strip_clear(sub_strip_);
            ESP_LOGI(TAG, "Sub strip ready: GPIO%d x %d", sub_pin, sub_count_);
        } else {
            ESP_LOGE(TAG, "Sub strip init failed: 0x%x, running with main only", err);
            sub_strip_ = nullptr;
        }
    }

    // --- 50Hz 动画定时器：所有效果在一帧里统一计算，避免多处 led_strip_refresh 打架 ---
    esp_timer_create_args_t timer_args = {
        .callback = [](void* arg) {
            static_cast<MossLedStrip*>(arg)->OnTimer();
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "moss_led_anim",
        .skip_unhandled_events = true,   // 卡顿时丢帧，不堆积
    };
    if (esp_timer_create(&timer_args, &timer_) == ESP_OK) {
        esp_timer_start_periodic(timer_, kTimerPeriodMs * 1000);
    } else {
        ESP_LOGE(TAG, "Failed to create LED animation timer");
    }

    initialized_ = true;
    ApplyDeviceStateLocked();
}

MossLedStrip::~MossLedStrip() {
    if (timer_ != nullptr) {
        esp_timer_stop(timer_);
        esp_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (main_strip_ != nullptr) {
        led_strip_clear(main_strip_);
        led_strip_del(main_strip_);
    }
    if (sub_strip_ != nullptr) {
        led_strip_clear(sub_strip_);
        led_strip_del(sub_strip_);
    }
}

// ============================================================================
// 设备状态层：框架在状态变化时调用（对应上游 SingleLed::OnStateChanged）
// 原厂 550W 在此之外还有 setRedBreathLevel 覆盖层，见下方 SetRedBreathLevel()
// ============================================================================
void MossLedStrip::OnStateChanged() {
    auto& app = Application::GetInstance();
    auto state = app.GetDeviceState();

    std::lock_guard<std::mutex> lock(mutex_);
    last_state_ = static_cast<int>(state);

    // 覆盖层（天眼红灯 / 瞬态 Pulse）播放期间，设备状态只记录不抢灯
    // —— 对应反编译 FUN_4201b418 偏移 0x30 的"设备状态控制中"互斥标志
    if (current_.overlay && current_.persistent) {
        ESP_LOGI(TAG, "Device state changed to %d, overlay active -> keep current effect",
                 last_state_);
        return;
    }

    // listening 时的动态亮度在 OnTimer() 中实时读取，不必在这里采样
    ApplyDeviceStateLocked();
}

// ---------------------------------------------------------------------------
// 设备状态 → 灯效映射表（须在持锁状态下调用，函数名 Locked 即此约定）
//   Starting          蓝闪 100ms   启动自检
//   WifiConfiguring   蓝闪 500ms   等待配网（慢闪便于识别）
//   Idle              青色呼吸      待机"眼睛"缓慢明灭（复刻向 550W 的柔和呈现）
//   Connecting        蓝色常亮
//   Listening/测试    红色低亮      亮度在 OnTimer 里跟随 IsVoiceDetected 动态调整
//   Speaking/通知     绿色常亮
//   Upgrading         绿闪 100ms   OTA 中
//   Activating        绿闪 500ms   激活中
//   其他              Off
// 这些原样复刻上游 SingleLed 的语义，保证与框架状态机行为一致。
// ---------------------------------------------------------------------------
void MossLedStrip::ApplyDeviceStateLocked() {
    Effect e;
    switch (last_state_) {
        case static_cast<int>(kDeviceStateStarting):
            e = {MossLedEffect::Blink, COL_BLUE, 100, kDefaultBrightness, true, false};
            break;
        case static_cast<int>(kDeviceStateWifiConfiguring):
            e = {MossLedEffect::Blink, COL_BLUE, 500, kDefaultBrightness, true, false};
            break;
        case static_cast<int>(kDeviceStateIdle):
            // 待机呼吸：MOSS "眼睛"缓慢明灭（550W 特色，原厂为关闭，这里做柔和呈现）
            e = {MossLedEffect::Breath, COL_CYAN, 2400, kDefaultBrightness, true, false};
            break;
        case static_cast<int>(kDeviceStateConnecting):
            e = {MossLedEffect::Solid, COL_BLUE, 0, kDefaultBrightness, true, false};
            break;
        case static_cast<int>(kDeviceStateListening):
        case static_cast<int>(kDeviceStateAudioTesting):
            e = {MossLedEffect::Solid, COL_RED, 0, kLowBrightness, true, false};
            break;
        case static_cast<int>(kDeviceStateSpeaking):
        case static_cast<int>(kDeviceStateNotifying):
            e = {MossLedEffect::Solid, COL_GREEN, 0, kDefaultBrightness, true, false};
            break;
        case static_cast<int>(kDeviceStateUpgrading):
            e = {MossLedEffect::Blink, COL_GREEN, 100, kDefaultBrightness, true, false};
            break;
        case static_cast<int>(kDeviceStateActivating):
            e = {MossLedEffect::Blink, COL_GREEN, 500, kDefaultBrightness, true, false};
            break;
        default:
            e = {MossLedEffect::Off, COL_OFF, 0, 0, true, false};
            break;
    }
    SetEffectLocked(e);
}

// 系统独占状态判定：Starting / WifiConfiguring / Upgrading / Activating
// 期间灯效要表达系统进度，不允许天眼红灯覆盖。对应反编译 FUN_4201b418
// 开头读取的"设备状态控制中"标志，命中时打印 Device state LED effects... 并返回。
bool MossLedStrip::IsDeviceStateExclusive() const {
    // 这些阶段灯效由系统状态独占，天眼红灯不覆盖（原厂 FUN_4201b418 同款判断）
    return last_state_ == static_cast<int>(kDeviceStateStarting) ||
           last_state_ == static_cast<int>(kDeviceStateWifiConfiguring) ||
           last_state_ == static_cast<int>(kDeviceStateUpgrading) ||
           last_state_ == static_cast<int>(kDeviceStateActivating);
}

// ============================================================================
// 天眼红灯：逐分支还原反编译 FUN_4201b418
//   原厂伪代码：
//     if (this->stateControlled != 0) { log("Device state LED effects..."); return; }
//     if (level == 0) { fadeOut(this, 1000); return; }
//     if (level == 1) color = 100;               // 红色呼吸
//     if (level == 2) color = 0xFF0000;          // 红色常亮
//     if (level 非 0/1/2) log("Unknown RedBreathLevel: %d")
// ============================================================================
void MossLedStrip::SetRedBreathLevel(int level) {
    if (IsDeviceStateExclusive()) {
        ESP_LOGI(TAG, "Device state LED effects active, ignore RedBreathLevel=%d", level);
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        red_level_ = level;
        return;
    }

    switch (level) {
        case 0:
            red_level_ = 0;
            StartFadeLocked(COL_OFF, 1000);   // FUN_4201b108(this, 1000)
            break;
        case 1: {
            red_level_ = 1;
            Effect e{MossLedEffect::Breath, COL_RED, 1000, 100, true, true};
            SetEffectLocked(e);
            break;
        }
        case 2: {
            red_level_ = 2;
            // 0x1e(30) 是原厂周期参数；推流期间用红色常亮更明确地提示"摄像头工作中"
            Effect e{MossLedEffect::Solid, COL_RED, 0, 255, true, true};
            SetEffectLocked(e);
            break;
        }
        default:
            ESP_LOGW(TAG, "Unknown RedBreathLevel: %d", level);
            break;
    }
}

// ============================================================================
// 通用覆盖效果 / 瞬态脉冲
// ============================================================================
// ---------------------------------------------------------------------------
// 覆盖层接口组（优先级：天眼红灯覆盖层 > 本组 > 设备状态层）
// Effect 结构六字段：type / color / period_ms / brightness / persistent / overlay
//   persistent=true  常驻，直到下次显式切换（设备状态层就是这样）
//   persistent=false 一次性，OnTimer 检测到 elapsed>=period 后自动回状态灯效
//   overlay=true     标记为覆盖层，OnStateChanged 期间不会被状态切换抢走
// ---------------------------------------------------------------------------
// PlayEffect：整机统一效果（等价 PlayEffectOn(Both)），Web 后台旧接口走这里。
void MossLedStrip::PlayEffect(MossLedEffect effect, uint32_t color,
                              uint16_t period_ms, bool persistent) {
    PlayEffectOn(LedTarget::Both, effect, color, period_ms, persistent);
}

// ---------------------------------------------------------------------------
// PlayEffectOn：按灯链分别控制（主链 / 副链 / 整机）
//   Main：只切主链效果（副链若没独立覆盖则继续镜像主链，否则保持自己的效果）
//   Sub ：副链进入独立覆盖，颜色/周期/亮度独立；天眼红灯期间仍让位于红灯
//   Both：两条链统一使用本效果，并清除副链独立覆盖
// 任何切换都会清 out_valid_，强制下一帧重新刷 RMT（亮度/颜色/覆盖切换即时生效）。
// ---------------------------------------------------------------------------
void MossLedStrip::PlayEffectOn(LedTarget target, MossLedEffect effect, uint32_t color,
                                uint16_t period_ms, bool persistent) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        return;
    }
    if (target == LedTarget::Sub) {
        sub_effect_ = Effect{effect, color, period_ms, 255, true, true};
        sub_override_ = true;
        sub_elapsed_ms_ = 0;
        out_valid_ = false;
        return;
    }
    Effect e{effect, color, period_ms, 255, persistent, true};
    SetEffectLocked(e);
    if (target == LedTarget::Both) {
        sub_override_ = false;
        sub_elapsed_ms_ = 0;
    }
    out_valid_ = false;
}

// 清除副链独立覆盖：副链恢复镜像主链（后台选「自动/跟随主灯链」时调用）
void MossLedStrip::ClearSubOverride() {
    std::lock_guard<std::mutex> lock(mutex_);
    sub_override_ = false;
    sub_elapsed_ms_ = 0;
    out_valid_ = false;
}

// Pulse：一次性脉冲反馈（电机转动、按钮点击等），
// 用半个呼吸周期做"亮一下再淡出"，播完自动恢复设备状态灯效。
void MossLedStrip::Pulse(uint32_t color, uint16_t duration_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        return;
    }
    // 用半个呼吸周期形成"亮一下再淡出"，播完自动回状态灯效
    Effect e{MossLedEffect::Breath, color, duration_ms, 96, false, true};
    SetEffectLocked(e);
}

// 清除手动覆盖层并恢复设备状态灯效。
// 若天眼红灯仍在生效（red_level_ 为 1/2），保持红灯覆盖，避免关闭摄像头隐私提示。
void MossLedStrip::ClearOverlay() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        return;
    }
    // 恢复整机自动：同时清除副链独立覆盖
    sub_override_ = false;
    sub_elapsed_ms_ = 0;
    out_valid_ = false;
    if (red_level_ == 1) {
        Effect e{MossLedEffect::Breath, COL_RED, 1000, 100, true, true};
        SetEffectLocked(e);
    } else if (red_level_ == 2) {
        Effect e{MossLedEffect::Solid, COL_RED, 0, 255, true, true};
        SetEffectLocked(e);
    } else {
        red_level_ = 0;
        ApplyDeviceStateLocked();
    }
}

void MossLedStrip::SetBrightness(uint8_t brightness) {
    SetChainBrightness(LedTarget::Both, brightness);
}

// 分链亮度：局部修改单链，两链可各自不同亮度
void MossLedStrip::SetChainBrightness(LedTarget target, uint8_t brightness) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (target == LedTarget::Main || target == LedTarget::Both) brightness_ = brightness;
    if (target == LedTarget::Sub  || target == LedTarget::Both) sub_brightness_ = brightness;
    out_valid_ = false;   // 亮度变了要强制重刷（像素本身可能没变）
}

uint8_t MossLedStrip::GetBrightness() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return brightness_;
}

uint8_t MossLedStrip::GetChainBrightness(LedTarget target) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (target == LedTarget::Sub) return sub_brightness_;
    return brightness_;
}

bool MossLedStrip::IsSubOverridden() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sub_override_;
}

MossLedEffect MossLedStrip::GetSubEffect() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sub_effect_.type;
}

uint32_t MossLedStrip::GetSubColor() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sub_effect_.color;
}

uint16_t MossLedStrip::GetSubPeriodMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sub_effect_.period_ms;
}

MossLedEffect MossLedStrip::GetEffect() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_.type;
}

uint32_t MossLedStrip::GetEffectColor() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_.color;
}

uint16_t MossLedStrip::GetEffectPeriodMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_.period_ms;
}

bool MossLedStrip::IsOverlay() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_.overlay;
}

bool MossLedStrip::IsPersistent() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_.persistent;
}

const char* MossLedStrip::EffectName(MossLedEffect type) {
    switch (type) {
        case MossLedEffect::Off:         return "off";
        case MossLedEffect::Solid:       return "solid";
        case MossLedEffect::Blink:       return "blink";
        case MossLedEffect::Breath:      return "breath";
        case MossLedEffect::Rainbow:     return "rainbow";
        case MossLedEffect::Chase:       return "chase";
        case MossLedEffect::KnightRider: return "knightrider";
        default:                         return "unknown";
    }
}

// 切换当前效果并重置帧计时器；只改内存状态，实际刷灯在下一个 50Hz 帧完成。
void MossLedStrip::SetEffectLocked(const Effect& e) {
    current_ = e;
    elapsed_ms_ = 0;
    fading_ = false;
}

// 启动颜色渐变（对应反编译 FUN_4201b108(this, 1000) 的 1 秒渐灭）
// 记录起点=last_main_color_、终点=to、时长，置 fading_=true；
// RenderFrame 每帧线性插值，t>=1 时自动结束并恢复设备状态灯效。
void MossLedStrip::StartFadeLocked(uint32_t to, uint16_t duration_ms) {
    fade_from_ = last_main_color_;
    fade_to_ = to;
    fade_elapsed_ = 0;
    fade_duration_ = std::max(duration_ms, static_cast<uint16_t>(kTimerPeriodMs));
    fading_ = true;
    elapsed_ms_ = 0;
}

// ============================================================================
// 动画主循环（50Hz）
// ============================================================================
// ---------------------------------------------------------------------------
// 50Hz 帧循环（ESP_TIMER_TASK 派发，非中断上下文，故可安全加 mutex）
// 每帧做三件事：
//   1) elapsed_ms_ 累加一个周期，一次性效果到期则回状态灯效
//   2) Listening/AudioTesting 状态下按 IsVoiceDetected() 实时切高/低亮度
//      （上游 SingleLed 在 OnStateChanged 里采样一次，这里放到帧循环更跟手）
//   3) RenderFrame() 算像素并刷两条链
// ---------------------------------------------------------------------------
void MossLedStrip::SetMasterEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (master_enabled_ == enabled) return;
    master_enabled_ = enabled;
    master_blackout_done_ = false;
    out_valid_ = false;   // 恢复/熄灭后强制下一帧重刷
    if (!initialized_) return;
    if (!enabled) {
        // 立即写一帧全黑，不等 50Hz 定时器，确保用户下令即灭灯
        std::array<uint32_t, MOSS_LED_MAX_PIXELS> zero{};
        if (main_strip_ != nullptr) WriteStrip(main_strip_, main_count_, zero, 0);
        if (sub_strip_ != nullptr) WriteStrip(sub_strip_, sub_count_, zero, 0);
        master_blackout_done_ = true;
    }
    ESP_LOGI(TAG, "LED master switch -> %s", enabled ? "on" : "off");
}

bool MossLedStrip::IsMasterEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return master_enabled_;
}

void MossLedStrip::OnTimer() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        return;
    }

    // 屏幕+灯光总开关关闭：全灭且不再刷新（天眼红灯覆盖层也不能点亮灯光）
    if (!master_enabled_) {
        if (!master_blackout_done_) {
            std::array<uint32_t, MOSS_LED_MAX_PIXELS> zero{};
            if (main_strip_ != nullptr) WriteStrip(main_strip_, main_count_, zero, 0);
            if (sub_strip_ != nullptr) WriteStrip(sub_strip_, sub_count_, zero, 0);
            out_valid_ = false;
            master_blackout_done_ = true;
        }
        return;
    }

    elapsed_ms_ += kTimerPeriodMs;
    if (sub_override_) sub_elapsed_ms_ += kTimerPeriodMs;

    // 一次性效果播完 -> 回到设备状态灯效
    if (!current_.persistent && !fading_ && elapsed_ms_ >= current_.period_ms) {
        ApplyDeviceStateLocked();
    }

    // 聆听状态：跟随语音检测实时调亮度（上游 SingleLed 在 OnStateChanged 里做，
    // 这里放到帧循环，响应更跟手）
    if (!current_.overlay &&
        (last_state_ == static_cast<int>(kDeviceStateListening) ||
         last_state_ == static_cast<int>(kDeviceStateAudioTesting))) {
        current_.brightness = Application::GetInstance().IsVoiceDetected()
                                  ? kHighBrightness : kLowBrightness;
    }

    RenderFrame();
}

// ---------------------------------------------------------------------------
// RenderEffect：按一条 Effect 计算某条灯链的像素（主/副链共用同一套渲染）
//   e           效果描述（type/color/period/brightness）
//   elapsed_ms  该链效果已播放时长（主副链各自独立计时，互不干扰）
//   count       该链灯珠数量
//   px          输出像素数组（未用到的下标保持 0）
// ---------------------------------------------------------------------------
void MossLedStrip::RenderEffect(const Effect& e, uint32_t local_elapsed_ms, int count,
                                std::array<uint32_t, MOSS_LED_MAX_PIXELS>& px) const {
    // 常亮/全灭等无周期效果 period=0，用 1 兜底避免取模除零
    const uint16_t period = std::max<uint16_t>(e.period_ms, 1);
    const uint16_t phase = static_cast<uint16_t>(local_elapsed_ms % period);

    switch (e.type) {
        case MossLedEffect::Off: {
            for (int i = 0; i < count; ++i) px[i] = COL_OFF;
            break;
        }
        case MossLedEffect::Solid: {
            uint32_t c = ScaleColor(e.color, e.brightness);
            for (int i = 0; i < count; ++i) px[i] = c;
            break;
        }
        case MossLedEffect::Blink: {
            // 每 period 翻转一次亮/灭
            uint32_t c = (phase < period / 2)
                             ? ScaleColor(e.color, e.brightness)
                             : COL_OFF;
            for (int i = 0; i < count; ++i) px[i] = c;
            break;
        }
        case MossLedEffect::Breath: {
            // 查表代替每帧 cosf()：余弦缓动 + 感知整形，低亮度段更顺滑
            const int amp = BreathAmp(phase, period) * e.brightness / 255;
            uint32_t c = ScaleColor(e.color, amp);
            for (int i = 0; i < count; ++i) px[i] = c;
            break;
        }
        case MossLedEffect::Rainbow: {
            for (int i = 0; i < count; ++i) {
                uint8_t h = static_cast<uint8_t>(
                    (static_cast<uint32_t>(local_elapsed_ms) * 256 / period +
                     static_cast<uint32_t>(i) * 256 / std::max(count, 1)) & 0xFF);
                px[i] = ScaleColor(HsvToRgb(h, 255, 255), e.brightness);
            }
            break;
        }
        case MossLedEffect::Chase: {
            const int n = std::max(count, 1);
            int head = static_cast<int>(local_elapsed_ms * n / period) % n;
            uint32_t lit = ScaleColor(e.color, e.brightness);
            uint32_t tail = ScaleColor(e.color, 8);   // 提到循环外，避免逐颗重复计算
            for (int i = 0; i < count; ++i) {
                px[i] = (i == head) ? lit : tail;
            }
            break;
        }
        case MossLedEffect::KnightRider: {
            const int n = std::max(count, 1);
            int pos = (phase < period / 2)
                          ? static_cast<int>(phase * 2 * n / period)
                          : static_cast<int>((period - phase) * 2 * n / period);
            if (pos >= n) pos = n - 1;
            if (pos < 0) pos = 0;
            uint32_t lit = ScaleColor(e.color, e.brightness);
            for (int i = 0; i < count; ++i) {
                int d = std::abs(i - pos);
                px[i] = (d == 0) ? lit
                      : (d == 1) ? ScaleColor(e.color, e.brightness / 3)
                                 : COL_OFF;
            }
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// 计算一帧像素并输出（所有效果在此统一算帧，避免多处 refresh 打架）
// 两条链独立渲染规则：
//   - 天眼红灯（red_level_ != 0）与渐灭期间：两链同步显示红色覆盖/渐灭；
//   - 副链有独立覆盖（sub_override_ 且非红灯）→ 用 sub_effect_/sub_brightness_ 单独渲染；
//   - 否则副链默认镜像主链（sub_px[i] = main_px[i % main_count]），保持"双眼"呼应；
//   - 亮度变化/覆盖切换会把 out_valid_ 置 false，确保下一帧强制刷 RMT。
// ---------------------------------------------------------------------------
void MossLedStrip::RenderFrame() {
    std::array<uint32_t, MOSS_LED_MAX_PIXELS> main_px{};
    std::array<uint32_t, MOSS_LED_MAX_PIXELS> sub_px{};
    // 红灯生效期间强制两链同步显示红色（红灯优先于副链独立覆盖）
    const bool sub_independent = sub_override_ && red_level_ == 0;

    if (fading_) {
        fade_elapsed_ += kTimerPeriodMs;
        float t = static_cast<float>(fade_elapsed_) / fade_duration_;
        if (t > 1.0f) t = 1.0f;
        // 感知整形：把线性时间映射成感知线性，渐灭看起来更均匀（不是前段骤降）
        const float shaped = TimeShape(t) / 255.0f;
        uint32_t c = LerpColor(fade_from_, fade_to_, shaped);
        for (int i = 0; i < main_count_; ++i) main_px[i] = c;
        // 红灯渐灭同时作用于副链，避免主链灭了副链还亮红
        for (int i = 0; i < sub_count_; ++i) sub_px[i] = c;
        if (t >= 1.0f) {
            fading_ = false;
            ApplyDeviceStateLocked();   // 渐灭结束后恢复状态灯效
        }
    } else {
        RenderEffect(current_, elapsed_ms_, main_count_, main_px);
        if (sub_independent) {
            // 副链独立效果：自己的效果、颜色、周期、亮度和计时
            RenderEffect(sub_effect_, sub_elapsed_ms_, sub_count_, sub_px);
        } else {
            // 子链 1313 组：跟随主链相位，形成两链呼应的"眼睛"效果
            for (int i = 0; i < sub_count_; ++i) {
                sub_px[i] = main_px[i % std::max(main_count_, 1)];
            }
        }
    }

    if (main_count_ > 0) last_main_color_ = main_px[0];

    // 脏帧检测：静止画面（常亮/熄灭/呼吸过零）不必每个周期都重刷 RMT。
    // led_strip_refresh 是阻塞式 RMT 传输（每颗灯约 30µs），跳过可省 CPU 与总线时间，
    // 也让 WiFi/音频任务拿到更多时间片；像素一变就正常刷新，观感无差异。
    const bool main_changed = !out_valid_ ||
                              !std::equal(main_px.begin(), main_px.begin() + main_count_,
                                          out_main_.begin());
    const bool sub_changed  = !out_valid_ ||
                              !std::equal(sub_px.begin(), sub_px.begin() + sub_count_,
                                          out_sub_.begin());
    if (main_changed) {
        WriteStrip(main_strip_, main_count_, main_px, brightness_);
        out_main_ = main_px;
    }
    if (sub_changed) {
        WriteStrip(sub_strip_, sub_count_, sub_px,
                   sub_independent ? sub_brightness_ : brightness_);
        out_sub_ = sub_px;
    }
    out_valid_ = true;
}

// 把像素数组刷到一条灯链：先乘传入的链亮度（主/副链可不同），再拆成 r/g/b 逐颗 set_pixel。
// strip 为 nullptr（该链初始化失败）时直接返回，保证单链可用。
void MossLedStrip::WriteStrip(led_strip_handle_t strip, int count,
                              const std::array<uint32_t, MOSS_LED_MAX_PIXELS>& pixels,
                              uint8_t global_brightness) {
    if (strip == nullptr) {
        return;
    }
    for (int i = 0; i < count; ++i) {
        uint32_t c = ScaleColor(pixels[i], global_brightness);
        // led_strip 配置为 GRB 分量序，但 API 仍按 (r,g,b) 传参，驱动内部重排
        led_strip_set_pixel(strip, i,
                            static_cast<uint8_t>((c >> 16) & 0xFF),
                            static_cast<uint8_t>((c >> 8) & 0xFF),
                            static_cast<uint8_t>(c & 0xFF));
    }
    // 不 ESP_ERROR_CHECK：RMT 偶发失败时下一帧会自然重试，避免在定时器任务里崩系统
    led_strip_refresh(strip);
}

// ============================================================================
// 颜色工具
// ============================================================================
// ---------------------------------------------------------------------------
// 颜色工具组（纯函数，无状态、可在任意上下文调用）
//   ScaleColor  按 factor/255 等比缩放 RGB；>=255 原样返回，<=0 返回全灭
//   LerpColor   逐通道线性插值，供渐灭使用
//   HsvToRgb    h:0~255→0~360°，s/v:0~255；标准六段 HSV 转换，供彩虹效果使用
// 颜色统一用 0x00RRGGBB 表示，MossRgb() 负责打包（见 ws2812_led.h）。
// ---------------------------------------------------------------------------
uint32_t MossLedStrip::ScaleColor(uint32_t color, int factor) {
    if (factor >= 255) return color;
    if (factor <= 0) return COL_OFF;
    int r = static_cast<int>((color >> 16) & 0xFF) * factor / 255;
    int g = static_cast<int>((color >> 8) & 0xFF) * factor / 255;
    int b = static_cast<int>(color & 0xFF) * factor / 255;
    return MossRgb(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}

uint32_t MossLedStrip::LerpColor(uint32_t a, uint32_t b, float t) {
    auto ch = [t](uint32_t x, uint32_t y) -> uint8_t {
        return static_cast<uint8_t>(static_cast<int>(x) +
                                    static_cast<float>(static_cast<int>(y) -
                                                       static_cast<int>(x)) * t);
    };
    return MossRgb(ch((a >> 16) & 0xFF, (b >> 16) & 0xFF),
                   ch((a >> 8) & 0xFF, (b >> 8) & 0xFF),
                   ch(a & 0xFF, b & 0xFF));
}

uint32_t MossLedStrip::HsvToRgb(uint8_t h, uint8_t s, uint8_t v) {
    // h: 0~255 映射到 0~360°；s/v: 0~255
    float hh = static_cast<float>(h) * 360.0f / 255.0f;
    float ss = static_cast<float>(s) / 255.0f;
    float vv = static_cast<float>(v) / 255.0f;
    float c = vv * ss;
    float x = c * (1.0f - std::fabs(std::fmod(hh / 60.0f, 2.0f) - 1.0f));
    float m = vv - c;
    float r = 0, g = 0, b = 0;
    if      (hh < 60)  { r = c; g = x; }
    else if (hh < 120) { r = x; g = c; }
    else if (hh < 180) { g = c; b = x; }
    else if (hh < 240) { g = x; b = c; }
    else if (hh < 300) { r = x; b = c; }
    else               { r = c; b = x; }
    return MossRgb(static_cast<uint8_t>((r + m) * 255),
                   static_cast<uint8_t>((g + m) * 255),
                   static_cast<uint8_t>((b + m) * 255));
}
