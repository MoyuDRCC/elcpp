// PowerPoint 20+ 核心预设几何路径生成器、自定义几何解析与坐标缩放实现。
#include "pptx_geometry.h"
#include "pptx_master.h"

#include "ooxml_text_util.h"
#include "units.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace el::pptx {
namespace {

constexpr float kPi = 3.14159265358979323846f;
// 三次贝塞尔近似 90° 圆弧的控制点系数 4*(sqrt(2)-1)/3
constexpr float kKappa = 0.5522847498f;

inline void pushMove(std::vector<CustomPathCmd>& out, float x, float y) {
    CustomPathCmd cmd;
    cmd.op = CustomPathCmd::Op::MoveTo;
    cmd.pts[0] = x;
    cmd.pts[1] = y;
    out.push_back(cmd);
}

inline void pushLine(std::vector<CustomPathCmd>& out, float x, float y) {
    CustomPathCmd cmd;
    cmd.op = CustomPathCmd::Op::LineTo;
    cmd.pts[0] = x;
    cmd.pts[1] = y;
    out.push_back(cmd);
}

inline void pushCubic(std::vector<CustomPathCmd>& out,
                      float x1, float y1, float x2, float y2, float x3, float y3) {
    CustomPathCmd cmd;
    cmd.op = CustomPathCmd::Op::CubicTo;
    cmd.pts[0] = x1;
    cmd.pts[1] = y1;
    cmd.pts[2] = x2;
    cmd.pts[3] = y2;
    cmd.pts[4] = x3;
    cmd.pts[5] = y3;
    out.push_back(cmd);
}

inline void pushClose(std::vector<CustomPathCmd>& out) {
    CustomPathCmd cmd;
    cmd.op = CustomPathCmd::Op::Close;
    out.push_back(cmd);
}

inline float getAdj(const std::vector<float>& av, size_t idx, float fallback) noexcept {
    return (idx < av.size() && std::isfinite(av[idx])) ? av[idx] : fallback;
}

void buildPolygon(std::vector<CustomPathCmd>& out, std::initializer_list<std::pair<float, float>> pts) {
    bool first = true;
    for (const auto& [x, y] : pts) {
        if (first) {
            pushMove(out, x, y);
            first = false;
        } else {
            pushLine(out, x, y);
        }
    }
    if (!first) pushClose(out);
}

void buildRect(std::vector<CustomPathCmd>& out, float w, float h) {
    buildPolygon(out, { { 0.f, 0.f }, { w, 0.f }, { w, h }, { 0.f, h } });
}

void buildRoundRect(std::vector<CustomPathCmd>& out, float w, float h, float adj) {
    const float ss = std::min(w, h);
    const float r = std::clamp(adj, 0.f, 0.5f) * ss;
    if (r <= 1e-4f) {
        buildRect(out, w, h);
        return;
    }
    const float kr = r * kKappa;
    pushMove(out, r, 0.f);
    pushLine(out, w - r, 0.f);
    pushCubic(out, w - r + kr, 0.f, w, r - kr, w, r);
    pushLine(out, w, h - r);
    pushCubic(out, w, h - r + kr, w - r + kr, h, w - r, h);
    pushLine(out, r, h);
    pushCubic(out, r - kr, h, 0.f, h - r + kr, 0.f, h - r);
    pushLine(out, 0.f, r);
    pushCubic(out, 0.f, r - kr, r - kr, 0.f, r, 0.f);
    pushClose(out);
}

void buildEllipse(std::vector<CustomPathCmd>& out, float w, float h) {
    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float rx = cx;
    const float ry = cy;
    const float kx = rx * kKappa;
    const float ky = ry * kKappa;
    pushMove(out, cx, 0.f);
    pushCubic(out, cx + kx, 0.f, w, cy - ky, w, cy);
    pushCubic(out, w, cy + ky, cx + kx, h, cx, h);
    pushCubic(out, cx - kx, h, 0.f, cy + ky, 0.f, cy);
    pushCubic(out, 0.f, cy - ky, cx - kx, 0.f, cx, 0.f);
    pushClose(out);
}

void buildRegularPolygon(std::vector<CustomPathCmd>& out, float w, float h, int sides, float startAngleRad) {
    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float rx = w * 0.5f;
    const float ry = h * 0.5f;
    for (int i = 0; i < sides; ++i) {
        const float a = startAngleRad + (2.f * kPi * static_cast<float>(i)) / static_cast<float>(sides);
        const float x = cx + rx * std::cos(a);
        const float y = cy + ry * std::sin(a);
        if (i == 0) pushMove(out, x, y);
        else pushLine(out, x, y);
    }
    pushClose(out);
}

void buildStar5(std::vector<CustomPathCmd>& out, float w, float h) {
    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float rx = w * 0.5f;
    const float ry = h * 0.5f;
    // 标准五角星内外半径比 sin(18°)/sin(54°) ≈ 0.381966
    constexpr float kInnerRatio = 0.381966f;
    for (int i = 0; i < 10; ++i) {
        const float a = -kPi * 0.5f + (kPi * static_cast<float>(i)) / 5.f;
        const float scale = (i % 2 == 0) ? 1.f : kInnerRatio;
        const float x = cx + rx * scale * std::cos(a);
        const float y = cy + ry * scale * std::sin(a);
        if (i == 0) pushMove(out, x, y);
        else pushLine(out, x, y);
    }
    pushClose(out);
}

void buildRightArrow(std::vector<CustomPathCmd>& out, float w, float h, float adj1, float adj2) {
    const float ss = std::min(w, h);
    const float headLen = std::clamp(adj2 * ss, 0.f, w);
    const float shaftH = std::clamp(adj1, 0.f, 1.f) * h;
    const float yTop = (h - shaftH) * 0.5f;
    const float yBot = yTop + shaftH;
    const float xNeck = w - headLen;
    buildPolygon(out, {
        { 0.f, yTop }, { xNeck, yTop }, { xNeck, 0.f }, { w, h * 0.5f },
        { xNeck, h }, { xNeck, yBot }, { 0.f, yBot }
    });
}

void buildLeftArrow(std::vector<CustomPathCmd>& out, float w, float h, float adj1, float adj2) {
    const float ss = std::min(w, h);
    const float headLen = std::clamp(adj2 * ss, 0.f, w);
    const float shaftH = std::clamp(adj1, 0.f, 1.f) * h;
    const float yTop = (h - shaftH) * 0.5f;
    const float yBot = yTop + shaftH;
    buildPolygon(out, {
        { 0.f, h * 0.5f }, { headLen, 0.f }, { headLen, yTop }, { w, yTop },
        { w, yBot }, { headLen, yBot }, { headLen, h }
    });
}

void buildUpArrow(std::vector<CustomPathCmd>& out, float w, float h, float adj1, float adj2) {
    const float ss = std::min(w, h);
    const float headLen = std::clamp(adj2 * ss, 0.f, h);
    const float shaftW = std::clamp(adj1, 0.f, 1.f) * w;
    const float xL = (w - shaftW) * 0.5f;
    const float xR = xL + shaftW;
    buildPolygon(out, {
        { w * 0.5f, 0.f }, { w, headLen }, { xR, headLen }, { xR, h },
        { xL, h }, { xL, headLen }, { 0.f, headLen }
    });
}

void buildDownArrow(std::vector<CustomPathCmd>& out, float w, float h, float adj1, float adj2) {
    const float ss = std::min(w, h);
    const float headLen = std::clamp(adj2 * ss, 0.f, h);
    const float shaftW = std::clamp(adj1, 0.f, 1.f) * w;
    const float xL = (w - shaftW) * 0.5f;
    const float xR = xL + shaftW;
    const float yNeck = h - headLen;
    buildPolygon(out, {
        { xL, 0.f }, { xR, 0.f }, { xR, yNeck }, { w, yNeck },
        { w * 0.5f, h }, { 0.f, yNeck }, { xL, yNeck }
    });
}

void buildLeftRightArrow(std::vector<CustomPathCmd>& out, float w, float h, float adj1, float adj2) {
    const float ss = std::min(w, h);
    const float headLen = std::clamp(adj2 * ss, 0.f, w * 0.5f);
    const float shaftH = std::clamp(adj1, 0.f, 1.f) * h;
    const float yTop = (h - shaftH) * 0.5f;
    const float yBot = yTop + shaftH;
    const float xRightNeck = w - headLen;
    buildPolygon(out, {
        { 0.f, h * 0.5f }, { headLen, 0.f }, { headLen, yTop }, { xRightNeck, yTop },
        { xRightNeck, 0.f }, { w, h * 0.5f }, { xRightNeck, h }, { xRightNeck, yBot },
        { headLen, yBot }, { headLen, h }
    });
}

// 圆角矩形标注框（含底/顶/左/右任意方向的指示尖尾）
void buildWedgeRoundRectCallout(std::vector<CustomPathCmd>& out, float w, float h,
                                float adj1, float adj2, float adj3) {
    const float ss = std::min(w, h);
    const float r = std::clamp(adj1, 0.f, 0.5f) * ss;
    const float kr = r * kKappa;
    const float cx = w * 0.5f;
    const float cy = h * 0.5f;
    const float tipX = cx + adj2 * w;
    const float tipY = cy + adj3 * h;

    // 根据尖尾相对中心的方向决定开口所在边（0=顶, 1=右, 2=底, 3=左）
    const float dx = tipX - cx;
    const float dy = tipY - cy;
    int side = 2;
    if (std::fabs(dx) * h > std::fabs(dy) * w) {
        side = (dx >= 0.f) ? 1 : 3;
    } else {
        side = (dy >= 0.f) ? 2 : 0;
    }

    const float baseSpanX = std::max(0.f, (w - 2.f * r) * 0.25f);
    const float baseSpanY = std::max(0.f, (h - 2.f * r) * 0.25f);
    const float txClamped = std::clamp(tipX, r + baseSpanX * 0.5f, std::max(r + baseSpanX * 0.5f, w - r - baseSpanX * 0.5f));
    const float tyClamped = std::clamp(tipY, r + baseSpanY * 0.5f, std::max(r + baseSpanY * 0.5f, h - r - baseSpanY * 0.5f));

    pushMove(out, r, 0.f);
    if (side == 0 && w > 2.f * r) {
        pushLine(out, std::max(r, txClamped - baseSpanX * 0.5f), 0.f);
        pushLine(out, tipX, tipY);
        pushLine(out, std::min(w - r, txClamped + baseSpanX * 0.5f), 0.f);
    }
    pushLine(out, w - r, 0.f);
    if (r > 1e-4f) pushCubic(out, w - r + kr, 0.f, w, r - kr, w, r);

    if (side == 1 && h > 2.f * r) {
        pushLine(out, w, std::max(r, tyClamped - baseSpanY * 0.5f));
        pushLine(out, tipX, tipY);
        pushLine(out, w, std::min(h - r, tyClamped + baseSpanY * 0.5f));
    }
    pushLine(out, w, h - r);
    if (r > 1e-4f) pushCubic(out, w, h - r + kr, w - r + kr, h, w - r, h);

    if (side == 2 && w > 2.f * r) {
        pushLine(out, std::min(w - r, txClamped + baseSpanX * 0.5f), h);
        pushLine(out, tipX, tipY);
        pushLine(out, std::max(r, txClamped - baseSpanX * 0.5f), h);
    }
    pushLine(out, r, h);
    if (r > 1e-4f) pushCubic(out, r - kr, h, 0.f, h - r + kr, 0.f, h - r);

    if (side == 3 && h > 2.f * r) {
        pushLine(out, 0.f, std::min(h - r, tyClamped + baseSpanY * 0.5f));
        pushLine(out, tipX, tipY);
        pushLine(out, 0.f, std::max(r, tyClamped - baseSpanY * 0.5f));
    }
    pushLine(out, 0.f, r);
    if (r > 1e-4f) pushCubic(out, 0.f, r - kr, r - kr, 0.f, r, 0.f);
    pushClose(out);
}

}  // namespace

std::vector<CustomPathCmd> buildPresetGeometry(std::string_view prstGeom,
                                               const std::vector<float>& adjustValues,
                                               float w,
                                               float h) {
    std::vector<CustomPathCmd> out;
    if (w < 0.f) w = 0.f;
    if (h < 0.f) h = 0.f;
    if (w <= 0.f && h <= 0.f) return out;

    // 直线与折线连接器（允许 w==0 或 h==0，不闭合）
    if (prstGeom == "line" || prstGeom == "straightConnector1") {
        pushMove(out, 0.f, 0.f);
        pushLine(out, w, h);
        return out;
    }
    if (prstGeom == "bentConnector2") {
        pushMove(out, 0.f, 0.f);
        pushLine(out, w, 0.f);
        pushLine(out, w, h);
        return out;
    }
    if (prstGeom == "bentConnector3" || prstGeom == "elbowConnector") {
        const float adj = std::clamp(getAdj(adjustValues, 0, 0.5f), 0.f, 1.f);
        const float midX = w * adj;
        pushMove(out, 0.f, 0.f);
        pushLine(out, midX, 0.f);
        pushLine(out, midX, h);
        pushLine(out, w, h);
        return out;
    }

    if (prstGeom == "rect") {
        buildRect(out, w, h);
    } else if (prstGeom == "roundRect") {
        buildRoundRect(out, w, h, getAdj(adjustValues, 0, 0.16667f));
    } else if (prstGeom == "ellipse" || prstGeom == "oval") {
        buildEllipse(out, w, h);
    } else if (prstGeom == "triangle") {
        const float apex = std::clamp(getAdj(adjustValues, 0, 0.5f), 0.f, 1.f) * w;
        buildPolygon(out, { { apex, 0.f }, { w, h }, { 0.f, h } });
    } else if (prstGeom == "rtTriangle") {
        buildPolygon(out, { { 0.f, 0.f }, { w, h }, { 0.f, h } });
    } else if (prstGeom == "diamond") {
        buildPolygon(out, { { w * 0.5f, 0.f }, { w, h * 0.5f }, { w * 0.5f, h }, { 0.f, h * 0.5f } });
    } else if (prstGeom == "parallelogram") {
        const float dx = std::clamp(getAdj(adjustValues, 0, 0.25f) * std::min(w, h), 0.f, w);
        buildPolygon(out, { { dx, 0.f }, { w, 0.f }, { w - dx, h }, { 0.f, h } });
    } else if (prstGeom == "trapezoid") {
        const float dx = std::clamp(getAdj(adjustValues, 0, 0.25f) * std::min(w, h), 0.f, w * 0.5f);
        buildPolygon(out, { { dx, 0.f }, { w - dx, 0.f }, { w, h }, { 0.f, h } });
    } else if (prstGeom == "pentagon") {
        buildRegularPolygon(out, w, h, 5, -kPi * 0.5f);
    } else if (prstGeom == "hexagon") {
        const float dx = std::clamp(getAdj(adjustValues, 0, 0.25f) * std::min(w, h), 0.f, w * 0.5f);
        buildPolygon(out, {
            { dx, 0.f }, { w - dx, 0.f }, { w, h * 0.5f },
            { w - dx, h }, { dx, h }, { 0.f, h * 0.5f }
        });
    } else if (prstGeom == "octagon") {
        const float d = std::clamp(getAdj(adjustValues, 0, 0.29289f) * std::min(w, h), 0.f, std::min(w, h) * 0.5f);
        buildPolygon(out, {
            { d, 0.f }, { w - d, 0.f }, { w, d }, { w, h - d },
            { w - d, h }, { d, h }, { 0.f, h - d }, { 0.f, d }
        });
    } else if (prstGeom == "star5") {
        buildStar5(out, w, h);
    } else if (prstGeom == "rightArrow") {
        buildRightArrow(out, w, h, getAdj(adjustValues, 0, 0.5f), getAdj(adjustValues, 1, 0.5f));
    } else if (prstGeom == "leftArrow") {
        buildLeftArrow(out, w, h, getAdj(adjustValues, 0, 0.5f), getAdj(adjustValues, 1, 0.5f));
    } else if (prstGeom == "upArrow") {
        buildUpArrow(out, w, h, getAdj(adjustValues, 0, 0.5f), getAdj(adjustValues, 1, 0.5f));
    } else if (prstGeom == "downArrow") {
        buildDownArrow(out, w, h, getAdj(adjustValues, 0, 0.5f), getAdj(adjustValues, 1, 0.5f));
    } else if (prstGeom == "leftRightArrow") {
        buildLeftRightArrow(out, w, h, getAdj(adjustValues, 0, 0.5f), getAdj(adjustValues, 1, 0.5f));
    } else if (prstGeom == "homePlate") {
        const float dx = std::clamp(getAdj(adjustValues, 0, 0.5f) * std::min(w, h), 0.f, w);
        buildPolygon(out, { { 0.f, 0.f }, { w - dx, 0.f }, { w, h * 0.5f }, { w - dx, h }, { 0.f, h } });
    } else if (prstGeom == "chevron") {
        const float dx = std::clamp(getAdj(adjustValues, 0, 0.5f) * std::min(w, h), 0.f, w);
        buildPolygon(out, {
            { 0.f, 0.f }, { w - dx, 0.f }, { w, h * 0.5f },
            { w - dx, h }, { 0.f, h }, { dx, h * 0.5f }
        });
    } else if (prstGeom == "wedgeRoundRectCallout") {
        buildWedgeRoundRectCallout(out, w, h,
                                   getAdj(adjustValues, 0, 0.16667f),
                                   getAdj(adjustValues, 1, -0.20833f),
                                   getAdj(adjustValues, 2, 0.625f));
    } else {
        // 未识别的冷门预设几何统一回退为矩形路径
        buildRect(out, w, h);
    }

    return out;
}

std::vector<CustomPathCmd> transformCustomPath(const std::vector<CustomPathCmd>& cmds,
                                               float customCoordW,
                                               float customCoordH,
                                               float dstW,
                                               float dstH) {
    if (cmds.empty()) return {};

    // 若自定义路径未声明坐标系宽高，按点集最大坐标推断
    float srcW = customCoordW;
    float srcH = customCoordH;
    if (srcW <= 0.f || srcH <= 0.f) {
        float maxX = 0.f;
        float maxY = 0.f;
        for (const auto& c : cmds) {
            int count = 0;
            if (c.op == CustomPathCmd::Op::MoveTo || c.op == CustomPathCmd::Op::LineTo) count = 1;
            else if (c.op == CustomPathCmd::Op::QuadTo) count = 2;
            else if (c.op == CustomPathCmd::Op::CubicTo) count = 3;
            for (int i = 0; i < count; ++i) {
                maxX = std::max(maxX, c.pts[i * 2]);
                maxY = std::max(maxY, c.pts[i * 2 + 1]);
            }
        }
        if (srcW <= 0.f) srcW = maxX;
        if (srcH <= 0.f) srcH = maxY;
    }

    // 单轴为零的直线/折线（如水平线 dstH==0）将该轴缩放置 0，避免保留百万级原始 EMU 坐标
    const float sx = (dstW <= 0.f) ? 0.f : ((srcW > 0.f) ? (dstW / srcW) : 1.f);
    const float sy = (dstH <= 0.f) ? 0.f : ((srcH > 0.f) ? (dstH / srcH) : 1.f);

    std::vector<CustomPathCmd> out;
    out.reserve(cmds.size());
    for (CustomPathCmd c : cmds) {
        if (c.op == CustomPathCmd::Op::MoveTo || c.op == CustomPathCmd::Op::LineTo) {
            c.pts[0] *= sx;
            c.pts[1] *= sy;
        } else if (c.op == CustomPathCmd::Op::QuadTo) {
            c.pts[0] *= sx;
            c.pts[1] *= sy;
            c.pts[2] *= sx;
            c.pts[3] *= sy;
        } else if (c.op == CustomPathCmd::Op::CubicTo) {
            c.pts[0] *= sx;
            c.pts[1] *= sy;
            c.pts[2] *= sx;
            c.pts[3] *= sy;
            c.pts[4] *= sx;
            c.pts[5] *= sy;
        }
        out.push_back(c);
    }
    return out;
}

void parseCustomGeom(ooxml::XmlCursor& cur, bool isEmptyTag,
                     std::vector<CustomPathCmd>* outPath, float* outCoordW, float* outCoordH) {
    if (isEmptyTag) return;
    using namespace el::ooxml;

    auto readPts = [&](std::string_view cmdEnd, float pts[6], int maxCount) -> int {
        int count = 0;
        forEachXmlChild(cur, cmdEnd, [&](const XmlToken& pt, bool /*empty*/) {
            if (pt.name == "pt" && count < maxCount) {
                pts[count * 2] = static_cast<float>(getXmlAttrDouble(pt.rawAttrs, "x", 0.0));
                pts[count * 2 + 1] = static_cast<float>(getXmlAttrDouble(pt.rawAttrs, "y", 0.0));
                ++count;
            }
            return false;
        });
        return count;
    };

    struct SubPath { float w = 0.f; float h = 0.f; std::vector<CustomPathCmd> cmds; };
    std::vector<SubPath> subPaths;
    forEachXmlChild(cur, "custGeom", [&](const XmlToken& tok, bool empty) {
        if (tok.name != "pathLst" || empty) return false;
        forEachXmlChild(cur, "pathLst", [&](const XmlToken& pt, bool ptEmpty) {
            if (pt.name != "path" || ptEmpty) return false;
            SubPath sp{ static_cast<float>(getXmlAttrDouble(pt.rawAttrs, "w", 0.0)),
                        static_cast<float>(getXmlAttrDouble(pt.rawAttrs, "h", 0.0)), {} };
            float curX = 0.f, curY = 0.f, subStartX = 0.f, subStartY = 0.f;
            forEachXmlChild(cur, "path", [&](const XmlToken& ct, bool ctEmpty) {
                int needPts = 0;
                CustomPathCmd cmd;
                if (ct.name == "moveTo") { cmd.op = CustomPathCmd::Op::MoveTo; needPts = 1; }
                else if (ct.name == "lnTo") { cmd.op = CustomPathCmd::Op::LineTo; needPts = 1; }
                else if (ct.name == "quadBezTo") { cmd.op = CustomPathCmd::Op::QuadTo; needPts = 2; }
                else if (ct.name == "cubicBezTo") { cmd.op = CustomPathCmd::Op::CubicTo; needPts = 3; }
                if (needPts > 0 && !ctEmpty) {
                    if (readPts(ct.name, cmd.pts, needPts) == needPts) {
                        curX = cmd.pts[(needPts - 1) * 2];
                        curY = cmd.pts[(needPts - 1) * 2 + 1];
                        if (cmd.op == CustomPathCmd::Op::MoveTo) { subStartX = curX; subStartY = curY; }
                        sp.cmds.push_back(cmd);
                    }
                    return true;
                }
                if (ct.name == "arcTo") {
                    const float rx = static_cast<float>(getXmlAttrDouble(ct.rawAttrs, "wR", 0.0));
                    const float ry = static_cast<float>(getXmlAttrDouble(ct.rawAttrs, "hR", 0.0));
                    const float stDeg = angle60kToDeg(getXmlAttrInt(ct.rawAttrs, "stAng", 0));
                    const float swDeg = angle60kToDeg(getXmlAttrInt(ct.rawAttrs, "swAng", 0));
                    if (rx > 0.f && ry > 0.f && std::fabs(swDeg) > 1e-3f) {
                        constexpr float kD2R = kPi / 180.f;
                        const float cx = curX - rx * std::cos(stDeg * kD2R), cy = curY - ry * std::sin(stDeg * kD2R);
                        const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(swDeg) / 15.f)), 2, 24);
                        for (int s = 1; s <= segs; ++s) {
                            const float a = (stDeg + swDeg * (static_cast<float>(s) / static_cast<float>(segs))) * kD2R;
                            CustomPathCmd line{ CustomPathCmd::Op::LineTo, { cx + rx * std::cos(a), cy + ry * std::sin(a) } };
                            curX = line.pts[0]; curY = line.pts[1];
                            sp.cmds.push_back(line);
                        }
                    }
                } else if (ct.name == "close") {
                    sp.cmds.push_back(CustomPathCmd{ CustomPathCmd::Op::Close, {} });
                    // 闭合后将当前笔头复位到子路径起点，确保紧随的 arcTo 起点精确
                    curX = subStartX; curY = subStartY;
                }
                return false;
            });
            if (!sp.cmds.empty()) subPaths.push_back(std::move(sp));
            return true;
        });
        return true;
    });

    // 多 <a:path> 各自声明不同 w/h 时，统一归一化到基准坐标系后再合并
    float commonW = *outCoordW, commonH = *outCoordH;
    for (const auto& sp : subPaths) {
        if (commonW <= 0.f && sp.w > 0.f) commonW = sp.w;
        if (commonH <= 0.f && sp.h > 0.f) commonH = sp.h;
    }
    *outCoordW = commonW; *outCoordH = commonH;
    for (auto& sp : subPaths) {
        const float sx = (commonW > 0.f && sp.w > 0.f) ? (commonW / sp.w) : 1.f;
        const float sy = (commonH > 0.f && sp.h > 0.f) ? (commonH / sp.h) : 1.f;
        if (sx != 1.f || sy != 1.f) {
            for (CustomPathCmd& c : sp.cmds) {
                const int n = (c.op == CustomPathCmd::Op::QuadTo) ? 2 :
                              (c.op == CustomPathCmd::Op::CubicTo ? 3 :
                              ((c.op == CustomPathCmd::Op::MoveTo || c.op == CustomPathCmd::Op::LineTo) ? 1 : 0));
                for (int i = 0; i < n; ++i) { c.pts[i * 2] *= sx; c.pts[i * 2 + 1] *= sy; }
            }
        }
        outPath->insert(outPath->end(), sp.cmds.begin(), sp.cmds.end());
    }
}

}  // namespace el::pptx
