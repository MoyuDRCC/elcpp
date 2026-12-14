// Linux 单实例互斥与二次启动载荷转发（安全运行时目录 flock + AF_UNIX 非阻塞套接字，零空闲唤醒）。
#include "el/plat/single_instance.h"
#include "utf.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <thread>

namespace el {
namespace {

std::string resolveFallbackRuntimeDir(uid_t uid) {
    std::string fallback = "/tmp/elcpp-" + std::to_string(static_cast<unsigned long>(uid));
    (void)mkdir(fallback.c_str(), 0700);
    struct stat st{};
    if (lstat(fallback.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode) && st.st_uid == uid) {
        (void)chmod(fallback.c_str(), 0700);
        return fallback;
    }
    return {};
}

std::string resolveSafeRuntimeDir() {
    const uid_t uid = getuid();
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
        struct stat st{};
        if (lstat(xdg, &st) == 0 && S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode) && st.st_uid == uid) {
            std::string dir = std::string(xdg) + "/elcpp";
            (void)mkdir(dir.c_str(), 0700);
            if (lstat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode) && st.st_uid == uid) {
                return dir;
            }
        }
    }
    return resolveFallbackRuntimeDir(uid);
}

std::string makeSafeInstanceKey(std::wstring_view appId) {
    const std::string raw = detail::wideToUtf8(appId);
    uint64_t hash = 14695981039346656037ull;
    for (char ch : raw) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 1099511628211ull;
    }
    char hex[17]{};
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(hex);
}

}  // namespace

struct SingleInstance::Impl {
    std::string lockPath;
    std::string sockPath;
    int fd = -1;
    int sockFd = -1;
    int wakePipe[2]{ -1, -1 };
    std::atomic<bool> stopListen{ false };
    std::thread listener;
    bool primary = false;
    ActivateHandler onActivate;

    ~Impl() { release(); }

    void startListener() {
        if (sockPath.empty() || sockPath.size() + 1 >= sizeof(sockaddr_un::sun_path)) return;
        unlink(sockPath.c_str());
        sockFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (sockFd < 0) return;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);
        if (bind(sockFd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
            chmod(sockPath.c_str(), 0600) != 0 || listen(sockFd, 8) != 0) {
            close(sockFd);
            sockFd = -1;
            unlink(sockPath.c_str());
            return;
        }
        if (pipe2(wakePipe, O_CLOEXEC | O_NONBLOCK) != 0) {
            close(sockFd);
            sockFd = -1;
            unlink(sockPath.c_str());
            return;
        }
        stopListen.store(false, std::memory_order_release);
        listener = std::thread([this] {
            while (!stopListen.load(std::memory_order_acquire)) {
                pollfd pfds[2]{
                    { sockFd, POLLIN, 0 },
                    { wakePipe[0], POLLIN, 0 },
                };
                const int rc = poll(pfds, 2, -1);
                if (rc <= 0) {
                    if (rc < 0 && errno == EINTR) continue;
                    break;
                }
                if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) break;
                if (pfds[0].revents & POLLIN) {
                    for (;;) {
                        const int client = accept4(sockFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
                        if (client < 0) {
                            if (errno == EINTR) continue;
                            break;
                        }
                        std::string payload;
                        pollfd cpfd{ client, POLLIN, 0 };
                        while (payload.size() < 65536u) {
                            const int prc = poll(&cpfd, 1, 200);
                            if (prc < 0) {
                                if (errno == EINTR) continue;
                                break;
                            }
                            if (prc == 0 || !(cpfd.revents & POLLIN)) break;
                            char buf[4096];
                            const ssize_t n = read(client, buf, sizeof(buf));
                            if (n < 0) {
                                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
                                break;
                            }
                            if (n == 0) break;
                            payload.append(buf, static_cast<size_t>(n));
                        }
                        close(client);
                        if (onActivate) {
                            onActivate(detail::utf8ToWide(payload));
                        }
                    }
                }
            }
        });
    }

    void release() {
        stopListen.store(true, std::memory_order_release);
        if (wakePipe[1] >= 0) {
            const char byte = 1;
            const ssize_t w = write(wakePipe[1], &byte, 1);
            (void)w;
        }
        if (listener.joinable()) listener.join();
        if (wakePipe[0] >= 0) { close(wakePipe[0]); wakePipe[0] = -1; }
        if (wakePipe[1] >= 0) { close(wakePipe[1]); wakePipe[1] = -1; }
        if (sockFd >= 0) {
            close(sockFd);
            sockFd = -1;
        }
        if (primary && !sockPath.empty()) unlink(sockPath.c_str());
        if (fd >= 0) {
            if (primary) flock(fd, LOCK_UN);
            close(fd);
            fd = -1;
        }
        primary = false;
    }
};

SingleInstance::SingleInstance(std::wstring_view appId) : impl_(std::make_unique<Impl>()) {
    std::string dir = resolveSafeRuntimeDir();
    const std::string key = makeSafeInstanceKey(appId);
    if (!dir.empty()) {
        std::string sock = dir + "/si_" + key + ".sock";
        if (sock.size() + 1 >= sizeof(sockaddr_un::sun_path)) {
            dir = resolveFallbackRuntimeDir(getuid());
            sock = dir.empty() ? std::string{} : (dir + "/si_" + key + ".sock");
        }
        if (!dir.empty() && sock.size() + 1 < sizeof(sockaddr_un::sun_path)) {
            impl_->lockPath = dir + "/si_" + key + ".lock";
            impl_->sockPath = std::move(sock);
        }
    }
}
SingleInstance::~SingleInstance() = default;

bool SingleInstance::acquire(ActivateHandler onActivate) {
    impl_->release();
    impl_->onActivate = std::move(onActivate);
    if (impl_->lockPath.empty()) return false;
    impl_->fd = open(impl_->lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (impl_->fd < 0) return false;
    if (flock(impl_->fd, LOCK_EX | LOCK_NB) != 0) {
        close(impl_->fd);
        impl_->fd = -1;
        return false;
    }
    impl_->primary = true;
    impl_->startListener();
    return true;
}

bool SingleInstance::sendToPrimary(std::wstring_view payload) const {
    if (impl_->sockPath.empty() || impl_->sockPath.size() + 1 >= sizeof(sockaddr_un::sun_path)) return false;
    const std::string utf8 = detail::wideToUtf8(payload);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, impl_->sockPath.c_str(), impl_->sockPath.size() + 1);
    for (int attempt = 0; attempt < 10; ++attempt) {
        const int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (s < 0) return false;
        if (connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
            size_t sent = 0;
            bool ok = true;
            while (sent < utf8.size()) {
                const ssize_t n = send(s, utf8.data() + sent, utf8.size() - sent, MSG_NOSIGNAL);
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) continue;
                    ok = false;
                    break;
                }
                sent += static_cast<size_t>(n);
            }
            close(s);
            return ok;
        }
        close(s);
        usleep(5000);
    }
    return false;
}

bool SingleInstance::isPrimary() const { return impl_->primary; }
void SingleInstance::release() { impl_->release(); }

}  // namespace el
