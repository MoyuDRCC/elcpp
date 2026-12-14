// 异步递归目录监控接缝（R2 零平台头，平台实现归属 el_plat_win / el_plat_linux）。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace el::sys {

enum class WatchEventKind : uint8_t {
    Created = 0,
    Modified,
    Deleted,
    Renamed,
    Overflow,  // 内核监控缓冲区溢出，上层应触发一次局部目录重扫
};

struct WatchEvent {
    WatchEventKind kind = WatchEventKind::Modified;
    std::wstring path;
    std::wstring oldPath;  // Renamed 时有效
    bool isDirectory = false;
};

struct WatchOptions {
    bool recursive = true;
    int debounceMs = 50;                        // 事件去抖合并时间窗（<= 0 关闭）
    std::vector<std::wstring> ignoreDirNames;   // 忽略的目录名（如 L".git", L"build"）
};

// 异步目录监听句柄：析构或 stop() 时安全停止后台监听线程并释放 OS 句柄
class FileWatcher {
public:
    virtual ~FileWatcher() = default;

    // 回调在监控后台线程触发，需通过 WindowPostToken 投递回 UI 线程消费
    static std::unique_ptr<FileWatcher> create(const std::wstring& rootDir,
                                               const WatchOptions& opt,
                                               std::function<void(std::vector<WatchEvent>)> onEvents);

    virtual bool isRunning() const = 0;
    virtual void stop() = 0;
};

}  // namespace el::sys
