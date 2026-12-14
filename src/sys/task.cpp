// TaskPool 与 CancelSource 实现（纯 C++20，零平台头）。
#include "el/sys/task.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <thread>

namespace el::sys {

void CancelToken::onCancel(std::function<void()> cb) const {
    if (!state_ || !cb) return;
    bool immediate = false;
    {
        std::lock_guard<std::mutex> lock(state_->mu);
        if (state_->cancelled.load(std::memory_order_acquire)) {
            immediate = true;
        } else {
            state_->callbacks.push_back(std::move(cb));
        }
    }
    if (immediate) cb();
}

void CancelSource::cancel() {
    std::vector<std::function<void()>> cbs;
    {
        std::lock_guard<std::mutex> lock(state_->mu);
        if (state_->cancelled.exchange(true, std::memory_order_acq_rel)) return;
        cbs.swap(state_->callbacks);
    }
    for (auto& cb : cbs) {
        if (cb) cb();
    }
}

struct TaskPool::Impl {
    std::mutex mu;
    std::condition_variable cv;
    std::condition_variable idleCv;
    std::deque<std::function<void()>> highQueue;
    std::deque<std::function<void()>> lowQueue;
    std::vector<std::thread> workers;
    size_t activeCount = 0;
    bool stopping = false;

    explicit Impl(size_t workerCount) {
        const size_t hw = std::thread::hardware_concurrency();
        const size_t count = workerCount > 0 ? workerCount : std::clamp<size_t>(hw > 2 ? hw - 1 : 2, 2, 8);
        workers.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            workers.emplace_back([this] { workerLoop(); });
        }
    }

    ~Impl() { shutdown(); }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mu);
            if (stopping) return;
            stopping = true;
            highQueue.clear();
            lowQueue.clear();
        }
        cv.notify_all();
        for (auto& t : workers) {
            if (t.joinable()) t.join();
        }
        workers.clear();
    }

    void workerLoop() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [this] {
                    return stopping || !highQueue.empty() || !lowQueue.empty();
                });
                if (stopping && highQueue.empty() && lowQueue.empty()) return;
                // Interactive 任务严格优先于 Background 任务出队
                if (!highQueue.empty()) {
                    task = std::move(highQueue.front());
                    highQueue.pop_front();
                } else {
                    task = std::move(lowQueue.front());
                    lowQueue.pop_front();
                }
                ++activeCount;
            }
            if (task) task();
            {
                std::lock_guard<std::mutex> lock(mu);
                --activeCount;
                if (activeCount == 0 && highQueue.empty() && lowQueue.empty()) {
                    idleCv.notify_all();
                }
            }
        }
    }
};

TaskPool::TaskPool(size_t workerCount) : impl_(std::make_unique<Impl>(workerCount)) {}

TaskPool::~TaskPool() = default;

void TaskPool::submit(TaskPriority priority, std::function<void()> task) {
    if (!task) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        if (impl_->stopping) return;
        if (priority == TaskPriority::Interactive) {
            impl_->highQueue.push_back(std::move(task));
        } else {
            impl_->lowQueue.push_back(std::move(task));
        }
    }
    impl_->cv.notify_one();
}

void TaskPool::submit(TaskPriority priority, CancelToken token, std::function<void(const CancelToken&)> task) {
    if (!task || token.isCancelled()) return;
    submit(priority, [token = std::move(token), task = std::move(task)]() {
        if (!token.isCancelled()) task(token);
    });
}

TaskPool& TaskPool::shared() {
    static TaskPool instance;
    return instance;
}

size_t TaskPool::pendingCount() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->highQueue.size() + impl_->lowQueue.size() + impl_->activeCount;
}

void TaskPool::waitIdle() {
    std::unique_lock<std::mutex> lock(impl_->mu);
    impl_->idleCv.wait(lock, [this] {
        return impl_->activeCount == 0 && impl_->highQueue.empty() && impl_->lowQueue.empty();
    });
}

void TaskPool::shutdown() {
    impl_->shutdown();
}

}  // namespace el::sys
