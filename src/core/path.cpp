// 路径几何助手：圆角矩形与圆（供业务、控件与矢量图标共用）。
#include "el/gfx/path.h"

#include <algorithm>
#include <cmath>

namespace el {
namespace {
constexpr float kKappa = 0.5522847498f;  // 4/3 * tan(pi/8)，90° 圆弧的三次贝塞尔控制比
}

Path& Path::addRoundRect(const Rect& r, const Corners& c) {
    if (r.w <= 0.f || r.h <= 0.f) return *this;
    const float maxR = std::min(r.w, r.h) * 0.5f;
    const float tl = std::clamp(c.tl, 0.f, maxR);
    const float tr = std::clamp(c.tr, 0.f, maxR);
    const float br = std::clamp(c.br, 0.f, maxR);
    const float bl = std::clamp(c.bl, 0.f, maxR);

    const float l = r.x, t = r.y, ri = r.right(), b = r.bottom();
    moveTo(l + tl, t);
    lineTo(ri - tr, t);
    if (tr > 0.f) cubicTo(ri - tr * (1.f - kKappa), t, ri, t + tr * (1.f - kKappa), ri, t + tr);
    lineTo(ri, b - br);
    if (br > 0.f) cubicTo(ri, b - br * (1.f - kKappa), ri - br * (1.f - kKappa), b, ri - br, b);
    lineTo(l + bl, b);
    if (bl > 0.f) cubicTo(l + bl * (1.f - kKappa), b, l, b - bl * (1.f - kKappa), l, b - bl);
    lineTo(l, t + tl);
    if (tl > 0.f) cubicTo(l, t + tl * (1.f - kKappa), l + tl * (1.f - kKappa), t, l + tl, t);
    close();
    return *this;
}

Path& Path::addCircle(float cx, float cy, float radius) {
    if (radius <= 0.f) return *this;
    const float k = radius * kKappa;
    moveTo(cx, cy - radius);
    cubicTo(cx + k, cy - radius, cx + radius, cy - k, cx + radius, cy);
    cubicTo(cx + radius, cy + k, cx + k, cy + radius, cx, cy + radius);
    cubicTo(cx - k, cy + radius, cx - radius, cy + k, cx - radius, cy);
    cubicTo(cx - radius, cy - k, cx - k, cy - radius, cx, cy - radius);
    close();
    return *this;
}

}  // namespace el
