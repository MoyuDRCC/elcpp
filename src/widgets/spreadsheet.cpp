// SpreadsheetView 声明式虚拟二维表格实现：零重组滚动画布、冻结行列四象限绘制、合并单元格与 Ctrl+C 复制。
#include "el/widgets/spreadsheet.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace el::ui {
namespace {

struct SheetViewState {
    size_t sheetIndex = 0;
    float scrollX = 0.f;
    float scrollY = 0.f;
    int anchorRow = 0;
    int anchorCol = 0;
    int focusRow = 0;
    int focusCol = 0;
    bool dragging = false;
    Rect lastViewport{};
};

struct SheetVisual : VisualBase {
    std::shared_ptr<spreadsheet::Workbook> wb;
    std::shared_ptr<SheetViewState> st;
    float rowHeaderW = 52.f;
    float colHeaderH = 28.f;
    bool showGridLines = true;
};

void clampScroll(const spreadsheet::Sheet& sh, SheetViewState& st, const Rect& box, float rhW, float chH) {
    const float viewW = std::max(1.f, box.w - rhW);
    const float viewH = std::max(1.f, box.h - chH);
    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenW = sh.colOffsets.empty() ? 0.f : sh.colOffsets[static_cast<size_t>(fCols)];
    const float frozenH = sh.rowOffsets.empty() ? 0.f : sh.rowOffsets[static_cast<size_t>(fRows)];
    const float maxX = std::max(0.f, sh.totalWidth() - frozenW - std::max(1.f, viewW - frozenW));
    const float maxY = std::max(0.f, sh.totalHeight() - frozenH - std::max(1.f, viewH - frozenH));
    st.scrollX = std::clamp(st.scrollX, 0.f, maxX);
    st.scrollY = std::clamp(st.scrollY, 0.f, maxY);
}

bool hitGridCell(const spreadsheet::Sheet& sh, const SheetViewState& st, const Rect& box, float rhW, float chH,
                 Point winPos, int* outR, int* outC) {
    const float lx = winPos.x - box.x - rhW;
    const float ly = winPos.y - box.y - chH;
    if (lx < 0.f || ly < 0.f || sh.rows <= 0 || sh.cols <= 0) return false;

    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenW = sh.colOffsets[static_cast<size_t>(fCols)];
    const float frozenH = sh.rowOffsets[static_cast<size_t>(fRows)];

    const float docX = (lx < frozenW) ? lx : (lx + st.scrollX);
    const float docY = (ly < frozenH) ? ly : (ly + st.scrollY);
    const int r = sh.rowAtY(docY);
    const int c = sh.colAtX(docX);
    if (r < 0 || c < 0) return false;
    if (const auto* mg = sh.findMerge(r, c)) {
        *outR = mg->r0;
        *outC = mg->c0;
    } else {
        *outR = r;
        *outC = c;
    }
    return true;
}

void ensureCellVisible(const spreadsheet::Sheet& sh, SheetViewState& st, const Rect& box, float rhW, float chH, int r,
                       int c) {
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
    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenW = sh.colOffsets[static_cast<size_t>(fCols)];
    const float frozenH = sh.rowOffsets[static_cast<size_t>(fRows)];
    const float viewW = std::max(1.f, box.w - rhW - frozenW);
    const float viewH = std::max(1.f, box.h - chH - frozenH);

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
    clampScroll(sh, st, box, rhW, chH);
}

void drawSheetCanvas(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SheetVisual*>(raw);
    const Rect box = v.bounds;
    if (box.empty() || !v.wb || !v.st) return;
    v.st->lastViewport = box;

    const bool dark = Theme::current().dark();
    const Color bg = Tok::color(Tk::kColorBgCard);
    const Color headerBg = dark ? Color(0xFF1A1E2Bu) : Color(0xFFF3F5FAu);
    const Color headerHotBg = Tok::color(Tk::kColorPrimary).withAlpha(dark ? 0.22f : 0.14f);
    const Color gridLine = dark ? Color(0xFF282E3Eu) : Color(0xFFE4E7EFu);
    const Color freezeLine = Tok::color(Tk::kColorPrimary).withAlpha(0.45f);
    const Color selFill = Tok::color(Tk::kColorPrimary).withAlpha(dark ? 0.18f : 0.12f);
    const Color primary = Tok::color(Tk::kColorPrimary);
    const Color textPrimary = Tok::color(Tk::kColorTextPrimary);
    const Color textSecondary = Tok::color(Tk::kColorTextSecondary);

    c.fillRect(box, bg);
    if (v.wb->sheets.empty() || v.st->sheetIndex >= v.wb->sheets.size()) return;
    spreadsheet::Sheet& sh = v.wb->sheets[v.st->sheetIndex];
    sh.ensureMetrics();
    if (sh.rows <= 0 || sh.cols <= 0) return;

    clampScroll(sh, *v.st, box, v.rowHeaderW, v.colHeaderH);
    const float sx = v.st->scrollX;
    const float sy = v.st->scrollY;
    const float rhW = v.rowHeaderW;
    const float chH = v.colHeaderH;

    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenW = sh.colOffsets[static_cast<size_t>(fCols)];
    const float frozenH = sh.rowOffsets[static_cast<size_t>(fRows)];

    int focusAnchorR = std::clamp(v.st->focusRow, 0, sh.rows - 1);
    int focusAnchorC = std::clamp(v.st->focusCol, 0, sh.cols - 1);
    if (const auto* fmg = sh.findMerge(focusAnchorR, focusAnchorC)) {
        focusAnchorR = fmg->r0;
        focusAnchorC = fmg->c0;
    }

    int selR0 = std::min(v.st->anchorRow, v.st->focusRow);
    int selR1 = std::max(v.st->anchorRow, v.st->focusRow);
    int selC0 = std::min(v.st->anchorCol, v.st->focusCol);
    int selC1 = std::max(v.st->anchorCol, v.st->focusCol);
    if (const auto* amg = sh.findMerge(v.st->anchorRow, v.st->anchorCol)) {
        selR0 = std::min(selR0, amg->r0);
        selR1 = std::max(selR1, amg->r1);
        selC0 = std::min(selC0, amg->c0);
        selC1 = std::max(selC1, amg->c1);
    }
    if (const auto* fmg = sh.findMerge(v.st->focusRow, v.st->focusCol)) {
        selR0 = std::min(selR0, fmg->r0);
        selR1 = std::max(selR1, fmg->r1);
        selC0 = std::min(selC0, fmg->c0);
        selC1 = std::max(selC1, fmg->c1);
    }

    FontSpec cellFont = Tok::font(Tk::kFontBase);
    cellFont.size = Tok::number(Tk::kFontSizeXs);
    FontSpec boldFont = cellFont;
    boldFont.weight = 600;
    FontSpec headerFont = cellFont;
    headerFont.weight = 600;

    auto drawRegion = [&](int rStart, int rEnd, int cStart, int cEnd, float offX, float offY, const Rect& clipRect) {
        if (rStart >= rEnd || cStart >= cEnd || clipRect.empty()) return;
        c.pushClip(clipRect);
        for (int r = rStart; r < rEnd; ++r) {
            const float y = box.y + chH + sh.rowOffsets[static_cast<size_t>(r)] - offY;
            const float h = sh.rowHeight(r);
            if (y + h < clipRect.y || y > clipRect.bottom()) continue;

            for (int col = cStart; col < cEnd; ++col) {
                const float x = box.x + rhW + sh.colOffsets[static_cast<size_t>(col)] - offX;
                const float w = sh.colWidth(col);
                if (x + w < clipRect.x || x > clipRect.right()) continue;

                const spreadsheet::MergedRange* mg = sh.findMerge(r, col);
                int anchorR = r;
                int anchorC = col;
                if (mg) {
                    const int firstR = std::max(rStart, mg->r0);
                    const int firstC = std::max(cStart, mg->c0);
                    if (r != firstR || col != firstC) continue;
                    anchorR = mg->r0;
                    anchorC = mg->c0;
                }

                Rect cellRect{ x, y, w, h };
                if (mg) {
                    cellRect.x = box.x + rhW + sh.colOffsets[static_cast<size_t>(mg->c0)] - offX;
                    cellRect.y = box.y + chH + sh.rowOffsets[static_cast<size_t>(mg->r0)] - offY;
                    cellRect.w = sh.colOffsets[static_cast<size_t>(std::min(sh.cols, mg->c1 + 1))] -
                                 sh.colOffsets[static_cast<size_t>(mg->c0)];
                    cellRect.h = sh.rowOffsets[static_cast<size_t>(std::min(sh.rows, mg->r1 + 1))] -
                                 sh.rowOffsets[static_cast<size_t>(mg->r0)];
                }

                const spreadsheet::Cell* cell = sh.findCell(anchorR, anchorC);
                if (cell && cell->bgArgb != 0) {
                    c.fillRect(cellRect, Color(cell->bgArgb));
                } else if (anchorR < fRows) {
                    c.fillRect(cellRect, dark ? Color(0xFF1D2231u) : Color(0xFFF6F8FCu));
                } else if ((anchorR & 1) == 1) {
                    c.fillRect(cellRect, dark ? Color(0x08FFFFFFu) : Color(0x06000000u));
                }

                // 选区高亮（兼容合并单元格跨区交叠）
                const bool inSel = mg ? !(mg->r1 < selR0 || mg->r0 > selR1 || mg->c1 < selC0 || mg->c0 > selC1)
                                      : (r >= selR0 && r <= selR1 && col >= selC0 && col <= selC1);
                if (inSel) c.fillRect(cellRect, selFill);

                if (v.showGridLines) {
                    c.drawLine(Point{ cellRect.x, cellRect.bottom() }, Point{ cellRect.right(), cellRect.bottom() },
                               gridLine, 1.f);
                    c.drawLine(Point{ cellRect.right(), cellRect.y }, Point{ cellRect.right(), cellRect.bottom() },
                               gridLine, 1.f);
                }

                if (cell && !cell->text.empty()) {
                    Align al = Align::Start;
                    if (cell->align == spreadsheet::CellAlign::Center) al = Align::Center;
                    else if (cell->align == spreadsheet::CellAlign::Right ||
                             (cell->align == spreadsheet::CellAlign::Auto && cell->numeric)) {
                        al = Align::End;
                    }
                    const Color fg = cell->fgArgb != 0 ? Color(cell->fgArgb) : textPrimary;
                    paintText(c, cell->text, cell->bold ? boldFont : cellFont,
                              Rect{ cellRect.x + 8.f, cellRect.y, std::max(0.f, cellRect.w - 16.f), cellRect.h },
                              fg, al, false, true);
                }

                if (anchorR == focusAnchorR && anchorC == focusAnchorC) {
                    c.strokeRoundRect(Rect{ cellRect.x + 1.f, cellRect.y + 1.f, std::max(0.f, cellRect.w - 2.f),
                                            std::max(0.f, cellRect.h - 2.f) },
                                      1.f, primary, 2.f);
                }
            }
        }
        c.popClip();
    };

    const float dataX = box.x + rhW;
    const float dataY = box.y + chH;
    const float dataW = std::max(0.f, box.w - rhW);
    const float dataH = std::max(0.f, box.h - chH);

    // 可见滚动行列范围（二分定位，10 万行仅遍历视口内 ~25 行）
    const int visR0 = std::max(fRows, sh.rowAtY(frozenH + sy));
    int visR1 = sh.rowAtY(frozenH + sy + dataH);
    visR1 = (visR1 < 0) ? sh.rows : std::min(sh.rows, visR1 + 2);
    const int visC0 = std::max(fCols, sh.colAtX(frozenW + sx));
    int visC1 = sh.colAtX(frozenW + sx + dataW);
    visC1 = (visC1 < 0) ? sh.cols : std::min(sh.cols, visC1 + 2);

    // 象限 4：可滚动主体
    drawRegion(visR0, visR1, visC0, visC1, sx, sy,
               Rect{ dataX + frozenW, dataY + frozenH, std::max(0.f, dataW - frozenW), std::max(0.f, dataH - frozenH) });
    // 象限 2：冻结顶部行（随横向滚动）
    drawRegion(0, fRows, visC0, visC1, sx, 0.f,
               Rect{ dataX + frozenW, dataY, std::max(0.f, dataW - frozenW), std::min(dataH, frozenH) });
    // 象限 3：冻结左侧列（随纵向滚动）
    drawRegion(visR0, visR1, 0, fCols, 0.f, sy,
               Rect{ dataX, dataY + frozenH, std::min(dataW, frozenW), std::max(0.f, dataH - frozenH) });
    // 象限 1：左上角同时冻结区
    drawRegion(0, fRows, 0, fCols, 0.f, 0.f,
               Rect{ dataX, dataY, std::min(dataW, frozenW), std::min(dataH, frozenH) });

    // 冻结分割线
    if (fRows > 0 && frozenH < dataH) {
        c.drawLine(Point{ box.x, dataY + frozenH }, Point{ box.right(), dataY + frozenH }, freezeLine, 1.5f);
    }
    if (fCols > 0 && frozenW < dataW) {
        c.drawLine(Point{ dataX + frozenW, box.y }, Point{ dataX + frozenW, box.bottom() }, freezeLine, 1.5f);
    }

    // 列标题条 (A, B, C...)
    c.fillRect(Rect{ dataX, box.y, dataW, chH }, headerBg);
    auto drawColHeaders = [&](int c0, int c1, float offX, const Rect& clipR) {
        if (c0 >= c1 || clipR.empty()) return;
        c.pushClip(clipR);
        for (int col = c0; col < c1; ++col) {
            const float x = dataX + sh.colOffsets[static_cast<size_t>(col)] - offX;
            const float w = sh.colWidth(col);
            const Rect hr{ x, box.y, w, chH };
            const bool active = (col >= selC0 && col <= selC1);
            if (active) c.fillRect(hr, headerHotBg);
            c.drawLine(Point{ hr.right(), hr.y }, Point{ hr.right(), hr.bottom() }, gridLine, 1.f);
            paintText(c, spreadsheet::Sheet::colLabel(col), headerFont, hr,
                      active ? primary : textSecondary, Align::Center, false, true);
        }
        c.popClip();
    };
    drawColHeaders(visC0, visC1, sx, Rect{ dataX + frozenW, box.y, std::max(0.f, dataW - frozenW), chH });
    drawColHeaders(0, fCols, 0.f, Rect{ dataX, box.y, std::min(dataW, frozenW), chH });

    // 行号列 (1, 2, 3...)
    c.fillRect(Rect{ box.x, dataY, rhW, dataH }, headerBg);
    auto drawRowHeaders = [&](int r0, int r1, float offY, const Rect& clipR) {
        if (r0 >= r1 || clipR.empty()) return;
        c.pushClip(clipR);
        for (int r = r0; r < r1; ++r) {
            const float y = dataY + sh.rowOffsets[static_cast<size_t>(r)] - offY;
            const float h = sh.rowHeight(r);
            const Rect hr{ box.x, y, rhW, h };
            const bool active = (r >= selR0 && r <= selR1);
            if (active) c.fillRect(hr, headerHotBg);
            c.drawLine(Point{ hr.x, hr.bottom() }, Point{ hr.right(), hr.bottom() }, gridLine, 1.f);
            paintText(c, std::to_wstring(r + 1), headerFont, hr, active ? primary : textSecondary, Align::Center,
                      false, true);
        }
        c.popClip();
    };
    drawRowHeaders(visR0, visR1, sy, Rect{ box.x, dataY + frozenH, rhW, std::max(0.f, dataH - frozenH) });
    drawRowHeaders(0, fRows, 0.f, Rect{ box.x, dataY, rhW, std::min(dataH, frozenH) });

    // 左上全选角标
    c.fillRect(Rect{ box.x, box.y, rhW, chH }, headerBg);
    c.drawLine(Point{ box.x, dataY }, Point{ box.right(), dataY }, gridLine, 1.f);
    c.drawLine(Point{ dataX, box.y }, Point{ dataX, box.bottom() }, gridLine, 1.f);

    // 滚动条指示器
    const float scrollAreaW = std::max(1.f, dataW - frozenW);
    const float scrollAreaH = std::max(1.f, dataH - frozenH);
    const float bodyW = std::max(1.f, sh.totalWidth() - frozenW);
    const float bodyH = std::max(1.f, sh.totalHeight() - frozenH);
    const Color barThumb = Tok::color(Tk::kColorTextSecondary).withAlpha(0.32f);
    if (bodyH > scrollAreaH + 1.f) {
        const float th = std::max(24.f, scrollAreaH * (scrollAreaH / bodyH));
        const float ty = dataY + frozenH + (sy / std::max(1.f, bodyH - scrollAreaH)) * (scrollAreaH - th);
        c.fillRoundRect(Rect{ box.right() - 7.f, ty, 5.f, th }, 2.5f, barThumb);
    }
    if (bodyW > scrollAreaW + 1.f) {
        const float tw = std::max(24.f, scrollAreaW * (scrollAreaW / bodyW));
        const float tx = dataX + frozenW + (sx / std::max(1.f, bodyW - scrollAreaW)) * (scrollAreaW - tw);
        c.fillRoundRect(Rect{ tx, box.bottom() - 7.f, tw, 5.f }, 2.5f, barThumb);
    }
}

}  // namespace

void SpreadsheetView(const SpreadsheetViewProps& props, Modifier m) {
    auto st = UseMemo<std::shared_ptr<SheetViewState>>(1, [] { return std::make_shared<SheetViewState>(); });
    auto uiRev = UseState<uint64_t>(0);
    (void)uiRev.get();

    auto wb = props.workbook;
    if (wb && st->sheetIndex >= wb->sheets.size()) st->sheetIndex = wb->activeSheet;

    Modifier rootMod = std::move(m);
    if (!(rootMod.set & kModBorder)) rootMod.border(Tok::color(Tk::kColorBorderBase), 1.f);
    if (!(rootMod.set & kModRadius)) rootMod.radius(Tok::number(Tk::kRadiusMd));
    rootMod.clipContent();

    Column(std::move(rootMod), [&] {
        // 顶部公式栏（显示当前焦点地址、公式/值与行数统计）
        if (props.showFormulaBar && wb && !wb->sheets.empty()) {
            spreadsheet::Sheet& sh = wb->sheets[std::min(st->sheetIndex, wb->sheets.size() - 1)];
            sh.ensureMetrics();
            int dispR = st->focusRow;
            int dispC = st->focusCol;
            if (const auto* fmg = sh.findMerge(dispR, dispC)) {
                dispR = fmg->r0;
                dispC = fmg->c0;
            }
            const std::wstring addr = spreadsheet::Sheet::cellAddress(dispR, dispC);
            const spreadsheet::Cell* cell = sh.findCell(dispR, dispC);
            const std::wstring formulaText =
                cell ? (!cell->formula.empty() ? cell->formula : cell->text) : std::wstring();
            const std::wstring statsText =
                std::to_wstring(sh.rows) + L" 行 × " + std::to_wstring(sh.cols) + L" 列";

            Row(Mod().fixedHeight(32.f).padding(Edges{ 10.f, 0.f, 10.f, 0.f })
                     .background(Theme::current().dark() ? Color(0xFF151822u) : Color(0xFFF6F8FCu))
                     .border(Tok::color(Tk::kColorBorderLight), 1.f)
                     .alignItems(Align::Center).gapSize(10.f),
                [&] {
                    FontSpec mono = Tok::font(Tk::kFontMono);
                    mono.size = Tok::number(Tk::kFontSizeXs);
                    mono.weight = 600;
                    Text(TextProps{ .content = addr, .color = Tk::kColorPrimary, .wrap = false, .fontSpec = &mono },
                         Mod().fixedWidth(52.f));
                    Text(TextProps{ .content = L"fx", .color = Tk::kColorTextSecondary, .wrap = false, .fontSpec = &mono });
                    FontSpec valFont = Tok::font(Tk::kFontBase);
                    valFont.size = Tok::number(Tk::kFontSizeXs);
                    Text(TextProps{ .content = formulaText.empty() ? L"—" : formulaText,
                                    .color = Tk::kColorTextPrimary,
                                    .ellipsis = true,
                                    .wrap = false,
                                    .fontSpec = &valFont },
                         Mod().growWeight(1.f));
                    Text(TextProps{ .content = statsText, .color = Tk::kColorTextSecondary, .wrap = false, .fontSpec = &valFont });
                });
        }

        // 中部虚拟二维表格画布
        auto vis = std::make_shared<SheetVisual>();
        vis->wb = wb;
        vis->st = st;
        vis->rowHeaderW = props.rowHeaderWidth;
        vis->colHeaderH = props.colHeaderHeight;
        vis->showGridLines = props.showGridLines;

        EmitSpec gridSpec;
        gridSpec.kind = ComponentKind::Spreadsheet;
        gridSpec.visual = vis;
        gridSpec.draw = drawSheetCanvas;
        gridSpec.focusable = true;
        gridSpec.captureKeys = true;
        gridSpec.onEvent = [wb, st, uiRev, rhW = props.rowHeaderWidth, chH = props.colHeaderHeight,
                            onSel = props.onSelectionChange](Event& e) -> bool {
            if (!wb || wb->sheets.empty()) return false;
            spreadsheet::Sheet& sh = wb->sheets[std::min(st->sheetIndex, wb->sheets.size() - 1)];
            sh.ensureMetrics();
            if (e.type == EventType::Wheel) {
                const float prevX = st->scrollX;
                const float prevY = st->scrollY;
                if (e.shift || std::fabs(e.wheelX) > 0.01f) {
                    const float dx = (std::fabs(e.wheelX) > 0.01f ? e.wheelX : -e.wheel) * 64.f;
                    st->scrollX += dx;
                } else {
                    st->scrollY -= e.wheel * 64.f;
                }
                clampScroll(sh, *st, e.bounds, rhW, chH);
                if (std::fabs(st->scrollX - prevX) < 0.01f && std::fabs(st->scrollY - prevY) < 0.01f) {
                    return false;
                }
                requestRedraw();
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerDown && e.button == 0) {
                int r = 0, c = 0;
                if (hitGridCell(sh, *st, e.bounds, rhW, chH, e.windowPos, &r, &c)) {
                    if (!e.shift) {
                        st->anchorRow = r;
                        st->anchorCol = c;
                    }
                    st->focusRow = r;
                    st->focusCol = c;
                    st->dragging = true;
                    uiRev.set(uiRev.peek() + 1);
                    if (onSel) onSel(r, c);
                    e.stop();
                    return true;
                }
            }
            if (e.type == EventType::PointerMove && st->dragging) {
                int r = 0, c = 0;
                if (hitGridCell(sh, *st, e.bounds, rhW, chH, e.windowPos, &r, &c)) {
                    if (r != st->focusRow || c != st->focusCol) {
                        st->focusRow = r;
                        st->focusCol = c;
                        requestRedraw();
                    }
                }
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerUp && e.button == 0 && st->dragging) {
                st->dragging = false;
                uiRev.set(uiRev.peek() + 1);
                e.stop();
                return true;
            }
            if (e.type == EventType::KeyDown) {
                if (e.ctrl && (e.vk == 'C' || e.vk == 'c')) {
                    const std::wstring tsv =
                        sh.formatSelectionTsv(st->anchorRow, st->anchorCol, st->focusRow, st->focusCol);
                    if (!tsv.empty()) {
                        if (Platform* p = platformOrNull()) p->setClipboardText(tsv);
                    }
                    e.stop();
                    return true;
                }
                if (e.vk == Key::kTab && e.ctrl) return false;

                const spreadsheet::MergedRange* curMg = sh.findMerge(st->focusRow, st->focusCol);
                int nr = st->focusRow;
                int nc = st->focusCol;
                bool moved = true;
                switch (e.vk) {
                    case Key::kUp: nr = curMg ? (curMg->r0 - 1) : (nr - 1); break;
                    case Key::kDown: nr = curMg ? (curMg->r1 + 1) : (nr + 1); break;
                    case Key::kLeft: nc = curMg ? (curMg->c0 - 1) : (nc - 1); break;
                    case Key::kRight: nc = curMg ? (curMg->c1 + 1) : (nc + 1); break;
                    case Key::kTab:
                        nc = e.shift ? (curMg ? (curMg->c0 - 1) : (nc - 1))
                                     : (curMg ? (curMg->c1 + 1) : (nc + 1));
                        if (nc < 0 || nc >= sh.cols) return false;  // 行首/行尾放行焦点给相邻控件
                        break;
                    case Key::kHome: nc = 0; break;
                    case Key::kEnd: nc = std::max(0, sh.cols - 1); break;
                    case Key::kPageUp: nr -= 15; break;
                    case Key::kPageDown: nr += 15; break;
                    default: moved = false; break;
                }
                if (moved && sh.rows > 0 && sh.cols > 0) {
                    nr = std::clamp(nr, 0, sh.rows - 1);
                    nc = std::clamp(nc, 0, sh.cols - 1);
                    if (!e.shift || e.vk == Key::kTab) {
                        if (const auto* dstMg = sh.findMerge(nr, nc)) {
                            nr = dstMg->r0;
                            nc = dstMg->c0;
                        }
                        st->anchorRow = nr;
                        st->anchorCol = nc;
                    }
                    st->focusRow = nr;
                    st->focusCol = nc;
                    const Rect vp = st->lastViewport.empty() ? e.bounds : st->lastViewport;
                    ensureCellVisible(sh, *st, vp, rhW, chH, st->focusRow, st->focusCol);
                    uiRev.set(uiRev.peek() + 1);
                    if (onSel) onSel(st->focusRow, st->focusCol);
                    e.stop();
                    return true;
                }
            }
            return false;
        };
        Emit(gridSpec, Mod().growWeight(1.f).fillMaxWidth().clipContent());

        // 底部工作表标签栏（多 Sheet 切换）
        if (props.showSheetTabs && wb && wb->sheets.size() > 1) {
            Row(Mod().fixedHeight(30.f).padding(Edges{ 8.f, 0.f, 8.f, 0.f })
                     .background(Theme::current().dark() ? Color(0xFF151822u) : Color(0xFFF4F6FAu))
                     .border(Tok::color(Tk::kColorBorderLight), 1.f)
                     .alignItems(Align::Center).gapSize(4.f),
                [&] {
                    for (size_t i = 0; i < wb->sheets.size(); ++i) {
                        const bool active = (i == st->sheetIndex);
                        Button(ButtonProps{
                            .label = wb->sheets[i].name,
                            .type = active ? ButtonType::Primary : ButtonType::Text,
                            .size = ControlSize::Sm,
                            .onClick = [st, wb, uiRev, i, onSheet = props.onSheetChange] {
                                st->sheetIndex = i;
                                wb->activeSheet = i;
                                st->scrollX = 0.f;
                                st->scrollY = 0.f;
                                st->anchorRow = st->focusRow = 0;
                                st->anchorCol = st->focusCol = 0;
                                uiRev.set(uiRev.peek() + 1);
                                if (onSheet) onSheet(i);
                            },
                            .plain = active,
                        });
                    }
                });
        }
    });
}

}  // namespace el::ui
