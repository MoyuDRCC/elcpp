// NodeGraph 分层矢量绘制：边（Bezier/正交/直线/自环/平行错开）、端口、吸附高亮、对齐线、临时连线与框选。
#include "el/widgets/node_graph.h"
#include "node_graph_internal.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace el::ui::detail {

namespace {

void strokeSingleEdge(Canvas& c, const el::graph::EdgeGeometry& geom, const el::graph::GraphEdge& edge,
                      Color color, float width) {
    if (geom.points.size() < 2) return;
    Path p;
    if (geom.isCubicBezier && geom.points.size() >= 4) {
        p.moveTo(geom.points[0].x, geom.points[0].y)
         .cubicTo(geom.points[1].x, geom.points[1].y, geom.points[2].x, geom.points[2].y,
                  geom.points[3].x, geom.points[3].y);
    } else {
        p.moveTo(geom.points[0].x, geom.points[0].y);
        if (edge.routing == el::graph::EdgeRouting::Orthogonal && geom.points.size() >= 3) {
            constexpr float kCornerR = 6.f;
            for (size_t i = 1; i + 1 < geom.points.size(); ++i) {
                const Point& prev = geom.points[i - 1];
                const Point& curr = geom.points[i];
                const Point& next = geom.points[i + 1];
                const float d1 = std::hypot(curr.x - prev.x, curr.y - prev.y);
                const float d2 = std::hypot(next.x - curr.x, next.y - curr.y);
                const float r = std::min(kCornerR, std::min(d1, d2) * 0.4f);
                if (r > 0.5f && d1 > 1e-3f && d2 > 1e-3f) {
                    const Point enter{ curr.x - (curr.x - prev.x) / d1 * r, curr.y - (curr.y - prev.y) / d1 * r };
                    const Point leave{ curr.x + (next.x - curr.x) / d2 * r, curr.y + (next.y - curr.y) / d2 * r };
                    // 二次贝塞尔转三次贝塞尔（2/3 控制点系数）拟合正交圆角
                    constexpr float kQ2C = 2.f / 3.f;
                    const Point c1{ enter.x + (curr.x - enter.x) * kQ2C, enter.y + (curr.y - enter.y) * kQ2C };
                    const Point c2{ leave.x + (curr.x - leave.x) * kQ2C, leave.y + (curr.y - leave.y) * kQ2C };
                    p.lineTo(enter.x, enter.y).cubicTo(c1.x, c1.y, c2.x, c2.y, leave.x, leave.y);
                } else {
                    p.lineTo(curr.x, curr.y);
                }
            }
            p.lineTo(geom.points.back().x, geom.points.back().y);
        } else {
            for (size_t i = 1; i < geom.points.size(); ++i) {
                p.lineTo(geom.points[i].x, geom.points[i].y);
            }
        }
    }
    if (edge.dashed) c.strokePathDashed(p, color, width, 6.f, 4.f);
    else c.strokePath(p, color, width);

    if (edge.animated) {
        c.strokePathDashed(p, color.withAlpha(0.75f), std::max(1.2f, width * 0.85f), 8.f, 8.f);
    }

    auto drawArrow = [&](Point tip, Point dir) {
        const float len = 8.f;
        const float halfW = 4.2f;
        const Point back{ tip.x - dir.x * len, tip.y - dir.y * len };
        const Point perp{ -dir.y * halfW, dir.x * halfW };
        Path tri;
        tri.moveTo(tip.x, tip.y)
           .lineTo(back.x + perp.x, back.y + perp.y)
           .lineTo(back.x - perp.x, back.y - perp.y)
           .close();
        c.fillPath(tri, color);
    };

    if (edge.style.arrowEnd) {
        drawArrow(geom.points.back(), geom.endDir);
    }
    if (edge.style.arrowStart) {
        drawArrow(geom.points.front(), { -geom.startDir.x, -geom.startDir.y });
    }
}

void drawNodeChromeAndPorts(Canvas& c, const el::graph::GraphModel& model, const el::graph::GraphNode& node,
                            const NodeGraphRuntime& rt, bool containerBackOnly) {
    const Rect wb = model.worldBounds(node.id);
    const bool selected = model.isNodeSelected(node.id);
    const bool hovered = (rt.hoveredNode == node.id);

    NodeContext ctx;
    ctx.selected = selected;
    ctx.hovered = hovered;
    ctx.dragging = rt.draggingNodes && selected;
    ctx.hoveredPort = (hovered ? rt.hoveredPort : el::graph::kInvalidPortId);
    ctx.zoom = rt.viewport.zoom();
    NodeVisualStyle style{};
    if (rt.props.resolveNodeStyle) style = rt.props.resolveNodeStyle(node, ctx);

    const Color primary = Tok::color(Tk::kColorPrimary);
    const Color borderBase = style.borderColor.a() > 0 ? style.borderColor : Tok::color(Tk::kColorBorderBase);

    if (containerBackOnly) {
        if (!node.isContainer) {
            if (style.shadow) {
                const Rect sh{ wb.x, wb.y + 2.5f, wb.w, wb.h };
                c.fillRoundRect(sh, style.cornerRadius, Color(0x16000000u));
            }
            return;
        }
        const Color fill = Tok::color(Tk::kColorBgCard).withAlpha(0.55f);
        c.fillRoundRect(wb, style.cornerRadius, fill);
        c.strokeRoundRect(wb, style.cornerRadius, selected ? primary : borderBase,
                          selected ? 2.f : style.borderWidth);
        return;
    }

    if (style.highlightColor.a() > 0) {
        const Rect hl{ wb.x - 3.f, wb.y - 3.f, wb.w + 6.f, wb.h + 6.f };
        c.strokeRoundRect(hl, style.cornerRadius + 2.f, style.highlightColor, 2.f);
    }
    if (selected) {
        c.strokeRoundRect(wb, style.cornerRadius, primary, 2.2f);
    } else if (hovered) {
        c.strokeRoundRect(wb, style.cornerRadius, primary.withAlpha(0.7f), 1.6f);
    }

    if (rt.connecting || hovered || selected) {
        const float portR = 4.5f;
        const Color cardBg = Tok::color(Tk::kColorBgCard);
        for (const auto& port : node.ports) {
            const Point pp = model.portWorldPosition(node.id, port.id);
            const bool isSnap = rt.connectSnapTarget.has_value() &&
                                rt.connectSnapTarget->node == node.id &&
                                rt.connectSnapTarget->port == port.id;
            const bool isHoveredPort = (hovered && rt.hoveredPort == port.id) ||
                                       (rt.connecting && rt.connectFrom.node == node.id &&
                                        rt.connectFrom.port == port.id);
            const float r = (isSnap || isHoveredPort) ? portR * 1.45f : portR;
            const Color strokeCol = (isSnap || isHoveredPort) ? primary : borderBase;
            const Color fillCol = isSnap ? primary : cardBg;
            c.fillEllipse({ pp.x - r, pp.y - r, r * 2.f, r * 2.f }, fillCol);
            // 描边采用略大底圆叠加，避免小圆 Path 细线失真
            if (!isSnap) {
                Path ring;
                ring.addCircle(pp.x, pp.y, r);
                c.strokePath(ring, strokeCol, 1.5f);
            }
        }
    }
}

}  // namespace

void paintGraphBackground(Canvas& c, const Rect& viewportRect, const ViewportController&,
                          const NodeGraphRuntime& rt) {
    if (!rt.props.model) return;
    const auto& model = *rt.props.model;
    const Rect worldVis = rt.viewport.visibleWorldRect();
    const float pad = 96.f / std::max(0.1f, rt.viewport.zoom());
    const Rect cullRect{ worldVis.x - pad, worldVis.y - pad, worldVis.w + pad * 2.f, worldVis.h + pad * 2.f };

    // 1. 容器背景与非容器卡片阴影先画
    for (el::graph::NodeId nid : rt.visibleNodeIds) {
        if (const auto* n = model.findNode(nid)) {
            drawNodeChromeAndPorts(c, model, *n, rt, true);
        }
    }

    // 2. 分层边绘制（使用双修订号缓存，普通边优先，悬停与选中边最后画在最上层）
    ensureEdgeCache(rt);
    const auto& edges = model.edges();
    const Color defaultCol = Tok::color(Tk::kColorTextSecondary);
    const Color primary = Tok::color(Tk::kColorPrimary);

    auto drawEdgePass = [&](bool activeOnly) {
        for (size_t i = 0; i < edges.size() && i < rt.cachedEdgeGeoms.size(); ++i) {
            const auto& e = edges[i];
            if (!model.isNodeVisibleInHierarchy(e.fromNode) || !model.isNodeVisibleInHierarchy(e.toNode)) {
                continue;
            }
            const bool active = model.isEdgeSelected(e.id) || (rt.hoveredEdge == e.id);
            if (active != activeOnly) continue;
            const auto& geom = rt.cachedEdgeGeoms[i];
            if (geom.bounds.intersect(cullRect).empty()) continue;
            const Color col = active ? primary : (e.style.color.a() > 0 ? e.style.color : defaultCol);
            const float w = active ? std::max(2.4f, e.style.strokeWidth + 0.8f) : e.style.strokeWidth;
            strokeSingleEdge(c, geom, e, col, w);
        }
    };
    drawEdgePass(false);
    drawEdgePass(true);
    (void)viewportRect;
}

void paintGraphForeground(Canvas& c, const Rect& viewportRect, const ViewportController& vc,
                          const NodeGraphRuntime& rt) {
    if (!rt.props.model) return;
    const auto& model = *rt.props.model;
    const float z = std::max(1e-4f, vc.zoom());
    const Point pan = vc.pan();

    Mat3x2 worldToScreenMat;
    worldToScreenMat.m11 = z;
    worldToScreenMat.m22 = z;
    worldToScreenMat.dx = viewportRect.x + pan.x;
    worldToScreenMat.dy = viewportRect.y + pan.y;

    c.pushTransform(worldToScreenMat);

    // 1. 节点选框、悬停框与端口圆点
    for (el::graph::NodeId nid : rt.visibleNodeIds) {
        if (const auto* n = model.findNode(nid)) {
            drawNodeChromeAndPorts(c, model, *n, rt, false);
        }
    }

    // 2. 对齐辅助参考线
    if (!rt.alignGuides.empty()) {
        const Color guideCol = Tok::color(Tk::kColorDanger);
        for (const auto& g : rt.alignGuides) {
            if (g.axis == Orientation::Vertical) {
                c.drawLineDashed({ g.worldPos, g.rangeStart }, { g.worldPos, g.rangeEnd },
                                 guideCol, 1.2f / z, 5.f / z, 3.f / z);
            } else {
                c.drawLineDashed({ g.rangeStart, g.worldPos }, { g.rangeEnd, g.worldPos },
                                 guideCol, 1.2f / z, 5.f / z, 3.f / z);
            }
        }
    }

    // 3. 实时端口拖拽连线预览（遵循真实端口所在边法向出射）
    if (rt.connecting) {
        el::graph::PortSide fromSide = el::graph::PortSide::Right;
        const Point p0 = model.portWorldPosition(rt.connectFrom.node, rt.connectFrom.port, &fromSide);
        el::graph::PortSide toSide = el::graph::PortSide::Left;
        Point p3 = rt.connectCursorWorld;
        if (rt.connectSnapTarget) {
            p3 = model.portWorldPosition(rt.connectSnapTarget->node, rt.connectSnapTarget->port, &toSide);
        } else {
            const float dx = p3.x - p0.x;
            const float dy = p3.y - p0.y;
            if (std::fabs(dx) >= std::fabs(dy)) toSide = dx >= 0.f ? el::graph::PortSide::Left : el::graph::PortSide::Right;
            else toSide = dy >= 0.f ? el::graph::PortSide::Top : el::graph::PortSide::Bottom;
        }
        auto sideDir = [](el::graph::PortSide s) -> Point {
            switch (s) {
            case el::graph::PortSide::Left:   return { -1.f, 0.f };
            case el::graph::PortSide::Right:  return { 1.f, 0.f };
            case el::graph::PortSide::Top:    return { 0.f, -1.f };
            case el::graph::PortSide::Bottom: return { 0.f, 1.f };
            }
            return { 1.f, 0.f };
        };
        const Point sd = sideDir(fromSide);
        const Point td = sideDir(toSide);
        const float h = std::clamp(std::hypot(p3.x - p0.x, p3.y - p0.y) * 0.45f, 32.f, 140.f);
        Path preview;
        preview.moveTo(p0.x, p0.y).cubicTo(p0.x + sd.x * h, p0.y + sd.y * h,
                                           p3.x + td.x * h, p3.y + td.y * h, p3.x, p3.y);
        const Color lineCol = rt.connectSnapTarget ? Tok::color(Tk::kColorSuccess) : Tok::color(Tk::kColorPrimary);
        c.strokePathDashed(preview, lineCol, 2.f, 6.f, 4.f);
    }

    // 4. 橡皮筋框选矩形
    if (rt.marqueeActive) {
        const float x0 = std::min(rt.marqueeStartWorld.x, rt.marqueeEndWorld.x);
        const float y0 = std::min(rt.marqueeStartWorld.y, rt.marqueeEndWorld.y);
        const float x1 = std::max(rt.marqueeStartWorld.x, rt.marqueeEndWorld.x);
        const float y1 = std::max(rt.marqueeStartWorld.y, rt.marqueeEndWorld.y);
        const Rect mr{ x0, y0, x1 - x0, y1 - y0 };
        const Color primary = Tok::color(Tk::kColorPrimary);
        c.fillRect(mr, primary.withAlpha(0.12f));
        c.strokeRoundRect(mr, 1.f, primary, 1.2f / z);
    }

    c.popTransform();

    // 5. 外部受控重排幽灵渲染扩展钩子（在屏幕视口坐标系，调用方可用 vc 换算坐标）
    if (rt.props.renderDragGhost) {
        rt.props.renderDragGhost(c, vc);
    }
}

}  // namespace el::ui::detail
