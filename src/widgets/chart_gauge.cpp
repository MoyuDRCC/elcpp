// 仪表盘实现（ECharts 全能力对齐版）：
// 支持自定义起止角度（270° 经典表盘 / 180° 半圆速度表）、分段阈值色带、圆头进度弧、
// 主副刻度与数字、单指针或多指针独立解析物理弹簧摆动与等宽数字平滑滚数。
#include "chart_core.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

using namespace chart_detail;

struct GaugeRuntime : ChartRuntimeBase {
    GaugeChartProps props;
    SpringState valueSpring;
    bool springInitialized = false;
    std::vector<SpringState> multiSprings;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    ChartChrome cachedChrome;

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixDouble(props.min);
        h.mixDouble(props.max);
        h.mixFloat(props.startAngleDeg);
        h.mixFloat(props.endAngleDeg);
        h.mixInt(static_cast<int64_t>(props.pointers.size()));
        return h.h;
    }

    void syncData() {
        const double span = std::max(1e-9, props.max - props.min);
        const float targetRatio = static_cast<float>(std::clamp((props.value - props.min) / span, 0.0, 1.0));
        if (!springInitialized) {
            springInitialized = true;
            valueSpring.snap(props.animation.enabled ? 0.f : targetRatio);
        }
        if (multiSprings.size() != props.pointers.size()) {
            const size_t oldN = multiSprings.size();
            multiSprings.resize(props.pointers.size());
            for (size_t i = oldN; i < props.pointers.size(); ++i) {
                const float r = static_cast<float>(std::clamp((props.pointers[i].value - props.min) / span, 0.0, 1.0));
                multiSprings[i].snap(props.animation.enabled ? 0.f : r);
            }
        }
        lastDataHash = computeHash();
    }

    void ensureLayout(const Rect& bounds, const ChartTheme& theme) {
        if (cachedBounds == bounds && cachedLayoutHash == lastDataHash && cachedDark == theme.dark) return;
        cachedBounds = bounds;
        cachedLayoutHash = lastDataHash;
        cachedDark = theme.dark;
        ChartLegend noLeg{ .show = false };
        cachedChrome = layoutChartChrome(bounds, props.title, noLeg, {}, theme, 0, false);
    }

    Color activeColor(float ratio) const {
        if (props.color.a() != 0) return props.color;
        if (!props.ranges.empty()) {
            for (const auto& rg : props.ranges) {
                if (ratio <= rg.upToRatio + 1e-4f) return rg.color;
            }
            return props.ranges.back().color;
        }
        return Tok::color(Tk::kColorPrimary);
    }
};

struct GaugeChartVisual : VisualBase {
    std::shared_ptr<GaugeRuntime> rt;
};

Size measureGaugeChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 320.f, 260.f);
}

void drawGaugeChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const GaugeChartVisual*>(raw);
    GaugeRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, {}, -1, theme);

    const double span = std::max(1e-9, rt.props.max - rt.props.min);
    const SpringSpec spec = SpringSpec::fromResponse(0.46f, 0.82f, 0.0005f, 0.002f);
    bool animating = false;

    const bool multiMode = !rt.props.pointers.empty();
    float primaryRatio = 0.f;
    if (!multiMode) {
        const float targetRatio = static_cast<float>(std::clamp((rt.props.value - rt.props.min) / span, 0.0, 1.0));
        if (rt.props.animation.enabled) animating |= rt.valueSpring.step(targetRatio, spec, dt);
        else rt.valueSpring.snap(targetRatio);
        primaryRatio = std::clamp(rt.valueSpring.value, 0.f, 1.f);
    } else {
        for (size_t i = 0; i < rt.props.pointers.size() && i < rt.multiSprings.size(); ++i) {
            const float tr = static_cast<float>(std::clamp((rt.props.pointers[i].value - rt.props.min) / span, 0.0, 1.0));
            if (rt.props.animation.enabled) animating |= rt.multiSprings[i].step(tr, spec, dt);
            else rt.multiSprings[i].snap(tr);
        }
        primaryRatio = std::clamp(rt.multiSprings[0].value, 0.f, 1.f);
    }

    const Rect& area = rt.cachedChrome.contentRect;
    const float startDeg = rt.props.startAngleDeg;
    const float totalSweep = rt.props.endAngleDeg - rt.props.startAngleDeg;
    const bool isSemi = (std::fabs(totalSweep) <= 195.f);

    const float radius = isSemi
                             ? std::max(30.f, std::min(area.w * 0.45f, area.h * 0.72f))
                             : std::max(28.f, std::min(area.w, area.h) * 0.46f);
    const float cx = area.x + area.w * 0.5f;
    const float cy = isSemi ? (area.bottom() - std::max(24.f, area.h * 0.16f))
                            : (area.y + area.h * 0.54f);

    const float arcW = std::clamp(rt.props.arcWidth * (radius / 110.f), 6.f, 22.f);
    const float trackR = radius - arcW * 0.5f;
    const Color accent = rt.activeColor(primaryRatio);

    // 1. 底轨或分段色带
    if (!rt.props.ranges.empty()) {
        float prevR = 0.f;
        for (const auto& rg : rt.props.ranges) {
            const float endR = std::clamp(rg.upToRatio, prevR, 1.f);
            if (endR > prevR + 0.001f) {
                Path seg;
                addArc(seg, cx, cy, trackR, startDeg + totalSweep * prevR, totalSweep * (endR - prevR), true);
                canvas.strokePath(seg, rg.color.withAlpha(rt.props.showProgress ? 0.25f : 0.88f), arcW);
            }
            prevR = endR;
        }
    } else {
        Path track;
        addArc(track, cx, cy, trackR, startDeg, totalSweep, true);
        canvas.strokePath(track, theme.barTrack, arcW);
    }

    // 2. 活跃进度圆弧（单指针单弧，多指针同心分层弧）
    if (rt.props.showProgress) {
        if (!multiMode) {
            if (primaryRatio > 0.002f) {
                Path prog;
                addArc(prog, cx, cy, trackR, startDeg, totalSweep * primaryRatio, true);
                canvas.strokePath(prog, accent, arcW);
            }
        } else {
            const float layerW = std::max(4.f, arcW * 0.52f);
            for (size_t i = 0; i < rt.props.pointers.size() && i < rt.multiSprings.size(); ++i) {
                const float rFrac = std::clamp(rt.multiSprings[i].value, 0.f, 1.f);
                if (rFrac <= 0.002f) continue;
                const Color pCol = resolveSeriesColor(i, rt.props.pointers[i].color, {}, theme.dark);
                const float lr = trackR - static_cast<float>(i) * (layerW + 3.f);
                if (lr < 16.f) break;
                Path prog;
                addArc(prog, cx, cy, lr, startDeg, totalSweep * rFrac, true);
                canvas.strokePath(prog, pCol, layerW);
            }
        }
    }

    // 3. 主副刻度线与刻度数字
    if (rt.props.showTicks && radius >= 54.f) {
        const int splits = std::clamp(rt.props.splitNumber, 2, 12);
        const int minors = std::clamp(rt.props.minorTicks, 0, 10);
        const int totalSteps = splits * std::max(1, minors);
        const float tickOuter = trackR - arcW * 0.5f - (multiMode ? 12.f : 4.f);

        for (int i = 0; i <= totalSteps; ++i) {
            const float rFrac = static_cast<float>(i) / static_cast<float>(totalSteps);
            const bool isMajor = (minors == 0) || (i % minors == 0);
            const float angRad = (startDeg + totalSweep * rFrac) * kDegToRad;
            const float ca = std::cos(angRad), sa = std::sin(angRad);
            const float len = isMajor ? 8.f : 4.f;
            canvas.drawLine({ cx + tickOuter * ca, cy + tickOuter * sa },
                            { cx + (tickOuter - len) * ca, cy + (tickOuter - len) * sa },
                            isMajor ? theme.textSecondary : theme.axisLine, isMajor ? 1.5f : 1.f);
            if (isMajor && radius >= 72.f) {
                const double tv = rt.props.min + span * static_cast<double>(rFrac);
                const float lblR = tickOuter - 18.f;
                drawAlignedText(canvas, formatNumber(tv, 0), theme.fontAxis,
                                { cx + lblR * ca, cy + lblR * sa }, Align::Center, Align::Center, theme.textMuted);
            }
        }
    }

    // 4. 单/多锥形指针
    if (rt.props.showPointer) {
        auto drawNeedle = [&](float rFrac, Color col, float lenScale, float wScale) {
            const float ptrDeg = startDeg + totalSweep * rFrac;
            const float ptrLen = (trackR - arcW * 0.5f - (rt.props.showTicks ? 14.f : 8.f)) * lenScale;
            const float tailLen = std::min(16.f, radius * 0.15f);
            const float halfW = std::clamp(radius * 0.040f * wScale, 2.2f, 5.f);
            canvas.pushTransform(Mat3x2::rotateAbout(ptrDeg, { cx, cy }));
            Path needle;
            needle.moveTo(cx + ptrLen, cy)
                .lineTo(cx, cy - halfW)
                .lineTo(cx - tailLen, cy)
                .lineTo(cx, cy + halfW)
                .close();
            canvas.fillPath(needle, col);
            canvas.popTransform();
        };

        if (!multiMode) {
            drawNeedle(primaryRatio, accent, 1.f, 1.f);
        } else {
            for (size_t i = 0; i < rt.props.pointers.size() && i < rt.multiSprings.size(); ++i) {
                const float rFrac = std::clamp(rt.multiSprings[i].value, 0.f, 1.f);
                const Color pCol = resolveSeriesColor(i, rt.props.pointers[i].color, {}, theme.dark);
                drawNeedle(rFrac, pCol, 1.f - static_cast<float>(i) * 0.14f, 1.f - static_cast<float>(i) * 0.12f);
            }
        }

        const float hubR = std::clamp(radius * 0.065f, 4.5f, 8.f);
        canvas.fillEllipse(Rect{ cx - hubR, cy - hubR, hubR * 2.f, hubR * 2.f }, multiMode ? theme.textPrimary : accent);
        const float innerHub = hubR * 0.45f;
        canvas.fillEllipse(Rect{ cx - innerHub, cy - innerHub, innerHub * 2.f, innerHub * 2.f }, theme.cardBg);
    }

    // 5. 中心读数与标签（多指针时横排展示各指标）
    if (!multiMode) {
        const double dispVal = rt.props.min + span * static_cast<double>(primaryRatio);
        const bool targetIsInt = std::fabs(rt.props.value - std::round(rt.props.value)) < 1e-4;
        const std::wstring numStr = rt.props.valueFormatter
                                        ? rt.props.valueFormatter(dispVal)
                                        : ((targetIsInt ? formatNumber(std::round(dispVal), 0)
                                                        : formatNumber(dispVal, 1)) + rt.props.unit);
        FontSpec valFont = theme.fontTitle;
        valFont.size = std::clamp(radius * 0.24f, 15.f, 28.f);
        valFont.weight = 700;
        valFont.tabularNums = true;

        const float valueY = isSemi ? (rt.props.showPointer ? cy + 16.f : cy - radius * 0.25f)
                                    : (rt.props.showPointer ? (cy + radius * 0.44f) : (cy - 4.f));
        drawAlignedText(canvas, numStr, valFont, { cx, valueY }, Align::Center, Align::Center, theme.textPrimary);
        if (!rt.props.label.empty()) {
            drawAlignedText(canvas, rt.props.label, theme.fontSub, { cx, valueY + valFont.size * 0.72f + 4.f },
                            Align::Center, Align::Center, theme.textSecondary);
        }
    } else {
        const size_t pc = rt.props.pointers.size();
        const float rowY = isSemi ? (cy + 14.f) : (cy + radius * 0.56f);
        const float itemW = std::min(96.f, area.w / static_cast<float>(std::max<size_t>(1, pc)));
        const float startX = cx - itemW * static_cast<float>(pc - 1) * 0.5f;
        for (size_t i = 0; i < pc && i < rt.multiSprings.size(); ++i) {
            const float x = startX + static_cast<float>(i) * itemW;
            const Color pCol = resolveSeriesColor(i, rt.props.pointers[i].color, {}, theme.dark);
            const double dv = rt.props.min + span * static_cast<double>(std::clamp(rt.multiSprings[i].value, 0.f, 1.f));
            const std::wstring vStr = formatNumber(std::round(dv), 0) + rt.props.unit;
            FontSpec vf = theme.fontTitle;
            vf.size = 14.f;
            vf.tabularNums = true;
            drawAlignedText(canvas, vStr, vf, { x, rowY }, Align::Center, Align::Center, pCol);
            if (!rt.props.pointers[i].name.empty()) {
                drawAlignedText(canvas, rt.props.pointers[i].name, theme.fontAxis, { x, rowY + 16.f },
                                Align::Center, Align::Center, theme.textSecondary);
            }
        }
    }

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void GaugeChart(const GaugeChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<GaugeRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<GaugeRuntime>();
    std::shared_ptr<GaugeRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData();

    auto visual = std::make_shared<GaugeChartVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureGaugeChart;
    spec.draw = drawGaugeChart;
    spec.hitTestable = false;

    Emit(spec, m);
}

}  // namespace el::ui
