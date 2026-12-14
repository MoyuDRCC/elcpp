// 平台层内部契约：platform_win / window_win（后续 tray_win）三个 TU 共用，不属于 el/ 公开接口。
// 平台层仍是唯一出现 windows.h 的地方（06 §1）。
#pragma once

#include "el/plat/platform.h"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>

namespace elc {

// 统一 CursorShape → Win32 光标资源 ID（与 el::CursorShape 枚举顺序一致）
inline LPCWSTR cursorResourceForShape(el::CursorShape shape) {
    static const LPCWSTR kIds[] = {
        IDC_ARROW,     // Arrow
        IDC_IBEAM,     // IBeam
        IDC_HAND,      // Hand
        IDC_SIZEWE,    // SizeWE
        IDC_SIZENS,    // SizeNS
        IDC_NO,        // NotAllowed
        IDC_SIZEALL,   // Move
        IDC_SIZENWSE,  // SizeNWSE
        IDC_SIZENESW,  // SizeNESW
        IDC_HAND,      // Grab
        IDC_SIZEALL,   // Grabbing
        IDC_HAND       // ZoomIn (fallback)
    };
    const size_t idx = static_cast<size_t>(shape);
    return idx < (sizeof(kIds) / sizeof(kIds[0])) ? kIds[idx] : IDC_ARROW;
}

// 进程级缓存的原生 24×24 放大镜（+）光标：亮暗主题均具备黑边+白晕轮廓，失败自动回退 IDC_HAND
inline HCURSOR buildZoomInCursor() {
    static HCURSOR cached = []() -> HCURSOR {
        constexpr int kSz = 24;
        BITMAPV5HEADER bi{};
        bi.bV5Size = sizeof(bi);
        bi.bV5Width = kSz;
        bi.bV5Height = -kSz;
        bi.bV5Planes = 1;
        bi.bV5BitCount = 32;
        bi.bV5Compression = BI_BITFIELDS;
        bi.bV5RedMask = 0x00FF0000u;
        bi.bV5GreenMask = 0x0000FF00u;
        bi.bV5BlueMask = 0x000000FFu;
        bi.bV5AlphaMask = 0xFF000000u;

        void* bits = nullptr;
        HDC dc = GetDC(nullptr);
        HBITMAP colorBmp = CreateDIBSection(dc, reinterpret_cast<const BITMAPINFO*>(&bi),
                                            DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, dc);
        if (!colorBmp || !bits) {
            if (colorBmp) DeleteObject(colorBmp);
            return LoadCursorW(nullptr, IDC_HAND);
        }

        auto* px = static_cast<uint32_t*>(bits);
        for (int i = 0; i < kSz * kSz; ++i) px[i] = 0u;
        auto setPx = [&](int x, int y, uint32_t bgra) {
            if (x >= 0 && x < kSz && y >= 0 && y < kSz) px[y * kSz + x] = bgra;
        };
        auto putRing = [&](float cx, float cy, float r, float halfW, uint32_t col) {
            for (int y = 0; y < kSz; ++y) {
                for (int x = 0; x < kSz; ++x) {
                    const float dx = static_cast<float>(x) + 0.5f - cx;
                    const float dy = static_cast<float>(y) + 0.5f - cy;
                    const float d = std::sqrt(dx * dx + dy * dy);
                    if (std::abs(d - r) <= halfW) setPx(x, y, col);
                }
            }
        };
        auto putSeg = [&](float x0, float y0, float x1, float y1, float halfW, uint32_t col) {
            const float vx = x1 - x0, vy = y1 - y0;
            const float len2 = vx * vx + vy * vy;
            if (len2 < 1e-4f) return;
            for (int y = 0; y < kSz; ++y) {
                for (int x = 0; x < kSz; ++x) {
                    const float px0 = static_cast<float>(x) + 0.5f - x0;
                    const float py0 = static_cast<float>(y) + 0.5f - y0;
                    const float t = std::clamp((px0 * vx + py0 * vy) / len2, 0.f, 1.f);
                    const float dx = px0 - vx * t, dy = py0 - vy * t;
                    if (dx * dx + dy * dy <= halfW * halfW) setPx(x, y, col);
                }
            }
        };

        constexpr uint32_t kWhite = 0xFFFFFFFFu;
        constexpr uint32_t kFill = 0xD8FFFFFFu;
        constexpr uint32_t kBlack = 0xFF14171Fu;
        // 镜片半透白底 + 白晕外圈 + 黑边圆环 + 手柄 + 居中加号
        for (int y = 0; y < kSz; ++y) {
            for (int x = 0; x < kSz; ++x) {
                const float dx = static_cast<float>(x) + 0.5f - 9.5f;
                const float dy = static_cast<float>(y) + 0.5f - 9.5f;
                if (dx * dx + dy * dy <= 6.2f * 6.2f) setPx(x, y, kFill);
            }
        }
        putRing(9.5f, 9.5f, 6.5f, 1.85f, kWhite);
        putSeg(14.2f, 14.2f, 20.5f, 20.5f, 2.2f, kWhite);
        putRing(9.5f, 9.5f, 6.5f, 0.95f, kBlack);
        putSeg(14.3f, 14.3f, 20.3f, 20.3f, 1.25f, kBlack);
        putSeg(6.3f, 9.5f, 12.7f, 9.5f, 0.75f, kBlack);
        putSeg(9.5f, 6.3f, 9.5f, 12.7f, 0.75f, kBlack);

        HBITMAP maskBmp = CreateBitmap(kSz, kSz, 1, 1, nullptr);
        ICONINFO ii{};
        ii.fIcon = FALSE;
        ii.xHotspot = 9;
        ii.yHotspot = 9;
        ii.hbmMask = maskBmp;
        ii.hbmColor = colorBmp;
        HCURSOR hcur = reinterpret_cast<HCURSOR>(CreateIconIndirect(&ii));
        DeleteObject(colorBmp);
        if (maskBmp) DeleteObject(maskBmp);
        return hcur ? hcur : LoadCursorW(nullptr, IDC_HAND);
    }();
    return cached;
}

inline HCURSOR cursorHandleForShape(el::CursorShape shape) {
    if (shape == el::CursorShape::ZoomIn) return buildZoomInCursor();
    return LoadCursorW(nullptr, cursorResourceForShape(shape));
}

struct A11yWindow;   // a11y_win.cpp：UIA 根对象与语义快照

using Clock = std::chrono::steady_clock;

// 平台层私有消息：帧唤醒投给具体窗口，托盘回调投给托盘宿主窗口
constexpr UINT kFrameWakeMessage = WM_APP + 1;
constexpr UINT kTrayMessage = WM_APP + 2;
// 零可见窗口时的唤醒：投给线程队列（hwnd 为空），由消息循环直接交给 setIdleTick 的回调
constexpr UINT kIdleWakeMessage = WM_APP + 3;
// 父窗口移动通知：转发给原生子窗口（WebView2 据此同步网页内下拉框/IME 屏幕位置）
constexpr UINT kParentMovedMessage = WM_APP + 4;

// 一个窗口的全部可变状态（06 §4）。平台按窗口调度帧，窗口只读写自己这一块。
struct WindowContext {
    void* platform = nullptr;        // Win32Platform*：窗口侧据此请求帧
    el::Window* window = nullptr;    // WinWindow：平台侧据此销毁
    HWND hwnd = nullptr;
    int id = 0;                      // 诊断输出用（EL_TRACE_FRAMES / EL_DUMP_TREE）

    // 回调：user 就是该窗口的视图，平台对它零知识
    el::InputSink sink = nullptr;
    void* sinkUser = nullptr;
    el::FrameHandler frame = nullptr;
    void* frameUser = nullptr;
    el::CloseHandler onClose = nullptr;
    void* closeUser = nullptr;
    el::ClosedHandler onClosed = nullptr;
    void* closedUser = nullptr;

    // 帧调度：跨线程只写 dirty / wakePosted
    std::atomic<bool> dirty{ false };
    std::atomic<bool> wakePosted{ false };
    bool hasDeadline = false;
    Clock::time_point deadline{};

    // 状态与激活回调（由 WinWindow 持有并在变化时同步触发）
    std::function<void(el::WindowState)> onStateChanged;
    std::function<void(bool)> onActivationChanged;

    // 交互状态
    bool hidden = false;
    bool active = true;
    bool destroyed = false;
    bool tickRunning = false;
    bool modalLoop = false;
    bool modalResizePending = false;
    bool trackingLeave = false;
    int captureCount = 0;
    bool releasingCapture = false;
    wchar_t pendingHighSurrogate = 0; // WM_CHAR 拆分到达的 UTF-16 高代理暂存，配对低代理后合并派发
    el::CursorShape cursor = el::CursorShape::Arrow;

    // 无障碍：App 注册的语义快照来源 + 惰性创建的 UIA 状态
    el::A11yHost a11yHost{};
    std::shared_ptr<A11yWindow> a11y;

    // 系统模态循环期间的帧定时器（多窗口拖动时只给需要出帧的窗口挂）
    bool hasWakeTimer = false;
    Clock::time_point wakeAt{};
    // 当前窗口所在显示器及其刷新间隔缓存，避免每帧查询显示设置；切屏或显示配置变更时更新
    HMONITOR monitor = nullptr;
    Clock::duration monitorInterval{};
};

// window_win.cpp ← platform_win.cpp
el::Window* createWindow(const el::WindowConfig& cfg, WindowContext& ctx);
el::Tray* createTray(const el::TrayConfig& cfg, void* platform);   // tray_win.cpp
void releaseTray(void* platform);                                  // tray_win.cpp → platform_win.cpp
void notifyWindowVisibilityChanged(void* platform);                // window_win.cpp → platform_win.cpp
HICON loadExecutableIcon(int width, int height);                   // tray_win.cpp / window_win.cpp 共用
void requestWindowFrame(WindowContext& ctx);
void requestWindowFrameAt(WindowContext& ctx, double secondsFromNow);
LRESULT dispatchWindowMessage(WindowContext& ctx, UINT msg, WPARAM wp, LPARAM lp, bool* handled);

// session_win.cpp：内存图标转换、角标合成、会话电源宿主、闲置与 URI Scheme
HICON createHiconFromRgba(el::RgbaImageView image);
el::RgbaImage loadImageFileRgbaWic(const std::wstring& path, int targetW, int targetH);
el::RgbaImage extractHiconRgba(HICON icon, int fallbackW, int fallbackH);
void compositeBadgeDotRgba(el::RgbaImage& image, el::Color color);
void startSessionHost(std::function<void(el::Platform::SessionEvent)> cb);
void stopSessionHost();
uint64_t winSystemIdleMs();
el::Platform::UriSchemeInfo winQueryUriScheme(std::wstring_view scheme);
bool winRegisterUriScheme(std::wstring_view scheme, std::wstring_view displayName);

}  // namespace elc
