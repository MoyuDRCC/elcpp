// 折线图 / 面积图实现（ECharts 全能力对齐版）：
// 支持单调平滑、渐变面积、堆叠、三态阶梯、虚线、NaN 断线、多形状 Symbol、线尾 endLabel、
// Log/Time/Inverse 轴、MarkLine/MarkPoint/MarkArea、VisualPiece 分段着色与 DataZoom 缩略滑块。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

struct LineSnapshot {
    double yMin = 0.0;
    double yMax = 100.0;
    std::vector<std::vector<double>> topVals;
    std::vector<std::vector<double>> baseVals;
    std::vector<float> seriesAlpha;
};

struct LineRuntime : ChartRuntimeBase {
    LineChartProps props;
    NiceScale targetScale;
    NiceScale xNumScale;
    bool hasNumericX = false;
    LineSnapshot fromSnap;
    LineSnapshot toSnap;
    LineSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredIndex = -1;
    int hoveredSeries = -1;
    DampedValue pointerX;
    DampedValue pointerAlpha;
    std::vector<float> seriesEmphasis;

    // 布局与静态路径缓存
    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    int cachedLegendPage = -1;
    float cachedZoomS = -1.f;
    float cachedZoomE = -1.f;
    ChartChrome cachedChrome;
    CartesianFrame cachedFrame;
    std::vector<LegendItemDesc> cachedLegend;
    std::vector<std::wstring> visibleCats;
    size_t visStart = 0;
    size_t visEnd = 0;

    struct CachedSeriesPaths {
        std::vector<Path> strokes;
        std::vector<Path> areas;
    };
    Rect cachedPathBounds{};
    uint64_t cachedPathHash = 0;
    float cachedPathZoomS = -1.f;
    float cachedPathZoomE = -1.f;
    std::vector<CachedSeriesPaths> cachedPaths;
    std::vector<Point> scratchPts;
    std::vector<Point> scratchBase;

    size_t categoryCount() const {
        size_t n = std::max(props.xCategories.size(), props.xValues.size());
        for (const auto& s : props.series) n = std::max(n, s.data.size());
        return n;
    }

    LineStepMode resolvedStep(const LineSeries& ser) const {
        if (ser.stepMode != LineStepMode::None) return ser.stepMode;
        return ser.step ? LineStepMode::End : LineStepMode::None;
    }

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
        h.mixDouble(props.yAxis.min);
        h.mixDouble(props.yAxis.max);
        h.mixInt(props.yAxis.splitNumber);
        h.mixFloat(props.xAxis.rotateLabels);
        h.mixBool(props.dataZoom.enabled);
        h.mixBool(props.dataZoom.slider);
        h.mixInt(static_cast<int64_t>(props.xCategories.size()));
        for (const auto& c : props.xCategories) h.mixString(c);
        h.mixInt(static_cast<int64_t>(props.xValues.size()));
        for (double xv : props.xValues) h.mixDouble(xv);
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            const auto& ser = props.series[s];
            h.mixString(ser.name);
            h.mixString(ser.stack);
            h.mixBool(isHidden(s));
            h.mixBool(ser.smooth);
            h.mixBool(ser.areaFill);
            h.mixBool(ser.step);
            h.mixInt(static_cast<int>(ser.stepMode));
            h.mixInt(static_cast<int>(ser.symbol));
            h.mixBool(ser.dashed);
            h.mixBool(ser.connectNulls);
            h.mixBool(ser.endLabel);
            h.mixColor(ser.color);
            h.mixInt(static_cast<int64_t>(ser.data.size()));
            for (double v : ser.data) h.mixDouble(v);
        }
        h.mixPalette(props.palette);
        h.mixVisualPieces(props.visualPieces);
        h.mixMarks(props.markLines, props.markPoints, props.markAreas);
        return h.h;
    }

    LineSnapshot buildTargetSnapshot(NiceScale& outScale) {
        LineSnapshot snap;
        const size_t sc = props.series.size();
        const size_t n = categoryCount();
        snap.topVals.resize(sc);
        snap.baseVals.resize(sc);
        snap.seriesAlpha.resize(sc, 1.f);

        zoom.syncInit(props.dataZoom);
        size_t vs = 0, ve = n;
        if (props.dataZoom.enabled && n > 2) zoom.visibleIndexRange(n, vs, ve);
        visStart = vs;
        visEnd = ve;

        hasNumericX = (!props.xValues.empty() && props.xAxis.type != ChartAxisType::Value) ||
                      (!props.xValues.empty() && props.xCategories.empty());
        if (hasNumericX && ve > vs) {
            double xLo = std::numeric_limits<double>::infinity();
            double xHi = -std::numeric_limits<double>::infinity();
            for (size_t i = vs; i < ve && i < props.xValues.size(); ++i) {
                if (std::isfinite(props.xValues[i])) {
                    xLo = std::min(xLo, props.xValues[i]);
                    xHi = std::max(xHi, props.xValues[i]);
                }
            }
            xNumScale = computeAxisScale(xLo, xHi, props.xAxis, false);
        }

        std::unordered_map<std::wstring, std::vector<double>> posStack;
        std::unordered_map<std::wstring, std::vector<double>> negStack;

        double dMin = std::numeric_limits<double>::infinity();
        double dMax = -std::numeric_limits<double>::infinity();

        for (size_t s = 0; s < sc; ++s) {
            const auto& ser = props.series[s];
            const bool hid = isHidden(s);
            snap.seriesAlpha[s] = hid ? 0.f : 1.f;
            snap.topVals[s].assign(n, std::numeric_limits<double>::quiet_NaN());
            snap.baseVals[s].assign(n, 0.0);
            if (hid) continue;

            const bool stacked = !ser.stack.empty();
            std::vector<double>* accPos = nullptr;
            std::vector<double>* accNeg = nullptr;
            if (stacked) {
                accPos = &posStack[ser.stack];
                accNeg = &negStack[ser.stack];
                if (accPos->size() < n) accPos->assign(n, 0.0);
                if (accNeg->size() < n) accNeg->assign(n, 0.0);
            }

            for (size_t i = 0; i < ser.data.size() && i < n; ++i) {
                const double v = ser.data[i];
                if (!std::isfinite(v)) continue;
                double base = 0.0, top = v;
                if (stacked) {
                    if (v >= 0.0) { base = (*accPos)[i]; top = base + v; (*accPos)[i] = top; }
                    else { base = (*accNeg)[i]; top = base + v; (*accNeg)[i] = top; }
                }
                snap.baseVals[s][i] = base;
                snap.topVals[s][i] = top;
                if (i >= vs && i < ve) {
                    dMin = std::min(dMin, std::min(base, top));
                    dMax = std::max(dMax, std::max(base, top));
                }
            }
        }

        const bool hasValid = std::isfinite(dMin) && std::isfinite(dMax);
        const bool incZero = (props.yAxis.type == ChartAxisType::Value);
        outScale = computeAxisScale(hasValid ? dMin : 1.0, hasValid ? dMax : 100.0, props.yAxis, incZero);
        snap.yMin = outScale.min;
        snap.yMax = outScale.max;
        return snap;
    }

    const LineSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        LineSnapshot& cur = curSnap;
        cur.yMin = fromSnap.yMin + (toSnap.yMin - fromSnap.yMin) * t;
        cur.yMax = fromSnap.yMax + (toSnap.yMax - fromSnap.yMax) * t;

        const size_t sc = toSnap.topVals.size();
        cur.topVals.resize(sc);
        cur.baseVals.resize(sc);
        cur.seriesAlpha.resize(sc, 1.f);

        for (size_t s = 0; s < sc; ++s) {
            const float a0 = s < fromSnap.seriesAlpha.size() ? fromSnap.seriesAlpha[s] : 0.f;
            const float a1 = toSnap.seriesAlpha[s];
            cur.seriesAlpha[s] = anim::lerp(a0, a1, t);

            const auto& dstTop = toSnap.topVals[s];
            const auto& dstBase = toSnap.baseVals[s];
            const size_t n = dstTop.size();
            cur.topVals[s].resize(n);
            cur.baseVals[s].resize(n);

            const bool hasSrc = s < fromSnap.topVals.size() && !fromSnap.topVals[s].empty();
            for (size_t i = 0; i < n; ++i) {
                const double tv1 = dstTop[i];
                const double bv1 = dstBase[i];
                if (!std::isfinite(tv1)) {
                    if (hasSrc && a1 < 0.01f && i < fromSnap.topVals[s].size()) {
                        cur.topVals[s][i] = fromSnap.topVals[s][i];
                        cur.baseVals[s][i] = fromSnap.baseVals[s][i];
                    } else {
                        cur.topVals[s][i] = tv1;
                        cur.baseVals[s][i] = bv1;
                    }
                    continue;
                }
                double tv0 = bv1, bv0 = bv1;
                if (hasSrc) {
                    const size_t srcIdx = std::min(i, fromSnap.topVals[s].size() - 1);
                    if (std::isfinite(fromSnap.topVals[s][srcIdx])) {
                        tv0 = fromSnap.topVals[s][srcIdx];
                        bv0 = fromSnap.baseVals[s][srcIdx];
                    }
                }
                cur.topVals[s][i] = tv0 + (tv1 - tv0) * t;
                cur.baseVals[s][i] = bv0 + (bv1 - bv0) * t;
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
            toSnap = buildTargetSnapshot(targetScale);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
            return;
        }
        if (instantZoom) {
            toSnap = buildTargetSnapshot(targetScale);
            fromSnap = toSnap;
            updateClock.active = false;
            return;
        }
        if (h != lastDataHash) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot(targetScale);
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
                true,
                props.series[i].symbol,
            });
        }
        const bool showSlider = props.dataZoom.enabled && props.dataZoom.slider && categoryCount() > 2;
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme,
                                         legendPage, showSlider);
        legendPage = cachedChrome.legendPage;

        visibleCats.clear();
        if (!hasNumericX) {
            for (size_t i = visStart; i < visEnd; ++i) {
                visibleCats.push_back(i < props.xCategories.size() ? props.xCategories[i]
                                                                   : (L"#" + std::to_wstring(i + 1)));
            }
        }
        cachedFrame = layoutCartesian(cachedChrome.contentRect, props.xAxis, props.yAxis, nullptr,
                                      visibleCats, hasNumericX ? &xNumScale : nullptr,
                                      targetScale, nullptr, false, theme);
    }

    float xPosOfGlobal(size_t idx) const {
        const Rect& pr = cachedFrame.plotRect;
        if (hasNumericX && idx < props.xValues.size()) {
            const float r = scaleNormalize(props.xValues[idx], xNumScale, xNumScale.min, xNumScale.max);
            return pr.x + r * pr.w;
        }
        const size_t visN = visEnd > visStart ? (visEnd - visStart) : 1;
        const float local = static_cast<float>(idx) - static_cast<float>(visStart);
        const float frac = (visN <= 1) ? 0.5f : (local / static_cast<float>(visN - 1));
        return pr.x + (props.xAxis.inverse ? (1.f - frac) : frac) * pr.w;
    }

    float yPosOf(double val, double yMin, double yMax) const {
        const Rect& pr = cachedFrame.plotRect;
        return pr.bottom() - scaleNormalize(val, targetScale, yMin, yMax) * pr.h;
    }

    void buildSeriesPaths(size_t s, const LineSnapshot& snap, float baselineY,
                          std::vector<Path>& outStrokes, std::vector<Path>& outAreas) {
        outStrokes.clear();
        outAreas.clear();
        const LineSeries& ser = props.series[s];
        const size_t vs = visStart;
        const size_t ve = std::min(visEnd, snap.topVals[s].size());
        if (ve <= vs) return;
        const size_t visN = ve - vs;
        const bool isStacked = !ser.stack.empty();
        const LineStepMode sm = resolvedStep(ser);
        const size_t maxPixelPts = static_cast<size_t>(std::max(64.f, cachedFrame.plotRect.w * 1.5f));
        const size_t stride = (!isStacked && visN > maxPixelPts) ? std::max<size_t>(2, visN / maxPixelPts) : 1;

        scratchPts.clear();
        scratchBase.clear();

        auto flushSeg = [&] {
            if (scratchPts.empty()) return;
            Path sp, ap;
            buildLineAndAreaPaths(scratchPts, isStacked ? &scratchBase : nullptr, baselineY,
                                  ser.smooth && stride == 1, ser.smoothTension, sm, sp, ap);
            if (!sp.empty()) outStrokes.push_back(std::move(sp));
            if (ser.areaFill && !ap.empty()) outAreas.push_back(std::move(ap));
            scratchPts.clear();
            scratchBase.clear();
        };

        if (stride == 1) {
            for (size_t i = vs; i < ve; ++i) {
                const double tv = snap.topVals[s][i];
                if (!std::isfinite(tv)) {
                    if (!ser.connectNulls) flushSeg();
                    continue;
                }
                const float px = xPosOfGlobal(i);
                scratchPts.push_back({ px, yPosOf(tv, snap.yMin, snap.yMax) });
                if (isStacked) scratchBase.push_back({ px, yPosOf(snap.baseVals[s][i], snap.yMin, snap.yMax) });
            }
        } else {
            for (size_t b = vs; b < ve; b += stride) {
                const size_t end = std::min(ve, b + stride);
                size_t minI = end, maxI = end;
                double minV = std::numeric_limits<double>::infinity();
                double maxV = -std::numeric_limits<double>::infinity();
                for (size_t i = b; i < end; ++i) {
                    const double tv = snap.topVals[s][i];
                    if (!std::isfinite(tv)) continue;
                    if (tv < minV) { minV = tv; minI = i; }
                    if (tv > maxV) { maxV = tv; maxI = i; }
                }
                if (minI == end) {
                    if (!ser.connectNulls) flushSeg();
                    continue;
                }
                const size_t first = std::min(minI, maxI);
                const size_t second = std::max(minI, maxI);
                scratchPts.push_back({ xPosOfGlobal(first), yPosOf(snap.topVals[s][first], snap.yMin, snap.yMax) });
                if (second != first) {
                    scratchPts.push_back({ xPosOfGlobal(second), yPosOf(snap.topVals[s][second], snap.yMin, snap.yMax) });
                }
            }
        }
        flushSeg();
    }

    void ensureStaticPaths(const Rect& bounds, float baselineY) {
        if (cachedPathBounds == bounds && cachedPathHash == lastDataHash &&
            cachedPathZoomS == zoom.startPct && cachedPathZoomE == zoom.endPct &&
            cachedPaths.size() == props.series.size()) {
            return;
        }
        cachedPathBounds = bounds;
        cachedPathHash = lastDataHash;
        cachedPathZoomS = zoom.startPct;
        cachedPathZoomE = zoom.endPct;
        cachedPaths.resize(props.series.size());
        for (size_t s = 0; s < props.series.size(); ++s) {
            if (isHidden(s)) {
                cachedPaths[s].strokes.clear();
                cachedPaths[s].areas.clear();
            } else {
                buildSeriesPaths(s, toSnap, baselineY, cachedPaths[s].strokes, cachedPaths[s].areas);
            }
        }
    }
};

struct LineChartVisual : VisualBase {
    std::shared_ptr<LineRuntime> rt;
};

Size measureLineChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 280.f);
}

void drawLineChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const LineChartVisual*>(raw);
    LineRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t n = rt.categoryCount();
    const size_t sc = rt.props.series.size();
    if (n == 0 || sc == 0) {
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

    const LineSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& pr = rt.cachedFrame.plotRect;
    const size_t vs = rt.visStart;
    const size_t ve = std::min(rt.visEnd, n);
    const size_t visN = ve > vs ? (ve - vs) : 0;

    // 1. 坐标轴与网格
    drawCartesianGrid(canvas, rt.cachedFrame, rt.props.xAxis, rt.props.yAxis, nullptr,
                      rt.visibleCats, rt.hasNumericX ? &rt.xNumScale : nullptr,
                      rt.targetScale, nullptr, cur.yMin, cur.yMax, 0.0, 1.0, false, false, theme);

    // 2. MarkArea 区间色带（画在折线下方）
    auto mapMarkX = [&](double xv) -> float {
        if (rt.hasNumericX) return pr.x + scaleNormalize(xv, rt.xNumScale, rt.xNumScale.min, rt.xNumScale.max) * pr.w;
        const float local = static_cast<float>(xv) - static_cast<float>(vs);
        const float frac = (visN <= 1) ? 0.5f : (local / static_cast<float>(visN - 1));
        return pr.x + (rt.props.xAxis.inverse ? (1.f - frac) : frac) * pr.w;
    };
    drawMarkAreas(canvas, pr, rt.props.markAreas, rt.targetScale, cur.yMin, cur.yMax, mapMarkX, false, theme);

    // 3. 悬停命中计算（在当前可视区间内按最近 X 定位）
    int hitIdx = -1;
    int hitSeries = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0 && rt.zoom.drag == DataZoomState::Drag::None &&
        pr.inset(-8.f).contains(rt.pointerWindow) && visN > 0) {
        float bestDx = 1e9f;
        for (size_t i = vs; i < ve; ++i) {
            const float dx = std::fabs(rt.xPosOfGlobal(i) - rt.pointerWindow.x);
            if (dx < bestDx) {
                bestDx = dx;
                hitIdx = static_cast<int>(i);
            }
        }
        float bestDy = 1e9f;
        if (hitIdx >= 0) {
            for (size_t s = 0; s < sc; ++s) {
                if (rt.isHidden(s) || static_cast<size_t>(hitIdx) >= cur.topVals[s].size()) continue;
                const double v = cur.topVals[s][static_cast<size_t>(hitIdx)];
                if (!std::isfinite(v)) continue;
                const float dy = std::fabs(rt.yPosOf(v, cur.yMin, cur.yMax) - rt.pointerWindow.y);
                if (dy < bestDy) { bestDy = dy; hitSeries = static_cast<int>(s); }
            }
        }
    }
    rt.hoveredIndex = hitIdx;
    rt.hoveredSeries = hitSeries;

    // 4. 阻尼 AxisPointer 竖线
    if (hitIdx >= 0) {
        const float targetX = rt.xPosOfGlobal(static_cast<size_t>(hitIdx));
        if (rt.pointerAlpha.value < 0.05f) rt.pointerX.snap(targetX);
        else animating |= rt.pointerX.step(targetX, 22.f, dt, 0.35f);
        animating |= rt.pointerAlpha.step(1.f, 18.f, dt, 0.01f);
    } else {
        animating |= rt.pointerAlpha.step(0.f, 16.f, dt, 0.01f);
    }
    if (rt.pointerAlpha.value > 0.01f) {
        canvas.drawLineDashed({ rt.pointerX.value, pr.y }, { rt.pointerX.value, pr.bottom() },
                              theme.pointerLine.withAlpha(rt.pointerAlpha.value * 0.7f), 1.f, 4.f, 3.f);
    }

    // 系列强调态平滑
    if (rt.seriesEmphasis.size() != sc) rt.seriesEmphasis.assign(sc, 1.f);
    for (size_t s = 0; s < sc; ++s) {
        const float targetEmp = (hitSeries >= 0 && static_cast<int>(s) != hitSeries) ? 0.42f : 1.f;
        const float diff = targetEmp - rt.seriesEmphasis[s];
        if (std::fabs(diff) > 0.01f) {
            rt.seriesEmphasis[s] += diff * (1.f - std::exp(-14.f * dt));
            animating = true;
        } else {
            rt.seriesEmphasis[s] = targetEmp;
        }
    }

    // 5. 绘制折线、面积与 VisualPiece 阈值分段色
    const float clipW = pr.w * enterT;
    const double baseVal = (rt.targetScale.type == ChartAxisType::Log) ? cur.yMin : std::clamp(0.0, cur.yMin, cur.yMax);
    const float baselineY = rt.yPosOf(baseVal, cur.yMin, cur.yMax);
    const bool useStaticCache = !rt.updateClock.active;
    if (useStaticCache) rt.ensureStaticPaths(bounds, baselineY);

    canvas.pushClip(Rect{ pr.x - 10.f, pr.y - 16.f, clipW + 20.f, pr.h + 32.f });

    std::vector<Path> dynStrokes;
    std::vector<Path> dynAreas;
    const bool hasVisualPieces = !rt.props.visualPieces.empty();

    for (size_t s = 0; s < sc; ++s) {
        const float alpha = (s < cur.seriesAlpha.size() ? cur.seriesAlpha[s] : 1.f) * rt.seriesEmphasis[s];
        if (alpha <= 0.01f) continue;

        const LineSeries& ser = rt.props.series[s];
        const Color baseColor = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);
        const Color strokeColor = baseColor.withAlpha(alpha);

        const std::vector<Path>* strokesPtr = nullptr;
        const std::vector<Path>* areasPtr = nullptr;
        if (useStaticCache && s < rt.cachedPaths.size()) {
            strokesPtr = &rt.cachedPaths[s].strokes;
            areasPtr = &rt.cachedPaths[s].areas;
        } else {
            rt.buildSeriesPaths(s, cur, baselineY, dynStrokes, dynAreas);
            strokesPtr = &dynStrokes;
            areasPtr = &dynAreas;
        }

        const float lw = (static_cast<int>(s) == hitSeries) ? ser.lineWidth + 0.6f : ser.lineWidth;

        if (!hasVisualPieces) {
            if (ser.areaFill) {
                const LinearGradient grad = LinearGradient::vertical(
                    pr, baseColor.withAlpha(ser.areaOpacity * alpha), baseColor.withAlpha(0.01f * alpha));
                for (const Path& ap : *areasPtr) canvas.fillPathGradient(ap, grad);
            }
            for (const Path& sp : *strokesPtr) {
                if (ser.dashed) canvas.strokePathDashed(sp, strokeColor, lw, 6.f, 4.f);
                else canvas.strokePath(sp, strokeColor, lw);
            }
        } else {
            // 按 visualPieces 的 Y 数值带分带裁剪上色（与 ECharts piecewise visualMap 视觉完全一致）
            for (const auto& piece : rt.props.visualPieces) {
                const double lo = std::max(piece.min, cur.yMin - 1e6);
                const double hi = std::min(piece.max, cur.yMax + 1e6);
                const float yA = std::clamp(rt.yPosOf(lo, cur.yMin, cur.yMax), pr.y - 16.f, pr.bottom() + 16.f);
                const float yB = std::clamp(rt.yPosOf(hi, cur.yMin, cur.yMax), pr.y - 16.f, pr.bottom() + 16.f);
                const Rect band{ pr.x - 10.f, std::min(yA, yB), pr.w + 20.f, std::fabs(yB - yA) };
                if (band.h <= 0.5f) continue;
                const Color pCol = piece.color.a() != 0 ? piece.color : baseColor;
                canvas.pushClip(band);
                if (ser.areaFill) {
                    const LinearGradient grad = LinearGradient::vertical(
                        pr, pCol.withAlpha(ser.areaOpacity * alpha), pCol.withAlpha(0.01f * alpha));
                    for (const Path& ap : *areasPtr) canvas.fillPathGradient(ap, grad);
                }
                for (const Path& sp : *strokesPtr) {
                    if (ser.dashed) canvas.strokePathDashed(sp, pCol.withAlpha(alpha), lw, 6.f, 4.f);
                    else canvas.strokePath(sp, pCol.withAlpha(alpha), lw);
                }
                canvas.popClip();
            }
        }

        // 数据点符号（支持多形状 ChartSymbol + visualPieces 变色）
        const bool showDots = ser.showSymbol && ser.symbol != ChartSymbol::None && (visN <= 40 || hitIdx >= 0);
        if (showDots || ser.showValues) {
            for (size_t i = vs; i < ve && i < cur.topVals[s].size(); ++i) {
                const double tv = cur.topVals[s][i];
                if (!std::isfinite(tv)) continue;
                const bool isHov = (static_cast<int>(i) == hitIdx);
                const float px = rt.xPosOfGlobal(i);
                const float py = rt.yPosOf(tv, cur.yMin, cur.yMax);
                const Color dotCol = resolveVisualColor(tv, rt.props.visualPieces, baseColor);

                if (ser.showSymbol && ser.symbol != ChartSymbol::None && (visN <= 40 || isHov)) {
                    const float r = isHov ? (ser.symbolSize * 0.72f + 1.5f) : (ser.symbolSize * 0.5f);
                    if (isHov) {
                        canvas.fillEllipse(Rect{ px - r - 3.f, py - r - 3.f, (r + 3.f) * 2.f, (r + 3.f) * 2.f },
                                           dotCol.withAlpha(0.22f * alpha));
                    }
                    drawChartSymbol(canvas, ser.symbol, { px, py }, r, dotCol.withAlpha(alpha),
                                    theme.cardBg.withAlpha(alpha), isHov);
                }
                if (ser.showValues && !rt.cachedFrame.compact &&
                    ((i - vs) % static_cast<size_t>(rt.cachedFrame.xLabelStep) == 0)) {
                    const double rawVal = (i < ser.data.size() && std::isfinite(ser.data[i])) ? ser.data[i] : tv;
                    drawAlignedText(canvas, formatNumber(rawVal, 1), theme.fontValue, { px, py - 10.f },
                                    Align::Center, Align::End, theme.textSecondary.withAlpha(alpha));
                }
            }
        }

        // 线尾标签（ECharts endLabel）
        if (ser.endLabel && enterT > 0.85f && ve > vs) {
            for (int i = static_cast<int>(ve) - 1; i >= static_cast<int>(vs); --i) {
                const double tv = cur.topVals[s][static_cast<size_t>(i)];
                if (!std::isfinite(tv)) continue;
                const float px = rt.xPosOfGlobal(static_cast<size_t>(i));
                const float py = rt.yPosOf(tv, cur.yMin, cur.yMax);
                const std::wstring elbl = (ser.name.empty() ? L"" : (ser.name + L" ")) + formatNumber(tv, 1);
                drawAlignedText(canvas, elbl, theme.fontValue, { std::min(px + 6.f, pr.right() - 4.f), py - 8.f },
                                px + 40.f > pr.right() ? Align::End : Align::Start, Align::End,
                                baseColor.withAlpha(alpha));
                break;
            }
        }
    }

    canvas.popClip();

    // 6. MarkLine & MarkPoint 标注（置顶于曲线上方）
    auto resolveLineVal = [&](const ChartMarkLine& ml, bool* ok) -> double {
        *ok = false;
        if (ml.kind == ChartMarkKind::Value) { *ok = true; return ml.value; }
        double sum = 0.0, lo = std::numeric_limits<double>::infinity(), hi = -std::numeric_limits<double>::infinity();
        size_t cnt = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (ml.seriesIndex >= 0 && static_cast<int>(s) != ml.seriesIndex) continue;
            if (rt.isHidden(s)) continue;
            for (size_t i = vs; i < ve && i < cur.topVals[s].size(); ++i) {
                const double v = cur.topVals[s][i];
                if (!std::isfinite(v)) continue;
                sum += v; lo = std::min(lo, v); hi = std::max(hi, v); ++cnt;
            }
        }
        if (cnt == 0) return 0.0;
        *ok = true;
        if (ml.kind == ChartMarkKind::Average) return sum / static_cast<double>(cnt);
        return ml.kind == ChartMarkKind::Max ? hi : lo;
    };
    drawMarkLines(canvas, pr, rt.props.markLines, resolveLineVal, rt.targetScale, cur.yMin, cur.yMax, mapMarkX, false, theme);

    if (!rt.props.markPoints.empty() && enterT > 0.7f) {
        std::vector<ResolvedMarkPoint> resolved;
        for (const auto& mp : rt.props.markPoints) {
            const size_t s = static_cast<size_t>(std::clamp(mp.seriesIndex, 0, static_cast<int>(sc) - 1));
            if (rt.isHidden(s)) continue;
            size_t bestI = ve;
            double bestV = (mp.kind == ChartMarkKind::Min) ? std::numeric_limits<double>::infinity()
                                                           : -std::numeric_limits<double>::infinity();
            if (mp.kind == ChartMarkKind::Value && mp.dataIndex >= static_cast<int>(vs) &&
                mp.dataIndex < static_cast<int>(ve)) {
                bestI = static_cast<size_t>(mp.dataIndex);
                bestV = std::isfinite(mp.value) ? mp.value : cur.topVals[s][bestI];
            } else {
                for (size_t i = vs; i < ve && i < cur.topVals[s].size(); ++i) {
                    const double v = cur.topVals[s][i];
                    if (!std::isfinite(v)) continue;
                    if ((mp.kind == ChartMarkKind::Min && v < bestV) ||
                        (mp.kind != ChartMarkKind::Min && v > bestV)) {
                        bestV = v;
                        bestI = i;
                    }
                }
            }
            if (bestI < ve && std::isfinite(bestV)) {
                const Color col = mp.color.a() != 0 ? mp.color
                                                    : resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark);
                resolved.push_back(ResolvedMarkPoint{
                    { rt.xPosOfGlobal(bestI), rt.yPosOf(bestV, cur.yMin, cur.yMax) },
                    mp.label.empty() ? formatNumber(bestV, 1) : mp.label,
                    col,
                });
            }
        }
        drawMarkPoints(canvas, resolved, theme);
    }

    // 7. DataZoom 底部缩略滑块
    if (!rt.cachedChrome.dataZoomRect.empty()) {
        static const std::vector<double> kEmpty;
        const std::vector<double>* preview = &kEmpty;
        for (size_t s = 0; s < sc; ++s) {
            if (!rt.isHidden(s) && !rt.props.series[s].data.empty()) { preview = &rt.props.series[s].data; break; }
        }
        rt.zoom.drawSlider(canvas, rt.cachedChrome.dataZoomRect, *preview, theme);
    }

    // 8. 汇总 Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hitIdx >= 0) {
        tip.visible = true;
        tip.anchor = { rt.xPosOfGlobal(static_cast<size_t>(hitIdx)), rt.pointerWindow.y };
        if (rt.hasNumericX && static_cast<size_t>(hitIdx) < rt.props.xValues.size()) {
            tip.title = formatAxisTick(rt.props.xValues[static_cast<size_t>(hitIdx)], rt.props.xAxis, rt.xNumScale);
        } else {
            tip.title = static_cast<size_t>(hitIdx) < rt.props.xCategories.size()
                            ? rt.props.xCategories[static_cast<size_t>(hitIdx)]
                            : (L"#" + std::to_wstring(hitIdx + 1));
        }
        for (size_t s = 0; s < sc; ++s) {
            if (rt.isHidden(s) || static_cast<size_t>(hitIdx) >= rt.props.series[s].data.size()) continue;
            const double val = rt.props.series[s].data[static_cast<size_t>(hitIdx)];
            if (!std::isfinite(val)) continue;
            const std::wstring valStr = rt.props.tooltip.valueFormatter
                                            ? rt.props.tooltip.valueFormatter(static_cast<int>(s), hitIdx, val)
                                            : formatNumber(val, 2);
            const Color baseCol = resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark);
            tip.rows.push_back(TooltipRow{
                resolveVisualColor(val, rt.props.visualPieces, baseCol),
                rt.props.series[s].name.empty() ? (L"系列 " + std::to_wstring(s + 1)) : rt.props.series[s].name,
                valStr,
                static_cast<int>(s) == hitSeries,
            });
        }
        if (tip.rows.empty()) tip.visible = false;
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void LineChart(const LineChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<LineRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<LineRuntime>();
    std::shared_ptr<LineRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<LineChartVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureLineChart;
    spec.draw = drawLineChart;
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
        if (zoomChanged) {
            rt->syncData(animationNowMs(), true);
            requestRedraw();
        }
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
            if (leg == -2 && rt->legendPage > 0) {
                --rt->legendPage;
                requestRedraw();
                e.stop();
                return true;
            }
            if (leg == -3 && rt->legendPage + 1 < rt->cachedChrome.legendPageCount) {
                ++rt->legendPage;
                requestRedraw();
                e.stop();
                return true;
            }
            if (leg >= 0 && rt->props.legend.toggleable) {
                rt->toggleHidden(static_cast<size_t>(leg));
                rt->syncData(animationNowMs());
                requestRedraw();
                e.stop();
                return true;
            }
            if (rt->hoveredIndex >= 0 && rt->hoveredSeries >= 0 && rt->props.onItemClick) {
                const int s = rt->hoveredSeries;
                const int d = rt->hoveredIndex;
                ChartHit hit;
                hit.seriesIndex = s;
                hit.dataIndex = d;
                hit.seriesName = rt->props.series[static_cast<size_t>(s)].name;
                if (static_cast<size_t>(d) < rt->props.xCategories.size()) {
                    hit.itemName = rt->props.xCategories[static_cast<size_t>(d)];
                }
                if (static_cast<size_t>(d) < rt->props.series[static_cast<size_t>(s)].data.size()) {
                    hit.value = rt->props.series[static_cast<size_t>(s)].data[static_cast<size_t>(d)];
                }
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
