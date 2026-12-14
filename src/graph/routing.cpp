// el_graph 边路由（Bezier / 正交折线 / 直线 / 自环 / 平行边错开）与精确距离命中测试。
#include "el/graph/routing.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace el::graph {

namespace {

Point sideNormal(PortSide s) {
    switch (s) {
    case PortSide::Left:   return { -1.f, 0.f };
    case PortSide::Right:  return { 1.f, 0.f };
    case PortSide::Top:    return { 0.f, -1.f };
    case PortSide::Bottom: return { 0.f, 1.f };
    }
    return { 1.f, 0.f };
}

Point normalizeDir(Point v) {
    const float len = std::hypot(v.x, v.y);
    return len > 1e-4f ? Point{ v.x / len, v.y / len } : Point{ 1.f, 0.f };
}

Point evalCubic(Point p0, Point p1, Point p2, Point p3, float t) {
    const float u = 1.f - t;
    const float b0 = u * u * u;
    const float b1 = 3.f * u * u * t;
    const float b2 = 3.f * u * t * t;
    const float b3 = t * t * t;
    return {
        b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x,
        b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y,
    };
}

Point evalCubicTangent(Point p0, Point p1, Point p2, Point p3, float t) {
    const float u = 1.f - t;
    const float dx = 3.f * u * u * (p1.x - p0.x) + 6.f * u * t * (p2.x - p1.x) + 3.f * t * t * (p3.x - p2.x);
    const float dy = 3.f * u * u * (p1.y - p0.y) + 6.f * u * t * (p2.y - p1.y) + 3.f * t * t * (p3.y - p2.y);
    return normalizeDir({ dx, dy });
}

float distPointToSegment(Point p, Point a, Point b) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len2 = dx * dx + dy * dy;
    if (len2 < 1e-6f) return std::hypot(p.x - a.x, p.y - a.y);
    const float t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.f, 1.f);
    const Point proj{ a.x + t * dx, a.y + t * dy };
    return std::hypot(p.x - proj.x, p.y - proj.y);
}

Rect computePointsBounds(const std::vector<Point>& pts, float margin = 8.f) {
    if (pts.empty()) return {};
    float minX = pts[0].x, minY = pts[0].y, maxX = pts[0].x, maxY = pts[0].y;
    for (const auto& p : pts) {
        minX = std::min(minX, p.x);
        minY = std::min(minY, p.y);
        maxX = std::max(maxX, p.x);
        maxY = std::max(maxY, p.y);
    }
    return { minX - margin, minY - margin, (maxX - minX) + margin * 2.f, (maxY - minY) + margin * 2.f };
}

}  // namespace

std::vector<std::pair<int, int>> computeParallelEdgeIndices(const GraphModel& model) {
    const auto& edges = model.edges();
    std::vector<std::pair<int, int>> out(edges.size(), { 0, 1 });

    using Key = std::tuple<NodeId, PortId, NodeId, PortId>;
    std::map<Key, std::vector<size_t>> groups;
    for (size_t i = 0; i < edges.size(); ++i) {
        const auto& e = edges[i];
        if (e.fromNode == e.toNode) {
            // 同节点全部自环归入一组错开外环半径，即使使用不同端口对也不重叠
            groups[Key{ e.fromNode, 0, e.fromNode, 0 }].push_back(i);
            continue;
        }
        auto a = std::make_pair(e.fromNode, e.fromPort);
        auto b = std::make_pair(e.toNode, e.toPort);
        if (b < a) std::swap(a, b);
        groups[Key{ a.first, a.second, b.first, b.second }].push_back(i);
    }
    for (const auto& kv : groups) {
        const int count = static_cast<int>(kv.second.size());
        for (int k = 0; k < count; ++k) {
            out[kv.second[static_cast<size_t>(k)]] = { k, count };
        }
    }
    return out;
}

EdgeGeometry computeEdgeGeometry(const GraphModel& model, const GraphEdge& edge,
                                 int parallelIndex, int parallelCount) {
    EdgeGeometry g;
    PortSide srcSide = model.resolveEdgeEndpointSide(edge, true);
    PortSide dstSide = model.resolveEdgeEndpointSide(edge, false);
    const Point p0 = model.portWorldPosition(edge.fromNode, edge.fromPort);
    const Point p3 = model.portWorldPosition(edge.toNode, edge.toPort);
    const Point sNorm = sideNormal(srcSide);
    const Point dNorm = sideNormal(dstSide);
    g.startDir = sNorm;
    g.endDir = { -dNorm.x, -dNorm.y };

    const float stagger = (parallelCount > 1)
                              ? (static_cast<float>(parallelIndex) - static_cast<float>(parallelCount - 1) * 0.5f) * 16.f
                              : 0.f;

    // 自环边：从实际端口锚点与外法向出发形成可读弧环，同节点多自环按索引递进错开
    if (edge.fromNode == edge.toNode) {
        g.isSelfLoop = true;
        g.isCubicBezier = true;
        const float loopExpand = 44.f + static_cast<float>(parallelIndex) * 18.f;
        const Point sTan{ -sNorm.y, sNorm.x };
        const Point dTan{ -dNorm.y, dNorm.x };
        Point a0 = p0;
        Point a3 = p3;
        if (std::hypot(a3.x - a0.x, a3.y - a0.y) < 4.f) {
            a0 = { p0.x - sTan.x * 6.f, p0.y - sTan.y * 6.f };
            a3 = { p3.x + dTan.x * 6.f, p3.y + dTan.y * 6.f };
        }
        const Point c1{ a0.x + sNorm.x * loopExpand + sTan.x * (loopExpand * 0.45f),
                        a0.y + sNorm.y * loopExpand + sTan.y * (loopExpand * 0.45f) };
        const Point c2{ a3.x + dNorm.x * loopExpand - dTan.x * (loopExpand * 0.45f),
                        a3.y + dNorm.y * loopExpand - dTan.y * (loopExpand * 0.45f) };
        g.points = { a0, c1, c2, a3 };
        g.startDir = normalizeDir({ c1.x - a0.x, c1.y - a0.y });
        g.endDir = normalizeDir({ a3.x - c2.x, a3.y - c2.y });
        g.midPoint = evalCubic(a0, c1, c2, a3, 0.5f);
        g.midTangent = evalCubicTangent(a0, c1, c2, a3, 0.5f);
        g.bounds = computePointsBounds(g.points, 12.f);
        return g;
    }

    // 规范化法向基准：确保 A->B 与 B->A 反向平行边取相同世界法向，按正负 stagger 分列两侧
    const bool forwardCanon =
        (edge.fromNode < edge.toNode) || (edge.fromNode == edge.toNode && edge.fromPort <= edge.toPort);
    const Point canonChord = forwardCanon ? Point{ p3.x - p0.x, p3.y - p0.y } : Point{ p0.x - p3.x, p0.y - p3.y };
    const Point canonDir = normalizeDir(canonChord);
    const Point canonPerp{ -canonDir.y, canonDir.x };

    if (edge.routing == EdgeRouting::Straight) {
        g.isCubicBezier = false;
        const Point dir = normalizeDir({ p3.x - p0.x, p3.y - p0.y });
        if (std::fabs(stagger) > 0.1f) {
            const Point mid{ (p0.x + p3.x) * 0.5f + canonPerp.x * stagger,
                             (p0.y + p3.y) * 0.5f + canonPerp.y * stagger };
            g.points = { p0, mid, p3 };
            g.midPoint = mid;
            g.startDir = normalizeDir({ mid.x - p0.x, mid.y - p0.y });
            g.endDir = normalizeDir({ p3.x - mid.x, p3.y - mid.y });
        } else {
            g.points = { p0, p3 };
            g.midPoint = { (p0.x + p3.x) * 0.5f, (p0.y + p3.y) * 0.5f };
            g.startDir = dir;
            g.endDir = dir;
        }
        g.midTangent = dir;
        g.bounds = computePointsBounds(g.points, 8.f);
        return g;
    }

    if (edge.routing == EdgeRouting::Orthogonal) {
        g.isCubicBezier = false;
        const float stub = 24.f;
        const Point e0{ p0.x + sNorm.x * stub, p0.y + sNorm.y * stub };
        const Point e3{ p3.x + dNorm.x * stub, p3.y + dNorm.y * stub };
        const bool srcHoriz = (srcSide == PortSide::Left || srcSide == PortSide::Right);
        const bool dstHoriz = (dstSide == PortSide::Left || dstSide == PortSide::Right);
        g.points.push_back(p0);
        g.points.push_back(e0);
        if (srcHoriz == dstHoriz) {
            if (srcHoriz) {
                const float midX = (e0.x + e3.x) * 0.5f + stagger;
                g.points.push_back({ midX, e0.y });
                g.points.push_back({ midX, e3.y });
            } else {
                const float midY = (e0.y + e3.y) * 0.5f + stagger;
                g.points.push_back({ e0.x, midY });
                g.points.push_back({ e3.x, midY });
            }
        } else if (srcHoriz) {
            if (std::fabs(stagger) > 0.1f) {
                g.points.push_back({ e0.x, e0.y + stagger });
                g.points.push_back({ e3.x, e0.y + stagger });
            } else {
                g.points.push_back({ e3.x, e0.y });
            }
        } else {
            if (std::fabs(stagger) > 0.1f) {
                g.points.push_back({ e0.x + stagger, e0.y });
                g.points.push_back({ e0.x + stagger, e3.y });
            } else {
                g.points.push_back({ e0.x, e3.y });
            }
        }
        g.points.push_back(e3);
        g.points.push_back(p3);

        const size_t midIdx = g.points.size() / 2;
        const Point& ma = g.points[midIdx - 1];
        const Point& mb = g.points[midIdx];
        g.midPoint = { (ma.x + mb.x) * 0.5f, (ma.y + mb.y) * 0.5f };
        g.midTangent = normalizeDir({ mb.x - ma.x, mb.y - ma.y });
        g.bounds = computePointsBounds(g.points, 10.f);
        return g;
    }

    // Bezier 默认三次曲线，使用规范化法向对平行边与双向边稳定错开
    g.isCubicBezier = true;
    const float dist = std::hypot(p3.x - p0.x, p3.y - p0.y);
    const float handle = std::clamp(dist * 0.45f, 36.f, 160.f);
    const Point c1{ p0.x + sNorm.x * handle + canonPerp.x * stagger,
                    p0.y + sNorm.y * handle + canonPerp.y * stagger };
    const Point c2{ p3.x + dNorm.x * handle + canonPerp.x * stagger,
                    p3.y + dNorm.y * handle + canonPerp.y * stagger };
    g.points = { p0, c1, c2, p3 };
    g.midPoint = evalCubic(p0, c1, c2, p3, 0.5f);
    g.midTangent = evalCubicTangent(p0, c1, c2, p3, 0.5f);
    g.bounds = computePointsBounds(g.points, 16.f);
    return g;
}

float distanceToEdge(const EdgeGeometry& geom, Point worldPt) {
    if (geom.points.size() < 2) return 1e9f;
    float best = 1e9f;
    if (geom.isCubicBezier && geom.points.size() >= 4) {
        constexpr int kSteps = 20;
        Point prev = geom.points[0];
        for (int i = 1; i <= kSteps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSteps);
            const Point cur = evalCubic(geom.points[0], geom.points[1], geom.points[2], geom.points[3], t);
            best = std::min(best, distPointToSegment(worldPt, prev, cur));
            prev = cur;
        }
        return best;
    }
    for (size_t i = 1; i < geom.points.size(); ++i) {
        best = std::min(best, distPointToSegment(worldPt, geom.points[i - 1], geom.points[i]));
    }
    return best;
}

EdgeId hitTestEdge(const GraphModel& model, Point worldPt, float tolerance) {
    const auto parallelInfo = computeParallelEdgeIndices(model);
    const auto& edges = model.edges();
    for (size_t i = edges.size(); i > 0; --i) {
        const auto& e = edges[i - 1];
        if (!model.isNodeVisibleInHierarchy(e.fromNode) || !model.isNodeVisibleInHierarchy(e.toNode)) {
            continue;
        }
        const auto [pIdx, pCnt] = parallelInfo[i - 1];
        const EdgeGeometry geom = computeEdgeGeometry(model, e, pIdx, pCnt);
        if (!geom.bounds.contains(worldPt)) {
            const Rect inflated{
                geom.bounds.x - tolerance, geom.bounds.y - tolerance,
                geom.bounds.w + tolerance * 2.f, geom.bounds.h + tolerance * 2.f,
            };
            if (!inflated.contains(worldPt)) continue;
        }
        if (distanceToEdge(geom, worldPt) <= tolerance) return e.id;
    }
    return kInvalidEdgeId;
}

}  // namespace el::graph
