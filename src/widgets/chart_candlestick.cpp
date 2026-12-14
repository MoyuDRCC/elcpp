// K 线图 / 蜡烛图实现（ECharts 全能力对齐版）：
// 支持 OHLC 阴阳蜡烛（实心/空心阳线、自定义涨跌配色）、多周期 MA 均线自动计算与图例显隐、
// 联动成交量副图、2D 十字准星与右侧价格胶囊、MarkLine/MarkPoint/MarkArea、DataZoom 滚轮与缩略滑块缩放。
#include "chart_core.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

using namespace chart_detail;

struct CandleGeo {
    double open = 0.0;
    double close = 0.0;
    double low = 0.0;
    double high = 0.0;
    double volume = 0.0;
    bool hasVol = false;
    bool valid = false;
};

struct CandleSnapshot {
    double pMin = 0.0;
    double pMax = 100.0;
    double volMax = 1.0;
    bool hasVolume = false;
    std::vector<CandleGeo> candles;
    std::vector<std::vector<double>> maLines;  // [maIdx][itemIdx]
    std::vector<double> closePreview;
};

struct CandleRuntime : ChartRuntimeBase {
    CandlestickChartProps props;
    NiceScale priceScale;
    CandleSnapshot fromSnap;
    CandleSnapshot toSnap;
    CandleSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredIdx = -1;
    DampedValue crossX;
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
    std::vector<std::wstring> visibleDates;
    Rect priceRect{};
    Rect volumeRect{};
    size_t visStart = 0;
    size_t visEnd = 0;

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.legend.scrollable);
        h.mixInt(static_cast<int>(props.legend.position));
        h.mixColor(props.upColor);
        h.mixColor(props.downColor);
        h.mixBool(props.hollowUp);
        h.mixBool(props.showVolume);
        h.mixBool(props.dataZoom.enabled);
        h.mixBool(props.dataZoom.slider);
        h.mixDouble(props.yAxis.min);
        h.mixDouble(props.yAxis.max);
        h.mixInt(static_cast<int64_t>(props.maPeriods.size()));
        for (size_t k = 0; k < props.maPeriods.size(); ++k) {
            h.mixInt(props.maPeriods[k]);
            h.mixBool(isHidden(k + 1));
        }
        h.mixBool(isHidden(0));
        h.mixInt(static_cast<int64_t>(props.items.size()));
        for (const auto& it : props.items) {
            h.mixString(it.date);
            h.mixDouble(it.open);
            h.mixDouble(it.close);
            h.mixDouble(it.low);
            h.mixDouble(it.high);
            h.mixDouble(it.volume);
        }
        h.mixMarks(props.markLines, props.markPoints, props.markAreas);
        return h.h;
    }

    Color maColorAt(size_t idx, bool dark) const {
        if (idx < props.maColors.size() && props.maColors[idx].a() != 0) return props.maColors[idx];
        static const Color kDefaultMa[4] = {
            Color::rgb(0xF59E0Bu),
            Color::rgb(0x3B82F6u),
            Color::rgb(0xA855F7u),
            Color::rgb(0x06B6D4u),
        };
        if (idx < 4) return dark ? kDefaultMa[idx].adjustLightness(0.08f) : kDefaultMa[idx];
        return chartPaletteColor(idx + 2, dark);
    }

    CandleSnapshot buildTargetSnapshot(NiceScale& outScale) {
        CandleSnapshot snap;
        const size_t n = props.items.size();
        snap.candles.resize(n);
        snap.closePreview.reserve(n);

        zoom.syncInit(props.dataZoom);
        size_t vs = 0, ve = n;
        if (props.dataZoom.enabled && n > 4) zoom.visibleIndexRange(n, vs, ve);
        visStart = vs;
        visEnd = ve;

        double lo = std::numeric_limits<double>::infinity();
        double hi = -std::numeric_limits<double>::infinity();
        double vMax = 0.0;
        bool anyVol = false;

        for (size_t i = 0; i < n; ++i) {
            const auto& it = props.items[i];
            if (!std::isfinite(it.open) || !std::isfinite(it.close) ||
                !std::isfinite(it.low) || !std::isfinite(it.high)) {
                snap.closePreview.push_back(std::numeric_limits<double>::quiet_NaN());
                continue;
            }
            const double realLo = std::min({ it.open, it.close, it.low, it.high });
            const double realHi = std::max({ it.open, it.close, it.low, it.high });
            const bool hv = props.showVolume && std::isfinite(it.volume) && it.volume >= 0.0;
            snap.candles[i] = CandleGeo{ it.open, it.close, realLo, realHi, hv ? it.volume : 0.0, hv, true };
            snap.closePreview.push_back(it.close);
            if (i >= vs && i < ve) {
                if (!isHidden(0)) {
                    lo = std::min(lo, realLo);
                    hi = std::max(hi, realHi);
                }
                if (hv) {
                    anyVol = true;
                    vMax = std::max(vMax, it.volume);
                }
            }
        }

        // 计算移动平均线（MA5 / MA10 / MA20 等）
        const size_t maCount = props.maPeriods.size();
        snap.maLines.resize(maCount);
        for (size_t m = 0; m < maCount; ++m) {
            const int period = std::max(2, props.maPeriods[m]);
            auto& line = snap.maLines[m];
            line.assign(n, std::numeric_limits<double>::quiet_NaN());
            double sum = 0.0;
            int validCnt = 0;
            for (size_t i = 0; i < n; ++i) {
                if (snap.candles[i].valid) {
                    sum += snap.candles[i].close;
                    ++validCnt;
                }
                if (i >= static_cast<size_t>(period)) {
                    const size_t oldIdx = i - static_cast<size_t>(period);
                    if (snap.candles[oldIdx].valid) {
                        sum -= snap.candles[oldIdx].close;
                        --validCnt;
                    }
                }
                if (i + 1 >= static_cast<size_t>(period) && validCnt == period) {
                    const double ma = sum / static_cast<double>(period);
                    line[i] = ma;
                    if (!isHidden(m + 1) && i >= vs && i < ve) {
                        lo = std::min(lo, ma);
                        hi = std::max(hi, ma);
                    }
                }
            }
        }

        if (!std::isfinite(lo) || !std::isfinite(hi)) {
            lo = 0.0;
            hi = 100.0;
        }
        // 给上下各留约 5% 呼吸空间，避免最高/最低影线顶边
        const double pad = std::max((hi - lo) * 0.05, 1e-4);
        outScale = computeAxisScale(lo - pad, hi + pad, props.yAxis, false);
        snap.pMin = outScale.min;
        snap.pMax = outScale.max;
        snap.hasVolume = anyVol;
        snap.volMax = std::max(1.0, vMax * 1.12);
        return snap;
    }

    const CandleSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        CandleSnapshot& cur = curSnap;
        cur.pMin = fromSnap.pMin + (toSnap.pMin - fromSnap.pMin) * t;
        cur.pMax = fromSnap.pMax + (toSnap.pMax - fromSnap.pMax) * t;
        cur.volMax = fromSnap.volMax + (toSnap.volMax - fromSnap.volMax) * t;
        cur.hasVolume = toSnap.hasVolume;
        cur.closePreview = toSnap.closePreview;

        const size_t n = toSnap.candles.size();
        cur.candles.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const auto& c1 = toSnap.candles[i];
            const bool hasOld = i < fromSnap.candles.size() && fromSnap.candles[i].valid;
            if (!c1.valid) {
                cur.candles[i] = CandleGeo{};
                continue;
            }
            const CandleGeo c0 = hasOld ? fromSnap.candles[i]
                                        : CandleGeo{ c1.open, c1.open, c1.open, c1.open, 0.0, c1.hasVol, true };
            cur.candles[i] = CandleGeo{
                c0.open + (c1.open - c0.open) * t,
                c0.close + (c1.close - c0.close) * t,
                c0.low + (c1.low - c0.low) * t,
                c0.high + (c1.high - c0.high) * t,
                c0.volume + (c1.volume - c0.volume) * t,
                c1.hasVol,
                true,
            };
        }

        cur.maLines.resize(toSnap.maLines.size());
        for (size_t m = 0; m < toSnap.maLines.size(); ++m) {
            cur.maLines[m].resize(n, std::numeric_limits<double>::quiet_NaN());
            for (size_t i = 0; i < n; ++i) {
                const double v1 = toSnap.maLines[m][i];
                if (!std::isfinite(v1)) continue;
                const bool hasOld = m < fromSnap.maLines.size() && i < fromSnap.maLines[m].size() &&
                                    std::isfinite(fromSnap.maLines[m][i]);
                const double v0 = hasOld ? fromSnap.maLines[m][i] : v1;
                cur.maLines[m][i] = v0 + (v1 - v0) * t;
            }
        }
        return cur;
    }

    void syncData(double nowMs, bool instantZoom = false) {
        ensureHiddenSize(1 + props.maPeriods.size());
        zoom.syncInit(props.dataZoom);
        const uint64_t h = computeHash();
        if (!mounted) {
            mounted = true;
            lastDataHash = h;
            toSnap = buildTargetSnapshot(priceScale);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
            return;
        }
        if (instantZoom) {
            toSnap = buildTargetSnapshot(priceScale);
            fromSnap = toSnap;
            updateClock.active = false;
            return;
        }
        if (h != lastDataHash) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot(priceScale);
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
        cachedLegend.push_back(LegendItemDesc{ L"K 线", props.upColor, isHidden(0), false });
        for (size_t m = 0; m < props.maPeriods.size(); ++m) {
            cachedLegend.push_back(LegendItemDesc{
                L"MA" + std::to_wstring(std::max(2, props.maPeriods[m])),
                maColorAt(m, theme.dark),
                isHidden(m + 1),
                true,
                ChartSymbol::None,
            });
        }
        const bool showSlider = props.dataZoom.enabled && props.dataZoom.slider && props.items.size() > 4;
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme,
                                         legendPage, showSlider);
        legendPage = cachedChrome.legendPage;

        visibleDates.clear();
        for (size_t i = visStart; i < visEnd && i < props.items.size(); ++i) {
            visibleDates.push_back(props.items[i].date.empty() ? (L"#" + std::to_wstring(i + 1))
                                                               : props.items[i].date);
        }
        cachedFrame = layoutCartesian(cachedChrome.contentRect, props.xAxis, props.yAxis, nullptr,
                                      visibleDates, nullptr, priceScale, nullptr, false, theme);

        const Rect& full = cachedFrame.plotRect;
        if (toSnap.hasVolume && full.h >= 120.f) {
            const float gap = 6.f;
            const float volH = std::max(24.f, full.h * 0.22f);
            priceRect = Rect{ full.x, full.y, full.w, std::max(40.f, full.h - volH - gap) };
            volumeRect = Rect{ full.x, priceRect.bottom() + gap, full.w, volH };
        } else {
            priceRect = full;
            volumeRect = Rect{};
        }
    }
};

struct CandleVisual : VisualBase {
    std::shared_ptr<CandleRuntime> rt;
};

Size measureCandlestickChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 540.f, 290.f);
}

void drawCandlestickChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const CandleVisual*>(raw);
    CandleRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t n = rt.props.items.size();
    const size_t vs = rt.visStart;
    const size_t ve = std::min(rt.visEnd, n);
    const size_t visN = ve > vs ? (ve - vs) : 0;
    if (n == 0 || visN == 0) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    const float maxStagger = static_cast<float>(staggerDelayMs(static_cast<int>(visN) - 1, rt.props.animation.staggerMs, 180));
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

    const CandleSnapshot& cur = rt.sampleSnapshot(nowMs);
    const Rect& pr = rt.priceRect;
    const Rect& vr = rt.volumeRect;

    // 绘制主价格区网格（当开启成交量副图时，把 X 轴标签画在总 plotRect 底部）
    CartesianFrame priceFrame = rt.cachedFrame;
    priceFrame.plotRect = pr;
    ChartAxis xAxisForPrice = rt.props.xAxis;
    if (!vr.empty()) xAxisForPrice.showLabels = false;
    drawCartesianGrid(canvas, priceFrame, xAxisForPrice, rt.props.yAxis, nullptr,
                      rt.visibleDates, nullptr, rt.priceScale, nullptr,
                      cur.pMin, cur.pMax, 0.0, 1.0, false, true, theme);

    const float slotW = pr.w / static_cast<float>(visN);
    auto xOf = [&](size_t globalIdx) -> float {
        return pr.x + (static_cast<float>(globalIdx - vs) + 0.5f) * slotW;
    };
    auto yOf = [&](double v) -> float {
        return pr.bottom() - scaleNormalize(v, rt.priceScale, cur.pMin, cur.pMax) * pr.h;
    };
    auto mapMarkX = [&](double xv) -> float {
        return pr.x + (static_cast<float>(xv) - static_cast<float>(vs) + 0.5f) * slotW;
    };

    // 成交量副图底线与日期标签
    if (!vr.empty()) {
        canvas.drawLine({ vr.x, vr.y }, { vr.right(), vr.y }, theme.gridLine.withAlpha(0.7f), 1.f);
        canvas.drawLine({ vr.x, vr.bottom() }, { vr.right(), vr.bottom() }, theme.axisLine, 1.f);
        if (rt.props.xAxis.show && rt.props.xAxis.showLabels) {
            const int step = std::max(1, rt.cachedFrame.xLabelStep);
            for (size_t i = 0; i < rt.visibleDates.size(); i += static_cast<size_t>(step)) {
                const float cx = vr.x + (static_cast<float>(i) + 0.5f) * slotW;
                drawAlignedText(canvas, rt.visibleDates[i], theme.fontAxis, { cx, vr.bottom() + 6.f },
                                Align::Center, Align::Start, theme.textSecondary);
            }
        }
        drawAlignedText(canvas, L"VOL", theme.fontAxis, { vr.x - 8.f, vr.center().y },
                        Align::End, Align::Center, theme.textMuted);
    }

    drawMarkAreas(canvas, pr, rt.props.markAreas, rt.priceScale, cur.pMin, cur.pMax, mapMarkX, false, theme);

    // 悬停命中
    int hitIdx = -1;
    const Rect hoverZone = vr.empty() ? pr : Rect{ pr.x, pr.y, pr.w, vr.bottom() - pr.y };
    if (rt.pointerInside && rt.hoveredLegend < 0 && rt.zoom.drag == DataZoomState::Drag::None &&
        hoverZone.contains(rt.pointerWindow)) {
        const int local = std::clamp(static_cast<int>((rt.pointerWindow.x - pr.x) / std::max(1.f, slotW)),
                                     0, static_cast<int>(visN) - 1);
        hitIdx = static_cast<int>(vs) + local;
    }
    rt.hoveredIdx = hitIdx;

    // 2D 十字准星（垂直阻尼追随 + 水平价格标尺）
    if (hitIdx >= 0) {
        const float tx = xOf(static_cast<size_t>(hitIdx));
        if (rt.crossAlpha.value < 0.05f) rt.crossX.snap(tx);
        else animating |= rt.crossX.step(tx, 24.f, dt, 0.35f);
        animating |= rt.crossAlpha.step(1.f, 18.f, dt, 0.01f);
    } else {
        animating |= rt.crossAlpha.step(0.f, 16.f, dt, 0.01f);
    }
    if (rt.crossAlpha.value > 0.01f) {
        const Color guide = theme.pointerLine.withAlpha(0.75f * rt.crossAlpha.value);
        Path vLine;
        vLine.moveTo(rt.crossX.value, hoverZone.y).lineTo(rt.crossX.value, hoverZone.bottom());
        canvas.strokePathDashed(vLine, guide, 1.f, 4.f, 3.f);

        if (rt.pointerWindow.y >= pr.y && rt.pointerWindow.y <= pr.bottom()) {
            Path hLine;
            hLine.moveTo(pr.x, rt.pointerWindow.y).lineTo(pr.right(), rt.pointerWindow.y);
            canvas.strokePathDashed(hLine, guide, 1.f, 4.f, 3.f);

            const float frac = std::clamp((pr.bottom() - rt.pointerWindow.y) / std::max(1.f, pr.h), 0.f, 1.f);
            const double hoverPrice = cur.pMin + (cur.pMax - cur.pMin) * frac;
            const std::wstring pLbl = formatNumber(hoverPrice, rt.priceScale.precision + 1);
            const Size sz = measureText(pLbl, theme.fontAxis, 80.f, false);
            const Rect pill{ pr.x - sz.w - 10.f, rt.pointerWindow.y - sz.h * 0.5f - 2.f, sz.w + 8.f, sz.h + 4.f };
            canvas.fillRoundRect(pill, 3.f, theme.textPrimary.withAlpha(0.88f * rt.crossAlpha.value));
            drawAlignedText(canvas, pLbl, theme.fontAxis, pill.center(), Align::Center, Align::Center,
                            theme.cardBg.withAlpha(rt.crossAlpha.value));
        }
    }

    // 1. 绘制 K 线蜡烛主体与影线
    const float bodyW = std::clamp(slotW * 0.64f, 2.f, 22.f);
    if (!rt.isHidden(0)) {
        canvas.pushClip(pr.inset(-2.f));
        for (size_t i = vs; i < ve && i < cur.candles.size(); ++i) {
            const auto& c = cur.candles[i];
            if (!c.valid) continue;

            const float delay = static_cast<float>(staggerDelayMs(static_cast<int>(i - vs), rt.props.animation.staggerMs, 180));
            const float ep = rt.enterClock.progress(nowMs, delay);
            if (ep <= 0.01f) continue;

            const bool isUp = c.close >= c.open;
            const bool isHov = (static_cast<int>(i) == hitIdx);
            Color col = isUp ? rt.props.upColor : rt.props.downColor;
            if (isHov) col = col.adjustLightness(theme.dark ? 0.10f : 0.06f);

            const double curClose = c.open + (c.close - c.open) * ep;
            const double curHigh = c.open + (c.high - c.open) * ep;
            const double curLow = c.open + (c.low - c.open) * ep;

            const float cx = xOf(i);
            const float yO = yOf(c.open);
            const float yC = yOf(curClose);
            const float yH = yOf(curHigh);
            const float yL = yOf(curLow);

            // 上下影线
            const float topBody = std::min(yO, yC);
            const float botBody = std::max(yO, yC);
            if (yH < topBody) canvas.drawLine({ cx, yH }, { cx, topBody }, col, isHov ? 1.6f : 1.15f);
            if (yL > botBody) canvas.drawLine({ cx, botBody }, { cx, yL }, col, isHov ? 1.6f : 1.15f);

            // 实体矩形（十字星保底 1.5px 高度）
            const float bh = std::max(1.5f, botBody - topBody);
            const float bw = isHov ? (bodyW + 1.5f) : bodyW;
            const Rect body{ cx - bw * 0.5f, topBody, bw, bh };
            if (isUp && rt.props.hollowUp && bh > 2.5f && bw > 3.5f) {
                canvas.fillRect(body, theme.cardBg);
                canvas.strokeRoundRect(body, 0.f, col, isHov ? 1.8f : 1.3f);
            } else {
                canvas.fillRect(body, col);
            }
        }
        canvas.popClip();
    }

    // 2. 绘制 MA 移动平均线
    if (!cur.maLines.empty()) {
        canvas.pushClip(Rect{ pr.x - 4.f, pr.y - 4.f, pr.w * lineEnterT + 8.f, pr.h + 8.f });
        for (size_t m = 0; m < cur.maLines.size(); ++m) {
            if (rt.isHidden(m + 1)) continue;
            const Color mCol = rt.maColorAt(m, theme.dark);
            std::vector<Point> pts;
            pts.reserve(visN);
            for (size_t i = vs; i < ve && i < cur.maLines[m].size(); ++i) {
                const double v = cur.maLines[m][i];
                if (!std::isfinite(v)) continue;
                pts.push_back({ xOf(i), yOf(v) });
            }
            if (pts.size() >= 2) {
                Path p;
                Path dummy;
                buildLineAndAreaPaths(pts, nullptr, pr.bottom(), true, 0.35f, LineStepMode::None, p, dummy);
                canvas.strokePath(p, mCol, 1.5f);
            }
        }
        canvas.popClip();
    }

    // 3. 成交量副图柱体
    if (!vr.empty()) {
        canvas.pushClip(vr);
        for (size_t i = vs; i < ve && i < cur.candles.size(); ++i) {
            const auto& c = cur.candles[i];
            if (!c.valid || !c.hasVol || c.volume <= 0.0) continue;
            const float delay = static_cast<float>(staggerDelayMs(static_cast<int>(i - vs), rt.props.animation.staggerMs, 180));
            const float ep = rt.enterClock.progress(nowMs, delay);
            const float h = static_cast<float>(c.volume / cur.volMax) * (vr.h - 3.f) * ep;
            if (h < 0.8f) continue;
            const bool isUp = c.close >= c.open;
            const bool isHov = (static_cast<int>(i) == hitIdx);
            Color col = (isUp ? rt.props.upColor : rt.props.downColor).withAlpha(isHov ? 0.82f : 0.44f);
            const float cx = xOf(i);
            canvas.fillRect(Rect{ cx - bodyW * 0.5f, vr.bottom() - h, bodyW, h }, col);
        }
        canvas.popClip();
    }

    // MarkLine & MarkPoint
    auto resolveCandleMark = [&](const ChartMarkLine& ml, bool* ok) -> double {
        *ok = false;
        if (ml.kind == ChartMarkKind::Value) { *ok = true; return ml.value; }
        double sum = 0.0, loV = std::numeric_limits<double>::infinity(), hiV = -std::numeric_limits<double>::infinity();
        size_t cnt = 0;
        for (size_t i = vs; i < ve && i < cur.candles.size(); ++i) {
            if (!cur.candles[i].valid) continue;
            sum += cur.candles[i].close;
            loV = std::min(loV, cur.candles[i].low);
            hiV = std::max(hiV, cur.candles[i].high);
            ++cnt;
        }
        if (cnt == 0) return 0.0;
        *ok = true;
        if (ml.kind == ChartMarkKind::Average) return sum / static_cast<double>(cnt);
        return ml.kind == ChartMarkKind::Max ? hiV : loV;
    };
    drawMarkLines(canvas, pr, rt.props.markLines, resolveCandleMark, rt.priceScale, cur.pMin, cur.pMax, mapMarkX, false, theme);

    if (!rt.props.markPoints.empty() && !rt.enterClock.active) {
        std::vector<ResolvedMarkPoint> resolved;
        for (const auto& mp : rt.props.markPoints) {
            size_t bestI = n;
            double bestV = (mp.kind == ChartMarkKind::Min) ? std::numeric_limits<double>::infinity()
                                                           : -std::numeric_limits<double>::infinity();
            for (size_t i = vs; i < ve && i < cur.candles.size(); ++i) {
                if (!cur.candles[i].valid) continue;
                const double v = (mp.kind == ChartMarkKind::Min) ? cur.candles[i].low : cur.candles[i].high;
                if ((mp.kind == ChartMarkKind::Min && v < bestV) ||
                    (mp.kind != ChartMarkKind::Min && v > bestV)) {
                    bestV = v;
                    bestI = i;
                }
            }
            if (bestI < n) {
                const Color col = mp.color.a() != 0 ? mp.color
                                                    : (mp.kind == ChartMarkKind::Min ? rt.props.downColor : rt.props.upColor);
                resolved.push_back({ { xOf(bestI), yOf(bestV) },
                                     mp.label.empty() ? formatNumber(bestV, 1) : mp.label, col });
            }
        }
        drawMarkPoints(canvas, resolved, theme);
    }

    // DataZoom 缩略滑块
    if (!rt.cachedChrome.dataZoomRect.empty()) {
        rt.zoom.drawSlider(canvas, rt.cachedChrome.dataZoomRect, cur.closePreview, theme);
    }

    // OHLC 详情 Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hitIdx >= 0 && static_cast<size_t>(hitIdx) < rt.props.items.size()) {
        const auto& it = rt.props.items[static_cast<size_t>(hitIdx)];
        const bool isUp = it.close >= it.open;
        const Color dirCol = isUp ? rt.props.upColor : rt.props.downColor;
        const double chgPct = std::fabs(it.open) > 1e-9 ? ((it.close - it.open) / it.open * 100.0) : 0.0;
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = it.date.empty() ? (L"#" + std::to_wstring(hitIdx + 1)) : it.date;
        tip.rows.push_back({ dirCol, L"开盘", formatTooltipVal(rt.props.tooltip, 0, hitIdx, it.open, 2), false });
        tip.rows.push_back({ dirCol, L"收盘", formatTooltipVal(rt.props.tooltip, 0, hitIdx, it.close, 2), true });
        tip.rows.push_back({ theme.textSecondary, L"最高 / 最低",
                             formatNumber(it.high, 2) + L" / " + formatNumber(it.low, 2), false });
        tip.rows.push_back({ dirCol, L"涨跌幅",
                             (chgPct >= 0.0 ? L"+" : L"") + formatNumber(chgPct, 2) + L"%", true });
        if (rt.props.showVolume && std::isfinite(it.volume) && it.volume >= 0.0) {
            tip.rows.push_back({ dirCol.withAlpha(0.75f), L"成交量", formatNumber(it.volume, 0, true), false });
        }
        for (size_t m = 0; m < cur.maLines.size(); ++m) {
            if (rt.isHidden(m + 1) || static_cast<size_t>(hitIdx) >= cur.maLines[m].size()) continue;
            const double mv = cur.maLines[m][static_cast<size_t>(hitIdx)];
            if (!std::isfinite(mv)) continue;
            tip.rows.push_back({ rt.maColorAt(m, theme.dark),
                                 L"MA" + std::to_wstring(std::max(2, rt.props.maPeriods[m])),
                                 formatNumber(mv, 2), false });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void CandlestickChart(const CandlestickChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<CandleRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<CandleRuntime>();
    std::shared_ptr<CandleRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<CandleVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureCandlestickChart;
    spec.draw = drawCandlestickChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        bool zoomChanged = false;
        const Rect fullPlot = rt->volumeRect.empty()
                                  ? rt->priceRect
                                  : Rect{ rt->priceRect.x, rt->priceRect.y, rt->priceRect.w,
                                          rt->volumeRect.bottom() - rt->priceRect.y };
        if (rt->zoom.handleEvent(e, fullPlot, rt->cachedChrome.dataZoomRect, rt->props.dataZoom, &zoomChanged)) {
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
            if (rt->hoveredIdx >= 0 && static_cast<size_t>(rt->hoveredIdx) < rt->props.items.size() && rt->props.onItemClick) {
                const auto& it = rt->props.items[static_cast<size_t>(rt->hoveredIdx)];
                ChartHit hit;
                hit.seriesIndex = 0;
                hit.dataIndex = rt->hoveredIdx;
                hit.seriesName = L"K 线";
                hit.itemName = it.date;
                hit.value = it.close;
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
