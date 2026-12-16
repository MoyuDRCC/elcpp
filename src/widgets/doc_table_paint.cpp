// Word / PPT 共享文档表格两遍排版与行级虚拟化三遍渲染原语实现。
#include "doc_table_paint.h"
#include "doc_paint_primitives.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace el::ui::doc_detail {
namespace {

using ooxml::DocBorderEdge;
using ooxml::DocBorderStyle;
using ooxml::DocVAlign;
using ooxml::TableBlock;
using ooxml::TableCell;
using ooxml::TableRow;

inline void mergeBorderSlot(DocBorderEdge& slot, const DocBorderEdge& cand) noexcept {
    if (cand.empty()) return;
    if (slot.empty()) { slot = cand; return; }
    const uint8_t pC = ooxml::docBorderPriority(cand.style);
    const uint8_t pS = ooxml::docBorderPriority(slot.style);
    // 严格按 (线型优先级, 单元格显式声明, 线宽) 比较，杜绝默认表级灰线覆盖显式单元格彩边
    if (pC > pS ||
        (pC == pS && cand.isExplicit && !slot.isExplicit) ||
        (pC == pS && cand.isExplicit == slot.isExplicit && cand.widthDip > slot.widthDip + 0.01f)) {
        slot = cand;
    }
}

inline const DocBorderEdge& resolveEdge(const DocBorderEdge& cellEdge,
                                        const DocBorderEdge& fallbackEdge) noexcept {
    if (cellEdge.explicitNone) return cellEdge;  // 显式隐藏边禁止回落到表级默认边
    return !cellEdge.empty() ? cellEdge : fallbackEdge;
}

}  // namespace

LaidOutTable layoutTable(const TableBlock& table,
                         float availWidth,
                         const InlineLayoutConfig& inlineOpt) {
    LaidOutTable out;
    const size_t rowCount = table.rows.size();
    if (rowCount == 0u) return out;

    size_t colCount = table.colWidthsDip.size();
    for (const TableRow& row : table.rows) {
        colCount = std::max(colCount, row.cells.size());
    }
    if (colCount == 0u) return out;

    const float scale = std::max(0.05f, inlineOpt.scale);
    const float minColW = (availWidth > 0.f)
                              ? std::min(24.f, std::max(4.f, availWidth / static_cast<float>(colCount)))
                              : 24.f;
    const float fallbackColW = (availWidth > 0.f)
                                   ? std::max(minColW, availWidth / static_cast<float>(colCount))
                                   : 80.f * scale;

    // 1. 计算列宽；超宽时按比例等比缩放并保留最小列宽 24 DIP（极窄容器按均分保底）
    out.colCount = colCount;
    out.colWidths.resize(colCount, fallbackColW);
    float rawTotal = 0.f;
    for (size_t col = 0; col < colCount; ++col) {
        if (col < table.colWidthsDip.size() && table.colWidthsDip[col] > 0.f) {
            out.colWidths[col] = std::max(minColW, table.colWidthsDip[col] * scale);
        } else {
            out.colWidths[col] = fallbackColW;
        }
        rawTotal += out.colWidths[col];
    }

    if (availWidth > 0.f && rawTotal > availWidth) {
        const float ratio = availWidth / rawTotal;
        float clampedSum = 0.f;
        for (float& w : out.colWidths) {
            w = std::max(minColW, w * ratio);
            clampedSum += w;
        }
        // 多列窄容器下避免 minColW 钳制导致总宽仍溢出右侧
        if (clampedSum > availWidth + 0.5f) {
            const float fix = availWidth / clampedSum;
            for (float& w : out.colWidths) w *= fix;
        }
    }

    out.colOffsets.resize(colCount + 1u, 0.f);
    for (size_t col = 0; col < colCount; ++col) {
        out.colOffsets[col + 1u] = out.colOffsets[col] + out.colWidths[col];
    }
    out.totalWidth = out.colOffsets.back();

    // 2. 第一遍：逐非 continuation 单元格排版段落，生成 cellIndex 并累加单行最小行高（带乘法溢出保护）
    constexpr size_t kMaxGridSlots = 2'000'000u;
    if (colCount > kMaxGridSlots / std::max<size_t>(1u, rowCount)) return out;
    out.cellIndex.assign(rowCount * colCount, SIZE_MAX);
    std::vector<float> rowHeights(rowCount, 0.f);
    for (size_t r = 0; r < rowCount; ++r) {
        rowHeights[r] = std::max(0.f, table.rows[r].minHeightDip * scale);
    }

    for (size_t r = 0; r < rowCount; ++r) {
        const TableRow& row = table.rows[r];
        const size_t limitCol = std::min(colCount, row.cells.size());
        for (size_t col = 0; col < limitCol; ++col) {
            const TableCell& cell = row.cells[col];
            if (cell.mergedContinuation) continue;

            const size_t cSpan = std::clamp<size_t>(static_cast<size_t>(cell.colSpan), 1u, colCount - col);
            const size_t rSpan = std::clamp<size_t>(static_cast<size_t>(cell.rowSpan), 1u, rowCount - r);
            const float cellW = out.colOffsets[col + cSpan] - out.colOffsets[col];
            const float padL = std::max(0.f, cell.padLeft * scale);
            const float padR = std::max(0.f, cell.padRight * scale);
            const float padT = std::max(0.f, cell.padTop * scale);
            const float padB = std::max(0.f, cell.padBottom * scale);

            InlineLayoutConfig cellOpt = inlineOpt;
            cellOpt.maxWidth = std::max(8.f, cellW - padL - padR);

            LaidOutCell lc;
            lc.row = r;
            lc.col = col;
            lc.paragraphs.reserve(cell.paragraphs.size());
            float contentH = 0.f;
            for (const ooxml::ParagraphBlock& p : cell.paragraphs) {
                LaidOutParagraph lp = layoutParagraph(p, cellOpt);
                contentH += lp.totalHeight;
                lc.paragraphs.push_back(std::move(lp));
            }
            lc.contentHeight = contentH;

            const size_t idx = out.cells.size();
            out.cells.push_back(std::move(lc));
            for (size_t rr = r; rr < r + rSpan; ++rr) {
                for (size_t cc = col; cc < col + cSpan; ++cc) {
                    out.cellIndex[rr * colCount + cc] = idx;
                }
            }

            if (rSpan == 1u) {
                rowHeights[r] = std::max(rowHeights[r], contentH + padT + padB);
            }
        }
    }

    const float emptyRowFloor = 16.f * scale;
    for (float& rh : rowHeights) {
        if (rh <= 0.f) rh = emptyRowFloor;
    }

    // 3. 第二遍：将跨行合并单元格超出的高度分摊到其最后一行
    for (const LaidOutCell& lc : out.cells) {
        const TableCell& cell = table.rows[lc.row].cells[lc.col];
        const size_t rSpan = std::clamp<size_t>(static_cast<size_t>(cell.rowSpan), 1u, rowCount - lc.row);
        if (rSpan <= 1u) continue;

        const float padT = std::max(0.f, cell.padTop * scale);
        const float padB = std::max(0.f, cell.padBottom * scale);
        const float needH = lc.contentHeight + padT + padB;
        float spanH = 0.f;
        for (size_t rr = lc.row; rr < lc.row + rSpan; ++rr) {
            spanH += rowHeights[rr];
        }
        if (needH > spanH) {
            rowHeights[lc.row + rSpan - 1u] += (needH - spanH);
        }
    }

    // 4. 生成行偏移前缀和以支持 O(log R) 行级虚拟化裁剪
    out.rowOffsets.resize(rowCount + 1u, 0.f);
    for (size_t r = 0; r < rowCount; ++r) {
        out.rowOffsets[r + 1u] = out.rowOffsets[r] + rowHeights[r];
    }
    out.totalHeight = out.rowOffsets.back();
    return out;
}

void paintTable(Canvas& c,
                const TableBlock& table,
                const LaidOutTable& laid,
                Point origin,
                const TablePaintOptions& opt,
                DocMediaCache* mediaCache) {
    if (table.rows.empty() || laid.colCount == 0u ||
        laid.rowOffsets.size() < 2u || laid.colOffsets.size() < 2u) {
        return;
    }

    const size_t rowCount = laid.rowOffsets.size() - 1u;
    const size_t colCount = laid.colCount;
    const float scale = std::max(0.05f, opt.inlineStyle.scale);

    // O(log R) 行级虚拟化裁剪：仅遍历落在 [clipTopLocal, clipBottomLocal] 内的可见行区间
    if (opt.clipBottomLocal <= 0.f || opt.clipTopLocal >= laid.totalHeight) return;
    const auto it0 = std::upper_bound(laid.rowOffsets.begin(), laid.rowOffsets.end(), opt.clipTopLocal);
    const size_t visR0 = (it0 == laid.rowOffsets.begin())
                             ? 0u
                             : std::min(rowCount, static_cast<size_t>((it0 - laid.rowOffsets.begin()) - 1));
    const auto it1 = std::lower_bound(laid.rowOffsets.begin(), laid.rowOffsets.end(), opt.clipBottomLocal);
    const size_t visR1 = std::clamp(static_cast<size_t>(it1 - laid.rowOffsets.begin()), visR0, rowCount);
    if (visR0 >= visR1) return;

    // O(1) 零辅助数组去重：任意合并单元格与可见区交集的左上角唯一为 (max(lc.row, visR0), lc.col)
    std::vector<size_t> visCells;
    visCells.reserve((visR1 - visR0) * colCount);
    for (size_t r = visR0; r < visR1; ++r) {
        for (size_t col = 0; col < colCount; ++col) {
            const size_t idx = laid.cellIndex[r * colCount + col];
            if (idx == SIZE_MAX || idx >= laid.cells.size()) continue;
            const LaidOutCell& lc = laid.cells[idx];
            if (r == std::max(lc.row, visR0) && col == lc.col) {
                visCells.push_back(idx);
            }
        }
    }

    const size_t rSpanVis = visR1 - visR0;
    std::vector<DocBorderEdge> hEdges((rSpanVis + 1u) * colCount);
    std::vector<DocBorderEdge> vEdges((colCount + 1u) * rSpanVis);

    auto putHEdge = [&](size_t br, size_t bc, const DocBorderEdge& edge) {
        if (br < visR0 || br > visR1 || bc >= colCount) return;
        mergeBorderSlot(hEdges[(br - visR0) * colCount + bc], edge);
    };
    auto putVEdge = [&](size_t bc, size_t br, const DocBorderEdge& edge) {
        if (bc > colCount || br < visR0 || br >= visR1) return;
        mergeBorderSlot(vEdges[bc * rSpanVis + (br - visR0)], edge);
    };

    // 合并紧邻可见区上下边界的离屏行共享边，保证滚动边界处的边框优先级连续无闪烁
    auto mergeBoundaryNeighborH = [&](size_t neighborRow, size_t borderRow, bool useBottom) {
        for (size_t col = 0; col < colCount; ++col) {
            const size_t idx = laid.cellIndex[neighborRow * colCount + col];
            if (idx == SIZE_MAX || idx >= laid.cells.size()) continue;
            const LaidOutCell& lc = laid.cells[idx];
            const TableCell& cell = table.rows[lc.row].cells[lc.col];
            const size_t rSpan = std::clamp<size_t>(static_cast<size_t>(cell.rowSpan), 1u, rowCount - lc.row);
            if (useBottom) {
                if (lc.row + rSpan == borderRow) {
                    putHEdge(borderRow, col, resolveEdge(cell.border.bottom, table.insideH));
                }
            } else {
                if (lc.row == borderRow) {
                    putHEdge(borderRow, col, resolveEdge(cell.border.top, table.insideH));
                }
            }
        }
    };
    if (visR0 > 0u) mergeBoundaryNeighborH(visR0 - 1u, visR0, true);
    if (visR1 < rowCount) mergeBoundaryNeighborH(visR1, visR1, false);

    // Pass 1：填充单元格背景并将单元格/表级共享边框按优先级汇入网格
    for (const size_t idx : visCells) {
        const LaidOutCell& lc = laid.cells[idx];
        const TableCell& cell = table.rows[lc.row].cells[lc.col];
        const size_t cSpan = std::clamp<size_t>(static_cast<size_t>(cell.colSpan), 1u, colCount - lc.col);
        const size_t rSpan = std::clamp<size_t>(static_cast<size_t>(cell.rowSpan), 1u, rowCount - lc.row);
        const size_t rEnd = lc.row + rSpan;
        const size_t cEnd = lc.col + cSpan;

        const Rect cellRect{
            origin.x + laid.colOffsets[lc.col],
            origin.y + laid.rowOffsets[lc.row],
            laid.colOffsets[cEnd] - laid.colOffsets[lc.col],
            laid.rowOffsets[rEnd] - laid.rowOffsets[lc.row],
        };
        if (cell.bgArgb != 0u && !cellRect.empty()) {
            const Color bg = adaptDocBackgroundColor(cell.bgArgb, opt.inlineStyle.surfaceBg, opt.inlineStyle.darkAdaptive);
            c.fillRect(cellRect, bg);
        }

        const DocBorderEdge& topEdge = resolveEdge(cell.border.top,
                                                   (lc.row == 0u) ? table.tableBorders.top : table.insideH);
        const DocBorderEdge& botEdge = resolveEdge(cell.border.bottom,
                                                   (rEnd == rowCount) ? table.tableBorders.bottom : table.insideH);
        const DocBorderEdge& leftEdge = resolveEdge(cell.border.left,
                                                    (lc.col == 0u) ? table.tableBorders.left : table.insideV);
        const DocBorderEdge& rightEdge = resolveEdge(cell.border.right,
                                                     (cEnd == colCount) ? table.tableBorders.right : table.insideV);

        for (size_t bc = lc.col; bc < cEnd; ++bc) {
            putHEdge(lc.row, bc, topEdge);
            putHEdge(rEnd, bc, botEdge);
        }
        const size_t brLo = std::max(lc.row, visR0);
        const size_t brHi = std::min(rEnd, visR1);
        for (size_t br = brLo; br < brHi; ++br) {
            putVEdge(lc.col, br, leftEdge);
            putVEdge(cEnd, br, rightEdge);
        }
    }

    // Pass 2：共线同样式边框段合并后批量绘制（单像素线自动对齐 floor(v) + 0.5f）
    for (size_t ri = 0; ri <= rSpanVis; ++ri) {
        const float y = origin.y + laid.rowOffsets[visR0 + ri];
        const DocBorderEdge* rowEdges = hEdges.data() + ri * colCount;
        for (size_t ci = 0; ci < colCount;) {
            const DocBorderEdge& e = rowEdges[ci];
            if (e.empty()) {
                ++ci;
                continue;
            }
            size_t cj = ci + 1u;
            while (cj < colCount && rowEdges[cj] == e) ++cj;
            drawDocBorderEdge(c,
                              Point{ origin.x + laid.colOffsets[ci], y },
                              Point{ origin.x + laid.colOffsets[cj], y },
                              e, opt.defaultBorderColor, opt.inlineStyle.surfaceBg,
                              opt.inlineStyle.darkAdaptive, true, scale);
            ci = cj;
        }
    }

    for (size_t ci = 0; ci <= colCount; ++ci) {
        const float x = origin.x + laid.colOffsets[ci];
        const DocBorderEdge* colEdges = vEdges.data() + ci * rSpanVis;
        for (size_t ri = 0; ri < rSpanVis;) {
            const DocBorderEdge& e = colEdges[ri];
            if (e.empty()) {
                ++ri;
                continue;
            }
            size_t rj = ri + 1u;
            while (rj < rSpanVis && colEdges[rj] == e) ++rj;
            drawDocBorderEdge(c,
                              Point{ x, origin.y + laid.rowOffsets[visR0 + ri] },
                              Point{ x, origin.y + laid.rowOffsets[visR0 + rj] },
                              e, opt.defaultBorderColor, opt.inlineStyle.surfaceBg,
                              opt.inlineStyle.darkAdaptive, false, scale);
            ri = rj;
        }
    }

    // Pass 3：绘制各可见单元格内段落（支持 Top / Middle / Bottom 垂直对齐并按单元格裁剪）
    for (const size_t idx : visCells) {
        const LaidOutCell& lc = laid.cells[idx];
        const TableCell& cell = table.rows[lc.row].cells[lc.col];
        const size_t cSpan = std::clamp<size_t>(static_cast<size_t>(cell.colSpan), 1u, colCount - lc.col);
        const size_t rSpan = std::clamp<size_t>(static_cast<size_t>(cell.rowSpan), 1u, rowCount - lc.row);

        const Rect cellRect{
            origin.x + laid.colOffsets[lc.col],
            origin.y + laid.rowOffsets[lc.row],
            laid.colOffsets[lc.col + cSpan] - laid.colOffsets[lc.col],
            laid.rowOffsets[lc.row + rSpan] - laid.rowOffsets[lc.row],
        };
        if (cellRect.empty()) continue;

        const float padL = std::max(0.f, cell.padLeft * scale);
        const float padT = std::max(0.f, cell.padTop * scale);
        const float padB = std::max(0.f, cell.padBottom * scale);
        const float innerH = std::max(0.f, cellRect.h - padT - padB);

        float startY = cellRect.y + padT;
        if (cell.vAlign == DocVAlign::Middle) {
            startY += std::max(0.f, (innerH - lc.contentHeight) * 0.5f);
        } else if (cell.vAlign == DocVAlign::Bottom) {
            startY += std::max(0.f, innerH - lc.contentHeight);
        }

        InlinePaintStyle cellStyle = opt.inlineStyle;
        if (cell.bgArgb != 0u) {
            const Color adaptedBg =
                adaptDocBackgroundColor(cell.bgArgb, opt.inlineStyle.surfaceBg, opt.inlineStyle.darkAdaptive);
            cellStyle.surfaceBg = blendDocColorOver(adaptedBg, opt.inlineStyle.surfaceBg);
        }

        c.pushRoundRectClip(cellRect, 0.f);
        const size_t paraCount = std::min(cell.paragraphs.size(), lc.paragraphs.size());
        float py = startY;
        for (size_t pi = 0; pi < paraCount; ++pi) {
            paintParagraph(c, cell.paragraphs[pi], lc.paragraphs[pi],
                           Point{ cellRect.x + padL, py }, cellStyle, mediaCache);
            py += lc.paragraphs[pi].totalHeight;
        }
        c.popClip();
    }
}

std::wstring extractTablePlainText(const TableBlock& table) {
    std::wstring out;
    for (size_t r = 0; r < table.rows.size(); ++r) {
        if (r > 0u) out.push_back(L'\n');
        const TableRow& row = table.rows[r];
        for (size_t col = 0; col < row.cells.size(); ++col) {
            if (col > 0u) out.push_back(L'\t');
            const TableCell& cell = row.cells[col];
            if (cell.mergedContinuation) continue;
            for (size_t pi = 0; pi < cell.paragraphs.size(); ++pi) {
                if (pi > 0u) out.push_back(L' ');
                out += extractParagraphPlainText(cell.paragraphs[pi]);
            }
        }
    }
    return out;
}

}  // namespace el::ui::doc_detail
