// ============================================================================
// 文件：moss_oled_display.cc
// 模块：MOSS 550W 专属 SSD1306 128x64 OLED 渲染实现
// 说明：
//   - 单色 1bpp 帧缓冲 fb_[8][128]，按 SSD1306 页格式（每字节 8 行，bit0 在上）；
//   - 11px 顶部信息栏：时间 / 温度 / 电量图标+百分比；
//   - 中间 42px：MOSS 眼睛动画（随状态切换表情）；
//   - 底部信息栏：IP 地址（左）+ 当前模式标签（右）；
//   - 10Hz 定时器渲染，像素无变化跳过 I2C 刷新；空闲 30 秒熄屏，事件自动唤醒。
// ============================================================================
#include "moss_oled_display.h"
#include "application.h"
#include "board.h"
#include "person_track.h"
#include "config.h"
#include "net_config_logic.h"

#include <esp_log.h>
#include <esp_netif.h>
#include <nvs.h>
#include <time.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#define TAG "MossOled"

namespace {
constexpr const char* kDisplayNvsNs = "moss_disp";
constexpr const char* kKeyOrient = "orient";
constexpr const char* kKeyOrientVer = "orient_ver";   // 方向枚举版本：2 = 官方四档语义
constexpr const char* kKeyIdleSec = "idle_sec";
constexpr uint8_t kOrientVersion = 2;
std::atomic<MossOledDisplay*> g_active_oled{nullptr};
constexpr int kWidth = 128;
constexpr int kHeight = 64;

// 5x7 ASCII 字体（列字节，bit0 = 顶部行），仅覆盖 0x20..0x5A（空格、符号、数字、大写字母）
const uint8_t kFont5x7[59][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x00,0x00,0x5F,0x00,0x00}, // '!'
    {0x00,0x00,0x00,0x00,0x00}, // '"'
    {0x00,0x00,0x00,0x00,0x00}, // '#'
    {0x00,0x00,0x00,0x00,0x00}, // '$'
    {0x23,0x13,0x08,0x64,0x62}, // '%'
    {0x00,0x00,0x00,0x00,0x00}, // '&'
    {0x00,0x00,0x00,0x00,0x00}, // '\''
    {0x00,0x00,0x00,0x00,0x00}, // '('
    {0x00,0x00,0x00,0x00,0x00}, // ')'
    {0x00,0x00,0x00,0x00,0x00}, // '*'
    {0x00,0x00,0x00,0x00,0x00}, // '+'
    {0x00,0x50,0x30,0x00,0x00}, // ','
    {0x08,0x08,0x08,0x08,0x08}, // '-'
    {0x00,0x60,0x60,0x00,0x00}, // '.'
    {0x20,0x10,0x08,0x04,0x02}, // '/'
    {0x3E,0x51,0x49,0x45,0x3E}, // '0'
    {0x00,0x42,0x7F,0x40,0x00}, // '1'
    {0x42,0x61,0x51,0x49,0x46}, // '2'
    {0x21,0x41,0x45,0x4B,0x31}, // '3'
    {0x18,0x14,0x12,0x7F,0x10}, // '4'
    {0x27,0x45,0x45,0x45,0x39}, // '5'
    {0x3C,0x4A,0x49,0x49,0x30}, // '6'
    {0x01,0x71,0x09,0x05,0x03}, // '7'
    {0x36,0x49,0x49,0x49,0x36}, // '8'
    {0x06,0x49,0x49,0x29,0x1E}, // '9'
    {0x00,0x36,0x36,0x00,0x00}, // ':'
    {0x00,0x00,0x00,0x00,0x00}, // ';'
    {0x00,0x00,0x00,0x00,0x00}, // '<'
    {0x00,0x00,0x00,0x00,0x00}, // '='
    {0x00,0x00,0x00,0x00,0x00}, // '>'
    {0x00,0x00,0x00,0x00,0x00}, // '?'
    {0x00,0x00,0x00,0x00,0x00}, // '@'
    {0x7E,0x11,0x11,0x11,0x7E}, // 'A'
    {0x7F,0x49,0x49,0x49,0x36}, // 'B'
    {0x3E,0x41,0x41,0x41,0x22}, // 'C'
    {0x7F,0x41,0x41,0x22,0x1C}, // 'D'
    {0x7F,0x49,0x49,0x49,0x41}, // 'E'
    {0x7F,0x09,0x09,0x09,0x01}, // 'F'
    {0x3E,0x41,0x49,0x49,0x7A}, // 'G'
    {0x7F,0x08,0x08,0x08,0x7F}, // 'H'
    {0x00,0x41,0x7F,0x41,0x00}, // 'I'
    {0x20,0x40,0x41,0x3F,0x01}, // 'J'
    {0x7F,0x08,0x14,0x22,0x41}, // 'K'
    {0x7F,0x40,0x40,0x40,0x40}, // 'L'
    {0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
    {0x7F,0x04,0x08,0x10,0x7F}, // 'N'
    {0x3E,0x41,0x41,0x41,0x3E}, // 'O'
    {0x7F,0x09,0x09,0x09,0x06}, // 'P'
    {0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
    {0x7F,0x09,0x19,0x29,0x46}, // 'R'
    {0x46,0x49,0x49,0x49,0x31}, // 'S'
    {0x01,0x01,0x7F,0x01,0x01}, // 'T'
    {0x3F,0x40,0x40,0x40,0x3F}, // 'U'
    {0x1F,0x20,0x40,0x20,0x1F}, // 'V'
    {0x3F,0x40,0x38,0x40,0x3F}, // 'W'
    {0x63,0x14,0x08,0x14,0x63}, // 'X'
    {0x07,0x08,0x70,0x08,0x07}, // 'Y'
    {0x61,0x51,0x49,0x45,0x43}, // 'Z'
};

const char* MoodTag(int mood) {
    switch (mood) {
        case 0: return "IDLE";
        case 1: return "LISTEN";
        case 2: return "THINK";
        case 3: return "TALK";
        case 4: return "TRACK";
        case 5: return "LOCK";
        case 6: return "ALERT";
        default: return "";
    }
}

inline int ClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
}  // namespace

// ============================================================================
// 构造 / 析构
// ============================================================================
MossOledDisplay::MossOledDisplay(esp_lcd_panel_io_handle_t panel_io,
                                 esp_lcd_panel_handle_t panel,
                                 int width, int height, bool mirror_x, bool mirror_y)
    : panel_io_(panel_io), panel_(panel) {
    width_ = width;
    height_ = height;
    orientation_ = display_logic::MirrorToOrientation(mirror_x, mirror_y);
    idle_timeout_sec_ = display_logic::kDefaultIdleSec;
    // NVS 中保存过用户设置时覆盖出厂默认（后台可调方向与熄屏时间）
    LoadSettingsLocked();
    if (panel_ != nullptr) {
        ApplyOrientationLocked();   // 硬件镜像（SSD1306 段重映射/COM 扫描方向）
    }
    last_activity_ms_ = esp_timer_get_time() / 1000;
    g_active_oled.store(this, std::memory_order_release);
}

MossOledDisplay::~MossOledDisplay() {
    MossOledDisplay* expected = this;
    g_active_oled.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    if (timer_ != nullptr) {
        esp_timer_stop(timer_);
        esp_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (panel_ != nullptr) {
        esp_lcd_panel_disp_on_off(panel_, false);
        esp_lcd_panel_del(panel_);
        panel_ = nullptr;
    }
    if (panel_io_ != nullptr) {
        esp_lcd_panel_io_del(panel_io_);
        panel_io_ = nullptr;
    }
}

bool MossOledDisplay::Lock(int timeout_ms) {
    (void)timeout_ms;
    mutex_.lock();
    return true;
}

void MossOledDisplay::Unlock() {
    mutex_.unlock();
}

// ============================================================================
// Display 虚接口：所有方法只更新“活动时间 + 状态标记”，实际绘制在定时器里
// 这样任何调用线程都不会被 I2C 刷新阻塞。
// ============================================================================
void MossOledDisplay::SetupUI() {
    if (setup_ui_called_) return;
    setup_ui_called_ = true;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        last_activity_ms_ = esp_timer_get_time() / 1000;
        wake_requested_ = true;
        dirty_ = true;
        initialized_ = true;
    }

    esp_timer_create_args_t args = {
        .callback = TimerCallback,
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "moss_oled",
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&args, &timer_) == ESP_OK) {
        esp_timer_start_periodic(timer_, 100 * 1000);   // 10Hz
        ESP_LOGI(TAG, "MOSS OLED UI started (128x64, 10Hz, orient=%d, idle-off %ds)",
                 orientation_, idle_timeout_sec_);
    } else {
        ESP_LOGE(TAG, "Failed to create OLED timer");
    }
}

// ============================================================================
// 运行时屏幕设置（后台 /api/display）
// ============================================================================
MossOledDisplay* MossOledDisplay::GetActive() {
    return g_active_oled.load(std::memory_order_acquire);
}

void MossOledDisplay::LoadSettingsLocked() {
    orientation_ = display_logic::kDefaultOrientation;
    canvas_w_ = kWidth;
    canvas_h_ = kHeight;
    nvs_handle_t handle;
    if (nvs_open(kDisplayNvsNs, NVS_READONLY, &handle) != ESP_OK) return;
    uint8_t mode = 0;
    uint8_t ver = 0;
    const bool has_ver = (nvs_get_u8(handle, kKeyOrientVer, &ver) == ESP_OK);
    if (nvs_get_u8(handle, kKeyOrient, &mode) == ESP_OK) {
        if (has_ver && ver >= kOrientVersion) {
            // 新语义：直接采用四档方向
            if (display_logic::IsValidOrientation(static_cast<int>(mode))) {
                orientation_ = static_cast<int>(mode);
            }
        } else {
            // 旧版语义迁移：0 正常/1 180°/2 左右镜像/3 上下镜像 → 横屏两档
            orientation_ = (mode == 1) ? display_logic::kOrientLandscapeFlip
                                       : display_logic::kOrientLandscape;
        }
    }
    int32_t idle = display_logic::kDefaultIdleSec;
    if (nvs_get_i32(handle, kKeyIdleSec, &idle) == ESP_OK &&
        display_logic::IsValidIdleTimeout(static_cast<int>(idle))) {
        idle_timeout_sec_ = static_cast<int>(idle);
    }
    nvs_close(handle);
}

void MossOledDisplay::SaveSettingsLocked() {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kDisplayNvsNs, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "display nvs open failed: %s", esp_err_to_name(err));
        return;
    }
    err = nvs_set_u8(handle, kKeyOrient, static_cast<uint8_t>(orientation_));
    if (err == ESP_OK) err = nvs_set_u8(handle, kKeyOrientVer, kOrientVersion);
    if (err == ESP_OK) err = nvs_set_i32(handle, kKeyIdleSec, idle_timeout_sec_);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) ESP_LOGW(TAG, "display nvs save failed: %s", esp_err_to_name(err));
}

void MossOledDisplay::ApplyOrientationLocked() {
    // 竖屏使用 64×128 逻辑画布并软件旋转 90°；横屏保持 128×64，翻转由硬件镜像完成
    const bool portrait = display_logic::IsPortrait(orientation_);
    canvas_w_ = portrait ? kHeight : kWidth;   // 64 / 128
    canvas_h_ = portrait ? kWidth : kHeight;   // 128 / 64
    if (panel_ != nullptr) {
        bool mx = false, my = false;
        display_logic::OrientationToMirror(orientation_, mx, my);
        esp_lcd_panel_mirror(panel_, mx, my);
    }
    // 强制整屏重刷（旧帧缓存对应旧方向），并请求点亮
    has_last_fb_ = false;
    wake_requested_ = true;
    dirty_ = true;
    last_activity_ms_ = esp_timer_get_time() / 1000;
}

int MossOledDisplay::GetOrientation() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return orientation_;
}

void MossOledDisplay::SetOrientation(int mode) {
    if (!display_logic::IsValidOrientation(mode)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (orientation_ == mode) return;
    orientation_ = mode;
    ApplyOrientationLocked();
    SaveSettingsLocked();
    ESP_LOGI(TAG, "OLED orientation -> %d (%s)", mode,
             display_logic::OrientationName(mode));
}

int MossOledDisplay::GetIdleTimeoutSec() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return idle_timeout_sec_;
}

void MossOledDisplay::SetIdleTimeoutSec(int sec) {
    if (!display_logic::IsValidIdleTimeout(sec)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    idle_timeout_sec_ = sec;
    SaveSettingsLocked();
    // 重新点亮一次，方便用户确认设置已生效
    TouchLocked("display_setting");
    dirty_ = true;
    ESP_LOGI(TAG, "OLED idle timeout -> %ds", sec);
}

bool MossOledDisplay::IsScreenOn() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return screen_on_ && master_enabled_;
}

void MossOledDisplay::SetMasterEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (master_enabled_ == enabled) return;
    master_enabled_ = enabled;
    if (!enabled) {
        if (screen_on_) {
            screen_on_ = false;
            if (panel_ != nullptr) esp_lcd_panel_disp_on_off(panel_, false);
        }
    } else {
        // 重新打开：唤醒、强制整屏重绘
        TouchLocked("master_on");
        has_last_fb_ = false;
        dirty_ = true;
    }
    ESP_LOGI(TAG, "OLED master switch -> %s", enabled ? "on" : "off");
}

bool MossOledDisplay::IsMasterEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return master_enabled_;
}

void MossOledDisplay::TouchLocked(const char* reason) {
    (void)reason;
    last_activity_ms_ = esp_timer_get_time() / 1000;
    wake_requested_ = true;
}

void MossOledDisplay::SetStatus(const char* status) {
    std::lock_guard<std::mutex> lock(mutex_);
    TouchLocked("status");
    dirty_ = true;
}

void MossOledDisplay::ShowNotification(const char* notification, int duration_ms) {
    (void)notification; (void)duration_ms;
    std::lock_guard<std::mutex> lock(mutex_);
    TouchLocked("notification");
    dirty_ = true;
}

void MossOledDisplay::ShowNotification(const std::string& notification, int duration_ms) {
    (void)notification; (void)duration_ms;
    std::lock_guard<std::mutex> lock(mutex_);
    TouchLocked("notification");
    dirty_ = true;
}

bool MossOledDisplay::SetEmotion(const char* emotion) {
    std::lock_guard<std::mutex> lock(mutex_);
    emotion_ = emotion != nullptr ? emotion : "";
    TouchLocked("emotion");
    dirty_ = true;
    return true;
}

void MossOledDisplay::SetChatMessage(const char* role, const char* content) {
    (void)role;
    std::lock_guard<std::mutex> lock(mutex_);
    // 竖屏对话区：保存可显示的 ASCII 文本（非 ASCII 字符以空格占位，
    // 防止 5×7 字库把 UTF-8 多字节逐字节渲染成乱码），供长文本自动滚动
    size_t out = 0;
    if (content != nullptr) {
        for (const char* p = content; *p != '\0' && out < sizeof(chat_text_) - 1; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            chat_text_[out++] = (c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : ' ';
        }
    }
    // 去掉尾部空格；中文内容全为空格时视为空文本
    while (out > 0 && chat_text_[out - 1] == ' ') --out;
    chat_text_[out] = '\0';
    chat_timestamp_ms_ = esp_timer_get_time() / 1000;
    TouchLocked("chat");
    dirty_ = true;
}

void MossOledDisplay::ClearChatMessages() {
    std::lock_guard<std::mutex> lock(mutex_);
    chat_text_[0] = '\0';
    chat_timestamp_ms_ = 0;
    TouchLocked("chat-clear");
    dirty_ = true;
}

void MossOledDisplay::SetTheme(Theme* theme) {
    std::lock_guard<std::mutex> lock(mutex_);
    current_theme_ = theme;
}

void MossOledDisplay::UpdateStatusBar(bool update_all) {
    // 框架每秒调用一次，不算“用户操作”，不能刷新 last_activity_ms_，
    // 否则空闲 30s 熄屏永远不会触发；信息刷新由内部定时器自己完成。
    (void)update_all;
    std::lock_guard<std::mutex> lock(mutex_);
    dirty_ = true;
}

void MossOledDisplay::SetPowerSaveMode(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    power_save_ = on;
    if (!on) TouchLocked("power-save-off");
    dirty_ = true;
}

// ============================================================================
// 状态判定
// ============================================================================
MossOledDisplay::Mood MossOledDisplay::ComputeMoodLocked(bool& state_changed) {
    auto& app = Application::GetInstance();
    const int state = static_cast<int>(app.GetDeviceState());
    if (state != last_state_) {
        last_state_ = state;
        state_changed = true;
    }

    auto& track = PersonTrack::GetInstance();
    const bool running = track.IsRunning();
    const bool has_target = running && track.GetStatus().has_target;
    if (running != last_tracking_) {
        last_tracking_ = running;
        state_changed = true;
    }
    if (has_target != last_has_target_) {
        last_has_target_ = has_target;
        state_changed = true;
    }

    const bool alert = battery_percent_ >= 0 && battery_percent_ <= 15;
    if (alert != last_alert_) {
        last_alert_ = alert;
        state_changed = true;
    }

    if (alert) return Mood::Alert;
    if (has_target) return Mood::Locked;
    if (running) return Mood::Tracking;
    switch (state) {
        case static_cast<int>(kDeviceStateListening):
        case static_cast<int>(kDeviceStateAudioTesting):
            return Mood::Listening;
        case static_cast<int>(kDeviceStateSpeaking):
        case static_cast<int>(kDeviceStateNotifying):
            return Mood::Speaking;
        case static_cast<int>(kDeviceStateConnecting):
        case static_cast<int>(kDeviceStateStarting):
        case static_cast<int>(kDeviceStateWifiConfiguring):
        case static_cast<int>(kDeviceStateUpgrading):
        case static_cast<int>(kDeviceStateActivating):
            return Mood::Thinking;
        default:
            return Mood::Idle;
    }
}

// ============================================================================
// 信息刷新（时间 1s，电池/温度/IP 2s；仅在变化时置 dirty）
// ============================================================================
void MossOledDisplay::UpdateInfoLocked(bool force) {
    const int64_t now_ms = esp_timer_get_time() / 1000;
    bool changed = false;

    if (force || now_ms >= next_time_ms_) {
        next_time_ms_ = now_ms + 1000;
        char buf[8];
        const time_t now = time(nullptr);
        if (now < 1577836800) {                 // 2020-01-01 前视为未对时
            snprintf(buf, sizeof(buf), "--:--");
        } else {
            struct tm tm_info;
            localtime_r(&now, &tm_info);
            snprintf(buf, sizeof(buf), "%02d:%02d", tm_info.tm_hour, tm_info.tm_min);
        }
        if (strcmp(buf, time_buf_) != 0) {
            strncpy(time_buf_, buf, sizeof(time_buf_) - 1);
            time_buf_[sizeof(time_buf_) - 1] = '\0';
            changed = true;
        }
    }

    if (force || now_ms >= next_info_ms_) {
        next_info_ms_ = now_ms + 2000;

        int level = 0;
        bool charging = false, discharging = false;
        if (Board::GetInstance().GetBatteryLevel(level, charging, discharging)) {
            level = ClampInt(level, 0, 100);
            if (level != battery_percent_ || charging != battery_charging_) {
                battery_percent_ = level;
                battery_charging_ = charging;
                changed = true;
            }
        }

        float temp = 0.0f;
        const bool temp_ok = Board::GetInstance().GetTemperature(temp);
        if (temp_ok != temperature_valid_ ||
            (temp_ok && std::fabs(temp - temperature_c_) >= 0.1f)) {
            temperature_valid_ = temp_ok;
            temperature_c_ = temp;
            changed = true;
        }

        char ip[20] = "NO IP";
        esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (netif != nullptr) {
            esp_netif_ip_info_t info{};
            if (esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0) {
                esp_ip4addr_ntoa(&info.ip, ip, sizeof(ip));
            }
        }
        if (strcmp(ip, ip_buf_) != 0) {
            strncpy(ip_buf_, ip, sizeof(ip_buf_) - 1);
            ip_buf_[sizeof(ip_buf_) - 1] = '\0';
            changed = true;
        }
    }

    if (changed) dirty_ = true;
}

// ============================================================================
// 定时器主循环
// ============================================================================
void MossOledDisplay::TimerCallback(void* arg) {
    static_cast<MossOledDisplay*>(arg)->OnTimer();
}

void MossOledDisplay::OnTimer() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || panel_ == nullptr) return;

    // 屏幕+灯光总开关关闭：强制熄屏、不渲染、不刷新 I2C
    if (!master_enabled_) {
        if (screen_on_) {
            screen_on_ = false;
            esp_lcd_panel_disp_on_off(panel_, false);
        }
        return;
    }

    const int64_t now_ms = esp_timer_get_time() / 1000;
    UpdateInfoLocked(false);

    bool state_changed = false;
    const Mood mood = ComputeMoodLocked(state_changed);
    if (state_changed) TouchLocked("state");
    if (static_cast<int>(mood) != last_mood_) {
        last_mood_ = static_cast<int>(mood);
        TouchLocked("mood");
        dirty_ = true;
    }

    // 节能模式：直接熄屏不渲染
    if (power_save_) {
        if (screen_on_) {
            screen_on_ = false;
            esp_lcd_panel_disp_on_off(panel_, false);
        }
        return;
    }

    // 请求点亮（由任何交互/状态变化触发）
    if (wake_requested_) {
        wake_requested_ = false;
        if (!screen_on_) {
            screen_on_ = true;
            esp_lcd_panel_disp_on_off(panel_, true);
            has_last_fb_ = false;   // 唤醒后强制整屏重刷
        }
        dirty_ = true;
    }

    // 空闲熄屏：仅在待机表情（无追踪/无告警/无对话）时生效；idle_timeout_sec_=0 常亮
    const int64_t idle_ms = static_cast<int64_t>(idle_timeout_sec_) * 1000;
    if (idle_timeout_sec_ > 0 && screen_on_ && mood == Mood::Idle &&
        now_ms - last_activity_ms_ >= idle_ms) {
        screen_on_ = false;
        esp_lcd_panel_disp_on_off(panel_, false);
        ESP_LOGI(TAG, "OLED idle %ds -> screen off", idle_timeout_sec_);
        return;
    }

    if (!screen_on_) return;

    RenderLocked();
    if (dirty_) {
        dirty_ = false;
        FlushLocked();
    }
}

// ============================================================================
// 帧缓冲与绘图原语
// ============================================================================
void MossOledDisplay::Clear() {
    memset(fb_, 0, sizeof(fb_));
}

void MossOledDisplay::SetPixel(int x, int y, bool on) {
    if (x < 0 || x >= canvas_w_ || y < 0 || y >= canvas_h_) return;
    // 逻辑画布坐标 -> 物理 128×64 显存坐标：
    //   竖屏（0）：顺时针旋转 90°，逻辑 (0,0) 落在物理右上角 (127,0)；
    //   竖屏翻转（2）：逆时针旋转 90°，逻辑 (0,0) 落在物理左下角 (0,63)；
    //   横屏两档：顺序写入，翻转由 SSD1306 硬件 mirror_x/y 完成。
    int px = x, py = y;
    if (orientation_ == display_logic::kOrientPortrait) {
        px = canvas_h_ - 1 - y;
        py = x;
    } else if (orientation_ == display_logic::kOrientPortraitFlip) {
        px = y;
        py = canvas_w_ - 1 - x;
    }
    if (px < 0 || px >= kWidth || py < 0 || py >= kHeight) return;
    const uint8_t mask = static_cast<uint8_t>(1u << (py & 7));
    if (on) fb_[py >> 3][px] |= mask;
    else    fb_[py >> 3][px] &= static_cast<uint8_t>(~mask);
}

void MossOledDisplay::FillRect(int x, int y, int w, int h, bool on) {
    if (w <= 0 || h <= 0) return;
    for (int yy = y; yy < y + h; ++yy)
        for (int xx = x; xx < x + w; ++xx)
            SetPixel(xx, yy, on);
}

void MossOledDisplay::DrawRect(int x, int y, int w, int h, bool on) {
    if (w <= 0 || h <= 0) return;
    for (int xx = x; xx < x + w; ++xx) { SetPixel(xx, y, on); SetPixel(xx, y + h - 1, on); }
    for (int yy = y; yy < y + h; ++yy) { SetPixel(x, yy, on); SetPixel(x + w - 1, yy, on); }
}

void MossOledDisplay::DrawCircle(int cx, int cy, int r, bool on) {
    // 中点圆算法
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        SetPixel(cx + x, cy + y, on); SetPixel(cx + y, cy + x, on);
        SetPixel(cx - y, cy + x, on); SetPixel(cx - x, cy + y, on);
        SetPixel(cx - x, cy - y, on); SetPixel(cx - y, cy - x, on);
        SetPixel(cx + y, cy - x, on); SetPixel(cx + x, cy - y, on);
        ++y;
        if (err < 0) err += 2 * y + 1;
        else { --x; err += 2 * (y - x) + 1; }
    }
}

void MossOledDisplay::FillCircle(int cx, int cy, int r, bool on) {
    for (int dy = -r; dy <= r; ++dy) {
        const int dx = static_cast<int>(std::sqrt(static_cast<float>(r * r - dy * dy)));
        for (int xx = cx - dx; xx <= cx + dx; ++xx) SetPixel(xx, cy + dy, on);
    }
}

// ---------------------------------------------------------------------------
// 抗锯齿图元：1bpp 屏靠 Bayer 4x4 有序抖动逼近灰阶边缘
// coverage∈[0,1] 表示该像素"应该点亮"的比例；阈值表让边缘呈现平滑过渡，
// 比硬边圆更接近真实眼球/瞳孔的柔和轮廓（黑白屏也能做出层次感）。
// ---------------------------------------------------------------------------
bool MossOledDisplay::PixelAA(int x, int y, float coverage, bool on) {
    if (!on) {
        SetPixel(x, y, false);
        return true;
    }
    if (coverage >= 1.0f) {
        SetPixel(x, y, true);
        return true;
    }
    if (coverage <= 0.0f) return false;
    // Bayer 4x4 有序抖动矩阵（0..15），阈值化后得到点阵灰阶
    static const uint8_t kBayer[4][4] = {
        { 0,  8,  2, 10},
        {12,  4, 14,  6},
        { 3, 11,  1,  9},
        {15,  7, 13,  5},
    };
    const int threshold = kBayer[y & 3][x & 3];   // 0..15
    if (coverage * 16.0f > static_cast<float>(threshold)) {
        SetPixel(x, y, true);
        return true;
    }
    return false;
}

void MossOledDisplay::FillEllipseAA(int cx, int cy, int rx, int ry, bool on) {
    if (rx <= 0 || ry <= 0) return;
    const float frx = static_cast<float>(rx);
    const float fry = static_cast<float>(ry);
    for (int dy = -ry; dy <= ry; ++dy) {
        for (int dx = -rx; dx <= rx; ++dx) {
            const float nx = static_cast<float>(dx) / frx;
            const float ny = static_cast<float>(dy) / fry;
            const float d = nx * nx + ny * ny;
            if (d > 1.15f) continue;
            // 归一化距离 -> 边缘 coverage：1 为完全内部，靠近轮廓逐渐降低
            float cov = (1.0f - std::sqrt(d)) * frx * 0.9f + 0.35f;
            if (cov < 0.0f) cov = 0.0f;
            if (cov > 1.0f) cov = 1.0f;
            PixelAA(cx + dx, cy + dy, cov, on);
        }
    }
}

void MossOledDisplay::DrawEllipseAA(int cx, int cy, int rx, int ry, bool on) {
    if (rx <= 0 || ry <= 0) return;
    const float frx = static_cast<float>(rx);
    const float fry = static_cast<float>(ry);
    for (int dy = -ry - 1; dy <= ry + 1; ++dy) {
        for (int dx = -rx - 1; dx <= rx + 1; ++dx) {
            const float nx = static_cast<float>(dx) / frx;
            const float ny = static_cast<float>(dy) / fry;
            const float d = std::sqrt(nx * nx + ny * ny);
            // 轮廓带宽约 1px：|d-1| 越小越接近边缘
            const float edge = 1.0f - std::fabs(d - 1.0f) * frx * 1.1f;
            if (edge <= 0.0f) continue;
            float cov = edge > 1.0f ? 1.0f : edge;
            PixelAA(cx + dx, cy + dy, cov, on);
        }
    }
}

void MossOledDisplay::DrawLine(int x0, int y0, int x1, int y1, bool on) {
    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (true) {
        SetPixel(x0, y0, on);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void MossOledDisplay::DrawChar(int x, int y, char c, bool on, int scale) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (c < 0x20 || c > 'Z') c = ' ';
    const uint8_t* glyph = kFont5x7[c - 0x20];
    for (int col = 0; col < 5; ++col) {
        const uint8_t bits = glyph[col];
        for (int row = 0; row < 7; ++row) {
            if (bits & (1u << row)) {
                FillRect(x + col * scale, y + row * scale, scale, scale, on);
            }
        }
    }
}

int MossOledDisplay::DrawText(int x, int y, const char* text, bool on, int scale) {
    if (text == nullptr) return 0;
    int cx = x;
    for (const char* p = text; *p != '\0'; ++p) {
        DrawChar(cx, y, *p, on, scale);
        cx += 6 * scale;
    }
    return cx - x;
}

int MossOledDisplay::TextWidth(const char* text, int scale) {
    return text == nullptr ? 0 : static_cast<int>(strlen(text)) * 6 * scale;
}

// ============================================================================
// 信息栏：顶部 时间 / 温度 / 电量；底部 IP + 模式标签
// ============================================================================
void MossOledDisplay::RenderIconBatteryLocked(int x, int y, int percent) {
    // 电池外框 14x8，正极 2x4，内部按百分比填充（1px 内边距）
    DrawRect(x, y, 14, 8, true);
    FillRect(x + 14, y + 2, 2, 4, true);
    if (percent < 0) return;
    const int inner_w = 12;   // 14 - 左右边框各 1
    const int fill_w = ClampInt(inner_w * percent / 100, 0, inner_w);
    if (fill_w > 0) FillRect(x + 1, y + 1, fill_w, 6, true);
}

void MossOledDisplay::RenderInfoLocked(int64_t now_ms) {
    (void)now_ms;
    // ---- 顶部 y=1..7 ----
    DrawText(2, 1, time_buf_, true);

    // 温度（如 36C；无传感器显示 --C）
    char temp[12];
    if (temperature_valid_) {
        const int t = ClampInt(static_cast<int>(std::lround(temperature_c_)), -99, 99);
        snprintf(temp, sizeof(temp), "%dC", t);
    } else {
        snprintf(temp, sizeof(temp), "--C");
    }
    DrawText(38, 1, temp, true);

    // 电量（图标 + 百分比）
    const int batt = battery_percent_ < 0 ? -1 : ClampInt(battery_percent_, 0, 100);
    RenderIconBatteryLocked(86, 1, batt);
    char bp[12];
    if (batt >= 0) snprintf(bp, sizeof(bp), "%d%%", batt);
    else snprintf(bp, sizeof(bp), "--%%");
    DrawText(103, 1, bp, true);

    // ---- 底部分隔线 + IP + 模式标签 ----
    const char* tag = MoodTag(last_mood_);
    const int tag_w = TextWidth(tag);
    const int tag_x = kWidth - tag_w - 2;
    DrawLine(0, 52, kWidth - 1, 52, true);   // 分隔线
    DrawText(tag_x, 55, tag, true);

    // IP 过长时按可用宽度截断，避免压到右侧标签
    const int ip_max_chars = (tag_x - 4) / 6;
    char ip_show[20];
    strncpy(ip_show, ip_buf_, sizeof(ip_show) - 1);
    ip_show[sizeof(ip_show) - 1] = '\0';
    if (static_cast<int>(strlen(ip_show)) > ip_max_chars && ip_max_chars > 0) {
        ip_show[ip_max_chars] = '\0';
    }
    DrawText(2, 55, ip_show, true);
}

// ============================================================================
// MOSS 眼睛与表情（抗锯齿 + 状态机 + 平滑插值，1bpp 黑白屏做出层次感）
// ----------------------------------------------------------------------------
// 视觉策略（黑白屏靠"形状 + 抖动灰阶 + 动画节奏"表达生动感）：
//   1) 眼睛用抗锯齿椭圆（FillEllipseAA/DrawEllipseAA + Bayer 抖动）而非硬边圆，
//      边缘呈现 2~3 级灰阶过渡，更接近真实眼球的柔和轮廓；
//   2) 分层绘制：巩膜(白) -> 虹膜环(抖动灰) -> 瞳孔(黑) -> 高光(白点) -> 眼睑(黑覆盖)，
//      瞳孔位置/大小、眉毛高度按状态平滑插值（gaze_x_/gaze_y_/brow_lift_）；
//   3) 眨眼不再是"突然消失"：按正弦曲线闭合->睁开（180ms），随机间隔 2.2~4s，
//      偶尔连眨两次（blink_countdown_），更接近真人眨眼节奏；
//   4) 各状态加入微动作：待机随机扫视+呼吸缩放、监听瞳孔放大、思考眼球上翻+环绕点、
//      说话口型波形、追踪连续扫视、锁定取景框+瞳孔追踪、告警震颤+闪烁边框。
// ============================================================================
// ============================================================================
// 眨眼状态机（横屏/竖屏共用）：返回 0=全睁 1=全闭
// 按正弦曲线闭合→睁开（180ms），随机间隔 2.2~4s，约 1/4 概率连眨两下。
// ============================================================================
float MossOledDisplay::BlinkAmountLocked(Mood mood, int64_t now_ms) {
    if (next_blink_ms_ == 0) {
        next_blink_ms_ = now_ms + 1500;
    }
    if (now_ms >= next_blink_ms_ && blink_start_ms_ == 0) {
        blink_start_ms_ = now_ms;
        blink_countdown_ = (((now_ms >> 9) & 3) == 0) ? 2 : 1;
    }
    float blink = 0.0f;
    if (blink_start_ms_ != 0) {
        const int64_t dt = now_ms - blink_start_ms_;
        const int64_t kDur = 180;
        if (dt >= kDur) {
            blink_start_ms_ = 0;
            if (--blink_countdown_ > 0) {
                next_blink_ms_ = now_ms + 220;   // 连眨间隔
            } else {
                const uint32_t h = static_cast<uint32_t>(now_ms) * 2654435761u;
                next_blink_ms_ = now_ms + 2200 + static_cast<int64_t>((h >> 16) % 1800);
            }
        } else {
            blink = std::sin(static_cast<float>(dt) / kDur * 3.14159f);
        }
    }
    if (mood == Mood::Alert) blink = 0.0f;   // 告警时不眨眼，保持瞪视
    return blink;
}

void MossOledDisplay::RenderEyesLocked(Mood mood, int64_t now_ms) {
    // ---- 眨眼状态机 ----
    const float blink = BlinkAmountLocked(mood, now_ms);

    // ---- 眼睛几何（中间区域 y=11..51）----
    const int left_cx = 40, right_cx = 88;
    const int base_cy = (mood == Mood::Speaking) ? 28 : 31;
    int rx = 13, ry = 14;
    float look_tx = 0.0f, look_ty = 0.0f;   // 目标视线（归一化偏移，单位像素）
    float brow_target = 0.0f;                // 眉毛目标高度 0..1
    float eye_scale = 1.0f;                  // 眼睛整体缩放（呼吸/惊讶）

    switch (mood) {
        case Mood::Idle: {
            // 待机：随机扫视（伪随机哈希）+ 呼吸缩放，偶尔看向下方
            const uint32_t h = static_cast<uint32_t>(now_ms / 2600);
            const int seq = static_cast<int>((h * 2654435761u) >> 24) % 6;
            static const float kLook[6][2] = {
                {0, 0}, {4.5f, 0}, {-4.5f, 0}, {2.5f, -2.5f}, {-2.5f, 1.5f}, {0, 3.0f}};
            look_tx = kLook[seq][0];
            look_ty = kLook[seq][1];
            eye_scale = 1.0f + 0.04f * std::sin(now_ms / 900.0f);   // 呼吸
            brow_target = 0.35f;
            break;
        }
        case Mood::Listening: {
            // 监听：眼睛睁大、瞳孔居中放大、眉毛微扬
            rx = 14; ry = 15;
            look_tx = 0; look_ty = 0;
            eye_scale = 1.0f + 0.06f * std::sin(now_ms / 420.0f);   // 轻微脉动
            brow_target = 0.8f;
            break;
        }
        case Mood::Thinking: {
            // 思考：眼球上翻微偏，三颗点绕圈（不再只是静态轮流）
            look_tx = 1.5f; look_ty = -5.0f;
            brow_target = 0.55f;
            const float ang = now_ms / 220.0f;
            for (int i = 0; i < 3; ++i) {
                const float a = ang + i * 2.094f;   // 120° 相位差
                const int px = 64 + static_cast<int>(std::cos(a) * 12.0f);
                const int py = 46 + static_cast<int>(std::sin(a) * 4.0f);
                FillCircle(px, py, (i == 0) ? 2 : 1, true);
            }
            break;
        }
        case Mood::Speaking: {
            // 说话：瞳孔随语速轻摆 + 底部口型正弦波（振幅随时间起伏更自然）
            look_tx = std::sin(now_ms / 260.0f) * 2.2f;
            look_ty = std::sin(now_ms / 340.0f) * 1.2f;
            brow_target = 0.5f;
            for (int i = 0; i < 9; ++i) {
                const float phase = now_ms / 110.0f + i * 0.55f;
                const int amp = static_cast<int>((std::sin(phase) + 1.0f) * 2.6f) + 1;
                const int h = amp * 2 + 1;
                // 波形柱：底部对齐 y=51，向上生长
                FillRect(48 + i * 5, 51 - h, 3, h, true);
            }
            break;
        }
        case Mood::Tracking: {
            // 追踪搜索：连续扫视（正弦，比步进更顺滑）+ 眉毛微皱
            look_tx = std::sin(now_ms / 300.0f) * 6.5f;
            look_ty = std::sin(now_ms / 470.0f) * 1.5f;
            brow_target = 0.45f;
            break;
        }
        case Mood::Locked: {
            // 锁定：瞳孔平滑跟随目标位置 + 四角取景框 + 眉毛压低（专注）
            const TrackStatus st = PersonTrack::GetInstance().GetStatus();
            look_tx = ClampInt(static_cast<int>((st.cx - 0.5f) * 18.0f), -7, 7);
            look_ty = ClampInt(static_cast<int>((st.cy - 0.5f) * 11.0f), -5, 5);
            brow_target = 0.15f;
            const int x0 = 10, y0 = 13, x1 = 117, y1 = 50, arm = 9;
            DrawLine(x0, y0, x0 + arm, y0); DrawLine(x0, y0, x0, y0 + arm);
            DrawLine(x1, y0, x1 - arm, y0); DrawLine(x1, y0, x1, y0 + arm);
            DrawLine(x0, y1, x0 + arm, y1); DrawLine(x0, y1, x0, y1 - arm);
            DrawLine(x1, y1, x1 - arm, y1); DrawLine(x1, y1, x1, y1 - arm);
            break;
        }
        case Mood::Alert: {
            // 告警：瞪大 + 瞳孔缩小 + 水平震颤 + 边框/感叹号闪烁
            rx = 15; ry = 15;
            brow_target = 1.0f;
            const int shake = ((now_ms / 60) % 2) ? 1 : -1;
            look_tx = static_cast<float>(shake) * 1.2f;
            look_ty = 0;
            if ((now_ms % 600) < 320) {
                DrawRect(1, 11, kWidth - 2, 41, true);
                DrawRect(3, 13, kWidth - 6, 37, true);
                DrawText(61, 21, "!", true, 3);
            }
            break;
        }
    }

    // ---- 平滑插值：视线/眉毛向目标逼近（10Hz 渲染，系数 0.28 约 150ms 到位）----
    gaze_x_ += (look_tx - gaze_x_) * 0.28f;
    gaze_y_ += (look_ty - gaze_y_) * 0.28f;
    brow_lift_ += (brow_target - brow_lift_) * 0.18f;

    const int cy = base_cy;
    const int irx = static_cast<int>(std::lround(rx * eye_scale));
    const int iry = static_cast<int>(std::lround(ry * eye_scale));
    const int look_x = static_cast<int>(std::lround(gaze_x_));
    const int look_y = static_cast<int>(std::lround(gaze_y_));

    // ---- 眉毛（两段短弧，高度随 brow_lift_ 平滑变化）----
    const int brow_y = cy - iry - 4 - static_cast<int>(std::lround(brow_lift_ * 3.0f));
    for (int side = -1; side <= 1; side += 2) {
        const int bx = (side < 0) ? left_cx : right_cx;
        DrawLine(bx - 6 * side, brow_y + 2, bx, brow_y, true);
        DrawLine(bx, brow_y, bx + 6 * side, brow_y + 2, true);
    }

    // ---- 眼睛分层绘制 ----
    auto draw_eye = [&](int ecx) {
        // 1) 巩膜：抗锯齿白色椭圆
        FillEllipseAA(ecx, cy, irx, iry, true);
        // 2) 虹膜：抖动灰阶圆（半黑半白点阵，1bpp 也能看出"灰"层次）
        const int iris_r = static_cast<int>(std::lround(irx * 0.62f));
        static const uint8_t kBayer[4][4] = {
            { 0,  8,  2, 10}, {12,  4, 14,  6},
            { 3, 11,  1,  9}, {15,  7, 13,  5},
        };
        for (int dy = -iris_r; dy <= iris_r; ++dy) {
            for (int dx = -iris_r; dx <= iris_r; ++dx) {
                if (dx * dx + dy * dy > iris_r * iris_r) continue;
                // 中心 60% 区域保持亮（留给瞳孔），外圈做 50% 抖动灰
                const int d2 = dx * dx + dy * dy;
                const bool inner = d2 <= (iris_r * iris_r * 3) / 5;
                if (!inner && kBayer[(cy + dy) & 3][(ecx + dx) & 3] >= 8) {
                    SetPixel(ecx + dx, cy + dy, false);
                }
            }
        }
        DrawEllipseAA(ecx, cy, iris_r, iris_r, true);   // 虹膜外缘细线
        // 3) 瞳孔：黑色实心（覆盖巩膜）
        const int pr_base = (mood == Mood::Alert) ? 3 : (mood == Mood::Listening) ? 5 : 4;
        const int pr = static_cast<int>(std::lround(pr_base * eye_scale));
        for (int dy = -pr; dy <= pr; ++dy) {
            const int dx = static_cast<int>(std::sqrt(static_cast<float>(pr * pr - dy * dy)));
            for (int xx = -dx; xx <= dx; ++xx) {
                SetPixel(ecx + look_x + xx, cy + look_y + dy, false);
            }
        }
        // 4) 高光：左上小白点（视线移动时高光相对眼球固定，更像真实反光）
        SetPixel(ecx + look_x - 2, cy + look_y - 2, true);
        SetPixel(ecx + look_x - 3, cy + look_y - 2, true);
        SetPixel(ecx + look_x - 2, cy + look_y - 3, true);
        // 5) 眼睑：按 blink 曲线自上而下覆盖黑色，闭合时留一条弧线暗示睫毛
        if (blink > 0.01f) {
            const int lid = static_cast<int>(std::lround(blink * (iry + 2)));
            FillRect(ecx - irx - 1, cy - iry - 1, 2 * irx + 2, lid, false);
            if (blink > 0.6f) {
                // 接近全闭：画一条水平"眼线"
                FillRect(ecx - irx + 2, cy, 2 * irx - 4, 1, true);
            }
        }
    };

    draw_eye(left_cx);
    draw_eye(right_cx);

    // ---- 状态附加装饰 ----
    if (mood == Mood::Listening) {
        // 两侧声波弧线（提示正在拾音），随时间呼吸
        const int pulse = static_cast<int>((now_ms / 180) % 4);
        for (int i = 0; i < 3; ++i) {
            if (i > pulse) continue;
            const int off = i * 3;
            DrawLine(8 + off, 22 + i * 2, 8 + off, 40 - i * 2, true);
            DrawLine(119 - off, 22 + i * 2, 119 - off, 40 - i * 2, true);
        }
    }
    if (mood == Mood::Tracking) {
        // 扫视方向提示点（左/右小箭头），跟随视线方向
        const int dir = (gaze_x_ > 1.5f) ? 1 : (gaze_x_ < -1.5f) ? -1 : 0;
        if (dir != 0) {
            const int ax = (dir > 0) ? 118 : 10;
            DrawLine(ax, 31, ax - 3 * dir, 28, true);
            DrawLine(ax, 31, ax - 3 * dir, 34, true);
        }
    }
}

// ============================================================================
// 竖屏（逻辑画布 64×128）专用渲染
// ----------------------------------------------------------------------------
// 布局（贴合官方说明「顶部状态栏 + 中间对话区 + 长文字自动滚动 + 待机 Logo」）：
//   y=0..7     顶部状态栏：WiFi 信号柱 / 表情标签 / 电池图标
//   y=9        分隔线
//   y=11..117  中间区域：
//                 - 对话中（监听/思考/说话）且有文本 -> 对话区，长文本按时间水平滚动
//                 - 告警 -> 闪烁边框 + 感叹号
//                 - 其余 -> 待机 MOSS 眼睛 Logo + "MOSS 550W" 字样
//   y=118      分隔线
//   y=120..127 底部 IP 地址（截断为 10 字符内）
// 注意：5×7 字库只覆盖 ASCII，中文对话经 SetChatMessage 过滤后为空时自动回到 Logo，
//       避免出现乱码；所有坐标均为竖屏逻辑坐标，由 SetPixel 旋转映射到显存。
// ============================================================================
namespace {
const char* PortraitTag(int mood) {
    switch (mood) {
        case 0: return "IDLE";
        case 1: return "LIST";
        case 2: return "THINK";
        case 3: return "TALK";
        case 4: return "TRACK";
        case 5: return "LOCK";
        case 6: return "ALERT";
        default: return "";
    }
}
}  // namespace

void MossOledDisplay::RenderPortraitTopBarLocked() {
    // ---- 左侧：WiFi 信号柱（无 IP 时画斜杠表示离线）----
    const bool online = strcmp(ip_buf_, "NO IP") != 0;
    const int h[4] = {2, 4, 6, 8};
    for (int i = 0; i < 4; ++i) {
        if (online) {
            FillRect(2 + i * 3, 8 - h[i], 2, h[i], true);
        } else {
            // 离线：只画最低一盏空心柱
            DrawRect(2 + i * 3, 8 - h[i], 2, h[i], i == 0);
        }
    }
    // ---- 中间：表情标签（最多 5 字符，居中于信号柱与电池之间）----
    const char* tag = PortraitTag(last_mood_ < 0 ? 0 : last_mood_);
    const int tag_w = TextWidth(tag);
    int tag_x = 14 + (33 - tag_w) / 2;
    if (tag_x < 14) tag_x = 14;
    DrawText(tag_x, 1, tag, true);

    // ---- 右侧：电池图标 + 电量填充（14×8，位于 x=49..62）----
    const int batt = battery_percent_ < 0 ? -1 : ClampInt(battery_percent_, 0, 100);
    RenderIconBatteryLocked(48, 1, batt);
}

void MossOledDisplay::RenderPortraitEyesLocked(Mood mood, int64_t now_ms) {
    const float blink = BlinkAmountLocked(mood, now_ms);

    // 眼神与呼吸（资金复用横屏的平滑状态，坐标改为竖屏双眼中轴）
    float look_tx = 0.0f, look_ty = 0.0f;
    float eye_scale = 1.0f;
    switch (mood) {
        case Mood::Idle: {
            const uint32_t h = static_cast<uint32_t>(now_ms / 2600);
            const int seq = static_cast<int>((h * 2654435761u) >> 24) % 4;
            static const float kLook[4][2] = {{0, 0}, {3.0f, 0}, {-3.0f, 0}, {0, 2.0f}};
            look_tx = kLook[seq][0];
            look_ty = kLook[seq][1];
            eye_scale = 1.0f + 0.04f * std::sin(now_ms / 900.0f);
            break;
        }
        case Mood::Listening:
            eye_scale = 1.0f + 0.05f * std::sin(now_ms / 420.0f);
            break;
        case Mood::Thinking:
            look_tx = 1.0f; look_ty = -3.5f;
            break;
        case Mood::Speaking:
            look_tx = std::sin(now_ms / 260.0f) * 1.8f;
            look_ty = std::sin(now_ms / 340.0f) * 1.0f;
            break;
        case Mood::Tracking:
            look_tx = std::sin(now_ms / 300.0f) * 4.5f;
            look_ty = std::sin(now_ms / 470.0f) * 1.2f;
            break;
        case Mood::Locked: {
            const TrackStatus st = PersonTrack::GetInstance().GetStatus();
            look_tx = ClampInt(static_cast<int>((st.cx - 0.5f) * 12.0f), -5, 5);
            look_ty = ClampInt(static_cast<int>((st.cy - 0.5f) * 8.0f), -4, 4);
            break;
        }
        case Mood::Alert:
            look_tx = ((now_ms / 60) % 2) ? 1.0f : -1.0f;
            break;
    }
    gaze_x_ += (look_tx - gaze_x_) * 0.28f;
    gaze_y_ += (look_ty - gaze_y_) * 0.28f;

    const int cy = 58;
    const int cx_l = 21, cx_r = 43;
    const int rx = static_cast<int>(std::lround(10.0f * eye_scale));
    const int ry = static_cast<int>(std::lround(11.0f * eye_scale));
    const int look_x = static_cast<int>(std::lround(gaze_x_));
    const int look_y = static_cast<int>(std::lround(gaze_y_));

    auto draw_eye = [&](int ecx) {
        FillEllipseAA(ecx, cy, rx, ry, true);
        // 虹膜灰阶环 + 瞳孔
        const int iris_r = static_cast<int>(std::lround(rx * 0.62f));
        for (int dy = -iris_r; dy <= iris_r; ++dy) {
            for (int dx = -iris_r; dx <= iris_r; ++dx) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > iris_r * iris_r) continue;
                const bool inner = d2 <= (iris_r * iris_r * 3) / 5;
                if (!inner && (((cy + dy) >> 1) + ((ecx + dx) >> 1)) & 1) {
                    SetPixel(ecx + dx, cy + dy, false);
                }
            }
        }
        DrawEllipseAA(ecx, cy, iris_r, iris_r, true);
        const int pr = (mood == Mood::Alert) ? 2 : 3;
        FillCircle(ecx + look_x, cy + look_y, pr, false);
        SetPixel(ecx + look_x - 1, cy + look_y - 2, true);
        // 眼睑闭合
        if (blink > 0.01f) {
            const int lid = static_cast<int>(std::lround(blink * (ry + 1)));
            FillRect(ecx - rx - 1, cy - ry - 1, 2 * rx + 2, lid, false);
            if (blink > 0.6f) {
                FillRect(ecx - rx + 2, cy, 2 * rx - 4, 1, true);
            }
        }
    };
    draw_eye(cx_l);
    draw_eye(cx_r);

    // 眉毛：随情绪轻微起伏
    const int brow_y = cy - ry - 5;
    const int lift = (mood == Mood::Listening || mood == Mood::Alert) ? -2 : 0;
    DrawLine(cx_l - 5, brow_y + 1, cx_l + 4, brow_y + lift, true);
    DrawLine(cx_r - 4, brow_y + lift, cx_r + 5, brow_y + 1, true);
}

void MossOledDisplay::RenderPortraitChatLocked(int64_t now_ms) {
    // 状态标签居中在上方
    const char* tag = PortraitTag(last_mood_ < 0 ? 0 : last_mood_);
    const int tag_w = TextWidth(tag);
    DrawText((canvas_w_ - tag_w) / 2, 16, tag, true);

    // 对话文本：短文本居中，长文本水平往返滚动（两端各停 0.8s，约 25px/s）
    const int len = static_cast<int>(strlen(chat_text_));
    const int text_w = len * 6;
    int x = 3;
    if (text_w <= canvas_w_ - 6) {
        x = (canvas_w_ - text_w) / 2;
    } else {
        int64_t elapsed = now_ms - chat_timestamp_ms_;
        if (elapsed < 0) elapsed = 0;
        const int64_t move = elapsed > 800 ? (elapsed - 800) : 0;
        const int span = text_w - (canvas_w_ - 8);
        const int travel = static_cast<int>((move / 40) % (span * 2));
        const int pos = travel <= span ? travel : span * 2 - travel;
        x = 4 - pos;
    }
    DrawText(x, 52, chat_text_, true);

    // 说话状态：下方画动态声波柱
    if (last_mood_ == static_cast<int>(Mood::Speaking)) {
        for (int i = 0; i < 7; ++i) {
            const float phase = now_ms / 110.0f + i * 0.6f;
            const int h = static_cast<int>((std::sin(phase) + 1.0f) * 4.0f) + 2;
            FillRect(13 + i * 6, 100 - h, 3, h, true);
        }
    } else {
        // 非说话时在底部放一条细进度线，暗示可滚动对话
        DrawLine(8, 104, canvas_w_ - 9, 104, true);
    }
}

void MossOledDisplay::RenderPortraitLogoLocked(int64_t now_ms) {
    if (last_mood_ == static_cast<int>(Mood::Alert)) {
        // 告警：闪烁边框 + 大号感叹号 + 缩小眼睛
        RenderPortraitEyesLocked(Mood::Alert, now_ms);
        if ((now_ms % 600) < 320) {
            DrawRect(0, 11, canvas_w_, canvas_h_ - 22, true);
            DrawText(27, 96, "!", true, 3);
        }
        return;
    }
    RenderPortraitEyesLocked(static_cast<Mood>(last_mood_ < 0 ? 0 : last_mood_), now_ms);
    // 待机 Logo：MOSS 双行字样（2 倍字高 + 小号 550W）
    const int moss_w = TextWidth("MOSS", 2);
    DrawText((canvas_w_ - moss_w) / 2, 86, "MOSS", true, 2);
    const int w_w = TextWidth("550W", 1);
    DrawText((canvas_w_ - w_w) / 2, 106, "550W", true, 1);
}

void MossOledDisplay::RenderPortraitLocked(Mood mood, int64_t now_ms) {
    RenderPortraitTopBarLocked();
    DrawLine(0, 9, canvas_w_ - 1, 9, true);
    DrawLine(0, 118, canvas_w_ - 1, 118, true);

    const bool chatting = (mood == Mood::Listening || mood == Mood::Speaking ||
                           mood == Mood::Thinking);
    if (chatting && chat_text_[0] != '\0') {
        RenderPortraitChatLocked(now_ms);
    } else {
        RenderPortraitLogoLocked(now_ms);
    }

    // 底部 IP（最多 10 字符，超出截断）
    char ip_show[20];
    strncpy(ip_show, ip_buf_, sizeof(ip_show) - 1);
    ip_show[sizeof(ip_show) - 1] = '\0';
    if (strlen(ip_show) > 10) ip_show[10] = '\0';
    DrawText(1, 121, ip_show, true);
}

// ============================================================================
// 整帧渲染 & 输出
// ============================================================================
void MossOledDisplay::RenderLocked() {
    const int64_t now_ms = esp_timer_get_time() / 1000;
    const Mood mood = static_cast<Mood>(last_mood_ < 0 ? 0 : last_mood_);

    // 仅在需要时整屏重绘：动画/时间/状态每帧变化时重绘成本极低（128x64 位图）
    Clear();
    if (display_logic::IsPortrait(orientation_)) {
        RenderPortraitLocked(mood, now_ms);
    } else {
        RenderInfoLocked(now_ms);
        RenderEyesLocked(mood, now_ms);
    }
    dirty_ = true;   // 动画每帧都要比较帧缓冲，由 FlushLocked 判断是否真的变化
}

void MossOledDisplay::FlushLocked() {
    if (!has_last_fb_ || memcmp(fb_, last_fb_, sizeof(fb_)) != 0) {
        // SSD1306 整屏：x 0..127，y 0..63，一次 1024 字节页显存
        esp_err_t err = esp_lcd_panel_draw_bitmap(panel_, 0, 0, kWidth, kHeight, fb_);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "OLED flush failed: 0x%x", err);
        } else {
            memcpy(last_fb_, fb_, sizeof(fb_));
            has_last_fb_ = true;
        }
    }
}
