// 单实例互斥与二次启动激活（命令行参数 / 深链 URL 转发）：
// 首个实例持有锁并接收后续实例传入的参数；后续实例把载荷发给首实例后即可安全退出。
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace el {

class SingleInstance {
public:
    using ActivateHandler = std::function<void(std::wstring_view payload)>;

    explicit SingleInstance(std::wstring_view appId);
    ~SingleInstance();
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    // 尝试成为主实例；返回 true 表示本进程是首个实例，返回 false 表示已有主实例运行
    bool acquire(ActivateHandler onActivate = {});

    // 当 acquire() 返回 false 时，将命令行/深链载荷转发给已有主实例并唤醒它
    bool sendToPrimary(std::wstring_view payload) const;

    bool isPrimary() const;
    void release();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace el
