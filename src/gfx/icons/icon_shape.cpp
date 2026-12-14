// 图标几何共享件实现：极坐标取点、圆角多边形，以及被多枚图标复用为底形的构造件。
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {

constexpr float kDegToRad = 3.14159265358979f / 180.f;

Point polar(float cx, float cy, float r, float deg) {
    return { cx + r * std::cos(deg * kDegToRad), cy + r * std::sin(deg * kDegToRad) };
}

// 搜索底形：放大/缩小图标都在它基础上添笔画，故归入共享构造件
void iconSearch(IconLayers& l) {
    l.subtleFill.addCircle(10.6f, 10.6f, 6.2f);
    l.stroke.addCircle(10.6f, 10.6f, 6.2f);
    l.stroke.moveTo(15.1f, 15.1f).lineTo(19.6f, 19.6f);
}

void addRoundedPolygon(Path& path, const Point* pts, size_t n, float cornerTrim) {
    if (n < 3) return;
    auto edgeVec = [](Point a, Point b, float& len) -> Point {
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        len = std::hypot(dx, dy);
        return len > 1e-4f ? Point{ dx / len, dy / len } : Point{ 0.f, 0.f };
    };
    for (size_t i = 0; i < n; ++i) {
        const Point prev = pts[(i + n - 1) % n];
        const Point curr = pts[i];
        const Point next = pts[(i + 1) % n];
        float lenIn = 0.f, lenOut = 0.f;
        const Point uIn = edgeVec(prev, curr, lenIn);
        const Point uOut = edgeVec(curr, next, lenOut);
        const float d = std::min(cornerTrim, std::min(lenIn, lenOut) * 0.45f);
        const Point a{ curr.x - uIn.x * d, curr.y - uIn.y * d };
        const Point b{ curr.x + uOut.x * d, curr.y + uOut.y * d };
        if (i == 0) path.moveTo(a.x, a.y);
        else path.lineTo(a.x, a.y);
        constexpr float kHandle = 0.62f;
        path.cubicTo(a.x + (curr.x - a.x) * kHandle, a.y + (curr.y - a.y) * kHandle,
                     b.x + (curr.x - b.x) * kHandle, b.y + (curr.y - b.y) * kHandle, b.x, b.y);
    }
    path.close();
}

void addShieldContour(Path& p) {
    p.moveTo(12.f, 2.8f)
        .lineTo(19.2f, 5.5f)
        .cubicTo(19.6f, 5.65f, 19.8f, 6.0f, 19.8f, 6.4f)
        .lineTo(19.8f, 11.6f)
        .cubicTo(19.8f, 16.2f, 16.5f, 19.5f, 12.f, 21.2f)
        .cubicTo(7.5f, 19.5f, 4.2f, 16.2f, 4.2f, 11.6f)
        .lineTo(4.2f, 6.4f)
        .cubicTo(4.2f, 6.0f, 4.4f, 5.65f, 4.8f, 5.5f)
        .close();
}

void addFolderBase(IconLayers& l) {
    auto build = [](Path& p) {
        p.moveTo(3.5f, 6.8f)
            .cubicTo(3.5f, 5.7f, 4.4f, 4.8f, 5.5f, 4.8f)
            .lineTo(9.4f, 4.8f)
            .lineTo(11.6f, 7.4f)
            .lineTo(18.5f, 7.4f)
            .cubicTo(19.6f, 7.4f, 20.5f, 8.3f, 20.5f, 9.4f)
            .lineTo(20.5f, 17.4f)
            .cubicTo(20.5f, 18.5f, 19.6f, 19.4f, 18.5f, 19.4f)
            .lineTo(5.5f, 19.4f)
            .cubicTo(4.4f, 19.4f, 3.5f, 18.5f, 3.5f, 17.4f)
            .close();
    };
    build(l.subtleFill);
    build(l.stroke);
}

void addPageBase(IconLayers& l) {
    auto build = [](Path& p) {
        p.moveTo(7.0f, 3.2f)
            .lineTo(14.0f, 3.2f)
            .lineTo(18.8f, 8.0f)
            .lineTo(18.8f, 19.0f)
            .cubicTo(18.8f, 20.0f, 18.0f, 20.8f, 17.0f, 20.8f)
            .lineTo(7.0f, 20.8f)
            .cubicTo(6.0f, 20.8f, 5.2f, 20.0f, 5.2f, 19.0f)
            .lineTo(5.2f, 5.0f)
            .cubicTo(5.2f, 4.0f, 6.0f, 3.2f, 7.0f, 3.2f)
            .close();
    };
    build(l.subtleFill);
    build(l.stroke);
    l.stroke.moveTo(14.0f, 3.2f).lineTo(14.0f, 8.0f).lineTo(18.8f, 8.0f);
}

}  // namespace el::detail
