// PowerPoint 表格样式表 (ppt/tableStyles.xml) 与 <a:tbl> 解析实现。
#include "pptx_table.h"

#include "drawing_theme.h"
#include "ooxml_text_util.h"
#include "units.h"

#include <algorithm>
#include <cstdint>
#include <string>

namespace el::pptx {
namespace {

using namespace el::ooxml;

constexpr size_t kMaxPptTableCols = 256u;

const ThemePalette& safeTheme(const PptxParseContext& ctx) {
    static const ThemePalette kFallback{};
    return ctx.theme ? *ctx.theme : kFallback;
}

DocBorderEdge parsedStrokeToBorderEdge(const ParsedStroke& ps, bool isCellExplicit) noexcept {
    DocBorderEdge edge;
    if (ps.explicitNoFill) {
        edge.explicitNone = true;
        edge.isExplicit = isCellExplicit;
        return edge;
    }
    if (!ps.style.visible()) return edge;
    edge.widthDip = ps.style.widthDip;
    edge.colorArgb = ps.style.colorArgb;
    edge.isExplicit = isCellExplicit;
    if (ps.style.dash == StrokeDash::Dot) edge.style = DocBorderStyle::Dotted;
    else if (ps.style.dash == StrokeDash::Dash || ps.style.dash == StrokeDash::DashDot) edge.style = DocBorderStyle::Dashed;
    else if (ps.style.widthDip >= 2.25f) edge.style = DocBorderStyle::Thick;
    else if (ps.style.widthDip >= 1.25f) edge.style = DocBorderStyle::Medium;
    else edge.style = DocBorderStyle::Thin;
    return edge;
}

void parseBorderSlot(XmlCursor& cur, std::string_view tagName, bool isEmpty,
                     const PptxParseContext& ctx, DocBorderEdge* outEdge) {
    if (isEmpty) return;
    forEachXmlChild(cur, tagName, [&](const XmlToken& tok, bool empty) {
        if (tok.name == "ln") {
            ParsedStroke ps;
            parseStrokeNode(cur, tok.rawAttrs, empty, ctx, &ps);
            *outEdge = parsedStrokeToBorderEdge(ps, false);
            return true;
        }
        if (tok.name == "lnRef") {
            const int idx = static_cast<int>(getXmlAttrInt(tok.rawAttrs, "idx", 0));
            const uint32_t col = empty ? 0u : parseDrawingColorInContainer(cur, "lnRef", safeTheme(ctx), ctx.clrMap);
            if (idx > 0 && col != 0u) {
                *outEdge = DocBorderEdge{ DocBorderStyle::Thin, 1.f, col, 0.f, false, false };
            } else {
                *outEdge = DocBorderEdge{};
                outEdge->explicitNone = true;
            }
            return true;
        }
        return false;
    });
}

void parseTablePartStyle(XmlCursor& cur, std::string_view endTag, const PptxParseContext& ctx, PptxTablePartStyle* out) {
    const ThemePalette& theme = safeTheme(ctx);
    forEachXmlChild(cur, endTag, [&](const XmlToken& tok, bool empty) {
        if (tok.name == "tcTxStyle") {
            std::string_view bAttr;
            if (readXmlAttrRaw(tok.rawAttrs, "b", &bAttr)) out->bold = (bAttr == "on" || bAttr == "1" || bAttr == "true");
            if (!empty) {
                const uint32_t col = parseDrawingColorInContainer(cur, "tcTxStyle", theme, ctx.clrMap);
                if (col != 0u) out->fontColorArgb = col;
                return true;
            }
            return true;
        }
        if (tok.name == "tcStyle" && !empty) {
            forEachXmlChild(cur, "tcStyle", [&](const XmlToken& st, bool sEmpty) {
                if (st.name == "fill" && !sEmpty) {
                    forEachXmlChild(cur, "fill", [&](const XmlToken& ft, bool fEmpty) {
                        if (ft.name == "solidFill" && !fEmpty) {
                            const uint32_t col = parseDrawingColorInContainer(cur, "solidFill", theme, ctx.clrMap);
                            if (col != 0u) out->fillArgb = col;
                            return true;
                        }
                        return false;
                    });
                    return true;
                }
                if (st.name == "fillRef" && !sEmpty) {
                    const uint32_t col = parseDrawingColorInContainer(cur, "fillRef", theme, ctx.clrMap);
                    if (col != 0u) out->fillArgb = col;
                    return true;
                }
                if (st.name == "tcBdr" && !sEmpty) {
                    forEachXmlChild(cur, "tcBdr", [&](const XmlToken& bt, bool bEmpty) {
                        if (bt.name == "left") { parseBorderSlot(cur, "left", bEmpty, ctx, &out->border.left); return true; }
                        if (bt.name == "right") { parseBorderSlot(cur, "right", bEmpty, ctx, &out->border.right); return true; }
                        if (bt.name == "top") { parseBorderSlot(cur, "top", bEmpty, ctx, &out->border.top); return true; }
                        if (bt.name == "bottom") { parseBorderSlot(cur, "bottom", bEmpty, ctx, &out->border.bottom); return true; }
                        if (bt.name == "insideH") { parseBorderSlot(cur, "insideH", bEmpty, ctx, &out->insideH); return true; }
                        if (bt.name == "insideV") { parseBorderSlot(cur, "insideV", bEmpty, ctx, &out->insideV); return true; }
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
}

void overlayBorderEdge(const DocBorderEdge& src, DocBorderEdge* dst) noexcept {
    if (src.explicitNone) {
        *dst = DocBorderEdge{};
        dst->explicitNone = true;
    } else if (!src.empty()) {
        *dst = src;
    }
}

void overlayPartStyle(const PptxTablePartStyle& src, PptxTablePartStyle* dst) {
    if (src.fillArgb) dst->fillArgb = src.fillArgb;
    if (src.fontColorArgb) dst->fontColorArgb = src.fontColorArgb;
    if (src.bold) dst->bold = src.bold;
    overlayBorderEdge(src.border.top, &dst->border.top);
    overlayBorderEdge(src.border.bottom, &dst->border.bottom);
    overlayBorderEdge(src.border.left, &dst->border.left);
    overlayBorderEdge(src.border.right, &dst->border.right);
    overlayBorderEdge(src.insideH, &dst->insideH);
    overlayBorderEdge(src.insideV, &dst->insideV);
}

bool isVeryLightColor(uint32_t argb) noexcept {
    if ((argb & 0xFF000000u) == 0u) return false;
    const float r = static_cast<float>((argb >> 16) & 0xFFu);
    const float g = static_cast<float>((argb >> 8) & 0xFFu);
    const float b = static_cast<float>(argb & 0xFFu);
    return (0.299f * r + 0.587f * g + 0.114f * b) > 210.f;
}

}  // namespace

void parseTableStylesXml(std::string_view xml, const ThemePalette& theme,
                         const ColorAliasMap* clrMap, PptxTableStyleMap* out) {
    if (!out || xml.empty()) return;
    PptxParseContext ctx;
    ctx.theme = &theme;
    ctx.clrMap = clrMap;

    XmlCursor cur(xml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag || tok.name != "tblStyle") continue;
        const std::string id = toLowerAscii(getXmlAttr(tok.rawAttrs, "styleId"));
        PptxTableStyleDef def;
        forEachXmlChild(cur, "tblStyle", [&](const XmlToken& st, bool empty) {
            if (empty) return false;
            if (st.name == "wholeTbl") { parseTablePartStyle(cur, "wholeTbl", ctx, &def.wholeTbl); return true; }
            if (st.name == "firstRow") { parseTablePartStyle(cur, "firstRow", ctx, &def.firstRow); return true; }
            if (st.name == "lastRow") { parseTablePartStyle(cur, "lastRow", ctx, &def.lastRow); return true; }
            if (st.name == "band1H") { parseTablePartStyle(cur, "band1H", ctx, &def.band1H); return true; }
            if (st.name == "band2H") { parseTablePartStyle(cur, "band2H", ctx, &def.band2H); return true; }
            if (st.name == "band1V") { parseTablePartStyle(cur, "band1V", ctx, &def.band1V); return true; }
            if (st.name == "band2V") { parseTablePartStyle(cur, "band2V", ctx, &def.band2V); return true; }
            if (st.name == "firstCol") { parseTablePartStyle(cur, "firstCol", ctx, &def.firstCol); return true; }
            if (st.name == "lastCol") { parseTablePartStyle(cur, "lastCol", ctx, &def.lastCol); return true; }
            return false;
        });
        if (!id.empty()) (*out)[id] = std::move(def);
    }
}

void parseTableNode(XmlCursor& cur, const PptxParseContext& ctx, TableBlock* out) {
    const ThemePalette& theme = safeTheme(ctx);
    const size_t maxCells = ctx.opt ? ctx.opt->maxTableCells : 200'000u;

    bool firstRow = false;
    bool lastRow = false;
    bool firstCol = false;
    bool lastCol = false;
    bool bandRow = false;
    bool bandCol = false;
    std::string tableStyleId;
    bool anyCellBorder = false;

    forEachXmlChild(cur, "tbl", [&](const XmlToken& tok, bool empty) {
        if (tok.name == "tblPr") {
            firstRow = getXmlAttrBool(tok.rawAttrs, "firstRow", false);
            lastRow = getXmlAttrBool(tok.rawAttrs, "lastRow", false);
            firstCol = getXmlAttrBool(tok.rawAttrs, "firstCol", false);
            lastCol = getXmlAttrBool(tok.rawAttrs, "lastCol", false);
            bandRow = getXmlAttrBool(tok.rawAttrs, "bandRow", false);
            bandCol = getXmlAttrBool(tok.rawAttrs, "bandCol", false);
            if (!empty) {
                forEachXmlChild(cur, "tblPr", [&](const XmlToken& sub, bool sEmpty) {
                    if (sub.name == "tableStyleId" && !sEmpty) {
                        std::string rawId = cur.readElementText("tableStyleId", false);
                        size_t s0 = 0u, s1 = rawId.size();
                        while (s0 < s1 && static_cast<unsigned char>(rawId[s0]) <= ' ') ++s0;
                        while (s1 > s0 && static_cast<unsigned char>(rawId[s1 - 1u]) <= ' ') --s1;
                        tableStyleId = toLowerAscii(std::string_view(rawId).substr(s0, s1 - s0));
                        return true;
                    }
                    return false;
                });
            }
            return true;
        }
        if (tok.name == "tblGrid" && !empty) {
            forEachXmlChild(cur, "tblGrid", [&](const XmlToken& sub, bool /*sEmpty*/) {
                if (sub.name == "gridCol" && out->colWidthsDip.size() < kMaxPptTableCols) {
                    const float w = emuToDip(getXmlAttrInt(sub.rawAttrs, "w", 0));
                    if (w > 0.f) out->colWidthsDip.push_back(w);
                }
                return false;
            });
            return true;
        }
        if (tok.name == "tr") {
            if (ctx.tableCellCount && *ctx.tableCellCount >= maxCells) return false;
            TableRow row;
            row.minHeightDip = emuToDip(getXmlAttrInt(tok.rawAttrs, "h", 0));
            row.isHeader = (out->rows.empty() && firstRow);
            if (!empty) {
                forEachXmlChild(cur, "tr", [&](const XmlToken& sub, bool sEmpty) {
                    if (sub.name != "tc") return false;
                    if (row.cells.size() >= kMaxPptTableCols) return false;
                    if (ctx.tableCellCount && *ctx.tableCellCount >= maxCells) return false;
                    if (ctx.tableCellCount) ++(*ctx.tableCellCount);

                    TableCell cell;
                    const int64_t gs = std::clamp<int64_t>(getXmlAttrInt(sub.rawAttrs, "gridSpan", 1), 1, static_cast<int64_t>(kMaxPptTableCols));
                    const int64_t rs = std::clamp<int64_t>(getXmlAttrInt(sub.rawAttrs, "rowSpan", 1), 1, 256);
                    cell.colSpan = static_cast<uint16_t>(gs);
                    cell.rowSpan = static_cast<uint16_t>(rs);
                    cell.mergedContinuation = getXmlAttrBool(sub.rawAttrs, "hMerge", false) ||
                                              getXmlAttrBool(sub.rawAttrs, "vMerge", false);
                    if (!sEmpty) {
                        forEachXmlChild(cur, "tc", [&](const XmlToken& ct, bool cEmpty) {
                            if (ct.name == "txBody" && !cEmpty) {
                                SlideTextBody tb;
                                parseTextBody(cur, "txBody", ctx, "tbl", -1, nullptr, 0, false, false, &tb);
                                cell.paragraphs = std::move(tb.paragraphs);
                                return true;
                            }
                            if (ct.name == "tcPr") {
                                std::string_view rawA;
                                if (readXmlAttrRaw(ct.rawAttrs, "anchor", &rawA)) cell.vAlign = parseAnchorVAlign(rawA);
                                if (const auto v = tryGetXmlAttrInt(ct.rawAttrs, "marL"); v) cell.padLeft = emuToDip(*v);
                                if (const auto v = tryGetXmlAttrInt(ct.rawAttrs, "marR"); v) cell.padRight = emuToDip(*v);
                                if (const auto v = tryGetXmlAttrInt(ct.rawAttrs, "marT"); v) cell.padTop = emuToDip(*v);
                                if (const auto v = tryGetXmlAttrInt(ct.rawAttrs, "marB"); v) cell.padBottom = emuToDip(*v);
                                if (!cEmpty) {
                                    forEachXmlChild(cur, "tcPr", [&](const XmlToken& pt, bool pEmpty) {
                                        if (pt.name == "noFill") {
                                            cell.explicitNoFill = true;
                                            cell.bgArgb = 0u;
                                            return false;
                                        }
                                        if (pt.name == "solidFill" && !pEmpty) {
                                            const uint32_t col = parseDrawingColorInContainer(cur, "solidFill", theme, ctx.clrMap);
                                            if (col != 0u) {
                                                cell.bgArgb = col;
                                                cell.explicitNoFill = false;
                                            }
                                            return true;
                                        }
                                        if (pt.name == "lnL" || pt.name == "lnR" || pt.name == "lnT" || pt.name == "lnB") {
                                            ParsedStroke ps;
                                            parseStrokeNode(cur, pt.rawAttrs, pEmpty, ctx, &ps);
                                            const DocBorderEdge edge = parsedStrokeToBorderEdge(ps, true);
                                            if (!edge.empty()) anyCellBorder = true;
                                            if (pt.name == "lnL") cell.border.left = edge;
                                            else if (pt.name == "lnR") cell.border.right = edge;
                                            else if (pt.name == "lnT") cell.border.top = edge;
                                            else cell.border.bottom = edge;
                                            return true;
                                        }
                                        return false;
                                    });
                                }
                                return true;
                            }
                            return false;
                        });
                    }
                    row.cells.push_back(std::move(cell));
                    return true;
                });
            }
            if (row.cells.empty() && ctx.tableCellCount) ++(*ctx.tableCellCount);
            out->rows.push_back(std::move(row));
            return true;
        }
        return false;
    });

    // 缺失或过短的 <a:tblGrid> 按实际最大列数补齐均匀列宽，避免渲染列丢失或除零
    size_t maxCols = 0u;
    for (const auto& row : out->rows) maxCols = std::max(maxCols, row.cells.size());
    maxCols = std::min(maxCols, kMaxPptTableCols);
    if (out->colWidthsDip.size() < maxCols) {
        float fallbackW = 96.f;
        if (!out->colWidthsDip.empty()) {
            float sum = 0.f;
            for (float w : out->colWidthsDip) sum += w;
            fallbackW = sum / static_cast<float>(out->colWidthsDip.size());
        }
        out->colWidthsDip.resize(maxCols, fallbackW);
    }

    // 仅在真正遇到 <a:tbl> 时按当前 (theme, clrMap) 按需解析 tableStyles.xml
    const PptxTableStyleMap* tableStyles = ctx.tableStyles;
    if (!tableStyles && ctx.resolveTableStyles) {
        tableStyles = ctx.resolveTableStyles(ctx.tableStylesUserData, theme, ctx.clrMap);
    }
    const PptxTableStyleDef* styleDef = nullptr;
    if (tableStyles && !tableStyleId.empty()) {
        if (const auto it = tableStyles->find(tableStyleId); it != tableStyles->end()) {
            styleDef = &it->second;
        }
    }

    const size_t numRows = out->rows.size();
    const uint32_t defaultTx1 = resolveSchemeColor("tx1", theme, ctx.clrMap);
    for (size_t r = 0; r < numRows; ++r) {
        auto& row = out->rows[r];
        const size_t numCols = row.cells.size();
        for (size_t c = 0; c < numCols; ++c) {
            auto& cell = row.cells[c];
            if (cell.mergedContinuation) continue;
            PptxTablePartStyle eff;
            if (styleDef) {
                overlayPartStyle(styleDef->wholeTbl, &eff);
                if (bandRow && (!firstRow || r > 0u) && (!lastRow || r + 1u < numRows)) {
                    const size_t bandIdx = firstRow ? (r - 1u) : r;
                    overlayPartStyle((bandIdx % 2u == 0u) ? styleDef->band1H : styleDef->band2H, &eff);
                }
                if (bandCol && (!firstCol || c > 0u) && (!lastCol || c + cell.colSpan < numCols)) {
                    const size_t bandColIdx = firstCol ? (c - 1u) : c;
                    overlayPartStyle((bandColIdx % 2u == 0u) ? styleDef->band1V : styleDef->band2V, &eff);
                }
                if (firstCol && c == 0u) overlayPartStyle(styleDef->firstCol, &eff);
                if (lastCol && c + cell.colSpan >= numCols) overlayPartStyle(styleDef->lastCol, &eff);
                if (firstRow && r == 0u) overlayPartStyle(styleDef->firstRow, &eff);
                if (lastRow && r + 1u == numRows) overlayPartStyle(styleDef->lastRow, &eff);
            } else if (!tableStyleId.empty()) {
                // 内置 Office 样式未嵌入 tableStyles.xml 时，按主题 accent1 提供表头与柔和斑马纹
                if (firstRow && r == 0u) {
                    eff.fillArgb = theme.colors[4];
                    eff.fontColorArgb = 0xFFFFFFFFu;
                    eff.bold = true;
                } else if (bandRow) {
                    const size_t bandIdx = firstRow ? (r - 1u) : r;
                    if (bandIdx % 2u == 0u) eff.fillArgb = applyColorTint(theme.colors[4], 0.85);
                } else if (bandCol && (!firstCol || c > 0u)) {
                    const size_t bandColIdx = firstCol ? (c - 1u) : c;
                    if (bandColIdx % 2u == 0u) eff.fillArgb = applyColorTint(theme.colors[4], 0.85);
                }
            }

            // 单元格显式声明 <a:noFill/> 时禁止回填表样式底色
            if (!cell.explicitNoFill && cell.bgArgb == 0u && eff.fillArgb) cell.bgArgb = *eff.fillArgb;
            if (!cell.explicitNoFill && cell.bgArgb == 0u && firstRow && r == 0u) {
                bool hasLightText = false;
                for (const auto& p : cell.paragraphs) {
                    for (const auto& inl : p.inlines) {
                        if (isVeryLightColor(inl.style.colorArgb)) { hasLightText = true; break; }
                    }
                    if (hasLightText) break;
                }
                if (hasLightText) cell.bgArgb = theme.colors[4];
            }

            for (auto& p : cell.paragraphs) {
                if (!p.listMarker.empty()) {
                    if (eff.fontColorArgb && p.markerStyle.colorArgb == 0u) p.markerStyle.colorArgb = *eff.fontColorArgb;
                    if (p.markerStyle.colorArgb == 0u) p.markerStyle.colorArgb = defaultTx1;
                    if (eff.bold && !p.markerStyle.bold) p.markerStyle.bold = *eff.bold;
                }
                for (auto& inl : p.inlines) {
                    if (eff.fontColorArgb && inl.style.colorArgb == 0u) inl.style.colorArgb = *eff.fontColorArgb;
                    if (inl.style.colorArgb == 0u) inl.style.colorArgb = defaultTx1;
                    if (eff.bold && !inl.style.bold) inl.style.bold = *eff.bold;
                }
            }

            auto applyEffEdge = [&](DocBorderEdge& dst, const DocBorderEdge& src) {
                if (!dst.explicitNone && dst.empty() && !src.empty() && !src.explicitNone) {
                    dst = src;
                    anyCellBorder = true;
                }
            };
            applyEffEdge(cell.border.top, eff.border.top);
            applyEffEdge(cell.border.bottom, eff.border.bottom);
            applyEffEdge(cell.border.left, eff.border.left);
            applyEffEdge(cell.border.right, eff.border.right);
        }
    }

    if (styleDef) {
        if (out->tableBorders.empty()) out->tableBorders = styleDef->wholeTbl.border;
        if (out->insideH.empty() && !styleDef->wholeTbl.insideH.explicitNone) out->insideH = styleDef->wholeTbl.insideH;
        if (out->insideV.empty() && !styleDef->wholeTbl.insideV.explicitNone) out->insideV = styleDef->wholeTbl.insideV;
    }
    // 仅当 tableStyles.xml 中无该样式定义时才施加淡灰网格线兜底，绝不向已解析的无框表样式强加灰线
    if (styleDef == nullptr && !anyCellBorder && out->tableBorders.empty() && out->insideH.empty() && !tableStyleId.empty()) {
        DocBorderEdge defEdge{ DocBorderStyle::Thin, 0.75f, 0xFFCBD5E1u };
        out->tableBorders = { defEdge, defEdge, defEdge, defEdge };
        out->insideH = defEdge;
        out->insideV = defEdge;
    }
}

}  // namespace el::pptx
