// Linux POSIX openpty/forkpty 本地伪终端实现（仅编入 el_plat_linux）。
#include "el/core/log.h"
#include "el/terminal/pty.h"
#include "utf.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace el::terminal {
namespace {

class PosixPtyProcess final : public PtyProcess {
public:
    PosixPtyProcess() = default;
    ~PosixPtyProcess() override { close(); }

    bool start(const PtyOptions& opt) {
        if (pipe2(wakePipe_, O_NONBLOCK | O_CLOEXEC) != 0) {
            wakePipe_[0] = -1;
            wakePipe_[1] = -1;
            return false;
        }
        struct winsize ws{};
        ws.ws_col = static_cast<unsigned short>(std::clamp(opt.cols, 2, 1000));
        ws.ws_row = static_cast<unsigned short>(std::clamp(opt.rows, 1, 500));

        // 在 forkpty 之前于父进程完成全部字符串与 argv 堆分配，确保子进程在 fork→exec 间严格 async-signal-safe
        const std::string cwd = opt.workingDir.empty() ? std::string() : el::detail::wideToUtf8(opt.workingDir);
        const char* envShell = std::getenv("SHELL");
        const std::string cmd = opt.command.empty()
                                    ? std::string((envShell && *envShell) ? envShell : "/bin/sh")
                                    : el::detail::wideToUtf8(opt.command);
        std::vector<std::string> argStore;
        argStore.reserve(opt.args.size() + 1);
        argStore.push_back(cmd);
        for (const auto& a : opt.args) argStore.push_back(el::detail::wideToUtf8(a));
        std::vector<char*> argv;
        argv.reserve(argStore.size() + 1);
        for (auto& s : argStore) argv.push_back(s.data());
        argv.push_back(nullptr);

        int master = -1;
        pid_t pid = forkpty(&master, nullptr, nullptr, &ws);
        if (pid < 0) {
            ::close(wakePipe_[0]);
            ::close(wakePipe_[1]);
            wakePipe_[0] = wakePipe_[1] = -1;
            el::logMessage(el::LogLevel::Error, "pty  ", "forkpty failed: %s", std::strerror(errno));
            return false;
        }
        if (pid == 0) {
            // 子进程（仅调用 async-signal-safe 接口，不触发堆分配）
            setenv("TERM", "xterm-256color", 1);
            setenv("COLORTERM", "truecolor", 1);
            if (!cwd.empty()) {
                if (chdir(cwd.c_str()) != 0) {}
            }
            execvp(cmd.c_str(), argv.data());
            _exit(127);
        }

        const int flags = fcntl(master, F_GETFL, 0);
        if (flags >= 0) fcntl(master, F_SETFL, flags | O_NONBLOCK);
        fcntl(master, F_SETFD, FD_CLOEXEC);

        masterFd_ = master;
        childPid_ = pid;
        alive_.store(true, std::memory_order_release);
        reader_ = std::thread([this] { readLoop(); });
        return true;
    }

    bool write(std::string_view utf8Bytes) override {
        if (utf8Bytes.empty()) return true;
        std::lock_guard<std::mutex> lock(writeMu_);
        if (masterFd_ < 0 || stopped_.load(std::memory_order_acquire)) return false;
        size_t off = 0;
        while (off < utf8Bytes.size()) {
            const ssize_t n = ::write(masterFd_, utf8Bytes.data() + off, utf8Bytes.size() - off);
            if (n > 0) {
                off += static_cast<size_t>(n);
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct pollfd pfd{ masterFd_, POLLOUT, 0 };
                poll(&pfd, 1, 50);
            } else {
                return false;
            }
        }
        return true;
    }

    void resize(int cols, int rows) override {
        std::lock_guard<std::mutex> lock(ctrlMu_);
        if (masterFd_ < 0 || stopped_.load(std::memory_order_acquire)) return;
        struct winsize ws{};
        ws.ws_col = static_cast<unsigned short>(std::clamp(cols, 2, 1000));
        ws.ws_row = static_cast<unsigned short>(std::clamp(rows, 1, 500));
        ioctl(masterFd_, TIOCSWINSZ, &ws);
    }

    void setPaused(bool paused) override {
        paused_.store(paused, std::memory_order_release);
        wakeReader();
    }

    void close() override {
        if (stopped_.exchange(true)) return;
        wakeReader();
        if (reader_.joinable()) reader_.join();

        {
            std::lock_guard<std::mutex> lock(ctrlMu_);
            if (masterFd_ >= 0) {
                ::close(masterFd_);
                masterFd_ = -1;
            }
        }
        if (wakePipe_[0] >= 0) {
            ::close(wakePipe_[0]);
            wakePipe_[0] = -1;
        }
        if (wakePipe_[1] >= 0) {
            ::close(wakePipe_[1]);
            wakePipe_[1] = -1;
        }
        if (childPid_ > 0) {
            int status = 0;
            if (waitpid(childPid_, &status, WNOHANG) == 0) {
                kill(childPid_, SIGHUP);
                usleep(50000);
                if (waitpid(childPid_, &status, WNOHANG) == 0) {
                    kill(childPid_, SIGKILL);
                    waitpid(childPid_, &status, 0);
                }
            }
            if (WIFEXITED(status)) exitCode_.store(WEXITSTATUS(status));
            else if (WIFSIGNALED(status)) exitCode_.store(128 + WTERMSIG(status));
            childPid_ = -1;
        }
        alive_.store(false, std::memory_order_release);
    }

    bool isAlive() const override { return alive_.load(std::memory_order_acquire); }
    int exitCode() const override { return exitCode_.load(std::memory_order_acquire); }

    void setOnOutput(std::function<void(std::string_view)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onOutput_ = std::move(cb);
    }

    void setOnExit(std::function<void(int exitCode)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onExit_ = std::move(cb);
    }

private:
    void wakeReader() {
        if (wakePipe_[1] >= 0) {
            char b = 1;
            const ssize_t ignored = ::write(wakePipe_[1], &b, 1);
            (void)ignored;
        }
    }

    void readLoop() {
        char buf[16384];
        for (;;) {
            if (stopped_.load(std::memory_order_acquire)) break;
            const bool paused = paused_.load(std::memory_order_acquire);
            struct pollfd fds[2]{
                { wakePipe_[0], POLLIN, 0 },
                { paused ? -1 : masterFd_, POLLIN, 0 },
            };
            const int rc = poll(fds, 2, -1);
            if (rc < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (fds[0].revents & POLLIN) {
                char drain[64];
                while (::read(wakePipe_[0], drain, sizeof(drain)) > 0) {}
                if (stopped_.load(std::memory_order_acquire)) break;
            }
            if (paused) continue;
            if (fds[1].revents & POLLIN) {
                for (;;) {
                    const ssize_t n = ::read(masterFd_, buf, sizeof(buf));
                    if (n > 0) {
                        std::function<void(std::string_view)> cb;
                        {
                            std::lock_guard<std::mutex> lock(cbMu_);
                            cb = onOutput_;
                        }
                        if (cb) cb(std::string_view(buf, static_cast<size_t>(n)));
                    } else if (n == 0) {
                        goto done;
                    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    } else if (errno == EINTR) {
                        continue;
                    } else {
                        goto done;
                    }
                }
            } else if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                break;
            }
        }
    done:
        if (childPid_ > 0 && !stopped_.load(std::memory_order_acquire)) {
            int status = 0;
            if (waitpid(childPid_, &status, 0) > 0) {
                if (WIFEXITED(status)) exitCode_.store(WEXITSTATUS(status), std::memory_order_release);
                else if (WIFSIGNALED(status)) exitCode_.store(128 + WTERMSIG(status), std::memory_order_release);
            }
            childPid_ = -1;
        }
        alive_.store(false, std::memory_order_release);
        if (!stopped_.load(std::memory_order_acquire)) {
            std::function<void(int)> exitCb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                exitCb = onExit_;
            }
            if (exitCb) exitCb(exitCode_.load(std::memory_order_acquire));
        }
    }

    int masterFd_ = -1;
    int wakePipe_[2]{ -1, -1 };
    pid_t childPid_ = -1;
    std::thread reader_;
    std::mutex writeMu_;
    std::mutex ctrlMu_;
    std::mutex cbMu_;
    std::atomic<bool> stopped_{ false };
    std::atomic<bool> paused_{ false };
    std::atomic<bool> alive_{ false };
    std::atomic<int> exitCode_{ 0 };
    std::function<void(std::string_view)> onOutput_;
    std::function<void(int)> onExit_;
};

}  // namespace

std::unique_ptr<PtyProcess> PtyProcess::spawn(const PtyOptions& opt) {
    auto pty = std::make_unique<PosixPtyProcess>();
    if (!pty->start(opt)) return nullptr;
    return pty;
}

}  // namespace el::terminal
