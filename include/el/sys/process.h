// 通用无 TTY 异步子进程与标准管道抽象（R2 零平台头，服务于 LSP / DAP / Git / 构建工具）。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace el::sys {

struct ProcessOptions {
    std::wstring command;             // 可执行文件路径或命令名（按 PATH 解析）
    std::vector<std::wstring> args;
    std::wstring workingDir;
    bool inheritEnv = true;
    std::vector<std::pair<std::wstring, std::wstring>> envOverrides;
};

// 异步子进程：Windows 绑定 Job Object 级联销毁，Linux 绑定独立进程组清理后代
class ChildProcess {
public:
    virtual ~ChildProcess() = default;

    static std::unique_ptr<ChildProcess> spawn(const ProcessOptions& opt);

    // 线程安全写入原始标准输入字节流；closeStdin 向子进程发送 EOF
    virtual bool writeStdin(std::string_view bytes) = 0;
    virtual void closeStdin() = 0;

    // 强制结束子进程及后代进程树并等待读线程退出
    virtual void kill() = 0;
    // 等待退出（timeoutMs < 0 表示无限等待）；返回 true 表示已退出
    virtual bool wait(int timeoutMs = -1) = 0;

    virtual bool isAlive() const = 0;
    virtual int exitCode() const = 0;
    virtual uint64_t pid() const = 0;

    // 回调在后台读线程触发，传递原始未修改字节流
    virtual void setOnStdout(std::function<void(std::string_view)> cb) = 0;
    virtual void setOnStderr(std::function<void(std::string_view)> cb) = 0;
    virtual void setOnExit(std::function<void(int exitCode)> cb) = 0;
};

}  // namespace el::sys
