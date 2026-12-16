// Word (.docx) 表格解析器：轻量预扫精确行列数、网格列宽回退、横纵合并归并、条件样式与配额防护。
#include "docx_loader_internal.h"
#include "units.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace el::docx {
namespace {

enum class VMergeKind : uint8_t { None = 0, Restart = 1, Continue = 2 };

struct RawTableCell {
    ooxml::TableCell cell;
    VMergeKind vMerge = VMergeKind::None;
    float preferredWidthDip = 0.f;  // 来自 <w:tcW w:type="dxa">，当 tblGrid 缺失或偏短时回退
    std::optional<uint32_t> directBg;
    BordersPatch directBorders;
    CellMarginPatch directMar;
};

struct RawTableRow {
    float minHeightDip = 0.f;
    bool isHeader = false;
    uint16_t gridBefore = 0u;
    std::vector<RawTableCell> cells;
};

struct TablePreScan {
    size_t gridCols = 0u;
    size_t maxRowCols = 0u;
    size_t rowCount = 0u;
    size_t cellBudgetUsed = 0u;
};

// 轻量预扫 <w:tc>：仅提取 <w:tcPr><w:gridSpan>，直接跳过段落与嵌套表内容
uint16_t preScanCellSpan(ooxml::XmlCursor& cur) {
    uint16_t span = 1u;
    ooxml::forEachXmlChild(cur, "tc", [&](const ooxml::XmlToken& ct, bool isEmpty) {
        if (!isEmpty && ct.name == "tcPr") {
            ooxml::forEachXmlChild(cur, "tcPr", [&](const ooxml::XmlToken& cpt, bool) {
                if (cpt.name == "gridSpan") {
                    if (const int64_t gs = ooxml::getXmlAttrInt(cpt.rawAttrs, "val", 1); gs >= 1) {
                        span = static_cast<uint16_t>(std::min<int64_t>(gs, static_cast<int64_t>(kMaxDocxTableCols)));
                    }
                }
                return false;
            });
            return true;
        }
        return false;
    });
    return span;
}

void preScanRow(ooxml::XmlCursor& cur, size_t maxCells, TablePreScan& st) {
    if (st.cellBudgetUsed >= maxCells) {
        cur.skipElement("tr");
        return;
    }
    size_t rowCols = 0u;
    bool hasCells = false;
    auto scanOneTc = [&]() {
        rowCols += preScanCellSpan(cur);
        ++st.cellBudgetUsed;
        hasCells = true;
    };
    ooxml::forEachXmlChild(cur, "tr", [&](const ooxml::XmlToken& rt, bool isEmpty) {
        if (isEmpty) return false;
        if (rt.name == "trPr") {
            ooxml::forEachXmlChild(cur, "trPr", [&](const ooxml::XmlToken& rpt, bool) {
                if (rpt.name == "gridBefore") {
                    if (const int64_t gb = ooxml::getXmlAttrInt(rpt.rawAttrs, "val", 0); gb > 0) {
                        rowCols += static_cast<size_t>(std::min<int64_t>(gb, static_cast<int64_t>(kMaxDocxTableCols)));
                    }
                }
                return false;
            });
            return true;
        }
        if (rt.name == "tc" && st.cellBudgetUsed < maxCells) {
            scanOneTc();
            return true;
        }
        if (rt.name == "sdt" || rt.name == "ins") {
            ooxml::forEachXmlChild(cur, rt.name, [&](const ooxml::XmlToken& ct, bool cEmpty) {
                if (cEmpty) return false;
                if (ct.name == "tc" && st.cellBudgetUsed < maxCells) {
                    scanOneTc();
                    return true;
                }
                if (ct.name == "sdtContent") {
                    ooxml::forEachXmlChild(cur, "sdtContent", [&](const ooxml::XmlToken& it, bool iEmpty) {
                        if (!iEmpty && it.name == "tc" && st.cellBudgetUsed < maxCells) {
                            scanOneTc();
                            return true;
                        }
                        return false;
                    });
                    return true;
                }
                return false;
            });
            return true;
        }
        return false;
    });
    if (!hasCells) ++st.cellBudgetUsed;
    st.maxRowCols = std::max(st.maxRowCols, rowCols);
    ++st.rowCount;
}

void preScanTableBody(ooxml::XmlCursor& cur, std::string_view endTag, size_t maxCells, TablePreScan& st, int depth) {
    if (depth > 8) {
        cur.skipElement(endTag);
        return;
    }
    ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "tblGrid") {
            ooxml::forEachXmlChild(cur, "tblGrid", [&](const ooxml::XmlToken& gt, bool) {
                if (gt.name == "gridCol" && st.gridCols < kMaxDocxTableCols) ++st.gridCols;
                return false;
            });
            return true;
        }
        if (tok.name == "tr") {
            preScanRow(cur, maxCells, st);
            return true;
        }
        if (tok.name == "sdt") {
            unwrapSdtContent(cur, [&]() { preScanTableBody(cur, "sdtContent", maxCells, st, depth + 1); });
            return true;
        }
        return false;
    });
}

ooxml::DocBorderEdge selectCellEdge(const std::optional<ooxml::DocBorderEdge>& direct,
                                    const std::optional<ooxml::DocBorderEdge>& cond, bool isOuter,
                                    const std::optional<ooxml::DocBorderEdge>& outerDefault,
                                    const std::optional<ooxml::DocBorderEdge>& insideDefault) noexcept {
    if (direct) return *direct;
    if (cond) return *cond;
    if (isOuter && outerDefault) return *outerDefault;
    if (!isOuter && insideDefault) return *insideDefault;
    return {};
}

// 扁平化提取单元格内嵌套表格（深度 > 1）的段落内容并增加轻缩进
void flattenNestedTable(DocxParserCtx& ctx, ooxml::XmlCursor& cur, float extraIndentDip,
                        std::vector<ooxml::ParagraphBlock>& outCellParas, int nestDepth) {
    if (nestDepth > 8) { cur.skipElement("tbl"); return; }
    ooxml::XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == ooxml::XmlEventKind::EndTag && tok.name == "tbl") break;
        if (tok.kind != ooxml::XmlEventKind::StartTag) continue;
        if (tok.name == "p") ctx.parseParagraph(cur, nullptr, nullptr, extraIndentDip, false, nullptr, &outCellParas);
        else if (tok.name == "tbl") flattenNestedTable(ctx, cur, extraIndentDip + 12.f, outCellParas, nestDepth + 1);
        else if (tok.name == "tblPr" || tok.name == "tblGrid" || tok.name == "trPr" || tok.name == "tcPr") {
            cur.skipElement(tok.name);
        }
    }
}

bool dispatchCellBlockToken(DocxParserCtx& ctx, ooxml::XmlCursor& cur, const ooxml::XmlToken& tok, bool isEmpty,
                            const ParaPropsPatch* tableParaPatch, const RunPropsPatch* tableRunPatch,
                            std::vector<ooxml::ParagraphBlock>& outParas) {
    if (isEmpty) return false;
    if (tok.name == "p") { ctx.parseParagraph(cur, tableParaPatch, tableRunPatch, 0.f, false, nullptr, &outParas); return true; }
    if (tok.name == "tbl") { flattenNestedTable(ctx, cur, 12.f, outParas, 2); return true; }
    if (tok.name == "sdt") {
        unwrapSdtContent(cur, [&]() {
            ooxml::forEachXmlChild(cur, "sdtContent", [&](const ooxml::XmlToken& st, bool sEmpty) {
                return dispatchCellBlockToken(ctx, cur, st, sEmpty, tableParaPatch, tableRunPatch, outParas);
            });
        });
        return true;
    }
    return false;
}

void parseTableCell(DocxParserCtx& ctx, ooxml::XmlCursor& cur, const std::string& tblStyleId, uint16_t tblLook,
                    const ResolvedTableBase& tblBase, size_t rowIdx, size_t totalRows, size_t colCursor,
                    size_t totalCols, RawTableCell* outRc) {
    bool cellPrDone = false;
    ParaPropsPatch cellParaBase = tblBase.pPr;
    RunPropsPatch cellRunBase = tblBase.rPr;
    auto applyCond = [&]() {
        if (cellPrDone) return;
        ResolvedTableCellStyle cond;
        const size_t effRows = std::max<size_t>(totalRows, rowIdx + 1u);
        const size_t effCols = std::max<size_t>(totalCols, colCursor + outRc->cell.colSpan);
        ctx.styles.resolveTableCell(tblStyleId, tblLook, rowIdx, effRows, colCursor, effCols, &cond);
        cellParaBase.applyOver(cond.pPr);
        cellRunBase.applyOver(cond.rPr);
        cellPrDone = true;
    };

    ooxml::forEachXmlChild(cur, "tc", [&](const ooxml::XmlToken& ct, bool isEmpty) {
        if (isEmpty) return false;
        if (ct.name == "tcPr") {
            ooxml::forEachXmlChild(cur, "tcPr", [&](const ooxml::XmlToken& cpt, bool cEmpty) {
                if (cpt.name == "gridSpan") {
                    if (const int64_t gs = ooxml::getXmlAttrInt(cpt.rawAttrs, "val", 1); gs >= 1) {
                        outRc->cell.colSpan = static_cast<uint16_t>(std::min<int64_t>(gs, static_cast<int64_t>(kMaxDocxTableCols)));
                    }
                } else if (cpt.name == "tcW") {
                    std::string_view type;
                    ooxml::readXmlAttrRaw(cpt.rawAttrs, "type", &type);
                    if (type == "dxa" || type.empty()) {
                        if (const int64_t w = ooxml::getXmlAttrInt(cpt.rawAttrs, "w", 0); w > 0) {
                            outRc->preferredWidthDip = ooxml::twipToDip(w);
                        }
                    }
                } else if (cpt.name == "vMerge") {
                    std::string_view vm;
                    outRc->vMerge = (ooxml::readXmlAttrRaw(cpt.rawAttrs, "val", &vm) && vm == "restart")
                                        ? VMergeKind::Restart
                                        : VMergeKind::Continue;
                } else if (cpt.name == "shd") {
                    // <w:shd w:val="clear" w:fill="auto"/> 或 val="nil" 显式清空底纹，禁止被表级/条件样式回填
                    const uint32_t col = parseShadingColor(cpt.rawAttrs, ctx.theme);
                    outRc->directBg = col;
                    outRc->cell.explicitNoFill = (col == 0u);
                } else if (cpt.name == "vAlign") {
                    std::string_view va;
                    if (ooxml::readXmlAttrRaw(cpt.rawAttrs, "val", &va)) outRc->cell.vAlign = parseWordVAlign(va);
                } else if (cpt.name == "tcBorders" && !cEmpty) {
                    parseBordersContainer(cur, "tcBorders", ctx.theme, &outRc->directBorders);
                    auto markExplicit = [](std::optional<ooxml::DocBorderEdge>& e) {
                        if (e) e->isExplicit = true;
                    };
                    markExplicit(outRc->directBorders.top);
                    markExplicit(outRc->directBorders.bottom);
                    markExplicit(outRc->directBorders.left);
                    markExplicit(outRc->directBorders.right);
                    markExplicit(outRc->directBorders.insideH);
                    markExplicit(outRc->directBorders.insideV);
                    return true;
                } else if (cpt.name == "tcMar" && !cEmpty) {
                    parseCellMarginContainer(cur, "tcMar", &outRc->directMar);
                    return true;
                }
                return false;
            });
            return true;
        }
        applyCond();
        return dispatchCellBlockToken(ctx, cur, ct, isEmpty, &cellParaBase, &cellRunBase, outRc->cell.paragraphs);
    });
}

}  // namespace

void DocxParserCtx::parseTable(ooxml::XmlCursor& cur, std::vector<DocBlock>& outBlocks) {
    // 1. 预扫 <w:tbl> 获取精确总行数与总列数，确保末行/末列条件样式在解析单元格段落时即一步到位
    TablePreScan scan;
    scan.cellBudgetUsed = tableCellCount;
    {
        ooxml::XmlCursor scanCur = cur;
        preScanTableBody(scanCur, "tbl", opt.maxTableCells, scan, 0);
    }
    const size_t preCols = std::min(std::max(scan.gridCols, scan.maxRowCols), kMaxDocxTableCols);
    const size_t maxGridSlots = std::max<size_t>(opt.maxTableCells, 1024u) * 2u;
    const size_t preRows = (preCols > 0u) ? std::min(scan.rowCount, std::max<size_t>(1u, maxGridSlots / preCols))
                                          : scan.rowCount;

    std::string tblStyleId;
    uint16_t tblLook = 0u;  // ECMA-376 §17.4.55：未声明 tblLook 时所有条件标志默认为 0
    std::optional<ooxml::DocHAlign> directAlign;
    std::optional<uint32_t> directTblBg;
    BordersPatch directTblBorders;
    CellMarginPatch directTblMar;
    std::vector<float> gridCols;
    std::vector<RawTableRow> rawRows;
    ResolvedTableBase tblBase;
    bool baseResolved = false;
    auto ensureBase = [&]() {
        if (!baseResolved) { styles.resolveTableBase(tblStyleId, &tblBase); baseResolved = true; }
    };

    auto parseOneTr = [&]() {
        ensureBase();
        if (tableCellCount >= opt.maxTableCells) {
            cur.skipElement("tr");
            return;
        }
        RawTableRow row;
        size_t colCursor = 0u;
        auto parseOneTc = [&]() {
            RawTableCell rc;
            parseTableCell(*this, cur, tblStyleId, tblLook, tblBase, rawRows.size(), preRows, colCursor, preCols, &rc);
            colCursor += rc.cell.colSpan;
            ++tableCellCount;
            row.cells.push_back(std::move(rc));
        };
        ooxml::forEachXmlChild(cur, "tr", [&](const ooxml::XmlToken& rt, bool rEmpty) {
            if (rEmpty) return false;
            if (rt.name == "trPr") {
                ooxml::forEachXmlChild(cur, "trPr", [&](const ooxml::XmlToken& rpt, bool) {
                    if (rpt.name == "trHeight") {
                        if (const int64_t h = ooxml::getXmlAttrInt(rpt.rawAttrs, "val", 0); h > 0) {
                            row.minHeightDip = ooxml::twipToDip(h);
                        }
                    } else if (rpt.name == "tblHeader") {
                        row.isHeader = ooxml::getXmlAttrBool(rpt.rawAttrs, "val", true, true);
                    } else if (rpt.name == "gridBefore") {
                        if (const int64_t gb = ooxml::getXmlAttrInt(rpt.rawAttrs, "val", 0); gb > 0) {
                            row.gridBefore = static_cast<uint16_t>(std::min<int64_t>(gb, static_cast<int64_t>(kMaxDocxTableCols)));
                        }
                    }
                    return false;
                });
                colCursor += row.gridBefore;
                return true;
            }
            if (rt.name == "tc" && tableCellCount < opt.maxTableCells) { parseOneTc(); return true; }
            if (rt.name == "sdt" || rt.name == "ins") {
                ooxml::forEachXmlChild(cur, rt.name, [&](const ooxml::XmlToken& st, bool sEmpty) {
                    if (sEmpty) return false;
                    if (st.name == "tc" && tableCellCount < opt.maxTableCells) { parseOneTc(); return true; }
                    if (st.name == "sdtContent") {
                        ooxml::forEachXmlChild(cur, "sdtContent", [&](const ooxml::XmlToken& ct, bool cEmpty) {
                            if (!cEmpty && ct.name == "tc" && tableCellCount < opt.maxTableCells) {
                                parseOneTc();
                                return true;
                            }
                            return false;
                        });
                        return true;
                    }
                    return false;
                });
                return true;
            }
            return false;
        });
        if (row.cells.empty()) ++tableCellCount;
        rawRows.push_back(std::move(row));
    };

    auto parseTblBody = [&](auto&& self, std::string_view endTag, int depth) -> void {
        if (depth > 8) {
            cur.skipElement(endTag);
            return;
        }
        ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool isEmpty) {
            if (isEmpty) return false;
            if (tok.name == "tblPr") {
                ooxml::forEachXmlChild(cur, "tblPr", [&](const ooxml::XmlToken& pt, bool pEmpty) {
                    if (pt.name == "tblStyle") tblStyleId = ooxml::getXmlAttr(pt.rawAttrs, "val");
                    else if (pt.name == "tblLook") tblLook = parseTblLookAttrs(pt.rawAttrs);
                    else if (pt.name == "jc") {
                        std::string_view v;
                        if (ooxml::readXmlAttrRaw(pt.rawAttrs, "val", &v)) directAlign = parseWordHAlign(v);
                    } else if (pt.name == "shd") directTblBg = parseShadingColor(pt.rawAttrs, theme);
                    else if (pt.name == "tblBorders" && !pEmpty) { parseBordersContainer(cur, "tblBorders", theme, &directTblBorders); return true; }
                    else if (pt.name == "tblCellMar" && !pEmpty) { parseCellMarginContainer(cur, "tblCellMar", &directTblMar); return true; }
                    return false;
                });
                return true;
            }
            if (tok.name == "tblGrid") {
                ooxml::forEachXmlChild(cur, "tblGrid", [&](const ooxml::XmlToken& gt, bool) {
                    if (gt.name == "gridCol" && gridCols.size() < kMaxDocxTableCols) {
                        const int64_t w = ooxml::getXmlAttrInt(gt.rawAttrs, "w", 0);
                        gridCols.push_back(w > 0 ? ooxml::twipToDip(w) : 96.f);
                    }
                    return false;
                });
                return true;
            }
            if (tok.name == "tr") { parseOneTr(); return true; }
            if (tok.name == "sdt") {
                unwrapSdtContent(cur, [&]() { self(self, "sdtContent", depth + 1); });
                return true;
            }
            return false;
        });
    };
    parseTblBody(parseTblBody, "tbl", 0);

    if (rawRows.empty()) return;
    ensureBase();

    size_t numCols = gridCols.size();
    for (const auto& r : rawRows) {
        size_t rowCols = r.gridBefore;
        for (const auto& c : r.cells) rowCols += c.cell.colSpan;
        numCols = std::max(numCols, rowCols);
    }
    numCols = std::min(numCols, kMaxDocxTableCols);
    if (numCols == 0u) return;
    if (gridCols.size() > numCols) gridCols.resize(numCols);
    if (gridCols.size() < numCols) {
        // tblGrid 缺失或列数不足时，优先回退到 <w:tcW w:type="dxa"> 单元格声明宽度
        std::vector<float> tcColWidths(numCols, 0.f);
        for (const auto& r : rawRows) {
            size_t cPos = r.gridBefore;
            for (const auto& rc : r.cells) {
                if (cPos >= numCols) break;
                const size_t span = std::min<size_t>(rc.cell.colSpan, numCols - cPos);
                if (span == 1u && rc.preferredWidthDip > 0.f && tcColWidths[cPos] <= 0.f) {
                    tcColWidths[cPos] = rc.preferredWidthDip;
                }
                cPos += span;
            }
        }
        for (const auto& r : rawRows) {
            size_t cPos = r.gridBefore;
            for (const auto& rc : r.cells) {
                if (cPos >= numCols) break;
                const size_t span = std::min<size_t>(rc.cell.colSpan, numCols - cPos);
                if (span > 1u && rc.preferredWidthDip > 0.f) {
                    const float perCol = rc.preferredWidthDip / static_cast<float>(span);
                    for (size_t k = 0; k < span; ++k) {
                        if (tcColWidths[cPos + k] <= 0.f) tcColWidths[cPos + k] = perCol;
                    }
                }
                cPos += span;
            }
        }
        while (gridCols.size() < numCols) {
            const float fb = tcColWidths[gridCols.size()];
            gridCols.push_back(fb > 0.f ? fb : 96.f);
        }
    }

    const size_t numRows = std::min(rawRows.size(), std::max<size_t>(1u, maxGridSlots / numCols));

    ooxml::TableBlock tbl;
    tbl.colWidthsDip = std::move(gridCols);
    tbl.align = directAlign.value_or(tblBase.align);

    BordersPatch effTblBorders = tblBase.borders;
    effTblBorders.applyOver(directTblBorders);
    if (effTblBorders.top) tbl.tableBorders.top = *effTblBorders.top;
    if (effTblBorders.bottom) tbl.tableBorders.bottom = *effTblBorders.bottom;
    if (effTblBorders.left) tbl.tableBorders.left = *effTblBorders.left;
    if (effTblBorders.right) tbl.tableBorders.right = *effTblBorders.right;
    if (effTblBorders.insideH) tbl.insideH = *effTblBorders.insideH;
    if (effTblBorders.insideV) tbl.insideV = *effTblBorders.insideV;

    CellMarginPatch effTblMar = tblBase.cellMar;
    effTblMar.applyOver(directTblMar);
    const std::optional<uint32_t> effTblBg = directTblBg ? directTblBg : tblBase.shadingArgb;

    tbl.rows.resize(numRows);
    std::vector<size_t> ownerRow(numCols, SIZE_MAX), ownerCol(numCols, SIZE_MAX);

    for (size_t r = 0; r < numRows; ++r) {
        auto& dstRow = tbl.rows[r];
        dstRow.minHeightDip = rawRows[r].minHeightDip;
        dstRow.isHeader = rawRows[r].isHeader;
        dstRow.cells.resize(numCols);
        for (auto& c : dstRow.cells) c.mergedContinuation = true;

        // 跳过的前置 gridBefore 列清空 vMerge 归属，防止纵向合并跨越空列错误桥接
        const size_t startCol = std::min<size_t>(rawRows[r].gridBefore, numCols);
        for (size_t skip = 0; skip < startCol; ++skip) {
            ownerRow[skip] = SIZE_MAX;
            ownerCol[skip] = SIZE_MAX;
        }

        size_t cPos = startCol;
        for (auto& rc : rawRows[r].cells) {
            if (cPos >= numCols) break;
            const uint16_t span = static_cast<uint16_t>(std::min<size_t>(rc.cell.colSpan, numCols - cPos));
            if (rc.vMerge == VMergeKind::Continue && ownerRow[cPos] != SIZE_MAX) {
                const size_t orow = ownerRow[cPos], ocol = ownerCol[cPos];
                if (orow < r && ocol < numCols) {
                    const uint16_t need = static_cast<uint16_t>(std::min<size_t>(r - orow + 1u, 65535u));
                    if (tbl.rows[orow].cells[ocol].rowSpan < need) tbl.rows[orow].cells[ocol].rowSpan = need;
                    // 纵向合并续格位于底边时，将续格或表底边边框传递给起始单元格
                    ResolvedTableCellStyle contCond;
                    styles.resolveTableCell(tblStyleId, tblLook, r, numRows, cPos, numCols, &contCond);
                    BordersPatch contBp = effTblBorders;
                    contBp.applyOver(contCond.borders);
                    contBp.applyOver(rc.directBorders);
                    tbl.rows[orow].cells[ocol].border.bottom =
                        selectCellEdge(rc.directBorders.bottom, contCond.borders.bottom, r + 1u == numRows,
                                       contBp.bottom, contBp.insideH);
                }
                cPos += span;
                continue;
            }

            ResolvedTableCellStyle cond;
            styles.resolveTableCell(tblStyleId, tblLook, r, numRows, cPos, numCols, &cond);

            ooxml::TableCell cell = std::move(rc.cell);
            cell.colSpan = span;
            cell.rowSpan = 1u;
            cell.mergedContinuation = false;
            if (rc.directBg) cell.bgArgb = *rc.directBg;
            else if (!cell.explicitNoFill && cond.shadingArgb) cell.bgArgb = *cond.shadingArgb;
            else if (!cell.explicitNoFill && effTblBg) cell.bgArgb = *effTblBg;

            CellMarginPatch mar = effTblMar;
            mar.applyOver(cond.cellMar);
            mar.applyOver(rc.directMar);
            if (mar.top) cell.padTop = *mar.top;
            if (mar.bottom) cell.padBottom = *mar.bottom;
            if (mar.left) cell.padLeft = *mar.left;
            if (mar.right) cell.padRight = *mar.right;

            BordersPatch bp = effTblBorders;
            bp.applyOver(cond.borders);
            bp.applyOver(rc.directBorders);
            cell.border.top = selectCellEdge(rc.directBorders.top, cond.borders.top, r == 0u, bp.top, bp.insideH);
            cell.border.bottom = selectCellEdge(rc.directBorders.bottom, cond.borders.bottom, r + 1u == numRows, bp.bottom, bp.insideH);
            cell.border.left = selectCellEdge(rc.directBorders.left, cond.borders.left, cPos == 0u, bp.left, bp.insideV);
            cell.border.right = selectCellEdge(rc.directBorders.right, cond.borders.right, cPos + span >= numCols, bp.right, bp.insideV);

            dstRow.cells[cPos] = std::move(cell);
            for (size_t k = 0; k < span; ++k) {
                ownerRow[cPos + k] = (rc.vMerge == VMergeKind::Restart) ? r : SIZE_MAX;
                ownerCol[cPos + k] = (rc.vMerge == VMergeKind::Restart) ? cPos : SIZE_MAX;
            }
            cPos += span;
        }
        // 截断行剩余列清空 vMerge 归属，防止隔行误合并
        for (size_t rem = cPos; rem < numCols; ++rem) {
            ownerRow[rem] = SIZE_MAX;
            ownerCol[rem] = SIZE_MAX;
        }
    }
    outBlocks.push_back(DocBlock::makeTable(std::move(tbl)));
}

}  // namespace el::docx
