// 气泡确认：支持自适应/固定宽度、图标定制、自定义 actions 插槽与本地化文案（element-plus Popconfirm）。
#include "el/widgets/popconfirm.h"

#include "el/core/locale.h"
#include "el/core/tokens.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

namespace el::ui {
namespace {

// 按钮与标题共用的内边距：与 Popover 面板的 padding(space.md + 2) 一致
float panelPadding() { return Tok::number(Tk::kSpaceMd) + 2.f; }

// 面板宽度：显式指定优先，否则按标题与按钮行的较宽者自适应
float popconfirmWidth(const PopconfirmProps& props, std::wstring_view confirmLabel, std::wstring_view cancelLabel) {
    if (props.width > 0.f) return std::max(150.f, props.width);

    FontSpec titleFont = Tok::font(Tk::kFontBase);
    titleFont.lineHeight = 0.f;
    const auto textWidth = [](std::wstring_view text, const FontSpec& font) {
        return text.empty() ? 0.f : measureText(std::wstring(text), font, kInfinity, false).w;
    };

    FontSpec buttonFont = titleFont;
    buttonFont.size = Tok::number(Tk::kFontSizeXs);
    buttonFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    const float padX = Tok::number(Tk::kControlPaddingXSm) + 2.f;
    const auto buttonWidth = [&](std::wstring_view label) {
        return std::max(48.f, padX * 2.f + textWidth(label, buttonFont));
    };

    const float footer = buttonWidth(cancelLabel) + buttonWidth(confirmLabel) + Tok::number(Tk::kButtonGap);
    const float iconSpace = props.hideIcon ? 0.f : (Tok::number(Tk::kIconMd) + Tok::number(Tk::kSpaceSm));
    const float titleRow = textWidth(props.title, titleFont) + iconSpace;
    const float content = std::max(titleRow, footer);
    return std::clamp(content + panelPadding() * 2.f, 168.f, Tok::number(Tk::kPopoverMaxWidth));
}

}  // namespace

void Popconfirm(const PopconfirmProps& props, Slot trigger) {
    // 非受控开合态由 Popconfirm 自身持有：彻底消除异步 onReady 交付的首帧竞态（12 §1）
    auto localOpen = UseState<bool>(false);
    const bool controlled = props.open != nullptr;
    if (!controlled && props.disabled && localOpen.peek()) {
        localOpen.mutate() = false;
    }
    const bool curOpen = !props.disabled && (controlled ? *props.open : localOpen.get());

    const Locale& loc = locale();
    const std::wstring_view confirmLabel = props.confirmText.empty() ? std::wstring_view(loc.confirm)
                                                                     : props.confirmText;
    const std::wstring_view cancelLabel = props.cancelText.empty() ? std::wstring_view(loc.cancel) : props.cancelText;

    const std::function<void()> confirmCb = props.onConfirm;
    const std::function<void()> cancelCb = props.onCancel;
    const std::function<void(bool)> onOpenChange = props.onOpenChange;

    auto makeAction = [localOpen, controlled, onOpenChange](std::function<void()> cb) {
        return [localOpen, controlled, onOpenChange, cb = std::move(cb)] {
            if (!controlled) {
                if (!localOpen.valid() || !localOpen.peek()) return;
                localOpen.set(false);
            }
            if (onOpenChange) onOpenChange(false);
            if (cb) cb();
        };
    };
    const std::function<void()> doConfirm = makeAction(confirmCb);
    const std::function<void()> doCancel = makeAction(cancelCb);

    const float width = popconfirmWidth(props, confirmLabel, cancelLabel);
    const float inner = width - panelPadding() * 2.f;
    const bool darkEffect = props.effect == TooltipEffect::Dark;

    PopoverProps pop;
    pop.placement = props.placement;
    pop.trigger = PopoverTrigger::Click;
    pop.open = &curOpen;
    pop.disabled = props.disabled;
    pop.showArrow = props.showArrow;
    pop.effect = props.effect;
    pop.hideAfter = props.hideAfter;
    pop.onOpenChange = [localOpen, controlled, onOpenChange](bool next) {
        if (!controlled) localOpen.set(next);
        if (onOpenChange) onOpenChange(next);
    };
    pop.width = width;

    Popover(pop, std::move(trigger), [&] {
        Row(Modifier{}.fixedWidth(inner).gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
            if (!props.hideIcon) {
                IconProps ic;
                ic.icon = Tk::kIconWarning;
                ic.size = Tok::number(Tk::kIconMd);
                ic.color = props.danger ? Tk::kColorDanger : Tk::kColorWarning;
                ic.name = props.iconName;
                if (props.iconColor.a() > 0) ic.customColor = props.iconColor;
                Icon(ic, Modifier{}.padding(Edges{ 0.f, 2.f, 0.f, 0.f }));
            }
            Text(TextProps{ props.title, Tk::kFontBase,
                            darkEffect ? Tk::kTooltipText : Tk::kColorTextPrimary, 0, false, true, Align::Start },
                 Modifier{}.growWeight(1.f));
        });
        Row(Modifier{}.fixedWidth(inner).justifyContent(Justify::End).gapSize(Tok::number(Tk::kButtonGap)), [&] {
            if (props.actions) {
                props.actions(doConfirm, doCancel);
            } else {
                Button(ButtonProps{ .label = cancelLabel,
                                    .type = props.cancelButtonType,
                                    .size = ControlSize::Sm,
                                    .onClick = doCancel });
                Button(ButtonProps{ .label = confirmLabel,
                                    .type = props.danger ? ButtonType::Danger : props.type,
                                    .size = ControlSize::Sm,
                                    .onClick = doConfirm });
            }
        });
    });
}

}  // namespace el::ui
