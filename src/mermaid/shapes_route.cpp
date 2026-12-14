// 节点矢量形状生成、外轮廓精确求交、routePath 平滑圆角/贝塞尔路由与各类箭头（Flow/UML/ER 乌鸦脚）。
#include "mermaid_ir.h"

#include <algorithm>
#include <cmath>

namespace el::mermaid::detail {
namespace {

constexpr float kPi = 3.14159265358979323846f;

// 二次贝塞尔无损升阶为三次贝塞尔，写入 el::Path
void quadToCubic(Path& path, Point p0, Point q, Point p2) {
    const Point c1{ p0.x + (2.f / 3.f) * (q.x - p0.x), p0.y + (2.f / 3.f) * (q.y - p0.y) };
    const Point c2{ p2.x + (2.f / 3.f) * (q.x - p2.x), p2.y + (2.f / 3.f) * (q.y - p2.y) };
    path.cubicTo(c1.x, c1.y, c2.x, c2.y, p2.x, p2.y);
}

void buildPolygon(Path& p, const Point* pts, size_t count) {
    if (count == 0) return;
    p.moveTo(pts[0].x, pts[0].y);
    for (size_t i = 1; i < count; ++i) p.lineTo(pts[i].x, pts[i].y);
    p.close();
}

// 线段 ab 与线段 cd 求交（返回 t ∈ [0,1] 沿 ab）
bool segIntersect(Point a, Point b, Point c, Point d, float* outT, Point* outP) {
    const float rX = b.x - a.x, rY = b.y - a.y;
    const float sX = d.x - c.x, sY = d.y - c.y;
    const float denom = rX * sY - rY * sX;
    if (std::fabs(denom) < 1e-6f) return false;
    const float qpX = c.x - a.x, qpY = c.y - a.y;
    const float t = (qpX * sY - qpY * sX) / denom;
    const float u = (qpX * rY - qpY * rX) / denom;
    if (t >= -1e-4f && t <= 1.0001f && u >= -1e-4f && u <= 1.0001f) {
        if (outT) *outT = std::clamp(t, 0.f, 1.f);
        if (outP) *outP = { a.x + rX * t, a.y + rY * t };
        return true;
    }
    return false;
}

Point intersectPolygon(const Point* poly, size_t n, Point outside, Point inside) {
    float bestT = 2.f;
    Point best = inside;
    for (size_t i = 0; i < n; ++i) {
        float t = 0.f;
        Point hit{};
        if (segIntersect(outside, inside, poly[i], poly[(i + 1) % n], &t, &hit)) {
            if (t < bestT) {
                bestT = t;
                best = hit;
            }
        }
    }
    return best;
}

float markerTrimLen(ArrowHead head) {
    switch (head) {
    case ArrowHead::Normal:           return 6.f;
    case ArrowHead::Open:             return 2.f;
    case ArrowHead::Dot:              return 5.f;
    case ArrowHead::Cross:            return 4.f;
    case ArrowHead::UmlInherit:       return 10.f;
    case ArrowHead::UmlDiamondOpen:
    case ArrowHead::UmlDiamondFilled: return 13.f;
    case ArrowHead::ErZeroOrOne:
    case ArrowHead::ErOnlyOne:
    case ArrowHead::ErZeroOrMore:
    case ArrowHead::ErOneOrMore:      return 2.f;
    case ArrowHead::None:
    default:                          return 0.f;
    }
}

}  // namespace

Path buildNodeShapePath(NodeShape shape, float cx, float cy, float w, float h) {
    Path p;
    const float l = cx - w * 0.5f;
    const float r = cx + w * 0.5f;
    const float t = cy - h * 0.5f;
    const float b = cy + h * 0.5f;

    switch (shape) {
    case NodeShape::Rect:
    case NodeShape::Subroutine:
    case NodeShape::ClassBox:
    case NodeShape::ErEntityBox:
        p.addRoundRect(Rect{ l, t, w, h }, Corners(4.f));
        break;
    case NodeShape::RoundRect:
        p.addRoundRect(Rect{ l, t, w, h }, Corners(8.f));
        break;
    case NodeShape::ForkJoin:
        p.addRoundRect(Rect{ l, t, w, h }, Corners(3.f));
        break;
    case NodeShape::Stadium:
        p.addRoundRect(Rect{ l, t, w, h }, Corners(std::min(w, h) * 0.5f));
        break;
    case NodeShape::Circle:
    case NodeShape::DoubleCircle:
    case NodeShape::StateStart:
    case NodeShape::StateEnd:
        p.addCircle(cx, cy, std::min(w, h) * 0.5f);
        break;
    case NodeShape::Diamond: {
        const Point pts[4] = { { cx, t }, { r, cy }, { cx, b }, { l, cy } };
        buildPolygon(p, pts, 4);
        break;
    }
    case NodeShape::Hexagon: {
        const float cut = std::min(w * 0.22f, h * 0.45f);
        const Point pts[6] = {
            { l + cut, t }, { r - cut, t }, { r, cy },
            { r - cut, b }, { l + cut, b }, { l, cy },
        };
        buildPolygon(p, pts, 6);
        break;
    }
    case NodeShape::Parallelogram: {
        const float skew = std::min(16.f, w * 0.16f);
        const Point pts[4] = { { l + skew, t }, { r, t }, { r - skew, b }, { l, b } };
        buildPolygon(p, pts, 4);
        break;
    }
    case NodeShape::ParallelogramAlt: {
        const float skew = std::min(16.f, w * 0.16f);
        const Point pts[4] = { { l, t }, { r - skew, t }, { r, b }, { l + skew, b } };
        buildPolygon(p, pts, 4);
        break;
    }
    case NodeShape::Trapezoid: {
        const float inset = std::min(14.f, w * 0.15f);
        const Point pts[4] = { { l + inset, t }, { r - inset, t }, { r, b }, { l, b } };
        buildPolygon(p, pts, 4);
        break;
    }
    case NodeShape::TrapezoidAlt: {
        const float inset = std::min(14.f, w * 0.15f);
        const Point pts[4] = { { l, t }, { r, t }, { r - inset, b }, { l + inset, b } };
        buildPolygon(p, pts, 4);
        break;
    }
    case NodeShape::Asymmetric: {
        const float notch = std::min(14.f, h * 0.38f);
        const Point pts[5] = { { l, t }, { r, t }, { r, b }, { l, b }, { l + notch, cy } };
        buildPolygon(p, pts, 5);
        break;
    }
    case NodeShape::Cylinder: {
        const float ry = std::min(10.f, h * 0.18f);
        const float kx = w * 0.5f * 0.55228475f;
        const float ky = ry * 0.55228475f;
        const float topY = t + ry;
        const float botY = b - ry;
        // 完整外轮廓（上弧 + 右竖 + 下弧 + 左竖）
        p.moveTo(l, topY);
        p.cubicTo(l, topY - ky, cx - kx, t, cx, t);
        p.cubicTo(cx + kx, t, r, topY - ky, r, topY);
        p.lineTo(r, botY);
        p.cubicTo(r, botY + ky, cx + kx, b, cx, b);
        p.cubicTo(cx - kx, b, l, botY + ky, l, botY);
        p.close();
        break;
    }
    case NodeShape::NoteBox: {
        const float fold = 10.f;
        const Point pts[5] = { { l, t }, { r - fold, t }, { r, t + fold }, { r, b }, { l, b } };
        buildPolygon(p, pts, 5);
        break;
    }
    }
    return p;
}

Point intersectNodeShape(const GraphNode& node, Point outside, Point inside) {
    const float cx = node.x;
    const float cy = node.y;
    const float hw = node.w * 0.5f;
    const float hh = node.h * 0.5f;
    const float l = cx - hw, r = cx + hw, t = cy - hh, b = cy + hh;

    if (node.shape == NodeShape::Circle || node.shape == NodeShape::DoubleCircle ||
        node.shape == NodeShape::StateStart || node.shape == NodeShape::StateEnd) {
        const float rad = std::min(hw, hh);
        const float dx = outside.x - cx;
        const float dy = outside.y - cy;
        const float len = std::hypot(dx, dy);
        if (len < 1e-4f) return { cx, cy - rad };
        return { cx + dx / len * rad, cy + dy / len * rad };
    }
    if (node.shape == NodeShape::Diamond) {
        const Point pts[4] = { { cx, t }, { r, cy }, { cx, b }, { l, cy } };
        return intersectPolygon(pts, 4, outside, inside);
    }
    if (node.shape == NodeShape::Hexagon) {
        const float cut = std::min(node.w * 0.22f, node.h * 0.45f);
        const Point pts[6] = {
            { l + cut, t }, { r - cut, t }, { r, cy },
            { r - cut, b }, { l + cut, b }, { l, cy },
        };
        return intersectPolygon(pts, 6, outside, inside);
    }
    if (node.shape == NodeShape::Parallelogram) {
        const float skew = std::min(16.f, node.w * 0.16f);
        const Point pts[4] = { { l + skew, t }, { r, t }, { r - skew, b }, { l, b } };
        return intersectPolygon(pts, 4, outside, inside);
    }
    if (node.shape == NodeShape::ParallelogramAlt) {
        const float skew = std::min(16.f, node.w * 0.16f);
        const Point pts[4] = { { l, t }, { r - skew, t }, { r, b }, { l + skew, b } };
        return intersectPolygon(pts, 4, outside, inside);
    }
    if (node.shape == NodeShape::Trapezoid) {
        const float inset = std::min(14.f, node.w * 0.15f);
        const Point pts[4] = { { l + inset, t }, { r - inset, t }, { r, b }, { l, b } };
        return intersectPolygon(pts, 4, outside, inside);
    }
    if (node.shape == NodeShape::TrapezoidAlt) {
        const float inset = std::min(14.f, node.w * 0.15f);
        const Point pts[4] = { { l, t }, { r, t }, { r - inset, b }, { l + inset, b } };
        return intersectPolygon(pts, 4, outside, inside);
    }
    // 矩形/圆角/胶囊/卡片：按包围盒四边求交
    const Point box[4] = { { l, t }, { r, t }, { r, b }, { l, b } };
    return intersectPolygon(box, 4, outside, inside);
}

void buildGraphPathsAndMarkers(GraphIR& g) {
    // 1. 预编译每个节点的矢量轮廓
    for (auto& n : g.nodes) {
        if (!n.isCluster) {
            n.cachedShapePath = buildNodeShapePath(n.shape, n.x, n.y, n.w, n.h);
        }
    }

    // 2. 为每条边做轮廓求交、箭头退让并生成平滑圆角/贝塞尔路径
    for (auto& e : g.edges) {
        e.cachedPath.clear();
        if (e.src < 0 || e.dst < 0 || e.route.size() < 2) continue;

        const auto& srcNode = g.nodes[e.src];
        const auto& dstNode = g.nodes[e.dst];

        std::vector<Point> pts;
        pts.reserve(e.route.size());
        for (const auto& rp : e.route) pts.push_back({ rp.x, rp.y });

        // 对非自环边的首尾点做外轮廓精确求交（菱形/圆形/六边形/卡片边缘精准贴合）
        if (e.src != e.dst) {
            pts.front() = intersectNodeShape(srcNode, pts[1], Point{ srcNode.x, srcNode.y });
            pts.back() = intersectNodeShape(dstNode, pts[pts.size() - 2], Point{ dstNode.x, dstNode.y });
        }

        // 剔除极近重复点
        std::vector<Point> clean;
        clean.reserve(pts.size());
        for (const auto& p : pts) {
            if (clean.empty() || std::hypot(p.x - clean.back().x, p.y - clean.back().y) > 0.5f) {
                clean.push_back(p);
            }
        }
        if (clean.size() < 2) continue;

        // 记录起止尖端与切线方向
        {
            Point a = clean[0], b = clean[1];
            float len = std::hypot(a.x - b.x, a.y - b.y);
            e.startTip = a;
            e.startDir = (len > 1e-4f) ? Point{ (a.x - b.x) / len, (a.y - b.y) / len } : Point{ 0.f, -1.f };
            const float trimS = markerTrimLen(e.startArrow);
            if (trimS > 0.f && len > trimS + 2.f) {
                clean[0] = { a.x - e.startDir.x * trimS, a.y - e.startDir.y * trimS };
            }
        }
        {
            Point a = clean[clean.size() - 2], b = clean.back();
            float len = std::hypot(b.x - a.x, b.y - a.y);
            e.endTip = b;
            e.endDir = (len > 1e-4f) ? Point{ (b.x - a.x) / len, (b.y - a.y) / len } : Point{ 0.f, 1.f };
            const float trimE = markerTrimLen(e.endArrow);
            if (trimE > 0.f && len > trimE + 2.f) {
                clean.back() = { b.x - e.endDir.x * trimE, b.y - e.endDir.y * trimE };
            }
        }

        // 构建平滑路径：2 点直连或 S-曲线，>=3 点在每个拐角做圆弧/三次贝塞尔平滑过渡
        Path& path = e.cachedPath;
        if (clean.size() == 2) {
            const Point a = clean[0], b = clean[1];
            const float dx = b.x - a.x, dy = b.y - a.y;
            const bool verticalFlow = (e.route.front().axis == 0);
            if (verticalFlow && std::fabs(dx) > 4.f && std::fabs(dy) > 12.f) {
                const float h = dy * 0.45f;
                path.moveTo(a.x, a.y);
                path.cubicTo(a.x, a.y + h, b.x, b.y - h, b.x, b.y);
            } else if (!verticalFlow && std::fabs(dy) > 4.f && std::fabs(dx) > 12.f) {
                const float h = dx * 0.45f;
                path.moveTo(a.x, a.y);
                path.cubicTo(a.x + h, a.y, b.x - h, b.y, b.x, b.y);
            } else {
                path.moveTo(a.x, a.y);
                path.lineTo(b.x, b.y);
            }
        } else {
            constexpr float kCornerR = 8.f;
            path.moveTo(clean[0].x, clean[0].y);
            Point cur = clean[0];
            for (size_t i = 1; i + 1 < clean.size(); ++i) {
                const Point prev = clean[i - 1];
                const Point mid = clean[i];
                const Point next = clean[i + 1];
                const float d1 = std::hypot(mid.x - prev.x, mid.y - prev.y);
                const float d2 = std::hypot(next.x - mid.x, next.y - mid.y);
                const float r = std::min({ kCornerR, d1 * 0.45f, d2 * 0.45f });
                if (r < 0.5f) {
                    path.lineTo(mid.x, mid.y);
                    cur = mid;
                    continue;
                }
                const Point pIn{ mid.x - (mid.x - prev.x) / d1 * r, mid.y - (mid.y - prev.y) / d1 * r };
                const Point pOut{ mid.x + (next.x - mid.x) / d2 * r, mid.y + (next.y - mid.y) / d2 * r };
                path.lineTo(pIn.x, pIn.y);
                quadToCubic(path, pIn, mid, pOut);
                cur = pOut;
            }
            (void)cur;
            path.lineTo(clean.back().x, clean.back().y);
        }
    }
}

void drawArrowHead(Canvas& canvas, ArrowHead head, Point tip, Point dir, Color stroke, Color fillBg,
                   float lineWidth) {
    if (head == ArrowHead::None) return;
    const float len = std::hypot(dir.x, dir.y);
    const Point u = (len > 1e-4f) ? Point{ dir.x / len, dir.y / len } : Point{ 0.f, 1.f };
    const Point perp{ -u.y, u.x };

    auto pt = [&](float back, float side) -> Point {
        return { tip.x - u.x * back + perp.x * side, tip.y - u.y * back + perp.y * side };
    };

    switch (head) {
    case ArrowHead::Normal: {
        Path p;
        const Point a = tip;
        const Point b = pt(9.5f, 4.2f);
        const Point c = pt(7.2f, 0.f);
        const Point d = pt(9.5f, -4.2f);
        p.moveTo(a.x, a.y).lineTo(b.x, b.y).lineTo(c.x, c.y).lineTo(d.x, d.y).close();
        canvas.fillPath(p, stroke);
        break;
    }
    case ArrowHead::Open: {
        const Point b = pt(9.f, 4.5f);
        const Point d = pt(9.f, -4.5f);
        canvas.drawLine(b, tip, stroke, std::max(1.4f, lineWidth));
        canvas.drawLine(d, tip, stroke, std::max(1.4f, lineWidth));
        break;
    }
    case ArrowHead::Dot: {
        const Point c = pt(4.5f, 0.f);
        canvas.fillEllipse(Rect{ c.x - 4.f, c.y - 4.f, 8.f, 8.f }, stroke);
        break;
    }
    case ArrowHead::Cross: {
        const Point a1 = pt(2.f, -4.f), a2 = pt(10.f, 4.f);
        const Point b1 = pt(2.f, 4.f), b2 = pt(10.f, -4.f);
        canvas.drawLine(a1, a2, stroke, std::max(1.6f, lineWidth));
        canvas.drawLine(b1, b2, stroke, std::max(1.6f, lineWidth));
        break;
    }
    case ArrowHead::UmlInherit: {
        Path p;
        const Point b = pt(11.f, 5.5f);
        const Point d = pt(11.f, -5.5f);
        p.moveTo(tip.x, tip.y).lineTo(b.x, b.y).lineTo(d.x, d.y).close();
        canvas.fillPath(p, fillBg);
        canvas.strokePath(p, stroke, std::max(1.5f, lineWidth));
        break;
    }
    case ArrowHead::UmlDiamondOpen:
    case ArrowHead::UmlDiamondFilled: {
        Path p;
        const Point a = tip;
        const Point b = pt(7.f, 4.5f);
        const Point c = pt(14.f, 0.f);
        const Point d = pt(7.f, -4.5f);
        p.moveTo(a.x, a.y).lineTo(b.x, b.y).lineTo(c.x, c.y).lineTo(d.x, d.y).close();
        canvas.fillPath(p, head == ArrowHead::UmlDiamondFilled ? stroke : fillBg);
        canvas.strokePath(p, stroke, std::max(1.4f, lineWidth));
        break;
    }
    case ArrowHead::ErOnlyOne: {
        const float w = std::max(1.5f, lineWidth);
        canvas.drawLine(pt(5.f, -5.5f), pt(5.f, 5.5f), stroke, w);
        canvas.drawLine(pt(9.f, -5.5f), pt(9.f, 5.5f), stroke, w);
        break;
    }
    case ArrowHead::ErZeroOrOne: {
        const float w = std::max(1.5f, lineWidth);
        canvas.drawLine(pt(5.f, -5.5f), pt(5.f, 5.5f), stroke, w);
        const Point c = pt(11.5f, 0.f);
        Path ring;
        ring.addCircle(c.x, c.y, 3.8f);
        canvas.fillPath(ring, fillBg);
        canvas.strokePath(ring, stroke, w);
        break;
    }
    case ArrowHead::ErOneOrMore: {
        const float w = std::max(1.5f, lineWidth);
        canvas.drawLine(pt(9.5f, 0.f), pt(1.5f, -5.5f), stroke, w);
        canvas.drawLine(pt(9.5f, 0.f), pt(1.5f, 5.5f), stroke, w);
        canvas.drawLine(pt(11.f, -5.5f), pt(11.f, 5.5f), stroke, w);
        break;
    }
    case ArrowHead::ErZeroOrMore: {
        const float w = std::max(1.5f, lineWidth);
        canvas.drawLine(pt(9.f, 0.f), pt(1.5f, -5.5f), stroke, w);
        canvas.drawLine(pt(9.f, 0.f), pt(1.5f, 5.5f), stroke, w);
        const Point c = pt(13.5f, 0.f);
        Path ring;
        ring.addCircle(c.x, c.y, 3.8f);
        canvas.fillPath(ring, fillBg);
        canvas.strokePath(ring, stroke, w);
        break;
    }
    case ArrowHead::None:
        break;
    }
}

}  // namespace el::mermaid::detail
