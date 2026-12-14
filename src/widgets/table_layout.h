// 表格布局与行窗口：列宽 / 内容坐标 / 固定区 / 可见列区间 / 视图行序。
// 纯数据层：只做计算，不发射节点、不读写状态（发射与交互在 table.cpp，绘制在 table_paint.h）。
#pragma once

#include "el/widgets/table.h"

#include <string>
#include <vector>

namespace el::ui {

// 拖拽改宽的下限：小于此值时表格无法再显示表头文字
inline constexpr float kMinColumnWidth = 32.f;

// 一列在内容坐标里的位置：表头、行体、固定层共用同一份（列宽一致才不错位）。
// 内部一律以"视觉位"（0..count-1 的显示顺序）索引，列定义下标经 order / visualOf 换算
struct TableLayout {
    std::vector<float> widths;
    std::vector<float> offsets;    // 每列左边界（内容坐标）
    std::vector<size_t> order;     // 视觉位 → 列定义下标
    std::vector<size_t> visualOf;  // 列定义下标 → 视觉位
    float contentWidth = 0.f;
    size_t leftCount = 0;         // 左侧固定列个数：视觉前缀
    float leftWidth = 0.f;
    size_t rightBegin = 0;        // 右侧固定列起始视觉位（等于列数表示没有右侧固定列）
    float rightWidth = 0.f;

    size_t count() const { return widths.size(); }
    float rightOf(size_t col) const { return offsets[col] + widths[col]; }
    // 视觉位 ↔ 列定义下标
    size_t columnOf(size_t visual) const { return order[visual]; }
    size_t visualOfColumn(size_t column) const { return visualOf[column]; }
    // 内容坐标落在哪一列（视觉位）：越界返回 -1
    int columnAt(float x) const;
    // 分隔线命中：|x - 列右边界| <= tol 的视觉位，否则 -1
    int dividerAt(float x, float tol) const;

    // 可见列区间 [first, last)，左右各留一列缓冲
    struct Range {
        size_t first = 0;
        size_t last = 0;
    };
    Range visibleColumns(float scrollX, float viewport) const;
};

// 视觉顺序：受控 columnOrder 的排列（无效时退回列定义顺序），固定列被提到两端
std::vector<size_t> buildColumnOrder(const std::vector<TableColumn>& columns, const std::vector<int>* order);

// 列宽优先级：受控 widths > 内部拖拽宽 > 列定义固定宽 > 按 grow 分摊剩余宽
TableLayout buildTableLayout(const std::vector<TableColumn>& columns, const std::vector<size_t>& order,
                             const std::vector<float>* userWidths, const std::vector<float>& internalWidths,
                             float viewportWidth);

// 内容列窗口：可见列再挖掉被固定层覆盖的两端，左右占位补齐内容总宽
struct ColumnWindow {
    size_t first = 0;
    size_t last = 0;
    float leftPad = 0.f;
    float rightPad = 0.f;
};

ColumnWindow windowOf(const TableLayout& layout, float scrollX, float viewport, bool coverLeft, bool coverRight);

// 列属性快照：事件回调晚于本帧组合，不能持有 columns
struct ColumnFlag {
    bool sortable = false;
    bool resizable = false;
    bool filterable = false;
    bool text = true;  // 普通文本列（非多选 / 展开列）
};

std::vector<ColumnFlag> buildColumnFlags(const std::vector<TableColumn>& columns);

// 视图行：树形分层与列筛选之后的行序（row 是回给 cellText / 事件的原始行号）
struct TableViewRow {
    size_t row = 0;
    int depth = 0;
    bool branch = false;  // 有子行：画展开箭头
    bool open = false;    // 子行已展开
};

struct TableRowInput {
    const TableProps& props;
    const std::vector<TableColumn>& columns;
    const std::vector<std::vector<std::wstring>>& filters;  // 每列生效的筛选值（与列数等长）
    const std::vector<size_t>& expanded;
    float rowHeight = 0.f;
    float expandHeight = 0.f;
};

// 行窗口：内容高度、行顶累加（展开区参与）与虚拟区间
struct TableRowPlan {
    bool plain = true;             // 无树形且无筛选：视图行就是数据行，不为整表建索引
    bool tree = false;             // 树形模式：expanded 表示子行展开，展开区不参与
    std::vector<TableViewRow> rows;
    std::vector<size_t> slotRows;  // 展开区已打开的行（视图下标，升序）
    size_t size = 0;
    float rowHeight = 0.f;
    float expandHeight = 0.f;
    float contentHeight = 0.f;

    size_t rowAt(size_t index) const { return plain ? index : rows[index].row; }
    int depthAt(size_t index) const { return plain ? 0 : rows[index].depth; }
    bool branchAt(size_t index) const { return !plain && rows[index].branch; }
    bool openAt(size_t index) const { return !plain && rows[index].open; }
    bool slotOpen(size_t index) const;
    float topOf(size_t index) const;

    struct Window {
        size_t first = 0;
        size_t last = 0;
        size_t visible = 0;  // 首个真正落在视口内的行：first 与它之间只是缓冲行
    };
    // 虚拟区间：上下各带一行缓冲（11 §5）
    Window window(float scroll, float viewport) const;
};

TableRowPlan buildRowPlan(const TableRowInput& in);

// 汇总用的可见原始行号：虚拟窗口内、按视图顺序
std::vector<size_t> visibleRowsOf(const TableRowPlan& plan, float scroll, float viewport);

// 表头一格：视觉列区间 [first, last)；title 为空表示该层没有组头（未分组列的占位）
struct HeaderCell {
    size_t first = 0;
    size_t last = 0;
    const std::wstring* title = nullptr;
};

// 表头层级：levels[0] 是最外层组头，最后一层是叶子列；没有列组时只有一层
struct HeaderPlan {
    std::vector<std::vector<HeaderCell>> levels;
    size_t depth() const { return levels.size(); }
};

HeaderPlan buildHeaderPlan(const std::vector<TableColumn>& columns, const std::vector<TableHeaderGroup>* groups,
                           const std::vector<size_t>& order);

// 合并单元格在一个窗口内的形态：列区间 [first, last)；保留真实起点身份用于内容读取与事件派发
struct SpanCell {
    size_t first = 0;         // 本窗口内起始视觉列
    size_t last = 0;          // 本窗口内结束视觉列（不含）
    size_t originViewRow = 0; // 合并格真实起始视图行
    size_t originRow = 0;     // 合并格真实起始数据行
    size_t originCol = 0;     // 合并格真实起始列定义下标
    bool head = true;         // 本行是否绘制合并格内容
    bool tail = true;         // 本行是否绘制下边框
    bool leftEdge = true;     // 本格是否包含合并格真实左边框
    bool rightEdge = true;    // 本格是否包含合并格真实右边框
};

// 懒推进前缀跨度缓存：仅扫描到目前为止滚过的最大视图行，跨窗口上下/左右合并格保留真实起点
struct SpanBlock {
    size_t startViewRow = 0;
    size_t endViewRow = 0;
    size_t originRow = 0;
    size_t startVisualCol = 0;
    size_t endVisualCol = 0;
    size_t originCol = 0;
};

struct SpanPrefixCache {
    size_t scannedRows = 0;
    size_t totalRows = 0;
    size_t colCount = 0;
    uint64_t dataVersion = 0;
    uint64_t planHash = 0;
    std::vector<size_t> order;
    std::vector<size_t> colBlockedUntil;
    std::vector<SpanBlock> multiRowBlocks;
    std::vector<SpanBlock> singleRowBlocks;

    void reset() {
        scannedRows = 0;
        totalRows = 0;
        colCount = 0;
        dataVersion = 0;
        planHash = 0;
        order.clear();
        colBlockedUntil.clear();
        multiRowBlocks.clear();
        singleRowBlocks.clear();
    }
};

// 合并单元格的窗口视图：每行一条按列区间切分的格子序列（与窗口行一一对应）
struct TableSpanPlan {
    bool active = false;
    std::vector<std::vector<SpanCell>> rows;

    const std::vector<SpanCell>& row(size_t index) const { return rows[index]; }
    // 该列落在哪个合并格里（返回合并格的起始视觉位）
    size_t headColumn(size_t row, size_t col) const;
    // 解析窗口内某视觉格的真实归属数据行列（未命中返回 false）
    bool resolveCell(size_t relRow, size_t visualCol, size_t* outOriginRow, size_t* outOriginCol) const;
};

struct TableSpanInput {
    const TableProps& props;
    const TableRowPlan& plan;
    const TableLayout& layout;
    TableRowPlan::Window rows;      // 行窗口（与发射范围一致）
    ColumnWindow columns;           // 列窗口（当前层的可见列）
    SpanPrefixCache* cache = nullptr; // 可选懒推进前缀缓存
    bool trustUnchanged = false;      // 纯内部滚动或显式 dataVersion 未变时复用前缀缓存
};

TableSpanPlan buildSpanPlan(const TableSpanInput& in);

// selectedIds 用 UTF-8 承载：只在表内比较，按 UTF-8 解码成宽字符
std::vector<std::wstring> wideIds(const std::vector<std::string>& ids);

}  // namespace el::ui
