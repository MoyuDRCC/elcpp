// InputTag 实现：输入框外观 + 单行折叠 / 多行换行标签区 + 行内文本输入。
#include "el/widgets/input_tag.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "input_editor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

using detail::EditorState;
using detail::FieldGeom;

constexpr float kTagCloseGap = 3.f;
constexpr float kTagCloseIcon = 10.f;
constexpr double kDoubleClickMs = 400.0;
constexpr float kClickSlack = 4.f;
constexpr float kClearBtnSize = 18.f;
constexpr float kMinInputArea = 44.f;

double tagNowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

struct InputTagState {
    EditorState editor;
    int hoverTag = -1;
    bool hoverClear = false;
    bool selecting = false;
    double lastClickMs = -1.0;
    Point lastClickPos{};
    int clickStreak = 0;
};

struct TagSlot {
    Rect rect;
    Rect closeRect;
};

struct TagGeom {
    std::vector<TagSlot> slots;
    Rect overflowRect{};
    int overflowCount = 0;
    Rect clearRect{};
    float textLeft = 0.f;
    float textTop = 0.f;
    float textRowH = 0.f;
    float totalHeight = 0.f;
};

struct InputTagVisual : VisualBase {
    std::vector<std::wstring> tags;
    std::wstring display;
    std::wstring placeholder;
    std::wstring clearIcon;
    FontSpec font;
    FontSpec tagFont;
    float height = 32.f;
    float padX = 12.f;
    float tagH = 22.f;
    float tagPadX = 8.f;
    float tagGap = 6.f;
    int caret = 0;
    int anchor = 0;
    int compositionLen = 0;
    float scrollX = 0.f;
    int hoverTag = -1;
    bool hoverClear = false;
    bool disabled = false;
    bool readonly = false;
    bool invalid = false;
    bool hasClear = false;
    bool collapseTags = true;
    int maxCollapseTags = 0;
};

struct TagLayoutMetrics {
    float height = 32.f;
    float padX = 12.f;
    float tagH = 22.f;
    float tagPadX = 8.f;
    float tagGap = 6.f;
    bool closable = true;
    bool hasClear = false;
    bool collapseTags = true;
    int maxCollapseTags = 0;
};

TagLayoutMetrics metricsOf(ControlSize size, bool closable, bool hasClear, bool collapseTags, int maxCollapseTags) {
    TagLayoutMetrics m;
    switch (size) {
        case ControlSize::Sm:
            m.height = Tok::number(Tk::kControlHeightSm);
            m.padX = Tok::number(Tk::kControlPaddingXSm);
            m.tagH = 18.f;
            m.tagPadX = 6.f;
            break;
        case ControlSize::Lg:
            m.height = Tok::number(Tk::kControlHeightLg);
            m.padX = Tok::number(Tk::kControlPaddingXLg);
            m.tagH = 26.f;
            m.tagPadX = 10.f;
            break;
        default:
            m.height = Tok::number(Tk::kInputHeight);
            m.padX = Tok::number(Tk::kInputPaddingX);
            m.tagH = Tok::number(Tk::kTagHeight);
            m.tagPadX = Tok::number(Tk::kTagPaddingX);
            break;
    }
    m.tagGap = Tok::number(Tk::kSelectTagGap);
    m.closable = closable;
    m.hasClear = hasClear;
    m.collapseTags = collapseTags;
    m.maxCollapseTags = maxCollapseTags;
    return m;
}

TagGeom layoutTags(const Rect& bounds, const std::vector<std::wstring>& tags, const FontSpec& tagFont,
                   const TagLayoutMetrics& m) {
    TagGeom geom;
    const float closeSize = Tok::number(Tk::kIconSm);
    const float clearReserve = m.hasClear ? (kClearBtnSize + m.tagGap) : 0.f;
    if (m.hasClear) {
        geom.clearRect = Rect{ bounds.right() - m.padX - kClearBtnSize, bounds.y + (bounds.h - kClearBtnSize) * 0.5f,
                               kClearBtnSize, kClearBtnSize };
    }
    const float contentRight = std::max(bounds.x + m.padX, bounds.right() - m.padX - clearReserve);

    if (m.collapseTags) {
        const float y = bounds.y + (bounds.h - m.tagH) * 0.5f;
        const float maxTagRight = std::max(bounds.x + m.padX, contentRight - kMinInputArea);
        float x = bounds.x + m.padX;
        const int hardLimit = m.maxCollapseTags > 0 ? m.maxCollapseTags : static_cast<int>(tags.size());
        for (size_t i = 0; i < tags.size(); ++i) {
            const int remaining = static_cast<int>(tags.size() - i);
            const std::wstring badge = L"+" + std::to_wstring(remaining);
            const float badgeW = m.tagPadX * 2.f + measureText(badge, tagFont, kInfinity, false).w;
            if ((int)i >= hardLimit) {
                if (x + badgeW <= contentRight) {
                    geom.overflowRect = Rect{ x, y, badgeW, m.tagH };
                    x += badgeW + m.tagGap;
                }
                geom.overflowCount = remaining;
                break;
            }
            const float textW = measureText(tags[i], tagFont, kInfinity, false).w;
            const float w = m.tagPadX * 2.f + textW + (m.closable ? kTagCloseGap + closeSize : 0.f);
            const float reserveBadge = (i + 1 < tags.size()) ? (badgeW + m.tagGap) : 0.f;
            if (x + w + reserveBadge > maxTagRight) {
                if (x + badgeW <= contentRight) {
                    geom.overflowRect = Rect{ x, y, badgeW, m.tagH };
                    x += badgeW + m.tagGap;
                }
                geom.overflowCount = remaining;
                break;
            }
            TagSlot slot;
            slot.rect = Rect{ x, y, w, m.tagH };
            if (m.closable) {
                slot.closeRect =
                    Rect{ x + w - m.tagPadX - closeSize, y + (m.tagH - closeSize) * 0.5f, closeSize, closeSize };
            }
            geom.slots.push_back(slot);
            x += w + m.tagGap;
        }
        geom.textLeft = x;
        geom.textTop = bounds.y;
        geom.textRowH = bounds.h;
        geom.totalHeight = m.height;
        return geom;
    }

    // 多行换行展开模式
    const float rowPadY = std::max(4.f, (m.height - m.tagH) * 0.5f);
    const float lineStep = m.tagH + rowPadY;
    float x = bounds.x + m.padX;
    float y = bounds.y + rowPadY;
    int rows = 1;
    const int hardLimit = m.maxCollapseTags > 0 ? m.maxCollapseTags : static_cast<int>(tags.size());
    for (size_t i = 0; i < tags.size(); ++i) {
        if ((int)i >= hardLimit) {
            const int remaining = static_cast<int>(tags.size() - i);
            const std::wstring badge = L"+" + std::to_wstring(remaining);
            const float badgeW = m.tagPadX * 2.f + measureText(badge, tagFont, kInfinity, false).w;
            if (x > bounds.x + m.padX && x + badgeW > contentRight) {
                x = bounds.x + m.padX;
                y += lineStep;
                ++rows;
            }
            geom.overflowRect = Rect{ x, y, badgeW, m.tagH };
            geom.overflowCount = remaining;
            x += badgeW + m.tagGap;
            break;
        }
        const float textW = measureText(tags[i], tagFont, kInfinity, false).w;
        const float rawW = m.tagPadX * 2.f + textW + (m.closable ? kTagCloseGap + closeSize : 0.f);
        const float maxRowW = std::max(40.f, contentRight - (bounds.x + m.padX));
        const float w = std::min(rawW, maxRowW);
        if (x > bounds.x + m.padX && x + w > contentRight) {
            x = bounds.x + m.padX;
            y += lineStep;
            ++rows;
        }
        TagSlot slot;
        slot.rect = Rect{ x, y, w, m.tagH };
        if (m.closable) {
            slot.closeRect =
                Rect{ x + w - m.tagPadX - closeSize, y + (m.tagH - closeSize) * 0.5f, closeSize, closeSize };
        }
        geom.slots.push_back(slot);
        x += w + m.tagGap;
    }
    if (x + kMinInputArea > contentRight && x > bounds.x + m.padX) {
        x = bounds.x + m.padX;
        y += lineStep;
        ++rows;
    }
    geom.textLeft = x;
    geom.textTop = y;
    geom.textRowH = m.tagH;
    geom.totalHeight = std::max(m.height, rowPadY * 2.f + static_cast<float>(rows) * m.tagH +
                                              static_cast<float>(rows - 1) * rowPadY);
    return geom;
}

FieldGeom fieldGeomOf(const Rect& bounds, const std::vector<std::wstring>& tags, const FontSpec& font,
                      const FontSpec& tagFont, const TagLayoutMetrics& m) {
    const TagGeom geom = layoutTags(bounds, tags, tagFont, m);
    const float padY = std::max(0.f, geom.textTop - bounds.y);
    const float padRight = m.padX + (m.hasClear ? kClearBtnSize + m.tagGap : 0.f);
    return FieldGeom{ font, geom.textLeft - bounds.x, padRight, padY, padY, font.lineHeight,
                      false, false, 0 };
}

Size measureInputTag(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const InputTagVisual*>(raw);
    const TagLayoutMetrics m{ v.height, v.padX, v.tagH, v.tagPadX, v.tagGap,
                              !v.disabled && !v.readonly, v.hasClear, v.collapseTags, v.maxCollapseTags };
    if (isFinite(c.maxW)) {
        if (v.collapseTags) return { c.maxW, v.height };
        const TagGeom g = layoutTags(Rect{ 0.f, 0.f, c.maxW, 400.f }, v.tags, v.tagFont, m);
        return { c.maxW, g.totalHeight };
    }
    float w = v.padX * 2.f + (v.hasClear ? kClearBtnSize + v.tagGap : 0.f);
    for (const std::wstring& tag : v.tags) {
        w += measureText(tag, v.tagFont, kInfinity, false).w + v.tagPadX * 2.f + Tok::number(Tk::kIconSm) + v.tagGap;
    }
    const std::wstring& shown = (v.display.empty() && v.tags.empty()) ? v.placeholder : v.display;
    w += measureText(shown, v.font, kInfinity, false).w + v.tagH;
    return { w, v.height };
}

void drawInputTag(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const InputTagVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    const float f = v.disabled ? 0.f : v.focusT;
    const bool focused = !v.disabled && (v.state & kFocus) != 0;
    const bool dark = Theme::current().dark();
    const float radius = Tok::number(Tk::kInputRadius);

    if (f > 0.01f || v.invalid) {
        const float ringT = v.invalid ? std::max(f, 0.55f) : f;
        const float pad = 1.5f + (1.f - ringT) * 1.5f;
        const Color ringColor = v.invalid ? Tok::color(Tk::kColorDanger) : Tok::color(Tk::kColorBorderFocus);
        const float ringAlpha = v.invalid ? ((dark ? 0.24f : 0.14f) * (0.45f + 0.55f * f))
                                          : ((dark ? 0.24f : 0.14f) * f);
        c.strokeRoundRect(v.bounds.inset(-pad), radius + pad, ringColor.withAlpha(ringAlpha), 2.f);
    }
    const Color bgPage = Tok::color(Tk::kColorBgPage);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    const Color bgIdle = v.disabled ? bgPage : (dark ? bgPage.mix(bgCard, 0.35f) : bgCard);
    c.fillRoundRect(v.bounds, radius, bgIdle.mix(bgCard, f));

    const Color borderBase = Tok::color(Tk::kColorBorderBase);
    const Color borderHover = dark ? borderBase.mix(Color(0xFFFFFFFFu), 0.16f)
                                   : borderBase.mix(Color(0xFF000000u), 0.16f);
    const Color focusBorder = v.invalid ? Tok::color(Tk::kColorDanger) : Tok::color(Tk::kColorBorderFocus);
    const Color idleBorder = v.invalid ? Tok::color(Tk::kColorDanger)
                                       : (v.disabled ? Tok::color(Tk::kColorBorderLight) : borderBase);
    const float bw = v.invalid ? Tok::number(Tk::kInputBorderWidthFocus)
                               : (Tok::number(Tk::kInputBorderWidth) +
                                  (Tok::number(Tk::kInputBorderWidthFocus) - Tok::number(Tk::kInputBorderWidth)) * f);
    c.strokeRoundRect(v.bounds, radius, idleBorder.mix(borderHover, h).mix(focusBorder, f), bw);

    const bool closable = !v.disabled && !v.readonly;
    const TagLayoutMetrics m{ v.height, v.padX, v.tagH, v.tagPadX, v.tagGap,
                              closable, v.hasClear, v.collapseTags, v.maxCollapseTags };
    const TagGeom geom = layoutTags(v.bounds, v.tags, v.tagFont, m);
    const Color tagBg = v.disabled ? bgPage : Tok::color(Tk::kColorBgHover);
    const Color tagBorder = Tok::color(Tk::kColorBorderBase);
    const Color tagFg = v.disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextRegular);
    const float tagRadius = Tok::number(Tk::kTagRadius);

    for (size_t i = 0; i < geom.slots.size(); ++i) {
        const TagSlot& slot = geom.slots[i];
        c.fillRoundRect(slot.rect, tagRadius, tagBg);
        c.strokeRoundRect(slot.rect, tagRadius, tagBorder, 1.f);
        const float rightReserve = (closable ? kTagCloseGap + Tok::number(Tk::kIconSm) : 0.f) + v.tagPadX;
        const Rect inner{ slot.rect.x + v.tagPadX, slot.rect.y,
                          std::max(0.f, slot.rect.w - v.tagPadX - rightReserve), slot.rect.h };
        paintText(c, v.tags[i], v.tagFont, inner, tagFg, Align::Start, false, true);
        if (closable && slot.closeRect.w > 0.f) {
            const bool hot = static_cast<int>(i) == v.hoverTag;
            if (hot) c.fillRoundRect(slot.closeRect, Tok::number(Tk::kRadiusSm), Tok::color(Tk::kColorBgActive));
            const Rect icon = slot.closeRect.inset((slot.closeRect.w - kTagCloseIcon) * 0.5f);
            c.drawSvg(SvgRef{ Tok::text(Tk::kIconClose).c_str() }, icon,
                      hot ? Tok::color(Tk::kColorTextPrimary) : tagFg.withAlpha(0.75f));
        }
    }

    if (geom.overflowCount > 0 && geom.overflowRect.w > 0.f) {
        c.fillRoundRect(geom.overflowRect, tagRadius, tagBg);
        c.strokeRoundRect(geom.overflowRect, tagRadius, tagBorder, 1.f);
        paintText(c, L"+" + std::to_wstring(geom.overflowCount), v.tagFont, geom.overflowRect, tagFg, Align::Center,
                  false, false);
    }

    if (v.hasClear && geom.clearRect.w > 0.f) {
        if (v.hoverClear) c.fillRoundRect(geom.clearRect, geom.clearRect.w * 0.5f, Tok::color(Tk::kColorBgHover));
        const float iconSide = 14.f;
        const Rect ir = geom.clearRect.inset((geom.clearRect.w - iconSide) * 0.5f);
        c.drawSvg(SvgRef{ v.clearIcon.c_str() }, ir,
                  v.hoverClear ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextSecondary));
    }

    const float clearReserve = v.hasClear ? (kClearBtnSize + v.tagGap) : 0.f;
    const Rect textArea{ geom.textLeft, geom.textTop,
                         std::max(0.f, v.bounds.right() - v.padX - clearReserve - geom.textLeft), geom.textRowH };
    const TextLayout* layout = shaper().layout(v.display, v.font, kInfinity, false, false);
    const float textH = (layout && layout->height() > 0.f) ? layout->height() : v.font.lineHeight;
    const float textX = textArea.x - v.scrollX;
    const float textY = textArea.y + (textArea.h - textH) * 0.5f;
    c.pushClip(textArea);
    if (v.display.empty()) {
        // 仅在无标签且输入为空时绘制 placeholder
        if (v.tags.empty() && !v.placeholder.empty()) {
            paintText(c, v.placeholder, v.font, textArea, Tok::color(Tk::kColorTextPlaceholder), Align::Start,
                      false, true);
        }
    } else if (layout) {
        if (v.anchor != v.caret) {
            for (const Rect& r : shaper().selectionRects(*layout, v.anchor, v.caret)) {
                c.fillRect(Rect{ textX + r.x, textY + r.y, r.w, r.h }, Tok::color(Tk::kColorSelectionBg));
            }
        }
        c.drawText(*layout, Point{ std::floor(textX), std::floor(textY) },
                   Tok::color(v.disabled ? Tk::kColorTextDisabled : Tk::kColorTextPrimary));
    }
    if (layout && v.compositionLen > 0) {
        const int from = std::max(0, v.caret - v.compositionLen);
        for (const Rect& r : shaper().selectionRects(*layout, from, v.caret)) {
            c.fillRect(Rect{ textX + r.x, textY + r.y + r.h - 1.f, r.w, 1.f },
                       Tok::color(Tk::kColorCompositionUnderline));
        }
    }
    if (layout && focused && v.compositionLen == 0) {
        const float ca = caretAlphaNow();
        if (ca > 0.02f) {
            const Rect caret = shaper().caretRect(*layout, v.caret);
            const float ch = caret.h > 0.f ? caret.h : v.font.lineHeight;
            c.fillRoundRect(Rect{ textX + caret.x, textY + caret.y + 1.f, 1.5f, std::max(4.f, ch - 2.f) }, 0.75f,
                            Tok::color(Tk::kColorPrimary).withAlpha(ca));
        }
    }
    c.popClip();
}

struct InputTagCtx {
    std::vector<std::wstring> values;
    std::function<void(std::vector<std::wstring>)> onChange;
    std::function<void(std::wstring_view)> onAddTag;
    std::function<void(std::wstring_view, size_t)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> onClear;
    std::function<void()> notifyFormBlur;
    std::wstring delimiter;
    int maxTags = 0;
    bool allowDuplicate = false;
    bool disabled = false;
    bool readonly = false;
    bool saveOnBlur = true;
    bool triggerSpace = false;
    TagLayoutMetrics metrics;
};

std::wstring trimmed(std::wstring text) {
    size_t from = 0;
    size_t to = text.size();
    while (from < to && std::iswspace(text[from])) ++from;
    while (to > from && std::iswspace(text[to - 1])) --to;
    return text.substr(from, to - from);
}

bool addTags(const InputTagCtx& ctx, State<InputTagState> st, std::wstring raw) {
    if (ctx.disabled || ctx.readonly) return false;
    std::vector<std::wstring> next = ctx.values;
    std::vector<std::wstring> added;
    size_t start = 0;
    while (true) {
        const size_t pos = ctx.delimiter.empty() ? std::wstring::npos : raw.find(ctx.delimiter, start);
        std::wstring part = trimmed(raw.substr(start, pos == std::wstring::npos ? std::wstring::npos : pos - start));
        if (!part.empty() && (ctx.maxTags <= 0 || static_cast<int>(next.size()) < ctx.maxTags) &&
            (ctx.allowDuplicate || std::find(next.begin(), next.end(), part) == next.end())) {
            added.push_back(part);
            next.push_back(std::move(part));
        }
        if (pos == std::wstring::npos) break;
        start = pos + ctx.delimiter.size();
    }
    if (added.empty()) return false;
    InputTagState s = st.peek();
    s.editor.text.clear();
    s.editor.caret = 0;
    s.editor.anchor = 0;
    s.editor.scrollX = 0.f;
    s.editor.composition.clear();
    st.set(std::move(s));
    if (ctx.onChange) ctx.onChange(std::move(next));
    if (ctx.onAddTag) {
        for (const std::wstring& tag : added) ctx.onAddTag(tag);
    }
    return true;
}

void removeTag(const InputTagCtx& ctx, int index) {
    if (ctx.disabled || ctx.readonly || index < 0 || index >= static_cast<int>(ctx.values.size())) return;
    const std::wstring removed = ctx.values[static_cast<size_t>(index)];
    std::vector<std::wstring> next = ctx.values;
    next.erase(next.begin() + index);
    if (ctx.onChange) ctx.onChange(std::move(next));
    if (ctx.onRemoveTag) ctx.onRemoveTag(removed, static_cast<size_t>(index));
}

EventFn makeHandler(const InputTagCtx& ctx, State<InputTagState> st, FontSpec font, FontSpec tagFont) {
    return [ctx, st, font, tagFont](Event& e) -> bool {
        switch (e.type) {
            case EventType::KeyDown: {
                if (ctx.disabled) return false;
                const FieldGeom g = fieldGeomOf(e.bounds, ctx.values, font, tagFont, ctx.metrics);
                EditorState& ed = st.mutate().editor;
                if (ed.composition.empty()) {
                    if (e.vk == Key::kEnter || (ctx.triggerSpace && e.vk == Key::kSpace)) {
                        const std::wstring draft = ed.text;
                        if (draft.empty()) return false;
                        addTags(ctx, st, draft);
                        e.stop();
                        return true;
                    }
                    if (!ctx.readonly && e.vk == Key::kBack && ed.text.empty() && !ctx.values.empty()) {
                        removeTag(ctx, static_cast<int>(ctx.values.size()) - 1);
                        e.stop();
                        return true;
                    }
                    if (!ctx.readonly && e.vk == Key::kV && e.ctrl) {
                        std::wstring clip = platform().clipboardText();
                        for (wchar_t& ch : clip) {
                            if (ch == L'\r' || ch == L'\n') ch = L' ';
                        }
                        if (clip.empty()) {
                            e.stop();
                            return true;
                        }
                        if (!ctx.delimiter.empty() && clip.find(ctx.delimiter) != std::wstring::npos) {
                            const std::wstring combined = ed.text + clip;
                            if (addTags(ctx, st, combined)) {
                                e.stop();
                                return true;
                            }
                        }
                        detail::insertText(ed, clip, 0);
                        detail::syncCaret(ed, g, e.bounds);
                        st.touch();
                        e.stop();
                        return true;
                    }
                }
                const bool handled = detail::keyDown(e, ed, g, ctx.readonly, nullptr, nullptr);
                if (handled) {
                    detail::syncCaret(ed, g, e.bounds);
                    st.touch();
                    e.stop();
                }
                return handled;
            }
            case EventType::Char: {
                if (ctx.disabled || ctx.readonly) return false;
                const FieldGeom g = fieldGeomOf(e.bounds, ctx.values, font, tagFont, ctx.metrics);
                EditorState& ed = st.mutate().editor;
                wchar_t scratch = 0;
                const std::wstring_view raw = e.charText(scratch);
                if (ed.composition.empty() && !ctx.delimiter.empty() && ctx.delimiter.size() == 1 &&
                    raw.size() == 1 && raw[0] == ctx.delimiter[0]) {
                    if (!trimmed(ed.text).empty()) addTags(ctx, st, ed.text);
                    e.stop();
                    return true;
                }
                const bool handled = detail::charTextInput(raw, ed, g, false, nullptr);
                if (handled) {
                    if (!ctx.delimiter.empty() && ctx.delimiter.size() > 1 &&
                        ed.text.find(ctx.delimiter) != std::wstring::npos) {
                        addTags(ctx, st, ed.text);
                    }
                    detail::syncCaret(ed, g, e.bounds);
                    st.touch();
                    e.stop();
                }
                return handled;
            }
            case EventType::CompositionUpdate: {
                if (ctx.disabled || ctx.readonly) return false;
                const FieldGeom g = fieldGeomOf(e.bounds, ctx.values, font, tagFont, ctx.metrics);
                EditorState& ed = st.mutate().editor;
                ed.composition.assign(e.text != nullptr ? e.text : L"",
                                      static_cast<size_t>(e.text != nullptr ? e.textLength : 0));
                detail::syncCaret(ed, g, e.bounds);
                st.touch();
                e.stop();
                return true;
            }
            case EventType::CompositionCommit: {
                if (ctx.disabled || ctx.readonly) return false;
                const FieldGeom g = fieldGeomOf(e.bounds, ctx.values, font, tagFont, ctx.metrics);
                EditorState& ed = st.mutate().editor;
                ed.composition.clear();
                if (e.text != nullptr && e.textLength > 0) {
                    detail::insertText(ed, std::wstring_view(e.text, static_cast<size_t>(e.textLength)), 0);
                    if (!ctx.delimiter.empty() && ed.text.find(ctx.delimiter) != std::wstring::npos) {
                        addTags(ctx, st, ed.text);
                    }
                }
                detail::syncCaret(ed, g, e.bounds);
                st.touch();
                e.stop();
                return true;
            }
            case EventType::PointerDown: {
                if (ctx.disabled || e.button != 0) return false;
                const TagGeom geom = layoutTags(e.bounds, ctx.values, tagFont, ctx.metrics);
                if (ctx.metrics.hasClear && geom.clearRect.contains(e.windowPos)) {
                    InputTagState s = st.peek();
                    s.editor.text.clear();
                    s.editor.caret = 0;
                    s.editor.anchor = 0;
                    s.editor.scrollX = 0.f;
                    s.editor.composition.clear();
                    s.hoverClear = false;
                    st.set(std::move(s));
                    if (ctx.onClear) ctx.onClear();
                    if (!ctx.values.empty() && ctx.onChange) ctx.onChange({});
                    e.stop();
                    return true;
                }
                for (size_t i = 0; i < geom.slots.size(); ++i) {
                    if (geom.slots[i].closeRect.w > 0.f && geom.slots[i].closeRect.contains(e.windowPos)) {
                        removeTag(ctx, static_cast<int>(i));
                        e.stop();
                        return true;
                    }
                }
                const FieldGeom g = fieldGeomOf(e.bounds, ctx.values, font, tagFont, ctx.metrics);
                InputTagState& s = st.mutate();
                const double now = tagNowMs();
                const bool near = std::fabs(e.windowPos.x - s.lastClickPos.x) < kClickSlack &&
                                  std::fabs(e.windowPos.y - s.lastClickPos.y) < kClickSlack;
                s.clickStreak = (now - s.lastClickMs < kDoubleClickMs && near) ? std::min(3, s.clickStreak + 1) : 1;
                s.lastClickMs = now;
                s.lastClickPos = e.windowPos;
                detail::placeCaret(e.pos, s.editor, g, e.bounds, e.shift);
                if (s.clickStreak >= 3) detail::selectAllText(s.editor);
                else if (s.clickStreak == 2) detail::selectWordAt(s.editor);
                s.selecting = true;
                detail::syncCaret(s.editor, g, e.bounds);
                st.touch();
                e.stop();
                return true;
            }
            case EventType::PointerMove: {
                if (st.peek().selecting) {
                    const FieldGeom g = fieldGeomOf(e.bounds, ctx.values, font, tagFont, ctx.metrics);
                    EditorState& ed = st.mutate().editor;
                    detail::placeCaret(e.pos, ed, g, e.bounds, true);
                    detail::syncCaret(ed, g, e.bounds);
                    st.touch();
                    e.stop();
                    return true;
                }
                const TagGeom geom = layoutTags(e.bounds, ctx.values, tagFont, ctx.metrics);
                const bool hClear = ctx.metrics.hasClear && geom.clearRect.contains(e.windowPos);
                int hover = -1;
                if (!hClear) {
                    for (size_t i = 0; i < geom.slots.size(); ++i) {
                        if (geom.slots[i].closeRect.w > 0.f && geom.slots[i].closeRect.contains(e.windowPos)) {
                            hover = static_cast<int>(i);
                            break;
                        }
                    }
                }
                if (hover != st.peek().hoverTag || hClear != st.peek().hoverClear) {
                    InputTagState& s = st.mutate();
                    s.hoverTag = hover;
                    s.hoverClear = hClear;
                    st.touch();
                }
                return false;
            }
            case EventType::PointerUp:
                if (st.peek().selecting) {
                    st.mutate().selecting = false;
                    return true;
                }
                return false;
            case EventType::PointerLeave: {
                const InputTagState& cur = st.peek();
                if (cur.hoverTag != -1 || cur.hoverClear) {
                    InputTagState& s = st.mutate();
                    s.hoverTag = -1;
                    s.hoverClear = false;
                    st.touch();
                }
                return false;
            }
            case EventType::FocusIn:
                if (ctx.onFocus) ctx.onFocus();
                return false;
            case EventType::FocusOut: {
                EditorState& ed = st.mutate().editor;
                ed.composition.clear();
                ed.anchor = ed.caret;
                st.mutate().selecting = false;
                if (ctx.saveOnBlur && !ctx.disabled && !ctx.readonly && !trimmed(ed.text).empty()) {
                    addTags(ctx, st, ed.text);
                }
                st.touch();
                if (ctx.onBlur) ctx.onBlur();
                if (ctx.notifyFormBlur) ctx.notifyFormBlur();
                return false;
            }
            default: return false;
        }
    };
}

}  // namespace

void InputTag(const InputTagProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = props.invalid || formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<InputTagState> st = UseState<InputTagState>(InputTagState{});
    const InputTagState state = st.get();
    const EditorState& ed = state.editor;

    const bool hasClear = props.clearable && !disabled && !props.readonly &&
                          (!props.values.empty() || !ed.text.empty());
    const bool closable = !disabled && !props.readonly;
    const TagLayoutMetrics metrics =
        metricsOf(effSize, closable, hasClear, props.collapseTags, props.maxCollapseTags);

    auto visual = std::make_shared<InputTagVisual>();
    visual->font = Tok::font(Tk::kFontBase);
    if (effSize == ControlSize::Sm) {
        visual->font.size = Tok::number(Tk::kFontSizeXs);
        visual->font.lineHeight = 18.f;
    } else if (effSize == ControlSize::Lg) {
        visual->font.size = Tok::number(Tk::kFontSizeBase) + 1.f;
        visual->font.lineHeight = 24.f;
    }
    visual->tagFont = Tok::font(Tk::kFontBase);
    visual->tagFont.size = Tok::number(Tk::kFontSizeXs);
    visual->tagFont.lineHeight = 0.f;
    visual->height = metrics.height;
    visual->padX = metrics.padX;
    visual->tagH = metrics.tagH;
    visual->tagPadX = metrics.tagPadX;
    visual->tagGap = metrics.tagGap;
    visual->tags = props.values;
    visual->placeholder = std::wstring(props.placeholder);
    visual->clearIcon = std::wstring(props.clearIcon);
    visual->disabled = disabled;
    visual->readonly = props.readonly;
    visual->invalid = invalid;
    visual->hasClear = hasClear;
    visual->collapseTags = props.collapseTags;
    visual->maxCollapseTags = props.maxCollapseTags;
    visual->hoverTag = state.hoverTag;
    visual->hoverClear = state.hoverClear;
    int caretDisp = 0;
    visual->display = detail::displayOf(ed, false, caretDisp);
    visual->caret = caretDisp;
    visual->compositionLen = static_cast<int>(ed.composition.size());
    visual->anchor = ed.anchor == ed.caret ? caretDisp
                                           : detail::toDisplayIndex(ed.anchor, ed.caret, visual->compositionLen);
    visual->scrollX = ed.scrollX;
    if (disabled) visual->state |= kDisabled;

    InputTagCtx ctx;
    ctx.values = props.values;
    ctx.onChange = props.onChange;
    ctx.onAddTag = props.onAddTag;
    ctx.onRemoveTag = props.onRemoveTag;
    ctx.onFocus = props.onFocus;
    ctx.onBlur = props.onBlur;
    ctx.onClear = props.onClear;
    ctx.notifyFormBlur = formStatus.onBlur;
    ctx.delimiter = std::wstring(props.delimiter);
    ctx.maxTags = props.maxTags;
    ctx.allowDuplicate = props.allowDuplicate;
    ctx.disabled = disabled;
    ctx.readonly = props.readonly;
    ctx.saveOnBlur = props.saveOnBlur;
    ctx.triggerSpace = props.triggerSpace;
    ctx.metrics = metrics;

    std::wstring joined;
    for (size_t i = 0; i < props.values.size(); ++i) {
        if (i > 0) joined += L", ";
        joined += props.values[i];
    }

    Semantics sem;
    sem.role = Role::TextBox;
    sem.label = std::wstring(props.placeholder);
    sem.value = std::move(joined);
    sem.disabled = disabled;
    sem.focusable = !disabled;

    const CursorShape shape = (state.hoverTag >= 0 || state.hoverClear) ? CursorShape::Hand : CursorShape::IBeam;
    applyCursor(m, disabled, shape);
    EmitSpec spec;
    spec.kind = ComponentKind::InputTag;
    spec.visual = visual;
    spec.measure = measureInputTag;
    spec.draw = drawInputTag;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.semantics = &sem;
    spec.focusable = !disabled;
    spec.textInput = !disabled && !props.readonly;
    spec.customFocusRing = true;
    spec.onEvent = disabledGuard(disabled, makeHandler(ctx, st, visual->font, visual->tagFont));

    if (!props.prefix && !props.suffix) {
        Emit(spec, m);
        return;
    }
    Row(std::move(m).gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
        if (props.prefix) props.prefix();
        Emit(spec, Modifier{}.growWeight(1.f));
        if (props.suffix) props.suffix();
    });
}

}  // namespace el::ui
