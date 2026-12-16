// 滑块实现：单/双端拖拽、步进点/刻度点击、4向+PgUp/PgDn 键盘导航、Hover 浮层提示与 InputNumber 联动。
#include "el/widgets/slider.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/input_number.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {
namespace {

constexpr float kDefaultThumbSpans = 10.f;
constexpr float kInputWidth = 104.f;
constexpr float kInputCompactWidth = 72.f;
constexpr float kStopDot = 1.5f;
constexpr float kMarkDot = 2.f;
constexpr int kMaxStops = 60;

struct TipLine {
    std::wstring text;
    float w = 0.f;
};

struct SliderVisual : VisualBase {
    float min = 0.f;
    float max = 100.f;
    float step = 1.f;
    float value = 0.f;
    float valueEnd = 0.f;
    bool range = false;
    bool disabled = false;
    bool restrictToMarks = false;
    float trackHeight = 0.f;
    float thumbSize = 0.f;
    bool vertical = false;
    bool showStops = false;
    std::vector<SliderMark> marks;
    FontSpec markFont;
    FontSpec tipFont;
    float markLabelW = 0.f;
    float markExtent = 0.f;
    TipLine tip[2];
    float tipHeight = 0.f;
    float tipExtent = 0.f;  // 仅 Tooltip::Always 预留静态空间，Hover 走浮层零占位
    SliderTooltip tooltip = SliderTooltip::None;
    int activeThumb = -1;
    int hoverThumb = -1;
    int focusThumb = 0;
};

Rect trackArea(const SliderVisual& v, const Rect& bounds) {
    if (v.vertical) {
        const float side = std::max(v.tipExtent, v.markExtent);
        return Rect{ bounds.x, bounds.y, std::max(0.f, bounds.w - side), bounds.h };
    }
    return Rect{ bounds.x, bounds.y + v.tipExtent, bounds.w,
                 std::max(0.f, bounds.h - v.tipExtent - v.markExtent) };
}

struct Track {
    Rect bar;
    float start = 0.f;
    float len = 0.f;
    bool vertical = false;

    float at(float ratio) const { return vertical ? start - len * ratio : start + len * ratio; }
    float ratioAt(float pos) const {
        if (len <= 0.f) return 0.f;
        return std::clamp((vertical ? start - pos : pos - start) / len, 0.f, 1.f);
    }
};

Track trackOf(const SliderVisual& v, const Rect& bounds) {
    const Rect area = trackArea(v, bounds);
    const float half = v.thumbSize * 0.5f;
    Track t;
    t.vertical = v.vertical;
    if (v.vertical) {
        t.bar = Rect{ area.x + (area.w - v.trackHeight) * 0.5f, area.y + half, v.trackHeight,
                      std::max(0.f, area.h - v.thumbSize) };
        t.start = t.bar.bottom();
        t.len = t.bar.h;
    } else {
        t.bar = Rect{ area.x + half, area.y + (area.h - v.trackHeight) * 0.5f, std::max(0.f, area.w - v.thumbSize),
                      v.trackHeight };
        t.start = t.bar.x;
        t.len = t.bar.w;
    }
    return t;
}

Point axisPoint(const Track& t, float ratio) {
    return t.vertical ? Point{ t.bar.x + t.bar.w * 0.5f, t.at(ratio) }
                      : Point{ t.at(ratio), t.bar.y + t.bar.h * 0.5f };
}

float snapWithin(float lo, float hi, float step, float value) {
    float snapped = std::min(std::max(value, lo), hi);
    if (step > 0.f) snapped = lo + std::round((snapped - lo) / step) * step;
    return std::min(std::max(snapped, lo), hi);
}

float snapToMarks(const std::vector<SliderMark>& marks, float lo, float hi, float value) {
    const float clamped = std::min(std::max(value, lo), hi);
    if (marks.empty()) return clamped;
    bool foundInRange = false;
    float best = clamped;
    float bestDist = 0.f;
    for (const SliderMark& mark : marks) {
        if (mark.value < lo || mark.value > hi) continue;
        const float d = std::fabs(clamped - mark.value);
        if (!foundInRange || d < bestDist) {
            foundInRange = true;
            bestDist = d;
            best = mark.value;
        }
    }
    if (foundInRange) return best;
    best = marks[0].value;
    bestDist = std::fabs(clamped - best);
    for (size_t i = 1; i < marks.size(); ++i) {
        const float d = std::fabs(clamped - marks[i].value);
        if (d < bestDist) {
            bestDist = d;
            best = marks[i].value;
        }
    }
    return std::min(std::max(best, lo), hi);
}

float snapValue(const SliderVisual& v, float value) {
    if (v.restrictToMarks && !v.marks.empty()) {
        return snapToMarks(v.marks, v.min, v.max, value);
    }
    return snapWithin(v.min, v.max, v.step, value);
}

std::wstring formatValue(float value) {
    wchar_t buf[32];
    std::swprintf(buf, std::size(buf), L"%.10g", static_cast<double>(value));
    return buf;
}

float ratioOf(const SliderVisual& v, float value) {
    return v.max > v.min ? std::clamp((value - v.min) / (v.max - v.min), 0.f, 1.f) : 0.f;
}

float valueAtPos(const SliderVisual& v, const Track& t, const Point& p) {
    const float ratio = t.ratioAt(v.vertical ? p.y : p.x);
    return snapValue(v, v.min + ratio * (v.max - v.min));
}

Size measureSlider(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const SliderVisual*>(raw);
    const float core = std::max(v.thumbSize, v.trackHeight);
    if (v.vertical) {
        const float natural = isFinite(c.maxH) ? c.maxH : v.thumbSize * kDefaultThumbSpans;
        return { core + std::max(v.tipExtent, v.markExtent), natural };
    }
    const float natural = isFinite(c.maxW) ? c.maxW : v.thumbSize * kDefaultThumbSpans;
    return { natural, core + v.tipExtent + v.markExtent };
}

void addCirclePath(Path& circle, Point centre, float r) {
    constexpr float kKappa = 0.5522847498f;
    const float k = r * kKappa;
    circle.moveTo(centre.x + r, centre.y);
    circle.cubicTo(centre.x + r, centre.y + k, centre.x + k, centre.y + r, centre.x, centre.y + r);
    circle.cubicTo(centre.x - k, centre.y + r, centre.x - r, centre.y + k, centre.x - r, centre.y);
    circle.cubicTo(centre.x - r, centre.y - k, centre.x - k, centre.y - r, centre.x, centre.y - r);
    circle.cubicTo(centre.x + k, centre.y - r, centre.x + r, centre.y - k, centre.x + r, centre.y);
    circle.close();
}

void drawThumb(Canvas& c, const Rect& box, Color accent, float hoverT, float activeT, float focusT, bool disabled) {
    const float h = disabled ? 0.f : hoverT;
    const float a = disabled ? 0.f : activeT;
    const float f = disabled ? 0.f : focusT;
    const float haloAlpha = std::max({ 0.14f * h, 0.22f * a, 0.22f * f });
    if (haloAlpha > 0.01f) {
        const float halo = std::max(3.2f * h + 1.4f * a, 3.6f * f);
        c.fillEllipse(Rect{ box.x - halo, box.y - halo, box.w + halo * 2.f, box.h + halo * 2.f },
                      accent.withAlpha(haloAlpha));
    }
    const float scale = 1.f + 0.07f * h + 0.05f * a;
    const bool scaled = !disabled && (scale > 1.005f);
    if (scaled) c.pushTransform(Mat3x2::scaleAbout(scale, scale, box.center()));
    c.fillEllipse(box, disabled ? Tok::color(Tk::kColorBgPage) : Tok::color(Tk::kColorBgCard));
    Path circle;
    const float strokeW = 1.75f;
    addCirclePath(circle, box.center(), box.w * 0.5f - strokeW * 0.5f);
    c.strokePath(circle, accent, strokeW);
    if (scaled) c.popTransform();
}

void drawThumbAt(Canvas& c, const Track& t, float ratio, float size, Color accent, float hoverT, float activeT,
                 float focusT, bool disabled) {
    const Point centre = axisPoint(t, ratio);
    drawThumb(c, Rect{ centre.x - size * 0.5f, centre.y - size * 0.5f, size, size }, accent, hoverT, activeT,
              focusT, disabled);
}

void drawStops(const SliderVisual& v, const Track& t, float fromRatio, float toRatio, Canvas& c) {
    if (v.step <= 0.f || v.max <= v.min) return;
    const float span = (v.max - v.min) / v.step;
    if (span > static_cast<float>(kMaxStops)) return;
    const int count = static_cast<int>(std::floor(span + 1e-4f));
    for (int i = 1; i <= count; ++i) {
        const float ratio = static_cast<float>(i) * v.step / (v.max - v.min);
        if (ratio >= 1.f - 1e-4f) break;
        const Point p = axisPoint(t, ratio);
        const bool on = ratio > fromRatio && ratio < toRatio;
        c.fillEllipse(Rect{ p.x - kStopDot, p.y - kStopDot, kStopDot * 2.f, kStopDot * 2.f },
                      Tok::color(on ? Tk::kColorTextOnPrimary : Tk::kColorBorderBase));
    }
}

void drawMarkDots(const SliderVisual& v, const Track& t, float fromRatio, float toRatio, Canvas& c) {
    for (const SliderMark& mark : v.marks) {
        const float ratio = ratioOf(v, mark.value);
        const Point p = axisPoint(t, ratio);
        const bool on = ratio > fromRatio && ratio < toRatio;
        c.fillEllipse(Rect{ p.x - kMarkDot, p.y - kMarkDot, kMarkDot * 2.f, kMarkDot * 2.f },
                      Tok::color(on ? Tk::kColorTextOnPrimary : Tk::kColorBorderBase));
    }
}

Rect markLabelBox(const SliderVisual& v, const Track& t, const Rect& area, const SliderMark& mark) {
    const float gap = Tok::number(Tk::kSpaceXs);
    const Point p = axisPoint(t, ratioOf(v, mark.value));
    const float lineH = v.markFont.lineHeight;
    if (v.vertical) {
        const float y = std::clamp(p.y - lineH * 0.5f, v.bounds.y, std::max(v.bounds.y, v.bounds.bottom() - lineH));
        return Rect{ area.right() + gap, y, v.markLabelW, lineH };
    }
    const float maxX = std::max(v.bounds.x, v.bounds.right() - v.markLabelW);
    const float x = std::clamp(p.x - v.markLabelW * 0.5f, v.bounds.x, maxX);
    return Rect{ x, area.bottom() + gap, v.markLabelW, lineH };
}

void drawMarkLabels(const SliderVisual& v, const Track& t, const Rect& area, Canvas& c) {
    if (v.markLabelW <= 0.f) return;
    for (const SliderMark& mark : v.marks) {
        if (mark.label.empty()) continue;
        const Rect box = markLabelBox(v, t, area, mark);
        const Color fg = v.disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextSecondary);
        paintText(c, mark.label, v.markFont, box, fg, v.vertical ? Align::Start : Align::Center, false, true);
    }
}

void drawStaticTip(const SliderVisual& v, const Track& t, float ratio, const TipLine& tip, float alpha, Canvas& c) {
    if (tip.text.empty() || alpha <= 0.01f) return;
    const float op = std::clamp(alpha, 0.f, 1.f);
    const Point p = axisPoint(t, ratio);
    const float gap = Tok::number(Tk::kSpaceXs);
    Rect box;
    if (v.vertical) {
        const float y = std::min(std::max(p.y - v.tipHeight * 0.5f, v.bounds.y), v.bounds.bottom() - v.tipHeight);
        box = Rect{ std::min(p.x + v.trackHeight * 0.5f + gap, v.bounds.right() - tip.w), y, tip.w, v.tipHeight };
    } else {
        const float x = std::min(std::max(p.x - tip.w * 0.5f, v.bounds.x), v.bounds.right() - tip.w);
        box = Rect{ x, v.bounds.y, tip.w, v.tipHeight };
    }
    const float r = Tok::number(Tk::kTooltipRadius);
    const Color bg = Tok::color(Tk::kTooltipBg).withAlpha(op);
    c.drawShadow(box, r, 4.f, 0.f, 1.5f,
                 Color(0xFF000000u).withAlpha((Theme::current().dark() ? 0.20f : 0.08f) * op));
    c.fillRoundRect(box, r, bg);
    if (!v.vertical) {
        const float ax = std::clamp(p.x, box.x + r + 3.f, box.right() - r - 3.f);
        Path arrow;
        arrow.moveTo(ax - 3.5f, box.bottom() - 0.5f)
            .lineTo(ax, box.bottom() + 3.5f)
            .lineTo(ax + 3.5f, box.bottom() - 0.5f)
            .close();
        c.fillPath(arrow, bg);
    }
    paintText(c, tip.text, v.tipFont, box, Tok::color(Tk::kTooltipText).withAlpha(op), Align::Center, false, true);
}

void drawSlider(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SliderVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    const float a = v.disabled ? 0.f : v.activeT;
    const float f = v.disabled ? 0.f : v.focusT;
    const Track t = trackOf(v, v.bounds);
    const Rect area = trackArea(v, v.bounds);
    const float barR = std::min(t.bar.w, t.bar.h) * 0.5f;

    const Color railColor = v.disabled ? Tok::color(Tk::kColorBorderLight) : Tok::color(Tk::kColorBgActive);
    Color accent = Tok::color(Tk::kColorPrimary)
                       .mix(Tok::color(Tk::kColorPrimaryHover), h)
                       .mix(Tok::color(Tk::kColorPrimaryActive), a);
    if (v.disabled) accent = Tok::color(Tk::kColorTextDisabled);

    c.fillRoundRect(t.bar, barR, railColor);

    const float fromRatio = v.range ? ratioOf(v, v.value) : 0.f;
    const float toRatio = v.range ? ratioOf(v, v.valueEnd) : ratioOf(v, v.value);
    if (toRatio > fromRatio) {
        const float head = t.at(toRatio);
        const float tail = t.at(fromRatio);
        const Rect selected = v.vertical ? Rect{ t.bar.x, head, t.bar.w, tail - head }
                                         : Rect{ tail, t.bar.y, head - tail, t.bar.h };
        c.fillRoundRect(selected, barR, accent);
    }

    if (v.showStops) drawStops(v, t, fromRatio, toRatio, c);
    drawMarkDots(v, t, fromRatio, toRatio, c);

    const float h0 = (!v.range || v.activeThumb == 0 || (v.activeThumb < 0 && v.hoverThumb != 1)) ? h : 0.f;
    const float a0 = (!v.range || v.activeThumb == 0) ? a : 0.f;
    const float f0 = (!v.range || v.focusThumb == 0) ? f : 0.f;
    drawThumbAt(c, t, ratioOf(v, v.value), v.thumbSize, accent, h0, a0, f0, v.disabled);
    if (v.range) {
        const float h1 = (v.activeThumb == 1 || (v.activeThumb < 0 && v.hoverThumb == 1)) ? h : 0.f;
        const float a1 = (v.activeThumb == 1) ? a : 0.f;
        const float f1 = (v.focusThumb == 1) ? f : 0.f;
        drawThumbAt(c, t, ratioOf(v, v.valueEnd), v.thumbSize, accent, h1, a1, f1, v.disabled);
    }

    drawMarkLabels(v, t, area, c);

    if (v.tooltip == SliderTooltip::Always) {
        drawStaticTip(v, t, ratioOf(v, v.value), v.tip[0], 1.f, c);
        if (v.range) drawStaticTip(v, t, ratioOf(v, v.valueEnd), v.tip[1], 1.f, c);
    }
}

struct HoverTipVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    float width = 0.f;
    float height = 0.f;
    bool vertical = false;
    float opacity = 1.f;
};

Size measureHoverTip(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const HoverTipVisual*>(raw);
    return { v.width, v.height };
}

void drawHoverTip(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const HoverTipVisual*>(raw);
    const float op = std::clamp(v.opacity, 0.f, 1.f);
    if (op <= 0.01f || v.text.empty()) return;
    const float r = Tok::number(Tk::kTooltipRadius);
    const Color bg = Tok::color(Tk::kTooltipBg).withAlpha(op);
    c.drawShadow(v.bounds, r, 4.f, 0.f, 1.5f,
                 Color(0xFF000000u).withAlpha((Theme::current().dark() ? 0.20f : 0.08f) * op));
    c.fillRoundRect(v.bounds, r, bg);
    if (v.vertical) {
        const float ay = v.bounds.y + v.bounds.h * 0.5f;
        Path arrow;
        arrow.moveTo(v.bounds.x + 0.5f, ay - 3.5f)
            .lineTo(v.bounds.x - 3.5f, ay)
            .lineTo(v.bounds.x + 0.5f, ay + 3.5f)
            .close();
        c.fillPath(arrow, bg);
    } else {
        const float ax = v.bounds.x + v.bounds.w * 0.5f;
        Path arrow;
        arrow.moveTo(ax - 3.5f, v.bounds.bottom() - 0.5f)
            .lineTo(ax, v.bounds.bottom() + 3.5f)
            .lineTo(ax + 3.5f, v.bounds.bottom() - 0.5f)
            .close();
        c.fillPath(arrow, bg);
    }
    paintText(c, v.text, v.font, v.bounds, Tok::color(Tk::kTooltipText).withAlpha(op), Align::Center, false, true);
}

}  // namespace

void Slider(const SliderProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    auto v = std::make_shared<SliderVisual>();
    v->min = props.min;
    v->max = props.max;
    v->step = props.step;
    v->range = props.range;
    v->restrictToMarks = props.restrictToMarks;
    v->value = std::min(std::max(props.value, props.min), props.max);
    v->valueEnd = props.range ? std::min(std::max(props.valueEnd, v->value), props.max) : v->value;
    v->disabled = disabled;
    v->trackHeight = effSize == ControlSize::Lg ? Tok::number(Tk::kSliderTrackHeight) + 2.f
                   : effSize == ControlSize::Sm ? Tok::number(Tk::kSliderTrackHeight) - 1.f
                                                : Tok::number(Tk::kSliderTrackHeight);
    v->thumbSize = effSize == ControlSize::Lg ? Tok::number(Tk::kSliderThumbSize) + 2.f
                 : effSize == ControlSize::Sm ? Tok::number(Tk::kSliderThumbSize) - 2.f
                                              : Tok::number(Tk::kSliderThumbSize);
    v->vertical = props.vertical;
    v->showStops = props.showStops;
    v->tooltip = props.tooltip;

    v->markFont = Tok::font(Tk::kFontBase);
    v->markFont.size = Tok::number(Tk::kFontSizeXs);
    v->markFont.lineHeight = Tok::number(Tk::kFontLineHeightSm);
    if (props.marks) {
        v->marks = *props.marks;
        float labelW = 0.f;
        float labelH = 0.f;
        for (const SliderMark& mark : v->marks) {
            if (mark.label.empty()) continue;
            const Size text = measureText(mark.label, v->markFont, kInfinity, false);
            labelW = std::max(labelW, text.w);
            labelH = std::max(labelH, text.h);
        }
        v->markLabelW = labelW;
        v->markExtent = labelW > 0.f ? (props.vertical ? labelW : labelH) + Tok::number(Tk::kSpaceXs) : 0.f;
    }

    v->tipFont = Tok::font(Tk::kFontBase);
    v->tipFont.size = Tok::number(Tk::kFontSizeSm);
    v->tipFont.lineHeight = Tok::number(Tk::kFontLineHeightSm);
    v->tipFont.tabularNums = true;
    if (props.tooltip != SliderTooltip::None) {
        auto format = [&props](float value) {
            return props.formatTooltip ? props.formatTooltip(value) : formatValue(value);
        };
        v->tip[0].text = format(v->value);
        if (v->range) v->tip[1].text = format(v->valueEnd);
        const float padX = Tok::number(Tk::kTooltipPadding);
        float maxTipW = 0.f;
        for (TipLine& line : v->tip) {
            if (line.text.empty()) continue;
            line.w = measureText(line.text, v->tipFont, kInfinity, false).w + padX * 2.f;
            maxTipW = std::max(maxTipW, line.w);
        }
        v->tipHeight = v->tipFont.lineHeight + padX * 2.f;
        // 仅 Always 模式在节点内静态占位（竖排按最大气泡宽留右栏，横排按气泡高留顶栏）；Hover 模式走浮层
        if (props.tooltip == SliderTooltip::Always) {
            const float reserve = props.vertical ? maxTipW : v->tipHeight;
            v->tipExtent = reserve > 0.f ? (reserve + Tok::number(Tk::kSpaceXs)) : 0.f;
        } else {
            v->tipExtent = 0.f;
        }
    }

    auto drag = UseState<int>(-1);
    auto hoverEnd = UseState<int>(-1);
    auto focusedState = UseState<bool>(false);
    auto focusThumb = UseState<int>(0);
    auto lastBounds = UseState<Rect>(Rect{});
    if (disabled) {
        if (drag.peek() >= 0) drag.mutate() = -1;
        if (hoverEnd.peek() >= 0) hoverEnd.mutate() = -1;
        if (focusedState.peek()) focusedState.mutate() = false;
    }
    // 将 UseAnimatedFloat 置于条件分支之前，确保动态切换 showInput / vertical / range 时 Hook 槽位序恒定
    const bool showHoverTip =
        !disabled && props.tooltip == SliderTooltip::Hover &&
        (drag.get() >= 0 || hoverEnd.get() >= 0 || focusedState.get());
    const float tipOp = UseAnimatedFloat(showHoverTip ? 1.f : 0.f, 120);
    v->activeThumb = drag.get();
    v->hoverThumb = hoverEnd.get();
    v->focusThumb = props.range ? focusThumb.get() : 0;

    std::function<void(float, float)> onChange = props.onChange;
    std::function<void(float, float)> onChangeEnd = props.onChangeEnd;
    const SliderVisual geom = *v;

    auto emitChange = [onChange, geom](float a, float b, bool commitEnd) {
        if (geom.range) {
            if (onChange && (a != geom.value || b != geom.valueEnd)) onChange(a, b);
            (void)commitEnd;
        } else {
            // 单值模式严格保证两参均为最新值
            if (onChange && a != geom.value) onChange(a, a);
        }
    };

    EventFn handler = [onChange, onChangeEnd, emitChange, geom, drag, hoverEnd, focusedState,
                       focusThumb, lastBounds](Event& e) -> bool {
        if (e.bounds.w > 0.f && e.bounds.h > 0.f) lastBounds.mutate() = e.bounds;
        const Track t = trackOf(geom, e.bounds);
        auto nearestThumb = [&](Point p, float targetVal) -> int {
            if (!geom.range) return 0;
            if (std::fabs(geom.valueEnd - geom.value) <= 1e-5f) {
                return targetVal > geom.value ? 1 : 0;
            }
            const Point head = axisPoint(t, ratioOf(geom, geom.valueEnd));
            const Point tail = axisPoint(t, ratioOf(geom, geom.value));
            const float toEnd = (head.x - p.x) * (head.x - p.x) + (head.y - p.y) * (head.y - p.y);
            const float toStart = (tail.x - p.x) * (tail.x - p.x) + (tail.y - p.y) * (tail.y - p.y);
            return toEnd < toStart ? 1 : 0;
        };

        if (e.type == EventType::PointerDown) {
            if (e.button != 0) return false;
            float target = valueAtPos(geom, t, e.windowPos);
            // 点击刻度文字时优先跳转到对应刻度
            if (!geom.marks.empty()) {
                const Rect area = trackArea(geom, e.bounds);
                for (const SliderMark& mk : geom.marks) {
                    if (!mk.label.empty() && markLabelBox(geom, t, area, mk).contains(e.windowPos)) {
                        target = std::clamp(mk.value, geom.min, geom.max);
                        break;
                    }
                }
            }
            const int which = nearestThumb(e.windowPos, target);
            drag.set(which);
            if (geom.range) focusThumb.set(which);
            if (which == 1) emitChange(geom.value, std::max(target, geom.value), false);
            else emitChange(geom.range ? std::min(target, geom.valueEnd) : target, geom.valueEnd, false);
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerMove) {
            const int which = drag.peek();
            if (which < 0) {
                const float hoverVal = valueAtPos(geom, t, e.windowPos);
                const int near = geom.range ? nearestThumb(e.windowPos, hoverVal) : 0;
                if (hoverEnd.peek() != near) hoverEnd.set(near);
                return false;
            }
            const float target = valueAtPos(geom, t, e.windowPos);
            if (which == 1) emitChange(geom.value, std::max(target, geom.value), false);
            else emitChange(geom.range ? std::min(target, geom.valueEnd) : target, geom.valueEnd, false);
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerLeave) {
            if (hoverEnd.peek() != -1) hoverEnd.set(-1);
            return false;
        }
        if (e.type == EventType::PointerUp) {
            if (drag.peek() < 0) return false;
            drag.set(-1);
            if (onChangeEnd) {
                if (geom.range) onChangeEnd(geom.value, geom.valueEnd);
                else onChangeEnd(geom.value, geom.value);
            }
            e.stop();
            return true;
        }
        if (e.type == EventType::FocusIn) {
            focusedState.set(true);
            return false;
        }
        if (e.type == EventType::FocusOut) {
            focusedState.set(false);
            return false;
        }
        if (e.type != EventType::KeyDown) return false;

        // 范围模式下 Space / Enter 切换当前焦点控制端（起点滑块 / 终点滑块）
        if (geom.range && (e.vk == Key::kSpace || e.vk == Key::kEnter)) {
            focusThumb.set(focusThumb.peek() == 0 ? 1 : 0);
            e.stop();
            return true;
        }

        int stepDir = 0;
        bool jumpEdge = false;
        bool jumpMin = false;
        float mult = 1.f;
        switch (e.vk) {
            case Key::kRight:
            case Key::kUp: stepDir = 1; break;
            case Key::kLeft:
            case Key::kDown: stepDir = -1; break;
            case Key::kPageUp: stepDir = 1; mult = 4.f; break;
            case Key::kPageDown: stepDir = -1; mult = 4.f; break;
            case Key::kHome: jumpEdge = true; jumpMin = true; break;
            case Key::kEnd: jumpEdge = true; jumpMin = false; break;
            default: return false;
        }

        const float unit = geom.step > 0.f ? geom.step : std::max(1e-4f, (geom.max - geom.min) * 0.01f);
        const int activeEnd = geom.range ? focusThumb.peek() : 0;
        const float curVal = activeEnd == 1 ? geom.valueEnd : geom.value;
        float next = curVal;
        if (geom.restrictToMarks && !geom.marks.empty()) {
            std::vector<float> sorted;
            sorted.reserve(geom.marks.size());
            for (const auto& mk : geom.marks) sorted.push_back(std::clamp(mk.value, geom.min, geom.max));
            std::sort(sorted.begin(), sorted.end());
            sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
            if (!sorted.empty()) {
                if (jumpEdge) {
                    next = jumpMin ? sorted.front() : sorted.back();
                } else {
                    size_t curIdx = 0;
                    for (size_t i = 0; i < sorted.size(); ++i) {
                        if (std::fabs(sorted[i] - curVal) < std::fabs(sorted[curIdx] - curVal)) curIdx = i;
                    }
                    const int dst = std::clamp(static_cast<int>(curIdx) + stepDir, 0, static_cast<int>(sorted.size()) - 1);
                    next = sorted[static_cast<size_t>(dst)];
                }
            }
        } else {
            if (jumpEdge) {
                next = jumpMin ? (activeEnd == 1 ? geom.value : geom.min) : (geom.range && activeEnd == 0 ? geom.valueEnd : geom.max);
            } else {
                next = snapValue(geom, curVal + static_cast<float>(stepDir) * unit * mult);
            }
        }

        if (activeEnd == 1) {
            next = std::max(next, geom.value);
            if (next != geom.valueEnd) {
                if (onChange) onChange(geom.value, next);
                if (onChangeEnd) onChangeEnd(geom.value, next);
            }
        } else {
            if (geom.range) next = std::min(next, geom.valueEnd);
            if (next != geom.value) {
                const float b = geom.range ? geom.valueEnd : next;
                if (onChange) onChange(next, b);
                if (onChangeEnd) onChangeEnd(next, b);
            }
        }
        e.stop();
        return true;
    };

    const bool activeEnd = props.range && focusThumb.get() == 1;
    const float semVal = activeEnd ? v->valueEnd : v->value;
    Semantics sem;
    sem.role = Role::Slider;
    sem.value = props.formatTooltip ? props.formatTooltip(semVal) : formatValue(semVal);
    if (props.range) sem.hint = L"按 Space 切换起止滑块";
    sem.disabled = disabled;
    sem.focusable = !disabled;
    sem.hasRange = true;
    sem.valueNow = static_cast<double>(semVal);
    sem.valueMin = static_cast<double>(activeEnd ? v->value : v->min);
    sem.valueMax = static_cast<double>(props.range && !activeEnd ? v->valueEnd : v->max);
    sem.valueStep = static_cast<double>(v->step > 0.f ? v->step : 1.f);
    if (!disabled && onChange) {
        sem.setRangeValue = [onChange, onChangeEnd, geom, activeEnd](double val) {
            if (activeEnd) {
                const float snapped = snapWithin(geom.value, geom.max, geom.step, static_cast<float>(val));
                if (snapped != geom.valueEnd) {
                    onChange(geom.value, snapped);
                    if (onChangeEnd) onChangeEnd(geom.value, snapped);
                }
            } else {
                const float snapped = snapWithin(geom.min, geom.range ? geom.valueEnd : geom.max, geom.step,
                                                 static_cast<float>(val));
                if (snapped != geom.value) {
                    const float b = geom.range ? geom.valueEnd : snapped;
                    onChange(snapped, b);
                    if (onChangeEnd) onChangeEnd(snapped, b);
                }
            }
        };
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Slider;
    spec.visual = v;
    spec.measure = measureSlider;
    spec.draw = drawSlider;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = !disabled;
    spec.customFocusRing = true;  // 滑块拇指已自绘圆形焦点光晕，外沿不再叠加矩形焦环
    spec.hitSlop = Tok::number(Tk::kSpaceXs);
    spec.onEvent = disabledGuard(disabled, std::move(handler));
    spec.semantics = &sem;

    NodeRef sliderNode{};
    if (!props.showInput || props.vertical || props.range) {
        applyCursor(m, disabled);
        sliderNode = Emit(spec, m);
    } else {
        if ((m.set & kModGap) == 0) m.gapSize(Tok::number(Tk::kSpaceSm));
        Modifier track = Modifier{}.growWeight(1.f);
        applyCursor(track, disabled);
        Row(std::move(m).alignItems(Align::Center), [&] {
            sliderNode = Emit(spec, track);
            InputNumberProps inp;
            inp.value = geom.value;
            inp.min = geom.min;
            inp.max = geom.max;
            inp.step = geom.step > 0.f ? geom.step : 1.f;
            inp.controls = props.showInputControls;
            inp.controlsPosition = ControlsPosition::Both;
            inp.disabled = disabled;
            inp.size = ControlSize::Sm;
            inp.valueOnClear = geom.min;
            inp.onChange = [onChange, onChangeEnd, geom](float next) {
                const float snapped = geom.restrictToMarks && !geom.marks.empty()
                                          ? snapToMarks(geom.marks, geom.min, geom.max, next)
                                          : snapWithin(geom.min, geom.max, geom.step, next);
                if (onChange) onChange(snapped, snapped);
                if (onChangeEnd) onChangeEnd(snapped, snapped);
            };
            Key(0x534C494Eull, [&] {
                InputNumber(inp, Modifier{}.fixedWidth(props.showInputControls ? kInputWidth : kInputCompactWidth));
            });
        });
    }

    // Hover 浮层值提示：用 sliderNode 锚点 + 最近事件记录尺寸，避免 compose 期读错帧节点坐标
    if (props.tooltip == SliderTooltip::Hover && tipOp > 0.01f && sliderNode.valid()) {
        Rect sb = lastBounds.get();
        if (sb.w <= 0.f || sb.h <= 0.f) nodeRect(sliderNode, &sb);
        if (sb.w > 0.f && sb.h > 0.f) {
            const Track t = trackOf(*v, sb);
            const int tipIdx = v->range
                                   ? (v->activeThumb >= 0 ? v->activeThumb
                                                          : (v->hoverThumb >= 0 ? v->hoverThumb : v->focusThumb))
                                   : 0;
            const TipLine& line = v->tip[tipIdx];
            if (!line.text.empty()) {
                const float ratio = ratioOf(*v, tipIdx == 1 ? v->valueEnd : v->value);
                const Point tp = axisPoint(t, ratio);
                const float tipW = std::max(28.f, line.w);
                const float tipH = v->tipHeight;

                auto tv = std::make_shared<HoverTipVisual>();
                tv->text = line.text;
                tv->font = v->tipFont;
                tv->width = tipW;
                tv->height = tipH;
                tv->vertical = v->vertical;
                tv->opacity = tipOp;

                EmitSpec ts;
                ts.kind = ComponentKind::Tooltip;
                ts.visual = tv;
                ts.measure = measureHoverTip;
                ts.draw = drawHoverTip;
                ts.hitTestable = false;

                OverlaySpec os;
                os.z = static_cast<int32_t>(Tok::number(Tk::kZTooltip));
                os.anchor = sliderNode.p;
                os.dismissOnOutsideClick = false;
                os.margin = 0.f;
                if (v->vertical) {
                    os.placement = Placement::RightStart;
                    os.offset = Point{ (tp.x - sb.right()) + v->thumbSize * 0.5f + 8.f,
                                       (tp.y - sb.y) - tipH * 0.5f };
                } else {
                    os.placement = Placement::AboveStart;
                    os.offset = Point{ (tp.x - sb.x) - tipW * 0.5f,
                                       (tp.y - sb.y) - v->thumbSize * 0.5f - 8.f };
                }
                EmitOverlay(os, ts, Modifier{}, {});
            }
        }
    }
}

}  // namespace el::ui
