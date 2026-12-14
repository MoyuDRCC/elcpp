// 盒须图 / 箱线图实现（ECharts 全能力对齐版）：
// 支持直接输入五数概括（Min/Q1/Median/Q3/Max）或输入原始样本自动按 Tukey 1.5*IQR 计算五数与异常离群点，
// 支持多系列分组对比、纵向/横向切换、点击图例平滑重排、MarkLine/MarkArea、入场展开与零重组形变动画。
#include "chart_core.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

using namespace chart_detail;

double quantileSorted(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    if (sorted.size() == 1) return sorted[0];
    const double idx = std::clamp(p, 0.0, 1.0) * static_cast<double>(sorted.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = std::min(sorted.size() - 1, lo + 1);
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] + (sorted[hi] - sorted[lo]) * frac;
}

BoxplotItem computeTukeyBox(const std::vector<double>& raw) {
    std::vector<double> vals;
    vals.reserve(raw.size());
    for (double v : raw) {
        if (std::isfinite(v)) vals.push_back(v);
    }
    BoxplotItem out;
    if (vals.empty()) return out;
    std::sort(vals.begin(), vals.end());
    out.q1 = quantileSorted(vals, 0.25);
    out.median = quantileSorted(vals, 0.50);
    out.q3 = quantileSorted(vals, 0.75);
    const double iqr = out.q3 - out.q1;
    const double loFence = out.q1 - 1.5 * iqr;
    const double hiFence = out.q3 + 1.5 * iqr;

    double wMin = out.q1;
    double wMax = out.q3;
    bool foundLo = false;
    for (double v : vals) {
        if (v < loFence || v > hiFence) {
            out.outliers.push_back(v);
        } else {
            if (!foundLo) {
                wMin = v;
                foundLo = true;
            }
            wMax = v;
        }
    }
    out.min = wMin;
    out.max = wMax;
    return out;
}

struct BoxGeo {
    float slotOffset = 0.f;
    float slotWidth = 0.f;
    double min = 0.0;
    double q1 = 0.0;
    double median = 0.0;
    double q3 = 0.0;
    double max = 0.0;
    std::vector<double> outliers;
    float alpha = 1.f;
    bool valid = false;
};

struct BoxSnapshot {
    double vMin = 0.0;
    double vMax = 100.0;
    std::vector<std::vector<BoxGeo>> boxes;  // [series][category]
};

struct BoxplotRuntime : ChartRuntimeBase {
    BoxplotChartProps props;
    NiceScale targetScale;
    BoxSnapshot fromSnap;
    BoxSnapshot toSnap;
    BoxSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredCat = -1;
    int hoveredSeries = -1;
    DampedValue bandPos;
    DampedValue bandAlpha;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    int cachedLegendPage = -1;
    ChartChrome cachedChrome;
    CartesianFrame cachedFrame;
    std::vector<LegendItemDesc> cachedLegend;
    std::vector<std::wstring> displayCats;

    size_t categoryCount() const {
        size_t n = props.categories.size();
        for (const auto& s : props.series) {
            n = std::max(n, s.rawSamples.empty() ? s.items.size() : s.rawSamples.size());
        }
        return n;
    }

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.legend.scrollable);
        h.mixInt(static_cast<int>(props.legend.position));
        h.mixBool(props.horizontal);
        h.mixBool(props.showOutliers);
        h.mixDouble(props.yAxis.min);
        h.mixDouble(props.yAxis.max);
        h.mixDouble(props.xAxis.min);
        h.mixDouble(props.xAxis.max);
        h.mixInt(static_cast<int64_t>(props.categories.size()));
        for (const auto& c : props.categories) h.mixString(c);
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            const auto& ser = props.series[s];
            h.mixString(ser.name);
            h.mixColor(ser.color);
            h.mixBool(isHidden(s));
            if (!ser.rawSamples.empty()) {
                h.mixInt(static_cast<int64_t>(ser.rawSamples.size()));
                for (const auto& samp : ser.rawSamples) {
                    h.mixInt(static_cast<int64_t>(samp.size()));
                    for (double v : samp) h.mixDouble(v);
                }
            } else {
                h.mixInt(static_cast<int64_t>(ser.items.size()));
                for (const auto& it : ser.items) {
                    h.mixDouble(it.min);
                    h.mixDouble(it.q1);
                    h.mixDouble(it.median);
                    h.mixDouble(it.q3);
                    h.mixDouble(it.max);
                    h.mixInt(static_cast<int64_t>(it.outliers.size()));
                    for (double o : it.outliers) h.mixDouble(o);
                }
            }
        }
        h.mixPalette(props.palette);
        h.mixMarks(props.markLines, {}, props.markAreas);
        return h.h;
    }

    BoxSnapshot buildTargetSnapshot(NiceScale& outScale) const {
        BoxSnapshot snap;
        const size_t sc = props.series.size();
        const size_t n = categoryCount();
        snap.boxes.resize(sc);
        for (size_t s = 0; s < sc; ++s) snap.boxes[s].resize(n);

        std::vector<int> visSlot(sc, -1);
        int slotCount = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (!isHidden(s)) visSlot[s] = slotCount++;
        }

        const float usable = 0.64f;
        const float gapR = 0.22f;
        const float denom = slotCount > 0 ? (static_cast<float>(slotCount) + static_cast<float>(slotCount - 1) * gapR) : 1.f;
        const float unitW = usable / std::max(1.f, denom);
        const float stepW = unitW * (1.f + gapR);

        double dMin = std::numeric_limits<double>::infinity();
        double dMax = -std::numeric_limits<double>::infinity();

        for (size_t s = 0; s < sc; ++s) {
            if (isHidden(s)) continue;
            const auto& ser = props.series[s];
            const float offset = -usable * 0.5f + static_cast<float>(visSlot[s]) * stepW;
            const bool useRaw = !ser.rawSamples.empty();
            const size_t cnt = useRaw ? ser.rawSamples.size() : ser.items.size();

            for (size_t i = 0; i < cnt && i < n; ++i) {
                BoxplotItem it = useRaw ? computeTukeyBox(ser.rawSamples[i]) : ser.items[i];
                if (useRaw && ser.rawSamples[i].empty()) continue;
                if (!std::isfinite(it.min) || !std::isfinite(it.q1) || !std::isfinite(it.median) ||
                    !std::isfinite(it.q3) || !std::isfinite(it.max)) {
                    continue;
                }
                BoxGeo g;
                g.slotOffset = offset;
                g.slotWidth = unitW;
                g.min = it.min;
                g.q1 = it.q1;
                g.median = it.median;
                g.q3 = it.q3;
                g.max = it.max;
                g.outliers = std::move(it.outliers);
                g.alpha = 1.f;
                g.valid = true;
                snap.boxes[s][i] = std::move(g);

                dMin = std::min(dMin, it.min);
                dMax = std::max(dMax, it.max);
                if (props.showOutliers) {
                    for (double ov : snap.boxes[s][i].outliers) {
                        if (std::isfinite(ov)) {
                            dMin = std::min(dMin, ov);
                            dMax = std::max(dMax, ov);
                        }
                    }
                }
            }
        }

        const bool hasValid = std::isfinite(dMin) && std::isfinite(dMax);
        const double pad = hasValid ? std::max((dMax - dMin) * 0.06, 1e-4) : 0.0;
        const ChartAxis& valAxis = props.horizontal ? props.xAxis : props.yAxis;
        outScale = computeAxisScale(hasValid ? (dMin - pad) : 0.0, hasValid ? (dMax + pad) : 100.0, valAxis, false);
        snap.vMin = outScale.min;
        snap.vMax = outScale.max;
        return snap;
    }

    const BoxSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        BoxSnapshot& cur = curSnap;
        cur.vMin = fromSnap.vMin + (toSnap.vMin - fromSnap.vMin) * t;
        cur.vMax = fromSnap.vMax + (toSnap.vMax - fromSnap.vMax) * t;
        const size_t sc = toSnap.boxes.size();
        cur.boxes.resize(sc);
        for (size_t s = 0; s < sc; ++s) {
            const size_t n = toSnap.boxes[s].size();
            cur.boxes[s].resize(n);
            for (size_t i = 0; i < n; ++i) {
                const auto& b1 = toSnap.boxes[s][i];
                const bool hasOld = s < fromSnap.boxes.size() && i < fromSnap.boxes[s].size() && fromSnap.boxes[s][i].valid;
                if (!b1.valid && !hasOld) {
                    cur.boxes[s][i] = BoxGeo{};
                    continue;
                }
                const BoxGeo b0 = hasOld ? fromSnap.boxes[s][i]
                                         : BoxGeo{ b1.slotOffset, b1.slotWidth, b1.median, b1.median, b1.median, b1.median, b1.median, {}, 0.f, true };
                const BoxGeo dst = b1.valid ? b1
                                            : BoxGeo{ b0.slotOffset, 0.f, b0.median, b0.median, b0.median, b0.median, b0.median, {}, 0.f, true };
                BoxGeo& o = cur.boxes[s][i];
                o.slotOffset = anim::lerp(b0.slotOffset, dst.slotOffset, t);
                o.slotWidth = anim::lerp(b0.slotWidth, dst.slotWidth, t);
                o.min = b0.min + (dst.min - b0.min) * t;
                o.q1 = b0.q1 + (dst.q1 - b0.q1) * t;
                o.median = b0.median + (dst.median - b0.median) * t;
                o.q3 = b0.q3 + (dst.q3 - b0.q3) * t;
                o.max = b0.max + (dst.max - b0.max) * t;
                o.outliers = dst.outliers;
                o.alpha = anim::lerp(b0.alpha, dst.alpha, t);
                o.valid = o.alpha > 0.01f;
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
            toSnap = buildTargetSnapshot(targetScale);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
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
        if (cachedBounds == bounds && cachedLayoutHash == lastDataHash &&
            cachedDark == theme.dark && cachedLegendPage == legendPage) {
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
                props.series[i].name.empty() ? (L"样本组 " + std::to_wstring(i + 1)) : props.series[i].name,
                resolveSeriesColor(i, props.series[i].color, props.palette, theme.dark),
                isHidden(i),
                false,
            });
        }
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme, legendPage, false);
        legendPage = cachedChrome.legendPage;

        const size_t n = categoryCount();
        displayCats.clear();
        displayCats.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            displayCats.push_back(i < props.categories.size() ? props.categories[i] : (L"#" + std::to_wstring(i + 1)));
        }
        cachedFrame = layoutCartesian(cachedChrome.contentRect, props.xAxis, props.yAxis, nullptr,
                                      displayCats, nullptr, targetScale, nullptr, props.horizontal, theme);
    }
};

struct BoxplotVisual : VisualBase {
    std::shared_ptr<BoxplotRuntime> rt;
};

Size measureBoxplotChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 280.f);
}

void drawBoxplotChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const BoxplotVisual*>(raw);
    BoxplotRuntime& rt = *visual.rt;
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

    const float maxStagger = static_cast<float>(staggerDelayMs(static_cast<int>(n) - 1, rt.props.animation.staggerMs, 180));
    bool animating = false;
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs, maxStagger)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const BoxSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& pr = rt.cachedFrame.plotRect;

    drawCartesianGrid(canvas, rt.cachedFrame, rt.props.xAxis, rt.props.yAxis, nullptr,
                      rt.displayCats, nullptr, rt.targetScale, nullptr,
                      cur.vMin, cur.vMax, 0.0, 1.0, rt.props.horizontal, true, theme);

    auto mapVal = [&](double v) -> float {
        const float norm = scaleNormalize(v, rt.targetScale, cur.vMin, cur.vMax);
        return rt.props.horizontal ? (pr.x + norm * pr.w) : (pr.bottom() - norm * pr.h);
    };
    auto mapMarkX = [&](double xv) -> float {
        const float frac = (static_cast<float>(xv) + 0.5f) / static_cast<float>(n);
        return pr.x + frac * pr.w;
    };
    drawMarkAreas(canvas, pr, rt.props.markAreas, rt.targetScale, cur.vMin, cur.vMax, mapMarkX, rt.props.horizontal, theme);

    // 悬停命中类目
    int hitCat = -1;
    int hitSer = -1;
    const float slotExtent = (rt.props.horizontal ? pr.h : pr.w) / static_cast<float>(n);
    if (rt.pointerInside && rt.hoveredLegend < 0 && pr.contains(rt.pointerWindow)) {
        const float coord = rt.props.horizontal ? (rt.pointerWindow.y - pr.y) : (rt.pointerWindow.x - pr.x);
        hitCat = std::clamp(static_cast<int>(coord / std::max(1.f, slotExtent)), 0, static_cast<int>(n) - 1);
    }

    if (hitCat >= 0) {
        const float targetPos = (rt.props.horizontal ? pr.y : pr.x) + static_cast<float>(hitCat) * slotExtent;
        if (rt.bandAlpha.value < 0.05f) rt.bandPos.snap(targetPos);
        else animating |= rt.bandPos.step(targetPos, 22.f, dt, 0.35f);
        animating |= rt.bandAlpha.step(1.f, 18.f, dt, 0.01f);
    } else {
        animating |= rt.bandAlpha.step(0.f, 16.f, dt, 0.01f);
    }
    if (rt.bandAlpha.value > 0.01f) {
        const Rect band = rt.props.horizontal
                              ? Rect{ pr.x, rt.bandPos.value, pr.w, slotExtent }
                              : Rect{ rt.bandPos.value, pr.y, slotExtent, pr.h };
        canvas.fillRect(band, theme.pointerBand.withAlpha(
                                  (static_cast<float>(theme.pointerBand.a()) / 255.f) * rt.bandAlpha.value));
    }

    // 绘制盒须体 + 离群点
    canvas.pushClip(pr.inset(-4.f));
    for (size_t s = 0; s < sc; ++s) {
        const auto& ser = rt.props.series[s];
        const Color baseCol = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);

        for (size_t i = 0; i < n && i < cur.boxes[s].size(); ++i) {
            const BoxGeo& g = cur.boxes[s][i];
            if (!g.valid || g.alpha <= 0.01f) continue;

            const float delay = static_cast<float>(staggerDelayMs(static_cast<int>(i), rt.props.animation.staggerMs, 180));
            const float ep = rt.enterClock.progress(nowMs, delay);
            if (ep <= 0.01f) continue;

            // 从中位数向外平滑展开盒须
            const double cMin = g.median + (g.min - g.median) * ep;
            const double cQ1 = g.median + (g.q1 - g.median) * ep;
            const double cQ3 = g.median + (g.q3 - g.median) * ep;
            const double cMax = g.median + (g.max - g.median) * ep;

            const float pMin = mapVal(cMin);
            const float pQ1 = mapVal(cQ1);
            const float pMed = mapVal(g.median);
            const float pQ3 = mapVal(cQ3);
            const float pMax = mapVal(cMax);

            const float bw = std::clamp(g.slotWidth * slotExtent, 6.f, ser.maxBoxWidth);
            const float center = (rt.props.horizontal ? pr.y : pr.x) +
                                 (static_cast<float>(i) + 0.5f) * slotExtent +
                                 (g.slotOffset + g.slotWidth * 0.5f) * slotExtent;
            const float halfW = bw * 0.5f;
            const float capHalf = halfW * 0.62f;

            const Rect boxRect = rt.props.horizontal
                                     ? Rect{ std::min(pQ1, pQ3), center - halfW, std::max(1.5f, std::fabs(pQ3 - pQ1)), bw }
                                     : Rect{ center - halfW, std::min(pQ1, pQ3), bw, std::max(1.5f, std::fabs(pQ3 - pQ1)) };
            if (boxRect.inset(-4.f).contains(rt.pointerWindow)) hitSer = static_cast<int>(s);

            const bool isHov = (static_cast<int>(i) == hitCat);
            const Color strokeCol = (isHov ? baseCol.adjustLightness(theme.dark ? 0.10f : 0.05f) : baseCol).withAlpha(g.alpha);
            const float fillAlpha = (isHov ? std::min(0.45f, ser.boxFillOpacity + 0.12f) : ser.boxFillOpacity) * g.alpha;
            const float lw = isHov ? (ser.lineWidth + 0.5f) : ser.lineWidth;

            if (!rt.props.horizontal) {
                // 须线与上下横帽
                canvas.drawLine({ center, pMax }, { center, pQ3 }, strokeCol, lw * 0.85f);
                canvas.drawLine({ center, pQ1 }, { center, pMin }, strokeCol, lw * 0.85f);
                canvas.drawLine({ center - capHalf, pMax }, { center + capHalf, pMax }, strokeCol, lw);
                canvas.drawLine({ center - capHalf, pMin }, { center + capHalf, pMin }, strokeCol, lw);
                // 箱体填充与描边
                canvas.fillRoundRect(boxRect, 2.f, baseCol.withAlpha(fillAlpha));
                canvas.strokeRoundRect(boxRect, 2.f, strokeCol, lw);
                // 中位数加粗线
                canvas.drawLine({ boxRect.x, pMed }, { boxRect.right(), pMed }, strokeCol, lw + 0.8f);
            } else {
                canvas.drawLine({ pMin, center }, { pQ1, center }, strokeCol, lw * 0.85f);
                canvas.drawLine({ pQ3, center }, { pMax, center }, strokeCol, lw * 0.85f);
                canvas.drawLine({ pMin, center - capHalf }, { pMin, center + capHalf }, strokeCol, lw);
                canvas.drawLine({ pMax, center - capHalf }, { pMax, center + capHalf }, strokeCol, lw);
                canvas.fillRoundRect(boxRect, 2.f, baseCol.withAlpha(fillAlpha));
                canvas.strokeRoundRect(boxRect, 2.f, strokeCol, lw);
                canvas.drawLine({ pMed, boxRect.y }, { pMed, boxRect.bottom() }, strokeCol, lw + 0.8f);
            }

            // 异常离群散点
            if (rt.props.showOutliers && ep > 0.65f) {
                const float oa = ((ep - 0.65f) / 0.35f) * g.alpha;
                const Color oStroke = baseCol.withAlpha(oa);
                const Color oFill = theme.cardBg.withAlpha(oa);
                for (double ov : g.outliers) {
                    if (!std::isfinite(ov)) continue;
                    const float pOut = mapVal(ov);
                    const float ox = rt.props.horizontal ? pOut : center;
                    const float oy = rt.props.horizontal ? center : pOut;
                    drawHollowDot(canvas, ox, oy, isHov ? 4.f : 3.2f, 1.5f, oStroke, oFill);
                }
            }
        }
    }
    canvas.popClip();

    // MarkLine
    auto resolveBoxMark = [&](const ChartMarkLine& ml, bool* ok) -> double {
        *ok = false;
        if (ml.kind == ChartMarkKind::Value) { *ok = true; return ml.value; }
        double sum = 0.0, lo = std::numeric_limits<double>::infinity(), hi = -std::numeric_limits<double>::infinity();
        size_t cnt = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (ml.seriesIndex >= 0 && static_cast<int>(s) != ml.seriesIndex) continue;
            if (rt.isHidden(s)) continue;
            for (size_t i = 0; i < n && i < cur.boxes[s].size(); ++i) {
                if (!cur.boxes[s][i].valid) continue;
                sum += cur.boxes[s][i].median;
                lo = std::min(lo, cur.boxes[s][i].min);
                hi = std::max(hi, cur.boxes[s][i].max);
                ++cnt;
            }
        }
        if (cnt == 0) return 0.0;
        *ok = true;
        if (ml.kind == ChartMarkKind::Average) return sum / static_cast<double>(cnt);
        return ml.kind == ChartMarkKind::Max ? hi : lo;
    };
    drawMarkLines(canvas, pr, rt.props.markLines, resolveBoxMark, rt.targetScale, cur.vMin, cur.vMax, mapMarkX, rt.props.horizontal, theme);

    rt.hoveredCat = hitCat;
    rt.hoveredSeries = hitSer;

    // 五数概括 Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hitCat >= 0) {
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = static_cast<size_t>(hitCat) < rt.displayCats.size()
                        ? rt.displayCats[static_cast<size_t>(hitCat)]
                        : (L"#" + std::to_wstring(hitCat + 1));

        // 单系列展开五数明细；多系列每组展示紧凑五数摘要
        size_t visibleSeriesCnt = 0;
        size_t firstVis = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (!rt.isHidden(s) && static_cast<size_t>(hitCat) < rt.toSnap.boxes[s].size() &&
                rt.toSnap.boxes[s][static_cast<size_t>(hitCat)].valid) {
                if (visibleSeriesCnt == 0) firstVis = s;
                ++visibleSeriesCnt;
            }
        }
        if (visibleSeriesCnt == 1) {
            const auto& g = rt.toSnap.boxes[firstVis][static_cast<size_t>(hitCat)];
            const Color col = resolveSeriesColor(firstVis, rt.props.series[firstVis].color, rt.props.palette, theme.dark);
            tip.rows.push_back({ col, L"上限 Max", formatTooltipVal(rt.props.tooltip, static_cast<int>(firstVis), hitCat, g.max, 2), false });
            tip.rows.push_back({ col, L"上四分位 Q3", formatTooltipVal(rt.props.tooltip, static_cast<int>(firstVis), hitCat, g.q3, 2), false });
            tip.rows.push_back({ col, L"中位数 Median", formatTooltipVal(rt.props.tooltip, static_cast<int>(firstVis), hitCat, g.median, 2), true });
            tip.rows.push_back({ col, L"下四分位 Q1", formatTooltipVal(rt.props.tooltip, static_cast<int>(firstVis), hitCat, g.q1, 2), false });
            tip.rows.push_back({ col, L"下限 Min", formatTooltipVal(rt.props.tooltip, static_cast<int>(firstVis), hitCat, g.min, 2), false });
            if (rt.props.showOutliers && !g.outliers.empty()) {
                tip.rows.push_back({ theme.textMuted, L"离群点", std::to_wstring(g.outliers.size()) + L" 个", false });
            }
        } else {
            for (size_t s = 0; s < sc; ++s) {
                if (rt.isHidden(s) || static_cast<size_t>(hitCat) >= rt.toSnap.boxes[s].size()) continue;
                const auto& g = rt.toSnap.boxes[s][static_cast<size_t>(hitCat)];
                if (!g.valid) continue;
                const Color col = resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark);
                const std::wstring sName = rt.props.series[s].name.empty()
                                               ? (L"组 " + std::to_wstring(s + 1))
                                               : rt.props.series[s].name;
                const std::wstring summary = L"中位 " + formatNumber(g.median, 1) + L" (" +
                                             formatNumber(g.q1, 1) + L"–" + formatNumber(g.q3, 1) + L")";
                tip.rows.push_back({ col, sName, summary, static_cast<int>(s) == hitSer });
            }
        }
        if (tip.rows.empty()) tip.visible = false;
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void BoxplotChart(const BoxplotChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<BoxplotRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<BoxplotRuntime>();
    std::shared_ptr<BoxplotRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<BoxplotVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureBoxplotChart;
    spec.draw = drawBoxplotChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        const auto act = handleCommonChartPointer(e, *rt, rt->cachedChrome, rt->props.legend);
        if (act == ChartPointerAction::LegendToggled) { rt->syncData(animationNowMs()); return true; }
        if (act == ChartPointerAction::LegendPaged) return true;
        if (act == ChartPointerAction::HoverMoved) return false;
        if (e.type == EventType::PointerDown && e.button == 0) {
            if (rt->hoveredCat >= 0 && rt->props.onItemClick) {
                const size_t s = static_cast<size_t>(std::max(0, rt->hoveredSeries));
                const size_t d = static_cast<size_t>(rt->hoveredCat);
                if (s < rt->toSnap.boxes.size() && d < rt->toSnap.boxes[s].size() && rt->toSnap.boxes[s][d].valid) {
                    ChartHit hit;
                    hit.seriesIndex = static_cast<int>(s);
                    hit.dataIndex = static_cast<int>(d);
                    hit.seriesName = rt->props.series[s].name;
                    if (d < rt->displayCats.size()) hit.itemName = rt->displayCats[d];
                    hit.value = rt->toSnap.boxes[s][d].median;
                    rt->props.onItemClick(hit);
                    e.stop();
                    return true;
                }
            }
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
