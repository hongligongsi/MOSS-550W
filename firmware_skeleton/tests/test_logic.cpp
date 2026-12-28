// ============================================================================
// 文件：tests/test_logic.cpp
// 模块：板型纯逻辑主机单元测试（不依赖 ESP-IDF，g++ 直接编译）
// 覆盖：OTA 镜像头解析/版本比较/大小校验、摄像头参数钳位与解析、
//       电机角度换算/拍间隔/预设角度归一化、局域网 IP 判定、板级配置校验。
// 运行：见 tests/run_host_tests.ps1 或 CI 中 g++ 命令。
// ============================================================================
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "../main/boards/esp-550w/ota_logic.h"
#include "../main/boards/esp-550w/camera_limits.h"
#include "../main/boards/esp-550w/motor_logic.h"
#include "../main/boards/esp-550w/net_lan.h"
#include "../main/boards/esp-550w/config_validate.h"
#include "../main/boards/esp-550w/mcp_logic.h"
#include "../main/boards/esp-550w/net_config_logic.h"
#include "../main/boards/esp-550w/skyeye_presets.h"
#include "../main/boards/esp-550w/face_follow_logic.h"
#include "../main/boards/esp-550w/mcp_tools/mcp_error.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " #cond "\n"; \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

// 构造一个最小合法镜像头（0xE9 + app_desc 魔数 + 字段）
std::vector<uint8_t> MakeImage(const std::string& project, const std::string& version) {
    std::vector<uint8_t> img(ota_logic::kMinImageSize, 0);
    img[0] = ota_logic::kImageMagic;
    const uint32_t magic = ota_logic::kAppDescMagic;
    std::memcpy(img.data() + ota_logic::kAppDescOffset, &magic, sizeof(magic));
    uint8_t* desc = img.data() + ota_logic::kAppDescOffset;
    std::memcpy(desc + 16, version.data(), std::min(version.size(), size_t(31)));
    std::memcpy(desc + 48, project.data(), std::min(project.size(), size_t(31)));
    std::memcpy(desc + 80, "12:34:56", 8);
    std::memcpy(desc + 96, "Dec 16 2026", 11);
    std::memcpy(desc + 112, "v6.1.1", 6);
    return img;
}

void TestOtaLogic() {
    const auto img = MakeImage("MOSS-550W", "3.1.0");
    const auto info = ota_logic::ParseImageHeader(img.data(), img.size());
    CHECK(info.valid);
    CHECK(info.project_name == "MOSS-550W");
    CHECK(info.version == "3.1.0");
    CHECK(info.date == "Dec 16 2026");
    CHECK(info.idf_version == "v6.1.1");

    // 非 0xE9 开头
    auto bad1 = img;
    bad1[0] = 0x00;
    CHECK(!ota_logic::ParseImageHeader(bad1.data(), bad1.size()).valid);

    // app_desc 魔数错误
    auto bad2 = img;
    bad2[ota_logic::kAppDescOffset] = 0x00;
    CHECK(!ota_logic::ParseImageHeader(bad2.data(), bad2.size()).valid);

    // 长度不足
    CHECK(!ota_logic::ParseImageHeader(img.data(), 64).valid);
    CHECK(!ota_logic::ParseImageHeader(nullptr, 0).valid);

    // 版本比较
    CHECK(ota_logic::CompareVersions("3.1.0", "3.0.0") > 0);
    CHECK(ota_logic::CompareVersions("3.0.0", "3.0.0") == 0);
    CHECK(ota_logic::CompareVersions("2.9.9", "3.0.0") < 0);
    CHECK(ota_logic::CompareVersions("3.0", "3.0.0") == 0);
    CHECK(ota_logic::CompareVersions("3.0.10", "3.0.2") > 0);
    CHECK(ota_logic::CompareVersions("3.0.0-replica", "3.0.0") == 0);

    // 大小校验
    CHECK(ota_logic::SizeFits(1024 * 1024, 2 * 1024 * 1024));
    CHECK(!ota_logic::SizeFits(100, 1024 * 1024));            // 太短
    CHECK(!ota_logic::SizeFits(3 * 1024 * 1024, 2 * 1024 * 1024)); // 超分区
}

void TestCameraLimits() {
    camera_limits::Settings s;
    s.resolution = 99;
    s.fps = 100;
    s.quality = 0;
    const auto c = camera_limits::Clamp(s);
    CHECK(c.resolution == 3);
    CHECK(c.fps == camera_limits::kMaxFps);
    CHECK(c.quality == camera_limits::kMinQuality);

    int r = -1;
    CHECK(camera_limits::ParseResolutionName("VGA", r) && r == 1);
    CHECK(camera_limits::ParseResolutionName("hd", r) && r == 3);
    CHECK(camera_limits::ParseResolutionName("720p", r) && r == 3);
    CHECK(!camera_limits::ParseResolutionName("4k", r));

    CHECK(camera_limits::FpsToIntervalMs(10) == 100);
    CHECK(camera_limits::FpsToIntervalMs(0) == 1000 / camera_limits::kMinFps);
    CHECK(std::string(camera_limits::ResolutionName(1)) == "vga");
    CHECK(camera_limits::ResolutionWidth(1) == 640);
    CHECK(camera_limits::ResolutionHeight(1) == 480);
}

void TestMotorLogic() {
    CHECK(motor_logic::AngleToSteps(360) == 4096);
    CHECK(motor_logic::AngleToSteps(90) == 1024);
    CHECK(motor_logic::AngleToSteps(0) == motor_logic::AngleToSteps(1));
    CHECK(motor_logic::AngleToSteps(999) == 4096);

    CHECK(motor_logic::StepIntervalUs(0) == motor_logic::StepIntervalUs(1));
    CHECK(motor_logic::StepIntervalUs(999) == motor_logic::StepIntervalUs(15));
    CHECK(motor_logic::StepIntervalUs(5) >= 100 &&
          motor_logic::StepIntervalUs(5) <= 100000);

    CHECK(motor_logic::StepsToAngle(1024, 1) > 89.9f);
    CHECK(motor_logic::StepsToAngle(1024, -1) < -89.9f);

    CHECK(motor_logic::NormalizeDeltaDegrees(350.0f, 10.0f) == 20);
    CHECK(motor_logic::NormalizeDeltaDegrees(10.0f, 350.0f) == -20);
    CHECK(motor_logic::NormalizeDeltaDegrees(0.0f, 180.0f) == 180);
    CHECK(motor_logic::NormalizeDeltaDegrees(0.0f, 0.2f) == 0);
}

void TestNetLan() {
    CHECK(net_lan::IsPrivateIpv4Text("192.168.31.65"));
    CHECK(net_lan::IsPrivateIpv4Text("10.0.0.1"));
    CHECK(net_lan::IsPrivateIpv4Text("172.16.0.1"));
    CHECK(net_lan::IsPrivateIpv4Text("172.31.255.254"));
    CHECK(net_lan::IsPrivateIpv4Text("127.0.0.1"));
    CHECK(!net_lan::IsPrivateIpv4Text("172.32.0.1"));
    CHECK(!net_lan::IsPrivateIpv4Text("8.8.8.8"));
    CHECK(!net_lan::IsPrivateIpv4Text("999.1.1.1"));
    CHECK(!net_lan::IsPrivateIpv4Text("abc"));
    CHECK(!net_lan::IsPrivateIpv4Text("192.168.1"));
    // IPv6 / 双栈：映射地址、链路本地、唯一本地、回环、公网
    CHECK(net_lan::IsPrivateIpText("192.168.31.75"));
    CHECK(net_lan::IsPrivateIpText("::1"));
    CHECK(net_lan::IsPrivateIpText("fe80::1"));
    CHECK(net_lan::IsPrivateIpText("febf::1"));
    CHECK(net_lan::IsPrivateIpText("fc00::1"));
    CHECK(net_lan::IsPrivateIpText("fd12:3456::1"));
    CHECK(net_lan::IsPrivateIpText("::ffff:192.168.31.75"));
    CHECK(net_lan::IsPrivateIpText("::FFFF:10.0.0.1"));
    CHECK(!net_lan::IsPrivateIpText("::ffff:8.8.8.8"));
    CHECK(!net_lan::IsPrivateIpText("2001:db8::1"));
    CHECK(!net_lan::IsPrivateIpText("fec0::1"));   // fec0 已弃用站点本地，不放行
    CHECK(!net_lan::IsPrivateIpText(":1"));
    CHECK(net_lan::FirstHextet("::1") == 0);
    CHECK(net_lan::FirstHextet("FE80::1") == 0xFE80);
    CHECK(net_lan::FirstHextet("zzz") == -1);
}

void TestConfigValidate() {
    config_validate::Pins p;
    p.i2c_scl = 1; p.i2c_sda = 2;
    p.hc595_ds = 5; p.hc595_shcp = 3; p.hc595_stcp = 4;
    p.ws_main = 48; p.ws_sub = 7; p.vbat = 8;
    config_validate::Limits lim;
    lim.ws_main_count = 4;
    lim.ws_sub_count = 2;

    std::string err;
    CHECK(config_validate::Validate(p, lim, err));

    auto dup = p;
    dup.vbat = 1;  // 与 SCL 冲突
    CHECK(!config_validate::Validate(dup, lim, err));
    CHECK(!err.empty());

    auto bad = p;
    bad.ws_sub = 99;
    CHECK(!config_validate::Validate(bad, lim, err));

    auto over = lim;
    over.ws_main_count = 7;
    CHECK(!config_validate::Validate(p, over, err));

    auto zero = lim;
    zero.ws_sub_count = 0;
    CHECK(!config_validate::Validate(p, zero, err));
}

void TestMcpLogic() {
    using namespace mcp_logic;

    // 文本归一化与确认词
    CHECK(Trim("  mo si \t\r\n") == "mo si");
    CHECK(Trim("") == "");
    CHECK(Trim("   ") == "");
    CHECK(IsConfirmed("确认"));
    CHECK(IsConfirmed("  确认 "));
    CHECK(!IsConfirmed("确定"));
    CHECK(!IsConfirmed(""));

    // 角度 / 转速 / 方向 / 预设名 / 唤醒灵敏度 / 追踪参数
    CHECK(IsValidAngle(1));
    CHECK(IsValidAngle(360));
    CHECK(!IsValidAngle(0));
    CHECK(!IsValidAngle(361));
    CHECK(IsValidRpm(0));
    CHECK(IsValidRpm(15));
    CHECK(!IsValidRpm(-1));
    CHECK(!IsValidRpm(16));
    CHECK(NormalizeDirection(-5) == -1);
    CHECK(NormalizeDirection(0) == 1);
    CHECK(NormalizeDirection(9) == 1);
    CHECK(IsValidPresetName("home"));
    CHECK(IsValidPresetName("  左转90  "));
    CHECK(!IsValidPresetName(""));
    CHECK(!IsValidPresetName("   "));
    CHECK(!IsValidPresetName("1234567890123456"));  // 16 字节超限
    CHECK(!IsValidPresetName("bad\nname"));
    CHECK(IsValidWakeThreshold(1));
    CHECK(IsValidWakeThreshold(99));
    CHECK(!IsValidWakeThreshold(0));
    CHECK(!IsValidWakeThreshold(100));
    CHECK(IsValidTrackAction(0));
    CHECK(IsValidTrackAction(1));
    CHECK(!IsValidTrackAction(2));
    CHECK(IsValidKpX10(1));
    CHECK(IsValidKpX10(200));
    CHECK(!IsValidKpX10(0));
    CHECK(!IsValidKpX10(201));
    CHECK(HasControlChars("a\tb"));
    CHECK(!HasControlChars("normal"));

    // 高频调用冷却器
    Cooldown cd(300);
    CHECK(cd.RemainingMs(0) == 0);
    CHECK(cd.TryAcquire(1000));
    CHECK(!cd.TryAcquire(1100));
    CHECK(cd.RemainingMs(1100) == 200);
    CHECK(cd.RemainingMs(1300) == 0);
    CHECK(cd.TryAcquire(1300));
    cd.Reset();
    CHECK(cd.TryAcquire(1301));
    Cooldown cd0(0);
    CHECK(cd0.TryAcquire(1));
    CHECK(cd0.TryAcquire(1));

    // 统一错误码格式与引导
    const std::string basic = mcp_err::Format(mcp_err::kInvalidParam, "参数错误");
    CHECK(basic == "[E_INVALID_PARAM] 参数错误");
    const std::string hinted = mcp_err::WithHint(mcp_err::kMotorBusy, "电机正忙", "稍后再试");
    CHECK(hinted.find("[E_MOTOR_BUSY]") == 0);
    CHECK(hinted.find("建议：稍后再试") != std::string::npos);
    CHECK(std::string(mcp_err::DefaultHint(mcp_err::kAuthFailed)).find("口令") != std::string::npos);
    CHECK(std::string(mcp_err::DefaultHint(mcp_err::kNotFound)).find("预设") != std::string::npos);
}

void TestNetConfigLogic() {
    // 时区 / NTP
    CHECK(time_logic::IsValidTzOffset(-720));
    CHECK(time_logic::IsValidTzOffset(840));
    CHECK(time_logic::IsValidTzOffset(480));
    CHECK(!time_logic::IsValidTzOffset(-721));
    CHECK(!time_logic::IsValidTzOffset(841));
    CHECK(time_logic::BuildPosixTz(480) == "UTC-8");
    CHECK(time_logic::BuildPosixTz(-300) == "UTC+5");
    CHECK(time_logic::BuildPosixTz(330) == "UTC-5:30");
    CHECK(time_logic::BuildPosixTz(0) == "UTC0");
    CHECK(time_logic::IsValidNtpServer("ntp.aliyun.com"));
    CHECK(time_logic::IsValidNtpServer("192.168.1.1"));
    CHECK(!time_logic::IsValidNtpServer(""));
    CHECK(!time_logic::IsValidNtpServer("bad host"));
    CHECK(!time_logic::IsValidNtpServer("http://ntp.aliyun.com"));
    CHECK(!time_logic::IsValidNtpServer("-bad"));
    CHECK(!time_logic::IsValidNtpServer(std::string(64, 'a')));

    // OLED 四档方向：0 竖屏 / 1 横屏 / 2 竖屏翻转 180° / 3 横屏翻转 180°
    CHECK(display_logic::kDefaultOrientation == display_logic::kOrientLandscape);
    CHECK(display_logic::IsValidOrientation(0));
    CHECK(display_logic::IsValidOrientation(1));
    CHECK(display_logic::IsValidOrientation(2));
    CHECK(display_logic::IsValidOrientation(3));
    CHECK(!display_logic::IsValidOrientation(-1));
    CHECK(!display_logic::IsValidOrientation(4));
    CHECK(display_logic::IsPortrait(display_logic::kOrientPortrait));
    CHECK(display_logic::IsPortrait(display_logic::kOrientPortraitFlip));
    CHECK(!display_logic::IsPortrait(display_logic::kOrientLandscape));
    CHECK(!display_logic::IsPortrait(display_logic::kOrientLandscapeFlip));
    CHECK(std::string(display_logic::OrientationLabel(0)) == "竖屏");
    CHECK(std::string(display_logic::OrientationLabel(1)) == "横屏");
    CHECK(std::string(display_logic::OrientationLabel(3)) == "横屏翻转 180°");
    CHECK(std::string(display_logic::OrientationName(2)) == "portrait_flip");
    CHECK(display_logic::IsValidIdleTimeout(0));
    CHECK(display_logic::IsValidIdleTimeout(5));
    CHECK(display_logic::IsValidIdleTimeout(3600));
    CHECK(!display_logic::IsValidIdleTimeout(4));
    CHECK(!display_logic::IsValidIdleTimeout(3601));
    bool mx = true, my = true;
    // 竖屏两档由软件旋转完成，硬件镜像必须保持关闭
    display_logic::OrientationToMirror(0, mx, my);
    CHECK(!mx && !my);
    display_logic::OrientationToMirror(1, mx, my);
    CHECK(!mx && !my);
    display_logic::OrientationToMirror(2, mx, my);
    CHECK(!mx && !my);
    display_logic::OrientationToMirror(3, mx, my);
    CHECK(mx && my);
    // 非对称旧镜像统一归并到横屏系列
    CHECK(display_logic::MirrorToOrientation(true, true) == display_logic::kOrientLandscapeFlip);
    CHECK(display_logic::MirrorToOrientation(true, false) == display_logic::kOrientLandscapeFlip);
    CHECK(display_logic::MirrorToOrientation(false, true) == display_logic::kOrientLandscapeFlip);
    CHECK(display_logic::MirrorToOrientation(false, false) == display_logic::kOrientLandscape);

    // MQTT 配置校验与节点名
    CHECK(mqtt_logic::IsValidHost("192.168.1.10"));
    CHECK(mqtt_logic::IsValidHost("broker.local"));
    CHECK(!mqtt_logic::IsValidHost("mqtt://192.168.1.10"));
    CHECK(!mqtt_logic::IsValidHost("bad host"));
    CHECK(!mqtt_logic::IsValidHost(std::string(65, 'a')));
    CHECK(mqtt_logic::IsValidPort(1883));
    CHECK(mqtt_logic::IsValidPort(1));
    CHECK(mqtt_logic::IsValidPort(65535));
    CHECK(!mqtt_logic::IsValidPort(0));
    CHECK(!mqtt_logic::IsValidPort(65536));
    CHECK(mqtt_logic::IsValidClientId(""));
    CHECK(mqtt_logic::IsValidClientId("moss550w-a1b2c3"));
    CHECK(!mqtt_logic::IsValidClientId("bad client"));
    CHECK(mqtt_logic::IsValidDiscoveryPrefix("homeassistant"));
    CHECK(mqtt_logic::IsValidDiscoveryPrefix("home/assistant"));
    CHECK(!mqtt_logic::IsValidDiscoveryPrefix(""));
    CHECK(!mqtt_logic::IsValidDiscoveryPrefix("/home"));
    CHECK(!mqtt_logic::IsValidDiscoveryPrefix("home/"));
    CHECK(!mqtt_logic::IsValidDiscoveryPrefix("ho me"));
    CHECK(mqtt_logic::IsValidUsername("user"));
    CHECK(!mqtt_logic::IsValidUsername(std::string(33, 'u')));
    CHECK(mqtt_logic::IsValidPassword("p@ss word"));
    CHECK(!mqtt_logic::IsValidPassword("line\nbreak"));
    const uint8_t mac[6] = {0xaa, 0xbb, 0x11, 0x22, 0x33, 0x44};
    CHECK(mqtt_logic::BaseTopic(mac) == "moss550w_223344");
    CHECK(mqtt_logic::DefaultClientId(mac) == "moss550w-223344");
}

void TestMotorLogicExtended() {
    // 浮点角度<->拍数换算
    CHECK(std::fabs(motor_logic::DegreesToStepsFloat(360.0f) - 4096.0f) < 0.01f);
    CHECK(std::fabs(motor_logic::DegreesToStepsFloat(90.0f) - 1024.0f) < 0.01f);
    CHECK(std::fabs(motor_logic::StepsToDegreesFloat(1024.0f) - 90.0f) < 0.01f);
    // 浮点增量 + 残留累积：1800 次 0.01° = 18° ≈ 204.8 拍，应累计发出 204 拍
    float residual = 0.0f;
    int total_steps = 0;
    for (int i = 0; i < 1800; ++i) {
        const auto sp = motor_logic::SplitSteps(
            motor_logic::DegreesToStepsFloat(0.01f), residual);
        total_steps += sp.steps;
        residual = sp.residual;
    }
    CHECK(total_steps == 204);
    CHECK(residual > 0.5f && residual < 1.0f);
    // 负方向累计：整拍数仍为非负计数（方向由目标差符号决定），残留带负号
    float res_neg = 0.0f;
    int neg_steps = 0;
    for (int i = 0; i < 1800; ++i) {
        const auto sp = motor_logic::SplitSteps(
            motor_logic::DegreesToStepsFloat(-0.01f), res_neg);
        neg_steps += sp.steps;
        res_neg = sp.residual;
    }
    CHECK(neg_steps == 204);
    CHECK(res_neg < -0.5f && res_neg > -1.0f);
    // 垂直轴 ±90° 软件限位；水平轴不限
    CHECK(motor_logic::ClampAxisTarget(1, 120.0f, 0.0f) == 90.0f);
    CHECK(motor_logic::ClampAxisTarget(1, -120.0f, 0.0f) == -90.0f);
    CHECK(motor_logic::ClampAxisTarget(1, 30.0f, 10.0f) == 30.0f);
    CHECK(motor_logic::ClampAxisTarget(1, 200.0f, 10.0f) == 100.0f);
    CHECK(motor_logic::ClampAxisTarget(0, 300.0f, 0.0f) == 300.0f);
    // 对准阈值钳位与判定
    CHECK(motor_logic::ClampAlignThreshold(0.0f) == motor_logic::kMinAlignThresholdDeg);
    CHECK(motor_logic::ClampAlignThreshold(9.0f) == motor_logic::kMaxAlignThresholdDeg);
    CHECK(motor_logic::ClampAlignThreshold(0.3f) == 0.3f);
    CHECK(motor_logic::IsAligned(0.1f, 0.25f));
    CHECK(motor_logic::IsAligned(-0.24f, 0.25f));
    CHECK(!motor_logic::IsAligned(0.3f, 0.25f));
    // 平滑启停：边缘拍间隔大于基准，匀速段等于基准
    CHECK(motor_logic::RampStepsForTotal(0) == 0);
    CHECK(motor_logic::RampStepsForTotal(40) == 10);
    CHECK(motor_logic::RampStepsForTotal(4000) == motor_logic::kRampMaxSteps);
    const uint32_t base = 1000;
    CHECK(motor_logic::RampStepIntervalUs(base, 0, 100, 25) > base);
    CHECK(motor_logic::RampStepIntervalUs(base, 25, 100, 25) == base);
    CHECK(motor_logic::RampStepIntervalUs(base, 50, 100, 25) == base);
    CHECK(motor_logic::RampStepIntervalUs(base, 99, 100, 25) > base);
    CHECK(motor_logic::RampStepIntervalUs(base, 0, 1, 0) == base);
}

void TestSkyEyePresets() {
    CHECK(skyeye_presets::kPresetCount == 5);
    CHECK(skyeye_presets::IsValid(0));
    CHECK(skyeye_presets::IsValid(4));
    CHECK(!skyeye_presets::IsValid(-1));
    CHECK(!skyeye_presets::IsValid(5));
    CHECK(std::string(skyeye_presets::Key(0)) == "fast");
    CHECK(std::string(skyeye_presets::Label(0)) == "极速");
    CHECK(std::string(skyeye_presets::Label(2)) == "跟随同档");
    CHECK(std::string(skyeye_presets::Label(4)) == "超清");
    int out = -1;
    CHECK(skyeye_presets::Parse("hd", out) && out == 3);
    CHECK(skyeye_presets::Parse("ULTRA", out) && out == 4);
    CHECK(skyeye_presets::Parse("3", out) && out == 3);
    CHECK(skyeye_presets::Parse("高清", out) && out == 3);
    CHECK(skyeye_presets::Parse("follow", out) && out == 2);
    CHECK(skyeye_presets::Parse("auto", out) && out == 2);
    CHECK(!skyeye_presets::Parse("8k", out));
    CHECK(!skyeye_presets::Parse("", out));
    // 固定档位解析
    camera_limits::Settings base{};
    base.resolution = 1;
    base.fps = 10;
    base.quality = 16;
    const auto fast = skyeye_presets::Resolve(0, base);
    CHECK(fast.resolution == 0 && fast.fps == 20 && fast.quality == 24);
    const auto ultra = skyeye_presets::Resolve(4, base);
    CHECK(ultra.resolution == 3 && ultra.fps == 8 && ultra.quality == 10);
    // 跟随同档：直接采用当前摄像头配置
    const auto follow = skyeye_presets::Resolve(2, base);
    CHECK(follow.resolution == 1 && follow.fps == 10 && follow.quality == 16);
    // 越界输入被钳位
    base.fps = 999;
    base.quality = 1;
    const auto clamped = skyeye_presets::Resolve(2, base);
    CHECK(clamped.fps == camera_limits::kMaxFps);
    CHECK(clamped.quality == camera_limits::kMinQuality);
    CHECK(skyeye_presets::ListJson().find("\"key\":\"fast\"") != std::string::npos);
}

void TestFaceFollowLogic() {
    CHECK(face_follow_logic::kPort == 18180);
    CHECK(face_follow_logic::kConfigVersion == 1);
    const auto d = face_follow_logic::Defaults();
    CHECK(d.kp > 0.0f && d.kd > 0.0f);
    CHECK(d.lost_frames == 6);
    CHECK(d.preview_fps == 5);
    CHECK(d.tilt_enabled && !d.mirror);
    // 参数钳位
    auto p = d;
    p.kp = 999.0f; p.ki = -1.0f; p.kd = 50.0f; p.deadzone = 5.0f;
    p.max_rate_dps = 1000.0f; p.max_step_deg = 99.0f;
    p.limit_pan_deg = 1000.0f; p.limit_tilt_deg = 300.0f;
    p.lost_frames = 99; p.preview_fps = 0;
    const auto c = face_follow_logic::Clamp(p);
    CHECK(c.kp == 8.0f);
    CHECK(c.ki == 0.0f);
    CHECK(c.kd == 2.0f);
    CHECK(c.deadzone == 0.25f);
    CHECK(c.max_rate_dps == 180.0f);
    CHECK(c.max_step_deg == 15.0f);
    CHECK(c.limit_pan_deg == 180.0f);
    CHECK(c.limit_tilt_deg == 90.0f);
    CHECK(c.lost_frames == face_follow_logic::kMaxLostFrames);
    CHECK(c.preview_fps == face_follow_logic::kMinPreviewFps);
    // 丢脸判定：4~10 帧阈值
    CHECK(!face_follow_logic::IsTargetLost(5, 6));
    CHECK(face_follow_logic::IsTargetLost(6, 6));
    CHECK(face_follow_logic::IsTargetLost(4, 4));
    CHECK(!face_follow_logic::IsTargetLost(3, 4));
    CHECK(face_follow_logic::IsTargetLost(10, 10));
    // 死区与归一化坐标
    CHECK(face_follow_logic::InDeadzone(0.03f, 0.04f));
    CHECK(!face_follow_logic::InDeadzone(0.06f, 0.04f));
    CHECK(face_follow_logic::IsValidNormalized(0.0f));
    CHECK(face_follow_logic::IsValidNormalized(1.0f));
    CHECK(!face_follow_logic::IsValidNormalized(-0.1f));
    CHECK(!face_follow_logic::IsValidNormalized(1.1f));
    CHECK(face_follow_logic::ClampFloat(-1.0f, 0.0f, 1.0f) == 0.0f);
    CHECK(face_follow_logic::ClampFloat(2.0f, 0.0f, 1.0f) == 1.0f);
}

}  // namespace

int main() {
    TestOtaLogic();
    TestCameraLimits();
    TestMotorLogic();
    TestMotorLogicExtended();
    TestSkyEyePresets();
    TestFaceFollowLogic();
    TestNetLan();
    TestConfigValidate();
    TestMcpLogic();
    TestNetConfigLogic();

    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " CHECK(S) FAILED\n";
    return 1;
}
