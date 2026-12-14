// 文字提示与气泡卡片：延时开合、受控开合、富内容插槽、右键触发、箭头与定位（08 §5.7、17 §11）。
#include "el/widgets/overlay.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "overlay_common.h"

namespace el::ui {
namespace {

// 悬停 300ms 后显示；可移入内容时给指针留出 180ms 穿行宽限（与 Element Plus hideAfter=200 接近）
constexpr int kTooltipShowAfter = 300;
constexpr double kEnterableGrace = 0.18;
constexpr int kPopoverOpenAfter = 150;
constexpr int kPopoverCloseAfter = 200;

// 气泡自身的文字排在表面之后绘制：单继承共用表面（基类在偏移 0），表面绘制函数可直接复用
struct TooltipVisual : detail::SurfaceVisual {
    std::wstring text;
    FontSpec font;
    Color textColor;
    float maxWidth = -1.f;
    bool wrap = false;
};

Size measureTooltip(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TooltipVisual*>(raw);
    return measureText(v.text, v.font, v.wrap ? v.maxWidth : kInfinity, v.wrap);
}

void drawTooltip(const void* raw, Canvas& c) {
    detail::drawSurface(raw, c);   // 阴影 + 气泡底 + 描边 + 箭头
    const auto& v = *static_cast<const TooltipVisual*>(raw);
    paintText(c, v.text, v.font, v.content, v.textColor, Align::Start, v.wrap, false);
}

// 点击触发：捕获阶段只观测不吞事件，让子 Button 的按压态与点击反馈照常生效；
// 用 popupOpenPeek 避免在事件回调内反向登记状态依赖
EventFn makeClickHandlerPopup(const detail::PopupHooks& hooks, double showAfter, double hideAfter) {
    return [hooks, showAfter, hideAfter](Event& e) -> bool {
        if (e.type != EventType::PointerDown || e.button != 0) return false;
        if (detail::popupOpenPeek(hooks)) detail::requestPopupHide(hooks, hideAfter);
        else detail::requestPopupShow(hooks, showAfter);
        return false;
    };
}

// 右键触发：消费右键按下并切换面板开合
EventFn makeContextMenuHandlerPopup(const detail::PopupHooks& hooks, double showAfter, double hideAfter) {
    return [hooks, showAfter, hideAfter](Event& e) -> bool {
        if (e.type == EventType::PointerDown && e.button == 2) {
            if (detail::popupOpenPeek(hooks)) detail::requestPopupHide(hooks, hideAfter);
            else detail::requestPopupShow(hooks, showAfter);
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp && e.button == 2) {
            e.stop();
            return true;
        }
        return false;
    };
}

// 统一的延时设置：负值表示"取默认"
double delaySeconds(int value, int fallback) {
    return (value >= 0 ? value : fallback) / 1000.0;
}

uint64_t nextHoverCardOwnerId() noexcept {
    static std::atomic<uint64_t> seq{ 1u };
    return seq.fetch_add(1u, std::memory_order_relaxed);
}

// 两个 Popover 重载（触发器节点锚定 / 虚拟矩形锚定）共享同一套表面、自动聚焦、翻转定位与退场管线
void emitPopoverOverlay(const PopoverProps& props, State<detail::PopupState> st, const detail::PopupHooks& hooks,
                        bool open, const PresenceState& ps, bool useAnchorRect, Rect anchorRect, void* anchorNodePtr,
                        bool hasAnchor, uint64_t overlayKey, bool hover, double showAfter, double hideAfter,
                        uint64_t ownerId, const std::function<void()>& close, Slot content) {
    auto focusState = UseState<std::pair<bool, uint32_t>>(std::pair<bool, uint32_t>{ false, 0u });
    const auto prevF = focusState.peek();
    if (props.autoFocus && open && !prevF.first) {
        focusState.mutate() = { true, focusedNodeId() };
    } else if (!open && prevF.first) {
        const uint32_t restoreId = prevF.second;
        focusState.mutate() = { false, 0u };
        if (restoreId != 0) {
            postDelayed(0.0, [restoreId] { requestFocusById(restoreId, false); });
        }
    }

    if (!open) {
        detail::PopupState s = st.peek();
        if (s.readySent) {  // 关态或退场期间复位，再次打开时重新交付 hide 句柄并释放分组占座
            s.readySent = false;
            st.mutate() = s;
            if (props.group && ownerId != 0) props.group->release(ownerId);
        }
    }
    if (!ps.mounted) return;

    const bool darkEffect = props.effect == TooltipEffect::Dark;
    const float surfRadius = props.radius >= 0.f ? props.radius : Tok::number(Tk::kRadiusLg);
    auto surf = std::make_shared<detail::SurfaceVisual>();
    if (props.menuSurface) {
        detail::configureMenuSurface(*surf, surfRadius);
        if (props.customBg.a() > 0) surf->bg = props.customBg;
        if (!props.showBorder) surf->border = Color(0u);
    } else {
        surf->radius = surfRadius;
        surf->bg = props.customBg.a() > 0 ? props.customBg
                                          : (darkEffect ? Tok::color(Tk::kTooltipBg) : detail::elevatedSurfaceColor());
        surf->border = !props.showBorder
                           ? Color(0u)
                           : (darkEffect ? (Theme::current().dark() ? Color(0xFFFFFFFFu).withAlpha(0.14f)
                                                                    : Color(0xFF000000u).withAlpha(0.12f))
                                         : Tok::color(Tk::kColorBorderBase));
        surf->rim = !darkEffect;
    }
    surf->arrow.visible = props.showArrow && hasAnchor;
    if (hasAnchor) surf->arrow.toward = anchorRect.center();

    Semantics popSem;
    popSem.role = Role::Dialog;
    popSem.label = std::wstring(props.title);

    EmitSpec panel;
    panel.kind = ComponentKind::Popover;
    panel.layout = LayoutKind::Column;
    panel.visual = surf;
    panel.draw = detail::drawSurface;
    panel.semantics = &popSem;
    panel.inert = ps.exiting;
    panel.hitTestable = !ps.exiting;
    if (hover && !props.disabled && !ps.exiting) {
        std::function<void(bool)> panelHoverCb = props.onPanelHoverChange;
        if (props.group && ownerId != 0) {
            std::weak_ptr<HoverCardGroup> weakGroup = props.group;
            panelHoverCb = [weakGroup, ownerId, userCb = std::move(panelHoverCb)](bool hovered) {
                if (auto g = weakGroup.lock()) g->setPanelHovered(ownerId, hovered);
                if (userCb) userCb(hovered);
            };
        }
        panel.onEvent = detail::makePopupHandler(hooks, showAfter, hideAfter, true, false, std::move(panelHoverCb));
    }

    const float defPad = Tok::number(Tk::kSpaceMd) + 2.f;
    const float padX = props.paddingX >= 0.f ? props.paddingX : defPad;
    const float padY = props.paddingY >= 0.f ? props.paddingY : defPad;
    Modifier panelMod;
    panelMod.padding(padX, padY).alignItems(Align::Start);
    if (!props.title.empty()) panelMod.gapSize(Tok::number(Tk::kSpaceSm));
    if (props.width > 0.f) panelMod.fixedWidth(props.width);
    else panelMod.maxSize(props.maxWidth > 0.f ? props.maxWidth : Tok::number(Tk::kPopoverMaxWidth), kInfinity);
    applyPresenceMotion(panelMod, ps, props.placement, 6.f, 0.965f);

    // 外部点击与 Esc 收起全部交由引擎原生 dismissOnOutsideClick + onDismiss 处理
    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZDropdown);
    os.placement = props.placement;
    os.anchor = useAnchorRect ? nullptr : anchorNodePtr;
    os.hasAnchorRect = useAnchorRect;
    os.anchorRect = anchorRect;
    os.modal = false;
    os.dismissOnOutsideClick = !ps.exiting && props.autoClose && !hover;
    os.hideWhenAnchorOffscreen = !useAnchorRect;
    os.margin = props.anchorMargin >= 0.f ? props.anchorMargin : (Tok::number(Tk::kSpaceXs) + 2.f);
    os.offset = props.offset;
    if (!ps.exiting) os.onDismiss = close;

    if (open && (props.onReady || (props.group && ownerId != 0))) {
        detail::PopupState s = st.peek();
        if (!s.readySent) {
            s.readySent = true;
            st.mutate() = s;
            auto onReady = props.onReady;
            std::weak_ptr<HoverCardGroup> weakGroup = props.group;
            postDelayed(0.0, [onReady, close, weakGroup, ownerId, hooks] {
                if (!detail::popupOpenPeek(hooks)) return;
                if (auto g = weakGroup.lock(); g && ownerId != 0) {
                    g->shown(ownerId, close, [st = hooks.st] { return st.valid(); });
                }
                if (onReady) onReady(close);
            });
        }
    }

    FontSpec titleFont = Tok::font(Tk::kFontBase);
    titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
    titleFont.lineHeight = 0.f;

    const bool needAutoFocus = props.autoFocus && open && !prevF.first;
    auto emitBody = [&] {
        EmitOverlay(os, panel, panelMod, [&] {
            NodeRef focusHost = Emit(EmitSpec{ .layout = LayoutKind::Column }, Modifier{}.fillMaxWidth(), [&] {
                if (!props.title.empty()) {
                    Text(TextProps{ props.title, Tk::kFontBase,
                                    darkEffect ? Tk::kTooltipText : Tk::kColorTextPrimary, 1, true, true,
                                    Align::Start, &titleFont },
                         Modifier{});
                    if (content) {
                        Box(Modifier{}
                                .fillMaxWidth()
                                .fixedHeight(1.f)
                                .background(darkEffect ? Color(0xFFFFFFFFu).withAlpha(0.14f)
                                                       : Tok::color(Tk::kColorBorderLighter)));
                    }
                }
                if (content) content();
            });
            if (needAutoFocus && focusHost.valid()) {
                el::detail::postAfterLayout([focusHost] { focusFirstIn(focusHost, false); });
            }
        });
    };
    if (overlayKey != 0) Key(overlayKey, emitBody);
    else emitBody();
}

}  // namespace

// ---------------- 同组悬停气泡卡片协调器 ----------------
void HoverCardGroup::pruneDead() const noexcept {
    if (active_ && active_->alive && !active_->alive()) {
        active_.reset();
        if (pointer_ != PointerZone::List) {
            warm_ = false;
        }
    }
}

bool HoverCardGroup::isWarm() const noexcept {
    pruneDead();
    return warm_;
}

void HoverCardGroup::enterList() noexcept {
    pruneDead();
    pointer_ = PointerZone::List;
}

void HoverCardGroup::leaveList() noexcept {
    pruneDead();
    pointer_ = PointerZone::Outside;
    // 卡片仍显示时由其离场宽限期持有热态；无活跃卡片则立即归冷
    if (!active_) warm_ = false;
}

void HoverCardGroup::setPanelHovered(uint64_t owner, bool hovered) noexcept {
    pruneDead();
    if (hovered) {
        pointer_ = PointerZone::Card;
        warm_ = true;
    } else if (pointer_ == PointerZone::Card && (!active_ || active_->owner == owner)) {
        pointer_ = PointerZone::Outside;
        if (!active_) warm_ = false;
    }
}

void HoverCardGroup::shown(uint64_t owner, std::function<void()> dismiss, std::function<bool()> alive) {
    pruneDead();
    // 键盘焦点或命令式替换可能绕过旧卡片离场事件，此时重置卡面指针状态
    if (pointer_ == PointerZone::Card) {
        pointer_ = PointerZone::Outside;
        warm_ = false;
    }
    if (pointer_ == PointerZone::List) {
        warm_ = true;
    }
    std::optional<ActiveEntry> prev = std::move(active_);
    active_ = ActiveEntry{ owner, std::move(dismiss), std::move(alive) };
    if (prev && prev->owner != owner && prev->dismiss) {
        prev->dismiss();
    }
}

void HoverCardGroup::release(uint64_t owner) noexcept {
    if (!active_ || active_->owner != owner) return;
    active_.reset();
    if (pointer_ != PointerZone::List) {
        pointer_ = PointerZone::Outside;
        warm_ = false;
    }
}

void HoverCardGroup::dismissActive() {
    pruneDead();
    if (!active_) return;
    std::function<void()> dismiss = std::move(active_->dismiss);
    active_.reset();
    if (pointer_ != PointerZone::List) {
        pointer_ = PointerZone::Outside;
        warm_ = false;
    }
    if (dismiss) dismiss();
}

void HoverCardGroup::reset() noexcept {
    pointer_ = PointerZone::Outside;
    warm_ = false;
    active_.reset();
}

EventFn makeHoverCardListHandler(std::shared_ptr<HoverCardGroup> group) {
    std::weak_ptr<HoverCardGroup> weakGroup = std::move(group);
    return [weakGroup](Event& e) -> bool {
        if (e.type == EventType::PointerEnter) {
            if (auto g = weakGroup.lock()) g->enterList();
        } else if (e.type == EventType::PointerLeave) {
            if (auto g = weakGroup.lock()) g->leaveList();
        }
        return false;
    };
}

void Tooltip(const TooltipProps& props, Slot child) {
    auto st = UseState<detail::PopupState>(detail::PopupState{});
    detail::PopupHooks hooks = detail::bindPopupHooks(st, props.open);
    hooks.onChange = props.onOpenChange;
    hooks.beforeShow = props.onBeforeShow;
    hooks.onShow = props.onShow;
    hooks.onHide = props.onHide;

    const double showAfter = delaySeconds(props.showAfter, kTooltipShowAfter);
    const double hideAfter = props.hideAfter >= 0
                                 ? props.hideAfter / 1000.0
                                 : (props.enterable ? kEnterableGrace : 0.0);

    bool restartHoverDwell = false;
    {
        detail::PopupState s = st.peek();
        const bool wasDisabled = s.prevDisabled;
        s.prevDisabled = props.disabled;
        if (props.disabled) {
            if (s.open || s.pending) {
                const bool wasOpen = s.open;
                s.open = false;
                s.pending = false;
                ++s.token;
                st.mutate() = s;
                if (wasOpen) {
                    auto onChange = props.onOpenChange;
                    auto onHide = props.onHide;
                    if (onChange || onHide) {
                        postDelayed(0.0, [onChange, onHide] {
                            if (onChange) onChange(false);
                            if (onHide) onHide();
                        });
                    }
                }
            } else if (wasDisabled != props.disabled) {
                st.mutate() = s;
            }
        } else {
            if (wasDisabled != props.disabled) st.mutate() = s;
            if (wasDisabled && s.anchorHovered) restartHoverDwell = true;
        }
    }
    if (restartHoverDwell) {
        detail::schedulePopupShowAsync(hooks, showAfter);
    }

    const bool open = !props.disabled && detail::popupOpen(hooks);
    PresenceSpec tipSpec;
    tipSpec.enterMs = 135;
    tipSpec.exitMs = 90;
    tipSpec.enterCurve = Easing::Snappy;
    tipSpec.exitCurve = Easing::EmphasizedAccel;
    const PresenceState ps = UsePresence(open, tipSpec);
    const bool showTip = ps.mounted;

    // 触发节点始终以同一 NodeKind(Emit/None) 包裹子节点，保持悬停与按压追踪（含 disabled 期间）
    EmitSpec wrap;
    wrap.kind = ComponentKind::None;
    wrap.layout = LayoutKind::Stack;
    // FocusIn/FocusOut 已沿祖先链冒泡，外壳本身不参与 Tab 焦点停靠，避免为可聚焦子按钮制造双倍 Tab 停靠点
    wrap.focusable = false;
    wrap.capture = true;
    {
        const bool disabled = props.disabled;
        const bool triggerFocus = props.triggerFocus;
        wrap.onEvent = [hooks, showAfter, hideAfter, disabled, triggerFocus](Event& e) -> bool {
            switch (e.type) {
                case EventType::PointerEnter:
                    if (hooks.st.valid()) hooks.st.mutate().anchorHovered = true;
                    if (!disabled) detail::requestPopupShow(hooks, showAfter);
                    break;
                case EventType::PointerLeave:
                    if (hooks.st.valid()) hooks.st.mutate().anchorHovered = false;
                    if (!disabled) detail::requestPopupHide(hooks, hideAfter);
                    break;
                case EventType::PointerDown:
                    if (hooks.st.valid()) hooks.st.mutate().anchorHovered = false;
                    detail::requestPopupHide(hooks, 0.0);
                    break;
                case EventType::FocusIn:
                    if (!disabled && triggerFocus) detail::requestPopupShow(hooks, showAfter);
                    break;
                case EventType::FocusOut:
                    if (!disabled && triggerFocus) detail::requestPopupHide(hooks, hideAfter);
                    break;
                default: break;
            }
            return false;
        };
    }
    const NodeRef anchor = Emit(wrap, Modifier{}, std::move(child));
    if (!showTip) return;

    // 箭头指向触发器中心：越界翻转后依旧贴住锚点
    Rect anchorRect;
    const bool hasAnchor = nodeRect(anchor, &anchorRect);
    const bool light = props.effect == TooltipEffect::Light;
    const Color bg = light ? detail::elevatedSurfaceColor() : Tok::color(Tk::kTooltipBg);
    const Color border = light ? Tok::color(Tk::kColorBorderBase)
                               : (props.showArrow
                                      ? (Theme::current().dark() ? Color(0xFFFFFFFFu).withAlpha(0.12f)
                                                                 : Color(0xFF000000u).withAlpha(0.10f))
                                      : Color(0u));
    const float radius = Tok::number(Tk::kTooltipRadius);

    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZTooltip);
    os.placement = props.placement;
    os.anchor = anchor.p;
    os.modal = false;
    os.dismissOnOutsideClick = false;
    os.hideWhenAnchorOffscreen = true;
    os.margin = Tok::number(Tk::kSpaceXs) + 2.f;
    os.offset = props.offset;

    const float pad = Tok::number(Tk::kTooltipPadding);
    Modifier tipMod = Modifier{}.padding(pad + 3.f, pad - 1.f).radius(radius);
    if (props.maxWidth > 0.f) tipMod.maxSize(props.maxWidth, kInfinity);
    applyPresenceMotion(tipMod, ps, props.placement, 4.f, 0.96f);

    // 使用锚点稳定 elementId 作为浮层 key，避免兄弟浮层退场卸载时复用错位销毁 hovered_ 节点导致漏收 PointerLeave
    const uint64_t overlayKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(anchor.p)) + 1u;

    if (props.content) {
        // 富内容插槽模式：Column 交叉轴默认拉伸，需按内容收窄宽度，保留气泡表面、箭头与悬停续期
        tipMod.alignItems(Align::Start);
        auto surf = std::make_shared<detail::SurfaceVisual>();
        surf->radius = radius;
        surf->bg = bg;
        surf->border = border;
        surf->shadow = &detail::kTooltipShadow;
        surf->rim = false;
        surf->arrow.visible = props.showArrow && hasAnchor;
        if (hasAnchor) surf->arrow.toward = anchorRect.center();

        Semantics tipSem;
        tipSem.role = Role::Tooltip;
        tipSem.label = std::wstring(props.text);

        EmitSpec spec;
        spec.kind = ComponentKind::Tooltip;
        spec.layout = LayoutKind::Column;
        spec.visual = surf;
        spec.draw = detail::drawSurface;
        spec.semantics = &tipSem;
        spec.inert = ps.exiting;
        spec.hitTestable = props.enterable && !ps.exiting;
        if (props.enterable && !props.disabled && !ps.exiting) {
            spec.onEvent = detail::makePopupHandler(hooks, showAfter, hideAfter, true, false);
        }
        Key(overlayKey, [&] { EmitOverlay(os, spec, std::move(tipMod), props.content); });
        return;
    }

    auto visual = std::make_shared<TooltipVisual>();
    visual->radius = radius;
    visual->bg = bg;
    visual->border = border;
    visual->shadow = &detail::kTooltipShadow;
    visual->rim = false;
    visual->arrow.visible = props.showArrow && hasAnchor;
    if (hasAnchor) visual->arrow.toward = anchorRect.center();
    visual->text = std::wstring(props.text);
    visual->textColor = light ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kTooltipText);
    visual->maxWidth = props.maxWidth;
    visual->wrap = props.maxWidth > 0.f;
    visual->font = Tok::font(Tk::kFontBase);
    visual->font.size = props.showArrow ? Tok::number(Tk::kFontSizeXs) : Tok::number(Tk::kFontSizeBase);
    visual->font.weight = props.showArrow ? static_cast<int>(Tok::number(Tk::kFontWeightMedium))
                                          : static_cast<int>(Tok::number(Tk::kFontWeightNormal));
    visual->font.lineHeight = props.showArrow ? 18.f : 20.f;

    Semantics tipSem;
    tipSem.role = Role::Tooltip;
    tipSem.label = visual->text;

    EmitSpec spec;
    spec.kind = ComponentKind::Tooltip;
    spec.visual = visual;
    spec.measure = measureTooltip;
    spec.draw = drawTooltip;
    spec.semantics = &tipSem;
    spec.inert = ps.exiting;
    spec.hitTestable = props.enterable && !ps.exiting;   // 内容可悬停时才自己吃指针，否则避免自遮挡后立即关闭
    if (props.enterable && !props.disabled && !ps.exiting) {
        spec.onEvent = detail::makePopupHandler(hooks, showAfter, hideAfter, true, false);
    }

    Key(overlayKey, [&] { EmitOverlay(os, spec, std::move(tipMod), {}); });
}

void Popover(const PopoverProps& props, Slot trigger, Slot content) {
    auto st = UseState<detail::PopupState>(detail::PopupState{});
    detail::PopupHooks hooks = detail::bindPopupHooks(st, props.open);
    hooks.onChange = props.onOpenChange;
    hooks.beforeShow = props.onBeforeShow;
    hooks.onShow = props.onShow;
    hooks.onHide = props.onHide;

    const PopoverTrigger kind = props.trigger;
    const bool hover = kind == PopoverTrigger::Hover;
    const double showAfter = delaySeconds(props.showAfter, hover ? kPopoverOpenAfter : 0);
    const double hideAfter = delaySeconds(props.hideAfter, hover ? kPopoverCloseAfter : 0);

    uint64_t ownerId = st.peek().ownerId;
    if (ownerId == 0) {
        ownerId = nextHoverCardOwnerId();
        st.mutate().ownerId = ownerId;
    }

    bool restartHoverDwell = false;
    {
        detail::PopupState s = st.peek();
        const bool wasDisabled = s.prevDisabled;
        s.prevDisabled = props.disabled;
        if (props.disabled) {
            if (s.open || s.pending) {
                const bool wasOpen = s.open;
                s.open = false;
                s.pending = false;
                s.readySent = false;
                ++s.token;
                st.mutate() = s;
                if (props.group) props.group->release(ownerId);
                if (wasOpen) {
                    auto onChange = props.onOpenChange;
                    auto onHide = props.onHide;
                    if (onChange || onHide) {
                        postDelayed(0.0, [onChange, onHide] {
                            if (onChange) onChange(false);
                            if (onHide) onHide();
                        });
                    }
                }
            } else if (wasDisabled != props.disabled) {
                st.mutate() = s;
            }
        } else {
            if (wasDisabled != props.disabled) st.mutate() = s;
            // 指针停留在锚点内且未发生按压时恢复启用：按完整 showAfter 重启延迟呼出
            if (hover && wasDisabled && s.anchorHovered) restartHoverDwell = true;
        }
    }
    if (restartHoverDwell) {
        detail::schedulePopupShowAsync(hooks, showAfter);
    }

    // 关闭句柄：onReady 交付出去后可能活过组件卸载，失效时直接忽略；命令式关闭一律立即收起
    const std::function<void()> close = [hooks] {
        if (!hooks.st.valid()) return;
        detail::requestPopupHide(hooks, 0.0);
    };
    const bool open = !props.disabled && detail::popupOpen(hooks);
    PresenceSpec popSpec;
    popSpec.animate = props.animate;
    popSpec.enterMs = 175;
    popSpec.exitMs = 115;
    popSpec.useSpringEnter = true;
    popSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(open, popSpec);

    EmitSpec wrap;
    wrap.kind = ComponentKind::None;
    wrap.layout = LayoutKind::Stack;
    wrap.focusable = !props.disabled && (kind == PopoverTrigger::Focus);
    wrap.capture = hover || (!props.disabled && (kind == PopoverTrigger::Click || kind == PopoverTrigger::ContextMenu));
    if (hover) {
        const bool disabled = props.disabled;
        std::weak_ptr<HoverCardGroup> weakGroup = props.group;
        wrap.onEvent = [hooks, showAfter, hideAfter, disabled, weakGroup](Event& e) -> bool {
            switch (e.type) {
                case EventType::PointerEnter:
                    if (hooks.st.valid()) hooks.st.mutate().anchorHovered = true;
                    if (!disabled) {
                        const auto g = weakGroup.lock();
                        const bool warmSwitch = g && g->isWarm() && !detail::popupOpenPeek(hooks);
                        if (warmSwitch) g->dismissActive();
                        detail::requestPopupShow(hooks, warmSwitch ? 0.0 : showAfter);
                    }
                    break;
                case EventType::PointerLeave:
                    if (hooks.st.valid()) hooks.st.mutate().anchorHovered = false;
                    if (!disabled) detail::requestPopupHide(hooks, hideAfter);
                    break;
                case EventType::PointerDown:
                    // 按下（点击菜单触发器/嵌套按钮/选中拖拽）清零悬停态并立即收起，恢复启用后不误弹
                    if (hooks.st.valid()) hooks.st.mutate().anchorHovered = false;
                    detail::requestPopupHide(hooks, 0.0);
                    break;
                default: break;
            }
            return false;
        };
    } else if (!props.disabled) {
        switch (kind) {
            case PopoverTrigger::Focus:
                wrap.onEvent = detail::makePopupHandler(hooks, showAfter, hideAfter, false, true);
                break;
            case PopoverTrigger::Click:
                wrap.onEvent = makeClickHandlerPopup(hooks, showAfter, hideAfter);
                break;
            case PopoverTrigger::ContextMenu:
                wrap.onEvent = makeContextMenuHandlerPopup(hooks, showAfter, hideAfter);
                break;
            default: break;
        }
    }
    const NodeRef anchor = Emit(wrap, Modifier{}, [&] {
        if (trigger) trigger();
    });
    Rect anchorRect;
    const bool hasAnchor = nodeRect(anchor, &anchorRect);
    const uint64_t overlayKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(anchor.p)) + 1u;
    emitPopoverOverlay(props, st, hooks, open, ps, false, anchorRect, anchor.p, hasAnchor, overlayKey, hover,
                       showAfter, hideAfter, ownerId, close, std::move(content));
}

void Popover(const PopoverProps& props, Rect anchorRect, Slot content) {
    auto st = UseState<detail::PopupState>(detail::PopupState{});
    detail::PopupHooks hooks = detail::bindPopupHooks(st, props.open);
    hooks.onChange = props.onOpenChange;
    hooks.beforeShow = props.onBeforeShow;
    hooks.onShow = props.onShow;
    hooks.onHide = props.onHide;

    const bool open = !props.disabled && (props.open ? *props.open : detail::popupOpen(hooks));
    PresenceSpec popSpec;
    popSpec.enterMs = 155;
    popSpec.exitMs = 100;
    popSpec.useSpringEnter = true;
    popSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(open, popSpec);
    const std::function<void()> close = [hooks] {
        if (!hooks.st.valid()) return;
        detail::requestPopupHide(hooks, 0.0);
    };
    const bool hasRect = anchorRect.w > 0.f || anchorRect.h > 0.f;
    emitPopoverOverlay(props, st, hooks, open, ps, true, anchorRect, nullptr, hasRect, 0u, false, 0.0, 0.0, 0u, close,
                       std::move(content));
}

}  // namespace el::ui
