// Linux 托盘 XEmbed 后端：_NET_SYSTEM_TRAY_S<screen> 选主 + SYSTEM_TRAY_REQUEST_DOCK。
// 面板只提供传统托盘（没有 StatusNotifierWatcher）时的回退路径：
// 图标窗口交给面板嵌入，图标与右键菜单自绘（cairo + pango），不依赖面板的 SNI 插件。
// 事件与定时重试都走平台接缝（TrayX11Sink），面板重启优先靠根窗口 MANAGER 广播即时唤醒，零空闲轮询。
#include "plat_linux_internal.h"
#include "utf.h"

#include <X11/keysym.h>

#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <time.h>
#include <utility>
#include <vector>

namespace elx {
namespace {

using Clock = elx::Clock;

constexpr int kIconFallbackSize = 24;      // 面板没给 _NET_SYSTEM_TRAY_ICON_SIZE 时的图标尺寸
constexpr int kMenuRowHeight = 30;         // 菜单行高（96 DPI 基准，按屏幕 DPI 缩放）
constexpr int kMenuPadX = 16;
constexpr int kMenuPadY = 7;
constexpr int kMenuSeparatorHeight = 9;
constexpr int kMenuMinWidth = 132;
constexpr int kMenuFontPx = 13;
constexpr int kDockRetryMs = 1500;         // 面板在位但未立即完成嵌入时的有界重试间隔
constexpr int kMaxDockAttempts = 5;        // 面板在位却始终不嵌入时最多重试几次
constexpr long kXembedVersion = 0;
constexpr long kXembedMapped = 1;
constexpr long kXembedEmbeddedNotify = 0;

struct MenuPalette {
    double bg[3];
    double border[3];
    double hover[3];
    double text[3];
    double textDisabled[3];
};

constexpr MenuPalette kLightMenu{
    { 0.98, 0.98, 0.99 },
    { 0.78, 0.78, 0.80 },
    { 0.87, 0.92, 0.99 },
    { 0.13, 0.13, 0.15 },
    { 0.62, 0.62, 0.64 },
};

constexpr MenuPalette kDarkMenu{
    { 0.14, 0.15, 0.17 },
    { 0.27, 0.28, 0.31 },
    { 0.22, 0.29, 0.40 },
    { 0.92, 0.93, 0.95 },
    { 0.50, 0.52, 0.56 },
};

struct MonitorRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

// 查询包含 (rootX, rootY) 的显示器几何区域；失败或无 RandR 时回退到整屏尺寸
MonitorRect monitorBoundsAt(Display* dpy, int screen, int rootX, int rootY) {
    MonitorRect fallback{ 0, 0, DisplayWidth(dpy, screen), DisplayHeight(dpy, screen) };
    int rrEvent = 0;
    int rrError = 0;
    if (!XRRQueryExtension(dpy, &rrEvent, &rrError)) return fallback;
    XRRScreenResources* res = XRRGetScreenResourcesCurrent(dpy, RootWindow(dpy, screen));
    if (!res) return fallback;
    MonitorRect hit = fallback;
    bool found = false;
    for (int i = 0; i < res->ncrtc; ++i) {
        XRRCrtcInfo* crtc = XRRGetCrtcInfo(dpy, res, res->crtcs[i]);
        if (!crtc) continue;
        if (crtc->mode != 0 && crtc->width > 0 && crtc->height > 0) {
            const int cx = crtc->x;
            const int cy = crtc->y;
            const int cw = static_cast<int>(crtc->width);
            const int ch = static_cast<int>(crtc->height);
            if (rootX >= cx && rootX < cx + cw && rootY >= cy && rootY < cy + ch) {
                hit = MonitorRect{ cx, cy, cw, ch };
                found = true;
                XRRFreeCrtcInfo(crtc);
                break;
            }
        }
        XRRFreeCrtcInfo(crtc);
    }
    XRRFreeScreenResources(res);
    return found ? hit : fallback;
}

// RGBA8888 → cairo 图像表面（ARGB32 预乘，小端内存序 BGRA）
cairo_surface_t* makeIconSurface(const TrayIconImage& img) {
    if (img.width <= 0 || img.height <= 0 || img.rgba.empty()) return nullptr;
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, img.width, img.height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return nullptr;
    }
    unsigned char* data = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    for (int y = 0; y < img.height; ++y) {
        uint32_t* row = reinterpret_cast<uint32_t*>(data + static_cast<size_t>(y) * static_cast<size_t>(stride));
        const uint8_t* src = img.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(img.width) * 4u;
        for (int x = 0; x < img.width; ++x) {
            const uint32_t a = src[x * 4 + 3];
            const uint32_t r = (static_cast<uint32_t>(src[x * 4 + 0]) * a + 127u) / 255u;
            const uint32_t g = (static_cast<uint32_t>(src[x * 4 + 1]) * a + 127u) / 255u;
            const uint32_t b = (static_cast<uint32_t>(src[x * 4 + 2]) * a + 127u) / 255u;
            row[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(surface);
    return surface;
}

// 菜单行：分隔线或菜单项，记录命中区域
struct MenuRow {
    int y = 0;
    int height = 0;
    int itemIndex = -1;  // -1 表示分隔线
};

class XEmbedTray final : public el::Tray, public TrayX11Sink {
public:
    XEmbedTray(const el::TrayConfig& cfg, TrayLoopHost* host, const TrayEnv& env)
        : host_(host),
          display_(env.display),
          screen_(env.screen),
          atoms_(env.atoms),
          dpi_(env.dpi > 0.f ? env.dpi : 96.f),
          user_(cfg.user),
          onCommand_(cfg.onCommand),
          onActivate_(cfg.onActivate),
          tooltip_(cfg.tooltip),
          menu_(cfg.menu),
          darkMenu_(cfg.darkMenu),
          baseIcon_(loadTrayIconRgba(cfg.iconFile, 64)),
          icon_(baseIcon_) {}

    ~XEmbedTray() override {
        hideMenu();
        if (host_) host_->detachTraySink(this);
        if (iconSurface_) cairo_surface_destroy(iconSurface_);
        if (display_) {
            if (menuWin_) XDestroyWindow(display_, menuWin_);
            if (iconWin_) XDestroyWindow(display_, iconWin_);
            if (colormap_) XFreeColormap(display_, colormap_);
            XFlush(display_);
        }
        if (initialized_ && host_) host_->onTrayReleased();
    }

    void rebuildIcon() {
        icon_ = baseIcon_;
        if (badgeDot_.has_value()) compositeTrayBadgeDot(icon_, *badgeDot_);
        if (iconSurface_) cairo_surface_destroy(iconSurface_);
        iconSurface_ = makeIconSurface(icon_);
        paintIcon();
    }

    // 无 _NET_SYSTEM_TRAY_S<screen> 选主时不接管：交给上层统一报"没有托盘宿主"
    bool init() {
        if (!display_ || !host_ || !atoms_) return false;
        const std::string selName = "_NET_SYSTEM_TRAY_S" + std::to_string(screen_);
        selection_ = XInternAtom(display_, selName.c_str(), False);
        if (XGetSelectionOwner(display_, selection_) == 0) return false;

        iconSurface_ = makeIconSurface(icon_);
        if (!createIconWindow(readIconSize())) return false;
        host_->attachTraySink(this);
        initialized_ = true;
        dock();
        return true;
    }

    void setIcon(std::wstring_view iconFile) override {
        baseIcon_ = loadTrayIconRgba(iconFile, 64);
        rebuildIcon();
    }

    void setIconRgba(el::RgbaImageView image) override {
        if (image.empty()) return;
        baseIcon_.width = image.width;
        baseIcon_.height = image.height;
        const size_t bytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4u;
        baseIcon_.rgba.assign(image.data, image.data + bytes);
        rebuildIcon();
    }

    void setBadgeDot(el::Color color) override {
        badgeDot_ = color;
        rebuildIcon();
    }

    void clearBadgeDot() override {
        if (!badgeDot_.has_value()) return;
        badgeDot_.reset();
        rebuildIcon();
    }

    void setTooltip(std::wstring_view tooltip) override {
        tooltip_ = std::wstring(tooltip);
        updateIconName();
    }

    void setMenu(std::vector<el::TrayMenuItem> menu) override {
        menu_ = std::move(menu);
        hideMenu();
    }

    void setDarkMode(bool dark) override {
        if (darkMenu_ == dark) return;
        darkMenu_ = dark;
        if (menuVisible_) paintMenu();
    }

    // ---- TrayX11Sink ----
    bool handleTrayX11Event(const XEvent& ev) override {
        // 根窗口 MANAGER 广播：面板重启并重新夺回 _NET_SYSTEM_TRAY_S<screen> 选主时即时重挂（零轮询）
        if (ev.type == ClientMessage && ev.xany.window == DefaultRootWindow(display_) &&
            ev.xclient.message_type == atoms_->manager &&
            static_cast<Atom>(ev.xclient.data.l[1]) == selection_) {
            docked_ = false;
            dockAttempts_ = 0;
            retryAt_ = Clock::time_point{};
            dock();
            return false;  // 不截断，允许同一进程的其他 XEmbed 托盘也能收到 MANAGER
        }
        if (menuWin_ && ev.xany.window == menuWin_) {
            handleMenuEvent(ev);
            return true;
        }
        if (iconWin_ && ev.xany.window == iconWin_) {
            handleIconEvent(ev);
            return true;
        }
        return false;
    }

    Clock::time_point trayDueTime() const override { return docked_ ? Clock::time_point{} : retryAt_; }

    void onTrayTimeout() override {
        retryAt_ = Clock::time_point{};
        if (docked_) return;
        if (embeddedInPanel()) {
            docked_ = true;
            dockAttempts_ = 0;
            paintIcon();
            return;
        }
        dock();
    }

    void onTrayDpiChanged(float newDpi) override {
        if (newDpi > 0.f && newDpi != dpi_) {
            dpi_ = newDpi;
            if (menuVisible_) hideMenu();
        }
    }

private:
    // ---- 图标窗口 ----
    Window trayOwner() const { return XGetSelectionOwner(display_, selection_); }

    int readIconSize() const {
        Atom type = 0;
        int fmt = 0;
        unsigned long count = 0;
        unsigned long rest = 0;
        unsigned char* data = nullptr;
        int size = kIconFallbackSize;
        const Window owner = trayOwner();
        if (owner && XGetWindowProperty(display_, owner, atoms_->netSystemTrayIconSize, 0, 1, False, XA_CARDINAL,
                                        &type, &fmt, &count, &rest, &data) == Success &&
            data) {
            size = static_cast<int>(*reinterpret_cast<long*>(data));
            XFree(data);
        }
        return std::clamp(size, 8, 128);
    }

    // 图标窗口用面板导出的 32 位 ARGB 视觉（有就用），图标自带透明边才不会被涂成方块
    Visual* pickVisual(int* depth) const {
        const Window owner = trayOwner();
        Atom type = 0;
        int fmt = 0;
        unsigned long count = 0;
        unsigned long rest = 0;
        unsigned char* data = nullptr;
        if (owner && XGetWindowProperty(display_, owner, atoms_->netSystemTrayVisual, 0, 1, False, XA_VISUALID,
                                        &type, &fmt, &count, &rest, &data) == Success &&
            data) {
            const VisualID id = static_cast<VisualID>(*reinterpret_cast<long*>(data));
            XFree(data);
            XVisualInfo tmpl{};
            tmpl.visualid = id;
            int found = 0;
            if (XVisualInfo* info = XGetVisualInfo(display_, VisualIDMask, &tmpl, &found)) {
                if (found > 0 && info->depth == 32) {
                    *depth = 32;
                    Visual* visual = info->visual;
                    XFree(info);
                    return visual;
                }
                XFree(info);
            }
        }
        *depth = DefaultDepth(display_, screen_);
        return DefaultVisual(display_, screen_);
    }

    // 是否已被面板嵌入：父窗口不再是根窗口即视为停靠成功
    bool embeddedInPanel() const {
        Window root = 0;
        Window parent = 0;
        Window* children = nullptr;
        unsigned count = 0;
        if (!XQueryTree(display_, iconWin_, &root, &parent, &children, &count)) return false;
        if (children) XFree(children);
        return parent != 0 && parent != DefaultRootWindow(display_);
    }

    bool createIconWindow(int size) {
        int depth = 0;
        Visual* visual = pickVisual(&depth);
        Colormap colormap = 0;
        if (depth == 32) {
            colormap = XCreateColormap(display_, DefaultRootWindow(display_), visual, AllocNone);
            if (colormap == 0) {  // 面板给的颜色表建不出来：退回默认视觉，避免 BadMatch
                depth = DefaultDepth(display_, screen_);
                visual = DefaultVisual(display_, screen_);
            }
        }
        XSetWindowAttributes attrs{};
        attrs.background_pixel = 0;
        attrs.border_pixel = 0;
        attrs.colormap = colormap;
        const unsigned long mask = CWBackPixel | CWBorderPixel | (colormap ? CWColormap : 0);
        iconWin_ = XCreateWindow(display_, DefaultRootWindow(display_), 0, 0, static_cast<unsigned>(size),
                                 static_cast<unsigned>(size), 0, depth, InputOutput, visual, mask, &attrs);
        if (!iconWin_) {
            if (colormap) XFreeColormap(display_, colormap);
            std::fprintf(stderr, "[plat] xembed tray icon window creation failed\n");
            return false;
        }
        visual_ = visual;
        colormap_ = colormap;
        depth_ = depth;
        iconW_ = size;
        iconH_ = size;

        // XEmbed 规范要求先声明 _XEMBED_INFO（XEMBED_MAPPED），由面板嵌入后再负责映射，不在根窗口裸 Map
        const unsigned long xembedInfo[2] = { static_cast<unsigned long>(kXembedVersion),
                                              static_cast<unsigned long>(kXembedMapped) };
        XChangeProperty(display_, iconWin_, atoms_->xembedInfo, atoms_->xembedInfo, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(xembedInfo), 2);

        // 托盘名（WM_CLASS）与提示：面板用它显示 tooltip、按名称做托盘策略匹配
        const std::string appName = processExecutableName();
        XClassHint hint{ const_cast<char*>(appName.c_str()), const_cast<char*>(appName.c_str()) };
        XSetClassHint(display_, iconWin_, &hint);
        updateIconName();

        XSelectInput(display_, iconWin_, StructureNotifyMask | ExposureMask | ButtonPressMask | ButtonReleaseMask);
        XFlush(display_);
        return true;
    }

    void updateIconName() {
        if (!iconWin_) return;
        const std::string name = el::detail::wideToUtf8(tooltip_);
        XStoreName(display_, iconWin_, name.c_str());
        XChangeProperty(display_, iconWin_, atoms_->netWmName, atoms_->utf8String, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(name.c_str()), static_cast<int>(name.size()));
    }

    // 向托盘容器发 SYSTEM_TRAY_REQUEST_DOCK；无宿主时静默等待根窗口 MANAGER 广播，不空转轮询
    void dock() {
        const Window owner = trayOwner();
        if (!owner) {
            retryAt_ = Clock::time_point{};
            return;
        }
        // 面板在位却始终不嵌入我们：重试有限次后停手，避免长期空转
        if (dockAttempts_ >= kMaxDockAttempts) return;
        ++dockAttempts_;

        const int size = readIconSize();
        if (size != iconW_ || size != iconH_) {
            iconW_ = size;
            iconH_ = size;
            XResizeWindow(display_, iconWin_, static_cast<unsigned>(size), static_cast<unsigned>(size));
        }
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = owner;
        ev.xclient.message_type = atoms_->netSystemTrayOpcode;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = CurrentTime;
        ev.xclient.data.l[1] = 0;  // SYSTEM_TRAY_REQUEST_DOCK
        ev.xclient.data.l[2] = static_cast<long>(iconWin_);
        XSendEvent(display_, owner, False, NoEventMask, &ev);
        XFlush(display_);
        // 是否被接收要等面板 Reparent / XEMBED_EMBEDDED_NOTIFY 确认，未确认前有限次重试
        docked_ = false;
        retryAt_ = Clock::now() + std::chrono::milliseconds(kDockRetryMs);
    }

    void paintIcon() {
        if (!iconWin_ || !visual_ || iconW_ <= 0 || iconH_ <= 0) return;
        cairo_surface_t* target = cairo_xlib_surface_create(display_, iconWin_, visual_, iconW_, iconH_);
        cairo_t* cr = cairo_create(target);
        const bool alpha = depth_ == 32;  // 面板没给 ARGB 视觉时没有透明通道
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, 0, 0, 0, alpha ? 0.0 : 1.0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        if (iconSurface_ && icon_.width > 0 && icon_.height > 0) {
            const double sx = static_cast<double>(iconW_) / static_cast<double>(icon_.width);
            const double sy = static_cast<double>(iconH_) / static_cast<double>(icon_.height);
            // 有 alpha：等比留白居中；没有 alpha：铺满整个图标位，避免露出发黑的边
            const double scale = alpha ? std::min(sx, sy) : std::max(sx, sy);
            const double w = static_cast<double>(icon_.width) * scale;
            const double h = static_cast<double>(icon_.height) * scale;
            cairo_translate(cr, (iconW_ - w) * 0.5, (iconH_ - h) * 0.5);
            cairo_scale(cr, scale, scale);
            cairo_set_source_surface(cr, iconSurface_, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
            cairo_paint(cr);
        }
        cairo_destroy(cr);
        cairo_surface_flush(target);
        cairo_surface_destroy(target);
    }

    void handleIconEvent(const XEvent& ev) {
        switch (ev.type) {
            case Expose:
                if (ev.xexpose.count == 0) paintIcon();
                break;
            case MapNotify:
                paintIcon();
                break;
            case ConfigureNotify:
                if (ev.xconfigure.width > 0 && ev.xconfigure.height > 0) {
                    iconW_ = ev.xconfigure.width;
                    iconH_ = ev.xconfigure.height;
                }
                paintIcon();
                break;
            case ButtonPress:
                pressedButton_ = ev.xbutton.button;
                break;
            case ButtonRelease: {
                const unsigned int btn = ev.xbutton.button;
                const bool matched = (pressedButton_ == btn);
                pressedButton_ = 0;
                if (!matched) break;
                const bool inside = ev.xbutton.x >= 0 && ev.xbutton.x < iconW_ && ev.xbutton.y >= 0 &&
                                    ev.xbutton.y < iconH_;
                if (!inside) break;
                // 与 Windows（WM_LBUTTONUP / WM_RBUTTONUP）保持一致：松开时触发，避开 ButtonPress 与 XGrabPointer 竞态
                if (btn == Button1 && onActivate_) {
                    auto* cb = onActivate_;
                    void* user = user_;
                    cb(user);
                } else if (btn == Button3) {
                    showMenu(ev.xbutton.x_root, ev.xbutton.y_root);
                }
                break;
            }
            case ClientMessage:
                if (ev.xclient.message_type == atoms_->xembed && ev.xclient.data.l[1] == kXembedEmbeddedNotify) {
                    docked_ = true;
                    dockAttempts_ = 0;
                    retryAt_ = Clock::time_point{};
                    paintIcon();
                }
                break;
            case ReparentNotify:
                if (ev.xreparent.parent == DefaultRootWindow(display_)) {
                    // 面板进程退出把我们退回根窗口：立即取消映射，避免在桌面左上角留下孤立小窗
                    XUnmapWindow(display_, iconWin_);
                    XFlush(display_);
                    docked_ = false;
                    dockAttempts_ = 0;
                    // 若新面板此时已在位则稍后重试，否则静默等待 MANAGER 广播
                    retryAt_ = trayOwner() ? (Clock::now() + std::chrono::milliseconds(kDockRetryMs))
                                           : Clock::time_point{};
                } else {
                    docked_ = true;
                    dockAttempts_ = 0;
                    retryAt_ = Clock::time_point{};
                    // 兼容部分不读 _XEMBED_INFO 的老面板：嵌入后再确保可见
                    XMapWindow(display_, iconWin_);
                    XFlush(display_);
                }
                break;
            default:
                break;
        }
    }

    // ---- 右键菜单（自绘 override-redirect 弹出窗口）----
    double scale() const { return static_cast<double>(dpi_) / 96.0; }

    int rowHeightFor(const el::TrayMenuItem& item) const {
        if (item.separator) return std::max(5, static_cast<int>(std::lround(kMenuSeparatorHeight * scale())));
        return std::max(18, static_cast<int>(std::lround(kMenuRowHeight * scale())));
    }

    PangoFontDescription* makeFontDesc(bool bold) const {
        PangoFontDescription* desc = pango_font_description_new();
        pango_font_description_set_family(desc, "Sans");
        pango_font_description_set_size(desc, static_cast<int>(std::lround(kMenuFontPx * scale() * PANGO_SCALE)));
        if (bold) pango_font_description_set_weight(desc, PANGO_WEIGHT_BOLD);
        return desc;
    }

    PangoLayout* makeLayout(cairo_t* cr, bool bold) const {
        PangoLayout* layout = pango_cairo_create_layout(cr);
        PangoFontDescription* desc = makeFontDesc(bold);
        pango_layout_set_font_description(layout, desc);
        pango_font_description_free(desc);
        return layout;
    }

    void showMenu(int rootX, int rootY) {
        if (menu_.empty()) return;
        hideMenu();
        rows_.clear();
        int width = static_cast<int>(std::lround(kMenuMinWidth * scale()));
        int height = static_cast<int>(std::lround(2 * kMenuPadY * scale()));
        const int padX = static_cast<int>(std::lround(kMenuPadX * scale()));

        // 复用单个 1×1 探测表面测量所有菜单项（含加粗权重），避免逐项分配并防止加粗文本裁切
        cairo_surface_t* probe = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* probeCr = cairo_create(probe);
        PangoLayout* normalLayout = makeLayout(probeCr, false);
        PangoLayout* boldLayout = makeLayout(probeCr, true);

        for (size_t i = 0; i < menu_.size(); ++i) {
            MenuRow row;
            row.y = height;
            row.height = rowHeightFor(menu_[i]);
            row.itemIndex = menu_[i].separator ? -1 : static_cast<int>(i);
            rows_.push_back(row);
            height += row.height;
            if (!menu_[i].separator) {
                PangoLayout* layout = menu_[i].bold ? boldLayout : normalLayout;
                const std::string text = el::detail::wideToUtf8(menu_[i].label);
                pango_layout_set_text(layout, text.c_str(), -1);
                int textW = 0;
                int textH = 0;
                pango_layout_get_pixel_size(layout, &textW, &textH);
                width = std::max(width, textW + 2 * padX);
            }
        }
        g_object_unref(boldLayout);
        g_object_unref(normalLayout);
        cairo_destroy(probeCr);
        cairo_surface_destroy(probe);

        menuW_ = width;
        menuH_ = height;

        if (!menuWin_) {
            XSetWindowAttributes attrs{};
            attrs.override_redirect = True;
            attrs.background_pixel = 0;
            attrs.border_pixel = 0;
            attrs.save_under = True;
            const unsigned long mask = CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWSaveUnder;
            menuWin_ = XCreateWindow(display_, DefaultRootWindow(display_), 0, 0, static_cast<unsigned>(menuW_),
                                     static_cast<unsigned>(menuH_), 0, CopyFromParent, InputOutput, CopyFromParent,
                                     mask, &attrs);
            if (!menuWin_) {
                std::fprintf(stderr, "[plat] xembed tray menu window creation failed\n");
                return;
            }
            XSelectInput(display_, menuWin_,
                         ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask |
                             KeyPressMask | FocusChangeMask);
        }

        // 贴着当前显示器任务栏内侧弹出：多屏环境下按点击所在显示器裁剪
        const MonitorRect mon = monitorBoundsAt(display_, screen_, rootX, rootY);
        int x = rootX - menuW_ / 2;
        int y = rootY - menuH_;
        if (y < mon.y) y = rootY;
        const int maxX = std::max(mon.x, mon.x + mon.w - menuW_);
        const int maxY = std::max(mon.y, mon.y + mon.h - menuH_);
        x = std::clamp(x, mon.x, maxX);
        y = std::clamp(y, mon.y, maxY);

        XMoveResizeWindow(display_, menuWin_, x, y, static_cast<unsigned>(menuW_), static_cast<unsigned>(menuH_));
        XMapRaised(display_, menuWin_);
        menuVisible_ = true;
        XSync(display_, False);
        for (int attempt = 0; attempt < 5; ++attempt) {
            if (!pointerGrabbed_ &&
                XGrabPointer(display_, menuWin_, False,
                             ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
                             0L, 0L, CurrentTime) == GrabSuccess) {
                pointerGrabbed_ = true;
            }
            if (!keyboardGrabbed_ &&
                XGrabKeyboard(display_, menuWin_, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess) {
                keyboardGrabbed_ = true;
            }
            if (pointerGrabbed_ && keyboardGrabbed_) break;
            if (attempt + 1 < 5) {
                timespec ts{ 0, 5000000L };
                nanosleep(&ts, nullptr);
                XSync(display_, False);
            }
        }
        if (!pointerGrabbed_ || !keyboardGrabbed_) {
            // 抓取受阻时切到焦点收口策略，确保 Esc 生效且切换窗口触发 FocusOut 收起菜单
            XSetInputFocus(display_, menuWin_, RevertToPointerRoot, CurrentTime);
        }
        hoverRow_ = -1;
        paintMenu();
        XFlush(display_);
    }

    void hideMenu() {
        if (!menuWin_ || !menuVisible_) return;
        menuVisible_ = false;
        if (pointerGrabbed_) {
            XUngrabPointer(display_, CurrentTime);
            pointerGrabbed_ = false;
        }
        if (keyboardGrabbed_) {
            XUngrabKeyboard(display_, CurrentTime);
            keyboardGrabbed_ = false;
        }
        XUnmapWindow(display_, menuWin_);
        XFlush(display_);
    }

    void paintMenu() {
        if (!menuWin_ || !menuVisible_) return;
        const MenuPalette& pal = darkMenu_ ? kDarkMenu : kLightMenu;
        cairo_surface_t* target =
            cairo_xlib_surface_create(display_, menuWin_, DefaultVisual(display_, screen_), menuW_, menuH_);
        cairo_t* cr = cairo_create(target);
        cairo_set_source_rgb(cr, pal.bg[0], pal.bg[1], pal.bg[2]);
        cairo_paint(cr);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgb(cr, pal.border[0], pal.border[1], pal.border[2]);
        cairo_rectangle(cr, 0.5, 0.5, menuW_ - 1.0, menuH_ - 1.0);
        cairo_stroke(cr);

        const double padX = kMenuPadX * scale();
        for (size_t i = 0; i < rows_.size(); ++i) {
            const MenuRow& row = rows_[i];
            if (row.itemIndex < 0) {
                const double y = std::floor(row.y + row.height * 0.5) + 0.5;
                cairo_set_source_rgb(cr, pal.border[0], pal.border[1], pal.border[2]);
                cairo_move_to(cr, padX, y);
                cairo_line_to(cr, menuW_ - padX, y);
                cairo_stroke(cr);
                continue;
            }
            const el::TrayMenuItem& item = menu_[static_cast<size_t>(row.itemIndex)];
            if (static_cast<int>(i) == hoverRow_ && item.enabled) {
                cairo_set_source_rgb(cr, pal.hover[0], pal.hover[1], pal.hover[2]);
                cairo_rectangle(cr, 1.0, row.y, menuW_ - 2.0, row.height);
                cairo_fill(cr);
            }
            const double* color = item.enabled ? pal.text : pal.textDisabled;
            cairo_set_source_rgb(cr, color[0], color[1], color[2]);
            PangoLayout* layout = makeLayout(cr, item.bold);
            const std::string text = el::detail::wideToUtf8(item.label);
            pango_layout_set_text(layout, text.c_str(), -1);
            int textW = 0;
            int textH = 0;
            pango_layout_get_pixel_size(layout, &textW, &textH);
            cairo_move_to(cr, padX, row.y + (row.height - textH) * 0.5);
            pango_cairo_show_layout(cr, layout);
            g_object_unref(layout);
        }
        cairo_destroy(cr);
        cairo_surface_flush(target);
        cairo_surface_destroy(target);
    }

    int rowAt(int y) const {
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (y >= rows_[i].y && y < rows_[i].y + rows_[i].height) return static_cast<int>(i);
        }
        return -1;
    }

    bool rowSelectable(int row) const {
        if (row < 0 || static_cast<size_t>(row) >= rows_.size()) return false;
        const int idx = rows_[static_cast<size_t>(row)].itemIndex;
        return idx >= 0 && static_cast<size_t>(idx) < menu_.size() && menu_[static_cast<size_t>(idx)].enabled;
    }

    void moveHover(int delta) {
        if (rows_.empty()) return;
        const int count = static_cast<int>(rows_.size());
        int cur = hoverRow_;
        for (int step = 0; step < count; ++step) {
            if (cur < 0) cur = delta > 0 ? 0 : (count - 1);
            else cur = (cur + delta + count) % count;
            if (rowSelectable(cur)) {
                hoverRow_ = cur;
                paintMenu();
                return;
            }
        }
    }

    void activateRow(int row) {
        if (!rowSelectable(row)) return;
        const int idx = rows_[static_cast<size_t>(row)].itemIndex;
        const int command = menu_[static_cast<size_t>(idx)].command;
        auto* cb = onCommand_;
        void* user = user_;
        hideMenu();
        if (cb) cb(user, command);
    }

    void handleMenuEvent(const XEvent& ev) {
        switch (ev.type) {
            case Expose:
                if (ev.xexpose.count == 0) paintMenu();
                break;
            case MotionNotify: {
                const bool inside = ev.xmotion.x >= 0 && ev.xmotion.x < menuW_ && ev.xmotion.y >= 0 &&
                                    ev.xmotion.y < menuH_;
                const int row = inside ? rowAt(ev.xmotion.y) : -1;
                if (row != hoverRow_) {
                    hoverRow_ = row;
                    paintMenu();
                }
                break;
            }
            case LeaveNotify:
                if (hoverRow_ != -1) {
                    hoverRow_ = -1;
                    paintMenu();
                }
                break;
            case FocusOut:
                if (!pointerGrabbed_) hideMenu();
                break;
            case ButtonPress:
                // 抓取指针后窗口外的点击也会送到这里：直接收起菜单
                if (ev.xbutton.x < 0 || ev.xbutton.y < 0 || ev.xbutton.x >= menuW_ || ev.xbutton.y >= menuH_) {
                    hideMenu();
                }
                break;
            case ButtonRelease: {
                const bool inside = ev.xbutton.x >= 0 && ev.xbutton.x < menuW_ && ev.xbutton.y >= 0 &&
                                    ev.xbutton.y < menuH_;
                if (!inside) {
                    hideMenu();
                    return;
                }
                const int row = rowAt(ev.xbutton.y);
                // 点击分隔线或禁用项不关闭菜单，仅对可用项触发命令并收起
                if (rowSelectable(row)) activateRow(row);
                break;
            }
            case KeyPress: {
                const KeySym sym = XLookupKeysym(const_cast<XKeyEvent*>(&ev.xkey), 0);
                if (sym == XK_Escape) {
                    hideMenu();
                } else if (sym == XK_Down) {
                    moveHover(+1);
                } else if (sym == XK_Up) {
                    moveHover(-1);
                } else if (sym == XK_Return || sym == XK_KP_Enter || sym == XK_space) {
                    if (rowSelectable(hoverRow_)) activateRow(hoverRow_);
                }
                break;
            }
            default:
                break;
        }
    }

    TrayLoopHost* host_ = nullptr;
    Display* display_ = nullptr;
    int screen_ = 0;
    const X11Atoms* atoms_ = nullptr;
    float dpi_ = 96.f;
    void* user_ = nullptr;
    void (*onCommand_)(void*, int) = nullptr;
    void (*onActivate_)(void*) = nullptr;
    std::wstring tooltip_;
    std::vector<el::TrayMenuItem> menu_;
    bool darkMenu_ = false;
    TrayIconImage baseIcon_;
    std::optional<el::Color> badgeDot_;
    TrayIconImage icon_;

    Atom selection_ = 0;
    ::Window iconWin_ = 0;
    ::Window menuWin_ = 0;
    Visual* visual_ = nullptr;
    Colormap colormap_ = 0;
    int depth_ = 24;
    int iconW_ = kIconFallbackSize;
    int iconH_ = kIconFallbackSize;
    unsigned int pressedButton_ = 0;
    cairo_surface_t* iconSurface_ = nullptr;

    std::vector<MenuRow> rows_;
    int menuW_ = 0;
    int menuH_ = 0;
    int hoverRow_ = -1;
    bool menuVisible_ = false;
    bool pointerGrabbed_ = false;
    bool keyboardGrabbed_ = false;

    bool docked_ = false;
    bool initialized_ = false;
    int dockAttempts_ = 0;
    Clock::time_point retryAt_{};
};

}  // namespace

el::Tray* createXEmbedTrayLinux(const el::TrayConfig& cfg, TrayLoopHost* host) {
    if (!host) return nullptr;
    const TrayEnv env = host->trayEnv();
    if (!env.display || !env.atoms) return nullptr;
    auto* tray = new XEmbedTray(cfg, host, env);
    if (!tray->init()) {
        delete tray;
        return nullptr;
    }
    return tray;
}

}  // namespace elx
