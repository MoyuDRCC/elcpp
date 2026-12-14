// 表格的通用小格子（单元格 / 勾选格）与表头：多级列组、排序三角、列筛选按钮、
// 列宽拖拽与整列拖拽排序。布局数据（列宽 / 列序 / 表头层级）来自 table_layout，
// 行体、固定层与汇总行仍在 table.cpp 发射。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/table.h"
#include "table_layout.h"
#include "table_paint.h"

#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace el::ui {

// 列宽拖拽：列定义下标、按下时的指针 x 与该列当前宽
struct TableResizeState {
    int col = -1;
    float originX = 0.f;
    float originWidth = 0.f;
};

// 整列拖拽：被拖的视觉位、按下位置与插入位置（内容坐标，<0 表示还没越过拖拽阈值）
struct TableColumnDrag {
    int from = -1;
    float originX = 0.f;
    float dropX = -1.f;
};

// 筛选面板：打开列下标（列定义下标）与弹出位置
struct TableFilterPanel {
    int col = -1;
    Point at;
};

// 单个格子：表头、行体与汇总行共用；base 是 token 解析后的样式基座
struct CellSpec {
    std::wstring text;
    float width = 0.f;
    float height = 0.f;
    const FontSpec* font = nullptr;  // 空则沿用基座字体
    Color color;
    Color bg{ 0u };
    Align align = Align::Start;
    bool header = false;
    bool sortable = false;
    SortOrder sortOrder = SortOrder::None;
    float indent = 0.f;
    bool arrow = false;
    bool arrowOpen = false;
    bool arrowSlot = false;
    bool borderTop = false;
    bool borderLeft = false;
    bool borderRight = true;   // 合并格内部的列不画右边线
    bool borderBottom = true;  // 合并格内部的行不画底边线
    bool separator = false;    // 非网格线模式下的层分隔线
};

NodeRef emitCell(const table_visual::CellVisual& base, const CellSpec& spec);

// 勾选框格：多选列与表头全选共用内置 Checkbox
void emitCheckCell(float width, float height, bool checked, bool indeterminate, bool disabled,
                   std::function<void(bool)> onChange, Color borderColor = Color(0u),
                   bool borderLeft = false, bool borderRight = false, bool borderBottom = false);

// 表头样式快照：组头层与叶子层各自的格子基座，加上底色与拖拽指示色
struct HeaderStyle {
    table_visual::CellVisual base;       // 叶子层：字体 / 内边距 / 网格线 / 排序三角色
    table_visual::CellVisual groupBase;  // 组头层
    Color bg;
    Color text;
    Color activeText;  // 排序列的文字色
    Color indicator;
    float leafHeight = 0.f;
    float groupHeight = 0.f;
};

// 表头持有的状态句柄：内部列宽、列宽拖拽、整列拖拽、筛选面板与筛选值
struct HeaderStates {
    State<std::vector<float>> widths;
    State<TableResizeState> resize;
    State<TableColumnDrag> drag;
    State<TableFilterPanel> panel;
    State<std::vector<std::vector<std::wstring>>> filters;
};

// 表头一帧的输入：布局、层级、窗口、样式与回调（排序 / 点击只由叶子层触发）
struct HeaderInput {
    const TableProps& props;
    const std::vector<TableColumn>& columns;
    std::shared_ptr<const TableLayout> layout;
    std::shared_ptr<const std::vector<ColumnFlag>> flags;
    const HeaderPlan& plan;
    HeaderStyle style;
    HeaderStates states;
    ColumnWindow window;
    float width = 0.f;
    float xOrigin = 0.f;
    bool checked = false;         // 多选列全选状态
    bool indeterminate = false;
    bool selectDisabled = false;
    std::function<void(bool)> toggleAll;
    std::function<void(const std::vector<int>&)> reorder;  // 整列拖拽后回报新的列顺序
};

void emitHeader(const HeaderInput& in);

struct RowStyle {
    Color bg = Color(0u);
    Color text = Color(0u);
};

RowStyle rowStyleOf(const std::wstring& name);

struct CellPaint {
    Color text{ 0u };
    Color bg{ 0u };
};

CellPaint cellPaintOf(const TableProps& props, size_t row, size_t col, const RowStyle& rowStyle, Color fallback);

struct SelectionSnapshot {
    std::vector<std::wstring> ids;
    std::unordered_set<std::wstring> idSet;
};

std::shared_ptr<const SelectionSnapshot> makeSelectionSnapshot(std::vector<std::wstring> ids);

struct SelectionHandle {
    std::shared_ptr<const SelectionSnapshot> snapshot;
    const std::vector<std::string>* controlledIds = nullptr;
    State<std::vector<std::wstring>> internal;
    std::function<std::wstring(size_t)> idOf;
    std::function<void(const std::vector<std::wstring>&)> onChange;

    bool has(size_t row) const {
        if (!snapshot || snapshot->idSet.empty()) return false;
        return snapshot->idSet.count(idOf(row)) != 0;
    }
    void commit(std::vector<std::wstring> next) const;
    void toggle(size_t row) const;
};

struct SelectionSummary {
    size_t selectable = 0;
    size_t selected = 0;
};

SelectionSummary summarizeRows(const TableProps& props, const SelectionHandle& selection);
void toggleAllRows(size_t rowCount, const std::function<bool(size_t)>& selectable, bool selectOnIndeterminate,
                   const SelectionHandle& selection, const SelectionSummary& summary);

struct TableTipState {
    int row = -1, col = -1;
    bool open = false, pending = false;
    uint32_t token = 0;
};

void closeTip(State<TableTipState> state);
void openTipLater(State<TableTipState> state, size_t row, size_t col);

struct TipTracker {
    State<TableTipState> state;
    std::shared_ptr<const TableLayout> layout;
    std::shared_ptr<const std::vector<ColumnFlag>> flags;
    std::function<std::wstring(size_t, size_t)> text;
    FontSpec font;
    float padding = 0.f;
    bool enabled = false;

    void hover(size_t row, float x) const;
};

void emitTableEmptyState(const TableProps& props, bool border, Color borderColor, float width, bool leftEdge,
                         bool rightEdge);
void emitOverflowTip(const TableProps& props, const TableTipState& tip, NodeRef anchor, FontSpec font);
void emitTableFilterPanel(const std::vector<TableColumn>& columns, State<TableFilterPanel> filterPanel,
                          State<std::vector<std::vector<std::wstring>>> filterValues,
                          std::function<void(int, const std::vector<std::wstring>&)> onFilterChange);

}  // namespace el::ui
