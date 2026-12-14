// Linux 平台层主实现：poll() 零空闲事件循环、帧门闸、eventfd 跨线程唤醒、D-Bus 复用、剪贴板、模态嵌套循环、崩溃栈。
#include "a11y_linux.h"
#include "el/backends.h"
#include "el/plat/platform.h"
#include "plat_linux_internal.h"
#include "utf.h"

#ifdef EL_HAVE_EXECINFO
#include <execinfo.h>
#endif
#include <poll.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/wait.h>   // openUrl 的 fork + waitpid
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

using Clock = elx::Clock;

// 开发期崩溃信号定位（EL_CRASH_TRACE=1）：异步信号安全输出
void crashSignalHandler(int sig, siginfo_t* info, void*) {
    char msg[128];
    const int n = std::snprintf(msg, sizeof(msg), "[crash] signal=%d addr=%p\n", sig,
                                info ? info->si_addr : nullptr);
    if (n > 0) {
        const ssize_t ignored = write(STDERR_FILENO, msg, static_cast<size_t>(n));
        (void)ignored;
    }
#ifdef EL_HAVE_EXECINFO
    void* frames[40];
    const int count = backtrace(frames, 40);
    if (count > 0) backtrace_symbols_fd(frames, count, STDERR_FILENO);
#endif
    signal(sig, SIG_DFL);
    raise(sig);
}

void installCrashTraceOnce() {
    static const bool installed = [] {
        if (std::getenv("EL_CRASH_TRACE") == nullptr) return false;
        struct sigaction sa{};
        sa.sa_sigaction = crashSignalHandler;
        sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
        sigaction(SIGSEGV, &sa, nullptr);
        sigaction(SIGABRT, &sa, nullptr);
        sigaction(SIGBUS, &sa, nullptr);
        sigaction(SIGFPE, &sa, nullptr);
        return true;
    }();
    (void)installed;
}

struct CrtcRefresh {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    double hz = 60.0;
};

Clock::duration hzToInterval(double hz) {
    const double clamped = (hz >= 24.0 && hz <= 360.0) ? hz : 60.0;
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / clamped));
}

// 经 XRRGetScreenResourcesCurrent 读取缓存的各 CRTC 区域与刷新率（绝不调阻塞 EDID 的 XRRGetScreenResources）
std::vector<CrtcRefresh> queryCrtcRefreshes(Display* dpy, int screen, double* outDefaultHz) {
    std::vector<CrtcRefresh> list;
    double bestHz = 0.0;
    int rrEvent = 0, rrError = 0;
    if (XRRQueryExtension(dpy, &rrEvent, &rrError)) {
        if (XRRScreenResources* res = XRRGetScreenResourcesCurrent(dpy, RootWindow(dpy, screen))) {
            for (int i = 0; i < res->ncrtc; ++i) {
                XRRCrtcInfo* crtc = XRRGetCrtcInfo(dpy, res, res->crtcs[i]);
                if (!crtc) continue;
                if (crtc->mode != 0 && crtc->width > 0 && crtc->height > 0) {
                    for (int m = 0; m < res->nmode; ++m) {
                        if (res->modes[m].id == crtc->mode) {
                            const XRRModeInfo& mi = res->modes[m];
                            if (mi.hTotal > 0 && mi.vTotal > 0) {
                                const double hz = static_cast<double>(mi.dotClock) /
                                                  (static_cast<double>(mi.hTotal) * static_cast<double>(mi.vTotal));
                                if (hz >= 24.0 && hz <= 360.0) {
                                    list.push_back(CrtcRefresh{ crtc->x, crtc->y, static_cast<int>(crtc->width),
                                                                static_cast<int>(crtc->height), hz });
                                    if (hz > bestHz) bestHz = hz;
                                }
                            }
                            break;
                        }
                    }
                }
                XRRFreeCrtcInfo(crtc);
            }
            XRRFreeScreenResources(res);
        }
    }
    if (outDefaultHz) *outDefaultHz = bestHz >= 24.0 ? bestHz : 60.0;
    return list;
}

// 指针、键盘、字符、输入法组合串与拖放：模态期间一律丢弃
bool isInputEvent(el::InputType type) {
    switch (type) {
        case el::InputType::PointerDown:
        case el::InputType::PointerUp:
        case el::InputType::PointerMove:
        case el::InputType::PointerLeave:
        case el::InputType::Wheel:
        case el::InputType::KeyDown:
        case el::InputType::KeyUp:
        case el::InputType::Char:
        case el::InputType::ImeStart:
        case el::InputType::ImeUpdate:
        case el::InputType::ImeCommit:
        case el::InputType::ImeEnd:
        case el::InputType::DropFiles:
            return true;
        default: return false;
    }
}

class LinuxPlatform final : public el::Platform, public elx::DbusLoopHost, public elx::TrayLoopHost {
public:
    LinuxPlatform() {
        installCrashTraceOnce();
        // 仅设 LC_CTYPE（不动 LC_NUMERIC，确保浮点数小数点恒为 '.'），使 XIM 兜底支持 UTF-8/中文
        std::setlocale(LC_CTYPE, "");
        XrmInitialize();
        display_ = XOpenDisplay(nullptr);
        if (!display_) {
            std::fprintf(stderr, "[plat] XOpenDisplay failed (is DISPLAY set?)\n");
            return;
        }
        screen_ = DefaultScreen(display_);
        elx::initAtoms(display_, &atoms_);
        const bool shmForcedOff = (std::getenv("EL_DISABLE_SHM") != nullptr);
        shmAvailable_ = !shmForcedOff && (XShmQueryExtension(display_) != 0);
        if (shmAvailable_) shmEventBase_ = XShmGetEventBase(display_);

        // 监听根窗口 RESOURCE_MANAGER 变化（DPI 热更新）与 MANAGER 广播（XEmbed 托盘宿主重启）
        XSelectInput(display_, RootWindow(display_, screen_), PropertyChangeMask | StructureNotifyMask);

        // 跨线程唤醒管道（仅写 8 字节，绝不跨线程碰 Display*）
        wakeFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

        // 隐藏剪贴板宿主窗口：创建即订阅 PropertyChangeMask，消除 INCR 分片首包竞态
        clipWin_ = XCreateSimpleWindow(display_, RootWindow(display_, screen_), -10, -10, 1, 1, 0, 0, 0);
        if (clipWin_) XSelectInput(display_, clipWin_, PropertyChangeMask);

        initXkb();
        initSessionDbus();
        a11y_ = elx::createLinuxA11y(this);
        int rrErr = 0;
        if (XRRQueryExtension(display_, &rrEventBase_, &rrErr)) {
            XRRSelectInput(display_, RootWindow(display_, screen_),
                           RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask);
        }
        reloadDisplayRefreshes();
    }

    ~LinuxPlatform() override {
        sessionWatcher_.stop();
        closeAllWindows();
        a11y_.reset();
        if (xkbState_) xkb_state_unref(xkbState_);
        if (xkbKeymap_) xkb_keymap_unref(xkbKeymap_);
        if (xkbCtx_) xkb_context_unref(xkbCtx_);
        if (sessionBus_) {
            dbus_connection_remove_filter(sessionBus_, &LinuxPlatform::onPortalSettingSignal, this);
            unregisterConnection(sessionBus_);
            dbus_connection_unref(sessionBus_);
            sessionBus_ = nullptr;
        }
        if (clipWin_ && display_) {
            clipboard_.shutdown(display_);
            XDestroyWindow(display_, clipWin_);
            clipWin_ = 0;
        }
        if (wakeFd_ >= 0) {
            close(wakeFd_);
            wakeFd_ = -1;
        }
        if (display_) {
            XCloseDisplay(display_);
            display_ = nullptr;
        }
    }

    bool valid() const { return display_ != nullptr && wakeFd_ >= 0; }

    // ---- elx::DbusLoopHost ----

    DBusConnection* sessionBus() override { return sessionBus_; }

    void registerConnection(DBusConnection* conn) override {
        if (!conn) return;
        for (DBusConnection* existing : dbusConns_) {
            if (existing == conn) return;
        }
        dbusConns_.push_back(conn);
        auto* owner = new WatchOwner{ this, conn };
        dbus_connection_set_watch_functions(conn, &LinuxPlatform::onAddWatch, &LinuxPlatform::onRemoveWatch,
                                            &LinuxPlatform::onToggleWatch, owner, &LinuxPlatform::freeWatchOwner);
    }

    void unregisterConnection(DBusConnection* conn) override {
        if (!conn) return;
        dbus_connection_set_watch_functions(conn, nullptr, nullptr, nullptr, nullptr, nullptr);
        dbusConns_.erase(std::remove(dbusConns_.begin(), dbusConns_.end(), conn), dbusConns_.end());
        dbusWatches_.erase(
            std::remove_if(dbusWatches_.begin(), dbusWatches_.end(),
                           [conn](const WatchEntry& w) { return w.conn == conn; }),
            dbusWatches_.end());
    }

    void drainDbus() override {
        // 快照并持有引用：dispatch 回调内可能关窗注销私有 D-Bus 连接
        std::vector<DBusConnection*> snapshot;
        snapshot.reserve(dbusConns_.size());
        for (DBusConnection* c : dbusConns_) {
            if (c) {
                dbus_connection_ref(c);
                snapshot.push_back(c);
            }
        }
        for (DBusConnection* c : snapshot) {
            dbus_connection_flush(c);
            while (dbus_connection_dispatch(c) == DBUS_DISPATCH_DATA_REMAINS) {
            }
            dbus_connection_unref(c);
        }
    }

    // ---- el::Platform ----

    el::Window* createWindow(const el::WindowConfig& cfg) override {
        if (!display_) return nullptr;
        auto ctx = std::make_unique<elx::WindowContext>();
        ctx->platform = this;
        ctx->display = display_;
        ctx->screen = screen_;
        ctx->atoms = &atoms_;
        ctx->dbus = this;
        ctx->shmEventBase = shmEventBase_;
        ctx->shmAvailable = shmAvailable_;
        ctx->id = nextWindowId_++;

        el::Window* win = elx::createX11Window(cfg, *ctx);
        if (!win) return nullptr;
        ctx->owner = cfg.owner;
        refreshWindowMonitorInterval(*ctx);
        elx::WindowContext* rawCtx = ctx.get();
        windows_.push_back(std::move(ctx));
        if (a11y_) a11y_->onWindowCreated(*rawCtx);
        anyVisible_.store(hasVisibleWindow(), std::memory_order_release);
        return win;
    }

    void destroyWindow(el::Window* window) override {
        for (auto& ctx : windows_) {
            if (ctx->window != window) continue;
            ctx->destroyed = true;
            return;
        }
    }

    void setWindowDestroyedHook(void* user, el::WindowDestroyedHook hook) override {
        destroyedUser_ = user;
        destroyedHook_ = hook;
    }

    el::Tray* createTray(const el::TrayConfig& cfg) override {
        el::Tray* tray = elx::createLinuxTray(cfg, this, this);
        if (tray) ++trayCount_;
        return tray;
    }

    // ---- elx::TrayLoopHost ----
    void onTrayReleased() override {
        if (trayCount_ > 0) --trayCount_;
    }

    elx::TrayEnv trayEnv() const override {
        return elx::TrayEnv{ display_, screen_, &atoms_, elx::queryX11Dpi(display_) };
    }

    void attachTraySink(elx::TrayX11Sink* sink) override {
        if (!sink) return;
        for (elx::TrayX11Sink* existing : traySinks_) {
            if (existing == sink) return;
        }
        traySinks_.push_back(sink);
    }

    void detachTraySink(elx::TrayX11Sink* sink) override {
        traySinks_.erase(std::remove(traySinks_.begin(), traySinks_.end(), sink), traySinks_.end());
    }

    // 定时唤醒：面板在位后的有界重试都走这里（快照迭代，防止回调期间修改 traySinks_）
    void runTrayTimeouts() {
        if (traySinks_.empty()) return;
        const auto now = Clock::now();
        const std::vector<elx::TrayX11Sink*> snapshot = traySinks_;
        for (elx::TrayX11Sink* sink : snapshot) {
            if (std::find(traySinks_.begin(), traySinks_.end(), sink) == traySinks_.end()) continue;
            const Clock::time_point due = sink->trayDueTime();
            if (due != Clock::time_point{} && now >= due) sink->onTrayTimeout();
        }
    }

    void runEventLoop() override {
        if (!display_) return;
        while (!quitting_) {
            pumpAllEvents();
            reapDestroyed();
            runTrayTimeouts();
            // 零可见窗口时的驱动（托盘常驻、协议唤起）：一次 requestFrame 换一次回调
            if (idlePending_.exchange(false) && idleTick_) {
                idleTick_();
                reapDestroyed();
            }
            if (shouldExit() || quitting_) break;
            tickDueWindows();
            reapDestroyed();
            if (shouldExit() || quitting_) break;

            // 进入 poll() 前必须排空 Xlib 用户态缓冲与 D-Bus 队列，避免死等
            XFlush(display_);
            drainDbus();
            if (XPending(display_) > 0 || anyWindowDueNow()) continue;

            waitForEvents(computePollTimeoutMs());
        }
        closeAllWindows();
    }

    void quit() override {
        quitting_ = true;
        wakeEventLoop();
    }

    // 唯一允许跨线程调用的入口：置广播脏标志并写 eventfd（只读原子标志，不跨线程碰 windows_）
    void requestFrame() override {
        broadcastDirty_.store(true, std::memory_order_release);
        if (!anyVisible_.load(std::memory_order_acquire) && hasIdleTick_.load(std::memory_order_acquire)) {
            idlePending_.store(true, std::memory_order_release);
        }
        wakeEventLoop();
    }

    void setIdleTick(std::function<void()> fn) override {
        idleTick_ = std::move(fn);
        hasIdleTick_.store(static_cast<bool>(idleTick_), std::memory_order_release);
        idlePending_.store(false);
    }

    void setKeepAlive(bool keepAlive) override {
        keepAlive_ = keepAlive;
        if (shouldExit()) wakeEventLoop();
    }

    void setTargetFps(int fps) override {
        targetFps_ = fps > 0 ? fps : 0;
        frameInterval_ = targetFps_ > 0
                             ? std::chrono::duration_cast<Clock::duration>(
                                   std::chrono::duration<double>(1.0 / static_cast<double>(targetFps_)))
                             : Clock::duration::zero();
    }

    int targetFps() const override { return targetFps_; }

    // Linux 平台已由 activeFrameInterval() 按屏幕刷新率或显式 targetFps 控帧，
    // 不再叠加交换链阻塞式 VSync（避免 Vulkan FIFO 与帧门闸双重节流）
    bool claimVsyncBarrier() override { return false; }

    std::wstring clipboardText() override {
        return clipboard_.readText(display_, clipWin_, atoms_);
    }

    void setClipboardText(std::wstring_view text) override {
        clipboard_.writeText(display_, clipWin_, atoms_, text, false);
    }

    void setClipboardTextConcealed(std::wstring_view text) override {
        clipboard_.writeText(display_, clipWin_, atoms_, text, true);
    }

    bool hasClipboardImage() override {
        return clipboard_.hasImage(display_, clipWin_, atoms_);
    }

    el::ClipboardImage clipboardImage() override {
        return clipboard_.readImage(display_, clipWin_, atoms_);
    }

    bool setClipboardImage(const el::ClipboardImage& image) override {
        return clipboard_.writeImage(display_, clipWin_, atoms_, image);
    }

    bool showSystemNotification(const el::SystemNotification& notice) override {
        return elx::linuxShowSystemNotification(sessionBus_, notice);
    }

    bool startFileDrag(const std::vector<std::wstring>& paths) override {
        return elx::linuxStartFileDrag(display_, screen_, clipWin_, atoms_, paths, [this](const XEvent& ev) {
            if (ev.type == Expose || ev.type == ConfigureNotify ||
                (ev.type == SelectionRequest && ev.xselectionrequest.owner == clipWin_) ||
                (ev.type == PropertyNotify && ev.xproperty.state == PropertyDelete)) {
                dispatchX11Event(ev);
            }
        });
    }

    // 嵌套帧循环：模态对话框把调用线程借给 UI，主循环的收尾逻辑一律不动
    bool runModalLoop(const std::function<bool()>& done) override {
        if (nestedLoop_) return false;
        nestedLoop_ = true;
        while (!done() && !quitting_) {
            pumpAllEvents();
            reapDestroyed();
            runTrayTimeouts();
            if (idlePending_.exchange(false) && idleTick_) {
                idleTick_();
                reapDestroyed();
            }
            if (shouldExit()) break;
            tickDueWindows();
            reapDestroyed();
            XFlush(display_);
            drainDbus();
            if (XPending(display_) > 0 || anyWindowDueNow()) continue;
            waitForEvents(computePollTimeoutMs());
        }
        nestedLoop_ = false;
        return true;
    }

    void openUrl(std::wstring_view url) override {
        const std::string target = el::detail::wideToUtf8(url);
        if (target.empty()) return;
        // 双 fork 彻底脱离父进程，杜绝僵尸进程与 UI 阻塞
        const pid_t pid = fork();
        if (pid < 0) return;
        if (pid == 0) {
            setsid();
            const pid_t grand = fork();
            if (grand == 0) {
                execlp("xdg-open", "xdg-open", target.c_str(), static_cast<char*>(nullptr));
                _exit(127);
            }
            _exit(0);
        }
        int status = 0;
        waitpid(pid, &status, 0);
    }

    void debugOutput(const char* utf8Line) override {
        if (!utf8Line) return;
        std::fputs(utf8Line, stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    }

    void setA11yHost(const el::A11yHost& host) override {
        if (a11y_) a11y_->setHost(host);
    }

    void notifyA11y(el::Window* window, el::A11yEvent ev, uint32_t nodeId) override {
        if (!a11y_) return;
        for (auto& ctx : windows_) {
            if (ctx->window == window) {
                a11y_->notify(*ctx, ev, nodeId);
                return;
            }
        }
    }

    bool a11yActive(el::Window* window) const override {
        (void)window;
        return a11y_ && a11y_->active();
    }

    SystemPreferences systemPreferences() const override {
        if (!systemPrefsValid_) {
            cachedSystemPrefs_ = querySystemPreferences();
            systemPrefsValid_ = true;
        }
        return cachedSystemPrefs_;
    }

    void setSystemPreferencesChangedHandler(std::function<void(const SystemPreferences&)> cb) override {
        systemPrefsChangedHandler_ = std::move(cb);
        cachedSystemPrefs_ = querySystemPreferences();
        systemPrefsValid_ = true;
    }

    std::vector<el::DisplayInfo> displays() const override {
        std::vector<el::DisplayInfo> out;
        if (!display_) return out;
        const float dpi = elx::queryX11Dpi(display_);
        const float s = std::max(0.5f, dpi / 96.f);
        const ::Window root = RootWindow(display_, screen_);
        if (XRRScreenResources* res = XRRGetScreenResourcesCurrent(display_, root)) {
            const RROutput primaryOut = XRRGetOutputPrimary(display_, root);
            for (int i = 0; i < res->noutput; ++i) {
                XRROutputInfo* oi = XRRGetOutputInfo(display_, res, res->outputs[i]);
                if (!oi) continue;
                if (oi->connection == RR_Connected && oi->crtc != 0) {
                    if (XRRCrtcInfo* ci = XRRGetCrtcInfo(display_, res, oi->crtc)) {
                        if (ci->width > 0 && ci->height > 0) {
                            el::DisplayInfo info;
                            info.boundsDip = {
                                static_cast<float>(ci->x) / s, static_cast<float>(ci->y) / s,
                                static_cast<float>(ci->width) / s, static_cast<float>(ci->height) / s,
                            };
                            info.workAreaDip = info.boundsDip;
                            info.dpi = dpi;
                            info.primary = (res->outputs[i] == primaryOut);
                            if (oi->name && oi->nameLen > 0) {
                                info.name = el::detail::utf8ToWide(std::string_view(oi->name, oi->nameLen));
                            }
                            out.push_back(std::move(info));
                        }
                        XRRFreeCrtcInfo(ci);
                    }
                }
                XRRFreeOutputInfo(oi);
            }
            XRRFreeScreenResources(res);
        }
        if (out.empty()) {
            el::DisplayInfo fallback;
            fallback.boundsDip = { 0.f, 0.f,
                                   static_cast<float>(DisplayWidth(display_, screen_)) / s,
                                   static_cast<float>(DisplayHeight(display_, screen_)) / s };
            fallback.workAreaDip = fallback.boundsDip;
            fallback.dpi = dpi;
            fallback.primary = true;
            out.push_back(std::move(fallback));
        }
        return out;
    }

    el::Window* windowFromScreenPoint(el::Point screenDip) const override {
        for (auto it = windows_.rbegin(); it != windows_.rend(); ++it) {
            const auto& ctx = *it;
            if (!ctx->window || ctx->destroyed || ctx->hidden) continue;
            const el::Rect fb = ctx->window->frameBounds();
            if (fb.contains(screenDip)) return ctx->window;
        }
        return nullptr;
    }

    // ---- 内部入口 ----

    void requestWindowFrame(elx::WindowContext& ctx) {
        ctx.dirty.store(true, std::memory_order_release);
        wakeEventLoop();
    }

    void requestWindowFrameAt(elx::WindowContext& ctx, double secondsFromNow) {
        if (secondsFromNow <= 0.0) {
            requestWindowFrame(ctx);
            return;
        }
        const auto target =
            Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(secondsFromNow));
        if (!ctx.hasDeadline || target < ctx.deadline) {
            ctx.hasDeadline = true;
            ctx.deadline = target;
        }
    }

    void emit(elx::WindowContext& ctx, const el::InputEvent& ev) {
        // 模态期间只截输入，几何与重绘事件照旧（对话框开着时属主窗口仍可能被 WM 缩放）
        if (ctx.inputBlocked && isInputEvent(ev.type)) return;
        if (ctx.sink && !ctx.destroyed) ctx.sink(ctx.sinkUser, ev);
    }

    void setWindowInputBlocked(el::Window* window, bool blocked) override {
        for (auto& ctx : windows_) {
            if (ctx->window != window) continue;
            ctx->inputBlocked = blocked;
            // 已经被指针捕获的窗口要放开，否则模态结束后第一次点击丢在别人身上
            if (blocked) ctx->pressedMask = 0;
            return;
        }
    }

    void markWindowClosed(elx::WindowContext& ctx) { ctx.destroyed = true; }

    void notifyVisibilityChanged() {
        anyVisible_.store(hasVisibleWindow(), std::memory_order_release);
    }
    void noteUserInput() { lastInputAt_ = Clock::now(); }

    void setSessionEventHandler(std::function<void(SessionEvent)> cb) override {
        sessionWatcher_.start(this, std::move(cb));
    }
    uint64_t systemIdleMs() const override {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - lastInputAt_).count();
        return elx::linuxSystemIdleMs(display_, static_cast<uint64_t>(std::max<long long>(0, ms)));
    }
    UriSchemeInfo queryUriScheme(std::wstring_view scheme) const override {
        return elx::linuxQueryUriScheme(scheme);
    }
    bool registerUriScheme(std::wstring_view scheme, std::wstring_view displayName) override {
        return elx::linuxRegisterUriScheme(scheme, displayName);
    }

private:
    struct WatchEntry {
        DBusConnection* conn = nullptr;
        DBusWatch* watch = nullptr;
    };

    struct WatchOwner {
        LinuxPlatform* self = nullptr;
        DBusConnection* conn = nullptr;
    };

    void initXkb() {
        int xkbOp = 0, xkbEv = 0, xkbErr = 0, maj = XkbMajorVersion, min = XkbMinorVersion;
        if (XkbQueryExtension(display_, &xkbOp, &xkbEv, &xkbErr, &maj, &min)) {
            xkbEventBase_ = xkbEv;
            XkbSelectEventDetails(display_, XkbUseCoreKbd, XkbStateNotify, XkbAllStateComponentsMask,
                                  XkbAllStateComponentsMask);
            XkbSelectEvents(display_, XkbUseCoreKbd, XkbMapNotifyMask | XkbNewKeyboardNotifyMask,
                            XkbMapNotifyMask | XkbNewKeyboardNotifyMask);
        }
        xkbCtx_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        rebuildXkbKeymap();
    }

    void rebuildXkbKeymap() {
        if (!xkbCtx_) return;
        if (xkbState_) {
            xkb_state_unref(xkbState_);
            xkbState_ = nullptr;
        }
        if (xkbKeymap_) {
            xkb_keymap_unref(xkbKeymap_);
            xkbKeymap_ = nullptr;
        }

        // 从根窗口 _XKB_RULES_NAMES 读取当前 X11 激活的 RMLVO 布局配置，回退默认布局
        std::string rmlvoStorage[5];
        xkb_rule_names names{};
        bool haveRmlvo = false;
        const Atom xkbRulesAtom = XInternAtom(display_, "_XKB_RULES_NAMES", True);
        if (xkbRulesAtom != 0) {
            Atom type = 0;
            int fmt = 0;
            unsigned long n = 0, after = 0;
            unsigned char* data = nullptr;
            if (XGetWindowProperty(display_, RootWindow(display_, screen_), xkbRulesAtom, 0, 1024, False, XA_STRING,
                                   &type, &fmt, &n, &after, &data) == Success &&
                data) {
                if (fmt == 8 && n > 0) {
                    const char* p = reinterpret_cast<const char*>(data);
                    size_t off = 0;
                    for (int idx = 0; idx < 5 && off < n; ++idx) {
                        const size_t len = strnlen(p + off, n - off);
                        rmlvoStorage[idx].assign(p + off, len);
                        off += len + 1;
                    }
                    names.rules = rmlvoStorage[0].empty() ? nullptr : rmlvoStorage[0].c_str();
                    names.model = rmlvoStorage[1].empty() ? nullptr : rmlvoStorage[1].c_str();
                    names.layout = rmlvoStorage[2].empty() ? nullptr : rmlvoStorage[2].c_str();
                    names.variant = rmlvoStorage[3].empty() ? nullptr : rmlvoStorage[3].c_str();
                    names.options = rmlvoStorage[4].empty() ? nullptr : rmlvoStorage[4].c_str();
                    haveRmlvo = true;
                }
                XFree(data);
            }
        }

        xkbKeymap_ = xkb_keymap_new_from_names(xkbCtx_, haveRmlvo ? &names : nullptr, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (!xkbKeymap_ && haveRmlvo) {
            xkbKeymap_ = xkb_keymap_new_from_names(xkbCtx_, nullptr, XKB_KEYMAP_COMPILE_NO_FLAGS);
        }
        if (xkbKeymap_) {
            xkbState_ = xkb_state_new(xkbKeymap_);
            // 启动时同步 X11 当前修饰键与锁键状态（如已开启的 CapsLock / NumLock）
            XkbStateRec st{};
            if (xkbState_ && xkbEventBase_ >= 0 && XkbGetState(display_, XkbUseCoreKbd, &st) == Success) {
                xkb_state_update_mask(xkbState_, st.base_mods, st.latched_mods, st.locked_mods, st.base_group,
                                      st.latched_group, st.locked_group);
            }
        }
    }

    void initSessionDbus() {
        DBusError err;
        dbus_error_init(&err);
        sessionBus_ = dbus_bus_get(DBUS_BUS_SESSION, &err);
        if (dbus_error_is_set(&err)) {
            dbus_error_free(&err);
            sessionBus_ = nullptr;
            return;
        }
        if (sessionBus_) {
            dbus_connection_set_exit_on_disconnect(sessionBus_, FALSE);
            dbus_bus_add_match(sessionBus_,
                               "type='signal',interface='org.freedesktop.portal.Settings',member='SettingChanged'",
                               nullptr);
            dbus_connection_add_filter(sessionBus_, &LinuxPlatform::onPortalSettingSignal, this, nullptr);
            registerConnection(sessionBus_);
        }
    }

    SystemPreferences querySystemPreferences() const {
        SystemPreferences prefs{};
        auto containsWordCI = [](const char* s, const char* needle) -> bool {
            if (!s || !needle) return false;
            std::string lower(s);
            for (char& ch : lower) {
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            }
            return lower.find(needle) != std::string::npos;
        };
        if (const char* gtkTheme = std::getenv("GTK_THEME")) {
            if (containsWordCI(gtkTheme, "dark")) prefs.darkTheme = true;
            if (containsWordCI(gtkTheme, "highcontrast")) prefs.highContrast = true;
        }
        if (const char* dpiScale = std::getenv("GDK_DPI_SCALE")) {
            const float s = std::strtof(dpiScale, nullptr);
            if (s >= 0.5f && s <= 3.f) prefs.textScale = std::clamp(s, 0.75f, 2.25f);
        }
        if (const char* home = std::getenv("HOME")) {
            const std::string iniPath = std::string(home) + "/.config/gtk-3.0/settings.ini";
            if (FILE* f = std::fopen(iniPath.c_str(), "rb")) {
                char buf[512]{};
                while (std::fgets(buf, sizeof(buf), f)) {
                    if (std::strstr(buf, "gtk-application-prefer-dark-theme")) {
                        prefs.darkTheme = (std::strstr(buf, "=1") != nullptr || std::strstr(buf, "=true") != nullptr);
                    } else if (std::strstr(buf, "gtk-theme-name")) {
                        if (containsWordCI(buf, "dark")) prefs.darkTheme = true;
                        if (containsWordCI(buf, "highcontrast")) prefs.highContrast = true;
                    } else if (std::strstr(buf, "gtk-enable-animations")) {
                        if (std::strstr(buf, "=0") != nullptr || std::strstr(buf, "=false") != nullptr) {
                            prefs.reduceMotion = true;
                        }
                    }
                }
                std::fclose(f);
            }
        }
        return prefs;
    }

    void refreshSystemPreferences() {
        const SystemPreferences next = querySystemPreferences();
        const bool changed = !systemPrefsValid_ || next != cachedSystemPrefs_;
        cachedSystemPrefs_ = next;
        systemPrefsValid_ = true;
        if (changed && systemPrefsChangedHandler_) {
            systemPrefsChangedHandler_(next);
        }
    }

    static DBusHandlerResult onPortalSettingSignal(DBusConnection*, DBusMessage* msg, void* data) {
        if (msg && dbus_message_is_signal(msg, "org.freedesktop.portal.Settings", "SettingChanged")) {
            auto* self = static_cast<LinuxPlatform*>(data);
            if (self) self->refreshSystemPreferences();
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    static dbus_bool_t onAddWatch(DBusWatch* watch, void* data) {
        auto* owner = static_cast<WatchOwner*>(data);
        if (!owner || !owner->self) return FALSE;
        owner->self->dbusWatches_.push_back(WatchEntry{ owner->conn, watch });
        return TRUE;
    }

    static void onRemoveWatch(DBusWatch* watch, void* data) {
        auto* owner = static_cast<WatchOwner*>(data);
        if (!owner || !owner->self) return;
        auto& watches = owner->self->dbusWatches_;
        watches.erase(std::remove_if(watches.begin(), watches.end(),
                                     [watch](const WatchEntry& e) { return e.watch == watch; }),
                      watches.end());
    }

    static void onToggleWatch(DBusWatch*, void*) {}
    static void freeWatchOwner(void* data) { delete static_cast<WatchOwner*>(data); }

    void wakeEventLoop() {
        if (wakeFd_ < 0) return;
        const uint64_t one = 1;
        const ssize_t ignored = write(wakeFd_, &one, sizeof(one));
        (void)ignored;
    }

    void drainWakeFd() {
        if (wakeFd_ < 0) return;
        uint64_t val = 0;
        while (read(wakeFd_, &val, sizeof(val)) > 0) {
        }
    }

    // 存在常驻托盘或显式保活时保持事件循环运行
    bool shouldExit() const { return windows_.empty() && trayCount_ == 0 && !keepAlive_; }
    bool hasVisibleWindow() const {
        for (const auto& ctx : windows_) {
            if (!ctx->hidden && !ctx->destroyed && ctx->visible) return true;
        }
        return false;
    }

    void reloadDisplayRefreshes() {
        double defaultHz = 60.0;
        crtcs_ = queryCrtcRefreshes(display_, screen_, &defaultHz);
        defaultMonitorInterval_ = hzToInterval(defaultHz);
        for (auto& ctx : windows_) {
            if (!ctx->destroyed) refreshWindowMonitorInterval(*ctx);
        }
    }

    // 仅多屏时按窗口中心点匹配所在 CRTC 刷新率；单屏直接复用缓存，零 X11 往返
    void refreshWindowMonitorInterval(elx::WindowContext& ctx) const {
        if (crtcs_.empty()) {
            ctx.monitorInterval = defaultMonitorInterval_;
            return;
        }
        if (crtcs_.size() == 1) {
            ctx.monitorInterval = hzToInterval(crtcs_[0].hz);
            return;
        }
        int rx = 0, ry = 0;
        ::Window child = 0;
        if (ctx.xid && XTranslateCoordinates(display_, ctx.xid, RootWindow(display_, screen_),
                                             ctx.widthPx / 2, ctx.heightPx / 2, &rx, &ry, &child)) {
            for (const CrtcRefresh& c : crtcs_) {
                if (rx >= c.x && rx < c.x + c.w && ry >= c.y && ry < c.y + c.h) {
                    ctx.monitorInterval = hzToInterval(c.hz);
                    return;
                }
            }
        }
        ctx.monitorInterval = defaultMonitorInterval_;
    }

    Clock::duration intervalFor(const elx::WindowContext& ctx) const {
        const Clock::duration mon = ctx.monitorInterval > Clock::duration::zero()
                                        ? ctx.monitorInterval
                                        : defaultMonitorInterval_;
        if (frameInterval_ == Clock::duration::zero()) return mon;
        // 显式指定 targetFps > 0 时，最高帧率仍不超过窗口当前所在屏幕刷新率
        return std::max(frameInterval_, mon);
    }

    bool windowDue(const elx::WindowContext& ctx, Clock::time_point now) const {
        if (ctx.destroyed || ctx.hidden || !ctx.visible) return false;
        const bool wantDirty = ctx.dirty.load(std::memory_order_acquire);
        const bool wantTimer = ctx.hasDeadline && now >= ctx.deadline;
        if (!wantDirty && !wantTimer) return false;
        return now >= nextFrameAt_;
    }

    bool anyWindowDueNow() const {
        if (broadcastDirty_.load(std::memory_order_acquire)) return true;
        const auto now = Clock::now();
        for (const auto& ctx : windows_) {
            if (windowDue(*ctx, now)) return true;
        }
        return false;
    }

    int computePollTimeoutMs() const {
        if (idlePending_.load(std::memory_order_acquire)) return 0;   // 有待跑的常驻回调
        const auto now = Clock::now();
        bool hasWake = false;
        Clock::time_point soonest{};
        auto consider = [&](Clock::time_point tp) {
            if (!hasWake || tp < soonest) {
                soonest = tp;
                hasWake = true;
            }
        };
        for (const auto& ctx : windows_) {
            if (ctx->destroyed || ctx->hidden || !ctx->visible) continue;
            if (ctx->dirty.load(std::memory_order_acquire)) consider(nextFrameAt_);
            if (ctx->hasDeadline) consider(std::max(ctx->deadline, nextFrameAt_));
        }
        // 托盘定时唤醒（面板重启后重新选主）同样决定 poll 超时
        for (elx::TrayX11Sink* sink : traySinks_) {
            const Clock::time_point due = sink->trayDueTime();
            if (due != Clock::time_point{}) consider(due);
        }
        if (!hasWake) return -1;  // 空闲无限阻塞 → CPU = 0%
        if (soonest <= now) return 0;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(soonest - now).count();
        return static_cast<int>(std::min<long long>(ms + 1, 60000));
    }

    void waitForEvents(int timeoutMs) {
        std::vector<pollfd> pfds;
        pfds.reserve(2 + dbusWatches_.size());
        pfds.push_back(pollfd{ ConnectionNumber(display_), POLLIN, 0 });
        pfds.push_back(pollfd{ wakeFd_, POLLIN, 0 });

        std::vector<DBusWatch*> activeWatches;
        for (const WatchEntry& w : dbusWatches_) {
            if (!dbus_watch_get_enabled(w.watch)) continue;
            const int fd = dbus_watch_get_unix_fd(w.watch);
            if (fd < 0) continue;
            const unsigned int flags = dbus_watch_get_flags(w.watch);
            short events = 0;
            if (flags & DBUS_WATCH_READABLE) events |= POLLIN;
            if (flags & DBUS_WATCH_WRITABLE) events |= POLLOUT;
            if (events == 0) continue;
            pfds.push_back(pollfd{ fd, events, 0 });
            activeWatches.push_back(w.watch);
        }

        const int ready = poll(pfds.data(), static_cast<nfds_t>(pfds.size()), timeoutMs);
        if (ready <= 0) return;

        if (pfds[1].revents & POLLIN) drainWakeFd();
        for (size_t i = 0; i < activeWatches.size(); ++i) {
            const short re = pfds[2 + i].revents;
            if (re == 0) continue;
            DBusWatch* w = activeWatches[i];
            // 前一条 watch 回调可能已移除/释放本 watch，先校验存活防止 UAF
            const bool stillAlive = std::any_of(dbusWatches_.begin(), dbusWatches_.end(),
                                                [w](const WatchEntry& e) { return e.watch == w; });
            if (!stillAlive) continue;
            unsigned int flags = 0;
            if (re & POLLIN) flags |= DBUS_WATCH_READABLE;
            if (re & POLLOUT) flags |= DBUS_WATCH_WRITABLE;
            if (re & POLLERR) flags |= DBUS_WATCH_ERROR;
            if (re & POLLHUP) flags |= DBUS_WATCH_HANGUP;
            dbus_watch_handle(w, flags);
        }
    }

    void pumpAllEvents() {
        if (broadcastDirty_.exchange(false, std::memory_order_acq_rel)) {
            for (auto& ctx : windows_) ctx->dirty.store(true, std::memory_order_release);
            // 跨线程广播期间若已无可见窗口，转交零可见窗口冲洗通道，避免丢唤醒
            if (!hasVisibleWindow() && hasIdleTick_.load(std::memory_order_acquire)) {
                idlePending_.store(true, std::memory_order_release);
            }
        }
        drainDbus();
        while (XPending(display_) > 0) {
            XEvent ev{};
            XNextEvent(display_, &ev);
            dispatchX11Event(ev);
        }
        drainDbus();
    }

    void dispatchX11Event(const XEvent& ev) {
        // 剪贴板 SelectionRequest 服务
        if (ev.type == SelectionRequest && ev.xselectionrequest.owner == clipWin_) {
            clipboard_.handleSelectionRequest(display_, atoms_, ev.xselectionrequest);
            return;
        }
        // ICCCM INCR 分块剪贴板发送续传
        if (ev.type == PropertyNotify && ev.xproperty.state == PropertyDelete && clipboard_.hasPendingIncr()) {
            if (clipboard_.advanceIncrTransfer(display_, ev.xproperty)) return;
        }
        // XKB 键盘布局/修饰键同步
        if (xkbEventBase_ >= 0 && ev.type == xkbEventBase_) {
            const auto* xkbev = reinterpret_cast<const XkbEvent*>(&ev);
            if (xkbev->any.xkb_type == XkbStateNotify && xkbState_) {
                xkb_state_update_mask(xkbState_, xkbev->state.base_mods, xkbev->state.latched_mods,
                                      xkbev->state.locked_mods, xkbev->state.base_group, xkbev->state.latched_group,
                                      xkbev->state.locked_group);
            } else if (xkbev->any.xkb_type == XkbNewKeyboardNotify || xkbev->any.xkb_type == XkbMapNotify) {
                rebuildXkbKeymap();
            }
            return;
        }
        // XRandR 显示器配置或刷新率热变化
        if (rrEventBase_ >= 0 &&
            (ev.type == rrEventBase_ + RRScreenChangeNotify || ev.type == rrEventBase_ + RRNotify)) {
            XEvent mutableEv = ev;
            XRRUpdateConfiguration(&mutableEv);
            reloadDisplayRefreshes();
            return;
        }
        // 根窗口 DPI / Xft / 主题属性热变化
        if (ev.type == PropertyNotify && ev.xproperty.window == RootWindow(display_, screen_) &&
            ev.xproperty.atom == atoms_.resourceManager) {
            const float newDpi = elx::queryX11Dpi(display_);
            for (auto& ctx : windows_) elx::handleX11DpiChanged(*ctx, newDpi);
            for (elx::TrayX11Sink* sink : traySinks_) sink->onTrayDpiChanged(newDpi);
            refreshSystemPreferences();
            return;
        }
        // MIT-SHM 异步提交完成通知
        if (shmEventBase_ >= 0 && ev.type == shmEventBase_ + ShmCompletion) {
            const auto& shmEv = *reinterpret_cast<const XShmCompletionEvent*>(&ev);
            for (auto& ctx : windows_) {
                if (ctx->xid == shmEv.drawable) {
                    elx::handleX11ShmCompletion(*ctx, shmEv);
                    break;
                }
            }
            return;
        }

        // 路由到目标窗口
        for (size_t i = 0; i < windows_.size(); ++i) {
            if (windows_[i]->xid == ev.xany.window) {
                elx::WindowContext& ctx = *windows_[i];
                elx::handleX11WindowEvent(ctx, ev, xkbState_);
                if (ev.type == ConfigureNotify && !ctx.destroyed) refreshWindowMonitorInterval(ctx);
                return;
            }
        }

        // 托盘窗口（图标、菜单）及根窗口 MANAGER 广播不在 windows_ 里：交给托盘接缝自行认领
        const std::vector<elx::TrayX11Sink*> sinks = traySinks_;
        for (elx::TrayX11Sink* sink : sinks) {
            if (std::find(traySinks_.begin(), traySinks_.end(), sink) == traySinks_.end()) continue;
            if (sink->handleTrayX11Event(ev)) return;
        }
    }

    void tickDueWindows() {
        const auto now = Clock::now();
        bool anyTicked = false;
        Clock::duration maxInterval = Clock::duration::zero();
        for (size_t i = 0; i < windows_.size(); ++i) {
            elx::WindowContext& ctx = *windows_[i];
            if (!windowDue(ctx, now)) continue;
            maxInterval = std::max(maxInterval, intervalFor(ctx));
            ctx.dirty.store(false, std::memory_order_release);
            if (ctx.hasDeadline && now >= ctx.deadline) ctx.hasDeadline = false;
            if (ctx.frame) ctx.frame(ctx.frameUser);
            if (a11y_ && a11y_->active()) a11y_->refreshWindow(ctx);
            anyTicked = true;
        }
        anyVisible_.store(hasVisibleWindow(), std::memory_order_release);
        if (anyTicked) {
            const Clock::duration interval =
                maxInterval > Clock::duration::zero() ? maxInterval : defaultMonitorInterval_;
            const Clock::time_point doneNow = Clock::now();
            const Clock::time_point base = (nextFrameAt_ == Clock::time_point{}) ? now : nextFrameAt_;
            Clock::time_point next = base + interval;
            if (next <= doneNow) {
                // 若本帧超时或从空闲刚恢复，重新对齐到本轮帧起点/完成时刻，避免连环补帧突刺
                next = now + interval;
                if (next <= doneNow) next = doneNow;
            }
            nextFrameAt_ = next;
        }
    }

    // 严格析构顺序：框架记账先销毁 View/SurfaceCairo，再 XShmDetach/shmdt 与 XDestroyWindow，最后 delete Window
    void reapDestroyed() {
        std::vector<std::unique_ptr<elx::WindowContext>> dead;
        for (;;) {
            for (auto it = windows_.begin(); it != windows_.end();) {
                if ((*it)->destroyed) {
                    dead.push_back(std::move(*it));
                    it = windows_.erase(it);
                } else {
                    ++it;
                }
            }
            // 属主已销毁：连带销毁它拥有的窗口，避免留下无主顶层窗
            bool cascaded = false;
            for (auto& ctx : windows_) {
                if (ctx->owner == nullptr) continue;
                const bool ownerGone =
                    std::any_of(dead.begin(), dead.end(), [&](const std::unique_ptr<elx::WindowContext>& gone) {
                        return gone->window == ctx->owner;
                    });
                if (!ownerGone) continue;
                ctx->destroyed = true;   // 资源在下面的回收段统一释放
                cascaded = true;
            }
            if (!cascaded) break;
        }
        for (auto& ctx : dead) {
            if (a11y_) a11y_->onWindowDestroyed(*ctx);
            if (destroyedHook_) destroyedHook_(destroyedUser_, ctx->window);
            if (ctx->onClosed) ctx->onClosed(ctx->closedUser);
            elx::destroyX11WindowResources(*ctx);
            delete ctx->window;
            ctx->window = nullptr;
        }
        anyVisible_.store(hasVisibleWindow(), std::memory_order_release);
    }

    void closeAllWindows() {
        for (auto& ctx : windows_) ctx->destroyed = true;
        reapDestroyed();
    }

    Display* display_ = nullptr;
    int screen_ = 0;
    elx::X11Atoms atoms_{};
    int shmEventBase_ = -1;
    bool shmAvailable_ = false;
    int xkbEventBase_ = -1;
    xkb_context* xkbCtx_ = nullptr;
    xkb_keymap* xkbKeymap_ = nullptr;
    xkb_state* xkbState_ = nullptr;
    int wakeFd_ = -1;
    ::Window clipWin_ = 0;
    elx::LinuxClipboard clipboard_;

    DBusConnection* sessionBus_ = nullptr;
    std::vector<DBusConnection*> dbusConns_;
    std::vector<WatchEntry> dbusWatches_;
    std::unique_ptr<elx::LinuxA11y> a11y_;
    bool nestedLoop_ = false;   // 正跑在 runModalLoop 里（模态对话框）

    std::vector<std::unique_ptr<elx::WindowContext>> windows_;
    std::vector<elx::TrayX11Sink*> traySinks_;   // 托盘窗口的 X11 事件与定时唤醒
    std::atomic<bool> broadcastDirty_{ false };
    int nextWindowId_ = 1;
    int trayCount_ = 0;
    void* destroyedUser_ = nullptr;                        // 框架记账回调（App 层注册）
    el::WindowDestroyedHook destroyedHook_ = nullptr;
    std::function<void()> idleTick_;             // 零可见窗口时的驱动（App 层注册）
    std::atomic<bool> hasIdleTick_{ false };
    std::atomic<bool> anyVisible_{ false };
    std::atomic<bool> idlePending_{ false };     // 有一次待跑的零可见窗口冲洗回调
    bool keepAlive_ = false;                     // 无窗口且无托盘时是否保持事件循环常驻
    bool quitting_ = false;
    int targetFps_ = 0;
    int rrEventBase_ = -1;
    std::vector<CrtcRefresh> crtcs_;
    Clock::duration defaultMonitorInterval_ = hzToInterval(60.0);
    Clock::duration frameInterval_{};
    Clock::time_point nextFrameAt_{};
    Clock::time_point lastInputAt_{ Clock::now() };
    std::function<void(const SystemPreferences&)> systemPrefsChangedHandler_;
    mutable SystemPreferences cachedSystemPrefs_{};
    mutable bool systemPrefsValid_ = false;
    elx::LinuxSessionWatcher sessionWatcher_;
};

}  // namespace

namespace elx {

void requestWindowFrame(WindowContext& ctx) { static_cast<LinuxPlatform*>(ctx.platform)->requestWindowFrame(ctx); }
void requestWindowFrameAt(WindowContext& ctx, double secondsFromNow) {
    static_cast<LinuxPlatform*>(ctx.platform)->requestWindowFrameAt(ctx, secondsFromNow);
}
void emitInputEvent(WindowContext& ctx, const el::InputEvent& ev) {
    static_cast<LinuxPlatform*>(ctx.platform)->emit(ctx, ev);
}
void markWindowClosed(WindowContext& ctx) { static_cast<LinuxPlatform*>(ctx.platform)->markWindowClosed(ctx); }
void notifyWindowVisibilityChanged(void* platform) {
    if (platform) static_cast<LinuxPlatform*>(platform)->notifyVisibilityChanged();
}
void noteUserInputTime(void* platform) {
    if (platform) static_cast<LinuxPlatform*>(platform)->noteUserInput();
}

}  // namespace elx

el::Platform* el::createLinuxPlatform() {
    auto* p = new LinuxPlatform();
    if (!p->valid()) {
        delete p;
        return nullptr;
    }
    return p;
}

el::Platform* el::createDefaultPlatform() { return createLinuxPlatform(); }
