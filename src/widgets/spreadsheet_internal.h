// SpreadsheetView 内部共享状态、帧复用缓冲、几何换算与绘制/文本/交互模块接口。
#pragma once

#include "code_scrollbar.h"
#include "el/widgets/spreadsheet.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

namespace el::ui::spreadsheet_detail {

enum class DragMode : uint8_t {
    None = 0,
    Cells,
    ColHeaders,
    RowHeaders,
    ResizeCol,
    ResizeRow,
    ScrollV,
    ScrollH,
};

enum class HeaderSelectKind : uint8_t {
    None = 0,
    Rows,
    Cols,
    All,
};

struct SurfacePalette {
    bool paper = false;
    bool dark = false;
    Color canvasBg;
    Color headerBg;
    Color headerHotBg;
    Color headerBorder;
    Color gridLine;
    Color freezeLine;
    Color selFill;
    Color primary;
    Color textDefault;
    Color headerText;
    Color borderDefault;
    Color frozenRowTint;
    Color stripeTint;
    Color barThumb;
};

struct VisibleCellItem {
    int anchorR = 0;
    int anchorC = 0;
    const spreadsheet::MergedRange* mg = nullptr;
    const spreadsheet::Cell* cell = nullptr;
    uint32_t styleId = 0;
    Rect rect{};
};

struct SheetScrollHosts {
    Rect vHost{};
    Rect hHost{};
    float maxScrollX = 0.f;
    float maxScrollY = 0.f;
};

struct SelectionBox {
    int r0 = 0;
    int r1 = 0;
    int c0 = 0;
    int c1 = 0;
    bool contains(int r, int c) const noexcept {
        return r >= r0 && r <= r1 && c >= c0 && c <= c1;
    }
};

struct SheetViewState {
    std::weak_ptr<const spreadsheet::Workbook> boundWb;
    size_t sheetIndex = 0;
    float scrollX = 0.f;  // 逻辑像素偏移（未乘 zoom）
    float scrollY = 0.f;
    float zoom = 1.f;
    int anchorRow = 0;
    int anchorCol = 0;
    int focusRow = 0;
    int focusCol = 0;
    HeaderSelectKind headerSel = HeaderSelectKind::None;  // 整行/整列/全选状态
    DragMode dragMode = DragMode::None;
    int resizeIndex = -1;
    float resizeStartWin = 0.f;
    float resizeOrigSize = 0.f;
    double lastResizeClickMs = 0.0;
    int lastResizeClickCol = -1;
    Rect lastViewport{};
    detail::CodeScrollBarAxis vBar;
    detail::CodeScrollBarAxis hBar;

    // 已完成自动换行惰性测量的 (sheetIndex, row, colChunk) 键集合，水平滚动新列时自动补测
    std::unordered_set<uint64_t> measuredWrapChunks;

    // 帧内复用缓冲（连续平坦数组，零每帧节点堆分配）
    std::vector<VisibleCellItem> scratchItems;
    std::vector<spreadsheet::BorderEdge> scratchHGrid;  // (rSpan + 1) * cSpan
    std::vector<spreadsheet::BorderEdge> scratchVGrid;  // (cSpan + 1) * rSpan（列主序便于垂直合并）
    std::unordered_set<const spreadsheet::MergedRange*> scratchVisitedMerges;

    bool hasHeaderFullSelection() const noexcept { return headerSel != HeaderSelectKind::None; }
};

struct SheetVisual : VisualBase {
    std::shared_ptr<spreadsheet::Workbook> wb;
    std::shared_ptr<SheetViewState> st;
    float rowHeaderW = 52.f;
    float colHeaderH = 28.f;
    bool showGridLines = true;
    SpreadsheetSurfaceMode surfaceMode = SpreadsheetSurfaceMode::Auto;
};

inline float effectiveRowHeaderW(float baseW, float zoom) noexcept {
    return std::clamp(baseW * zoom, 40.f, 68.f);
}

inline float effectiveColHeaderH(float baseH, float zoom) noexcept {
    return std::clamp(baseH * zoom, 22.f, 38.f);
}

inline bool usePaperSurface(const spreadsheet::Workbook& wb, SpreadsheetSurfaceMode mode) noexcept {
    if (mode == SpreadsheetSurfaceMode::Paper) return true;
    if (mode == SpreadsheetSurfaceMode::Theme) return false;
    return wb.origin == spreadsheet::SheetOrigin::Xlsx;
}

inline uint64_t makeWrapChunkKey(size_t sheetIndex, int row, int colChunk) noexcept {
    return (static_cast<uint64_t>(sheetIndex & 0xFFFFu) << 48) |
           (static_cast<uint64_t>(static_cast<uint32_t>(row) & 0x0FFFFFFFu) << 20) |
           static_cast<uint64_t>(static_cast<uint32_t>(colChunk) & 0x000FFFFFu);
}

void clampScroll(const spreadsheet::Sheet& sh, SheetViewState& st, const Rect& box, float baseRhW, float baseChH);
void ensureCellVisible(const spreadsheet::Sheet& sh, SheetViewState& st, const Rect& box,
                       float baseRhW, float baseChH, int r, int c);
SheetScrollHosts syncSheetScrollbars(const spreadsheet::Sheet& sh, SheetViewState& st, const Rect& box,
                                     float baseRhW, float baseChH);

// 沿指定方向查找可见行/列（若目标处隐藏则继续推进；遇到边界回退到该方向最后一个可见项）
int findFirstVisibleRow(const spreadsheet::Sheet& sh);
int findFirstVisibleCol(const spreadsheet::Sheet& sh);
int stepVisibleRow(const spreadsheet::Sheet& sh, int from, int delta);
int stepVisibleCol(const spreadsheet::Sheet& sh, int from, int delta);

// 清理当前表未锁定行高的自动换行缓存（列宽变更后触发重测）
void invalidateAutoWrapHeights(spreadsheet::Sheet& sh, SheetViewState& st);

// 文本/富文本排版与测量接口（定义于 spreadsheet_text.cpp）
FontSpec makeFontSpec(const spreadsheet::CellFont& cf, const FontSpec& base, float zoom, bool tabularNums);
Align resolveHAlign(const spreadsheet::CellStyle& st, const spreadsheet::Cell& cell) noexcept;
Rect makeTextInnerRect(const Rect& cellRect, Align hAl, uint8_t indent, float zoom) noexcept;
float measureCellWrapHeight(const spreadsheet::Sheet& sh, int r, int col, const spreadsheet::Cell& cell,
                            const spreadsheet::CellStyle& st, const FontSpec& baseFont, float availW);
float measureAutoFitColWidth(const spreadsheet::Workbook& wb, const spreadsheet::Sheet& sh, int col);
void drawRichCellText(Canvas& c,
                      const std::vector<spreadsheet::RichTextRun>& runs,
                      const spreadsheet::CellStyle& st,
                      const spreadsheet::Cell& cell,
                      const FontSpec& baseFont,
                      const Rect& inner,
                      Color defaultFg,
                      float zoom);
void drawPlainCellText(Canvas& c,
                       const spreadsheet::Workbook& wb,
                       const spreadsheet::Sheet& sh,
                       int anchorR,
                       int anchorC,
                       const spreadsheet::MergedRange* mg,
                       const spreadsheet::Cell& cell,
                       const spreadsheet::CellStyle& st,
                       const FontSpec& baseFont,
                       const Rect& cellRect,
                       const Rect& regionClip,
                       int cStart,
                       int cEnd,
                       int fRows,
                       float dataX,
                       float offX,
                       const SurfacePalette& pal,
                       const SelectionBox& sel,
                       bool drawDefaultGrid,
                       float zoom);

void drawSheetCanvas(const void* raw, Canvas& c);
bool handleSheetEvent(Event& e,
                      const std::shared_ptr<spreadsheet::Workbook>& wb,
                      const std::shared_ptr<SheetViewState>& st,
                      State<uint64_t> uiRev,
                      const SpreadsheetViewProps& props);

}  // namespace el::ui::spreadsheet_detail
