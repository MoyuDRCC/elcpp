// DesktopMenuBar 实现：顶栏横排下拉菜单，支持展开期滑过切换、键盘方向键导航、勾选态与多级子菜单。
#include "el/widgets/menu_bar.h"

#include "el/core/input.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "shadow.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {
namespace {

constexpr float kBarItemPadX = 10.f;
constexpr float kPopupItemH = 28.f;
constexpr float kPopupPad = 4.f;
constexpr float kDividerH = 9.f;

struct TopBarVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    bool open = false;
    bool disabled = false;
};

Size measureTopItem(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TopBarVisual*>(raw);
    const float w = measureText(v.label, v.font, kInfinity, false).w + kBarItemPadX * 2.f;
    return { w, v.bounds.h > 0.f ? v.bounds.h : 28.f };
}

void drawTopItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TopBarVisual*>(raw);
    const bool hot = !v.disabled && ((v.state & kHover) != 0);
    if (v.open || hot) {
        const Color bg = v.open ? Tok::color(Tk::kColorBgHover).mix(Tok::color(Tk::kColorPrimary), 0.14f)
                                : Tok::color(Tk::kColorBgHover);
        const Rect ir{ v.bounds.x + 1.f, v.bounds.y + 2.f,
                       std::max(0.f, v.bounds.w - 2.f), std::max(0.f, v.bounds.h - 4.f) };
        c.fillRoundRect(ir, 5.f, bg);
    }
    const Color fg = v.disabled ? Tok::color(Tk::kColorTextDisabled)
                                : (v.open ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorTextPrimary));
    paintText(c, v.label, v.font, v.bounds, fg, Align::Center, false, false);
}

struct PopupRowVisual : VisualBase {
    MenuBarItem item;
    FontSpec font;
    FontSpec hintFont;
    bool subOpen = false;
    float rowH = kPopupItemH;
    float minWidth = 220.f;
};

Size measurePopupRow(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const PopupRowVisual*>(raw);
    float w = 32.f + measureText(v.item.label, v.font, kInfinity, false).w + 24.f;
    if (!v.item.shortcutHint.empty()) {
        w += measureText(v.item.shortcutHint, v.hintFont, kInfinity, false).w + 20.f;
    }
    if (!v.item.children.empty()) w += 16.f;
    w = std::max(w, v.minWidth);
    if (isFinite(c.maxW) && c.minW >= c.maxW) w = c.maxW;
    return { w, v.rowH };
}

float measurePopupPanelWidth(const std::vector<MenuBarItem>& items, const FontSpec& font,
                             const FontSpec& hintFont, float minWidth) {
    float maxW = std::max(120.f, minWidth);
    for (const MenuBarItem& item : items) {
        float w = 32.f + measureText(item.label, font, kInfinity, false).w + 24.f;
        if (!item.shortcutHint.empty()) {
            w += measureText(item.shortcutHint, hintFont, kInfinity, false).w + 20.f;
        }
        if (!item.children.empty()) w += 16.f;
        maxW = std::max(maxW, w);
    }
    return maxW;
}

void drawPopupRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PopupRowVisual*>(raw);
    const bool hot = !v.item.disabled && (v.subOpen || (v.state & kHover) != 0);
    if (hot) {
        const Rect hr{ v.bounds.x + 2.f, v.bounds.y + 1.f,
                       std::max(0.f, v.bounds.w - 4.f), std::max(0.f, v.bounds.h - 2.f) };
        c.fillRoundRect(hr, 5.f, Tok::color(Tk::kColorPrimary).withAlpha(0.14f));
    }
    const Color fg = v.item.disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextPrimary);
    const Color hintFg = Tok::color(Tk::kColorTextSecondary);
    const float iconX = v.bounds.x + 10.f;
    const Rect ir{ iconX, v.bounds.y + (v.bounds.h - 14.f) * 0.5f, 14.f, 14.f };
    if (v.item.checkable && v.item.checked) {
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconCheck).c_str() }, ir, Tok::color(Tk::kColorPrimary));
    } else if (!v.item.iconName.empty()) {
        c.drawSvg(SvgRef{ v.item.iconName.c_str() }, ir, fg);
    }

    float rightCursor = v.bounds.right() - 10.f;
    if (!v.item.children.empty()) {
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconChevronRight).c_str() },
                  Rect{ rightCursor - 12.f, v.bounds.y + (v.bounds.h - 12.f) * 0.5f, 12.f, 12.f }, hintFg);
        rightCursor -= 18.f;
    }
    if (!v.item.shortcutHint.empty()) {
        const float hw = measureText(v.item.shortcutHint, v.hintFont, kInfinity, false).w;
        paintText(c, v.item.shortcutHint, v.hintFont,
                  Rect{ rightCursor - hw, v.bounds.y, hw, v.bounds.h }, hintFg, Align::End, false, false);
        rightCursor -= (hw + 14.f);
    }
    const float labelX = v.bounds.x + 30.f;
    paintText(c, v.item.label, v.font,
              Rect{ labelX, v.bounds.y, std::max(0.f, rightCursor - labelX), v.bounds.h },
              fg, Align::Start, false, true);
}

struct MenuBarPanelVisual : VisualBase {
    float radius = 8.f;
};

void drawMenuBarPanel(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const MenuBarPanelVisual*>(raw);
    const bool dark = Theme::current().dark();
    detail::drawSoftShadow(c, v.bounds, v.radius, dark, detail::kFloatingShadow);
    const Color card = Tok::color(Tk::kColorBgCard);
    const Color surface = dark ? card.mix(Tok::color(Tk::kColorBgHover).compositeOver(card), 0.35f) : card;
    c.fillRoundRect(v.bounds, v.radius, surface);
    c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderBase), Tok::number(Tk::kBorderWidth));
}

int stepMenuIndex(const std::vector<MenuBarItem>& items, int cur, int delta) {
    if (items.empty()) return -1;
    const int n = static_cast<int>(items.size());
    int pos = (cur < 0 || cur >= n) ? (delta >= 0 ? -1 : 0) : cur;
    for (int k = 0; k < n; ++k) {
        pos = (pos + delta + n) % n;
        if (!items[static_cast<size_t>(pos)].disabled) return pos;
    }
    return -1;
}

void emitPopupPanel(const std::vector<MenuBarItem>& items,
                    NodeRef anchor,
                    Placement placement,
                    float minWidth,
                    int depth,
                    const std::function<void(const MenuBarItem&)>& onInvoke,
                    const std::function<void()>& onDismissAll,
                    const std::function<void()>& onCloseSub,
                    const std::function<void(int delta)>& onStepTop) {
    auto activeIdx = UseStateInit<int>([&] { return stepMenuIndex(items, -1, 1); });
    auto subIdx = UseState<int>(-1);
    auto focusDone = UseState<bool>(false);
    auto subAnchor = UseMemo<NodeRef>(0, [] { return NodeRef{}; });
    const int curActive = activeIdx.get();
    const int curSub = subIdx.get();

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown)) + depth * 2;
    os.placement = placement;
    os.anchor = anchor.p;
    os.margin = depth == 0 ? 4.f : 2.f;
    os.dismissOnOutsideClick = (depth == 0);
    os.dismissIgnoreAnchor = true;
    os.onDismiss = onDismissAll;

    auto panelVis = std::make_shared<MenuBarPanelVisual>();
    panelVis->radius = Tok::number(Tk::kRadiusMd);

    EmitSpec panel;
    panel.layout = LayoutKind::Column;
    panel.visual = panelVis;
    panel.draw = drawMenuBarPanel;

    EmitSpec keyWrap;
    keyWrap.layout = LayoutKind::Column;
    keyWrap.focusable = true;
    keyWrap.captureKeys = true;
    keyWrap.customFocusRing = true;
    keyWrap.onEvent = [&, items, curActive, activeIdx, subIdx, onInvoke, onDismissAll, onCloseSub,
                       onStepTop](Event& e) mutable -> bool {
        if (e.type != EventType::KeyDown) return false;
        if (e.vk == Key::kDown) {
            const int nxt = stepMenuIndex(items, curActive, 1);
            if (nxt >= 0) {
                activeIdx.set(nxt);
                subIdx.set(-1);
            }
            e.stop();
            return true;
        }
        if (e.vk == Key::kUp) {
            const int prv = stepMenuIndex(items, curActive, -1);
            if (prv >= 0) {
                activeIdx.set(prv);
                subIdx.set(-1);
            }
            e.stop();
            return true;
        }
        if (e.vk == Key::kRight) {
            if (curActive >= 0 && static_cast<size_t>(curActive) < items.size() &&
                !items[static_cast<size_t>(curActive)].disabled &&
                !items[static_cast<size_t>(curActive)].children.empty()) {
                subIdx.set(curActive);
            } else if (onStepTop) {
                onStepTop(1);
            }
            e.stop();
            return true;
        }
        if (e.vk == Key::kLeft) {
            if (onCloseSub) onCloseSub();
            else if (onStepTop) onStepTop(-1);
            e.stop();
            return true;
        }
        if (e.vk == Key::kEnter || e.vk == Key::kSpace) {
            if (curActive >= 0 && static_cast<size_t>(curActive) < items.size()) {
                const MenuBarItem& curItem = items[static_cast<size_t>(curActive)];
                if (!curItem.disabled) {
                    if (!curItem.children.empty()) subIdx.set(curActive);
                    else onInvoke(curItem);
                }
            }
            e.stop();
            return true;
        }
        if (e.vk == Key::kEscape) {
            if (onCloseSub) onCloseSub();
            else if (onDismissAll) onDismissAll();
            e.stop();
            return true;
        }
        return false;
    };
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(Tk::kFontSizeSm);
    FontSpec hf = f;
    hf.size = Tok::number(Tk::kFontSizeXs);
    const float itemW = measurePopupPanelWidth(items, f, hf, minWidth);
    Modifier pm = Mod().padding(kPopupPad).fixedWidth(itemW + kPopupPad * 2.f);

    NodeRef panelNode{};
    EmitOverlay(os, panel, std::move(pm), [&] {
        panelNode = Emit(keyWrap, Mod().fixedWidth(itemW), [&] {
            for (size_t i = 0; i < items.size(); ++i) {
                const MenuBarItem& item = items[i];
                if (item.divided && i > 0) {
                    Box(Mod().fixedHeight(kDividerH).fixedWidth(itemW).padding(Edges{ 8.f, 4.f, 8.f, 4.f }), [&] {
                        Box(Mod().fixedHeight(1.f).fillMaxWidth().background(Tok::color(Tk::kColorBorderBase)));
                    });
                }
                auto rvis = std::make_shared<PopupRowVisual>();
                rvis->item = item;
                rvis->font = f;
                rvis->hintFont = hf;
                rvis->subOpen = (curSub == static_cast<int>(i)) || (curActive == static_cast<int>(i));
                rvis->minWidth = itemW;

            EmitSpec rspec;
            rspec.visual = rvis;
            rspec.measure = measurePopupRow;
            rspec.draw = drawPopupRow;
            rspec.interactionPaint = item.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
            rspec.onEvent = [item, idx = static_cast<int>(i), activeIdx, subIdx, onInvoke](Event& e) mutable -> bool {
                if (item.disabled) return false;
                if (e.type == EventType::PointerEnter) {
                    if (activeIdx.peek() != idx) activeIdx.set(idx);
                    const int next = item.children.empty() ? -1 : idx;
                    if (subIdx.peek() != next) subIdx.set(next);
                    return false;
                }
                if (e.type == EventType::PointerUp && e.button == 0 && e.insideBounds()) {
                    if (item.children.empty()) {
                        onInvoke(item);
                    } else {
                        subIdx.set(idx);
                    }
                    e.stop();
                    return true;
                }
                if (e.type == EventType::PointerDown && e.button == 0) {
                    e.stop();
                    return true;
                }
                return false;
            };

            NodeRef rowRef = Emit(rspec, Mod().fixedWidth(itemW).cursorShape(CursorShape::Hand));
            if (curSub == static_cast<int>(i) && !item.children.empty()) {
                subAnchor = rowRef;
            }
        }
        if (curSub >= 0 && static_cast<size_t>(curSub) < items.size() &&
            !items[static_cast<size_t>(curSub)].children.empty() && subAnchor.valid() && depth < 3) {
            auto closeSub = [subIdx]() mutable { subIdx.set(-1); };
            Key(static_cast<uint64_t>(curSub) + 1000ull, [&] {
                emitPopupPanel(items[static_cast<size_t>(curSub)].children,
                               subAnchor, Placement::RightStart, minWidth, depth + 1,
                               onInvoke, onDismissAll, closeSub, {});
            });
        }
        });
    });
    if (!focusDone.peek() && panelNode.valid() && curSub < 0) {
        focusDone.mutate() = true;
        postDelayed(0.0, [panelNode] { requestFocus(panelNode, true); });
    }
}

}  // namespace

void DesktopMenuBar(const DesktopMenuBarProps& props, Modifier m) {
    if (!props.items || props.items->empty()) return;
    const auto& items = *props.items;
    auto openIdx = UseState<int>(-1);
    auto barAnchors = UseMemo<std::vector<NodeRef>>(0, [] { return std::vector<NodeRef>{}; });
    const int curOpen = openIdx.get();
    barAnchors.assign(items.size(), NodeRef{});

    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(Tk::kFontSizeSm);

    Row(std::move(m).fixedHeight(props.height).alignItems(Align::Center).gapSize(2.f), [&] {
        for (size_t i = 0; i < items.size(); ++i) {
            const MenuBarItem& top = items[i];
            auto vis = std::make_shared<TopBarVisual>();
            vis->label = top.label;
            vis->font = f;
            vis->open = (curOpen == static_cast<int>(i));
            vis->disabled = top.disabled;

            EmitSpec sp;
            sp.visual = vis;
            sp.measure = measureTopItem;
            sp.draw = drawTopItem;
            sp.interactionPaint = top.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
            sp.onEvent = [idx = static_cast<int>(i), top, openIdx, onCmd = props.onCommand](Event& e) mutable -> bool {
                if (top.disabled) return false;
                if (e.type == EventType::PointerDown && e.button == 0) {
                    if (top.children.empty()) {
                        openIdx.set(-1);
                        if (top.onTrigger) top.onTrigger();
                        if (onCmd) onCmd(top.key);
                    } else {
                        openIdx.set(openIdx.peek() == idx ? -1 : idx);
                    }
                    e.stop();
                    return true;
                }
                // 任一菜单已展开时，指针滑入相邻顶栏项立即无缝切换子菜单
                if (e.type == EventType::PointerEnter && openIdx.peek() >= 0 && openIdx.peek() != idx) {
                    if (!top.children.empty()) openIdx.set(idx);
                    return false;
                }
                return false;
            };
            barAnchors[i] = Emit(sp, Mod().fixedHeight(props.height - 4.f).cursorShape(CursorShape::Hand));
        }
    });

    if (curOpen >= 0 && static_cast<size_t>(curOpen) < items.size() &&
        !items[static_cast<size_t>(curOpen)].children.empty() &&
        barAnchors[static_cast<size_t>(curOpen)].valid()) {
        auto onInvoke = [openIdx, onCmd = props.onCommand](const MenuBarItem& item) mutable {
            openIdx.set(-1);
            if (item.onTrigger) item.onTrigger();
            if (onCmd) onCmd(item.key);
        };
        auto onDismiss = [openIdx]() mutable { openIdx.set(-1); };
        auto onStepTop = [openIdx, &items](int delta) mutable {
            const int n = static_cast<int>(items.size());
            int cur = openIdx.peek();
            for (int k = 0; k < n; ++k) {
                cur = (cur + delta + n) % n;
                if (!items[static_cast<size_t>(cur)].disabled && !items[static_cast<size_t>(cur)].children.empty()) {
                    openIdx.set(cur);
                    return;
                }
            }
        };
        Key(static_cast<uint64_t>(curOpen) + 1ull, [&] {
            emitPopupPanel(items[static_cast<size_t>(curOpen)].children,
                           barAnchors[static_cast<size_t>(curOpen)],
                           Placement::BelowStart, props.minPopupWidth, 0, onInvoke, onDismiss, {}, onStepTop);
        });
    }
}

}  // namespace el::ui
