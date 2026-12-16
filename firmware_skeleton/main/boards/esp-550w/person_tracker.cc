// ============================================================================
// 文件：person_tracker.cc
// 模块：人形追踪 —— 卡尔曼跟踪实现
// ============================================================================
#include "person_tracker.h"
#include "config.h"
#include <cmath>

PersonTracker::PersonTracker()
    : assoc_max_dist_(TRACK_ASSOC_MAX_DIST),
      miss_max_(TRACK_MISS_MAX) {}

void PersonTracker::Reset() {
    active_ = false;
    missed_ = 0;
    cx_ = cy_ = 0.5f;
    vx_ = vy_ = 0.0f;
    box_w_ = box_h_ = 0.0f;
}

int PersonTracker::PickBest(const std::vector<PersonBox>& boxes) {
    if (boxes.empty()) return -1;

    int best = -1;
    float best_cost = 1e9f;
    for (size_t i = 0; i < boxes.size(); ++i) {
        const auto& b = boxes[i];
        // 关联代价 = 与当前预测中心的距离（归一化欧氏距离）
        float dx = b.cx() - cx_;
        float dy = b.cy() - cy_;
        float dist = std::sqrt(dx * dx + dy * dy);

        // 若超出关联门限，视为新目标候选，给一个较大基础代价
        float cost = dist;
        if (dist > assoc_max_dist_) cost += 1.0f;

        // 框越大越优先（大目标通常是主体）；用面积做一个小权重
        cost -= b.area() * 0.15f;

        if (cost < best_cost) { best_cost = cost; best = (int)i; }
    }
    return best;
}

TrackResult PersonTracker::Update(const std::vector<PersonBox>& boxes) {
    const float q = TRACK_KF_PROCESS_NOISE;
    const float r = TRACK_KF_MEAS_NOISE;

    // ---- 1) 预测：恒定速度模型 cx' = cx + vx ----
    if (active_) {
        cx_ += vx_;
        cy_ += vy_;
    }

    // ---- 2) 关联：从本帧检测里选一个主目标 ----
    int best = PickBest(boxes);

    if (best >= 0) {
        const auto& b = boxes[best];
        // 首帧或重新捕获：直接采用观测，速度清零
        if (!active_) {
            cx_ = b.cx();
            cy_ = b.cy();
            vx_ = vy_ = 0.0f;
            active_ = true;
            id_++;
            missed_ = 0;
        } else {
            // 卡尔曼式融合（简化的一维标量更新，x/y 独立）：
            //   K = P / (P + R)，P 每帧按过程噪声增长
            //   融合 = 预测 + K * (观测 - 预测)
            //   速度 = 融合后位置 - 上一位置（含阻尼）
            // 这里用固定增益近似 K≈q/(q+r)，避免维护协方差矩阵，
            // 效果等价于一阶低通 + 速度估计，足够云台追踪用。
            float K = q / (q + r);
            if (K < 0.05f) K = 0.05f;
            if (K > 0.95f) K = 0.95f;
            float px = cx_, py = cy_;
            cx_ = cx_ + K * (b.cx() - cx_);
            cy_ = cy_ + K * (b.cy() - cy_);
            // 速度 = 位置变化量，做 0.5 阻尼平滑，抑制检测抖动放大
            vx_ = 0.5f * vx_ + 0.5f * (cx_ - px);
            vy_ = 0.5f * vy_ + 0.5f * (cy_ - py);
            missed_ = 0;
        }
        box_w_ = b.x2 - b.x1;
        box_h_ = b.y2 - b.y1;
    } else {
        // ---- 3) 出口缓冲区：本帧没检测到，用预测位置继续输出 ----
        if (active_) {
            missed_++;
            // 丢失期间速度衰减，避免预测位置越跑越远
            vx_ *= 0.85f;
            vy_ *= 0.85f;
            if (missed_ > miss_max_) {
                active_ = false;    // 超过阈值，彻底丢失
                vx_ = vy_ = 0.0f;
            }
        }
    }

    // ---- 4) 限幅：预测值不应跑出画面 ----
    if (cx_ < 0) { cx_ = 0; }
    if (cx_ > 1) { cx_ = 1; }
    if (cy_ < 0) { cy_ = 0; }
    if (cy_ > 1) { cy_ = 1; }

    TrackResult out;
    out.cx = cx_;
    out.cy = cy_;
    out.vx = vx_;
    out.vy = vy_;
    out.valid = active_;
    out.track_id = id_;
    out.missed = missed_;
    out.box_w = box_w_;
    out.box_h = box_h_;
    return out;
}
