// ============================================================================
// 文件：action_guard.h
// 模块：独占动作互斥锁（天眼 / 本地 OTA 等长时资源）
// 职责：同一时刻只允许一个长时动作持有资源，冲突时给出持有者名称。
// 依据：Roadmap 第五阶段「增加动作互斥」；天眼与 OTA 抢 80 端口与摄像头。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef ESP_550W_ACTION_GUARD_H
#define ESP_550W_ACTION_GUARD_H

#include <mutex>
#include <string>

class ActionGuard {
public:
    static ActionGuard& GetInstance();

    // 尝试获取独占动作；失败（已被其他动作持有）返回 false
    bool Acquire(const std::string& owner);

    // 严格独占：即使同名 owner 已持有也失败，供多个 OTA 入口防止并发和误释放。
    bool AcquireExclusive(const std::string& owner);

    // 释放（仅持有者可释放）
    void Release(const std::string& owner);

    // 当前持有者名称；空闲返回空字符串
    std::string Owner() const;

private:
    ActionGuard() = default;
    ActionGuard(const ActionGuard&) = delete;
    ActionGuard& operator=(const ActionGuard&) = delete;

    mutable std::mutex mutex_;
    std::string owner_;
};

#endif // ESP_550W_ACTION_GUARD_H
