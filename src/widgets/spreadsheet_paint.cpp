// SpreadsheetView 三遍高保真渲染管线：填充与网格 -> 平坦网格合并优先级边框 -> 文本/富文本/焦点框与表头滚动条。
#include "spreadsheet_internal.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

namespace el::ui::spreadsheet_detail {
namespace {

using spreadsheet::BorderEdge;
using spreadsheet::BorderStyle;
using spreadsheet::Cell;
using spreadsheet::CellStyle;
using spreadsheet::MergedRange;
using spreadsheet::Sheet;
using spreadsheet::Workbook;

constexpr int kWrapColChunkSize = 32;

inline float snapHalfPx(float v) noexcept {
    return std::floor(v) + 0.5f;
}

SurfacePalette buildPalette(const Workbook& wb, SpreadsheetSurfaceMode mode) {
    SurfacePalette p;
    p.dark = Theme::current().dark();
    p.paper = usePaperSurface(wb, mode);
    p.primary = Tok::color(Tk::kColorPrimary);
    p.freezeLine = p.primary.withAlpha(0.50f);
    p.selFill = p.primary.withAlpha(p.paper ? 0.14f : (p.dark ? 0.20f : 0.12f));
    p.headerBg = p.dark ? Color(0xFF1A1E2Bu) : Color(0xFFF3F5FAu);
    p.headerHotBg = p.primary.withAlpha(p.dark ? 0.24f : 0.15f);
    p.headerBorder = p.dark ? Color(0xFF2B3245u) : Color(0xFFD8DEE9u);
    p.headerText = Tok::color(Tk::kColorTextSecondary);

    if (p.paper) {
        p.canvasBg = Color(0xFFFFFFFFu);
        p.gridLine = Color(0xFFE2E6EDu);
        p.textDefault = Color(0xFF1F2329u);
        p.borderDefault = Color(0xFF22262Cu);
        p.frozenRowTint = Color(0u);
        p.stripeTint = Color(0u);
        p.barThumb = Color(0xFF1F2329u);  // 叠加滚动条基色（常规 0.14 透明细条，悬停/拖拽平滑加粗提亮）
    } else {
        p.canvasBg = Tok::color(Tk::kColorBgCard);
        p.gridLine = p.dark ? Color(0xFF282E3Eu) : Color(0xFFE4E7EFu);
        p.textDefault = Tok::color(Tk::kColorTextPrimary);
        p.borderDefault = Tok::color(Tk::kColorTextSecondary);
        p.frozenRowTint = p.dark ? Color(0xFF1D2231u) : Color(0xFFF6F8FCu);
        p.stripeTint = p.dark ? Color(0x08FFFFFFu) : Color(0x06000000u);
        p.barThumb = Tok::color(Tk::kColorTextPrimary);
    }
    return p;
}

void drawBorderEdge(Canvas& c, Point a, Point b, const BorderEdge& edge, Color defaultCol,
                    bool horizontal, float zoom) {
    if (edge.empty()) return;
    const Color col = (edge.argb != 0) ? Color(edge.argb) : defaultCol;
    const float scale = std::clamp(zoom, 0.7f, 1.5f);
    auto snapPt = [&](Point p) -> Point {
        return horizontal ? Point{ std::floor(p.x), snapHalfPx(p.y) }
                          : Point{ snapHalfPx(p.x), std::floor(p.y) };
    };
    switch (edge.style) {
        case BorderStyle::Hair: c.drawLine(snapPt(a), snapPt(b), col, 0.75f); break;
        case BorderStyle::Thin: c.drawLine(snapPt(a), snapPt(b), col, std::max(1.f, 1.f * scale)); break;
        case BorderStyle::Medium: c.drawLine(a, b, col, std::max(1.5f, 2.f * scale)); break;
        case BorderStyle::Thick: c.drawLine(a, b, col, std::max(2.f, 3.f * scale)); break;
        case BorderStyle::Dashed:
            c.drawLineDashed(snapPt(a), snapPt(b), col, std::max(1.f, scale), 4.f * scale, 2.f * scale);
            break;
        case BorderStyle::Dotted:
            c.drawLineDashed(snapPt(a), snapPt(b), col, std::max(1.f, scale), 1.5f * scale, 1.5f * scale);
            break;
        case BorderStyle::Double: {
            const float sep = std::max(1.f, 1.f * scale);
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
        default: break;
    }
}

inline void mergeEdgeSlot(BorderEdge& slot, const BorderEdge& e) noexcept {
    if (e.empty()) return;
    if (spreadsheet::borderPriority(e.style) >= spreadsheet::borderPriority(slot.style)) {
        slot = e;
    }
}

}  // namespace

void clampScroll(const Sheet& sh, SheetViewState& st, const Rect& box, float baseRhW, float baseChH) {
    const float zoom = std::clamp(st.zoom, 0.5f, 2.f);
    const float rhW = effectiveRowHeaderW(baseRhW, zoom);
    const float chH = effectiveColHeaderH(baseChH, zoom);
    const float viewW = std::max(1.f, (box.w - rhW) / zoom);
    const float viewH = std::max(1.f, (box.h - chH) / zoom);
    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenW = sh.colOffsets.empty() ? 0.f : sh.colOffsets[static_cast<size_t>(fCols)];
    const float frozenH = sh.rowOffsets.empty() ? 0.f : sh.rowOffsets[static_cast<size_t>(fRows)];
    const float maxX = std::max(0.f, sh.totalWidth() - frozenW - std::max(1.f, viewW - frozenW));
    const float maxY = std::max(0.f, sh.totalHeight() - frozenH - std::max(1.f, viewH - frozenH));
    st.scrollX = std::clamp(st.scrollX, 0.f, maxX);
    st.scrollY = std::clamp(st.scrollY, 0.f, maxY);
}

void ensureCellVisible(const Sheet& sh, SheetViewState& st, const Rect& box,
                       float baseRhW, float baseChH, int r, int c) {
    if (sh.rows <= 0 || sh.cols <= 0 || sh.rowOffsets.size() < 2 || sh.colOffsets.size() < 2) return;
    r = std::clamp(r, 0, sh.rows - 1);
    c = std::clamp(c, 0, sh.cols - 1);
    int rEnd = r;
    int cEnd = c;
    if (const auto* mg = sh.findMerge(r, c)) {
        r = std::clamp(mg->r0, 0, sh.rows - 1);
        c = std::clamp(mg->c0, 0, sh.cols - 1);
        rEnd = std::clamp(mg->r1, 0, sh.rows - 1);
        cEnd = std::clamp(mg->c1, 0, sh.cols - 1);
    }
    const float zoom = std::clamp(st.zoom, 0.5f, 2.f);
    const float rhW = effectiveRowHeaderW(baseRhW, zoom);
    const float chH = effectiveColHeaderH(baseChH, zoom);
    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenW = sh.colOffsets[static_cast<size_t>(fCols)];
    const float frozenH = sh.rowOffsets[static_cast<size_t>(fRows)];
    const float viewW = std::max(1.f, (box.w - rhW) / zoom - frozenW);
    const float viewH = std::max(1.f, (box.h - chH) / zoom - frozenH);

    if (c >= fCols) {
        const float x0 = sh.colOffsets[static_cast<size_t>(c)] - frozenW;
        const float x1 = sh.colOffsets[static_cast<size_t>(cEnd + 1)] - frozenW;
        if (x0 < st.scrollX) st.scrollX = x0;
        else if (x1 > st.scrollX + viewW) st.scrollX = std::min(x0, x1 - viewW);
    }
    if (r >= fRows) {
        const float y0 = sh.rowOffsets[static_cast<size_t>(r)] - frozenH;
        const float y1 = sh.rowOffsets[static_cast<size_t>(rEnd + 1)] - frozenH;
        if (y0 < st.scrollY) st.scrollY = y0;
        else if (y1 > st.scrollY + viewH) st.scrollY = std::min(y0, y1 - viewH);
    }
    clampScroll(sh, st, box, baseRhW, baseChH);
}

SheetScrollHosts syncSheetScrollbars(const Sheet& sh, SheetViewState& st, const Rect& box,
                                     float baseRhW, float baseChH) {
    SheetScrollHosts out;
    if (sh.rows <= 0 || sh.cols <= 0 || sh.rowOffsets.size() < 2 || sh.colOffsets.size() < 2) {
        st.vBar.resetGeometry();
        st.hBar.resetGeometry();
        return out;
    }
    const float zoom = std::clamp(st.zoom, 0.5f, 2.f);
    const float rhW = effectiveRowHeaderW(baseRhW, zoom);
    const float chH = effectiveColHeaderH(baseChH, zoom);
    const float dataX = box.x + rhW;
    const float dataY = box.y + chH;
    const float dataW = std::max(0.f, box.w - rhW);
    const float dataH = std::max(0.f, box.h - chH);
    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenW = sh.colOffsets[static_cast<size_t>(fCols)];
    const float frozenH = sh.rowOffsets[static_cast<size_t>(fRows)];
    const float frozenPxW = frozenW * zoom;
    const float frozenPxH = frozenH * zoom;

    const float scrollAreaW = std::max(1.f, (dataW - frozenPxW) / zoom);
    const float scrollAreaH = std::max(1.f, (dataH - frozenPxH) / zoom);
    const float bodyW = std::max(1.f, sh.totalWidth() - frozenW);
    const float bodyH = std::max(1.f, sh.totalHeight() - frozenH);
    out.maxScrollX = std::max(0.f, bodyW - scrollAreaW);
    out.maxScrollY = std::max(0.f, bodyH - scrollAreaH);

    // 滚动条宿主锚定于可滚动数据象限边缘（与 CodeEditor / CodeBlock 统一 4px 透明细条 -> 8px 悬停展开）
    out.vHost = Rect{ dataX + frozenPxW, dataY + frozenPxH,
                      std::max(0.f, dataW - frozenPxW), std::max(0.f, dataH - frozenPxH) };
    out.hHost = out.vHost;
    const bool willNeedH = (scrollAreaW > 24.f && bodyW > scrollAreaW + 1.f);
    st.vBar.computeVertical(out.vHost, 4.f, willNeedH ? detail::kCodeScrollHot : 4.f,
                            st.scrollY, bodyH, scrollAreaH, 26.f);
    const float hRightInset = st.vBar.active() ? detail::kCodeScrollHot : 4.f;
    st.hBar.computeHorizontal(out.hHost, 4.f, hRightInset, st.vBar.active(),
                              st.scrollX, bodyW, scrollAreaW, 28.f);
    return out;
}

int findFirstVisibleRow(const Sheet& sh) {
    for (int r = 0; r < sh.rows; ++r) {
        if (!sh.isRowHidden(r)) return r;
    }
    return 0;
}

int findFirstVisibleCol(const Sheet& sh) {
    for (int c = 0; c < sh.cols; ++c) {
        if (!sh.isColHidden(c)) return c;
    }
    return 0;
}

int stepVisibleRow(const Sheet& sh, int from, int delta) {
    if (sh.rows <= 0) return 0;
    const int dir = (delta >= 0) ? 1 : -1;
    int r = std::clamp(from + delta, 0, sh.rows - 1);
    while (r >= 0 && r < sh.rows && sh.isRowHidden(r)) r += dir;
    if (r >= 0 && r < sh.rows) return r;
    r = (dir > 0) ? (sh.rows - 1) : 0;
    while (r >= 0 && r < sh.rows && sh.isRowHidden(r)) r -= dir;
    return (r >= 0 && r < sh.rows) ? r : std::clamp(from, 0, sh.rows - 1);
}

int stepVisibleCol(const Sheet& sh, int from, int delta) {
    if (sh.cols <= 0) return 0;
    const int dir = (delta >= 0) ? 1 : -1;
    int c = std::clamp(from + delta, 0, sh.cols - 1);
    while (c >= 0 && c < sh.cols && sh.isColHidden(c)) c += dir;
    if (c >= 0 && c < sh.cols) return c;
    c = (dir > 0) ? (sh.cols - 1) : 0;
    while (c >= 0 && c < sh.cols && sh.isColHidden(c)) c -= dir;
    return (c >= 0 && c < sh.cols) ? c : std::clamp(from, 0, sh.cols - 1);
}

void invalidateAutoWrapHeights(Sheet& sh, SheetViewState& st) {
    const uint64_t prefix = static_cast<uint64_t>(st.sheetIndex & 0xFFFFu) << 48;
    for (auto it = st.measuredWrapChunks.begin(); it != st.measuredWrapChunks.end();) {
        if ((*it & 0xFFFF000000000000ull) == prefix) {
            const int r = static_cast<int>((*it >> 20) & 0x0FFFFFFFull);
            if (!sh.customRowHeights.contains(r) && !sh.isRowHidden(r)) {
                sh.setRowHeight(r, -1.f, false);
            }
            it = st.measuredWrapChunks.erase(it);
        } else {
            ++it;
        }
    }
}

void drawSheetCanvas(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SheetVisual*>(raw);
    const Rect box = v.bounds;
    if (box.empty() || !v.wb || !v.st) return;
    v.st->lastViewport = box;

    const SurfacePalette pal = buildPalette(*v.wb, v.surfaceMode);
    c.fillRect(box, pal.canvasBg);
    if (v.wb->sheets.empty() || v.st->sheetIndex >= v.wb->sheets.size()) return;

    Sheet& sh = v.wb->sheets[v.st->sheetIndex];
    sh.ensureMetrics();
    if (sh.rows <= 0 || sh.cols <= 0) return;

    const float zoom = std::clamp(v.st->zoom, 0.5f, 2.f);
    const float rhW = effectiveRowHeaderW(v.rowHeaderW, zoom);
    const float chH = effectiveColHeaderH(v.colHeaderH, zoom);
    clampScroll(sh, *v.st, box, v.rowHeaderW, v.colHeaderH);

    const float dataX = box.x + rhW;
    const float dataY = box.y + chH;
    const float dataW = std::max(0.f, box.w - rhW);
    const float dataH = std::max(0.f, box.h - chH);

    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    float frozenW = sh.colOffsets[static_cast<size_t>(fCols)];
    float frozenH = sh.rowOffsets[static_cast<size_t>(fRows)];

    FontSpec baseFont = Tok::font(Tk::kFontBase);
    baseFont.size = Tok::number(Tk::kFontSizeXs);
    FontSpec headerFont = baseFont;
    headerFont.size = std::clamp(baseFont.size * std::min(zoom, 1.15f), 10.f, 14.f);
    headerFont.weight = 600;

    auto calcVisibleRange = [&]() {
        const float sx = v.st->scrollX;
        const float sy = v.st->scrollY;
        const int r0 = std::max(fRows, sh.rowAtY(frozenH + sy));
        int r1 = sh.rowAtY(frozenH + sy + dataH / zoom);
        r1 = (r1 < 0) ? sh.rows : std::min(sh.rows, r1 + 2);
        const int c0 = std::max(fCols, sh.colAtX(frozenW + sx));
        int c1 = sh.colAtX(frozenW + sx + dataW / zoom);
        c1 = (c1 < 0) ? sh.cols : std::min(sh.cols, c1 + 2);
        return std::tuple<int, int, int, int>{ r0, r1, c0, c1 };
    };

    auto [visR0, visR1, visC0, visC1] = calcVisibleRange();

    // 惰性测量当前视口内自动换行未锁高行（按 32 列分块缓存，水平滚动进入新列区时自动增量补测）
    bool anyAutoHeightUpdated = false;
    auto measureWrapChunks = [&](int rStart, int rEnd, int cLimitStart, int cLimitEnd) {
        if (rStart >= rEnd || cLimitStart >= cLimitEnd) return;
        const int chunk0 = cLimitStart / kWrapColChunkSize;
        const int chunk1 = (cLimitEnd - 1) / kWrapColChunkSize;
        for (int r = rStart; r < rEnd; ++r) {
            if (sh.isRowHidden(r) || sh.customRowHeights.contains(r)) continue;
            float neededH = sh.rowHeight(r);
            const float origH = neededH;
            for (int ch = chunk0; ch <= chunk1; ++ch) {
                const uint64_t key = makeWrapChunkKey(v.st->sheetIndex, r, ch);
                if (!v.st->measuredWrapChunks.insert(key).second) continue;
                const int cs = ch * kWrapColChunkSize;
                const int ce = std::min(sh.cols, cs + kWrapColChunkSize);
                for (int col = cs; col < ce; ++col) {
                    if (sh.isColHidden(col)) continue;
                    const Cell* cell = sh.findCell(r, col);
                    if (!cell || cell->text.empty()) continue;
                    const CellStyle& st = v.wb->styles.get(sh.resolveStyleId(r, col, cell));
                    if (!st.wrapText && cell->text.find(L'\n') == std::wstring::npos) continue;
                    if (const auto* mg = sh.findMerge(r, col); mg && mg->r1 > mg->r0) continue;

                    float colW = sh.colWidth(col);
                    if (const auto* mg = sh.findMerge(r, col)) {
                        colW = sh.colOffsets[static_cast<size_t>(std::min(sh.cols, mg->c1 + 1))] -
                               sh.colOffsets[static_cast<size_t>(mg->c0)];
                    }
                    const Align hAl = resolveHAlign(st, *cell);
                    const float indentW = (hAl == Align::Center) ? 0.f : static_cast<float>(st.indent) * 8.f;
                    const float availW = std::max(12.f, colW - 12.f - indentW);
                    const float h = measureCellWrapHeight(sh, r, col, *cell, st, baseFont, availW);
                    if (h > neededH) neededH = h;
                }
            }
            if (neededH > origH + 1.f) {
                sh.setRowHeight(r, neededH, false);
                anyAutoHeightUpdated = true;
            }
        }
    };
    measureWrapChunks(0, fRows, 0, fCols);
    measureWrapChunks(0, fRows, visC0, visC1);
    measureWrapChunks(visR0, visR1, 0, fCols);
    measureWrapChunks(visR0, visR1, visC0, visC1);

    if (anyAutoHeightUpdated) {
        sh.ensureMetrics();
        frozenH = sh.rowOffsets[static_cast<size_t>(fRows)];
        clampScroll(sh, *v.st, box, v.rowHeaderW, v.colHeaderH);
        std::tie(visR0, visR1, visC0, visC1) = calcVisibleRange();
    }

    const float sx = v.st->scrollX;
    const float sy = v.st->scrollY;

    const int activeRow = v.st->hasHeaderFullSelection() ? v.st->anchorRow : v.st->focusRow;
    const int activeCol = v.st->hasHeaderFullSelection() ? v.st->anchorCol : v.st->focusCol;
    int focusAnchorR = std::clamp(activeRow, 0, sh.rows - 1);
    int focusAnchorC = std::clamp(activeCol, 0, sh.cols - 1);
    if (const auto* fmg = sh.findMerge(focusAnchorR, focusAnchorC)) {
        focusAnchorR = fmg->r0;
        focusAnchorC = fmg->c0;
    }

    SelectionBox sel{
        std::min(v.st->anchorRow, v.st->focusRow),
        std::max(v.st->anchorRow, v.st->focusRow),
        std::min(v.st->anchorCol, v.st->focusCol),
        std::max(v.st->anchorCol, v.st->focusCol),
    };
    if (const auto* amg = sh.findMerge(v.st->anchorRow, v.st->anchorCol)) {
        sel.r0 = std::min(sel.r0, amg->r0); sel.r1 = std::max(sel.r1, amg->r1);
        sel.c0 = std::min(sel.c0, amg->c0); sel.c1 = std::max(sel.c1, amg->c1);
    }
    if (const auto* fmg = sh.findMerge(v.st->focusRow, v.st->focusCol)) {
        sel.r0 = std::min(sel.r0, fmg->r0); sel.r1 = std::max(sel.r1, fmg->r1);
        sel.c0 = std::min(sel.c0, fmg->c0); sel.c1 = std::max(sel.c1, fmg->c1);
    }

    const bool drawDefaultGrid = v.showGridLines && sh.showGridLines;

    auto drawRegion = [&](int rStart, int rEnd, int cStart, int cEnd, float offX, float offY, const Rect& clipRect) {
        if (rStart >= rEnd || cStart >= cEnd || clipRect.empty()) return;
        c.pushClip(clipRect);

        const int rSpan = rEnd - rStart;
        const int cSpan = cEnd - cStart;
        auto& items = v.st->scratchItems;
        auto& hGrid = v.st->scratchHGrid;
        auto& vGrid = v.st->scratchVGrid;
        auto& visitedMerges = v.st->scratchVisitedMerges;
        items.clear();
        hGrid.assign(static_cast<size_t>(rSpan + 1) * static_cast<size_t>(cSpan), BorderEdge{});
        vGrid.assign(static_cast<size_t>(cSpan + 1) * static_cast<size_t>(rSpan), BorderEdge{});
        visitedMerges.clear();

        auto putHEdge = [&](int br, int bc, const BorderEdge& e) {
            if (br < rStart || br > rEnd || bc < cStart || bc >= cEnd) return;
            mergeEdgeSlot(hGrid[static_cast<size_t>(br - rStart) * static_cast<size_t>(cSpan) +
                                static_cast<size_t>(bc - cStart)], e);
        };
        auto putVEdge = [&](int bc, int br, const BorderEdge& e) {
            if (bc < cStart || bc > cEnd || br < rStart || br >= rEnd) return;
            mergeEdgeSlot(vGrid[static_cast<size_t>(bc - cStart) * static_cast<size_t>(rSpan) +
                                static_cast<size_t>(br - rStart)], e);
        };

        // Pass 1：收集可见单元格、绘制背景填充、选区高亮与默认像素对齐网格线
        for (int r = rStart; r < rEnd; ++r) {
            const float h = sh.rowHeight(r) * zoom;
            if (h <= 0.f) continue;
            const float y = dataY + (sh.rowOffsets[static_cast<size_t>(r)] - offY) * zoom;
            if (y + h < clipRect.y || y > clipRect.bottom()) continue;

            const auto rit = sh.rowStyles.empty() ? sh.rowStyles.end() : sh.rowStyles.find(r);
            const uint32_t rowSid = (rit != sh.rowStyles.end()) ? rit->second : 0u;

            for (int col = cStart; col < cEnd; ++col) {
                const float w = sh.colWidth(col) * zoom;
                if (w <= 0.f) continue;
                const float x = dataX + (sh.colOffsets[static_cast<size_t>(col)] - offX) * zoom;
                if (x + w < clipRect.x || x > clipRect.right()) continue;

                const MergedRange* mg = sh.findMerge(r, col);
                int anchorR = r;
                int anchorC = col;
                if (mg) {
                    if (!visitedMerges.insert(mg).second) continue;
                    anchorR = mg->r0;
                    anchorC = mg->c0;
                }

                Rect cellRect{ x, y, w, h };
                if (mg) {
                    cellRect.x = dataX + (sh.colOffsets[static_cast<size_t>(mg->c0)] - offX) * zoom;
                    cellRect.y = dataY + (sh.rowOffsets[static_cast<size_t>(mg->r0)] - offY) * zoom;
                    cellRect.w = (sh.colOffsets[static_cast<size_t>(std::min(sh.cols, mg->c1 + 1))] -
                                  sh.colOffsets[static_cast<size_t>(mg->c0)]) * zoom;
                    cellRect.h = (sh.rowOffsets[static_cast<size_t>(std::min(sh.rows, mg->r1 + 1))] -
                                  sh.rowOffsets[static_cast<size_t>(mg->r0)]) * zoom;
                }

                const Cell* cell = sh.findCell(anchorR, anchorC);
                uint32_t sid = (cell && cell->styleId != 0) ? cell->styleId : 0u;
                if (sid == 0u) {
                    if (anchorR != r) {
                        sid = sh.resolveStyleId(anchorR, anchorC, cell);
                    } else {
                        sid = rowSid;
                        if (sid == 0u && !sh.colStyles.empty()) {
                            if (auto cit = sh.colStyles.find(anchorC); cit != sh.colStyles.end()) sid = cit->second;
                        }
                        if (sid == 0u) sid = sh.defaultStyleId;
                    }
                }
                const CellStyle& st = v.wb->styles.get(sid);

                if (st.bgArgb != 0) {
                    c.fillRect(cellRect, Color(st.bgArgb));
                } else if (!pal.paper) {
                    if (anchorR < fRows && pal.frozenRowTint.a() > 0) c.fillRect(cellRect, pal.frozenRowTint);
                    else if ((anchorR & 1) == 1 && pal.stripeTint.a() > 0) c.fillRect(cellRect, pal.stripeTint);
                }

                const bool inSel = mg ? !(mg->r1 < sel.r0 || mg->r0 > sel.r1 || mg->c1 < sel.c0 || mg->c0 > sel.c1)
                                      : sel.contains(r, col);
                if (inSel) c.fillRect(cellRect, pal.selFill);

                if (drawDefaultGrid && st.bgArgb == 0) {
                    const float gy = snapHalfPx(cellRect.bottom());
                    const float gx = snapHalfPx(cellRect.right());
                    c.drawLine(Point{ std::floor(cellRect.x), gy }, Point{ std::floor(cellRect.right()), gy },
                               pal.gridLine, 1.f);
                    c.drawLine(Point{ gx, std::floor(cellRect.y) }, Point{ gx, std::floor(cellRect.bottom()) },
                               pal.gridLine, 1.f);
                }

                if (!st.border.empty()) {
                    const int mr0 = mg ? mg->r0 : anchorR;
                    const int mr1 = mg ? mg->r1 : anchorR;
                    const int mc0 = mg ? mg->c0 : anchorC;
                    const int mc1 = mg ? mg->c1 : anchorC;
                    const int cLo = std::max(mc0, cStart);
                    const int cHi = std::min(mc1, cEnd - 1);
                    const int rLo = std::max(mr0, rStart);
                    const int rHi = std::min(mr1, rEnd - 1);
                    if (!st.border.top.empty()) {
                        for (int bc = cLo; bc <= cHi; ++bc) putHEdge(mr0, bc, st.border.top);
                    }
                    if (!st.border.bottom.empty()) {
                        for (int bc = cLo; bc <= cHi; ++bc) putHEdge(mr1 + 1, bc, st.border.bottom);
                    }
                    if (!st.border.left.empty()) {
                        for (int br = rLo; br <= rHi; ++br) putVEdge(mc0, br, st.border.left);
                    }
                    if (!st.border.right.empty()) {
                        for (int br = rLo; br <= rHi; ++br) putVEdge(mc1 + 1, br, st.border.right);
                    }
                }

                items.push_back(VisibleCellItem{ anchorR, anchorC, mg, cell, sid, cellRect });
            }
        }

        // Pass 2：共线同样式边框段合并后批量绘制（大幅减少 D2D 线段提交次数）
        for (int ri = 0; ri <= rSpan; ++ri) {
            const int br = rStart + ri;
            if (br < 0 || br > sh.rows) continue;
            const BorderEdge* rowEdges = hGrid.data() + static_cast<size_t>(ri) * static_cast<size_t>(cSpan);
            for (int ci = 0; ci < cSpan;) {
                const BorderEdge e = rowEdges[ci];
                if (e.empty()) {
                    ++ci;
                    continue;
                }
                int cj = ci + 1;
                while (cj < cSpan && rowEdges[cj].style == e.style && rowEdges[cj].argb == e.argb) ++cj;
                float y = dataY + (sh.rowOffsets[static_cast<size_t>(br)] - offY) * zoom;
                if (br == 0 && (e.style == BorderStyle::Thick || e.style == BorderStyle::Double)) y += 1.f;
                const float x0 = dataX + (sh.colOffsets[static_cast<size_t>(cStart + ci)] - offX) * zoom;
                const float x1 = dataX + (sh.colOffsets[static_cast<size_t>(cStart + cj)] - offX) * zoom;
                drawBorderEdge(c, Point{ x0, y }, Point{ x1, y }, e, pal.borderDefault, true, zoom);
                ci = cj;
            }
        }
        for (int ci = 0; ci <= cSpan; ++ci) {
            const int bc = cStart + ci;
            if (bc < 0 || bc > sh.cols) continue;
            const BorderEdge* colEdges = vGrid.data() + static_cast<size_t>(ci) * static_cast<size_t>(rSpan);
            for (int ri = 0; ri < rSpan;) {
                const BorderEdge e = colEdges[ri];
                if (e.empty()) {
                    ++ri;
                    continue;
                }
                int rj = ri + 1;
                while (rj < rSpan && colEdges[rj].style == e.style && colEdges[rj].argb == e.argb) ++rj;
                float x = dataX + (sh.colOffsets[static_cast<size_t>(bc)] - offX) * zoom;
                if (bc == 0 && (e.style == BorderStyle::Thick || e.style == BorderStyle::Double)) x += 1.f;
                const float y0 = dataY + (sh.rowOffsets[static_cast<size_t>(rStart + ri)] - offY) * zoom;
                const float y1 = dataY + (sh.rowOffsets[static_cast<size_t>(rStart + rj)] - offY) * zoom;
                drawBorderEdge(c, Point{ x, y0 }, Point{ x, y1 }, e, pal.borderDefault, false, zoom);
                ri = rj;
            }
        }

        // Pass 3a：绘制视口外左侧长文本向当前视口溢出的后半截
        if (cStart > fCols) {
            const int lookbackMin = std::max(fCols, cStart - 6);
            for (int r = rStart; r < rEnd; ++r) {
                if (sh.isRowHidden(r)) continue;
                for (int lc = cStart - 1; lc >= lookbackMin; --lc) {
                    if (sh.isColHidden(lc) || sh.findMerge(r, lc) != nullptr) break;
                    const Cell* lcCell = sh.findCell(r, lc);
                    if (!lcCell || lcCell->text.empty()) continue;
                    const CellStyle& lcSt = v.wb->styles.get(sh.resolveStyleId(r, lc, lcCell));
                    if (!lcCell->isNumeric() && !lcSt.wrapText && lcSt.textRotation == 0 &&
                        resolveHAlign(lcSt, *lcCell) == Align::Start && lcSt.border.right.empty()) {
                        const Rect lcRect{
                            dataX + (sh.colOffsets[static_cast<size_t>(lc)] - offX) * zoom,
                            dataY + (sh.rowOffsets[static_cast<size_t>(r)] - offY) * zoom,
                            sh.colWidth(lc) * zoom,
                            sh.rowHeight(r) * zoom,
                        };
                        drawPlainCellText(c, *v.wb, sh, r, lc, nullptr, *lcCell, lcSt, baseFont, lcRect, clipRect,
                                          lc, cEnd, fRows, dataX, offX, pal, sel, drawDefaultGrid, zoom);
                    }
                    break;
                }
            }
        }

        // Pass 3b：绘制可见单元格文本/富文本；焦点框延迟至循环结束后置顶绘制，避免被向左溢出文本覆盖
        Rect focusRect{};
        bool hasFocusRect = false;
        for (const auto& item : items) {
            if (item.cell && !item.cell->text.empty()) {
                const CellStyle& st = v.wb->styles.get(item.styleId);
                if (const auto* runs = sh.findRichText(item.anchorR, item.anchorC); runs && !runs->empty()) {
                    const Align hAl = resolveHAlign(st, *item.cell);
                    const Rect inner = makeTextInnerRect(item.rect, hAl, st.indent, zoom);
                    if (!inner.empty()) {
                        c.pushClip(item.rect.intersect(clipRect));
                        drawRichCellText(c, *runs, st, *item.cell, baseFont, inner, pal.textDefault, zoom);
                        c.popClip();
                    }
                } else {
                    drawPlainCellText(c, *v.wb, sh, item.anchorR, item.anchorC, item.mg, *item.cell, st,
                                      baseFont, item.rect, clipRect, cStart, cEnd, fRows, dataX, offX, pal, sel,
                                      drawDefaultGrid, zoom);
                }
            }
            if (item.anchorR == focusAnchorR && item.anchorC == focusAnchorC) {
                focusRect = item.rect;
                hasFocusRect = true;
            }
        }
        if (hasFocusRect) {
            c.strokeRoundRect(Rect{ focusRect.x + 1.f, focusRect.y + 1.f,
                                    std::max(0.f, focusRect.w - 2.f),
                                    std::max(0.f, focusRect.h - 2.f) },
                              1.f, pal.primary, 2.f);
        }

        c.popClip();
    };

    const float frozenPxW = frozenW * zoom;
    const float frozenPxH = frozenH * zoom;

    drawRegion(visR0, visR1, visC0, visC1, sx, sy,
               Rect{ dataX + frozenPxW, dataY + frozenPxH,
                     std::max(0.f, dataW - frozenPxW), std::max(0.f, dataH - frozenPxH) });
    drawRegion(0, fRows, visC0, visC1, sx, 0.f,
               Rect{ dataX + frozenPxW, dataY,
                     std::max(0.f, dataW - frozenPxW), std::min(dataH, frozenPxH) });
    drawRegion(visR0, visR1, 0, fCols, 0.f, sy,
               Rect{ dataX, dataY + frozenPxH,
                     std::min(dataW, frozenPxW), std::max(0.f, dataH - frozenPxH) });
    drawRegion(0, fRows, 0, fCols, 0.f, 0.f,
               Rect{ dataX, dataY,
                     std::min(dataW, frozenPxW), std::min(dataH, frozenPxH) });

    // 冻结分割线（仅位于数据区内，不穿透行列标题栏）
    if (fRows > 0 && frozenPxH < dataH) {
        const float fy = snapHalfPx(dataY + frozenPxH);
        c.drawLine(Point{ dataX, fy }, Point{ box.right(), fy }, pal.freezeLine, 1.5f);
    }
    if (fCols > 0 && frozenPxW < dataW) {
        const float fx = snapHalfPx(dataX + frozenPxW);
        c.drawLine(Point{ fx, dataY }, Point{ fx, box.bottom() }, pal.freezeLine, 1.5f);
    }

    // 列标题条 (A, B, C...)
    c.fillRect(Rect{ dataX, box.y, dataW, chH }, pal.headerBg);
    auto drawColHeaders = [&](int c0, int c1, float offX, const Rect& clipR) {
        if (c0 >= c1 || clipR.empty()) return;
        c.pushClip(clipR);
        for (int col = c0; col < c1; ++col) {
            const float w = sh.colWidth(col) * zoom;
            if (w <= 0.f) continue;
            const float x = dataX + (sh.colOffsets[static_cast<size_t>(col)] - offX) * zoom;
            const Rect hr{ x, box.y, w, chH };
            const bool active = (col >= sel.c0 && col <= sel.c1);
            if (active) c.fillRect(hr, pal.headerHotBg);
            const float lx = snapHalfPx(hr.right());
            c.drawLine(Point{ lx, hr.y }, Point{ lx, hr.bottom() }, pal.headerBorder, 1.f);
            paintText(c, Sheet::colLabel(col), headerFont, hr,
                      active ? pal.primary : pal.headerText, Align::Center, false, true);
        }
        c.popClip();
    };
    drawColHeaders(visC0, visC1, sx, Rect{ dataX + frozenPxW, box.y, std::max(0.f, dataW - frozenPxW), chH });
    drawColHeaders(0, fCols, 0.f, Rect{ dataX, box.y, std::min(dataW, frozenPxW), chH });

    // 行号列 (1, 2, 3...)
    c.fillRect(Rect{ box.x, dataY, rhW, dataH }, pal.headerBg);
    auto drawRowHeaders = [&](int r0, int r1, float offY, const Rect& clipR) {
        if (r0 >= r1 || clipR.empty()) return;
        c.pushClip(clipR);
        for (int r = r0; r < r1; ++r) {
            const float h = sh.rowHeight(r) * zoom;
            if (h <= 0.f) continue;
            const float y = dataY + (sh.rowOffsets[static_cast<size_t>(r)] - offY) * zoom;
            const Rect hr{ box.x, y, rhW, h };
            const bool active = (r >= sel.r0 && r <= sel.r1);
            if (active) c.fillRect(hr, pal.headerHotBg);
            const float ly = snapHalfPx(hr.bottom());
            c.drawLine(Point{ hr.x, ly }, Point{ hr.right(), ly }, pal.headerBorder, 1.f);
            paintText(c, std::to_wstring(r + 1), headerFont, hr,
                      active ? pal.primary : pal.headerText, Align::Center, false, true);
        }
        c.popClip();
    };
    drawRowHeaders(visR0, visR1, sy, Rect{ box.x, dataY + frozenPxH, rhW, std::max(0.f, dataH - frozenPxH) });
    drawRowHeaders(0, fRows, 0.f, Rect{ box.x, dataY, rhW, std::min(dataH, frozenPxH) });

    // 左上全选角标与表头边界线
    c.fillRect(Rect{ box.x, box.y, rhW, chH }, pal.headerBg);
    const float hy = snapHalfPx(dataY);
    const float hx = snapHalfPx(dataX);
    c.drawLine(Point{ box.x, hy }, Point{ box.right(), hy }, pal.headerBorder, 1.f);
    c.drawLine(Point{ hx, box.y }, Point{ hx, box.bottom() }, pal.headerBorder, 1.f);

    // 叠加式平滑滚动条（常规 4px 透明细条，悬停/拖拽平滑加粗至 8px 并提亮）
    const double animNow = animationNowMs();
    const bool vAnim = v.st->vBar.advance(animNow);
    const bool hAnim = v.st->hBar.advance(animNow);
    syncSheetScrollbars(sh, *v.st, box, v.rowHeaderW, v.colHeaderH);
    v.st->vBar.paint(c, pal.barThumb, true, vAnim);
    v.st->hBar.paint(c, pal.barThumb, false, hAnim);
}

}  // namespace el::ui::spreadsheet_detail
