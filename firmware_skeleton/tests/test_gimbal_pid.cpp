// ============================================================================
// 文件：tests/test_gimbal_pid.cpp
// 模块：闭环 PID 云台主机仿真测试（不依赖 ESP-IDF）
// 思路：用"世界目标角度"模拟真实场景——云台角度变化会改变目标在画面中的
//       归一化位置（反比于 FOV），从而形成真正的视觉闭环，验证：
//       1) 阶跃目标能收敛且不振荡；
//       2) 死区内不动作（静止目标不抖）；
//       3) 软限位处停住并标记 at_limit；
//       4) 垂直轴可开关；
//       5) 轴向取反时仍能收敛；
//       6) 目标丢失复位后不动作；
//       7) 首帧无微分冲击，大 dt 数值稳定。
// 运行：见 tests/run_host_tests.ps1 末尾（g++ -I tests/stubs ...）
// ============================================================================
#include <cmath>
#include <iostream>

#include "../main/boards/esp-550w/gimbal_pid.h"
#include "../main/boards/esp-550w/config.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " #cond "\n";\
            ++g_failures;                                                         \
        }                                                                         \
    } while (0)

// 模拟一次闭环：world_h/world_v 为真实云台需要转到的角度（度），
// ideal_motor=true 时每帧直接到位（无惯性），否则模拟按帧最大步长跟随。
struct SimResult {
    float angle_h = 0.0f, angle_v = 0.0f;
    int frames = 0;
    bool last_move = false;
    bool last_at_limit_h = false;
    bool last_saturated = false;
};

SimResult RunClosedLoop(GimbalPid& pid, float world_h, float world_v,
                        int max_frames, bool tilt_enabled = true,
                        float dt = TRACK_INTERVAL_MS / 1000.0f,
                        int axis_sign = 1) {
    SimResult r;
    float cur_h = 0.0f, cur_v = 0.0f;
    for (int i = 0; i < max_frames; ++i) {
        // 视觉观测：目标在画面中的归一化偏移 = (物理世界角度 - 相机实际朝向) / FOV；
        // 相机实际朝向 = 电机角度 × 轴向符号（符号为 -1 时电机正转对应画面反向）
        TrackResult target{};
        target.valid = true;
        target.cx = 0.5f + (world_h - cur_h * axis_sign) / TRACK_CAM_FOV_H_DEG;
        target.cy = 0.5f + (world_v - cur_v) / TRACK_CAM_FOV_V_DEG;

        PidInput in;
        in.cur_h_deg = cur_h;
        in.cur_v_deg = cur_v;
        in.dt = dt;
        in.tilt_enabled = tilt_enabled;

        PidOutput out = pid.Compute(target, in);
        // 理想电机：本帧直接到达目标角（最严格地暴露振荡/过冲）
        cur_h = out.h_target_deg;
        cur_v = out.v_target_deg;
        r.frames = i + 1;
        r.last_move = out.move;
        r.last_at_limit_h = out.at_limit_h;
        r.last_saturated = out.saturated_h || out.saturated_v;
    }
    r.angle_h = cur_h;
    r.angle_v = cur_v;
    return r;
}

void TestConvergeHorizontal() {
    GimbalPid pid;
    // 目标在右侧 19.5°（画面偏移 0.3）
    SimResult r = RunClosedLoop(pid, 19.5f, 0.0f, 40, false);
    // 最终误差应落在死区附近（死区 0.05*65=3.25°，再留 1° 余量）
    CHECK(std::fabs(r.angle_h - 19.5f) <= 3.25f + 1.0f);
    CHECK(!r.last_move);          // 已进入死区，停止动作
    std::cout << "[info] converge H: target=19.5 angle=" << r.angle_h
              << " frames=" << r.frames << "\n";
}

void TestConvergeVertical() {
    GimbalPid pid;
    SimResult r = RunClosedLoop(pid, 0.0f, 10.0f, 40, true);
    float dz_v = TRACK_PID_DEADZONE * TRACK_CAM_FOV_V_DEG;
    CHECK(std::fabs(r.angle_v - 10.0f) <= dz_v + 1.0f);
    std::cout << "[info] converge V: target=10 angle=" << r.angle_v << "\n";
}

void TestTiltDisabled() {
    GimbalPid pid;
    SimResult r = RunClosedLoop(pid, 0.0f, 10.0f, 20, false);
    CHECK(std::fabs(r.angle_v) < 0.01f);   // 垂直轴关闭时不动作
    CHECK(std::isnan(r.angle_v) == false);
}

void TestDeadzoneStill() {
    GimbalPid pid;
    // 2° 误差 < 死区 3.25°，不应动作
    SimResult r = RunClosedLoop(pid, 2.0f, 0.0f, 10, false);
    CHECK(std::fabs(r.angle_h) < 0.01f);
    CHECK(!r.last_move);
}

void TestSoftLimit() {
    GimbalPid pid;
    // 目标 200° 超出水平软限位 120°
    SimResult r = RunClosedLoop(pid, 200.0f, 0.0f, 60, false);
    CHECK(std::fabs(r.angle_h - TRACK_PAN_LIMIT_DEG) <= 1.0f);
    CHECK(r.last_at_limit_h);
    CHECK(!r.last_move);     // 顶到限位后不再反复打步进
    std::cout << "[info] soft limit H: angle=" << r.angle_h
              << " (limit=" << TRACK_PAN_LIMIT_DEG << ")\n";
}

void TestAxisSignReverse() {
    GimbalPid pid;
    pid.SetAxisSign(-1, 1);
    // 轴向取反：目标在物理左侧 -19.5°；电机坐标会走到 +19.5°，
    // 但相机实际朝向 = 电机角度 × (-1) 应收敛到 -19.5°
    SimResult r = RunClosedLoop(pid, -19.5f, 0.0f, 40, false,
                                TRACK_INTERVAL_MS / 1000.0f, -1);
    const float physical = r.angle_h * -1.0f;
    CHECK(std::fabs(physical - (-19.5f)) <= 3.25f + 1.0f);
    std::cout << "[info] axis reversed: motor=" << r.angle_h
              << " physical=" << physical << "\n";
}

void TestLostTargetResets() {
    GimbalPid pid;
    SimResult r = RunClosedLoop(pid, 15.0f, 0.0f, 6, false);
    float before = r.angle_h;
    TrackResult lost{};
    lost.valid = false;
    PidInput in;
    in.cur_h_deg = before;
    in.cur_v_deg = 0.0f;
    in.dt = 0.15f;
    in.tilt_enabled = false;
    PidOutput out = pid.Compute(lost, in);
    CHECK(!out.move);
    CHECK(std::fabs(out.h_delta_deg) < 1e-6f);
    CHECK(std::fabs(out.h_target_deg - before) < 1e-6f);   // 保持原地
}

void TestNoDerivativeKickAndLargeDt() {
    GimbalPid pid;
    TrackResult target{};
    target.valid = true;
    target.cx = 0.8f;   // 19.5° 误差
    target.cy = 0.5f;
    PidInput in;
    in.cur_h_deg = 0.0f;
    in.cur_v_deg = 0.0f;
    in.dt = 0.15f;
    in.tilt_enabled = false;
    PidOutput first = pid.Compute(target, in);
    // 首帧积分/比例输出 = 1.5*19.5=29.25°/s → 增量 4.39°；不应出现微分冲击导致打满限幅
    CHECK(first.h_delta_deg > 0.0f);
    CHECK(first.h_delta_deg < TRACK_PID_OUT_MAX - 0.01f);
    CHECK(!first.saturated_h);

    // 大 dt（0.5s 上限）连续多帧，增量不超过单帧上限且数值有限
    for (int i = 0; i < 5; ++i) {
        in.dt = 2.0f;  // 输入超过上限，应被钳到 0.5s
        in.cur_h_deg = first.h_target_deg;
        PidOutput o = pid.Compute(target, in);
        CHECK(std::isfinite(o.h_delta_deg));
        CHECK(std::fabs(o.h_delta_deg) <= TRACK_PID_OUT_MAX + 1e-3f);
        first = o;
    }
}

void TestGainClamp() {
    GimbalPid pid;
    pid.SetGains(999.0f, -5.0f, 999.0f);
    CHECK(pid.kp() <= 20.0f);
    CHECK(pid.ki() >= 0.0f);
    CHECK(pid.kd() <= 5.0f);
    pid.SetDeadzone(-1.0f);
    CHECK(pid.deadzone() >= 0.0f);
    pid.SetDeadzone(9.0f);
    CHECK(pid.deadzone() <= 0.3f);
}

}  // namespace

int main() {
    TestConvergeHorizontal();
    TestConvergeVertical();
    TestTiltDisabled();
    TestDeadzoneStill();
    TestSoftLimit();
    TestAxisSignReverse();
    TestLostTargetResets();
    TestNoDerivativeKickAndLargeDt();
    TestGainClamp();

    if (g_failures == 0) {
        std::cout << "ALL GIMBAL PID TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " test(s) failed\n";
    return 1;
}
