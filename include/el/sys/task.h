// 后台工作线程池与协作式取消令牌（纯 C++20，零平台头，零 RTTI）。
// 遵循"UI 线程出不可变快照 → TaskPool 后台计算 → WindowPostToken 校验回传"单向并发契约。
#pragma once

#include "el/core/composer.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace el::sys {

enum class TaskPriority : uint8_t {
    Interactive = 0,  // 高优先级：文件预览、补全排序、单文件 Diff
    Background = 1,   // 后台吞吐：目录遍历、索引构建、全局搜索
};

namespace detail {
struct CancelState {
    std::atomic<bool> cancelled{ false };
    std::mutex mu;
    std::vector<std::function<void()>> callbacks;
};
}  // namespace detail

// 只读取消令牌：传给后台任务轮询或绑定外部进程终止
class CancelToken {
public:
    CancelToken() = default;
    explicit CancelToken(std::shared_ptr<detail::CancelState> state) : state_(std::move(state)) {}

    bool isCancelled() const {
        return state_ && state_->cancelled.load(std::memory_order_acquire);
    }

    // 若已取消则立即同步触发回调；否则登记在取消时刻触发一次
    void onCancel(std::function<void()> cb) const;

    static CancelToken none() { return {}; }

private:
    std::shared_ptr<detail::CancelState> state_;
};

// 取消源：由任务发起方持有，支持重复触发幂等取消
class CancelSource {
public:
    CancelSource() : state_(std::make_shared<detail::CancelState>()) {}

    CancelToken token() const { return CancelToken(state_); }
    bool isCancelled() const { return state_->cancelled.load(std::memory_order_acquire); }
    void cancel();

private:
    std::shared_ptr<detail::CancelState> state_;
};

// 优先级分流工作线程池：Interactive 队列严格优先于 Background 队列执行
class TaskPool {
public:
    explicit TaskPool(size_t workerCount = 0);
    ~TaskPool();

    TaskPool(const TaskPool&) = delete;
    TaskPool& operator=(const TaskPool&) = delete;

    void submit(TaskPriority priority, std::function<void()> task);
    void submit(TaskPriority priority, CancelToken token, std::function<void(const CancelToken&)> task);

    // 进程级共享默认工作池（按需惰性构造，退出前 waitIdle 或随进程安全收尾）
    static TaskPool& shared();

    size_t pendingCount() const;
    void waitIdle();
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 安全回传辅助：回到 UI 线程时自动校验窗口存活性与取消令牌，避免过期结果写入
inline bool postUi(const WindowPostToken& viewToken, const CancelToken& cancel,
                   std::function<void()> fn, PostScope scope = PostScope::RedrawOnly) {
    if (!viewToken.valid() || cancel.isCancelled()) return false;
    return postToWindow(
        viewToken,
        [cancel, fn = std::move(fn)]() {
            if (!cancel.isCancelled() && fn) fn();
        },
        scope);
}

}  // namespace el::sys
