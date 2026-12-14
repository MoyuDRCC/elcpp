// 可选跨平台本地伪终端（PTY）抽象：Windows ConPTY / Linux openpty。
// 零平台头（R2），实现归属 el_plat_win / el_plat_linux（R4），与 el_terminal 引擎正交解耦。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace el::terminal {

struct PtyOptions {
    std::wstring command;             // 空表示使用系统默认 Shell（pwsh/cmd 或 $SHELL/sh）
    std::vector<std::wstring> args;   // 可选命令行参数
    std::wstring workingDir;          // 空表示继承当前工作目录
    int cols = 80;
    int rows = 24;
};

class PtyProcess {
public:
    virtual ~PtyProcess() = default;

    // 启动子进程并开启后台异步读线程；失败返回 nullptr
    static std::unique_ptr<PtyProcess> spawn(const PtyOptions& opt = {});

    virtual bool write(std::string_view utf8Bytes) = 0;
    virtual void resize(int cols, int rows) = 0;
    // 流控背压：pause=true 时阻塞/暂缓读线程拉取内核管道，false 恢复
    virtual void setPaused(bool paused) = 0;
    // 安全停机：打断阻塞读并 join 读线程、释放伪终端句柄（可多次安全调用）
    virtual void close() = 0;

    virtual bool isAlive() const = 0;
    virtual int exitCode() const = 0;

    // 回调在 PTY 后台读线程触发，调用方需自行通过 postToWindow / TerminalModel::write 投递
    virtual void setOnOutput(std::function<void(std::string_view)> cb) = 0;
    virtual void setOnExit(std::function<void(int exitCode)> cb) = 0;
};

}  // namespace el::terminal
