// ============================================================================
// 文件：action_guard.cc
// 模块：独占动作互斥锁实现
// 依赖：action_guard.h、<mutex>、<string>
// ============================================================================
#include "action_guard.h"

#include <mutex>

ActionGuard& ActionGuard::GetInstance() {
    static ActionGuard instance;
    return instance;
}

bool ActionGuard::Acquire(const std::string& owner) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!owner_.empty() && owner_ != owner) return false;
    owner_ = owner;
    return true;
}

bool ActionGuard::AcquireExclusive(const std::string& owner) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!owner_.empty()) return false;
    owner_ = owner;
    return true;
}

void ActionGuard::Release(const std::string& owner) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_ == owner) owner_.clear();
}

std::string ActionGuard::Owner() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return owner_;
}
