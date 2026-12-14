// 饼图 / 环形图 / 半环形图 / 南丁格尔玫瑰图 / 嵌套双环图实现（ECharts 全能力对齐版）：
// 支持圆角扇区 borderRadius、扇区描边、任意起止角（半圆饼图）、点击选中径向弹出、
// 矢量斜纹纹理、内外嵌套双环、扇区内部/外部防重叠引导线、可翻页长图例与按名 Diff 平滑合拢。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

struct PieSliceState {
    std::wstring key;
    float startAngle = 0.f;
    float endAngle = 0.f;
    float rRatio = 1.f;
    float alpha = 1.f;
    double value = 0.0;
    double percent = 0.0;
};

struct PieRuntime : ChartRuntimeBase {
    PieChartProps props;
    std::vector<PieSliceState> fromSlices;
    std::vector<PieSliceState> toSlices;
    std::vector<PieSliceState> curSlices;
    std::vector<PieSliceState> innerSlices;  // 嵌套双环内层
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredSlice = -1;
    int hoveredInner = -1;
    std::vector<float> sliceHoverT;
    std::vector<float> sliceSelectT;
    std::vector<uint8_t> selectedMask;
    bool selectedInitialized = false;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    int cachedLegendPage = -1;
    ChartChrome cachedChrome;
    std::vector<LegendItemDesc> cachedLegend;

    float totalSweepRad() const {
        if (std::isfinite(props.endAngleDeg)) {
            float deg = props.endAngleDeg - props.startAngleDeg;
            while (deg <= 0.f) deg += 360.f;
            if (deg > 360.f) deg = 360.f;
            return deg * kDegToRad;
        }
        return kTwoPi;
    }

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.legend.scrollable);
        h.mixInt(static_cast<int>(props.legend.position));
        h.mixFloat(props.innerRadiusRatio);
        h.mixFloat(props.outerRadiusRatio);
        h.mixFloat(props.padAngleDeg);
        h.mixFloat(props.startAngleDeg);
        h.mixFloat(props.endAngleDeg);
        h.mixFloat(props.borderRadius);
        h.mixInt(static_cast<int>(props.roseType));
        h.mixInt(static_cast<int>(props.labelPos));
        h.mixBool(props.showLabels);
        h.mixBool(props.showPercent);
        h.mixBool(props.hatchPattern);
        h.mixInt(static_cast<int64_t>(props.items.size()));
        for (size_t i = 0; i < props.items.size(); ++i) {
            h.mixString(props.items[i].name);
            h.mixDouble(props.items[i].value);
            h.mixColor(props.items[i].color);
            h.mixBool(isHidden(i));
        }
        h.mixInt(static_cast<int64_t>(props.innerItems.size()));
        for (const auto& it : props.innerItems) {
            h.mixString(it.name);
            h.mixDouble(it.value);
            h.mixColor(it.color);
        }
        h.mixPalette(props.palette);
        return h.h;
    }

    std::vector<PieSliceState> buildSlicesFor(const std::vector<PieItem>& src, bool checkHidden,
                                              PieRoseType rose, float padDeg) const {
        const size_t n = src.size();
        std::vector<PieSliceState> out(n);

        double sum = 0.0;
        double maxVal = 0.0;
        int validCount = 0;
        for (size_t i = 0; i < n; ++i) {
            if (checkHidden && isHidden(i)) continue;
            const double v = std::max(0.0, std::isfinite(src[i].value) ? src[i].value : 0.0);
            sum += v;
            maxVal = std::max(maxVal, v);
            if (v > 0.0) ++validCount;
        }

        const float startRad = props.startAngleDeg * kDegToRad;
        const float fullSweep = totalSweepRad();
        const float padRad = validCount > 1 ? (padDeg * kDegToRad) : 0.f;
        float cur = startRad;

        for (size_t i = 0; i < n; ++i) {
            PieSliceState& st = out[i];
            st.key = src[i].name;
            const bool hid = checkHidden && isHidden(i);
            const double v = hid ? 0.0 : std::max(0.0, std::isfinite(src[i].value) ? src[i].value : 0.0);
            st.value = v;
            st.percent = (sum > 0.0) ? (v / sum * 100.0) : 0.0;

            if (hid || v <= 0.0 || sum <= 0.0) {
                st.startAngle = cur;
                st.endAngle = cur;
                st.rRatio = 0.f;
                st.alpha = 0.f;
                continue;
            }

            const float sweep = (rose == PieRoseType::Area)
                                    ? (fullSweep / static_cast<float>(std::max(1, validCount)))
                                    : (static_cast<float>(v / sum) * fullSweep);
            const float actualPad = std::min(padRad, sweep * 0.42f);
            st.startAngle = cur + actualPad * 0.5f;
            st.endAngle = cur + sweep - actualPad * 0.5f;
            cur += sweep;

            if (rose != PieRoseType::None && maxVal > 0.0) {
                const float norm = static_cast<float>(v / maxVal);
                st.rRatio = 0.40f + 0.60f * (rose == PieRoseType::Area ? std::sqrt(norm) : norm);
            } else {
                st.rRatio = 1.f;
            }
            st.alpha = 1.f;
        }
        return out;
    }

    const std::vector<PieSliceState>& sampleSlices(double nowMs) {
        if (!updateClock.active) return toSlices;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSlices;

        const size_t n = toSlices.size();
        curSlices.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const PieSliceState& dst = toSlices[i];
            const PieSliceState src = (i < fromSlices.size())
                                          ? fromSlices[i]
                                          : PieSliceState{ dst.key, dst.startAngle, dst.startAngle, 0.f, 0.f, 0.0, 0.0 };
            curSlices[i].key = dst.key;
            curSlices[i].startAngle = anim::lerp(src.startAngle, dst.startAngle, t);
            curSlices[i].endAngle = anim::lerp(src.endAngle, dst.endAngle, t);
            curSlices[i].rRatio = anim::lerp(src.rRatio, dst.rRatio, t);
            curSlices[i].alpha = anim::lerp(src.alpha, dst.alpha, t);
            curSlices[i].value = src.value + (dst.value - src.value) * t;
            curSlices[i].percent = src.percent + (dst.percent - src.percent) * t;
        }
        return curSlices;
    }

    void syncData(double nowMs) {
        ensureHiddenSize(props.items.size());
        if (!selectedInitialized || selectedMask.size() != props.items.size()) {
            selectedMask.resize(props.items.size(), 0);
            if (!selectedInitialized) {
                for (size_t i = 0; i < props.items.size(); ++i) {
                    if (props.items[i].selected) selectedMask[i] = 1;
                }
                selectedInitialized = true;
            }
        }
        const uint64_t h = computeHash();
        if (!mounted) {
            mounted = true;
            lastDataHash = h;
            toSlices = buildSlicesFor(props.items, true, props.roseType, props.padAngleDeg);
            innerSlices = buildSlicesFor(props.innerItems, false, PieRoseType::None, std::min(1.f, props.padAngleDeg));
            fromSlices = toSlices;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
            return;
        }
        if (h != lastDataHash) {
            const std::vector<PieSliceState> prev = sampleSlices(nowMs);
            lastDataHash = h;
            toSlices = buildSlicesFor(props.items, true, props.roseType, props.padAngleDeg);
            innerSlices = buildSlicesFor(props.innerItems, false, PieRoseType::None, std::min(1.f, props.padAngleDeg));

            std::unordered_map<std::wstring, size_t> prevByName;
            for (size_t i = 0; i < prev.size(); ++i) {
                if (!prev[i].key.empty()) prevByName[prev[i].key] = i;
            }
            fromSlices.resize(toSlices.size());
            for (size_t i = 0; i < toSlices.size(); ++i) {
                auto it = prevByName.find(toSlices[i].key);
                if (it != prevByName.end()) fromSlices[i] = prev[it->second];
                else if (i < prev.size()) fromSlices[i] = prev[i];
                else fromSlices[i] = PieSliceState{ toSlices[i].key, toSlices[i].startAngle, toSlices[i].startAngle,
                                                    0.f, 0.f, 0.0, 0.0 };
            }
            if (props.animation.enabled) {
                updateClock.start(nowMs, props.animation.updateDurationMs, props.animation.easing);
            } else {
                fromSlices = toSlices;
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
        cachedLegend.reserve(props.items.size());
        for (size_t i = 0; i < props.items.size(); ++i) {
            cachedLegend.push_back(LegendItemDesc{
                props.items[i].name.empty() ? (L"项 " + std::to_wstring(i + 1)) : props.items[i].name,
                resolveSeriesColor(i, props.items[i].color, props.palette, theme.dark),
                isHidden(i),
                false,
            });
        }
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme, legendPage, false);
        legendPage = cachedChrome.legendPage;
    }
};

struct PieChartVisual : VisualBase {
    std::shared_ptr<PieRuntime> rt;
};

Size measurePieChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 460.f, 280.f);
}

// 矢量纹理斜线覆盖（对标 ECharts Texture / Decal 饼图，纯跨平台矢量绘制）
void drawSectorHatchOverlay(Canvas& canvas, float cx, float cy, float r1, float startRad, float endRad,
                            float r0, bool dark) {
    const float mid = (startRad + endRad) * 0.5f;
    const float step = 7.f;
    const Color lineCol = dark ? Color::argbV(0x30u, 0xFFFFFFu) : Color::argbV(0x34u, 0x0F172Au);
    const float span = r1 * 1.15f;
    // 用 5~14 条与中分角成 45° 的平行细线在扇区外接圆内绘制质感斜纹（只画在扇区内部半径段）
    const float dirA = mid + 0.7854f;
    const float ux = std::cos(dirA), uy = std::sin(dirA);
    const float nx = -uy, ny = ux;
    const int lines = static_cast<int>(std::ceil(span / step));
    for (int k = -lines; k <= lines; ++k) {
        const float d = static_cast<float>(k) * step;
        if (std::fabs(d) >= r1) continue;
        const float halfLen = std::sqrt(std::max(0.f, r1 * r1 - d * d));
        // 采样两点检测是否在扇区角度与半径内（轻量且无额外离屏层）
        const int segs = 12;
        Point prev{};
        bool inRun = false;
        for (int s = 0; s <= segs; ++s) {
            const float t = -halfLen + (2.f * halfLen) * static_cast<float>(s) / static_cast<float>(segs);
            const Point p{ cx + nx * d + ux * t, cy + ny * d + uy * t };
            const float dist = std::hypot(p.x - cx, p.y - cy);
            float ang = std::atan2(p.y - cy, p.x - cx);
            while (ang < startRad) ang += kTwoPi;
            while (ang >= startRad + kTwoPi) ang -= kTwoPi;
            const bool inside = (dist >= r0 + 1.f && dist <= r1 - 1.f && ang >= startRad && ang <= endRad);
            if (inside) {
                if (inRun) canvas.drawLine(prev, p, lineCol, 1.f);
                prev = p;
                inRun = true;
            } else {
                inRun = false;
            }
        }
    }
}

void drawPieChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const PieChartVisual*>(raw);
    PieRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t n = rt.props.items.size();
    if (n == 0) {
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

    const std::vector<PieSliceState>& cur = rt.sampleSlices(nowMs);
    const Rect& area = rt.cachedChrome.contentRect;
    const float fullSweep = rt.totalSweepRad();
    const bool isSemi = (fullSweep <= kPi + 0.15f);
    const bool showOuterLabels = rt.props.showLabels && rt.props.labelPos == PieLabelPos::Outside &&
                                 !rt.cachedChrome.compact && area.w > 220.f && area.h > 130.f;

    const float labelMarginX = showOuterLabels ? std::min(88.f, area.w * 0.24f) : 12.f;
    const float availR = isSemi
                             ? std::min(std::max(20.f, (area.w - labelMarginX * 2.f) * 0.5f),
                                        std::max(20.f, area.h - 32.f))
                             : std::min(std::max(16.f, (area.w - labelMarginX * 2.f) * 0.5f),
                                        std::max(16.f, (area.h - 24.f) * 0.5f));
    const float baseOuterR = availR * std::clamp(rt.props.outerRadiusRatio, 0.35f, 0.96f);
    const float baseInnerR = baseOuterR * std::clamp(rt.props.innerRadiusRatio, 0.f, 0.85f);
    const float cx = area.x + area.w * 0.5f;
    const float cy = isSemi ? (area.bottom() - std::max(14.f, area.h * 0.12f)) : (area.y + area.h * 0.5f);
    const float startRad = rt.props.startAngleDeg * kDegToRad;

    // 命中检测（外环 + 可选内嵌饼）
    int hitIdx = -1;
    int hitInner = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0 && area.contains(rt.pointerWindow)) {
        const float dx = rt.pointerWindow.x - cx;
        const float dy = rt.pointerWindow.y - cy;
        const float dist = std::hypot(dx, dy);
        float ang = std::atan2(dy, dx);
        while (ang < startRad) ang += kTwoPi;
        while (ang >= startRad + kTwoPi) ang -= kTwoPi;

        if (!rt.innerSlices.empty() && dist <= baseOuterR * rt.props.nestedRadiusRatio + 4.f) {
            for (size_t i = 0; i < rt.innerSlices.size(); ++i) {
                const float sa = startRad + (rt.innerSlices[i].startAngle - startRad) * enterT;
                const float ea = startRad + (rt.innerSlices[i].endAngle - startRad) * enterT;
                if (ang >= sa && ang <= ea) { hitInner = static_cast<int>(i); break; }
            }
        } else if (dist >= baseInnerR - 2.f && dist <= baseOuterR + 14.f) {
            for (size_t i = 0; i < cur.size(); ++i) {
                if (cur[i].alpha < 0.1f) continue;
                const float sa = startRad + (cur[i].startAngle - startRad) * enterT;
                const float ea = startRad + (cur[i].endAngle - startRad) * enterT;
                const float sliceOuter = baseInnerR + (baseOuterR - baseInnerR) * cur[i].rRatio + 12.f;
                if (ang >= sa && ang <= ea && dist <= sliceOuter) { hitIdx = static_cast<int>(i); break; }
            }
        }
    }
    rt.hoveredSlice = hitIdx;
    rt.hoveredInner = hitInner;

    if (rt.sliceHoverT.size() != cur.size()) rt.sliceHoverT.assign(cur.size(), 0.f);
    if (rt.sliceSelectT.size() != cur.size()) rt.sliceSelectT.assign(cur.size(), 0.f);

    // 1. 绘制内嵌饼图（Nested Pies）
    if (!rt.innerSlices.empty()) {
        const float nestedR = baseOuterR * std::clamp(rt.props.nestedRadiusRatio, 0.2f, 0.65f);
        for (size_t i = 0; i < rt.innerSlices.size(); ++i) {
            const auto& sl = rt.innerSlices[i];
            if (sl.alpha <= 0.01f) continue;
            const float sa = startRad + (sl.startAngle - startRad) * enterT;
            const float ea = startRad + (sl.endAngle - startRad) * enterT;
            if (ea - sa < 1e-4f) continue;
            const bool isH = (static_cast<int>(i) == hitInner);
            Color col = resolveSeriesColor(i, rt.props.innerItems[i].color, rt.props.palette, theme.dark);
            if (isH) col = col.adjustLightness(0.06f);
            Path p;
            buildSectorPath(p, cx, cy, 0.f, nestedR + (isH ? 3.f : 0.f), sa, ea, std::min(3.f, rt.props.borderRadius));
            canvas.fillPath(p, col);
            canvas.strokePath(p, theme.cardBg, 1.5f);
            if (enterT > 0.7f && sl.percent >= 8.0) {
                const float mid = (sa + ea) * 0.5f;
                drawAlignedText(canvas, rt.props.innerItems[i].name, theme.fontValue,
                                { cx + std::cos(mid) * nestedR * 0.58f, cy + std::sin(mid) * nestedR * 0.58f },
                                Align::Center, Align::Center, Color::rgb(0xFFFFFFu));
            }
        }
    }

    // 2. 绘制主扇区（圆角 + 选中径向弹出 + 悬停外扩 + 可选描边/斜纹纹理）
    struct LabelItem {
        int idx;
        bool rightSide;
        float anchorX, anchorY, y;
        Color color;
        std::wstring text;
    };
    std::vector<LabelItem> leftLabels, rightLabels;

    for (size_t i = 0; i < cur.size(); ++i) {
        const PieSliceState& sl = cur[i];
        const float targetHov = (static_cast<int>(i) == hitIdx) ? 1.f : 0.f;
        const float targetSel = (i < rt.selectedMask.size() && rt.selectedMask[i]) ? 1.f : 0.f;

        auto stepF = [&](float& val, float target) {
            const float diff = target - val;
            if (std::fabs(diff) > 0.008f) { val += diff * (1.f - std::exp(-16.f * dt)); animating = true; }
            else val = target;
        };
        stepF(rt.sliceHoverT[i], targetHov);
        stepF(rt.sliceSelectT[i], targetSel);

        if (sl.alpha <= 0.01f) continue;
        const float sa = startRad + (sl.startAngle - startRad) * enterT;
        const float ea = startRad + (sl.endAngle - startRad) * enterT;
        if (ea - sa < 1e-4f) continue;

        const float mid = (sa + ea) * 0.5f;
        const float popDist = rt.sliceSelectT[i] * rt.props.selectedOffset;
        const float scx = cx + std::cos(mid) * popDist;
        const float scy = cy + std::sin(mid) * popDist;

        const float r1 = baseInnerR + (baseOuterR - baseInnerR) * sl.rRatio + rt.sliceHoverT[i] * 6.5f;
        const float r0 = baseInnerR;

        Color col = resolveSeriesColor(i, rt.props.items[i].color, rt.props.palette, theme.dark);
        if (hitIdx >= 0 && static_cast<int>(i) != hitIdx) {
            col = col.withAlpha(sl.alpha * 0.58f);
        } else {
            if (rt.sliceHoverT[i] > 0.05f) col = col.adjustLightness(0.05f * rt.sliceHoverT[i]);
            col = col.withAlpha(sl.alpha);
        }

        Path sector;
        buildSectorPath(sector, scx, scy, r0, r1, sa, ea, rt.props.borderRadius);
        canvas.fillPath(sector, col);

        if (rt.props.hatchPattern) {
            drawSectorHatchOverlay(canvas, scx, scy, r1, sa, ea, r0, theme.dark);
        }
        if (rt.props.borderWidth > 0.1f) {
            const Color bc = rt.props.borderColor.a() != 0 ? rt.props.borderColor : theme.cardBg;
            canvas.strokePath(sector, bc.withAlpha(sl.alpha), rt.props.borderWidth);
        }

        // 扇区内部标签（PieLabelPos::Inside）
        if (rt.props.showLabels && rt.props.labelPos == PieLabelPos::Inside && enterT > 0.72f && sl.percent >= 5.0) {
            const float lr = (r0 + r1) * 0.5f;
            const std::wstring txt = rt.props.showPercent ? (formatNumber(sl.percent, 0) + L"%") : rt.props.items[i].name;
            drawAlignedText(canvas, txt, theme.fontValue, { scx + std::cos(mid) * lr, scy + std::sin(mid) * lr },
                            Align::Center, Align::Center, Color::rgb(0xFFFFFFu).withAlpha(sl.alpha));
        }

        // 外侧引导线标签收集
        if (showOuterLabels && enterT > 0.72f && sl.percent >= 2.0) {
            const float cosA = std::cos(mid);
            const float sinA = std::sin(mid);
            const bool right = cosA >= 0.f;
            std::wstring txt = rt.props.items[i].name;
            if (rt.props.showPercent) txt += L" " + formatNumber(sl.percent, 1) + L"%";
            LabelItem li{ static_cast<int>(i), right, scx + cosA * r1, scy + sinA * r1,
                          scy + sinA * (r1 + 14.f), col, std::move(txt) };
            if (right) rightLabels.push_back(std::move(li));
            else leftLabels.push_back(std::move(li));
        }
    }

    // 外部引导线防重叠绘制
    auto resolveAndDrawSide = [&](std::vector<LabelItem>& list, bool rightSide) {
        if (list.empty()) return;
        std::sort(list.begin(), list.end(), [](const LabelItem& a, const LabelItem& b) { return a.y < b.y; });
        constexpr float kMinGap = 16.f;
        const float minY = area.y + 8.f;
        const float maxY = area.bottom() - 8.f;
        for (size_t i = 0; i < list.size(); ++i) {
            list[i].y = std::clamp(list[i].y, minY, maxY);
            if (i > 0 && list[i].y < list[i - 1].y + kMinGap) list[i].y = list[i - 1].y + kMinGap;
        }
        if (list.back().y > maxY) {
            list.back().y = maxY;
            for (int i = static_cast<int>(list.size()) - 2; i >= 0; --i) {
                if (list[static_cast<size_t>(i)].y > list[static_cast<size_t>(i + 1)].y - kMinGap) {
                    list[static_cast<size_t>(i)].y = list[static_cast<size_t>(i + 1)].y - kMinGap;
                }
            }
        }
        const float labelFade = std::clamp((enterT - 0.72f) / 0.28f, 0.f, 1.f);
        const float elbowX = rightSide ? (cx + baseOuterR + 14.f) : (cx - baseOuterR - 14.f);
        for (const auto& li : list) {
            const float ex = rightSide ? std::max(elbowX, li.anchorX + 8.f) : std::min(elbowX, li.anchorX - 8.f);
            const float endPtX = rightSide ? std::min(area.right() - 4.f, ex + 12.f)
                                           : std::max(area.x + 4.f, ex - 12.f);
            const Color lineCol = li.color.withAlpha(0.75f * labelFade);
            const Color txtCol = (li.idx == hitIdx ? theme.textPrimary : theme.textSecondary).withAlpha(labelFade);
            canvas.drawLine({ li.anchorX, li.anchorY }, { ex, li.y }, lineCol, 1.f);
            canvas.drawLine({ ex, li.y }, { endPtX, li.y }, lineCol, 1.f);
            const float textX = rightSide ? (endPtX + 5.f) : (endPtX - 5.f);
            const float availW = rightSide ? std::max(20.f, area.right() - textX) : std::max(20.f, textX - area.x);
            const Rect tr = rightSide ? Rect{ textX, li.y - 9.f, availW, 18.f } : Rect{ area.x, li.y - 9.f, availW, 18.f };
            paintText(canvas, li.text, theme.fontAxis, tr, txtCol, rightSide ? Align::Start : Align::End, false, true);
        }
    };
    if (showOuterLabels) {
        resolveAndDrawSide(rightLabels, true);
        resolveAndDrawSide(leftLabels, false);
    }

    // 环形图中心主副文本（无内嵌饼图时绘制）
    if (rt.innerSlices.empty() && baseInnerR >= 26.f) {
        std::wstring cVal = rt.props.centerValue;
        std::wstring cTit = rt.props.centerTitle;
        if (hitIdx >= 0 && static_cast<size_t>(hitIdx) < cur.size()) {
            cVal = formatNumber(cur[static_cast<size_t>(hitIdx)].percent, 1) + L"%";
            cTit = rt.props.items[static_cast<size_t>(hitIdx)].name;
        }
        if (!cVal.empty() || !cTit.empty()) {
            FontSpec bigFont = theme.fontTitle;
            bigFont.size = std::clamp(baseInnerR * 0.36f, 13.f, 22.f);
            bigFont.tabularNums = true;
            const float textCy = isSemi ? (cy - baseInnerR * 0.42f) : cy;
            if (!cVal.empty() && !cTit.empty()) {
                drawAlignedText(canvas, cVal, bigFont, { cx, textCy - 8.f }, Align::Center, Align::Center, theme.textPrimary);
                drawAlignedText(canvas, cTit, theme.fontAxis, { cx, textCy + 12.f }, Align::Center, Align::Center, theme.textSecondary);
            } else {
                drawAlignedText(canvas, !cVal.empty() ? cVal : cTit, bigFont, { cx, textCy },
                                Align::Center, Align::Center, theme.textPrimary);
            }
        }
    }

    // 阻尼 Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show) {
        if (hitInner >= 0 && static_cast<size_t>(hitInner) < rt.props.innerItems.size()) {
            const auto& it = rt.props.innerItems[static_cast<size_t>(hitInner)];
            const auto& sl = rt.innerSlices[static_cast<size_t>(hitInner)];
            tip.visible = true;
            tip.anchor = rt.pointerWindow;
            tip.title = it.name;
            tip.rows.push_back(TooltipRow{
                resolveSeriesColor(static_cast<size_t>(hitInner), it.color, rt.props.palette, theme.dark),
                L"大类占比", formatNumber(it.value, 1) + L" (" + formatNumber(sl.percent, 1) + L"%)", true,
            });
        } else if (hitIdx >= 0 && static_cast<size_t>(hitIdx) < rt.props.items.size()) {
            const auto& it = rt.props.items[static_cast<size_t>(hitIdx)];
            const auto& sl = rt.toSlices[static_cast<size_t>(hitIdx)];
            tip.visible = true;
            tip.anchor = rt.pointerWindow;
            tip.title = it.name;
            const std::wstring vStr = rt.props.tooltip.valueFormatter
                                          ? rt.props.tooltip.valueFormatter(0, hitIdx, it.value)
                                          : (formatNumber(it.value, 2) + L" (" + formatNumber(sl.percent, 1) + L"%)");
            tip.rows.push_back(TooltipRow{
                resolveSeriesColor(static_cast<size_t>(hitIdx), it.color, rt.props.palette, theme.dark),
                L"数值", vStr, true,
            });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void PieChart(const PieChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<PieRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<PieRuntime>();
    std::shared_ptr<PieRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<PieChartVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measurePieChart;
    spec.draw = drawPieChart;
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
            if (rt->hoveredSlice >= 0) {
                const int d = rt->hoveredSlice;
                if (rt->props.selectedMode != PieSelectedMode::None && static_cast<size_t>(d) < rt->selectedMask.size()) {
                    const uint8_t was = rt->selectedMask[static_cast<size_t>(d)];
                    if (rt->props.selectedMode == PieSelectedMode::Single) {
                        std::fill(rt->selectedMask.begin(), rt->selectedMask.end(), uint8_t{ 0 });
                    }
                    rt->selectedMask[static_cast<size_t>(d)] = was ? 0 : 1;
                    requestRedraw();
                }
                if (rt->props.onItemClick && static_cast<size_t>(d) < rt->props.items.size()) {
                    ChartHit hit;
                    hit.seriesIndex = 0;
                    hit.dataIndex = d;
                    hit.itemName = rt->props.items[static_cast<size_t>(d)].name;
                    hit.value = rt->props.items[static_cast<size_t>(d)].value;
                    rt->props.onItemClick(hit);
                }
                e.stop();
                return true;
            }
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
