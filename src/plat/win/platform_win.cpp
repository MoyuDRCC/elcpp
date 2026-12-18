// Win32 平台实现：消息循环与帧调度、窗口集合、输入事件翻译、IME 时序、剪贴板、光标。
// 每个窗口的状态在 elc::WindowContext 里；本文件只保留真正属于进程的那部分（06 §4）。
#include "el/backends.h"
#include "el/plat/platform.h"
#include "a11y_win.h"
#include "desktop_win.h"
#include "plat_win_internal.h"

#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#if !defined(NDEBUG)
#include <dbghelp.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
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

using Clock = elc::Clock;

#if !defined(NDEBUG)
std::atomic<bool> gSymReady{ false };

// 开发期崩溃定位：打印异常地址与调用栈，配合链接器 /MAP 解析符号
LONG WINAPI crashTrace(EXCEPTION_POINTERS* info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code == 0xE06D7363u || code == DBG_PRINTEXCEPTION_C || code == DBG_PRINTEXCEPTION_WIDE_C) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    HANDLE process = GetCurrentProcess();
    if (!gSymReady.exchange(true)) {
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(process, nullptr, TRUE);
    }
    std::fprintf(stderr, "[crash] code=0x%08lX addr=%p\n", static_cast<unsigned long>(code),
                 info->ExceptionRecord->ExceptionAddress);

    void* frames[40];
    const USHORT n = RtlCaptureStackBackTrace(0, 40, frames, nullptr);
    char buffer[sizeof(SYMBOL_INFO) + 256];
    for (USHORT i = 0; i < n; ++i) {
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 displacement = 0;
        const DWORD64 addr = reinterpret_cast<DWORD64>(frames[i]);
        IMAGEHLP_LINE64 line{ sizeof(IMAGEHLP_LINE64) };
        DWORD lineDisplacement = 0;
        if (SymFromAddr(process, addr, &displacement, symbol)) {
            if (SymGetLineFromAddr64(process, addr, &lineDisplacement, &line)) {
                std::fprintf(stderr, "[crash]   #%u %s+0x%llx (%s:%lu)\n", i, symbol->Name,
                             static_cast<unsigned long long>(displacement), line.FileName, line.LineNumber);
            } else {
                std::fprintf(stderr, "[crash]   #%u %s+0x%llx\n", i, symbol->Name,
                             static_cast<unsigned long long>(displacement));
            }
        } else {
            std::fprintf(stderr, "[crash]   #%u %p\n", i, frames[i]);
        }
    }
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

void installCrashTraceOnce() {
    static const bool installed = [] {
        if (std::getenv("EL_CRASH_TRACE") != nullptr) {
            AddVectoredExceptionHandler(1, crashTrace);
            return true;
        }
        return false;
    }();
    (void)installed;
}
#else
void installCrashTraceOnce() {}
#endif

// 平台内部错误直接进调试输出（platform_win 不链接核心日志实现）
void logError(const wchar_t* text) {
    OutputDebugStringW(L"[plat] error: ");
    OutputDebugStringW(text);
    OutputDebugStringW(L"\n");
}

// GetKeyState 的高位为 1 表示该键当前按下
bool isKeyDown(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

// 按显示器句柄查询当前刷新间隔（驱动报告 0 或 1 表示默认刷新率，按 60 Hz 计算）
Clock::duration monitorFrameIntervalFor(HMONITOR handle) {
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    const DWORD hz = GetMonitorInfoW(handle, &monitor) &&
                             EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
                             mode.dmDisplayFrequency > 1
                         ? mode.dmDisplayFrequency : 60;
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hz));
}

// 刷新窗口所在显示器的刷新间隔缓存：默认仅在跨屏或未初始化时查询系统设置，系统改刷新率时强制刷新
void refreshMonitorInterval(elc::WindowContext& ctx, bool force = false) {
    if (!ctx.hwnd) return;
    const HMONITOR handle = MonitorFromWindow(ctx.hwnd, MONITOR_DEFAULTTONEAREST);
    if (!force && handle == ctx.monitor && ctx.monitorInterval > Clock::duration::zero()) return;
    ctx.monitor = handle;
    ctx.monitorInterval = monitorFrameIntervalFor(handle);
}

class Win32Platform final : public el::Platform {
public:
    Win32Platform();
    ~Win32Platform() override;

    el::Window* createWindow(const el::WindowConfig& cfg) override;
    void destroyWindow(el::Window* window) override;
    void setWindowInputBlocked(el::Window* window, bool blocked) override;
    void setWindowDestroyedHook(void* user, el::WindowDestroyedHook hook) override {
        destroyedUser_ = user;
        destroyedHook_ = hook;
    }
    el::Tray* createTray(const el::TrayConfig& cfg) override;
    void trayReleased();
    void runEventLoop() override;
    void quit() override;
    void requestFrame() override;
    void setTargetFps(int fps) override;
    int targetFps() const override { return targetFps_; }
    // Windows 平台统一按显示器刷新率或显式 targetFps 走高精度帧门闸节流，交由 DWM 合成无撕裂呈现，
    // 不额外叠加交换链阻塞式 VSync（避免双缓冲高刷屏掉半速及软件渲染无 VSync 限速失效）
    bool claimVsyncBarrier() override { return false; }
    void setIdleTick(std::function<void()> fn) override {
        idleTick_ = std::move(fn);
        hasIdleTick_.store(static_cast<bool>(idleTick_), std::memory_order_release);
        idlePending_.store(false, std::memory_order_release);
    }
    void setKeepAlive(bool keepAlive) override {
        keepAlive_ = keepAlive;
        if (shouldExit() && !quitting_) PostQuitMessage(0);
    }
    bool runModalLoop(const std::function<bool()>& done) override;
    std::wstring clipboardText() override;
    void setClipboardText(std::wstring_view text) override;
    void setClipboardTextConcealed(std::wstring_view text) override;
    bool hasClipboardText() override;
    bool hasClipboardImage() override;
    el::ClipboardImage clipboardImage() override;
    bool setClipboardImage(const el::ClipboardImage& image) override;
    bool hasClipboardFiles() override;
    std::vector<std::wstring> clipboardFiles() override;
    bool clipboardHasOfficeRichFormat() override;
    bool showSystemNotification(const el::SystemNotification& notice) override;
    bool startFileDrag(const std::vector<std::wstring>& paths) override;
    void openUrl(std::wstring_view url) override;
    void debugOutput(const char* utf8Line) override;
    void setA11yHost(const el::A11yHost& host) override;
    void notifyA11y(el::Window* window, el::A11yEvent ev, uint32_t nodeId) override;
    bool a11yActive(el::Window* window) const override;
    std::vector<el::DisplayInfo> displays() const override;
    el::Window* windowFromScreenPoint(el::Point screenDip) const override;
    SystemPreferences systemPreferences() const override;
    void setSystemPreferencesChangedHandler(std::function<void(const SystemPreferences&)> cb) override {
        systemPrefsChangedHandler_ = std::move(cb);
        cachedSystemPrefs_ = querySystemPreferences();
        systemPrefsValid_ = true;
    }
    float wheelStepDip() const override {
        UINT lines = 3;
        if (SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) {
            if (lines == WHEEL_PAGESCROLL) return 240.f;
            if (lines > 0) return std::clamp(static_cast<float>(lines) * 32.f, 32.f, 240.f);
        }
        return 96.f;
    }
    void setSessionEventHandler(std::function<void(SessionEvent)> cb) override {
        elc::startSessionHost(std::move(cb));
    }
    uint64_t systemIdleMs() const override { return elc::winSystemIdleMs(); }
    UriSchemeInfo queryUriScheme(std::wstring_view scheme) const override {
        return elc::winQueryUriScheme(scheme);
    }
    bool registerUriScheme(std::wstring_view scheme, std::wstring_view displayName) override {
        return elc::winRegisterUriScheme(scheme, displayName);
    }

    void notifyVisibilityChanged() { refreshVisibleFlag(); }

    // ---- window_win.cpp 的三个入口 ----
    void requestWindowFrame(elc::WindowContext& ctx);
    void requestWindowFrameAt(elc::WindowContext& ctx, double secondsFromNow);
    LRESULT dispatch(elc::WindowContext& ctx, UINT msg, WPARAM wp, LPARAM lp, bool* handled);

private:
    bool pumpMessages();
    void reapDestroyed();
    void closeAllWindows();
    bool hasWindows() const { return !windows_.empty(); }
    // 存在常驻托盘或显式保活时保持事件循环运行
    bool shouldExit() const { return windows_.empty() && trayCount_ == 0 && !keepAlive_; }
    bool hasVisibleWindow() const {
        for (const auto& ctx : windows_) {
            if (!ctx->hidden && !ctx->destroyed && IsWindowVisible(ctx->hwnd)) return true;
        }
        return false;
    }

    bool anyModal() const;
    bool windowDue(const elc::WindowContext& ctx, Clock::time_point now) const;
    Clock::time_point nextWake() const;
    DWORD waitTimeout() const;
    void waitForWork();
    void refreshVisibleFlag();
    Clock::duration intervalFor(const elc::WindowContext& ctx) const;
    void advanceFrameGate(Clock::time_point frameStart, Clock::duration interval);
    void tickDueWindows();
    void tickWindow(elc::WindowContext& ctx, bool updateGate = true);
    bool tryModalSyncTick(elc::WindowContext& ctx);
    void postWake(elc::WindowContext& ctx);
    void scheduleWake(elc::WindowContext& ctx);
    void cancelWakeTimer(elc::WindowContext& ctx);
    void scheduleAllWakes();

    void emit(elc::WindowContext& ctx, const el::InputEvent& ev) const;
    void emitResize(elc::WindowContext& ctx) const;
    el::Point clientDip(elc::WindowContext& ctx, LPARAM lp) const;
    el::Size clientSizeDip(elc::WindowContext& ctx) const;
    LRESULT pointerEvent(elc::WindowContext& ctx, el::InputType type, int button, LPARAM lp);
    void compositionChanged(elc::WindowContext& ctx, DWORD flags);
    bool readCompositionString(HIMC imm, DWORD kind, std::wstring& out);
    void emitTextEvent(elc::WindowContext& ctx, el::InputType type, const std::wstring& text);
    void cancelComposition(elc::WindowContext& ctx);
    void dropFiles(elc::WindowContext& ctx, HDROP drop);
    HWND clipboardOwner() const;

    struct SuppressWakeScope {
        const elc::WindowContext*& slot;
        const elc::WindowContext* prev;
        SuppressWakeScope(const elc::WindowContext*& s, const elc::WindowContext& ctx) : slot(s), prev(s) { s = &ctx; }
        ~SuppressWakeScope() { slot = prev; }
        SuppressWakeScope(const SuppressWakeScope&) = delete;
        SuppressWakeScope& operator=(const SuppressWakeScope&) = delete;
    };

    std::vector<std::unique_ptr<elc::WindowContext>> windows_;
    std::vector<HWND> liveHandles_;   // 跨线程广播专用：只放句柄，避免跨线程碰窗口对象
    mutable std::mutex liveMutex_;
    int nextWindowId_ = 1;
    int trayCount_ = 0;
    void* destroyedUser_ = nullptr;                        // 框架记账回调（App 层注册）
    el::WindowDestroyedHook destroyedHook_ = nullptr;
    std::function<void()> idleTick_;    // 零可见窗口时的驱动（App 层注册）
    std::atomic<bool> hasIdleTick_{ false };
    std::atomic<bool> anyVisible_{ false };
    bool keepAlive_ = false;            // 无窗口且无托盘时是否保持事件循环常驻
    bool nestedLoop_ = false;           // 正跑在 runModalLoop 里（模态对话框）
    std::atomic<bool> idlePending_{ false };  // 有一拍待跑的零可见窗口冲洗回调
    HANDLE wakeTimer_ = nullptr;        // 高精度可等待定时器（消除默认 15.6ms 节拍导致的 32fps 降频）
    el::A11yHost a11yHost_{};   // 语义快照来源（App 注册）；动作在 UI 线程执行
    const elc::WindowContext* suppressWakeCtx_ = nullptr;  // WM_SIZE/WM_PAINT 准备同步出帧时暂缓该窗口重复 Post/SetTimer
    bool quitting_ = false;
    int targetFps_ = 0;               // 帧率上限（0 = 跟随当前所在显示器刷新率）
    Clock::duration frameInterval_{}; // 显式上限换算的帧间隔（0 = 跟随当前所在显示器刷新率）
    Clock::time_point nextFrameAt_{}; // 下一帧最早开始时间（帧率门闸）
    SystemPreferences querySystemPreferences() const;
    void refreshSystemPreferences();

    DWORD uiThread_ = 0;
    std::function<void(const SystemPreferences&)> systemPrefsChangedHandler_;
    mutable SystemPreferences cachedSystemPrefs_{};
    mutable bool systemPrefsValid_ = false;
};

Win32Platform::Win32Platform() {
    installCrashTraceOnce();
    // Per-Monitor V2：必须在任何窗口创建之前设置，否则窗口按 DPI 虚拟化（06 §5）
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDPIAware();   // 老系统只有系统级 DPI 感知
    }
    uiThread_ = GetCurrentThreadId();
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
    constexpr DWORD kHighResFlag = 0x00000002;
#else
    constexpr DWORD kHighResFlag = CREATE_WAITABLE_TIMER_HIGH_RESOLUTION;
#endif
    wakeTimer_ = CreateWaitableTimerExW(nullptr, nullptr, kHighResFlag, TIMER_ALL_ACCESS);
}

Win32Platform::~Win32Platform() {
    elc::stopSessionHost();
    closeAllWindows();
    elc::winShutdownDesktop();
    if (wakeTimer_) {
        CloseHandle(wakeTimer_);
        wakeTimer_ = nullptr;
    }
}

el::Window* Win32Platform::createWindow(const el::WindowConfig& cfg) {
    auto ctx = std::make_unique<elc::WindowContext>();
    ctx->platform = this;
    ctx->id = nextWindowId_++;
    elc::a11yBindHost(*ctx, a11yHost_);
    el::Window* window = elc::createWindow(cfg, *ctx);
    if (!window) return nullptr;
    ctx->window = window;
    refreshMonitorInterval(*ctx, true);
    {
        std::lock_guard<std::mutex> lock(liveMutex_);
        liveHandles_.push_back(ctx->hwnd);
    }
    windows_.push_back(std::move(ctx));
    refreshVisibleFlag();
    return window;
}

el::Tray* Win32Platform::createTray(const el::TrayConfig& cfg) {
    el::Tray* tray = elc::createTray(cfg, this);
    if (tray) ++trayCount_;
    return tray;
}

// 托盘析构后回调：托盘是退出条件的一半
void Win32Platform::trayReleased() {
    if (trayCount_ > 0) --trayCount_;
    if (shouldExit()) PostQuitMessage(0);
}

void Win32Platform::destroyWindow(el::Window* window) {
    for (auto& ctx : windows_) {
        if (ctx->window != window) continue;
        if (IsWindow(ctx->hwnd)) {
            HWND own = GetWindow(ctx->hwnd, GW_OWNER);
            if (own && !IsWindowEnabled(own)) {
                bool otherOwned = false;
                for (const auto& c : windows_) {
                    if (!c->destroyed && c->hwnd != ctx->hwnd && GetWindow(c->hwnd, GW_OWNER) == own) {
                        otherOwned = true;
                        break;
                    }
                }
                if (!otherOwned) EnableWindow(own, TRUE);
            }
            DestroyWindow(ctx->hwnd);
        }
        return;
    }
}

// 属主窗口在模态期间失活：系统级禁用，点击与激活都会被忽略，输入全部落到对话框
void Win32Platform::setWindowInputBlocked(el::Window* window, bool blocked) {
    for (auto& ctx : windows_) {
        if (ctx->window != window) continue;
        if (IsWindow(ctx->hwnd)) EnableWindow(ctx->hwnd, blocked ? FALSE : TRUE);
        return;
    }
}

void Win32Platform::runEventLoop() {
    for (;;) {
        if (!pumpMessages()) break;                       // 处理输入，遇 WM_QUIT 结束
        if (idlePending_.exchange(false, std::memory_order_acq_rel) && idleTick_) {
            idleTick_();
            reapDestroyed();   // 回调里可能建窗/关窗
        }
        if (quitting_ || shouldExit()) break;
        tickDueWindows();
        if (quitting_ || shouldExit()) break;             // 最后一个窗口已销毁且无托盘
        waitForWork();
    }
    closeAllWindows();   // 退出时释放窗口的系统资源，平台对象本身由装配层释放
    // 消费本轮 quit() 投递的残留 WM_QUIT，避免同线程后续消息循环误收退出消息
    MSG quitMsg{};
    while (PeekMessageW(&quitMsg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE)) {}
}

// 嵌套帧循环：模态对话框把调用线程借给 UI。不做 closeAllWindows —— 窗口要在外层循环退出时才统一释放
bool Win32Platform::runModalLoop(const std::function<bool()>& done) {
    if (nestedLoop_) return false;
    nestedLoop_ = true;
    while (!done()) {
        if (!pumpMessages()) {   // 期间收到 WM_QUIT：退回去让外层循环收尾
            PostQuitMessage(0);
            break;
        }
        if (idlePending_.exchange(false, std::memory_order_acq_rel) && idleTick_) {
            idleTick_();
            reapDestroyed();
        }
        if (quitting_ || shouldExit() || done()) break;
        tickDueWindows();
        if (quitting_ || shouldExit()) break;
        waitForWork();
    }
    nestedLoop_ = false;
    return true;
}

bool Win32Platform::pumpMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        // 线程消息（hwnd 为空）仅用于唤醒阻塞等待；实际冲洗放在外层循环，避免系统模态菜单吞消息导致卡死
        if (msg.hwnd == nullptr && msg.message == elc::kIdleWakeMessage) {
            continue;
        }
        TranslateMessage(&msg);          // WM_KEYDOWN → WM_CHAR（非 IME 字符输入）
        DispatchMessageW(&msg);
        reapDestroyed();                 // 销毁发生在窗口过程里，回收放到消息之后
    }
    return true;
}

void Win32Platform::reapDestroyed() {
    std::vector<std::unique_ptr<elc::WindowContext>> dead;
    for (auto it = windows_.begin(); it != windows_.end();) {
        if ((*it)->destroyed) {
            dead.push_back(std::move(*it));
            it = windows_.erase(it);
        } else {
            ++it;
        }
    }
    if (dead.empty()) return;
    for (auto& ctx : dead) {
        {
            std::lock_guard<std::mutex> lock(liveMutex_);
            // 只删一条：HWND 值可能已被系统复用给新窗口，按值整批删会把新窗口一起踢出广播表
            const auto hit = std::find(liveHandles_.begin(), liveHandles_.end(), ctx->hwnd);
            if (hit != liveHandles_.end()) liveHandles_.erase(hit);
        }
        // 无障碍先断开：客户端持有的旧引用立刻失效，之后不再碰这个窗口
        elc::a11yRelease(*ctx);
        // 框架记账先跑：视图与 Surface 必须先于窗口对象释放（Surface 析构会回调 Renderer）
        if (destroyedHook_) destroyedHook_(destroyedUser_, ctx->window);
        // 应用侧通知：句柄已销毁、对象仍在，应用只在这里回收自己的窗口状态
        if (ctx->onClosed) ctx->onClosed(ctx->closedUser);
        delete ctx->window;
        ctx->window = nullptr;
    }
    // 回调里可能又建了窗口（"关掉一个窗口、顺手再开一个"是常见流程）：
    // 重排一次窗口定时器，模态循环里新窗口才不会等不到帧
    refreshVisibleFlag();
    scheduleAllWakes();
    if (shouldExit() && !quitting_) PostQuitMessage(0);
}

void Win32Platform::closeAllWindows() {
    std::vector<HWND> targets;
    for (auto& ctx : windows_) targets.push_back(ctx->hwnd);
    for (HWND hwnd : targets) {
        if (IsWindow(hwnd)) DestroyWindow(hwnd);
    }
    reapDestroyed();
}

void Win32Platform::quit() {
    quitting_ = true;
    PostQuitMessage(0);   // 外层循环下一轮取消息时退出
}

// ---------------- 帧调度 ----------------

bool Win32Platform::anyModal() const {
    for (const auto& ctx : windows_) {
        if (ctx->modalLoop) return true;
    }
    return false;
}

bool Win32Platform::windowDue(const elc::WindowContext& ctx, Clock::time_point now) const {
    // 不可见（含随属主窗口一起隐藏）就不出帧，别在看不见的窗口上空转
    if (ctx.hidden || ctx.destroyed || !ctx.frame || !IsWindowVisible(ctx.hwnd)) return false;
    const bool wantDirty = ctx.dirty.load(std::memory_order_acquire);
    const bool wantTimer = ctx.hasDeadline && now >= ctx.deadline;
    if (!wantDirty && !wantTimer) return false;
    return now >= nextFrameAt_;
}

Clock::time_point Win32Platform::nextWake() const {
    Clock::time_point due = Clock::time_point::max();
    for (const auto& ctx : windows_) {
        if (ctx->hidden || ctx->destroyed || !ctx->frame || !IsWindowVisible(ctx->hwnd)) continue;
        if (ctx->hasDeadline) due = std::min(due, std::max(ctx->deadline, nextFrameAt_));
        if (ctx->dirty.load(std::memory_order_acquire)) due = std::min(due, nextFrameAt_);
    }
    return due;
}

DWORD Win32Platform::waitTimeout() const {
    if (idlePending_.load(std::memory_order_acquire)) return 0;   // 队列里有零可见窗口待冲洗任务：立刻回去处理，别再阻塞
    const Clock::time_point due = nextWake();
    if (due == Clock::time_point::max()) return INFINITE;   // 无定时任务也无帧请求：完全阻塞
    const Clock::time_point now = Clock::now();
    if (due <= now) return 0;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(due - now).count();
    return static_cast<DWORD>(std::max(ms, 1LL));   // 至少 1ms，避免空转
}

void Win32Platform::refreshVisibleFlag() {
    anyVisible_.store(hasVisibleWindow(), std::memory_order_release);
}

void Win32Platform::waitForWork() {
    refreshVisibleFlag();
    if (idlePending_.load(std::memory_order_acquire)) return;
    const Clock::time_point due = nextWake();
    if (due == Clock::time_point::max()) {
        // 无定时任务也无帧请求：完全阻塞（空闲 CPU = 0%）
        MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        return;
    }
    const Clock::time_point now = Clock::now();
    if (due <= now) return;
    if (wakeTimer_) {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(due - now).count();
        LARGE_INTEGER li{};
        // 相对负值（100ns 单位），下限 0.5ms 防忙等
        li.QuadPart = -std::max<LONGLONG>(5000LL, ns / 100LL);
        if (SetWaitableTimer(wakeTimer_, &li, 0, nullptr, nullptr, FALSE)) {
            MsgWaitForMultipleObjectsEx(1, &wakeTimer_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            return;
        }
    }
    MsgWaitForMultipleObjectsEx(0, nullptr, waitTimeout(), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

Clock::duration Win32Platform::intervalFor(const elc::WindowContext& ctx) const {
    const Clock::duration mon = ctx.monitorInterval > Clock::duration::zero()
                                    ? ctx.monitorInterval
                                    : monitorFrameIntervalFor(MonitorFromWindow(ctx.hwnd, MONITOR_DEFAULTTONEAREST));
    // targetFps = 0 或拖动缩放期间：直接按窗口当前所在显示器刷新率控帧（硬件/软件后端一致）
    if (frameInterval_ == Clock::duration::zero() || ctx.modalLoop) return mon;
    // 显式指定 targetFps > 0 时，最高帧率仍不超过当前屏幕刷新率（取较大帧间隔）
    return std::max(frameInterval_, mon);
}

void Win32Platform::requestWindowFrame(elc::WindowContext& ctx) {
    ctx.dirty.store(true, std::memory_order_release);
    if (anyModal()) scheduleWake(ctx);   // 模态循环里外层调度停摆，靠窗口定时器驱动
}

void Win32Platform::requestWindowFrameAt(elc::WindowContext& ctx, double secondsFromNow) {
    const Clock::time_point due =
        Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(secondsFromNow));
    if (!ctx.hasDeadline || due < ctx.deadline) ctx.deadline = due;   // 只保留最近的到期时间
    ctx.hasDeadline = true;
    scheduleWake(ctx);
}

void Win32Platform::requestFrame() {
    if (GetCurrentThreadId() == uiThread_) {
        for (auto& ctx : windows_) {
            if (!ctx->destroyed) ctx->dirty.store(true, std::memory_order_release);
        }
        refreshVisibleFlag();
    } else {
        // 跨线程：只投递消息，不碰窗口对象与 windows_ 容器
        std::vector<HWND> targets;
        {
            std::lock_guard<std::mutex> lock(liveMutex_);
            targets = liveHandles_;
        }
        for (HWND hwnd : targets) PostMessageW(hwnd, elc::kFrameWakeMessage, 0, 0);
    }
    // 没有任何可见窗口：标记待冲洗并投线程唤醒消息（即使消息被系统模态菜单吞掉，idlePending_ 仍在，主循环返回即刻消费）
    if (!anyVisible_.load(std::memory_order_acquire) && hasIdleTick_.load(std::memory_order_acquire) &&
        !idlePending_.exchange(true, std::memory_order_acq_rel)) {
        PostThreadMessageW(uiThread_, elc::kIdleWakeMessage, 0, 0);
    }
}

void Win32Platform::postWake(elc::WindowContext& ctx) {
    if (ctx.wakePosted.exchange(true) || !ctx.hwnd) return;   // 队列里最多挂一条
    if (!PostMessageW(ctx.hwnd, elc::kFrameWakeMessage, 0, 0)) {
        ctx.wakePosted.store(false);
    }
}

void Win32Platform::cancelWakeTimer(elc::WindowContext& ctx) {
    if (!ctx.hasWakeTimer) return;
    KillTimer(ctx.hwnd, reinterpret_cast<UINT_PTR>(&ctx));
    ctx.hasWakeTimer = false;
}

// 系统模态循环里外层 for 停摆：用窗口定时器按最近到期时间唤醒该窗口（06 §4.1）
void Win32Platform::scheduleWake(elc::WindowContext& ctx) {
    if (suppressWakeCtx_ == &ctx) return;
    if (!anyModal() || ctx.hidden || ctx.destroyed) {
        cancelWakeTimer(ctx);
        return;
    }
    Clock::time_point due = Clock::time_point::max();
    if (ctx.hasDeadline) due = std::max(ctx.deadline, nextFrameAt_);
    if (ctx.dirty.load(std::memory_order_acquire)) due = std::min(due, nextFrameAt_);
    if (due == Clock::time_point::max()) {
        cancelWakeTimer(ctx);
        return;
    }
    const Clock::time_point now = Clock::now();
    if (due <= now) {
        cancelWakeTimer(ctx);
        postWake(ctx);
        return;
    }
    if (ctx.hasWakeTimer && due >= ctx.wakeAt) return;   // 已有更早的定时器
    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(due - now).count();
    const auto delay = static_cast<UINT>(std::clamp<long long>(ms, USER_TIMER_MINIMUM, USER_TIMER_MAXIMUM));
    if (SetTimer(ctx.hwnd, reinterpret_cast<UINT_PTR>(&ctx), delay, nullptr)) {
        ctx.hasWakeTimer = true;
        ctx.wakeAt = due;
    } else {
        logError(L"SetTimer for window frame failed");
    }
}

void Win32Platform::scheduleAllWakes() {
    for (auto& ctx : windows_) scheduleWake(*ctx);
}

void Win32Platform::advanceFrameGate(Clock::time_point frameStart, Clock::duration interval) {
    if (interval <= Clock::duration::zero()) {
        nextFrameAt_ = Clock::time_point{};
        return;
    }
    const Clock::time_point doneNow = Clock::now();
    const Clock::time_point base = (nextFrameAt_ == Clock::time_point{}) ? frameStart : nextFrameAt_;
    Clock::time_point next = base + interval;
    if (next <= doneNow) {
        // 首帧或超时帧直接按本帧起点/完成时刻重新锁相，防止连环补帧或累积掉速
        next = frameStart + interval;
        if (next <= doneNow) next = doneNow;
    }
    nextFrameAt_ = next;
}

void Win32Platform::tickDueWindows() {
    // 帧门闸诊断（EL_TRACE_FRAMES=1）：把每个窗口"为什么出帧/为什么不出帧"打出来
    static const bool kTraceDue = std::getenv("EL_TRACE_FRAMES") != nullptr;
    const Clock::time_point now = Clock::now();
    // 先取稳定快照再遍历：帧回调里可能 createWindow / DestroyWindow 修改 windows_
    std::vector<HWND> snapshot;
    snapshot.reserve(windows_.size());
    for (const auto& ctx : windows_) {
        if (!ctx->destroyed) snapshot.push_back(ctx->hwnd);
    }
    bool anyTicked = false;
    Clock::duration maxInterval = Clock::duration::zero();
    for (HWND hwnd : snapshot) {
        elc::WindowContext* ctx = nullptr;
        for (auto& cand : windows_) {
            if (cand->hwnd == hwnd && !cand->destroyed) {
                ctx = cand.get();
                break;
            }
        }
        if (!ctx) continue;
        if (windowDue(*ctx, now)) {
            maxInterval = std::max(maxInterval, intervalFor(*ctx));
            tickWindow(*ctx, false);
            anyTicked = true;
            continue;
        }
        if (!kTraceDue) continue;
        char line[160];
        std::snprintf(line, sizeof(line), "[f] due win=%d hidden=%d visible=%d dirty=%d deadline=%d -> skip\n",
                      ctx->id, (int)ctx->hidden, (int)IsWindowVisible(ctx->hwnd),
                      (int)ctx->dirty.load(std::memory_order_relaxed), (int)ctx->hasDeadline);
        debugOutput(line);
    }
    // 本轮全部到点窗口出帧完成后再推进共享帧门闸，避免第一个窗口饿死其余窗口
    if (anyTicked) advanceFrameGate(now, maxInterval);
    refreshVisibleFlag();
}

void Win32Platform::tickWindow(elc::WindowContext& ctx, bool updateGate) {
    if (ctx.tickRunning || !ctx.frame) return;   // 模态循环里重入直接返回，避免递归出帧
    ctx.tickRunning = true;
    ctx.dirty.store(false, std::memory_order_release);
    const Clock::time_point now = Clock::now();
    // 到期时间只在真正到点后消费；更远的定时由帧回调自己重新申请
    if (ctx.hasDeadline && now >= ctx.deadline) ctx.hasDeadline = false;
    ctx.frame(ctx.frameUser);
    // 客户端挂上无障碍后每帧刷新快照：属性读取不能落后于界面
    if (elc::a11yAttached(ctx)) elc::a11yRefresh(ctx);
    ctx.tickRunning = false;
    if (updateGate) advanceFrameGate(now, intervalFor(ctx));
}

bool Win32Platform::tryModalSyncTick(elc::WindowContext& ctx) {
    if (ctx.tickRunning || !windowDue(ctx, Clock::now())) return false;
    cancelWakeTimer(ctx);
    ctx.modalResizePending = false;
    tickWindow(ctx);
    // 客户区刚在当前尺寸同步出帧，清除系统更新区以消除紧随 SetWindowPos 产生的冗余 WM_PAINT 重绘
    ValidateRect(ctx.hwnd, nullptr);
    return true;
}

void Win32Platform::setTargetFps(int fps) {
    targetFps_ = fps > 0 ? fps : 0;
    frameInterval_ = targetFps_ > 0
                         ? std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / targetFps_))
                         : Clock::duration::zero();
}

// ---------------- 事件出口 ----------------

void Win32Platform::emit(elc::WindowContext& ctx, const el::InputEvent& ev) const {
    if (ctx.sink) ctx.sink(ctx.sinkUser, ev);
}

void Win32Platform::emitResize(elc::WindowContext& ctx) const {
    el::InputEvent ev{};
    ev.type = el::InputType::Resize;
    ev.size = ctx.window ? ctx.window->size() : clientSizeDip(ctx);
    emit(ctx, ev);
}

HWND Win32Platform::clipboardOwner() const {
    if (HWND active = GetActiveWindow()) return active;
    for (const auto& ctx : windows_) {
        if (!ctx->hidden && !ctx->destroyed) return ctx->hwnd;
    }
    return nullptr;
}

// ---------------- 消息 → InputEvent（06 §3） ----------------

el::Point Win32Platform::clientDip(elc::WindowContext& ctx, LPARAM lp) const {
    // 鼠标消息的 lParam 是客户区物理像素（有符号 16 位），除以缩放得 DIP
    const float s = static_cast<float>(GetDpiForWindow(ctx.hwnd)) / 96.f;
    return { static_cast<float>(static_cast<short>(LOWORD(lp))) / s,
             static_cast<float>(static_cast<short>(HIWORD(lp))) / s };
}

el::Size Win32Platform::clientSizeDip(elc::WindowContext& ctx) const {
    if (!ctx.hwnd || IsIconic(ctx.hwnd)) return { 0.f, 0.f };
    RECT rc{};
    GetClientRect(ctx.hwnd, &rc);
    const float s = static_cast<float>(GetDpiForWindow(ctx.hwnd)) / 96.f;
    return { static_cast<float>(rc.right) / s, static_cast<float>(rc.bottom) / s };
}

LRESULT Win32Platform::pointerEvent(elc::WindowContext& ctx, el::InputType type, int button, LPARAM lp) {
    if (type == el::InputType::PointerDown) {
        // 仅对可激活窗口收回键盘焦点；WS_EX_NOACTIVATE 浮层跳过 SetFocus 避免抢占前台焦点
        const bool no_activate = (GetWindowLongPtrW(ctx.hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0;
        if (!no_activate && GetFocus() != ctx.hwnd) SetFocus(ctx.hwnd);
        if (ctx.captureCount == 0) SetCapture(ctx.hwnd);
        ++ctx.captureCount;
    } else if (type == el::InputType::PointerUp) {
        if (ctx.captureCount > 0) --ctx.captureCount;
        if (ctx.captureCount == 0 && GetCapture() == ctx.hwnd) {
            // 主动释放同样会同步派发 WM_CAPTURECHANGED，标记后不再补一条抬起
            ctx.releasingCapture = true;
            ReleaseCapture();
            ctx.releasingCapture = false;
        }
    }
    el::InputEvent ev{};
    ev.type = type;
    ev.button = button;      // 0 左 1 右 2 中
    ev.pos = clientDip(ctx, lp);
    ev.shift = isKeyDown(VK_SHIFT);
    ev.ctrl = isKeyDown(VK_CONTROL);
    ev.alt = isKeyDown(VK_MENU);
    emit(ctx, ev);
    return 0;
}

// ---- IME（严格按 13） ----

void Win32Platform::compositionChanged(elc::WindowContext& ctx, DWORD flags) {
    HIMC imm = ImmGetContext(ctx.hwnd);
    if (!imm) {
        // 拿不到输入法上下文就读不到组合串：记错误并丢弃组合态
        logError(L"ImmGetContext failed");
        emitTextEvent(ctx, el::InputType::ImeEnd, std::wstring());
        return;
    }
    std::wstring text;
    bool ok = true;
    // 顺序固定：先提交结果串，再更新组合串（13 §2）
    if ((flags & GCS_RESULTSTR) != 0) {
        ok = readCompositionString(imm, GCS_RESULTSTR, text);
        if (ok) emitTextEvent(ctx, el::InputType::ImeCommit, text);
    }
    if (ok && (flags & GCS_COMPSTR) != 0) {
        ok = readCompositionString(imm, GCS_COMPSTR, text);
        if (ok) emitTextEvent(ctx, el::InputType::ImeUpdate, text);
    }
    ImmReleaseContext(ctx.hwnd, imm);
    if (!ok) emitTextEvent(ctx, el::InputType::ImeEnd, std::wstring());   // 读取失败：丢组合态
}

bool Win32Platform::readCompositionString(HIMC imm, DWORD kind, std::wstring& out) {
    const LONG bytes = ImmGetCompositionStringW(imm, kind, nullptr, 0);
    if (bytes < 0) {
        logError(L"ImmGetCompositionStringW size failed");
        return false;
    }
    out.resize(static_cast<size_t>(bytes) / sizeof(wchar_t));
    if (bytes > 0 && ImmGetCompositionStringW(imm, kind, out.data(), bytes) < 0) {
        logError(L"ImmGetCompositionStringW read failed");
        return false;
    }
    return true;
}

void Win32Platform::emitTextEvent(elc::WindowContext& ctx, el::InputType type, const std::wstring& text) {
    el::InputEvent ev{};
    ev.type = type;
    ev.text = text.c_str();                            // 借用：仅在回调期间有效
    ev.textLength = static_cast<int>(text.size());
    emit(ctx, ev);
}

void Win32Platform::cancelComposition(elc::WindowContext& ctx) {
    HIMC imm = ImmGetContext(ctx.hwnd);
    if (!imm) return;
    // CPS_CANCEL：丢掉未上屏的组合串（失焦、关窗两个场景都要做，13 §4）
    ImmNotifyIME(imm, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
    ImmReleaseContext(ctx.hwnd, imm);
}

void Win32Platform::dropFiles(elc::WindowContext& ctx, HDROP drop) {
    // 落点（客户区物理像素）随事件带出：核心层按它命中组件
    POINT dropPt{};
    const bool hasPoint = DragQueryPoint(drop, &dropPt) != FALSE;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
    std::vector<std::wstring> names(count);
    std::vector<const wchar_t*> paths(count, nullptr);
    for (UINT i = 0; i < count; ++i) {
        const UINT len = DragQueryFileW(drop, i, nullptr, 0);   // 长度不含结尾 0
        names[i].resize(static_cast<size_t>(len) + 1);
        DragQueryFileW(drop, i, names[i].data(), len + 1);
        names[i].resize(len);
        paths[i] = names[i].c_str();
    }
    DragFinish(drop);
    // 路径数组只在回调期间有效，sink 必须立刻拷走
    el::InputEvent ev{};
    ev.type = el::InputType::DropFiles;
    ev.files = paths.data();
    ev.fileCount = static_cast<int>(count);
    if (hasPoint) {
        const float s = static_cast<float>(GetDpiForWindow(ctx.hwnd)) / 96.f;
        ev.pos = { static_cast<float>(dropPt.x) / s, static_cast<float>(dropPt.y) / s };
    }
    emit(ctx, ev);
}

LRESULT Win32Platform::dispatch(elc::WindowContext& ctx, UINT msg, WPARAM wp, LPARAM lp, bool* handled) {
    *handled = true;
    switch (msg) {
    case WM_TIMER:
        if (static_cast<UINT_PTR>(wp) != reinterpret_cast<UINT_PTR>(&ctx)) {  // 定时器 ID 用上下文地址
            *handled = false;
            return 0;
        }
        cancelWakeTimer(ctx);
        // SetTimer 精度为 ~15.6ms：距离门闸不足 2ms 时直接出帧，避免因早醒跳过并再空等一整个节拍
        if (windowDue(ctx, Clock::now() + std::chrono::milliseconds(2))) {
            ctx.modalResizePending = false;
            tickWindow(ctx);
        }
        scheduleWake(ctx);
        return 0;
    case elc::kFrameWakeMessage:
        ctx.wakePosted.store(false);
        ctx.dirty.store(true, std::memory_order_release);
        if (windowDue(ctx, Clock::now())) {
            ctx.modalResizePending = false;
            tickWindow(ctx);
        } else if (!hasVisibleWindow() && hasIdleTick_.load(std::memory_order_acquire)) {
            // 跨线程投递期间窗口恰好隐藏：无缝转交零可见窗口冲洗通道，防止丢唤醒
            idlePending_.store(true, std::memory_order_release);
        }
        scheduleWake(ctx);
        return 0;
    case WM_MOUSEMOVE: {
        // 仅在未登记时挂 WM_MOUSELEAVE，避免每次移动反复调 TrackMouseEvent
        if (!ctx.trackingLeave) {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(TRACKMOUSEEVENT);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = ctx.hwnd;
            if (TrackMouseEvent(&track)) ctx.trackingLeave = true;
        }
        el::InputEvent ev{};
        ev.type = el::InputType::PointerMove;
        ev.pos = clientDip(ctx, lp);
        ev.shift = isKeyDown(VK_SHIFT);
        ev.ctrl = isKeyDown(VK_CONTROL);
        ev.alt = isKeyDown(VK_MENU);
        emit(ctx, ev);
        return 0;
    }
    case WM_MOUSELEAVE: {
        ctx.trackingLeave = false;
        el::InputEvent ev{};
        ev.type = el::InputType::PointerLeave;
        emit(ctx, ev);
        return 0;
    }
    case WM_CAPTURECHANGED: {
        if (ctx.releasingCapture) return 0;  // 主动释放：真实 PointerUp 已派发，不再补一条
        ctx.captureCount = 0;
        if (reinterpret_cast<HWND>(lp) != ctx.hwnd) {
            el::InputEvent ev{};
            ev.type = el::InputType::PointerUp;
            ev.button = -1;  // 释放任意按键（含右键/中键）的捕获态
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(ctx.hwnd, &pt);
            const float s = static_cast<float>(GetDpiForWindow(ctx.hwnd)) / 96.f;
            ev.pos = { static_cast<float>(pt.x) / s, static_cast<float>(pt.y) / s };
            emit(ctx, ev);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: return pointerEvent(ctx, el::InputType::PointerDown, 0, lp);
    case WM_LBUTTONUP: return pointerEvent(ctx, el::InputType::PointerUp, 0, lp);
    case WM_RBUTTONDOWN: return pointerEvent(ctx, el::InputType::PointerDown, 1, lp);
    case WM_RBUTTONUP: return pointerEvent(ctx, el::InputType::PointerUp, 1, lp);
    case WM_MBUTTONDOWN: return pointerEvent(ctx, el::InputType::PointerDown, 2, lp);
    case WM_MBUTTONUP: return pointerEvent(ctx, el::InputType::PointerUp, 2, lp);
    case WM_XBUTTONDOWN:
        pointerEvent(ctx, el::InputType::PointerDown, (HIWORD(wp) == XBUTTON1) ? 3 : 4, lp);
        return TRUE;
    case WM_XBUTTONUP:
        pointerEvent(ctx, el::InputType::PointerUp, (HIWORD(wp) == XBUTTON1) ? 3 : 4, lp);
        return TRUE;
    case WM_MOUSEWHEEL: {
        // 滚轮消息的坐标是屏幕坐标，先转客户区再换 DIP；增量以 120 为一格
        POINT pt{ static_cast<LONG>(static_cast<short>(LOWORD(lp))),
                  static_cast<LONG>(static_cast<short>(HIWORD(lp))) };
        ScreenToClient(ctx.hwnd, &pt);
        const float s = static_cast<float>(GetDpiForWindow(ctx.hwnd)) / 96.f;
        el::InputEvent ev{};
        ev.type = el::InputType::Wheel;
        ev.pos = { static_cast<float>(pt.x) / s, static_cast<float>(pt.y) / s };
        ev.wheel = static_cast<float>(static_cast<short>(HIWORD(wp))) / static_cast<float>(WHEEL_DELTA);
        ev.shift = isKeyDown(VK_SHIFT);
        ev.ctrl = isKeyDown(VK_CONTROL);
        ev.alt = isKeyDown(VK_MENU);
        emit(ctx, ev);
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        POINT pt{ static_cast<LONG>(static_cast<short>(LOWORD(lp))),
                  static_cast<LONG>(static_cast<short>(HIWORD(lp))) };
        ScreenToClient(ctx.hwnd, &pt);
        const float s = static_cast<float>(GetDpiForWindow(ctx.hwnd)) / 96.f;
        el::InputEvent ev{};
        ev.type = el::InputType::Wheel;
        ev.pos = { static_cast<float>(pt.x) / s, static_cast<float>(pt.y) / s };
        ev.wheelX = static_cast<float>(static_cast<short>(HIWORD(wp))) / static_cast<float>(WHEEL_DELTA);
        ev.shift = isKeyDown(VK_SHIFT);
        ev.ctrl = isKeyDown(VK_CONTROL);
        ev.alt = isKeyDown(VK_MENU);
        emit(ctx, ev);
        return 0;
    }
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP: {
        // Alt+F4 与系统菜单热键（Alt+Space）交回系统处理，其余 Alt 组合与 F10 正常送进核心
        if (wp == VK_F4 || wp == VK_SPACE) {
            *handled = false;
            return 0;
        }
        el::InputEvent ev{};
        ev.type = (msg == WM_SYSKEYDOWN) ? el::InputType::KeyDown : el::InputType::KeyUp;
        ev.vk = static_cast<int>(wp);
        ev.shift = isKeyDown(VK_SHIFT);
        ev.ctrl = isKeyDown(VK_CONTROL);
        ev.alt = isKeyDown(VK_MENU);
        ev.repeat = (msg == WM_SYSKEYDOWN) && (lp & (1LL << 30)) != 0;
        emit(ctx, ev);
        return 0;
    }
    case WM_SYSCHAR: {
        // Alt+Space 交回系统菜单；其余 Alt 组合由 KeyDown 处理并吞掉 WM_SYSCHAR，避免系统警告铃声
        if (wp == L' ') {
            *handled = false;
            return 0;
        }
        return 0;
    }
    case WM_KEYDOWN:
    case WM_KEYUP: {
        if (msg == WM_KEYDOWN) ctx.pendingHighSurrogate = 0;
        el::InputEvent ev{};
        ev.type = (msg == WM_KEYDOWN) ? el::InputType::KeyDown : el::InputType::KeyUp;
        ev.vk = static_cast<int>(wp);
        ev.shift = isKeyDown(VK_SHIFT);
        ev.ctrl = isKeyDown(VK_CONTROL);
        ev.alt = isKeyDown(VK_MENU);
        ev.repeat = (msg == WM_KEYDOWN) && (lp & (1LL << 30)) != 0;   // 第 30 位是重复标志
        emit(ctx, ev);
        return 0;
    }
    case WM_CHAR: {
        const wchar_t ch = static_cast<wchar_t>(wp);
        // UTF-16 代理对合帧：收到高代理暂存，待低代理到达后一次性派发完整 2 码元字符，避免拆半回调
        if (ch >= 0xD800 && ch <= 0xDBFF) {
            ctx.pendingHighSurrogate = ch;
            return 0;
        }
        el::InputEvent ev{};
        ev.type = el::InputType::Char;
        ev.shift = isKeyDown(VK_SHIFT);
        ev.ctrl = isKeyDown(VK_CONTROL);
        ev.alt = isKeyDown(VK_MENU);
        if (ch >= 0xDC00 && ch <= 0xDFFF) {
            if (ctx.pendingHighSurrogate == 0) return 0; // 丢弃孤立低代理
            const wchar_t pair[2] = { ctx.pendingHighSurrogate, ch };
            ctx.pendingHighSurrogate = 0;
            ev.text = pair;
            ev.textLength = 2;
            emit(ctx, ev);
            return 0;
        }
        ctx.pendingHighSurrogate = 0;
        ev.ch = ch;
        emit(ctx, ev);
        return 0;
    }
    case WM_IME_STARTCOMPOSITION: {
        el::InputEvent ev{};
        ev.type = el::InputType::ImeStart;
        emit(ctx, ev);
        return 0;
    }
    case WM_IME_COMPOSITION:
        compositionChanged(ctx, static_cast<DWORD>(lp));
        return 0;   // 不调 DefWindowProcW：否则系统会再补一条 WM_IME_CHAR 造成二次上屏
    case WM_IME_ENDCOMPOSITION: {
        el::InputEvent ev{};
        ev.type = el::InputType::ImeEnd;
        emit(ctx, ev);
        return 0;
    }
    case WM_IME_CHAR:
        return 0;   // 结果串已由 GCS_RESULTSTR 提交，这里一律丢弃
    case WM_SETFOCUS: {
        el::InputEvent ev{};
        ev.type = el::InputType::FocusGained;
        emit(ctx, ev);
        return 0;
    }
    case WM_INPUTLANGCHANGE:
        cancelComposition(ctx);
        emitTextEvent(ctx, el::InputType::ImeEnd, std::wstring());
        *handled = false;
        return 0;
    case WM_ACTIVATE: {
        // 当键盘焦点位于内嵌子控件（如 WebView2）时，切走/切回顶层窗不会向宿主 hwnd 发 WM_KILLFOCUS/WM_SETFOCUS，在此兜底同步激活态
        const bool activeNow = (LOWORD(wp) != WA_INACTIVE);
        if (!activeNow) {
            const HWND curFocus = GetFocus();
            if (curFocus && IsChild(ctx.hwnd, curFocus)) {
                ctx.pendingHighSurrogate = 0;
                ctx.captureCount = 0;
                if (GetCapture() == ctx.hwnd) {
                    ctx.releasingCapture = true;
                    ReleaseCapture();
                    ctx.releasingCapture = false;
                }
                cancelComposition(ctx);
                if (ctx.trackingLeave) {
                    ctx.trackingLeave = false;
                    el::InputEvent leaveEv{};
                    leaveEv.type = el::InputType::PointerLeave;
                    emit(ctx, leaveEv);
                }
                el::InputEvent ev{};
                ev.type = el::InputType::FocusLost;
                emit(ctx, ev);
            }
        } else {
            const HWND curFocus = GetFocus();
            if (curFocus && IsChild(ctx.hwnd, curFocus)) {
                el::InputEvent ev{};
                ev.type = el::InputType::FocusGained;
                emit(ctx, ev);
            }
        }
        *handled = false;
        return 0;
    }
    case WM_KILLFOCUS: {
        const HWND nextFocus = reinterpret_cast<HWND>(wp);
        if (nextFocus && IsChild(ctx.hwnd, nextFocus)) {
            // 焦点移入内嵌子控件（如 WebView2 合成宿主）：顶层窗仍处于激活态，保留鼠标捕获与 PointerUp 派发链路
            cancelComposition(ctx);
            return 0;
        }
        ctx.pendingHighSurrogate = 0;
        ctx.captureCount = 0;
        if (GetCapture() == ctx.hwnd) {
            ctx.releasingCapture = true;
            ReleaseCapture();
            ctx.releasingCapture = false;
        }
        cancelComposition(ctx);   // 组合中失焦：先取消组合，避免输入法残留组合态（13 §4 场景 B）
        // 窗口失焦（如切窗或系统弹框覆盖）时同步触发离场，防止悬停 Tooltip / HoverCard 残留
        if (ctx.trackingLeave) {
            ctx.trackingLeave = false;
            el::InputEvent leaveEv{};
            leaveEv.type = el::InputType::PointerLeave;
            emit(ctx, leaveEv);
        }
        el::InputEvent ev{};
        ev.type = el::InputType::FocusLost;
        emit(ctx, ev);
        return 0;
    }
    case WM_SIZE:
        ctx.dirty.store(true, std::memory_order_release);
        if (ctx.modalLoop) {
            {
                SuppressWakeScope suppress(suppressWakeCtx_, ctx);
                emitResize(ctx);
            }
            // 拖动缩放期间同步按显示器节拍直出帧，避免等待低优先级 WM_TIMER 导致边框与画面脱节“闪现”
            if (wp == SIZE_MINIMIZED || !tryModalSyncTick(ctx)) {
                ctx.modalResizePending = (wp != SIZE_MINIMIZED);
            }
            scheduleWake(ctx);
        } else {
            emitResize(ctx);
        }
        return 0;
    case WM_MOVE:
        // 最小化时系统会把窗口移至 (-32000, -32000)，跳过无效刷新以防误改当前屏缓存
        if (!IsIconic(ctx.hwnd)) refreshMonitorInterval(ctx);
        *handled = false;
        return 0;
    case WM_DISPLAYCHANGE:
        refreshMonitorInterval(ctx, true);
        *handled = false;
        return 0;
    case WM_DPICHANGED: {
        refreshMonitorInterval(ctx, true);
        ctx.dirty.store(true, std::memory_order_release);   // 字体格式按新 DPI 重建，文本行高会变
        el::InputEvent ev{};
        ev.type = el::InputType::DpiChanged;
        ev.dpi = static_cast<float>(GetDpiForWindow(ctx.hwnd));
        // window_win 在应用系统矩形前传 lp=0，此时仍是旧的客户区尺寸。
        ev.size = lp ? el::Size{} : clientSizeDip(ctx);
        emit(ctx, ev);
        return 0;
    }
    case WM_PAINT: {
        if (ctx.modalLoop) {
            // WM_SIZE 已在当前尺寸同步出帧且无待补绘制时，忽略紧随 SetWindowPos 产生的冗余 WM_PAINT
            if (!ctx.modalResizePending && !ctx.dirty.load(std::memory_order_acquire)) return 0;
            {
                SuppressWakeScope suppress(suppressWakeCtx_, ctx);
                el::InputEvent ev{};
                ev.type = el::InputType::Redraw;
                emit(ctx, ev);
            }
            ctx.dirty.store(true, std::memory_order_release);
            tryModalSyncTick(ctx);
            scheduleWake(ctx);
        } else {
            el::InputEvent ev{};
            ev.type = el::InputType::Redraw;
            emit(ctx, ev);
            requestWindowFrame(ctx);
        }
        return 0;
    }
    case WM_ENTERSIZEMOVE: {
        ctx.modalLoop = true;
        refreshMonitorInterval(ctx, true);
        scheduleAllWakes();   // 其他窗口的动画/光标在这段时间只能靠定时器驱动
        el::InputEvent ev{};
        ev.type = el::InputType::EnterSizeMove;
        emit(ctx, ev);
        return 0;
    }
    case WM_EXITSIZEMOVE: {
        ctx.modalLoop = false;
        refreshMonitorInterval(ctx);
        // 必须先真正 KillTimer 再清理状态，否则遗留的 WM_TIMER 会在空闲期永久空转
        cancelWakeTimer(ctx);
        if (std::exchange(ctx.modalResizePending, false)) {
            // 松手时把尚未呈现的尺寸交给外层循环，立即安排最后一帧。
            nextFrameAt_ = Clock::time_point{};
            ctx.dirty.store(true, std::memory_order_release);
            emitResize(ctx);
        }
        for (auto& other : windows_) {
            if (other->modalLoop) scheduleWake(*other);
            else cancelWakeTimer(*other);
        }
        el::InputEvent ev{};
        ev.type = el::InputType::ExitSizeMove;
        emit(ctx, ev);
        return 0;
    }
    case WM_CLOSE: {
        cancelComposition(ctx);   // 组合中关窗：先取消组合再问装配层（13 §4 场景 D）
        if (ctx.onClose && !ctx.onClose(ctx.closeUser)) return 0;   // 拦截：收起到托盘
        // 若当前窗口有被阻塞的属主，销毁前先解锁属主，确保系统同步将前景焦点交还属主而非其它进程
        HWND own = GetWindow(ctx.hwnd, GW_OWNER);
        if (own && !IsWindowEnabled(own)) {
            bool otherOwned = false;
            for (const auto& c : windows_) {
                if (!c->destroyed && c->hwnd != ctx.hwnd && GetWindow(c->hwnd, GW_OWNER) == own) {
                    otherOwned = true;
                    break;
                }
            }
            if (!otherOwned) EnableWindow(own, TRUE);
        }
        DestroyWindow(ctx.hwnd);
        return 0;
    }
    case WM_DESTROY:
        cancelWakeTimer(ctx);
        ctx.destroyed = true;
        ctx.modalLoop = false;
        ctx.monitor = nullptr;
        ctx.monitorInterval = Clock::duration::zero();
        ctx.modalResizePending = false;
        ctx.hasDeadline = false;
        return 0;
    case WM_DROPFILES:
        dropFiles(ctx, reinterpret_cast<HDROP>(wp));
        return 0;
    case WM_SETTINGCHANGE:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE: {
        // 系统深浅色/强调色/高对比度/动画/透明度/文字缩放变更：刷新缓存并仅在值变化时通知 UI 线程
        refreshSystemPreferences();
        *handled = false;
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(elc::cursorHandleForShape(ctx.cursor));
            return TRUE;
        }
        *handled = false;   // 边框缩放等非客户区光标交给默认过程
        return 0;
    default:
        *handled = false;
        return 0;
    }
}

// ---- 剪贴板 / 调试输出（进程级） ----

std::wstring Win32Platform::clipboardText() {
    return elc::winReadClipboardText(clipboardOwner());
}

void Win32Platform::setClipboardText(std::wstring_view text) {
    elc::winWriteClipboardText(clipboardOwner(), text);
}

void Win32Platform::setClipboardTextConcealed(std::wstring_view text) {
    elc::winWriteClipboardTextConcealed(clipboardOwner(), text);
}

bool Win32Platform::hasClipboardText() {
    return elc::winHasClipboardText();
}

bool Win32Platform::hasClipboardImage() {
    return elc::winHasClipboardImage();
}

el::ClipboardImage Win32Platform::clipboardImage() {
    return elc::winReadClipboardImage(clipboardOwner());
}

bool Win32Platform::setClipboardImage(const el::ClipboardImage& image) {
    return elc::winWriteClipboardImage(clipboardOwner(), image);
}

bool Win32Platform::hasClipboardFiles() {
    return elc::winHasClipboardFiles();
}

std::vector<std::wstring> Win32Platform::clipboardFiles() {
    return elc::winReadClipboardFiles(clipboardOwner());
}

bool Win32Platform::clipboardHasOfficeRichFormat() {
    return elc::winClipboardHasOfficeRichFormat();
}

bool Win32Platform::showSystemNotification(const el::SystemNotification& notice) {
    return elc::winShowSystemNotification(clipboardOwner(), notice);
}

bool Win32Platform::startFileDrag(const std::vector<std::wstring>& paths) {
    return elc::winStartFileDrag(paths);
}

// ---- 打开 URL（进程级，仅 UI 线程） ----

void Win32Platform::openUrl(std::wstring_view url) {
    const std::wstring target(url);
    const INT_PTR result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32) logError(L"ShellExecuteW failed for openUrl");
}

void Win32Platform::debugOutput(const char* utf8Line) {
    OutputDebugStringA(utf8Line);   // UTF-8 字节原样交给调试器
    if (GetConsoleWindow()) {
        std::fputs(utf8Line, stderr);   // 控制台子系统下顺带打到 stderr
        std::fflush(stderr);
    }
}

void Win32Platform::setA11yHost(const el::A11yHost& host) {
    a11yHost_ = host;
    for (auto& ctx : windows_) elc::a11yBindHost(*ctx, a11yHost_);
}

void Win32Platform::notifyA11y(el::Window* window, el::A11yEvent ev, uint32_t nodeId) {
    for (auto& ctx : windows_) {
        if (ctx->window == window) {
            elc::a11yNotify(*ctx, ev, nodeId);
            return;
        }
    }
}

bool Win32Platform::a11yActive(el::Window* window) const {
    for (const auto& ctx : windows_) {
        if (ctx->window == window) return elc::a11yAttached(*ctx);
    }
    return false;
}

std::vector<el::DisplayInfo> Win32Platform::displays() const {
    struct EnumCtx {
        std::vector<el::DisplayInfo> list;
        float baseScale = 1.f;
        HRESULT(WINAPI* getDpiForMonitor)(HMONITOR, int, UINT*, UINT*) = nullptr;
    };
    EnumCtx ec;
    ec.baseScale = static_cast<float>(GetDpiForSystem()) / 96.f;
    static HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        ec.getDpiForMonitor = reinterpret_cast<decltype(ec.getDpiForMonitor)>(
            GetProcAddress(shcore, "GetDpiForMonitor"));
    }
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(hm, &mi)) return TRUE;
            UINT dx = 96, dy = 96;
            if (c->getDpiForMonitor) {
                if (FAILED(c->getDpiForMonitor(hm, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy))) dx = 96;
            }
            const float s = c->baseScale;
            el::DisplayInfo info;
            info.boundsDip = {
                static_cast<float>(mi.rcMonitor.left) / s,
                static_cast<float>(mi.rcMonitor.top) / s,
                static_cast<float>(mi.rcMonitor.right - mi.rcMonitor.left) / s,
                static_cast<float>(mi.rcMonitor.bottom - mi.rcMonitor.top) / s,
            };
            info.workAreaDip = {
                static_cast<float>(mi.rcWork.left) / s,
                static_cast<float>(mi.rcWork.top) / s,
                static_cast<float>(mi.rcWork.right - mi.rcWork.left) / s,
                static_cast<float>(mi.rcWork.bottom - mi.rcWork.top) / s,
            };
            info.dpi = static_cast<float>(dx);
            info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            info.name = mi.szDevice;
            c->list.push_back(std::move(info));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ec));
    return ec.list;
}

el::Window* Win32Platform::windowFromScreenPoint(el::Point screenDip) const {
    const float s = static_cast<float>(GetDpiForSystem()) / 96.f;
    const POINT pt{ static_cast<LONG>(std::lround(screenDip.x * s)),
                    static_cast<LONG>(std::lround(screenDip.y * s)) };
    HWND hit = WindowFromPoint(pt);
    if (!hit) return nullptr;
    HWND root = GetAncestor(hit, GA_ROOT);
    for (const auto& ctx : windows_) {
        if (ctx->hwnd == root && !ctx->destroyed && !ctx->hidden) return ctx->window;
    }
    return nullptr;
}

el::Platform::SystemPreferences Win32Platform::querySystemPreferences() const {
    SystemPreferences prefs{};

    // 1. 应用深浅色偏好
    DWORD val = 1;
    DWORD size = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &size) == ERROR_SUCCESS) {
        prefs.darkTheme = (val == 0);
    }

    // 2. 系统减弱透明度偏好
    val = 1;
    size = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &val, &size) == ERROR_SUCCESS) {
        prefs.reduceTransparency = (val == 0);
    }

    // 3. 系统减弱动效偏好（客户端区域动画关闭）
    BOOL animEnabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animEnabled, 0)) {
        prefs.reduceMotion = (animEnabled == FALSE);
    }

    // 4. 高对比度主题
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        prefs.highContrast = (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }

    // 5. 辅助功能文本缩放系数（100%..225%）
    val = 100;
    size = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Accessibility",
                     L"TextScaleFactor", RRF_RT_REG_DWORD, nullptr, &val, &size) == ERROR_SUCCESS &&
        val >= 50 && val <= 400) {
        prefs.textScale = std::clamp(static_cast<float>(val) / 100.f, 0.75f, 2.25f);
    }

    // 6. DWM 系统强调色（优先注册表 ABGR，回退 DwmGetColorizationColor ARGB）
    DWORD abgr = 0;
    size = sizeof(abgr);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\DWM",
                     L"AccentColor", RRF_RT_REG_DWORD, nullptr, &abgr, &size) == ERROR_SUCCESS) {
        const uint32_t r = abgr & 0xFFu;
        const uint32_t g = (abgr >> 8) & 0xFFu;
        const uint32_t b = (abgr >> 16) & 0xFFu;
        prefs.accentColor = el::Color(0xFF000000u | (r << 16) | (g << 8) | b);
    } else {
        DWORD argb = 0;
        BOOL opaque = FALSE;
        if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque))) {
            prefs.accentColor = el::Color(argb | 0xFF000000u);
        }
    }

    return prefs;
}

el::Platform::SystemPreferences Win32Platform::systemPreferences() const {
    if (!systemPrefsValid_) {
        cachedSystemPrefs_ = querySystemPreferences();
        systemPrefsValid_ = true;
    }
    return cachedSystemPrefs_;
}

void Win32Platform::refreshSystemPreferences() {
    const SystemPreferences next = querySystemPreferences();
    const bool changed = !systemPrefsValid_ || next != cachedSystemPrefs_;
    cachedSystemPrefs_ = next;
    systemPrefsValid_ = true;
    if (changed && systemPrefsChangedHandler_) {
        systemPrefsChangedHandler_(next);
    }
}

}  // namespace

// ---- 跨 TU 入口：window_win.cpp 只认这三个函数，不接触平台类 ----
namespace elc {

el::Tray* createTray(const el::TrayConfig& cfg, void* platform);

void releaseTray(void* platform) {
    static_cast<Win32Platform*>(platform)->trayReleased();
}

void notifyWindowVisibilityChanged(void* platform) {
    if (platform) static_cast<Win32Platform*>(platform)->notifyVisibilityChanged();
}

void requestWindowFrame(WindowContext& ctx) {
    static_cast<Win32Platform*>(ctx.platform)->requestWindowFrame(ctx);
}

void requestWindowFrameAt(WindowContext& ctx, double secondsFromNow) {
    static_cast<Win32Platform*>(ctx.platform)->requestWindowFrameAt(ctx, secondsFromNow);
}

LRESULT dispatchWindowMessage(WindowContext& ctx, UINT msg, WPARAM wp, LPARAM lp, bool* handled) {
    return static_cast<Win32Platform*>(ctx.platform)->dispatch(ctx, msg, wp, lp, handled);
}

}  // namespace elc

// 平台工厂（backends.h）：Per-Monitor V2 感知在实例构造期设置
el::Platform* el::createWin32Platform() {
    return new Win32Platform();
}

el::Platform* el::createDefaultPlatform() {
    return createWin32Platform();
}
