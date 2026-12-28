// ============================================================================
// 文件：moss_oled_display.h
// 模块：MOSS 550W 专属 SSD1306 128x64 OLED 界面
// 职责：不依赖 LVGL，直接操作 SSD1306 显存（1024 字节页格式）实现：
//       1) 待机 MOSS 眼睛动画（眨眼/扫视）+ 时间/温度/电量/IP 信息栏；
//       2) 监听 / 思考 / 说话 / 追踪 / 锁定 / 告警 状态切换不同表情；
//       3) 无操作 30 秒自动熄屏，任何状态变化/通知/按键事件自动点亮。
// 依据：esp_lcd_panel_ssd1306（draw_bitmap 整屏 0,0,128,64 发送 1024 字节页显存）。
// 依赖：display/display.h、application.h、board.h、person_track.h、esp_netif.h。
// 注意：所有公开虚函数与 100ms 渲染定时器都在 mutex_ 保护下访问状态；
//       只有像素变化时才通过 I2C 刷新，静止画面（如常亮信息栏）不占用总线。
// ============================================================================
#ifndef MOSS_OLED_DISPLAY_H
#define MOSS_OLED_DISPLAY_H

#include "display/display.h"

#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_timer.h>

#include <mutex>
#include <string>

class MossOledDisplay : public Display {
public:
    MossOledDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                    int width, int height, bool mirror_x, bool mirror_y);
    ~MossOledDisplay() override;

    // ---- Display 虚接口 ----
    void SetupUI() override;
    void SetStatus(const char* status) override;
    void ShowNotification(const char* notification, int duration_ms = 3000) override;
    void ShowNotification(const std::string& notification, int duration_ms = 3000) override;
    bool SetEmotion(const char* emotion) override;
    void SetChatMessage(const char* role, const char* content) override;
    void ClearChatMessages() override;
    void SetTheme(Theme* theme) override;
    void UpdateStatusBar(bool update_all = false) override;
    void SetPowerSaveMode(bool on) override;
    bool IsMonochrome() const override { return true; }

    // ---- 运行时屏幕设置（后台 /api/display 调用，NVS 持久化）----
    // 返回当前活跃实例；OLED 初始化失败（NoDisplay）时为 nullptr
    static MossOledDisplay* GetActive();

    // 方向（官方四档）：0 竖屏 / 1 横屏 / 2 竖屏翻转 180° / 3 横屏翻转 180°
    // 见 net_config_logic.h 的 display_logic
    int GetOrientation() const;
    void SetOrientation(int mode);      // 立即写 SSD1306 并保存 NVS

    // 无操作熄屏秒数：0=常亮；5..3600 有效；默认 30
    int GetIdleTimeoutSec() const;
    void SetIdleTimeoutSec(int sec);    // 立即生效并保存 NVS，同时唤醒一次屏幕

    bool IsScreenOn() const;

    // ---- 屏幕 + 灯光总开关（由 DeviceSwitches 调用，持久化也在那边）----
    // 关闭后强制熄屏并停止渲染；重新打开后自动唤醒并整屏重绘。
    void SetMasterEnabled(bool enabled);
    bool IsMasterEnabled() const;

private:
    // Display 基类要求：外部若用 DisplayLockGuard 也会走这里
    bool Lock(int timeout_ms = 0) override;
    void Unlock() override;

    // ---- 渲染状态 ----
    enum class Mood : uint8_t {
        Idle = 0,      // 待机：MOSS 眼睛动画
        Listening,     // 监听：睁大眼、瞳孔居中
        Thinking,      // 思考/联网/启动：眼睛向上看 + 转圈点
        Speaking,      // 说话：眼睛 + 声波口型
        Tracking,      // 追踪搜索中：眼睛左右扫视
        Locked,        // 锁定目标：瞳孔跟随目标位置 + 取景框
        Alert,         // 告警：宽眼 + 闪烁 !
    };

    static void TimerCallback(void* arg);
    void OnTimer();
    void TouchLocked(const char* reason);   // 记录活动、请求点亮（调用前须持 mutex_）
    int last_mood_ = -1;
    void UpdateInfoLocked(bool force);      // 刷新时间/温度/电量/IP 缓存
    Mood ComputeMoodLocked(bool& state_changed);
    float BlinkAmountLocked(Mood mood, int64_t now_ms); // 眨眼状态机（横/竖屏共用）
    void RenderLocked();
    void RenderInfoLocked(int64_t now_ms);
    void RenderEyesLocked(Mood mood, int64_t now_ms);
    // ---- 竖屏（64×128 逻辑画布）专用渲染 ----
    void RenderPortraitLocked(Mood mood, int64_t now_ms);
    void RenderPortraitTopBarLocked();
    void RenderPortraitEyesLocked(Mood mood, int64_t now_ms);
    void RenderPortraitChatLocked(int64_t now_ms);
    void RenderPortraitLogoLocked(int64_t now_ms);
    void RenderIconBatteryLocked(int x, int y, int percent);
    void FlushLocked();

    // ---- 屏幕设置（调用前须持 mutex_）----
    void LoadSettingsLocked();
    void SaveSettingsLocked();
    void ApplyOrientationLocked();

    // ---- 帧缓冲与绘图原语（1bpp，SSD1306 页格式：fb[page][x]，bit0=顶部行）----
    void Clear();
    void SetPixel(int x, int y, bool on = true);
    void FillRect(int x, int y, int w, int h, bool on = true);
    void DrawRect(int x, int y, int w, int h, bool on = true);
    void DrawCircle(int cx, int cy, int r, bool on = true);
    void FillCircle(int cx, int cy, int r, bool on = true);
    void DrawLine(int x0, int y0, int x1, int y1, bool on = true);
    // 抗锯齿椭圆/圆（Bayer 4x4 抖动逼近灰阶，1bpp 屏也能做出柔和边缘）
    void FillEllipseAA(int cx, int cy, int rx, int ry, bool on = true);
    void DrawEllipseAA(int cx, int cy, int rx, int ry, bool on = true);
    bool PixelAA(int x, int y, float coverage, bool on);
    // 5x7 ASCII 字体（支持 0-9 A-Z : . - % ! / 空格；小写自动转大写）
    void DrawChar(int x, int y, char c, bool on = true, int scale = 1);
    int  DrawText(int x, int y, const char* text, bool on = true, int scale = 1);
    static int TextWidth(const char* text, int scale = 1);

    // ---- 硬件 ----
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    esp_timer_handle_t timer_ = nullptr;

    // ---- 并发 ----
    mutable std::mutex mutex_;

    // ---- 状态 ----
    bool initialized_ = false;
    bool screen_on_ = true;
    bool wake_requested_ = true;
    bool power_save_ = false;
    bool master_enabled_ = true;     // 屏幕+灯光总开关中的屏幕使能位
    bool dirty_ = true;
    int64_t last_activity_ms_ = 0;
    int last_state_ = -1;
    bool last_tracking_ = false;
    bool last_has_target_ = false;
    bool last_alert_ = false;
    std::string emotion_;
    // 对话区文本（仅保留 ASCII 可显示字符；竖屏长文本按时间水平滚动）
    char chat_text_[192] = "";
    int64_t chat_timestamp_ms_ = 0;
    // 逻辑画布尺寸：横屏 128×64，竖屏 64×128（SetPixel 负责软件旋转映射到显存）
    int canvas_w_ = 128;
    int canvas_h_ = 64;

    // ---- 表情动画平滑状态（跨帧插值，让眼睛/瞳孔运动更自然）----
    float gaze_x_ = 0.0f;   // 当前瞳孔偏移 X（像素，平滑后）
    float gaze_y_ = 0.0f;   // 当前瞳孔偏移 Y
    float brow_lift_ = 0.0f;// 眉毛高度 0..1（平滑后）
    int64_t next_blink_ms_ = 0;   // 下次眨眼时间（随机化，避免机械感）
    int64_t blink_start_ms_ = 0;  // 本次眨眼起始时间
    int blink_countdown_ = 0;     // 连续眨眼剩余次数（偶尔双眨）

    // ---- 屏幕设置（NVS: moss_disp）----
    int orientation_ = 0;        // 0 正常 / 1 180° / 2 左右镜像 / 3 上下镜像
    int idle_timeout_sec_ = 30;  // 0 = 常亮不熄屏

    // ---- 信息缓存 ----
    int64_t next_info_ms_ = 0;
    int64_t next_time_ms_ = 0;
    int battery_percent_ = -1;
    bool battery_charging_ = false;
    float temperature_c_ = 0.0f;
    bool temperature_valid_ = false;
    char time_buf_[8] = "--:--";
    char ip_buf_[20] = "NO IP";

    // ---- 帧缓冲 ----
    uint8_t fb_[8][128] = {};
    uint8_t last_fb_[8][128] = {};
    bool has_last_fb_ = false;
};

#endif  // MOSS_OLED_DISPLAY_H
