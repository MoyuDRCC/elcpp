// Linux 平台层内部契约：仅 src/plat/linux/*.cpp 共用。
// 先包含 el 头再包含 X11 头，并立即清除 X11 污染宏（如 CursorShape / None / Status）。
#pragma once

#include "el/core/input.h"
#include "el/plat/platform.h"
#include "../../gfx/cairo/linux_present.h"

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xrandr.h>
#include <dbus/dbus.h>
#include <xkbcommon/xkbcommon.h>

#ifdef CursorShape
#undef CursorShape
#endif
#ifdef None
#undef None
#endif
#ifdef Always
#undef Always
#endif
#ifdef Above
#undef Above
#endif
#ifdef Below
#undef Below
#endif
#ifdef Status
#undef Status
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace elx {

using Clock = std::chrono::steady_clock;

// 平台级共享 X11 Atom 表（构造期一次 XInternAtom 缓存）
struct X11Atoms {
    Atom wmProtocols = 0;
    Atom wmDeleteWindow = 0;
    Atom netWmName = 0;
    Atom netWmIcon = 0;
    Atom netWmState = 0;
    Atom netWmStateMaximizedHorz = 0;
    Atom netWmStateMaximizedVert = 0;
    Atom netWmStateHidden = 0;
    Atom netWmStateDemandsAttention = 0;
    Atom netWmStateSkipTaskbar = 0;
    Atom netWmWindowType = 0;
    Atom netWmWindowTypeUtility = 0;
    Atom netWmWindowTypeDialog = 0;
    Atom netWmWindowTypePopupMenu = 0;
    Atom kdePasswordHint = 0;
    Atom netWmMoveResize = 0;
    Atom netActiveWindow = 0;
    Atom motifWmHints = 0;
    Atom gtkThemeVariant = 0;
    Atom utf8String = 0;
    Atom clipboard = 0;
    Atom targets = 0;
    Atom timestamp = 0;
    Atom incr = 0;
    Atom xselData = 0;
    Atom xdndAware = 0;
    Atom xdndEnter = 0;
    Atom xdndPosition = 0;
    Atom xdndStatus = 0;
    Atom xdndLeave = 0;
    Atom xdndDrop = 0;
    Atom xdndFinished = 0;
    Atom xdndSelection = 0;
    Atom xdndTypeList = 0;
    Atom xdndActionCopy = 0;
    Atom textUriList = 0;
    Atom imagePng = 0;
    Atom imageBmp = 0;
    Atom resourceManager = 0;
    Atom manager = 0;
    Atom xembed = 0;
    Atom xembedInfo = 0;
    Atom netSystemTrayOpcode = 0;
    Atom netSystemTrayIconSize = 0;
    Atom netSystemTrayVisual = 0;
};

// 托盘 X11 环境：托盘窗口（图标、菜单）不走 WindowContext，由平台把 X11 事件与超时转交给托盘
struct TrayEnv {
    Display* display = nullptr;
    int screen = 0;
    const X11Atoms* atoms = nullptr;
    float dpi = 96.f;
};

// 托盘事件接缝：register 后平台把不属于任何业务窗口的 X11 事件先交给托盘，
// 并把托盘的下一次定时唤醒计入 poll() 超时（面板重启后重新选主靠它，不需要后台线程）
class TrayX11Sink {
public:
    virtual ~TrayX11Sink() = default;
    virtual bool handleTrayX11Event(const XEvent& ev) = 0;  // true：事件已被托盘消费
    virtual Clock::time_point trayDueTime() const = 0;      // 默认构造表示无定时任务
    virtual void onTrayTimeout() = 0;
    virtual void onTrayDpiChanged(float newDpi) { (void)newDpi; }
};

// 托盘宿主接口：类型安全地对接 LinuxPlatform，取代 void* 强转
class TrayLoopHost {
public:
    virtual ~TrayLoopHost() = default;
    virtual TrayEnv trayEnv() const = 0;
    virtual void attachTraySink(TrayX11Sink* sink) = 0;
    virtual void detachTraySink(TrayX11Sink* sink) = 0;
    virtual void onTrayReleased() = 0;
};

struct LinuxImeCallbacks {
    void* user = nullptr;
    void (*onPreeditStart)(void* user) = nullptr;
    void (*onPreeditUpdate)(void* user, const std::wstring& text) = nullptr;
    void (*onCommit)(void* user, const std::wstring& text) = nullptr;
    void (*onPreeditEnd)(void* user) = nullptr;
};

class LinuxImeClient {
public:
    virtual ~LinuxImeClient() = default;
    virtual void setEnabled(bool enabled) = 0;
    virtual void setFocus(bool focused) = 0;
    virtual void setCursorRectScreen(int x, int y, int w, int h) = 0;
    virtual void cancelComposition() = 0;
    // 返回 true 表示按键已被输入法消费（跳过普通 KeyDown/Char 派发）
    virtual bool filterKeyEvent(const XKeyEvent& ev, uint32_t keysym, bool isRelease) = 0;
    virtual bool isComposing() const = 0;
};

// D-Bus 连接与主循环 poll() 集成宿主
class DbusLoopHost {
public:
    virtual ~DbusLoopHost() = default;
    virtual DBusConnection* sessionBus() = 0;
    virtual void registerConnection(DBusConnection* conn) = 0;
    virtual void unregisterConnection(DBusConnection* conn) = 0;
    virtual void drainDbus() = 0;
};

struct WindowContext {
    void* platform = nullptr;
    Display* display = nullptr;
    int screen = 0;
    const X11Atoms* atoms = nullptr;
    DbusLoopHost* dbus = nullptr;
    int shmEventBase = -1;
    bool shmAvailable = false;

    ::Window xid = 0;
    el::Window* window = nullptr;
    el::Window* owner = nullptr;     // 属主窗口：属主销毁时连带销毁本窗口
    int id = 0;

    // 回调与业务视图指针
    void* sinkUser = nullptr;
    el::InputSink sink = nullptr;
    void* frameUser = nullptr;
    el::FrameHandler frame = nullptr;
    void* closeUser = nullptr;
    el::CloseHandler onClose = nullptr;
    void* closedUser = nullptr;
    el::ClosedHandler onClosed = nullptr;

    // 几何、DPI 与状态
    el::Size sizeDip{ 800.f, 600.f };
    el::Size minSizeDip{ 0.f, 0.f };
    el::Size maxSizeDip{ 0.f, 0.f };
    int widthPx = 800;
    int heightPx = 600;
    float dpi = 96.f;
    bool resizable = true;
    bool customChrome = false;
    float resizeBorder = 6.f;
    bool visible = false;
    bool hidden = false;
    bool inputBlocked = false;   // 模态期间：丢弃本窗口的指针与键盘事件（X11 没有 EnableWindow）
    bool maximized = false;
    bool minimized = false;
    bool focused = false;
    el::WindowState lastWindowState = el::WindowState::Normal;
    std::function<void(el::WindowState)> onStateChanged;
    std::function<void(bool)> onActivationChanged;
    bool destroyed = false;
    bool closingRequested = false;
    std::string titleUtf8;        // 窗口标题（AT-SPI2 顶层 Frame 名称用）

    // 光标、捕获与无边框拖拽缓存
    el::CursorShape cursor = el::CursorShape::Arrow;
    int resizeHitEdge = -1;       // -1 无，0..7 对应 _NET_WM_MOVERESIZE 方向
    int pressedMask = 0;          // 位 0/1/2 表示左/右/中键按下
    int lastRootX = 0;
    int lastRootY = 0;

    // 帧调度
    std::atomic<bool> dirty{ false };
    bool hasDeadline = false;
    Clock::time_point deadline{};
    Clock::duration monitorInterval{};   // 当前所在显示器刷新间隔缓存（切屏或 XRandR 变更时更新）

    // 输入法与 XDND 临时状态
    std::unique_ptr<LinuxImeClient> ime;
    bool imeEnabled = false;
    ::Window xdndSource = 0;
    Atom xdndChosenType = 0;
    el::Point xdndPos{};
};

// ---- 跨 TU 内部入口 ----

void initAtoms(Display* dpy, X11Atoms* out);
float queryX11Dpi(Display* dpy);

el::Window* createX11Window(const el::WindowConfig& cfg, WindowContext& ctx);
void destroyX11WindowResources(WindowContext& ctx);
void handleX11WindowEvent(WindowContext& ctx, const XEvent& ev, xkb_state* xkbState);
void handleX11ShmCompletion(WindowContext& ctx, const XShmCompletionEvent& ev);
void handleX11DpiChanged(WindowContext& ctx, float newDpi);

std::unique_ptr<LinuxImeClient> createLinuxImeClient(WindowContext& ctx, const LinuxImeCallbacks& cb);

el::Tray* createLinuxTray(const el::TrayConfig& cfg, DbusLoopHost* dbus, TrayLoopHost* host);
// XEmbed 后端（_NET_SYSTEM_TRAY_S<screen>）：SNI 不可用时的回退路径，无宿主时返回 nullptr
el::Tray* createXEmbedTrayLinux(const el::TrayConfig& cfg, TrayLoopHost* host);

// 图标解码结果：RGBA8888 行优先，供窗口 _NET_WM_ICON、SNI 打包与 XEmbed 自绘共用
struct TrayIconImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};
bool decodeIconFileRgba(const std::string& utf8Path, TrayIconImage* out, int preferredSize = 0);
bool decodeImageMemoryRgba(const uint8_t* data, size_t size, int maxDim, uint64_t maxPixels, int* outW, int* outH,
                           std::vector<uint8_t>& outRgba);
TrayIconImage loadTrayIconRgba(std::wstring_view iconFile, int preferredSize = 64);
void compositeTrayBadgeDot(TrayIconImage& img, el::Color color);
std::string processExecutableName();

// platform_linux.cpp 暴露给各子模块的回调
void requestWindowFrame(WindowContext& ctx);
void requestWindowFrameAt(WindowContext& ctx, double secondsFromNow);
void emitInputEvent(WindowContext& ctx, const el::InputEvent& ev);
void markWindowClosed(WindowContext& ctx);
void notifyWindowVisibilityChanged(void* platform);
void noteUserInputTime(void* platform);

// session_linux.cpp：会话电源监听、系统闲置时长与 URI Scheme 注册
class LinuxSessionWatcher {
public:
    LinuxSessionWatcher();
    ~LinuxSessionWatcher();
    void start(DbusLoopHost* host, std::function<void(el::Platform::SessionEvent)> cb);
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

uint64_t linuxSystemIdleMs(Display* dpy, uint64_t fallbackMs);
el::Platform::UriSchemeInfo linuxQueryUriScheme(std::wstring_view scheme);
bool linuxRegisterUriScheme(std::wstring_view scheme, std::wstring_view displayName);

// 桌面扩展原语与剪贴板/INCR 状态机（desktop_linux.cpp）
struct ScopedXErrorTrap {
    Display* dpy = nullptr;
    int (*prevHandler)(Display*, XErrorEvent*) = nullptr;

    explicit ScopedXErrorTrap(Display* d);
    ~ScopedXErrorTrap();
    ScopedXErrorTrap(const ScopedXErrorTrap&) = delete;
    ScopedXErrorTrap& operator=(const ScopedXErrorTrap&) = delete;
};

class LinuxClipboard {
public:
    std::wstring readText(Display* dpy, ::Window clipWin, const X11Atoms& atoms);
    void writeText(Display* dpy, ::Window clipWin, const X11Atoms& atoms, std::wstring_view text,
                   bool concealed = false);
    bool hasImage(Display* dpy, ::Window clipWin, const X11Atoms& atoms);
    el::ClipboardImage readImage(Display* dpy, ::Window clipWin, const X11Atoms& atoms);
    bool writeImage(Display* dpy, ::Window clipWin, const X11Atoms& atoms, const el::ClipboardImage& image);

    void handleSelectionRequest(Display* dpy, const X11Atoms& atoms, const XSelectionRequestEvent& req);
    bool advanceIncrTransfer(Display* dpy, const XPropertyEvent& pev);
    bool hasPendingIncr() const { return !incrTransfers_.empty(); }
    void shutdown(Display* dpy);

private:
    struct IncrSendSession {
        ::Window requestor = 0;
        Atom property = 0;
        Atom target = 0;
        size_t offset = 0;
        bool isPng = false;
        long savedEventMask = 0;
        bool hasSavedMask = false;
        Clock::time_point deadline{};
    };

    std::string ownedUtf8_;
    std::vector<uint8_t> ownedPng_;
    bool concealed_ = false;
    std::vector<IncrSendSession> incrTransfers_;

    void restoreRequestorMask(Display* dpy, ::Window requestor, long savedMask, bool hasSavedMask) const;
    void clearIncrTransfers(Display* dpy);
    void sendPayloadOrIncr(Display* dpy, const X11Atoms& atoms, const XSelectionRequestEvent& req, Atom propType,
                           const uint8_t* bytes, size_t totalLen, bool isPng, XSelectionEvent& reply);
    bool readEntireProperty(Display* dpy, ::Window clipWin, const X11Atoms& atoms, Atom propAtom, std::string* dst,
                            bool* outIsIncr) const;
    bool requestRaw(Display* dpy, ::Window clipWin, const X11Atoms& atoms, Atom targetAtom, std::string* out) const;
};

bool linuxEncodeRgbaToPng(const el::ClipboardImage& image, std::vector<uint8_t>& outPng);
bool linuxDecodeImageBytesToRgba(const uint8_t* data, size_t size, el::ClipboardImage& out);
bool linuxShowSystemNotification(DBusConnection* bus, const el::SystemNotification& notice);
bool linuxStartFileDrag(Display* dpy, int screen, ::Window srcWin, const X11Atoms& atoms,
                        const std::vector<std::wstring>& paths,
                        const std::function<void(const XEvent&)>& onUnrelatedEvent = {});

}  // namespace elx
