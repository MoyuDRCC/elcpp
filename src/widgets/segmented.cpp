// Breadcrumb 与 Segmented 组件实现。
#include "el/widgets/tabs.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "shadow.h"
#include "tabs_internal.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

using detail::edgeEnabledMeta;
using detail::NavMeta;
using detail::nextEnabledMeta;

// ---------------- Breadcrumb ----------------
struct CrumbVisual : VisualBase {
    std::wstring label;
    std::wstring iconName;
    FontSpec font;
    Color fg;
    Color hoverFg;
    bool clickable = false;
    bool disabled = false;
    float iconSz = 13.f;
    float gap = 4.f;
};

Size measureCrumb(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CrumbVisual*>(raw);
    float w = v.label.empty() ? 0.f : measureText(v.label, v.font, kInfinity, false).w;
    if (!v.iconName.empty()) w += v.iconSz + (v.label.empty() ? 0.f : v.gap);
    return { w, 22.f };
}

void drawCrumb(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CrumbVisual*>(raw);
    const bool lit = v.clickable && !v.disabled && (v.state & (kHover | kActive)) != 0;
    const Color color = lit ? v.hoverFg : v.fg;
    float x = v.bounds.x;
    if (!v.iconName.empty()) {
        const Rect ir{ x, v.bounds.y + (v.bounds.h - v.iconSz) * 0.5f, v.iconSz, v.iconSz };
        c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, color);
        x += v.iconSz + v.gap;
    }
    if (!v.label.empty()) {
        paintText(c, v.label, v.font, Rect{ x, v.bounds.y, std::max(0.f, v.bounds.right() - x), v.bounds.h },
                  color, Align::Start, false, true);
    }
}

// ---------------- Segmented ----------------
struct SegTrackVisual : VisualBase {
    Color bg;
    Color border;
    Color pillBg;
    Color pillBorder;
    float radius = 7.f;
    float pillRadius = 4.f;
    bool dark = false;
    bool hasPill = false;
    Rect pillLocal;  // 相对轨道左上角的滑动胶囊矩形
};

struct SegTrackRefs {
    NodeRef track{};
    NodeRef active{};
};

void drawSegTrack(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SegTrackVisual*>(raw);
    c.fillRoundRect(v.bounds, v.radius, v.bg);
    c.strokeRoundRect(v.bounds, v.radius, v.border, Tok::number(Tk::kBorderWidth));
    if (v.hasPill && v.pillLocal.w > 1.f && v.pillLocal.h > 1.f) {
        const Rect pill{ v.bounds.x + v.pillLocal.x, v.bounds.y + v.pillLocal.y, v.pillLocal.w, v.pillLocal.h };
        c.fillRoundRect(pill, v.pillRadius, v.pillBg);
        c.strokeRoundRect(pill, v.pillRadius, v.pillBorder, Tok::number(Tk::kBorderWidth));
    }
}

struct SegItemVisual : VisualBase {
    std::wstring label;
    std::wstring iconName;
    FontSpec font;
    bool active = false;
    bool disabled = false;
    bool slidingPill = false;
    float radius = 5.f;
    float height = 24.f;
    float padX = 12.f;
    float iconSz = 13.f;
    float gap = 5.f;
    Color activeBg;
    Color hoverBg;
    Color activeBorder;
    Color fgActive;
    Color fgNormal;
    Color fgDisabled;
};

Size measureSegItem(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const SegItemVisual*>(raw);
    float w = v.padX * 2.f + (v.label.empty() ? 0.f : measureText(v.label, v.font, kInfinity, false).w);
    if (!v.iconName.empty()) w += v.iconSz + (v.label.empty() ? 0.f : v.gap);
    return { w, v.height };
}

void drawSegItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SegItemVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    if (v.active && !v.slidingPill) {
        c.fillRoundRect(v.bounds, v.radius, v.activeBg);
        c.strokeRoundRect(v.bounds, v.radius, v.activeBorder, Tok::number(Tk::kBorderWidth));
    } else if (!v.active && h > 0.01f) {
        c.fillRoundRect(v.bounds, v.radius,
                        v.hoverBg.withAlpha(h * (static_cast<float>(v.hoverBg.a()) / 255.f)));
    }

    const Color fg = v.disabled ? v.fgDisabled : (v.active ? v.fgActive : v.fgNormal.mix(v.fgActive, h));
    const float tw = v.label.empty() ? 0.f : measureText(v.label, v.font, kInfinity, false).w;
    const float iconSpan = v.iconName.empty() ? 0.f : (v.iconSz + (v.label.empty() ? 0.f : v.gap));
    float x = v.bounds.x + std::max(v.padX, (v.bounds.w - iconSpan - tw) * 0.5f);
    c.pushClip(v.bounds);
    if (!v.iconName.empty()) {
        c.drawSvg(SvgRef{ v.iconName.c_str() },
                  Rect{ x, v.bounds.y + (v.bounds.h - v.iconSz) * 0.5f, v.iconSz, v.iconSz }, fg);
        x += v.iconSz + v.gap;
    }
    if (!v.label.empty()) {
        paintText(c, v.label, v.font, Rect{ x, v.bounds.y, std::max(0.f, v.bounds.right() - x), v.bounds.h },
                  fg, Align::Start, false, true);
    }
    c.popClip();
}

}  // namespace

struct CrumbMenuVisual : VisualBase {
    float radius = 8.f;
};

void drawCrumbMenu(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CrumbMenuVisual*>(raw);
    detail::drawSoftShadow(c, v.bounds, v.radius, Theme::current().dark(), detail::kFloatingShadow);
    c.fillRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBgCard));
    c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderBase), Tok::number(Tk::kBorderWidth));
}

struct CrumbMenuRowVisual : VisualBase {
    DropdownItem item;
    FontSpec font;
};

Size measureCrumbMenuRow(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CrumbMenuRowVisual*>(raw);
    float w = 24.f + measureText(v.item.label, v.font, kInfinity, false).w + 16.f;
    if (!v.item.iconName.empty()) w += 18.f;
    return { std::max(140.f, w), 28.f };
}

void drawCrumbMenuRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CrumbMenuRowVisual*>(raw);
    const bool hot = !v.item.disabled && (v.state & kHover) != 0;
    if (hot) {
        c.fillRoundRect(Rect{ v.bounds.x + 2.f, v.bounds.y + 1.f,
                              std::max(0.f, v.bounds.w - 4.f), std::max(0.f, v.bounds.h - 2.f) },
                        4.f, Tok::color(Tk::kColorPrimary).withAlpha(0.14f));
    }
    const Color fg = v.item.disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextPrimary);
    float x = v.bounds.x + 10.f;
    if (!v.item.iconName.empty()) {
        c.drawSvg(SvgRef{ v.item.iconName.c_str() },
                  Rect{ x, v.bounds.y + (v.bounds.h - 13.f) * 0.5f, 13.f, 13.f }, fg);
        x += 18.f;
    }
    paintText(c, v.item.label, v.font, Rect{ x, v.bounds.y, std::max(0.f, v.bounds.right() - 8.f - x), v.bounds.h },
              fg, Align::Start, false, true);
}

void Breadcrumb(const BreadcrumbProps& props, Modifier m) {
    static const std::vector<BreadcrumbItem> kNoCrumbs;
    const std::vector<BreadcrumbItem>& items = props.items ? *props.items : kNoCrumbs;
    auto openIdx = UseState<int>(-1);
    auto menuItems = UseState<std::vector<DropdownItem>>(std::vector<DropdownItem>{});
    auto anchors = UseMemo<std::vector<NodeRef>>(0, [] { return std::vector<NodeRef>{}; });
    const int curOpen = openIdx.get();
    anchors.assign(items.size(), NodeRef{});

    Modifier rm = std::move(m);
    rm.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true);
    EmitSpec root;
    root.kind = ComponentKind::Breadcrumb;
    root.layout = LayoutKind::Row;
    Emit(root, std::move(rm), [&] {
        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0) {
                if (!props.separatorIcon.empty()) {
                    Icon(IconProps{ .size = 12.f, .color = Tk::kColorTextPlaceholder, .name = props.separatorIcon });
                } else {
                    FontSpec sepFont = Tok::font(Tk::kFontBase);
                    sepFont.lineHeight = 0.f;
                    Text(TextProps{ .content = props.separator, .color = Tk::kColorTextPlaceholder,
                                    .maxLines = 1, .wrap = false, .fontSpec = &sepFont });
                }
            }
            const bool isLast = (i + 1 == items.size());
            const bool hasMenuFn = static_cast<bool>(props.onFetchMenu);
            const bool canClick = !items[i].disabled && (hasMenuFn || (!isLast && static_cast<bool>(props.onClick)));
            auto cv = std::make_shared<CrumbVisual>();
            cv->label = items[i].label;
            cv->iconName = items[i].iconName;
            cv->font = Tok::font(Tk::kFontBase);
            cv->font.weight = static_cast<int>(Tok::number(isLast ? Tk::kFontWeightSemibold : Tk::kFontWeightNormal));
            cv->font.lineHeight = 0.f;
            cv->fg = items[i].disabled ? Tok::color(Tk::kColorTextDisabled)
                                       : Tok::color(isLast ? Tk::kColorTextPrimary : Tk::kColorTextSecondary);
            cv->hoverFg = Tok::color(Tk::kColorPrimary);
            cv->clickable = canClick;
            cv->disabled = items[i].disabled;

            Modifier cm;
            if (items[i].disabled) cm.cursorShape(CursorShape::NotAllowed);
            else if (canClick) cm.cursorShape(CursorShape::Hand);

            Semantics crumbSem;
            crumbSem.role = canClick ? Role::Link : Role::Text;
            crumbSem.label = items[i].label;
            crumbSem.disabled = items[i].disabled;
            crumbSem.focusable = canClick;
            auto triggerCrumb = [i, onClick = props.onClick, onFetch = props.onFetchMenu, openIdx, menuItems]() mutable {
                if (onFetch) {
                    auto fetched = onFetch(i);
                    if (!fetched.empty()) {
                        if (openIdx.peek() == static_cast<int>(i)) {
                            openIdx.set(-1);
                        } else {
                            menuItems.set(std::move(fetched));
                            openIdx.set(static_cast<int>(i));
                        }
                        return;
                    }
                }
                if (onClick) onClick(i);
            };
            if (canClick) crumbSem.invoke = triggerCrumb;

            EmitSpec cs;
            cs.kind = ComponentKind::Breadcrumb;
            cs.visual = cv;
            cs.measure = measureCrumb;
            cs.draw = drawCrumb;
            cs.interactionPaint = canClick ? InteractionPaintPolicy::InstantOnly : InteractionPaintPolicy::None;
            cs.focusable = canClick;
            cs.semantics = &crumbSem;
            if (canClick) cs.onEvent = makeActivatableHandler(std::move(triggerCrumb));
            anchors[i] = Emit(cs, std::move(cm));
        }
    });

    if (curOpen >= 0 && static_cast<size_t>(curOpen) < anchors.size() && anchors[static_cast<size_t>(curOpen)].valid()) {
        const auto& mList = menuItems.get();
        if (!mList.empty()) {
            OverlaySpec os;
            os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
            os.placement = Placement::BelowStart;
            os.anchor = anchors[static_cast<size_t>(curOpen)].p;
            os.margin = 4.f;
            os.dismissOnOutsideClick = true;
            os.dismissIgnoreAnchor = true;
            os.onDismiss = [openIdx]() mutable { openIdx.set(-1); };

            auto mv = std::make_shared<CrumbMenuVisual>();
            mv->radius = Tok::number(Tk::kRadiusMd);
            EmitSpec panel;
            panel.layout = LayoutKind::Column;
            panel.visual = mv;
            panel.draw = drawCrumbMenu;

            EmitOverlay(os, panel, Mod().padding(4.f).minSize(150.f, 0.f), [&] {
                FontSpec mf = Tok::font(Tk::kFontBase);
                mf.size = Tok::number(Tk::kFontSizeSm);
                for (size_t k = 0; k < mList.size(); ++k) {
                    const DropdownItem& it = mList[k];
                    if (it.divided && k > 0) {
                        Box(Mod().fixedHeight(1.f).fillMaxWidth().margin(Edges{ 6.f, 3.f, 6.f, 3.f })
                                 .background(Tok::color(Tk::kColorBorderBase)));
                    }
                    auto rv = std::make_shared<CrumbMenuRowVisual>();
                    rv->item = it;
                    rv->font = mf;
                    EmitSpec sp;
                    sp.visual = rv;
                    sp.measure = measureCrumbMenuRow;
                    sp.draw = drawCrumbMenuRow;
                    sp.interactionPaint = it.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
                    sp.focusable = !it.disabled;
                    if (!it.disabled) {
                        sp.onEvent = makeActivatableHandler([curOpen, openIdx, key = it.key, onSel = props.onSelectMenu]() mutable {
                            openIdx.set(-1);
                            if (onSel) onSel(static_cast<size_t>(curOpen), key);
                        });
                    }
                    Emit(sp, Mod().fillMaxWidth().cursorShape(it.disabled ? CursorShape::NotAllowed : CursorShape::Hand));
                }
            });
        }
    }
}

void Segmented(const SegmentedProps& props, Modifier m) {
    static const std::vector<SegmentedOption> kNoSegs;
    const std::vector<SegmentedOption>& options = props.options ? *props.options : kNoSegs;
    const bool dark = Theme::current().dark();

    float trackH = Tok::number(Tk::kControlHeightMd);
    float padX = Tok::number(Tk::kControlPaddingXMd);
    float fontSz = Tok::number(Tk::kFontSizeXs);
    switch (props.size) {
        case ControlSize::Sm:
            trackH = Tok::number(Tk::kControlHeightSm);
            padX = Tok::number(Tk::kControlPaddingXSm);
            break;
        case ControlSize::Lg:
            trackH = Tok::number(Tk::kControlHeightLg);
            padX = Tok::number(Tk::kControlPaddingXLg);
            fontSz = Tok::number(Tk::kFontSizeBase);
            break;
        default: break;
    }
    const float inset = 3.f;
    const float itemH = trackH - inset * 2.f;
    const float outerR = Tok::number(Tk::kRadiusMd);

    auto& segRefs = UseMemo<std::shared_ptr<SegTrackRefs>>(0u, [] { return std::make_shared<SegTrackRefs>(); });
    auto hadPillGeom = UseState<bool>(false);
    Rect tr{};
    Rect ar{};
    const bool hasPill = nodeRect(segRefs->track, &tr) && nodeRect(segRefs->active, &ar) && ar.w > 0.f && ar.h > 0.f;
    const bool snapPill = !hadPillGeom.peek() || !hasPill;
    if (hadPillGeom.peek() != hasPill) hadPillGeom.mutate() = hasPill;
    const Rect targetPill = hasPill ? Rect{ ar.x - tr.x, ar.y - tr.y, ar.w, ar.h } : Rect{};
    const Rect animPill = UseSpringRect(targetPill, SpringSpec::snappy(), SpringOptions{ .snap = snapPill });
    segRefs->track = NodeRef{};
    segRefs->active = NodeRef{};

    auto tv = std::make_shared<SegTrackVisual>();
    tv->bg = dark ? Tok::color(Tk::kColorBgPage) : Tok::color(Tk::kColorBgHover);
    tv->border = Tok::color(Tk::kColorBorderLight);
    tv->pillBg = Tok::color(Tk::kColorBgCard);
    tv->pillBorder = Tok::color(Tk::kColorBorderLight);
    tv->radius = outerR;
    tv->pillRadius = std::max(3.f, outerR - inset);
    tv->dark = dark;
    tv->hasPill = hasPill;
    tv->pillLocal = animPill;

    const bool vertical = props.direction == Orientation::Vertical;
    Modifier rm = std::move(m);
    rm.padding(inset).gapSize(2.f).alignItems(vertical ? Align::Stretch : Align::Center);
    if (!vertical) rm.fixedHeight(trackH);
    if (props.block && !(rm.set & kModWidth)) rm.growWeight(1.f);

    Semantics segRootSem;
    segRootSem.role = Role::TabList;
    segRootSem.disabled = props.disabled;

    auto segMeta = std::make_shared<std::vector<NavMeta>>();
    segMeta->reserve(options.size());
    int activeSegIdx = -1;
    for (size_t idx = 0; idx < options.size(); ++idx) {
        const bool optDisabled = props.disabled || options[idx].disabled;
        segMeta->push_back(NavMeta{ options[idx].value, optDisabled });
        if (options[idx].value == props.value && !optDisabled) activeSegIdx = static_cast<int>(idx);
    }
    const int segFocusStop = activeSegIdx >= 0 ? activeSegIdx : edgeEnabledMeta(*segMeta, false);
    auto segItemRefs = std::make_shared<std::vector<NodeRef>>(options.size());

    EmitSpec root;
    root.kind = ComponentKind::Segmented;
    root.layout = vertical ? LayoutKind::Column : LayoutKind::Row;
    root.visual = tv;
    root.draw = drawSegTrack;
    root.semantics = &segRootSem;
    segRefs->track = Emit(root, std::move(rm), [&] {
        for (size_t idx = 0; idx < options.size(); ++idx) {
            const SegmentedOption& opt = options[idx];
            const bool optDisabled = props.disabled || opt.disabled;
            const bool active = opt.value == props.value;
            auto iv = std::make_shared<SegItemVisual>();
            iv->label = opt.label;
            iv->iconName = opt.iconName;
            iv->font = Tok::font(Tk::kFontBase);
            iv->font.size = fontSz;
            iv->font.weight = static_cast<int>(Tok::number(active ? Tk::kFontWeightMedium : Tk::kFontWeightNormal));
            iv->font.lineHeight = 0.f;
            iv->active = active;
            iv->disabled = optDisabled;
            iv->slidingPill = hasPill;
            iv->radius = std::max(3.f, outerR - inset);
            iv->height = itemH;
            iv->padX = padX;
            iv->activeBg = Tok::color(Tk::kColorBgCard);
            iv->hoverBg = dark ? Tok::color(Tk::kColorBgHover) : Tok::color(Tk::kColorBgCard).withAlpha(0.65f);
            iv->activeBorder = Tok::color(Tk::kColorBorderLight);
            iv->fgActive = Tok::color(Tk::kColorTextPrimary);
            iv->fgNormal = Tok::color(Tk::kColorTextSecondary);
            iv->fgDisabled = Tok::color(Tk::kColorTextDisabled);

            Modifier im;
            if (props.block && !vertical) im.growWeight(1.f);
            applyCursor(im, optDisabled);

            std::wstring val = opt.value;
            auto onChange = props.onChange;
            Semantics itemSem;
            itemSem.role = Role::Radio;
            itemSem.label = opt.label;
            itemSem.selectable = true;
            itemSem.selected = active;
            itemSem.disabled = optDisabled;
            itemSem.focusable = !optDisabled;
            itemSem.setSize = static_cast<int32_t>(options.size());
            itemSem.posInSet = static_cast<int32_t>(idx) + 1;
            if (!optDisabled && onChange) {
                itemSem.select = [onChange, val] { onChange(val); };
                itemSem.invoke = itemSem.select;
            }

            const int index = static_cast<int>(idx);
            EmitSpec is;
            is.kind = ComponentKind::Segmented;
            is.visual = iv;
            is.measure = measureSegItem;
            is.draw = drawSegItem;
            is.interactionPaint = optDisabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
            is.focusable = !optDisabled && index == segFocusStop;
            is.semantics = &itemSem;
            EventFn clickFn = makeClickHandler([onChange, val] {
                if (onChange) onChange(val);
            });
            is.onEvent = disabledGuard(optDisabled, [onChange, val, clickFn, index, vertical,
                                                     meta = segMeta, refs = segItemRefs](Event& e) -> bool {
                if (e.type == EventType::KeyDown) {
                    if (e.vk == Key::kEnter || e.vk == Key::kSpace) {
                        if (!e.repeat && onChange) onChange(val);
                        e.stop();
                        return true;
                    }
                    const bool back = vertical ? (e.vk == Key::kUp) : (e.vk == Key::kLeft);
                    const bool fwd = vertical ? (e.vk == Key::kDown) : (e.vk == Key::kRight);
                    int target = -1;
                    if (back) target = nextEnabledMeta(*meta, index, -1);
                    else if (fwd) target = nextEnabledMeta(*meta, index, 1);
                    else if (e.vk == Key::kHome) target = edgeEnabledMeta(*meta, false);
                    else if (e.vk == Key::kEnd) target = edgeEnabledMeta(*meta, true);
                    if (target >= 0) {
                        if (target < static_cast<int>(refs->size())) requestFocus((*refs)[static_cast<size_t>(target)], true);
                        if (onChange) onChange((*meta)[static_cast<size_t>(target)].key);
                        e.stop();
                        return true;
                    }
                    return false;
                }
                return clickFn(e);
            });
            NodeRef itemRef;
            Key(static_cast<uint64_t>(std::hash<std::wstring>{}(opt.value)) + 1u,
                [&] { itemRef = Emit(is, std::move(im)); });
            (*segItemRefs)[idx] = itemRef;
            if (active) segRefs->active = itemRef;
        }
    });
}

}  // namespace el::ui
