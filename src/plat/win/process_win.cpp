// Windows 无 TTY 异步子进程实现（匿名管道 + Job Object 进程树级联清理，仅编入 el_plat_win）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "el/sys/process.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace el::sys {
namespace {

std::wstring quoteWinArg(std::wstring_view s) {
    if (s.empty()) return L"\"\"";
    const bool needQuote = s.find_first_of(L" \t\"") != std::wstring_view::npos;
    if (!needQuote) return std::wstring(s);
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : s) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            if (backslashes > 0) {
                out.append(backslashes, L'\\');
                backslashes = 0;
            }
            out.push_back(c);
        }
    }
    if (backslashes > 0) out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

struct CiLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; ++i) {
            const wchar_t ca = std::towupper(a[i]);
            const wchar_t cb = std::towupper(b[i]);
            if (ca != cb) return ca < cb;
        }
        return a.size() < b.size();
    }
};

std::vector<wchar_t> buildEnvBlock(const ProcessOptions& opt) {
    std::map<std::wstring, std::wstring, CiLess> env;
    if (opt.inheritEnv) {
        wchar_t* raw = GetEnvironmentStringsW();
        if (raw) {
            for (const wchar_t* p = raw; *p != L'\0';) {
                const std::wstring entry(p);
                p += entry.size() + 1;
                const size_t eq = entry.find(L'=', 1);  // 跳过 Win32 '=C:' 类隐藏驱动器工作目录键
                if (eq != std::wstring::npos) {
                    env[entry.substr(0, eq)] = entry.substr(eq + 1);
                }
            }
            FreeEnvironmentStringsW(raw);
        }
    }
    for (const auto& [k, v] : opt.envOverrides) {
        if (v.empty()) env.erase(k);
        else env[k] = v;
    }
    std::vector<wchar_t> block;
    for (const auto& [k, v] : env) {
        block.insert(block.end(), k.begin(), k.end());
        block.push_back(L'=');
        block.insert(block.end(), v.begin(), v.end());
        block.push_back(L'\0');
    }
    if (block.empty()) block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

class WinChildProcess final : public ChildProcess {
public:
    WinChildProcess() = default;
    ~WinChildProcess() override { kill(); }

    bool start(const ProcessOptions& opt) {
        if (opt.command.empty()) return false;

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE inRead = INVALID_HANDLE_VALUE, inWrite = INVALID_HANDLE_VALUE;
        HANDLE outRead = INVALID_HANDLE_VALUE, outWrite = INVALID_HANDLE_VALUE;
        HANDLE errRead = INVALID_HANDLE_VALUE, errWrite = INVALID_HANDLE_VALUE;
        if (!CreatePipe(&inRead, &inWrite, &sa, 0) ||
            !CreatePipe(&outRead, &outWrite, &sa, 0) ||
            !CreatePipe(&errRead, &errWrite, &sa, 0)) {
            closeIfValid(inRead);
            closeIfValid(inWrite);
            closeIfValid(outRead);
            closeIfValid(outWrite);
            closeIfValid(errRead);
            closeIfValid(errWrite);
            return false;
        }
        // 父进程持有的端禁止被子进程继承，防止管道写端/读端永不关闭
        SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
            jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        }

        std::wstring cmdLine = opt.command;
        if (cmdLine.find_first_of(L" \t\"") != std::wstring::npos && cmdLine.front() != L'"') {
            cmdLine = quoteWinArg(cmdLine);
        }
        for (const auto& a : opt.args) {
            cmdLine.push_back(L' ');
            cmdLine.append(quoteWinArg(a));
        }

        std::vector<wchar_t> envBlock;
        void* envPtr = nullptr;
        DWORD createFlags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
        if (!opt.inheritEnv || !opt.envOverrides.empty()) {
            envBlock = buildEnvBlock(opt);
            envPtr = envBlock.data();
        }

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inRead;
        si.hStdOutput = outWrite;
        si.hStdError = errWrite;

        PROCESS_INFORMATION pi{};
        const wchar_t* cwd = opt.workingDir.empty() ? nullptr : opt.workingDir.c_str();
        const BOOL ok = CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, TRUE, createFlags,
                                       envPtr, cwd, &si, &pi);
        CloseHandle(inRead);
        CloseHandle(outWrite);
        CloseHandle(errWrite);
        if (!ok) {
            CloseHandle(inWrite);
            CloseHandle(outRead);
            CloseHandle(errRead);
            if (job) CloseHandle(job);
            return false;
        }

        if (job) AssignProcessToJobObject(job, pi.hProcess);
        CloseHandle(pi.hThread);

        job_ = job;
        hProc_ = pi.hProcess;
        pid_ = pi.dwProcessId;
        inWrite_ = inWrite;
        outRead_ = outRead;
        errRead_ = errRead;
        alive_.store(true, std::memory_order_release);

        outThread_ = std::thread([this] { readStream(outRead_, true); });
        errThread_ = std::thread([this] { readStream(errRead_, false); });
        waitThread_ = std::thread([this] { waitLoop(); });
        return true;
    }

    bool writeStdin(std::string_view bytes) override {
        if (bytes.empty()) return true;
        std::lock_guard<std::mutex> lock(writeMu_);
        if (inWrite_ == INVALID_HANDLE_VALUE) return false;
        size_t off = 0;
        while (off < bytes.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - off, 65536u));
            DWORD written = 0;
            if (!WriteFile(inWrite_, bytes.data() + off, chunk, &written, nullptr) || written == 0) {
                return false;
            }
            off += written;
        }
        return true;
    }

    void closeStdin() override {
        std::lock_guard<std::mutex> lock(writeMu_);
        closeIfValid(inWrite_);
    }

    static void joinOrDetach(std::thread& t) {
        if (!t.joinable()) return;
        if (t.get_id() == std::this_thread::get_id()) t.detach();
        else t.join();
    }

    void kill() override {
        closeStdin();
        if (job_) {
            TerminateJobObject(job_, 1);
        } else if (hProc_ != INVALID_HANDLE_VALUE) {
            TerminateProcess(hProc_, 1);
        }
        joinOrDetach(waitThread_);
        joinOrDetach(outThread_);
        joinOrDetach(errThread_);
        closeIfValid(outRead_);
        closeIfValid(errRead_);
        closeIfValid(hProc_);
        if (job_) {
            CloseHandle(job_);
            job_ = nullptr;
        }
    }

    bool wait(int timeoutMs) override {
        if (hProc_ == INVALID_HANDLE_VALUE) return true;
        const DWORD ms = timeoutMs < 0 ? INFINITE : static_cast<DWORD>(timeoutMs);
        const DWORD rc = WaitForSingleObject(hProc_, ms);
        if (rc == WAIT_OBJECT_0) {
            joinOrDetach(waitThread_);
            joinOrDetach(outThread_);
            joinOrDetach(errThread_);
            return true;
        }
        return false;
    }

    bool isAlive() const override { return alive_.load(std::memory_order_acquire); }
    int exitCode() const override { return exitCode_.load(std::memory_order_acquire); }
    uint64_t pid() const override { return pid_; }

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
    static void closeIfValid(HANDLE& h) {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    }

    void readStream(HANDLE pipe, bool isStdout) {
        char buf[16384];
        while (true) {
            DWORD n = 0;
            if (!ReadFile(pipe, buf, sizeof(buf), &n, nullptr) || n == 0) break;
            std::function<void(std::string_view)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = isStdout ? onStdout_ : onStderr_;
            }
            if (cb) cb(std::string_view(buf, n));
        }
    }

    void waitLoop() {
        WaitForSingleObject(hProc_, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(hProc_, &code);
        exitCode_.store(static_cast<int>(code), std::memory_order_release);
        alive_.store(false, std::memory_order_release);
        if (outThread_.joinable()) outThread_.join();
        if (errThread_.joinable()) errThread_.join();
        std::function<void(int)> cb;
        {
            std::lock_guard<std::mutex> lock(cbMu_);
            cb = onExit_;
        }
        if (cb) cb(static_cast<int>(code));
    }

    HANDLE job_ = nullptr;
    HANDLE hProc_ = INVALID_HANDLE_VALUE;
    HANDLE inWrite_ = INVALID_HANDLE_VALUE;
    HANDLE outRead_ = INVALID_HANDLE_VALUE;
    HANDLE errRead_ = INVALID_HANDLE_VALUE;
    uint64_t pid_ = 0;
    std::atomic<bool> alive_{ false };
    std::atomic<int> exitCode_{ 0 };

    std::mutex writeMu_;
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
    auto p = std::make_unique<WinChildProcess>();
    if (!p->start(opt)) return nullptr;
    return p;
}

}  // namespace el::sys
