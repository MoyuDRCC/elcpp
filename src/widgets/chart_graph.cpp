// 关系图 / 拓扑图实现（ECharts 全能力对齐版）：
// 支持力导向（Force-Directed 含预热与收敛停帧）、环形（Circular）、固定坐标（None）三种布局，
// 支持有向箭头、二次贝塞尔弯弧边、分类图例开关、节点实时拖拽、滚轮缩放平移（Roam）与一跳邻接高亮。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

struct GNodeState {
    std::wstring id;
    std::wstring name;
    double value = 1.0;
    int category = 0;
    float x = 0.f;      // 逻辑坐标（以绘图区中心为原点）
    float y = 0.f;
    float vx = 0.f;
    float vy = 0.f;
    float radius = 10.f;
    Color color{};
    bool visible = true;
};

struct GEdgeState {
    int src = -1;
    int dst = -1;
    double value = 1.0;
    std::wstring label;
    float curveness = 0.f;
    bool dashed = false;
    Color color{ 0u };
};

struct GraphRuntime : ChartRuntimeBase {
    GraphChartProps props;
    std::vector<GNodeState> nodes;
    std::vector<GEdgeState> edges;
    TransitionClock enterClock;

    bool simActive = false;
    int simTicks = 0;
    float zoomScale = 1.f;
    Point panOffset{};

    int hoveredNode = -1;
    int draggingNode = -1;
    bool panning = false;
    Point dragLastWin{};
    bool draggedMoved = false;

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
        h.mixInt(static_cast<int>(props.layout));
        h.mixBool(props.directed);
        h.mixFloat(props.repulsion);
        h.mixFloat(props.edgeLength);
        h.mixFloat(props.edgeCurveness);
        h.mixInt(static_cast<int64_t>(props.categories.size()));
        for (size_t i = 0; i < props.categories.size(); ++i) {
            h.mixString(props.categories[i]);
            h.mixBool(isHidden(i));
        }
        h.mixInt(static_cast<int64_t>(props.nodes.size()));
        for (const auto& n : props.nodes) {
            h.mixString(n.id);
            h.mixString(n.name);
            h.mixDouble(n.value);
            h.mixInt(n.category);
            h.mixFloat(n.symbolSize);
            h.mixFloat(n.x);
            h.mixFloat(n.y);
            h.mixColor(n.color);
        }
        h.mixInt(static_cast<int64_t>(props.edges.size()));
        for (const auto& e : props.edges) {
            h.mixString(e.source);
            h.mixString(e.target);
            h.mixDouble(e.value);
            h.mixFloat(e.curveness);
        }
        h.mixPalette(props.palette);
        return h.h;
    }

    Point toScreen(float lx, float ly) const {
        const Point ctr = plotRect.center();
        return { ctr.x + panOffset.x + lx * zoomScale, ctr.y + panOffset.y + ly * zoomScale };
    }

    Point toLogic(Point win) const {
        const Point ctr = plotRect.center();
        const float inv = 1.f / std::max(0.1f, zoomScale);
        return { (win.x - ctr.x - panOffset.x) * inv, (win.y - ctr.y - panOffset.y) * inv };
    }

    float stepForceOnce(float cooling) {
        const size_t n = nodes.size();
        if (n <= 1) return 0.f;
        const float rep = std::max(20.f, props.repulsion) * 26.f;
        const float idealL = std::max(24.f, props.edgeLength);
        const float springK = 0.045f;
        const float gravityK = 0.018f;

        std::vector<float> fx(n, 0.f), fy(n, 0.f);

        // 节点间斥力
        for (size_t i = 0; i < n; ++i) {
            if (!nodes[i].visible) continue;
            for (size_t j = i + 1; j < n; ++j) {
                if (!nodes[j].visible) continue;
                float dx = nodes[i].x - nodes[j].x;
                float dy = nodes[i].y - nodes[j].y;
                float d2 = dx * dx + dy * dy;
                if (d2 < 16.f) {
                    dx = 2.f * std::cos(static_cast<float>(i + j));
                    dy = 2.f * std::sin(static_cast<float>(i + j));
                    d2 = 16.f;
                }
                const float d = std::sqrt(d2);
                const float f = rep / d2;
                const float ux = dx / d;
                const float uy = dy / d;
                fx[i] += ux * f;
                fy[i] += uy * f;
                fx[j] -= ux * f;
                fy[j] -= uy * f;
            }
            // 向中心微弱引力，防止孤立子图漂远
            fx[i] -= nodes[i].x * gravityK;
            fy[i] -= nodes[i].y * gravityK;
        }

        // 边弹簧引力
        for (const auto& e : edges) {
            if (e.src < 0 || e.dst < 0) continue;
            const auto& a = nodes[static_cast<size_t>(e.src)];
            const auto& b = nodes[static_cast<size_t>(e.dst)];
            if (!a.visible || !b.visible) continue;
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float d = std::max(1.f, std::hypot(dx, dy));
            const float f = (d - idealL) * springK;
            const float ux = dx / d;
            const float uy = dy / d;
            fx[static_cast<size_t>(e.src)] += ux * f;
            fy[static_cast<size_t>(e.src)] += uy * f;
            fx[static_cast<size_t>(e.dst)] -= ux * f;
            fy[static_cast<size_t>(e.dst)] -= uy * f;
        }

        float maxMove = 0.f;
        const float maxBoundX = std::max(60.f, plotRect.w * 0.44f);
        const float maxBoundY = std::max(50.f, plotRect.h * 0.42f);
        for (size_t i = 0; i < n; ++i) {
            if (!nodes[i].visible || static_cast<int>(i) == draggingNode) {
                nodes[i].vx = 0.f;
                nodes[i].vy = 0.f;
                continue;
            }
            nodes[i].vx = (nodes[i].vx + fx[i] * cooling) * 0.72f;
            nodes[i].vy = (nodes[i].vy + fy[i] * cooling) * 0.72f;
            const float spd = std::hypot(nodes[i].vx, nodes[i].vy);
            if (spd > 14.f) {
                nodes[i].vx *= 14.f / spd;
                nodes[i].vy *= 14.f / spd;
            }
            nodes[i].x = std::clamp(nodes[i].x + nodes[i].vx, -maxBoundX, maxBoundX);
            nodes[i].y = std::clamp(nodes[i].y + nodes[i].vy, -maxBoundY, maxBoundY);
            maxMove = std::max(maxMove, spd);
        }
        return maxMove;
    }

    void rebuildGraph(const Rect& bounds, const ChartTheme& theme) {
        cachedLegend.clear();
        for (size_t i = 0; i < props.categories.size(); ++i) {
            cachedLegend.push_back(LegendItemDesc{
                props.categories[i],
                resolveSeriesColor(i, Color{ 0u }, props.palette, theme.dark),
                isHidden(i),
                false,
            });
        }
        ChartLegend legCfg = props.legend;
        if (props.categories.empty()) legCfg.show = false;
        cachedChrome = layoutChartChrome(bounds, props.title, legCfg, cachedLegend, theme, legendPage, false);
        legendPage = cachedChrome.legendPage;
        plotRect = cachedChrome.contentRect.inset(8.f);

        // 保留已有节点位置以减少图例切换时的抖动
        std::unordered_map<std::wstring, Point> prevPos;
        for (const auto& nd : nodes) prevPos[nd.id] = { nd.x, nd.y };

        nodes.clear();
        edges.clear();
        std::unordered_map<std::wstring, int> idMap;

        double minV = std::numeric_limits<double>::infinity();
        double maxV = -std::numeric_limits<double>::infinity();
        for (const auto& n : props.nodes) {
            if (std::isfinite(n.value)) {
                minV = std::min(minV, n.value);
                maxV = std::max(maxV, n.value);
            }
        }
        const double spanV = (std::isfinite(minV) && maxV > minV) ? (maxV - minV) : 1.0;

        for (size_t i = 0; i < props.nodes.size(); ++i) {
            const auto& src = props.nodes[i];
            GNodeState ns;
            ns.id = src.id.empty() ? (src.name.empty() ? (L"N" + std::to_wstring(i)) : src.name) : src.id;
            ns.name = src.name.empty() ? ns.id : src.name;
            ns.value = std::isfinite(src.value) ? src.value : 1.0;
            ns.category = std::max(0, src.category);
            if (src.symbolSize > 0.f) {
                ns.radius = std::clamp(src.symbolSize * 0.5f, 4.f, 28.f);
            } else {
                const float norm = static_cast<float>((ns.value - (std::isfinite(minV) ? minV : 0.0)) / spanV);
                ns.radius = 6.5f + std::clamp(norm, 0.f, 1.f) * 9.5f;
            }
            const size_t colIdx = !props.categories.empty() ? static_cast<size_t>(ns.category) : i;
            ns.color = resolveSeriesColor(colIdx, src.color, props.palette, theme.dark);
            ns.visible = props.categories.empty() || !isHidden(static_cast<size_t>(ns.category));
            idMap[ns.id] = static_cast<int>(nodes.size());
            if (!src.name.empty() && src.name != ns.id) idMap[src.name] = static_cast<int>(nodes.size());
            nodes.push_back(std::move(ns));
        }

        for (const auto& e : props.edges) {
            auto itS = idMap.find(e.source);
            auto itT = idMap.find(e.target);
            if (itS == idMap.end() || itT == idMap.end() || itS->second == itT->second) continue;
            edges.push_back(GEdgeState{
                itS->second, itT->second, e.value, e.label,
                std::fabs(e.curveness) > 1e-4f ? e.curveness : props.edgeCurveness,
                e.dashed, e.color,
            });
        }

        const size_t nc = nodes.size();
        const float rx = std::max(36.f, plotRect.w * 0.36f);
        const float ry = std::max(32.f, plotRect.h * 0.36f);

        if (props.layout == GraphLayout::Circular) {
            size_t visCnt = 0;
            for (const auto& nd : nodes) if (nd.visible) ++visCnt;
            const float rad = std::max(28.f, std::min(plotRect.w, plotRect.h) * 0.37f);
            size_t k = 0;
            for (auto& nd : nodes) {
                if (!nd.visible) continue;
                const float ang = -kPi * 0.5f + kTwoPi * (static_cast<float>(k) / static_cast<float>(std::max<size_t>(1, visCnt)));
                nd.x = std::cos(ang) * rad;
                nd.y = std::sin(ang) * rad;
                ++k;
            }
            simActive = false;
        } else if (props.layout == GraphLayout::None) {
            float loX = 1e9f, hiX = -1e9f, loY = 1e9f, hiY = -1e9f;
            for (size_t i = 0; i < nc; ++i) {
                if (std::isfinite(props.nodes[i].x) && std::isfinite(props.nodes[i].y)) {
                    loX = std::min(loX, props.nodes[i].x);
                    hiX = std::max(hiX, props.nodes[i].x);
                    loY = std::min(loY, props.nodes[i].y);
                    hiY = std::max(hiY, props.nodes[i].y);
                }
            }
            const float sx = (hiX > loX) ? (plotRect.w * 0.78f / (hiX - loX)) : 1.f;
            const float sy = (hiY > loY) ? (plotRect.h * 0.74f / (hiY - loY)) : 1.f;
            const float mx = (hiX >= loX) ? (loX + hiX) * 0.5f : 0.f;
            const float my = (hiY >= loY) ? (loY + hiY) * 0.5f : 0.f;
            for (size_t i = 0; i < nc; ++i) {
                if (std::isfinite(props.nodes[i].x) && std::isfinite(props.nodes[i].y)) {
                    nodes[i].x = (props.nodes[i].x - mx) * sx;
                    nodes[i].y = (props.nodes[i].y - my) * sy;
                } else {
                    const float a = static_cast<float>(i) * 2.39996f;
                    nodes[i].x = std::cos(a) * rx * 0.5f;
                    nodes[i].y = std::sin(a) * ry * 0.5f;
                }
            }
            simActive = false;
        } else {
            // 力导向布局：黄金角螺旋确定性初始化 + 45 步预热使其即刻呈均衡形态
            for (size_t i = 0; i < nc; ++i) {
                auto it = prevPos.find(nodes[i].id);
                if (it != prevPos.end()) {
                    nodes[i].x = it->second.x;
                    nodes[i].y = it->second.y;
                } else {
                    const float a = static_cast<float>(i) * 2.399963f;
                    const float r = std::sqrt(static_cast<float>(i + 1) / static_cast<float>(std::max<size_t>(1, nc)));
                    nodes[i].x = std::cos(a) * rx * r;
                    nodes[i].y = std::sin(a) * ry * r;
                }
                nodes[i].vx = 0.f;
                nodes[i].vy = 0.f;
            }
            for (int w = 0; w < 45; ++w) stepForceOnce(0.85f);
            simActive = true;
            simTicks = 0;
        }
    }

    void syncLayout(const Rect& bounds, const ChartTheme& theme, double nowMs) {
        ensureHiddenSize(props.categories.size());
        const uint64_t h = computeHash();
        const bool firstMount = !mounted;
        const bool changed = (h != lastDataHash || cachedBounds != bounds || cachedDark != theme.dark ||
                              cachedLegendPage != legendPage);
        if (!firstMount && !changed) return;

        cachedBounds = bounds;
        cachedDark = theme.dark;
        cachedLegendPage = legendPage;
        lastDataHash = h;
        rebuildGraph(bounds, theme);
        if (firstMount) {
            mounted = true;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
        }
    }
};

struct GraphVisual : VisualBase {
    std::shared_ptr<GraphRuntime> rt;
};

Size measureGraphChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 500.f, 270.f);
}

void drawGraphChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const GraphVisual*>(raw);
    GraphRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.syncLayout(bounds, theme, nowMs);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, rt.cachedLegend, rt.hoveredLegend, theme);

    if (rt.nodes.empty()) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    bool animating = false;
    const float enterT = rt.enterClock.progress(nowMs);
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs)) rt.enterClock.active = false;
        else animating = true;
    }

    // 力导向轻步迭代，达到收敛阈值后自动静止停帧
    if (rt.simActive && rt.props.layout == GraphLayout::Force) {
        const float cooling = rt.draggingNode >= 0 ? 0.55f : std::max(0.15f, 0.7f * std::pow(0.96f, static_cast<float>(rt.simTicks)));
        const float mv = rt.stepForceOnce(cooling);
        ++rt.simTicks;
        if (rt.draggingNode >= 0 || (mv > 0.14f && rt.simTicks < 75)) {
            animating = true;
        } else {
            rt.simActive = false;
        }
    }

    // 命中测试
    int hitNode = -1;
    if (rt.draggingNode >= 0) {
        hitNode = rt.draggingNode;
    } else if (rt.pointerInside && rt.hoveredLegend < 0 && rt.plotRect.contains(rt.pointerWindow)) {
        for (int i = static_cast<int>(rt.nodes.size()) - 1; i >= 0; --i) {
            const auto& nd = rt.nodes[static_cast<size_t>(i)];
            if (!nd.visible) continue;
            const Point sp = rt.toScreen(nd.x, nd.y);
            const float sr = std::max(6.f, nd.radius * rt.zoomScale) + 3.f;
            if (std::hypot(rt.pointerWindow.x - sp.x, rt.pointerWindow.y - sp.y) <= sr) {
                hitNode = i;
                break;
            }
        }
    }
    rt.hoveredNode = hitNode;

    // 计算一跳邻接集合
    std::vector<uint8_t> isAdj(rt.nodes.size(), 0);
    if (hitNode >= 0 && rt.props.focusAdjacency) {
        isAdj[static_cast<size_t>(hitNode)] = 1;
        for (const auto& e : rt.edges) {
            if (e.src == hitNode) isAdj[static_cast<size_t>(e.dst)] = 1;
            else if (e.dst == hitNode) isAdj[static_cast<size_t>(e.src)] = 1;
        }
    }
    const bool focusMode = (hitNode >= 0 && rt.props.focusAdjacency);

    canvas.pushClip(rt.plotRect);

    // 1. 绘制连线与可选有向箭头
    for (const auto& e : rt.edges) {
        const auto& a = rt.nodes[static_cast<size_t>(e.src)];
        const auto& b = rt.nodes[static_cast<size_t>(e.dst)];
        if (!a.visible || !b.visible) continue;

        const bool related = (e.src == hitNode || e.dst == hitNode);
        const float alpha = (!focusMode ? 0.45f : (related ? 0.88f : 0.10f)) * enterT;
        const Color col = (e.color.a() != 0 ? e.color : (related ? a.color : theme.axisLine)).withAlpha(alpha);
        const float lw = related ? 2.0f : 1.2f;

        const Point pa = rt.toScreen(a.x * enterT, a.y * enterT);
        const Point pb = rt.toScreen(b.x * enterT, b.y * enterT);
        const float dx = pb.x - pa.x;
        const float dy = pb.y - pa.y;
        const float dist = std::hypot(dx, dy);
        if (dist < 2.f) continue;

        const float curv = (rt.props.layout == GraphLayout::Circular && std::fabs(e.curveness) < 1e-4f)
                               ? 0.25f
                               : e.curveness;

        Point ctrl{ (pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.5f };
        if (std::fabs(curv) > 1e-4f) {
            ctrl.x += -dy * curv;
            ctrl.y += dx * curv;
        }

        // 终点收回到目标节点圆周外缘，避免箭头被圆盖住
        const float tr = b.radius * rt.zoomScale + 2.f;
        const float tx = pb.x - ctrl.x;
        const float ty = pb.y - ctrl.y;
        const float tLen = std::max(1.f, std::hypot(tx, ty));
        const Point endPt{ pb.x - (tx / tLen) * tr, pb.y - (ty / tLen) * tr };

        Path ep;
        ep.moveTo(pa.x, pa.y);
        if (std::fabs(curv) > 1e-4f) {
            constexpr float kTwoThirds = 2.f / 3.f;
            ep.cubicTo(pa.x + (ctrl.x - pa.x) * kTwoThirds, pa.y + (ctrl.y - pa.y) * kTwoThirds,
                       endPt.x + (ctrl.x - endPt.x) * kTwoThirds, endPt.y + (ctrl.y - endPt.y) * kTwoThirds,
                       endPt.x, endPt.y);
        } else {
            ep.lineTo(endPt.x, endPt.y);
        }

        if (e.dashed) canvas.strokePathDashed(ep, col, lw, 5.f, 3.f);
        else canvas.strokePath(ep, col, lw);

        if (rt.props.directed) {
            const float ux = tx / tLen;
            const float uy = ty / tLen;
            const float ah = 7.f;
            const float aw = 3.5f;
            Path arrow;
            arrow.moveTo(endPt.x, endPt.y)
                .lineTo(endPt.x - ux * ah - uy * aw, endPt.y - uy * ah + ux * aw)
                .lineTo(endPt.x - ux * ah + uy * aw, endPt.y - uy * ah - ux * aw)
                .close();
            canvas.fillPath(arrow, col);
        }

        if (!e.label.empty() && (!focusMode || related) && enterT > 0.7f) {
            const Point mid{ 0.25f * pa.x + 0.5f * ctrl.x + 0.25f * pb.x,
                             0.25f * pa.y + 0.5f * ctrl.y + 0.25f * pb.y };
            drawAlignedText(canvas, e.label, theme.fontAxis, mid, Align::Center, Align::Center,
                            theme.textSecondary.withAlpha(alpha));
        }
    }

    // 2. 绘制节点圆与标签
    for (size_t i = 0; i < rt.nodes.size(); ++i) {
        const auto& nd = rt.nodes[i];
        if (!nd.visible) continue;

        const bool isHov = (static_cast<int>(i) == hitNode);
        const bool active = !focusMode || isAdj[i] != 0;
        const float a = (active ? 1.f : 0.18f) * enterT;
        const Point sp = rt.toScreen(nd.x * enterT, nd.y * enterT);
        const float r = std::max(4.f, nd.radius * rt.zoomScale) * (isHov ? 1.16f : 1.f);

        if (isHov) {
            canvas.fillEllipse(Rect{ sp.x - r - 4.f, sp.y - r - 4.f, (r + 4.f) * 2.f, (r + 4.f) * 2.f },
                               nd.color.withAlpha(0.24f));
        }
        const Rect nr{ sp.x - r, sp.y - r, r * 2.f, r * 2.f };
        canvas.fillEllipse(nr, nd.color.withAlpha(a));
        canvas.strokeRoundRect(nr, r, theme.cardBg.withAlpha(0.9f * a), isHov ? 2.f : 1.3f);

        if (rt.props.showLabels && active && enterT > 0.55f) {
            drawAlignedText(canvas, nd.name, theme.fontAxis, { sp.x, sp.y - r - 4.f },
                            Align::Center, Align::End, theme.textPrimary.withAlpha(a));
        }
    }

    canvas.popClip();

    // Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hitNode >= 0 && static_cast<size_t>(hitNode) < rt.nodes.size()) {
        const auto& nd = rt.nodes[static_cast<size_t>(hitNode)];
        int deg = 0;
        for (const auto& e : rt.edges) {
            if (e.src == hitNode || e.dst == hitNode) ++deg;
        }
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = nd.name;
        if (static_cast<size_t>(nd.category) < rt.props.categories.size()) {
            tip.rows.push_back({ nd.color, L"分类", rt.props.categories[static_cast<size_t>(nd.category)], false });
        }
        tip.rows.push_back({ nd.color, L"权重", formatTooltipVal(rt.props.tooltip, nd.category, hitNode, nd.value, 1), true });
        tip.rows.push_back({ theme.textMuted, L"关联边数", std::to_wstring(deg), false });
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void GraphChart(const GraphChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<GraphRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<GraphRuntime>();
    std::shared_ptr<GraphRuntime> rt = state.peek();
    rt->props = props;

    auto visual = std::make_shared<GraphVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureGraphChart;
    spec.draw = drawGraphChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        if (e.type == EventType::Wheel && rt->props.roam && rt->plotRect.contains(e.windowPos)) {
            const float factor = e.wheel > 0.f ? 1.12f : (1.f / 1.12f);
            const float nextZoom = std::clamp(rt->zoomScale * factor, 0.45f, 2.8f);
            if (std::fabs(nextZoom - rt->zoomScale) > 1e-4f) {
                const Point ctr = rt->plotRect.center();
                const float ratio = nextZoom / rt->zoomScale;
                rt->panOffset.x = (e.windowPos.x - ctr.x) - ((e.windowPos.x - ctr.x) - rt->panOffset.x) * ratio;
                rt->panOffset.y = (e.windowPos.y - ctr.y) - ((e.windowPos.y - ctr.y) - rt->panOffset.y) * ratio;
                rt->zoomScale = nextZoom;
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerMove || e.type == EventType::PointerEnter) {
            rt->pointerInside = true;
            rt->pointerLocal = e.pos;
            rt->pointerWindow = e.windowPos;
            rt->hoveredLegend = hitTestLegend(rt->cachedChrome, e.windowPos);

            if (rt->draggingNode >= 0 && static_cast<size_t>(rt->draggingNode) < rt->nodes.size()) {
                const Point lp = rt->toLogic(e.windowPos);
                rt->nodes[static_cast<size_t>(rt->draggingNode)].x = lp.x;
                rt->nodes[static_cast<size_t>(rt->draggingNode)].y = lp.y;
                rt->draggedMoved = true;
                if (rt->props.layout == GraphLayout::Force) {
                    rt->simActive = true;
                    rt->simTicks = 0;
                }
                requestRedraw();
                e.stop();
                return true;
            }
            if (rt->panning) {
                rt->panOffset.x += e.windowPos.x - rt->dragLastWin.x;
                rt->panOffset.y += e.windowPos.y - rt->dragLastWin.y;
                rt->dragLastWin = e.windowPos;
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
            rt->draggingNode = -1;
            rt->panning = false;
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
            if (rt->hoveredNode >= 0 && rt->props.draggable) {
                rt->draggingNode = rt->hoveredNode;
                rt->draggedMoved = false;
                if (rt->props.layout == GraphLayout::Force) {
                    rt->simActive = true;
                    rt->simTicks = 0;
                }
                e.stop();
                return true;
            }
            if (rt->props.roam && rt->plotRect.contains(e.windowPos)) {
                rt->panning = true;
                rt->dragLastWin = e.windowPos;
                e.stop();
                return true;
            }
        }
        if (e.type == EventType::PointerUp && e.button == 0) {
            const int relNode = rt->draggingNode;
            const bool moved = rt->draggedMoved;
            rt->draggingNode = -1;
            rt->panning = false;
            if (relNode >= 0 && !moved && rt->props.onItemClick && static_cast<size_t>(relNode) < rt->nodes.size()) {
                const auto& nd = rt->nodes[static_cast<size_t>(relNode)];
                ChartHit hit;
                hit.seriesIndex = nd.category;
                hit.dataIndex = relNode;
                hit.itemName = nd.name;
                hit.value = nd.value;
                rt->props.onItemClick(hit);
            }
            return relNode >= 0;
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
