// Select 实现：触发器与输入框同外观，下拉列表按覆盖层发射（02 §6.1、08 §5.3），支持万级选项虚拟滚动。
#include "el/widgets/select.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "el/widgets/virtual_list.h"
#include "overlay_common.h"
#include "shadow.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace el::ui {
namespace {

constexpr float kGroupTitleHeight = 26.f;

enum class RowKind : uint8_t { Option, GroupTitle, Create };

struct SelectRow {
    int option = -1;
    std::wstring title;
    RowKind kind = RowKind::Option;
    bool groupDisabled = false;
};

struct SelectData {
    std::vector<SelectOption> options;
    std::vector<bool> groupDisabled;
    std::vector<SelectRow> rows;
    std::unordered_map<std::wstring, int> valueToOption;
};

void maybePrependCreateRow(SelectData& data, std::wstring_view query, bool allowCreate, bool allowTyping,
                           std::wstring_view createPrefix) {
    if (!allowCreate || !allowTyping || query.empty()) return;
    const std::wstring q(query);
    if (data.valueToOption.find(q) != data.valueToOption.end()) return;
    auto exact = std::find_if(data.options.begin(), data.options.end(), [&](const SelectOption& o) {
        return o.label == query;
    });
    if (exact != data.options.end()) return;
    data.rows.insert(data.rows.begin(),
                     SelectRow{ -1, std::wstring(createPrefix) + L" " + q, RowKind::Create, false });
}

std::shared_ptr<SelectData> buildSelectData(const SelectProps& props) {
    auto data = std::make_shared<SelectData>();
    auto append = [&data](const std::vector<SelectOption>& list, bool grpDis) {
        data->options.reserve(data->options.size() + list.size());
        data->groupDisabled.reserve(data->groupDisabled.size() + list.size());
        data->rows.reserve(data->rows.size() + list.size());
        data->valueToOption.reserve(data->options.size() + list.size());
        for (const SelectOption& option : list) {
            const int optIdx = static_cast<int>(data->options.size());
            data->rows.push_back(SelectRow{ optIdx, {}, RowKind::Option, grpDis });
            data->options.push_back(option);
            data->groupDisabled.push_back(grpDis);
            data->valueToOption.emplace(option.value, optIdx);
        }
    };
    if (props.groups) {
        for (const SelectOptionGroup& group : *props.groups) {
            data->rows.push_back(SelectRow{ -1, group.label, RowKind::GroupTitle, group.disabled });
            append(group.options, group.disabled);
        }
    } else if (props.options) {
        append(*props.options, false);
    }
    return data;
}

struct SelectState {
    bool open = false;
    int active = -1;
    int hoverChipClose = -1;
    bool hoverOverflow = false;
    bool ignoreNextUp = false;  // 按下命中清除/标签关闭按钮时抑制配对 PointerUp，防止误切换下拉
    std::wstring query;
    float offset = 0.f;
    uint32_t queryToken = 0;
};

struct SelectCtx {
    std::shared_ptr<const SelectData> baseData;
    std::shared_ptr<const SelectData> data;
    std::function<void(std::wstring)> onChange;
    std::function<void(std::vector<std::wstring>)> onChangeMultiple;
    std::function<void(bool)> onVisibleChange;
    std::function<void()> onClear;
    std::function<void(std::wstring_view)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> notifyFormBlur;
    std::function<bool(const SelectOption&, std::wstring_view)> filter;
    std::function<void(std::wstring)> remoteMethod;
    int debounceMs = 300;
    bool remote = false;
    bool filterable = false;
    bool typing = false;
    bool clearable = false;
    bool multiple = false;
    int multipleLimit = 0;
    bool collapseTags = false;
    bool collapseTagsTooltip = false;
    int maxCollapseTags = 2;
    int selected = -1;
    bool hasSelection = false;
    std::vector<std::wstring> values;
    bool allowCreate = false;
    std::wstring createPrefix;
    bool reserveKeyword = true;
    bool defaultFirstOption = false;
    bool firstLetterJump = false;
    bool automaticDropdown = false;
    float dropdownMaxHeight = 274.f;
    float rowHeight = 32.f;
    float groupHeight = kGroupTitleHeight;
};

struct SelectChip {
    std::wstring label;
    std::wstring value;
};

struct ChipSlot {
    Rect chipRect;
    Rect closeRect;
    std::wstring text;
    std::wstring value;
    bool closable = false;
    bool isOverflow = false;
};

float heightForControlSize(ControlSize sz) {
    switch (sz) {
        case ControlSize::Sm: return Tok::number(Tk::kControlHeightSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlHeightLg);
        default: return Tok::number(Tk::kInputHeight);
    }
}

float padXForControlSize(ControlSize sz) {
    switch (sz) {
        case ControlSize::Sm: return Tok::number(Tk::kControlPaddingXSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlPaddingXLg);
        default: return Tok::number(Tk::kInputPaddingX);
    }
}

FontSpec fontForControlSize(ControlSize sz) {
    FontSpec font = Tok::font(Tk::kFontBase);
    if (sz == ControlSize::Sm) font.size = Tok::number(Tk::kFontSizeXs);
    else if (sz == ControlSize::Lg) font.size = Tok::number(Tk::kFontSizeBase) + 1.f;
    return font;
}

std::vector<ChipSlot> layoutSelectChips(const Rect& area, const std::vector<SelectChip>& chips,
                                        bool collapseTags, int maxCollapseTags, bool canClose,
                                        const FontSpec& chipFont) {
    std::vector<ChipSlot> out;
    if (chips.empty() || area.w <= 12.f) return out;
    const float chipH = std::min(22.f, std::max(16.f, area.h - 6.f));
    const float chipY = area.y + (area.h - chipH) * 0.5f;
    const float gap = Tok::number(Tk::kSelectTagGap);
    const float padX = 6.f;
    const float closeSz = 10.f;
    const float closeGap = 3.f;
    float x = area.x;

    auto chipWidth = [&](const std::wstring& txt, bool withClose) {
        const float tw = measureText(txt, chipFont, kInfinity, false).w;
        return padX * 2.f + tw + (withClose ? closeGap + closeSz : 0.f);
    };

    const size_t n = chips.size();
    const size_t shown = collapseTags ? std::min<size_t>(n, static_cast<size_t>(std::max(0, maxCollapseTags))) : n;

    size_t placed = 0;
    for (size_t i = 0; i < shown; ++i) {
        const float w = chipWidth(chips[i].label, canClose);
        const std::wstring badge = L"+" + std::to_wstring(n - i);
        const float restW = chipWidth(badge, false);
        const float reserve = (i + 1 < n) ? gap + restW : 0.f;
        if (i > 0 && x + w + reserve > area.right()) break;
        const float clampedW = std::min(w, std::max(0.f, area.right() - x));
        if (clampedW < 18.f) break;
        const Rect r{ x, chipY, clampedW, chipH };
        Rect cr{};
        if (canClose && clampedW > padX * 2.f + closeSz) {
            cr = Rect{ r.right() - padX - closeSz - 2.f, chipY + (chipH - closeSz - 4.f) * 0.5f,
                       closeSz + 4.f, closeSz + 4.f };
        }
        out.push_back(ChipSlot{ r, cr, chips[i].label, chips[i].value, canClose, false });
        x += clampedW + gap;
        placed = i + 1;
    }
    if (placed < n) {
        const std::wstring label = L"+" + std::to_wstring(n - placed);
        const float w = std::min(std::max(0.f, area.right() - x), chipWidth(label, false));
        if (w >= 16.f) out.push_back(ChipSlot{ Rect{ x, chipY, w, chipH }, Rect{}, label, L"", false, true });
    }
    return out;
}

Rect selectIconRect(const Rect& content, float padX) {
    const float iconW = Tok::number(Tk::kIconSm);
    return Rect{ content.right() - padX - iconW, content.y + (content.h - iconW) * 0.5f, iconW, iconW };
}

Rect selectTextArea(const Rect& content, const Rect& iconRect, float padX, float prefixW) {
    const float gap = Tok::number(Tk::kSpaceXs);
    const float textX = content.x + padX + prefixW;
    return Rect{ textX, content.y, std::max(0.f, iconRect.x - gap - textX), content.h };
}

// ---- 触发器 ----
struct SelectVisual : VisualBase {
    std::wstring text;
    std::wstring clearIcon;
    std::wstring suffixIcon;
    std::vector<SelectChip> chips;
    FontSpec font;
    float height = 32.f;
    float padX = 12.f;
    bool placeholder = false;
    bool open = false;
    float openT = 0.f;
    int hoverChipClose = -1;
    bool clearable = false;
    bool hasSelection = false;
    bool multiple = false;
    bool collapseTags = false;
    int maxCollapseTags = 2;
    bool typing = false;
    bool suffixLoading = false;
    bool invalid = false;
    bool hasCustomLabel = false;
    NodeRef prefixSlot;
    NodeRef labelSlotRef;
};

float prefixWidthOf(const SelectVisual& v, const Rect& bounds) {
    Rect pr{};
    if (v.prefixSlot.valid() && nodeRect(v.prefixSlot, &pr)) {
        return std::max(0.f, pr.right() - bounds.x - v.padX + Tok::number(Tk::kSpaceXs));
    }
    return 0.f;
}

Size measureSelect(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const SelectVisual*>(raw);
    float textW = measureText(v.text, v.font, kInfinity, false).w;
    if (v.multiple && !v.chips.empty() && !v.typing) {
        FontSpec chipFont = Tok::font(Tk::kFontBase);
        chipFont.size = Tok::number(Tk::kFontSizeXs);
        chipFont.lineHeight = 0.f;
        const float gap = Tok::number(Tk::kSelectTagGap);
        const size_t n = v.chips.size();
        const size_t shown =
            v.collapseTags ? std::min<size_t>(n, static_cast<size_t>(std::max(0, v.maxCollapseTags))) : n;
        float cw = 0.f;
        for (size_t i = 0; i < shown; ++i) {
            if (i > 0) cw += gap;
            cw += measureText(v.chips[i].label, chipFont, kInfinity, false).w + 26.f;
        }
        if (shown < n) {
            const std::wstring folded = L"+" + std::to_wstring(n - shown);
            cw += gap + measureText(folded, chipFont, kInfinity, false).w + 12.f;
        }
        textW = std::max(textW, cw);
    }
    const float gap = Tok::number(Tk::kSpaceXs);
    const float iconW = Tok::number(Tk::kIconSm);
    return { textW + v.padX * 2.f + gap + iconW, v.height };
}

void drawSelect(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SelectVisual*>(raw);
    const bool disabled = (v.state & kDisabled) != 0;
    const float h = disabled ? 0.f : v.hoverT;
    const float f = disabled ? 0.f : std::max(v.focusT, v.openT);
    const bool hovered = !disabled && (v.state & kHover) != 0;
    const bool dark = Theme::current().dark();
    const float radius = Tok::number(Tk::kInputRadius);

    const Color bgPage = Tok::color(Tk::kColorBgPage);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    const Color restBg = disabled ? bgPage : (dark ? bgPage.mix(bgCard, 0.35f) : bgCard);
    const Color bg = disabled ? bgPage : restBg.mix(bgCard, f);
    const Color danger = Tok::color(Tk::kColorDanger);
    const Color ringColor = v.invalid ? danger : Tok::color(Tk::kColorBorderFocus);
    if (f > 0.01f || v.invalid) {
        const float ringT = v.invalid ? std::max(f, 0.55f) : f;
        const float pad = 1.5f + (1.f - ringT) * 1.5f;
        const float ringAlpha = v.invalid ? ((dark ? 0.24f : 0.14f) * (0.45f + 0.55f * f))
                                          : ((dark ? 0.26f : 0.16f) * f);
        c.strokeRoundRect(v.bounds.inset(-pad), radius + pad, ringColor.withAlpha(ringAlpha), 2.5f);
    }
    c.fillRoundRect(v.bounds, radius, bg);

    const Color borderBase = Tok::color(Tk::kColorBorderBase);
    const Color borderHover = dark ? borderBase.mix(Color(0xFFFFFFFFu), 0.16f)
                                   : borderBase.mix(Color(0xFF000000u), 0.16f);
    const Color border = disabled
                             ? Tok::color(Tk::kColorBorderLight)
                             : (v.invalid ? danger
                                          : borderBase.mix(borderHover, h).mix(Tok::color(Tk::kColorBorderFocus), f));
    const float bw = v.invalid ? Tok::number(Tk::kInputBorderWidthFocus)
                               : (Tok::number(Tk::kInputBorderWidth) +
                                  (Tok::number(Tk::kInputBorderWidthFocus) - Tok::number(Tk::kInputBorderWidth)) * f);
    c.strokeRoundRect(v.bounds, radius, border, bw);

    const Rect iconRect = selectIconRect(v.bounds, v.padX);
    const bool showClear = !disabled && hovered && v.clearable && v.hasSelection;
    if (showClear) {
        c.drawSvg(SvgRef{ v.clearIcon.c_str() }, iconRect, Tok::color(Tk::kColorTextRegular));
    } else if (v.suffixLoading) {
        const Point centre = iconRect.center();
        const float sw = 1.5f;
        const float r = std::max(2.f, iconRect.w * 0.5f - sw);
        const Color col = Tok::color(disabled ? Tk::kColorTextDisabled : Tk::kColorPrimary);
        Path track;
        addArc(track, centre.x, centre.y, r, 0.f, 359.5f);
        c.strokePath(track, col.withAlpha(0.20f), sw);
        const double sec = animationNowMs() / 1000.0;
        const float breath = static_cast<float>(0.5 - 0.5 * std::cos(sec * 3.6));
        const float sweep = 56.f + 210.f * breath;
        const float deg = static_cast<float>(std::fmod(sec * 260.0, 360.0)) + static_cast<float>(std::sin(sec * 3.6) * 28.0);
        Path arc;
        addArc(arc, centre.x, centre.y, r, deg, sweep);
        c.strokePath(arc, col, sw);
        scheduleRedrawTick(14.0);
    } else if (!v.suffixIcon.empty()) {
        const Color col = disabled ? Tok::color(Tk::kColorTextDisabled)
                                   : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), f);
        c.drawSvg(SvgRef{ v.suffixIcon.c_str() }, iconRect, col);
    } else {
        const Color chevronCol = disabled
                                     ? Tok::color(Tk::kColorTextDisabled)
                                     : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), f);
        if (v.openT > 0.005f) {
            c.pushTransform(Mat3x2::rotateAbout(180.f * v.openT, iconRect.center()));
        }
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconChevronDown).c_str() }, iconRect, chevronCol);
        if (v.openT > 0.005f) c.popTransform();
    }

    if (v.hasCustomLabel) return;

    const Rect textRect = selectTextArea(v.bounds, iconRect, v.padX, prefixWidthOf(v, v.bounds));
    if (v.multiple && !v.chips.empty() && !v.typing) {
        FontSpec chipFont = Tok::font(Tk::kFontBase);
        chipFont.size = Tok::number(Tk::kFontSizeXs);
        chipFont.lineHeight = 0.f;
        const std::vector<ChipSlot> slots =
            layoutSelectChips(textRect, v.chips, v.collapseTags, v.maxCollapseTags, !disabled, chipFont);
        const Color chipBg = disabled ? Tok::color(Tk::kColorBgPage) : Tok::color(Tk::kColorBgHover);
        const Color chipBorder = Tok::color(Tk::kColorBorderBase);
        const Color chipFg = disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextRegular);
        const float chipR = Tok::number(Tk::kRadiusSm);
        c.pushClip(textRect);
        for (size_t idx = 0; idx < slots.size(); ++idx) {
            const ChipSlot& cs = slots[idx];
            c.fillRoundRect(cs.chipRect, chipR, chipBg);
            c.strokeRoundRect(cs.chipRect, chipR, chipBorder, 1.f);
            const float padX = 6.f;
            const float rightReserve = cs.closable ? 15.f : padX;
            const Rect inner{ cs.chipRect.x + padX, cs.chipRect.y,
                              std::max(0.f, cs.chipRect.w - padX - rightReserve), cs.chipRect.h };
            paintText(c, cs.text, chipFont, inner, chipFg, Align::Start, false, true);
            if (cs.closable && cs.closeRect.w > 0.f) {
                const bool closeHot = !disabled && static_cast<int>(idx) == v.hoverChipClose;
                if (closeHot) {
                    c.fillEllipse(cs.closeRect, Tok::color(Tk::kColorBgActive));
                }
                const Rect xi{ cs.closeRect.x + 2.f, cs.closeRect.y + 2.f,
                               std::max(0.f, cs.closeRect.w - 4.f), std::max(0.f, cs.closeRect.h - 4.f) };
                c.drawSvg(SvgRef{ Tok::text(Tk::kIconClose).c_str() }, xi,
                          closeHot ? Tok::color(Tk::kColorTextPrimary) : chipFg.withAlpha(0.78f));
            }
        }
        c.popClip();
    } else {
        Color fg = Tok::color(Tk::kColorTextPrimary);
        if (disabled) fg = Tok::color(Tk::kColorTextDisabled);
        else if (v.placeholder) fg = Tok::color(Tk::kColorTextPlaceholder);
        paintText(c, v.text, v.font, textRect, fg, Align::Start, false, true);
    }
}

struct DropPanelVisual : VisualBase {
    float radius = 8.f;
};

void drawDropPanel(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const DropPanelVisual*>(raw);
    const bool dark = Theme::current().dark();
    detail::drawSoftShadow(c, v.bounds, v.radius, dark, detail::kFloatingShadow);
    const Color card = Tok::color(Tk::kColorBgCard);
    const Color surface = dark ? card.mix(Tok::color(Tk::kColorBgHover).compositeOver(card), 0.35f) : card;
    c.fillRoundRect(v.bounds, v.radius, surface);
    c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderBase), Tok::number(Tk::kBorderWidth));
    detail::drawTopHighlightRim(c, v.bounds, v.radius, dark, 0.08f);
}

struct OptionVisual : VisualBase {
    std::wstring label;
    bool selected = false;
    bool highlighted = false;
    bool disabled = false;
    bool muted = false;
    bool secondary = false;
    bool chrome = false;
    bool create = false;
    float height = 32.f;
};

Size measureOption(const void* raw, const Constraints&) {
    return { 0.f, static_cast<const OptionVisual*>(raw)->height };
}

void drawOption(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const OptionVisual*>(raw);
    const float radius = Tok::number(Tk::kRadiusSm);
    const float hotT = v.disabled ? 0.f : (v.highlighted ? 1.f : v.hoverT);
    const Color hoverBg = Tok::color(Tk::kColorBgHover);
    const Color selBg = Tok::color(Tk::kColorPrimarySubtle);
    if (v.selected) {
        c.fillRoundRect(v.bounds, radius, selBg.mix(hoverBg, 0.35f * hotT));
    } else if (hotT > 0.01f) {
        c.fillRoundRect(v.bounds, radius, hoverBg.withAlpha(hotT * (static_cast<float>(hoverBg.a()) / 255.f)));
    }
    if (v.chrome) return;

    const float iconW = Tok::number(Tk::kIconSm);
    const float gap = Tok::number(Tk::kSpaceXs);
    FontSpec font = Tok::font(Tk::kFontBase);
    if (v.selected || v.create) font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    Color fg = Tok::color(Tk::kColorTextRegular).mix(Tok::color(Tk::kColorTextPrimary), hotT);
    if (v.disabled) fg = Tok::color(Tk::kColorTextDisabled);
    else if (v.muted) fg = Tok::color(Tk::kColorTextPlaceholder);
    else if (v.secondary) fg = Tok::color(Tk::kColorTextSecondary);
    else if (v.selected) fg = Tok::color(Tk::kColorTextPrimary);
    Rect textRect = v.content;
    if (v.create) {
        fg = Tok::color(Tk::kColorPrimary);
        const Rect iconRect{ v.content.x, v.content.y + (v.content.h - iconW) * 0.5f, iconW, iconW };
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconPlus).c_str() }, iconRect, fg);
        textRect.x += iconW + gap;
        textRect.w = std::max(0.f, textRect.w - iconW - gap);
    }
    if (v.selected) textRect.w = std::max(0.f, textRect.w - iconW - gap);
    paintText(c, v.label, font, textRect, fg, Align::Start, false, true);

    if (v.selected) {
        SvgRef check{ Tok::text(Tk::kIconCheck).c_str() };
        const Rect iconRect{ v.content.right() - iconW, v.content.y + (v.content.h - iconW) * 0.5f,
                             iconW, iconW };
        c.drawSvg(check, iconRect, Tok::color(v.disabled ? Tk::kColorTextDisabled : Tk::kColorPrimary));
    }
}

struct GroupTitleVisual : VisualBase {
    std::wstring label;
    float height = kGroupTitleHeight;
};

Size measureGroupTitle(const void* raw, const Constraints&) {
    return { 0.f, static_cast<const GroupTitleVisual*>(raw)->height };
}

void drawGroupTitle(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const GroupTitleVisual*>(raw);
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.lineHeight = 0.f;
    paintText(c, v.label, font, v.content, Tok::color(Tk::kColorTextSecondary), Align::Start, false, true);
}

bool containsFold(const std::wstring& text, const std::wstring& needle) {
    if (needle.size() > text.size()) return false;
    for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && std::towlower(text[i + k]) == std::towlower(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

bool matchesQuery(const SelectCtx& ctx, const SelectOption& option, const std::wstring& query) {
    if (ctx.remote || query.empty()) return true;
    if (ctx.filter) return ctx.filter(option, query);
    return containsFold(option.label, query);
}

std::shared_ptr<SelectData> dataWithCreateForQuery(const SelectCtx& ctx, const std::wstring& query) {
    if (!ctx.allowCreate || !ctx.filterable || query.empty()) {
        return std::const_pointer_cast<SelectData>(ctx.baseData);
    }
    auto copy = std::make_shared<SelectData>(*ctx.baseData);
    maybePrependCreateRow(*copy, query, true, true, ctx.createPrefix);
    return copy;
}

void visibleRowsOf(const SelectCtx& ctx, const SelectData& data, const std::wstring& query, std::vector<int>& out) {
    out.clear();
    const size_t n = data.rows.size();
    out.reserve(n);
    std::vector<char> hit(n, 0);
    for (size_t i = 0; i < n; ++i) {
        const SelectRow& row = data.rows[i];
        if (row.kind == RowKind::Option) {
            hit[i] = matchesQuery(ctx, data.options[static_cast<size_t>(row.option)], query) ? 1 : 0;
        } else if (row.kind == RowKind::Create) {
            hit[i] = 1;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        if (data.rows[i].kind != RowKind::GroupTitle) {
            if (hit[i]) out.push_back(static_cast<int>(i));
            continue;
        }
        for (size_t j = i + 1; j < n && data.rows[j].kind == RowKind::Option; ++j) {
            if (hit[j]) {
                out.push_back(static_cast<int>(i));
                break;
            }
        }
    }
}

bool optionLocked(const SelectCtx& ctx, const SelectData& data, int optIdx) {
    if (optIdx < 0 || optIdx >= static_cast<int>(data.options.size())) return true;
    const SelectOption& option = data.options[static_cast<size_t>(optIdx)];
    if (option.disabled || data.groupDisabled[static_cast<size_t>(optIdx)]) return true;
    if (!ctx.multiple || ctx.multipleLimit <= 0) return false;
    if (static_cast<int>(ctx.values.size()) < ctx.multipleLimit) return false;
    return std::find(ctx.values.begin(), ctx.values.end(), option.value) == ctx.values.end();
}

bool posSelectable(const SelectCtx& ctx, const SelectData& data, const std::vector<int>& vis, int pos) {
    if (pos < 0 || pos >= static_cast<int>(vis.size())) return false;
    const SelectRow& row = data.rows[static_cast<size_t>(vis[static_cast<size_t>(pos)])];
    if (row.kind == RowKind::Create) {
        return !ctx.multiple || ctx.multipleLimit <= 0 ||
               static_cast<int>(ctx.values.size()) < ctx.multipleLimit;
    }
    if (row.kind != RowKind::Option) return false;
    return !optionLocked(ctx, data, row.option);
}

int firstSelectable(const SelectCtx& ctx, const SelectData& data, const std::vector<int>& vis) {
    for (size_t pos = 0; pos < vis.size(); ++pos) {
        if (posSelectable(ctx, data, vis, static_cast<int>(pos))) return static_cast<int>(pos);
    }
    return -1;
}

float rowHeightOf(const SelectCtx& ctx, const SelectRow& row, bool virtualized) {
    if (virtualized) return ctx.rowHeight;
    return row.kind == RowKind::GroupTitle ? ctx.groupHeight : ctx.rowHeight;
}

float contentHeightOf(const SelectCtx& ctx, const std::vector<int>& vis, const SelectData& data, bool virtualized) {
    if (virtualized) return static_cast<float>(vis.size()) * ctx.rowHeight;
    float h = 0.f;
    for (int idx : vis) h += rowHeightOf(ctx, data.rows[static_cast<size_t>(idx)], false);
    return h;
}

float followHighlight(const SelectCtx& ctx, float offset, const std::vector<int>& vis, const SelectData& data,
                      int active, bool virtualized) {
    const float total = contentHeightOf(ctx, vis, data, virtualized);
    const float view = std::min(total, ctx.dropdownMaxHeight);
    float top = 0.f;
    float h = 0.f;
    const bool has = active >= 0 && active < static_cast<int>(vis.size());
    if (virtualized) {
        top = static_cast<float>(std::max(0, active)) * ctx.rowHeight;
        h = has ? ctx.rowHeight : 0.f;
    } else {
        for (int i = 0; i < active && i < static_cast<int>(vis.size()); ++i) {
            top += rowHeightOf(ctx, data.rows[static_cast<size_t>(vis[static_cast<size_t>(i)])], false);
        }
        h = has ? rowHeightOf(ctx, data.rows[static_cast<size_t>(vis[static_cast<size_t>(active)])], false) : 0.f;
    }
    if (has) {
        if (top < offset) offset = top;
        else if (top + h > offset + view) offset = top + h - view;
    }
    return std::clamp(offset, 0.f, std::max(0.f, total - view));
}

void setOpen(const SelectCtx& ctx, State<SelectState> st, bool open) {
    SelectState s = st.peek();
    if (s.open == open) return;
    s.open = open;
    s.query.clear();
    s.offset = 0.f;
    s.active = -1;
    ++s.queryToken;
    if (open) {
        std::vector<int> vis;
        visibleRowsOf(ctx, *ctx.baseData, s.query, vis);
        for (size_t pos = 0; pos < vis.size(); ++pos) {
            const SelectRow& row = ctx.baseData->rows[static_cast<size_t>(vis[pos])];
            if (row.kind == RowKind::Option && row.option == ctx.selected) {
                s.active = static_cast<int>(pos);
                break;
            }
        }
        if (s.active < 0 && ctx.defaultFirstOption) s.active = firstSelectable(ctx, *ctx.baseData, vis);
        if (s.active >= 0) s.offset = followHighlight(ctx, 0.f, vis, *ctx.baseData, s.active, false);
    }
    st.set(std::move(s));
    if (ctx.onVisibleChange) ctx.onVisibleChange(open);
}

void requestRemote(const SelectCtx& ctx, State<SelectState> st) {
    if (!ctx.remote || !ctx.remoteMethod) return;
    SelectState s = st.peek();
    const uint32_t token = ++s.queryToken;
    const std::wstring query = s.query;
    st.set(std::move(s));
    const double delay = static_cast<double>(std::max(0, ctx.debounceMs)) / 1000.0;
    postDelayed(delay, [st, token, query, method = ctx.remoteMethod] {
        if (!st.valid() || st.peek().queryToken != token) return;
        method(query);
    });
}

void commitRow(const SelectCtx& ctx, State<SelectState> st, const SelectData& data, const SelectRow& row) {
    if (row.kind == RowKind::Create) {
        const std::wstring created = st.peek().query;
        if (created.empty()) return;
        if (ctx.multiple) {
            std::vector<std::wstring> next = ctx.values;
            if (std::find(next.begin(), next.end(), created) == next.end()) {
                if (ctx.multipleLimit > 0 && static_cast<int>(next.size()) >= ctx.multipleLimit) return;
                next.push_back(created);
            }
            if (ctx.onChangeMultiple) ctx.onChangeMultiple(std::move(next));
            if (ctx.reserveKeyword) return;
            SelectState s = st.peek();
            s.query.clear();
            s.active = -1;
            s.offset = 0.f;
            ++s.queryToken;
            st.set(std::move(s));
            return;
        }
        setOpen(ctx, st, false);
        if (ctx.onChange) ctx.onChange(created);
        return;
    }
    if (row.kind != RowKind::Option) return;
    if (optionLocked(ctx, data, row.option)) return;
    std::wstring picked = data.options[static_cast<size_t>(row.option)].value;
    if (ctx.multiple) {
        std::vector<std::wstring> next = ctx.values;
        auto it = std::find(next.begin(), next.end(), picked);
        if (it != next.end()) {
            next.erase(it);
            if (ctx.onRemoveTag) ctx.onRemoveTag(picked);
        } else {
            next.push_back(picked);
        }
        if (ctx.onChangeMultiple) ctx.onChangeMultiple(std::move(next));
        if (!ctx.reserveKeyword && !st.peek().query.empty()) {
            SelectState s = st.peek();
            s.query.clear();
            s.active = -1;
            s.offset = 0.f;
            ++s.queryToken;
            st.set(std::move(s));
        }
        return;
    }
    setOpen(ctx, st, false);
    if (ctx.onChange) ctx.onChange(std::move(picked));
}

int moveActiveStep(const SelectCtx& ctx, const SelectData& data, const std::vector<int>& vis, int cur, int step) {
    const int count = static_cast<int>(vis.size());
    if (count == 0) return cur;
    int pos = cur;
    for (int tries = 0; tries < count; ++tries) {
        if (pos < 0) pos = step > 0 ? 0 : count - 1;
        else pos = (pos + step % count + count) % count;
        if (posSelectable(ctx, data, vis, pos)) return pos;
    }
    return cur;
}

bool handleKey(const SelectCtx& ctx, State<SelectState> st, int vk, bool virtualized) {
    SelectState s = st.peek();
    if (!s.open) {
        if (vk == Key::kDown || vk == Key::kUp || vk == Key::kEnter || vk == Key::kSpace) {
            setOpen(ctx, st, true);
            return true;
        }
        if (vk == Key::kBack && ctx.multiple && !ctx.values.empty()) {
            std::vector<std::wstring> next = ctx.values;
            const std::wstring removed = next.back();
            next.pop_back();
            if (ctx.onRemoveTag) ctx.onRemoveTag(removed);
            if (ctx.onChangeMultiple) ctx.onChangeMultiple(std::move(next));
            return true;
        }
        return false;
    }
    if (vk == Key::kEscape) return false;

    const std::shared_ptr<const SelectData> activeData = dataWithCreateForQuery(ctx, s.query);
    std::vector<int> vis;
    visibleRowsOf(ctx, *activeData, s.query, vis);
    const int count = static_cast<int>(vis.size());
    if (vk == Key::kDown || vk == Key::kUp) {
        if (count == 0) return true;
        s.active = moveActiveStep(ctx, *activeData, vis, s.active, vk == Key::kDown ? 1 : -1);
        s.offset = followHighlight(ctx, s.offset, vis, *activeData, std::max(0, s.active), virtualized);
        st.set(std::move(s));
        return true;
    }
    if (vk == Key::kHome || vk == Key::kEnd) {
        for (int i = 0; i < count; ++i) {
            const int pos = vk == Key::kEnd ? count - 1 - i : i;
            if (posSelectable(ctx, *activeData, vis, pos)) {
                s.active = pos;
                break;
            }
        }
        s.offset = followHighlight(ctx, s.offset, vis, *activeData, std::max(0, s.active), virtualized);
        st.set(std::move(s));
        return true;
    }
    if (vk == Key::kPageUp || vk == Key::kPageDown) {
        const float rowH = std::max(1.f, ctx.rowHeight);
        const int page = std::max(1, static_cast<int>(ctx.dropdownMaxHeight / rowH));
        s.active = moveActiveStep(ctx, *activeData, vis, s.active, vk == Key::kPageDown ? page : -page);
        s.offset = followHighlight(ctx, s.offset, vis, *activeData, std::max(0, s.active), virtualized);
        st.set(std::move(s));
        return true;
    }
    if (vk == Key::kEnter) {
        if (posSelectable(ctx, *activeData, vis, s.active)) {
            commitRow(ctx, st, *activeData, activeData->rows[static_cast<size_t>(vis[static_cast<size_t>(s.active)])]);
        } else {
            setOpen(ctx, st, false);
        }
        return true;
    }
    if (vk == Key::kBack) {
        if (ctx.filterable && !s.query.empty()) {
            s.query.pop_back();
            s.offset = 0.f;
            const auto nextData = dataWithCreateForQuery(ctx, s.query);
            visibleRowsOf(ctx, *nextData, s.query, vis);
            s.active = firstSelectable(ctx, *nextData, vis);
            st.set(std::move(s));
            requestRemote(ctx, st);
            return true;
        }
        if (ctx.multiple && s.query.empty() && !ctx.values.empty()) {
            std::vector<std::wstring> next = ctx.values;
            const std::wstring removed = next.back();
            next.pop_back();
            if (ctx.onRemoveTag) ctx.onRemoveTag(removed);
            if (ctx.onChangeMultiple) ctx.onChangeMultiple(std::move(next));
            return true;
        }
    }
    return false;
}

void appendQuery(const SelectCtx& ctx, State<SelectState> st, const std::wstring& text) {
    if (!ctx.filterable || text.empty()) return;
    if (!st.peek().open) setOpen(ctx, st, true);
    SelectState s = st.peek();
    s.query += text;
    s.offset = 0.f;
    const auto activeData = dataWithCreateForQuery(ctx, s.query);
    std::vector<int> vis;
    visibleRowsOf(ctx, *activeData, s.query, vis);
    s.active = (ctx.defaultFirstOption || ctx.allowCreate) ? firstSelectable(ctx, *activeData, vis) : -1;
    st.set(std::move(s));
    requestRemote(ctx, st);
}

bool jumpToLetter(const SelectCtx& ctx, State<SelectState> st, wchar_t ch) {
    if (!st.peek().open) setOpen(ctx, st, true);
    SelectState s = st.peek();
    std::vector<int> vis;
    visibleRowsOf(ctx, *ctx.baseData, s.query, vis);
    const wchar_t lowered = static_cast<wchar_t>(std::towlower(ch));
    for (size_t pos = 0; pos < vis.size(); ++pos) {
        const SelectRow& row = ctx.baseData->rows[static_cast<size_t>(vis[pos])];
        if (row.kind != RowKind::Option || !posSelectable(ctx, *ctx.baseData, vis, static_cast<int>(pos))) continue;
        const std::wstring& label = ctx.baseData->options[static_cast<size_t>(row.option)].label;
        if (!label.empty() && static_cast<wchar_t>(std::towlower(label[0])) == lowered) {
            s.active = static_cast<int>(pos);
            s.offset = followHighlight(ctx, s.offset, vis, *ctx.baseData, static_cast<int>(pos), false);
            st.set(std::move(s));
            return true;
        }
    }
    st.set(std::move(s));
    return true;
}

EventFn makeSelectHandler(const SelectCtx& ctx, State<SelectState> st, std::vector<SelectChip> chips,
                          float padX, float prefixW, bool virtualized, bool toggleOnClick = true) {
    EventFn click = toggleOnClick ? makeClickHandler([ctx, st] { setOpen(ctx, st, !st.peek().open); }) : EventFn{};
    return [ctx, st, click, chips = std::move(chips), padX, prefixW, virtualized](Event& e) -> bool {
        switch (e.type) {
            case EventType::KeyDown: return handleKey(ctx, st, e.vk, virtualized);
            case EventType::Char: {
                wchar_t scratch = 0;
                const std::wstring_view raw = e.charText(scratch);
                if (raw.empty() || (raw.size() == 1 && raw[0] < L' ')) return false;
                if (ctx.filterable) {
                    appendQuery(ctx, st, std::wstring(raw));
                    return true;
                }
                return ctx.firstLetterJump && raw.size() == 1 && jumpToLetter(ctx, st, raw[0]);
            }
            case EventType::CompositionCommit: {
                const std::wstring text = e.text ? std::wstring(e.text, static_cast<size_t>(e.textLength)) : std::wstring();
                if (ctx.filterable) appendQuery(ctx, st, text);
                return ctx.filterable;
            }
            case EventType::FocusIn:
                if (ctx.automaticDropdown && !st.peek().open) setOpen(ctx, st, true);
                if (ctx.onFocus) ctx.onFocus();
                return false;
            case EventType::FocusOut:
                if (ctx.onBlur) ctx.onBlur();
                if (ctx.notifyFormBlur) ctx.notifyFormBlur();
                return false;
            case EventType::PointerMove: {
                if (ctx.multiple && !ctx.typing && !chips.empty()) {
                    FontSpec chipFont = Tok::font(Tk::kFontBase);
                    chipFont.size = Tok::number(Tk::kFontSizeXs);
                    chipFont.lineHeight = 0.f;
                    const Rect iconRect = selectIconRect(e.bounds, padX);
                    const Rect textArea = selectTextArea(e.bounds, iconRect, padX, prefixW);
                    const auto slots = layoutSelectChips(textArea, chips, ctx.collapseTags,
                                                         ctx.maxCollapseTags, true, chipFont);
                    int hitClose = -1;
                    bool overOverflow = false;
                    for (size_t idx = 0; idx < slots.size(); ++idx) {
                        if (slots[idx].closable && slots[idx].closeRect.contains(e.windowPos)) {
                            hitClose = static_cast<int>(idx);
                            break;
                        }
                        if (slots[idx].isOverflow && slots[idx].chipRect.contains(e.windowPos)) {
                            overOverflow = true;
                        }
                    }
                    if (st.peek().hoverChipClose != hitClose || st.peek().hoverOverflow != overOverflow) {
                        SelectState& ms = st.mutate();
                        ms.hoverChipClose = hitClose;
                        ms.hoverOverflow = overOverflow;
                        st.touch();
                    }
                }
                return false;
            }
            case EventType::PointerLeave: {
                if (st.peek().hoverChipClose != -1 || st.peek().hoverOverflow) {
                    SelectState& ms = st.mutate();
                    ms.hoverChipClose = -1;
                    ms.hoverOverflow = false;
                    st.touch();
                }
                return false;
            }
            case EventType::PointerDown: {
                if (!click) return false;
                if (e.button == 0) {
                    st.mutate().ignoreNextUp = false;
                    const Rect iconRect = selectIconRect(e.bounds, padX);
                    if (ctx.clearable && ctx.hasSelection && iconRect.inset(-4.f).contains(e.windowPos)) {
                        st.mutate().ignoreNextUp = true;
                        setOpen(ctx, st, false);
                        if (ctx.onClear) ctx.onClear();
                        if (ctx.multiple) {
                            if (ctx.onChangeMultiple) ctx.onChangeMultiple({});
                        } else if (ctx.onChange) {
                            ctx.onChange({});
                        }
                        e.stop();
                        return true;
                    }
                    if (ctx.multiple && !ctx.typing && !chips.empty()) {
                        FontSpec chipFont = Tok::font(Tk::kFontBase);
                        chipFont.size = Tok::number(Tk::kFontSizeXs);
                        chipFont.lineHeight = 0.f;
                        const Rect textArea = selectTextArea(e.bounds, iconRect, padX, prefixW);
                        const auto slots = layoutSelectChips(textArea, chips, ctx.collapseTags,
                                                             ctx.maxCollapseTags, true, chipFont);
                        for (const ChipSlot& cs : slots) {
                            if (cs.closable && cs.closeRect.contains(e.windowPos)) {
                                st.mutate().ignoreNextUp = true;
                                std::vector<std::wstring> next = ctx.values;
                                auto it = std::find(next.begin(), next.end(), cs.value);
                                if (it != next.end()) next.erase(it);
                                if (ctx.onRemoveTag) ctx.onRemoveTag(cs.value);
                                if (ctx.onChangeMultiple) ctx.onChangeMultiple(std::move(next));
                                e.stop();
                                return true;
                            }
                        }
                    }
                }
                return click(e);
            }
            case EventType::PointerUp: {
                if (!click) return false;
                if (e.button == 0 && st.peek().ignoreNextUp) {
                    st.mutate().ignoreNextUp = false;
                    e.stop();
                    return true;
                }
                return click(e);
            }
            default: return click ? click(e) : false;
        }
    };
}

}  // namespace

void Select(const SelectProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = props.invalid || formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<SelectState> st = UseState<SelectState>(SelectState{});
    const SelectState state = st.get();
    PresenceSpec dropSpec;
    dropSpec.enterMs = 175;
    dropSpec.exitMs = 110;
    dropSpec.useSpringEnter = true;
    dropSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(state.open, dropSpec);
    const float chevronT = UseSpringFloat(state.open ? 1.f : 0.f, SpringSpec::snappy());
    const bool showDropdown = ps.mounted;

    const std::wstring createPrefix = props.createText.empty() ? L"创建" : std::wstring(props.createText);
    const bool allowTyping = props.filterable || props.remote;

    // 数据索引、过滤结果与自然宽度多级缓存：
    // - dataVersion != 0 时按显式版本号 O(1) 判定失效；
    // - dataVersion == 0 时纯内部状态重组 O(1) 复用，外部重组执行完整摘要校验（绝不抽样漏检）
    struct SelectDataCache {
        const void* optsPtr = nullptr;
        size_t optsCount = 0;
        const void* groupsPtr = nullptr;
        size_t groupsCount = 0;
        uint64_t dataVersion = 0;
        uint64_t digest = 0;
        uint64_t baseDataGen = 0;
        std::shared_ptr<const SelectData> baseData;

        // 可见行缓存（纯滚动 / 高亮移动直接复用）
        bool visValid = false;
        uint64_t visBaseGen = 0;
        uint64_t visGen = 0;
        std::wstring visQuery;
        bool visRemote = false;
        bool visAllowCreate = false;
        bool visAllowTyping = false;
        std::wstring visCreatePrefix;
        bool visHasCustomFilter = false;
        std::shared_ptr<const SelectData> visData;
        std::vector<int> vis;

        // 默认自然下拉宽度缓存（纯滚动零全量扫描、零 measureText）
        bool widthValid = false;
        uint64_t widthVisGen = 0;
        uint64_t widthFontHash = 0;
        bool widthLoading = false;
        bool widthShowEmpty = false;
        std::wstring widthLoadingStr;
        std::wstring widthEmptyLabel;
        float widthTextW = 0.f;
    };
    auto computeFullDigest = [](const SelectProps& p) -> uint64_t {
        uint64_t h = 14695981039346656037ull;
        auto mix = [&h](uint64_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        auto mixWStr = [&mix](const std::wstring& s) {
            mix(static_cast<uint64_t>(s.size()));
            for (wchar_t ch : s) mix(static_cast<uint64_t>(ch));
        };
        auto mixOpt = [&mix, &mixWStr](const SelectOption& o) {
            mixWStr(o.value);
            mixWStr(o.label);
            mix(o.disabled ? 1ull : 0ull);
        };
        if (p.groups) {
            mix(p.groups->size());
            for (const SelectOptionGroup& g : *p.groups) {
                mixWStr(g.label);
                mix(g.disabled ? 1ull : 0ull);
                mix(g.options.size());
                for (const SelectOption& o : g.options) mixOpt(o);
            }
        } else if (p.options) {
            mix(p.options->size());
            for (const SelectOption& o : *p.options) mixOpt(o);
        }
        return h;
    };
    auto& dataCache = UseMemo<SelectDataCache>(0u, [] { return SelectDataCache{}; });
    const uint32_t ownSlots[1] = { st.slotIndex() };
    const bool internalStateOnly = el::detail::isRecomposeOnlyFromSlots(ownSlots, 1);

    const void* curOptsPtr = props.groups ? nullptr : props.options;
    const size_t curOptsCnt = (!props.groups && props.options) ? props.options->size() : 0;
    const void* curGrpsPtr = props.groups;
    const size_t curGrpsCnt = props.groups ? props.groups->size() : 0;

    bool needRebuildBase = !dataCache.baseData || dataCache.optsPtr != curOptsPtr ||
                           dataCache.optsCount != curOptsCnt || dataCache.groupsPtr != curGrpsPtr ||
                           dataCache.groupsCount != curGrpsCnt;
    uint64_t curDigest = dataCache.digest;
    if (!needRebuildBase) {
        if (props.dataVersion != 0) {
            if (dataCache.dataVersion != props.dataVersion) needRebuildBase = true;
        } else if (!internalStateOnly || dataCache.dataVersion != 0) {
            curDigest = computeFullDigest(props);
            if (dataCache.digest != curDigest) needRebuildBase = true;
        }
    } else if (props.dataVersion == 0) {
        curDigest = computeFullDigest(props);
    }

    if (needRebuildBase) {
        dataCache.baseData = buildSelectData(props);
        dataCache.optsPtr = curOptsPtr;
        dataCache.optsCount = curOptsCnt;
        dataCache.groupsPtr = curGrpsPtr;
        dataCache.groupsCount = curGrpsCnt;
        dataCache.dataVersion = props.dataVersion;
        dataCache.digest = curDigest;
        ++dataCache.baseDataGen;
        dataCache.visValid = false;
        dataCache.widthValid = false;
    }

    const std::shared_ptr<const SelectData> baseData = dataCache.baseData;
    const bool hasCreateRow = props.allowCreate && allowTyping && !state.query.empty();
    const bool needRebuildVis =
        !dataCache.visValid || dataCache.visBaseGen != dataCache.baseDataGen ||
        dataCache.visQuery != state.query || dataCache.visRemote != props.remote ||
        dataCache.visAllowCreate != hasCreateRow || dataCache.visAllowTyping != allowTyping ||
        dataCache.visCreatePrefix != createPrefix ||
        dataCache.visHasCustomFilter != static_cast<bool>(props.filterMethod) ||
        (props.filterMethod && props.dataVersion == 0 && !internalStateOnly);

    std::shared_ptr<const SelectData> data = baseData;
    if (!needRebuildVis && dataCache.visData) {
        data = dataCache.visData;
    } else if (hasCreateRow) {
        auto copy = std::make_shared<SelectData>(*baseData);
        maybePrependCreateRow(*copy, state.query, true, true, createPrefix);
        data = copy;
    }

    int selected = -1;
    if (const auto it = data->valueToOption.find(props.value); it != data->valueToOption.end()) {
        selected = it->second;
    }

    std::unordered_set<std::wstring> multiSet;
    if (props.multiple && !props.values.empty()) {
        multiSet.insert(props.values.begin(), props.values.end());
    }

    std::vector<SelectChip> chips;
    if (props.multiple) {
        chips.reserve(props.values.size());
        for (const std::wstring& v : props.values) {
            std::wstring lbl = v;
            if (const auto it = data->valueToOption.find(v); it != data->valueToOption.end()) {
                lbl = data->options[static_cast<size_t>(it->second)].label;
            }
            chips.push_back(SelectChip{ std::move(lbl), v });
        }
    }

    const bool typing = state.open && allowTyping && !state.query.empty();
    const bool hasSelection = props.multiple ? !props.values.empty() : !props.value.empty();
    const std::wstring label =
        props.multiple ? std::wstring() : (selected >= 0 ? data->options[static_cast<size_t>(selected)].label : props.value);
    const std::wstring placeholderStr =
        props.placeholder.empty() ? loc.selectPlaceholder : std::wstring(props.placeholder);

    const float padX = padXForControlSize(effSize);
    auto visual = std::make_shared<SelectVisual>();
    visual->font = fontForControlSize(effSize);
    visual->height = heightForControlSize(effSize);
    visual->padX = padX;
    visual->open = state.open;
    visual->openT = std::clamp(chevronT, 0.f, 1.f);
    visual->hoverChipClose = state.hoverChipClose;
    visual->placeholder = !typing && !hasSelection;
    visual->typing = typing;
    visual->text = typing ? state.query : (!hasSelection ? placeholderStr : label);
    visual->chips = chips;
    visual->clearable = props.clearable;
    visual->hasSelection = hasSelection;
    visual->multiple = props.multiple;
    visual->collapseTags = props.collapseTags;
    visual->maxCollapseTags = props.maxCollapseTags;
    visual->clearIcon = std::wstring(props.clearIcon);
    visual->suffixIcon = std::wstring(props.suffixIcon);
    visual->suffixLoading = props.remote && props.remoteShowSuffix && props.loading;
    visual->invalid = invalid;
    visual->hasCustomLabel = (!props.multiple && selected >= 0 && props.labelSlot && !typing);
    if (disabled) visual->state |= kDisabled;

    const float rowH = props.itemHeight > 0.f ? props.itemHeight : Tok::number(Tk::kSelectOptionHeight);
    const float maxDropH = props.dropdownHeight > 0.f ? props.dropdownHeight : Tok::number(Tk::kSelectDropdownMaxHeight);

    SelectCtx ctx;
    ctx.baseData = baseData;
    ctx.data = data;
    ctx.onChange = props.onChange;
    ctx.onChangeMultiple = props.onChangeMultiple;
    ctx.onVisibleChange = props.onVisibleChange;
    ctx.onClear = props.onClear;
    ctx.onRemoveTag = props.onRemoveTag;
    ctx.onFocus = props.onFocus;
    ctx.onBlur = props.onBlur;
    ctx.notifyFormBlur = formStatus.onBlur;
    ctx.filter = props.filterMethod;
    ctx.remoteMethod = props.remoteMethod;
    ctx.debounceMs = props.debounceMs;
    ctx.remote = props.remote;
    ctx.filterable = allowTyping;
    ctx.typing = typing;
    ctx.clearable = props.clearable;
    ctx.multiple = props.multiple;
    ctx.multipleLimit = props.multipleLimit;
    ctx.collapseTags = props.collapseTags;
    ctx.collapseTagsTooltip = props.collapseTagsTooltip;
    ctx.maxCollapseTags = props.maxCollapseTags;
    ctx.selected = selected;
    ctx.hasSelection = hasSelection;
    ctx.values = props.values;
    ctx.allowCreate = props.allowCreate;
    ctx.createPrefix = createPrefix;
    ctx.reserveKeyword = props.reserveKeyword;
    ctx.defaultFirstOption = props.defaultFirstOption;
    ctx.firstLetterJump = props.firstLetterJump && !allowTyping;
    ctx.automaticDropdown = props.automaticDropdown;
    ctx.dropdownMaxHeight = maxDropH;
    ctx.rowHeight = rowH;
    ctx.groupHeight = kGroupTitleHeight;

    applyCursor(m, disabled);

    Semantics sem;
    sem.role = Role::ComboBox;
    sem.label = placeholderStr;
    sem.value = hasSelection ? visual->text : std::wstring();
    sem.expandable = true;
    sem.expanded = state.open;
    sem.disabled = disabled;
    sem.focusable = !disabled;
    if (!disabled) {
        sem.toggleExpand = [ctx, st]() { setOpen(ctx, st, !st.peek().open); };
    }

    const bool estimateVirtual = props.virtualThreshold > 0 && static_cast<int>(data->rows.size()) > props.virtualThreshold;

    EmitSpec spec;
    spec.kind = ComponentKind::Select;
    spec.visual = visual;
    spec.measure = measureSelect;
    spec.draw = drawSelect;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.semantics = &sem;
    spec.focusable = !disabled;
    spec.textInput = allowTyping && !disabled;
    spec.customFocusRing = true;
    spec.onEvent = disabledGuard(disabled, makeSelectHandler(ctx, st, chips, padX, 0.f, estimateVirtual));

    NodeRef trigger{};
    if (!props.prefix && !visual->hasCustomLabel) {
        trigger = Emit(spec, m);
    } else {
        spec.layout = LayoutKind::Stack;
        trigger = Emit(spec, m, [&] {
            if (props.prefix) {
                EmitSpec psSpec;
                psSpec.kind = ComponentKind::Box;
                psSpec.layout = LayoutKind::Row;
                psSpec.hitTestable = false;
                visual->prefixSlot = Emit(psSpec, Modifier{}.padding(Edges{ padX, 0.f, 0.f, 0.f }).alignItems(Align::Center), props.prefix);
            }
            if (visual->hasCustomLabel) {
                EmitSpec lsSpec;
                lsSpec.kind = ComponentKind::Box;
                lsSpec.layout = LayoutKind::Row;
                lsSpec.hitTestable = false;
                const float iconW = Tok::number(Tk::kIconSm);
                visual->labelSlotRef = Emit(lsSpec,
                                            Modifier{}.padding(Edges{ padX, 0.f, padX + iconW + 4.f, 0.f }).alignItems(Align::Center),
                                            [&] { props.labelSlot(data->options[static_cast<size_t>(selected)]); });
            }
        });
    }

    // collapseTagsTooltip：悬停在折叠 +N 徽标上时弹出已选中全部标签
    if (props.collapseTags && props.collapseTagsTooltip && state.hoverOverflow && !chips.empty() && !typing &&
        trigger.valid()) {
        auto tipVis = std::make_shared<detail::SurfaceVisual>();
        tipVis->radius = Tok::number(Tk::kRadiusMd);
        tipVis->bg = detail::elevatedSurfaceColor();
        tipVis->border = Tok::color(Tk::kColorBorderBase);
        EmitSpec ts;
        ts.kind = ComponentKind::Tooltip;
        ts.layout = LayoutKind::Row;
        ts.visual = tipVis;
        ts.draw = detail::drawSurface;
        ts.hitTestable = false;
        OverlaySpec tos;
        tos.z = static_cast<int32_t>(Tok::number(Tk::kZTooltip));
        tos.placement = Placement::AboveStart;
        tos.anchor = trigger.p;
        tos.margin = Tok::number(Tk::kSpaceXs);
        tos.dismissOnOutsideClick = false;
        EmitOverlay(tos, ts, Modifier{}.padding(Tok::number(Tk::kSpaceXs)).gapSize(4.f).wrapItems(true).maxSize(280.f, kInfinity),
                    [&] {
                        FontSpec f = Tok::font(Tk::kFontBase);
                        f.size = Tok::number(Tk::kFontSizeXs);
                        f.lineHeight = 0.f;
                        for (const SelectChip& ch : chips) {
                            Row(Modifier{}.padding(Edges{ 6.f, 2.f, 6.f, 2.f })
                                    .background(Tok::color(Tk::kColorBgHover))
                                    .radius(Tok::number(Tk::kRadiusSm)),
                                [&] { Text(TextProps{ ch.label, Tk::kFontBase, Tk::kColorTextRegular, 1, false, false, Align::Start, &f }); });
                        }
                    });
    }

    if (!showDropdown) return;

    // ---- 下拉列表 ----
    const float rowPadX = Tok::number(Tk::kSelectOptionPaddingX);
    const float dropPadX = Tok::number(Tk::kSpaceXs);
    const float gap = Tok::number(Tk::kSpaceXs);
    const float iconW = Tok::number(Tk::kIconSm);
    if (needRebuildVis) {
        visibleRowsOf(ctx, *data, state.query, dataCache.vis);
        dataCache.visValid = true;
        dataCache.visBaseGen = dataCache.baseDataGen;
        dataCache.visQuery = state.query;
        dataCache.visRemote = props.remote;
        dataCache.visAllowCreate = hasCreateRow;
        dataCache.visAllowTyping = allowTyping;
        dataCache.visCreatePrefix = createPrefix;
        dataCache.visHasCustomFilter = static_cast<bool>(props.filterMethod);
        dataCache.visData = data;
        ++dataCache.visGen;
        dataCache.widthValid = false;
    }
    const std::vector<int>& vis = dataCache.vis;
    int activeIndex = state.active;
    if (activeIndex >= static_cast<int>(vis.size())) {
        activeIndex = firstSelectable(ctx, *data, vis);
        st.mutate().active = activeIndex;
    }

    const FontSpec baseFont = Tok::font(Tk::kFontBase);
    const bool filtering = !state.query.empty();
    const std::wstring emptyStr = props.emptyText.empty() ? loc.noMatch : std::wstring(props.emptyText);
    const std::wstring noMatchStr = props.noMatchText.empty() ? emptyStr : std::wstring(props.noMatchText);
    const std::wstring& emptyLabel = filtering ? noMatchStr : emptyStr;
    const std::wstring loadingStr = props.loadingText.empty() ? loc.loading : std::wstring(props.loadingText);
    const bool showEmpty = vis.empty();

    Rect triggerRect{};
    const bool hasFitWidth = props.fitInputWidth && nodeRect(trigger, &triggerRect) && triggerRect.w > 0.f;
    float dropW = props.dropdownWidth > 0.f ? props.dropdownWidth : (hasFitWidth ? triggerRect.w : 0.f);
    if (dropW <= 0.f) {
        uint64_t fontHash = 14695981039346656037ull;
        auto mixF = [&fontHash](uint64_t v) {
            fontHash ^= v;
            fontHash *= 1099511628211ull;
        };
        if (baseFont.family) {
            for (const wchar_t* p = baseFont.family; *p; ++p) mixF(static_cast<uint64_t>(*p));
        }
        mixF(static_cast<uint64_t>(std::lround(baseFont.size * 100.f)));
        mixF(static_cast<uint64_t>(baseFont.weight));
        mixF(static_cast<uint64_t>(baseFont.italic ? 1 : 0));

        const bool widthCacheHit = dataCache.widthValid && dataCache.widthVisGen == dataCache.visGen &&
                                   dataCache.widthFontHash == fontHash && dataCache.widthLoading == props.loading &&
                                   dataCache.widthShowEmpty == showEmpty &&
                                   (!props.loading || dataCache.widthLoadingStr == loadingStr) &&
                                   (!showEmpty || dataCache.widthEmptyLabel == emptyLabel);
        float textW = 0.f;
        if (widthCacheHit) {
            textW = dataCache.widthTextW;
        } else {
            constexpr size_t kFullMeasureLimit = 128;
            if (vis.size() <= kFullMeasureLimit) {
                for (int idx : vis) {
                    const SelectRow& row = data->rows[static_cast<size_t>(idx)];
                    const std::wstring& text =
                        row.kind == RowKind::Option ? data->options[static_cast<size_t>(row.option)].label : row.title;
                    textW = std::max(textW, measureText(text, baseFont, kInfinity, false).w);
                }
            } else {
                // O(N) 采样前 32 项 + 全表字符数最长的 16 项，绝不在循环内 sort
                std::vector<std::pair<size_t, int>> longest;
                longest.reserve(16);
                size_t minInTop = 0;
                size_t minPos = 0;
                for (size_t i = 0; i < vis.size(); ++i) {
                    const int idx = vis[i];
                    const SelectRow& row = data->rows[static_cast<size_t>(idx)];
                    const std::wstring& text =
                        row.kind == RowKind::Option ? data->options[static_cast<size_t>(row.option)].label : row.title;
                    if (i < 32) {
                        textW = std::max(textW, measureText(text, baseFont, kInfinity, false).w);
                        continue;
                    }
                    const size_t len = text.size();
                    if (longest.size() < 16) {
                        longest.emplace_back(len, idx);
                        if (longest.size() == 16) {
                            minPos = 0;
                            minInTop = longest[0].first;
                            for (size_t k = 1; k < 16; ++k) {
                                if (longest[k].first < minInTop) {
                                    minInTop = longest[k].first;
                                    minPos = k;
                                }
                            }
                        }
                    } else if (len > minInTop) {
                        longest[minPos] = { len, idx };
                        minInTop = longest[0].first;
                        minPos = 0;
                        for (size_t k = 1; k < 16; ++k) {
                            if (longest[k].first < minInTop) {
                                minInTop = longest[k].first;
                                minPos = k;
                            }
                        }
                    }
                }
                for (const auto& [_, idx] : longest) {
                    const SelectRow& row = data->rows[static_cast<size_t>(idx)];
                    const std::wstring& text =
                        row.kind == RowKind::Option ? data->options[static_cast<size_t>(row.option)].label : row.title;
                    textW = std::max(textW, measureText(text, baseFont, kInfinity, false).w);
                }
            }
            if (props.loading) textW = std::max(textW, measureText(loadingStr, baseFont, kInfinity, false).w);
            if (showEmpty) textW = std::max(textW, measureText(emptyLabel, baseFont, kInfinity, false).w);
            dataCache.widthValid = true;
            dataCache.widthVisGen = dataCache.visGen;
            dataCache.widthFontHash = fontHash;
            dataCache.widthLoading = props.loading;
            dataCache.widthShowEmpty = showEmpty;
            dataCache.widthLoadingStr = props.loading ? loadingStr : std::wstring{};
            dataCache.widthEmptyLabel = showEmpty ? emptyLabel : std::wstring{};
            dataCache.widthTextW = textW;
        }
        const float natural = rowPadX * 2.f + textW + gap + iconW + dropPadX * 2.f;
        dropW = (m.set & kModWidth) ? std::max(m.width, natural) : natural;
    }
    const float innerW = std::max(0.f, dropW - dropPadX * 2.f);
    const float rowW = innerW;
    const bool virtualized =
        props.virtualThreshold > 0 && static_cast<int>(vis.size()) > props.virtualThreshold && !showEmpty;
    const float totalH = showEmpty ? rowH : contentHeightOf(ctx, vis, *data, virtualized);
    const float listH = std::min(totalH, maxDropH);

    std::function<void()> close = [ctx, st] { setOpen(ctx, st, false); };

    auto panelVis = std::make_shared<DropPanelVisual>();
    panelVis->radius = Tok::number(Tk::kRadiusLg);
    EmitSpec panel;
    panel.kind = ComponentKind::Select;
    panel.layout = LayoutKind::Column;
    panel.visual = panelVis;
    panel.draw = drawDropPanel;
    panel.focusable = !disabled && state.open;
    panel.textInput = allowTyping && !disabled && state.open;
    panel.hitTestable = state.open;
    panel.inert = !state.open;
    panel.onEvent = disabledGuard(disabled, makeSelectHandler(ctx, st, {}, padX, 0.f, virtualized, false));
    Modifier panelMod;
    panelMod.fixedWidth(dropW).padding(dropPadX);
    applyPresenceMotion(panelMod, ps, props.placement, 6.f, 0.97f);

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.placement = props.placement;
    os.anchor = trigger.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = state.open;
    os.dismissIgnoreAnchor = true;  // 点击触发器本身交由触发器切换开合，避免按下即收起
    os.onDismiss = state.open ? close : std::function<void()>{};

    auto emitRow = [&](size_t pos) {
        const SelectRow& row = data->rows[static_cast<size_t>(vis[pos])];
        const bool customContent = static_cast<bool>(props.itemSlot) || static_cast<bool>(props.optionSlot);
        if (row.kind == RowKind::GroupTitle) {
            auto title = std::make_shared<GroupTitleVisual>();
            title->label = row.title;
            title->height = virtualized ? rowH : kGroupTitleHeight;
            EmitSpec titleRow;
            titleRow.kind = ComponentKind::Select;
            titleRow.visual = title;
            titleRow.measure = measureGroupTitle;
            titleRow.draw = drawGroupTitle;
            titleRow.hitTestable = false;
            Key(0x20000ull + static_cast<uint64_t>(vis[pos]), [&] {
                Emit(titleRow, Modifier{}.fixedWidth(rowW).fixedHeight(title->height).padding(rowPadX, 0.f));
            });
            return;
        }
        const bool create = row.kind == RowKind::Create;
        const SelectOption* option = create ? nullptr : &data->options[static_cast<size_t>(row.option)];
        const bool locked = !create && optionLocked(ctx, *data, row.option);
        auto opt = std::make_shared<OptionVisual>();
        opt->label = create ? row.title : option->label;
        opt->selected = create ? false
                               : (props.multiple ? (multiSet.count(option->value) != 0) : (row.option == selected));
        opt->highlighted = !locked && static_cast<int>(pos) == activeIndex;
        opt->disabled = locked;
        opt->create = create;
        opt->height = rowH;
        EmitSpec optRow;
        optRow.kind = ComponentKind::Select;
        optRow.visual = opt;
        optRow.measure = measureOption;
        optRow.draw = drawOption;
        optRow.interactionPaint = locked ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        if (!create && customContent) opt->chrome = true;
        const SelectRow rowCopy = row;
        Semantics optSem;
        optSem.role = Role::Option;
        optSem.label = opt->label;
        optSem.selectable = true;
        optSem.selected = opt->selected;
        optSem.disabled = locked;
        optSem.setSize = static_cast<int32_t>(vis.size());
        optSem.posInSet = static_cast<int32_t>(pos) + 1;
        if (!locked) {
            optSem.select = [ctx, st, data, rowCopy] { commitRow(ctx, st, *data, rowCopy); };
            optSem.invoke = optSem.select;
        }
        optRow.semantics = &optSem;
        optRow.onEvent = disabledGuard(locked, makeClickHandler([ctx, st, data, rowCopy] {
            commitRow(ctx, st, *data, rowCopy);
        }));
        Modifier rowMod = Modifier{}.fixedWidth(rowW).fixedHeight(rowH).padding(rowPadX, 0.f);
        applyCursor(rowMod, locked);
        const uint64_t rowKey = create ? 0xFFFFull : 0x10000ull + static_cast<uint64_t>(row.option);
        if (!create && customContent) {
            optRow.layout = LayoutKind::Stack;
            Key(rowKey, [&] {
                Emit(optRow, rowMod, [&] {
                    bool done = props.itemSlot && props.itemSlot(static_cast<size_t>(row.option), *option);
                    if (!done && props.optionSlot) props.optionSlot(*option);
                });
            });
            return;
        }
        Key(rowKey, [&] { Emit(optRow, rowMod); });
    };

    const auto userOnPopupScroll = props.onPopupScroll;
    EmitOverlay(os, panel, std::move(panelMod), [&] {
        if (props.header) Box(Modifier{}.fixedWidth(innerW).padding(0.f, Tok::number(Tk::kSpaceXs)), props.header);
        if (props.loading) {
            if (props.loadingSlot) {
                Box(Modifier{}.fixedWidth(innerW).padding(0.f, Tok::number(Tk::kSpaceXs)), props.loadingSlot);
            } else {
                auto loadVis = std::make_shared<OptionVisual>();
                loadVis->label = loadingStr;
                loadVis->secondary = true;
                loadVis->height = rowH;
                EmitSpec loadRow;
                loadRow.kind = ComponentKind::Select;
                loadRow.visual = loadVis;
                loadRow.measure = measureOption;
                loadRow.draw = drawOption;
                loadRow.hitTestable = false;
                Emit(loadRow, Modifier{}.fixedWidth(rowW).fixedHeight(rowH).padding(rowPadX, 0.f));
            }
        }
        if (!(showEmpty && props.loading)) {
            if (virtualized) {
                VirtualListProps vp;
                vp.itemCount = vis.size();
                vp.itemSize = rowH;
                vp.offset = state.offset;
                vp.onScroll = [st, userOnPopupScroll](float value) {
                    st.mutate().offset = value;
                    st.touch();
                    if (userOnPopupScroll) userOnPopupScroll(value);
                };
                vp.item = [&](size_t index) { emitRow(index); };
                VirtualList(vp, Modifier{}.fixedWidth(innerW).fixedHeight(listH));
            } else {
                Scroll(ScrollProps{ .axis = Orientation::Vertical,
                                    .offset = state.offset,
                                    .contentExtent = totalH,
                                    .onScroll = [st, userOnPopupScroll](float value) {
                                        st.mutate().offset = value;
                                        st.touch();
                                        if (userOnPopupScroll) userOnPopupScroll(value);
                                    } },
                       Modifier{}.fixedWidth(innerW).fixedHeight(listH), [&] {
                           Column(Modifier{}.fixedWidth(innerW), [&] {
                               if (showEmpty) {
                                   if (props.emptySlot) {
                                       Box(Modifier{}.fixedWidth(rowW), props.emptySlot);
                                       return;
                                   }
                                   auto muted = std::make_shared<OptionVisual>();
                                   muted->label = emptyLabel;
                                   muted->muted = true;
                                   muted->height = rowH;
                                   EmitSpec emptyRow;
                                   emptyRow.kind = ComponentKind::Select;
                                   emptyRow.visual = muted;
                                   emptyRow.measure = measureOption;
                                   emptyRow.draw = drawOption;
                                   emptyRow.hitTestable = false;
                                   Emit(emptyRow, Modifier{}.fixedWidth(rowW).fixedHeight(rowH).padding(rowPadX, 0.f));
                                   return;
                               }
                               for (size_t pos = 0; pos < vis.size(); ++pos) emitRow(pos);
                           });
                       });
            }
        }
        if (props.footer) Box(Modifier{}.fixedWidth(innerW).padding(0.f, Tok::number(Tk::kSpaceXs)), props.footer);
    });
}

}  // namespace el::ui
