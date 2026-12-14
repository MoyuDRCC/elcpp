// 跨进程 / AI Agent 自动化服务端：
// 双重门控：编译期 EL_ENABLE_AUTOMATION + 运行期环境变量 EL_AUTOMATION_PIPE；
// 强制仅允许本机 LocalPipe（Windows NamedPipe / Linux Unix Socket），禁止默认暴露 TCP。
#pragma once

#include <functional>
#include <memory>
#include <string>

namespace el::devtools {

// 将回调投递到 UI 线程执行的函数签名（由 App::Impl 注入，避免 el_automation 反向依赖 el_app）
using UiPostFn = std::function<void(std::function<void()>)>;

#ifdef EL_ENABLE_AUTOMATION

class AutomationServer {
public:
    AutomationServer();
    ~AutomationServer();
    AutomationServer(const AutomationServer&) = delete;
    AutomationServer& operator=(const AutomationServer&) = delete;

    // 若环境变量 EL_AUTOMATION_PIPE 已设置且合法，则启动本机 LocalPipe 监听；未设置时静默返回 false
    bool startFromEnv(UiPostFn postToUi);
    // 按指定管道名启动本机 LocalPipe 监听（自动规范化为本机管道路径，拒绝 TCP 地址）
    bool start(const std::string& pipeNameUtf8, UiPostFn postToUi);
    // 安全停机：立即触发取消令牌唤醒所有阻塞中的 UI 往返请求，杜绝退出死锁
    void stop();
    bool isRunning() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

#else

class AutomationServer {
public:
    bool startFromEnv(UiPostFn) { return false; }
    bool start(const std::string&, UiPostFn) { return false; }
    void stop() {}
    bool isRunning() const { return false; }
};

#endif

}  // namespace el::devtools
