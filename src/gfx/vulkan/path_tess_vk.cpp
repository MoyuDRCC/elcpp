#include "vk_internal.h"

#include <algorithm>
#include <cmath>

namespace el::vk {
namespace {

constexpr float kPi = 3.14159265358979f;

void flattenCubic(Point p0, Point p1, Point p2, Point p3, float tol, std::vector<Point>& dst) {
    // Wang 公式估算分段数，确定性非递归展开，零栈溢出风险
    const float dx1 = p0.x - 2.f * p1.x + p2.x;
    const float dy1 = p0.y - 2.f * p1.y + p2.y;
    const float dx2 = p1.x - 2.f * p2.x + p3.x;
    const float dy2 = p1.y - 2.f * p2.y + p3.y;
    const float d = std::max(std::hypot(dx1, dy1), std::hypot(dx2, dy2));
    int n = 1;
    if (d > 1e-5f) {
        n = static_cast<int>(std::ceil(std::sqrt((3.f * d) / (4.f * std::max(tol, 0.05f)))));
    }
    n = std::clamp(n, 1, 64);
    for (int i = 1; i <= n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        const float u = 1.f - t;
        const float b0 = u * u * u;
        const float b1 = 3.f * u * u * t;
        const float b2 = 3.f * u * t * t;
        const float b3 = t * t * t;
        dst.push_back(Point{
            b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x,
            b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y,
        });
    }
}

void pushTri(std::vector<Point>& out, Point a, Point b, Point c) {
    out.push_back(a);
    out.push_back(b);
    out.push_back(c);
}

void pushQuad(std::vector<Point>& out, Point a, Point b, Point c, Point d) {
    pushTri(out, a, b, c);
    pushTri(out, a, c, d);
}

void pushCapFan(std::vector<Point>& out, Point center, float radius, float a0, float a1, float tol) {
    if (radius <= 0.01f) return;
    float sweep = a1 - a0;
    while (sweep < 0.f) sweep += 2.f * kPi;
    while (sweep > 2.f * kPi) sweep -= 2.f * kPi;
    if (sweep < 1e-4f) return;
    const float cosE = std::clamp(1.f - tol / std::max(radius, tol), -1.f, 1.f);
    const float stepAngle = std::max(0.15f, std::acos(cosE) * 2.f);
    const int steps = std::clamp(static_cast<int>(std::ceil(sweep / stepAngle)), 2, 24);
    Point prev{ center.x + std::cos(a0) * radius, center.y + std::sin(a0) * radius };
    for (int i = 1; i <= steps; ++i) {
        const float ang = a0 + sweep * (static_cast<float>(i) / static_cast<float>(steps));
        const Point next{ center.x + std::cos(ang) * radius, center.y + std::sin(ang) * radius };
        pushTri(out, center, prev, next);
        prev = next;
    }
}

void pushRoundJoin(std::vector<Point>& out, Point center, Point n0, Point n1, float radius, float tol) {
    const float cross = n0.x * n1.y - n0.y * n1.x;
    if (std::fabs(cross) < 1e-3f) return;
    const float a0 = std::atan2(n0.y, n0.x);
    const float a1 = std::atan2(n1.y, n1.x);
    if (cross > 0.f) {
        pushCapFan(out, center, radius, a0, a1, tol);
    } else {
        pushCapFan(out, center, radius, a1, a0, tol);
    }
}

void appendWidenOpenPolyline(const std::vector<Point>& pts, bool closed, float halfW, float tol,
                             std::vector<Point>& out) {
    if (pts.size() < 2 || halfW <= 0.f) return;
    std::vector<Point> clean;
    clean.reserve(pts.size());
    for (const Point& p : pts) {
        if (clean.empty() || std::hypot(p.x - clean.back().x, p.y - clean.back().y) > 1e-4f) {
            clean.push_back(p);
        }
    }
    if (closed && clean.size() >= 2 &&
        std::hypot(clean.front().x - clean.back().x, clean.front().y - clean.back().y) <= 1e-4f) {
        clean.pop_back();
    }
    if (clean.size() < 2) {
        if (!clean.empty()) pushCapFan(out, clean[0], halfW, 0.f, 2.f * kPi, tol);
        return;
    }

    const size_t segCount = closed ? clean.size() : (clean.size() - 1);
    std::vector<Point> normals(segCount);
    std::vector<Point> dirs(segCount);
    for (size_t i = 0; i < segCount; ++i) {
        const Point a = clean[i];
        const Point b = clean[(i + 1) % clean.size()];
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float len = std::max(std::hypot(dx, dy), 1e-5f);
        dirs[i] = Point{ dx / len, dy / len };
        normals[i] = Point{ -dy / len, dx / len };
    }

    for (size_t i = 0; i < segCount; ++i) {
        const Point a = clean[i];
        const Point b = clean[(i + 1) % clean.size()];
        const Point n = normals[i];
        const Point off{ n.x * halfW, n.y * halfW };
        pushQuad(out, Point{ a.x - off.x, a.y - off.y }, Point{ a.x + off.x, a.y + off.y },
                 Point{ b.x + off.x, b.y + off.y }, Point{ b.x - off.x, b.y - off.y });
    }

    const size_t joinStart = closed ? 0 : 1;
    const size_t joinEnd = closed ? segCount : (segCount);
    for (size_t i = joinStart; i < joinEnd; ++i) {
        const size_t prevSeg = (i + segCount - 1) % segCount;
        const size_t curSeg = i % segCount;
        const float cross = dirs[prevSeg].x * dirs[curSeg].y - dirs[prevSeg].y * dirs[curSeg].x;
        const Point pt = clean[i % clean.size()];
        if (cross > 1e-3f) {
            pushRoundJoin(out, pt, Point{ -normals[prevSeg].x, -normals[prevSeg].y },
                          Point{ -normals[curSeg].x, -normals[curSeg].y }, halfW, tol);
        } else if (cross < -1e-3f) {
            pushRoundJoin(out, pt, normals[prevSeg], normals[curSeg], halfW, tol);
        } else if (dirs[prevSeg].x * dirs[curSeg].x + dirs[prevSeg].y * dirs[curSeg].y < 0.f) {
            // 180 度折返加圆头
            pushCapFan(out, pt, halfW, 0.f, 2.f * kPi, tol);
        }
    }

    if (!closed) {
        const float a0 = std::atan2(normals[0].y, normals[0].x);
        pushCapFan(out, clean.front(), halfW, a0, a0 + kPi, tol);
        const float a1 = std::atan2(-normals.back().y, -normals.back().x);
        pushCapFan(out, clean.back(), halfW, a1, a1 + kPi, tol);
    }
}

void slicePolylineInterval(const std::vector<Point>& pts, bool closed, float lo, float hi,
                           std::vector<Point>& outSlice) {
    outSlice.clear();
    if (pts.size() < 2 || hi <= lo) return;
    const size_t count = closed ? pts.size() : (pts.size() - 1);
    float acc = 0.f;
    for (size_t i = 0; i < count; ++i) {
        const Point a = pts[i];
        const Point b = pts[(i + 1) % pts.size()];
        const float len = std::hypot(b.x - a.x, b.y - a.y);
        if (len <= 1e-5f) continue;
        const float segEnd = acc + len;
        if (segEnd >= lo && acc <= hi) {
            const float t0 = std::clamp((lo - acc) / len, 0.f, 1.f);
            const float t1 = std::clamp((hi - acc) / len, 0.f, 1.f);
            if (t1 > t0 + 1e-5f) {
                const Point p0{ a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0 };
                const Point p1{ a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1 };
                if (outSlice.empty()) outSlice.push_back(p0);
                outSlice.push_back(p1);
            }
        }
        acc = segEnd;
        if (acc >= hi) break;
    }
}

}  // namespace

void flattenPathPolys(const Path& path, float tolDip, std::vector<TessPoly>& outPolys, Rect* outBounds) {
    outPolys.clear();
    if (path.empty()) {
        if (outBounds) *outBounds = {};
        return;
    }
    const float tol = std::max(tolDip, 0.05f);
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    bool hasPt = false;
    auto recordPt = [&](Point p) {
        minX = std::min(minX, p.x);
        minY = std::min(minY, p.y);
        maxX = std::max(maxX, p.x);
        maxY = std::max(maxY, p.y);
        hasPt = true;
    };

    TessPoly cur;
    Point curPt{};
    for (const Path::Cmd& cmd : path.cmds()) {
        switch (cmd.kind) {
            case Path::Kind::MoveTo:
                if (!cur.pts.empty()) {
                    outPolys.push_back(std::move(cur));
                    cur = TessPoly{};
                }
                curPt = cmd.pts[0];
                cur.pts.push_back(curPt);
                recordPt(curPt);
                break;
            case Path::Kind::LineTo:
                if (cur.pts.empty()) cur.pts.push_back(curPt);
                curPt = cmd.pts[0];
                cur.pts.push_back(curPt);
                recordPt(curPt);
                break;
            case Path::Kind::CubicTo: {
                if (cur.pts.empty()) cur.pts.push_back(curPt);
                const size_t before = cur.pts.size();
                flattenCubic(curPt, cmd.pts[0], cmd.pts[1], cmd.pts[2], tol, cur.pts);
                for (size_t i = before; i < cur.pts.size(); ++i) recordPt(cur.pts[i]);
                curPt = cmd.pts[2];
                break;
            }
            case Path::Kind::Close:
                if (!cur.pts.empty()) {
                    cur.closed = true;
                    curPt = cur.pts.front();
                    outPolys.push_back(std::move(cur));
                    cur = TessPoly{};
                }
                break;
        }
    }
    if (!cur.pts.empty()) outPolys.push_back(std::move(cur));
    if (outBounds) {
        *outBounds = hasPt ? Rect{ minX, minY, std::max(0.f, maxX - minX), std::max(0.f, maxY - minY) } : Rect{};
    }
}

FlattenedPath buildFillFan(const std::vector<TessPoly>& polys, Rect bounds) {
    FlattenedPath res;
    res.bounds = bounds;
    for (const TessPoly& poly : polys) {
        if (poly.pts.size() < 3) continue;
        const Point anchor = poly.pts.front();
        for (size_t i = 1; i + 1 < poly.pts.size(); ++i) {
            pushTri(res.fanVertices, anchor, poly.pts[i], poly.pts[i + 1]);
        }
    }
    return res;
}

std::vector<Point> widenStrokePolys(const std::vector<TessPoly>& polys, float strokeWidth, float tolDip) {
    std::vector<Point> out;
    const float halfW = strokeWidth * 0.5f;
    if (halfW <= 0.f) return out;
    for (const TessPoly& poly : polys) {
        appendWidenOpenPolyline(poly.pts, poly.closed, halfW, tolDip, out);
    }
    return out;
}

float measurePolyLength(const std::vector<TessPoly>& polys) {
    float total = 0.f;
    for (const TessPoly& poly : polys) {
        if (poly.pts.size() < 2) continue;
        const size_t count = poly.closed ? poly.pts.size() : (poly.pts.size() - 1);
        for (size_t i = 0; i < count; ++i) {
            const Point a = poly.pts[i];
            const Point b = poly.pts[(i + 1) % poly.pts.size()];
            total += std::hypot(b.x - a.x, b.y - a.y);
        }
    }
    return total;
}

std::vector<Point> widenDashedPolys(const std::vector<TessPoly>& polys, float strokeWidth, float dashLen, float gapLen,
                                    float tolDip) {
    if (dashLen <= 0.f || gapLen <= 0.f) return widenStrokePolys(polys, strokeWidth, tolDip);
    std::vector<Point> out;
    const float halfW = strokeWidth * 0.5f;
    if (halfW <= 0.f) return out;
    const float period = dashLen + gapLen;
    std::vector<Point> slice;
    for (const TessPoly& poly : polys) {
        const std::vector<TessPoly> single{ poly };
        const float len = measurePolyLength(single);
        for (float t = 0.f; t < len; t += period) {
            slicePolylineInterval(poly.pts, poly.closed, t, std::min(len, t + dashLen), slice);
            if (slice.size() >= 2) appendWidenOpenPolyline(slice, false, halfW, tolDip, out);
        }
    }
    return out;
}

std::vector<Point> widenStrokePrefix(const std::vector<TessPoly>& polys, float strokeWidth, float maxLen, float tolDip) {
    std::vector<Point> out;
    const float halfW = strokeWidth * 0.5f;
    if (halfW <= 0.f || maxLen <= 0.f) return out;
    float rem = maxLen;
    std::vector<Point> slice;
    for (const TessPoly& poly : polys) {
        if (rem <= 0.f) break;
        const std::vector<TessPoly> single{ poly };
        const float len = measurePolyLength(single);
        if (rem >= len) {
            appendWidenOpenPolyline(poly.pts, poly.closed, halfW, tolDip, out);
            rem -= len;
        } else {
            slicePolylineInterval(poly.pts, poly.closed, 0.f, rem, slice);
            if (slice.size() >= 2) appendWidenOpenPolyline(slice, false, halfW, tolDip, out);
            rem = 0.f;
        }
    }
    return out;
}

}  // namespace el::vk
