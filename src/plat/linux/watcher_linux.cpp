// Linux inotify 异步递归目录监控实现（仅编入 el_plat_linux）。
#include "el/fs/fs.h"
#include "el/sys/watcher.h"
#include "utf.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace el::sys {
namespace {

bool isIgnoredName(const std::wstring& name, const std::vector<std::wstring>& ignores) {
    return std::find(ignores.begin(), ignores.end(), name) != ignores.end();
}

std::wstring joinPosix(const std::wstring& dir, const std::wstring& name) {
    if (name.empty()) return dir;
    if (dir.empty() || dir == L"/") return L"/" + name;
    return dir + (dir.back() == L'/' ? L"" : L"/") + name;
}

class LinuxFileWatcher final : public FileWatcher {
public:
    LinuxFileWatcher() = default;
    ~LinuxFileWatcher() override { stop(); }

    bool start(const std::wstring& rootDir, const WatchOptions& opt,
               std::function<void(std::vector<WatchEvent>)> onEvents) {
        root_ = el::fs::normalize(rootDir);
        opt_ = opt;
        onEvents_ = std::move(onEvents);
        if (!el::fs::isDirectory(root_)) return false;

        inotifyFd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (inotifyFd_ < 0) return false;

        if (pipe2(stopPipe_, O_NONBLOCK | O_CLOEXEC) != 0) {
            ::close(inotifyFd_);
            inotifyFd_ = -1;
            stopPipe_[0] = stopPipe_[1] = -1;
            return false;
        }

        addDirWatchRecursive(root_);
        if (wdToPath_.empty()) {
            cleanupFds();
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
            cleanupFds();
            return;
        }
        if (stopPipe_[1] >= 0) {
            const char b = 1;
            if (::write(stopPipe_[1], &b, 1) < 0) {}
        }
        if (worker_.joinable()) worker_.join();
        cleanupFds();
    }

private:
    void cleanupFds() {
        if (inotifyFd_ >= 0) {
            ::close(inotifyFd_);
            inotifyFd_ = -1;
        }
        if (stopPipe_[0] >= 0) {
            ::close(stopPipe_[0]);
            stopPipe_[0] = -1;
        }
        if (stopPipe_[1] >= 0) {
            ::close(stopPipe_[1]);
            stopPipe_[1] = -1;
        }
        wdToPath_.clear();
    }

    void addDirWatchRecursive(const std::wstring& dir) {
        const std::string utf8 = el::detail::wideToUtf8(dir);
        constexpr uint32_t kMask = IN_CREATE | IN_DELETE | IN_MODIFY | IN_CLOSE_WRITE |
                                   IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_Q_OVERFLOW;
        const int wd = inotify_add_watch(inotifyFd_, utf8.c_str(), kMask);
        if (wd < 0) return;
        wdToPath_[wd] = dir;
        if (!opt_.recursive) return;

        DIR* d = opendir(utf8.c_str());
        if (!d) return;
        while (const dirent* ent = readdir(d)) {
            const std::string name(ent->d_name);
            if (name == "." || name == "..") continue;
            const std::wstring wname = el::detail::utf8ToWide(name);
            if (isIgnoredName(wname, opt_.ignoreDirNames)) continue;
            const std::string fullUtf8 = utf8 + "/" + name;
            struct stat st{};
            // 不跟随 symlink 目录，避免环路
            if (lstat(fullUtf8.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                addDirWatchRecursive(joinPosix(dir, wname));
            }
        }
        closedir(d);
    }

    void flushPending(std::vector<WatchEvent>& batch) {
        if (batch.empty() || !onEvents_) {
            batch.clear();
            return;
        }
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

    void watchLoop() {
        alignas(struct inotify_event) char buf[65536];
        std::vector<WatchEvent> pending;
        std::unordered_map<uint32_t, std::pair<std::wstring, bool>> movedFrom;
        const int debounceMs = opt_.debounceMs > 0 ? opt_.debounceMs : 0;

        while (running_.load(std::memory_order_acquire)) {
            pollfd pfds[2] = {
                { stopPipe_[0], POLLIN, 0 },
                { inotifyFd_, POLLIN, 0 },
            };
            const int timeout = (!pending.empty() && debounceMs > 0) ? debounceMs : -1;
            const int pr = poll(pfds, 2, timeout);
            if (pr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (pr == 0) {
                // 去抖超时：将尚未配对的 MOVED_FROM 降级为 Deleted 后统一刷新
                for (auto& [cookie, info] : movedFrom) {
                    pending.push_back(WatchEvent{ WatchEventKind::Deleted, std::move(info.first), {}, info.second });
                }
                movedFrom.clear();
                flushPending(pending);
                continue;
            }
            if (pfds[0].revents & POLLIN) break;
            if (!(pfds[1].revents & POLLIN)) continue;

            while (true) {
                const ssize_t n = ::read(inotifyFd_, buf, sizeof(buf));
                if (n < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    running_.store(false, std::memory_order_release);
                    break;
                }
                if (n == 0) break;

                ssize_t off = 0;
                while (off < n) {
                    const auto* ev = reinterpret_cast<const struct inotify_event*>(buf + off);
                    off += static_cast<ssize_t>(sizeof(struct inotify_event) + ev->len);

                    if (ev->mask & IN_Q_OVERFLOW) {
                        pending.push_back(WatchEvent{ WatchEventKind::Overflow, root_, {}, true });
                        continue;
                    }
                    auto dirIt = wdToPath_.find(ev->wd);
                    if (dirIt == wdToPath_.end()) continue;
                    if (ev->mask & IN_IGNORED) {
                        wdToPath_.erase(dirIt);
                        continue;
                    }

                    const std::wstring name = ev->len > 0 ? el::detail::utf8ToWide(ev->name) : std::wstring();
                    if (!name.empty() && isIgnoredName(name, opt_.ignoreDirNames)) continue;
                    const std::wstring full = joinPosix(dirIt->second, name);
                    const bool isDir = (ev->mask & IN_ISDIR) != 0;

                    if (ev->mask & IN_MOVED_FROM) {
                        movedFrom[ev->cookie] = { full, isDir };
                    } else if (ev->mask & IN_MOVED_TO) {
                        if (isDir) addDirWatchRecursive(full);
                        auto mf = movedFrom.find(ev->cookie);
                        if (mf != movedFrom.end()) {
                            pending.push_back(WatchEvent{ WatchEventKind::Renamed, full,
                                                          std::move(mf->second.first), isDir });
                            movedFrom.erase(mf);
                        } else {
                            pending.push_back(WatchEvent{ WatchEventKind::Created, full, {}, isDir });
                        }
                    } else if (ev->mask & IN_CREATE) {
                        if (isDir) addDirWatchRecursive(full);
                        pending.push_back(WatchEvent{ WatchEventKind::Created, full, {}, isDir });
                    } else if (ev->mask & (IN_DELETE | IN_DELETE_SELF)) {
                        pending.push_back(WatchEvent{ WatchEventKind::Deleted, full, {}, isDir });
                    } else if (ev->mask & (IN_MODIFY | IN_CLOSE_WRITE)) {
                        pending.push_back(WatchEvent{ WatchEventKind::Modified, full, {}, isDir });
                    }
                }
            }
            if (debounceMs == 0) {
                for (auto& [cookie, info] : movedFrom) {
                    pending.push_back(WatchEvent{ WatchEventKind::Deleted, std::move(info.first), {}, info.second });
                }
                movedFrom.clear();
                flushPending(pending);
            }
        }
        flushPending(pending);
        running_.store(false, std::memory_order_release);
    }

    std::wstring root_;
    WatchOptions opt_;
    std::function<void(std::vector<WatchEvent>)> onEvents_;
    int inotifyFd_ = -1;
    int stopPipe_[2]{ -1, -1 };
    std::unordered_map<int, std::wstring> wdToPath_;
    std::atomic<bool> running_{ false };
    std::thread worker_;
};

}  // namespace

std::unique_ptr<FileWatcher> FileWatcher::create(const std::wstring& rootDir,
                                                 const WatchOptions& opt,
                                                 std::function<void(std::vector<WatchEvent>)> onEvents) {
    auto w = std::make_unique<LinuxFileWatcher>();
    if (!w->start(rootDir, opt, std::move(onEvents))) return nullptr;
    return w;
}

}  // namespace el::sys
