// 生成物：由 tools/gen_tokens 从 themes/base.json + themes/dark.json 生成，请勿手改。
// 名称规则见 16 §10：点分小写段，段内 camelCase；图标名允许连字符。
#pragma once

#include <cstdint>

namespace el {

using TokenId = uint16_t;
inline constexpr TokenId kInvalidToken = 0xFFFF;

enum class TokenType : uint8_t { Color, Number, Font, Text };

struct TokenDef {
    const char* name;
    TokenType type;
};

inline constexpr TokenDef kTokenDefs[] = {
    { "color.primary", TokenType::Color },
    { "color.primary.hover", TokenType::Color },
    { "color.primary.active", TokenType::Color },
    { "color.primary.subtle", TokenType::Color },
    { "color.success", TokenType::Color },
    { "color.success.subtle", TokenType::Color },
    { "color.warning", TokenType::Color },
    { "color.warning.subtle", TokenType::Color },
    { "color.danger", TokenType::Color },
    { "color.danger.subtle", TokenType::Color },
    { "color.info", TokenType::Color },
    { "color.text.primary", TokenType::Color },
    { "color.text.regular", TokenType::Color },
    { "color.text.secondary", TokenType::Color },
    { "color.text.placeholder", TokenType::Color },
    { "color.text.disabled", TokenType::Color },
    { "color.text.onPrimary", TokenType::Color },
    { "color.text.link", TokenType::Color },
    { "color.bg.page", TokenType::Color },
    { "color.bg.card", TokenType::Color },
    { "color.bg.hover", TokenType::Color },
    { "color.bg.active", TokenType::Color },
    { "color.mask", TokenType::Color },
    { "color.border.base", TokenType::Color },
    { "color.border.light", TokenType::Color },
    { "color.border.lighter", TokenType::Color },
    { "color.border.focus", TokenType::Color },
    { "color.selection.bg", TokenType::Color },
    { "color.composition.underline", TokenType::Color },
    { "space.xs", TokenType::Number },
    { "space.sm", TokenType::Number },
    { "space.md", TokenType::Number },
    { "space.lg", TokenType::Number },
    { "space.xl", TokenType::Number },
    { "radius.sm", TokenType::Number },
    { "radius.md", TokenType::Number },
    { "radius.lg", TokenType::Number },
    { "radius.round", TokenType::Number },
    { "control.height.sm", TokenType::Number },
    { "control.height.md", TokenType::Number },
    { "control.height.lg", TokenType::Number },
    { "control.padding.x.sm", TokenType::Number },
    { "control.padding.x.md", TokenType::Number },
    { "control.padding.x.lg", TokenType::Number },
    { "icon.sm", TokenType::Number },
    { "icon.md", TokenType::Number },
    { "icon.lg", TokenType::Number },
    { "border.width", TokenType::Number },
    { "focus.ring.width", TokenType::Number },
    { "font.family.base", TokenType::Text },
    { "font.family.mono", TokenType::Text },
    { "font.size.xs", TokenType::Number },
    { "font.size.sm", TokenType::Number },
    { "font.size.base", TokenType::Number },
    { "font.size.lg", TokenType::Number },
    { "font.size.xl", TokenType::Number },
    { "font.weight.normal", TokenType::Number },
    { "font.weight.medium", TokenType::Number },
    { "font.weight.semibold", TokenType::Number },
    { "font.lineHeight.sm", TokenType::Number },
    { "font.lineHeight.base", TokenType::Number },
    { "font.lineHeight.lg", TokenType::Number },
    { "font.base", TokenType::Font },
    { "font.mono", TokenType::Font },
    { "text.antialias", TokenType::Text },
    { "motion.fast", TokenType::Number },
    { "motion.base", TokenType::Number },
    { "motion.slow", TokenType::Number },
    { "motion.easing.standard", TokenType::Text },
    { "motion.easing.enter", TokenType::Text },
    { "motion.easing.exit", TokenType::Text },
    { "z.dropdown", TokenType::Number },
    { "z.overlay", TokenType::Number },
    { "z.dialog", TokenType::Number },
    { "z.message", TokenType::Number },
    { "z.tooltip", TokenType::Number },
    { "button.height.sm", TokenType::Number },
    { "button.height.md", TokenType::Number },
    { "button.height.lg", TokenType::Number },
    { "button.padding.x", TokenType::Number },
    { "button.min.width", TokenType::Number },
    { "button.radius", TokenType::Number },
    { "button.gap", TokenType::Number },
    { "link.underline.onHover", TokenType::Number },
    { "input.height", TokenType::Number },
    { "input.padding.x", TokenType::Number },
    { "input.radius", TokenType::Number },
    { "input.border.width", TokenType::Number },
    { "input.border.width.focus", TokenType::Number },
    { "input.textarea.minHeight", TokenType::Number },
    { "checkbox.size", TokenType::Number },
    { "checkbox.radius", TokenType::Number },
    { "checkbox.gap", TokenType::Number },
    { "radio.size", TokenType::Number },
    { "switch.width", TokenType::Number },
    { "switch.height", TokenType::Number },
    { "switch.knob", TokenType::Number },
    { "select.dropdown.maxHeight", TokenType::Number },
    { "select.option.height", TokenType::Number },
    { "select.option.padding.x", TokenType::Number },
    { "select.tag.gap", TokenType::Number },
    { "form.label.width", TokenType::Number },
    { "form.label.gap", TokenType::Number },
    { "form.item.gap", TokenType::Number },
    { "form.error.fontSize", TokenType::Number },
    { "table.header.height", TokenType::Number },
    { "table.row.height", TokenType::Number },
    { "table.cell.padding.x", TokenType::Number },
    { "table.stripe", TokenType::Color },
    { "table.border", TokenType::Color },
    { "dialog.width", TokenType::Number },
    { "dialog.padding", TokenType::Number },
    { "dialog.title.height", TokenType::Number },
    { "tooltip.padding", TokenType::Number },
    { "tooltip.radius", TokenType::Number },
    { "tooltip.bg", TokenType::Color },
    { "tooltip.text", TokenType::Color },
    { "message.padding", TokenType::Number },
    { "message.gap", TokenType::Number },
    { "message.duration", TokenType::Number },
    { "tag.height", TokenType::Number },
    { "tag.padding.x", TokenType::Number },
    { "tag.radius", TokenType::Number },
    { "badge.size", TokenType::Number },
    { "card.padding", TokenType::Number },
    { "card.radius", TokenType::Number },
    { "slider.track.height", TokenType::Number },
    { "slider.thumb.size", TokenType::Number },
    { "popover.maxWidth", TokenType::Number },
    { "pagination.item.size", TokenType::Number },
    { "pagination.item.gap", TokenType::Number },
    { "icon.check", TokenType::Text },
    { "icon.minus", TokenType::Text },
    { "icon.close", TokenType::Text },
    { "icon.search", TokenType::Text },
    { "icon.chevron-left", TokenType::Text },
    { "icon.chevron-down", TokenType::Text },
    { "icon.chevron-right", TokenType::Text },
    { "icon.chevron-up", TokenType::Text },
    { "icon.plus", TokenType::Text },
    { "icon.success", TokenType::Text },
    { "icon.warning", TokenType::Text },
    { "icon.error", TokenType::Text },
    { "icon.info", TokenType::Text },
    { "icon.loading", TokenType::Text },
};
inline constexpr uint16_t kTokenCount = 145;

// 亮 / 暗两套默认值（主题文件只描述差异）
inline constexpr const char* kTokenDefaultsLight[] = {
    "#4A6682",
    "#3E5873",
    "#334A61",
    "#EBF0F5",
    "#16A34A",
    "#ECFDF3",
    "#D97706",
    "#FFFBEB",
    "#DC2626",
    "#FEF2F2",
    "#64748B",
    "#141A21",
    "#3B4552",
    "#647282",
    "#94A0B0",
    "#B6C0CC",
    "#FFFFFF",
    "@color.primary",
    "#F5F7FA",
    "#FFFFFF",
    "#EDF1F6",
    "#E1E7F0",
    "#0F161F48",
    "#CFD7E2",
    "#E2E8F0",
    "#ECF0F5",
    "@color.primary",
    "#D6E2EE",
    "@color.primary",
    "4",
    "8",
    "12",
    "16",
    "24",
    "4",
    "6",
    "8",
    "999",
    "26",
    "30",
    "36",
    "8",
    "10",
    "14",
    "14",
    "16",
    "20",
    "1",
    "2",
    "Microsoft YaHei UI",
    "Cascadia Mono",
    "12",
    "12.5",
    "13",
    "15",
    "18",
    "400",
    "500",
    "600",
    "18",
    "20",
    "24",
    "@font.family.base|@font.size.base|@font.weight.normal|@font.lineHeight.base",
    "@font.family.mono|@font.size.base|@font.weight.normal|@font.lineHeight.base",
    "clearType",
    "140",
    "200",
    "280",
    "0.2,0,0,1",
    "0.05,0.7,0.1,1",
    "0.3,0,0.8,0.15",
    "1000",
    "2000",
    "2100",
    "3000",
    "3100",
    "@control.height.sm",
    "@control.height.md",
    "@control.height.lg",
    "12",
    "56",
    "@radius.md",
    "6",
    "1",
    "@control.height.md",
    "10",
    "@radius.md",
    "@border.width",
    "1",
    "72",
    "15",
    "@radius.sm",
    "8",
    "15",
    "34",
    "18",
    "14",
    "240",
    "30",
    "10",
    "4",
    "88",
    "12",
    "14",
    "@font.size.xs",
    "32",
    "36",
    "12",
    "@color.bg.page",
    "@color.border.light",
    "440",
    "20",
    "44",
    "6",
    "@radius.md",
    "#1B232E",
    "#F5F7FA",
    "12",
    "8",
    "3000",
    "22",
    "7",
    "5",
    "16",
    "16",
    "@radius.lg",
    "4",
    "14",
    "320",
    "32",
    "6",
    "check",
    "minus",
    "close",
    "search",
    "chevron-left",
    "chevron-down",
    "chevron-right",
    "chevron-up",
    "plus",
    "check-circle",
    "warning",
    "error",
    "info",
    "loading",
};
inline constexpr const char* kTokenDefaultsDark[] = {
    "#6082A3",
    "#7294B5",
    "#4F7090",
    "#1E2936",
    "#3ECF8E",
    "#122B22",
    "#F5A623",
    "#2B2112",
    "#E5484D",
    "#2E1619",
    "#8494A7",
    "#EDF1F5",
    "#B9C4D1",
    "#7F8D9E",
    "#5B6778",
    "#455060",
    "#FFFFFF",
    "@color.primary",
    "#10141A",
    "#161B22",
    "#1E2530",
    "#27303E",
    "#0000008C",
    "#323D4D",
    "#242C38",
    "#1C232D",
    "@color.primary",
    "#2A3E54",
    "@color.primary",
    "4",
    "8",
    "12",
    "16",
    "24",
    "4",
    "6",
    "8",
    "999",
    "26",
    "30",
    "36",
    "8",
    "10",
    "14",
    "14",
    "16",
    "20",
    "1",
    "2",
    "Microsoft YaHei UI",
    "Cascadia Mono",
    "12",
    "12.5",
    "13",
    "15",
    "18",
    "400",
    "500",
    "600",
    "18",
    "20",
    "24",
    "@font.family.base|@font.size.base|@font.weight.normal|@font.lineHeight.base",
    "@font.family.mono|@font.size.base|@font.weight.normal|@font.lineHeight.base",
    "grayscale",
    "140",
    "200",
    "280",
    "0.2,0,0,1",
    "0.05,0.7,0.1,1",
    "0.3,0,0.8,0.15",
    "1000",
    "2000",
    "2100",
    "3000",
    "3100",
    "@control.height.sm",
    "@control.height.md",
    "@control.height.lg",
    "12",
    "56",
    "@radius.md",
    "6",
    "1",
    "@control.height.md",
    "10",
    "@radius.md",
    "@border.width",
    "1",
    "72",
    "15",
    "@radius.sm",
    "8",
    "15",
    "34",
    "18",
    "14",
    "240",
    "30",
    "10",
    "4",
    "88",
    "12",
    "14",
    "@font.size.xs",
    "32",
    "36",
    "12",
    "@color.bg.page",
    "@color.border.light",
    "440",
    "20",
    "44",
    "6",
    "@radius.md",
    "#222A36",
    "#EDF1F5",
    "12",
    "8",
    "3000",
    "22",
    "7",
    "5",
    "16",
    "16",
    "@radius.lg",
    "4",
    "14",
    "320",
    "32",
    "6",
    "check",
    "minus",
    "close",
    "search",
    "chevron-left",
    "chevron-down",
    "chevron-right",
    "chevron-up",
    "plus",
    "check-circle",
    "warning",
    "error",
    "info",
    "loading",
};

// 编译期常量：业务与组件代码用它，避免字符串拼写错误（07 §5）
namespace Tk {
inline constexpr TokenId kColorPrimary = 0;
inline constexpr TokenId kColorPrimaryHover = 1;
inline constexpr TokenId kColorPrimaryActive = 2;
inline constexpr TokenId kColorPrimarySubtle = 3;
inline constexpr TokenId kColorSuccess = 4;
inline constexpr TokenId kColorSuccessSubtle = 5;
inline constexpr TokenId kColorWarning = 6;
inline constexpr TokenId kColorWarningSubtle = 7;
inline constexpr TokenId kColorDanger = 8;
inline constexpr TokenId kColorDangerSubtle = 9;
inline constexpr TokenId kColorInfo = 10;
inline constexpr TokenId kColorTextPrimary = 11;
inline constexpr TokenId kColorTextRegular = 12;
inline constexpr TokenId kColorTextSecondary = 13;
inline constexpr TokenId kColorTextPlaceholder = 14;
inline constexpr TokenId kColorTextDisabled = 15;
inline constexpr TokenId kColorTextOnPrimary = 16;
inline constexpr TokenId kColorTextLink = 17;
inline constexpr TokenId kColorBgPage = 18;
inline constexpr TokenId kColorBgCard = 19;
inline constexpr TokenId kColorBgHover = 20;
inline constexpr TokenId kColorBgActive = 21;
inline constexpr TokenId kColorMask = 22;
inline constexpr TokenId kColorBorderBase = 23;
inline constexpr TokenId kColorBorderLight = 24;
inline constexpr TokenId kColorBorderLighter = 25;
inline constexpr TokenId kColorBorderFocus = 26;
inline constexpr TokenId kColorSelectionBg = 27;
inline constexpr TokenId kColorCompositionUnderline = 28;
inline constexpr TokenId kSpaceXs = 29;
inline constexpr TokenId kSpaceSm = 30;
inline constexpr TokenId kSpaceMd = 31;
inline constexpr TokenId kSpaceLg = 32;
inline constexpr TokenId kSpaceXl = 33;
inline constexpr TokenId kRadiusSm = 34;
inline constexpr TokenId kRadiusMd = 35;
inline constexpr TokenId kRadiusLg = 36;
inline constexpr TokenId kRadiusRound = 37;
inline constexpr TokenId kControlHeightSm = 38;
inline constexpr TokenId kControlHeightMd = 39;
inline constexpr TokenId kControlHeightLg = 40;
inline constexpr TokenId kControlPaddingXSm = 41;
inline constexpr TokenId kControlPaddingXMd = 42;
inline constexpr TokenId kControlPaddingXLg = 43;
inline constexpr TokenId kIconSm = 44;
inline constexpr TokenId kIconMd = 45;
inline constexpr TokenId kIconLg = 46;
inline constexpr TokenId kBorderWidth = 47;
inline constexpr TokenId kFocusRingWidth = 48;
inline constexpr TokenId kFontFamilyBase = 49;
inline constexpr TokenId kFontFamilyMono = 50;
inline constexpr TokenId kFontSizeXs = 51;
inline constexpr TokenId kFontSizeSm = 52;
inline constexpr TokenId kFontSizeBase = 53;
inline constexpr TokenId kFontSizeLg = 54;
inline constexpr TokenId kFontSizeXl = 55;
inline constexpr TokenId kFontWeightNormal = 56;
inline constexpr TokenId kFontWeightMedium = 57;
inline constexpr TokenId kFontWeightSemibold = 58;
inline constexpr TokenId kFontLineHeightSm = 59;
inline constexpr TokenId kFontLineHeightBase = 60;
inline constexpr TokenId kFontLineHeightLg = 61;
inline constexpr TokenId kFontBase = 62;
inline constexpr TokenId kFontMono = 63;
inline constexpr TokenId kTextAntialias = 64;
inline constexpr TokenId kMotionFast = 65;
inline constexpr TokenId kMotionBase = 66;
inline constexpr TokenId kMotionSlow = 67;
inline constexpr TokenId kMotionEasingStandard = 68;
inline constexpr TokenId kMotionEasingEnter = 69;
inline constexpr TokenId kMotionEasingExit = 70;
inline constexpr TokenId kZDropdown = 71;
inline constexpr TokenId kZOverlay = 72;
inline constexpr TokenId kZDialog = 73;
inline constexpr TokenId kZMessage = 74;
inline constexpr TokenId kZTooltip = 75;
inline constexpr TokenId kButtonHeightSm = 76;
inline constexpr TokenId kButtonHeightMd = 77;
inline constexpr TokenId kButtonHeightLg = 78;
inline constexpr TokenId kButtonPaddingX = 79;
inline constexpr TokenId kButtonMinWidth = 80;
inline constexpr TokenId kButtonRadius = 81;
inline constexpr TokenId kButtonGap = 82;
inline constexpr TokenId kLinkUnderlineOnHover = 83;
inline constexpr TokenId kInputHeight = 84;
inline constexpr TokenId kInputPaddingX = 85;
inline constexpr TokenId kInputRadius = 86;
inline constexpr TokenId kInputBorderWidth = 87;
inline constexpr TokenId kInputBorderWidthFocus = 88;
inline constexpr TokenId kInputTextareaMinHeight = 89;
inline constexpr TokenId kCheckboxSize = 90;
inline constexpr TokenId kCheckboxRadius = 91;
inline constexpr TokenId kCheckboxGap = 92;
inline constexpr TokenId kRadioSize = 93;
inline constexpr TokenId kSwitchWidth = 94;
inline constexpr TokenId kSwitchHeight = 95;
inline constexpr TokenId kSwitchKnob = 96;
inline constexpr TokenId kSelectDropdownMaxHeight = 97;
inline constexpr TokenId kSelectOptionHeight = 98;
inline constexpr TokenId kSelectOptionPaddingX = 99;
inline constexpr TokenId kSelectTagGap = 100;
inline constexpr TokenId kFormLabelWidth = 101;
inline constexpr TokenId kFormLabelGap = 102;
inline constexpr TokenId kFormItemGap = 103;
inline constexpr TokenId kFormErrorFontSize = 104;
inline constexpr TokenId kTableHeaderHeight = 105;
inline constexpr TokenId kTableRowHeight = 106;
inline constexpr TokenId kTableCellPaddingX = 107;
inline constexpr TokenId kTableStripe = 108;
inline constexpr TokenId kTableBorder = 109;
inline constexpr TokenId kDialogWidth = 110;
inline constexpr TokenId kDialogPadding = 111;
inline constexpr TokenId kDialogTitleHeight = 112;
inline constexpr TokenId kTooltipPadding = 113;
inline constexpr TokenId kTooltipRadius = 114;
inline constexpr TokenId kTooltipBg = 115;
inline constexpr TokenId kTooltipText = 116;
inline constexpr TokenId kMessagePadding = 117;
inline constexpr TokenId kMessageGap = 118;
inline constexpr TokenId kMessageDuration = 119;
inline constexpr TokenId kTagHeight = 120;
inline constexpr TokenId kTagPaddingX = 121;
inline constexpr TokenId kTagRadius = 122;
inline constexpr TokenId kBadgeSize = 123;
inline constexpr TokenId kCardPadding = 124;
inline constexpr TokenId kCardRadius = 125;
inline constexpr TokenId kSliderTrackHeight = 126;
inline constexpr TokenId kSliderThumbSize = 127;
inline constexpr TokenId kPopoverMaxWidth = 128;
inline constexpr TokenId kPaginationItemSize = 129;
inline constexpr TokenId kPaginationItemGap = 130;
inline constexpr TokenId kIconCheck = 131;
inline constexpr TokenId kIconMinus = 132;
inline constexpr TokenId kIconClose = 133;
inline constexpr TokenId kIconSearch = 134;
inline constexpr TokenId kIconChevronLeft = 135;
inline constexpr TokenId kIconChevronDown = 136;
inline constexpr TokenId kIconChevronRight = 137;
inline constexpr TokenId kIconChevronUp = 138;
inline constexpr TokenId kIconPlus = 139;
inline constexpr TokenId kIconSuccess = 140;
inline constexpr TokenId kIconWarning = 141;
inline constexpr TokenId kIconError = 142;
inline constexpr TokenId kIconInfo = 143;
inline constexpr TokenId kIconLoading = 144;
}  // namespace Tk

}  // namespace el
