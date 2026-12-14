// 路径：后端无关的轻量几何描述（图标、自定义形状）。只描述，不持有资源。
#pragma once

#include "el/base.h"
#include <cmath>
#include <vector>

namespace el {

// 路径填充规则：默认 Winding（非零环绕），EvenOdd 用于奇偶规则镂空轮廓（如 SVG fill-rule="evenodd"）
enum class FillRule : uint8_t {
    Winding = 0,
    EvenOdd = 1,
};

class Path {
public:
    enum class Kind : uint8_t { MoveTo, LineTo, CubicTo, Close };

    struct Cmd {
        Kind kind;
        Point pts[3];  // CubicTo 用 3 点，其余用 1 点
    };

    Path& moveTo(float x, float y) { cmds_.push_back({ Kind::MoveTo, { { x, y }, {}, {} } }); return *this; }
    Path& lineTo(float x, float y) { cmds_.push_back({ Kind::LineTo, { { x, y }, {}, {} } }); return *this; }
    Path& cubicTo(float c1x, float c1y, float c2x, float c2y, float x, float y) {
        cmds_.push_back({ Kind::CubicTo, { { c1x, c1y }, { c2x, c2y }, { x, y } } });
        return *this;
    }
    Path& close() { cmds_.push_back({ Kind::Close, {} }); return *this; }

    Path& addRoundRect(const Rect& r, const Corners& c);
    Path& addCircle(float cx, float cy, float radius);

    Path& setFillRule(FillRule rule) { fillRule_ = rule; return *this; }
    FillRule fillRule() const { return fillRule_; }

    const std::vector<Cmd>& cmds() const { return cmds_; }
    bool empty() const { return cmds_.empty(); }
    void clear() {
        cmds_.clear();
        fillRule_ = FillRule::Winding;
    }
    void reserve(size_t n) { cmds_.reserve(n); }

private:
    std::vector<Cmd> cmds_;
    FillRule fillRule_ = FillRule::Winding;
};

// 追加一段圆弧：按不超过 90° 拆段，每段用三次贝塞尔逼近（图标、环形进度、加载环共用）。
// moveStart 为 true 时开启新子路径，false 时从当前点接续——多层图标拼合轮廓需要后者。
inline void addArc(Path& path, float cx, float cy, float r, float startDeg, float sweepDeg,
                   bool moveStart = true) {
    constexpr float kDegToRad = 3.14159265358979f / 180.f;
    if (std::fabs(sweepDeg) < 0.1f || r <= 0.f) return;
    const int steps = std::max(1, static_cast<int>(std::ceil(std::fabs(sweepDeg) / 90.f)));
    const float step = sweepDeg / static_cast<float>(steps);
    const float ctrl = 4.f / 3.f * std::tan(step * kDegToRad * 0.25f) * r;
    Point from{ cx + r * std::cos(startDeg * kDegToRad), cy + r * std::sin(startDeg * kDegToRad) };
    if (moveStart) path.moveTo(from.x, from.y);
    else path.lineTo(from.x, from.y);
    for (int i = 0; i < steps; ++i) {
        const float a0 = startDeg + step * static_cast<float>(i);
        const float a1 = a0 + step;
        const Point to{ cx + r * std::cos(a1 * kDegToRad), cy + r * std::sin(a1 * kDegToRad) };
        const Point t0{ -std::sin(a0 * kDegToRad) * ctrl, std::cos(a0 * kDegToRad) * ctrl };
        const Point t3{ -std::sin(a1 * kDegToRad) * ctrl, std::cos(a1 * kDegToRad) * ctrl };
        path.cubicTo(from.x + t0.x, from.y + t0.y, to.x - t3.x, to.y - t3.y, to.x, to.y);
        from = to;
    }
}

}  // namespace el
