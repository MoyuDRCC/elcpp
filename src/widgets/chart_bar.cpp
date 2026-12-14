// 柱状图 / 条形图实现（ECharts 全能力对齐版）：
// 支持分组/堆叠/横向条形/正负双向/背景槽/渐变/滚数标签（外侧/柱内/柱内顶）、
// 单柱独立配色、barMaxWidth/barMinHeight、realtimeSort 动态排序柱图（平滑换位动画）、
// MarkLine/MarkPoint/MarkArea、VisualPiece 分段着色与 DataZoom 缩略滑块。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

struct BarGeo {
    float catPos = 0.f;      // 归一化类目顺序位置（realtimeSort 时平滑交换行/列！）
    float slotOffset = 0.f;  // 类目内相对偏移 [-0.5, 0.5]
    float slotWidth = 0.f;   // 占类目总宽比例
    double valStart = 0.0;
    double valEnd = 0.0;
    double rawVal = 0.0;
    float alpha = 1.f;
    bool valid = false;
    bool isStackCap = true;  // 非堆叠柱或堆叠最外端封顶段才绘制外侧圆角
};

struct BarSnapshot {
    double vMin = 0.0;
    double vMax = 100.0;
    std::vector<std::vector<BarGeo>> bars;  // [series][globalCategoryIdx]
    std::vector<size_t> order;              // 显示顺序映射 -> globalCategoryIdx
};

struct BarRuntime : ChartRuntimeBase {
    BarChartProps props;
    NiceScale targetScale;
    BarSnapshot fromSnap;
    BarSnapshot toSnap;
    BarSnapshot curSnap;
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
    float cachedZoomS = -1.f;
    float cachedZoomE = -1.f;
    ChartChrome cachedChrome;
    CartesianFrame cachedFrame;
    std::vector<LegendItemDesc> cachedLegend;
    std::vector<std::wstring> displayCats;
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
        h.mixBool(props.horizontal);
        h.mixBool(props.realtimeSort);
        h.mixFloat(props.barGapRatio);
        h.mixFloat(props.categoryGapRatio);
        h.mixInt(static_cast<int>(props.xAxis.type));
        h.mixBool(props.xAxis.inverse);
        h.mixInt(static_cast<int>(props.yAxis.type));
        h.mixBool(props.yAxis.inverse);
        h.mixDouble(props.yAxis.min);
        h.mixDouble(props.yAxis.max);
        h.mixInt(props.yAxis.splitNumber);
        h.mixBool(props.dataZoom.enabled);
        h.mixBool(props.dataZoom.slider);
        h.mixInt(static_cast<int64_t>(props.categories.size()));
        for (const auto& c : props.categories) h.mixString(c);
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            const auto& ser = props.series[s];
            h.mixString(ser.name);
            h.mixString(ser.stack);
            h.mixBool(isHidden(s));
            h.mixBool(ser.showBackground);
            h.mixBool(ser.gradient);
            h.mixBool(ser.showValues);
            h.mixInt(static_cast<int>(ser.labelPos));
            h.mixFloat(ser.borderRadius);
            h.mixFloat(ser.barMaxWidth);
            h.mixFloat(ser.barMinHeight);
            h.mixColor(ser.color);
            h.mixInt(static_cast<int64_t>(ser.data.size()));
            for (double v : ser.data) h.mixDouble(v);
        }
        h.mixPalette(props.palette);
        h.mixVisualPieces(props.visualPieces);
        h.mixMarks(props.markLines, props.markPoints, props.markAreas);
        return h.h;
    }

    BarSnapshot buildTargetSnapshot(NiceScale& outScale) {
        BarSnapshot snap;
        const size_t sc = props.series.size();
        const size_t n = categoryCount();
        snap.bars.resize(sc);
        for (size_t s = 0; s < sc; ++s) snap.bars[s].resize(n);

        // 计算类目显示顺序（realtimeSort 按首个可见系列值降序排列）
        snap.order.resize(n);
        std::iota(snap.order.begin(), snap.order.end(), size_t{ 0 });
        if (props.realtimeSort && n > 1) {
            int sortSeries = -1;
            for (size_t s = 0; s < sc; ++s) {
                if (!isHidden(s)) { sortSeries = static_cast<int>(s); break; }
            }
            if (sortSeries >= 0) {
                const auto& ref = props.series[static_cast<size_t>(sortSeries)].data;
                std::stable_sort(snap.order.begin(), snap.order.end(), [&](size_t a, size_t b) {
                    const double va = (a < ref.size() && std::isfinite(ref[a])) ? ref[a] : -1e18;
                    const double vb = (b < ref.size() && std::isfinite(ref[b])) ? ref[b] : -1e18;
                    return va > vb;
                });
            }
        }

        zoom.syncInit(props.dataZoom);
        size_t vs = 0, ve = n;
        if (props.dataZoom.enabled && n > 2) zoom.visibleIndexRange(n, vs, ve);
        visStart = vs;
        visEnd = ve;

        // 反查每个全局类目索引在当前可见视口中的顺序位置 rank
        std::vector<int> rankOf(n, -1);
        for (size_t pos = vs; pos < ve; ++pos) {
            rankOf[snap.order[pos]] = static_cast<int>(pos - vs);
        }

        std::vector<int> seriesSlot(sc, -1);
        std::unordered_map<std::wstring, int> stackSlot;
        int slotCount = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (isHidden(s)) continue;
            if (!props.series[s].stack.empty()) {
                auto it = stackSlot.find(props.series[s].stack);
                if (it == stackSlot.end()) {
                    stackSlot[props.series[s].stack] = slotCount;
                    seriesSlot[s] = slotCount++;
                } else {
                    seriesSlot[s] = it->second;
                }
            } else {
                seriesSlot[s] = slotCount++;
            }
        }

        const float usable = std::clamp(1.f - props.categoryGapRatio, 0.25f, 0.92f);
        const float gapR = std::clamp(props.barGapRatio, 0.f, 0.6f);
        const float denom = slotCount > 0
                                ? (static_cast<float>(slotCount) + static_cast<float>(slotCount - 1) * gapR)
                                : 1.f;
        const float unitW = usable / std::max(1.f, denom);
        const float stepW = unitW * (1.f + gapR);

        std::unordered_map<std::wstring, std::vector<double>> posAcc;
        std::unordered_map<std::wstring, std::vector<double>> negAcc;
        std::unordered_map<std::wstring, std::vector<int>> posCapSeries;
        std::unordered_map<std::wstring, std::vector<int>> negCapSeries;
        double dMin = std::numeric_limits<double>::infinity();
        double dMax = -std::numeric_limits<double>::infinity();

        for (size_t s = 0; s < sc; ++s) {
            const auto& ser = props.series[s];
            const bool hid = isHidden(s);
            if (hid) continue;

            const int slot = seriesSlot[s];
            const float offset = -usable * 0.5f + static_cast<float>(slot) * stepW;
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
                const int rk = rankOf[i];
                BarGeo& g = snap.bars[s][i];
                g.catPos = rk >= 0 ? static_cast<float>(rk) : -10.f;
                g.slotOffset = offset;
                g.slotWidth = unitW;
                g.valStart = v0;
                g.valEnd = v1;
                g.rawVal = v;
                g.alpha = rk >= 0 ? 1.f : 0.f;
                g.valid = (rk >= 0);
                g.isStackCap = !stacked;
                if (rk >= 0) {
                    dMin = std::min(dMin, std::min(v0, v1));
                    dMax = std::max(dMax, std::max(v0, v1));
                }
            }
        }

        // 堆叠柱状图仅将每根柱子正/负方向最外端的实际可见段标为封顶圆角，中间拼接处保持直角无缝衔接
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

        const bool hasValid = std::isfinite(dMin) && std::isfinite(dMax);
        const ChartAxis& valAxis = props.horizontal ? props.xAxis : props.yAxis;
        outScale = computeAxisScale(hasValid ? dMin : 0.0, hasValid ? dMax : 100.0, valAxis,
                                    valAxis.type == ChartAxisType::Value);
        snap.vMin = outScale.min;
        snap.vMax = outScale.max;
        return snap;
    }

    const BarSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float globalT = updateClock.progress(nowMs);
        if (globalT >= 1.f) return toSnap;

        BarSnapshot& cur = curSnap;
        cur.vMin = fromSnap.vMin + (toSnap.vMin - fromSnap.vMin) * globalT;
        cur.vMax = fromSnap.vMax + (toSnap.vMax - fromSnap.vMax) * globalT;
        cur.order = toSnap.order;

        const size_t sc = toSnap.bars.size();
        cur.bars.resize(sc);
        for (size_t s = 0; s < sc; ++s) {
            const size_t n = toSnap.bars[s].size();
            cur.bars[s].resize(n);
            for (size_t i = 0; i < n; ++i) {
                const BarGeo& b1 = toSnap.bars[s][i];
                const bool hasOld = s < fromSnap.bars.size() && i < fromSnap.bars[s].size() && fromSnap.bars[s][i].valid;
                if (!b1.valid && !hasOld) { cur.bars[s][i] = BarGeo{}; continue; }

                const BarGeo b0 = hasOld ? fromSnap.bars[s][i]
                                         : BarGeo{ b1.catPos, b1.slotOffset, b1.slotWidth, b1.valStart, b1.valStart, 0.0, 0.f, true, b1.isStackCap };
                const BarGeo dst = b1.valid ? b1
                                            : BarGeo{ b0.catPos, b0.slotOffset, 0.f, b0.valStart, b0.valStart, 0.0, 0.f, true, b0.isStackCap };
                BarGeo& out = cur.bars[s][i];
                out.catPos = anim::lerp(b0.catPos, dst.catPos, globalT);
                out.slotOffset = anim::lerp(b0.slotOffset, dst.slotOffset, globalT);
                out.slotWidth = anim::lerp(b0.slotWidth, dst.slotWidth, globalT);
                out.valStart = b0.valStart + (dst.valStart - b0.valStart) * globalT;
                out.valEnd = b0.valEnd + (dst.valEnd - b0.valEnd) * globalT;
                out.rawVal = b0.rawVal + (dst.rawVal - b0.rawVal) * globalT;
                out.alpha = anim::lerp(b0.alpha, dst.alpha, globalT);
                out.valid = out.alpha > 0.01f;
                out.isStackCap = b1.valid ? b1.isStackCap : b0.isStackCap;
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
                false,
            });
        }
        const bool showSlider = props.dataZoom.enabled && props.dataZoom.slider && categoryCount() > 2;
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme,
                                         legendPage, showSlider);
        legendPage = cachedChrome.legendPage;

        displayCats.clear();
        for (size_t pos = visStart; pos < visEnd && pos < toSnap.order.size(); ++pos) {
            const size_t idx = toSnap.order[pos];
            displayCats.push_back(idx < props.categories.size() ? props.categories[idx]
                                                                : (L"#" + std::to_wstring(idx + 1)));
        }
        cachedFrame = layoutCartesian(cachedChrome.contentRect, props.xAxis, props.yAxis, nullptr,
                                      displayCats, nullptr, targetScale, nullptr, props.horizontal, theme);
    }

    Rect barRectOf(const BarGeo& g, size_t visCount, double vMin, double vMax,
                   float enterProgress, float maxBarW, float minBarH) const {
        const Rect& pr = cachedFrame.plotRect;
        const double curEnd = g.valStart + (g.valEnd - g.valStart) * enterProgress;
        const float r0 = scaleNormalize(g.valStart, targetScale, vMin, vMax);
        const float r1 = scaleNormalize(curEnd, targetScale, vMin, vMax);

        if (!props.horizontal) {
            const float catW = pr.w / static_cast<float>(std::max<size_t>(1, visCount));
            const float posF = props.xAxis.inverse ? (static_cast<float>(visCount) - 1.f - g.catPos) : g.catPos;
            const float catCenter = pr.x + (posF + 0.5f) * catW;
            float w = std::max(1.5f, g.slotWidth * catW);
            float x = catCenter + g.slotOffset * catW;
            if (maxBarW > 0.f && w > maxBarW) {
                x += (w - maxBarW) * 0.5f;
                w = maxBarW;
            }
            const float y0 = pr.bottom() - r0 * pr.h;
            float y1 = pr.bottom() - r1 * pr.h;
            if (minBarH > 0.f && std::fabs(g.rawVal) > 1e-9 && std::fabs(y1 - y0) < minBarH * enterProgress) {
                const float dir = (y1 <= y0) ? -1.f : 1.f;
                y1 = y0 + dir * minBarH * enterProgress;
            }
            return { x, std::min(y0, y1), w, std::fabs(y1 - y0) };
        } else {
            const float catH = pr.h / static_cast<float>(std::max<size_t>(1, visCount));
            const float posF = props.yAxis.inverse ? (static_cast<float>(visCount) - 1.f - g.catPos) : g.catPos;
            const float catCenter = pr.y + (posF + 0.5f) * catH;
            float h = std::max(1.5f, g.slotWidth * catH);
            float y = catCenter + g.slotOffset * catH;
            if (maxBarW > 0.f && h > maxBarW) {
                y += (h - maxBarW) * 0.5f;
                h = maxBarW;
            }
            const float x0 = pr.x + r0 * pr.w;
            float x1 = pr.x + r1 * pr.w;
            if (minBarH > 0.f && std::fabs(g.rawVal) > 1e-9 && std::fabs(x1 - x0) < minBarH * enterProgress) {
                const float dir = (x1 >= x0) ? 1.f : -1.f;
                x1 = x0 + dir * minBarH * enterProgress;
            }
            return { std::min(x0, x1), y, std::fabs(x1 - x0), h };
        }
    }
};

struct BarChartVisual : VisualBase {
    std::shared_ptr<BarRuntime> rt;
};

Size measureBarChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 280.f);
}

void drawBarChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const BarChartVisual*>(raw);
    BarRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t n = rt.categoryCount();
    const size_t sc = rt.props.series.size();
    const size_t visN = rt.visEnd > rt.visStart ? (rt.visEnd - rt.visStart) : 0;
    if (n == 0 || sc == 0 || visN == 0) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    const float maxStagger = static_cast<float>(staggerDelayMs(static_cast<int>(visN) - 1, rt.props.animation.staggerMs, 220));
    bool animating = false;
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs, maxStagger)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const BarSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& pr = rt.cachedFrame.plotRect;

    drawCartesianGrid(canvas, rt.cachedFrame, rt.props.xAxis, rt.props.yAxis, nullptr,
                      rt.displayCats, nullptr, rt.targetScale, nullptr,
                      cur.vMin, cur.vMax, 0.0, 1.0, rt.props.horizontal, true, theme);

    auto mapMarkX = [&](double xv) -> float {
        const float frac = (static_cast<float>(xv) - static_cast<float>(rt.visStart) + 0.5f) / static_cast<float>(visN);
        return pr.x + frac * pr.w;
    };
    drawMarkAreas(canvas, pr, rt.props.markAreas, rt.targetScale, cur.vMin, cur.vMax, mapMarkX, rt.props.horizontal, theme);

    // 悬停可见行/列命中
    int hitSlot = -1;
    int hitCatGlobal = -1;
    int hitSer = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0 && rt.zoom.drag == DataZoomState::Drag::None &&
        pr.contains(rt.pointerWindow)) {
        if (!rt.props.horizontal) {
            const float slotW = pr.w / static_cast<float>(visN);
            hitSlot = std::clamp(static_cast<int>((rt.pointerWindow.x - pr.x) / std::max(1.f, slotW)), 0,
                                 static_cast<int>(visN) - 1);
            if (rt.props.xAxis.inverse) hitSlot = static_cast<int>(visN) - 1 - hitSlot;
        } else {
            const float slotH = pr.h / static_cast<float>(visN);
            hitSlot = std::clamp(static_cast<int>((rt.pointerWindow.y - pr.y) / std::max(1.f, slotH)), 0,
                                 static_cast<int>(visN) - 1);
            if (rt.props.yAxis.inverse) hitSlot = static_cast<int>(visN) - 1 - hitSlot;
        }
        const size_t ordPos = rt.visStart + static_cast<size_t>(hitSlot);
        if (ordPos < cur.order.size()) hitCatGlobal = static_cast<int>(cur.order[ordPos]);
    }

    // 阻尼阴影高亮带
    const float slotExtent = (rt.props.horizontal ? pr.h : pr.w) / static_cast<float>(visN);
    if (hitSlot >= 0) {
        const int drawSlot = (!rt.props.horizontal && rt.props.xAxis.inverse) ||
                                     (rt.props.horizontal && rt.props.yAxis.inverse)
                                 ? (static_cast<int>(visN) - 1 - hitSlot)
                                 : hitSlot;
        const float targetPos = (rt.props.horizontal ? pr.y : pr.x) + static_cast<float>(drawSlot) * slotExtent;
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

    struct PendingBarLabel {
        Point pos;
        Align hAlign;
        Align vAlign;
        double dispVal;
        bool isInt;
        Color color;
    };
    std::vector<PendingBarLabel> pendingLabels;
    pendingLabels.reserve(sc * visN);

    canvas.pushClip(pr.inset(-2.f));

    for (size_t s = 0; s < sc; ++s) {
        const BarSeries& ser = rt.props.series[s];
        const Color seriesColor = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);

        for (size_t i = 0; i < n && i < cur.bars[s].size(); ++i) {
            const BarGeo& g = cur.bars[s][i];
            if (!g.valid || g.alpha <= 0.01f) continue;

            const int stIdx = std::clamp(static_cast<int>(std::round(g.catPos)), 0, static_cast<int>(visN));
            const float delay = static_cast<float>(staggerDelayMs(stIdx, rt.props.animation.staggerMs, 220));
            const float ep = rt.enterClock.progress(nowMs, delay);

            const Rect br = rt.barRectOf(g, visN, cur.vMin, cur.vMax, ep, ser.barMaxWidth, ser.barMinHeight);
            if (br.contains(rt.pointerWindow)) hitSer = static_cast<int>(s);

            if (ser.showBackground && ser.stack.empty()) {
                const Rect track = rt.props.horizontal
                                       ? Rect{ pr.x, br.y, pr.w, br.h }
                                       : Rect{ br.x, pr.y, br.w, br.h };
                canvas.fillRoundRect(track, ser.borderRadius, theme.barTrack.withAlpha(
                                                                   (static_cast<float>(theme.barTrack.a()) / 255.f) * g.alpha));
            }

            // 单柱配色优先级：itemColors[i] > visualPieces > seriesColor
            Color baseColor = seriesColor;
            if (i < ser.itemColors.size() && ser.itemColors[i].a() != 0) baseColor = ser.itemColors[i];
            else if (!rt.props.visualPieces.empty()) baseColor = resolveVisualColor(g.rawVal, rt.props.visualPieces, seriesColor);

            if (ser.showValues && !rt.cachedFrame.compact && g.alpha > 0.1f && ep > 0.08f) {
                const bool pos = g.valEnd >= g.valStart;
                const bool isInt = std::fabs(g.rawVal - std::round(g.rawVal)) < 1e-4;
                const bool inside = (ser.labelPos == BarLabelPos::Inside || ser.labelPos == BarLabelPos::InsideTop) &&
                                    (rt.props.horizontal ? br.w > 28.f : br.h > 18.f);
                const Color lblCol = inside ? Color::rgb(0xFFFFFFu).withAlpha(g.alpha)
                                            : theme.textSecondary.withAlpha(g.alpha);
                if (!rt.props.horizontal) {
                    if (inside) {
                        const float ly = (ser.labelPos == BarLabelPos::InsideTop) ? (br.y + 5.f) : (br.y + br.h * 0.5f);
                        pendingLabels.push_back({ { br.x + br.w * 0.5f, ly }, Align::Center,
                                                  ser.labelPos == BarLabelPos::InsideTop ? Align::Start : Align::Center,
                                                  g.rawVal * ep, isInt, lblCol });
                    } else {
                        pendingLabels.push_back({ { br.x + br.w * 0.5f, pos ? br.y - 4.f : br.bottom() + 4.f },
                                                  Align::Center, pos ? Align::End : Align::Start,
                                                  g.rawVal * ep, isInt, lblCol });
                    }
                } else {
                    if (inside) {
                        const float lx = (ser.labelPos == BarLabelPos::InsideTop) ? (br.right() - 6.f) : (br.x + br.w * 0.5f);
                        pendingLabels.push_back({ { lx, br.y + br.h * 0.5f },
                                                  ser.labelPos == BarLabelPos::InsideTop ? Align::End : Align::Center,
                                                  Align::Center, g.rawVal * ep, isInt, lblCol });
                    } else {
                        pendingLabels.push_back({ { pos ? br.right() + 5.f : br.x - 5.f, br.y + br.h * 0.5f },
                                                  pos ? Align::Start : Align::End, Align::Center,
                                                  g.rawVal * ep, isInt, lblCol });
                    }
                }
            }

            if (br.w < 0.5f || br.h < 0.5f) continue;

            const bool isHoverCat = (static_cast<int>(i) == hitCatGlobal);
            Color fillCol = isHoverCat ? baseColor.adjustLightness(theme.dark ? 0.07f : 0.05f) : baseColor;
            fillCol = fillCol.withAlpha(g.alpha);

            const bool positive = g.valEnd >= g.valStart;
            const float rad = g.isStackCap ? std::min(ser.borderRadius, std::min(br.w, br.h) * 0.5f) : 0.f;
            Rect drawBr = br;
            // 堆叠非封顶层向外延展 0.5px 被上层覆盖，消除浮点坐标抗锯齿导致的细微接缝
            if (!g.isStackCap && !rt.updateClock.active && g.alpha >= 0.99f && ep >= 0.99f) {
                if (!rt.props.horizontal) {
                    if (positive) { drawBr.y -= 0.5f; drawBr.h += 0.5f; }
                    else { drawBr.h += 0.5f; }
                } else {
                    if (positive) { drawBr.w += 0.5f; }
                    else { drawBr.x -= 0.5f; drawBr.w += 0.5f; }
                }
            }
            Corners corners{};
            if (!rt.props.horizontal) {
                corners = positive ? Corners{ rad, rad, 0.f, 0.f } : Corners{ 0.f, 0.f, rad, rad };
            } else {
                corners = positive ? Corners{ 0.f, rad, rad, 0.f } : Corners{ rad, 0.f, 0.f, rad };
            }

            if (ser.gradient) {
                const LinearGradient grad = rt.props.horizontal
                                                ? LinearGradient::horizontal(drawBr, fillCol.adjustLightness(-0.08f), fillCol.adjustLightness(0.10f))
                                                : LinearGradient::vertical(drawBr, fillCol.adjustLightness(0.10f), fillCol.adjustLightness(-0.08f));
                if (rad <= 0.5f) canvas.fillRectGradient(drawBr, grad);
                else canvas.fillRoundRectGradient(drawBr, corners, grad);
            } else {
                if (rad <= 0.5f) canvas.fillRect(drawBr, fillCol);
                else canvas.fillRoundRect(drawBr, corners, fillCol);
            }
        }
    }

    canvas.popClip();

    for (const PendingBarLabel& lb : pendingLabels) {
        const std::wstring lbl = lb.isInt ? formatNumber(std::round(lb.dispVal), 0)
                                          : formatNumber(lb.dispVal, 1);
        drawAlignedText(canvas, lbl, theme.fontValue, lb.pos, lb.hAlign, lb.vAlign, lb.color);
    }

    // MarkLine & MarkPoint
    auto resolveBarMarkVal = [&](const ChartMarkLine& ml, bool* ok) -> double {
        *ok = false;
        if (ml.kind == ChartMarkKind::Value) { *ok = true; return ml.value; }
        double sum = 0.0, lo = std::numeric_limits<double>::infinity(), hi = -std::numeric_limits<double>::infinity();
        size_t cnt = 0;
        for (size_t s = 0; s < sc; ++s) {
            if (ml.seriesIndex >= 0 && static_cast<int>(s) != ml.seriesIndex) continue;
            if (rt.isHidden(s)) continue;
            for (size_t i = 0; i < n && i < cur.bars[s].size(); ++i) {
                if (!cur.bars[s][i].valid) continue;
                const double v = cur.bars[s][i].valEnd;
                sum += v; lo = std::min(lo, v); hi = std::max(hi, v); ++cnt;
            }
        }
        if (cnt == 0) return 0.0;
        *ok = true;
        if (ml.kind == ChartMarkKind::Average) return sum / static_cast<double>(cnt);
        return ml.kind == ChartMarkKind::Max ? hi : lo;
    };
    drawMarkLines(canvas, pr, rt.props.markLines, resolveBarMarkVal, rt.targetScale, cur.vMin, cur.vMax, mapMarkX, rt.props.horizontal, theme);

    if (!rt.props.markPoints.empty() && !rt.enterClock.active) {
        std::vector<ResolvedMarkPoint> resolved;
        for (const auto& mp : rt.props.markPoints) {
            const size_t s = static_cast<size_t>(std::clamp(mp.seriesIndex, 0, static_cast<int>(sc) - 1));
            if (rt.isHidden(s)) continue;
            size_t bestI = n;
            double bestV = (mp.kind == ChartMarkKind::Min) ? std::numeric_limits<double>::infinity()
                                                           : -std::numeric_limits<double>::infinity();
            for (size_t i = 0; i < n && i < cur.bars[s].size(); ++i) {
                if (!cur.bars[s][i].valid) continue;
                const double v = cur.bars[s][i].rawVal;
                if ((mp.kind == ChartMarkKind::Min && v < bestV) ||
                    (mp.kind != ChartMarkKind::Min && v > bestV)) {
                    bestV = v; bestI = i;
                }
            }
            if (bestI < n) {
                const Rect br = rt.barRectOf(cur.bars[s][bestI], visN, cur.vMin, cur.vMax, 1.f,
                                             rt.props.series[s].barMaxWidth, rt.props.series[s].barMinHeight);
                const Color col = mp.color.a() != 0 ? mp.color
                                                    : resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark);
                const Point tipPos = rt.props.horizontal ? Point{ br.right(), br.y + br.h * 0.5f }
                                                         : Point{ br.x + br.w * 0.5f, br.y };
                resolved.push_back({ tipPos, mp.label.empty() ? formatNumber(bestV, 1) : mp.label, col });
            }
        }
        drawMarkPoints(canvas, resolved, theme);
    }

    // DataZoom 滑块
    if (!rt.cachedChrome.dataZoomRect.empty()) {
        static const std::vector<double> kEmpty;
        const std::vector<double>* preview = &kEmpty;
        for (size_t s = 0; s < sc; ++s) {
            if (!rt.isHidden(s) && !rt.props.series[s].data.empty()) { preview = &rt.props.series[s].data; break; }
        }
        rt.zoom.drawSlider(canvas, rt.cachedChrome.dataZoomRect, *preview, theme);
    }

    rt.hoveredCat = hitCatGlobal;
    rt.hoveredSeries = hitSer;

    // 汇总 Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hitCatGlobal >= 0) {
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = static_cast<size_t>(hitCatGlobal) < rt.props.categories.size()
                        ? rt.props.categories[static_cast<size_t>(hitCatGlobal)]
                        : (L"#" + std::to_wstring(hitCatGlobal + 1));
        for (size_t s = 0; s < sc; ++s) {
            if (rt.isHidden(s) || static_cast<size_t>(hitCatGlobal) >= rt.props.series[s].data.size()) continue;
            const double val = rt.props.series[s].data[static_cast<size_t>(hitCatGlobal)];
            if (!std::isfinite(val)) continue;
            const std::wstring valStr = rt.props.tooltip.valueFormatter
                                            ? rt.props.tooltip.valueFormatter(static_cast<int>(s), hitCatGlobal, val)
                                            : formatNumber(val, 2);
            Color col = resolveSeriesColor(s, rt.props.series[s].color, rt.props.palette, theme.dark);
            if (static_cast<size_t>(hitCatGlobal) < rt.props.series[s].itemColors.size() &&
                rt.props.series[s].itemColors[static_cast<size_t>(hitCatGlobal)].a() != 0) {
                col = rt.props.series[s].itemColors[static_cast<size_t>(hitCatGlobal)];
            } else if (!rt.props.visualPieces.empty()) {
                col = resolveVisualColor(val, rt.props.visualPieces, col);
            }
            tip.rows.push_back(TooltipRow{
                col,
                rt.props.series[s].name.empty() ? (L"系列 " + std::to_wstring(s + 1)) : rt.props.series[s].name,
                valStr,
                static_cast<int>(s) == hitSer,
            });
        }
        if (tip.rows.empty()) tip.visible = false;
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void BarChart(const BarChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<BarRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<BarRuntime>();
    std::shared_ptr<BarRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<BarChartVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureBarChart;
    spec.draw = drawBarChart;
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
        const auto act = handleCommonChartPointer(e, *rt, rt->cachedChrome, rt->props.legend);
        if (act == ChartPointerAction::LegendToggled) { rt->syncData(animationNowMs()); return true; }
        if (act == ChartPointerAction::LegendPaged) return true;
        if (act == ChartPointerAction::HoverMoved) return false;
        if (e.type == EventType::PointerDown && e.button == 0) {
            if (rt->hoveredCat >= 0 && rt->props.onItemClick) {
                const int s = rt->hoveredSeries >= 0 ? rt->hoveredSeries : 0;
                const int d = rt->hoveredCat;
                if (static_cast<size_t>(s) < rt->props.series.size()) {
                    ChartHit hit;
                    hit.seriesIndex = s;
                    hit.dataIndex = d;
                    hit.seriesName = rt->props.series[static_cast<size_t>(s)].name;
                    if (static_cast<size_t>(d) < rt->props.categories.size()) {
                        hit.itemName = rt->props.categories[static_cast<size_t>(d)];
                    }
                    if (static_cast<size_t>(d) < rt->props.series[static_cast<size_t>(s)].data.size()) {
                        hit.value = rt->props.series[static_cast<size_t>(s)].data[static_cast<size_t>(d)];
                    }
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
