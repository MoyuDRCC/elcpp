// MathBox 两阶段排布、外层折行、扁平化 CompiledFormula 与 el::Canvas 直接绘制实现。
#include "builder.h"
#include "el/math/formula.h"
#include "generated/gen_tables.h"
#include "parser.h"
#include "svg_path.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace el::math {

enum class DrawOpKind : uint8_t {
    GlyphRun = 0,
    FillRect,
    Line,
    FillPath,
    PushClip,
    PopClip,
    PushTransform,
    PopTransform,
};

// 紧凑 POD 绘制指令（<= 40 字节）：文本与矢量路径统一外置索引，降低缓存公式堆占用与缓存行压力
struct DrawOp {
    DrawOpKind kind = DrawOpKind::GlyphRun;
    bool hasColor = false;
    Color color{ 0u };

    union Payload {
        struct {
            Point baselinePos;
            float fontSizeDip;
            uint32_t textIndex;
            KatexFontId fontId;
            bool fallbackBold;
            bool fallbackItalic;
        } glyph;
        struct {
            Point p0;
            Point p1;
            float strokeWidth;
            bool dashed;
        } line;
        Rect rect;
        size_t pathIndex;
        Mat3x2 matrix;

        Payload() : pathIndex(0) {}
    } u;
};
static_assert(sizeof(DrawOp) <= 40, "DrawOp should remain compact");

struct CompiledFormula::Impl {
    std::vector<DrawOp> ops;
    std::vector<std::wstring> glyphTexts;
    std::vector<Path> paths;
};

namespace {

class Flattener {
public:
    Flattener(CompiledFormula::Impl& dst, float emPx) : dst_(dst), emPx_(emPx) {}

    void emit(const MathBox* box, float xEm, float baseYEm) {
        if (!box) return;
        switch (box->kind) {
            case BoxKind::Kern:
                return;

            case BoxKind::Glyph:
                emitGlyph(box, xEm, baseYEm);
                return;

            case BoxKind::HBox: {
                float curX = xEm;
                for (const MathBox* ch : box->children) {
                    if (!ch) continue;
                    emit(ch, curX, baseYEm);
                    curX += ch->width;
                }
                return;
            }

            case BoxKind::VList: {
                for (const VListItem& it : box->vItems) {
                    if (!it.box) continue;
                    const float innerW = it.marginLeft + it.box->width + it.marginRight;
                    float dx = 0.f;
                    if (it.align == HAlign::Center) dx = (box->width - innerW) * 0.5f;
                    else if (it.align == HAlign::Right) dx = box->width - innerW;
                    emit(it.box, xEm + dx + it.marginLeft, baseYEm + it.shiftDown);
                }
                return;
            }

            case BoxKind::Rule:
                emitRule(box, xEm, baseYEm);
                return;

            case BoxKind::Svg:
                emitSvg(box, xEm, baseYEm);
                return;

            case BoxKind::Table:
                emitTable(box, xEm, baseYEm);
                return;

            case BoxKind::Frame:
                emitFrame(box, xEm, baseYEm);
                return;

            case BoxKind::Transform:
                emitTransform(box, xEm, baseYEm);
                return;
        }
    }

private:
    void emitGlyph(const MathBox* box, float xEm, float baseYEm) {
        if (box->text.empty()) return;
        const uint32_t textIdx = static_cast<uint32_t>(dst_.glyphTexts.size());
        dst_.glyphTexts.push_back(el::detail::utf8ToWide(box->text));
        DrawOp op;
        op.kind = DrawOpKind::GlyphRun;
        op.hasColor = box->hasColor;
        op.color = box->color;
        op.u.glyph.baselinePos = { xEm * emPx_, baseYEm * emPx_ };
        op.u.glyph.fontSizeDip = emPx_ * box->fontScale;
        op.u.glyph.textIndex = textIdx;
        op.u.glyph.fontId = box->fontId;
        op.u.glyph.fallbackBold = box->fallbackBold;
        op.u.glyph.fallbackItalic = box->fallbackItalic;
        dst_.ops.push_back(op);
    }

    void emitRule(const MathBox* box, float xEm, float baseYEm) {
        const float wDip = box->width * emPx_;
        const float hDip = std::max(1.f, box->height * emPx_);
        if (wDip <= 0.f) return;
        const float topDip = baseYEm * emPx_ - hDip;
        if (box->ruleDashed) {
            DrawOp op;
            op.kind = DrawOpKind::Line;
            op.hasColor = box->hasColor;
            op.color = box->color;
            op.u.line.p0 = { xEm * emPx_, topDip + hDip * 0.5f };
            op.u.line.p1 = { xEm * emPx_ + wDip, topDip + hDip * 0.5f };
            op.u.line.strokeWidth = hDip;
            op.u.line.dashed = true;
            dst_.ops.push_back(op);
        } else {
            DrawOp op;
            op.kind = DrawOpKind::FillRect;
            op.hasColor = box->hasColor;
            op.color = box->color;
            op.u.rect = { xEm * emPx_, topDip, wDip, hDip };
            dst_.ops.push_back(op);
        }
    }

    void emitSvgSlice(std::string_view pathD, Rect dstRectDip, float vbW, float vbH,
                      int alignMode, bool stretchXY, bool hasColor, Color color) {
        if (pathD.empty() || dstRectDip.w <= 0.f || dstRectDip.h <= 0.f || vbH <= 0.f) return;

        const float sy = dstRectDip.h / vbH;
        const float sx = stretchXY ? (dstRectDip.w / std::max(vbW, 1.f)) : sy;

        float ox = dstRectDip.x;
        float clampMin = 0.f;
        float clampMax = 0.f;
        if (!stretchXY && vbW > 10000.f) {
            const float targetVbW = dstRectDip.w / std::max(sx, 1e-6f);
            constexpr float kMarginVb = 220.f;
            if (alignMode == 0) {
                // xMin：左端对齐，裁切右侧超长尾迹
                ox = dstRectDip.x;
                clampMin = -kMarginVb;
                clampMax = targetVbW + kMarginVb;
            } else if (alignMode == 2) {
                // xMax：右端对齐（400000 落到 dstRect.right()），裁切左侧超长尾迹
                ox = dstRectDip.right() - vbW * sx;
                clampMin = vbW - targetVbW - kMarginVb;
                clampMax = vbW + kMarginVb;
            } else {
                // xMid：居中对齐（200000 落到 dstRect 中点）
                ox = dstRectDip.x + dstRectDip.w * 0.5f - (vbW * 0.5f) * sx;
                clampMin = vbW * 0.5f - targetVbW * 0.5f - kMarginVb;
                clampMax = vbW * 0.5f + targetVbW * 0.5f + kMarginVb;
            }
        }

        Path path;
        parseSvgPathD(pathD, sx, sy, ox, dstRectDip.y, path, clampMin, clampMax);
        if (path.empty()) return;

        const size_t pathIdx = dst_.paths.size();
        dst_.paths.push_back(std::move(path));

        const bool needClip = (!stretchXY && vbW > 10000.f);
        if (needClip) {
            DrawOp cp;
            cp.kind = DrawOpKind::PushClip;
            cp.u.rect = dstRectDip;
            dst_.ops.push_back(cp);
        }
        DrawOp op;
        op.kind = DrawOpKind::FillPath;
        op.hasColor = hasColor;
        op.color = color;
        op.u.pathIndex = pathIdx;
        dst_.ops.push_back(op);
        if (needClip) {
            DrawOp pop;
            pop.kind = DrawOpKind::PopClip;
            dst_.ops.push_back(pop);
        }
    }

    void emitSvg(const MathBox* box, float xEm, float baseYEm) {
        const Rect full{ xEm * emPx_, (baseYEm - box->height) * emPx_, box->width * emPx_,
                         (box->height + box->depth) * emPx_ };
        if (full.w <= 0.f || full.h <= 0.f) return;

        if (box->svgMode == SvgStretchMode::StretchXY || box->svgMode == SvgStretchMode::FixedViewBox) {
            emitSvgSlice(box->svgPathD[0], full, box->svgViewBoxW, box->svgViewBoxH, 0,
                         box->svgMode == SvgStretchMode::StretchXY, box->hasColor, box->color);
        } else if (box->svgMode == SvgStretchMode::SliceAlign) {
            emitSvgSlice(box->svgPathD[0], full, box->svgViewBoxW, box->svgViewBoxH, box->svgAlign,
                         false, box->hasColor, box->color);
        } else if (box->svgMode == SvgStretchMode::Segmented2 && box->svgPathCount >= 2) {
            const float halfW = full.w * 0.502f;
            emitSvgSlice(box->svgPathD[0], Rect{ full.x, full.y, halfW, full.h },
                         box->svgViewBoxW, box->svgViewBoxH, 0, false, box->hasColor, box->color);
            emitSvgSlice(box->svgPathD[1], Rect{ full.right() - halfW, full.y, halfW, full.h },
                         box->svgViewBoxW, box->svgViewBoxH, 2, false, box->hasColor, box->color);
        } else if (box->svgMode == SvgStretchMode::Segmented3 && box->svgPathCount >= 3) {
            const float qW = full.w * 0.251f;
            const float midW = full.w * 0.502f;
            emitSvgSlice(box->svgPathD[0], Rect{ full.x, full.y, qW, full.h },
                         box->svgViewBoxW, box->svgViewBoxH, 0, false, box->hasColor, box->color);
            emitSvgSlice(box->svgPathD[1], Rect{ full.x + full.w * 0.249f, full.y, midW, full.h },
                         box->svgViewBoxW, box->svgViewBoxH, 1, false, box->hasColor, box->color);
            emitSvgSlice(box->svgPathD[2], Rect{ full.right() - qW, full.y, qW, full.h },
                         box->svgViewBoxW, box->svgViewBoxH, 2, false, box->hasColor, box->color);
        }
    }

    void emitTable(const MathBox* box, float xEm, float baseYEm) {
        const float topEm = baseYEm - box->height;
        const float botEm = baseYEm + box->depth;
        const float ruleThDip = std::max(1.f, 0.04f * emPx_);
        const float hlineStepEm = 0.22f;

        // 计算每列起始 X 与数据列映射（竖线左右各留 tableColSep，保证左右对称不贴字）
        std::vector<float> colX;
        std::vector<size_t> dataColIndex;
        float curX = xEm;
        bool firstData = true;
        bool prevWasSep = false;
        for (size_t i = 0; i < box->tableCols.size(); ++i) {
            const TableCol& col = box->tableCols[i];
            if (col.isSeparator) {
                if (!firstData && !prevWasSep) {
                    curX += box->tableColSep;
                } else if (prevWasSep) {
                    curX += 0.16f;
                }
                const float lx = (curX + col.computedWidth * 0.5f) * emPx_;
                DrawOp ln;
                ln.kind = DrawOpKind::Line;
                ln.hasColor = box->hasColor;
                ln.color = box->color;
                ln.u.line.p0 = { lx, topEm * emPx_ };
                ln.u.line.p1 = { lx, botEm * emPx_ };
                ln.u.line.strokeWidth = ruleThDip;
                ln.u.line.dashed = col.dashed;
                dst_.ops.push_back(ln);
                colX.push_back(curX);
                curX += col.computedWidth;
                prevWasSep = true;
            } else {
                if (firstData) {
                    if (box->tableHskipBeforeAfter || prevWasSep) curX += box->tableColSep;
                    firstData = false;
                } else if (prevWasSep) {
                    curX += box->tableColSep;
                } else {
                    curX += 2.f * box->tableColSep;
                }
                prevWasSep = false;
                curX += col.preGap;
                colX.push_back(curX);
                dataColIndex.push_back(i);
                curX += col.computedWidth + col.postGap;
            }
        }
        const float tableGridEndX =
            curX + (!firstData && !prevWasSep && box->tableHskipBeforeAfter ? box->tableColSep : 0.f);

        auto emitHLines = [&](const std::vector<bool>& lines, float& yEm) {
            for (bool dashed : lines) {
                const float ly = (yEm + hlineStepEm * 0.5f) * emPx_;
                DrawOp ln;
                ln.kind = DrawOpKind::Line;
                ln.hasColor = box->hasColor;
                ln.color = box->color;
                ln.u.line.p0 = { xEm * emPx_, ly };
                ln.u.line.p1 = { tableGridEndX * emPx_, ly };
                ln.u.line.strokeWidth = ruleThDip;
                ln.u.line.dashed = dashed;
                dst_.ops.push_back(ln);
                yEm += hlineStepEm;
            }
        };

        float curY = topEm;
        for (const TableRow& tr : box->tableRows) {
            emitHLines(tr.hLinesBefore, curY);
            const float rowBaseY = curY + tr.computedHeight;
            for (size_t c = 0; c < tr.cells.size() && c < dataColIndex.size(); ++c) {
                const size_t ci = dataColIndex[c];
                const TableCol& col = box->tableCols[ci];
                const MathBox* cell = tr.cells[c];
                if (!cell) continue;
                float dx = 0.f;
                if (col.align == HAlign::Center) dx = (col.computedWidth - cell->width) * 0.5f;
                else if (col.align == HAlign::Right) dx = col.computedWidth - cell->width;
                emit(cell, colX[ci] + dx, rowBaseY);
            }
            if (tr.tagBox) {
                emit(tr.tagBox, tableGridEndX + 1.0f, rowBaseY);
            }
            curY += tr.computedHeight + tr.computedDepth + tr.extraGapAfter;
        }
        emitHLines(box->tableBottomHLines, curY);
    }

    void emitFrame(const MathBox* box, float xEm, float baseYEm) {
        const Rect r{ xEm * emPx_, (baseYEm - box->height) * emPx_, box->width * emPx_,
                      (box->height + box->depth) * emPx_ };
        if (box->hasBgColor) {
            DrawOp bg;
            bg.kind = DrawOpKind::FillRect;
            bg.hasColor = true;
            bg.color = box->bgColor;
            bg.u.rect = r;
            dst_.ops.push_back(bg);
        }
        if (box->inner) {
            emit(box->inner, xEm + box->padLeft + box->borderWidth, baseYEm);
        }
        auto emitLine = [&](Point a, Point b, float sw, bool hc, Color col) {
            DrawOp ln;
            ln.kind = DrawOpKind::Line;
            ln.hasColor = hc;
            ln.color = col;
            ln.u.line.p0 = a;
            ln.u.line.p1 = b;
            ln.u.line.strokeWidth = sw;
            ln.u.line.dashed = false;
            dst_.ops.push_back(ln);
        };
        if (box->borderWidth > 0.f) {
            const float bw = std::max(1.f, box->borderWidth * emPx_);
            const bool hc = box->hasBorderColor ? true : box->hasColor;
            const Color bc = box->hasBorderColor ? box->borderColor : box->color;
            emitLine({ r.x, r.y + bw * 0.5f }, { r.right(), r.y + bw * 0.5f }, bw, hc, bc);
            emitLine({ r.x, r.bottom() - bw * 0.5f }, { r.right(), r.bottom() - bw * 0.5f }, bw, hc, bc);
            emitLine({ r.x + bw * 0.5f, r.y }, { r.x + bw * 0.5f, r.bottom() }, bw, hc, bc);
            emitLine({ r.right() - bw * 0.5f, r.y }, { r.right() - bw * 0.5f, r.bottom() }, bw, hc, bc);
        }
        if (box->encloseFlags != kEncloseNone) {
            const float sw = std::max(1.f, box->decorThickness * emPx_);
            const float ox = box->strokeOutsetX * emPx_;
            const float oy = box->strokeOutsetY * emPx_;
            const Rect sr{ r.x - ox, r.y - oy, r.w + 2.f * ox, r.h + 2.f * oy };

            if (box->encloseFlags & kEncloseCancel) {  // \cancel
                emitLine({ sr.x, sr.bottom() }, { sr.right(), sr.y }, sw, box->hasColor, box->color);
            }
            if (box->encloseFlags & kEncloseBCancel) {  // \bcancel
                emitLine({ sr.x, sr.y }, { sr.right(), sr.bottom() }, sw, box->hasColor, box->color);
            }
            if (box->encloseFlags & kEncloseCancelArrow) {  // \cancelto
                const Point p0{ sr.x, sr.bottom() };
                const Point p1{ sr.right(), sr.y };
                const float dx = p1.x - p0.x;
                const float dy = p1.y - p0.y;
                const float len = std::hypot(dx, dy);
                if (len > 1e-3f) {
                    const float ux = dx / len;
                    const float uy = dy / len;
                    const float headLen = std::clamp(len * 0.28f, sw * 3.8f, 0.34f * emPx_);
                    const float headHalfW = headLen * 0.48f;
                    const Point shaftEnd{ p1.x - ux * (headLen * 0.65f), p1.y - uy * (headLen * 0.65f) };
                    emitLine(p0, shaftEnd, sw, box->hasColor, box->color);

                    // 箭头三角形使用 FillPath，三端抗锯齿一致
                    Path arrow;
                    arrow.moveTo(p1.x, p1.y);
                    arrow.lineTo(p1.x - ux * headLen - uy * headHalfW, p1.y - uy * headLen + ux * headHalfW);
                    arrow.lineTo(p1.x - ux * headLen + uy * headHalfW, p1.y - uy * headLen - ux * headHalfW);
                    arrow.close();
                    DrawOp op;
                    op.kind = DrawOpKind::FillPath;
                    op.hasColor = box->hasColor;
                    op.color = box->color;
                    op.u.pathIndex = dst_.paths.size();
                    dst_.paths.push_back(std::move(arrow));
                    dst_.ops.push_back(op);
                }
            }
            if (box->encloseFlags & kEncloseSout) {  // \sout：严格按基线 + 0.5*xHeight 共线
                const float strikeY = (baseYEm - box->strikeOffsetUp) * emPx_;
                emitLine({ r.x, strikeY }, { r.right(), strikeY }, sw, box->hasColor, box->color);
            }
            if (box->encloseFlags & kEnclosePhase) {  // \phase
                const float vbY = std::max(400.f, (box->height + box->depth) * 1000.f);
                const std::string p = buildPhaseSvgPath(vbY);
                emitSvgSlice(p, r, 400000.f, vbY, 0, false, box->hasColor, box->color);
            }
            if (box->encloseFlags & kEncloseAngl) {  // \angl：顶边 + 右边直角折线
                emitLine({ r.x, r.y + sw * 0.5f }, { r.right(), r.y + sw * 0.5f }, sw, box->hasColor, box->color);
                emitLine({ r.right() - sw * 0.5f, r.y }, { r.right() - sw * 0.5f, r.bottom() },
                         sw, box->hasColor, box->color);
            }
            if (box->encloseFlags & kEncloseXOut) {  // \xout：连续斜线划除
                const float yTop = (baseYEm - std::max(box->strikeOffsetUp * 1.15f, box->height * 0.78f)) * emPx_;
                const float yBot = (baseYEm + std::min(box->depth, 0.10f)) * emPx_;
                const float step = std::max(4.f, 0.28f * emPx_);
                const float tilt = (yBot - yTop) * 0.35f;
                for (float x = r.x; x < r.right() - 1.f; x += step) {
                    const float x0 = std::max(r.x, x);
                    const float x1 = std::min(r.right(), x + tilt);
                    emitLine({ x0, yBot }, { x1, yTop }, sw, box->hasColor, box->color);
                }
            }
            if (box->encloseFlags & kEncloseUuline) {  // \uuline：双下划线
                const float y2 = r.bottom() - sw * 0.5f;
                const float y1 = y2 - std::max(2.f, sw * 2.4f);
                emitLine({ r.x, y1 }, { r.right(), y1 }, sw, box->hasColor, box->color);
                emitLine({ r.x, y2 }, { r.right(), y2 }, sw, box->hasColor, box->color);
            }
            if (box->encloseFlags & kEncloseUwave) {  // \uwave：平滑矢量波浪下划线（单 FillPath 闭环带）
                const float amp = std::max(1.2f, 0.065f * emPx_);
                const float yMid = r.bottom() - amp - sw * 0.5f;
                const int nHalf = std::max(2, static_cast<int>(std::lround(r.w / std::max(3.5f, 0.22f * emPx_))));
                const float halfP = r.w / static_cast<float>(nHalf);
                const float halfSw = sw * 0.5f;

                Path wave;
                wave.moveTo(r.x, yMid - halfSw);
                for (int i = 0; i < nHalf; ++i) {
                    const float x0 = r.x + static_cast<float>(i) * halfP;
                    const float x1 = x0 + halfP;
                    const float dir = (i % 2 == 0) ? -1.f : 1.f;
                    const float cy = yMid - halfSw + dir * amp * 1.33f;
                    wave.cubicTo(x0 + 0.36f * halfP, cy, x0 + 0.64f * halfP, cy, x1, yMid - halfSw);
                }
                wave.lineTo(r.right(), yMid + halfSw);
                for (int i = nHalf - 1; i >= 0; --i) {
                    const float x0 = r.x + static_cast<float>(i) * halfP;
                    const float dir = (i % 2 == 0) ? -1.f : 1.f;
                    const float cy = yMid + halfSw + dir * amp * 1.33f;
                    wave.cubicTo(x0 + 0.64f * halfP, cy, x0 + 0.36f * halfP, cy, x0, yMid + halfSw);
                }
                wave.close();

                DrawOp op;
                op.kind = DrawOpKind::FillPath;
                op.hasColor = box->hasColor;
                op.color = box->color;
                op.u.pathIndex = dst_.paths.size();
                dst_.paths.push_back(std::move(wave));
                dst_.ops.push_back(op);
            }
        }
    }

    void emitTransform(const MathBox* box, float xEm, float baseYEm) {
        if (box->invisible || !box->inner) return;
        if (box->lapAlign != '\0') {
            float dx = 0.f;
            if (box->lapAlign == 'l') dx = -box->inner->width;
            else if (box->lapAlign == 'c') dx = -0.5f * box->inner->width;
            emit(box->inner, xEm + dx, baseYEm - box->shiftY);
            return;
        }
        if (box->pmbBold) {
            emit(box->inner, xEm, baseYEm - box->shiftY);
            emit(box->inner, xEm + 0.025f, baseYEm - box->shiftY);
            return;
        }
        if (box->reflectX) {
            const float cx = (xEm + box->width * 0.5f) * emPx_;
            const float cy = baseYEm * emPx_;
            DrawOp push;
            push.kind = DrawOpKind::PushTransform;
            push.u.matrix = Mat3x2::scaleAbout(-1.f, 1.f, Point{ cx, cy });
            dst_.ops.push_back(push);
            emit(box->inner, xEm, baseYEm - box->shiftY);
            DrawOp pop;
            pop.kind = DrawOpKind::PopTransform;
            dst_.ops.push_back(pop);
            return;
        }
        emit(box->inner, xEm, baseYEm - box->shiftY);
    }

    CompiledFormula::Impl& dst_;
    float emPx_ = 16.94f;
};

// 外层可折行块切分与多行排布（等价 KaTeX .katex-base）
struct VisualLine {
    std::vector<const MathBox*> items;
    float width = 0.f;
    float height = 0.f;
    float depth = 0.f;
};

std::vector<VisualLine> breakRootIntoLines(const MathBox* root, float maxWidthEm) {
    std::vector<VisualLine> lines;
    if (!root) return lines;
    if (root->kind != BoxKind::HBox || root->children.empty()) {
        lines.push_back({ { root }, root->width, root->height, root->depth });
        return lines;
    }

    // 先按 allowBreakAfter / forceNewline 切成不可断 AtomChunk
    struct Chunk {
        std::vector<const MathBox*> items;
        float width = 0.f;
        float height = 0.f;
        float depth = 0.f;
        bool forceNewline = false;
    };
    std::vector<Chunk> chunks;
    Chunk cur;
    for (const MathBox* ch : root->children) {
        if (!ch) continue;
        if (ch->forceNewline) {
            if (!cur.items.empty()) {
                chunks.push_back(std::move(cur));
                cur = Chunk{};
            }
            Chunk nl;
            nl.forceNewline = true;
            chunks.push_back(std::move(nl));
            continue;
        }
        cur.items.push_back(ch);
        cur.width += ch->width;
        cur.height = std::max(cur.height, ch->height);
        cur.depth = std::max(cur.depth, ch->depth);
        if (ch->allowBreakAfter) {
            chunks.push_back(std::move(cur));
            cur = Chunk{};
        }
    }
    if (!cur.items.empty()) chunks.push_back(std::move(cur));

    VisualLine line;
    for (const Chunk& ck : chunks) {
        if (ck.forceNewline) {
            lines.push_back(std::move(line));
            line = VisualLine{};
            continue;
        }
        if (!line.items.empty() && maxWidthEm < 1e7f && (line.width + ck.width > maxWidthEm)) {
            lines.push_back(std::move(line));
            line = VisualLine{};
        }
        for (const MathBox* b : ck.items) line.items.push_back(b);
        line.width += ck.width;
        line.height = std::max(line.height, ck.height);
        line.depth = std::max(line.depth, ck.depth);
    }
    if (!line.items.empty() || lines.empty()) lines.push_back(std::move(line));
    return lines;
}

}  // namespace

CompiledFormula compileFormulaUtf8(std::string_view latexUtf8, const CompileOptions& opt) {
    gen::ensureKatexFontsRegistered();

    CompiledFormula result;
    if (opt.maxInputBytes > 0 && latexUtf8.size() > opt.maxInputBytes) {
        result.ok = false;
        result.errorMessage = L"Input exceeds maxInputBytes limit";
        result.errorOffset = opt.maxInputBytes;
        return result;
    }

    AstArena astArena;
    Parser parser(std::string(latexUtf8), astArena, opt.maxExpand, opt.maxAstNodes);
    std::vector<AstNode*> tree = parser.parse();
    if (parser.hasError()) {
        result.ok = false;
        result.errorMessage = el::detail::utf8ToWide(parser.errorMessage());
        result.errorOffset = parser.errorOffset();
        return result;
    }

    const float emPx = (opt.baseFontSize > 0.f ? opt.baseFontSize : 14.f) * 1.21f;
    Options rootOpt;
    rootOpt.style = opt.displayMode ? Style::Display() : Style::Text();
    rootOpt.minRuleThickness = opt.minRuleThickness;

    BoxArena boxArena;
    MathBuilder builder(boxArena, opt);
    MathBox* rootBox = builder.buildRoot(tree, rootOpt);

    const float maxWidthEm = (opt.maxWidth < kInfinity * 0.5f && opt.maxWidth > 0.f)
                                 ? (opt.maxWidth / emPx)
                                 : 1e8f;
    const std::vector<VisualLine> lines = breakRootIntoLines(rootBox, maxWidthEm);

    auto impl = std::make_shared<CompiledFormula::Impl>();
    Flattener flattener(*impl, emPx);

    float totalWEm = 0.f;
    for (const VisualLine& ln : lines) totalWEm = std::max(totalWEm, ln.width);

    float curYEm = 0.f;
    float firstBaselineEm = 0.f;
    const float lineGapEm = 0.35f;
    for (size_t i = 0; i < lines.size(); ++i) {
        const VisualLine& ln = lines[i];
        const float h = std::max(ln.height, 0.7f);
        const float d = std::max(ln.depth, 0.2f);
        if (i == 0) firstBaselineEm = h;
        const float baseY = curYEm + h;
        float xStart = 0.f;
        if (opt.displayMode && !opt.fleqn && lines.size() > 1) {
            xStart = (totalWEm - ln.width) * 0.5f;
        }
        float cx = xStart;
        for (const MathBox* b : ln.items) {
            if (!b) continue;
            flattener.emit(b, cx, baseY);
            cx += b->width;
        }
        curYEm += h + d + (i + 1 < lines.size() ? lineGapEm : 0.f);
    }

    result.ok = true;
    result.metrics.width = totalWEm * emPx;
    result.metrics.baseline = firstBaselineEm * emPx;
    result.metrics.height = firstBaselineEm * emPx;
    result.metrics.depth = std::max(0.f, curYEm - firstBaselineEm) * emPx;
    result.metrics.wrapped = (lines.size() > 1);
    result.impl = std::move(impl);
    return result;
}

CompiledFormula compileFormula(std::wstring_view latex, const CompileOptions& opt) {
    return compileFormulaUtf8(el::detail::wideToUtf8(latex), opt);
}

void paintFormula(Canvas& canvas, TextShaper& shaper, const CompiledFormula& formula,
                  Point topLeft, Color defaultColor, const FontSpec& fallbackUiFont) {
    if (!formula.ok || !formula.impl) return;
    canvas.pushTransform(Mat3x2::translate(topLeft.x, topLeft.y));
    for (const DrawOp& op : formula.impl->ops) {
        const Color col = op.hasColor ? op.color : defaultColor;
        switch (op.kind) {
            case DrawOpKind::GlyphRun: {
                if (op.u.glyph.textIndex >= formula.impl->glyphTexts.size()) break;
                const FontSpec fs = resolveFontSpec(op.u.glyph.fontId, op.u.glyph.fontSizeDip,
                                                    op.u.glyph.fallbackBold, op.u.glyph.fallbackItalic,
                                                    fallbackUiFont);
                if (const TextLayout* tl = shaper.layout(formula.impl->glyphTexts[op.u.glyph.textIndex],
                                                         fs, kInfinity, false, false)) {
                    // 按精确基线对齐：pos.y = baselineY - layout->baseline()
                    const Point drawPos{ op.u.glyph.baselinePos.x, op.u.glyph.baselinePos.y - tl->baseline() };
                    canvas.drawText(*tl, drawPos, col);
                }
                break;
            }
            case DrawOpKind::FillRect:
                canvas.fillRect(op.u.rect, col);
                break;
            case DrawOpKind::Line:
                if (op.u.line.dashed) {
                    canvas.drawLineDashed(op.u.line.p0, op.u.line.p1, col, op.u.line.strokeWidth, 3.f, 2.5f);
                } else {
                    canvas.drawLine(op.u.line.p0, op.u.line.p1, col, op.u.line.strokeWidth);
                }
                break;
            case DrawOpKind::FillPath:
                if (op.u.pathIndex < formula.impl->paths.size()) {
                    canvas.fillPath(formula.impl->paths[op.u.pathIndex], col);
                }
                break;
            case DrawOpKind::PushClip:
                canvas.pushClip(op.u.rect);
                break;
            case DrawOpKind::PopClip:
                canvas.popClip();
                break;
            case DrawOpKind::PushTransform:
                canvas.pushTransform(op.u.matrix);
                break;
            case DrawOpKind::PopTransform:
                canvas.popTransform();
                break;
        }
    }
    canvas.popTransform();
}

}  // namespace el::math
