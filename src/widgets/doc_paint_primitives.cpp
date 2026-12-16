// Word / PPT 共享文档绘制原语与暗色阅读表面联动对比度适配实现。
#include "doc_paint_primitives.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace el::ui::doc_detail {
namespace {

using ooxml::DocBorder;
using ooxml::DocBorderEdge;
using ooxml::DocBorderStyle;
using ooxml::DocUnderline;

inline float snapHalfPx(float v) noexcept {
    return std::floor(v) + 0.5f;
}

constexpr Color packArgb(uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    return Color((static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
                 (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b));
}

// 感知亮度 [0..1]
float relLuma(Color c) noexcept {
    return (0.299f * static_cast<float>(c.r()) + 0.587f * static_cast<float>(c.g()) +
            0.114f * static_cast<float>(c.b())) / 255.f;
}

}  // namespace

Color blendDocColorOver(Color fg, Color bg) noexcept {
    const float a = static_cast<float>(fg.a()) / 255.f;
    const auto mix = [a](uint32_t f, uint32_t b) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(
            std::lround(static_cast<float>(f) * a + static_cast<float>(b) * (1.f - a)), 0l, 255l));
    };
    return packArgb(mix(fg.r(), bg.r()), mix(fg.g(), bg.g()), mix(fg.b(), bg.b()), 255u);
}

Color adaptDocBackgroundColor(uint32_t argb, Color surfaceBg, bool darkAdaptive) noexcept {
    const Color c(argb);
    if (!darkAdaptive || c.a() == 0u) return c;
    const float r = static_cast<float>(c.r()) / 255.f;
    const float g = static_cast<float>(c.g()) / 255.f;
    const float b = static_cast<float>(c.b()) / 255.f;
    const float mx = std::max({ r, g, b });
    const float mn = std::min({ r, g, b });
    const float luma = relLuma(c);
    const float sat = (mx > 1e-4f) ? ((mx - mn) / mx) : 0.f;
    // 纯白/近白底纹在暗色阅读表面收敛为表面本色，避免与相邻透明单元格产生意外棋盘格
    if (luma > 0.96f && sat < 0.04f) {
        return surfaceBg.withAlpha(static_cast<float>(c.a()) / 255.f);
    }
    // 浅色中性/柔和底纹在暗色阅读表面转为低明度柔和深底，保留轻微色相倾向
    if (luma > 0.72f && sat < 0.35f) {
        const float sr = static_cast<float>(surfaceBg.r());
        const float sg = static_cast<float>(surfaceBg.g());
        const float sb = static_cast<float>(surfaceBg.b());
        const float tint = std::clamp(1.06f - luma, 0.08f, 0.34f);
        const auto lift = [&](float base, float ch) -> uint8_t {
            const float delta = (ch - mn) * 52.f;
            return static_cast<uint8_t>(std::clamp(std::lround(base + 18.f + tint * 28.f + delta), 0l, 255l));
        };
        return packArgb(lift(sr, r), lift(sg, g), lift(sb, b), static_cast<uint8_t>(c.a()));
    }
    return c;
}

Color adaptDocTextColor(uint32_t argb, Color localBg, Color defaultTextColor, bool darkAdaptive) noexcept {
    const Color c(argb);
    if (!darkAdaptive || c.a() == 0u) return c;
    const float bgL = relLuma(localBg);
    const float fgL = relLuma(c);
    if (bgL >= 0.45f) return c;  // 局部底色较亮（如荧光黄高亮）保持原深字色
    if (fgL >= 0.48f) return c;  // 前景已足够明亮（如深色表头白字）直接保留
    const float r = static_cast<float>(c.r()) / 255.f;
    const float g = static_cast<float>(c.g()) / 255.f;
    const float b = static_cast<float>(c.b()) / 255.f;
    const float mx = std::max({ r, g, b });
    const float mn = std::min({ r, g, b });
    const float sat = (mx > 1e-4f) ? ((mx - mn) / mx) : 0.f;
    // 低饱和黑/深灰墨水映射到暗色表面默认前景色（按比例乘积保留 defaultTextColor 原有透明度，防止边框变 100% 纯白）
    if (sat < 0.25f) {
        const float combinedAlpha =
            (static_cast<float>(defaultTextColor.a()) / 255.f) * (static_cast<float>(c.a()) / 255.f);
        return defaultTextColor.withAlpha(combinedAlpha);
    }
    // 彩色深字（如深蓝标题、深绿状态）采用 HSL 提亮保留色相与饱和度，避免线性混白发灰
    const float deltaL = std::clamp(0.68f - fgL, 0.12f, 0.55f);
    return c.adjustLightness(deltaL);
}

void drawDocBorderEdge(Canvas& c, Point a, Point b, const DocBorderEdge& edge,
                       Color defaultCol, Color surfaceBg, bool darkAdaptive, bool horizontal, float scale) {
    if (edge.empty()) return;
    const Color col = (edge.colorArgb != 0u)
        ? adaptDocTextColor(edge.colorArgb, surfaceBg, defaultCol, darkAdaptive)
        : defaultCol;
    const float k = std::clamp(scale, 0.5f, 2.f);
    auto snapPt = [&](Point p) -> Point {
        return horizontal ? Point{ std::floor(p.x), snapHalfPx(p.y) }
                          : Point{ snapHalfPx(p.x), std::floor(p.y) };
    };
    const float baseW = (edge.widthDip > 0.f) ? std::max(0.75f, edge.widthDip * k) : 0.f;
    switch (edge.style) {
        case DocBorderStyle::Dotted:
            c.drawLineDashed(snapPt(a), snapPt(b), col, baseW > 0.f ? baseW : std::max(1.f, k), 1.5f * k, 1.5f * k);
            break;
        case DocBorderStyle::Dashed:
            c.drawLineDashed(snapPt(a), snapPt(b), col, baseW > 0.f ? baseW : std::max(1.f, k), 4.f * k, 2.f * k);
            break;
        case DocBorderStyle::Thin:
            c.drawLine(snapPt(a), snapPt(b), col, baseW > 0.f ? baseW : std::max(1.f, k));
            break;
        case DocBorderStyle::Medium:
            c.drawLine(a, b, col, baseW > 0.f ? baseW : std::max(1.5f, 2.f * k));
            break;
        case DocBorderStyle::Thick:
            c.drawLine(a, b, col, baseW > 0.f ? baseW : std::max(2.f, 3.f * k));
            break;
        case DocBorderStyle::Double: {
            const float sep = std::max(1.f, k);
            if (horizontal) {
                const float cy = snapHalfPx(a.y);
                c.drawLine(Point{ std::floor(a.x), cy - sep }, Point{ std::floor(b.x), cy - sep }, col, 1.f);
                c.drawLine(Point{ std::floor(a.x), cy + sep }, Point{ std::floor(b.x), cy + sep }, col, 1.f);
            } else {
                const float cx = snapHalfPx(a.x);
                c.drawLine(Point{ cx - sep, std::floor(a.y) }, Point{ cx - sep, std::floor(b.y) }, col, 1.f);
                c.drawLine(Point{ cx + sep, std::floor(a.y) }, Point{ cx + sep, std::floor(b.y) }, col, 1.f);
            }
            break;
        }
        case DocBorderStyle::None:
        default:
            break;
    }
}

void drawDocParagraphBorder(Canvas& c, const Rect& r, const DocBorder& border,
                            Color defaultCol, Color surfaceBg, bool darkAdaptive, float scale) {
    if (border.empty() || r.empty()) return;
    drawDocBorderEdge(c, Point{ r.x, r.y }, Point{ r.right(), r.y }, border.top, defaultCol, surfaceBg, darkAdaptive, true, scale);
    drawDocBorderEdge(c, Point{ r.x, r.bottom() }, Point{ r.right(), r.bottom() }, border.bottom, defaultCol, surfaceBg, darkAdaptive, true, scale);
    drawDocBorderEdge(c, Point{ r.x, r.y }, Point{ r.x, r.bottom() }, border.left, defaultCol, surfaceBg, darkAdaptive, false, scale);
    drawDocBorderEdge(c, Point{ r.right(), r.y }, Point{ r.right(), r.bottom() }, border.right, defaultCol, surfaceBg, darkAdaptive, false, scale);
}

void drawDocTextDecorations(Canvas& c, const TextLayout& layout, float fontSizeDip,
                            float rx, float ry, Color fg, bool strike, DocUnderline underline, float scale) {
    if (!strike && underline == DocUnderline::None) return;
    const float w = layout.width();
    const float h = layout.height();
    if (w <= 0.5f || h <= 0.5f) return;
    const float k = std::clamp(scale, 0.5f, 2.f);
    const float strokeW = std::clamp(fontSizeDip / 14.f, 0.85f, 3.2f);
    const float baseY = ry + ((layout.baseline() > 0.5f) ? layout.baseline() : (h * 0.82f));
    if (strike) {
        const float sy = snapHalfPx(ry + h * 0.54f);
        c.drawLine(Point{ rx, sy }, Point{ rx + w, sy }, fg, strokeW);
    }
    const float uOff = std::max(1.2f, fontSizeDip * 0.11f);
    if (underline == DocUnderline::Single) {
        const float uy = snapHalfPx(baseY + uOff);
        c.drawLine(Point{ rx, uy }, Point{ rx + w, uy }, fg, strokeW);
    } else if (underline == DocUnderline::Double) {
        const float gap = std::max(2.f, strokeW * 1.8f);
        const float uy1 = snapHalfPx(baseY + uOff * 0.7f);
        c.drawLine(Point{ rx, uy1 }, Point{ rx + w, uy1 }, fg, strokeW);
        c.drawLine(Point{ rx, uy1 + gap }, Point{ rx + w, uy1 + gap }, fg, strokeW);
    } else if (underline == DocUnderline::Dashed) {
        const float uy = snapHalfPx(baseY + uOff);
        c.drawLineDashed(Point{ rx, uy }, Point{ rx + w, uy }, fg, strokeW, 3.f * k, 2.f * k);
    }
}

void drawDocImagePlaceholder(Canvas& c, const Rect& r, Color bg, Color fg) {
    c.fillRoundRect(r, 2.f, bg);
    const Color stroke = fg.withAlpha(0.35f);
    c.strokeRoundRect(r, 2.f, stroke, 1.f);
    if (r.w > 8.f && r.h > 8.f) {
        c.drawLine(Point{ r.x + 2.f, r.y + 2.f }, Point{ r.right() - 2.f, r.bottom() - 2.f }, stroke, 1.f);
        c.drawLine(Point{ r.right() - 2.f, r.y + 2.f }, Point{ r.x + 2.f, r.bottom() - 2.f }, stroke, 1.f);
    }
}

void drawDocPillLabel(Canvas& c, TextShaper* ts, const Rect& r, const std::wstring& label,
                      const FontSpec& fs, Color bg, Color fg, float scale) {
    const float rad = std::min(4.f * scale, std::min(r.w, r.h) * 0.4f);
    c.fillRoundRect(r, rad, bg);
    c.strokeRoundRect(r, rad, fg.withAlpha(0.25f), 1.f);
    if (!ts || label.empty() || fs.size < 2.2f) return;
    if (const TextLayout* lay = ts->layout(label, fs, std::max(4.f, r.w - 4.f * scale), false, true)) {
        const float tx = std::floor(r.x + std::max(0.f, (r.w - lay->width()) * 0.5f));
        const float ty = std::floor(r.y + std::max(0.f, (r.h - lay->height()) * 0.5f));
        c.drawText(*lay, Point{ tx, ty }, fg);
    }
}

}  // namespace el::ui::doc_detail
