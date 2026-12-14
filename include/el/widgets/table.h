// 数据表：Table（08 §5.5）。虚拟滚动是硬要求，只发射可视区上下各一行的缓冲。
#pragma once

#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <functional>
#include <string>
#include <vector>

namespace el::ui {

enum class SortOrder : uint8_t { None, Asc, Desc };

// 列固定方向：Left / Right 的列不随横向滚动移动，画在独立的固定层里
enum class TableFixed : uint8_t { None, Left, Right };

// 列筛选项：text 是面板文案，value 回传给 filterMethod
struct TableFilter {
    std::wstring text;
    std::wstring value;
};

enum class TableCellEditKind : uint8_t { None = 0, Text };

struct TableColumn {
    std::wstring title;
    float width = -1.f;     // >=0 固定宽；<0 按 grow 自适应
    float grow = 1.f;       // width < 0 时的权重
    bool sortable = false;  // 是否可点击表头排序
    Align align = Align::Start;
    // ---- 扩展增强 ----
    bool selection = false;  // 多选列：渲染勾选框（列宽缺省 44）
    bool expand = false;     // 展开列：渲染展开箭头（列宽缺省 36）
    // ---- W0 增强 ----
    TableFixed fixed = TableFixed::None;  // 固定列
    bool resizable = false;               // 表头分隔线可拖拽改宽
    // 列筛选：filters 非空时表头出现筛选按钮；filterMethod 返回 false 的行不进入视图
    const std::vector<TableFilter>* filters = nullptr;
    std::function<bool(size_t row, const std::vector<std::wstring>& values)> filterMethod;
    TableCellEditKind editKind = TableCellEditKind::None;  // 单元格内联编辑类型
};

// 合并单元格：rowSpan / colSpan 至少为 1（1 表示不合并）；rowSpan 按视图行数、colSpan 按视觉列数
struct TableSpan {
    int rowSpan = 1;
    int colSpan = 1;
};

// 多级表头的列组：把 [first, last) 这些列定义聚在一个组头下，嵌套由区间包含关系推导
struct TableHeaderGroup {
    std::wstring title;
    size_t first = 0;
    size_t last = 0;
};

// 树形数据：children 给出某行的子行下标（子行同样作为 cellText 的行号参数出现）
struct TableTreeProps {
    std::function<std::vector<size_t>(size_t row)> children;
    std::function<bool(size_t row)> hasChildren;  // 懒加载时判断是否画出箭头
    bool lazy = false;
    std::function<void(size_t row)> load;         // 懒加载：点击展开时请求子行，随后 children 给出结果
    float indent = 16.f;                          // 每层缩进
};

// 单元格级样式：alpha 为 0 表示沿用默认取值
struct TableCellStyle {
    Color bg{ 0u };
    Color text{ 0u };
};

struct TableProps {
    const std::vector<TableColumn>* columns = nullptr;
    size_t rowCount = 0;
    std::function<std::wstring(size_t row, size_t col)> cellText;
    float rowHeight = -1.f;   // <=0 取 table.row.height
    bool striped = false;
    std::function<void(size_t)> onRowClick;
    // 行体滚动偏移：>=0 表示受控（分页切页时由调用方复位），<0 由组件内部维护
    float scrollOffset = -1.f;
    std::function<void(float)> onScroll;
    int selectedRow = -1;  // 当前选中行下标（<0 表示不高亮）
    // ---- 扩展增强 ----
    int sortCol = -1;                                       // 当前激活排序列下标（<0 无排序）
    SortOrder sortOrder = SortOrder::None;                  // 当前排序方向
    std::function<void(int col, SortOrder order)> onSortChange;
    // 可选自定义单元格插槽：返回 true 表示调用方已自绘组件，false 回退用 cellText
    std::function<bool(size_t row, size_t col)> cellSlot;
    std::wstring_view emptyText = L"暂无数据";
    // 多选：行 id 由 rowId 提供（空则用行下标）；selectedIds 非空为受控，否则组件内部维护
    std::function<std::wstring(size_t row)> rowId;
    const std::vector<std::string>* selectedIds = nullptr;  // 受控选中集合（行 id，UTF-8）
    std::function<void(const std::vector<std::wstring>& ids)> onSelectionChange;
    std::function<bool(size_t row)> isRowSelectable;  // 空 = 全部可选
    // 单元格文本超宽被省略后，悬停 600ms 显示内置溢出提示
    bool showOverflowTooltip = false;
    // 行样式：返回 danger / warning / success / muted 语义名，未知名字忽略
    std::function<std::wstring(size_t row)> rowClassName;
    // 展开行：expandSlot 自绘该行下方的展开内容（返回 false 表示无内容）
    std::function<bool(size_t row)> expandSlot;
    const std::vector<size_t>* expandedRows = nullptr;  // 受控展开集合；空由组件内部维护
    std::function<void(size_t row, bool expanded)> onExpandChange;
    float expandHeight = 0.f;  // 展开行高度；<=0 取 120
    // ---- W0 增强：网格线 / 表头 / 表尾 ----
    bool border = false;     // 网格线：行线 + 列线，颜色取 table.border
    bool showHeader = true;  // 隐藏表头（固定层与列线随之收敛）
    Slot append;             // 表尾内容：接在汇总行之后，不参与滚动
    Slot emptySlot;          // 空数据自定义内容；非空时替代内置空态
    // ---- W0 增强：单元格样式与排序默认值 ----
    std::function<std::wstring(size_t row, size_t col)> cellClassName;  // 语义名，同 rowClassName
    std::function<TableCellStyle(size_t row, size_t col)> cellStyle;
    int defaultSortCol = -1;                        // 初始排序列：首帧回报一次 onSortChange
    SortOrder defaultSortOrder = SortOrder::None;
    bool selectOnIndeterminate = true;              // 半选状态点全选框：true 全选，false 清空
    // ---- W0 增强：列宽受控与拖拽 ----
    const std::vector<float>* widths = nullptr;     // 与 columns 等长时生效，每项 <=0 表示该列自适应
    std::function<void(int col, float width)> onColumnResize;
    // ---- W0 增强：汇总行 ----
    bool showSummary = false;
    // 固定表尾：rows 为当前可见的原始行号（虚拟滚动下只含可见行），返回该列汇总文案
    std::function<std::wstring(int col, const std::vector<size_t>& rows)> summaryMethod;
    // ---- W0 增强：树形数据 ----
    const TableTreeProps* treeProps = nullptr;
    // ---- W0 增强：单元格 / 表头事件 ----
    std::function<void(size_t row, size_t col)> onCellClick;
    std::function<void(size_t row, size_t col)> onCellDblClick;
    std::function<void(size_t row, size_t col, Point at)> onCellContextMenu;
    std::function<void(int col)> onHeaderClick;
    std::function<void(int col, Point at)> onHeaderContextMenu;
    std::function<void(size_t row)> onRowDblClick;
    std::function<void(size_t row, Point at)> onRowContextMenu;
    // ---- W0 增强：列筛选 ----
    std::function<void(int col, const std::vector<std::wstring>& values)> onFilterChange;
    // 溢出提示文案定制：返回空串时回退 cellText
    std::function<std::wstring(size_t row, size_t col)> tooltipFormatter;
    // ---- W2 增强：合并单元格 / 多级表头 / 列拖拽排序 / 展开保持 ----
    // 单元格合并：row 为数据行号，返回 {1, 1} 表示不合并；被覆盖的格子不再产生内容
    std::function<TableSpan(size_t row, size_t col)> spanMethod;
    // 多级表头：非空时表头按组层级绘制，叶子层仍是列定义本身（列宽 / 固定列 / 排序 / 筛选不变）
    const std::vector<TableHeaderGroup>* headerGroups = nullptr;
    // 列顺序：受控时元素为列定义下标（按视觉顺序排列），固定列会被提到两端
    const std::vector<int>* columnOrder = nullptr;
    std::function<void(const std::vector<int>& order)> onColumnOrderChange;  // 表头拖动整列后回报新顺序
    // 数据刷新后按 rowId 保留展开行：下标集合与展开行位置无关，重新按行键定位
    bool preserveExpanded = false;
    // 可选数据修订号：非 0 时按版本号 O(1) 复用跨窗口合并格与多选统计缓存
    uint64_t dataVersion = 0;
    // 单元格内联编辑（同时支持普通 Table 与 TableTreeProps 树表；默认双击触发，可切为单击）
    std::function<bool(size_t row, size_t col)> canEditCell;
    std::function<void(size_t row, size_t col, std::wstring newValue)> onCellEditCommit;
    bool editOnSingleClick = false;
    // ---- 行拖拽重排与键盘行导航 ----
    bool rowDraggable = false;  // 排序、列筛选或树表启用时自动禁用行拖拽
    std::function<bool(size_t row)> canDragRow;
    // insertBeforeRow 取值 [0, rowCount]（原始行坐标中的插入前位置）
    std::function<void(size_t fromRow, size_t insertBeforeRow)> onRowReorder;
    bool keyboardNavigation = false;  // 聚焦时响应 Up / Down / PageUp / PageDown / Home / End / Enter
    std::function<void(size_t row)> onRowActivate;
};

void Table(const TableProps& props, Modifier m = {});

}  // namespace el::ui
