// 雷达图实现（ECharts 全能力对齐版）：
// 支持多边形/同心圆蛛网网格、独立轴下限 indicator.min、主轴刻度数值、多形状 Symbol、
// 可翻页图例、中心绽放入场、径向平滑形变、系列悬停聚焦与全维度 Tooltip。
#include "chart_core.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

using namespace chart_detail;

struct RadarSnapshot {
    std::vector<std::vector<float>> ratios;
    std::vector<float> seriesAlpha;
};

struct RadarRuntime : ChartRuntimeBase {
    RadarChartProps props;
    RadarSnapshot fromSnap;
    RadarSnapshot toSnap;
    RadarSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredSeries = -1;
    std::vector<float> seriesEmphasis;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    int cachedLegendPage = -1;
    ChartChrome cachedChrome;
    std::vector<LegendItemDesc> cachedLegend;
    std::vector<Path> cachedGridRings;
    float cachedCx = 0.f, cachedCy = 0.f, cachedMaxR = 0.f;

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.legend.scrollable);
        h.mixInt(static_cast<int>(props.legend.position));
        h.mixBool(props.circular);
        h.mixBool(props.showAxisValues);
        h.mixInt(props.splitNumber);
        h.mixInt(static_cast<int64_t>(props.indicators.size()));
        for (const auto& ind : props.indicators) {
            h.mixString(ind.name);
            h.mixDouble(ind.min);
            h.mixDouble(ind.max);
        }
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            const auto& ser = props.series[s];
            h.mixString(ser.name);
            h.mixBool(isHidden(s));
            h.mixInt(static_cast<int>(ser.symbol));
            h.mixColor(ser.color);
            h.mixInt(static_cast<int64_t>(ser.values.size()));
            for (double v : ser.values) h.mixDouble(v);
        }
        h.mixPalette(props.palette);
        return h.h;
    }

    RadarSnapshot buildTargetSnapshot() const {
        RadarSnapshot snap;
        const size_t sc = props.series.size();
        const size_t dim = props.indicators.size();
        snap.ratios.resize(sc);
        snap.seriesAlpha.resize(sc, 1.f);

        for (size_t s = 0; s < sc; ++s) {
            const bool hid = isHidden(s);
            snap.seriesAlpha[s] = hid ? 0.f : 1.f;
            snap.ratios[s].assign(dim, 0.f);
            if (hid) continue;
            for (size_t k = 0; k < dim && k < props.series[s].values.size(); ++k) {
                const double v = props.series[s].values[k];
                const double lo = props.indicators[k].min;
                const double span = std::max(1e-9, props.indicators[k].max - lo);
                if (std::isfinite(v)) {
                    snap.ratios[s][k] = static_cast<float>(std::clamp((v - lo) / span, 0.0, 1.0));
                }
            }
        }
        return snap;
    }

    const RadarSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        RadarSnapshot& cur = curSnap;
        const size_t sc = toSnap.ratios.size();
        const size_t dim = props.indicators.size();
        cur.ratios.resize(sc);
        cur.seriesAlpha.resize(sc, 1.f);

        for (size_t s = 0; s < sc; ++s) {
            const float a0 = s < fromSnap.seriesAlpha.size() ? fromSnap.seriesAlpha[s] : 0.f;
            cur.seriesAlpha[s] = anim::lerp(a0, toSnap.seriesAlpha[s], t);
            cur.ratios[s].resize(dim, 0.f);
            for (size_t k = 0; k < dim; ++k) {
                const float r0 = (s < fromSnap.ratios.size() && k < fromSnap.ratios[s].size()) ? fromSnap.ratios[s][k] : 0.f;
                const float r1 = k < toSnap.ratios[s].size() ? toSnap.ratios[s][k] : 0.f;
                cur.ratios[s][k] = anim::lerp(r0, r1, t);
            }
        }
        return cur;
    }

    void syncData(double nowMs) {
        ensureHiddenSize(props.series.size());
        const uint64_t h = computeHash();
        if (!mounted) {
            mounted = true;
            lastDataHash = h;
            toSnap = buildTargetSnapshot();
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
            return;
        }
        if (h != lastDataHash) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot();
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
            cachedLegendPage == legendPage) {
            return;
        }
        cachedBounds = bounds;
        cachedLayoutHash = lastDataHash;
        cachedDark = theme.dark;
        cachedLegendPage = legendPage;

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
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme, legendPage, false);
        legendPage = cachedChrome.legendPage;

        cachedGridRings.clear();
        const size_t dim = props.indicators.size();
        const Rect& area = cachedChrome.contentRect;
        const float labelPad = cachedChrome.compact ? 22.f : 42.f;
        cachedMaxR = std::max(18.f, std::min(area.w * 0.5f - labelPad, area.h * 0.5f - labelPad * 0.72f));
        cachedCx = area.x + area.w * 0.5f;
        cachedCy = area.y + area.h * 0.5f;
        if (dim >= 3) {
            const int rings = std::clamp(props.splitNumber, 2, 8);
            cachedGridRings.resize(static_cast<size_t>(rings));
            for (int rIdx = rings; rIdx >= 1; --rIdx) {
                const float r = cachedMaxR * static_cast<float>(rIdx) / static_cast<float>(rings);
                Path& ringPath = cachedGridRings[static_cast<size_t>(rIdx - 1)];
                if (props.circular) {
                    ringPath.addCircle(cachedCx, cachedCy, r);
                } else {
                    for (size_t k = 0; k < dim; ++k) {
                        const float a = -kPi * 0.5f + kTwoPi * static_cast<float>(k) / static_cast<float>(dim);
                        const Point pt{ cachedCx + r * std::cos(a), cachedCy + r * std::sin(a) };
                        if (k == 0) ringPath.moveTo(pt.x, pt.y);
                        else ringPath.lineTo(pt.x, pt.y);
                    }
                    ringPath.close();
                }
            }
        }
    }
};

struct RadarChartVisual : VisualBase {
    std::shared_ptr<RadarRuntime> rt;
};

Size measureRadarChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 440.f, 300.f);
}

bool pointInPolygon(const std::vector<Point>& poly, Point p) {
    bool inside = false;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const float yi = poly[i].y, yj = poly[j].y;
        const float xi = poly[i].x, xj = poly[j].x;
        const bool intersect = ((yi > p.y) != (yj > p.y)) &&
                               (p.x < (xj - xi) * (p.y - yi) / (yj - yi + 1e-6f) + xi);
        if (intersect) inside = !inside;
    }
    return inside;
}

void drawRadarChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const RadarChartVisual*>(raw);
    RadarRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t dim = rt.props.indicators.size();
    const size_t sc = rt.props.series.size();
    if (dim < 3 || sc == 0) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    bool animating = false;
    const float enterT = rt.enterClock.progress(nowMs);
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const RadarSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& area = rt.cachedChrome.contentRect;
    const float maxR = rt.cachedMaxR;
    const float cx = rt.cachedCx;
    const float cy = rt.cachedCy;

    auto angleOf = [&](size_t k) -> float {
        return -kPi * 0.5f + kTwoPi * static_cast<float>(k) / static_cast<float>(dim);
    };

    const Color bandEven = theme.dark ? Color::argbV(0x0Eu, 0xFFFFFFu) : Color::argbV(0x0Au, 0x4A6682u);
    const int ringCount = static_cast<int>(rt.cachedGridRings.size());
    for (int rIdx = ringCount; rIdx >= 1; --rIdx) {
        const Path& ringPath = rt.cachedGridRings[static_cast<size_t>(rIdx - 1)];
        if ((rIdx & 1) == 0) canvas.fillPath(ringPath, bandEven);
        canvas.strokePath(ringPath, theme.gridLine, 1.f);
    }

    // 主放射轴刻度数字（showAxisValues）
    if (rt.props.showAxisValues && ringCount > 0 && !rt.cachedChrome.compact) {
        const double lo = rt.props.indicators[0].min;
        const double hi = rt.props.indicators[0].max;
        for (int rIdx = 1; rIdx <= ringCount; ++rIdx) {
            const float frac = static_cast<float>(rIdx) / static_cast<float>(ringCount);
            const double val = lo + (hi - lo) * static_cast<double>(frac);
            drawAlignedText(canvas, formatNumber(val, 0), theme.fontValue,
                            { cx + 4.f, cy - maxR * frac }, Align::Start, Align::Center, theme.textMuted);
        }
    }

    for (size_t k = 0; k < dim; ++k) {
        const float a = angleOf(k);
        const float ca = std::cos(a), sa = std::sin(a);
        canvas.drawLine({ cx, cy }, { cx + maxR * ca, cy + maxR * sa }, theme.gridLine, 1.f);

        const float lr = maxR + 12.f;
        const Point lp{ cx + lr * ca, cy + lr * sa };
        Align ha = Align::Center;
        if (ca > 0.25f) ha = Align::Start;
        else if (ca < -0.25f) ha = Align::End;
        Align va = Align::Center;
        if (sa > 0.45f) va = Align::Start;
        else if (sa < -0.45f) va = Align::End;
        drawAlignedText(canvas, rt.props.indicators[k].name, theme.fontAxis, lp, ha, va, theme.textSecondary);
    }

    std::vector<std::vector<Point>> polys(sc);
    for (size_t s = 0; s < sc; ++s) {
        if (cur.seriesAlpha[s] <= 0.01f) continue;
        polys[s].reserve(dim);
        for (size_t k = 0; k < dim; ++k) {
            const float a = angleOf(k);
            const float r = maxR * cur.ratios[s][k] * enterT;
            polys[s].push_back({ cx + r * std::cos(a), cy + r * std::sin(a) });
        }
    }

    int hitSer = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0 && area.contains(rt.pointerWindow)) {
        float bestDist = 18.f;
        for (size_t s = 0; s < sc; ++s) {
            if (rt.isHidden(s) || polys[s].empty()) continue;
            for (const Point& pt : polys[s]) {
                const float d = std::hypot(pt.x - rt.pointerWindow.x, pt.y - rt.pointerWindow.y);
                if (d < bestDist) { bestDist = d; hitSer = static_cast<int>(s); }
            }
        }
        if (hitSer < 0) {
            for (int s = static_cast<int>(sc) - 1; s >= 0; --s) {
                if (rt.isHidden(static_cast<size_t>(s)) || polys[static_cast<size_t>(s)].size() < 3) continue;
                if (pointInPolygon(polys[static_cast<size_t>(s)], rt.pointerWindow)) { hitSer = s; break; }
            }
        }
    }
    rt.hoveredSeries = hitSer;

    if (rt.seriesEmphasis.size() != sc) rt.seriesEmphasis.assign(sc, 1.f);
    for (size_t s = 0; s < sc; ++s) {
        const float targetEmp = (hitSer >= 0 && static_cast<int>(s) != hitSer) ? 0.35f : 1.f;
        const float diff = targetEmp - rt.seriesEmphasis[s];
        if (std::fabs(diff) > 0.01f) { rt.seriesEmphasis[s] += diff * (1.f - std::exp(-14.f * dt)); animating = true; }
        else rt.seriesEmphasis[s] = targetEmp;
    }

    for (size_t s = 0; s < sc; ++s) {
        const float alpha = cur.seriesAlpha[s] * rt.seriesEmphasis[s];
        if (alpha <= 0.01f || polys[s].size() < 3) continue;

        const RadarSeries& ser = rt.props.series[s];
        const Color col = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);
        const bool isHov = (static_cast<int>(s) == hitSer);

        Path polyPath;
        for (size_t k = 0; k < polys[s].size(); ++k) {
            if (k == 0) polyPath.moveTo(polys[s][k].x, polys[s][k].y);
            else polyPath.lineTo(polys[s][k].x, polys[s][k].y);
        }
        polyPath.close();

        const float fillOp = (isHov ? std::min(0.42f, ser.areaOpacity + 0.14f) : ser.areaOpacity) * alpha;
        canvas.fillPath(polyPath, col.withAlpha(fillOp));
        canvas.strokePath(polyPath, col.withAlpha(alpha), isHov ? ser.lineWidth + 0.8f : ser.lineWidth);

        if (ser.showSymbol && ser.symbol != ChartSymbol::None) {
            const float r = isHov ? 4.2f : 3.2f;
            for (const Point& pt : polys[s]) {
                drawChartSymbol(canvas, ser.symbol, pt, r, col.withAlpha(alpha), theme.cardBg.withAlpha(alpha), isHov);
            }
        }
    }

    TooltipContent tip;
    if (rt.props.tooltip.show && hitSer >= 0 && static_cast<size_t>(hitSer) < sc) {
        const RadarSeries& ser = rt.props.series[static_cast<size_t>(hitSer)];
        const Color col = resolveSeriesColor(static_cast<size_t>(hitSer), ser.color, rt.props.palette, theme.dark);
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = ser.name.empty() ? (L"系列 " + std::to_wstring(hitSer + 1)) : ser.name;
        for (size_t k = 0; k < dim && k < ser.values.size(); ++k) {
            const std::wstring vStr = rt.props.tooltip.valueFormatter
                                          ? rt.props.tooltip.valueFormatter(hitSer, static_cast<int>(k), ser.values[k])
                                          : formatNumber(ser.values[k], 1);
            tip.rows.push_back(TooltipRow{ col, rt.props.indicators[k].name, vStr, false });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void RadarChart(const RadarChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<RadarRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<RadarRuntime>();
    std::shared_ptr<RadarRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<RadarChartVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureRadarChart;
    spec.draw = drawRadarChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        if (e.type == EventType::PointerMove || e.type == EventType::PointerEnter) {
            rt->pointerInside = true;
            rt->pointerLocal = e.pos;
            rt->pointerWindow = e.windowPos;
            rt->hoveredLegend = hitTestLegend(rt->cachedChrome, e.windowPos);
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerLeave) {
            rt->pointerInside = false;
            rt->hoveredLegend = -1;
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerDown && e.button == 0) {
            const int leg = hitTestLegend(rt->cachedChrome, e.windowPos);
            if (leg == -2 && rt->legendPage > 0) { --rt->legendPage; requestRedraw(); e.stop(); return true; }
            if (leg == -3 && rt->legendPage + 1 < rt->cachedChrome.legendPageCount) { ++rt->legendPage; requestRedraw(); e.stop(); return true; }
            if (leg >= 0 && rt->props.legend.toggleable) {
                rt->toggleHidden(static_cast<size_t>(leg));
                rt->syncData(animationNowMs());
                requestRedraw();
                e.stop();
                return true;
            }
            if (rt->hoveredSeries >= 0 && rt->props.onItemClick) {
                ChartHit hit;
                hit.seriesIndex = rt->hoveredSeries;
                hit.seriesName = rt->props.series[static_cast<size_t>(rt->hoveredSeries)].name;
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
