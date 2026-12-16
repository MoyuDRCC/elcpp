// SpreadsheetView 声明式电子表格组装：公式栏、缩放指示、虚拟二维画布与横向可滚动多表标签栏。
#include "el/widgets/spreadsheet.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"
#include "spreadsheet_internal.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace el::ui {

void SpreadsheetView(const SpreadsheetViewProps& props, Modifier m) {
    using namespace spreadsheet_detail;

    auto st = UseMemo<std::shared_ptr<SheetViewState>>(1, [] { return std::make_shared<SheetViewState>(); });
    auto uiRev = UseState<uint64_t>(0);
    (void)uiRev.get();

    auto wb = props.workbook;
    if (wb) {
        if (st->boundWb.lock().get() != wb.get()) {
            st->boundWb = wb;
            st->sheetIndex = (wb->activeSheet < wb->sheets.size()) ? wb->activeSheet : 0u;
            if (!wb->sheets.empty() && wb->sheets[st->sheetIndex].hidden) {
                for (size_t i = 0; i < wb->sheets.size(); ++i) {
                    if (!wb->sheets[i].hidden) {
                        st->sheetIndex = i;
                        break;
                    }
                }
            }
            st->scrollX = 0.f;
            st->scrollY = 0.f;
            st->zoom = 1.f;
            st->headerSel = HeaderSelectKind::None;
            st->dragMode = DragMode::None;
            st->measuredWrapChunks.clear();
            if (!wb->sheets.empty()) {
                const auto& initSh = wb->sheets[st->sheetIndex];
                st->anchorRow = st->focusRow = findFirstVisibleRow(initSh);
                st->anchorCol = st->focusCol = findFirstVisibleCol(initSh);
            } else {
                st->anchorRow = st->focusRow = 0;
                st->anchorCol = st->focusCol = 0;
            }
        } else if (st->sheetIndex >= wb->sheets.size()) {
            st->sheetIndex = wb->sheets.empty() ? 0u : std::min(wb->activeSheet, wb->sheets.size() - 1);
        }
    }

    Modifier rootMod = std::move(m);
    if (!(rootMod.set & kModBorder)) rootMod.border(Tok::color(Tk::kColorBorderBase), 1.f);
    if (!(rootMod.set & kModRadius)) rootMod.radius(Tok::number(Tk::kRadiusMd));
    rootMod.clipContent();

    const Locale& loc = locale();
    const bool dark = Theme::current().dark();

    Column(std::move(rootMod), [&] {
        // 1. 顶部公式栏（当前活动单元格地址、公式/值、缩放复位与国际化行列统计）
        if (props.showFormulaBar && wb && !wb->sheets.empty()) {
            spreadsheet::Sheet& sh = wb->sheets[std::min(st->sheetIndex, wb->sheets.size() - 1)];
            sh.ensureMetrics();
            const int activeR = st->hasHeaderFullSelection() ? st->anchorRow : st->focusRow;
            const int activeC = st->hasHeaderFullSelection() ? st->anchorCol : st->focusCol;
            int dispR = std::clamp(activeR, 0, std::max(0, sh.rows - 1));
            int dispC = std::clamp(activeC, 0, std::max(0, sh.cols - 1));
            if (const auto* fmg = sh.findMerge(dispR, dispC)) {
                dispR = fmg->r0;
                dispC = fmg->c0;
            }
            const std::wstring addr = spreadsheet::Sheet::cellAddress(dispR, dispC);
            const std::wstring* formula = sh.findFormula(dispR, dispC);
            const spreadsheet::Cell* cell = sh.findCell(dispR, dispC);
            const std::wstring formulaText =
                (formula && !formula->empty()) ? *formula : (cell ? cell->text : std::wstring());
            const std::wstring rowsStr = std::to_wstring(sh.rows);
            const std::wstring colsStr = std::to_wstring(sh.cols);
            const std::wstring statsText = localeFormat(loc.sheetDimStats, { rowsStr, colsStr });

            Row(Mod().fixedHeight(32.f).padding(Edges{ 10.f, 0.f, 10.f, 0.f })
                     .background(dark ? Color(0xFF151822u) : Color(0xFFF6F8FCu))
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
                    if (props.allowZoom && std::fabs(st->zoom - 1.f) > 0.01f) {
                        const int pct = static_cast<int>(std::lround(st->zoom * 100.f));
                        Button(ButtonProps{
                            .label = std::to_wstring(pct) + L"%",
                            .type = ButtonType::Text,
                            .size = ControlSize::Sm,
                            .onClick = [wb, st, uiRev, rhW = props.rowHeaderWidth, chH = props.colHeaderHeight] {
                                st->zoom = 1.f;
                                if (wb && st->sheetIndex < wb->sheets.size() && !st->lastViewport.empty()) {
                                    clampScroll(wb->sheets[st->sheetIndex], *st, st->lastViewport, rhW, chH);
                                }
                                uiRev.set(uiRev.peek() + 1);
                            },
                        });
                    }
                    Text(TextProps{ .content = statsText, .color = Tk::kColorTextSecondary, .wrap = false, .fontSpec = &valFont });
                });
        }

        // 2. 中部虚拟二维表格画布
        auto vis = std::make_shared<SheetVisual>();
        vis->wb = wb;
        vis->st = st;
        vis->rowHeaderW = props.rowHeaderWidth;
        vis->colHeaderH = props.colHeaderHeight;
        vis->showGridLines = props.showGridLines;
        vis->surfaceMode = props.surfaceMode;

        EmitSpec gridSpec;
        gridSpec.kind = ComponentKind::Spreadsheet;
        gridSpec.visual = vis;
        gridSpec.draw = drawSheetCanvas;
        gridSpec.focusable = true;
        gridSpec.customFocusRing = true;  // 网格内已自绘活动单元格焦框，外沿不再叠加根焦环
        gridSpec.captureKeys = true;
        gridSpec.onEvent = [wb, st, uiRev, props](Event& e) -> bool {
            return handleSheetEvent(e, wb, st, uiRev, props);
        };
        Emit(gridSpec, Mod().growWeight(1.f).fillMaxWidth().clipContent());

        // 3. 底部可滚动多表标签栏（跳过隐藏工作表，展示工作表 tabColor 色条）
        if (props.showSheetTabs && wb) {
            std::vector<size_t> visibleIndices;
            visibleIndices.reserve(wb->sheets.size());
            for (size_t i = 0; i < wb->sheets.size(); ++i) {
                if (!wb->sheets[i].hidden) visibleIndices.push_back(i);
            }
            if (visibleIndices.size() > 1u) {
                Box(Mod().fixedHeight(32.f).fillMaxWidth()
                         .background(dark ? Color(0xFF151822u) : Color(0xFFF4F6FAu))
                         .border(Tok::color(Tk::kColorBorderLight), 1.f)
                         .padding(Edges{ 6.f, 0.f, 6.f, 0.f }),
                    [&] {
                        ScrollProps sp;
                        sp.axis = Orientation::Horizontal;
                        sp.showBar = false;
                        Scroll(sp, Mod().fillMaxSize(), [&] {
                            Row(Mod().fillMaxHeight().alignItems(Align::Center).gapSize(4.f), [&] {
                                for (size_t idx : visibleIndices) {
                                    const auto& sheet = wb->sheets[idx];
                                    const bool active = (idx == st->sheetIndex);
                                    const uint32_t tabCol = sheet.tabColorArgb;
                                    Column(Mod().alignItems(Align::Stretch), [&] {
                                        Button(ButtonProps{
                                            .label = sheet.name,
                                            .type = active ? ButtonType::Primary : ButtonType::Text,
                                            .size = ControlSize::Sm,
                                            .onClick = [st, wb, uiRev, idx, onSheet = props.onSheetChange] {
                                                st->sheetIndex = idx;
                                                wb->activeSheet = idx;
                                                st->scrollX = 0.f;
                                                st->scrollY = 0.f;
                                                st->headerSel = HeaderSelectKind::None;
                                                st->dragMode = DragMode::None;
                                                const auto& nextSh = wb->sheets[idx];
                                                st->anchorRow = st->focusRow = findFirstVisibleRow(nextSh);
                                                st->anchorCol = st->focusCol = findFirstVisibleCol(nextSh);
                                                uiRev.set(uiRev.peek() + 1);
                                                if (onSheet) onSheet(idx);
                                            },
                                            .plain = active,
                                        });
                                        if (tabCol != 0) {
                                            Box(Mod().fillMaxWidth().fixedHeight(2.5f).background(Color(tabCol)));
                                        }
                                    });
                                }
                            });
                        });
                    });
            }
        }
    });
}

}  // namespace el::ui
