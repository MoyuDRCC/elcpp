// ActionToolbar 实现：统一排列分组工具按钮、切换开关、Split 下拉按钮与弹性间距。
#include "el/widgets/toolbar.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <memory>

namespace el::ui {
namespace {

struct ToolBtnVisual : VisualBase {
    ToolbarItem item;
    FontSpec font;
    float btnH = 26.f;
};

Size measureToolBtn(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const ToolBtnVisual*>(raw);
    float w = 8.f;
    if (!v.item.iconName.empty()) w += 15.f;
    if (v.item.showLabel && !v.item.label.empty()) {
        if (!v.item.iconName.empty()) w += 5.f;
        w += measureText(v.item.label, v.font, kInfinity, false).w;
    }
    w = std::max(w, v.btnH);
    return { w, v.btnH };
}

void paintToolBtn(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ToolBtnVisual*>(raw);
    const bool hot = !v.item.disabled && ((v.state & kHover) != 0);
    const bool active = !v.item.disabled && ((v.state & kActive) != 0);
    const Color primary = Tok::color(Tk::kColorPrimary);
    if (v.item.checked) {
        c.fillRoundRect(v.bounds, 5.f, primary.withAlpha(0.16f));
    } else if (active) {
        c.fillRoundRect(v.bounds, 5.f, Tok::color(Tk::kColorBgHover));
    } else if (hot) {
        c.fillRoundRect(v.bounds, 5.f, Tok::color(Tk::kColorBgHover).withAlpha(0.85f));
    }
    Color fg = v.item.disabled ? Tok::color(Tk::kColorTextDisabled)
                               : (v.item.checked ? primary : Tok::color(Tk::kColorTextPrimary));
    Color iconFg = v.item.iconColor.a() > 0 && !v.item.disabled ? v.item.iconColor : fg;
    float x = v.bounds.x + 5.f;
    if (!v.item.showLabel || v.item.label.empty()) {
        if (!v.item.iconName.empty()) {
            const Rect ir{ v.bounds.x + (v.bounds.w - 15.f) * 0.5f, v.bounds.y + (v.bounds.h - 15.f) * 0.5f, 15.f, 15.f };
            c.drawSvg(SvgRef{ v.item.iconName.c_str() }, ir, iconFg);
        }
        return;
    }
    if (!v.item.iconName.empty()) {
        const Rect ir{ x, v.bounds.y + (v.bounds.h - 14.f) * 0.5f, 14.f, 14.f };
        c.drawSvg(SvgRef{ v.item.iconName.c_str() }, ir, iconFg);
        x += 19.f;
    }
    paintText(c, v.item.label, v.font,
              Rect{ x, v.bounds.y, std::max(0.f, v.bounds.right() - 5.f - x), v.bounds.h },
              fg, Align::Start, false, true);
}

}  // namespace

void ActionToolbar(const ActionToolbarProps& props, Modifier m) {
    if (!props.items) return;
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(Tk::kFontSizeXs);

    Row(std::move(m).fixedHeight(props.height).alignItems(Align::Center).gapSize(4.f)
                    .padding(Edges{ 6.f, 0.f, 6.f, 0.f }),
        [&] {
            for (size_t i = 0; i < props.items->size(); ++i) {
                const ToolbarItem& item = (*props.items)[i];
                if (item.kind == ToolbarItemKind::Separator) {
                    Box(Mod().fixedWidth(1.f).fixedHeight(std::max(10.f, props.buttonSize - 8.f))
                             .margin(Edges{ 3.f, 0.f, 3.f, 0.f })
                             .background(Tok::color(Tk::kColorBorderBase)));
                    continue;
                }
                if (item.kind == ToolbarItemKind::Spacer) {
                    Box(Mod().growWeight(1.f));
                    continue;
                }

                auto vis = std::make_shared<ToolBtnVisual>();
                vis->item = item;
                vis->font = f;
                vis->btnH = props.buttonSize;

                EmitSpec sp;
                sp.visual = vis;
                sp.measure = measureToolBtn;
                sp.draw = paintToolBtn;
                sp.interactionPaint = item.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
                sp.focusable = !item.disabled && (item.onClick || props.onAction);
                if (!item.disabled && (item.onClick || props.onAction)) {
                    sp.onEvent = makeActivatableHandler([onSelf = item.onClick, onAct = props.onAction,
                                                         key = item.key]() {
                        if (onSelf) onSelf();
                        if (onAct) onAct(key);
                    });
                }

                auto emitBtn = [&] {
                    Emit(sp, Mod().fixedHeight(props.buttonSize)
                                  .cursorShape(item.disabled ? CursorShape::NotAllowed : CursorShape::Hand));
                };

                if (item.kind == ToolbarItemKind::SplitButton && !item.dropdownItems.empty()) {
                    Key(static_cast<uint64_t>(i) + 1u, [&] {
                        Row(Mod().alignItems(Align::Center).gapSize(1.f), [&] {
                            emitBtn();
                            auto& cachedItems = UseMemo<std::vector<DropdownItem>>(
                                0u, [] { return std::vector<DropdownItem>{}; });
                            cachedItems = item.dropdownItems;
                            DropdownProps dp;
                            dp.items = &cachedItems;
                            dp.trigger = DropdownTrigger::Click;
                            dp.placement = Placement::BelowStart;
                            dp.onCommand = item.onDropdownCommand;
                            Dropdown(dp, [&] {
                                Box(Mod().fixedWidth(16.f).fixedHeight(props.buttonSize)
                                         .alignItems(Align::Center).justifyContent(Justify::Center)
                                         .radius(4.f).cursorShape(CursorShape::Hand),
                                    [&] {
                                        Icon(IconProps{ .size = 11.f, .color = Tk::kColorTextSecondary, .name = L"chevron-down" });
                                    });
                            });
                        });
                    });
                } else if (!item.tooltip.empty()) {
                    Tooltip(TooltipProps{ .text = item.tooltip, .placement = Placement::BelowCenter }, emitBtn);
                } else {
                    emitBtn();
                }
            }
        });
}

}  // namespace el::ui
