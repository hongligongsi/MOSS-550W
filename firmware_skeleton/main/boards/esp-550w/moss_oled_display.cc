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
constexpr const char* kKeyIdleSec = "idle_sec";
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
    nvs_handle_t handle;
    if (nvs_open(kDisplayNvsNs, NVS_READONLY, &handle) != ESP_OK) return;
    uint8_t mode = 0;
    if (nvs_get_u8(handle, kKeyOrient, &mode) == ESP_OK &&
        display_logic::IsValidOrientation(static_cast<int>(mode))) {
        orientation_ = static_cast<int>(mode);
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
    if (err == ESP_OK) err = nvs_set_i32(handle, kKeyIdleSec, idle_timeout_sec_);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) ESP_LOGW(TAG, "display nvs save failed: %s", esp_err_to_name(err));
}

void MossOledDisplay::ApplyOrientationLocked() {
    if (panel_ == nullptr) return;
    bool mx = false, my = false;
    display_logic::OrientationToMirror(orientation_, mx, my);
    esp_lcd_panel_mirror(panel_, mx, my);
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
    return screen_on_;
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
    (void)role; (void)content;
    std::lock_guard<std::mutex> lock(mutex_);
    TouchLocked("chat");
    dirty_ = true;
}

void MossOledDisplay::ClearChatMessages() {
    std::lock_guard<std::mutex> lock(mutex_);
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
    if (x < 0 || x >= kWidth || y < 0 || y >= kHeight) return;
    const uint8_t mask = static_cast<uint8_t>(1u << (y & 7));
    if (on) fb_[y >> 3][x] |= mask;
    else    fb_[y >> 3][x] &= static_cast<uint8_t>(~mask);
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
// MOSS 眼睛与表情
// ============================================================================
void MossOledDisplay::RenderEyesLocked(Mood mood, int64_t now_ms) {
    // 眼睛中心与基础半径（中间区域 y=11..51，中线约 31）
    const int left_cx = 42, right_cx = 86;
    const int cy = (mood == Mood::Speaking) ? 28 : 31;
    int r = 12;
    int look_x = 0, look_y = 0;

    // 眨眼：每 3.6 秒眨一次，持续 120ms（告警/思考除外）
    bool blinking = false;
    if (mood == Mood::Idle || mood == Mood::Listening ||
        mood == Mood::Tracking || mood == Mood::Locked || mood == Mood::Speaking) {
        blinking = (now_ms % 3600) < 120;
    }

    switch (mood) {
        case Mood::Idle: {
            // 待机：每 1.8 秒轻微扫视（左/中/右/上/下），配合眨眼
            static const int kLook[5][2] = {{0, 0}, {4, 0}, {-4, 0}, {2, -2}, {-2, 1}};
            const int idx = static_cast<int>((now_ms / 1800) % 5);
            look_x = kLook[idx][0];
            look_y = kLook[idx][1];
            break;
        }
        case Mood::Listening: {
            // 监听：眼睛睁大、瞳孔居中，环轻微呼吸
            r = 13;
            look_x = 0; look_y = 0;
            if ((now_ms % 900) < 450) r = 14;
            break;
        }
        case Mood::Thinking: {
            // 思考：眼睛往上看，底部三个点轮流点亮
            look_x = 0; look_y = -4;
            const int phase = static_cast<int>((now_ms / 180) % 3);
            for (int i = 0; i < 3; ++i) {
                FillCircle(56 + i * 8, 46, (i == phase) ? 2 : 1, true);
            }
            break;
        }
        case Mood::Speaking: {
            // 说话：瞳孔居中 + 底部声波口型（7 根柱子随正弦起伏）
            look_x = 0; look_y = 0;
            for (int i = 0; i < 7; ++i) {
                const int amp = static_cast<int>(
                    (std::sin(now_ms / 90.0f + i * 0.9f) + 1.0f) * 2.0f) + 1;
                FillRect(55 + i * 6, 48 - (amp - 1), 4, amp + 1, true);
            }
            break;
        }
        case Mood::Tracking: {
            // 追踪搜索：眼睛左右持续扫视
            look_x = static_cast<int>(std::sin(now_ms / 260.0) * 5.0f);
            look_y = 0;
            break;
        }
        case Mood::Locked: {
            // 锁定：瞳孔按目标在画面中的位置偏移 + 四角取景框
            const TrackStatus st = PersonTrack::GetInstance().GetStatus();
            look_x = ClampInt(static_cast<int>((st.cx - 0.5f) * 16.0f), -6, 6);
            look_y = ClampInt(static_cast<int>((st.cy - 0.5f) * 10.0f), -4, 4);
            // 取景框四角（8px 角线）
            const int x0 = 12, y0 = 14, x1 = 115, y1 = 49, arm = 8;
            DrawLine(x0, y0, x0 + arm, y0); DrawLine(x0, y0, x0, y0 + arm);
            DrawLine(x1, y0, x1 - arm, y0); DrawLine(x1, y0, x1, y0 + arm);
            DrawLine(x0, y1, x0 + arm, y1); DrawLine(x0, y1, x0, y1 - arm);
            DrawLine(x1, y1, x1 - arm, y1); DrawLine(x1, y1, x1, y1 - arm);
            break;
        }
        case Mood::Alert: {
            // 告警：眼睛睁到最大、瞳孔缩小，中间闪烁感叹号 + 边框闪烁
            r = 13;
            look_x = 0; look_y = 0;
            if ((now_ms % 600) < 300) {
                DrawRect(1, 11, kWidth - 2, 40, true);
                DrawText(62, 23, "!", true, 2);
            }
            break;
        }
    }

    auto draw_eye = [&](int cx) {
        if (blinking) {
            FillRect(cx - r + 2, cy, 2 * r - 4, 2, true);
            return;
        }
        DrawCircle(cx, cy, r, true);
        DrawCircle(cx, cy, r - 2, true);
        const int pr = (mood == Mood::Alert) ? 3 : 4;
        FillCircle(cx + look_x, cy + look_y, pr, true);
        // 高光：瞳孔左上一点反白，让眼睛更有神
        SetPixel(cx + look_x - 2, cy + look_y - 2, false);
    };

    draw_eye(left_cx);
    draw_eye(right_cx);

    if (mood == Mood::Listening) {
        // 两侧声波弧线（提示正在拾音）
        const int pulse = static_cast<int>((now_ms / 200) % 3);
        for (int i = 0; i < 3; ++i) {
            if (i > pulse) continue;
            DrawLine(8 + i * 3, 24 + i * 2, 8 + i * 3, 38 - i * 2, true);
            DrawLine(119 - i * 3, 24 + i * 2, 119 - i * 3, 38 - i * 2, true);
        }
    }
}

// ============================================================================
// 整帧渲染 & 输出
// ============================================================================
void MossOledDisplay::RenderLocked() {
    const int64_t now_ms = esp_timer_get_time() / 1000;
    const Mood mood = static_cast<Mood>(last_mood_ < 0 ? 0 : last_mood_);

    // 仅在需要时整屏重绘：动画/时间/状态每帧变化时重绘成本极低（128x64 位图）
    Clear();
    RenderInfoLocked(now_ms);
    RenderEyesLocked(mood, now_ms);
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
