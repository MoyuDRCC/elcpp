// Windows ConPTY 本地伪终端实现（仅编入 el_plat_win）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "el/core/log.h"
#include "el/terminal/pty.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace el::terminal {
namespace {

std::wstring quoteWinArg(std::wstring_view s) {
    if (s.empty()) return L"\"\"";
    const bool needQuote = s.find_first_of(L" \t\"") != std::wstring_view::npos;
    if (!needQuote) return std::wstring(s);
    // 遵循 Windows CommandLineToArgvW 转义规则：引号前与结尾反斜杠需成倍转义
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

std::wstring defaultShellCommand() {
    // 优先探测 pwsh.exe，否则回退系统 cmd.exe
    wchar_t pathBuf[MAX_PATH]{};
    if (SearchPathW(nullptr, L"pwsh.exe", nullptr, MAX_PATH, pathBuf, nullptr) > 0) {
        return std::wstring(pathBuf);
    }
    if (SearchPathW(nullptr, L"cmd.exe", nullptr, MAX_PATH, pathBuf, nullptr) > 0) {
        return std::wstring(pathBuf);
    }
    return L"cmd.exe";
}

class WinPtyProcess final : public PtyProcess {
public:
    WinPtyProcess() = default;
    ~WinPtyProcess() override { close(); }

    bool start(const PtyOptions& opt) {
        HANDLE inRead = INVALID_HANDLE_VALUE;
        HANDLE inWrite = INVALID_HANDLE_VALUE;
        HANDLE outRead = INVALID_HANDLE_VALUE;
        HANDLE outWrite = INVALID_HANDLE_VALUE;

        if (!CreatePipe(&inRead, &inWrite, nullptr, 0) || !CreatePipe(&outRead, &outWrite, nullptr, 0)) {
            if (inRead != INVALID_HANDLE_VALUE) CloseHandle(inRead);
            if (inWrite != INVALID_HANDLE_VALUE) CloseHandle(inWrite);
            if (outRead != INVALID_HANDLE_VALUE) CloseHandle(outRead);
            if (outWrite != INVALID_HANDLE_VALUE) CloseHandle(outWrite);
            return false;
        }

        const SHORT cols = static_cast<SHORT>(std::clamp(opt.cols, 2, 1000));
        const SHORT rows = static_cast<SHORT>(std::clamp(opt.rows, 1, 500));
        COORD size{ cols, rows };
        HPCON hpc = nullptr;
        const HRESULT hr = CreatePseudoConsole(size, inRead, outWrite, 0, &hpc);
        // 子端管道句柄已转交 ConPTY，立即关闭父侧副本
        CloseHandle(inRead);
        CloseHandle(outWrite);
        if (FAILED(hr) || !hpc) {
            CloseHandle(inWrite);
            CloseHandle(outRead);
            el::logMessage(el::LogLevel::Error, "pty  ", "CreatePseudoConsole failed: 0x%08lx",
                           static_cast<unsigned long>(hr));
            return false;
        }

        SIZE_T attrSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
        std::vector<uint8_t> attrBuf(attrSize);
        auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
        if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) ||
            !UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, hpc, sizeof(HPCON), nullptr,
                                       nullptr)) {
            DeleteProcThreadAttributeList(attrList);
            ClosePseudoConsole(hpc);
            CloseHandle(inWrite);
            CloseHandle(outRead);
            return false;
        }

        std::wstring cmdLine = opt.command.empty() ? defaultShellCommand() : std::wstring(opt.command);
        if (cmdLine.find_first_of(L" \t\"") != std::wstring::npos && cmdLine.front() != L'"') {
            cmdLine = quoteWinArg(cmdLine);
        }
        for (const std::wstring& arg : opt.args) {
            cmdLine.push_back(L' ');
            cmdLine.append(quoteWinArg(arg));
        }

        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
        // 隔离父进程可能被重定向的标准句柄，确保子进程标准流绑定到 ConPTY
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = nullptr;
        si.StartupInfo.hStdOutput = nullptr;
        si.StartupInfo.hStdError = nullptr;
        si.lpAttributeList = attrList;
        PROCESS_INFORMATION pi{};
        const wchar_t* cwd = opt.workingDir.empty() ? nullptr : opt.workingDir.c_str();
        const BOOL ok = CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, FALSE,
                                       EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, nullptr, cwd,
                                       &si.StartupInfo, &pi);
        DeleteProcThreadAttributeList(attrList);
        if (!ok) {
            ClosePseudoConsole(hpc);
            CloseHandle(inWrite);
            CloseHandle(outRead);
            el::logMessage(el::LogLevel::Error, "pty  ", "CreateProcessW failed: %lu", GetLastError());
            return false;
        }

        CloseHandle(pi.hThread);
        hpc_ = hpc;
        inWrite_ = inWrite;
        outRead_ = outRead;
        process_ = pi.hProcess;
        alive_.store(true, std::memory_order_release);

        pauseEvent_ = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        reader_ = std::thread([this] { readLoop(); });
        return true;
    }

    bool write(std::string_view utf8Bytes) override {
        if (utf8Bytes.empty()) return true;
        std::lock_guard<std::mutex> lock(writeMu_);
        if (inWrite_ == INVALID_HANDLE_VALUE || stopped_.load(std::memory_order_acquire)) return false;
        size_t offset = 0;
        while (offset < utf8Bytes.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(65536u, utf8Bytes.size() - offset));
            DWORD written = 0;
            if (!WriteFile(inWrite_, utf8Bytes.data() + offset, chunk, &written, nullptr) || written == 0) {
                return false;
            }
            offset += written;
        }
        return true;
    }

    void resize(int cols, int rows) override {
        std::lock_guard<std::mutex> lock(ctrlMu_);
        if (!hpc_ || stopped_.load(std::memory_order_acquire)) return;
        const COORD sz{ static_cast<SHORT>(std::clamp(cols, 2, 1000)),
                        static_cast<SHORT>(std::clamp(rows, 1, 500)) };
        ResizePseudoConsole(hpc_, sz);
    }

    void setPaused(bool paused) override {
        paused_.store(paused, std::memory_order_release);
        if (pauseEvent_) {
            if (paused) ResetEvent(pauseEvent_);
            else SetEvent(pauseEvent_);
        }
    }

    void close() override {
        if (stopped_.exchange(true)) return;
        setPaused(false);

        HANDLE hOut = INVALID_HANDLE_VALUE;
        HANDLE hIn = INVALID_HANDLE_VALUE;
        HPCON hpc = nullptr;
        {
            std::lock_guard<std::mutex> wlock(writeMu_);
            hIn = std::exchange(inWrite_, INVALID_HANDLE_VALUE);
        }
        {
            std::lock_guard<std::mutex> clock(ctrlMu_);
            hpc = std::exchange(hpc_, nullptr);
            hOut = std::exchange(outRead_, INVALID_HANDLE_VALUE);
        }
        if (hIn != INVALID_HANDLE_VALUE) CloseHandle(hIn);
        // 先关闭伪终端，促使 ConPTY 释放写端并让读线程从 ReadFile 安全返回，再 join 后关闭 outRead 句柄（避免句柄复用竞态）
        if (hpc) ClosePseudoConsole(hpc);

        if (reader_.joinable()) reader_.join();
        if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);

        if (process_ != INVALID_HANDLE_VALUE) {
            if (WaitForSingleObject(process_, 150) == WAIT_TIMEOUT) {
                TerminateProcess(process_, 1);
                WaitForSingleObject(process_, 200);
            }
            DWORD code = 0;
            if (GetExitCodeProcess(process_, &code)) exitCode_.store(static_cast<int>(code));
            CloseHandle(process_);
            process_ = INVALID_HANDLE_VALUE;
        }
        if (pauseEvent_) {
            CloseHandle(pauseEvent_);
            pauseEvent_ = nullptr;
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
    void readLoop() {
        char buf[16384];
        for (;;) {
            if (stopped_.load(std::memory_order_acquire)) break;
            if (paused_.load(std::memory_order_acquire) && pauseEvent_) {
                WaitForSingleObject(pauseEvent_, INFINITE);
                continue;
            }
            HANDLE hOut = INVALID_HANDLE_VALUE;
            {
                std::lock_guard<std::mutex> lock(ctrlMu_);
                hOut = outRead_;
            }
            if (hOut == INVALID_HANDLE_VALUE) break;
            DWORD bytesRead = 0;
            if (!ReadFile(hOut, buf, sizeof(buf), &bytesRead, nullptr) || bytesRead == 0) {
                break;
            }
            std::function<void(std::string_view)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = onOutput_;
            }
            if (cb) cb(std::string_view(buf, bytesRead));
        }

        if (process_ != INVALID_HANDLE_VALUE && !stopped_.load(std::memory_order_acquire)) {
            WaitForSingleObject(process_, 500);
            DWORD code = 0;
            if (GetExitCodeProcess(process_, &code) && code != STILL_ACTIVE) {
                exitCode_.store(static_cast<int>(code), std::memory_order_release);
            }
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

    HPCON hpc_ = nullptr;
    HANDLE inWrite_ = INVALID_HANDLE_VALUE;
    HANDLE outRead_ = INVALID_HANDLE_VALUE;
    HANDLE process_ = INVALID_HANDLE_VALUE;
    HANDLE pauseEvent_ = nullptr;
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
    auto pty = std::make_unique<WinPtyProcess>();
    if (!pty->start(opt)) return nullptr;
    return pty;
}

}  // namespace el::terminal
