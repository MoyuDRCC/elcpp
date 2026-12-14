// Linux 本地 IPC（TCP 回环 + Unix Domain Socket）异步字节流传输实现（仅编入 el_plat_linux）。
#include "el/sys/ipc.h"
#include "utf.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace el::sys {
namespace {

// 统一封装 POSIX stream socket（TCP 与 AF_UNIX 共用）
class PosixSocketStream final : public ByteStream {
public:
    explicit PosixSocketStream(int fd) : fd_(fd) {
        if (fd_ >= 0) {
            open_.store(true, std::memory_order_release);
            reader_ = std::thread([this] { readLoop(); });
        }
    }
    ~PosixSocketStream() override { close(); }

    bool write(std::string_view bytes) override {
        if (bytes.empty()) return true;
        std::lock_guard<std::mutex> lock(writeMu_);
        if (!open_.load(std::memory_order_acquire) || fd_ < 0) return false;
        size_t off = 0;
        while (off < bytes.size()) {
            const ssize_t n = ::send(fd_, bytes.data() + off, bytes.size() - off, MSG_NOSIGNAL);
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

    void close() override {
        const bool wasOpen = open_.exchange(false, std::memory_order_acq_rel);
        int fd = -1;
        {
            std::lock_guard<std::mutex> lock(writeMu_);
            fd = fd_;
            fd_ = -1;
        }
        if (fd >= 0) {
            ::shutdown(fd, SHUT_RDWR);
            ::close(fd);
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
            const int fd = fd_;
            if (fd < 0) break;
            const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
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

    int fd_ = -1;
    std::atomic<bool> open_{ false };
    std::atomic<bool> closeNotified_{ false };
    std::mutex writeMu_;
    std::mutex cbMu_;
    std::function<void(std::string_view)> onData_;
    std::function<void()> onClose_;
    std::thread reader_;
};

class PosixSocketServer final : public ByteStreamServer {
public:
    bool start(const IpcEndpoint& ep) {
        int fd = -1;
        if (ep.kind == IpcEndpoint::Kind::Tcp) {
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            const std::string portStr = std::to_string(ep.port);
            addrinfo* res = nullptr;
            if (getaddrinfo(ep.host.empty() ? "127.0.0.1" : ep.host.c_str(), portStr.c_str(), &hints, &res) != 0) {
                return false;
            }
            fd = socket(res->ai_family, res->ai_socktype | SOCK_CLOEXEC, res->ai_protocol);
            if (fd >= 0) {
                int reuse = 1;
                setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
                if (bind(fd, res->ai_addr, res->ai_addrlen) != 0 || ::listen(fd, SOMAXCONN) != 0) {
                    ::close(fd);
                    fd = -1;
                } else {
                    sockaddr_in sa{};
                    socklen_t slen = sizeof(sa);
                    if (getsockname(fd, reinterpret_cast<sockaddr*>(&sa), &slen) == 0) {
                        port_ = ntohs(sa.sin_port);
                    }
                }
            }
            freeaddrinfo(res);
        } else {
            const std::string pathUtf8 = el::detail::wideToUtf8(ep.pipePath);
            if (pathUtf8.empty() || pathUtf8.size() >= sizeof(sockaddr_un::sun_path)) return false;
            ::unlink(pathUtf8.c_str());
            fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd >= 0) {
                sockaddr_un addr{};
                addr.sun_family = AF_UNIX;
                std::memcpy(addr.sun_path, pathUtf8.data(), pathUtf8.size() + 1);
                if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                    ::close(fd);
                    fd = -1;
                } else {
                    // 仅允许当前用户读写本机 Unix Socket
                    ::chmod(pathUtf8.c_str(), 0600);
                    if (::listen(fd, SOMAXCONN) != 0) {
                        ::close(fd);
                        ::unlink(pathUtf8.c_str());
                        fd = -1;
                    } else {
                        unixPath_ = pathUtf8;
                    }
                }
            }
        }
        if (fd < 0) return false;
        listenFd_ = fd;
        listening_.store(true, std::memory_order_release);
        acceptThread_ = std::thread([this] { acceptLoop(); });
        return true;
    }

    ~PosixSocketServer() override { close(); }

    uint16_t boundPort() const override { return port_; }
    bool isListening() const override { return listening_.load(std::memory_order_acquire); }

    void close() override {
        listening_.store(false, std::memory_order_release);
        if (listenFd_ >= 0) {
            ::shutdown(listenFd_, SHUT_RDWR);
            ::close(listenFd_);
            listenFd_ = -1;
        }
        if (acceptThread_.joinable()) acceptThread_.join();
        if (!unixPath_.empty()) {
            ::unlink(unixPath_.c_str());
            unixPath_.clear();
        }
    }

    void setOnAccept(std::function<void(std::unique_ptr<ByteStream>)> cb) override {
        std::lock_guard<std::mutex> lock(cbMu_);
        onAccept_ = std::move(cb);
    }

private:
    void acceptLoop() {
        while (listening_.load(std::memory_order_acquire)) {
            const int client = ::accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC);
            if (client < 0) {
                if (errno == EINTR) continue;
                break;
            }
            std::function<void(std::unique_ptr<ByteStream>)> cb;
            {
                std::lock_guard<std::mutex> lock(cbMu_);
                cb = onAccept_;
            }
            if (cb) cb(std::make_unique<PosixSocketStream>(client));
            else ::close(client);
        }
        listening_.store(false, std::memory_order_release);
    }

    int listenFd_ = -1;
    uint16_t port_ = 0;
    std::string unixPath_;
    std::atomic<bool> listening_{ false };
    std::mutex cbMu_;
    std::function<void(std::unique_ptr<ByteStream>)> onAccept_;
    std::thread acceptThread_;
};

bool connectWithTimeout(int fd, const sockaddr* addr, socklen_t addrlen, int timeoutMs) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = ::connect(fd, addr, addrlen);
    if (rc != 0) {
        if (errno != EINPROGRESS) return false;
        pollfd pfd{ fd, POLLOUT, 0 };
        const int pr = ::poll(&pfd, 1, std::max(1, timeoutMs));
        if (pr <= 0) return false;
        int err = 0;
        socklen_t len = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) return false;
    }
    if (flags >= 0) fcntl(fd, F_SETFL, flags);
    return true;
}

}  // namespace

std::unique_ptr<ByteStream> ByteStream::connect(const IpcEndpoint& endpoint, int timeoutMs) {
    if (endpoint.kind == IpcEndpoint::Kind::Tcp) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        const std::string portStr = std::to_string(endpoint.port);
        addrinfo* res = nullptr;
        if (getaddrinfo(endpoint.host.empty() ? "127.0.0.1" : endpoint.host.c_str(), portStr.c_str(), &hints, &res) != 0) {
            return nullptr;
        }
        const int fd = socket(res->ai_family, res->ai_socktype | SOCK_CLOEXEC, res->ai_protocol);
        const bool ok = fd >= 0 && connectWithTimeout(fd, res->ai_addr, res->ai_addrlen, timeoutMs);
        freeaddrinfo(res);
        if (!ok) {
            if (fd >= 0) ::close(fd);
            return nullptr;
        }
        return std::make_unique<PosixSocketStream>(fd);
    }

    const std::string pathUtf8 = el::detail::wideToUtf8(endpoint.pipePath);
    if (pathUtf8.empty() || pathUtf8.size() >= sizeof(sockaddr_un::sun_path)) return nullptr;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return nullptr;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, pathUtf8.data(), pathUtf8.size() + 1);
    if (!connectWithTimeout(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr), timeoutMs)) {
        ::close(fd);
        return nullptr;
    }
    return std::make_unique<PosixSocketStream>(fd);
}

std::unique_ptr<ByteStreamServer> ByteStreamServer::listen(const IpcEndpoint& endpoint) {
    auto srv = std::make_unique<PosixSocketServer>();
    if (!srv->start(endpoint)) return nullptr;
    return srv;
}

}  // namespace el::sys
