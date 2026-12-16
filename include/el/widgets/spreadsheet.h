// SpreadsheetView 声明式电子表格视图：二维虚拟化、高保真 Excel 样式渲染、冻结行列、合并单元格、缩放、拖拽调宽与多表切换。
#pragma once

#include "el/core/composer.h"
#include "el/spreadsheet/workbook.h"

#include <functional>
#include <memory>
#include <string>

namespace el::ui {

enum class SpreadsheetSurfaceMode : uint8_t {
    Auto = 0,  // Xlsx 使用高保真纸面画布，Plain(CSV/代码构造) 跟随应用深浅主题
    Paper,     // 始终使用纸面画布（白底深字，外框/表头/标签栏仍适配主题）
    Theme,     // 始终跟随应用深浅主题
};

struct SpreadsheetViewProps {
    std::shared_ptr<spreadsheet::Workbook> workbook;
    bool showFormulaBar = true;
    bool showSheetTabs = true;
    bool showGridLines = true;
    bool allowZoom = true;
    bool allowResizeHeaders = true;
    SpreadsheetSurfaceMode surfaceMode = SpreadsheetSurfaceMode::Auto;
    float rowHeaderWidth = 52.f;
    float colHeaderHeight = 28.f;
    std::function<void(int row, int col)> onSelectionChange;
    std::function<void(size_t sheetIndex)> onSheetChange;
};

void SpreadsheetView(const SpreadsheetViewProps& props, Modifier m = {});

}  // namespace el::ui
