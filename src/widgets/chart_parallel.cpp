// 平行坐标实现（ECharts 全能力对齐版）：
// 支持数值轴（自动 NiceScale）与离散类目轴混排、轴向反转、折线/柔滑曲线两种形态、
// 任意坐标轴左键拖拽独立刷选（Multi-Axis Brush）联合过滤（单击清除）、图例显隐与单条折线悬停详情。
#include "chart_core.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

using namespace chart_detail;

struct AxisBrush {
    bool active = false;
    float r0 = 0.f;  // [0, 1] 从底到顶
    float r1 = 1.f;
};

struct ParallelRuntime : ChartRuntimeBase {
    ParallelChartProps props;
    std::vector<NiceScale> axisScales;
    std::vector<AxisBrush> brushes;
    TransitionClock enterClock;

    int brushDragAxis = -1;
    float brushAnchorR = 0.f;
    bool brushMoved = false;

    int hoveredSeries = -1;
    int hoveredRow = -1;

    Rect cachedBounds{};
    bool cachedDark = false;
    int cachedLegendPage = -1;
    ChartChrome cachedChrome;
    std::vector<LegendItemDesc> cachedLegend;
    Rect plotRect{};

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.legend.show);
        h.mixBool(props.brushable);
        h.mixInt(static_cast<int64_t>(props.axes.size()));
        for (const auto& ax : props.axes) {
            h.mixString(ax.name);
            h.mixDouble(ax.min);
            h.mixDouble(ax.max);
            h.mixBool(ax.inverse);
            h.mixInt(static_cast<int64_t>(ax.categories.size()));
            for (const auto& c : ax.categories) h.mixString(c);
        }
        h.mixInt(static_cast<int64_t>(props.series.size()));
        for (size_t s = 0; s < props.series.size(); ++s) {
            h.mixString(props.series[s].name);
            h.mixColor(props.series[s].color);
            h.mixBool(isHidden(s));
            h.mixBool(props.series[s].smooth);
            h.mixInt(static_cast<int64_t>(props.series[s].rows.size()));
            for (const auto& row : props.series[s].rows) {
                for (double v : row) h.mixDouble(v);
            }
        }
        h.mixPalette(props.palette);
        return h.h;
    }

    float axisX(size_t k) const {
        const size_t ac = props.axes.size();
        if (ac <= 1) return plotRect.center().x;
        return plotRect.x + (static_cast<float>(k) / static_cast<float>(ac - 1)) * plotRect.w;
    }

    float normalizeVal(size_t axisIdx, double v) const {
        if (axisIdx >= props.axes.size() || !std::isfinite(v)) return 0.f;
        const auto& ax = props.axes[axisIdx];
        float r = 0.f;
        if (!ax.categories.empty()) {
            const float denom = static_cast<float>(std::max<size_t>(1, ax.categories.size() - 1));
            r = std::clamp(static_cast<float>(v) / denom, 0.f, 1.f);
        } else if (axisIdx < axisScales.size()) {
            const auto& sc = axisScales[axisIdx];
            const double span = std::max(1e-9, sc.max - sc.min);
            r = std::clamp(static_cast<float>((v - sc.min) / span), 0.f, 1.f);
        }
        return ax.inverse ? (1.f - r) : r;
    }

    float valueY(size_t axisIdx, double v) const {
        return plotRect.bottom() - normalizeVal(axisIdx, v) * plotRect.h;
    }

    bool rowPassesBrush(const std::vector<double>& row) const {
        for (size_t k = 0; k < brushes.size() && k < props.axes.size(); ++k) {
            if (!brushes[k].active) continue;
            if (k >= row.size() || !std::isfinite(row[k])) return false;
            const float r = normalizeVal(k, row[k]);
            const float lo = std::min(brushes[k].r0, brushes[k].r1);
            const float hi = std::max(brushes[k].r0, brushes[k].r1);
            if (r < lo - 1e-4f || r > hi + 1e-4f) return false;
        }
        return true;
    }

    bool hasAnyBrush() const {
        for (const auto& b : brushes) if (b.active) return true;
        return false;
    }

    void syncLayout(const Rect& bounds, const ChartTheme& theme, double nowMs) {
        ensureHiddenSize(props.series.size());
        if (brushes.size() != props.axes.size()) brushes.assign(props.axes.size(), AxisBrush{});

        const uint64_t h = computeHash();
        const bool firstMount = !mounted;
        const bool changed = (h != lastDataHash || cachedBounds != bounds || cachedDark != theme.dark ||
                              cachedLegendPage != legendPage);
        if (!firstMount && !changed) return;

        cachedBounds = bounds;
        cachedDark = theme.dark;
        cachedLegendPage = legendPage;
        lastDataHash = h;

        cachedLegend.clear();
        for (size_t s = 0; s < props.series.size(); ++s) {
            cachedLegend.push_back(LegendItemDesc{
                props.series[s].name.empty() ? (L"系列 " + std::to_wstring(s + 1)) : props.series[s].name,
                resolveSeriesColor(s, props.series[s].color, props.palette, theme.dark),
                isHidden(s),
                true,
                ChartSymbol::None,
            });
        }
        ChartLegend legCfg = props.legend;
        if (props.series.size() <= 1 && (props.series.empty() || props.series[0].name.empty())) legCfg.show = false;
        cachedChrome = layoutChartChrome(bounds, props.title, legCfg, cachedLegend, theme, legendPage, false);
        legendPage = cachedChrome.legendPage;

        const float padX = 36.f;
        const float padT = 26.f;
        const float padB = 14.f;
        plotRect = Rect{ cachedChrome.contentRect.x + padX, cachedChrome.contentRect.y + padT,
                         std::max(40.f, cachedChrome.contentRect.w - padX * 2.f),
                         std::max(40.f, cachedChrome.contentRect.h - padT - padB) };

        // 为每条数值轴计算紧致 NiceScale
        const size_t ac = props.axes.size();
        axisScales.resize(ac);
        for (size_t k = 0; k < ac; ++k) {
            if (!props.axes[k].categories.empty()) continue;
            double lo = std::numeric_limits<double>::infinity();
            double hi = -std::numeric_limits<double>::infinity();
            for (size_t s = 0; s < props.series.size(); ++s) {
                if (isHidden(s)) continue;
                for (const auto& row : props.series[s].rows) {
                    if (k < row.size() && std::isfinite(row[k])) {
                        lo = std::min(lo, row[k]);
                        hi = std::max(hi, row[k]);
                    }
                }
            }
            if (!std::isfinite(lo) || !std::isfinite(hi)) { lo = 0.0; hi = 100.0; }
            axisScales[k] = computeNiceScale(lo, hi, 4, props.axes[k].min, props.axes[k].max, false);
        }

        if (firstMount) {
            mounted = true;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
        }
    }
};

struct ParallelVisual : VisualBase {
    std::shared_ptr<ParallelRuntime> rt;
};

Size measureParallelChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 270.f);
}

float pointToSegDist(Point p, Point a, Point b) {
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float l2 = vx * vx + vy * vy;
    if (l2 <= 1e-4f) return std::hypot(p.x - a.x, p.y - a.y);
    const float t = std::clamp(((p.x - a.x) * vx + (p.y - a.y) * vy) / l2, 0.f, 1.f);
    return std::hypot(p.x - (a.x + vx * t), p.y - (a.y + vy * t));
}

void drawParallelChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const ParallelVisual*>(raw);
    ParallelRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.syncLayout(bounds, theme, nowMs);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    const size_t ac = rt.props.axes.size();
    if (ac < 2 || rt.props.series.empty()) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    bool animating = false;
    const float enterT = rt.enterClock.progress(nowMs);
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs)) rt.enterClock.active = false;
        else animating = true;
    }

    const Rect& pr = rt.plotRect;
    const bool anyBrush = rt.hasAnyBrush();

    // 悬停最近折线命中测试
    int hitSer = -1;
    int hitRow = -1;
    if (rt.pointerInside && rt.hoveredLegend < 0 && rt.brushDragAxis < 0 && pr.inset(-6.f).contains(rt.pointerWindow)) {
        float bestDist = 7.5f;
        for (size_t s = 0; s < rt.props.series.size(); ++s) {
            if (rt.isHidden(s)) continue;
            const auto& ser = rt.props.series[s];
            for (size_t r = 0; r < ser.rows.size(); ++r) {
                const auto& row = ser.rows[r];
                if (row.size() < ac || (anyBrush && !rt.rowPassesBrush(row))) continue;
                for (size_t k = 0; k + 1 < ac; ++k) {
                    if (!std::isfinite(row[k]) || !std::isfinite(row[k + 1])) continue;
                    const Point p0{ rt.axisX(k), rt.valueY(k, row[k]) };
                    const Point p1{ rt.axisX(k + 1), rt.valueY(k + 1, row[k + 1]) };
                    const float d = pointToSegDist(rt.pointerWindow, p0, p1);
                    if (d < bestDist) {
                        bestDist = d;
                        hitSer = static_cast<int>(s);
                        hitRow = static_cast<int>(r);
                    }
                }
            }
        }
    }
    rt.hoveredSeries = hitSer;
    rt.hoveredRow = hitRow;

    // 1. 绘制多维折线（入场自左向右揭幕）
    canvas.pushClip(Rect{ pr.x - 4.f, pr.y - 4.f, pr.w * enterT + 8.f, pr.h + 8.f });
    Path linePath;
    auto buildRowPath = [&](const std::vector<double>& row, bool smooth) {
        linePath.clear();
        bool started = false;
        Point prev{};
        for (size_t k = 0; k < ac && k < row.size(); ++k) {
            if (!std::isfinite(row[k])) { started = false; continue; }
            const Point cur{ rt.axisX(k), rt.valueY(k, row[k]) };
            if (!started) {
                linePath.moveTo(cur.x, cur.y);
                started = true;
            } else if (smooth) {
                const float mx = (prev.x + cur.x) * 0.5f;
                linePath.cubicTo(mx, prev.y, mx, cur.y, cur.x, cur.y);
            } else {
                linePath.lineTo(cur.x, cur.y);
            }
            prev = cur;
        }
    };

    for (size_t s = 0; s < rt.props.series.size(); ++s) {
        if (rt.isHidden(s)) continue;
        const auto& ser = rt.props.series[s];
        const Color col = resolveSeriesColor(s, ser.color, rt.props.palette, theme.dark);
        for (size_t r = 0; r < ser.rows.size(); ++r) {
            if (static_cast<int>(s) == hitSer && static_cast<int>(r) == hitRow) continue;
            const auto& row = ser.rows[r];
            if (row.size() < 2) continue;
            const bool active = !anyBrush || rt.rowPassesBrush(row);
            const float op = !active ? 0.06f : (hitSer >= 0 ? ser.opacity * 0.35f : ser.opacity);
            buildRowPath(row, ser.smooth);
            canvas.strokePath(linePath, col.withAlpha(op), ser.lineWidth);
        }
    }

    // 悬停高亮折线置于最前
    if (hitSer >= 0 && hitRow >= 0) {
        const auto& ser = rt.props.series[static_cast<size_t>(hitSer)];
        const auto& row = ser.rows[static_cast<size_t>(hitRow)];
        const Color col = resolveSeriesColor(static_cast<size_t>(hitSer), ser.color, rt.props.palette, theme.dark);
        buildRowPath(row, ser.smooth);
        canvas.strokePath(linePath, col.withAlpha(0.98f), ser.lineWidth + 1.4f);
    }
    canvas.popClip();

    // 2. 绘制平行垂直坐标轴、刻度与刷选区
    const Color primary = Tok::color(Tk::kColorPrimary);
    for (size_t k = 0; k < ac; ++k) {
        const auto& ax = rt.props.axes[k];
        const float axX = rt.axisX(k);
        canvas.drawLine({ axX, pr.y }, { axX, pr.bottom() }, theme.axisLine, 1.3f);

        // 顶部维度名
        drawAlignedText(canvas, ax.name, theme.fontValue, { axX, pr.y - 10.f },
                        Align::Center, Align::End, theme.textPrimary);

        // 刻度值
        if (!ax.categories.empty()) {
            const size_t cn = ax.categories.size();
            for (size_t ci = 0; ci < cn; ++ci) {
                const float y = rt.valueY(k, static_cast<double>(ci));
                canvas.drawLine({ axX - 3.f, y }, { axX + 3.f, y }, theme.axisLine, 1.f);
                drawAlignedText(canvas, ax.categories[ci], theme.fontAxis, { axX - 6.f, y },
                                Align::End, Align::Center, theme.textMuted);
            }
        } else if (k < rt.axisScales.size()) {
            const auto& sc = rt.axisScales[k];
            const size_t tn = sc.ticks.size();
            for (size_t ti = 0; ti < tn; ++ti) {
                // 避免密集重叠，优先展示两端与中间刻度
                if (tn > 5 && ti != 0 && ti + 1 != tn && ti != tn / 2) continue;
                const float y = rt.valueY(k, sc.ticks[ti]);
                canvas.drawLine({ axX - 3.f, y }, { axX + 3.f, y }, theme.axisLine, 1.f);
                drawAlignedText(canvas, formatNumber(sc.ticks[ti], sc.precision, true), theme.fontAxis,
                                { axX - 6.f, y }, Align::End, Align::Center, theme.textMuted);
            }
        }

        // 刷选区间高亮胶囊
        if (k < rt.brushes.size() && rt.brushes[k].active) {
            const float lo = std::min(rt.brushes[k].r0, rt.brushes[k].r1);
            const float hi = std::max(rt.brushes[k].r0, rt.brushes[k].r1);
            const float yTop = pr.bottom() - hi * pr.h;
            const float yBot = pr.bottom() - lo * pr.h;
            const Rect br{ axX - 6.f, yTop, 12.f, std::max(4.f, yBot - yTop) };
            canvas.fillRoundRect(br, 3.f, primary.withAlpha(0.24f));
            canvas.strokeRoundRect(br, 3.f, primary, 1.5f);
        }
    }

    // 悬停高亮节点圆点
    if (hitSer >= 0 && hitRow >= 0) {
        const auto& ser = rt.props.series[static_cast<size_t>(hitSer)];
        const auto& row = ser.rows[static_cast<size_t>(hitRow)];
        const Color col = resolveSeriesColor(static_cast<size_t>(hitSer), ser.color, rt.props.palette, theme.dark);
        for (size_t k = 0; k < ac && k < row.size(); ++k) {
            if (!std::isfinite(row[k])) continue;
            drawHollowDot(canvas, rt.axisX(k), rt.valueY(k, row[k]), 3.8f, 1.8f, col, theme.cardBg);
        }
    }

    // Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hitSer >= 0 && hitRow >= 0) {
        const auto& ser = rt.props.series[static_cast<size_t>(hitSer)];
        const auto& row = ser.rows[static_cast<size_t>(hitRow)];
        const Color col = resolveSeriesColor(static_cast<size_t>(hitSer), ser.color, rt.props.palette, theme.dark);
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = (ser.name.empty() ? L"样本" : ser.name) + L" #" + std::to_wstring(hitRow + 1);
        for (size_t k = 0; k < ac && k < row.size(); ++k) {
            if (!std::isfinite(row[k])) continue;
            std::wstring vStr;
            if (!rt.props.axes[k].categories.empty()) {
                const size_t ci = static_cast<size_t>(std::clamp(static_cast<int>(std::round(row[k])), 0,
                                                                 static_cast<int>(rt.props.axes[k].categories.size()) - 1));
                vStr = rt.props.axes[k].categories[ci];
            } else {
                vStr = formatTooltipVal(rt.props.tooltip, hitSer, static_cast<int>(k), row[k], 2);
            }
            tip.rows.push_back({ col, rt.props.axes[k].name, vStr, false });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void ParallelChart(const ParallelChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<ParallelRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<ParallelRuntime>();
    std::shared_ptr<ParallelRuntime> rt = state.peek();
    rt->props = props;

    auto visual = std::make_shared<ParallelVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureParallelChart;
    spec.draw = drawParallelChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        if (e.type == EventType::PointerMove || e.type == EventType::PointerEnter) {
            rt->pointerInside = true;
            rt->pointerLocal = e.pos;
            rt->pointerWindow = e.windowPos;
            rt->hoveredLegend = hitTestLegend(rt->cachedChrome, e.windowPos);

            if (rt->brushDragAxis >= 0 && static_cast<size_t>(rt->brushDragAxis) < rt->brushes.size()) {
                const float r = std::clamp((rt->plotRect.bottom() - e.windowPos.y) / std::max(1.f, rt->plotRect.h), 0.f, 1.f);
                if (std::fabs(r - rt->brushAnchorR) > 0.02f) {
                    rt->brushMoved = true;
                    rt->brushes[static_cast<size_t>(rt->brushDragAxis)].active = true;
                    rt->brushes[static_cast<size_t>(rt->brushDragAxis)].r0 = rt->brushAnchorR;
                    rt->brushes[static_cast<size_t>(rt->brushDragAxis)].r1 = r;
                }
                requestRedraw();
                e.stop();
                return true;
            }
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerLeave) {
            rt->pointerInside = false;
            rt->hoveredLegend = -1;
            rt->brushDragAxis = -1;
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerDown && e.button == 0) {
            const int leg = hitTestLegend(rt->cachedChrome, e.windowPos);
            if (leg == -2 && rt->legendPage > 0) { --rt->legendPage; requestRedraw(); e.stop(); return true; }
            if (leg == -3 && rt->legendPage + 1 < rt->cachedChrome.legendPageCount) { ++rt->legendPage; requestRedraw(); e.stop(); return true; }
            if (leg >= 0 && rt->props.legend.toggleable) {
                rt->toggleHidden(static_cast<size_t>(leg));
                requestRedraw();
                e.stop();
                return true;
            }
            if (rt->props.brushable && e.windowPos.y >= rt->plotRect.y - 6.f && e.windowPos.y <= rt->plotRect.bottom() + 6.f) {
                for (size_t k = 0; k < rt->props.axes.size(); ++k) {
                    if (std::fabs(e.windowPos.x - rt->axisX(k)) <= 12.f) {
                        rt->brushDragAxis = static_cast<int>(k);
                        rt->brushAnchorR = std::clamp((rt->plotRect.bottom() - e.windowPos.y) / std::max(1.f, rt->plotRect.h), 0.f, 1.f);
                        rt->brushMoved = false;
                        e.stop();
                        return true;
                    }
                }
            }
            if (rt->hoveredSeries >= 0 && rt->hoveredRow >= 0 && rt->props.onItemClick) {
                ChartHit hit;
                hit.seriesIndex = rt->hoveredSeries;
                hit.dataIndex = rt->hoveredRow;
                hit.seriesName = rt->props.series[static_cast<size_t>(rt->hoveredSeries)].name;
                rt->props.onItemClick(hit);
                e.stop();
                return true;
            }
        }
        if (e.type == EventType::PointerUp && e.button == 0) {
            if (rt->brushDragAxis >= 0) {
                // 单击轴（未拖动）则清除该轴的刷选区
                if (!rt->brushMoved && static_cast<size_t>(rt->brushDragAxis) < rt->brushes.size()) {
                    rt->brushes[static_cast<size_t>(rt->brushDragAxis)].active = false;
                    requestRedraw();
                }
                rt->brushDragAxis = -1;
                e.stop();
                return true;
            }
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
