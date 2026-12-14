// Linux 会话电源 D-Bus 订阅、XScreenSaver 闲置查询、用户级 URI Scheme 注册与托盘角标合成。
#include "plat_linux_internal.h"
#include "badge_composite.h"
#include "utf.h"

#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace elx {
namespace {

struct XScreenSaverInfoCompat {
    ::Window window;
    int state;
    int kind;
    unsigned long til_or_since;
    unsigned long idle;
    unsigned long eventMask;
};

std::string processExecutablePath() {
    char path[4096];
    const ssize_t n = ::readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0) return {};
    path[n] = '\0';
    return std::string(path);
}

std::string sanitizeSchemeAscii(std::wstring_view scheme) {
    const std::string utf8 = el::detail::wideToUtf8(scheme);
    std::string out;
    for (unsigned char ch : utf8) {
        if (ch == ':' || ch == '/') break;
        const bool isAlpha = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        const bool ok = out.empty() ? isAlpha
                                    : (isAlpha || (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.');
        if (!ok) return {};
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string trimAscii(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return std::string(s.substr(a, b - a));
}

std::string extractExecToken(std::string_view execLine) {
    std::string s = trimAscii(execLine);
    if (s.empty()) return {};
    if (s.front() == '"') {
        const size_t end = s.find('"', 1);
        return (end != std::string::npos) ? s.substr(1, end - 1) : s.substr(1);
    }
    const size_t sp = s.find_first_of(" \t");
    return (sp != std::string::npos) ? s.substr(0, sp) : s;
}

std::string xdgDataHome() {
    if (const char* p = std::getenv("XDG_DATA_HOME"); p && *p) return std::string(p);
    const char* home = std::getenv("HOME");
    return (home && *home) ? (std::string(home) + "/.local/share") : std::string{};
}

std::string xdgConfigHome() {
    if (const char* p = std::getenv("XDG_CONFIG_HOME"); p && *p) return std::string(p);
    const char* home = std::getenv("HOME");
    return (home && *home) ? (std::string(home) + "/.config") : std::string{};
}

std::string readDesktopExec(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) return {};
    std::string line;
    bool inEntry = false;
    while (std::getline(in, line)) {
        const std::string t = trimAscii(line);
        if (t.empty() || t[0] == '#') continue;
        if (t.front() == '[') {
            inEntry = (t == "[Desktop Entry]");
            continue;
        }
        if (inEntry && t.rfind("Exec=", 0) == 0) {
            return trimAscii(std::string_view(t).substr(5));
        }
    }
    return {};
}

std::string lookupDesktopForMime(const std::string& mimeType) {
    std::vector<std::filesystem::path> files;
    if (const std::string cfg = xdgConfigHome(); !cfg.empty()) {
        files.push_back(std::filesystem::path(cfg) / "mimeapps.list");
    }
    if (const std::string data = xdgDataHome(); !data.empty()) {
        files.push_back(std::filesystem::path(data) / "applications" / "mimeapps.list");
    }
    std::string addedFallback;
    for (const auto& f : files) {
        std::ifstream in(f);
        if (!in) continue;
        std::string line;
        enum class Sec { None, Default, Added } sec = Sec::None;
        while (std::getline(in, line)) {
            const std::string t = trimAscii(line);
            if (t.empty() || t[0] == '#') continue;
            if (t.front() == '[') {
                if (t == "[Default Applications]") sec = Sec::Default;
                else if (t == "[Added Associations]") sec = Sec::Added;
                else sec = Sec::None;
                continue;
            }
            if (sec == Sec::None) continue;
            const size_t eq = t.find('=');
            if (eq == std::string::npos) continue;
            if (trimAscii(std::string_view(t).substr(0, eq)) == mimeType) {
                std::string val = trimAscii(std::string_view(t).substr(eq + 1));
                const size_t semi = val.find(';');
                if (semi != std::string::npos) val.resize(semi);
                if (!val.empty()) {
                    if (sec == Sec::Default) return val;
                    if (addedFallback.empty()) addedFallback = std::move(val);
                }
            }
        }
    }
    return addedFallback;
}

}  // namespace

void compositeTrayBadgeDot(TrayIconImage& img, el::Color color) {
    if (img.width <= 0 || img.height <= 0 ||
        img.rgba.size() < static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4u) {
        return;
    }
    el::detail::compositeRgbaBadgeDot(img.rgba.data(), img.width, img.height, color);
}

struct LinuxSessionWatcher::Impl {
    DbusLoopHost* host = nullptr;
    DBusConnection* sessionBus = nullptr;
    DBusConnection* systemBus = nullptr;
    std::function<void(el::Platform::SessionEvent)> callback;
    bool sessionFilterAdded = false;
    bool systemFilterAdded = false;
    std::optional<bool> lastLocked;

    static constexpr const char* kLogin1Match =
        "type='signal',interface='org.freedesktop.login1.Manager',member='PrepareForSleep'";
    static constexpr const char* kFdScreenSaverMatch =
        "type='signal',interface='org.freedesktop.ScreenSaver',member='ActiveChanged'";
    static constexpr const char* kGnomeScreenSaverMatch =
        "type='signal',interface='org.gnome.ScreenSaver',member='ActiveChanged'";

    static DBusHandlerResult onSessionFilter(DBusConnection*, DBusMessage* msg, void* data) {
        auto* self = static_cast<Impl*>(data);
        if (!self || !self->callback || !msg) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        if (dbus_message_is_signal(msg, "org.freedesktop.ScreenSaver", "ActiveChanged") ||
            dbus_message_is_signal(msg, "org.gnome.ScreenSaver", "ActiveChanged")) {
            dbus_bool_t active = FALSE;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_BOOLEAN, &active, DBUS_TYPE_INVALID)) {
                const bool locked = (active != FALSE);
                if (!self->lastLocked.has_value() || *self->lastLocked != locked) {
                    self->lastLocked = locked;
                    auto cb = self->callback;
                    cb(locked ? el::Platform::SessionEvent::Locked
                              : el::Platform::SessionEvent::Unlocked);
                }
            }
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    static DBusHandlerResult onSystemFilter(DBusConnection*, DBusMessage* msg, void* data) {
        auto* self = static_cast<Impl*>(data);
        if (!self || !self->callback || !msg) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        if (dbus_message_is_signal(msg, "org.freedesktop.login1.Manager", "PrepareForSleep")) {
            dbus_bool_t starting = FALSE;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_BOOLEAN, &starting, DBUS_TYPE_INVALID)) {
                auto cb = self->callback;
                cb(starting ? el::Platform::SessionEvent::Suspending
                            : el::Platform::SessionEvent::Resumed);
            }
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    void stop() {
        if (sessionBus && sessionFilterAdded) {
            dbus_bus_remove_match(sessionBus, kFdScreenSaverMatch, nullptr);
            dbus_bus_remove_match(sessionBus, kGnomeScreenSaverMatch, nullptr);
            dbus_connection_remove_filter(sessionBus, &Impl::onSessionFilter, this);
            sessionFilterAdded = false;
        }
        if (systemBus) {
            if (systemFilterAdded) {
                dbus_bus_remove_match(systemBus, kLogin1Match, nullptr);
                dbus_connection_remove_filter(systemBus, &Impl::onSystemFilter, this);
                systemFilterAdded = false;
            }
            if (host) host->unregisterConnection(systemBus);
            dbus_connection_unref(systemBus);
            systemBus = nullptr;
        }
        callback = {};
    }

    ~Impl() { stop(); }
};

LinuxSessionWatcher::LinuxSessionWatcher() = default;
LinuxSessionWatcher::~LinuxSessionWatcher() = default;

void LinuxSessionWatcher::start(DbusLoopHost* host, std::function<void(el::Platform::SessionEvent)> cb) {
    if (!cb) {
        stop();
        return;
    }
    if (!impl_) impl_ = std::make_unique<Impl>();
    impl_->stop();
    impl_->host = host;
    impl_->callback = std::move(cb);
    if (!host) return;

    impl_->sessionBus = host->sessionBus();
    if (impl_->sessionBus) {
        dbus_bus_add_match(impl_->sessionBus, Impl::kFdScreenSaverMatch, nullptr);
        dbus_bus_add_match(impl_->sessionBus, Impl::kGnomeScreenSaverMatch, nullptr);
        impl_->sessionFilterAdded =
            dbus_connection_add_filter(impl_->sessionBus, &Impl::onSessionFilter, impl_.get(), nullptr) != FALSE;
    }

    DBusError err;
    dbus_error_init(&err);
    impl_->systemBus = dbus_bus_get(DBUS_BUS_SYSTEM, &err);
    if (dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        impl_->systemBus = nullptr;
    }
    if (impl_->systemBus) {
        dbus_connection_set_exit_on_disconnect(impl_->systemBus, FALSE);
        host->registerConnection(impl_->systemBus);
        dbus_bus_add_match(impl_->systemBus, Impl::kLogin1Match, nullptr);
        impl_->systemFilterAdded =
            dbus_connection_add_filter(impl_->systemBus, &Impl::onSystemFilter, impl_.get(), nullptr) != FALSE;
    }
}

void LinuxSessionWatcher::stop() {
    if (impl_) impl_->stop();
}

uint64_t linuxSystemIdleMs(Display* dpy, uint64_t fallbackMs) {
    if (!dpy) return fallbackMs;
    struct XssApi {
        void* lib = nullptr;
        Bool (*queryExt)(Display*, int*, int*) = nullptr;
        XScreenSaverInfoCompat* (*allocInfo)() = nullptr;
        int (*queryInfo)(Display*, Drawable, XScreenSaverInfoCompat*) = nullptr;
        bool ready = false;
    };
    static XssApi api = [] {
        XssApi a;
        a.lib = dlopen("libXss.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!a.lib) return a;
        a.queryExt = reinterpret_cast<decltype(a.queryExt)>(dlsym(a.lib, "XScreenSaverQueryExtension"));
        a.allocInfo = reinterpret_cast<decltype(a.allocInfo)>(dlsym(a.lib, "XScreenSaverAllocInfo"));
        a.queryInfo = reinterpret_cast<decltype(a.queryInfo)>(dlsym(a.lib, "XScreenSaverQueryInfo"));
        a.ready = (a.queryExt && a.allocInfo && a.queryInfo);
        return a;
    }();
    int evBase = 0, errBase = 0;
    if (api.ready && api.queryExt(dpy, &evBase, &errBase)) {
        if (XScreenSaverInfoCompat* info = api.allocInfo()) {
            const int st = api.queryInfo(dpy, DefaultRootWindow(dpy), info);
            const uint64_t idle = static_cast<uint64_t>(info->idle);
            XFree(info);
            if (st != 0) return idle;
        }
    }
    return fallbackMs;
}

el::Platform::UriSchemeInfo linuxQueryUriScheme(std::wstring_view scheme) {
    el::Platform::UriSchemeInfo info;
    const std::string clean = sanitizeSchemeAscii(scheme);
    if (clean.empty()) return info;

    const std::string mime = "x-scheme-handler/" + clean;
    std::string desktopFile = lookupDesktopForMime(mime);
    if (desktopFile.empty()) {
        desktopFile = processExecutableName() + "-scheme-" + clean + ".desktop";
    }

    std::vector<std::string> dataDirs;
    if (const std::string homeData = xdgDataHome(); !homeData.empty()) dataDirs.push_back(homeData);
    const char* xdgDirs = std::getenv("XDG_DATA_DIRS");
    const std::string sysDirs = (xdgDirs && *xdgDirs) ? std::string(xdgDirs) : "/usr/local/share:/usr/share";
    std::stringstream ss(sysDirs);
    std::string item;
    while (std::getline(ss, item, ':')) {
        if (!item.empty()) dataDirs.push_back(item);
    }

    std::filesystem::path desktopPath;
    std::error_code ec;
    for (const auto& dir : dataDirs) {
        const auto candidate = std::filesystem::path(dir) / "applications" / desktopFile;
        if (std::filesystem::exists(candidate, ec) && !ec) {
            desktopPath = candidate;
            break;
        }
    }
    if (desktopPath.empty()) return info;

    const std::string execLine = readDesktopExec(desktopPath);
    if (execLine.empty()) return info;
    info.registered = true;
    info.command = el::detail::utf8ToWide(execLine);
    const std::string exe = processExecutablePath();
    info.matchesCurrentApp = !exe.empty() && extractExecToken(execLine) == exe;
    return info;
}

bool linuxRegisterUriScheme(std::wstring_view scheme, std::wstring_view displayName) {
    const std::string clean = sanitizeSchemeAscii(scheme);
    const std::string exe = processExecutablePath();
    const std::string dataDir = xdgDataHome();
    const std::string cfgDir = xdgConfigHome();
    if (clean.empty() || exe.empty() || dataDir.empty() || cfgDir.empty()) return false;

    std::error_code ec;
    const std::filesystem::path appsDir = std::filesystem::path(dataDir) / "applications";
    std::filesystem::create_directories(appsDir, ec);
    if (ec) return false;

    const std::string desktopName = processExecutableName() + "-scheme-" + clean + ".desktop";
    const std::filesystem::path desktopPath = appsDir / desktopName;
    const std::string appName =
        displayName.empty() ? processExecutableName() : el::detail::wideToUtf8(displayName);
    const std::string mime = "x-scheme-handler/" + clean;

    {
        std::ofstream out(desktopPath, std::ios::trunc);
        if (!out) return false;
        out << "[Desktop Entry]\n"
            << "Type=Application\n"
            << "Name=" << appName << "\n"
            << "Exec=\"" << exe << "\" %u\n"
            << "Terminal=false\n"
            << "NoDisplay=true\n"
            << "MimeType=" << mime << ";\n";
        if (!out.good()) return false;
    }

    std::filesystem::create_directories(cfgDir, ec);
    const std::filesystem::path mimePath = std::filesystem::path(cfgDir) / "mimeapps.list";
    std::vector<std::string> lines;
    {
        std::ifstream in(mimePath);
        std::string line;
        while (std::getline(in, line)) lines.push_back(line);
    }

    const std::string entry = mime + "=" + desktopName;
    bool foundSection = false;
    bool updated = false;
    std::vector<std::string> outLines;
    outLines.reserve(lines.size() + 2);
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trimAscii(lines[i]);
        if (t == "[Default Applications]") {
            foundSection = true;
            outLines.push_back(lines[i]);
            continue;
        }
        if (foundSection && !updated) {
            if (!t.empty() && t.front() == '[') {
                outLines.push_back(entry);
                updated = true;
            } else if (t.rfind(mime + "=", 0) == 0) {
                outLines.push_back(entry);
                updated = true;
                continue;
            }
        }
        outLines.push_back(lines[i]);
    }
    if (!foundSection) {
        if (!outLines.empty() && !outLines.back().empty()) outLines.emplace_back();
        outLines.emplace_back("[Default Applications]");
        outLines.push_back(entry);
    } else if (!updated) {
        outLines.push_back(entry);
    }

    std::ofstream outMime(mimePath, std::ios::trunc);
    if (!outMime) return false;
    for (const auto& l : outLines) outMime << l << "\n";
    return outMime.good();
}

}  // namespace elx
