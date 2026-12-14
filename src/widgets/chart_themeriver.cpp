// 主题河流图实现（ECharts 全能力对齐版）：
// 采用对称 Silhouette 居中基线堆叠 + 单调平滑三次贝塞尔流带，支持点击图例平滑开关主题、
// 河流最宽处自动反色主题名标注、阻尼垂直时间标尺与主题占比联动 Tooltip。
#include "chart_core.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

using namespace chart_detail;

struct RiverBand {
    std::vector<double> y0;   // 下边界对称值
    std::vector<double> y1;   // 上边界对称值
    std::vector<double> raw;
    float alpha = 1.f;
    bool valid = false;
};

struct RiverSnapshot {
    double maxHalf = 1.0;     // 对称半高上限
    std::vector<RiverBand> bands;
};

struct ThemeRiverRuntime : ChartRuntimeBase {
    ThemeRiverChartProps props;
    RiverSnapshot fromSnap;
    RiverSnapshot toSnap;
    RiverSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredTime = -1;
    int hoveredSeries = -1;
    DampedValue guideX;
    DampedValue guideAlpha;

    LayoutCacheKey layoutKey;
    ChartChrome cachedChrome;
    std::vector<LegendItemDesc> cachedLegend;
    Rect plotRect{};
    int xLabelStep = 1;
    // 静止与入场裁剪期复用已构建的平滑流带路径，避免每帧重复构贝塞尔曲线
    std::vector<Path> cachedBandPaths;
    std::vector<size_t> cachedWidestIdx;
    std::vector<double> cachedWidestVal;
    bool pathsDirty = true;

    size_t timeCount() const {
        size_t n = props.timeLabels.size();
        for (const auto& s : props.series) n = std::max(n, s.values.size());
        return n;
    }

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.showLabels);
        h.mixFloat(props.smoothness);
        h.mixInt(static_cast<int64_t>(props.timeLabels.size()));
        for (const auto& t : props.timeLabels) h.mixString(t);
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            h.mixString(props.series[s].name);
            h.mixColor(props.series[s].color);
            h.mixBool(isHidden(s));
            h.mixInt(static_cast<int64_t>(props.series[s].values.size()));
            for (double v : props.series[s].values) h.mixDouble(v);
        }
        h.mixPalette(props.palette);
        return h.h;
    }

    RiverSnapshot buildTargetSnapshot() const {
        RiverSnapshot snap;
        const size_t sc = props.series.size();
        const size_t n = timeCount();
        snap.bands.resize(sc);
        if (sc == 0 || n == 0) return snap;

        std::vector<double> totals(n, 0.0);
        for (size_t s = 0; s < sc; ++s) {
            if (isHidden(s)) continue;
            for (size_t i = 0; i < n; ++i) {
                const double v = (i < props.series[s].values.size() && std::isfinite(props.series[s].values[i]))
                                     ? std::max(0.0, props.series[s].values[i])
                                     : 0.0;
                totals[i] += v;
            }
        }

        double maxTot = 0.0;
        for (double t : totals) maxTot = std::max(maxTot, t);
        snap.maxHalf = std::max(1.0, maxTot * 0.56);

        std::vector<double> acc(n, 0.0);
        for (size_t i = 0; i < n; ++i) acc[i] = -totals[i] * 0.5;

        for (size_t s = 0; s < sc; ++s) {
            auto& b = snap.bands[s];
            b.y0.assign(n, 0.0);
            b.y1.assign(n, 0.0);
            b.raw.assign(n, 0.0);
            if (isHidden(s)) {
                b.alpha = 0.f;
                b.valid = false;
                continue;
            }
            for (size_t i = 0; i < n; ++i) {
                const double v = (i < props.series[s].values.size() && std::isfinite(props.series[s].values[i]))
                                     ? std::max(0.0, props.series[s].values[i])
                                     : 0.0;
                b.raw[i] = v;
                b.y0[i] = acc[i];
                b.y1[i] = acc[i] + v;
                acc[i] = b.y1[i];
            }
            b.alpha = 1.f;
            b.valid = true;
        }
        return snap;
    }

    const RiverSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        curSnap.maxHalf = fromSnap.maxHalf + (toSnap.maxHalf - fromSnap.maxHalf) * t;
        const size_t sc = toSnap.bands.size();
        const size_t n = timeCount();
        curSnap.bands.resize(sc);
        for (size_t s = 0; s < sc; ++s) {
            const auto& b1 = toSnap.bands[s];
            const bool hasOld = s < fromSnap.bands.size() && fromSnap.bands[s].y0.size() == n;
            auto& o = curSnap.bands[s];
            o.y0.resize(n);
            o.y1.resize(n);
            o.raw.resize(n);
            for (size_t i = 0; i < n; ++i) {
                const double a0 = hasOld ? fromSnap.bands[s].y0[i] : 0.0;
                const double a1 = hasOld ? fromSnap.bands[s].y1[i] : 0.0;
                const double ar = hasOld ? fromSnap.bands[s].raw[i] : 0.0;
                const double d0 = b1.valid ? b1.y0[i] : (a0 + a1) * 0.5;
                const double d1 = b1.valid ? b1.y1[i] : (a0 + a1) * 0.5;
                const double dr = b1.valid ? b1.raw[i] : 0.0;
                o.y0[i] = a0 + (d0 - a0) * t;
                o.y1[i] = a1 + (d1 - a1) * t;
                o.raw[i] = ar + (dr - ar) * t;
            }
            const float al0 = hasOld ? fromSnap.bands[s].alpha : 0.f;
            o.alpha = anim::lerp(al0, b1.alpha, t);
            o.valid = o.alpha > 0.02f;
        }
        return curSnap;
    }

    void syncData(double nowMs) {
        ensureHiddenSize(props.series.size());
        const uint64_t h = computeHash();
        if (!mounted) {
            mounted = true;
            lastDataHash = h;
            toSnap = buildTargetSnapshot();
            fromSnap = toSnap;
            pathsDirty = true;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
            return;
        }
        if (h != lastDataHash) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot();
            pathsDirty = true;
            if (props.animation.enabled) {
                updateClock.start(nowMs, props.animation.updateDurationMs, props.animation.easing);
            } else {
                fromSnap = toSnap;
                updateClock.active = false;
            }
        }
    }

    void ensureLayout(const Rect& bounds, const ChartTheme& theme) {
        if (layoutKey.matchOrUpdate(bounds, lastDataHash, theme.dark, legendPage)) return;
        pathsDirty = true;

        cachedLegend.clear();
        for (size_t i = 0; i < props.series.size(); ++i) {
            cachedLegend.push_back(LegendItemDesc{
                props.series[i].name.empty() ? (L"主题 " + std::to_wstring(i + 1)) : props.series[i].name,
                resolveSeriesColor(i, props.series[i].color, props.palette, theme.dark),
                isHidden(i),
                false,
            });
        }
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme, legendPage, false);
        legendPage = cachedChrome.legendPage;

        const float padL = 14.f;
        const float padR = 14.f;
        const float padT = 8.f;
        const float padB = 26.f;
        plotRect = Rect{ cachedChrome.contentRect.x + padL, cachedChrome.contentRect.y + padT,
                         std::max(40.f, cachedChrome.contentRect.w - padL - padR),
                         std::max(40.f, cachedChrome.contentRect.h - padT - padB) };

        const size_t n = timeCount();
        xLabelStep = 1;
        if (n > 1) {
            float maxLW = 24.f;
            for (const auto& lb : props.timeLabels) {
                maxLW = std::max(maxLW, measureText(lb, theme.fontAxis, 80.f, false).w);
            }
            const float stepPx = plotRect.w / static_cast<float>(n - 1);
            xLabelStep = std::max(1, static_cast<int>(std::ceil((maxLW + 12.f) / std::max(4.f, stepPx))));
        }
    }
};

struct ThemeRiverVisual : VisualBase {
    std::shared_ptr<ThemeRiverRuntime> rt;
};

Size measureThemeRiverChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 260.f);
}

void drawThemeRiverChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const ThemeRiverVisual*>(raw);
    ThemeRiverRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t n = rt.timeCount();
    const size_t sc = rt.props.series.size();
    if (n < 2 || sc == 0) {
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

    const RiverSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& pr = rt.plotRect;
    const float midY = pr.center().y;
    const float scaleY = (pr.h * 0.5f) / static_cast<float>(std::max(1e-6, cur.maxHalf));

    auto xOf = [&](size_t i) -> float {
        return pr.x + (static_cast<float>(i) / static_cast<float>(n - 1)) * pr.w;
    };
    auto yOf = [&](double symVal) -> float {
        return midY - static_cast<float>(symVal) * scaleY;
    };

    // 底部时间轴线与网格
    canvas.drawLine({ pr.x, pr.bottom() }, { pr.right(), pr.bottom() }, theme.axisLine, 1.f);
    for (size_t i = 0; i < n; i += static_cast<size_t>(rt.xLabelStep)) {
        const float x = xOf(i);
        canvas.drawLine({ x, pr.y }, { x, pr.bottom() }, theme.gridLine.withAlpha(0.45f), 1.f);
        const std::wstring lb = i < rt.props.timeLabels.size() ? rt.props.timeLabels[i] : std::to_wstring(i + 1);
        drawAlignedText(canvas, lb, theme.fontAxis, { x, pr.bottom() + 6.f },
                        Align::Center, Align::Start, theme.textSecondary);
    }

    // 悬停时间槽与具体河流命中
    int hitTime = -1;
    int hitSer = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0 && pr.contains(rt.pointerWindow)) {
        const float f = std::clamp((rt.pointerWindow.x - pr.x) / std::max(1.f, pr.w), 0.f, 1.f);
        hitTime = std::clamp(static_cast<int>(std::round(f * static_cast<float>(n - 1))), 0, static_cast<int>(n) - 1);
        for (size_t s = 0; s < cur.bands.size(); ++s) {
            if (!cur.bands[s].valid) continue;
            const float yTop = yOf(cur.bands[s].y1[static_cast<size_t>(hitTime)]);
            const float yBot = yOf(cur.bands[s].y0[static_cast<size_t>(hitTime)]);
            if (rt.pointerWindow.y >= std::min(yTop, yBot) && rt.pointerWindow.y <= std::max(yTop, yBot)) {
                hitSer = static_cast<int>(s);
                break;
            }
        }
    }
    rt.hoveredTime = hitTime;
    rt.hoveredSeries = hitSer;

    // 1. 绘制平滑河流带（静止/入场裁剪期直接复用缓存路径，形变过渡期实时重建）
    canvas.pushClip(Rect{ pr.x - 2.f, pr.y - 2.f, pr.w * enterT + 4.f, pr.h + 4.f });
    const float tension = std::clamp(rt.props.smoothness, 0.f, 0.5f);
    const bool useCache = !rt.updateClock.active;
    if (!useCache || rt.pathsDirty || rt.cachedBandPaths.size() != cur.bands.size()) {
        std::vector<Point> topPts(n);
        std::vector<Point> botPtsRev(n);
        rt.cachedBandPaths.resize(cur.bands.size());
        rt.cachedWidestIdx.assign(cur.bands.size(), 0);
        rt.cachedWidestVal.assign(cur.bands.size(), -1.0);
        for (size_t s = 0; s < cur.bands.size(); ++s) {
            const auto& b = cur.bands[s];
            rt.cachedBandPaths[s].clear();
            if (!b.valid) continue;
            size_t wIdx = 0;
            double wVal = -1.0;
            for (size_t i = 0; i < n; ++i) {
                topPts[i] = { xOf(i), yOf(b.y1[i]) };
                botPtsRev[n - 1 - i] = { xOf(i), yOf(b.y0[i]) };
                if (b.raw[i] > wVal) { wVal = b.raw[i]; wIdx = i; }
            }
            rt.cachedWidestIdx[s] = wIdx;
            rt.cachedWidestVal[s] = wVal;
            appendSmoothPolyline(rt.cachedBandPaths[s], topPts, tension, true);
            rt.cachedBandPaths[s].lineTo(botPtsRev[0].x, botPtsRev[0].y);
            appendSmoothPolyline(rt.cachedBandPaths[s], botPtsRev, tension, false);
            rt.cachedBandPaths[s].close();
        }
        if (useCache) rt.pathsDirty = false;
    }

    for (size_t s = 0; s < cur.bands.size(); ++s) {
        const auto& b = cur.bands[s];
        if (!b.valid || rt.cachedBandPaths[s].empty()) continue;

        Color col = resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark);
        const bool isHov = (static_cast<int>(s) == hitSer);
        const float op = (hitSer < 0 ? 0.86f : (isHov ? 0.96f : 0.42f)) * b.alpha;
        if (isHov) col = col.adjustLightness(theme.dark ? 0.06f : 0.04f);

        canvas.fillPath(rt.cachedBandPaths[s], col.withAlpha(op));
        if (isHov) canvas.strokePath(rt.cachedBandPaths[s], theme.cardBg.withAlpha(0.55f * b.alpha), 1.1f);

        // 最宽处自动标注主题名
        if (rt.props.showLabels && enterT > 0.72f) {
            const size_t widestIdx = rt.cachedWidestIdx[s];
            const float pxH = static_cast<float>(rt.cachedWidestVal[s]) * scaleY;
            if (pxH >= 15.f) {
                const float lx = xOf(widestIdx);
                const float ly = yOf((b.y0[widestIdx] + b.y1[widestIdx]) * 0.5);
                const Color tc = isLightColor(col) ? Color::rgb(0x0F172Au).withAlpha(op)
                                                   : Color::rgb(0xFFFFFFu).withAlpha(op);
                drawAlignedText(canvas, rt.props.series[s].name, theme.fontValue, { lx, ly },
                                Align::Center, Align::Center, tc);
            }
        }
    }
    canvas.popClip();

    // 2. 阻尼垂直时间标尺
    if (hitTime >= 0) {
        const float tx = xOf(static_cast<size_t>(hitTime));
        if (rt.guideAlpha.value < 0.05f) rt.guideX.snap(tx);
        else animating |= rt.guideX.step(tx, 24.f, dt, 0.35f);
        animating |= rt.guideAlpha.step(1.f, 18.f, dt, 0.01f);
    } else {
        animating |= rt.guideAlpha.step(0.f, 16.f, dt, 0.01f);
    }
    if (rt.guideAlpha.value > 0.01f) {
        Path gLine;
        gLine.moveTo(rt.guideX.value, pr.y).lineTo(rt.guideX.value, pr.bottom());
        canvas.strokePathDashed(gLine, theme.pointerLine.withAlpha(0.8f * rt.guideAlpha.value), 1.1f, 4.f, 3.f);
    }

    // 3. Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hitTime >= 0) {
        const size_t ti = static_cast<size_t>(hitTime);
        double sum = 0.0;
        for (size_t s = 0; s < cur.bands.size(); ++s) {
            if (!rt.isHidden(s) && ti < rt.toSnap.bands[s].raw.size()) sum += rt.toSnap.bands[s].raw[ti];
        }
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = ti < rt.props.timeLabels.size() ? rt.props.timeLabels[ti] : (L"T" + std::to_wstring(ti + 1));
        for (size_t s = 0; s < sc; ++s) {
            if (rt.isHidden(s) || ti >= rt.toSnap.bands[s].raw.size()) continue;
            const double v = rt.toSnap.bands[s].raw[ti];
            const double pct = sum > 1e-9 ? (v / sum * 100.0) : 0.0;
            const Color col = resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark);
            tip.rows.push_back({ col, rt.props.series[s].name,
                                 formatTooltipVal(rt.props.tooltip, static_cast<int>(s), hitTime, v, 1) +
                                     L" (" + formatNumber(pct, 0) + L"%)",
                                 static_cast<int>(s) == hitSer });
        }
        if (tip.rows.empty()) tip.visible = false;
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void ThemeRiverChart(const ThemeRiverChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<ThemeRiverRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<ThemeRiverRuntime>();
    std::shared_ptr<ThemeRiverRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<ThemeRiverVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureThemeRiverChart;
    spec.draw = drawThemeRiverChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        const auto act = handleCommonChartPointer(e, *rt, rt->cachedChrome, rt->props.legend);
        if (act == ChartPointerAction::LegendToggled) { rt->syncData(animationNowMs()); return true; }
        if (act == ChartPointerAction::LegendPaged) return true;
        if (act == ChartPointerAction::HoverMoved) return false;
        if (e.type == EventType::PointerDown && e.button == 0) {
            if (rt->hoveredTime >= 0 && rt->hoveredSeries >= 0 && rt->props.onItemClick) {
                const size_t s = static_cast<size_t>(rt->hoveredSeries);
                const size_t ti = static_cast<size_t>(rt->hoveredTime);
                ChartHit hit;
                hit.seriesIndex = rt->hoveredSeries;
                hit.dataIndex = rt->hoveredTime;
                hit.seriesName = rt->props.series[s].name;
                if (ti < rt->props.timeLabels.size()) hit.itemName = rt->props.timeLabels[ti];
                if (ti < rt->toSnap.bands[s].raw.size()) hit.value = rt->toSnap.bands[s].raw[ti];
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
