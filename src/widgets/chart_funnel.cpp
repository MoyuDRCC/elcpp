// 漏斗图 / 金字塔图实现（ECharts 全能力对齐版）：
// 支持降序漏斗 / 升序金字塔 / 自定义顺序，左/中/右对齐，柱内与外侧引导线标签，
// 预期 vs 实际双漏斗叠层对比，相邻层转化率标注，点击图例隐藏平滑重排与零重组形变动画。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace el::ui {
namespace {

using namespace chart_detail;

struct FunnelTrap {
    size_t origIdx = 0;
    float y0 = 0.f;        // 归一化高度 [0, 1]
    float y1 = 0.f;
    float topW = 0.f;      // 归一化宽度 [0, 1]
    float botW = 0.f;
    double value = 0.0;
    double refTop = 100.0;
    double prevVal = 0.0;
    float alpha = 1.f;
    bool valid = false;
};

struct FunnelSnapshot {
    std::vector<FunnelTrap> traps;         // 按原始 item 索引存放，便于点击图例隐藏后平滑补位
    std::vector<FunnelTrap> compareTraps;  // 可选预期对比层
};

struct FunnelRuntime : ChartRuntimeBase {
    FunnelChartProps props;
    FunnelSnapshot fromSnap;
    FunnelSnapshot toSnap;
    FunnelSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredIdx = -1;
    std::vector<DampedValue> hoverExpand;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    int cachedLegendPage = -1;
    ChartChrome cachedChrome;
    std::vector<LegendItemDesc> cachedLegend;

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.legend.scrollable);
        h.mixInt(static_cast<int>(props.legend.position));
        h.mixInt(static_cast<int>(props.sort));
        h.mixInt(static_cast<int>(props.align));
        h.mixInt(static_cast<int>(props.labelPos));
        h.mixFloat(props.gap);
        h.mixFloat(props.minWidthRatio);
        h.mixFloat(props.maxWidthRatio);
        h.mixBool(props.showPercent);
        h.mixBool(props.showConversion);
        h.mixInt(static_cast<int64_t>(props.items.size()));
        for (size_t i = 0; i < props.items.size(); ++i) {
            h.mixString(props.items[i].name);
            h.mixDouble(props.items[i].value);
            h.mixColor(props.items[i].color);
            h.mixBool(isHidden(i));
        }
        h.mixInt(static_cast<int64_t>(props.compareItems.size()));
        for (const auto& c : props.compareItems) {
            h.mixString(c.name);
            h.mixDouble(c.value);
            h.mixColor(c.color);
        }
        h.mixPalette(props.palette);
        return h.h;
    }

    void buildLayer(const std::vector<FunnelItem>& list, bool respectHidden, double sharedMax,
                    std::vector<FunnelTrap>& out) const {
        const size_t n = list.size();
        out.assign(n, FunnelTrap{});
        std::vector<size_t> visible;
        visible.reserve(n);
        double maxV = sharedMax;
        for (size_t i = 0; i < n; ++i) {
            if (respectHidden && isHidden(i)) continue;
            const double v = std::max(0.0, list[i].value);
            if (!std::isfinite(v)) continue;
            visible.push_back(i);
            maxV = std::max(maxV, v);
        }
        if (visible.empty()) return;
        if (maxV <= 1e-9) maxV = 1.0;

        if (props.sort == FunnelSort::Descending) {
            std::stable_sort(visible.begin(), visible.end(), [&](size_t a, size_t b) {
                return list[a].value > list[b].value;
            });
        } else if (props.sort == FunnelSort::Ascending) {
            std::stable_sort(visible.begin(), visible.end(), [&](size_t a, size_t b) {
                return list[a].value < list[b].value;
            });
        }

        const size_t k = visible.size();
        const float minW = std::clamp(props.minWidthRatio, 0.f, 0.6f);
        const float maxW = std::clamp(props.maxWidthRatio, minW + 0.15f, 1.f);
        const double refTop = std::max(1e-9, list[visible[0]].value);

        auto widthOf = [&](double v) -> float {
            const float ratio = std::clamp(static_cast<float>(std::max(0.0, v) / maxV), 0.f, 1.f);
            return minW + (maxW - minW) * ratio;
        };

        for (size_t rank = 0; rank < k; ++rank) {
            const size_t idx = visible[rank];
            const double v = std::max(0.0, list[idx].value);
            const float y0 = static_cast<float>(rank) / static_cast<float>(k);
            const float y1 = static_cast<float>(rank + 1) / static_cast<float>(k);

            float tw = 0.f, bw = 0.f;
            if (props.sort == FunnelSort::Ascending) {
                // 金字塔模式：上窄下宽，最顶层顶点收窄到 minW
                bw = widthOf(v);
                tw = (rank == 0) ? minW : widthOf(std::max(0.0, list[visible[rank - 1]].value));
            } else {
                // 标准漏斗：上宽下窄，最底层底边收窄到 minW
                tw = widthOf(v);
                bw = (rank + 1 < k) ? widthOf(std::max(0.0, list[visible[rank + 1]].value)) : minW;
            }

            FunnelTrap tr;
            tr.origIdx = idx;
            tr.y0 = y0;
            tr.y1 = y1;
            tr.topW = tw;
            tr.botW = bw;
            tr.value = v;
            tr.refTop = refTop;
            tr.prevVal = (rank > 0) ? std::max(0.0, list[visible[rank - 1]].value) : v;
            tr.alpha = 1.f;
            tr.valid = true;
            out[idx] = tr;
        }
    }

    FunnelSnapshot buildTargetSnapshot() const {
        FunnelSnapshot snap;
        double sharedMax = 0.0;
        for (size_t i = 0; i < props.items.size(); ++i) {
            if (!isHidden(i) && std::isfinite(props.items[i].value)) sharedMax = std::max(sharedMax, props.items[i].value);
        }
        for (size_t i = 0; i < props.compareItems.size(); ++i) {
            if (!isHidden(i) && std::isfinite(props.compareItems[i].value)) sharedMax = std::max(sharedMax, props.compareItems[i].value);
        }
        buildLayer(props.items, true, sharedMax, snap.traps);
        if (!props.compareItems.empty()) {
            buildLayer(props.compareItems, true, sharedMax, snap.compareTraps);
        }
        return snap;
    }

    static void lerpLayer(const std::vector<FunnelTrap>& a, const std::vector<FunnelTrap>& b,
                          float t, std::vector<FunnelTrap>& out) {
        const size_t n = std::max(a.size(), b.size());
        out.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const bool ha = i < a.size() && a[i].valid;
            const bool hb = i < b.size() && b[i].valid;
            if (!ha && !hb) {
                out[i] = FunnelTrap{};
                continue;
            }
            const FunnelTrap t0 = ha ? a[i] : FunnelTrap{ i, b[i].y0, b[i].y0, 0.f, 0.f, 0.0, b[i].refTop, b[i].prevVal, 0.f, true };
            const FunnelTrap t1 = hb ? b[i] : FunnelTrap{ i, t0.y0, t0.y0, 0.f, 0.f, 0.0, t0.refTop, t0.prevVal, 0.f, true };
            FunnelTrap& o = out[i];
            o.origIdx = i;
            o.y0 = anim::lerp(t0.y0, t1.y0, t);
            o.y1 = anim::lerp(t0.y1, t1.y1, t);
            o.topW = anim::lerp(t0.topW, t1.topW, t);
            o.botW = anim::lerp(t0.botW, t1.botW, t);
            o.value = t0.value + (t1.value - t0.value) * t;
            o.refTop = t0.refTop + (t1.refTop - t0.refTop) * t;
            o.prevVal = t0.prevVal + (t1.prevVal - t0.prevVal) * t;
            o.alpha = anim::lerp(t0.alpha, t1.alpha, t);
            o.valid = o.alpha > 0.01f && (o.y1 - o.y0) > 0.002f;
        }
    }

    const FunnelSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;
        lerpLayer(fromSnap.traps, toSnap.traps, t, curSnap.traps);
        lerpLayer(fromSnap.compareTraps, toSnap.compareTraps, t, curSnap.compareTraps);
        return curSnap;
    }

    void syncData(double nowMs) {
        ensureHiddenSize(std::max(props.items.size(), props.compareItems.size()));
        if (hoverExpand.size() < props.items.size()) hoverExpand.resize(props.items.size());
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
        if (cachedBounds == bounds && cachedLayoutHash == lastDataHash &&
            cachedDark == theme.dark && cachedLegendPage == legendPage) {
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
                props.items[i].name.empty() ? (L"阶段 " + std::to_wstring(i + 1)) : props.items[i].name,
                resolveSeriesColor(i, props.items[i].color, props.palette, theme.dark),
                isHidden(i),
                false,
            });
        }
        cachedChrome = layoutChartChrome(bounds, props.title, props.legend, cachedLegend, theme, legendPage, false);
        legendPage = cachedChrome.legendPage;
    }
};

struct FunnelVisual : VisualBase {
    std::shared_ptr<FunnelRuntime> rt;
};

Size measureFunnelChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 460.f, 260.f);
}

void buildTrapezoidPts(const Rect& plot, const FunnelTrap& tr, FunnelAlign align, float gap,
                       float widthScale, float extraW, Point pts[4]) {
    const float y0 = plot.y + tr.y0 * plot.h + gap * 0.5f;
    const float y1 = std::max(y0 + 1.f, plot.y + tr.y1 * plot.h - gap * 0.5f);
    const float tw = std::max(0.f, tr.topW * plot.w * widthScale + extraW);
    const float bw = std::max(0.f, tr.botW * plot.w * widthScale + extraW);

    auto xSpan = [&](float w, float& lx, float& rx) {
        if (align == FunnelAlign::Left) {
            lx = plot.x;
            rx = plot.x + w;
        } else if (align == FunnelAlign::Right) {
            rx = plot.right();
            lx = plot.right() - w;
        } else {
            const float cx = plot.x + plot.w * 0.5f;
            lx = cx - w * 0.5f;
            rx = cx + w * 0.5f;
        }
    };

    float tl = 0.f, trX = 0.f, bl = 0.f, br = 0.f;
    xSpan(tw, tl, trX);
    xSpan(bw, bl, br);
    pts[0] = { tl, y0 };
    pts[1] = { trX, y0 };
    pts[2] = { br, y1 };
    pts[3] = { bl, y1 };
}

bool pointInTrapezoid(Point p, const Point pts[4]) {
    const float y0 = pts[0].y;
    const float y1 = pts[2].y;
    if (p.y < y0 || p.y > y1 || y1 <= y0) return false;
    const float f = (p.y - y0) / (y1 - y0);
    const float lx = pts[0].x + (pts[3].x - pts[0].x) * f;
    const float rx = pts[1].x + (pts[2].x - pts[1].x) * f;
    return p.x >= lx && p.x <= rx;
}

void drawFunnelChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const FunnelVisual*>(raw);
    FunnelRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    if (rt.props.items.empty()) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    const size_t n = rt.props.items.size();
    const float maxDelay = static_cast<float>(staggerDelayMs(static_cast<int>(n) - 1, rt.props.animation.staggerMs, 180));
    bool animating = false;
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs, maxDelay)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const FunnelSnapshot& cur = rt.sampleSnapshot(nowMs);

    // 根据标签位置预留左右留白
    Rect plot = rt.cachedChrome.contentRect.inset(8.f);
    if (rt.props.labelPos == FunnelLabelPos::Right || rt.props.showConversion) {
        const float reserve = std::min(118.f, plot.w * 0.30f);
        plot.w = std::max(40.f, plot.w - reserve);
    } else if (rt.props.labelPos == FunnelLabelPos::Left) {
        const float reserve = std::min(118.f, plot.w * 0.30f);
        plot.x += reserve;
        plot.w = std::max(40.f, plot.w - reserve);
    }

    const bool hasCompare = !cur.compareTraps.empty();

    // 命中测试（先测主层，再测对比层）
    int hit = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0) {
        for (size_t i = 0; i < cur.traps.size(); ++i) {
            if (!cur.traps[i].valid) continue;
            Point pts[4];
            buildTrapezoidPts(plot, cur.traps[i], rt.props.align, rt.props.gap,
                              hasCompare ? 0.74f : 1.f, 0.f, pts);
            if (pointInTrapezoid(rt.pointerWindow, pts)) {
                hit = static_cast<int>(i);
                break;
            }
        }
        if (hit < 0 && hasCompare) {
            for (size_t i = 0; i < cur.compareTraps.size(); ++i) {
                if (!cur.compareTraps[i].valid) continue;
                Point pts[4];
                buildTrapezoidPts(plot, cur.compareTraps[i], rt.props.align, rt.props.gap, 1.f, 0.f, pts);
                if (pointInTrapezoid(rt.pointerWindow, pts)) {
                    hit = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    rt.hoveredIdx = hit;

    // 1. 若有预期对比层，先绘制外层半透明漏斗
    if (hasCompare) {
        for (size_t i = 0; i < cur.compareTraps.size(); ++i) {
            const auto& tr = cur.compareTraps[i];
            if (!tr.valid) continue;
            const float delay = static_cast<float>(staggerDelayMs(static_cast<int>(i), rt.props.animation.staggerMs, 180));
            const float ep = rt.enterClock.progress(nowMs, delay);
            if (ep <= 0.01f) continue;

            Point pts[4];
            buildTrapezoidPts(plot, tr, rt.props.align, rt.props.gap, ep, 0.f, pts);
            Path p;
            p.moveTo(pts[0].x, pts[0].y).lineTo(pts[1].x, pts[1].y)
                .lineTo(pts[2].x, pts[2].y).lineTo(pts[3].x, pts[3].y).close();
            const Color baseCol = resolveSeriesColor(i, i < rt.props.compareItems.size() ? rt.props.compareItems[i].color : Color{ 0u },
                                                     rt.props.palette, theme.dark);
            const bool isHov = (static_cast<int>(i) == hit);
            canvas.fillPath(p, baseCol.withAlpha((isHov ? 0.56f : 0.40f) * tr.alpha * ep));
        }
    }

    // 2. 绘制主漏斗层 + 标签
    for (size_t i = 0; i < cur.traps.size(); ++i) {
        const auto& tr = cur.traps[i];
        if (!tr.valid) continue;

        const bool isHov = (static_cast<int>(i) == hit);
        const float targetExp = isHov ? 6.f : 0.f;
        if (i < rt.hoverExpand.size()) {
            animating |= rt.hoverExpand[i].step(targetExp, 18.f, dt, 0.1f);
        }
        const float expW = i < rt.hoverExpand.size() ? rt.hoverExpand[i].value : 0.f;

        const float delay = static_cast<float>(staggerDelayMs(static_cast<int>(i), rt.props.animation.staggerMs, 180));
        const float ep = rt.enterClock.progress(nowMs, delay);
        if (ep <= 0.01f) continue;

        const float scale = (hasCompare ? 0.74f : 1.f) * ep;
        Point pts[4];
        buildTrapezoidPts(plot, tr, rt.props.align, rt.props.gap, scale, expW, pts);

        Path p;
        p.moveTo(pts[0].x, pts[0].y).lineTo(pts[1].x, pts[1].y)
            .lineTo(pts[2].x, pts[2].y).lineTo(pts[3].x, pts[3].y).close();

        Color baseCol = resolveSeriesColor(i, i < rt.props.items.size() ? rt.props.items[i].color : Color{ 0u },
                                           rt.props.palette, theme.dark);
        if (isHov) baseCol = baseCol.adjustLightness(theme.dark ? 0.08f : 0.05f);
        const float a = (hasCompare ? 0.92f : 0.96f) * tr.alpha * ep;

        const Rect gradBox{ std::min(pts[0].x, pts[3].x), pts[0].y,
                            std::max(pts[1].x, pts[2].x) - std::min(pts[0].x, pts[3].x),
                            std::max(1.f, pts[2].y - pts[0].y) };
        canvas.fillPathGradient(p, LinearGradient::vertical(
                                       gradBox, baseCol.adjustLightness(0.06f).withAlpha(a),
                                       baseCol.adjustLightness(-0.04f).withAlpha(a)));
        if (hasCompare || isHov) {
            canvas.strokePath(p, theme.cardBg.withAlpha(a), hasCompare ? 1.6f : 1.2f);
        }

        // 标签文字
        if (ep > 0.45f) {
            const float midY = (pts[0].y + pts[2].y) * 0.5f;
            const float midLX = (pts[0].x + pts[3].x) * 0.5f;
            const float midRX = (pts[1].x + pts[2].x) * 0.5f;
            const float midW = midRX - midLX;
            const float rowH = pts[2].y - pts[0].y;
            const double pct = tr.refTop > 1e-9 ? (tr.value / tr.refTop * 100.0) : 0.0;
            const std::wstring name = i < rt.props.items.size() ? rt.props.items[i].name : L"";
            std::wstring text = name;
            if (rt.props.showPercent) {
                if (!text.empty()) text += L" ";
                text += formatNumber(pct, 0) + L"%";
            }

            if (rt.props.labelPos == FunnelLabelPos::Inside && rowH >= 16.f && midW >= 34.f) {
                const Color txtCol = isLightColor(baseCol) ? Color::rgb(0x1E293Bu).withAlpha(a)
                                                           : Color::rgb(0xFFFFFFu).withAlpha(a);
                drawAlignedText(canvas, text, theme.fontValue, { (midLX + midRX) * 0.5f, midY },
                                Align::Center, Align::Center, txtCol);
            } else if (rt.props.labelPos == FunnelLabelPos::Right) {
                const float lineEnd = plot.right() + 14.f;
                canvas.drawLine({ midRX + 2.f, midY }, { lineEnd, midY }, baseCol.withAlpha(0.75f * ep), 1.f);
                drawAlignedText(canvas, text, theme.fontAxis, { lineEnd + 5.f, midY },
                                Align::Start, Align::Center, theme.textPrimary.withAlpha(ep));
            } else if (rt.props.labelPos == FunnelLabelPos::Left) {
                const float lineEnd = plot.x - 14.f;
                canvas.drawLine({ midLX - 2.f, midY }, { lineEnd, midY }, baseCol.withAlpha(0.75f * ep), 1.f);
                drawAlignedText(canvas, text, theme.fontAxis, { lineEnd - 5.f, midY },
                                Align::End, Align::Center, theme.textPrimary.withAlpha(ep));
            }

            if (rt.props.showConversion && rt.props.labelPos == FunnelLabelPos::Inside &&
                tr.prevVal > 1e-9 && std::fabs(tr.value - tr.prevVal) > 1e-6) {
                const double stepPct = tr.value / tr.prevVal * 100.0;
                const float lineEnd = plot.right() + 12.f;
                canvas.drawLine({ midRX + 3.f, midY }, { lineEnd, midY }, theme.axisLine.withAlpha(0.8f * ep), 1.f);
                drawAlignedText(canvas, L"转化 " + formatNumber(stepPct, 1) + L"%", theme.fontAxis,
                                { lineEnd + 4.f, midY }, Align::Start, Align::Center, theme.textSecondary.withAlpha(ep));
            }
        }
    }

    // Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hit >= 0 && static_cast<size_t>(hit) < rt.props.items.size()) {
        const size_t idx = static_cast<size_t>(hit);
        const auto& tr = cur.traps[idx];
        const Color col = resolveSeriesColor(idx, rt.props.items[idx].color, rt.props.palette, theme.dark);
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = rt.props.items[idx].name;
        if (hasCompare && idx < rt.props.compareItems.size()) {
            tip.rows.push_back(TooltipRow{
                col.withAlpha(0.55f),
                rt.props.compareName,
                formatNumber(rt.props.compareItems[idx].value, 1),
                false,
            });
        }
        tip.rows.push_back(TooltipRow{
            col,
            hasCompare ? rt.props.primaryName : L"数值",
            rt.props.tooltip.valueFormatter
                ? rt.props.tooltip.valueFormatter(0, hit, rt.props.items[idx].value)
                : formatNumber(rt.props.items[idx].value, 1),
            true,
        });
        if (tr.valid && tr.refTop > 1e-9) {
            tip.rows.push_back(TooltipRow{
                theme.textMuted,
                L"总转化率",
                formatNumber(rt.props.items[idx].value / tr.refTop * 100.0, 1) + L"%",
                false,
            });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void FunnelChart(const FunnelChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<FunnelRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<FunnelRuntime>();
    std::shared_ptr<FunnelRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<FunnelVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureFunnelChart;
    spec.draw = drawFunnelChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        const auto act = handleCommonChartPointer(e, *rt, rt->cachedChrome, rt->props.legend);
        if (act == ChartPointerAction::LegendToggled) { rt->syncData(animationNowMs()); return true; }
        if (act == ChartPointerAction::LegendPaged) return true;
        if (act == ChartPointerAction::HoverMoved) return false;
        if (e.type == EventType::PointerDown && e.button == 0) {
            if (rt->hoveredIdx >= 0 && static_cast<size_t>(rt->hoveredIdx) < rt->props.items.size() && rt->props.onItemClick) {
                ChartHit hit;
                hit.seriesIndex = 0;
                hit.dataIndex = rt->hoveredIdx;
                hit.itemName = rt->props.items[static_cast<size_t>(rt->hoveredIdx)].name;
                hit.value = rt->props.items[static_cast<size_t>(rt->hoveredIdx)].value;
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
