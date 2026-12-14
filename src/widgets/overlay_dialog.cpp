// 对话框与抽屉：遮罩、焦点陷阱与自动聚焦/归还、四向可缩放、开关过渡与生命周期回调（08 §5.4、17 §11）。
#include "el/widgets/overlay.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <utility>

#include "overlay_common.h"

namespace el::ui {
namespace {

// ---- Dialog 拖动 ----
// 按下时记下指针位置与当时的偏移；Move 期间按窗口边界（考虑 alignCenter / top / overflow）钳制，Up 结束手势
struct DialogDrag {
    bool active = false;
    Point start;
    Point origin;
};

// 进场从上方 14px 轻浮落位 + 微缩放淡入（纯绘制期变换，不触发布局）
constexpr float kDialogRise = 14.f;
constexpr float kDialogOverflowKeep = 48.f;

Point clampDialogOffset(Point offset, const Size& win, const Size& boxSize, bool alignCenter, float top,
                        bool overflow) {
    if (boxSize.w <= 0.f || boxSize.h <= 0.f) return offset;
    const float x0 = (win.w - boxSize.w) * 0.5f;
    const float y0 = alignCenter ? (win.h - boxSize.h) * 0.5f : top;

    float minX = 0.f, maxX = 0.f, minY = 0.f, maxY = 0.f;
    if (overflow) {
        const float keepX = std::min(kDialogOverflowKeep, boxSize.w * 0.5f);
        const float keepY = std::min(kDialogOverflowKeep, boxSize.h * 0.5f);
        minX = keepX - boxSize.w - x0;
        maxX = win.w - keepX - x0;
        // 顶部仍不允许拖出窗口上沿，确保标题栏始终可抓回
        minY = -std::max(0.f, y0);
        maxY = win.h - keepY - y0;
    } else {
        minX = -std::max(0.f, x0);
        maxX = std::max(0.f, win.w - boxSize.w - x0);
        minY = -std::max(0.f, y0);
        maxY = std::max(0.f, win.h - boxSize.h - y0);
    }
    if (maxX < minX) maxX = minX;
    if (maxY < minY) maxY = minY;
    return Point{ std::clamp(offset.x, minX, maxX), std::clamp(offset.y, minY, maxY) };
}

// ---- Drawer 缩放 ----
constexpr float kDrawerMinWidth = 220.f;
constexpr float kDrawerMinHeight = 160.f;
constexpr float kDrawerEdgeGap = 40.f;
constexpr float kDrawerGrip = 6.f;

// 按下时记下指针轴坐标与当时的尺寸
struct DrawerDrag {
    bool active = false;
    float start = 0.f;
    float base = 0.f;
};

// 缩放条：6px 命中带，悬停时贴着抽屉内边缘画一条主色细线（支持水平/竖直四向）
struct GripVisual : VisualBase {
    Color line;
    bool horiz = true;       // true: 左右抽屉（竖条）；false: 上下抽屉（横条）
    bool alignNear = false;  // true: 细线贴近远端（右抽屉贴右缘 / 底抽屉贴底缘）
};

// 抽屉表面：柔和阴影 + 扁平底色 + 仅在内边缘绘制 1px 分隔线（避免贴窗三边出现多余描边）
struct DrawerSurfaceVisual : VisualBase {
    Color bg;
    Color border;
    DrawerDirection direction = DrawerDirection::Right;
};

void drawDrawerSurface(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const DrawerSurfaceVisual*>(raw);
    const bool dark = Theme::current().dark();
    detail::drawSoftShadow(c, v.bounds, 0.f, dark, detail::kModalShadow);
    c.fillRect(v.bounds, v.bg);
    const float bw = Tok::number(Tk::kBorderWidth);
    switch (v.direction) {
        case DrawerDirection::Right:
            c.fillRect(Rect{ v.bounds.x, v.bounds.y, bw, v.bounds.h }, v.border);
            break;
        case DrawerDirection::Left:
            c.fillRect(Rect{ v.bounds.right() - bw, v.bounds.y, bw, v.bounds.h }, v.border);
            break;
        case DrawerDirection::Bottom:
            c.fillRect(Rect{ v.bounds.x, v.bounds.y, v.bounds.w, bw }, v.border);
            break;
        case DrawerDirection::Top:
            c.fillRect(Rect{ v.bounds.x, v.bounds.bottom() - bw, v.bounds.w, bw }, v.border);
            break;
    }
}

void drawGrip(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const GripVisual*>(raw);
    const float t = std::max(v.hoverT, v.activeT);
    if (t <= 0.01f) return;
    const float thick = 2.f;
    const Color col = v.line.withAlpha(t * (static_cast<float>(v.line.a()) / 255.f));
    if (v.horiz) {
        const float x = v.alignNear ? v.bounds.right() - thick : v.bounds.x;
        c.fillRoundRect(Rect{ x, v.bounds.y, thick, v.bounds.h }, thick * 0.5f, col);
    } else {
        const float y = v.alignNear ? v.bounds.bottom() - thick : v.bounds.y;
        c.fillRoundRect(Rect{ v.bounds.x, y, v.bounds.w, thick }, thick * 0.5f, col);
    }
}

}  // namespace

void Dialog(const DialogProps& props, Slot content, bool open) {
    Dialog(props, std::move(content), open, {});
}

void Dialog(const DialogProps& props, Slot content, bool open, Slot footer) {
    // 偏移、手势基线、正文限高测量、焦点守卫与开合存在态无条件占位（12 §1）
    auto offsetState = UseState<Point>(Point{});
    auto dragState = UseState<DialogDrag>(DialogDrag{});
    auto lastBoxSize = UseState<Size>(Size{});
    auto bodyRefState = UseState<NodeRef>(NodeRef{});
    auto capBodyScrollState = UseState<bool>(false);
    auto focusGuard = detail::useOverlayFocusGuardState();

    PresenceSpec pspec;
    pspec.enterMs = static_cast<int>(Tok::number(Tk::kMotionSlow));
    pspec.exitMs = static_cast<int>(Tok::number(Tk::kMotionFast));
    pspec.enterCurve = Easing::EmphasizedDecel;
    pspec.exitCurve = Easing::EmphasizedAccel;
    pspec.useSpringEnter = !props.fullscreen;
    pspec.enterSpring = SpringSpec::gentle();
    pspec.openDelaySec = std::max(0, props.openDelay) / 1000.0;
    pspec.closeDelaySec = std::max(0, props.closeDelay) / 1000.0;
    pspec.animate = true;
    const PresenceState ps = UsePresence(open, pspec);
    detail::useOverlayLifecycle(ps, props.onOpen, props.onOpened, props.onClosed);

    if (!ps.mounted) {
        detail::syncOverlayFocusGuard(focusGuard, false, false);
        offsetState.mutate() = Point{};       // 关掉即复位，下次打开回到居中位置
        dragState.mutate() = DialogDrag{};
        lastBoxSize.mutate() = Size{};
        bodyRefState.mutate() = NodeRef{};
        capBodyScrollState.mutate() = false;
        return;
    }
    const float progress = ps.progress;
    const float opacity = ps.opacity;
    const bool interactive = !ps.exiting;

    const Size win = currentWindow()->size();
    const bool full = props.fullscreen;
    // 子节点都按 width 排布，本体再被窗口钳制就会横向溢出：这里先把宽度收进窗口
    const float width = full ? win.w
                             : std::min(props.width > 0.f ? props.width : Tok::number(Tk::kDialogWidth),
                                        std::max(240.f, win.w - 40.f));
    const float pad = Tok::number(Tk::kDialogPadding);
    const float titleH = Tok::number(Tk::kDialogTitleHeight);

    // 关闭的唯一出口：关闭按钮、Esc、点遮罩都先过 beforeClose
    const std::function<void()> onClose = props.onClose;
    const std::function<bool()> beforeClose = props.beforeClose;
    const std::function<void()> close = [onClose, beforeClose] {
        if (beforeClose && !beforeClose()) return;
        if (onClose) onClose();
    };
    const bool closable = onClose || beforeClose;
    const bool clickModal = props.closeOnClickModal && closable;

    // 标题区拖动：偏移量存 State<Point>，Move 时按 alignCenter / top / overflow 精确钳制
    std::shared_ptr<NodeRef> boxRef;
    EventFn dragHandler;
    if (props.draggable && !full) {
        boxRef = std::make_shared<NodeRef>();
        const bool alignCenter = props.alignCenter;
        const float top = props.top;
        const bool overflow = props.overflow;
        dragHandler = [offsetState, dragState, lastBoxSize, boxRef, alignCenter, top, overflow](Event& e) -> bool {
            switch (e.type) {
                case EventType::PointerDown:
                    if (e.button != 0) return false;
                    dragState.mutate() = DialogDrag{ true, e.windowPos, offsetState.peek() };
                    e.stop();
                    return true;
                case EventType::PointerMove: {
                    const DialogDrag drag = dragState.peek();
                    if (!drag.active) return false;
                    Rect boxRect;
                    if (!nodeRect(*boxRef, &boxRect)) return false;
                    lastBoxSize.mutate() = Size{ boxRect.w, boxRect.h };
                    const Size window = currentWindow()->size();
                    const Point raw{ drag.origin.x + (e.windowPos.x - drag.start.x),
                                     drag.origin.y + (e.windowPos.y - drag.start.y) };
                    offsetState.set(clampDialogOffset(raw, window, Size{ boxRect.w, boxRect.h }, alignCenter, top,
                                                      overflow));
                    e.stop();
                    return true;
                }
                case EventType::PointerUp: {
                    DialogDrag drag = dragState.peek();
                    if (!drag.active) return false;
                    drag.active = false;
                    dragState.mutate() = drag;
                    e.stop();
                    return true;
                }
                default: return false;
            }
        };
    }

    // 窗口缩放时重新钳制既有拖动偏移，防止弹层半截滞留视口外
    Point drag = offsetState.get();
    if (!full && (drag.x != 0.f || drag.y != 0.f)) {
        const Size prevBox = lastBoxSize.peek();
        if (prevBox.w > 0.f && prevBox.h > 0.f) {
            const Point clamped = clampDialogOffset(drag, win, prevBox, props.alignCenter, props.top, props.overflow);
            if (clamped.x != drag.x || clamped.y != drag.y) {
                drag = clamped;
                offsetState.mutate() = clamped;
            }
        }
    }

    // 非全屏正文限高：始终套一层 Scroll 保持树拓扑稳定（避免切换容器重置子组件状态），
    // 短内容时无高度约束按自然高展开，超出视口余量时自动封顶并启用内部滚动
    float maxBodyH = 0.f;
    if (!full) {
        if (props.maxBodyHeight > 0.f) {
            maxBodyH = props.maxBodyHeight;
        } else if (props.maxBodyHeight < 0.f) {
            const float reserve = (props.alignCenter ? 80.f : props.top + 40.f) + titleH + (footer ? 72.f : 16.f);
            maxBodyH = std::max(140.f, win.h - reserve);
        }
    }
    const bool capBodyScroll = !full && maxBodyH > 0.f && capBodyScrollState.get();

    const float rise = (1.f - progress) * kDialogRise;
    Edges stagePad{};
    if (!props.alignCenter) stagePad.t = props.top;   // 顶部对齐时整体下移 top

    auto mask = std::make_shared<detail::DialogVisual>();
    mask->modal = props.modal;
    mask->opacity = opacity;

    // 根节点占满窗口：自己画遮罩，对话框本体用 Stack 摆放
    EmitSpec root;
    root.kind = ComponentKind::Dialog;
    root.visual = mask;
    root.draw = detail::drawDialogMask;
    root.layout = LayoutKind::Stack;
    root.hitTestable = false;

    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZDialog);
    os.placement = Placement::Center;
    os.modal = props.modal && interactive;
    os.margin = 0.f;
    os.dismissOnOutsideClick = false;
    if (interactive && props.closeOnEsc && closable) os.onDismiss = close;

    Modifier rootMod;
    rootMod.fixedWidth(win.w).fixedHeight(win.h).alignItems(Align::Center).justifyContent(Justify::Center);

    NodeRef dialogContainer{};
    EmitOverlay(os, root, rootMod, [&] {
        // 遮罩点击：closeOnClickModal 时走关闭（含 beforeClose），退场动画期不再重复响应点击
        if (interactive && (props.modal || clickModal)) {
            EmitSpec scrim;
            scrim.kind = ComponentKind::Dialog;
            scrim.hitTestable = true;
            if (clickModal) {
                scrim.onEvent = makeClickHandler(close);
            } else {
                scrim.onEvent = [](Event& e) {
                    if (e.type == EventType::PointerDown || e.type == EventType::PointerUp) {
                        e.stop();
                        return true;
                    }
                    return false;
                };
            }
            Emit(scrim, Modifier{}.fixedWidth(win.w).fixedHeight(win.h));
        }

        // 承载层：整窗 Stack，弹窗本体通过绘制期 opacity + scale + translate 进出场与拖动
        EmitSpec stage;
        stage.kind = ComponentKind::Dialog;
        stage.layout = LayoutKind::Stack;
        stage.hitTestable = false;

        Modifier stageMod;
        stageMod.fixedWidth(win.w).fixedHeight(win.h).padding(stagePad).alignItems(Align::Center);
        stageMod.justifyContent(props.alignCenter ? Justify::Center : Justify::Start);

        Emit(stage, stageMod, [&] {
            auto surf = std::make_shared<detail::SurfaceVisual>();
            float boxRadius = props.radius;
            if (boxRadius < 0.f) {
                const TokenId customTok = Theme::current().find("dialog.radius");
                boxRadius = (customTok != kInvalidToken) ? Tok::number(customTok) : Tok::number(Tk::kRadiusLg);
            }
            const TokenId borderTok = Theme::current().find("dialog.border");
            const bool flatBorder = (borderTok != kInvalidToken && Tok::number(borderTok) <= 0.f);
            const TokenId divTok = Theme::current().find("dialog.dividers");
            const bool showDividers = (divTok == kInvalidToken || Tok::number(divTok) > 0.f);
            const bool dark = Theme::current().dark();
            surf->radius = full ? 0.f : boxRadius;
            surf->bg = detail::elevatedSurfaceColor();
            surf->border = flatBorder
                               ? (dark ? Color(0xFFFFFFFFu).withAlpha(0.06f) : Color(0xFF000000u).withAlpha(0.04f))
                               : Tok::color(Tk::kColorBorderBase);
            surf->shadow = full ? nullptr : &detail::kModalShadow;

            EmitSpec box;
            // 语义：对话框是窗口级容器，子节点各自上报（19 §4）
            Semantics dialogSem;
            dialogSem.role = Role::Dialog;
            dialogSem.label = std::wstring(props.title);

            box.kind = ComponentKind::Dialog;
            box.layout = LayoutKind::Column;
            box.visual = surf;
            box.draw = detail::drawSurface;
            box.inert = !interactive;
            box.semantics = &dialogSem;

            FontSpec titleFont = Tok::font(Tk::kFontBase);
            titleFont.size = Tok::number(Tk::kFontSizeLg);
            titleFont.weight = props.titleWeight > 0 ? props.titleWeight : static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
            titleFont.lineHeight = 0.f;

            // 全屏时铺满窗口、正文区自己滚动；否则按内容撑高并挂载弹簧进场 / 利落退场微动效
            Modifier boxMod = Modifier{}.fixedWidth(width);
            if (full) boxMod.fixedHeight(win.h);
            if (opacity < 0.999f || std::fabs(progress - 1.f) > 0.001f) {
                boxMod.opacity(opacity);
                if (!full) boxMod.scale(0.955f + 0.045f * progress);
            }
            if (drag.x != 0.f || drag.y != 0.f || std::fabs(rise) > 0.05f) {
                boxMod.translate(drag.x, drag.y - rise);
            }

            const NodeRef emitted = Emit(box, boxMod, [&] {
                // 通栏 1px 极细分隔线：默认标题行与自定义 header 共用
                auto divider = [&] {
                    Box(Modifier{}.fixedWidth(width).fixedHeight(Tok::number(Tk::kBorderWidth))
                                .background(Tok::color(Tk::kColorBorderLight)));
                };
                if (props.header) {
                    // 自定义标题区整块替代"标题 + 关闭按钮"：内边距与默认标题行一致，
                    // 高度交给内容（最小 44）；可拖动时整块作为拖动区并提示移动光标
                    EmitSpec headerSpec;
                    headerSpec.kind = ComponentKind::Dialog;
                    headerSpec.layout = LayoutKind::Column;
                    headerSpec.hitTestable = dragHandler != nullptr;
                    headerSpec.onEvent = dragHandler;
                    Modifier hMod = Modifier{}
                                        .fixedWidth(width)
                                        .padding(Edges{ pad, Tok::number(Tk::kSpaceXs), pad, Tok::number(Tk::kSpaceXs) })
                                        .minSize(0.f, 44.f);
                    if (dragHandler) hMod.cursorShape(CursorShape::Move);
                    Emit(headerSpec, std::move(hMod), props.header);
                    if (props.headerDivider) divider();
                } else {
                    EmitSpec titleRow;
                    titleRow.kind = ComponentKind::Dialog;
                    titleRow.layout = LayoutKind::Row;
                    titleRow.onEvent = dragHandler;
                    Modifier tMod = Modifier{}
                                        .fixedWidth(width)
                                        .alignItems(Align::Center)
                                        .gapSize(Tok::number(Tk::kSpaceSm));
                    if (showDividers) {
                        tMod.fixedHeight(titleH + 4.f).padding(Edges{ pad, 0.f, pad - 4.f, 0.f });
                    } else {
                        // 无分割线模态头：对齐 Modal.module.css padding(22, 24, 12)
                        tMod.padding(Edges{ pad, 22.f, pad, 12.f });
                    }
                    if (dragHandler) tMod.cursorShape(CursorShape::Move);
                    Emit(titleRow, std::move(tMod), [&] {
                        if (props.titleContent) {
                            Box(Modifier{}.growWeight(1.f), props.titleContent);
                        } else {
                            Text(TextProps{ props.title, Tk::kFontBase, Tk::kColorTextPrimary, 1,
                                            true, true, props.center ? Align::Center : Align::Start,
                                            &titleFont },
                                 Modifier{}.growWeight(1.f));
                        }
                        if (props.showClose && closable && interactive) {
                            detail::closeIcon(close, props.closeIcon, props.closeIconName);
                        }
                    });
                    if (showDividers) divider();
                }
                // 正文区：全屏时撑满剩余高度滚动；非全屏超长时自动限高滚动，短内容按自然高度展开
                Modifier bodyMod;
                if (showDividers) {
                    bodyMod.fixedWidth(width).padding(Edges{ pad, Tok::number(Tk::kSpaceLg), pad, pad });
                } else {
                    bodyMod.fixedWidth(width).padding(Edges{ pad, 6.f, pad, footer ? 20.f : pad });
                }
                Slot body = [&] {
                    if (content) content();
                };
                if (full) {
                    Scroll(ScrollProps{}, Modifier{}.fixedWidth(width).growWeight(1.f), [&] {
                        Column(bodyMod.growWeight(1.f), body);
                    });
                } else if (maxBodyH > 0.f) {
                    Modifier scrollMod = Modifier{}.fixedWidth(width);
                    if (capBodyScroll) scrollMod.fixedHeight(maxBodyH);
                    Scroll(ScrollProps{}, std::move(scrollMod), [&] {
                        const NodeRef bodyNode = Column(bodyMod, body);
                        bodyRefState.mutate() = bodyNode;
                        // 布局后复核自然高度（覆盖 destroyOnClose 首帧无动画帧 & 内容动态增减两类场景）
                        postDelayed(0.0, [capBodyScrollState, bodyRefState, maxBodyH] {
                            if (!capBodyScrollState.valid() || !bodyRefState.valid()) return;
                            Rect br;
                            if (!nodeRect(bodyRefState.peek(), &br)) return;
                            const bool wantCap = br.h > maxBodyH + 1.f;
                            if (wantCap != capBodyScrollState.peek()) capBodyScrollState.set(wantCap);
                        });
                    });
                } else {
                    Column(bodyMod, body);
                }
                if (footer) {
                    if (showDividers) {
                        Box(Modifier{}.fixedWidth(width).fixedHeight(Tok::number(Tk::kBorderWidth))
                                    .background(Tok::color(Tk::kColorBorderLighter)));
                    }
                    Row(Modifier{}
                            .fixedWidth(width)
                            .padding(showDividers ? Edges{ pad, Tok::number(Tk::kSpaceMd), pad, Tok::number(Tk::kSpaceMd) }
                                                  : Edges{ pad, 0.f, pad, pad })
                            .gapSize(Tok::number(Tk::kSpaceSm))
                            .alignItems(Align::Center)
                            .justifyContent(props.center ? Justify::Center : Justify::End),
                        std::move(footer));
                }
            });
            dialogContainer = emitted;
            if (boxRef) *boxRef = emitted;  // 拖动期用它取对话框尺寸做边界钳制
            Rect curRect;
            if (nodeRect(emitted, &curRect) && curRect.w > 0.f && curRect.h > 0.f) {
                lastBoxSize.mutate() = Size{ curRect.w, curRect.h };
            }
        });
    });

    detail::syncOverlayFocusGuard(focusGuard, props.modal && interactive, props.autoFocus, dialogContainer);
}

void Drawer(const DrawerProps& props, Slot content, bool open, Slot footer) {
    // 尺寸、缩放基线、焦点守卫与开合存在态无条件占位：开合切换不能让后续组件的槽位偏移（12 §1）
    auto sizeState = UseState<float>(-1.f);
    auto dragState = UseState<DrawerDrag>(DrawerDrag{});
    auto focusGuard = detail::useOverlayFocusGuardState();

    PresenceSpec pspec;
    pspec.enterMs = 240;
    pspec.exitMs = 170;
    pspec.enterCurve = Easing::EmphasizedDecel;
    pspec.exitCurve = Easing::EmphasizedAccel;
    pspec.openDelaySec = std::max(0, props.openDelay) / 1000.0;
    pspec.closeDelaySec = std::max(0, props.closeDelay) / 1000.0;
    pspec.animate = true;
    const PresenceState ps = UsePresence(open, pspec);
    detail::useOverlayLifecycle(ps, props.onOpen, props.onOpened, props.onClosed);

    if (!ps.mounted) {
        detail::syncOverlayFocusGuard(focusGuard, false, false);
        sizeState.mutate() = -1.f;                  // 关掉即复位，下次打开回到 props.size
        dragState.mutate() = DrawerDrag{};          // 拖拽中途被关闭：收手标记一并清掉
        return;
    }
    const float progress = ps.opacity;
    const bool interactive = !ps.exiting;

    // 关闭的唯一出口：关闭按钮、Esc、点遮罩统一经过 beforeClose
    const std::function<void()> onClose = props.onClose;
    const std::function<bool()> beforeClose = props.beforeClose;
    const std::function<void()> close = [onClose, beforeClose] {
        if (beforeClose && !beforeClose()) return;
        if (onClose) onClose();
    };
    const bool closable = onClose || beforeClose;

    const Size win = currentWindow()->size();
    const bool horiz = props.direction == DrawerDirection::Left || props.direction == DrawerDirection::Right;
    // 拖过之后的尺寸由组件持有，props.size 只作初值；min/max 同时支持水平与竖直四向抽屉
    const float axisWin = horiz ? win.w : win.h;
    const float minExtent = props.minSize > 0.f ? props.minSize : (horiz ? kDrawerMinWidth : kDrawerMinHeight);
    const float maxExtent = std::max(minExtent, props.maxSize > 0.f ? props.maxSize : axisWin - kDrawerEdgeGap);
    const float savedExtent = sizeState.get();
    const float extent = std::clamp(savedExtent >= 0.f ? savedExtent : props.size, minExtent, maxExtent);
    const float panelW = horiz ? extent : win.w;
    const float panelH = horiz ? win.h : extent;
    const float pad = Tok::number(Tk::kDialogPadding);
    const float titleH = Tok::number(Tk::kDialogTitleHeight) + 6.f;

    // 缩放条：贴抽屉内边缘（右抽屉贴左侧、左抽屉贴右侧、底抽屉贴顶侧、顶抽屉贴底侧），按住拖动改宽/高
    const bool gripBeforePanel = props.direction == DrawerDirection::Right ||
                                 props.direction == DrawerDirection::Bottom;
    EventFn gripDrag;
    if (props.resizable && interactive) {
        const bool invertDelta = gripBeforePanel;  // 右抽屉向左拖增宽、底抽屉向上拖增高
        const float baseExtent = extent;
        const auto onResizeStart = props.onResizeStart;
        const auto onResize = props.onResize;
        const auto onResizeEnd = props.onResizeEnd;
        gripDrag = [dragState, sizeState, horiz, invertDelta, baseExtent, minExtent, maxExtent, onResizeStart,
                    onResize, onResizeEnd](Event& e) -> bool {
            const float coord = horiz ? e.windowPos.x : e.windowPos.y;
            switch (e.type) {
                case EventType::PointerDown:
                    if (e.button != 0) return false;
                    dragState.mutate() = DrawerDrag{ true, coord, baseExtent };
                    if (onResizeStart) onResizeStart(baseExtent);
                    e.stop();
                    return true;
                case EventType::PointerMove: {
                    const DrawerDrag drag = dragState.peek();
                    if (!drag.active) return false;
                    const float delta = coord - drag.start;
                    const float next = std::clamp(invertDelta ? drag.base - delta : drag.base + delta,
                                                  minExtent, maxExtent);
                    sizeState.set(next);
                    if (onResize) onResize(next);
                    e.stop();
                    return true;
                }
                case EventType::PointerUp: {
                    DrawerDrag drag = dragState.peek();
                    if (!drag.active) return false;
                    drag.active = false;
                    dragState.mutate() = drag;
                    if (onResizeEnd) {
                        const float cur = sizeState.peek();
                        onResizeEnd(cur >= 0.f ? cur : drag.base);
                    }
                    e.stop();
                    return true;
                }
                default: return false;
            }
        };
    }

    auto emitGrip = [&] {
        auto grip = std::make_shared<GripVisual>();
        grip->line = Tok::color(Tk::kColorPrimary).withAlpha(0.35f);
        grip->horiz = horiz;
        grip->alignNear = gripBeforePanel;
        EmitSpec spec;
        spec.kind = ComponentKind::Drawer;
        spec.visual = grip;
        spec.draw = drawGrip;
        spec.interactionPaint = InteractionPaintPolicy::Animated;
        spec.onEvent = gripDrag;
        Modifier gMod = horiz ? Modifier{}.fixedWidth(kDrawerGrip).fixedHeight(panelH).cursorShape(CursorShape::SizeWE)
                              : Modifier{}.fixedWidth(panelW).fixedHeight(kDrawerGrip).cursorShape(CursorShape::SizeNS);
        Emit(spec, std::move(gMod));
    };

    auto mask = std::make_shared<detail::DialogVisual>();
    mask->modal = props.modal;
    mask->opacity = progress;

    EmitSpec root;
    root.kind = ComponentKind::Drawer;
    root.visual = mask;
    root.draw = detail::drawDialogMask;
    root.layout = LayoutKind::Stack;
    root.hitTestable = false;

    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZDialog);
    os.placement = Placement::Center;
    os.modal = props.modal && interactive;
    os.margin = 0.f;
    os.dismissOnOutsideClick = false;
    if (interactive && props.closeOnEsc && closable) os.onDismiss = close;

    const float slide = (1.f - progress) * (horiz ? panelW : panelH);

    NodeRef drawerContainer{};
    EmitOverlay(os, root, Modifier{}.fixedWidth(win.w).fixedHeight(win.h), [&] {
        // 遮罩点击拦截与可选外部点击关闭（退场动画期忽略重复触发）
        if (interactive && (props.modal || (props.closeOnClickModal && closable))) {
            EmitSpec scrim;
            scrim.kind = ComponentKind::Drawer;
            scrim.hitTestable = true;
            if (props.closeOnClickModal && closable) {
                scrim.onEvent = makeClickHandler(close);
            } else {
                scrim.onEvent = [](Event& e) {
                    if (e.type == EventType::PointerDown || e.type == EventType::PointerUp) {
                        e.stop();
                        return true;
                    }
                    return false;
                };
            }
            Emit(scrim, Modifier{}.fixedWidth(win.w).fixedHeight(win.h));
        }

        // 不挡外部遮罩的非命中对齐壳：通过绘制期 translate 滑入滑出，零布局重算
        EmitSpec alignBox;
        alignBox.kind = ComponentKind::Drawer;
        alignBox.layout = horiz ? LayoutKind::Row : LayoutKind::Column;
        alignBox.hitTestable = false;
        Modifier alignMod = Modifier{}.fixedWidth(win.w).fixedHeight(win.h);
        switch (props.direction) {
            case DrawerDirection::Right:
                alignMod.justifyContent(Justify::End);
                if (slide > 0.1f) alignMod.translate(slide, 0.f);
                break;
            case DrawerDirection::Left:
                if (slide > 0.1f) alignMod.translate(-slide, 0.f);
                break;
            case DrawerDirection::Bottom:
                alignMod.justifyContent(Justify::End);
                if (slide > 0.1f) alignMod.translate(0.f, slide);
                break;
            case DrawerDirection::Top:
                if (slide > 0.1f) alignMod.translate(0.f, -slide);
                break;
        }
        if (progress < 0.999f) alignMod.opacity(std::clamp(progress * 1.4f, 0.f, 1.f));

        Emit(alignBox, alignMod, [&] {
            // 缩放条排在面板外侧，紧贴抽屉内边缘
            if (gripDrag && gripBeforePanel) emitGrip();

            auto surf = std::make_shared<DrawerSurfaceVisual>();
            surf->bg = detail::elevatedSurfaceColor();
            surf->border = Tok::color(Tk::kColorBorderBase);
            surf->direction = props.direction;

            Semantics drawerSem;
            drawerSem.role = Role::Dialog;
            drawerSem.label = std::wstring(props.title);

            EmitSpec panel;
            panel.kind = ComponentKind::Drawer;
            panel.layout = LayoutKind::Column;
            panel.visual = surf;
            panel.draw = drawDrawerSurface;
            panel.inert = !interactive;
            panel.semantics = &drawerSem;

            FontSpec titleFont = Tok::font(Tk::kFontBase);
            titleFont.size = Tok::number(Tk::kFontSizeLg);
            titleFont.weight = props.titleWeight > 0 ? props.titleWeight : static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
            titleFont.lineHeight = 0.f;

            drawerContainer = Emit(panel, Modifier{}.fixedWidth(panelW).fixedHeight(panelH), [&] {
                if (props.withHeader) {
                    if (props.header) {
                        Column(Modifier{}
                                   .fixedWidth(panelW)
                                   .padding(Edges{ pad, Tok::number(Tk::kSpaceXs), pad, Tok::number(Tk::kSpaceXs) })
                                   .minSize(0.f, 44.f),
                               props.header);
                        if (props.headerDivider) {
                            Box(Modifier{}.fixedWidth(panelW).fixedHeight(Tok::number(Tk::kBorderWidth))
                                     .background(Tok::color(Tk::kColorBorderLight)));
                        }
                    } else if (!props.title.empty() || props.titleContent || (props.showClose && closable)) {
                        Row(Modifier{}
                                .fixedWidth(panelW)
                                .fixedHeight(titleH)
                                .padding(Edges{ pad, 0.f, pad - 4.f, 0.f })
                                .alignItems(Align::Center)
                                .gapSize(Tok::number(Tk::kSpaceSm)),
                            [&] {
                                if (props.titleContent) {
                                    Box(Modifier{}.growWeight(1.f), props.titleContent);
                                } else {
                                    Text(TextProps{ props.title, Tk::kFontBase, Tk::kColorTextPrimary, 1, true, true,
                                                    Align::Start, &titleFont },
                                         Modifier{}.growWeight(1.f));
                                }
                                if (props.showClose && closable && interactive) {
                                    detail::closeIcon(close, props.closeIcon, props.closeIconName);
                                }
                            });
                        Box(Modifier{}.fixedWidth(panelW).fixedHeight(Tok::number(Tk::kBorderWidth))
                                 .background(Tok::color(Tk::kColorBorderLight)));
                    }
                }
                Scroll(ScrollProps{}, Modifier{}.growWeight(1.f).fixedWidth(panelW), [&] {
                    Column(Modifier{}.fixedWidth(panelW).padding(pad).gapSize(Tok::number(Tk::kSpaceMd)), [&] {
                        if (content) content();
                    });
                });
                if (footer) {
                    Box(Modifier{}.fixedWidth(panelW).fixedHeight(Tok::number(Tk::kBorderWidth))
                             .background(Tok::color(Tk::kColorBorderLight)));
                    Row(Modifier{}
                            .fixedWidth(panelW)
                            .padding(Edges{ pad, Tok::number(Tk::kSpaceMd), pad, Tok::number(Tk::kSpaceMd) })
                            .gapSize(Tok::number(Tk::kSpaceSm))
                            .alignItems(Align::Center)
                            .justifyContent(Justify::End),
                        std::move(footer));
                }
            });

            if (gripDrag && !gripBeforePanel) emitGrip();
        });
    });

    detail::syncOverlayFocusGuard(focusGuard, props.modal && interactive, props.autoFocus, drawerContainer);
}

}  // namespace el::ui
