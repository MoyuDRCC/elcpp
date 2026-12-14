// 浮层共用件：表面与箭头、无障碍关闭按钮、焦点守卫、生命周期钩子、悬停可暂停倒计时与受控开合（08 §5.4、17 §11）。
#pragma once

#include "el/core/animation.h"
#include "el/core/composer.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "shadow.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace el::ui::detail {

// ---------------- 关闭按钮 ----------------
// 28×28 居中命中，14px 图标；支持鼠标点击、键盘 Enter/Space 触发与无障碍 Role::Button
struct CloseVisual : VisualBase {
    float boxSize = 28.f;
    float iconSize = 14.f;
    TokenId icon = Tk::kIconClose;
    std::wstring iconName;   // 非空时优先于 icon token
};

inline Size measureClose(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CloseVisual*>(raw);
    return { v.boxSize, v.boxSize };
}

inline void drawClose(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CloseVisual*>(raw);
    const float h = v.hoverT;
    const float a = v.activeT;
    if (h > 0.01f || a > 0.01f) {
        const Color hoverBg = Tok::color(Tk::kColorBgHover);
        const Color activeBg = Tok::color(Tk::kColorBgActive);
        const Color bg = hoverBg.mix(activeBg, a).scaleAlpha(std::max(h, a));
        c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusSm), bg);
    }
    const float inset = (v.bounds.w - v.iconSize) * 0.5f;
    const wchar_t* name = !v.iconName.empty() ? v.iconName.c_str() : Tok::text(v.icon).c_str();
    SvgRef icon{ name };
    const Color fg = Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), std::max(h, a));
    if (a > 0.01f) c.pushTransform(Mat3x2::scaleAbout(1.f - 0.08f * a, 1.f - 0.08f * a, v.bounds.center()));
    c.drawSvg(icon, v.bounds.inset(std::max(0.f, inset)), fg);
    if (a > 0.01f) c.popTransform();
}

inline void closeIcon(std::function<void()> onClick, TokenId icon = Tk::kIconClose,
                      std::wstring_view iconName = {}) {
    auto visual = std::make_shared<CloseVisual>();
    visual->icon = icon;
    visual->iconName = std::wstring(iconName);

    Semantics sem;
    sem.role = Role::Button;
    sem.label = locale().close;
    sem.focusable = true;

    EmitSpec spec;
    spec.kind = ComponentKind::None;
    spec.visual = visual;
    spec.measure = measureClose;
    spec.draw = drawClose;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.focusable = true;
    spec.semantics = &sem;
    spec.onEvent = makeActivatableHandler(std::move(onClick));
    Emit(spec, Modifier{}.cursorShape(CursorShape::Hand));
}

// ---------------- 浮层表面 ----------------
// 小三角箭头：从浮层边缘伸出指向锚点，越界翻转后依然朝向触发器
struct ArrowSpec {
    bool visible = false;
    float length = 9.f;   // 底边宽
    float depth = 5.f;    // 伸出高度
    Point toward{};       // 锚点中心（窗口坐标）
};

inline void drawArrow(Canvas& c, const Rect& b, float radius, const Color& fill, const Color& border,
                      const ArrowSpec& a) {
    if (!a.visible || b.w <= 0.f || b.h <= 0.f) return;
    const float half = a.length * 0.5f;
    // 面板相对锚点的方位决定箭头贴哪条边；沿边位置夹在圆角以内，窄面板退化到居中
    const auto along = [](float v, float lo, float hi) {
        return hi < lo ? (lo + hi) * 0.5f : std::clamp(v, lo, hi);
    };

    Point left, right, tip, seamL, seamR;
    if (a.toward.y >= b.bottom()) {   // 面板在锚点上方：箭头朝下
        const float x = along(a.toward.x, b.x + radius + half, b.right() - radius - half);
        left = { x - half, b.bottom() - 0.5f };
        right = { x + half, b.bottom() - 0.5f };
        seamL = { x - half + 0.5f, b.bottom() - 2.f };
        seamR = { x + half - 0.5f, b.bottom() - 2.f };
        tip = { x, b.bottom() + a.depth };
    } else if (a.toward.y <= b.y) {   // 面板在锚点下方：箭头朝上
        const float x = along(a.toward.x, b.x + radius + half, b.right() - radius - half);
        left = { x - half, b.y + 0.5f };
        right = { x + half, b.y + 0.5f };
        seamL = { x - half + 0.5f, b.y + 2.f };
        seamR = { x + half - 0.5f, b.y + 2.f };
        tip = { x, b.y - a.depth };
    } else if (a.toward.x <= b.x) {   // 面板在锚点右侧：箭头朝左
        const float y = along(a.toward.y, b.y + radius + half, b.bottom() - radius - half);
        left = { b.x + 0.5f, y - half };
        right = { b.x + 0.5f, y + half };
        seamL = { b.x + 2.f, y - half + 0.5f };
        seamR = { b.x + 2.f, y + half - 0.5f };
        tip = { b.x - a.depth, y };
    } else {                          // 面板在锚点左侧：箭头朝右
        const float y = along(a.toward.y, b.y + radius + half, b.bottom() - radius - half);
        left = { b.right() - 0.5f, y - half };
        right = { b.right() - 0.5f, y + half };
        seamL = { b.right() - 2.f, y - half + 0.5f };
        seamR = { b.right() - 2.f, y + half - 0.5f };
        tip = { b.right() + a.depth, y };
    }

    // 箭头填充略微伸入面板内侧 1.5px，彻底抹平主体 1px 描边在箭头底边的穿线缝隙
    Path tri;
    tri.moveTo(seamL.x, seamL.y)
        .lineTo(left.x, left.y)
        .lineTo(tip.x, tip.y)
        .lineTo(right.x, right.y)
        .lineTo(seamR.x, seamR.y)
        .close();
    c.fillPath(tri, fill);
    if (border.a() > 0) {
        // 只描外侧两条斜边，底边与面板完全无缝融合
        Path edge;
        edge.moveTo(left.x, left.y).lineTo(tip.x, tip.y).lineTo(right.x, right.y);
        c.strokePath(edge, border, Tok::number(Tk::kBorderWidth));
    }
}

// 浮层底色：暗色下把卡片底色抬一档，与页面拉出层次（半透明悬停 Token 先合成至实底再混色）
inline Color elevatedSurfaceColor() {
    const bool dark = Theme::current().dark();
    const Color card = Tok::color(Tk::kColorBgCard);
    return dark ? card.mix(Tok::color(Tk::kColorBgHover).compositeOver(card), 0.35f) : card;
}

// Dialog / Drawer / Popover / Tooltip 共用的浮层表面：柔和阴影 + 底色/毛玻璃 + 描边 + 可选箭头
struct SurfaceVisual : VisualBase {
    float radius = 8.f;
    Color bg;
    Color border;
    const ShadowStyle* shadow = &kFloatingShadow;
    bool rim = true;   // 暗色模式顶部 1px 内高光
    bool backdropBlur = false;
    float blurSigma = 16.f;
    float saturate = 1.5f;
    ArrowSpec arrow{};
};

inline void drawSurface(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SurfaceVisual*>(raw);
    const bool dark = Theme::current().dark();
    if (v.shadow) drawSoftShadow(c, v.bounds, v.radius, dark, *v.shadow);
    if (v.backdropBlur && v.blurSigma > 0.5f) {
        c.fillBackdropBlur(v.bounds, v.radius, v.blurSigma, v.saturate, v.bg);
    } else {
        c.fillRoundRect(v.bounds, v.radius, v.bg);
    }
    if (v.border.a() > 0) c.strokeRoundRect(v.bounds, v.radius, v.border, Tok::number(Tk::kBorderWidth));
    ArrowSpec arrow = v.arrow;
    if (arrow.visible && (v.anchor.w > 0.f || v.anchor.h > 0.f)) {
        arrow.toward = v.anchor.center();
    }
    drawArrow(c, v.bounds, v.radius, v.bg, v.border, arrow);
    if (v.rim) drawTopHighlightRim(c, v.bounds, v.radius, dark, 0.08f);
}

// 按主题菜单毛玻璃令牌配置浮层表面（ContextMenu / Dropdown / Popover / Mention 共享）
inline void configureMenuSurface(SurfaceVisual& sv, float radius) {
    const bool dark = Theme::current().dark();
    const TokenId surfaceTok = Theme::current().find("menu.surface.fill");
    const TokenId blurTok = Theme::current().find("menu.backdrop.blur");
    sv.radius = radius;
    sv.bg = (surfaceTok != kInvalidToken) ? Tok::color(surfaceTok) : elevatedSurfaceColor();
    sv.border = dark ? Color(0xFFFFFFFFu).withAlpha(0.06f) : Color(0xFF000000u).withAlpha(0.04f);
    sv.shadow = &kFloatingShadow;
    sv.rim = true;
    const float blurSigma = (blurTok != kInvalidToken) ? Tok::number(blurTok) : 0.f;
    sv.backdropBlur = blurSigma > 0.5f;
    sv.blurSigma = blurSigma;
    sv.saturate = 1.5f;
}

// ContextMenu / Dropdown 共享的浮层菜单表面（统一复用 drawSurface 与毛玻璃令牌）
inline void drawMenuSurface(Canvas& c, const Rect& bounds, float radius) {
    SurfaceVisual sv;
    sv.bounds = bounds;
    configureMenuSurface(sv, radius);
    drawSurface(&sv, c);
}

// 遮罩层：只画一层半透明遮罩，透明度跟随开合过渡
struct DialogVisual : VisualBase {
    bool modal = false;
    float opacity = 1.f;
};

inline void drawDialogMask(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const DialogVisual*>(raw);
    if (!v.modal || v.opacity <= 0.f) return;
    const Color mask = Tok::color(Tk::kColorMask);
    c.fillRect(v.bounds, mask.withAlpha(mask.a() / 255.f * v.opacity));
}

// 透明拦截层：供尚未迁移到 dismissOnOutsideClick 的下拉类组件继续使用
inline void emitDismissScrim(ComponentKind kind, std::function<void()> onDismiss) {
    const Size win = currentWindow()->size();
    EmitSpec spec;
    spec.kind = kind;
    spec.onEvent = makeClickHandler(std::move(onDismiss));
    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZDropdown) - 1;  // 压在本体之下，只拦截不遮挡
    os.placement = Placement::Center;
    os.modal = false;
    os.margin = 0.f;
    EmitOverlay(os, spec, Modifier{}.fixedWidth(win.w).fixedHeight(win.h), {});
}

// ---------------- 生命周期与焦点守卫 ----------------
// 统一浮层进出场微动效：基于绘制期 opacity + scale + translate（零布局重算）
inline void applyOverlayMotion(Modifier& m, float progress, float slideY = -5.f, float minScale = 0.97f) {
    const float p = std::clamp(progress, 0.f, 1.f);
    if (p < 0.999f) {
        m.opacity(p);
        m.translate(0.f, slideY * (1.f - p));
        m.scale(minScale + (1.f - minScale) * p);
    }
}

// 弹层生命周期派发（onOpen / onOpened / onClosed）：全部在帧首 postDelayed 回调，不在组合期直接重入
struct OverlayLifecycleState {
    bool wasMounted = false;
    bool openedFired = false;
};

inline void useOverlayLifecycle(const PresenceState& ps, const std::function<void()>& onOpen,
                                const std::function<void()>& onOpened, const std::function<void()>& onClosed) {
    auto st = UseState<OverlayLifecycleState>(OverlayLifecycleState{});
    OverlayLifecycleState& s = st.mutate();
    if (ps.mounted && !s.wasMounted) {
        s.wasMounted = true;
        s.openedFired = false;
        if (onOpen) {
            auto cb = onOpen;
            postDelayed(0.0, [cb] { cb(); });
        }
    }
    if (ps.mounted && !ps.entering && !ps.exiting && !s.openedFired) {
        s.openedFired = true;
        if (onOpened) {
            auto cb = onOpened;
            postDelayed(0.0, [cb] { cb(); });
        }
    }
    if (!ps.mounted && s.wasMounted) {
        s.wasMounted = false;
        s.openedFired = false;
        if (onClosed) {
            auto cb = onClosed;
            postDelayed(0.0, [cb] { cb(); });
        }
    }
}

// 模态弹层焦点守卫：打开时记住之前聚焦节点并把焦点送入弹层首控件，关闭卸载后归还焦点
struct OverlayFocusGuardState {
    bool active = false;
    uint32_t prevFocusId = 0;
    bool pendingAutoFocus = false;
};

inline State<OverlayFocusGuardState> useOverlayFocusGuardState() {
    return UseState<OverlayFocusGuardState>(OverlayFocusGuardState{});
}

inline void syncOverlayFocusGuard(State<OverlayFocusGuardState> st, bool active, bool autoFocus,
                                  NodeRef container = {}) {
    OverlayFocusGuardState& s = st.mutate();
    if (active && !s.active) {
        s.active = true;
        s.prevFocusId = focusedNodeId();
        s.pendingAutoFocus = autoFocus;
    } else if (!active && s.active) {
        const uint32_t restoreId = s.prevFocusId;
        s.active = false;
        s.prevFocusId = 0;
        s.pendingAutoFocus = false;
        if (restoreId != 0) {
            postDelayed(0.0, [restoreId] { requestFocusById(restoreId, false); });
        }
    }
    if (s.active && s.pendingAutoFocus && container.valid()) {
        s.pendingAutoFocus = false;
        postDelayed(0.0, [container] {
            if (!focusFirstIn(container, false)) requestFocus(container, false);
        });
    }
}

// ---------------- 可暂停自动关闭计时器（Message / Notification 共用） ----------------
struct AutoCloseState {
    bool active = false;
    bool hovered = false;
    bool running = false;
    uint64_t identity = 0;
    uint64_t token = 0;
    int durationMs = 0;
    double elapsedMs = 0.0;
    double resumedAtMs = 0.0;
    std::function<void()> onExpire;
};

// 轻量 FNV-1a 哈希：组合内容 / 类型 / 时长，复用更新时可感知内容变化并重置倒计时
inline uint64_t hashAutoCloseIdentity(int type, int durationMs, std::wstring_view a, std::wstring_view b = {}) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&h](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(static_cast<uint64_t>(type) + 1ull);
    mix(static_cast<uint64_t>(durationMs) + 1ull);
    for (wchar_t ch : a) mix(static_cast<uint64_t>(ch));
    mix(0xFFu);
    for (wchar_t ch : b) mix(static_cast<uint64_t>(ch));
    return h == 0 ? 1ull : h;
}

inline void scheduleAutoClose(State<AutoCloseState> st, std::function<void()> onExpire) {
    AutoCloseState& s = st.mutate();
    if (onExpire) s.onExpire = std::move(onExpire);
    if (!s.active || s.durationMs <= 0 || s.hovered || !s.onExpire) return;
    const double remainMs = std::max(0.0, static_cast<double>(s.durationMs) - s.elapsedMs);
    const uint64_t token = ++s.token;
    s.running = true;
    s.resumedAtMs = animationNowMs();
    postDelayed(remainMs / 1000.0, [st, token] {
        if (!st.valid()) return;
        AutoCloseState& cur = st.mutate();
        if (!cur.active || !cur.running || cur.token != token) return;
        cur.running = false;
        cur.elapsedMs = static_cast<double>(cur.durationMs);
        std::function<void()> cb = cur.onExpire;
        if (cb) cb();
    });
}

inline void syncAutoClose(State<AutoCloseState> st, bool open, int durationMs, uint64_t identity,
                          const std::function<void()>& onExpire) {
    AutoCloseState& s = st.mutate();
    if (!open) {
        if (s.active || s.running || s.durationMs != 0) {
            s.active = false;
            s.hovered = false;
            s.running = false;
            s.identity = 0;
            s.durationMs = 0;
            s.elapsedMs = 0.0;
            s.resumedAtMs = 0.0;
            s.onExpire = {};
            ++s.token;
        }
        return;
    }
    s.onExpire = onExpire;
    if (!s.active || s.identity != identity || s.durationMs != durationMs) {
        s.active = true;
        s.identity = identity;
        s.durationMs = durationMs;
        s.elapsedMs = 0.0;
        s.resumedAtMs = animationNowMs();
        s.running = false;
        ++s.token;
        if (durationMs > 0 && !s.hovered && s.onExpire) {
            scheduleAutoClose(st, s.onExpire);
        }
    }
}

inline void pauseAutoClose(State<AutoCloseState> st) {
    if (!st.valid()) return;
    AutoCloseState& s = st.mutate();
    if (!s.active || s.hovered) return;
    s.hovered = true;
    if (s.running) {
        s.elapsedMs = std::min(static_cast<double>(s.durationMs),
                               s.elapsedMs + std::max(0.0, animationNowMs() - s.resumedAtMs));
        s.running = false;
        ++s.token;
    }
    requestRedraw();
}

inline void resumeAutoClose(State<AutoCloseState> st, std::function<void()> onExpire) {
    if (!st.valid()) return;
    AutoCloseState& s = st.mutate();
    if (!s.active || !s.hovered) return;
    s.hovered = false;
    if (s.durationMs > 0 && onExpire) {
        scheduleAutoClose(st, std::move(onExpire));
    }
    requestRedraw();
}

inline float autoCloseRemaining(const AutoCloseState& s) {
    if (!s.active || s.durationMs <= 0) return 0.f;
    const double spent = s.elapsedMs + (s.running ? std::max(0.0, animationNowMs() - s.resumedAtMs) : 0.0);
    return std::clamp(1.f - static_cast<float>(spent / static_cast<double>(s.durationMs)), 0.f, 1.f);
}

// ---------------- 受控开合（Tooltip / Popover） ----------------
// 内部态：非受控时的开合值；pending 表示已有延时任务在排队，token 让过期的排队作废
struct PopupState {
    bool open = false;
    bool pending = false;
    bool isControlled = false;
    bool controlledOpen = false;
    uint32_t token = 0;
    bool readySent = false;      // hide 句柄是否已交付
    bool anchorHovered = false;  // 指针是否仍停留在锚点内（含 disabled 期间）
    bool prevDisabled = false;   // 上一帧禁用态，用于检测 true -> false 边沿恢复
    uint64_t ownerId = 0;        // 分组悬浮卡唯一属主标识
};

// 一次开合的全部外部依赖：受控标志（每帧同步进 Slot，绝不留裸指针悬垂）+ 四个事件回调
struct PopupHooks {
    bool isControlled = false;
    std::function<void(bool)> onChange;
    std::function<bool()> beforeShow;
    std::function<void()> onShow;
    std::function<void()> onHide;
    State<PopupState> st;
};

// 将受控开合状态按值同步到 PopupState，避免在异步事件闭包中保留裸指针
inline PopupHooks bindPopupHooks(const State<PopupState>& st, const bool* controlledOpen) {
    PopupHooks hooks;
    hooks.st = st;
    hooks.isControlled = controlledOpen != nullptr;
    if (hooks.isControlled) {
        PopupState s = st.peek();
        if (!s.isControlled || s.controlledOpen != *controlledOpen) {
            s.isControlled = true;
            s.controlledOpen = *controlledOpen;
            st.mutate() = s;
        }
    } else if (st.peek().isControlled) {
        st.mutate().isControlled = false;
    }
    return hooks;
}

// 生效的开合值：受控时读取同步自 props.open 的槽值；事件回调内请用 popupOpenPeek 避免反向登记依赖
inline bool popupOpen(const PopupHooks& h) {
    const PopupState s = h.st.get();
    return h.isControlled ? s.controlledOpen : s.open;
}
inline bool popupOpenPeek(const PopupHooks& h) {
    if (!h.st.valid()) return false;
    const PopupState s = h.st.peek();
    return h.isControlled ? s.controlledOpen : s.open;
}

// 撤销排队中的切换（指针回到触发器 / 进入面板）
inline void cancelPopup(const State<PopupState>& st) {
    if (!st.valid()) return;
    PopupState s = st.peek();
    if (!s.pending) return;
    s.pending = false;
    ++s.token;
    st.mutate() = s;
}

// 切换开合：受控时只回调，非受控时写内部态；onBeforeShow 可否决本次打开
inline void setPopupOpen(const PopupHooks& h, bool next) {
    if (!h.st.valid()) return;
    PopupState s = h.st.peek();
    const bool cur = h.isControlled ? s.controlledOpen : s.open;
    if (cur == next) return;
    if (next && h.beforeShow && !h.beforeShow()) return;
    if (!h.isControlled) {
        s.open = next;
        h.st.set(std::move(s));
    }
    if (h.onChange) h.onChange(next);
    if (next && h.onShow) h.onShow();
    if (!next && h.onHide) h.onHide();
}

// 延时切换；seconds <= 0 立即生效
inline void switchPopup(const PopupHooks& h, bool next, double seconds) {
    if (!h.st.valid()) return;
    if (seconds <= 0.0) {
        cancelPopup(h.st);
        setPopupOpen(h, next);
        return;
    }
    PopupState s = h.st.peek();
    s.pending = true;
    const uint32_t token = ++s.token;
    h.st.mutate() = s;
    postDelayed(seconds, [h, token, next] {
        if (!h.st.valid()) return;
        PopupState cur = h.st.peek();
        if (cur.token != token) return;
        cur.pending = false;
        h.st.set(cur);
        setPopupOpen(h, next);
    });
}

// 呼出：已显示则撤销排队中的收起；已在排队则保持原计时
inline void requestPopupShow(const PopupHooks& h, double seconds) {
    if (!h.st.valid()) return;
    if (popupOpenPeek(h)) {
        cancelPopup(h.st);
        return;
    }
    if (h.st.peek().pending) return;
    switchPopup(h, true, seconds);
}

// 收起：尚未显示则直接撤销排队中的呼出
inline void requestPopupHide(const PopupHooks& h, double seconds) {
    if (!popupOpenPeek(h)) {
        cancelPopup(h.st);
        return;
    }
    switchPopup(h, false, seconds);
}

// 组合期安全异步呼出：即使 seconds <= 0 也经 postDelayed(0.0) 提交，避免组合阶段同步触发状态写重入
inline void schedulePopupShowAsync(const PopupHooks& h, double seconds) {
    if (!h.st.valid() || popupOpenPeek(h)) return;
    PopupState s = h.st.peek();
    if (s.pending) return;
    s.pending = true;
    const uint32_t token = ++s.token;
    h.st.mutate() = s;
    postDelayed(std::max(0.0, seconds), [h, token] {
        if (!h.st.valid()) return;
        PopupState cur = h.st.peek();
        if (cur.token != token) return;
        cur.pending = false;
        h.st.set(cur);
        setPopupOpen(h, true);
    });
}

// 指针 / 焦点进出 → 延时开合；仅监听明确 Enter/Leave 避免非对称 PointerMove 撤销关闭；不消费事件，子节点照常工作
inline EventFn makePopupHandler(const PopupHooks& h, double showAfter, double hideAfter,
                                bool hoverToo, bool focusToo,
                                std::function<void(bool)> onHoverChange = {}) {
    return [h, showAfter, hideAfter, hoverToo, focusToo, onHoverChange = std::move(onHoverChange)](Event& e) -> bool {
        switch (e.type) {
            case EventType::PointerEnter:
                if (hoverToo) {
                    if (onHoverChange) onHoverChange(true);
                    requestPopupShow(h, showAfter);
                }
                break;
            case EventType::PointerLeave:
                if (hoverToo) {
                    if (onHoverChange) onHoverChange(false);
                    requestPopupHide(h, hideAfter);
                }
                break;
            case EventType::FocusIn:
                if (focusToo) requestPopupShow(h, showAfter);
                break;
            case EventType::FocusOut:
                if (focusToo) requestPopupHide(h, hideAfter);
                break;
            default: break;
        }
        return false;
    };
}

}  // namespace el::ui::detail
