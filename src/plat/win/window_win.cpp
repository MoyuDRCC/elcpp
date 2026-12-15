// Win32 窗口实现：窗口类注册、窗口过程、窗口几何与 DPI 缓存、窗口级状态（光标/输入法/帧请求）。
// 平台层（platform_win.cpp）负责消息循环与帧调度；本文件只处理"一个窗口自己的事"。
#include "el/plat/platform.h"
#include "a11y_win.h"
#include "plat_win_internal.h"

#include <dwmapi.h>
#include <imm.h>
#include <ole2.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif

namespace {

constexpr float kMinWidthDip = 320.f;    // 最小窗口逻辑宽度（06 §6）
constexpr float kMinHeightDip = 240.f;

constexpr wchar_t kWindowClass[] = L"ElcppWin32Window";
// 窗口图标：优先 .ico，其次 WIC 解码 .png 等位图转 HICON
HICON loadWindowIcon(const std::string& utf8Path) {
    const int len = MultiByteToWideChar(CP_UTF8, 0, utf8Path.c_str(), -1, nullptr, 0);
    if (len <= 1) return nullptr;
    std::wstring wide(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8Path.c_str(), -1, wide.data(), len);
    if (HICON ico = static_cast<HICON>(LoadImageW(nullptr, wide.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE))) {
        return ico;
    }
    const el::RgbaImage rgba = elc::loadImageFileRgbaWic(wide, 0, 0);
    return elc::createHiconFromRgba(rgba.view());
}

// 初显位置用：窗口所在显示器（还没显示时由系统摆到主屏）的工作区。
// 不能用"鼠标所在显示器"：自动化点击和用户预期都以主屏为准，鼠标恰好停在副屏时窗口会跑到另一块屏上
RECT workAreaOf(HWND hwnd) {
    const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &info)) return RECT{};
    return info.rcWork;
}

// 在 ShowWindow 之前定位：首帧就出现在目标位置，用户看不到"先默认位置、再跳过去"。
// 尺寸先夹进工作区——窗口比屏幕还大时会有一半落在屏幕外，既点不到也看不清
void centerOnWorkArea(HWND hwnd) {
    const RECT work = workAreaOf(hwnd);
    if (work.right <= work.left || work.bottom <= work.top) return;
    // 第一次定位可能触发 WM_DPICHANGED 改尺寸，按新尺寸再居中一次
    for (int pass = 0; pass < 2; ++pass) {
        RECT rect{};
        if (!GetWindowRect(hwnd, &rect)) return;
        const LONG availW = work.right - work.left;
        const LONG availH = work.bottom - work.top;
        const LONG width = std::min(rect.right - rect.left, availW);
        const LONG height = std::min(rect.bottom - rect.top, availH);
        const LONG x = work.left + (availW - width) / 2;
        const LONG y = work.top + (availH - height) / 2;
        SetWindowPos(hwnd, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// 背景刷按初始明暗主题二选一，窗口出现瞬间无闪白或闪黑
constexpr COLORREF kDarkBgColor = RGB(0x0F, 0x10, 0x14);
constexpr COLORREF kLightBgColor = RGB(0xF7, 0xF8, 0xFA);

HBRUSH backgroundBrush(bool dark) {
    static HBRUSH darkBrush = CreateSolidBrush(kDarkBgColor);
    static HBRUSH lightBrush = CreateSolidBrush(kLightBgColor);
    return dark ? darkBrush : lightBrush;
}

// Win11 DWM 属性常量：SDK 版本差异较大，按公开文档值直接声明（非 Win11 自动静默忽略）
constexpr DWORD kDwmCloakAttr = 13;               // DWMWA_CLOAK（首帧前隐身防闪）
constexpr DWORD kDwmDarkModeAttr = 20;            // DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kDwmCornerPreferenceAttr = 33;    // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmBorderColorAttr = 34;         // DWMWA_BORDER_COLOR
constexpr DWORD kDwmCornerRound = 2;              // DWMWCP_ROUND
constexpr UINT_PTR kCloakSafetyTimerId = 0x454Cu; // 首帧防闪兜底解罩定时器（500ms，绝不阻塞 UI 线程）

// 平台层不链接核心日志实现（CMake 只给 el_iface），内部错误进调试输出
void logError(const wchar_t* text) {
    OutputDebugStringW(L"[plat] error: ");
    OutputDebugStringW(text);
    OutputDebugStringW(L"\n");
}

// OLE 文件拖放目标：相比 WM_DROPFILES，可实时感知拖入悬停/移动/离开以驱动全视口 DropOverlay
class OleFileDropTarget final : public IDropTarget {
public:
    OleFileDropTarget(HWND hwnd, elc::WindowContext& ctx) : hwnd_(hwnd), ctx_(ctx) {}

    void detach() { detached_ = true; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD /*grfKeyState*/, POINTL pt, DWORD* pdwEffect) override {
        if (detached_ || !data || !pdwEffect) return S_OK;
        FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        accepting_ = (data->QueryGetData(&fmt) == S_OK);
        if (!accepting_) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        int count = 0;
        STGMEDIUM med{};
        if (SUCCEEDED(data->GetData(&fmt, &med))) {
            if (auto hdrop = static_cast<HDROP>(GlobalLock(med.hGlobal))) {
                count = static_cast<int>(DragQueryFileW(hdrop, 0xFFFFFFFFu, nullptr, 0));
                GlobalUnlock(med.hGlobal);
            }
            ReleaseStgMedium(&med);
        }
        *pdwEffect = DROPEFFECT_COPY;
        emitDragEvent(el::InputType::FileDragEnter, pt, count);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD /*grfKeyState*/, POINTL pt, DWORD* pdwEffect) override {
        if (detached_ || !pdwEffect) return S_OK;
        if (!accepting_) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        *pdwEffect = DROPEFFECT_COPY;
        emitDragEvent(el::InputType::FileDragOver, pt, 0);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (!detached_ && accepting_) {
            accepting_ = false;
            emitDragEvent(el::InputType::FileDragLeave, POINTL{ 0, 0 }, 0);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD /*grfKeyState*/, POINTL pt, DWORD* pdwEffect) override {
        if (detached_ || !data || !pdwEffect) return S_OK;
        if (!accepting_) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        accepting_ = false;
        emitDragEvent(el::InputType::FileDragLeave, pt, 0);

        FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM med{};
        if (SUCCEEDED(data->GetData(&fmt, &med))) {
            if (auto hdrop = static_cast<HDROP>(GlobalLock(med.hGlobal))) {
                const UINT count = DragQueryFileW(hdrop, 0xFFFFFFFFu, nullptr, 0);
                std::vector<std::wstring> names(count);
                std::vector<const wchar_t*> paths(count, nullptr);
                for (UINT i = 0; i < count; ++i) {
                    const UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
                    names[i].resize(len);
                    DragQueryFileW(hdrop, i, names[i].data(), len + 1);
                    paths[i] = names[i].c_str();
                }
                GlobalUnlock(med.hGlobal);
                if (ctx_.sink && !paths.empty()) {
                    el::InputEvent ev{};
                    ev.type = el::InputType::DropFiles;
                    ev.files = paths.data();
                    ev.fileCount = static_cast<int>(paths.size());
                    ev.pos = toClientDip(pt);
                    ctx_.sink(ctx_.sinkUser, ev);
                }
            }
            ReleaseStgMedium(&med);
        }
        *pdwEffect = DROPEFFECT_COPY;
        return S_OK;
    }

private:
    el::Point toClientDip(POINTL pt) const {
        POINT c{ pt.x, pt.y };
        ScreenToClient(hwnd_, &c);
        const float s = std::max(1.f, static_cast<float>(GetDpiForWindow(hwnd_)) / 96.f);
        return { static_cast<float>(c.x) / s, static_cast<float>(c.y) / s };
    }

    void emitDragEvent(el::InputType type, POINTL pt, int count) {
        if (!ctx_.sink) return;
        el::InputEvent ev{};
        ev.type = type;
        ev.pos = toClientDip(pt);
        ev.fileCount = count;
        ctx_.sink(ctx_.sinkUser, ev);
    }

    std::atomic<ULONG> ref_{ 1 };
    HWND hwnd_ = nullptr;
    elc::WindowContext& ctx_;
    bool accepting_ = false;
    bool detached_ = false;
};

class WinWindow final : public el::Window {
public:
    explicit WinWindow(elc::WindowContext& ctx) : ctx_(ctx) { ctx_.window = this; }
    ~WinWindow() override {
        revokeDropTarget();
        if (customIcon_) {
            DestroyIcon(customIcon_);
            customIcon_ = nullptr;
        }
        if (oleOwned_) {
            OleUninitialize();
            oleOwned_ = false;
        }
    }

    // 注册窗口类并创建窗口；失败返回 false
    bool create(const el::WindowConfig& cfg);

    // ---- 几何与外观 ----
    int id() const override { return ctx_.id; }
    el::Size size() const override { return sizeDip_; }
    float dpi() const override { return dpi_; }
    void* nativeHandle() const override { return hwnd_; }
    void setTitle(std::wstring_view title) override {
        const std::wstring text(title);
        SetWindowTextW(hwnd_, text.c_str());
    }
    void setChromeAppearance(bool dark, el::Color borderColor) override;
    void setChromeThemeMode(el::ChromeThemeMode mode) override {
        chromeThemeMode_ = mode;
        if (mode == el::ChromeThemeMode::ForceDark || mode == el::ChromeThemeMode::ForceLight) {
            setChromeAppearance(mode == el::ChromeThemeMode::ForceDark, lastBorderColor_);
        }
    }
    el::ChromeThemeMode chromeThemeMode() const override { return chromeThemeMode_; }
    void invalidate() override { InvalidateRect(hwnd_, nullptr, FALSE); }

    // ---- 显隐与窗口操作 ----
    void minimize() override { ShowWindow(hwnd_, SW_MINIMIZE); }
    void toggleMaximize() override { ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE); }
    void hide() override {
        ctx_.hidden = true;
        ShowWindow(hwnd_, SW_HIDE);
        elc::notifyWindowVisibilityChanged(ctx_.platform);
    }
    void show() override {
        ctx_.hidden = false;
        if (!firstFramePresented_) applyCloak(true);
        ShowWindow(hwnd_, activateOnShow_ ? SW_SHOW : SW_SHOWNOACTIVATE);
        elc::notifyWindowVisibilityChanged(ctx_.platform);
        elc::requestWindowFrame(ctx_);
    }
    void notifyFirstFramePresented() override {
        firstFramePresented_ = true;
        if (cloaked_) applyCloak(false);
    }
    bool isVisible() const override { return IsWindowVisible(hwnd_) != 0; }
    bool isMaximized() const override { return IsZoomed(hwnd_) != 0; }
    void close() override { PostMessageW(hwnd_, WM_CLOSE, 0, 0); }   // 与点关闭按钮同一条路径
    el::Rect frameBounds() const override {
        RECT r{};
        if (!hwnd_ || !GetWindowRect(hwnd_, &r)) return {};
        const float s = static_cast<float>(GetDpiForSystem()) / 96.f;
        return { static_cast<float>(r.left) / s, static_cast<float>(r.top) / s,
                 static_cast<float>(r.right - r.left) / s, static_cast<float>(r.bottom - r.top) / s };
    }
    void setFrameBounds(const el::Rect& screenDip) override {
        if (!hwnd_) return;
        const float s = static_cast<float>(GetDpiForSystem()) / 96.f;
        SetWindowPos(hwnd_, nullptr,
                     static_cast<int>(std::lround(screenDip.x * s)),
                     static_cast<int>(std::lround(screenDip.y * s)),
                     static_cast<int>(std::lround(std::max(1.f, screenDip.w) * s)),
                     static_cast<int>(std::lround(std::max(1.f, screenDip.h) * s)),
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void activate() override {
        if (!hwnd_) return;
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        else if (!IsWindowVisible(hwnd_)) show();
        SetForegroundWindow(hwnd_);
    }
    el::WindowState windowState() const override {
        if (!hwnd_) return el::WindowState::Normal;
        if (IsIconic(hwnd_)) return el::WindowState::Minimized;
        if (IsZoomed(hwnd_)) return el::WindowState::Maximized;
        return el::WindowState::Normal;
    }
    void setStateChangedHandler(std::function<void(el::WindowState)> cb) override {
        ctx_.onStateChanged = std::move(cb);
    }
    void setActivationChangedHandler(std::function<void(bool active)> cb) override {
        ctx_.onActivationChanged = std::move(cb);
    }
    void requestAttention(bool critical) override {
        if (!hwnd_) return;
        FLASHWINFO info{};
        info.cbSize = sizeof(info);
        info.hwnd = hwnd_;
        info.dwFlags = (critical ? FLASHW_ALL : FLASHW_TRAY) | FLASHW_TIMERNOFG;
        info.uCount = critical ? 4u : 3u;
        FlashWindowEx(&info);
    }

    // ---- 交互绑定 ----
    void setInputSink(void* user, el::InputSink sink) override {
        ctx_.sinkUser = user;
        ctx_.sink = sink;
    }
    void setFrameHandler(void* user, el::FrameHandler handler) override {
        ctx_.frameUser = user;
        ctx_.frame = handler;
    }
    void setCloseHandler(void* user, el::CloseHandler handler) override {
        ctx_.closeUser = user;
        ctx_.onClose = handler;
    }
    void setClosedHandler(void* user, el::ClosedHandler handler) override {
        ctx_.closedUser = user;
        ctx_.onClosed = handler;
    }
    void requestFrame() override { elc::requestWindowFrame(ctx_); }
    void requestFrameAt(double secondsFromNow) override { elc::requestWindowFrameAt(ctx_, secondsFromNow); }

    // ---- 输入法 / 光标 / 拖拽 / 模态 ----
    void setImeEnabled(bool enabled) override;
    void setImeCompositionRect(const el::Rect& caretDip) override;
    void cancelImeComposition() override;
    void setCursor(el::CursorShape shape) override;
    void beginWindowDrag() override;
    bool inModalLoop() const override { return ctx_.modalLoop; }

    // 窗口过程：结构消息（绘制、尺寸、DPI、最小尺寸、非客户区）在这里处理，其余交给平台层
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    LRESULT handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void refreshClientSize();
    void onDpiChanged(WPARAM wp, LPARAM lp);
    void onMinMaxInfo(LPARAM lp) const;
    void onNcCalcSize(WPARAM wp, LPARAM lp) const;
    LRESULT onNcHitTest(LPARAM lp) const;
    void revokeDropTarget() {
        if (dropTarget_) {
            dropTarget_->detach();
            if (hwnd_) RevokeDragDrop(hwnd_);
            dropTarget_->Release();
            dropTarget_ = nullptr;
        }
    }
    void applyCloak(bool on) {
        if (!hwnd_ || cloaked_ == on) return;
        const BOOL v = on ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd_, kDwmCloakAttr, &v, sizeof(v));
        cloaked_ = on;
        if (on) SetTimer(hwnd_, kCloakSafetyTimerId, 500, nullptr);
        else KillTimer(hwnd_, kCloakSafetyTimerId);
    }
    float scale() const { return dpi_ / 96.f; }

    elc::WindowContext& ctx_;
    HWND hwnd_ = nullptr;
    el::Size sizeDip_{};
    float dpi_ = 96.f;
    DWORD style_ = 0;
    DWORD exStyle_ = 0;
    bool customChrome_ = false;    // 无边框：客户区铺满整窗，标题栏由业务自绘
    el::ChromeThemeMode chromeThemeMode_ = el::ChromeThemeMode::FollowTheme;
    el::Color lastBorderColor_{ el::Color::rgb(0x282A36u) };
    bool resizable_ = true;
    float resizeBorderDip_ = 6.f;  // 无边框时四周缩放命中宽度（DIP）
    el::Size minSizeDip_{};
    el::Size maxSizeDip_{};
    el::WindowState lastState_ = el::WindowState::Normal;
    HICON customIcon_ = nullptr;
    bool oleOwned_ = false;
    OleFileDropTarget* dropTarget_ = nullptr;
    bool cloaked_ = false;
    bool firstFramePresented_ = false;
    bool activateOnShow_ = true;
};

bool WinWindow::create(const el::WindowConfig& cfg) {
    // 窗口类进程内只注册一次：类背景刷与窗口过程在进程内共享
    static const bool classRegistered = [] {
        // 尺寸变化由渲染帧统一重绘，窗口类无需每步使整个客户区失效。
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &WinWindow::wndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hIcon = elc::loadExecutableIcon(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
        wc.hIconSm = elc::loadExecutableIcon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = backgroundBrush(true);
        wc.lpszClassName = kWindowClass;
        return RegisterClassExW(&wc) != 0;
    }();
    if (!classRegistered) {
        logError(L"RegisterClassExW failed");
        return false;
    }

    customChrome_ = cfg.customChrome || cfg.flyout;
    resizable_ = cfg.resizable;
    resizeBorderDip_ = cfg.resizeBorder;
    minSizeDip_ = cfg.minSize;
    maxSizeDip_ = cfg.maxSize;
    activateOnShow_ = cfg.activateOnShow;
    ctx_.hidden = cfg.initiallyHidden;

    if (cfg.flyout) {
        // 系统级越界浮层：纯弹窗无边框 + 工具窗不占任务栏 + 置顶，可突破属主窗口边界
        style_ = WS_POPUP | WS_CLIPCHILDREN;
        exStyle_ = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        if (!cfg.activateOnShow) exStyle_ |= WS_EX_NOACTIVATE;
    } else if (customChrome_) {
        // 无边框：保留 CAPTION + THICKFRAME 才有 Aero 阴影、贴边与最大化动画，
        // 可那圈非客户区由 WM_NCCALCSIZE 抹掉（不绘制、不占位）
        style_ = WS_POPUP | WS_THICKFRAME | WS_CAPTION | WS_SYSMENU | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
        // WS_POPUP 默认不进任务栏；无属主时显式声明，有属主时保持无按钮
        exStyle_ = cfg.owner ? 0 : WS_EX_APPWINDOW;
    } else {
        style_ = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        exStyle_ = 0;
    }
    if (!cfg.resizable) style_ &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    // 工具窗：不进任务栏、不抢焦点（与 Linux 的 SKIP_TASKBAR 对齐）
    if (cfg.skipTaskbar) {
        exStyle_ = (exStyle_ & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW;
        style_ &= ~WS_MINIMIZEBOX;
    }
    if (cfg.noRedirectionBitmap) {
        // DirectComposition 直接向 DWM 提交视觉表面，关闭系统重定向位图以消除大分辨率 SetWindowPos 内核表面重分配阻塞
        exStyle_ |= WS_EX_NOREDIRECTIONBITMAP;
    }

    // 先用系统 DPI 把逻辑尺寸换成物理像素；标准标题栏还要由客户区反推外框
    const UINT sysDpi = GetDpiForSystem();
    const float initialScale = static_cast<float>(sysDpi) / 96.f;
    RECT rc{ 0, 0, static_cast<LONG>(std::lround(cfg.size.w * initialScale)),
             static_cast<LONG>(std::lround(cfg.size.h * initialScale)) };
    if (!customChrome_) AdjustWindowRectExForDpi(&rc, style_, FALSE, exStyle_, sysDpi);

    // 属主窗口走 hWndParent：由系统保证 z 序、最小化联动与"随属主销毁"，不必自己维护窗口关系
    HWND ownerHwnd = cfg.owner ? static_cast<HWND>(cfg.owner->nativeHandle()) : nullptr;
    const int initX = cfg.hasPosition ? static_cast<int>(std::lround(cfg.position.x * initialScale)) : CW_USEDEFAULT;
    const int initY = cfg.hasPosition ? static_cast<int>(std::lround(cfg.position.y * initialScale)) : CW_USEDEFAULT;
    hwnd_ = CreateWindowExW(exStyle_, kWindowClass, cfg.title.c_str(), style_, initX, initY,
                            rc.right - rc.left, rc.bottom - rc.top, ownerHwnd, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (!hwnd_) {
        logError(L"CreateWindowExW failed");
        return false;
    }
    if (!cfg.iconImage.empty()) {
        customIcon_ = elc::createHiconFromRgba(cfg.iconImage.view());
    } else if (!cfg.iconFile.empty()) {
        customIcon_ = loadWindowIcon(cfg.iconFile);
    }
    if (customIcon_ != nullptr) {
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(customIcon_));
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(customIcon_));
    }
    ctx_.hwnd = hwnd_;

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    refreshClientSize();

    // Win11 原生融合外观：圆角 + 暗色模式 + 1px 外框色（旧版系统自动忽略）
    chromeThemeMode_ = cfg.chromeThemeMode;
    const bool initDark = (cfg.chromeThemeMode == el::ChromeThemeMode::ForceDark);
    const DWORD corner = kDwmCornerRound;
    DwmSetWindowAttribute(hwnd_, kDwmCornerPreferenceAttr, &corner, sizeof(corner));
    setChromeAppearance(initDark,
                        initDark ? el::Color::rgb(0x282A36u) : el::Color::rgb(0xD6D9E2u));

    if (customChrome_) {
        // 客户区铺满整窗后系统投影会消失，用 1px 扩展边框保留 Win11 原生阴影与圆角裁剪
        MARGINS margins{ 1, 1, 1, 1 };
        DwmExtendFrameIntoClientArea(hwnd_, &margins);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    // 优先注册 OLE IDropTarget 以支持拖入悬停事件（DropOverlay）；失败时退回传统 DragAcceptFiles
    const HRESULT oleHr = OleInitialize(nullptr);
    oleOwned_ = (oleHr == S_OK || oleHr == S_FALSE);
    dropTarget_ = new OleFileDropTarget(hwnd_, ctx_);
    if (FAILED(RegisterDragDrop(hwnd_, dropTarget_))) {
        dropTarget_->Release();
        dropTarget_ = nullptr;
        DragAcceptFiles(hwnd_, TRUE);
    }

    // 传统重定向窗口首帧前先用对应明暗底色填一次客户区，杜绝首帧闪白/闪黑；无重定向位图窗口由合成表面首帧原子提交
    if (!cfg.noRedirectionBitmap) {
        if (HDC dc = GetDC(hwnd_)) {
            RECT client{};
            GetClientRect(hwnd_, &client);
            FillRect(dc, &client, backgroundBrush(initDark));
            ReleaseDC(hwnd_, dc);
        }
    }
    // 初显位置：必须在 ShowWindow 之前，否则窗口会先出现在系统默认位置再跳到目标位置
    if (!cfg.hasPosition && cfg.placement == el::WindowPlacement::Center) centerOnWorkArea(hwnd_);
    lastState_ = windowState();

    if (!cfg.initiallyHidden) {
        // 非阻塞首帧防闪：先由 DWM 隐身再 ShowWindow，待首帧提交完成立即解罩（500ms 兜底防永久隐身）
        applyCloak(true);
        ShowWindow(hwnd_, activateOnShow_ ? SW_SHOW : SW_SHOWNOACTIVATE);
    }
    return true;
}

void WinWindow::setChromeAppearance(bool dark, el::Color borderColor) {
    // DWMWA_BORDER_COLOR 仅接收不透明 COLORREF，若调用方传入半透明边框色则先按明暗底色预合成
    const el::Color opaque =
        borderColor.a() < 255u ? borderColor.compositeOver(dark ? el::Color::rgb(0x161B22u) : el::Color::rgb(0xFFFFFFu))
                               : borderColor;
    lastBorderColor_ = opaque;
    if (!hwnd_) return;
    const BOOL darkOn = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, kDwmDarkModeAttr, &darkOn, sizeof(darkOn));
    const COLORREF borderRef = RGB(opaque.r(), opaque.g(), opaque.b());
    DwmSetWindowAttribute(hwnd_, kDwmBorderColorAttr, &borderRef, sizeof(borderRef));
}

void WinWindow::setImeEnabled(bool enabled) {
    // 文本控件获得焦点才挂输入法上下文，否则按字母键就会弹候选窗（13 §4.1）
    ImmAssociateContextEx(hwnd_, nullptr, static_cast<DWORD>(enabled ? IACE_DEFAULT : 0));
}

void WinWindow::setImeCompositionRect(const el::Rect& caretDip) {
    // 坐标系：组合窗与候选窗都用客户区物理像素，绝不能用屏幕坐标（13 §3）
    const float s = scale();
    const POINT pt{ static_cast<LONG>(std::lround(caretDip.x * s)),
                    static_cast<LONG>(std::lround((caretDip.y + caretDip.h) * s)) };
    HIMC imm = ImmGetContext(hwnd_);
    if (!imm) return;
    COMPOSITIONFORM composition{};
    composition.dwStyle = CFS_POINT;
    composition.ptCurrentPos = pt;
    ImmSetCompositionWindow(imm, &composition);
    CANDIDATEFORM candidate{};
    candidate.dwStyle = CFS_CANDIDATEPOS;
    candidate.dwIndex = 0;
    candidate.ptCurrentPos = pt;
    ImmSetCandidateWindow(imm, &candidate);
    ImmReleaseContext(hwnd_, imm);
}

void WinWindow::cancelImeComposition() {
    HIMC imm = ImmGetContext(hwnd_);
    if (!imm) return;
    // CPS_CANCEL：丢掉未上屏的组合串（切焦点、关窗两个场景都要做，13 §4）
    ImmNotifyIME(imm, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
    ImmReleaseContext(hwnd_, imm);
}

void WinWindow::setCursor(el::CursorShape shape) {
    if (ctx_.cursor == shape) return;
    ctx_.cursor = shape;
    SetCursor(elc::cursorHandleForShape(shape));
}

void WinWindow::beginWindowDrag() {
    // 释放捕获后把消息交给系统：等价按住标题栏，系统随即进入移动模态循环
    // 期间由窗口消息驱动帧，外层消息循环在移动结束后恢复。
    POINT pt{};
    GetCursorPos(&pt);
    ctx_.captureCount = 0;
    ctx_.releasingCapture = true;
    ReleaseCapture();
    ctx_.releasingCapture = false;
    SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
}

void WinWindow::refreshClientSize() {
    // 自定义标题栏窗口最小化时 GetClientRect 会返回 160×28 图标栏尺寸，归一为 0×0 防止污染布局与滚动锚点
    if (!hwnd_ || IsIconic(hwnd_)) {
        sizeDip_ = { 0.f, 0.f };
        return;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    const float s = scale();
    sizeDip_ = { static_cast<float>(client.right) / s, static_cast<float>(client.bottom) / s };
}

void WinWindow::onMinMaxInfo(LPARAM lp) const {
    // WM_GETMINMAXINFO 在 CreateWindowExW 内部触发时 dpi_ 尚未赋值，优先实时查询窗口 DPI
    const UINT dpi = hwnd_ ? static_cast<UINT>(GetDpiForWindow(hwnd_)) : static_cast<UINT>(dpi_);
    const float s = static_cast<float>(dpi > 0 ? dpi : 96u) / 96.f;
    const float minW = minSizeDip_.w > 0.f ? minSizeDip_.w : kMinWidthDip;
    const float minH = minSizeDip_.h > 0.f ? minSizeDip_.h : kMinHeightDip;
    RECT rcMin{ 0, 0, static_cast<LONG>(std::lround(minW * s)), static_cast<LONG>(std::lround(minH * s)) };
    if (!customChrome_) AdjustWindowRectExForDpi(&rcMin, style_, FALSE, exStyle_, dpi);
    auto* info = reinterpret_cast<MINMAXINFO*>(lp);
    info->ptMinTrackSize.x = rcMin.right - rcMin.left;
    info->ptMinTrackSize.y = rcMin.bottom - rcMin.top;

    if (maxSizeDip_.w > 0.f || maxSizeDip_.h > 0.f) {
        RECT rcMax{ 0, 0,
                    maxSizeDip_.w > 0.f ? static_cast<LONG>(std::lround(maxSizeDip_.w * s)) : 0L,
                    maxSizeDip_.h > 0.f ? static_cast<LONG>(std::lround(maxSizeDip_.h * s)) : 0L };
        if (!customChrome_) AdjustWindowRectExForDpi(&rcMax, style_, FALSE, exStyle_, dpi);
        if (maxSizeDip_.w > 0.f) {
            info->ptMaxTrackSize.x = std::max(info->ptMinTrackSize.x, rcMax.right - rcMax.left);
        }
        if (maxSizeDip_.h > 0.f) {
            info->ptMaxTrackSize.y = std::max(info->ptMinTrackSize.y, rcMax.bottom - rcMax.top);
        }
    }
}

void WinWindow::onNcCalcSize(WPARAM wp, LPARAM lp) const {
    // 普通尺寸：不动 rgrc[0]，客户区就是整个窗口矩形（wParam != TRUE 时 lParam 不是该结构，直接返回）
    if (wp != TRUE || !IsZoomed(hwnd_)) return;
    // 最大化时系统把窗口外扩了一圈缩放边框（边框落在屏幕外），客户区直接对齐工作区，避免内容被裁
    MONITORINFO info{};
    info.cbSize = sizeof(MONITORINFO);
    if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info)) {
        reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0] = info.rcWork;
    }
}

LRESULT WinWindow::onNcHitTest(LPARAM lp) const {
    // 最大化后没有可拖拽的边框，整窗按客户区处理
    if (!resizable_ || IsZoomed(hwnd_)) return HTCLIENT;
    // lParam 是屏幕坐标（物理像素）：先转客户区，再与 DIP 命中宽度比较
    POINT pt{ static_cast<LONG>(static_cast<short>(LOWORD(lp))),
              static_cast<LONG>(static_cast<short>(HIWORD(lp))) };
    ScreenToClient(hwnd_, &pt);
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const LONG border = static_cast<LONG>(std::lround(resizeBorderDip_ * scale()));
    const bool left = pt.x < border;
    const bool right = pt.x >= rc.right - border;
    const bool top = pt.y < border;
    const bool bottom = pt.y >= rc.bottom - border;
    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (bottom && right) return HTBOTTOMRIGHT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
    return HTCLIENT;   // 移动由业务调用 beginWindowDrag 触发，不按标题栏高度猜 HTCAPTION
}

void WinWindow::onDpiChanged(WPARAM wp, LPARAM lp) {
    // 新 DPI 在 wParam 高位；lParam 是系统建议的窗口矩形（物理像素），按它调整避免逐像素拖动抖动
    dpi_ = static_cast<float>(HIWORD(wp));
    const auto* suggested = reinterpret_cast<const RECT*>(lp);
    SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                 suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
    refreshClientSize();   // 物理尺寸可能不变，但 DIP 尺寸随新 DPI 变了
}

LRESULT CALLBACK WinWindow::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WinWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        // WM_NCCREATE 之前还没有实例指针：从创建参数挂上，消息仍走默认处理
        if (msg == WM_NCCREATE) {
            auto* created = static_cast<WinWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            created->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return self->handle(hwnd, msg, wp, lp);
}

LRESULT WinWindow::handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // 无障碍：WM_GETOBJECT 与 UIA 动作消息（在 UI 线程执行应用动作）
    LRESULT a11yResult = 0;
    if (elc::a11yTryHandleMessage(ctx_, msg, wp, lp, &a11yResult)) return a11yResult;

    switch (msg) {
    case WM_PAINT:
        // 清除系统更新区，平台层把重绘请求合并到下一帧。
        ValidateRect(hwnd, nullptr);
        break;
    case WM_ERASEBKGND:
        return 1;   // 背景由帧回调整屏绘制，擦除会闪
    case WM_NCCALCSIZE:
        if (!customChrome_) return DefWindowProcW(hwnd, msg, wp, lp);   // 标准标题栏走默认
        onNcCalcSize(wp, lp);
        return 0;   // 0：客户区铺满整窗，标题栏与边框不绘制也不占位
    case WM_NCHITTEST:
        if (!customChrome_) return DefWindowProcW(hwnd, msg, wp, lp);
        return onNcHitTest(lp);
    case WM_GETMINMAXINFO:
        onMinMaxInfo(lp);
        return 0;
    case WM_MOVE:
        // 通知直接子窗口（如 WebView2）父窗口已移动，确保网页弹层与输入法候选框坐标同步
        EnumChildWindows(
            hwnd,
            [](HWND child, LPARAM lp) -> BOOL {
                if (GetParent(child) == reinterpret_cast<HWND>(lp)) {
                    SendMessageW(child, elc::kParentMovedMessage, 0, 0);
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(hwnd));
        break;
    case WM_SIZE: {
        refreshClientSize();
        const el::WindowState st = windowState();
        if (st != lastState_) {
            lastState_ = st;
            if (ctx_.onStateChanged) ctx_.onStateChanged(st);
        }
        EnumChildWindows(
            hwnd,
            [](HWND child, LPARAM lp) -> BOOL {
                if (GetParent(child) == reinterpret_cast<HWND>(lp)) {
                    SendMessageW(child, elc::kParentMovedMessage, 0, 0);
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(hwnd));
        break;   // 继续转给平台层发 Resize
    }
    case WM_ACTIVATE: {
        const bool activeNow = (LOWORD(wp) != WA_INACTIVE);
        if (ctx_.active != activeNow) {
            ctx_.active = activeNow;
            if (ctx_.onActivationChanged) ctx_.onActivationChanged(activeNow);
        }
        break;   // 交回 DefWindowProcW 处理焦点切换
    }
    case WM_DPICHANGED: {
        // 先通知 DPI 变化，再应用系统矩形。帧回调读取两者更新完成后的状态。
        dpi_ = static_cast<float>(HIWORD(wp));
        bool preHandled = false;
        elc::dispatchWindowMessage(ctx_, WM_DPICHANGED, wp, 0, &preHandled);
        onDpiChanged(wp, lp);
        return 0;
    }
    case WM_TIMER:
        if (wp == kCloakSafetyTimerId) {
            applyCloak(false);
            return 0;
        }
        break;
    case WM_NCDESTROY:
        if (cloaked_) applyCloak(false);
        revokeDropTarget();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wp, lp);
    default:
        break;
    }

    bool handled = false;
    const LRESULT result = elc::dispatchWindowMessage(ctx_, msg, wp, lp, &handled);
    if (handled) return result;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

// 平台层创建窗口的唯一入口；窗口销毁后由平台 delete
namespace elc {

el::Window* createWindow(const el::WindowConfig& cfg, WindowContext& ctx) {
    auto* window = new WinWindow(ctx);
    if (!window->create(cfg)) {
        delete window;
        return nullptr;
    }
    return window;
}

}  // namespace elc
