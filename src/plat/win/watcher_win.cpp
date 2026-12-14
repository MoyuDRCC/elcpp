// Windows ReadDirectoryChangesW 异步递归目录监控实现（仅编入 el_plat_win）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "el/fs/fs.h"
#include "el/sys/watcher.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwctype>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace el::sys {
namespace {

bool eqNoCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

bool shouldIgnoreRelPath(std::wstring_view rel, const std::vector<std::wstring>& ignoreDirNames) {
    if (ignoreDirNames.empty() || rel.empty()) return false;
    size_t pos = 0;
    while (pos < rel.size()) {
        const size_t sep = rel.find_first_of(L"\\/", pos);
        const std::wstring_view seg = (sep == std::wstring_view::npos) ? rel.substr(pos) : rel.substr(pos, sep - pos);
        for (const auto& ig : ignoreDirNames) {
            if (eqNoCase(seg, ig)) return true;
        }
        if (sep == std::wstring_view::npos) break;
        pos = sep + 1;
    }
    return false;
}

std::wstring joinWinPath(const std::wstring& root, std::wstring_view rel) {
    if (rel.empty()) return root;
    if (!root.empty() && root.back() == L'\\') return root + std::wstring(rel);
    return root + L"\\" + std::wstring(rel);
}

class WinFileWatcher final : public FileWatcher {
public:
    WinFileWatcher() = default;
    ~WinFileWatcher() override { stop(); }

    bool start(const std::wstring& rootDir, const WatchOptions& opt,
               std::function<void(std::vector<WatchEvent>)> onEvents) {
        root_ = el::fs::normalize(rootDir);
        opt_ = opt;
        onEvents_ = std::move(onEvents);

        dirHandle_ = CreateFileW(root_.c_str(), FILE_LIST_DIRECTORY,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (dirHandle_ == INVALID_HANDLE_VALUE) return false;

        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ioEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent_ || !ioEvent_) {
            cleanupHandles();
            return false;
        }

        running_.store(true, std::memory_order_release);
        worker_ = std::thread([this] { watchLoop(); });
        return true;
    }

    bool isRunning() const override { return running_.load(std::memory_order_acquire); }

    void stop() override {
        if (!running_.exchange(false, std::memory_order_acq_rel)) {
            if (worker_.joinable()) worker_.join();
            cleanupHandles();
            return;
        }
        if (stopEvent_) SetEvent(stopEvent_);
        if (dirHandle_ != INVALID_HANDLE_VALUE) CancelIoEx(dirHandle_, nullptr);
        if (worker_.joinable()) worker_.join();
        cleanupHandles();
    }

private:
    void cleanupHandles() {
        if (dirHandle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(dirHandle_);
            dirHandle_ = INVALID_HANDLE_VALUE;
        }
        if (stopEvent_) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
        if (ioEvent_) {
            CloseHandle(ioEvent_);
            ioEvent_ = nullptr;
        }
    }

    void flushPending(std::vector<WatchEvent>& batch) {
        if (batch.empty() || !onEvents_) {
            batch.clear();
            return;
        }
        // 按路径对非重命名事件去重合并，减少短时间内重复 Modified 通知
        std::vector<WatchEvent> merged;
        merged.reserve(batch.size());
        std::unordered_map<std::wstring, size_t> seenIdx;
        for (auto& ev : batch) {
            if (ev.kind == WatchEventKind::Renamed || ev.kind == WatchEventKind::Overflow) {
                merged.push_back(std::move(ev));
                continue;
            }
            auto it = seenIdx.find(ev.path);
            if (it == seenIdx.end()) {
                seenIdx.emplace(ev.path, merged.size());
                merged.push_back(std::move(ev));
            } else {
                // 若同轮先删后建或先建后改，保持更强语义状态
                WatchEvent& prev = merged[it->second];
                if (prev.kind == WatchEventKind::Deleted && ev.kind == WatchEventKind::Created) {
                    prev.kind = WatchEventKind::Modified;
                } else if (ev.kind == WatchEventKind::Deleted) {
                    prev.kind = WatchEventKind::Deleted;
                }
            }
        }
        batch.clear();
        onEvents_(std::move(merged));
    }

    void parseBuffer(const uint8_t* buf, DWORD bytesReturned, std::vector<WatchEvent>& out) {
        if (bytesReturned == 0) {
            out.push_back(WatchEvent{ WatchEventKind::Overflow, root_, {}, true });
            return;
        }
        DWORD offset = 0;
        std::wstring pendingOldName;
        while (true) {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buf + offset);
            const std::wstring_view rel(info->FileName, info->FileNameLength / sizeof(wchar_t));
            const bool ignored = shouldIgnoreRelPath(rel, opt_.ignoreDirNames);
            if (!ignored) {
                const std::wstring full = joinWinPath(root_, rel);
                switch (info->Action) {
                    case FILE_ACTION_ADDED:
                        out.push_back(WatchEvent{ WatchEventKind::Created, full, {}, el::fs::isDirectory(full) });
                        break;
                    case FILE_ACTION_REMOVED:
                        out.push_back(WatchEvent{ WatchEventKind::Deleted, full, {}, false });
                        break;
                    case FILE_ACTION_MODIFIED:
                        out.push_back(WatchEvent{ WatchEventKind::Modified, full, {}, el::fs::isDirectory(full) });
                        break;
                    case FILE_ACTION_RENAMED_OLD_NAME:
                        pendingOldName = full;
                        break;
                    case FILE_ACTION_RENAMED_NEW_NAME:
                        if (!pendingOldName.empty()) {
                            out.push_back(WatchEvent{ WatchEventKind::Renamed, full, std::move(pendingOldName),
                                                      el::fs::isDirectory(full) });
                            pendingOldName.clear();
                        } else {
                            out.push_back(WatchEvent{ WatchEventKind::Created, full, {}, el::fs::isDirectory(full) });
                        }
                        break;
                    default:
                        break;
                }
            }
            if (info->NextEntryOffset == 0) break;
            offset += info->NextEntryOffset;
        }
        if (!pendingOldName.empty()) {
            out.push_back(WatchEvent{ WatchEventKind::Deleted, std::move(pendingOldName), {}, false });
        }
    }

    void watchLoop() {
        constexpr DWORD kBufSize = 64u * 1024u;
        constexpr DWORD kNotifyFilter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                        FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
        std::vector<uint8_t> buffer(kBufSize);
        std::vector<WatchEvent> pending;
        const DWORD debounceMs = opt_.debounceMs > 0 ? static_cast<DWORD>(opt_.debounceMs) : 0u;

        while (running_.load(std::memory_order_acquire)) {
            ResetEvent(ioEvent_);
            OVERLAPPED ov{};
            ov.hEvent = ioEvent_;
            DWORD bytesReturned = 0;
            const BOOL ok = ReadDirectoryChangesW(dirHandle_, buffer.data(), kBufSize,
                                                  opt_.recursive ? TRUE : FALSE,
                                                  kNotifyFilter, &bytesReturned, &ov, nullptr);
            if (!ok) {
                const DWORD err = GetLastError();
                if (err != ERROR_IO_PENDING) break;
            }

            HANDLE handles[2] = { stopEvent_, ioEvent_ };
            // 若已有待合并去抖事件，用 debounceMs 作为超时等待下一次突发事件
            const DWORD timeout = (!pending.empty() && debounceMs > 0) ? debounceMs : INFINITE;
            const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, timeout);
            if (wait == WAIT_OBJECT_0) {
                CancelIoEx(dirHandle_, &ov);
                break;
            }
            if (wait == WAIT_TIMEOUT) {
                flushPending(pending);
                // IO 仍在后台挂起：继续等待其完成，不可发起第二次重叠读
                while (running_.load(std::memory_order_acquire)) {
                    const DWORD w2 = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                    if (w2 == WAIT_OBJECT_0) {
                        CancelIoEx(dirHandle_, &ov);
                        running_.store(false, std::memory_order_release);
                        break;
                    }
                    if (w2 == WAIT_OBJECT_0 + 1) {
                        DWORD n = 0;
                        if (GetOverlappedResult(dirHandle_, &ov, &n, FALSE)) {
                            parseBuffer(buffer.data(), n, pending);
                        }
                        break;
                    }
                }
                if (debounceMs == 0) flushPending(pending);
                continue;
            }
            if (wait == WAIT_OBJECT_0 + 1) {
                DWORD n = 0;
                if (GetOverlappedResult(dirHandle_, &ov, &n, FALSE)) {
                    parseBuffer(buffer.data(), n, pending);
                    if (debounceMs == 0) flushPending(pending);
                } else {
                    const DWORD err = GetLastError();
                    if (err == ERROR_OPERATION_ABORTED) break;
                    pending.push_back(WatchEvent{ WatchEventKind::Overflow, root_, {}, true });
                    flushPending(pending);
                }
            }
        }
        flushPending(pending);
        running_.store(false, std::memory_order_release);
    }

    std::wstring root_;
    WatchOptions opt_;
    std::function<void(std::vector<WatchEvent>)> onEvents_;
    HANDLE dirHandle_ = INVALID_HANDLE_VALUE;
    HANDLE stopEvent_ = nullptr;
    HANDLE ioEvent_ = nullptr;
    std::atomic<bool> running_{ false };
    std::thread worker_;
};

}  // namespace

std::unique_ptr<FileWatcher> FileWatcher::create(const std::wstring& rootDir,
                                                 const WatchOptions& opt,
                                                 std::function<void(std::vector<WatchEvent>)> onEvents) {
    auto w = std::make_unique<WinFileWatcher>();
    if (!w->start(rootDir, opt, std::move(onEvents))) return nullptr;
    return w;
}

}  // namespace el::sys
