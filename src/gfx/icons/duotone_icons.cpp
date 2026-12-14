// 双色面性图标的查找、路径组装、配色推导与关键帧动效求值。
#include "duotone_icons.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace el::detail {
namespace {

// 三次贝塞尔求值
float evalBezier(float x, float x1, float y1, float x2, float y2) {
    if (x <= 0.f) return 0.f;
    if (x >= 1.f) return 1.f;
    const float cx = 3.f * x1, bx = 3.f * (x2 - x1) - cx, ax = 1.f - cx - bx;
    const float cy = 3.f * y1, by = 3.f * (y2 - y1) - cy, ay = 1.f - cy - by;
    float t = x;
    for (int i = 0; i < 8; ++i) {
        const float err = ((ax * t + bx) * t + cx) * t - x;
        if (std::fabs(err) < 1e-5f) break;
        const float dx = (3.f * ax * t + 2.f * bx) * t + cx;
        if (std::fabs(dx) < 1e-6f) break;
        t -= err / dx;
    }
    return ((ay * t + by) * t + cy) * t;
}

// 进入悬停：柔和微过冲曲线 cubic-bezier(.34, 1.56, .64, 1)
float evalDuotoneEase(float x) { return evalBezier(x, 0.34f, 1.56f, 0.64f, 1.0f); }
// 退回静止：单调缓出曲线 cubic-bezier(.33, 1, .68, 1)，无过冲不抖动
float evalDuotoneBackEase(float x) { return evalBezier(x, 0.33f, 1.0f, 0.68f, 1.0f); }

float evalInOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t < 0.5f ? 4.f * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f;
}

float evalTrack(float from, const DuotoneTrack& track, float q, bool returning) {
    if (track.count == 0) return from;
    if (returning) {
        // 退回时直接从最终悬停态平滑收敛回静止态，不倒放中间摇摆帧
        const float endVal = track.values[track.count - 1];
        const float k = evalDuotoneBackEase(1.f - q);
        return endVal + (from - endVal) * k;
    }
    if (track.count == 1) {
        return from + (track.values[0] - from) * evalDuotoneEase(q);
    }
    const int m = static_cast<int>(track.count);
    const float kq = std::min(static_cast<float>(m) - 1e-6f, std::max(0.f, q * static_cast<float>(m)));
    const int i = static_cast<int>(std::floor(kq));
    const float localT = kq - static_cast<float>(i);
    const float p0 = (i == 0) ? from : track.values[i - 1];
    const float p1 = track.values[i];
    const float eased = (i == m - 1) ? evalDuotoneEase(localT) : evalInOutCubic(localT);
    return p0 + (p1 - p0) * eased;
}

Mat3x2 mulMat(const Mat3x2& a, const Mat3x2& b) {
    Mat3x2 m;
    m.m11 = a.m11 * b.m11 + a.m12 * b.m21;
    m.m12 = a.m11 * b.m12 + a.m12 * b.m22;
    m.m21 = a.m21 * b.m11 + a.m22 * b.m21;
    m.m22 = a.m21 * b.m12 + a.m22 * b.m22;
    m.dx = a.dx * b.m11 + a.dy * b.m21 + b.dx;
    m.dy = a.dx * b.m12 + a.dy * b.m22 + b.dy;
    return m;
}

}  // namespace

const DuotoneIconDef* lookupDuotoneIcon(const wchar_t* name) {
    if (name == nullptr || *name == L'\0' || kDuotoneIconCount == 0) return nullptr;
    std::size_t lo = 0;
    std::size_t hi = kDuotoneIconCount;
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        const int cmp = std::wcscmp(kDuotoneIcons[mid].name, name);
        if (cmp == 0) return &kDuotoneIcons[mid];
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return nullptr;
}

std::size_t duotoneIconCount() { return kDuotoneIconCount; }

const DuotoneIconDef* duotoneIconAt(std::size_t index) {
    return index < kDuotoneIconCount ? &kDuotoneIcons[index] : nullptr;
}

void appendDuotoneCmds(Path& out, uint32_t offset, uint16_t count) {
    out.reserve(out.cmds().size() + count);
    for (uint16_t i = 0; i < count; ++i) {
        const DuotoneCmd& c = kDuotoneCmds[offset + i];
        switch (c.kind) {
            case Path::Kind::MoveTo:
                out.moveTo(c.pts[0].x, c.pts[0].y);
                break;
            case Path::Kind::LineTo:
                out.lineTo(c.pts[0].x, c.pts[0].y);
                break;
            case Path::Kind::CubicTo:
                out.cubicTo(c.pts[0].x, c.pts[0].y, c.pts[1].x, c.pts[1].y, c.pts[2].x, c.pts[2].y);
                break;
            case Path::Kind::Close:
                out.close();
                break;
        }
    }
}

Color deriveDuotoneSecondary(Color primary, Color backdrop, float alpha) {
    // 保留主色自身 alpha 乘数，RGB 按 backdrop*(1-alpha) + primary*alpha 混色
    const float k = std::clamp(alpha, 0.f, 1.f);
    const Color mixed = backdrop.mix(primary, k);
    return Color((primary.a() << 24) | (mixed.argb & 0x00FFFFFFu));
}

DuotonePose evalDuotonePose(const DuotoneIconDef& icon, int16_t targetLayer, float progress, bool returning) {
    DuotonePose pose;
    const DuotoneMove* mv = nullptr;
    for (uint16_t i = 0; i < icon.moveCount; ++i) {
        if (kDuotoneMoves[icon.moveOffset + i].targetLayer == targetLayer) {
            mv = &kDuotoneMoves[icon.moveOffset + i];
            break;
        }
    }
    if (mv == nullptr) return pose;

    const float q = std::clamp(progress, 0.f, 1.f);
    const float restY = (mv->flags & kMoveHasRestY) ? mv->restY : 0.f;
    const float restA = (mv->flags & kMoveHasRestA) ? mv->restA : 1.f;
    const float restW = (mv->flags & kMoveHasRestW) ? mv->restW : 1.f;

    const float tx = evalTrack(0.f, mv->x, q, returning);
    const float ty = evalTrack(restY, mv->y, q, returning);
    const float rot = evalTrack(0.f, mv->r, q, returning);
    const float sc = evalTrack(1.f, mv->s, q, returning);
    const float sx = sc * evalTrack(1.f, mv->sx, q, returning);
    const float sy = sc * evalTrack(1.f, mv->sy, q, returning);

    pose.opacity = std::clamp(evalTrack(restA, mv->a, q, returning), 0.f, 1.f);
    if (mv->w.count > 0 || (mv->flags & kMoveHasRestW)) {
        pose.hasStrokeProgress = true;
        pose.strokeProgress = std::clamp(evalTrack(restW, mv->w, q, returning), 0.f, 1.f);
    }

    // 与 SVG transform="translate(x+ox, y+oy) rotate(r) scale(sx, sy) translate(-ox, -oy)" 在行向量约定下等价：
    // p' = p * T(-ox, -oy) * S(sx, sy) * R(r) * T(tx+ox, ty+oy)
    const Point origin{ mv->ox, mv->oy };
    Mat3x2 m = Mat3x2::translate(-origin.x, -origin.y);
    if (sx != 1.f || sy != 1.f) {
        Mat3x2 sm;
        sm.m11 = sx;
        sm.m22 = sy;
        m = mulMat(m, sm);
    }
    if (rot != 0.f) {
        m = mulMat(m, Mat3x2::rotateAbout(rot, { 0.f, 0.f }));
    }
    m = mulMat(m, Mat3x2::translate(tx + origin.x, ty + origin.y));
    pose.transform = m;
    return pose;
}

}  // namespace el::detail

namespace el::ui {

namespace {
constexpr const wchar_t* kDuotoneCategories[] = {
    L"方向与出行",
    L"界面与排版",
    L"文件与工具",
    L"开发与图表",
    L"设备与媒体",
    L"通讯与安全",
    L"商业与生活",
    L"自然与饮食",
};
}  // namespace

std::size_t duotoneIconCount() { return detail::duotoneIconCount(); }

const wchar_t* duotoneIconName(std::size_t index) {
    const detail::DuotoneIconDef* def = detail::duotoneIconAt(index);
    return def ? def->name : nullptr;
}

uint8_t duotoneIconCategory(std::size_t index) {
    const detail::DuotoneIconDef* def = detail::duotoneIconAt(index);
    return def ? def->category : 0u;
}

std::size_t duotoneCategoryCount() {
    return sizeof(kDuotoneCategories) / sizeof(kDuotoneCategories[0]);
}

const wchar_t* duotoneCategoryName(uint8_t category) {
    return category < duotoneCategoryCount() ? kDuotoneCategories[category] : L"";
}

}  // namespace el::ui
