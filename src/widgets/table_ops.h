// Table 行事件（点击 / 双击 / 右键 / 内联编辑 / 行拖拽重排）与键盘行导航声明（仅 widgets 内部使用）。
#pragma once

#include "el/widgets/table.h"
#include "table_header.h"
#include "table_layout.h"
#include "table_paint.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace el::ui::table_ops {

using table_visual::TableRowDrag;

// 双击判定：时间窗口内同一行的同一列算双击
struct TableClickState {
    double time = 0.0;
    int row = -1;
    int col = -1;
};

struct TableEditState {
    int row = -1;
    int col = -1;
    std::wstring draft;
};

// 未越过 4px 拖拽阈值前的按压态仅存于 UseMemo，普通单击零重组
struct TableRowPress {
    int fromRow = -1;
    Point startWin{};
};

// 行事件共用上下文：每个行体层每帧构造一次，避免逐行拷贝回调与悬垂外部指针
struct RowSink {
    std::shared_ptr<const TableLayout> layout;
    std::shared_ptr<const TableRowPlan> plan;
    std::shared_ptr<const TableSpanPlan> spans;
    std::shared_ptr<NodeRef> bodyRef;
    std::shared_ptr<TableRowPress> press;
    size_t rowFirst = 0;
    float rowHeight = 36.f;
    float scroll = 0.f;
    bool editOnSingleClick = false;
    bool rowDragEnabled = false;
    std::function<void(size_t)> rowClick;
    std::function<void(size_t, size_t)> cellClick;
    std::function<void(size_t, size_t)> cellDblClick;
    std::function<void(size_t, size_t, Point)> cellMenu;
    std::function<void(size_t)> rowDblClick;
    std::function<void(size_t, Point)> rowMenu;
    std::function<void(size_t, size_t)> beginEdit;
    std::function<bool(size_t)> canDragRow;
    std::function<void(size_t, size_t)> onRowReorder;
    State<TableRowDrag> rowDrag;
    State<int> focusedRow;
    State<TableClickState> click;
    TipTracker tracker;
};

// 构造行体事件处理器（统一处理点击、双击、右键、悬停提示与行拖拽重排）
EventFn makeRowEvents(std::shared_ptr<const RowSink> sink, size_t viewRow, size_t row, float xOrigin, float treeEdge,
                      std::function<void()> onTreeToggle);

// 构造表级键盘导航处理器（Up/Down/PageUp/PageDown/Home/End/Enter + 可视区自动滚动）
EventFn makeTableKeyHandler(std::shared_ptr<const TableRowPlan> planSnap, State<TableEditState> editState,
                            State<int> focusedRowState, State<float> scrollYState, int selectedRow,
                            float rowHeight, float bodyViewport, float currentScroll, bool scrollControlled,
                            std::function<void(float)> onScroll, std::function<void(size_t)> onRowClick,
                            std::function<void(size_t)> onRowActivate);

}  // namespace el::ui::table_ops
