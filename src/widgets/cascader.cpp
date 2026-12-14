// Cascader & CascaderPanel 实现：共享级联列与搜索模型，支持悬停展开、任意级选择、多选策略、异步懒加载与流畅动效。
#include "el/widgets/cascader.h"

#include "cascader_model.h"

#include "el/core/animation.h"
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
#include <cstddef>
#include <memory>
#include <set>
#include <utility>

namespace el::ui {
namespace {

using detail::CascaderChecked;
using detail::CascaderChildCache;
using detail::CascaderMatch;
using detail::CascaderModel;
using detail::CascaderNode;

constexpr float kColumnMinWidth = 132.f;
constexpr float kColumnMaxWidth = 320.f;
constexpr float kColumnGap = 1.f;
constexpr float kChipPadX = 6.f;
constexpr float kChipCloseSize = 10.f;

float triggerHeightOf(ControlSize size) {
    switch (size) {
        case ControlSize::Sm: return Tok::number(Tk::kControlHeightSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlHeightLg);
        default: return Tok::number(Tk::kInputHeight);
    }
}

FontSpec fontForSize(ControlSize size) {
    FontSpec font = Tok::font(Tk::kFontBase);
    if (size == ControlSize::Sm) font.size = Tok::number(Tk::kFontSizeXs);
    else if (size == ControlSize::Lg) font.size = Tok::number(Tk::kFontSizeBase) + 1.f;
    return font;
}

float padXForSize(ControlSize size) {
    switch (size) {
        case ControlSize::Sm: return Tok::number(Tk::kControlPaddingXSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlPaddingXLg);
        default: return Tok::number(Tk::kInputPaddingX);
    }
}

std::wstring joinValues(const std::vector<std::wstring>& values, std::wstring_view separator, bool allLevels) {
    if (values.empty()) return {};
    if (!allLevels) return values.back();
    std::wstring text;
    for (const std::wstring& value : values) {
        if (!text.empty()) text += separator;
        text += value;
    }
    return text;
}

struct CascaderChip {
    std::wstring text;
    std::vector<std::wstring> rawPath;
    int node = -1;
};

struct CascaderTriggerVisual : VisualBase {
    std::wstring text;
    std::wstring clearIcon;
    std::vector<CascaderChip> chips;
    FontSpec font;
    bool placeholder = false;
    bool open = false;
    float openT = 0.f;
    bool clearable = false;
    bool hasSelection = false;
    bool multiple = false;
    bool collapseTags = false;
    int maxCollapseTags = 2;
    bool typing = false;
    bool invalid = false;
    float height = 0.f;
    float padX = 12.f;
    int hoverChipClose = -1;
};

Rect tailIconRect(const Rect& content, float padX) {
    const float iconW = Tok::number(Tk::kIconSm);
    return Rect{ content.right() - padX - iconW, content.y + (content.h - iconW) * 0.5f, iconW, iconW };
}

Rect triggerTextArea(const Rect& content, const Rect& iconRect, float padX) {
    const float gap = Tok::number(Tk::kSpaceXs);
    const float textX = content.x + padX;
    return Rect{ textX, content.y, std::max(0.f, iconRect.x - gap - textX), content.h };
}

struct ChipSlot {
    Rect chipRect;
    Rect closeRect;
    std::wstring text;
    int node = -1;
    bool closable = false;
};

std::vector<ChipSlot> layoutChips(const Rect& area, const std::vector<CascaderChip>& chips, bool collapseTags,
                                  int maxCollapseTags, bool canClose, const FontSpec& chipFont) {
    std::vector<ChipSlot> out;
    if (chips.empty() || area.w <= 12.f) return out;
    const float chipH = std::min(20.f, std::max(16.f, area.h - 6.f));
    const float chipY = area.y + (area.h - chipH) * 0.5f;
    const float gap = Tok::number(Tk::kSelectTagGap);
    const float closeGap = 3.f;
    float x = area.x;

    auto chipWidth = [&](const std::wstring& text, bool withClose) {
        const float textW = measureText(text, chipFont, kInfinity, false).w;
        return kChipPadX * 2.f + textW + (withClose ? closeGap + kChipCloseSize : 0.f);
    };

    const size_t count = chips.size();
    const size_t shown = collapseTags ? std::min<size_t>(count, static_cast<size_t>(std::max(0, maxCollapseTags))) : count;

    size_t placed = 0;
    for (size_t i = 0; i < shown; ++i) {
        const float w = chipWidth(chips[i].text, canClose);
        const std::wstring restText = L"+" + std::to_wstring(count - i);
        const float restW = chipWidth(restText, false);
        const float reserve = (i + 1 < count) ? gap + restW : 0.f;
        if (i > 0 && x + w + reserve > area.right()) break;
        const float clampedW = std::min(w, std::max(0.f, area.right() - x));
        if (clampedW < 18.f) break;
        const Rect chipRect{ x, chipY, clampedW, chipH };
        Rect closeRect{};
        if (canClose && clampedW > kChipPadX * 2.f + kChipCloseSize) {
            closeRect = Rect{ chipRect.right() - kChipPadX - kChipCloseSize - 2.f,
                              chipY + (chipH - kChipCloseSize - 4.f) * 0.5f, kChipCloseSize + 4.f,
                              kChipCloseSize + 4.f };
        }
        out.push_back(ChipSlot{ chipRect, closeRect, chips[i].text, chips[i].node, canClose });
        x += clampedW + gap;
        placed = i + 1;
    }
    if (placed < count) {
        const std::wstring label = L"+" + std::to_wstring(count - placed);
        const float w = std::min(std::max(0.f, area.right() - x), chipWidth(label, false));
        if (w >= 16.f) out.push_back(ChipSlot{ Rect{ x, chipY, w, chipH }, Rect{}, label, -1, false });
    }
    return out;
}

FontSpec chipFontOf() {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.lineHeight = 0.f;
    return font;
}

Size measureCascaderTrigger(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CascaderTriggerVisual*>(raw);
    float textW = measureText(v.text, v.font, kInfinity, false).w;
    if (v.multiple && !v.chips.empty() && !v.typing) {
        const FontSpec chipFont = chipFontOf();
        const float gap = Tok::number(Tk::kSelectTagGap);
        const size_t count = v.chips.size();
        const size_t shown = v.collapseTags ? std::min<size_t>(count, static_cast<size_t>(std::max(0, v.maxCollapseTags))) : count;
        float chipsW = 0.f;
        for (size_t i = 0; i < shown; ++i) {
            if (i > 0) chipsW += gap;
            chipsW += measureText(v.chips[i].text, chipFont, kInfinity, false).w + 26.f;
        }
        if (shown < count) {
            const std::wstring folded = L"+" + std::to_wstring(count - shown);
            chipsW += gap + measureText(folded, chipFont, kInfinity, false).w + 12.f;
        }
        textW = std::max(textW, chipsW);
    }
    const float gap = Tok::number(Tk::kSpaceXs);
    const float iconW = Tok::number(Tk::kIconSm);
    return { textW + v.padX * 2.f + gap + iconW, v.height };
}

void drawCascaderTrigger(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CascaderTriggerVisual*>(raw);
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
                                          : ((dark ? 0.24f : 0.14f) * f);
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

    const Rect iconRect = tailIconRect(v.bounds, v.padX);
    const bool showClear = !disabled && hovered && v.clearable && v.hasSelection;
    if (showClear) {
        c.drawSvg(SvgRef{ v.clearIcon.c_str() }, iconRect, Tok::color(Tk::kColorTextRegular));
    } else {
        const Color chevronCol = disabled
                                     ? Tok::color(Tk::kColorTextDisabled)
                                     : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), f);
        if (v.openT > 0.005f) c.pushTransform(Mat3x2::rotateAbout(180.f * v.openT, iconRect.center()));
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconChevronDown).c_str() }, iconRect, chevronCol);
        if (v.openT > 0.005f) c.popTransform();
    }

    const Rect textRect = triggerTextArea(v.bounds, iconRect, v.padX);
    if (v.multiple && !v.chips.empty() && !v.typing) {
        const FontSpec chipFont = chipFontOf();
        const std::vector<ChipSlot> slots =
            layoutChips(textRect, v.chips, v.collapseTags, v.maxCollapseTags, !disabled, chipFont);
        const Color chipBg = disabled ? Tok::color(Tk::kColorBgPage) : Tok::color(Tk::kColorBgHover);
        const Color chipBorder = Tok::color(Tk::kColorBorderBase);
        const Color chipFg = disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextRegular);
        const float chipRadius = Tok::number(Tk::kRadiusSm);
        c.pushClip(textRect);
        for (size_t idx = 0; idx < slots.size(); ++idx) {
            const ChipSlot& slot = slots[idx];
            c.fillRoundRect(slot.chipRect, chipRadius, chipBg);
            c.strokeRoundRect(slot.chipRect, chipRadius, chipBorder, 1.f);
            const float rightReserve = slot.closable ? kChipCloseSize + 5.f : kChipPadX;
            const Rect inner{ slot.chipRect.x + kChipPadX, slot.chipRect.y,
                              std::max(0.f, slot.chipRect.w - kChipPadX - rightReserve), slot.chipRect.h };
            paintText(c, slot.text, chipFont, inner, chipFg, Align::Start, false, true);
            if (slot.closable && slot.closeRect.w > 0.f) {
                const bool closeHot = !disabled && static_cast<int>(idx) == v.hoverChipClose;
                if (closeHot) c.fillEllipse(slot.closeRect, Tok::color(Tk::kColorBgActive));
                const Rect closeRect{ slot.closeRect.x + 2.f, slot.closeRect.y + 2.f,
                                      std::max(0.f, slot.closeRect.w - 4.f),
                                      std::max(0.f, slot.closeRect.h - 4.f) };
                c.drawSvg(SvgRef{ Tok::text(Tk::kIconClose).c_str() }, closeRect,
                          closeHot ? Tok::color(Tk::kColorTextPrimary) : chipFg.withAlpha(0.8f));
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

struct CascaderRowVisual : VisualBase {
    std::wstring label;
    bool selected = false;
    bool inActivePath = false;  // 该行是已展开的父级路径一员
    bool highlighted = false;
    bool disabled = false;
    bool expandable = false;
    bool multiple = false;
    bool strictSingle = false;  // 单选 checkStrictly 时显示左侧单选圆圈
    bool checked = false;
    bool half = false;
    bool loading = false;
    bool muted = false;
    bool chrome = false;
};

Size measureCascaderRow(const void*, const Constraints&) {
    return { 0.f, Tok::number(Tk::kSelectOptionHeight) };
}

void drawCheckBox(Canvas& c, const Rect& box, bool checked, bool half, bool disabled) {
    const float radius = Tok::number(Tk::kCheckboxRadius);
    const Color accent = Tok::color(disabled ? Tk::kColorTextDisabled : Tk::kColorPrimary);
    if (checked || half) {
        c.fillRoundRect(box, radius, accent);
        c.drawSvg(SvgRef{ Tok::text(checked ? Tk::kIconCheck : Tk::kIconMinus).c_str() }, box.inset(2.f),
                  Tok::color(Tk::kColorTextOnPrimary));
        return;
    }
    c.fillRoundRect(box, radius, Tok::color(Tk::kColorBgCard));
    c.strokeRoundRect(box, radius, Tok::color(disabled ? Tk::kColorBorderLight : Tk::kColorBorderBase),
                      Tok::number(Tk::kBorderWidth));
}

void drawRadioCircle(Canvas& c, const Rect& box, bool selected, bool disabled) {
    const Color accent = Tok::color(disabled ? Tk::kColorTextDisabled : Tk::kColorPrimary);
    const Point ctr = box.center();
    if (selected) {
        c.fillEllipse(box, accent);
        const float dot = box.w * 0.38f;
        c.fillEllipse(Rect{ ctr.x - dot * 0.5f, ctr.y - dot * 0.5f, dot, dot }, Tok::color(Tk::kColorTextOnPrimary));
    } else {
        c.fillEllipse(box, Tok::color(Tk::kColorBgCard));
        const float r = box.w * 0.5f - 0.5f;
        constexpr float kKappa = 0.5522847498f;
        const float k = r * kKappa;
        Path p;
        p.moveTo(ctr.x + r, ctr.y)
            .cubicTo(ctr.x + r, ctr.y + k, ctr.x + k, ctr.y + r, ctr.x, ctr.y + r)
            .cubicTo(ctr.x - k, ctr.y + r, ctr.x - r, ctr.y + k, ctr.x - r, ctr.y)
            .cubicTo(ctr.x - r, ctr.y - k, ctr.x - k, ctr.y - r, ctr.x, ctr.y - r)
            .cubicTo(ctr.x + k, ctr.y - r, ctr.x + r, ctr.y - k, ctr.x + r, ctr.y)
            .close();
        c.strokePath(p, Tok::color(disabled ? Tk::kColorBorderLight : Tk::kColorBorderBase), 1.f);
    }
}

void drawCascaderRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CascaderRowVisual*>(raw);
    const float radius = Tok::number(Tk::kRadiusSm);
    const bool hot = !v.disabled && !v.muted && (v.highlighted || (v.state & kHover) != 0);
    if (v.selected && !v.muted) c.fillRoundRect(v.bounds, radius, Tok::color(Tk::kColorPrimarySubtle));
    else if (hot) c.fillRoundRect(v.bounds, radius, Tok::color(Tk::kColorBgHover));
    else if (v.inActivePath && !v.muted) c.fillRoundRect(v.bounds, radius, Tok::color(Tk::kColorBgHover).withAlpha(0.55f));
    if (v.chrome) return;

    const float iconW = Tok::number(Tk::kIconSm);
    const float gap = Tok::number(Tk::kSpaceXs);
    Rect content = v.content;
    if ((v.multiple || v.strictSingle) && !v.muted) {
        const float boxSize = Tok::number(Tk::kCheckboxSize);
        const Rect box{ content.x, content.y + (content.h - boxSize) * 0.5f, boxSize, boxSize };
        if (v.multiple) drawCheckBox(c, box, v.checked, v.half, v.disabled);
        else drawRadioCircle(c, box, v.selected, v.disabled);
        const float advance = boxSize + Tok::number(Tk::kCheckboxGap);
        content.x += advance;
        content.w = std::max(0.f, content.w - advance);
    }
    if (v.expandable || v.loading) content.w = std::max(0.f, content.w - iconW - gap);

    FontSpec font = Tok::font(Tk::kFontBase);
    if (v.selected || v.inActivePath) font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    Color fg = Tok::color(Tk::kColorTextRegular);
    if (v.disabled) fg = Tok::color(Tk::kColorTextDisabled);
    else if (v.muted) fg = Tok::color(Tk::kColorTextPlaceholder);
    else if (v.selected || v.inActivePath) fg = Tok::color(Tk::kColorPrimary);
    else if (hot) fg = Tok::color(Tk::kColorTextPrimary);
    paintText(c, v.label, font, content, fg, Align::Start, false, true);

    if (v.loading) {
        const Rect spinRect{ v.content.right() - iconW, v.content.y + (v.content.h - iconW) * 0.5f, iconW, iconW };
        const Point ctr = spinRect.center();
        const float r = std::max(2.f, iconW * 0.5f - 2.f);
        const double sec = animationNowMs() / 1000.0;
        const float deg = static_cast<float>(std::fmod(sec * 260.0, 360.0));
        Path arc;
        addArc(arc, ctr.x, ctr.y, r, deg, 220.f);
        c.strokePath(arc, Tok::color(Tk::kColorPrimary), 1.5f);
        scheduleRedrawTick(16.0);
    } else if (v.expandable) {
        const Rect chevron{ v.content.right() - iconW, v.content.y + (v.content.h - iconW) * 0.5f, iconW, iconW };
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconChevronRight).c_str() }, chevron,
                  Tok::color(v.disabled ? Tk::kColorTextDisabled
                                        : (v.inActivePath ? Tk::kColorPrimary : Tk::kColorTextSecondary)));
    }
}

struct CascaderState {
    bool open = false;
    std::wstring query;
    std::vector<std::wstring> expandPath;
    std::vector<float> offsets;
    float hOffset = 0.f;
    int activeColumn = 0;
    int activeRow = -1;
    int hoverChipClose = -1;
    CascaderChildCache cache;
    std::set<std::wstring> loadingKeys;
    uint64_t asyncGen = 0;
    const void* optionsPtr = nullptr;
    size_t optionsCount = 0;
};

float columnOffsetAt(const CascaderState& s, int column) {
    return column >= 0 && column < static_cast<int>(s.offsets.size()) ? s.offsets[static_cast<size_t>(column)] : 0.f;
}

using AsyncLazyFn = std::function<void(const CascaderOption&, int, const std::vector<std::wstring>&,
                                       std::function<void(std::vector<CascaderOption>)>)>;

struct CascaderCtx {
    std::shared_ptr<CascaderModel> model;
    CascaderChecked checked;
    std::vector<std::vector<int>> columns;
    std::vector<CascaderMatch> matches;
    std::vector<std::wstring> initialExpand;
    std::vector<std::wstring> rawValue;
    std::function<void(const std::vector<std::wstring>&)> onChange;
    std::function<void(const std::vector<std::vector<std::wstring>>&)> onChangeMultiple;
    std::function<void(const std::vector<std::wstring>&)> onExpandChange;
    std::function<void(bool)> onVisibleChange;
    std::function<void()> onClear;
    std::function<void(const std::vector<std::wstring>&)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> notifyFormBlur;
    std::function<void(const CascaderOption&, std::vector<CascaderOption>&)> lazyLoad;
    AsyncLazyFn lazyLoadAsync;
    float listHeight = 0.f;
    bool multiple = false;
    bool strict = false;
    bool emitPath = true;
    bool lazy = false;
    bool filterable = false;
    bool typing = false;
    bool clearable = false;
    bool hasSelection = false;
    bool collapseTags = false;
    int maxCollapseTags = 2;
    bool checkOnClickNode = false;
    bool standalonePanel = false;
    CascaderExpandTrigger expandTrigger = CascaderExpandTrigger::Click;
    CascaderCheckedStrategy checkedStrategy = CascaderCheckedStrategy::Child;
};

void setOpen(const CascaderCtx& ctx, State<CascaderState> st, bool open) {
    if (ctx.standalonePanel) return;
    CascaderState s = st.peek();
    if (s.open == open) return;
    s.open = open;
    s.query.clear();
    s.hOffset = 0.f;
    s.offsets.clear();
    s.activeColumn = 0;
    s.activeRow = -1;
    if (open) s.expandPath = ctx.initialExpand;
    st.set(std::move(s));
    if (ctx.onVisibleChange) ctx.onVisibleChange(open);
}

void loadLazyChildren(const CascaderCtx& ctx, State<CascaderState> st, int node) {
    const CascaderNode& n = ctx.model->nodes[static_cast<size_t>(node)];
    if (!ctx.lazy || n.loaded || n.isLeaf) return;
    const std::vector<std::wstring> pathValues = detail::cascaderValuesOf(*ctx.model, node);
    CascaderOption opt;
    opt.value = n.value;
    opt.label = n.label;
    opt.disabled = n.disabled;
    opt.isLeaf = n.isLeaf;

    if (ctx.lazyLoadAsync) {
        const std::wstring key = n.pathKey;
        CascaderState s = st.peek();
        if (s.loadingKeys.count(key) != 0) return;
        const uint64_t gen = s.asyncGen;
        s.loadingKeys.insert(key);
        st.set(std::move(s));
        ctx.lazyLoadAsync(opt, n.depth, pathValues, [st, key, gen](std::vector<CascaderOption> children) {
            if (!st.valid()) return;
            CascaderState cur = st.peek();
            if (cur.asyncGen != gen) return;
            cur.loadingKeys.erase(key);
            cur.cache[key] = std::move(children);
            st.set(std::move(cur));
        });
        return;
    }
    if (!ctx.lazyLoad) return;
    std::vector<CascaderOption> children;
    ctx.lazyLoad(opt, children);
    CascaderState s = st.peek();
    s.cache[n.pathKey] = std::move(children);
    st.set(std::move(s));
}

std::vector<std::wstring> shapedPath(const std::vector<std::wstring>& values, bool emitPath) {
    if (emitPath || values.empty()) return values;
    return { values.back() };
}

// Parent 策略：若某父节点的全部非禁用已加载子孙都被勾选，仅回传该父节点路径而不列出所有子孙
std::vector<std::vector<std::wstring>> valuesByStrategy(const CascaderModel& model, const CascaderChecked& checked,
                                                        bool strict, bool emitPath, CascaderCheckedStrategy strategy) {
    if (strict || strategy == CascaderCheckedStrategy::Child) {
        return detail::cascaderValuesOfChecked(model, checked, emitPath);
    }
    std::vector<std::vector<std::wstring>> out;
    auto collectParent = [&](auto& self, int idx) -> void {
        const CascaderNode& n = model.nodes[static_cast<size_t>(idx)];
        if (n.disabled) return;
        const int state = detail::cascaderCheckState(model, idx, false, checked);
        if (state == 2) {
            std::vector<std::wstring> vals = detail::cascaderValuesOf(model, idx);
            if (!emitPath && !vals.empty()) vals = { vals.back() };
            out.push_back(std::move(vals));
            return;
        }
        if (state == 1) {
            for (int child : n.children) self(self, child);
        }
    };
    for (int root : model.roots) collectParent(collectParent, root);
    return out;
}

void commitNode(const CascaderCtx& ctx, State<CascaderState> st, int node) {
    if (ctx.multiple) {
        CascaderChecked next = ctx.checked;
        detail::toggleCascaderCheck(*ctx.model, node, ctx.strict, next);
        if (ctx.onChangeMultiple) {
            ctx.onChangeMultiple(valuesByStrategy(*ctx.model, next, ctx.strict, ctx.emitPath, ctx.checkedStrategy));
        }
        return;
    }
    std::vector<std::wstring> values = shapedPath(detail::cascaderValuesOf(*ctx.model, node), ctx.emitPath);
    if (ctx.onChange) ctx.onChange(values);
    if (!ctx.standalonePanel) setOpen(ctx, st, false);
}

void expandNode(const CascaderCtx& ctx, State<CascaderState> st, int node) {
    loadLazyChildren(ctx, st, node);
    const std::vector<std::wstring> values = detail::cascaderValuesOf(*ctx.model, node);
    CascaderState s = st.peek();
    if (s.expandPath == values) return;
    s.expandPath = values;
    s.activeColumn = static_cast<int>(values.size());
    s.activeRow = -1;
    if (s.offsets.size() > values.size()) s.offsets.resize(values.size());
    st.set(std::move(s));
    if (ctx.onExpandChange) ctx.onExpandChange(values);
}

void pickNode(const CascaderCtx& ctx, State<CascaderState> st, int node, bool checkZone) {
    if (node < 0 || node >= static_cast<int>(ctx.model->nodes.size())) return;
    const CascaderNode& n = ctx.model->nodes[static_cast<size_t>(node)];
    if (n.disabled) return;
    if (ctx.lazy && !n.loaded && !n.isLeaf) {
        expandNode(ctx, st, node);
        if (ctx.strict && checkZone) commitNode(ctx, st, node);
        return;
    }
    if (ctx.multiple) {
        if (checkZone || !n.expandable || ctx.checkOnClickNode) commitNode(ctx, st, node);
        else expandNode(ctx, st, node);
        return;
    }
    // 单选 checkStrictly：点左侧单选圆圈或 checkOnClickNode 直接选中并关闭，点文字展开下级
    if (ctx.strict && (checkZone || !n.expandable || ctx.checkOnClickNode)) {
        commitNode(ctx, st, node);
        return;
    }
    if (n.expandable) expandNode(ctx, st, node);
    else commitNode(ctx, st, node);
}

void followActiveRow(const CascaderCtx& ctx, CascaderState& s, bool searching, int count) {
    if (s.activeRow < 0) return;
    const int column = searching ? 0 : s.activeColumn;
    if (static_cast<int>(s.offsets.size()) <= column) s.offsets.resize(static_cast<size_t>(column) + 1, 0.f);
    const float rowH = Tok::number(Tk::kSelectOptionHeight);
    const float view = std::max(rowH, ctx.listHeight);
    const float top = static_cast<float>(s.activeRow) * rowH;
    float& offset = s.offsets[static_cast<size_t>(column)];
    if (top < offset) offset = top;
    else if (top + rowH > offset + view) offset = top + rowH - view;
    offset = std::clamp(offset, 0.f, std::max(0.f, static_cast<float>(count) * rowH - view));
}

bool handlePanelKey(const CascaderCtx& ctx, State<CascaderState> st, int vk) {
    CascaderState s = st.peek();
    if (!s.open && !ctx.standalonePanel) return false;
    if (!ctx.standalonePanel && vk == Key::kEscape) return false;
    const bool searching = !s.query.empty();
    const std::vector<int>* column =
        (!searching && s.activeColumn >= 0 && s.activeColumn < static_cast<int>(ctx.columns.size()))
            ? &ctx.columns[static_cast<size_t>(s.activeColumn)]
            : nullptr;
    const int count = searching ? static_cast<int>(ctx.matches.size()) : (column ? static_cast<int>(column->size()) : 0);
    auto nodeAt = [&](int row) -> int {
        if (row < 0 || row >= count) return -1;
        return searching ? ctx.matches[static_cast<size_t>(row)].node : (*column)[static_cast<size_t>(row)];
    };

    if (vk == Key::kRight && !searching) {
        const int curNode = nodeAt(s.activeRow);
        if (curNode >= 0 && ctx.model->nodes[static_cast<size_t>(curNode)].expandable &&
            !ctx.model->nodes[static_cast<size_t>(curNode)].disabled) {
            expandNode(ctx, st, curNode);
            return true;
        }
    }
    if (vk == Key::kLeft || vk == Key::kRight) {
        if (!searching && !ctx.columns.empty()) {
            const int last = static_cast<int>(ctx.columns.size()) - 1;
            s.activeColumn = std::clamp(s.activeColumn + (vk == Key::kLeft ? -1 : 1), 0, last);
            const int total = static_cast<int>(ctx.columns[static_cast<size_t>(s.activeColumn)].size());
            s.activeRow = total == 0 ? -1 : std::clamp(s.activeRow < 0 ? 0 : s.activeRow, 0, total - 1);
            st.set(std::move(s));
        }
        return true;
    }
    if (vk == Key::kBack) {
        if (ctx.filterable && !s.query.empty()) {
            s.query.pop_back();
            s.offsets.clear();
            s.activeRow = -1;
            st.set(std::move(s));
            return true;
        }
        if (ctx.multiple && s.query.empty() && !ctx.checked.empty()) {
            const auto vals = valuesByStrategy(*ctx.model, ctx.checked, ctx.strict, ctx.emitPath, ctx.checkedStrategy);
            if (!vals.empty()) {
                int target = detail::findCascaderNode(*ctx.model, vals.back());
                if (target < 0 && vals.back().size() == 1) target = detail::findCascaderNodeByValue(*ctx.model, vals.back().front());
                if (target >= 0) {
                    commitNode(ctx, st, target);
                    if (ctx.onRemoveTag) ctx.onRemoveTag(vals.back());
                    return true;
                }
            }
        }
    }
    if (vk == Key::kUp || vk == Key::kDown) {
        if (count == 0) return true;
        const int step = vk == Key::kDown ? 1 : -1;
        int row = s.activeRow;
        int validRow = -1;
        for (int tries = 0; tries < count; ++tries) {
            row = row < 0 ? (step > 0 ? 0 : count - 1) : std::clamp(row + step, 0, count - 1);
            const int node = nodeAt(row);
            if (node >= 0 && !ctx.model->nodes[static_cast<size_t>(node)].disabled) {
                validRow = row;
                break;
            }
            if ((step > 0 && row == count - 1) || (step < 0 && row == 0)) break;
        }
        if (validRow >= 0) {
            s.activeRow = validRow;
            followActiveRow(ctx, s, searching, count);
            st.set(std::move(s));
        }
        return true;
    }
    if (vk == Key::kEnter || vk == Key::kSpace) {
        const int node = nodeAt(s.activeRow);
        if (node < 0) return true;
        const bool pickCommit = searching || ((ctx.multiple || ctx.strict) && vk == Key::kSpace) || ctx.strict;
        pickNode(ctx, st, node, pickCommit);
        return true;
    }
    return false;
}

void appendQuery(const CascaderCtx& ctx, State<CascaderState> st, const std::wstring& text) {
    if (!ctx.filterable || text.empty()) return;
    if (!ctx.standalonePanel && !st.peek().open) setOpen(ctx, st, true);
    CascaderState s = st.peek();
    s.query += text;
    s.offsets.clear();
    s.activeRow = -1;
    st.set(std::move(s));
}

EventFn makeRowHandler(const CascaderCtx& ctx, State<CascaderState> st, int node, bool expandable, bool forceCommit) {
    return [ctx, st, node, expandable, forceCommit](Event& e) -> bool {
        if (e.type == EventType::PointerEnter) {
            if (!forceCommit && expandable && ctx.expandTrigger == CascaderExpandTrigger::Hover) {
                expandNode(ctx, st, node);
            }
            return false;
        }
        if (e.type == EventType::PointerDown) {
            if (e.button != 0) return false;
            e.stop();
            return true;
        }
        if (e.type != EventType::PointerUp || e.button != 0) return false;
        if (!e.insideBounds()) return false;
        bool checkZone = false;
        if (ctx.multiple || (ctx.strict && !ctx.multiple)) {
            const float zone = Tok::number(Tk::kSelectOptionPaddingX) + Tok::number(Tk::kCheckboxSize) +
                               Tok::number(Tk::kCheckboxGap);
            checkZone = e.pos.x <= zone;
        }
        pickNode(ctx, st, node, forceCommit || checkZone);
        e.stop();
        return true;
    };
}

void clearSelection(const CascaderCtx& ctx) {
    if (ctx.onClear) ctx.onClear();
    if (ctx.multiple) {
        if (ctx.onChangeMultiple) ctx.onChangeMultiple({});
    } else if (ctx.onChange) {
        ctx.onChange({});
    }
}

EventFn makeTriggerHandler(const CascaderCtx& ctx, State<CascaderState> st, std::vector<CascaderChip> chips, float padX) {
    EventFn click = makeClickHandler([ctx, st] { setOpen(ctx, st, !st.peek().open); });
    return [ctx, st, click, chips = std::move(chips), padX](Event& e) -> bool {
        switch (e.type) {
            case EventType::KeyDown:
                if (st.peek().open) return handlePanelKey(ctx, st, e.vk);
                if (e.vk == Key::kDown || e.vk == Key::kUp || e.vk == Key::kEnter || e.vk == Key::kSpace) {
                    setOpen(ctx, st, true);
                    return true;
                }
                return false;
            case EventType::Char: {
                wchar_t scratch = 0;
                const std::wstring_view raw = e.charText(scratch);
                if (!ctx.filterable || raw.empty() || (raw.size() == 1 && raw[0] < L' ')) return false;
                appendQuery(ctx, st, std::wstring(raw));
                return true;
            }
            case EventType::CompositionCommit:
                if (!ctx.filterable) return false;
                appendQuery(ctx, st, e.text ? std::wstring(e.text, static_cast<size_t>(e.textLength)) : std::wstring());
                return true;
            case EventType::FocusIn:
                if (ctx.onFocus) ctx.onFocus();
                return false;
            case EventType::FocusOut:
                if (ctx.onBlur) ctx.onBlur();
                if (ctx.notifyFormBlur) ctx.notifyFormBlur();
                return false;
            case EventType::PointerMove: {
                if (ctx.multiple && !ctx.typing && !chips.empty()) {
                    const Rect iconRect = tailIconRect(e.bounds, padX);
                    const Rect textArea = triggerTextArea(e.bounds, iconRect, padX);
                    const auto slots = layoutChips(textArea, chips, ctx.collapseTags, ctx.maxCollapseTags, true, chipFontOf());
                    int hover = -1;
                    for (size_t i = 0; i < slots.size(); ++i) {
                        if (slots[i].closable && slots[i].closeRect.contains(e.windowPos)) {
                            hover = static_cast<int>(i);
                            break;
                        }
                    }
                    if (st.peek().hoverChipClose != hover) {
                        st.mutate().hoverChipClose = hover;
                        st.touch();
                    }
                }
                return false;
            }
            case EventType::PointerLeave:
                if (st.peek().hoverChipClose != -1) {
                    st.mutate().hoverChipClose = -1;
                    st.touch();
                }
                return false;
            case EventType::PointerDown: {
                if (e.button != 0) break;
                const Rect iconRect = tailIconRect(e.bounds, padX);
                if (ctx.clearable && ctx.hasSelection && iconRect.inset(-4.f).contains(e.windowPos)) {
                    setOpen(ctx, st, false);
                    clearSelection(ctx);
                    e.stop();
                    return true;
                }
                if (ctx.multiple && !ctx.typing && !chips.empty()) {
                    const Rect textArea = triggerTextArea(e.bounds, iconRect, padX);
                    for (const ChipSlot& slot : layoutChips(textArea, chips, ctx.collapseTags, ctx.maxCollapseTags,
                                                            true, chipFontOf())) {
                        if (slot.closable && slot.closeRect.contains(e.windowPos)) {
                            if (ctx.onRemoveTag) {
                                const size_t idx = static_cast<size_t>(slot.node);
                                (void)idx;
                                for (const CascaderChip& ch : chips) {
                                    if (ch.node == slot.node) { ctx.onRemoveTag(ch.rawPath); break; }
                                }
                            }
                            pickNode(ctx, st, slot.node, true);
                            e.stop();
                            return true;
                        }
                    }
                }
                break;
            }
            default: break;
        }
        return click(e);
    };
}

EventFn makePanelHandler(const CascaderCtx& ctx, State<CascaderState> st) {
    return [ctx, st](Event& e) -> bool {
        switch (e.type) {
            case EventType::KeyDown: return handlePanelKey(ctx, st, e.vk);
            case EventType::Char: {
                wchar_t scratch = 0;
                const std::wstring_view raw = e.charText(scratch);
                if (!ctx.filterable || raw.empty() || (raw.size() == 1 && raw[0] < L' ')) return false;
                appendQuery(ctx, st, std::wstring(raw));
                return true;
            }
            case EventType::CompositionCommit:
                if (!ctx.filterable) return false;
                appendQuery(ctx, st, e.text ? std::wstring(e.text, static_cast<size_t>(e.textLength)) : std::wstring());
                return true;
            default: return false;
        }
    };
}

void emitPanelColumns(const CascaderProps& props, const CascaderCtx& ctx, State<CascaderState> st,
                      const CascaderState& state, int selected, const std::wstring& emptyStr,
                      float minWidth, float& outVisibleW, float& outPadX, Slot& bodyEmitter) {
    const float padX = Tok::number(Tk::kSpaceXs);
    const float optPadX = Tok::number(Tk::kSelectOptionPaddingX);
    const float rowH = Tok::number(Tk::kSelectOptionHeight);
    const float iconW = Tok::number(Tk::kIconSm);
    const float gap = Tok::number(Tk::kSpaceXs);
    const FontSpec baseFont = Tok::font(Tk::kFontBase);
    const bool hasIndicator = props.multiple || props.checkStrictly;
    const float boxW = hasIndicator ? Tok::number(Tk::kCheckboxSize) + Tok::number(Tk::kCheckboxGap) : 0.f;
    const float fixedRowW = optPadX * 2.f + boxW + gap + iconW;
    const bool searching = !state.query.empty();

    auto columnWidthOf = [&](const std::wstring& widestText) {
        return std::clamp(fixedRowW + measureText(widestText, baseFont, kInfinity, false).w, kColumnMinWidth,
                          kColumnMaxWidth);
    };

    const CascaderModel& model = *ctx.model;
    std::vector<float> colWidths;
    float contentW = 0.f;
    if (searching) {
        std::wstring widest;
        float widestW = 0.f;
        for (const CascaderMatch& match : ctx.matches) {
            const float w = measureText(match.text, baseFont, kInfinity, false).w;
            if (w > widestW) { widestW = w; widest = match.text; }
        }
        contentW = columnWidthOf(widest);
    } else {
        for (const std::vector<int>& column : ctx.columns) {
            std::wstring widest;
            float widestW = 0.f;
            for (int index : column) {
                const std::wstring& label = model.nodes[static_cast<size_t>(index)].label;
                const float w = measureText(label, baseFont, kInfinity, false).w;
                if (w > widestW) { widestW = w; widest = label; }
            }
            const float w = columnWidthOf(widest);
            colWidths.push_back(w);
            contentW += w;
        }
        contentW += kColumnGap * static_cast<float>(std::max(0, static_cast<int>(ctx.columns.size()) - 1));
    }

    Window* winPtr = currentWindow();
    const float maxPanelW = std::max(Tok::number(Tk::kPopoverMaxWidth), (winPtr ? winPtr->size().w : 800.f) * 0.7f);
    const float visibleW = std::max(std::min(contentW, maxPanelW), minWidth);
    const int activeColumn = std::clamp(state.activeColumn, 0, std::max(0, static_cast<int>(ctx.columns.size()) - 1));
    outVisibleW = visibleW;
    outPadX = padX;

    // 处于展开路径中的祖先集合：用于渲染 in-active-path 高亮
    std::set<std::wstring> activePathKeys;
    {
        std::vector<std::wstring> prefix;
        for (const std::wstring& val : state.expandPath) {
            prefix.push_back(val);
            activePathKeys.insert(detail::cascaderPathKey(prefix));
        }
    }

    const auto modelPtr = ctx.model;
    bodyEmitter = [props, ctx, st, state, modelPtr, visibleW, optPadX, rowH, activeColumn, searching, contentW,
                   colWidths = std::move(colWidths), activePathKeys = std::move(activePathKeys),
                   selected, emptyStr]() mutable {
        const CascaderModel& model = *modelPtr;
        auto makeRowVisual = [&](const std::wstring& label, bool expandable, bool disabled, bool selectedRow,
                                 bool inPath, bool highlighted, int checkState, bool isLoading, bool muted) {
            auto vis = std::make_shared<CascaderRowVisual>();
            vis->label = label;
            vis->expandable = expandable;
            vis->disabled = disabled;
            vis->multiple = props.multiple;
            vis->strictSingle = !props.multiple && props.checkStrictly;
            vis->selected = selectedRow;
            vis->inActivePath = inPath;
            vis->highlighted = highlighted;
            vis->loading = isLoading;
            vis->muted = muted;
            vis->checked = checkState == 2;
            vis->half = checkState == 1;
            return vis;
        };

        auto emitRow = [&](const std::wstring& label, int node, int level, bool expandable, bool disabled,
                           bool selectedRow, bool inPath, bool highlighted, bool forceCommit) {
            const int checkState =
                props.multiple ? detail::cascaderCheckState(model, node, props.checkStrictly, ctx.checked) : 0;
            const CascaderNode& cn = model.nodes[static_cast<size_t>(node)];
            const bool isLoading = state.loadingKeys.count(cn.pathKey) != 0;
            auto vis = makeRowVisual(label, expandable, disabled, selectedRow, inPath, highlighted, checkState,
                                     isLoading, false);
            if (props.nodeSlot) vis->chrome = true;

            Semantics rowSem;
            rowSem.role = Role::Option;
            rowSem.label = label;
            rowSem.disabled = disabled;
            rowSem.selected = selectedRow;
            rowSem.checked = checkState == 2;
            if (!disabled) {
                rowSem.select = [ctx, st, node, forceCommit] { pickNode(ctx, st, node, forceCommit || ctx.multiple || ctx.strict); };
                rowSem.invoke = rowSem.select;
            }
            EmitSpec row;
            row.kind = ComponentKind::Cascader;
            row.visual = vis;
            row.measure = measureCascaderRow;
            row.draw = drawCascaderRow;
            row.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
            row.semantics = &rowSem;
            row.onEvent = disabledGuard(disabled, makeRowHandler(ctx, st, node, expandable, forceCommit));
            Modifier rowMod = Modifier{}.fixedHeight(rowH).growWeight(1.f).padding(optPadX, 0.f);
            applyCursor(rowMod, disabled);
            if (!props.nodeSlot) {
                Emit(row, std::move(rowMod));
                return;
            }
            CascaderOption optCopy{ cn.value, cn.label, {}, cn.disabled, cn.isLeaf };
            row.layout = LayoutKind::Row;
            Emit(row, std::move(rowMod), [&] { props.nodeSlot(optCopy, !cn.expandable, level); });
        };

        auto emitOptionRow = [&](int columnIndex, int row) {
            const int node = ctx.columns[static_cast<size_t>(columnIndex)][static_cast<size_t>(row)];
            const CascaderNode& n = model.nodes[static_cast<size_t>(node)];
            const bool isSelected = !props.multiple && node == selected;
            const bool inPath = !isSelected && activePathKeys.count(n.pathKey) != 0;
            emitRow(n.label, node, n.depth, n.expandable, n.disabled, isSelected, inPath,
                    columnIndex == activeColumn && row == state.activeRow, false);
        };

        auto emitMatchRow = [&](int row) {
            const CascaderMatch& match = ctx.matches[static_cast<size_t>(row)];
            const CascaderNode& n = model.nodes[static_cast<size_t>(match.node)];
            emitRow(match.text, match.node, n.depth, false, n.disabled, !props.multiple && match.node == selected,
                    false, row == state.activeRow, true);
        };

        auto emitEmptyRow = [&] {
            if (props.emptySlot) {
                Box(Modifier{}.fixedWidth(visibleW).padding(optPadX, 8.f), props.emptySlot);
                return;
            }
            auto vis = makeRowVisual(emptyStr, false, false, false, false, false, 0, false, true);
            EmitSpec row;
            row.kind = ComponentKind::Cascader;
            row.visual = vis;
            row.measure = measureCascaderRow;
            row.draw = drawCascaderRow;
            row.hitTestable = false;
            Emit(row, Modifier{}.fixedWidth(visibleW).fixedHeight(rowH).padding(optPadX, 0.f));
        };

        if (props.header) Box(Modifier{}.fixedWidth(visibleW).padding(0.f, Tok::number(Tk::kSpaceXs)), props.header);

        if (searching) {
            if (ctx.matches.empty()) {
                emitEmptyRow();
            } else {
                VirtualList(VirtualListProps{ .itemCount = ctx.matches.size(),
                                              .itemSize = rowH,
                                              .offset = columnOffsetAt(state, 0),
                                              .onScroll =
                                                  [st](float value) {
                                                      CascaderState& s = st.mutate();
                                                      if (s.offsets.empty()) s.offsets.resize(1, 0.f);
                                                      s.offsets[0] = value;
                                                      st.touch();
                                                  },
                                              .item = [&](size_t row) { emitMatchRow(static_cast<int>(row)); },
                                              .showBar = true },
                            Modifier{}.fixedWidth(visibleW).fixedHeight(ctx.listHeight));
            }
        } else if (model.roots.empty()) {
            emitEmptyRow();
        } else {
            auto emitColumn = [&](size_t index) {
                if (index > 0) {
                    Box(Modifier{}.fixedWidth(kColumnGap).fixedHeight(ctx.listHeight)
                            .background(Tok::color(Tk::kColorBorderLighter)));
                }
                const std::ptrdiff_t depth = static_cast<std::ptrdiff_t>(std::min(index, state.expandPath.size()));
                const std::vector<std::wstring> prefix(state.expandPath.begin(), state.expandPath.begin() + depth);
                const uint64_t key =
                    index == 0 ? 1u : static_cast<uint64_t>(std::hash<std::wstring>{}(detail::cascaderPathKey(prefix))) + 2u;
                const std::vector<int>& nodes = ctx.columns[index];
                const float colW = colWidths[index];
                Key(key, [&] {
                    VirtualList(VirtualListProps{ .itemCount = nodes.size(),
                                                  .itemSize = rowH,
                                                  .offset = columnOffsetAt(state, static_cast<int>(index)),
                                                  .onScroll =
                                                      [st, index](float value) {
                                                          CascaderState& s = st.mutate();
                                                          if (s.offsets.size() <= index) s.offsets.resize(index + 1, 0.f);
                                                          s.offsets[index] = value;
                                                          st.touch();
                                                      },
                                                  .item = [&, index](size_t row) { emitOptionRow(static_cast<int>(index), static_cast<int>(row)); },
                                                  .showBar = true },
                                Modifier{}.fixedWidth(colW).fixedHeight(ctx.listHeight));
                });
            };

            if (contentW > visibleW + 0.5f) {
                Scroll(ScrollProps{ .axis = Orientation::Horizontal,
                                    .offset = state.hOffset,
                                    .contentExtent = contentW,
                                    .onScroll =
                                        [st](float value) {
                                            st.mutate().hOffset = value;
                                            st.touch();
                                        } },
                       Modifier{}.fixedWidth(visibleW).fixedHeight(ctx.listHeight), [&] {
                           Row(Modifier{}.fixedHeight(ctx.listHeight), [&] {
                               for (size_t i = 0; i < ctx.columns.size(); ++i) emitColumn(i);
                           });
                       });
            } else {
                Row(Modifier{}.fixedHeight(ctx.listHeight), [&] {
                    for (size_t i = 0; i < ctx.columns.size(); ++i) emitColumn(i);
                });
            }
        }

        if (props.footer) Box(Modifier{}.fixedWidth(visibleW).padding(0.f, Tok::number(Tk::kSpaceXs)), props.footer);
    };
}

}  // namespace

void Cascader(const CascaderProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = props.invalid || formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<CascaderState> st = UseState<CascaderState>(CascaderState{});
    const CascaderState state = st.get();
    PresenceSpec dropSpec;
    dropSpec.enterMs = 175;
    dropSpec.exitMs = 110;
    dropSpec.useSpringEnter = true;
    dropSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(state.open, dropSpec);
    const float chevronT = UseSpringFloat(state.open ? 1.f : 0.f, SpringSpec::snappy());

    static const std::vector<CascaderOption> kNoOptions;
    const void* optPtr = props.options;
    const size_t optCnt = props.options ? props.options->size() : 0;
    if (state.optionsPtr != optPtr || state.optionsCount != optCnt) {
        CascaderState& mut = st.mutate();
        if (mut.optionsPtr != nullptr) {
            ++mut.asyncGen;
            mut.loadingKeys.clear();
            mut.cache.clear();
        }
        mut.optionsPtr = optPtr;
        mut.optionsCount = optCnt;
    }
    auto model = std::make_shared<CascaderModel>();
    detail::buildCascaderModel(props.options ? *props.options : kNoOptions, st.peek().cache, props.lazy, *model);

    CascaderChecked checked;
    if (props.multiple) {
        detail::cascaderCheckedFromValues(*model, props.values, props.checkStrictly, props.emitPath, checked);
    }
    int selected = props.value.empty() ? -1 : detail::findCascaderNode(*model, props.value);
    if (selected < 0 && props.value.size() == 1) selected = detail::findCascaderNodeByValue(*model, props.value.front());

    const bool hasSelection = props.multiple ? !props.values.empty() : !props.value.empty();
    const bool typing = state.open && props.filterable && !state.query.empty();
    const std::wstring placeholderStr =
        props.placeholder.empty() ? loc.selectPlaceholder : std::wstring(props.placeholder);
    const std::wstring emptyStr = props.emptyText.empty() ? loc.noMatch : std::wstring(props.emptyText);

    std::vector<CascaderChip> chips;
    if (props.multiple) {
        if (props.showCheckedStrategy == CascaderCheckedStrategy::Parent && !props.checkStrictly) {
            const auto collapsedPaths =
                valuesByStrategy(*model, checked, false, true, CascaderCheckedStrategy::Parent);
            for (const auto& path : collapsedPaths) {
                const int idx = detail::findCascaderNode(*model, path);
                if (idx >= 0) {
                    chips.push_back(CascaderChip{
                        detail::cascaderPathText(*model, idx, props.separator, props.showAllLevels), path, idx });
                }
            }
        } else {
            for (size_t i = 0; i < model->nodes.size(); ++i) {
                if (checked.count(model->nodes[i].pathKey) == 0) continue;
                chips.push_back(CascaderChip{
                    detail::cascaderPathText(*model, static_cast<int>(i), props.separator, props.showAllLevels),
                    detail::cascaderValuesOf(*model, static_cast<int>(i)), static_cast<int>(i) });
            }
        }
    }

    std::wstring displayText;
    if (typing) {
        displayText = state.query;
    } else if (!hasSelection) {
        displayText = placeholderStr;
    } else if (!props.multiple) {
        displayText = selected >= 0 ? detail::cascaderPathText(*model, selected, props.separator, props.showAllLevels)
                                    : joinValues(props.value, props.separator, props.showAllLevels);
    }

    const float rowH = Tok::number(Tk::kSelectOptionHeight);
    const float maxDropH = props.dropdownHeight > 0.f ? props.dropdownHeight : Tok::number(Tk::kSelectDropdownMaxHeight);
    const int maxRows = std::max(1, static_cast<int>(maxDropH / rowH));

    CascaderCtx ctx;
    ctx.model = model;
    ctx.checked = checked;
    ctx.multiple = props.multiple;
    ctx.strict = props.checkStrictly;
    ctx.emitPath = props.emitPath;
    ctx.lazy = props.lazy;
    ctx.filterable = props.filterable;
    ctx.typing = typing;
    ctx.clearable = props.clearable;
    ctx.hasSelection = hasSelection;
    ctx.collapseTags = props.collapseTags;
    ctx.maxCollapseTags = props.maxCollapseTags;
    ctx.checkOnClickNode = props.checkOnClickNode;
    ctx.expandTrigger = props.expandTrigger;
    ctx.checkedStrategy = props.showCheckedStrategy;
    ctx.onChange = props.onChange;
    ctx.onChangeMultiple = props.onChangeMultiple;
    ctx.onExpandChange = props.onExpandChange;
    ctx.onVisibleChange = props.onVisibleChange;
    ctx.onClear = props.onClear;
    ctx.onRemoveTag = props.onRemoveTag;
    ctx.onFocus = props.onFocus;
    ctx.onBlur = props.onBlur;
    ctx.notifyFormBlur = formStatus.onBlur;
    ctx.lazyLoad = props.lazyLoad;
    ctx.lazyLoadAsync = props.lazyLoadAsync;
    detail::buildCascaderColumns(*model, state.expandPath, ctx.columns);
    if (!state.query.empty()) {
        detail::matchCascader(*model, state.query, props.multiple || props.checkStrictly, props.filterMethod,
                              props.separator, ctx.matches);
    }
    if (selected >= 0) {
        ctx.initialExpand = detail::cascaderValuesOf(*model, selected);
    } else if (props.multiple) {
        for (size_t i = 0; i < model->nodes.size(); ++i) {
            if (checked.count(model->nodes[i].pathKey) == 0) continue;
            ctx.initialExpand = detail::cascaderValuesOf(*model, static_cast<int>(i));
            break;
        }
    }

    int rows = 1;
    if (state.query.empty()) {
        for (const std::vector<int>& column : ctx.columns) rows = std::max(rows, static_cast<int>(column.size()));
    } else {
        rows = std::clamp(static_cast<int>(ctx.matches.size()), 1, maxRows);
    }
    ctx.listHeight = static_cast<float>(std::min(std::max(rows, 4), maxRows)) * rowH;

    const float padX = padXForSize(effSize);
    auto visual = std::make_shared<CascaderTriggerVisual>();
    visual->font = fontForSize(effSize);
    visual->padX = padX;
    visual->open = state.open;
    visual->openT = std::clamp(chevronT, 0.f, 1.f);
    visual->placeholder = !typing && !hasSelection;
    visual->typing = typing;
    visual->text = displayText;
    visual->clearIcon = std::wstring(props.clearIcon);
    visual->chips = chips;
    visual->clearable = props.clearable;
    visual->hasSelection = hasSelection;
    visual->multiple = props.multiple;
    visual->collapseTags = props.collapseTags;
    visual->maxCollapseTags = props.maxCollapseTags;
    visual->invalid = invalid;
    visual->height = triggerHeightOf(effSize);
    visual->hoverChipClose = state.hoverChipClose;
    if (disabled) visual->state |= kDisabled;

    applyCursor(m, disabled);

    Semantics sem;
    sem.role = Role::ComboBox;
    sem.label = placeholderStr;
    sem.value = displayText;
    sem.disabled = disabled;
    sem.expandable = true;
    sem.expanded = state.open;
    sem.focusable = !disabled;
    sem.mergeDescendants = true;
    if (!disabled) {
        sem.toggleExpand = [ctx, st] { setOpen(ctx, st, !st.peek().open); };
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Cascader;
    spec.visual = visual;
    spec.measure = measureCascaderTrigger;
    spec.draw = drawCascaderTrigger;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = !disabled;
    spec.textInput = props.filterable && !disabled;
    spec.customFocusRing = true;
    spec.semantics = &sem;
    spec.onEvent = disabledGuard(disabled, makeTriggerHandler(ctx, st, chips, padX));
    const NodeRef trigger = Emit(spec, m);
    if (!ps.mounted) return;

    Rect trigRect{};
    const float fitW = (props.fitInputWidth && nodeRect(trigger, &trigRect) && trigRect.w > 0.f)
                           ? trigRect.w
                           : ((m.set & kModWidth) ? m.width : 0.f);
    float visibleW = 0.f;
    float padXPanel = 0.f;
    Slot body;
    emitPanelColumns(props, ctx, st, state, selected, emptyStr, fitW, visibleW, padXPanel, body);

    std::function<void()> close = [ctx, st] { setOpen(ctx, st, false); };

    auto panelVisual = std::make_shared<detail::SurfaceVisual>();
    panelVisual->radius = Tok::number(Tk::kRadiusLg);
    panelVisual->bg = detail::elevatedSurfaceColor();
    panelVisual->border = Tok::color(Tk::kColorBorderBase);

    EmitSpec panel;
    panel.kind = ComponentKind::Cascader;
    panel.layout = LayoutKind::Column;
    panel.visual = panelVisual;
    panel.draw = detail::drawSurface;
    panel.focusable = !disabled && state.open;
    panel.textInput = ctx.filterable && !disabled && state.open;
    panel.hitTestable = state.open;
    panel.inert = !state.open;
    panel.onEvent = disabledGuard(disabled, makePanelHandler(ctx, st));
    Modifier panelMod = Modifier{}.fixedWidth(visibleW + padXPanel * 2.f).padding(padXPanel);
    applyPresenceMotion(panelMod, ps, props.placement, 6.f, 0.97f);

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.placement = props.placement;
    os.anchor = trigger.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = state.open;
    os.onDismiss = state.open ? close : std::function<void()>{};

    EmitOverlay(os, panel, std::move(panelMod), std::move(body));
}

void CascaderPanel(const CascaderProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();
    const bool disabled = props.disabled || formStatus.disabled;

    State<CascaderState> st = UseState<CascaderState>(CascaderState{});
    const CascaderState state = st.get();

    static const std::vector<CascaderOption> kNoOptions;
    const void* optPtr = props.options;
    const size_t optCnt = props.options ? props.options->size() : 0;
    if (state.optionsPtr != optPtr || state.optionsCount != optCnt) {
        CascaderState& mut = st.mutate();
        if (mut.optionsPtr != nullptr) {
            ++mut.asyncGen;
            mut.loadingKeys.clear();
            mut.cache.clear();
        }
        mut.optionsPtr = optPtr;
        mut.optionsCount = optCnt;
    }
    auto model = std::make_shared<CascaderModel>();
    detail::buildCascaderModel(props.options ? *props.options : kNoOptions, st.peek().cache, props.lazy, *model);

    CascaderChecked checked;
    if (props.multiple) {
        detail::cascaderCheckedFromValues(*model, props.values, props.checkStrictly, props.emitPath, checked);
    }
    int selected = props.value.empty() ? -1 : detail::findCascaderNode(*model, props.value);
    if (selected < 0 && props.value.size() == 1) selected = detail::findCascaderNodeByValue(*model, props.value.front());

    const std::wstring emptyStr = props.emptyText.empty() ? loc.noMatch : std::wstring(props.emptyText);
    const float rowH = Tok::number(Tk::kSelectOptionHeight);
    const float maxDropH = props.dropdownHeight > 0.f ? props.dropdownHeight : Tok::number(Tk::kSelectDropdownMaxHeight);
    const int maxRows = std::max(1, static_cast<int>(maxDropH / rowH));

    CascaderCtx ctx;
    ctx.model = model;
    ctx.checked = checked;
    ctx.multiple = props.multiple;
    ctx.strict = props.checkStrictly;
    ctx.emitPath = props.emitPath;
    ctx.lazy = props.lazy;
    ctx.standalonePanel = true;
    ctx.checkOnClickNode = props.checkOnClickNode;
    ctx.expandTrigger = props.expandTrigger;
    ctx.checkedStrategy = props.showCheckedStrategy;
    ctx.onChange = props.onChange;
    ctx.onChangeMultiple = props.onChangeMultiple;
    ctx.onExpandChange = props.onExpandChange;
    ctx.lazyLoad = props.lazyLoad;
    ctx.lazyLoadAsync = props.lazyLoadAsync;
    detail::buildCascaderColumns(*model, state.expandPath, ctx.columns);

    int rows = 1;
    for (const std::vector<int>& column : ctx.columns) rows = std::max(rows, static_cast<int>(column.size()));
    ctx.listHeight = static_cast<float>(std::min(std::max(rows, 4), maxRows)) * rowH;

    float visibleW = 0.f;
    float padXPanel = 0.f;
    Slot body;
    emitPanelColumns(props, ctx, st, state, selected, emptyStr, (m.set & kModWidth) ? m.width : 0.f,
                     visibleW, padXPanel, body);

    if ((m.set & kModBackground) == 0) m.background(Tok::color(Tk::kColorBgCard));
    if ((m.set & kModBorder) == 0) m.border(Tok::color(Tk::kColorBorderBase));
    if ((m.set & kModRadius) == 0) m.radius(Tok::number(Tk::kRadiusMd));
    if ((m.set & kModPadding) == 0) m.padding(padXPanel);

    EmitSpec panel;
    panel.kind = ComponentKind::Cascader;
    panel.layout = LayoutKind::Column;
    panel.focusable = !disabled;
    panel.onEvent = disabledGuard(disabled, makePanelHandler(ctx, st));
    Emit(panel, std::move(m), std::move(body));
}

}  // namespace el::ui
