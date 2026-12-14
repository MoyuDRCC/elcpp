// 散点图 / 气泡图实现（ECharts 全能力对齐版）：
// 支持双数值/对数/时间/反转轴、多形状 Symbol、气泡半径映射、VisualPiece 分段着色、
// MarkLine/MarkPoint/MarkArea、DataZoom 滚轮缩放与缩略滑块、阻尼十字准星与 Tooltip。
#include "chart_core.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

using namespace chart_detail;

struct ScatterPointSnap {
    double x = 0.0;
    double y = 0.0;
    float radius = 5.f;
    float alpha = 1.f;
};

struct ScatterSnapshot {
    double xMin = 0.0, xMax = 100.0;
    double yMin = 0.0, yMax = 100.0;
    std::vector<std::vector<ScatterPointSnap>> pts;
};

struct ScatterRuntime : ChartRuntimeBase {
    ScatterChartProps props;
    NiceScale fullXScale;
    NiceScale xScale;
    NiceScale yScale;
    ScatterSnapshot fromSnap;
    ScatterSnapshot toSnap;
    ScatterSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredSeries = -1;
    int hoveredPoint = -1;
    DampedValue crossX;
    DampedValue crossY;
    DampedValue crossAlpha;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    int cachedLegendPage = -1;
    float cachedZoomS = -1.f;
    float cachedZoomE = -1.f;
    ChartChrome cachedChrome;
    CartesianFrame cachedFrame;
    std::vector<LegendItemDesc> cachedLegend;

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.legend.scrollable);
        h.mixInt(static_cast<int>(props.legend.position));
        h.mixInt(static_cast<int>(props.xAxis.type));
        h.mixBool(props.xAxis.inverse);
        h.mixInt(static_cast<int>(props.yAxis.type));
        h.mixBool(props.yAxis.inverse);
        h.mixDouble(props.xAxis.min);
        h.mixDouble(props.xAxis.max);
        h.mixDouble(props.yAxis.min);
        h.mixDouble(props.yAxis.max);
        h.mixBool(props.dataZoom.enabled);
        h.mixBool(props.dataZoom.slider);
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            const auto& ser = props.series[s];
            h.mixString(ser.name);
            h.mixBool(isHidden(s));
            h.mixBool(ser.bubble);
            h.mixInt(static_cast<int>(ser.symbol));
            h.mixFloat(ser.minRadius);
            h.mixFloat(ser.maxRadius);
            h.mixColor(ser.color);
            h.mixInt(static_cast<int64_t>(ser.points.size()));
            for (const auto& pt : ser.points) {
                h.mixDouble(pt.x);
                h.mixDouble(pt.y);
                h.mixDouble(pt.size);
            }
        }
        h.mixPalette(props.palette);
        h.mixVisualPieces(props.visualPieces);
        h.mixMarks(props.markLines, props.markPoints, props.markAreas);
        return h.h;
    }

    ScatterSnapshot buildTargetSnapshot(NiceScale& outX, NiceScale& outY) {
        ScatterSnapshot snap;
        const size_t sc = props.series.size();
        snap.pts.resize(sc);

        double xLo = std::numeric_limits<double>::infinity();
        double xHi = -std::numeric_limits<double>::infinity();
        double yLo = std::numeric_limits<double>::infinity();
        double yHi = -std::numeric_limits<double>::infinity();
        double sLo = std::numeric_limits<double>::infinity();
        double sHi = -std::numeric_limits<double>::infinity();

        for (size_t s = 0; s < sc; ++s) {
            if (isHidden(s)) continue;
            for (const auto& pt : props.series[s].points) {
                if (!std::isfinite(pt.x) || !std::isfinite(pt.y)) continue;
                xLo = std::min(xLo, pt.x);
                xHi = std::max(xHi, pt.x);
                yLo = std::min(yLo, pt.y);
                yHi = std::max(yHi, pt.y);
                if (std::isfinite(pt.size)) {
                    sLo = std::min(sLo, pt.size);
                    sHi = std::max(sHi, pt.size);
                }
            }
        }

        const bool hasValid = std::isfinite(xLo) && std::isfinite(xHi);
        fullXScale = computeAxisScale(hasValid ? xLo : 0.0, hasValid ? xHi : 100.0, props.xAxis, false);
        zoom.syncInit(props.dataZoom);
        if (props.dataZoom.enabled && props.xAxis.type != ChartAxisType::Log) {
            const double span = fullXScale.max - fullXScale.min;
            ChartAxis zoomedX = props.xAxis;
            zoomedX.min = fullXScale.min + span * (zoom.startPct / 100.0);
            zoomedX.max = fullXScale.min + span * (zoom.endPct / 100.0);
            outX = computeAxisScale(zoomedX.min, zoomedX.max, zoomedX, false);
        } else {
            outX = fullXScale;
        }
        outY = computeAxisScale(hasValid ? yLo : 0.0, hasValid ? yHi : 100.0, props.yAxis, false);
        snap.xMin = outX.min;
        snap.xMax = outX.max;
        snap.yMin = outY.min;
        snap.yMax = outY.max;

        const double sizeSpan = (std::isfinite(sLo) && std::isfinite(sHi) && sHi > sLo) ? (sHi - sLo) : 1.0;

        for (size_t s = 0; s < sc; ++s) {
            const auto& ser = props.series[s];
            const bool hid = isHidden(s);
            snap.pts[s].reserve(ser.points.size());
            for (const auto& pt : ser.points) {
                float r = ser.minRadius;
                if (ser.bubble && std::isfinite(pt.size)) {
                    const float ratio = static_cast<float>(std::clamp((pt.size - sLo) / sizeSpan, 0.0, 1.0));
                    r = anim::lerp(ser.minRadius, ser.maxRadius, std::sqrt(ratio));
                }
                snap.pts[s].push_back(ScatterPointSnap{ pt.x, pt.y, hid ? 0.f : r, hid ? 0.f : 1.f });
            }
        }
        return snap;
    }

    const ScatterSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        ScatterSnapshot& cur = curSnap;
        cur.xMin = fromSnap.xMin + (toSnap.xMin - fromSnap.xMin) * t;
        cur.xMax = fromSnap.xMax + (toSnap.xMax - fromSnap.xMax) * t;
        cur.yMin = fromSnap.yMin + (toSnap.yMin - fromSnap.yMin) * t;
        cur.yMax = fromSnap.yMax + (toSnap.yMax - fromSnap.yMax) * t;

        const size_t sc = toSnap.pts.size();
        cur.pts.resize(sc);
        for (size_t s = 0; s < sc; ++s) {
            const size_t n = toSnap.pts[s].size();
            cur.pts[s].resize(n);
            const bool hasSrc = s < fromSnap.pts.size() && !fromSnap.pts[s].empty();
            for (size_t i = 0; i < n; ++i) {
                const auto& d = toSnap.pts[s][i];
                const auto p0 = (hasSrc && i < fromSnap.pts[s].size())
                                    ? fromSnap.pts[s][i]
                                    : ScatterPointSnap{ d.x, d.y, 0.f, 0.f };
                cur.pts[s][i] = ScatterPointSnap{
                    p0.x + (d.x - p0.x) * t,
                    p0.y + (d.y - p0.y) * t,
                    anim::lerp(p0.radius, d.radius, t),
                    anim::lerp(p0.alpha, d.alpha, t),
                };
            }
        }
        return cur;
    }

    void syncData(double nowMs, bool instantZoom = false) {
        ensureHiddenSize(props.series.size());
        zoom.syncInit(props.dataZoom);
        const uint64_t h = computeHash();
        if (!mounted) {
            mounted = true;
            lastDataHash = h;
            toSnap = buildTargetSnapshot(xScale, yScale);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, Easing::EaseOutBack);
            }
            return;
        }
        if (instantZoom) {
            toSnap = buildTargetSnapshot(xScale, yScale);
            fromSnap = toSnap;
            updateClock.active = false;
            return;
        }
        if (h != lastDataHash) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot(xScale, yScale);
            if (props.animation.enabled) {
                updateClock.start(nowMs, props.animation.updateDurationMs, props.animation.easing);
            } else {
                fromSnap = toSnap;
                updateClock.active = false;
            }
        }
    }

    void ensureLayout(const Rect& bounds, const ChartTheme& theme) {
        if (cachedBounds == bounds && cachedLayoutHash == lastDataHash && cachedDark == theme.dark &&
            cachedLegendPage == legendPage && cachedZoomS == zoom.startPct && cachedZoomE == zoom.endPct) {
            return;
        }
        cachedBounds = bounds;
        cachedLayoutHash = lastDataHash;
        cachedDark = theme.dark;
        cachedLegendPage = legendPage;
        cachedZoomS = zoom.startPct;
        cachedZoomE = zoom.endPct;

        cachedLegend.clear();
        cachedLegend.reserve(props.series.size());
        for (size_t i = 0; i < props.series.size(); ++i) {
            cachedLegend.push_back(LegendItemDesc{
                props.series[i].name.empty() ? (L"系列 " + std::to_wstring(i + 1)) : props.series[i].name,
                resolveSeriesColor(i, props.series[i].color, props.palette, theme.dark),
                isHidden(i),
                false,
                props.series[i].symbol,
            });
        }
        const bool showSlider = props.dataZoom.enabled && props.dataZoom.slider;
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme,
                                         legendPage, showSlider);
        legendPage = cachedChrome.legendPage;
        cachedFrame = layoutCartesian(cachedChrome.contentRect, props.xAxis, props.yAxis, nullptr,
                                      {}, &xScale, yScale, nullptr, false, theme);
    }
};

struct ScatterChartVisual : VisualBase {
    std::shared_ptr<ScatterRuntime> rt;
};

Size measureScatterChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 280.f);
}

void drawScatterChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const ScatterChartVisual*>(raw);
    ScatterRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    size_t totalPts = 0;
    for (const auto& s : rt.props.series) totalPts += s.points.size();
    if (totalPts == 0) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    bool animating = false;
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs, 200.f)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const ScatterSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& pr = rt.cachedFrame.plotRect;

    NiceScale animX = rt.xScale;
    animX.min = cur.xMin;
    animX.max = cur.xMax;
    drawCartesianGrid(canvas, rt.cachedFrame, rt.props.xAxis, rt.props.yAxis, nullptr,
                      {}, &animX, rt.yScale, nullptr, cur.yMin, cur.yMax, 0.0, 1.0, false, false, theme);

    auto mapPt = [&](double vx, double vy) -> Point {
        return {
            pr.x + scaleNormalize(vx, animX, cur.xMin, cur.xMax) * pr.w,
            pr.bottom() - scaleNormalize(vy, rt.yScale, cur.yMin, cur.yMax) * pr.h,
        };
    };
    auto mapMarkX = [&](double vx) -> float {
        return pr.x + scaleNormalize(vx, animX, cur.xMin, cur.xMax) * pr.w;
    };
    drawMarkAreas(canvas, pr, rt.props.markAreas, rt.yScale, cur.yMin, cur.yMax, mapMarkX, false, theme);

    int hitSer = -1, hitPt = -1;
    Point hitScreen{};
    float bestDist = 1e9f;
    if (rt.pointerInside && rt.hoveredLegend < 0 && rt.zoom.drag == DataZoomState::Drag::None &&
        pr.inset(-8.f).contains(rt.pointerWindow)) {
        for (size_t s = 0; s < cur.pts.size(); ++s) {
            if (rt.isHidden(s)) continue;
            for (size_t i = 0; i < cur.pts[s].size(); ++i) {
                const auto& p = cur.pts[s][i];
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || p.alpha < 0.1f) continue;
                const Point sp = mapPt(p.x, p.y);
                if (!pr.inset(-12.f).contains(sp)) continue;
                const float d = std::hypot(sp.x - rt.pointerWindow.x, sp.y - rt.pointerWindow.y);
                const float limit = std::max(16.f, p.radius + 10.f);
                if (d <= limit && d < bestDist) {
                    bestDist = d; hitSer = static_cast<int>(s); hitPt = static_cast<int>(i); hitScreen = sp;
                }
            }
        }
    }
    rt.hoveredSeries = hitSer;
    rt.hoveredPoint = hitPt;

    if (hitSer >= 0) {
        if (rt.crossAlpha.value < 0.05f) { rt.crossX.snap(hitScreen.x); rt.crossY.snap(hitScreen.y); }
        else { animating |= rt.crossX.step(hitScreen.x, 22.f, dt, 0.35f); animating |= rt.crossY.step(hitScreen.y, 22.f, dt, 0.35f); }
        animating |= rt.crossAlpha.step(1.f, 18.f, dt, 0.01f);
    } else {
        animating |= rt.crossAlpha.step(0.f, 16.f, dt, 0.01f);
    }

    if (rt.crossAlpha.value > 0.01f) {
        const Color c = theme.pointerLine.withAlpha(rt.crossAlpha.value * 0.65f);
        canvas.drawLineDashed({ rt.crossX.value, pr.y }, { rt.crossX.value, pr.bottom() }, c, 1.f, 3.f, 3.f);
        canvas.drawLineDashed({ pr.x, rt.crossY.value }, { pr.right(), rt.crossY.value }, c, 1.f, 3.f, 3.f);
    }

    canvas.pushClip(pr.inset(-12.f));
    for (size_t s = 0; s < cur.pts.size(); ++s) {
        const ScatterSeries& ser = rt.props.series[s];
        const Color seriesCol = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);
        const float dimMul = (hitSer >= 0 && static_cast<int>(s) != hitSer) ? 0.38f : 1.f;

        for (size_t i = 0; i < cur.pts[s].size(); ++i) {
            const auto& p = cur.pts[s][i];
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || p.alpha <= 0.01f) continue;

            const float delay = static_cast<float>(staggerDelayMs(static_cast<int>(i % 12), 14, 180));
            const float ep = rt.enterClock.progress(nowMs, delay);
            const bool isHov = (static_cast<int>(s) == hitSer && static_cast<int>(i) == hitPt);
            const float r = std::max(0.5f, p.radius * ep + (isHov ? 2.5f : 0.f));
            const Point sp = mapPt(p.x, p.y);
            if (!pr.inset(-24.f).contains(sp)) continue;

            const Color baseColor = resolveVisualColor(p.y, rt.props.visualPieces, seriesCol);
            const float fillAlpha = p.alpha * ser.opacity * (isHov ? 1.f : dimMul);
            if (isHov) {
                canvas.fillEllipse(Rect{ sp.x - r - 4.f, sp.y - r - 4.f, (r + 4.f) * 2.f, (r + 4.f) * 2.f },
                                   baseColor.withAlpha(0.24f));
            }
            if (ser.symbol == ChartSymbol::Circle) {
                if (isHov || ser.bubble) {
                    drawHollowDot(canvas, sp.x, sp.y, r, isHov ? 2.f : 1.2f,
                                  isHov ? theme.cardBg : baseColor.withAlpha(p.alpha * dimMul),
                                  baseColor.withAlpha(fillAlpha));
                } else {
                    canvas.fillEllipse(Rect{ sp.x - r, sp.y - r, r * 2.f, r * 2.f }, baseColor.withAlpha(fillAlpha));
                }
            } else {
                drawChartSymbol(canvas, ser.symbol, sp, r, baseColor.withAlpha(fillAlpha), theme.cardBg, isHov);
            }
        }
    }
    canvas.popClip();

    // MarkLine
    auto resolveScMark = [&](const ChartMarkLine& ml, bool* ok) -> double {
        *ok = false;
        if (ml.kind == ChartMarkKind::Value) { *ok = true; return ml.value; }
        double sum = 0.0, lo = std::numeric_limits<double>::infinity(), hi = -std::numeric_limits<double>::infinity();
        size_t cnt = 0;
        for (size_t s = 0; s < cur.pts.size(); ++s) {
            if (ml.seriesIndex >= 0 && static_cast<int>(s) != ml.seriesIndex) continue;
            if (rt.isHidden(s)) continue;
            for (const auto& p : cur.pts[s]) {
                const double v = ml.isXAxis ? p.x : p.y;
                if (!std::isfinite(v)) continue;
                sum += v; lo = std::min(lo, v); hi = std::max(hi, v); ++cnt;
            }
        }
        if (cnt == 0) return 0.0;
        *ok = true;
        if (ml.kind == ChartMarkKind::Average) return sum / static_cast<double>(cnt);
        return ml.kind == ChartMarkKind::Max ? hi : lo;
    };
    drawMarkLines(canvas, pr, rt.props.markLines, resolveScMark, rt.yScale, cur.yMin, cur.yMax, mapMarkX, false, theme);

    if (!rt.cachedChrome.dataZoomRect.empty()) {
        rt.zoom.drawSlider(canvas, rt.cachedChrome.dataZoomRect, {}, theme);
    }

    TooltipContent tip;
    if (rt.props.tooltip.show && hitSer >= 0 && hitPt >= 0) {
        const auto& ser = rt.props.series[static_cast<size_t>(hitSer)];
        const auto& pt = ser.points[static_cast<size_t>(hitPt)];
        const Color col = resolveVisualColor(pt.y, rt.props.visualPieces,
                                             resolveSeriesColor(static_cast<size_t>(hitSer), ser.color, rt.props.palette, theme.dark));
        tip.visible = true;
        tip.anchor = hitScreen;
        tip.title = !pt.label.empty() ? pt.label
                                      : (ser.name.empty() ? (L"系列 " + std::to_wstring(hitSer + 1)) : ser.name);
        tip.rows.push_back(TooltipRow{ col, rt.props.xAxis.name.empty() ? L"X" : rt.props.xAxis.name,
                                       formatAxisTick(pt.x, rt.props.xAxis, animX), false });
        tip.rows.push_back(TooltipRow{ col, rt.props.yAxis.name.empty() ? L"Y" : rt.props.yAxis.name,
                                       rt.props.tooltip.valueFormatter
                                           ? rt.props.tooltip.valueFormatter(hitSer, hitPt, pt.y)
                                           : formatAxisTick(pt.y, rt.props.yAxis, rt.yScale),
                                       true });
        if (ser.bubble) tip.rows.push_back(TooltipRow{ col, L"权重", formatNumber(pt.size, 2), false });
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void ScatterChart(const ScatterChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<ScatterRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<ScatterRuntime>();
    std::shared_ptr<ScatterRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<ScatterChartVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureScatterChart;
    spec.draw = drawScatterChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        bool zoomChanged = false;
        if (rt->zoom.handleEvent(e, rt->cachedFrame.plotRect, rt->cachedChrome.dataZoomRect,
                                 rt->props.dataZoom, &zoomChanged)) {
            if (zoomChanged) rt->syncData(animationNowMs(), true);
            requestRedraw();
            e.stop();
            return true;
        }
        if (zoomChanged) { rt->syncData(animationNowMs(), true); requestRedraw(); }
        const auto act = handleCommonChartPointer(e, *rt, rt->cachedChrome, rt->props.legend);
        if (act == ChartPointerAction::LegendToggled) { rt->syncData(animationNowMs()); return true; }
        if (act == ChartPointerAction::LegendPaged) return true;
        if (act == ChartPointerAction::HoverMoved) return false;
        if (e.type == EventType::PointerDown && e.button == 0) {
            if (rt->hoveredSeries >= 0 && rt->hoveredPoint >= 0 && rt->props.onItemClick) {
                const auto& ser = rt->props.series[static_cast<size_t>(rt->hoveredSeries)];
                const auto& pt = ser.points[static_cast<size_t>(rt->hoveredPoint)];
                ChartHit hit;
                hit.seriesIndex = rt->hoveredSeries;
                hit.dataIndex = rt->hoveredPoint;
                hit.seriesName = ser.name;
                hit.itemName = pt.label;
                hit.value = pt.y;
                rt->props.onItemClick(hit);
                e.stop();
                return true;
            }
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
