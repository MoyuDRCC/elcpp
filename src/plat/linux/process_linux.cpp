// Linux 无 TTY 异步子进程实现（管道 + 独立进程组清理，仅编入 el_plat_linux）。
#include "el/sys/process.h"
#include "utf.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern char** environ;

namespace el::sys {
namespace {

class PosixChildProcess final : public ChildProcess {
public:
    PosixChildProcess() = default;
    ~PosixChildProcess() override { kill(); }

    bool start(const ProcessOptions& opt) {
        if (opt.command.empty()) return false;

        int inPipe[2]{ -1, -1 };
        int outPipe[2]{ -1, -1 };
        int errPipe[2]{ -1, -1 };
        if (pipe2(inPipe, O_CLOEXEC) != 0 ||
            pipe2(outPipe, O_CLOEXEC) != 0 ||
            pipe2(errPipe, O_CLOEXEC) != 0) {
            closePair(inPipe);
            closePair(outPipe);
            closePair(errPipe);
            return false;
        }

        // 在 fork 前完成所有字符串与 argv/envp 构造，保证子进程 fork→exec 期间零堆分配
        const std::string cmd = el::detail::wideToUtf8(opt.command);
        const std::string cwd = opt.workingDir.empty() ? std::string() : el::detail::wideToUtf8(opt.workingDir);
        std::vector<std::string> argStore;
        argStore.reserve(opt.args.size() + 1);
        argStore.push_back(cmd);
        for (const auto& a : opt.args) argStore.push_back(el::detail::wideToUtf8(a));
        std::vector<char*> argv;
        argv.reserve(argStore.size() + 1);
        for (auto& s : argStore) argv.push_back(s.data());
        argv.push_back(nullptr);

        const bool customEnv = !opt.inheritEnv || !opt.envOverrides.empty();
        std::vector<std::string> envStore;
        std::vector<char*> envp;
        if (customEnv) {
            std::map<std::string, std::string> envMap;
            if (opt.inheritEnv && environ) {
                for (char** p = environ; *p; ++p) {
                    const std::string entry(*p);
                    const size_t eq = entry.find('=');
                    if (eq != std::string::npos) envMap[entry.substr(0, eq)] = entry.substr(eq + 1);
                }
            }
            for (const auto& [k, v] : opt.envOverrides) {
                const std::string ku = el::detail::wideToUtf8(k);
                const std::string vu = el::detail::wideToUtf8(v);
                if (vu.empty()) envMap.erase(ku);
                else envMap[ku] = vu;
            }
            envStore.reserve(envMap.size());
            envp.reserve(envMap.size() + 1);
            for (const auto& [k, v] : envMap) {
                envStore.push_back(k + "=" + v);
                envp.push_back(envStore.back().data());
            }
            envp.push_back(nullptr);
        }

        const pid_t pid = fork();
        if (pid < 0) {
            closePair(inPipe);
            closePair(outPipe);
            closePair(errPipe);
            return false;
        }
        if (pid == 0) {
            setpgid(0, 0);
            dup2(inPipe[0], STDIN_FILENO);
            dup2(outPipe[1], STDOUT_FILENO);
            dup2(errPipe[1], STDERR_FILENO);
            closePair(inPipe);
            closePair(outPipe);
            closePair(errPipe);
            if (!cwd.empty()) {
                if (chdir(cwd.c_str()) != 0) _exit(126);
            }
            if (customEnv) environ = envp.data();
            execvp(cmd.c_str(), argv.data());
            _exit(127);
        }

        // 确保父进程也尝试置组，消除 fork/exec 竞态窗口
        setpgid(pid, pid);
        ::close(inPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[1]);

        pid_ = pid;
        inWrite_ = inPipe[1];
        outRead_ = outPipe[0];
        errRead_ = errPipe[0];
        alive_.store(true, std::memory_order_release);

        outThread_ = std::thread([this] { readStream(outRead_, true); });
        errThread_ = std::thread([this] { readStream(errRead_, false); });
        waitThread_ = std::thread([this] { waitLoop(); });
        return true;
    }

    bool writeStdin(std::string_view bytes) override {
        if (bytes.empty()) return true;
        std::lock_guard<std::mutex> lock(writeMu_);
        if (inWrite_ < 0) return false;
        size_t off = 0;
        while (off < bytes.size()) {
            const ssize_t n = ::write(inWrite_, bytes.data() + off, bytes.size() - off);
            if (n > 0) {
                off += static_cast<size_t>(n);
            } else if (errno == EINTR) {
                continue;
            } else {
                return false;
            }
        }
        return true;
    }

    void closeStdin() override {
        std::lock_guard<std::mutex> lock(writeMu_);
        if (inWrite_ >= 0) {
            ::close(inWrite_);
            inWrite_ = -1;
        }
    }

    static void joinOrDetach(std::thread& t) {
        if (!t.joinable()) return;
        if (t.get_id() == std::this_thread::get_id()) t.detach();
        else t.join();
    }

    void kill() override {
        closeStdin();
        if (pid_ > 0 && alive_.load(std::memory_order_acquire)) {
            ::kill(-pid_, SIGKILL);
        }
        joinOrDetach(waitThread_);
        joinOrDetach(outThread_);
        joinOrDetach(errThread_);
        if (outRead_ >= 0) {
            ::close(outRead_);
            outRead_ = -1;
        }
        if (errRead_ >= 0) {
            ::close(errRead_);
            errRead_ = -1;
        }
    }

    bool wait(int timeoutMs) override {
        {
            std::unique_lock<std::mutex> lock(exitMu_);
            if (timeoutMs < 0) {
                exitCv_.wait(lock, [this] { return !alive_.load(std::memory_order_acquire); });
            } else {
                const bool done = exitCv_.wait_for(
                    lock, std::chrono::milliseconds(timeoutMs),
                    [this] { return !alive_.load(std::memory_order_acquire); });
                if (!done) return false;
            }
        }
        joinOrDetach(waitThread_);
        joinOrDetach(outThread_);
        joinOrDetach(errThread_);
        return true;
    }

    bool isAlive() const override { return alive_.load(std::memory_order_acquire); }
    int exitCode() const override { return exitCode_.load(std::memory_order_acquire); }
    uint64_t pid() const override { return pid_ > 0 ? static_cast<uint64_t>(pid_) : 0; }

    void setOnStdout(std::function<void(std::string_view)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onStdout_ = std::move(cb);
    }
    void setOnStderr(std::function<void(std::string_view)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onStderr_ = std::move(cb);
    }
    void setOnExit(std::function<void(int)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onExit_ = std::move(cb);
    }

private:
    static void closePair(int fds[2]) {
        if (fds[0] >= 0) {
            ::close(fds[0]);
            fds[0] = -1;
        }
        if (fds[1] >= 0) {
            ::close(fds[1]);
            fds[1] = -1;
        }
    }

    void readStream(int fd, bool isStdout) {
        char buf[16384];
        while (fd >= 0) {
            const ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            std::function<void(std::string_view)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = isStdout ? onStdout_ : onStderr_;
            }
            if (cb) cb(std::string_view(buf, static_cast<size_t>(n)));
        }
    }

    void waitLoop() {
        int status = 0;
        while (pid_ > 0) {
            const pid_t rc = waitpid(pid_, &status, 0);
            if (rc < 0 && errno == EINTR) continue;
            break;
        }
        int code = 0;
        if (WIFEXITED(status)) code = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);
        exitCode_.store(code, std::memory_order_release);
        if (outThread_.joinable()) outThread_.join();
        if (errThread_.joinable()) errThread_.join();
        {
            std::lock_guard<std::mutex> lock(exitMu_);
            alive_.store(false, std::memory_order_release);
        }
        exitCv_.notify_all();
        std::function<void(int)> cb;
        {
            std::lock_guard<std::mutex> lock(cbMu_);
            cb = onExit_;
        }
        if (cb) cb(code);
    }

    pid_t pid_ = -1;
    int inWrite_ = -1;
    int outRead_ = -1;
    int errRead_ = -1;
    std::atomic<bool> alive_{ false };
    std::atomic<int> exitCode_{ 0 };

    std::mutex writeMu_;
    std::mutex exitMu_;
    std::condition_variable exitCv_;
    std::mutex cbMu_;
    std::function<void(std::string_view)> onStdout_;
    std::function<void(std::string_view)> onStderr_;
    std::function<void(int)> onExit_;

    std::thread outThread_;
    std::thread errThread_;
    std::thread waitThread_;
};

}  // namespace

std::unique_ptr<ChildProcess> ChildProcess::spawn(const ProcessOptions& opt) {
    auto p = std::make_unique<PosixChildProcess>();
    if (!p->start(opt)) return nullptr;
    return p;
}

}  // namespace el::sys
