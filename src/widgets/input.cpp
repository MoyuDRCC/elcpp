// 输入控件：视觉构建、单行/多行绘制、右侧附属区几何与事件装配。
// 文本编辑模型（索引换算、编辑命令、按键语义）在 input_editor.cpp。
#include "el/widgets/input.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "input_editor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>

namespace el::ui {
namespace {

using detail::afterEdit;
using detail::charInput;
using detail::displayOf;
using detail::EditorState;
using detail::FieldGeom;
using detail::fixCaret;
using detail::insertText;
using detail::keyDown;
using detail::layoutOf;
using detail::notifyBridgeCaret;
using detail::placeCaret;
using detail::recordUndo;
using detail::resolveChipSpans;
using detail::selectAllText;
using detail::selectWordAt;
using detail::syncCaret;
using detail::toDisplayIndex;
using detail::wrapWidthOf;

constexpr float kNaturalWidthSpans = 6.f;
constexpr float kResizeHandleSize = 12.f;
constexpr float kMinDragWidth = 80.f;
constexpr double kDoubleClickMs = 400.0;
constexpr float kClickSlack = 4.f;

double pointerNowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

struct FieldExtras {
    std::wstring lastValue;
    float dragW = 0.f;
    float dragH = 0.f;
    float startW = 0.f;
    float startH = 0.f;
    float startX = 0.f;
    float startY = 0.f;
    bool resizing = false;
    bool selecting = false;
    double lastClickMs = -1.0;
    Point lastClickPos{};
    int clickStreak = 0;
    bool focused = false;
    bool autoFocused = false;
    bool justSelectAll = false;
    Rect lastBounds{};
    NodeRef fieldNode{};
    uint64_t lastCommandSeq = 0;
};

Rect resizeHandleRect(const Rect& bounds) {
    return Rect{ bounds.right() - kResizeHandleSize, bounds.bottom() - kResizeHandleSize,
                 kResizeHandleSize, kResizeHandleSize };
}

struct InputVisual : VisualBase {
    std::wstring display;
    std::wstring placeholder;
    std::wstring prefixIcon;
    std::wstring suffixIcon;
    std::wstring wordLimitText;
    std::wstring clearIcon;
    std::wstring passwordIcon;
    std::wstring passwordIconVisible;
    FontSpec font;
    FontSpec limitFont;
    float padX = 0.f;
    float padLeft = 0.f;
    float padRight = 0.f;
    float padY = 0.f;
    float padBottom = 0.f;
    float iconSize = 14.f;
    float iconGap = 6.f;
    float btnSize = 18.f;
    float radius = 0.f;
    Corners corners;
    float borderWidth = 0.f;
    float borderWidthFocus = 0.f;
    float height = 0.f;
    float minHeight = 0.f;
    float fixedHeight = 0.f;
    float lineHeight = 0.f;
    float handleSize = 0.f;
    bool resizeHandle = false;
    bool heightResizable = false;
    bool widthResizable = false;
    bool wordLimitExceeded = false;
    int minLines = 1;
    int maxLines = 0;
    bool multiline = false;
    bool autosize = true;
    bool disabled = false;
    bool borderless = false;
    bool transparent = false;
    bool focusRing = true;
    bool invalid = false;
    bool hasClear = false;
    bool hasEye = false;
    bool passwordVisible = false;
    int hoverBtn = 0;
    int hoverChip = -1;
    bool hasChipClick = false;
    NodeRef prefixSlot;
    NodeRef suffixSlot;
    int caret = 0;
    int anchor = 0;
    int rawCaret = 0;
    int compositionLen = 0;
    std::wstring rawText;
    std::vector<InputChipSpan> chips;
    float scrollX = 0.f;
    float scrollY = 0.f;
    Color bg;
    Color hoverBg;
    Color focusBg;
    Color borderColor;
    Color hoverBorder;
    Color focusBorder;
    Color textColor;
    Color placeholderColor;
    Color iconColor;
    Color actionBgHover;
    Color selectionColor;
    Color compositionColor;
    Color caretColor;
    Color scrollbarColor;
    Color handleColor;
    Color limitColor;
};

struct TrailingSpec {
    bool hasSuffix = false;
    bool hasEye = false;
    bool hasClear = false;
    bool multiline = false;
    float padX = 0.f;
    float padY = 0.f;
    float iconSize = 0.f;
    float btnSize = 0.f;
    float gap = 0.f;
    float limitW = 0.f;
};

struct TrailingLayout {
    Rect suffixRect;
    Rect limitRect;
    Rect eyeRect;
    Rect clearRect;
};

TrailingSpec trailingOf(const InputVisual& v) {
    TrailingSpec t;
    t.hasSuffix = !v.suffixIcon.empty();
    t.hasEye = v.hasEye;
    t.hasClear = v.hasClear;
    t.multiline = v.multiline;
    t.padX = v.padX;
    t.padY = v.padY;
    t.iconSize = v.iconSize;
    t.btnSize = v.btnSize;
    t.gap = v.iconGap;
    t.limitW = v.wordLimitText.empty() ? 0.f : measureText(v.wordLimitText, v.limitFont, kInfinity, false).w;
    return t;
}

TrailingLayout layoutTrailing(const Rect& bounds, const TrailingSpec& t) {
    TrailingLayout out{};
    if (t.multiline) {
        if (t.hasClear) {
            out.clearRect = Rect{ bounds.right() - t.padX - t.btnSize, bounds.y + t.padY, t.btnSize, t.btnSize };
        }
        return out;
    }
    float cursor = bounds.right() - t.padX;
    auto pushBtn = [&](bool enabled, Rect& target) {
        if (!enabled) return;
        const float x = cursor - t.btnSize;
        target = Rect{ x, bounds.y + (bounds.h - t.btnSize) * 0.5f, t.btnSize, t.btnSize };
        cursor = x - t.gap;
    };
    if (t.hasSuffix) {
        const float x = cursor - t.iconSize;
        out.suffixRect = Rect{ x, bounds.y + (bounds.h - t.iconSize) * 0.5f, t.iconSize, t.iconSize };
        cursor = x - t.gap;
    }
    if (t.limitW > 0.f) {
        const float x = cursor - t.limitW;
        out.limitRect = Rect{ x, bounds.y, t.limitW, bounds.h };
        cursor = x - t.gap;
    }
    pushBtn(t.hasEye, out.eyeRect);
    pushBtn(t.hasClear, out.clearRect);
    return out;
}

void slotInsets(const InputVisual& v, const Rect& bounds, float& padLeft, float& padRight) {
    padLeft = v.padLeft;
    padRight = v.padRight;
    Rect slot;
    if (v.prefixSlot.valid() && nodeRect(v.prefixSlot, &slot)) {
        padLeft = std::max(padLeft, slot.right() - bounds.x + v.iconGap);
    }
    if (v.suffixSlot.valid() && nodeRect(v.suffixSlot, &slot)) {
        padRight = std::max(padRight, bounds.right() - slot.x + v.iconGap);
    }
}

struct GroupCellVisual : VisualBase {
    Corners corners;
    Color bg;
    Color border;
    float borderWidth = 1.f;
    bool isPrepend = true;
};

// 附加区块描边只画外侧 3 条边，贴着输入框的公共边由输入框（含聚焦态）绘制，避免灰线压住聚焦蓝框
void drawGroupCell(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const GroupCellVisual*>(raw);
    c.fillRoundRect(v.bounds, v.corners, v.bg);
    const Rect r = v.bounds.inset(v.borderWidth * 0.5f);
    Path p;
    auto quadTo = [&](Point from, float cx, float cy, float x, float y) {
        const float c1x = from.x + (2.f / 3.f) * (cx - from.x);
        const float c1y = from.y + (2.f / 3.f) * (cy - from.y);
        const float c2x = x + (2.f / 3.f) * (cx - x);
        const float c2y = y + (2.f / 3.f) * (cy - y);
        p.cubicTo(c1x, c1y, c2x, c2y, x, y);
    };
    if (v.isPrepend) {
        const float rtl = std::min(v.corners.tl, std::min(r.w, r.h) * 0.5f);
        const float rbl = std::min(v.corners.bl, std::min(r.w, r.h) * 0.5f);
        p.moveTo(r.right(), r.y).lineTo(r.x + rtl, r.y);
        quadTo(Point{ r.x + rtl, r.y }, r.x, r.y, r.x, r.y + rtl);
        p.lineTo(r.x, r.bottom() - rbl);
        quadTo(Point{ r.x, r.bottom() - rbl }, r.x, r.bottom(), r.x + rbl, r.bottom());
        p.lineTo(r.right(), r.bottom());
    } else {
        const float rtr = std::min(v.corners.tr, std::min(r.w, r.h) * 0.5f);
        const float rbr = std::min(v.corners.br, std::min(r.w, r.h) * 0.5f);
        p.moveTo(r.x, r.y).lineTo(r.right() - rtr, r.y);
        quadTo(Point{ r.right() - rtr, r.y }, r.right(), r.y, r.right(), r.y + rtr);
        p.lineTo(r.right(), r.bottom() - rbr);
        quadTo(Point{ r.right(), r.bottom() - rbr }, r.right(), r.bottom(), r.right() - rbr, r.bottom());
        p.lineTo(r.x, r.bottom());
    }
    c.strokePath(p, v.border, v.borderWidth);
}

NodeRef emitGroupCell(bool isPrepend, bool disabled, bool invalid, float radius, float borderWidth, Modifier m,
                      Slot content) {
    auto vis = std::make_shared<GroupCellVisual>();
    vis->isPrepend = isPrepend;
    vis->corners = isPrepend ? Corners{ radius, 0.f, 0.f, radius } : Corners{ 0.f, radius, radius, 0.f };
    vis->bg = Tok::color(Tk::kColorBgPage);
    vis->border = invalid ? Tok::color(Tk::kColorDanger)
                          : (disabled ? Tok::color(Tk::kColorBorderLight) : Tok::color(Tk::kColorBorderBase));
    vis->borderWidth = borderWidth;

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Stack;
    spec.visual = vis;
    spec.draw = drawGroupCell;
    spec.hitTestable = false;
    return Emit(spec, m, std::move(content));
}

NodeRef emitSlotContainer(Modifier m, Slot content) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Stack;
    spec.hitTestable = false;
    return Emit(spec, m, std::move(content));
}

Size measureInput(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const InputVisual*>(raw);
    const float width = isFinite(c.maxW) ? c.maxW : v.height * kNaturalWidthSpans;
    if (!v.multiline) return { width, v.height };
    if (v.fixedHeight > 0.f) return { width, v.fixedHeight };

    const float wrapW = std::max(0.f, width - v.padLeft - v.padRight);
    const Size text = measureText(v.display, v.font, wrapW, true);
    return { width, detail::computeMultilineHeight(text.h, v.lineHeight, v.padY, v.padBottom,
                                                   v.minHeight, v.fixedHeight, v.minLines, v.maxLines, v.autosize) };
}

void drawInput(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const InputVisual*>(raw);
    const bool focused = !v.disabled && (v.state & kFocus) != 0;
    const float h = v.disabled ? 0.f : v.hoverT;
    const float f = v.disabled ? 0.f : v.focusT;
    const bool dark = Theme::current().dark();

    if (v.borderless) {
        if (!v.transparent) {
            const Color fill = v.bg.mix(v.hoverBg, h * (1.f - f) * 0.45f).mix(v.focusBg, f);
            c.fillRoundRect(v.bounds, v.corners, fill);
        }
        if (v.invalid) {
            c.strokeRoundRect(v.bounds, v.corners, v.focusBorder, v.borderWidth);
        } else if (v.focusRing && f > 0.01f) {
            c.strokeRoundRect(v.bounds, v.corners, v.focusBorder.withAlpha(0.75f * f), v.borderWidth);
        }
    } else {
        if (v.focusRing && (f > 0.01f || v.invalid)) {
            const float ringT = v.invalid ? std::max(f, 0.55f) : f;
            const float pad = 1.5f + (1.f - ringT) * 1.5f;
            const Corners ringCorners{
                v.corners.tl > 0.f ? v.corners.tl + pad : 0.f,
                v.corners.tr > 0.f ? v.corners.tr + pad : 0.f,
                v.corners.br > 0.f ? v.corners.br + pad : 0.f,
                v.corners.bl > 0.f ? v.corners.bl + pad : 0.f,
            };
            const float ringAlpha = v.invalid ? ((dark ? 0.24f : 0.14f) * (0.45f + 0.55f * f))
                                              : ((dark ? 0.24f : 0.14f) * f);
            c.strokeRoundRect(v.bounds.inset(-pad), ringCorners, v.focusBorder.withAlpha(ringAlpha), 2.f);
        }
        if (!v.transparent) {
            c.fillRoundRect(v.bounds, v.corners, v.bg.mix(v.focusBg, f));
        }
        const Color border = v.borderColor.mix(v.hoverBorder, h).mix(v.focusBorder, v.focusRing ? f : 0.f);
        const float bw = v.invalid ? v.borderWidthFocus
                                   : (v.borderWidth + (v.borderWidthFocus - v.borderWidth) * (v.focusRing ? f : 0.f));
        c.strokeRoundRect(v.bounds, v.corners, border, bw);
    }

    if (!v.multiline && !v.prefixIcon.empty()) {
        const Rect iconRect{ v.bounds.x + v.padX, v.bounds.y + (v.bounds.h - v.iconSize) * 0.5f,
                             v.iconSize, v.iconSize };
        c.drawSvg(SvgRef{ v.prefixIcon.c_str() }, iconRect, v.iconColor);
    }

    float padLeft = 0.f;
    float padRight = 0.f;
    slotInsets(v, v.bounds, padLeft, padRight);
    const float wrapW = std::max(0.f, v.bounds.w - padLeft - padRight);
    const TextLayout* layout =
        shaper().layout(v.display, v.font, v.multiline ? wrapW : kInfinity, v.multiline, false);
    const float textH = (layout && layout->height() > 0.f) ? layout->height() : v.lineHeight;
    const float viewH = v.multiline ? std::max(0.f, v.bounds.h - v.padY - v.padBottom) : v.bounds.h;
    const float effScrollY =
        (v.multiline && layout) ? std::clamp(v.scrollY, 0.f, std::max(0.f, layout->height() - viewH)) : 0.f;
    const float textX = v.bounds.x + padLeft - v.scrollX;
    const float textY =
        v.multiline ? v.bounds.y + v.padY - effScrollY : v.bounds.y + (v.bounds.h - textH) * 0.5f;

    const Rect clip = v.multiline
                          ? Rect{ v.bounds.x + padLeft, v.bounds.y + v.padY, wrapW, viewH }
                          : Rect{ v.bounds.x + padLeft, v.bounds.y, wrapW, v.bounds.h };
    c.pushClip(clip);

    if (v.display.empty()) {
        if (!v.placeholder.empty()) {
            paintText(c, v.placeholder, v.font, Rect{ v.bounds.x + padLeft, textY, wrapW, textH },
                      v.placeholderColor, Align::Start, false, true);
        }
    } else {
        // 内联胶囊与纯文本装饰底色（atomic 项走默认胶囊框；!atomic 项仅在显式指定 bg/border 时绘制）
        if (!v.chips.empty() && layout) {
            const Color defBg = Tok::color(Tk::kColorPrimarySubtle);
            const Color defBorder = Tok::color(Tk::kColorPrimary).withAlpha(dark ? 0.42f : 0.28f);
            const Color cmdBg = Tok::color(Tk::kColorSuccessSubtle);
            const Color cmdBorder = Tok::color(Tk::kColorSuccess).withAlpha(dark ? 0.42f : 0.28f);
            for (size_t ci = 0; ci < v.chips.size(); ++ci) {
                const auto& sp = v.chips[ci];
                const bool hoverTint = (!sp.atomic && v.hasChipClick && static_cast<int>(ci) == v.hoverChip);
                if (!sp.atomic && !hoverTint && sp.bg.a() == 0 && sp.border.a() == 0) continue;
                const int dFrom = toDisplayIndex(sp.start, v.rawCaret, v.compositionLen);
                const int dTo = toDisplayIndex(sp.start + sp.length, v.rawCaret, v.compositionLen);
                if (dTo <= dFrom) continue;
                const bool isSlash = (sp.start < static_cast<int>(v.rawText.size()) && v.rawText[static_cast<size_t>(sp.start)] == L'/');
                const Color hoverBg = (sp.textColor.a() > 0 ? sp.textColor : Tok::color(Tk::kColorPrimary))
                                          .withAlpha(dark ? 0.18f : 0.10f);
                const Color bg = sp.bg.a() > 0 ? sp.bg : (sp.atomic ? (isSlash ? cmdBg : defBg) : (hoverTint ? hoverBg : Color(0u)));
                const Color bd = sp.border.a() > 0 ? sp.border : (sp.atomic ? (isSlash ? cmdBorder : defBorder) : Color(0u));
                const float pad = (sp.atomic || hoverTint) ? 2.f : 1.f;
                for (const Rect& r : shaper().selectionRects(*layout, dFrom, dTo)) {
                    const Rect pill{ textX + r.x - pad, textY + r.y + 0.5f, r.w + pad * 2.f, std::max(10.f, r.h - 1.f) };
                    if (bg.a() > 0) c.fillRoundRect(pill, 4.f, bg);
                    if (bd.a() > 0) c.strokeRoundRect(pill, 4.f, bd, 1.f);
                }
            }
        }
        if (v.anchor != v.caret) {
            for (const Rect& r : shaper().selectionRects(*layout, v.anchor, v.caret)) {
                c.fillRoundRect(Rect{ textX + r.x, textY + r.y, r.w, r.h }, 2.f, v.selectionColor);
            }
        }
        c.drawText(*layout, Point{ textX, textY }, v.textColor);
        // 内联区间前景着色：利用选区矩形裁剪重绘，跨后端零改动且保持字距/光标完全一致
        if (!v.chips.empty() && layout) {
            for (const auto& sp : v.chips) {
                if (sp.textColor.a() == 0) continue;
                const int dFrom = toDisplayIndex(sp.start, v.rawCaret, v.compositionLen);
                const int dTo = toDisplayIndex(sp.start + sp.length, v.rawCaret, v.compositionLen);
                if (dTo <= dFrom) continue;
                for (const Rect& r : shaper().selectionRects(*layout, dFrom, dTo)) {
                    c.pushClip(Rect{ textX + r.x, textY + r.y, r.w, r.h });
                    c.drawText(*layout, Point{ textX, textY }, sp.textColor);
                    c.popClip();
                }
            }
        }
    }

    if (v.compositionLen > 0) {
        const int from = std::max(0, v.caret - v.compositionLen);
        for (const Rect& r : shaper().selectionRects(*layout, from, v.caret)) {
            c.fillRect(Rect{ textX + r.x, textY + r.y + r.h - 1.f, r.w, 1.f }, v.compositionColor);
        }
    }

    const float caretA = caretAlphaNow();
    if (focused && v.compositionLen == 0 && caretA > 0.02f) {
        const Rect caret = shaper().caretRect(*layout, v.caret);
        const float ch = caret.h > 0.f ? caret.h : v.lineHeight;
        c.fillRoundRect(Rect{ textX + caret.x, textY + caret.y + 1.f, 1.5f, std::max(4.f, ch - 2.f) },
                        0.75f, v.caretColor.withAlpha(caretA));
    }
    c.popClip();

    const TrailingLayout tr = layoutTrailing(v.bounds, trailingOf(v));
    auto drawAction = [&](const Rect& r, const wchar_t* iconName, bool hot) {
        if (hot) c.fillRoundRect(r, r.w * 0.5f, v.actionBgHover);
        const float inset = (r.w - v.iconSize) * 0.5f;
        c.drawSvg(SvgRef{ iconName }, r.inset(std::max(0.f, inset)), hot ? v.textColor : v.iconColor);
    };
    if (!v.multiline) {
        if (!v.suffixIcon.empty()) {
            c.drawSvg(SvgRef{ v.suffixIcon.c_str() }, tr.suffixRect, v.iconColor);
        }
        if (!v.wordLimitText.empty()) {
            paintText(c, v.wordLimitText, v.limitFont, tr.limitRect, v.limitColor, Align::End, false, false);
        }
        if (v.hasEye) {
            drawAction(tr.eyeRect, (v.passwordVisible ? v.passwordIconVisible : v.passwordIcon).c_str(),
                       v.hoverBtn == 2);
        }
    } else {
        if (!v.wordLimitText.empty()) {
            const float limitH = 16.f;
            const float rightPad = v.padX + (v.resizeHandle ? kResizeHandleSize + 4.f : 0.f);
            const Rect r{ v.bounds.x + v.padX, v.bounds.bottom() - limitH - 4.f,
                          std::max(0.f, v.bounds.w - v.padX - rightPad), limitH };
            paintText(c, v.wordLimitText, v.limitFont, r, v.limitColor, Align::End, false, false);
        }
        if (layout) {
            const float contentH = layout->height();
            if (contentH > viewH + 1.f && viewH > 12.f) {
                const float trackH = viewH - 4.f;
                const float thumbH = std::clamp(trackH * (viewH / contentH), 18.f, trackH);
                const float ratio = std::clamp(effScrollY / std::max(1.f, contentH - viewH), 0.f, 1.f);
                const float thumbY = v.bounds.y + v.padY + 2.f + ratio * (trackH - thumbH);
                c.fillRoundRect(Rect{ v.bounds.right() - 6.f, thumbY, 3.f, thumbH }, 1.5f, v.scrollbarColor);
            }
        }
    }
    if (v.hasClear) drawAction(tr.clearRect, v.clearIcon.c_str(), v.hoverBtn == 1);

    if (v.resizeHandle) {
        const Rect box = resizeHandleRect(v.bounds);
        for (int i = 1; i <= 3; ++i) {
            const float d = kResizeHandleSize * 0.3f * static_cast<float>(i);
            c.drawLine(Point{ box.right() - d, box.bottom() - 2.f },
                       Point{ box.right() - 2.f, box.bottom() - d }, v.handleColor, 1.f);
        }
    }
}

std::shared_ptr<InputVisual> buildVisual(const InputProps& props, const EditorState& s, ControlSize size,
                                         bool disabled, bool invalid, bool masked) {
    auto v = std::make_shared<InputVisual>();
    v->font = Tok::font(Tk::kFontBase);
    switch (size) {
        case ControlSize::Sm:
            v->height = Tok::number(Tk::kControlHeightSm);
            v->padX = Tok::number(Tk::kControlPaddingXSm);
            v->font.size = Tok::number(Tk::kFontSizeXs);
            v->font.lineHeight = 18.f;
            v->iconSize = 13.f;
            break;
        case ControlSize::Lg:
            v->height = Tok::number(Tk::kControlHeightLg);
            v->padX = Tok::number(Tk::kControlPaddingXLg);
            v->font.size = Tok::number(Tk::kFontSizeBase) + 1.f;
            v->font.lineHeight = 24.f;
            v->iconSize = 15.f;
            break;
        default:
            v->height = Tok::number(Tk::kInputHeight);
            v->padX = Tok::number(Tk::kInputPaddingX);
            break;
    }
    if (props.minHeight >= 0.f) v->height = props.minHeight;
    if (props.padX >= 0.f) v->padX = props.padX;
    if (props.fontSize > 0.f) {
        v->font.size = props.fontSize;
        if (props.lineHeight <= 0.f) {
            v->font.lineHeight = std::max(v->font.lineHeight, std::ceil(props.fontSize * 1.45f));
        }
    }
    if (props.lineHeight > 0.f) v->font.lineHeight = props.lineHeight;
    if (masked) {
        v->font.family = Theme::current().internFamily(Tok::text(Tk::kFontFamilyMono));
    }
    v->limitFont = Tok::font(Tk::kFontBase);
    v->limitFont.size = Tok::number(Tk::kFontSizeXs);
    v->limitFont.lineHeight = 0.f;

    v->placeholder = std::wstring(props.placeholder);
    v->prefixIcon = props.multiline ? std::wstring{} : std::wstring(props.prefixIcon);
    v->suffixIcon = props.multiline ? std::wstring{} : std::wstring(props.suffixIcon);
    v->clearIcon = std::wstring(props.clearIcon);
    v->passwordIcon = std::wstring(props.passwordIcon);
    v->passwordIconVisible = std::wstring(props.passwordIconVisible);
    v->padY = Tok::number(Tk::kSpaceSm);
    v->radius = Tok::number(Tk::kInputRadius);
    v->corners = Corners(v->radius);
    if (props.prepend) {
        v->corners.tl = 0.f;
        v->corners.bl = 0.f;
    }
    if (props.append) {
        v->corners.tr = 0.f;
        v->corners.br = 0.f;
    }
    v->borderWidth = Tok::number(Tk::kInputBorderWidth);
    v->borderWidthFocus = Tok::number(Tk::kInputBorderWidthFocus);
    v->minHeight = props.minHeight >= 0.f
        ? props.minHeight
        : (props.multiline ? Tok::number(Tk::kInputTextareaMinHeight) : v->height);
    v->lineHeight = v->font.lineHeight;
    v->multiline = props.multiline;
    v->autosize = props.autosize;
    v->minLines = std::max(1, props.rows > 0 ? props.rows : props.minLines);
    v->maxLines = std::max(0, props.maxLines);
    v->resizeHandle = props.multiline && props.resize != InputResize::None && !disabled;
    v->heightResizable = props.resize == InputResize::Vertical || props.resize == InputResize::Both;
    v->widthResizable = props.resize == InputResize::Horizontal || props.resize == InputResize::Both;
    v->disabled = disabled;
    v->borderless = props.borderless;
    v->transparent = props.transparent;
    v->focusRing = props.focusRing;
    v->invalid = invalid;
    v->hasClear = props.clearable && !disabled && !props.readonly && !s.text.empty();
    // showPassword 单独开启即可切换明暗文（兼容仅传 showPassword 或同时传 password 的用法）
    v->hasEye = props.showPassword && !props.multiline && !disabled;
    v->passwordVisible = s.passwordVisible;
    v->hoverBtn = s.hoverBtn;
    v->hoverChip = s.hoverChip;
    v->hasChipClick = static_cast<bool>(props.onChipClick);

    const bool showLimitInside = props.showWordLimit && props.maxLength > 0 && !props.wordLimitOutside;
    v->wordLimitExceeded = props.maxLength > 0 && static_cast<int>(s.text.size()) > props.maxLength;
    if (showLimitInside) {
        v->wordLimitText = std::to_wstring(s.text.size()) + L" / " + std::to_wstring(props.maxLength);
    }

    v->padLeft = v->padX + (!v->prefixIcon.empty() ? v->iconSize + v->iconGap : 0.f);
    float trailExtra = 0.f;
    if (!v->multiline) {
        if (!v->suffixIcon.empty()) trailExtra += v->iconSize + v->iconGap;
        if (!v->wordLimitText.empty()) {
            trailExtra += measureText(v->wordLimitText, v->limitFont, kInfinity, false).w + v->iconGap;
        }
        if (v->hasEye) trailExtra += v->btnSize + v->iconGap;
    }
    if (v->hasClear) trailExtra += v->btnSize + v->iconGap;
    v->padRight = v->padX + trailExtra;
    v->padBottom = (v->multiline && !v->wordLimitText.empty()) ? (v->padY + 18.f) : v->padY;
    if (props.multiline && !props.autosize) {
        v->fixedHeight = std::max(v->minHeight, static_cast<float>(v->minLines) * v->lineHeight +
                                                     v->padY + v->padBottom);
    }

    const bool dark = Theme::current().dark();
    const Color bgPage = Tok::color(Tk::kColorBgPage);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    const Color borderBase = Tok::color(Tk::kColorBorderBase);
    v->hoverBg = Tok::color(Tk::kColorBgHover);
    if (props.borderless) {
        v->bg = disabled ? bgPage : (dark ? bgPage.mix(bgCard, 0.28f) : bgPage);
        v->focusBg = dark ? bgPage.mix(bgCard, 0.55f) : bgCard;
    } else {
        v->bg = disabled ? bgPage : (dark ? bgPage.mix(bgCard, 0.35f) : bgCard);
        v->focusBg = bgCard;
    }
    const Color danger = Tok::color(Tk::kColorDanger);
    v->borderColor = v->invalid ? danger : (disabled ? Tok::color(Tk::kColorBorderLight) : borderBase);
    v->hoverBorder = v->invalid ? danger
        : (dark ? borderBase.mix(Color(0xFFFFFFFFu), 0.16f) : borderBase.mix(Color(0xFF000000u), 0.16f));
    v->focusBorder = v->invalid ? danger : Tok::color(Tk::kColorBorderFocus);
    v->textColor = disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextPrimary);
    v->placeholderColor = props.placeholderColor.a() != 0 ? props.placeholderColor : Tok::color(Tk::kColorTextPlaceholder);
    v->iconColor = disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextSecondary);
    v->actionBgHover = Tok::color(Tk::kColorBgHover);
    v->selectionColor = Tok::color(Tk::kColorSelectionBg);
    v->compositionColor = Tok::color(Tk::kColorCompositionUnderline);
    v->caretColor = Tok::color(Tk::kColorPrimary);
    v->scrollbarColor = Tok::color(Tk::kColorTextSecondary).withAlpha(0.32f);
    v->handleColor = Tok::color(Tk::kColorTextPlaceholder);
    v->limitColor = v->wordLimitExceeded ? danger : v->placeholderColor;

    int caretDisp = 0;
    v->display = displayOf(s, masked, caretDisp);
    v->rawText = s.text;
    v->rawCaret = s.caret;
    v->caret = caretDisp;
    v->compositionLen = static_cast<int>(s.composition.size());
    v->anchor = s.anchor == s.caret ? caretDisp : toDisplayIndex(s.anchor, s.caret, v->compositionLen);
    v->scrollX = s.scrollX;
    v->scrollY = s.scrollY;
    if (!masked && (props.chips || !props.chipPrefixes.empty())) {
        FieldGeom chipG{};
        chipG.password = masked;
        chipG.chipPrefixes = std::wstring(props.chipPrefixes);
        if (props.chips) chipG.explicitChips = *props.chips;
        v->chips = resolveChipSpans(s, chipG, true);
    }
    return v;
}

FieldGeom fieldGeomOf(const InputVisual& v, const InputProps& props, bool masked) {
    FieldGeom g{ v.font, v.padLeft, v.padRight, v.padY, v.padBottom, v.lineHeight,
                 v.minHeight, v.fixedHeight, v.minLines, v.maxLines,
                 props.multiline, props.autosize, masked, props.maxLength, props.undoLimit,
                 std::wstring(props.chipPrefixes), {} };
    if (props.chips) g.explicitChips = *props.chips;
    return g;
}

struct FieldHooks {
    std::function<void(std::wstring)> onChange;
    std::function<void()> onSubmit;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> onClear;
    std::function<bool(Event&)> onKeyDown;
    std::function<bool(const ClipboardImage&)> onPasteImage;
    std::function<bool(const std::vector<std::wstring>&)> onPasteFiles;
    std::function<void(std::wstring_view)> onChipRemove;
    std::function<void(int, std::wstring_view)> onChipClick;
    std::function<void(const std::vector<std::wstring>&)> onDropFiles;
    std::function<void(int caret, const Rect& caretRect, const Rect& bounds, std::wstring_view text,
                       const InputEditState& editState, bool fromPaste)> onCaret;
    std::function<void(const InputEditState&)> onEditState;
};

EventFn makeInputHandler(State<EditorState> st, std::shared_ptr<InputVisual> vis, FieldGeom geom,
                         bool readonly, FieldHooks hooks, State<FieldExtras> extras) {
    const TrailingSpec trailing = trailingOf(*vis);
    return [st, vis, geom, trailing, readonly, hooks = std::move(hooks), extras](Event& e) -> bool {
        EditorState& s = st.mutate();
        FieldGeom g = geom;
        slotInsets(*vis, e.bounds, g.padLeft, g.padRight);
        if (e.bounds.w > 0.f && e.bounds.h > 0.f) {
            extras.mutate().lastBounds = e.bounds;
            if (g.multiline && (e.type == EventType::Wheel || e.type == EventType::PointerDown ||
                                e.type == EventType::KeyDown)) {
                detail::clampScroll(s, g, e.bounds);
            }
        }
        auto hitAction = [&](const Rect& bounds, Point winPos) -> int {
            if (vis->resizeHandle && resizeHandleRect(bounds).contains(winPos)) return 3;
            if (!trailing.hasEye && !trailing.hasClear) return 0;
            const TrailingLayout tr = layoutTrailing(bounds, trailing);
            if (trailing.hasClear && tr.clearRect.contains(winPos)) return 1;
            if (trailing.hasEye && tr.eyeRect.contains(winPos)) return 2;
            return 0;
        };

        bool handled = false;
        bool customKeyConsumed = false;
        switch (e.type) {
            case EventType::PointerMove: {
                FieldExtras x = extras.peek();
                if (x.selecting) {
                    placeCaret(e.pos, s, g, e.bounds, true);
                    handled = true;
                    break;
                }
                if (x.resizing) {
                    if (vis->heightResizable) {
                        x.dragH = std::max(vis->minHeight, x.startH + (e.windowPos.y - x.startY));
                    }
                    if (vis->widthResizable) {
                        x.dragW = std::max(kMinDragWidth, x.startW + (e.windowPos.x - x.startX));
                    }
                    extras.set(std::move(x));
                    handled = true;
                    break;
                }
                const int nextHover = hitAction(e.bounds, e.windowPos);
                int nextHoverChip = -1;
                if (nextHover == 0 && hooks.onChipClick) {
                    const auto spans = resolveChipSpans(s, g, true);
                    if (!spans.empty()) nextHoverChip = detail::hitTestChipIndex(e.pos, s, g, e.bounds, spans);
                }
                const bool nextCtrl = (nextHoverChip >= 0 && e.ctrl);
                if (nextHover != s.hoverBtn || nextHoverChip != s.hoverChip || nextCtrl != s.hoverChipCtrl) {
                    s.hoverBtn = nextHover;
                    s.hoverChip = nextHoverChip;
                    s.hoverChipCtrl = nextCtrl;
                    st.touch();
                }
                return false;
            }
            case EventType::PointerLeave: {
                if (s.hoverBtn != 0 || s.hoverChip != -1 || s.hoverChipCtrl) {
                    s.hoverBtn = 0;
                    s.hoverChip = -1;
                    s.hoverChipCtrl = false;
                    st.touch();
                }
                return false;
            }
            case EventType::KeyDown:
                extras.mutate().justSelectAll = false;
                s.pendingHighSurrogate = 0;
                if (hooks.onKeyDown && s.composition.empty() && hooks.onKeyDown(e)) {
                    handled = true;
                    customKeyConsumed = true;
                    break;
                }
                handled = keyDown(e, s, g, readonly, hooks.onChange, hooks.onSubmit,
                                  hooks.onPasteImage, hooks.onChipRemove, hooks.onPasteFiles);
                break;
            case EventType::Char: {
                extras.mutate().justSelectAll = false;
                wchar_t scratch = 0;
                handled = charTextInput(e.charText(scratch), s, g, readonly, hooks.onChange);
                break;
            }
            case EventType::PointerDown: {
                if (e.button != 0) break;
                if (vis->resizeHandle && resizeHandleRect(e.bounds).contains(e.windowPos)) {
                    FieldExtras x = extras.peek();
                    x.resizing = true;
                    x.startW = e.bounds.w;
                    x.startH = e.bounds.h;
                    x.startX = e.windowPos.x;
                    x.startY = e.windowPos.y;
                    extras.set(std::move(x));
                    handled = true;
                    break;
                }
                const int btn = hitAction(e.bounds, e.windowPos);
                if (btn == 1) {
                    if (!s.composition.empty()) window().cancelImeComposition();
                    const bool hadText = !s.text.empty();
                    if (hadText) recordUndo(s, 2, g.undoLimit, true);
                    s.text.clear();
                    s.syncedChips.clear();
                    s.editingPrefixStart = -1;
                    s.caret = 0;
                    s.anchor = 0;
                    s.scrollX = 0.f;
                    s.scrollY = 0.f;
                    s.composition.clear();
                    s.hoverBtn = 0;
                    if (hooks.onClear) hooks.onClear();
                    if (hadText) afterEdit(s, hooks.onChange);
                    handled = true;
                    break;
                }
                if (btn == 2) {
                    s.passwordVisible = !s.passwordVisible;
                    handled = true;
                    break;
                }
                FieldExtras& x = extras.mutate();
                const double now = pointerNowMs();
                const bool near = std::fabs(e.windowPos.x - x.lastClickPos.x) < kClickSlack &&
                                  std::fabs(e.windowPos.y - x.lastClickPos.y) < kClickSlack;
                x.clickStreak = (now - x.lastClickMs < kDoubleClickMs && near) ? std::min(3, x.clickStreak + 1) : 1;
                x.lastClickMs = now;
                x.lastClickPos = e.windowPos;
                if (x.justSelectAll && x.clickStreak == 1 && !e.shift) {
                    x.justSelectAll = false;
                    x.selecting = false;
                } else {
                    x.justSelectAll = false;
                    std::vector<InputChipSpan> hitSpans;
                    int hitChip = -1;
                    if (hooks.onChipClick && !e.shift && x.clickStreak == 1) {
                        hitSpans = resolveChipSpans(s, g, true);
                        hitChip = detail::hitTestChipIndex(e.pos, s, g, e.bounds, hitSpans);
                    }
                    placeCaret(e.pos, s, g, e.bounds, e.shift);
                    if (hitChip >= 0 && static_cast<size_t>(hitChip) < hitSpans.size()) {
                        const auto& sp = hitSpans[static_cast<size_t>(hitChip)];
                        // 非原子引用高亮允许普通点击落光标编辑，仅 Ctrl+点击（或原子胶囊）触发激活回调
                        if ((sp.atomic || e.ctrl) &&
                            sp.start >= 0 && sp.start + sp.length <= static_cast<int>(s.text.size())) {
                            hooks.onChipClick(hitChip,
                                              std::wstring_view(s.text).substr(static_cast<size_t>(sp.start),
                                                                               static_cast<size_t>(sp.length)));
                        }
                    }
                    if (x.clickStreak >= 3) selectAllText(s);
                    else if (x.clickStreak == 2) selectWordAt(s);
                    x.selecting = true;
                }
                handled = true;
                break;
            }
            case EventType::DropFiles:
                if (hooks.onDropFiles && e.files && e.fileCount > 0) {
                    std::vector<std::wstring> list;
                    list.reserve(static_cast<size_t>(e.fileCount));
                    for (int i = 0; i < e.fileCount; ++i) {
                        if (e.files[i]) list.emplace_back(e.files[i]);
                    }
                    if (!list.empty()) hooks.onDropFiles(list);
                    handled = true;
                }
                break;
            case EventType::Wheel:
                if (g.multiline) {
                    int caretDisp = 0;
                    const std::wstring display = displayOf(s, g.password, caretDisp);
                    const float wrapW = wrapWidthOf(e.bounds, g);
                    const TextLayout* layout = layoutOf(display, g, wrapW);
                    const float viewH = std::max(0.f, e.bounds.h - g.padY - g.padBottom);
                    const float maxY = std::max(0.f, layout->height() - viewH);
                    if (maxY > 0.f) {
                        const float nextY = std::clamp(s.scrollY - e.wheel * 48.f, 0.f, maxY);
                        if (nextY != s.scrollY) {
                            s.scrollY = nextY;
                            handled = true;
                        }
                    }
                }
                break;
            case EventType::CompositionUpdate:
                if (readonly) break;
                s.composition.assign(e.text != nullptr ? e.text : L"",
                                     static_cast<size_t>(e.text != nullptr ? e.textLength : 0));
                handled = true;
                break;
            case EventType::CompositionCommit:
                extras.mutate().justSelectAll = false;
                s.lastEditFromPaste = false;
                if (e.text != nullptr && e.textLength > 0 && !readonly) {
                    s.composition.clear();
                    const std::wstring_view committed(e.text, static_cast<size_t>(e.textLength));
                    const int from = std::min(s.caret, s.anchor);
                    const int to = std::max(s.caret, s.anchor);
                    if (g.maxLength <= 0 || static_cast<int>(s.text.size()) - (to - from) < g.maxLength) {
                        recordUndo(s, 1, g.undoLimit, true);
                        if (insertText(s, committed, g.maxLength)) {
                            afterEdit(s, hooks.onChange);
                        }
                    }
                } else {
                    s.composition.clear();
                }
                handled = true;
                break;
            case EventType::FocusIn:
                if (s.preserveCaretOnNextFocus) {
                    s.preserveCaretOnNextFocus = false;
                    s.caret = fixCaret(s.text, s.caret);
                    s.anchor = fixCaret(s.text, s.anchor);
                } else {
                    s.caret = static_cast<int>(s.text.size());
                    s.anchor = s.caret;
                }
                s.editingPrefixStart = -1;
                if (hooks.onFocus) hooks.onFocus();
                handled = true;
                break;
            case EventType::FocusOut:
                extras.mutate().justSelectAll = false;
                s.pendingHighSurrogate = 0;
                s.composition.clear();
                s.editingPrefixStart = -1;
                s.hoverBtn = 0;
                if (hooks.onBlur) hooks.onBlur();
                handled = true;
                break;
            case EventType::PointerUp:
                if (extras.peek().resizing || extras.peek().selecting) {
                    FieldExtras& x = extras.mutate();
                    const bool wasResizing = x.resizing;
                    x.resizing = false;
                    x.selecting = false;
                    if (wasResizing) extras.touch();
                    handled = true;
                }
                break;
            default:
                break;
        }
        if (handled) {
            syncCaret(s, g, e.bounds);
            if (!customKeyConsumed) notifyBridgeCaret(s, g, e.bounds, hooks.onCaret, hooks.onEditState);
            st.touch();
            e.stop();
        }
        return handled;
    };
}

}  // namespace

void Input(const InputProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const SemanticsOverride spinOverride = UseContext<SemanticsOverride>();
    const auto* bridge =
        static_cast<const detail::InputBridge*>(el::detail::findContext(el::detail::typeToken<detail::InputBridge>()));
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = props.invalid || formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    auto st = UseState<EditorState>(EditorState{});
    (void)st.get();
    auto ex = UseState<FieldExtras>(FieldExtras{});
    (void)ex.get();
    EditorState& s = st.mutate();
    FieldExtras& x = ex.mutate();

    bool valueSyncedExternally = false;
    const std::wstring display = props.formatter ? props.formatter(props.value) : props.value;
    if (props.formatter) {
        if (display != x.lastValue) {
            x.lastValue = display;
            if (!x.focused) {
                s.text = display;
                s.caret = static_cast<int>(s.text.size());
                s.anchor = s.caret;
                s.editingPrefixStart = -1;
                s.scrollX = 0.f;
                s.scrollY = 0.f;
                s.composition.clear();
                valueSyncedExternally = true;
            }
        }
    } else if (props.value != s.lastValue) {
        s.text = props.value;
        s.lastValue = props.value;
        s.editingPrefixStart = -1;
        s.composition.clear();
        if (s.text.empty()) {
            s.scrollX = 0.f;
            s.scrollY = 0.f;
        }
        valueSyncedExternally = true;
    }
    if (bridge && bridge->pendingCaret && *bridge->pendingCaret >= 0) {
        s.caret = fixCaret(s.text, *bridge->pendingCaret);
        s.anchor = s.caret;
        *bridge->pendingCaret = -1;
        valueSyncedExternally = true;
    }
    s.hasSyncedChips = (props.chips != nullptr);
    if (props.chips) {
        s.syncedChips = *props.chips;
    } else {
        s.syncedChips.clear();
    }
    s.caret = fixCaret(s.text, s.caret);
    s.anchor = fixCaret(s.text, s.anchor);

    const bool useMask = props.password || props.showPassword;
    const bool masked = useMask && !(props.showPassword && s.passwordVisible);
    Rect liveBounds = x.lastBounds;
    if (x.fieldNode.valid()) {
        Rect r{};
        if (nodeRect(x.fieldNode, &r) && r.w > 0.f) {
            liveBounds = r;
            x.lastBounds = r;
        }
    }
    auto v = buildVisual(props, s, effSize, disabled, invalid, masked);
    if (props.multiline && x.dragH > 0.f) v->fixedHeight = std::max(v->minHeight, x.dragH);
    const FieldGeom liveGeom = fieldGeomOf(*v, props, masked);

    std::function<void(std::wstring)> userOnChange = props.onChange;
    std::function<void(std::wstring)> userOnInput = props.onInput;
    std::function<std::wstring(std::wstring_view)> parser = props.parser;
    FieldHooks hooks;
    hooks.onChange = [userOnChange, userOnInput, parser](std::wstring raw) {
        if (userOnInput) userOnInput(raw);
        if (userOnChange) userOnChange(parser ? parser(raw) : raw);
    };
    hooks.onSubmit = props.onSubmit;
    hooks.onClear = props.onClear;
    hooks.onKeyDown = props.onKeyDown;
    hooks.onPasteImage = props.onPasteImage;
    hooks.onPasteFiles = props.onPasteFiles;
    hooks.onChipRemove = props.onChipRemove;
    hooks.onChipClick = props.onChipClick;
    hooks.onDropFiles = props.onDropFiles;
    hooks.onCaret = bridge ? bridge->onCaret : nullptr;
    hooks.onEditState = props.onEditStateChange;

    // 外部编辑命令（如右键菜单剪切/复制/粘贴/撤销/全选）：在保留选区前提下复用核心编辑逻辑
    if (props.commandRequest.seq != 0u && props.commandRequest.seq != x.lastCommandSeq) {
        x.lastCommandSeq = props.commandRequest.seq;
        if (!disabled && detail::applyEditCommand(props.commandRequest.cmd, s, liveGeom, props.readonly,
                                                  hooks.onChange, hooks.onPasteImage, hooks.onPasteFiles)) {
            if (liveBounds.w > 0.f) {
                syncCaret(s, liveGeom, liveBounds);
                notifyBridgeCaret(s, liveGeom, liveBounds, hooks.onCaret, hooks.onEditState);
            }
            v = buildVisual(props, s, effSize, disabled, invalid, masked);
            // 同帧沿用已按编辑位移同步过的 syncedChips，消除新草稿重扫前的 1 帧高亮错位
            if (s.hasSyncedChips) v->chips = s.syncedChips;
            if (props.multiline && x.dragH > 0.f) v->fixedHeight = std::max(v->minHeight, x.dragH);
            if (x.fieldNode.valid()) {
                s.preserveCaretOnNextFocus = true;
                const NodeRef target = x.fieldNode;
                postDelayed(0.0, [target] { requestFocus(target, false); });
            }
        }
    } else if (valueSyncedExternally && liveBounds.w > 0.f) {
        syncCaret(s, liveGeom, liveBounds);
        v->scrollX = s.scrollX;
        v->scrollY = s.scrollY;
    }

    Modifier applied = m;
    if (props.multiline && x.dragW > 0.f) applied.fixedWidth(x.dragW);
    hooks.onFocus = [st, ex, selectAll = props.selectAllOnFocus, userFocus = props.onFocus] {
        FieldExtras& fx = ex.mutate();
        fx.focused = true;
        fx.justSelectAll = selectAll;
        if (selectAll) {
            EditorState& es = st.mutate();
            es.anchor = 0;
            es.caret = static_cast<int>(es.text.size());
        }
        if (userFocus) userFocus();
    };
    hooks.onBlur = [st, ex, display, formatted = static_cast<bool>(props.formatter),
                    userBlur = props.onBlur, notifyFormBlur = formStatus.onBlur] {
        ex.mutate().focused = false;
        if (formatted) {
            EditorState& es = st.mutate();
            es.text = display;
            es.caret = static_cast<int>(es.text.size());
            es.anchor = es.caret;
            es.scrollX = 0.f;
            st.touch();
        }
        if (userBlur) userBlur();
        if (notifyFormBlur) notifyFormBlur();
    };

    EventFn handler = makeInputHandler(st, v, fieldGeomOf(*v, props, masked), props.readonly,
                                       std::move(hooks), ex);

    CursorShape hoverShape = CursorShape::IBeam;
    if (s.hoverBtn == 1 || s.hoverBtn == 2) {
        hoverShape = CursorShape::Hand;
    } else if (s.hoverBtn == 3) {
        hoverShape = v->heightResizable ? CursorShape::SizeNS : CursorShape::SizeWE;
    } else if (s.hoverChip >= 0 && v->hasChipClick && static_cast<size_t>(s.hoverChip) < v->chips.size()) {
        const auto& hsp = v->chips[static_cast<size_t>(s.hoverChip)];
        if (hsp.atomic || s.hoverChipCtrl) hoverShape = CursorShape::Hand;
    }

    const std::function<void(std::wstring)> onChange = props.onChange;
    const bool editable = !disabled && !props.readonly;
    Semantics sem;
    sem.role = Role::TextBox;
    sem.label = std::wstring(props.placeholder);
    sem.value = useMask ? std::wstring() : std::wstring(props.value);
    sem.disabled = disabled;
    sem.hint = std::wstring(props.placeholder);
    sem.mergeDescendants = true;
    if (editable && onChange) {
        sem.setValue = [onChange](std::wstring text) { onChange(std::move(text)); };
    }
    if (spinOverride.mask != 0) {
        spinOverride.applyTo(sem);
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Input;
    spec.visual = v;
    spec.measure = measureInput;
    spec.draw = drawInput;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = !disabled;
    spec.textInput = !disabled && !props.readonly && !masked;
    spec.customFocusRing = true;
    spec.onEvent = disabledGuard(disabled, std::move(handler));
    spec.semantics = &sem;

    NodeRef fieldNode{};
    auto emitField = [&](Modifier outer) {
        if (!props.prefix && !props.suffix) {
            fieldNode = Emit(spec, outer);
            return;
        }
        if (!props.multiline && (outer.set & kModJustify) == 0) outer.justifyContent(Justify::Center);
        Modifier field;
        if (outer.set & kModCursor) field.cursorShape(outer.cursor);
        else applyCursor(field, disabled, hoverShape);
        const float slotTop = props.multiline ? v->padY : 0.f;
        Stack(outer, [&] {
            fieldNode = Emit(spec, field);
            if (props.prefix) {
                v->prefixSlot =
                    emitSlotContainer(Modifier{}.padding(Edges{ v->padLeft, slotTop, 0.f, 0.f }), props.prefix);
            }
            if (props.suffix) {
                v->suffixSlot = emitSlotContainer(
                    Modifier{}.alignItems(Align::End).padding(Edges{ 0.f, slotTop, v->padRight, 0.f }),
                    props.suffix);
            }
        });
    };

    auto emitInputBody = [&](Modifier bodyMod) {
        const bool grouped = static_cast<bool>(props.prepend) || static_cast<bool>(props.append);
        if (!grouped) {
            applyCursor(bodyMod, disabled, hoverShape);
            emitField(bodyMod);
            return;
        }
        bodyMod.alignItems(Align::Stretch);
        const float px = effSize == ControlSize::Sm ? Tok::number(Tk::kControlPaddingXSm)
                       : effSize == ControlSize::Lg ? Tok::number(Tk::kControlPaddingXLg)
                                                    : Tok::number(Tk::kInputPaddingX);
        const Modifier cell = Modifier{}
                                  .padding(Edges{ px, 0.f, px, 0.f })
                                  .alignItems(Align::Center)
                                  .justifyContent(Justify::Center);
        Modifier grow;
        grow.growWeight(1.f);
        applyCursor(grow, disabled, hoverShape);
        Row(bodyMod, [&] {
            if (props.prepend) emitGroupCell(true, disabled, invalid, v->radius, v->borderWidth, cell, props.prepend);
            emitField(grow);
            if (props.append) emitGroupCell(false, disabled, invalid, v->radius, v->borderWidth, cell, props.append);
        });
    };

    if (props.showWordLimit && props.maxLength > 0 && props.wordLimitOutside) {
        const std::wstring outsideCount =
            std::to_wstring(s.text.size()) + L" / " + std::to_wstring(props.maxLength);
        Column(Modifier{}.gapSize(2.f).alignItems(Align::Stretch), [&] {
            emitInputBody(applied);
            Row(Modifier{}.justifyContent(Justify::End), [&] {
                Text(TextProps{ outsideCount, Tk::kFontBase,
                                v->wordLimitExceeded ? Tk::kColorDanger : Tk::kColorTextPlaceholder, 1, false,
                                false, Align::End, &v->limitFont },
                     Modifier{});
            });
        });
    } else {
        emitInputBody(applied);
    }

    x.fieldNode = fieldNode;
    if (bridge && bridge->outNode) *bridge->outNode = fieldNode;
    if (props.autoFocus && !x.autoFocused && !disabled && fieldNode.valid()) {
        x.autoFocused = true;
        postDelayed(0.0, [fieldNode] { requestFocus(fieldNode, true); });
    }
}

}  // namespace el::ui
