// Linux X11 窗口实现：双缓冲 MIT-SHM（带 IPC_RMID 与 XPutImage 回退）、无边框缩放拖拽、DPI、光标、XKB、XDND。
#include "plat_linux_internal.h"
#include "utf.h"

#include <unistd.h>

#include <X11/keysym.h>

#include <sys/ipc.h>
#include <sys/shm.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace elx {
namespace {

constexpr float kMinWidthDip = 320.f;
constexpr float kMinHeightDip = 240.f;

// _NET_WM_MOVERESIZE 方向常量（EWMH 标准）
constexpr long kMoveResizeTopLeft = 0;
constexpr long kMoveResizeTop = 1;
constexpr long kMoveResizeTopRight = 2;
constexpr long kMoveResizeRight = 3;
constexpr long kMoveResizeBottomRight = 4;
constexpr long kMoveResizeBottom = 5;
constexpr long kMoveResizeBottomLeft = 6;
constexpr long kMoveResizeLeft = 7;
constexpr long kMoveResizeMove = 8;

struct MotifWmHints {
    unsigned long flags = 0;
    unsigned long functions = 0;
    unsigned long decorations = 0;
    long inputMode = 0;
    unsigned long status = 0;
};

bool gShmAttachError = false;
int shmErrorHandler(Display*, XErrorEvent*) {
    gShmAttachError = true;
    return 0;
}

// X11 KeySym → el::Key 虚拟键码映射
int keysymToVk(uint32_t sym) {
    if (sym >= 'a' && sym <= 'z') return static_cast<int>(sym - 'a' + 'A');
    if (sym >= 'A' && sym <= 'Z') return static_cast<int>(sym);
    if (sym >= '0' && sym <= '9') return static_cast<int>(sym);
    switch (sym) {
        case XKB_KEY_Tab:
        case XKB_KEY_ISO_Left_Tab: return el::Key::kTab;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: return el::Key::kEnter;
        case XKB_KEY_Escape: return el::Key::kEscape;
        case XKB_KEY_space: return el::Key::kSpace;
        case XKB_KEY_BackSpace: return el::Key::kBack;
        case XKB_KEY_Delete:
        case XKB_KEY_KP_Delete: return el::Key::kDelete;
        case XKB_KEY_Insert:
        case XKB_KEY_KP_Insert: return el::Key::kInsert;
        case XKB_KEY_Left:
        case XKB_KEY_KP_Left: return el::Key::kLeft;
        case XKB_KEY_Up:
        case XKB_KEY_KP_Up: return el::Key::kUp;
        case XKB_KEY_Right:
        case XKB_KEY_KP_Right: return el::Key::kRight;
        case XKB_KEY_Down:
        case XKB_KEY_KP_Down: return el::Key::kDown;
        case XKB_KEY_Home:
        case XKB_KEY_KP_Home: return el::Key::kHome;
        case XKB_KEY_End:
        case XKB_KEY_KP_End: return el::Key::kEnd;
        case XKB_KEY_Page_Up:
        case XKB_KEY_KP_Page_Up: return el::Key::kPageUp;
        case XKB_KEY_Page_Down:
        case XKB_KEY_KP_Page_Down: return el::Key::kPageDown;
        case XKB_KEY_semicolon:
        case XKB_KEY_colon: return el::Key::kOemSemicolon;
        case XKB_KEY_plus:
        case XKB_KEY_equal:
        case XKB_KEY_KP_Add: return el::Key::kPlus;
        case XKB_KEY_comma:
        case XKB_KEY_less: return el::Key::kOemComma;
        case XKB_KEY_minus:
        case XKB_KEY_underscore:
        case XKB_KEY_KP_Subtract: return el::Key::kMinus;
        case XKB_KEY_period:
        case XKB_KEY_greater: return el::Key::kOemPeriod;
        case XKB_KEY_slash:
        case XKB_KEY_question: return el::Key::kOemSlash;
        case XKB_KEY_grave:
        case XKB_KEY_asciitilde: return el::Key::kOemBacktick;
        case XKB_KEY_bracketleft:
        case XKB_KEY_braceleft: return el::Key::kOemLBracket;
        case XKB_KEY_backslash:
        case XKB_KEY_bar: return el::Key::kOemBackslash;
        case XKB_KEY_bracketright:
        case XKB_KEY_braceright: return el::Key::kOemRBracket;
        case XKB_KEY_apostrophe:
        case XKB_KEY_quotedbl: return el::Key::kOemQuote;
        case XKB_KEY_F1: return el::Key::kF1;
        case XKB_KEY_F2: return el::Key::kF2;
        case XKB_KEY_F3: return el::Key::kF3;
        case XKB_KEY_F4: return el::Key::kF4;
        case XKB_KEY_F5: return el::Key::kF5;
        case XKB_KEY_F6: return el::Key::kF6;
        case XKB_KEY_F7: return el::Key::kF7;
        case XKB_KEY_F8: return el::Key::kF8;
        case XKB_KEY_F9: return el::Key::kF9;
        case XKB_KEY_F10: return el::Key::kF10;
        case XKB_KEY_F11: return el::Key::kF11;
        case XKB_KEY_F12: return el::Key::kF12;
        case XKB_KEY_Shift_L: return el::Key::kLShift;
        case XKB_KEY_Shift_R: return el::Key::kRShift;
        case XKB_KEY_Control_L: return el::Key::kLCtrl;
        case XKB_KEY_Control_R: return el::Key::kRCtrl;
        case XKB_KEY_Alt_L: return el::Key::kLAlt;
        case XKB_KEY_Alt_R: return el::Key::kRAlt;
        default: return 0;
    }
}

void applyCursorShapeFallback(Display* dpy, ::Window xid, Cursor* activeCursor, std::string* activeName,
                              el::CursorShape shape) {
    if (!dpy || !xid) return;
    static const char* const kArrow[] = { "left_ptr", nullptr };
    static const char* const kIBeam[] = { "xterm", "text", nullptr };
    static const char* const kHand[] = { "hand2", "pointer", nullptr };
    static const char* const kSizeWE[] = { "sb_h_double_arrow", "ew-resize", nullptr };
    static const char* const kSizeNS[] = { "sb_v_double_arrow", "ns-resize", nullptr };
    static const char* const kNotAllowed[] = { "crossed_circle", "not-allowed", nullptr };
    static const char* const kMove[] = { "fleur", "move", nullptr };
    static const char* const kSizeNWSE[] = { "nwse-resize", "bd_double_arrow", "top_left_corner", nullptr };
    static const char* const kSizeNESW[] = { "nesw-resize", "fd_double_arrow", "top_right_corner", nullptr };
    static const char* const kGrab[] = { "grab", "openhand", "hand1", "hand2", nullptr };
    static const char* const kGrabbing[] = { "grabbing", "closedhand", "fleur", nullptr };
    static const char* const kZoomIn[] = { "zoom-in", "plus", "hand2", "pointer", nullptr };

    const char* const* list = kArrow;
    switch (shape) {
        case el::CursorShape::IBeam: list = kIBeam; break;
        case el::CursorShape::Hand: list = kHand; break;
        case el::CursorShape::SizeWE: list = kSizeWE; break;
        case el::CursorShape::SizeNS: list = kSizeNS; break;
        case el::CursorShape::NotAllowed: list = kNotAllowed; break;
        case el::CursorShape::Move: list = kMove; break;
        case el::CursorShape::SizeNWSE: list = kSizeNWSE; break;
        case el::CursorShape::SizeNESW: list = kSizeNESW; break;
        case el::CursorShape::Grab: list = kGrab; break;
        case el::CursorShape::Grabbing: list = kGrabbing; break;
        case el::CursorShape::ZoomIn: list = kZoomIn; break;
        default: break;
    }
    for (int i = 0; list[i] != nullptr; ++i) {
        if (*activeName == list[i]) return;
        Cursor next = XcursorLibraryLoadCursor(dpy, list[i]);
        if (next) {
            XDefineCursor(dpy, xid, next);
            if (*activeCursor) XFreeCursor(dpy, *activeCursor);
            *activeCursor = next;
            *activeName = list[i];
            return;
        }
    }
}

void applyWindowIconRgba(Display* dpy, ::Window xid, Atom netWmIcon, const el::RgbaImageView& img) {
    if (!dpy || !xid || !netWmIcon || img.empty()) return;
    const int iw = img.width;
    const int ih = img.height;
    std::vector<unsigned long> icon(2u + static_cast<size_t>(iw) * static_cast<size_t>(ih));
    icon[0] = static_cast<unsigned long>(iw);
    icon[1] = static_cast<unsigned long>(ih);
    for (int y = 0; y < ih; ++y) {
        for (int x = 0; x < iw; ++x) {
            const uint8_t* p = img.data + (static_cast<size_t>(y) * iw + x) * 4;
            icon[2 + static_cast<size_t>(y) * iw + x] =
                (static_cast<unsigned long>(p[3]) << 24) | (static_cast<unsigned long>(p[0]) << 16) |
                (static_cast<unsigned long>(p[1]) << 8) | static_cast<unsigned long>(p[2]);
        }
    }
    constexpr size_t kChunkCards = 4096;
    XChangeProperty(dpy, xid, netWmIcon, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(icon.data()), 2);
    for (size_t offset = 2; offset < icon.size(); offset += kChunkCards) {
        const size_t n = std::min(kChunkCards, icon.size() - offset);
        XChangeProperty(dpy, xid, netWmIcon, XA_CARDINAL, 32, PropModeAppend,
                        reinterpret_cast<const unsigned char*>(icon.data() + offset), static_cast<int>(n));
    }
}

const char* cursorNameForResizeEdge(int edge) {
    switch (edge) {
        case kMoveResizeTopLeft: return "top_left_corner";
        case kMoveResizeTop: return "top_side";
        case kMoveResizeTopRight: return "top_right_corner";
        case kMoveResizeRight: return "right_side";
        case kMoveResizeBottomRight: return "bottom_right_corner";
        case kMoveResizeBottom: return "bottom_side";
        case kMoveResizeBottomLeft: return "bottom_left_corner";
        case kMoveResizeLeft: return "left_side";
        default: return "left_ptr";
    }
}

std::string percentDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hex(s[i + 1]);
            const int lo = hex(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::vector<std::wstring> parseUriList(std::string_view raw) {
    std::vector<std::wstring> files;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t end = raw.find('\n', pos);
        if (end == std::string_view::npos) end = raw.size();
        std::string_view line = raw.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = end < raw.size() ? end + 1 : raw.size();
        if (line.empty() || line.front() == '#') continue;
        if (line.rfind("file://", 0) != 0) continue;
        std::string_view rest = line.substr(7);
        const size_t slash = rest.find('/');
        if (slash == std::string_view::npos) continue;
        // 仅接受本机路径（file:///path 或 file://localhost/path）
        const std::string_view host = rest.substr(0, slash);
        if (!host.empty() && host != "localhost") continue;
        const std::string decoded = percentDecode(rest.substr(slash));
        if (!decoded.empty()) files.push_back(el::detail::utf8ToWide(decoded));
    }
    return files;
}

// 初显位置：指针所在显示器（按 RandR CRTC 判定）居中；取不到 CRTC 时用整个屏幕的中心。
// 合规的窗口管理器可能自行决定位置，这里的坐标只是请求。
void centeredPosition(Display* dpy, int screen, int width, int height, int* outX, int* outY) {
    int areaX = 0;
    int areaY = 0;
    int areaW = DisplayWidth(dpy, screen);
    int areaH = DisplayHeight(dpy, screen);

    Window rootReturn = 0;
    Window childReturn = 0;
    int rootX = 0;
    int rootY = 0;
    int childX = 0;
    int childY = 0;
    unsigned int mask = 0;
    const Window root = RootWindow(dpy, screen);
    if (XQueryPointer(dpy, root, &rootReturn, &childReturn, &rootX, &rootY, &childX, &childY, &mask)) {
        int eventBase = 0;
        int errorBase = 0;
        if (XRRQueryExtension(dpy, &eventBase, &errorBase)) {
            XRRScreenResources* resources = XRRGetScreenResourcesCurrent(dpy, root);
            if (resources != nullptr) {
                for (int index = 0; index < resources->ncrtc; ++index) {
                    XRRCrtcInfo* crtc = XRRGetCrtcInfo(dpy, resources, resources->crtcs[index]);
                    if (crtc == nullptr) continue;
                    if (rootX >= crtc->x && rootX < crtc->x + static_cast<int>(crtc->width) &&
                        rootY >= crtc->y && rootY < crtc->y + static_cast<int>(crtc->height)) {
                        areaX = crtc->x;
                        areaY = crtc->y;
                        areaW = static_cast<int>(crtc->width);
                        areaH = static_cast<int>(crtc->height);
                    }
                    XRRFreeCrtcInfo(crtc);
                }
                XRRFreeScreenResources(resources);
            }
        }
    }
    *outX = areaX + std::max(0, (areaW - width) / 2);
    *outY = areaY + std::max(0, (areaH - height) / 2);
}

class X11Window final : public el::Window, public el::detail::LinuxPresentTarget {
public:
    explicit X11Window(WindowContext& ctx) : ctx_(ctx) { ctx_.window = this; }

    ~X11Window() override {
        releaseBuffers();
        if (gc_) {
            XFreeGC(ctx_.display, gc_);
            gc_ = nullptr;
        }
        if (activeCursor_) {
            XFreeCursor(ctx_.display, activeCursor_);
            activeCursor_ = 0;
        }
        if (colormap_) {
            XFreeColormap(ctx_.display, colormap_);
            colormap_ = 0;
        }
    }

    bool create(const el::WindowConfig& cfg) {
        Display* dpy = ctx_.display;
        const int scr = ctx_.screen;
        ctx_.dpi = queryX11Dpi(dpy);
        ctx_.resizable = cfg.resizable;
        ctx_.customChrome = cfg.customChrome;
        ctx_.resizeBorder = std::max(0.f, cfg.resizeBorder);
        ctx_.minSizeDip = cfg.minSize;
        ctx_.maxSizeDip = cfg.maxSize;
        ctx_.sizeDip = { std::max(1.f, cfg.size.w), std::max(1.f, cfg.size.h) };
        const float scale = ctx_.dpi / 96.f;
        ctx_.widthPx = std::max(1, static_cast<int>(std::lround(ctx_.sizeDip.w * scale)));
        ctx_.heightPx = std::max(1, static_cast<int>(std::lround(ctx_.sizeDip.h * scale)));

        visual_ = DefaultVisual(dpy, scr);
        depth_ = DefaultDepth(dpy, scr);
        unsigned long valueMask = CWBackPixel | CWBorderPixel | CWEventMask;
        XSetWindowAttributes attrs{};
        const bool initDark = (cfg.chromeThemeMode == el::ChromeThemeMode::ForceDark);
        chromeThemeMode_ = cfg.chromeThemeMode;
        attrs.background_pixel = initDark ? 0x0F1014u : 0xF7F8FAu;
        attrs.border_pixel = 0;
        attrs.event_mask = ExposureMask | StructureNotifyMask | PropertyChangeMask | FocusChangeMask | KeyPressMask |
                           KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                           LeaveWindowMask | EnterWindowMask;

        // Cairo 固定输出 32bpp ARGB32：若默认色深非 24/32（如 16-bit VNC/嵌入式），尝试匹配 TrueColor 24/32 Visual
        if (depth_ != 24 && depth_ != 32) {
            XVisualInfo vinfo{};
            if (XMatchVisualInfo(dpy, scr, 24, TrueColor, &vinfo) ||
                XMatchVisualInfo(dpy, scr, 32, TrueColor, &vinfo)) {
                visual_ = vinfo.visual;
                depth_ = vinfo.depth;
                colormap_ = XCreateColormap(dpy, RootWindow(dpy, scr), visual_, AllocNone);
                attrs.colormap = colormap_;
                valueMask |= CWColormap;
            }
        }

        // 初显位置：指定 position 优先，否则 Center 时在指针所在显示器居中
        int posX = 0;
        int posY = 0;
        if (cfg.hasPosition) {
            posX = static_cast<int>(std::lround(cfg.position.x * scale));
            posY = static_cast<int>(std::lround(cfg.position.y * scale));
        } else if (cfg.placement == el::WindowPlacement::Center) {
            centeredPosition(dpy, scr, ctx_.widthPx, ctx_.heightPx, &posX, &posY);
        }

        ctx_.xid = XCreateWindow(dpy, RootWindow(dpy, scr), posX, posY, static_cast<unsigned int>(ctx_.widthPx),
                                 static_cast<unsigned int>(ctx_.heightPx), 0, depth_, InputOutput,
                                 visual_, valueMask, &attrs);
        if (!ctx_.xid) {
            std::fprintf(stderr, "[plat] XCreateWindow failed\n");
            return false;
        }
        gc_ = XCreateGC(dpy, ctx_.xid, 0, nullptr);

        // WM_DELETE_WINDOW 协议拦截关闭
        Atom protocols[1] = { ctx_.atoms->wmDeleteWindow };
        XSetWMProtocols(dpy, ctx_.xid, protocols, 1);

        // 标题（同时设 UTF-8 _NET_WM_NAME 与传统 WM_NAME）
        setTitle(cfg.title);

        // 窗口尺寸限制（最小 320x240 DIP，或固定尺寸）
        applySizeHints();

        // 无边框自绘标题栏：_MOTIF_WM_HINTS 关闭装饰
        if (cfg.customChrome) {
            MotifWmHints hints{};
            hints.flags = 2;  // MWM_HINTS_DECORATIONS
            hints.decorations = 0;
            XChangeProperty(dpy, ctx_.xid, ctx_.atoms->motifWmHints, ctx_.atoms->motifWmHints, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(&hints), 5);
        }

        // 暗色标题栏（GNOME/Mutter/Kylin/UOS）
        setChromeAppearance(initDark, el::Color(0xFF000000u));

        // 属主窗口：浮在属主上、随属主最小化、不占任务栏
        if (cfg.owner) {
            auto* ownerWin = static_cast<X11Window*>(cfg.owner);
            if (ownerWin && ownerWin->ctx_.xid) {
                XSetTransientForHint(dpy, ctx_.xid, ownerWin->ctx_.xid);
                Atom skip = ctx_.atoms->netWmStateSkipTaskbar;
                XChangeProperty(dpy, ctx_.xid, ctx_.atoms->netWmState, XA_ATOM, 32, PropModeAppend,
                                reinterpret_cast<const unsigned char*>(&skip), 1);
            }
        }

        // 窗口图标：_NET_WM_ICON（内存 RGBA 优先，其次磁盘文件）
        if (!cfg.iconImage.empty()) {
            applyWindowIconRgba(dpy, ctx_.xid, ctx_.atoms->netWmIcon, cfg.iconImage.view());
        } else if (!cfg.iconFile.empty()) {
            TrayIconImage decoded;
            if (decodeIconFileRgba(cfg.iconFile, &decoded, 0) && decoded.width > 0 && decoded.height > 0) {
                el::RgbaImageView view{ decoded.rgba.data(), decoded.width, decoded.height };
                applyWindowIconRgba(dpy, ctx_.xid, ctx_.atoms->netWmIcon, view);
            } else {
                std::fprintf(stderr, "[plat] window icon load failed: %s\n", cfg.iconFile.c_str());
            }
        }

        // WM_CLASS：桌面项 StartupWMClass 靠它把窗口归到同一个应用
        {
            const std::string base = processExecutableName();
            XClassHint hint{};
            hint.res_name = const_cast<char*>(base.c_str());
            hint.res_class = const_cast<char*>(base.c_str());
            XSetClassHint(dpy, ctx_.xid, &hint);
        }

        // 属主窗口的对话框：DIALOG 类型 + SKIP_TASKBAR，但不放弃焦点——
        // 它要接键盘，任务栏里也不该另立一项（UTILITY 那套留给帧泵这类辅助窗口）
        // 系统级越界浮层：POPUP_MENU 类型 + SKIP_TASKBAR，按 activateOnShow 决定是否接受焦点
        if (cfg.flyout) {
            Atom type = ctx_.atoms->netWmWindowTypePopupMenu;
            XChangeProperty(dpy, ctx_.xid, ctx_.atoms->netWmWindowType, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(&type), 1);
            Atom skip = ctx_.atoms->netWmStateSkipTaskbar;
            XChangeProperty(dpy, ctx_.xid, ctx_.atoms->netWmState, XA_ATOM, 32, PropModeAppend,
                            reinterpret_cast<const unsigned char*>(&skip), 1);
            if (!cfg.activateOnShow) {
                XWMHints hints{};
                hints.flags = InputHint;
                hints.input = False;
                XSetWMHints(dpy, ctx_.xid, &hints);
            }
        } else if (cfg.owner != nullptr && !cfg.skipTaskbar) {
            Atom type = ctx_.atoms->netWmWindowTypeDialog;
            XChangeProperty(dpy, ctx_.xid, ctx_.atoms->netWmWindowType, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(&type), 1);
            Atom skip = ctx_.atoms->netWmStateSkipTaskbar;
            XChangeProperty(dpy, ctx_.xid, ctx_.atoms->netWmState, XA_ATOM, 32, PropModeAppend,
                            reinterpret_cast<const unsigned char*>(&skip), 1);
        }

        // 工具窗：UTILITY 类型 + SKIP_TASKBAR + 不接收焦点（帧泵这类辅助窗口不该出现在任务栏）
        if (cfg.skipTaskbar) {
            Atom type = ctx_.atoms->netWmWindowTypeUtility;
            XChangeProperty(dpy, ctx_.xid, ctx_.atoms->netWmWindowType, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(&type), 1);
            Atom skip = ctx_.atoms->netWmStateSkipTaskbar;
            XChangeProperty(dpy, ctx_.xid, ctx_.atoms->netWmState, XA_ATOM, 32, PropModeAppend,
                            reinterpret_cast<const unsigned char*>(&skip), 1);
            XWMHints hints{};
            hints.flags = InputHint;
            hints.input = False;
            XSetWMHints(dpy, ctx_.xid, &hints);
        }

        // 声明 XDND v5 支持文件拖入
        const Atom xdndVersion = 5;
        XChangeProperty(dpy, ctx_.xid, ctx_.atoms->xdndAware, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(&xdndVersion), 1);

        // 输入法上下文（Fcitx5 → IBus → XIM 三级探测）
        LinuxImeCallbacks imeCb{};
        imeCb.user = &ctx_;
        imeCb.onPreeditStart = [](void* u) {
            el::InputEvent ev{};
            ev.type = el::InputType::ImeStart;
            emitInputEvent(*static_cast<WindowContext*>(u), ev);
        };
        imeCb.onPreeditUpdate = [](void* u, const std::wstring& text) {
            el::InputEvent ev{};
            ev.type = el::InputType::ImeUpdate;
            ev.text = text.c_str();
            ev.textLength = static_cast<int>(text.size());
            emitInputEvent(*static_cast<WindowContext*>(u), ev);
        };
        imeCb.onCommit = [](void* u, const std::wstring& text) {
            el::InputEvent ev{};
            ev.type = el::InputType::ImeCommit;
            ev.text = text.c_str();
            ev.textLength = static_cast<int>(text.size());
            emitInputEvent(*static_cast<WindowContext*>(u), ev);
        };
        imeCb.onPreeditEnd = [](void* u) {
            el::InputEvent ev{};
            ev.type = el::InputType::ImeEnd;
            emitInputEvent(*static_cast<WindowContext*>(u), ev);
        };
        ctx_.ime = createLinuxImeClient(ctx_, imeCb);

        if (!cfg.initiallyHidden) {
            XMapWindow(dpy, ctx_.xid);
            XFlush(dpy);
            ctx_.visible = true;
            ctx_.hidden = false;
        } else {
            ctx_.visible = false;
            ctx_.hidden = true;
        }
        ctx_.lastWindowState = windowState();
        return true;
    }

    // ---- el::Window ----

    int id() const override { return ctx_.id; }
    el::Size size() const override { return ctx_.sizeDip; }
    float dpi() const override { return ctx_.dpi; }
    void* nativeHandle() const override {
        return static_cast<el::detail::LinuxPresentTarget*>(const_cast<X11Window*>(this));
    }

    void setTitle(std::wstring_view title) override {
        if (!ctx_.xid) return;
        const std::string utf8 = el::detail::wideToUtf8(title);
        ctx_.titleUtf8 = utf8;
        XStoreName(ctx_.display, ctx_.xid, utf8.c_str());
        XChangeProperty(ctx_.display, ctx_.xid, ctx_.atoms->netWmName, ctx_.atoms->utf8String, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(utf8.data()), static_cast<int>(utf8.size()));
    }

    void setChromeAppearance(bool dark, el::Color /*borderColor*/) override {
        if (!ctx_.xid || !ctx_.atoms->gtkThemeVariant) return;
        const char* variant = dark ? "dark" : "light";
        XChangeProperty(ctx_.display, ctx_.xid, ctx_.atoms->gtkThemeVariant, ctx_.atoms->utf8String, 8,
                        PropModeReplace, reinterpret_cast<const unsigned char*>(variant),
                        static_cast<int>(std::strlen(variant)));
    }

    void setChromeThemeMode(el::ChromeThemeMode mode) override {
        chromeThemeMode_ = mode;
        if (mode == el::ChromeThemeMode::ForceDark || mode == el::ChromeThemeMode::ForceLight) {
            setChromeAppearance(mode == el::ChromeThemeMode::ForceDark, el::Color(0xFF000000u));
        }
    }

    el::ChromeThemeMode chromeThemeMode() const override { return chromeThemeMode_; }

    void invalidate() override { requestWindowFrame(ctx_); }

    void minimize() override {
        if (ctx_.xid) XIconifyWindow(ctx_.display, ctx_.xid, ctx_.screen);
    }

    void toggleMaximize() override {
        if (!ctx_.xid) return;
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = ctx_.xid;
        ev.xclient.message_type = ctx_.atoms->netWmState;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = 2;  // _NET_WM_STATE_TOGGLE
        ev.xclient.data.l[1] = static_cast<long>(ctx_.atoms->netWmStateMaximizedHorz);
        ev.xclient.data.l[2] = static_cast<long>(ctx_.atoms->netWmStateMaximizedVert);
        ev.xclient.data.l[3] = 1;  // normal app source
        XSendEvent(ctx_.display, RootWindow(ctx_.display, ctx_.screen), False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        XFlush(ctx_.display);
    }

    void hide() override {
        if (!ctx_.xid) return;
        ctx_.hidden = true;
        ctx_.visible = false;
        XUnmapWindow(ctx_.display, ctx_.xid);
        XFlush(ctx_.display);
        notifyWindowVisibilityChanged(ctx_.platform);
    }

    void show() override {
        if (!ctx_.xid) return;
        ctx_.hidden = false;
        ctx_.visible = true;
        XMapRaised(ctx_.display, ctx_.xid);
        // 主动发 _NET_ACTIVE_WINDOW，突破 WM 焦点防抢占（托盘唤起主窗必备）
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = ctx_.xid;
        ev.xclient.message_type = ctx_.atoms->netActiveWindow;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = 1;
        ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(ctx_.display, RootWindow(ctx_.display, ctx_.screen), False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        XFlush(ctx_.display);
        notifyWindowVisibilityChanged(ctx_.platform);
        requestWindowFrame(ctx_);
    }

    bool isVisible() const override { return ctx_.visible && !ctx_.hidden; }
    bool isMaximized() const override { return ctx_.maximized; }

    el::Rect frameBounds() const override {
        if (!ctx_.xid || !ctx_.display) return {};
        XWindowAttributes wa{};
        if (!XGetWindowAttributes(ctx_.display, ctx_.xid, &wa)) return {};
        int rx = 0, ry = 0;
        ::Window child = 0;
        XTranslateCoordinates(ctx_.display, ctx_.xid, RootWindow(ctx_.display, ctx_.screen),
                              0, 0, &rx, &ry, &child);
        const float s = std::max(0.5f, ctx_.dpi / 96.f);
        return { static_cast<float>(rx) / s, static_cast<float>(ry) / s,
                 static_cast<float>(wa.width) / s, static_cast<float>(wa.height) / s };
    }

    void setFrameBounds(const el::Rect& screenDip) override {
        if (!ctx_.xid || !ctx_.display) return;
        const float s = std::max(0.5f, ctx_.dpi / 96.f);
        XMoveResizeWindow(ctx_.display, ctx_.xid,
                          static_cast<int>(std::lround(screenDip.x * s)),
                          static_cast<int>(std::lround(screenDip.y * s)),
                          static_cast<unsigned int>(std::max(1l, std::lround(screenDip.w * s))),
                          static_cast<unsigned int>(std::max(1l, std::lround(screenDip.h * s))));
        XFlush(ctx_.display);
    }

    void activate() override { show(); }

    el::WindowState windowState() const override {
        if (ctx_.minimized) return el::WindowState::Minimized;
        if (ctx_.maximized) return el::WindowState::Maximized;
        return el::WindowState::Normal;
    }

    void setStateChangedHandler(std::function<void(el::WindowState)> cb) override {
        ctx_.onStateChanged = std::move(cb);
    }

    void setActivationChangedHandler(std::function<void(bool active)> cb) override {
        ctx_.onActivationChanged = std::move(cb);
    }

    void requestAttention(bool critical) override {
        if (!ctx_.xid || !ctx_.atoms->netWmStateDemandsAttention) return;
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = ctx_.xid;
        ev.xclient.message_type = ctx_.atoms->netWmState;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = 1;  // _NET_WM_STATE_ADD
        ev.xclient.data.l[1] = static_cast<long>(ctx_.atoms->netWmStateDemandsAttention);
        ev.xclient.data.l[3] = 1;
        XSendEvent(ctx_.display, RootWindow(ctx_.display, ctx_.screen), False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        if (critical) {
            XWMHints* hints = XGetWMHints(ctx_.display, ctx_.xid);
            XWMHints next{};
            if (hints) {
                next = *hints;
                XFree(hints);
            }
            next.flags |= XUrgencyHint;
            XSetWMHints(ctx_.display, ctx_.xid, &next);
        }
        XFlush(ctx_.display);
    }

    void close() override {
        if (!ctx_.xid || ctx_.destroyed) return;
        if (ctx_.ime) ctx_.ime->cancelComposition();
        if (ctx_.onClose && !ctx_.onClose(ctx_.closeUser)) return;
        markWindowClosed(ctx_);
    }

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

    void requestFrame() override { requestWindowFrame(ctx_); }
    void requestFrameAt(double secondsFromNow) override { requestWindowFrameAt(ctx_, secondsFromNow); }

    void setImeEnabled(bool enabled) override {
        ctx_.imeEnabled = enabled;
        if (ctx_.ime) ctx_.ime->setEnabled(enabled);
    }

    void setImeCompositionRect(const el::Rect& caretDip) override {
        if (!ctx_.ime || !ctx_.xid) return;
        const float s = ctx_.dpi / 96.f;
        const int localX = static_cast<int>(std::lround(caretDip.x * s));
        const int localY = static_cast<int>(std::lround(caretDip.y * s));
        const int w = std::max(1, static_cast<int>(std::lround(caretDip.w * s)));
        const int h = std::max(1, static_cast<int>(std::lround(caretDip.h * s)));
        int rootX = 0, rootY = 0;
        ::Window child = 0;
        XTranslateCoordinates(ctx_.display, ctx_.xid, RootWindow(ctx_.display, ctx_.screen), localX, localY, &rootX,
                              &rootY, &child);
        ctx_.ime->setCursorRectScreen(rootX, rootY, w, h);
    }

    void cancelImeComposition() override {
        if (ctx_.ime) ctx_.ime->cancelComposition();
    }

    void setCursor(el::CursorShape shape) override {
        ctx_.cursor = shape;
        if (ctx_.resizeHitEdge >= 0) return;  // 边缘缩放光标优先
        applyCursorShapeFallback(ctx_.display, ctx_.xid, &activeCursor_, &activeCursorName_, shape);
    }

    void beginWindowDrag() override { sendMoveResize(kMoveResizeMove, ctx_.lastRootX, ctx_.lastRootY); }

    bool inModalLoop() const override { return false; }

    void* nativeDisplay() const override { return ctx_.display; }
    unsigned long nativeX11Window() const override { return static_cast<unsigned long>(ctx_.xid); }

    // ---- el::detail::LinuxPresentTarget（双缓冲 MIT-SHM + XPutImage 回退） ----

    bool resizeBuffers(int widthPx, int heightPx) override {
        if (!ctx_.xid || widthPx <= 0 || heightPx <= 0) return false;
        if (bufW_ == widthPx && bufH_ == heightPx && buffersReady_) return true;
        releaseBuffers();

        const int depth = depth_ > 0 ? depth_ : DefaultDepth(ctx_.display, ctx_.screen);
        Visual* visual = visual_ ? visual_ : DefaultVisual(ctx_.display, ctx_.screen);
        if (depth != 24 && depth != 32) {
            std::fprintf(stderr, "[plat] unsupported X11 visual depth %d (requires 24 or 32bpp TrueColor)\n", depth);
            return false;
        }
        bufW_ = widthPx;
        bufH_ = heightPx;
        useShm_ = false;

        if (ctx_.shmAvailable) {
            bool ok = true;
            for (int i = 0; i < 2; ++i) {
                if (!allocShmSlot(slots_[i], visual, depth, widthPx, heightPx)) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                useShm_ = true;
                buffersReady_ = true;
                return true;
            }
            releaseBuffers();
            ctx_.shmAvailable = false;  // 本会话禁用 SHM（如 SSH X11 / 容器受限），后续直接走堆回退
            bufW_ = widthPx;
            bufH_ = heightPx;
        }

        // 回退：双缓冲堆内存 XImage（与 XPutImage 配合，零 SHM 依赖）
        for (int i = 0; i < 2; ++i) {
            Slot& s = slots_[i];
            const size_t bytes = static_cast<size_t>(widthPx) * static_cast<size_t>(heightPx) * 4u;
            s.heapData = static_cast<uint8_t*>(std::calloc(1, bytes));
            if (!s.heapData) {
                releaseBuffers();
                return false;
            }
            s.image = XCreateImage(ctx_.display, visual, static_cast<unsigned int>(depth), ZPixmap, 0,
                                   reinterpret_cast<char*>(s.heapData), static_cast<unsigned int>(widthPx),
                                   static_cast<unsigned int>(heightPx), 32, widthPx * 4);
            if (!s.image || s.image->bits_per_pixel != 32 || s.image->bytes_per_line < widthPx * 4) {
                if (s.image) {
                    s.image->data = nullptr;
                    XDestroyImage(s.image);
                    s.image = nullptr;
                }
                std::free(s.heapData);
                s.heapData = nullptr;
                releaseBuffers();
                return false;
            }
            s.inFlight = false;
        }
        buffersReady_ = true;
        return true;
    }

    bool acquireBackBuffer(el::detail::LinuxPixelBuffer* out) override {
        if (!out || !buffersReady_) return false;
        int idx = nextSlot_;
        if (useShm_ && slots_[idx].inFlight) {
            const int alt = 1 - idx;
            if (!slots_[alt].inFlight) {
                idx = alt;
            } else {
                // 两槽均在传输：同步一次等待 Xorg 读完，防止撕裂
                XSync(ctx_.display, False);
                slots_[0].inFlight = false;
                slots_[1].inFlight = false;
            }
        }
        Slot& s = slots_[idx];
        out->data = useShm_ ? reinterpret_cast<uint8_t*>(s.shmInfo.shmaddr) : s.heapData;
        out->widthPx = bufW_;
        out->heightPx = bufH_;
        out->stride = s.image ? s.image->bytes_per_line : (bufW_ * 4);
        out->bufferIndex = idx;
        nextSlot_ = 1 - idx;
        return out->data != nullptr;
    }

    bool present(const el::detail::LinuxPixelBuffer& buf, bool /*vsync*/) override {
        if (!ctx_.xid || !gc_ || !buffersReady_) return false;
        const int idx = (buf.bufferIndex == 1) ? 1 : 0;
        Slot& s = slots_[idx];
        if (!s.image) return false;
        if (useShm_) {
            s.inFlight = true;
            XShmPutImage(ctx_.display, ctx_.xid, gc_, s.image, 0, 0, 0, 0, static_cast<unsigned int>(bufW_),
                         static_cast<unsigned int>(bufH_), True);
        } else {
            XPutImage(ctx_.display, ctx_.xid, gc_, s.image, 0, 0, 0, 0, static_cast<unsigned int>(bufW_),
                      static_cast<unsigned int>(bufH_));
        }
        XFlush(ctx_.display);
        return true;
    }

    // ---- 供 window_linux 事件分发调用 ----

    void onShmCompletion(const XShmCompletionEvent& ev) {
        for (int i = 0; i < 2; ++i) {
            if (slots_[i].attached && slots_[i].shmInfo.shmseg == ev.shmseg) {
                slots_[i].inFlight = false;
            }
        }
    }

    void releaseBuffers() {
        for (int i = 0; i < 2; ++i) {
            Slot& s = slots_[i];
            if (s.attached) {
                XShmDetach(ctx_.display, &s.shmInfo);
                XSync(ctx_.display, False);
                s.attached = false;
            }
            if (s.image) {
                // 无论 SHM 还是堆内存，像素缓冲均由我们自行 shmdt/free，必须先置空 data 防止 XDestroyImage 误 free
                s.image->data = nullptr;
                XDestroyImage(s.image);
                s.image = nullptr;
            }
            if (s.shmInfo.shmaddr && s.shmInfo.shmaddr != reinterpret_cast<char*>(-1)) {
                shmdt(s.shmInfo.shmaddr);
                s.shmInfo.shmaddr = nullptr;
            }
            if (s.heapData) {
                std::free(s.heapData);
                s.heapData = nullptr;
            }
            s.inFlight = false;
        }
        bufW_ = 0;
        bufH_ = 0;
        buffersReady_ = false;
    }

    void applySizeHints() const {
        if (!ctx_.xid) return;
        XSizeHints hints{};
        const float scale = ctx_.dpi / 96.f;
        if (ctx_.resizable) {
            const float minW = ctx_.minSizeDip.w > 0.f ? ctx_.minSizeDip.w : kMinWidthDip;
            const float minH = ctx_.minSizeDip.h > 0.f ? ctx_.minSizeDip.h : kMinHeightDip;
            hints.flags = PMinSize;
            hints.min_width = std::max(1, static_cast<int>(std::lround(minW * scale)));
            hints.min_height = std::max(1, static_cast<int>(std::lround(minH * scale)));
            if (ctx_.maxSizeDip.w > 0.f || ctx_.maxSizeDip.h > 0.f) {
                hints.flags |= PMaxSize;
                hints.max_width = ctx_.maxSizeDip.w > 0.f
                                      ? std::max(hints.min_width, static_cast<int>(std::lround(ctx_.maxSizeDip.w * scale)))
                                      : 32767;
                hints.max_height = ctx_.maxSizeDip.h > 0.f
                                       ? std::max(hints.min_height, static_cast<int>(std::lround(ctx_.maxSizeDip.h * scale)))
                                       : 32767;
            }
        } else {
            hints.flags = PMinSize | PMaxSize;
            hints.min_width = hints.max_width = ctx_.widthPx;
            hints.min_height = hints.max_height = ctx_.heightPx;
        }
        XSetWMNormalHints(ctx_.display, ctx_.xid, &hints);
    }

    void updateMaximizedState() {
        if (!ctx_.xid) return;
        Atom actualType = 0;
        int actualFormat = 0;
        unsigned long count = 0;
        unsigned long bytesAfter = 0;
        unsigned char* prop = nullptr;
        bool horz = false, vert = false, hidden = false;
        if (XGetWindowProperty(ctx_.display, ctx_.xid, ctx_.atoms->netWmState, 0, 64, False, XA_ATOM, &actualType,
                               &actualFormat, &count, &bytesAfter, &prop) == Success &&
            prop) {
            const auto* atoms = reinterpret_cast<const Atom*>(prop);
            for (unsigned long i = 0; i < count; ++i) {
                if (atoms[i] == ctx_.atoms->netWmStateMaximizedHorz) horz = true;
                if (atoms[i] == ctx_.atoms->netWmStateMaximizedVert) vert = true;
                if (atoms[i] == ctx_.atoms->netWmStateHidden) hidden = true;
            }
            XFree(prop);
        }
        ctx_.maximized = horz && vert;
        ctx_.minimized = hidden;
        const el::WindowState st = windowState();
        if (st != ctx_.lastWindowState) {
            ctx_.lastWindowState = st;
            if (ctx_.onStateChanged) ctx_.onStateChanged(st);
        }
    }

    int hitResizeEdge(float xDip, float yDip) const {
        if (!ctx_.customChrome || !ctx_.resizable || ctx_.maximized || ctx_.resizeBorder <= 0.f) return -1;
        const float b = ctx_.resizeBorder;
        const float w = ctx_.sizeDip.w;
        const float h = ctx_.sizeDip.h;
        const bool left = xDip < b;
        const bool right = xDip >= w - b;
        const bool top = yDip < b;
        const bool bottom = yDip >= h - b;
        if (top && left) return kMoveResizeTopLeft;
        if (top && right) return kMoveResizeTopRight;
        if (bottom && left) return kMoveResizeBottomLeft;
        if (bottom && right) return kMoveResizeBottomRight;
        if (top) return kMoveResizeTop;
        if (bottom) return kMoveResizeBottom;
        if (left) return kMoveResizeLeft;
        if (right) return kMoveResizeRight;
        return -1;
    }

    void updateHoverCursor(int edge) {
        if (edge == ctx_.resizeHitEdge) return;
        ctx_.resizeHitEdge = edge;
        if (edge >= 0) applyCursorName(cursorNameForResizeEdge(edge));
        else applyCursorShapeFallback(ctx_.display, ctx_.xid, &activeCursor_, &activeCursorName_, ctx_.cursor);
    }

    void sendMoveResize(long direction, int rootX, int rootY) {
        if (!ctx_.xid) return;
        // 关键：先释放隐式指针抓取，否则 KWin/Mutter/Xfwm 会忽略 _NET_WM_MOVERESIZE
        XUngrabPointer(ctx_.display, CurrentTime);
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = ctx_.xid;
        ev.xclient.message_type = ctx_.atoms->netWmMoveResize;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = rootX;
        ev.xclient.data.l[1] = rootY;
        ev.xclient.data.l[2] = direction;
        ev.xclient.data.l[3] = Button1;
        ev.xclient.data.l[4] = 1;
        XSendEvent(ctx_.display, RootWindow(ctx_.display, ctx_.screen), False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        XFlush(ctx_.display);
    }

private:
    struct Slot {
        XImage* image = nullptr;
        XShmSegmentInfo shmInfo{};
        uint8_t* heapData = nullptr;
        bool attached = false;
        bool inFlight = false;
    };

    bool allocShmSlot(Slot& s, Visual* visual, int depth, int w, int h) {
        s.image = XShmCreateImage(ctx_.display, visual, static_cast<unsigned int>(depth), ZPixmap, nullptr, &s.shmInfo,
                                  static_cast<unsigned int>(w), static_cast<unsigned int>(h));
        if (!s.image) return false;
        if (s.image->bits_per_pixel != 32 || s.image->bytes_per_line < w * 4) {
            s.image->data = nullptr;
            XDestroyImage(s.image);
            s.image = nullptr;
            return false;
        }
        const size_t bytes = static_cast<size_t>(s.image->bytes_per_line) * static_cast<size_t>(s.image->height);
        s.shmInfo.shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
        if (s.shmInfo.shmid < 0) {
            s.image->data = nullptr;
            XDestroyImage(s.image);
            s.image = nullptr;
            return false;
        }
        s.shmInfo.shmaddr = static_cast<char*>(shmat(s.shmInfo.shmid, nullptr, 0));
        if (s.shmInfo.shmaddr == reinterpret_cast<char*>(-1)) {
            shmctl(s.shmInfo.shmid, IPC_RMID, nullptr);
            s.image->data = nullptr;
            XDestroyImage(s.image);
            s.image = nullptr;
            s.shmInfo.shmaddr = nullptr;
            return false;
        }
        s.image->data = s.shmInfo.shmaddr;
        s.shmInfo.readOnly = False;

        gShmAttachError = false;
        auto prevHandler = XSetErrorHandler(shmErrorHandler);
        const int ok = XShmAttach(ctx_.display, &s.shmInfo);
        XSync(ctx_.display, False);
        XSetErrorHandler(prevHandler);
        // 立刻标记 IPC_RMID：进程异常退出或 SIGKILL 时内核自动回收 SHM，杜绝泄漏
        shmctl(s.shmInfo.shmid, IPC_RMID, nullptr);

        if (!ok || gShmAttachError) {
            s.image->data = nullptr;  // 必须在 XDestroyImage 前置空，防止对 shmaddr 调 free()
            shmdt(s.shmInfo.shmaddr);
            s.shmInfo.shmaddr = nullptr;
            XDestroyImage(s.image);
            s.image = nullptr;
            return false;
        }
        s.attached = true;
        s.inFlight = false;
        return true;
    }

    void applyCursorName(const char* name) {
        if (!ctx_.xid || !name) return;
        if (activeCursorName_ == name) return;
        Cursor next = XcursorLibraryLoadCursor(ctx_.display, name);
        if (next) {
            XDefineCursor(ctx_.display, ctx_.xid, next);
            if (activeCursor_) XFreeCursor(ctx_.display, activeCursor_);
            activeCursor_ = next;
            activeCursorName_ = name;
        }
    }

    WindowContext& ctx_;
    Visual* visual_ = nullptr;
    int depth_ = 0;
    Colormap colormap_ = 0;
    GC gc_ = nullptr;
    Slot slots_[2]{};
    int bufW_ = 0;
    int bufH_ = 0;
    int nextSlot_ = 0;
    bool useShm_ = false;
    bool buffersReady_ = false;
    Cursor activeCursor_ = 0;
    std::string activeCursorName_;
    el::ChromeThemeMode chromeThemeMode_ = el::ChromeThemeMode::FollowTheme;
};

}  // namespace

void initAtoms(Display* dpy, X11Atoms* a) {
    a->wmProtocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    a->wmDeleteWindow = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    a->netWmName = XInternAtom(dpy, "_NET_WM_NAME", False);
    a->netWmIcon = XInternAtom(dpy, "_NET_WM_ICON", False);
    a->netWmState = XInternAtom(dpy, "_NET_WM_STATE", False);
    a->netWmStateMaximizedHorz = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    a->netWmStateMaximizedVert = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    a->netWmStateHidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
    a->netWmStateDemandsAttention = XInternAtom(dpy, "_NET_WM_STATE_DEMANDS_ATTENTION", False);
    a->netWmStateSkipTaskbar = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
    a->netWmWindowType = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    a->netWmWindowTypeUtility = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_UTILITY", False);
    a->netWmWindowTypeDialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
    a->netWmWindowTypePopupMenu = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_POPUP_MENU", False);
    a->kdePasswordHint = XInternAtom(dpy, "x-kde-passwordManagerHint", False);
    a->netWmMoveResize = XInternAtom(dpy, "_NET_WM_MOVERESIZE", False);
    a->netActiveWindow = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    a->motifWmHints = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);
    a->gtkThemeVariant = XInternAtom(dpy, "_GTK_THEME_VARIANT", False);
    a->utf8String = XInternAtom(dpy, "UTF8_STRING", False);
    a->clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    a->targets = XInternAtom(dpy, "TARGETS", False);
    a->timestamp = XInternAtom(dpy, "TIMESTAMP", False);
    a->incr = XInternAtom(dpy, "INCR", False);
    a->xselData = XInternAtom(dpy, "ELCPP_CLIP_DATA", False);
    a->xdndAware = XInternAtom(dpy, "XdndAware", False);
    a->xdndEnter = XInternAtom(dpy, "XdndEnter", False);
    a->xdndPosition = XInternAtom(dpy, "XdndPosition", False);
    a->xdndStatus = XInternAtom(dpy, "XdndStatus", False);
    a->xdndLeave = XInternAtom(dpy, "XdndLeave", False);
    a->xdndDrop = XInternAtom(dpy, "XdndDrop", False);
    a->xdndFinished = XInternAtom(dpy, "XdndFinished", False);
    a->xdndSelection = XInternAtom(dpy, "XdndSelection", False);
    a->xdndTypeList = XInternAtom(dpy, "XdndTypeList", False);
    a->xdndActionCopy = XInternAtom(dpy, "XdndActionCopy", False);
    a->textUriList = XInternAtom(dpy, "text/uri-list", False);
    a->imagePng = XInternAtom(dpy, "image/png", False);
    a->imageBmp = XInternAtom(dpy, "image/bmp", False);
    a->resourceManager = XInternAtom(dpy, "RESOURCE_MANAGER", False);
    a->manager = XInternAtom(dpy, "MANAGER", False);
    a->xembed = XInternAtom(dpy, "_XEMBED", False);
    a->xembedInfo = XInternAtom(dpy, "_XEMBED_INFO", False);
    a->netSystemTrayOpcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
    a->netSystemTrayIconSize = XInternAtom(dpy, "_NET_SYSTEM_TRAY_ICON_SIZE", False);
    a->netSystemTrayVisual = XInternAtom(dpy, "_NET_SYSTEM_TRAY_VISUAL", False);
}

float queryX11Dpi(Display* dpy) {
    if (const char* env = std::getenv("EL_DPI")) {
        const double v = std::strtod(env, nullptr);
        if (v >= 48.0 && v <= 480.0) return static_cast<float>(v);
    }
    const char* rm = XResourceManagerString(dpy);
    if (rm && *rm) {
        XrmDatabase db = XrmGetStringDatabase(rm);
        if (db) {
            char* type = nullptr;
            XrmValue val{};
            if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &val) && val.addr) {
                const double v = std::strtod(val.addr, nullptr);
                XrmDestroyDatabase(db);
                if (v >= 48.0 && v <= 480.0) return static_cast<float>(v);
            } else {
                XrmDestroyDatabase(db);
            }
        }
    }
    if (const char* gdkScale = std::getenv("GDK_SCALE")) {
        const double s = std::strtod(gdkScale, nullptr);
        if (s >= 0.5 && s <= 4.0) return static_cast<float>(96.0 * s);
    }
    return 96.f;
}

el::Window* createX11Window(const el::WindowConfig& cfg, WindowContext& ctx) {
    auto* win = new X11Window(ctx);
    if (!win->create(cfg)) {
        delete win;
        ctx.window = nullptr;
        return nullptr;
    }
    return win;
}

// 严格遵守析构顺序：调用方已先通过 onClosed 销毁 View/SurfaceCairo，再释放 SHM 与 X11 窗口
void destroyX11WindowResources(WindowContext& ctx) {
    ctx.ime.reset();
    if (auto* win = static_cast<X11Window*>(ctx.window)) {
        win->releaseBuffers();
    }
    if (ctx.xid) {
        XDestroyWindow(ctx.display, ctx.xid);
        XFlush(ctx.display);
        ctx.xid = 0;
    }
}

void handleX11ShmCompletion(WindowContext& ctx, const XShmCompletionEvent& ev) {
    if (auto* win = static_cast<X11Window*>(ctx.window)) win->onShmCompletion(ev);
}

void handleX11DpiChanged(WindowContext& ctx, float newDpi) {
    if (std::fabs(newDpi - ctx.dpi) < 0.5f) return;
    ctx.dpi = newDpi;
    const float scale = ctx.dpi / 96.f;
    ctx.sizeDip = { static_cast<float>(ctx.widthPx) / scale, static_cast<float>(ctx.heightPx) / scale };
    if (auto* win = static_cast<X11Window*>(ctx.window)) win->applySizeHints();
    el::InputEvent ev{};
    ev.type = el::InputType::DpiChanged;
    ev.dpi = ctx.dpi;
    emitInputEvent(ctx, ev);
    requestWindowFrame(ctx);
}

void handleX11WindowEvent(WindowContext& ctx, const XEvent& ev, xkb_state* xkbState) {
    auto* win = static_cast<X11Window*>(ctx.window);
    if (!win) return;
    const float scale = ctx.dpi / 96.f;

    switch (ev.type) {
        case Expose:
            if (ev.xexpose.count == 0) {
                el::InputEvent ie{};
                ie.type = el::InputType::Redraw;
                emitInputEvent(ctx, ie);
                requestWindowFrame(ctx);
            }
            break;

        case ConfigureNotify: {
            const int nw = std::max(1, ev.xconfigure.width);
            const int nh = std::max(1, ev.xconfigure.height);
            if (nw != ctx.widthPx || nh != ctx.heightPx) {
                ctx.widthPx = nw;
                ctx.heightPx = nh;
                ctx.sizeDip = { static_cast<float>(nw) / scale, static_cast<float>(nh) / scale };
                el::InputEvent ie{};
                ie.type = el::InputType::Resize;
                ie.size = ctx.sizeDip;
                emitInputEvent(ctx, ie);
                requestWindowFrame(ctx);
            }
            break;
        }

        case PropertyNotify:
            if (ev.xproperty.atom == ctx.atoms->netWmState) win->updateMaximizedState();
            break;

        case MapNotify:
            ctx.visible = true;
            notifyWindowVisibilityChanged(ctx.platform);
            requestWindowFrame(ctx);
            break;

        case UnmapNotify:
            ctx.visible = false;
            notifyWindowVisibilityChanged(ctx.platform);
            break;

        case FocusIn:
            if (ev.xfocus.mode == NotifyGrab || ev.xfocus.mode == NotifyUngrab) break;
            if (!ctx.focused) {
                ctx.focused = true;
                if (ctx.onActivationChanged) ctx.onActivationChanged(true);
            }
            if (ctx.display && ctx.xid) {
                if (XWMHints* hints = XGetWMHints(ctx.display, ctx.xid)) {
                    if ((hints->flags & XUrgencyHint) != 0) {
                        hints->flags &= ~XUrgencyHint;
                        XSetWMHints(ctx.display, ctx.xid, hints);
                    }
                    XFree(hints);
                }
            }
            if (ctx.ime) ctx.ime->setFocus(true);
            {
                el::InputEvent ie{};
                ie.type = el::InputType::FocusGained;
                emitInputEvent(ctx, ie);
            }
            break;

        case FocusOut:
            // 过滤全局快捷键产生的 NotifyGrab/NotifyUngrab 瞬态，避免输入框误失焦
            if (ev.xfocus.mode == NotifyGrab || ev.xfocus.mode == NotifyUngrab) break;
            if (ctx.focused) {
                ctx.focused = false;
                if (ctx.onActivationChanged) ctx.onActivationChanged(false);
            }
            if (ctx.ime) {
                ctx.ime->cancelComposition();
                ctx.ime->setFocus(false);
            }
            if (ctx.pressedMask != 0) {
                ctx.pressedMask = 0;
                el::InputEvent up{};
                up.type = el::InputType::PointerUp;
                up.button = -1;
                emitInputEvent(ctx, up);
            }
            {
                el::InputEvent ie{};
                ie.type = el::InputType::FocusLost;
                emitInputEvent(ctx, ie);
            }
            break;

        case MotionNotify: {
            noteUserInputTime(ctx.platform);
            ctx.lastRootX = ev.xmotion.x_root;
            ctx.lastRootY = ev.xmotion.y_root;
            const float xDip = static_cast<float>(ev.xmotion.x) / scale;
            const float yDip = static_cast<float>(ev.xmotion.y) / scale;
            win->updateHoverCursor(ctx.pressedMask == 0 ? win->hitResizeEdge(xDip, yDip) : -1);
            el::InputEvent ie{};
            ie.type = el::InputType::PointerMove;
            ie.pos = { xDip, yDip };
            ie.shift = (ev.xmotion.state & ShiftMask) != 0;
            ie.ctrl = (ev.xmotion.state & ControlMask) != 0;
            ie.alt = (ev.xmotion.state & Mod1Mask) != 0;
            emitInputEvent(ctx, ie);
            break;
        }

        case LeaveNotify:
            if (ev.xcrossing.mode == NotifyNormal && ctx.pressedMask == 0) {
                win->updateHoverCursor(-1);
                el::InputEvent ie{};
                ie.type = el::InputType::PointerLeave;
                emitInputEvent(ctx, ie);
            }
            break;

        case ButtonPress:
        case ButtonRelease: {
            noteUserInputTime(ctx.platform);
            const bool down = (ev.type == ButtonPress);
            ctx.lastRootX = ev.xbutton.x_root;
            ctx.lastRootY = ev.xbutton.y_root;
            const float xDip = static_cast<float>(ev.xbutton.x) / scale;
            const float yDip = static_cast<float>(ev.xbutton.y) / scale;

            // X11 的 4/5 为纵向滚轮，6/7 为横向滚轮，抬起消息不重复派发。
            const unsigned int button = ev.xbutton.button;
            if (button >= Button4 && button <= 7) {
                if (!down) break;
                el::InputEvent ie{};
                ie.type = el::InputType::Wheel;
                ie.pos = { xDip, yDip };
                if (button <= Button5) ie.wheel = button == Button4 ? 1.f : -1.f;
                else ie.wheelX = button == 6 ? -1.f : 1.f;
                ie.shift = (ev.xbutton.state & ShiftMask) != 0;
                ie.ctrl = (ev.xbutton.state & ControlMask) != 0;
                ie.alt = (ev.xbutton.state & Mod1Mask) != 0;
                emitInputEvent(ctx, ie);
                break;
            }

            int btn = -1;
            if (ev.xbutton.button == Button1) btn = 0;
            else if (ev.xbutton.button == Button3) btn = 1;
            else if (ev.xbutton.button == Button2) btn = 2;
            else if (ev.xbutton.button == 8) btn = 3;
            else if (ev.xbutton.button == 9) btn = 4;
            if (btn < 0) break;

            if (down && btn == 0) {
                const int edge = win->hitResizeEdge(xDip, yDip);
                if (edge >= 0) {
                    win->sendMoveResize(edge, ev.xbutton.x_root, ev.xbutton.y_root);
                    break;
                }
            }
            if (down) ctx.pressedMask |= (1 << btn);
            else ctx.pressedMask &= ~(1 << btn);

            el::InputEvent ie{};
            ie.type = down ? el::InputType::PointerDown : el::InputType::PointerUp;
            ie.pos = { xDip, yDip };
            ie.button = btn;
            ie.shift = (ev.xbutton.state & ShiftMask) != 0;
            ie.ctrl = (ev.xbutton.state & ControlMask) != 0;
            ie.alt = (ev.xbutton.state & Mod1Mask) != 0;
            emitInputEvent(ctx, ie);
            break;
        }

        case KeyPress:
        case KeyRelease: {
            noteUserInputTime(ctx.platform);
            const bool isRelease = (ev.type == KeyRelease);
            const uint32_t sym = xkbState ? static_cast<uint32_t>(xkb_state_key_get_one_sym(xkbState, ev.xkey.keycode))
                                          : static_cast<uint32_t>(XLookupKeysym(const_cast<XKeyEvent*>(&ev.xkey), 0));
            const bool shift = (ev.xkey.state & ShiftMask) != 0;
            const bool ctrl = (ev.xkey.state & ControlMask) != 0;
            const bool alt = (ev.xkey.state & Mod1Mask) != 0;

            // 输入法优先过滤（允许 Ctrl+Space / Ctrl+Shift 等切换热键到达 Fcitx5/IBus，由输入法自行放行 Ctrl+C/V/A 等）
            if (ctx.ime && ctx.imeEnabled) {
                if (ctx.ime->filterKeyEvent(ev.xkey, sym, isRelease)) break;
            }

            el::InputEvent ke{};
            ke.type = isRelease ? el::InputType::KeyUp : el::InputType::KeyDown;
            ke.vk = keysymToVk(sym);
            ke.shift = shift;
            ke.ctrl = ctrl;
            ke.alt = alt;
            emitInputEvent(ctx, ke);

            // 非组合态且非 Ctrl/Alt 快捷键：派发字符事件（与 IME 提交互斥）
            if (!isRelease && !ctrl && !alt && !(ctx.ime && ctx.ime->isComposing())) {
                const uint32_t cp = xkbState ? xkb_state_key_get_utf32(xkbState, ev.xkey.keycode) : 0u;
                if (cp >= 0x20u && cp != 0x7Fu) {
                    el::InputEvent ce{};
                    ce.type = el::InputType::Char;
                    ce.ch = static_cast<wchar_t>(cp);
                    ce.shift = shift;
                    ce.ctrl = ctrl;
                    ce.alt = alt;
                    emitInputEvent(ctx, ce);
                }
            }
            break;
        }

        case ClientMessage: {
            if (ev.xclient.message_type == ctx.atoms->wmProtocols &&
                static_cast<Atom>(ev.xclient.data.l[0]) == ctx.atoms->wmDeleteWindow) {
                win->close();
                break;
            }
            // XDND v5 文件拖放
            if (ev.xclient.message_type == ctx.atoms->xdndEnter) {
                ctx.xdndSource = static_cast<::Window>(ev.xclient.data.l[0]);
                ctx.xdndChosenType = 0;
                const bool moreThan3 = (ev.xclient.data.l[1] & 1) != 0;
                if (!moreThan3) {
                    for (int i = 2; i <= 4; ++i) {
                        if (static_cast<Atom>(ev.xclient.data.l[i]) == ctx.atoms->textUriList) {
                            ctx.xdndChosenType = ctx.atoms->textUriList;
                            break;
                        }
                    }
                } else {
                    Atom type = 0;
                    int fmt = 0;
                    unsigned long n = 0, after = 0;
                    unsigned char* data = nullptr;
                    if (XGetWindowProperty(ctx.display, ctx.xdndSource, ctx.atoms->xdndTypeList, 0, 1024, False,
                                           XA_ATOM, &type, &fmt, &n, &after, &data) == Success &&
                        data) {
                        const auto* atoms = reinterpret_cast<const Atom*>(data);
                        for (unsigned long i = 0; i < n; ++i) {
                            if (atoms[i] == ctx.atoms->textUriList) {
                                ctx.xdndChosenType = ctx.atoms->textUriList;
                                break;
                            }
                        }
                        XFree(data);
                    }
                }
            } else if (ev.xclient.message_type == ctx.atoms->xdndPosition) {
                // 记录落点：data.l[2] 为打包后的根屏幕坐标 (x<<16)|y，转为客户区 DIP 供 DropFiles 命中
                const int rootX = static_cast<int>(static_cast<int16_t>((ev.xclient.data.l[2] >> 16) & 0xFFFF));
                const int rootY = static_cast<int>(static_cast<int16_t>(ev.xclient.data.l[2] & 0xFFFF));
                int cx = 0, cy = 0;
                ::Window child = 0;
                if (XTranslateCoordinates(ctx.display, RootWindow(ctx.display, ctx.screen), ctx.xid, rootX, rootY, &cx,
                                          &cy, &child)) {
                    ctx.xdndPos = { static_cast<float>(cx) / scale, static_cast<float>(cy) / scale };
                }
                XEvent reply{};
                reply.xclient.type = ClientMessage;
                reply.xclient.window = ctx.xdndSource;
                reply.xclient.message_type = ctx.atoms->xdndStatus;
                reply.xclient.format = 32;
                reply.xclient.data.l[0] = static_cast<long>(ctx.xid);
                reply.xclient.data.l[1] = ctx.xdndChosenType ? 1 : 0;
                reply.xclient.data.l[4] = ctx.xdndChosenType ? static_cast<long>(ctx.atoms->xdndActionCopy) : 0;
                XSendEvent(ctx.display, ctx.xdndSource, False, NoEventMask, &reply);
                XFlush(ctx.display);
            } else if (ev.xclient.message_type == ctx.atoms->xdndLeave) {
                ctx.xdndSource = 0;
                ctx.xdndChosenType = 0;
            } else if (ev.xclient.message_type == ctx.atoms->xdndDrop) {
                if (ctx.xdndSource && ctx.xdndChosenType) {
                    XConvertSelection(ctx.display, ctx.atoms->xdndSelection, ctx.xdndChosenType,
                                      ctx.atoms->xdndSelection, ctx.xid,
                                      static_cast<Time>(ev.xclient.data.l[2]));
                    XFlush(ctx.display);
                }
            }
            break;
        }

        case SelectionNotify: {
            if (ev.xselection.selection == ctx.atoms->xdndSelection) {
                if (ev.xselection.property != 0) {
                    Atom type = 0;
                    int fmt = 0;
                    unsigned long n = 0, after = 0;
                    unsigned char* data = nullptr;
                    if (XGetWindowProperty(ctx.display, ctx.xid, ev.xselection.property, 0, 1024 * 64, True,
                                           AnyPropertyType, &type, &fmt, &n, &after, &data) == Success &&
                        data) {
                        std::vector<std::wstring> files;
                        if (fmt == 8 && n > 0) {
                            files = parseUriList(std::string_view(reinterpret_cast<const char*>(data), n));
                        }
                        XFree(data);
                        if (!files.empty()) {
                            std::vector<const wchar_t*> ptrs;
                            ptrs.reserve(files.size());
                            for (const auto& f : files) ptrs.push_back(f.c_str());
                            el::InputEvent ie{};
                            ie.type = el::InputType::DropFiles;
                            ie.pos = ctx.xdndPos;
                            ie.files = ptrs.data();
                            ie.fileCount = static_cast<int>(ptrs.size());
                            emitInputEvent(ctx, ie);
                        }
                    }
                }
                if (ctx.xdndSource) {
                    XEvent fin{};
                    fin.xclient.type = ClientMessage;
                    fin.xclient.window = ctx.xdndSource;
                    fin.xclient.message_type = ctx.atoms->xdndFinished;
                    fin.xclient.format = 32;
                    fin.xclient.data.l[0] = static_cast<long>(ctx.xid);
                    fin.xclient.data.l[1] = 1;
                    fin.xclient.data.l[2] = static_cast<long>(ctx.atoms->xdndActionCopy);
                    XSendEvent(ctx.display, ctx.xdndSource, False, NoEventMask, &fin);
                    XFlush(ctx.display);
                }
                ctx.xdndSource = 0;
                ctx.xdndChosenType = 0;
            }
            break;
        }

        default:
            break;
    }
}

}  // namespace elx
