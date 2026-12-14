// Windows 本地 IPC（TCP 回环 + NamedPipe）异步字节流传输实现（仅编入 el_plat_win）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <sddl.h>

#include "el/sys/ipc.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace el::sys {
namespace {

struct WinsockGuard {
    WinsockGuard() {
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinsockGuard() { WSACleanup(); }
};

void ensureWinsock() {
    static WinsockGuard guard;
}

class WinTcpStream final : public ByteStream {
public:
    explicit WinTcpStream(SOCKET sock) : sock_(sock) {
        if (sock_ != INVALID_SOCKET) {
            open_.store(true, std::memory_order_release);
            reader_ = std::thread([this] { readLoop(); });
        }
    }
    ~WinTcpStream() override { close(); }

    bool write(std::string_view bytes) override {
        if (bytes.empty()) return true;
        std::lock_guard<std::mutex> lock(writeMu_);
        if (!open_.load(std::memory_order_acquire) || sock_ == INVALID_SOCKET) return false;
        size_t off = 0;
        while (off < bytes.size()) {
            const int chunk = static_cast<int>(std::min<size_t>(bytes.size() - off, 65536u));
            const int sent = ::send(sock_, bytes.data() + off, chunk, 0);
            if (sent <= 0) return false;
            off += static_cast<size_t>(sent);
        }
        return true;
    }

    void close() override {
        const bool wasOpen = open_.exchange(false, std::memory_order_acq_rel);
        SOCKET s = INVALID_SOCKET;
        {
            std::lock_guard<std::mutex> lock(writeMu_);
            s = sock_;
            sock_ = INVALID_SOCKET;
        }
        if (s != INVALID_SOCKET) {
            shutdown(s, SD_BOTH);
            closesocket(s);
        }
        if (reader_.joinable()) {
            if (std::this_thread::get_id() == reader_.get_id()) reader_.detach();
            else reader_.join();
        }
        if (wasOpen) notifyClosed();
    }

    bool isOpen() const override { return open_.load(std::memory_order_acquire); }

    void setOnData(std::function<void(std::string_view)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onData_ = std::move(cb);
    }
    void setOnClose(std::function<void()> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onClose_ = std::move(cb);
    }

private:
    void notifyClosed() {
        if (closeNotified_.exchange(true, std::memory_order_acq_rel)) return;
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(cbMu_);
            cb = onClose_;
        }
        if (cb) cb();
    }

    void readLoop() {
        char buf[16384];
        while (open_.load(std::memory_order_acquire)) {
            const SOCKET s = sock_;
            if (s == INVALID_SOCKET) break;
            const int n = ::recv(s, buf, sizeof(buf), 0);
            if (n <= 0) break;
            std::function<void(std::string_view)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = onData_;
            }
            if (cb) cb(std::string_view(buf, static_cast<size_t>(n)));
        }
        open_.store(false, std::memory_order_release);
        notifyClosed();
    }

    SOCKET sock_ = INVALID_SOCKET;
    std::atomic<bool> open_{ false };
    std::atomic<bool> closeNotified_{ false };
    std::mutex writeMu_;
    std::mutex cbMu_;
    std::function<void(std::string_view)> onData_;
    std::function<void()> onClose_;
    std::thread reader_;
};

class WinPipeStream final : public ByteStream {
public:
    explicit WinPipeStream(HANDLE pipe) : pipe_(pipe) {
        if (pipe_ != INVALID_HANDLE_VALUE) {
            stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            open_.store(true, std::memory_order_release);
            reader_ = std::thread([this] { readLoop(); });
        }
    }
    ~WinPipeStream() override { close(); }

    bool write(std::string_view bytes) override {
        if (bytes.empty()) return true;
        std::lock_guard<std::mutex> lock(writeMu_);
        if (!open_.load(std::memory_order_acquire) || pipe_ == INVALID_HANDLE_VALUE) return false;
        size_t off = 0;
        while (off < bytes.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - off, 65536u));
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            DWORD written = 0;
            BOOL ok = WriteFile(pipe_, bytes.data() + off, chunk, &written, &ov);
            if (!ok) {
                if (GetLastError() == ERROR_IO_PENDING) {
                    ok = GetOverlappedResult(pipe_, &ov, &written, TRUE);
                }
            }
            CloseHandle(ov.hEvent);
            if (!ok || written == 0) return false;
            off += written;
        }
        return true;
    }

    void close() override {
        const bool wasOpen = open_.exchange(false, std::memory_order_acq_rel);
        if (stopEvent_) SetEvent(stopEvent_);
        if (pipe_ != INVALID_HANDLE_VALUE) CancelIoEx(pipe_, nullptr);
        if (reader_.joinable()) {
            if (std::this_thread::get_id() == reader_.get_id()) reader_.detach();
            else reader_.join();
        }
        {
            std::lock_guard<std::mutex> lock(writeMu_);
            if (pipe_ != INVALID_HANDLE_VALUE) {
                CloseHandle(pipe_);
                pipe_ = INVALID_HANDLE_VALUE;
            }
        }
        if (stopEvent_) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
        if (wasOpen) notifyClosed();
    }

    bool isOpen() const override { return open_.load(std::memory_order_acquire); }

    void setOnData(std::function<void(std::string_view)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onData_ = std::move(cb);
    }
    void setOnClose(std::function<void()> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onClose_ = std::move(cb);
    }

private:
    void notifyClosed() {
        if (closeNotified_.exchange(true, std::memory_order_acq_rel)) return;
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(cbMu_);
            cb = onClose_;
        }
        if (cb) cb();
    }

    void readLoop() {
        HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        char buf[16384];
        while (open_.load(std::memory_order_acquire) && ioEvent) {
            ResetEvent(ioEvent);
            OVERLAPPED ov{};
            ov.hEvent = ioEvent;
            DWORD n = 0;
            BOOL ok = ReadFile(pipe_, buf, sizeof(buf), &n, &ov);
            if (!ok) {
                if (GetLastError() != ERROR_IO_PENDING) break;
                HANDLE hs[2] = { stopEvent_, ioEvent };
                if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) break;
                if (!GetOverlappedResult(pipe_, &ov, &n, FALSE)) break;
            }
            if (n == 0) break;
            std::function<void(std::string_view)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = onData_;
            }
            if (cb) cb(std::string_view(buf, n));
        }
        if (ioEvent) CloseHandle(ioEvent);
        open_.store(false, std::memory_order_release);
        notifyClosed();
    }

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> open_{ false };
    std::atomic<bool> closeNotified_{ false };
    std::mutex writeMu_;
    std::mutex cbMu_;
    std::function<void(std::string_view)> onData_;
    std::function<void()> onClose_;
    std::thread reader_;
};

class WinTcpServer final : public ByteStreamServer {
public:
    bool start(const IpcEndpoint& ep) {
        ensureWinsock();
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        const std::string portStr = std::to_string(ep.port);
        addrinfo* res = nullptr;
        if (getaddrinfo(ep.host.empty() ? "127.0.0.1" : ep.host.c_str(), portStr.c_str(), &hints, &res) != 0) {
            return false;
        }
        SOCKET ls = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (ls == INVALID_SOCKET) {
            freeaddrinfo(res);
            return false;
        }
        BOOL reuse = TRUE;
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        if (bind(ls, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0 || ::listen(ls, SOMAXCONN) != 0) {
            closesocket(ls);
            freeaddrinfo(res);
            return false;
        }
        freeaddrinfo(res);

        sockaddr_in sa{};
        int slen = sizeof(sa);
        if (getsockname(ls, reinterpret_cast<sockaddr*>(&sa), &slen) == 0) {
            port_ = ntohs(sa.sin_port);
        }
        listenSock_ = ls;
        listening_.store(true, std::memory_order_release);
        acceptThread_ = std::thread([this] { acceptLoop(); });
        return true;
    }

    ~WinTcpServer() override { close(); }

    uint16_t boundPort() const override { return port_; }
    bool isListening() const override { return listening_.load(std::memory_order_acquire); }

    void close() override {
        listening_.store(false, std::memory_order_release);
        if (listenSock_ != INVALID_SOCKET) {
            closesocket(listenSock_);
            listenSock_ = INVALID_SOCKET;
        }
        if (acceptThread_.joinable()) acceptThread_.join();
    }

    void setOnAccept(std::function<void(std::unique_ptr<ByteStream>)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onAccept_ = std::move(cb);
    }

private:
    void acceptLoop() {
        while (listening_.load(std::memory_order_acquire)) {
            SOCKET client = accept(listenSock_, nullptr, nullptr);
            if (client == INVALID_SOCKET) break;
            std::function<void(std::unique_ptr<ByteStream>)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = onAccept_;
            }
            if (cb) cb(std::make_unique<WinTcpStream>(client));
            else closesocket(client);
        }
        listening_.store(false, std::memory_order_release);
    }

    SOCKET listenSock_ = INVALID_SOCKET;
    uint16_t port_ = 0;
    std::atomic<bool> listening_{ false };
    std::mutex cbMu_;
    std::function<void(std::unique_ptr<ByteStream>)> onAccept_;
    std::thread acceptThread_;
};

// 仅允许当前登录用户访问的安全描述符（防同机其他低权限用户或远程会话连接本机管道）
class CurrentUserPipeSecurity {
public:
    CurrentUserPipeSecurity() {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return;
        DWORD needed = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        std::vector<uint8_t> buf(needed);
        if (needed > 0 && GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
            auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
            LPWSTR sidStr = nullptr;
            if (ConvertSidToStringSidW(tu->User.Sid, &sidStr) && sidStr) {
                const std::wstring sddl = std::wstring(L"D:P(A;;GA;;;") + sidStr + L")";
                LocalFree(sidStr);
                if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd_, nullptr)) {
                    sa_.nLength = sizeof(sa_);
                    sa_.lpSecurityDescriptor = sd_;
                    sa_.bInheritHandle = FALSE;
                    valid_ = true;
                }
            }
        }
        CloseHandle(token);
    }

    ~CurrentUserPipeSecurity() {
        if (sd_) LocalFree(sd_);
    }

    SECURITY_ATTRIBUTES* get() { return valid_ ? &sa_ : nullptr; }

private:
    PSECURITY_DESCRIPTOR sd_ = nullptr;
    SECURITY_ATTRIBUTES sa_{};
    bool valid_ = false;
};

class WinPipeServer final : public ByteStreamServer {
public:
    bool start(const IpcEndpoint& ep) {
        if (ep.pipePath.empty()) return false;
        pipePath_ = ep.pipePath;
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent_) return false;
        // 在 listen() 返回前预先创建首个管道实例，确保立即 connect 不会遇到 ERROR_FILE_NOT_FOUND
        firstInst_ = CreateNamedPipeW(
            pipePath_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, pipeSec_.get());
        if (firstInst_ == INVALID_HANDLE_VALUE) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
            return false;
        }
        listening_.store(true, std::memory_order_release);
        acceptThread_ = std::thread([this] { acceptLoop(); });
        return true;
    }

    ~WinPipeServer() override { close(); }

    uint16_t boundPort() const override { return 0; }
    bool isListening() const override { return listening_.load(std::memory_order_acquire); }

    void close() override {
        listening_.store(false, std::memory_order_release);
        if (stopEvent_) SetEvent(stopEvent_);
        if (acceptThread_.joinable()) acceptThread_.join();
        if (firstInst_ != INVALID_HANDLE_VALUE) {
            CloseHandle(firstInst_);
            firstInst_ = INVALID_HANDLE_VALUE;
        }
        if (stopEvent_) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
    }

    void setOnAccept(std::function<void(std::unique_ptr<ByteStream>)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onAccept_ = std::move(cb);
    }

private:
    void acceptLoop() {
        HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        while (listening_.load(std::memory_order_acquire) && ioEvent) {
            HANDLE inst = INVALID_HANDLE_VALUE;
            if (firstInst_ != INVALID_HANDLE_VALUE) {
                inst = firstInst_;
                firstInst_ = INVALID_HANDLE_VALUE;
            } else {
                inst = CreateNamedPipeW(
                    pipePath_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                    PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, pipeSec_.get());
            }
            if (inst == INVALID_HANDLE_VALUE) break;
            ResetEvent(ioEvent);
            OVERLAPPED ov{};
            ov.hEvent = ioEvent;
            bool connected = ConnectNamedPipe(inst, &ov) != FALSE;
            if (!connected) {
                const DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED) {
                    connected = true;
                } else if (err == ERROR_IO_PENDING) {
                    HANDLE hs[2] = { stopEvent_, ioEvent };
                    if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
                        DWORD dummy = 0;
                        connected = GetOverlappedResult(inst, &ov, &dummy, FALSE) != FALSE;
                    }
                }
            }
            if (!connected) {
                CloseHandle(inst);
                break;
            }
            std::function<void(std::unique_ptr<ByteStream>)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = onAccept_;
            }
            if (cb) cb(std::make_unique<WinPipeStream>(inst));
            else CloseHandle(inst);
        }
        if (ioEvent) CloseHandle(ioEvent);
        listening_.store(false, std::memory_order_release);
    }

    CurrentUserPipeSecurity pipeSec_;
    std::wstring pipePath_;
    HANDLE firstInst_ = INVALID_HANDLE_VALUE;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> listening_{ false };
    std::mutex cbMu_;
    std::function<void(std::unique_ptr<ByteStream>)> onAccept_;
    std::thread acceptThread_;
};

}  // namespace

std::unique_ptr<ByteStream> ByteStream::connect(const IpcEndpoint& endpoint, int timeoutMs) {
    if (endpoint.kind == IpcEndpoint::Kind::Tcp) {
        ensureWinsock();
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        const std::string portStr = std::to_string(endpoint.port);
        addrinfo* res = nullptr;
        if (getaddrinfo(endpoint.host.empty() ? "127.0.0.1" : endpoint.host.c_str(), portStr.c_str(), &hints, &res) != 0) {
            return nullptr;
        }
        SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (s == INVALID_SOCKET) {
            freeaddrinfo(res);
            return nullptr;
        }
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        int rc = ::connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen));
        freeaddrinfo(res);
        if (rc != 0) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) {
                closesocket(s);
                return nullptr;
            }
            fd_set wset{};
            FD_ZERO(&wset);
            FD_SET(s, &wset);
            timeval tv{};
            const int ms = std::max(1, timeoutMs);
            tv.tv_sec = ms / 1000;
            tv.tv_usec = (ms % 1000) * 1000;
            if (select(0, nullptr, &wset, nullptr, &tv) <= 0) {
                closesocket(s);
                return nullptr;
            }
            int soErr = 0;
            int len = sizeof(soErr);
            if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len) != 0 || soErr != 0) {
                closesocket(s);
                return nullptr;
            }
        }
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        return std::make_unique<WinTcpStream>(s);
    }

    if (endpoint.pipePath.empty()) return nullptr;
    const DWORD deadline = GetTickCount() + static_cast<DWORD>(std::max(1, timeoutMs));
    while (true) {
        HANDLE h = CreateFileW(endpoint.pipePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h != INVALID_HANDLE_VALUE) return std::make_unique<WinPipeStream>(h);
        if (GetLastError() != ERROR_PIPE_BUSY || GetTickCount() >= deadline) return nullptr;
        WaitNamedPipeW(endpoint.pipePath.c_str(), 100);
    }
}

std::unique_ptr<ByteStreamServer> ByteStreamServer::listen(const IpcEndpoint& endpoint) {
    if (endpoint.kind == IpcEndpoint::Kind::Tcp) {
        auto srv = std::make_unique<WinTcpServer>();
        if (!srv->start(endpoint)) return nullptr;
        return srv;
    }
    auto srv = std::make_unique<WinPipeServer>();
    if (!srv->start(endpoint)) return nullptr;
    return srv;
}

}  // namespace el::sys
