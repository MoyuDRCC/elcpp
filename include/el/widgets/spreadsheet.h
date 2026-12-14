// SpreadsheetView 声明式电子表格视图：二维虚拟化、冻结行列、合并单元格、公式栏、选区 TSV 复制与多表切换。
#pragma once

#include "el/core/composer.h"
#include "el/spreadsheet/workbook.h"

#include <functional>
#include <memory>
#include <string>

namespace el::ui {

struct SpreadsheetViewProps {
    std::shared_ptr<spreadsheet::Workbook> workbook;
    bool showFormulaBar = true;
    bool showSheetTabs = true;
    bool showGridLines = true;
    float rowHeaderWidth = 52.f;
    float colHeaderHeight = 28.f;
    std::function<void(int row, int col)> onSelectionChange;
    std::function<void(size_t sheetIndex)> onSheetChange;
};

void SpreadsheetView(const SpreadsheetViewProps& props, Modifier m = {});

}  // namespace el::ui
