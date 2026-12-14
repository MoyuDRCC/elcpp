// 折柱混合图实现（ECharts 全能力对齐版）：
// 支持左右双 Y 轴（含 Log/Inverse）、柱状分组/堆叠 + 平滑折线多形状 Symbol 叠加、
// MarkLine/MarkPoint/MarkArea、DataZoom 交互缩略滑块、可翻页图例与双轴同步形变。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

struct ComboBarGeo {
    float slotOffset = 0.f;
    float slotWidth = 0.f;
    double valStart = 0.0;
    double valEnd = 0.0;
    float alpha = 1.f;
    bool valid = false;
    bool isStackCap = true;
};

struct ComboSnapshot {
    double lMin = 0.0, lMax = 100.0;
    double rMin = 0.0, rMax = 100.0;
    bool hasRightAxis = false;
    std::vector<std::vector<ComboBarGeo>> bars;
    std::vector<std::vector<double>> lineVals;
    std::vector<float> seriesAlpha;
};

struct ComboRuntime : ChartRuntimeBase {
    ComboChartProps props;
    NiceScale leftScale;
    NiceScale rightScale;
    ComboSnapshot fromSnap;
    ComboSnapshot toSnap;
    ComboSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredCat = -1;
    DampedValue bandX;
    DampedValue bandAlpha;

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

    size_t categoryCount() const {
        size_t n = props.categories.size();
        for (const auto& s : props.series) n = std::max(n, s.data.size());
        return n;
    }

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.legend.scrollable);
        h.mixInt(static_cast<int>(props.legend.position));
        h.mixBool(props.xAxis.inverse);
        h.mixBool(props.yAxisLeft.inverse);
        h.mixBool(props.yAxisRight.inverse);
        h.mixDouble(props.yAxisLeft.min);
        h.mixDouble(props.yAxisLeft.max);
        h.mixDouble(props.yAxisRight.min);
        h.mixDouble(props.yAxisRight.max);
        h.mixBool(props.dataZoom.enabled);
        h.mixBool(props.dataZoom.slider);
        h.mixInt(static_cast<int64_t>(props.categories.size()));
        for (const auto& c : props.categories) h.mixString(c);
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            const auto& ser = props.series[s];
            h.mixString(ser.name);
            h.mixString(ser.stack);
            h.mixInt(static_cast<int>(ser.kind));
            h.mixInt(ser.yAxisIndex);
            h.mixBool(isHidden(s));
            h.mixBool(ser.smooth);
            h.mixBool(ser.areaFill);
            h.mixBool(ser.dashed);
            h.mixInt(static_cast<int>(ser.symbol));
            h.mixColor(ser.color);
            h.mixInt(static_cast<int64_t>(ser.data.size()));
            for (double v : ser.data) h.mixDouble(v);
        }
        h.mixPalette(props.palette);
        h.mixMarks(props.markLines, props.markPoints, props.markAreas);
        return h.h;
    }

    ComboSnapshot buildTargetSnapshot(NiceScale& outL, NiceScale& outR) {
        ComboSnapshot snap;
        const size_t sc = props.series.size();
        const size_t n = categoryCount();
        snap.bars.resize(sc);
        snap.lineVals.resize(sc);
        snap.seriesAlpha.resize(sc, 1.f);

        zoom.syncInit(props.dataZoom);
        size_t vs = 0, ve = n;
        if (props.dataZoom.enabled && n > 2) zoom.visibleIndexRange(n, vs, ve);
        visStart = vs;
        visEnd = ve;

        std::vector<int> barSlot(sc, -1);
        std::unordered_map<std::wstring, int> stackSlot;
        int slotCount = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (props.series[s].yAxisIndex == 1) snap.hasRightAxis = true;
            if (isHidden(s) || props.series[s].kind != ComboSeriesKind::Bar) continue;
            if (!props.series[s].stack.empty()) {
                auto it = stackSlot.find(props.series[s].stack);
                if (it == stackSlot.end()) {
                    stackSlot[props.series[s].stack] = slotCount;
                    barSlot[s] = slotCount++;
                } else {
                    barSlot[s] = it->second;
                }
            } else {
                barSlot[s] = slotCount++;
            }
        }

        const float usable = 0.64f;
        const float gapR = 0.16f;
        const float denom = slotCount > 0 ? (static_cast<float>(slotCount) + static_cast<float>(slotCount - 1) * gapR) : 1.f;
        const float unitW = usable / std::max(1.f, denom);
        const float stepW = unitW * (1.f + gapR);

        std::unordered_map<std::wstring, std::vector<double>> posAcc;
        std::unordered_map<std::wstring, std::vector<double>> negAcc;
        std::unordered_map<std::wstring, std::vector<int>> posCapSeries;
        std::unordered_map<std::wstring, std::vector<int>> negCapSeries;
        double lLo = std::numeric_limits<double>::infinity(), lHi = -std::numeric_limits<double>::infinity();
        double rLo = std::numeric_limits<double>::infinity(), rHi = -std::numeric_limits<double>::infinity();

        auto expandAxis = [&](int axisIdx, double a, double b) {
            if (axisIdx == 1) { rLo = std::min(rLo, std::min(a, b)); rHi = std::max(rHi, std::max(a, b)); }
            else { lLo = std::min(lLo, std::min(a, b)); lHi = std::max(lHi, std::max(a, b)); }
        };

        for (size_t s = 0; s < sc; ++s) {
            const auto& ser = props.series[s];
            const bool hid = isHidden(s);
            snap.seriesAlpha[s] = hid ? 0.f : 1.f;
            snap.bars[s].resize(n);
            snap.lineVals[s].assign(n, std::numeric_limits<double>::quiet_NaN());
            if (hid) continue;

            if (ser.kind == ComboSeriesKind::Bar) {
                const float offset = -usable * 0.5f + static_cast<float>(barSlot[s]) * stepW;
                const bool stacked = !ser.stack.empty();
                std::vector<double>* pAcc = nullptr;
                std::vector<double>* nAcc = nullptr;
                std::vector<int>* pCap = nullptr;
                std::vector<int>* nCap = nullptr;
                if (stacked) {
                    pAcc = &posAcc[ser.stack];
                    nAcc = &negAcc[ser.stack];
                    pCap = &posCapSeries[ser.stack];
                    nCap = &negCapSeries[ser.stack];
                    if (pAcc->size() < n) pAcc->assign(n, 0.0);
                    if (nAcc->size() < n) nAcc->assign(n, 0.0);
                    if (pCap->size() < n) pCap->assign(n, -1);
                    if (nCap->size() < n) nCap->assign(n, -1);
                }
                for (size_t i = 0; i < ser.data.size() && i < n; ++i) {
                    const double v = ser.data[i];
                    if (!std::isfinite(v)) continue;
                    double v0 = 0.0, v1 = v;
                    if (stacked) {
                        if (v >= 0.0) {
                            v0 = (*pAcc)[i];
                            v1 = v0 + v;
                            (*pAcc)[i] = v1;
                            if (v > 1e-9) (*pCap)[i] = static_cast<int>(s);
                        } else {
                            v0 = (*nAcc)[i];
                            v1 = v0 + v;
                            (*nAcc)[i] = v1;
                            if (v < -1e-9) (*nCap)[i] = static_cast<int>(s);
                        }
                    }
                    snap.bars[s][i] = ComboBarGeo{ offset, unitW, v0, v1, 1.f, true, !stacked };
                    if (i >= vs && i < ve) expandAxis(ser.yAxisIndex, v0, v1);
                }
            } else {
                for (size_t i = 0; i < ser.data.size() && i < n; ++i) {
                    const double v = ser.data[i];
                    if (!std::isfinite(v)) continue;
                    snap.lineVals[s][i] = v;
                    if (i >= vs && i < ve) expandAxis(ser.yAxisIndex, v, v);
                }
            }
        }

        for (const auto& kv : posCapSeries) {
            for (size_t i = 0; i < kv.second.size() && i < n; ++i) {
                const int cs = kv.second[i];
                if (cs >= 0 && static_cast<size_t>(cs) < sc) snap.bars[static_cast<size_t>(cs)][i].isStackCap = true;
            }
        }
        for (const auto& kv : negCapSeries) {
            for (size_t i = 0; i < kv.second.size() && i < n; ++i) {
                const int cs = kv.second[i];
                if (cs >= 0 && static_cast<size_t>(cs) < sc) snap.bars[static_cast<size_t>(cs)][i].isStackCap = true;
            }
        }

        const bool hasL = std::isfinite(lLo) && std::isfinite(lHi);
        outL = computeAxisScale(hasL ? lLo : 0.0, hasL ? lHi : 100.0, props.yAxisLeft,
                                props.yAxisLeft.type == ChartAxisType::Value);
        snap.lMin = outL.min;
        snap.lMax = outL.max;

        if (snap.hasRightAxis) {
            const bool hasR = std::isfinite(rLo) && std::isfinite(rHi);
            outR = computeAxisScale(hasR ? rLo : 0.0, hasR ? rHi : 100.0, props.yAxisRight,
                                    props.yAxisRight.type == ChartAxisType::Value);
            snap.rMin = outR.min;
            snap.rMax = outR.max;
        }
        return snap;
    }

    const ComboSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        ComboSnapshot& cur = curSnap;
        cur.lMin = fromSnap.lMin + (toSnap.lMin - fromSnap.lMin) * t;
        cur.lMax = fromSnap.lMax + (toSnap.lMax - fromSnap.lMax) * t;
        cur.rMin = fromSnap.rMin + (toSnap.rMin - fromSnap.rMin) * t;
        cur.rMax = fromSnap.rMax + (toSnap.rMax - fromSnap.rMax) * t;
        cur.hasRightAxis = toSnap.hasRightAxis;

        const size_t sc = toSnap.seriesAlpha.size();
        cur.bars.resize(sc);
        cur.lineVals.resize(sc);
        cur.seriesAlpha.resize(sc, 1.f);

        for (size_t s = 0; s < sc; ++s) {
            const float a0 = s < fromSnap.seriesAlpha.size() ? fromSnap.seriesAlpha[s] : 0.f;
            cur.seriesAlpha[s] = anim::lerp(a0, toSnap.seriesAlpha[s], t);
            const size_t n = toSnap.bars[s].size();
            cur.bars[s].resize(n);
            cur.lineVals[s].resize(n, std::numeric_limits<double>::quiet_NaN());

            for (size_t i = 0; i < n; ++i) {
                const auto& b1 = toSnap.bars[s][i];
                const bool hasOldB = s < fromSnap.bars.size() && i < fromSnap.bars[s].size() && fromSnap.bars[s][i].valid;
                if (b1.valid || hasOldB) {
                    const auto b0 = hasOldB ? fromSnap.bars[s][i]
                                            : ComboBarGeo{ b1.slotOffset, b1.slotWidth, b1.valStart, b1.valStart, 0.f, true, b1.isStackCap };
                    const auto dst = b1.valid ? b1
                                              : ComboBarGeo{ b0.slotOffset, 0.f, b0.valStart, b0.valStart, 0.f, true, b0.isStackCap };
                    cur.bars[s][i] = ComboBarGeo{
                        anim::lerp(b0.slotOffset, dst.slotOffset, t),
                        anim::lerp(b0.slotWidth, dst.slotWidth, t),
                        b0.valStart + (dst.valStart - b0.valStart) * t,
                        b0.valEnd + (dst.valEnd - b0.valEnd) * t,
                        anim::lerp(b0.alpha, dst.alpha, t),
                        true,
                        b1.valid ? b1.isStackCap : b0.isStackCap,
                    };
                }
                const double lv1 = toSnap.lineVals[s][i];
                const bool hasOldL = s < fromSnap.lineVals.size() && i < fromSnap.lineVals[s].size() &&
                                     std::isfinite(fromSnap.lineVals[s][i]);
                if (std::isfinite(lv1)) {
                    const double lv0 = hasOldL ? fromSnap.lineVals[s][i] : 0.0;
                    cur.lineVals[s][i] = lv0 + (lv1 - lv0) * t;
                } else if (hasOldL && cur.seriesAlpha[s] > 0.01f) {
                    cur.lineVals[s][i] = fromSnap.lineVals[s][i];
                }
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
            toSnap = buildTargetSnapshot(leftScale, rightScale);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
            return;
        }
        if (instantZoom) {
            toSnap = buildTargetSnapshot(leftScale, rightScale);
            fromSnap = toSnap;
            updateClock.active = false;
            return;
        }
        if (h != lastDataHash) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot(leftScale, rightScale);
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
                props.series[i].kind == ComboSeriesKind::Line,
                props.series[i].symbol,
            });
        }
        const bool showSlider = props.dataZoom.enabled && props.dataZoom.slider && categoryCount() > 2;
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme,
                                         legendPage, showSlider);
        legendPage = cachedChrome.legendPage;

        visibleCats.clear();
        for (size_t i = visStart; i < visEnd; ++i) {
            visibleCats.push_back(i < props.categories.size() ? props.categories[i]
                                                              : (L"#" + std::to_wstring(i + 1)));
        }
        cachedFrame = layoutCartesian(cachedChrome.contentRect, props.xAxis, props.yAxisLeft,
                                      toSnap.hasRightAxis ? &props.yAxisRight : nullptr,
                                      visibleCats, nullptr, leftScale,
                                      toSnap.hasRightAxis ? &rightScale : nullptr, false, theme);
    }
};

struct ComboChartVisual : VisualBase {
    std::shared_ptr<ComboRuntime> rt;
};

Size measureComboChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 540.f, 290.f);
}

void drawComboChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const ComboChartVisual*>(raw);
    ComboRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t n = rt.categoryCount();
    const size_t sc = rt.props.series.size();
    const size_t vs = rt.visStart;
    const size_t ve = std::min(rt.visEnd, n);
    const size_t visN = ve > vs ? (ve - vs) : 0;
    if (n == 0 || sc == 0 || visN == 0) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    const float maxStagger = static_cast<float>(staggerDelayMs(static_cast<int>(visN) - 1, rt.props.animation.staggerMs, 200));
    bool animating = false;
    const float lineEnterT = rt.enterClock.progress(nowMs);
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs, maxStagger)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const ComboSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& pr = rt.cachedFrame.plotRect;

    drawCartesianGrid(canvas, rt.cachedFrame, rt.props.xAxis, rt.props.yAxisLeft,
                      cur.hasRightAxis ? &rt.props.yAxisRight : nullptr,
                      rt.visibleCats, nullptr, rt.leftScale,
                      cur.hasRightAxis ? &rt.rightScale : nullptr,
                      cur.lMin, cur.lMax, cur.rMin, cur.rMax, false, true, theme);

    auto yPosAxis = [&](double v, int axisIdx) -> float {
        const NiceScale& scRef = (axisIdx == 1) ? rt.rightScale : rt.leftScale;
        const double lo = (axisIdx == 1) ? cur.rMin : cur.lMin;
        const double hi = (axisIdx == 1) ? cur.rMax : cur.lMax;
        return pr.bottom() - scaleNormalize(v, scRef, lo, hi) * pr.h;
    };

    const float catW = pr.w / static_cast<float>(visN);
    auto catCenterX = [&](size_t globalIdx) -> float {
        const size_t local = globalIdx - vs;
        const size_t slot = rt.props.xAxis.inverse ? (visN - 1 - local) : local;
        return pr.x + (static_cast<float>(slot) + 0.5f) * catW;
    };
    auto mapMarkX = [&](double xv) -> float {
        const float frac = (static_cast<float>(xv) - static_cast<float>(vs) + 0.5f) / static_cast<float>(visN);
        return pr.x + (rt.props.xAxis.inverse ? (1.f - frac) : frac) * pr.w;
    };
    drawMarkAreas(canvas, pr, rt.props.markAreas, rt.leftScale, cur.lMin, cur.lMax, mapMarkX, false, theme);

    int hitSlot = -1;
    int hitCat = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0 && rt.zoom.drag == DataZoomState::Drag::None &&
        pr.contains(rt.pointerWindow)) {
        hitSlot = std::clamp(static_cast<int>((rt.pointerWindow.x - pr.x) / std::max(1.f, catW)), 0,
                             static_cast<int>(visN) - 1);
        const int local = rt.props.xAxis.inverse ? (static_cast<int>(visN) - 1 - hitSlot) : hitSlot;
        hitCat = static_cast<int>(vs) + local;
    }
    rt.hoveredCat = hitCat;

    if (hitSlot >= 0) {
        const float tx = pr.x + static_cast<float>(hitSlot) * catW;
        if (rt.bandAlpha.value < 0.05f) rt.bandX.snap(tx);
        else animating |= rt.bandX.step(tx, 22.f, dt, 0.35f);
        animating |= rt.bandAlpha.step(1.f, 18.f, dt, 0.01f);
    } else {
        animating |= rt.bandAlpha.step(0.f, 16.f, dt, 0.01f);
    }
    if (rt.bandAlpha.value > 0.01f) {
        canvas.fillRect(Rect{ rt.bandX.value, pr.y, catW, pr.h },
                        theme.pointerBand.withAlpha((static_cast<float>(theme.pointerBand.a()) / 255.f) * rt.bandAlpha.value));
    }

    // 1. 柱状系列
    canvas.pushClip(pr.inset(-2.f));
    for (size_t s = 0; s < sc; ++s) {
        const auto& ser = rt.props.series[s];
        if (ser.kind != ComboSeriesKind::Bar) continue;
        const Color baseCol = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);

        for (size_t i = vs; i < ve && i < cur.bars[s].size(); ++i) {
            const auto& g = cur.bars[s][i];
            if (!g.valid || g.alpha <= 0.01f) continue;
            const float delay = static_cast<float>(staggerDelayMs(static_cast<int>(i - vs), rt.props.animation.staggerMs, 200));
            const float ep = rt.enterClock.progress(nowMs, delay);
            const double curEnd = g.valStart + (g.valEnd - g.valStart) * ep;

            const float cx = catCenterX(i);
            const float bx = cx + g.slotOffset * catW;
            const float bw = std::max(1.5f, g.slotWidth * catW);
            const float y0 = yPosAxis(g.valStart, ser.yAxisIndex);
            const float y1 = yPosAxis(curEnd, ser.yAxisIndex);
            const Rect br{ bx, std::min(y0, y1), bw, std::fabs(y1 - y0) };
            if (br.h < 0.5f) continue;

            Color c = (static_cast<int>(i) == hitCat) ? baseCol.adjustLightness(0.05f) : baseCol;
            c = c.withAlpha(g.alpha);
            const bool positive = g.valEnd >= g.valStart;
            const float rad = g.isStackCap ? std::min(ser.borderRadius, std::min(br.w, br.h) * 0.5f) : 0.f;
            Rect drawBr = br;
            if (!g.isStackCap && !rt.updateClock.active && g.alpha >= 0.99f && ep >= 0.99f) {
                if (positive) { drawBr.y -= 0.5f; drawBr.h += 0.5f; }
                else { drawBr.h += 0.5f; }
            }
            const Corners corners = positive ? Corners{ rad, rad, 0.f, 0.f }
                                             : Corners{ 0.f, 0.f, rad, rad };
            if (ser.gradient) {
                if (rad <= 0.5f) canvas.fillRectGradient(drawBr, LinearGradient::vertical(drawBr, c.adjustLightness(0.10f), c.adjustLightness(-0.08f)));
                else canvas.fillRoundRectGradient(drawBr, corners, LinearGradient::vertical(drawBr, c.adjustLightness(0.10f), c.adjustLightness(-0.08f)));
            } else {
                if (rad <= 0.5f) canvas.fillRect(drawBr, c);
                else canvas.fillRoundRect(drawBr, corners, c);
            }
        }
    }
    canvas.popClip();

    // 2. 折线系列
    canvas.pushClip(Rect{ pr.x - 10.f, pr.y - 16.f, pr.w * lineEnterT + 20.f, pr.h + 32.f });
    for (size_t s = 0; s < sc; ++s) {
        const auto& ser = rt.props.series[s];
        if (ser.kind != ComboSeriesKind::Line) continue;
        const float alpha = cur.seriesAlpha[s];
        if (alpha <= 0.01f) continue;

        const Color baseCol = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);
        const float baselineY = yPosAxis(0.0, ser.yAxisIndex);

        std::vector<Point> pts;
        pts.reserve(visN);
        for (size_t i = vs; i < ve && i < cur.lineVals[s].size(); ++i) {
            const double v = cur.lineVals[s][i];
            if (!std::isfinite(v)) continue;
            pts.push_back({ catCenterX(i), yPosAxis(v, ser.yAxisIndex) });
        }
        if (pts.empty()) continue;

        Path strokePath, areaPath;
        buildLineAndAreaPaths(pts, nullptr, baselineY, ser.smooth, 0.42f, LineStepMode::None, strokePath, areaPath);
        if (ser.areaFill && !areaPath.empty()) {
            canvas.fillPathGradient(areaPath, LinearGradient::vertical(pr, baseCol.withAlpha(0.20f * alpha), baseCol.withAlpha(0.01f)));
        }
        if (ser.dashed) canvas.strokePathDashed(strokePath, baseCol.withAlpha(alpha), 2.3f, 6.f, 4.f);
        else canvas.strokePath(strokePath, baseCol.withAlpha(alpha), 2.3f);

        if (ser.showSymbol && ser.symbol != ChartSymbol::None) {
            for (size_t i = vs; i < ve && i < cur.lineVals[s].size(); ++i) {
                const double v = cur.lineVals[s][i];
                if (!std::isfinite(v)) continue;
                const bool isHov = (static_cast<int>(i) == hitCat);
                const float px = catCenterX(i);
                const float py = yPosAxis(v, ser.yAxisIndex);
                const float r = isHov ? 5.f : 3.4f;
                if (isHov) {
                    canvas.fillEllipse(Rect{ px - r - 3.f, py - r - 3.f, (r + 3.f) * 2.f, (r + 3.f) * 2.f },
                                       baseCol.withAlpha(0.22f * alpha));
                }
                drawChartSymbol(canvas, ser.symbol, { px, py }, r, baseCol.withAlpha(alpha),
                                theme.cardBg.withAlpha(alpha), isHov);
            }
        }
    }
    canvas.popClip();

    // 3. MarkLine & DataZoom
    auto resolveComboMark = [&](const ChartMarkLine& ml, bool* ok) -> double {
        *ok = false;
        if (ml.kind == ChartMarkKind::Value) { *ok = true; return ml.value; }
        double sum = 0.0, lo = std::numeric_limits<double>::infinity(), hi = -std::numeric_limits<double>::infinity();
        size_t cnt = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (ml.seriesIndex >= 0 && static_cast<int>(s) != ml.seriesIndex) continue;
            if (rt.isHidden(s)) continue;
            for (size_t i = vs; i < ve && i < rt.props.series[s].data.size(); ++i) {
                const double v = rt.props.series[s].data[i];
                if (!std::isfinite(v)) continue;
                sum += v; lo = std::min(lo, v); hi = std::max(hi, v); ++cnt;
            }
        }
        if (cnt == 0) return 0.0;
        *ok = true;
        if (ml.kind == ChartMarkKind::Average) return sum / static_cast<double>(cnt);
        return ml.kind == ChartMarkKind::Max ? hi : lo;
    };
    drawMarkLines(canvas, pr, rt.props.markLines, resolveComboMark, rt.leftScale, cur.lMin, cur.lMax, mapMarkX, false, theme);

    if (!rt.cachedChrome.dataZoomRect.empty()) {
        static const std::vector<double> kEmpty;
        const std::vector<double>* preview = &kEmpty;
        for (size_t s = 0; s < sc; ++s) {
            if (!rt.isHidden(s) && !rt.props.series[s].data.empty()) { preview = &rt.props.series[s].data; break; }
        }
        rt.zoom.drawSlider(canvas, rt.cachedChrome.dataZoomRect, *preview, theme);
    }

    TooltipContent tip;
    if (rt.props.tooltip.show && hitCat >= 0) {
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = static_cast<size_t>(hitCat) < rt.props.categories.size()
                        ? rt.props.categories[static_cast<size_t>(hitCat)]
                        : (L"#" + std::to_wstring(hitCat + 1));
        for (size_t s = 0; s < sc; ++s) {
            if (rt.isHidden(s) || static_cast<size_t>(hitCat) >= rt.props.series[s].data.size()) continue;
            const double val = rt.props.series[s].data[static_cast<size_t>(hitCat)];
            if (!std::isfinite(val)) continue;
            const ChartAxis& ax = rt.props.series[s].yAxisIndex == 1 ? rt.props.yAxisRight : rt.props.yAxisLeft;
            const std::wstring valStr = rt.props.tooltip.valueFormatter
                                            ? rt.props.tooltip.valueFormatter(static_cast<int>(s), hitCat, val)
                                            : (ax.formatter ? ax.formatter(val) : formatNumber(val, 2));
            tip.rows.push_back(TooltipRow{
                resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark),
                rt.props.series[s].name.empty() ? (L"系列 " + std::to_wstring(s + 1)) : rt.props.series[s].name,
                valStr,
                rt.props.series[s].kind == ComboSeriesKind::Line,
            });
        }
        if (tip.rows.empty()) tip.visible = false;
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void ComboChart(const ComboChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<ComboRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<ComboRuntime>();
    std::shared_ptr<ComboRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<ComboChartVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureComboChart;
    spec.draw = drawComboChart;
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
            if (rt->hoveredCat >= 0 && rt->props.onItemClick && !rt->props.series.empty()) {
                ChartHit hit;
                hit.seriesIndex = 0;
                hit.dataIndex = rt->hoveredCat;
                if (static_cast<size_t>(rt->hoveredCat) < rt->props.categories.size()) {
                    hit.itemName = rt->props.categories[static_cast<size_t>(rt->hoveredCat)];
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
