// TreeSelect 实现：支持单选/多选芯片、任意级/仅叶子选择、键盘入树导航、展开态与懒加载标签持久化。
#include "el/widgets/tree_select.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"
#include "shadow.h"

#include <algorithm>
#include <memory>
#include <set>
#include <unordered_map>
#include <utility>

namespace el::ui {
namespace {

struct TreeChip {
    std::wstring label;
    std::wstring key;
};

struct ChipSlot {
    Rect chipRect;
    Rect closeRect;
    std::wstring text;
    std::wstring key;
    bool closable = false;
};

constexpr float kChipPadX = 6.f;
constexpr float kChipCloseSize = 10.f;

float heightForSize(ControlSize sz) {
    switch (sz) {
        case ControlSize::Sm: return Tok::number(Tk::kControlHeightSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlHeightLg);
        default: return Tok::number(Tk::kInputHeight);
    }
}

float padXForSize(ControlSize sz) {
    switch (sz) {
        case ControlSize::Sm: return Tok::number(Tk::kControlPaddingXSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlPaddingXLg);
        default: return Tok::number(Tk::kInputPaddingX);
    }
}

FontSpec fontForSize(ControlSize sz) {
    FontSpec font = Tok::font(Tk::kFontBase);
    if (sz == ControlSize::Sm) font.size = Tok::number(Tk::kFontSizeXs);
    else if (sz == ControlSize::Lg) font.size = Tok::number(Tk::kFontSizeBase) + 1.f;
    return font;
}

FontSpec chipFontOf() {
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(Tk::kFontSizeXs);
    f.lineHeight = 0.f;
    return f;
}

std::vector<ChipSlot> layoutTreeChips(const Rect& area, const std::vector<TreeChip>& chips,
                                      bool collapseTags, int maxCollapseTags, bool canClose,
                                      const FontSpec& chipFont) {
    std::vector<ChipSlot> out;
    if (chips.empty() || area.w <= 12.f) return out;
    const float chipH = std::min(20.f, std::max(16.f, area.h - 6.f));
    const float chipY = area.y + (area.h - chipH) * 0.5f;
    const float gap = Tok::number(Tk::kSelectTagGap);
    float x = area.x;

    auto chipW = [&](const std::wstring& txt, bool closeable) {
        return kChipPadX * 2.f + measureText(txt, chipFont, kInfinity, false).w + (closeable ? 3.f + kChipCloseSize : 0.f);
    };
    const size_t n = chips.size();
    const size_t shown = collapseTags ? std::min<size_t>(n, static_cast<size_t>(std::max(0, maxCollapseTags))) : n;
    size_t placed = 0;
    for (size_t i = 0; i < shown; ++i) {
        const float w = chipW(chips[i].label, canClose);
        const float restW = chipW(L"+" + std::to_wstring(n - i), false);
        const float reserve = (i + 1 < n) ? gap + restW : 0.f;
        if (i > 0 && x + w + reserve > area.right()) break;
        const float cw = std::min(w, std::max(0.f, area.right() - x));
        if (cw < 18.f) break;
        const Rect cr{ x, chipY, cw, chipH };
        Rect xr{};
        if (canClose && cw > kChipPadX * 2.f + kChipCloseSize) {
            xr = Rect{ cr.right() - kChipPadX - kChipCloseSize - 2.f, chipY + (chipH - kChipCloseSize - 4.f) * 0.5f,
                       kChipCloseSize + 4.f, kChipCloseSize + 4.f };
        }
        out.push_back(ChipSlot{ cr, xr, chips[i].label, chips[i].key, canClose });
        x += cw + gap;
        placed = i + 1;
    }
    if (placed < n) {
        const std::wstring badge = L"+" + std::to_wstring(n - placed);
        const float bw = std::min(std::max(0.f, area.right() - x), chipW(badge, false));
        if (bw >= 16.f) out.push_back(ChipSlot{ Rect{ x, chipY, bw, chipH }, Rect{}, badge, L"", false });
    }
    return out;
}

struct TreeSelectVisual : VisualBase {
    std::wstring text;
    std::wstring clearIcon;
    std::vector<TreeChip> chips;
    FontSpec font;
    float height = 32.f;
    float padX = 12.f;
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
    int hoverChipClose = -1;
};

Rect tailIconRect(const Rect& bounds, float padX) {
    const float iconW = Tok::number(Tk::kIconSm);
    return Rect{ bounds.right() - padX - iconW, bounds.y + (bounds.h - iconW) * 0.5f, iconW, iconW };
}

Rect textAreaOf(const Rect& bounds, const Rect& iconRect, float padX) {
    const float gap = Tok::number(Tk::kSpaceXs);
    const float textX = bounds.x + padX;
    return Rect{ textX, bounds.y, std::max(0.f, iconRect.x - gap - textX), bounds.h };
}

Size measureTreeSelect(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TreeSelectVisual*>(raw);
    float textW = measureText(v.text, v.font, kInfinity, false).w;
    if (v.multiple && !v.chips.empty() && !v.typing) {
        const FontSpec cf = chipFontOf();
        const float gap = Tok::number(Tk::kSelectTagGap);
        const size_t n = v.chips.size();
        const size_t shown = v.collapseTags ? std::min<size_t>(n, static_cast<size_t>(std::max(0, v.maxCollapseTags))) : n;
        float cw = 0.f;
        for (size_t i = 0; i < shown; ++i) {
            if (i > 0) cw += gap;
            cw += measureText(v.chips[i].label, cf, kInfinity, false).w + 26.f;
        }
        if (shown < n) cw += gap + 32.f;
        textW = std::max(textW, cw);
    }
    const float gap = Tok::number(Tk::kSpaceXs);
    return { textW + v.padX * 2.f + gap + Tok::number(Tk::kIconSm), v.height };
}

void drawTreeSelect(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TreeSelectVisual*>(raw);
    const bool disabled = (v.state & kDisabled) != 0;
    const float h = disabled ? 0.f : v.hoverT;
    const float f = disabled ? 0.f : std::max(v.focusT, v.openT);
    const bool hovered = !disabled && (v.state & kHover) != 0;
    const bool dark = Theme::current().dark();
    const float radius = Tok::number(Tk::kInputRadius);

    const Color bgPage = Tok::color(Tk::kColorBgPage);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    const Color restBg = disabled ? bgPage : (dark ? bgPage.mix(bgCard, 0.35f) : bgCard);
    const Color danger = Tok::color(Tk::kColorDanger);
    const Color ringColor = v.invalid ? danger : Tok::color(Tk::kColorBorderFocus);
    if (f > 0.01f || v.invalid) {
        const float ringT = v.invalid ? std::max(f, 0.55f) : f;
        const float pad = 1.5f + (1.f - ringT) * 1.5f;
        const float ringAlpha = v.invalid ? ((dark ? 0.24f : 0.14f) * (0.45f + 0.55f * f))
                                          : ((dark ? 0.24f : 0.14f) * f);
        c.strokeRoundRect(v.bounds.inset(-pad), radius + pad, ringColor.withAlpha(ringAlpha), 2.5f);
    }
    c.fillRoundRect(v.bounds, radius, disabled ? bgPage : restBg.mix(bgCard, f));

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

    const Rect area = textAreaOf(v.bounds, iconRect, v.padX);
    if (v.multiple && !v.chips.empty() && !v.typing) {
        const FontSpec cf = chipFontOf();
        const auto slots = layoutTreeChips(area, v.chips, v.collapseTags, v.maxCollapseTags, !disabled, cf);
        const Color chipBg = disabled ? bgPage : Tok::color(Tk::kColorBgHover);
        const Color chipBorder = Tok::color(Tk::kColorBorderBase);
        const Color chipFg = disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextRegular);
        const float cr = Tok::number(Tk::kRadiusSm);
        c.pushClip(area);
        for (size_t idx = 0; idx < slots.size(); ++idx) {
            const ChipSlot& slot = slots[idx];
            c.fillRoundRect(slot.chipRect, cr, chipBg);
            c.strokeRoundRect(slot.chipRect, cr, chipBorder, 1.f);
            const float rightReserve = slot.closable ? (kChipCloseSize + 5.f) : kChipPadX;
            const Rect inner{ slot.chipRect.x + kChipPadX, slot.chipRect.y,
                              std::max(0.f, slot.chipRect.w - kChipPadX - rightReserve), slot.chipRect.h };
            paintText(c, slot.text, cf, inner, chipFg, Align::Start, false, true);
            if (slot.closable && slot.closeRect.w > 0.f) {
                const bool hot = !disabled && static_cast<int>(idx) == v.hoverChipClose;
                if (hot) c.fillEllipse(slot.closeRect, Tok::color(Tk::kColorBgActive));
                const Rect xi{ slot.closeRect.x + 2.f, slot.closeRect.y + 2.f,
                               std::max(0.f, slot.closeRect.w - 4.f), std::max(0.f, slot.closeRect.h - 4.f) };
                c.drawSvg(SvgRef{ Tok::text(Tk::kIconClose).c_str() }, xi,
                          hot ? Tok::color(Tk::kColorTextPrimary) : chipFg.withAlpha(0.8f));
            }
        }
        c.popClip();
    } else {
        Color fg = Tok::color(Tk::kColorTextPrimary);
        if (disabled) fg = Tok::color(Tk::kColorTextDisabled);
        else if (v.placeholder) fg = Tok::color(Tk::kColorTextPlaceholder);
        paintText(c, v.text, v.font, area, fg, Align::Start, false, true);
    }
}

struct TreeSelectState {
    bool open = false;
    std::wstring query;
    std::vector<std::wstring> expanded;
    bool hasExpanded = false;
    int hoverChipClose = -1;
    bool pendingFocusTree = false;
    std::unordered_map<std::wstring, std::wstring> labelCache;  // key -> 路径/节点显示文案（懒加载卸载后仍可展示）
};

struct TreeSelectCtx {
    std::function<void(std::wstring)> onChange;
    std::function<void(std::vector<std::wstring>)> onChangeMultiple;
    std::function<void(bool)> onVisibleChange;
    std::function<void()> onClear;
    std::function<void(std::wstring_view)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> notifyFormBlur;
    std::function<void(const TreeNode&)> userClick;
    std::shared_ptr<TreeProps::TreeApi> api;
    bool clearable = false;
    bool filterable = false;
    bool multiple = false;
    bool typing = false;
    bool checkStrictly = false;
    bool lazy = false;
    std::vector<std::wstring> values;
};

bool collectPath(const std::vector<TreeNode>& nodes, const std::wstring& key, std::vector<std::wstring>& out) {
    for (const TreeNode& node : nodes) {
        out.push_back(node.label);
        if (node.key == key) return true;
        if (collectPath(node.children, key, out)) return true;
        out.pop_back();
    }
    return false;
}

std::wstring resolveLabel(const std::vector<TreeNode>* data, const std::vector<TreeNode>* cacheData,
                          const std::unordered_map<std::wstring, std::wstring>& cache,
                          const std::wstring& key, const std::wstring& separator, bool allLevels) {
    if (key.empty()) return {};
    std::vector<std::wstring> path;
    bool hit = (data && collectPath(*data, key, path));
    if (!hit && cacheData) {
        path.clear();
        hit = collectPath(*cacheData, key, path);
    }
    if (hit && !path.empty()) {
        if (!allLevels) return path.back();
        std::wstring out;
        for (size_t i = 0; i < path.size(); ++i) {
            if (i > 0) out += separator;
            out += path[i];
        }
        return out;
    }
    auto it = cache.find(key);
    return it != cache.end() ? it->second : std::wstring{};
}

void cacheSubtreeLabels(const std::vector<TreeNode>& nodes, const std::wstring& prefix,
                        const std::wstring& sep, bool allLevels,
                        std::unordered_map<std::wstring, std::wstring>& cache) {
    for (const TreeNode& node : nodes) {
        const std::wstring full = prefix.empty() ? node.label : (prefix + sep + node.label);
        cache[node.key] = allLevels ? full : node.label;
        if (!node.children.empty()) cacheSubtreeLabels(node.children, full, sep, allLevels, cache);
    }
}

int countRows(const std::vector<TreeNode>& nodes, const std::set<std::wstring>& expanded) {
    int count = 0;
    for (const TreeNode& node : nodes) {
        ++count;
        if (!node.children.empty() && expanded.count(node.key)) count += countRows(node.children, expanded);
    }
    return count;
}

void collectAllKeys(const std::vector<TreeNode>& nodes, std::set<std::wstring>& out) {
    for (const TreeNode& node : nodes) {
        if (!node.children.empty()) out.insert(node.key);
        collectAllKeys(node.children, out);
    }
}

void setOpen(const TreeSelectCtx& ctx, State<TreeSelectState> st, bool open, bool focusTree = false) {
    TreeSelectState s = st.peek();
    if (s.open == open) {
        if (open && focusTree) {
            s.pendingFocusTree = true;
            st.set(std::move(s));
        }
        return;
    }
    s.open = open;
    s.query.clear();
    s.pendingFocusTree = open && focusTree;
    if (!open && ctx.api && ctx.api->getExpandedKeys) {
        s.expanded = ctx.api->getExpandedKeys();
        s.hasExpanded = true;
    }
    st.set(std::move(s));
    if (ctx.onVisibleChange) ctx.onVisibleChange(open);
}

EventFn makeHandler(const TreeSelectCtx& ctx, State<TreeSelectState> st, std::vector<TreeChip> chips,
                    float padX, bool collapseTags, int maxCollapseTags, bool hasSelection) {
    EventFn click = makeClickHandler([ctx, st] { setOpen(ctx, st, !st.peek().open); });
    return [ctx, st, click, chips = std::move(chips), padX, collapseTags, maxCollapseTags, hasSelection](Event& e) -> bool {
        switch (e.type) {
            case EventType::KeyDown: {
                const int vk = e.vk;
                if (vk == Key::kEscape) {
                    if (!st.peek().open) return false;
                    setOpen(ctx, st, false);
                    return true;
                }
                if (vk == Key::kBack) {
                    if (ctx.filterable && !st.peek().query.empty()) {
                        TreeSelectState s = st.peek();
                        s.query.pop_back();
                        st.set(std::move(s));
                        return true;
                    }
                    if (ctx.multiple && st.peek().query.empty() && !ctx.values.empty()) {
                        std::vector<std::wstring> next = ctx.values;
                        const std::wstring removed = next.back();
                        next.pop_back();
                        if (ctx.onRemoveTag) ctx.onRemoveTag(removed);
                        if (ctx.onChangeMultiple) ctx.onChangeMultiple(std::move(next));
                        return true;
                    }
                }
                if (vk == Key::kDown || vk == Key::kUp || vk == Key::kEnter || vk == Key::kSpace) {
                    const bool focusTree = (vk == Key::kDown || vk == Key::kUp);
                    setOpen(ctx, st, true, focusTree);
                    return true;
                }
                return false;
            }
            case EventType::Char: {
                wchar_t scratch = 0;
                const std::wstring_view raw = e.charText(scratch);
                if (!ctx.filterable || raw.empty() || (raw.size() == 1 && raw[0] < L' ')) return false;
                if (!st.peek().open) setOpen(ctx, st, true);
                TreeSelectState s = st.peek();
                s.query.append(raw);
                st.set(std::move(s));
                return true;
            }
            case EventType::CompositionCommit: {
                if (!ctx.filterable) return false;
                const std::wstring text = e.text ? std::wstring(e.text, static_cast<size_t>(e.textLength)) : std::wstring();
                if (text.empty()) return true;
                if (!st.peek().open) setOpen(ctx, st, true);
                TreeSelectState s = st.peek();
                s.query += text;
                st.set(std::move(s));
                return true;
            }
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
                    const Rect area = textAreaOf(e.bounds, iconRect, padX);
                    const auto slots = layoutTreeChips(area, chips, collapseTags, maxCollapseTags, true, chipFontOf());
                    int hit = -1;
                    for (size_t i = 0; i < slots.size(); ++i) {
                        if (slots[i].closable && slots[i].closeRect.contains(e.windowPos)) {
                            hit = static_cast<int>(i);
                            break;
                        }
                    }
                    if (st.peek().hoverChipClose != hit) {
                        st.mutate().hoverChipClose = hit;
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
                if (e.button == 0) {
                    const Rect iconRect = tailIconRect(e.bounds, padX);
                    if (ctx.clearable && hasSelection && iconRect.inset(-4.f).contains(e.windowPos)) {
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
                        const Rect area = textAreaOf(e.bounds, iconRect, padX);
                        for (const ChipSlot& slot : layoutTreeChips(area, chips, collapseTags, maxCollapseTags, true, chipFontOf())) {
                            if (slot.closable && slot.closeRect.contains(e.windowPos)) {
                                std::vector<std::wstring> next = ctx.values;
                                auto it = std::find(next.begin(), next.end(), slot.key);
                                if (it != next.end()) next.erase(it);
                                if (ctx.onRemoveTag) ctx.onRemoveTag(slot.key);
                                if (ctx.onChangeMultiple) ctx.onChangeMultiple(std::move(next));
                                e.stop();
                                return true;
                            }
                        }
                    }
                }
                return click(e);
            }
            default: return click(e);
        }
    };
}

}  // namespace

void TreeSelect(const TreeSelectProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = props.invalid || formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<TreeSelectState> st = UseState<TreeSelectState>(TreeSelectState{});
    const TreeSelectState state = st.get();
    auto api = UseMemo<std::shared_ptr<TreeProps::TreeApi>>(0, [] {
        return std::make_shared<TreeProps::TreeApi>();
    });
    PresenceSpec dropSpec;
    dropSpec.enterMs = 175;
    dropSpec.exitMs = 110;
    dropSpec.useSpringEnter = true;
    dropSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(state.open, dropSpec);
    const float openT = UseSpringFloat(state.open ? 1.f : 0.f, SpringSpec::snappy());

    const std::vector<TreeNode>* nodes = props.data;
    const std::wstring sep(props.separator);
    const std::wstring placeholderStr =
        props.placeholder.empty() ? loc.selectPlaceholder : std::wstring(props.placeholder);

    std::vector<TreeChip> chips;
    if (props.multiple) {
        chips.reserve(props.values.size());
        for (const std::wstring& k : props.values) {
            std::wstring lbl = resolveLabel(nodes, props.cacheData, state.labelCache, k, sep, props.showAllLevels);
            if (lbl.empty()) lbl = k;
            chips.push_back(TreeChip{ std::move(lbl), k });
        }
    }
    const std::wstring label =
        props.multiple ? std::wstring{}
                       : resolveLabel(nodes, props.cacheData, state.labelCache, props.value, sep, props.showAllLevels);
    const bool hasSelection = props.multiple ? !props.values.empty() : !label.empty();
    const bool typing = state.open && props.filterable && !state.query.empty();

    TreeSelectCtx ctx;
    ctx.onChange = props.onChange;
    ctx.onChangeMultiple = props.onChangeMultiple;
    ctx.onVisibleChange = props.onVisibleChange;
    ctx.onClear = props.onClear;
    ctx.onRemoveTag = props.onRemoveTag;
    ctx.onFocus = props.onFocus;
    ctx.onBlur = props.onBlur;
    ctx.notifyFormBlur = formStatus.onBlur;
    ctx.userClick = props.treeProps.onNodeClick;
    ctx.api = api;
    ctx.clearable = props.clearable;
    ctx.filterable = props.filterable;
    ctx.multiple = props.multiple;
    ctx.typing = typing;
    ctx.checkStrictly = props.checkStrictly;
    ctx.lazy = props.treeProps.lazy;
    ctx.values = props.values;

    const float padX = padXForSize(effSize);
    auto visual = std::make_shared<TreeSelectVisual>();
    visual->font = fontForSize(effSize);
    visual->height = heightForSize(effSize);
    visual->padX = padX;
    visual->open = state.open;
    visual->openT = std::clamp(openT, 0.f, 1.f);
    visual->placeholder = !hasSelection && state.query.empty();
    visual->typing = typing;
    visual->text = state.query.empty() ? (hasSelection ? label : placeholderStr) : state.query;
    visual->chips = chips;
    visual->clearable = props.clearable;
    visual->hasSelection = hasSelection;
    visual->multiple = props.multiple;
    visual->collapseTags = props.collapseTags;
    visual->maxCollapseTags = props.maxCollapseTags;
    visual->clearIcon = std::wstring(props.clearIcon);
    visual->invalid = invalid;
    visual->hoverChipClose = state.hoverChipClose;
    if (disabled) visual->state |= kDisabled;

    Semantics sem;
    sem.role = Role::ComboBox;
    sem.label = placeholderStr;
    sem.value = hasSelection ? visual->text : std::wstring();
    sem.expandable = true;
    sem.expanded = state.open;
    sem.disabled = disabled;
    sem.focusable = !disabled;
    if (!disabled) {
        sem.toggleExpand = [ctx, st] { setOpen(ctx, st, !st.peek().open); };
    }

    applyCursor(m, disabled);
    EmitSpec spec;
    spec.kind = ComponentKind::TreeSelect;
    spec.visual = visual;
    spec.measure = measureTreeSelect;
    spec.draw = drawTreeSelect;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.semantics = &sem;
    spec.focusable = !disabled;
    spec.textInput = props.filterable && !disabled;
    spec.customFocusRing = true;
    spec.onEvent = disabledGuard(disabled, makeHandler(ctx, st, std::move(chips), padX,
                                                       props.collapseTags, props.maxCollapseTags, hasSelection));
    const NodeRef trigger = Emit(spec, m);
    if (!ps.mounted) return;

    const float padXPanel = Tok::number(Tk::kSpaceXs);
    const float rowH = Tok::number(Tk::kControlHeightSm);
    const float maxH = props.dropdownMaxHeight > 0.f ? props.dropdownMaxHeight
                                                     : Tok::number(Tk::kSelectDropdownMaxHeight);
    std::vector<std::wstring> expandedKeys;
    std::set<std::wstring> expandedSet;
    if (state.hasExpanded) {
        expandedKeys = state.expanded;
        expandedSet.insert(expandedKeys.begin(), expandedKeys.end());
    } else if (nodes && props.treeProps.defaultExpandAll) {
        collectAllKeys(*nodes, expandedSet);
        expandedKeys.assign(expandedSet.begin(), expandedSet.end());
    } else if (props.treeProps.defaultExpandedKeys) {
        expandedKeys = *props.treeProps.defaultExpandedKeys;
        expandedSet.insert(expandedKeys.begin(), expandedKeys.end());
    }
    const bool filtering = props.filterable && !state.query.empty();
    const int rows = nodes ? countRows(*nodes, expandedSet) : 0;
    const float viewH = std::min(maxH, filtering ? std::max(rowH * 4.f, maxH * 0.7f) : static_cast<float>(std::max(1, rows)) * rowH);

    Rect triggerRect;
    const bool hasTrigger = nodeRect(trigger, &triggerRect);
    const float panelW = std::max(160.f, props.dropdownWidth > 0.f ? props.dropdownWidth
                                                                  : (hasTrigger ? triggerRect.w : 240.f));
    const float treeW = std::max(0.f, panelW - padXPanel * 2.f);

    std::function<void()> close = [ctx, st] { setOpen(ctx, st, false); };

    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = detail::elevatedSurfaceColor();
    surf->border = Tok::color(Tk::kColorBorderBase);

    EmitSpec panel;
    panel.kind = ComponentKind::TreeSelect;
    panel.layout = LayoutKind::Column;
    panel.visual = surf;
    panel.draw = detail::drawSurface;
    panel.hitTestable = state.open;
    panel.inert = !state.open;
    Modifier panelMod;
    panelMod.padding(padXPanel).fixedWidth(panelW).alignItems(Align::Start);
    applyPresenceMotion(panelMod, ps, props.placement, 6.f, 0.97f);

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.placement = props.placement;
    os.anchor = trigger.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = state.open;
    os.onDismiss = state.open ? close : std::function<void()>{};

    TreeProps tp = props.treeProps;
    tp.data = nodes;
    tp.highlightCurrent = !props.multiple;
    tp.currentKey = props.multiple ? std::wstring_view{} : std::wstring_view(props.value);
    tp.defaultExpandedKeys = expandedKeys.empty() ? nullptr : &expandedKeys;
    if (state.hasExpanded) tp.defaultExpandAll = false;  // 已记住用户折叠态时，不再被 defaultExpandAll 覆盖
    tp.filterText = filtering ? std::wstring_view(state.query) : std::wstring_view{};

    if (props.multiple) {
        tp.showCheckbox = true;
        tp.checkStrictly = props.checkStrictly;
        tp.checkOnClickNode = true;
        tp.checkedKeys = &props.values;
        auto userCheck = props.treeProps.onCheckChange;
        tp.onCheckChange = [ctx, st, nodes, sep, showAll = props.showAllLevels, userCheck](
                               const std::vector<std::wstring>& checked, const std::vector<std::wstring>& half) {
            if (nodes) cacheSubtreeLabels(*nodes, {}, sep, showAll, st.mutate().labelCache);
            if (userCheck) userCheck(checked, half);
            if (ctx.onChangeMultiple) ctx.onChangeMultiple(checked);
        };
    }

    auto userReady = props.treeProps.onReady;
    tp.onReady = [api, userReady](const TreeProps::TreeApi& ready) {
        *api = ready;
        if (userReady) userReady(ready);
    };
    auto userExpand = props.treeProps.onExpand;
    tp.onExpand = [api, st, userExpand, sep, showAll = props.showAllLevels](const TreeNode& node, bool expanded) {
        cacheSubtreeLabels({ node }, {}, sep, showAll, st.mutate().labelCache);
        if (userExpand) userExpand(node, expanded);
        if (api && api->getExpandedKeys) {
            TreeSelectState s = st.peek();
            s.expanded = api->getExpandedKeys();
            s.hasExpanded = true;
            st.set(std::move(s));
        }
    };
    tp.onNodeClick = [ctx, st, sep, showAll = props.showAllLevels](const TreeNode& node) {
        cacheSubtreeLabels({ node }, {}, sep, showAll, st.mutate().labelCache);
        if (ctx.userClick) ctx.userClick(node);
        if (ctx.multiple) return;  // 多选交由 onCheckChange 勾选，不自动收起面板
        const bool isLeaf = node.isLeaf || (node.children.empty() && !ctx.lazy);
        if (!ctx.checkStrictly && !isLeaf) return;  // 非严格模式下非叶子节点仅由 Tree 展开/收起，不选中关闭
        setOpen(ctx, st, false);
        if (ctx.onChange) ctx.onChange(node.key);
    };

    NodeRef treeBoxRef{};
    EmitOverlay(os, panel, std::move(panelMod), [&] {
        if (props.header) Box(Modifier{}.fixedWidth(treeW).padding(0.f, 4.f), props.header);
        treeBoxRef = Scroll(ScrollProps{ .axis = Orientation::Vertical }, Modifier{}.fixedWidth(treeW).fixedHeight(viewH), [&] {
            Tree(tp, Modifier{}.fixedWidth(treeW));
        });
        if (props.footer) Box(Modifier{}.fixedWidth(treeW).padding(0.f, 4.f), props.footer);
    });

    if (state.pendingFocusTree && treeBoxRef.valid()) {
        st.mutate().pendingFocusTree = false;
        postDelayed(0.0, [treeBoxRef] { focusFirstIn(treeBoxRef, true); });
    }
}

}  // namespace el::ui
