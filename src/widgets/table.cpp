// 数据表实现：横向滚动包住表头与行体，纵向虚拟滚动留在行体；
// 固定列 / 汇总行 / 独立纵向滚动条各自成层，列与行的位置全部由 table_layout 给出。
#include "el/widgets/table.h"

#include "el/core/input.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "el/widgets/toggle.h"
#include "table_header.h"
#include "table_layout.h"
#include "table_ops.h"
#include "table_paint.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_set>
#include <utility>

namespace el::ui {
namespace {

using namespace table_visual;
using table_ops::RowSink;
using table_ops::TableClickState;
using table_ops::TableEditState;
using table_ops::TableRowPress;

constexpr float kExpandRowHeight = 120.f;  // expandHeight <= 0 时的展开区高度
constexpr float kBarStubWidth = 12.f;      // 独立纵向滚动条节点宽度

// 表格样式上下文：token 解析结果与布局 / 行窗口，表头 / 行体 / 固定层 / 汇总行共用一份
struct TableCtx {
    const TableProps& props;
    const std::vector<TableColumn>& columns;
    const TableLayout& layout;
    const TableRowPlan& plan;
    FontSpec bodyFont;
    FontSpec headerFont;
    FontSpec summaryFont;
    Color bodyColor;
    Color headerColor;
    Color headerBg;
    Color cardBg;
    Color rowHairline;
    Color borderColor;
    Color sortActive;
    CellVisual cellBase;  // 单元格样式基座：字体 / 内边距 / 网格线 / 排序三角色
    RowVisual rowBase;    // 行样式基座：条纹 / 悬停 / 选中 / 语义底色
    float rowHeight = 0.f;
    float headerHeight = 0.f;       // 叶子层高度
    float groupHeight = 0.f;        // 组头层高度
    size_t headerLevels = 1;        // 表头层数：组头层 + 叶子层
    float headerTotalHeight = 0.f;  // 表头总高：固定层与滚动条按它让位
    float cellPadding = 0.f;
    float borderWidth = 0.f;
    bool border = false;
    size_t treeHost = static_cast<size_t>(-1);  // 承载树形缩进与箭头的列（列定义下标）
};

TableCtx makeTableCtx(const TableProps& props, const std::vector<TableColumn>& columns, const TableLayout& layout,
                      const TableRowPlan& plan, float rowHeight, size_t headerLevels) {
    TableCtx ctx{ props, columns, layout, plan };
    ctx.rowHeight = rowHeight;
    ctx.headerLevels = std::max<size_t>(1, headerLevels);
    ctx.headerHeight = Tok::number(Tk::kTableHeaderHeight);
    ctx.groupHeight = Tok::number(Tk::kControlHeightSm);
    ctx.headerTotalHeight = ctx.headerHeight + static_cast<float>(ctx.headerLevels - 1) * ctx.groupHeight;
    ctx.cellPadding = Tok::number(Tk::kTableCellPaddingX);
    ctx.borderWidth = Tok::number(Tk::kBorderWidth);
    ctx.border = props.border;
    ctx.bodyFont = Tok::font(Tk::kFontBase);
    ctx.headerFont = ctx.summaryFont = ctx.bodyFont;
    ctx.headerFont.size = Tok::number(Tk::kFontSizeXs);
    ctx.headerFont.weight = ctx.summaryFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    ctx.headerFont.lineHeight = ctx.summaryFont.lineHeight = 0.f;
    ctx.bodyColor = Tok::color(Tk::kColorTextRegular);
    ctx.headerColor = Tok::color(Tk::kColorTextSecondary);
    ctx.headerBg = Tok::color(Tk::kColorBgPage);
    ctx.cardBg = Tok::color(Tk::kColorBgCard);
    ctx.rowHairline = Tok::color(Tk::kColorBorderLighter);
    ctx.borderColor = Tok::color(Tk::kTableBorder);
    ctx.sortActive = Tok::color(Tk::kColorPrimary);
    ctx.cellBase.font = ctx.bodyFont;
    ctx.cellBase.padding = ctx.cellPadding;
    ctx.cellBase.border = ctx.border;
    ctx.cellBase.borderColor = ctx.borderColor;
    ctx.cellBase.sortMuted = Tok::color(Tk::kColorTextPlaceholder);
    ctx.cellBase.sortActive = ctx.sortActive;
    ctx.cellBase.hoverBg = Tok::color(Tk::kColorBgHover).withAlpha(0.6f);
    ctx.cellBase.arrowColor = Tok::color(Tk::kColorTextSecondary);
    ctx.rowBase.stripeColor = Tok::color(Tk::kTableStripe).withAlpha(0.55f);
    ctx.rowBase.hoverColor = Tok::color(Tk::kColorBgHover);
    ctx.rowBase.selectedColor = Tok::color(Tk::kColorPrimarySubtle);
    ctx.rowBase.accentColor = Tok::color(Tk::kColorPrimary);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (columns[i].selection || columns[i].expand) continue;
        ctx.treeHost = i;
        break;
    }
    return ctx;
}

// 展开集合：与选中集合同一套受控 / 非受控约定；树形模式下它就是树的展开状态
struct ExpandHandle {
    std::vector<size_t> rows;
    const std::vector<size_t>* controlledRows = nullptr;
    State<std::vector<size_t>> internal;
    std::function<void(size_t, bool)> onChange;
    const TableTreeProps* tree = nullptr;

    bool has(size_t row) const { return std::find(rows.begin(), rows.end(), row) != rows.end(); }
    void toggle(size_t row) const {
        const bool open = !has(row);
        if (open && tree && tree->lazy && tree->load) tree->load(row);  // 懒加载在展开动作里触发
        if (onChange) onChange(row, open);
        if (controlledRows) return;
        std::vector<size_t> next = rows;
        if (open) next.push_back(row);
        else next.erase(std::find(next.begin(), next.end(), row));
        internal.set(std::move(next));
    }
};

// 展开行保持：下标集合与行键双份记录，数据刷新后按行键重新定位
struct ExpandPreserve {
    std::vector<size_t> rows;
    std::vector<std::wstring> keys;
};

// 组件持有的全部状态句柄：按固定顺序申请，聚合便于整帧传递
struct TableStates {
    State<float> scrollY;
    State<float> scrollX;
    State<float> viewportWidth;
    State<float> viewportHeight;
    State<TableTipState> tip;
    State<std::vector<float>> internalWidths;
    State<TableResizeState> resize;
    State<TableColumnDrag> drag;
    State<TableFilterPanel> filterPanel;
    State<std::vector<std::vector<std::wstring>>> filterValues;
    State<TableClickState> click;
    State<TableEditState> edit;
    State<TableRowDrag> rowDrag;
    State<int> focusedRow;
};

// 一帧的发射快照：样式上下文、布局、选中 / 展开集合、滚动与视口、状态句柄
struct TableFrame {
    const TableCtx& ctx;
    std::shared_ptr<const TableLayout> layout;
    std::shared_ptr<const TableRowPlan> plan;
    std::shared_ptr<const std::vector<ColumnFlag>> flags;
    std::shared_ptr<const std::vector<size_t>> summaryRows;
    std::shared_ptr<const HeaderPlan> headerPlan;
    std::function<void(const std::vector<int>&)> reorder;  // 整列拖拽后的新列顺序
    SelectionHandle selection;
    ExpandHandle expanded;
    SelectionSummary selectionSummary;
    ColumnWindow window;
    TableRowPlan::Window rows;   // 行窗口：与列窗口分开，虚拟滚动只按行窗口发射
    TableStates states;
    float expandHeight = 0.f;
    float scroll = 0.f;
    float scrollX = 0.f;
    float bodyViewport = 0.f;
    bool scrollControlled = false;
    TableTipState tip;
    TableEditState edit;
    TableRowDrag rowDrag;
    int focusedRow = -1;
    bool rowDragEnabled = false;
    std::shared_ptr<NodeRef> bodyRef;
    std::shared_ptr<TableRowPress> rowPress;
    std::vector<TableCellEditKind> editKinds;
    NodeRef* tipAnchor = nullptr;
    TipTracker tracker;
    SpanPrefixCache* spanCache = nullptr;
    bool trustSpanUnchanged = false;
};

// 按窗口发射：左右占位补齐内容总宽，表头与行体的列因此逐像素对齐
template <typename Fn>
void emitWindowed(const ColumnWindow& win, Fn&& cell) {
    if (win.leftPad > 0.f) Box(Modifier{}.fixedWidth(win.leftPad));
    for (size_t col = win.first; col < win.last; ++col) cell(col);
    if (win.rightPad > 0.f) Box(Modifier{}.fixedWidth(win.rightPad));
}

using table_visual::specOf;

// 展开列箭头：折叠 / 展开双向切换，命中框固定，不触发整行点击
void emitExpandCell(float width, float height, bool expanded, std::function<void()> onToggle,
                    Color borderColor, bool borderLeft, bool borderRight, bool borderBottom) {
    EmitSpec spec = specOf(LayoutKind::Row);
    spec.hitTestable = false;
    if (borderColor.a() > 0 && (borderLeft || borderRight || borderBottom)) {
        auto borderVis = std::make_shared<GridBorderVisual>();
        borderVis->color = borderColor;
        borderVis->left = borderLeft;
        borderVis->right = borderRight;
        borderVis->bottom = borderBottom;
        spec.visual = borderVis;
        spec.drawOver = drawGridBorder;
    }
    Emit(spec,
         Modifier{}.fixedWidth(width).fixedHeight(height).alignItems(Align::Center).justifyContent(Justify::Center),
         [&] {
             Modifier box = Modifier{}.fixedWidth(kArrowBox).fixedHeight(kArrowBox)
                                .radius(Tok::number(Tk::kRadiusSm)).cursorShape(CursorShape::Hand);
             Box(std::move(box), makeClickHandler(std::move(onToggle)), [&] {
                 Icon(IconProps{ .size = Tok::number(Tk::kIconSm), .color = Tk::kColorTextSecondary,
                                 .name = expanded ? L"chevron-down" : L"chevron-right" });
             });
         });
}

// 为行体层构造一次共享 RowSink（值捕获列编辑类型，不悬垂 props.columns 裸指针）
std::shared_ptr<const RowSink> buildLayerRowSink(const TableFrame& f,
                                                 const std::shared_ptr<const TableSpanPlan>& spans) {
    const TableProps& props = f.ctx.props;
    auto sink = std::make_shared<RowSink>();
    sink->layout = f.layout;
    sink->plan = f.plan;
    sink->spans = spans;
    sink->bodyRef = f.bodyRef;
    sink->press = f.rowPress;
    sink->rowFirst = f.rows.first;
    sink->rowHeight = f.ctx.rowHeight;
    sink->scroll = f.scroll;
    sink->editOnSingleClick = props.editOnSingleClick;
    sink->rowDragEnabled = f.rowDragEnabled;
    sink->rowClick = props.onRowClick;
    sink->cellClick = props.onCellClick;
    sink->cellDblClick = props.onCellDblClick;
    sink->cellMenu = props.onCellContextMenu;
    sink->rowDblClick = props.onRowDblClick;
    sink->rowMenu = props.onRowContextMenu;
    sink->canDragRow = props.canDragRow;
    sink->onRowReorder = props.onRowReorder;
    sink->rowDrag = f.states.rowDrag;
    sink->focusedRow = f.states.focusedRow;
    sink->click = f.states.click;
    sink->tracker = f.tracker;
    if (props.onCellEditCommit) {
        sink->beginEdit = [editKinds = f.editKinds, canEdit = props.canEditCell, cellText = props.cellText,
                           editSt = f.states.edit](size_t erow, size_t ecol) mutable {
            if (ecol >= editKinds.size()) return;
            const TableEditState existing = editSt.peek();
            if (existing.row == static_cast<int>(erow) && existing.col == static_cast<int>(ecol)) return;
            const bool allowed = canEdit ? canEdit(erow, ecol) : (editKinds[ecol] != TableCellEditKind::None);
            if (!allowed) return;
            const std::wstring cur = cellText ? cellText(erow, ecol) : std::wstring{};
            editSt.set(TableEditState{ static_cast<int>(erow), static_cast<int>(ecol), cur });
        };
    }
    return sink;
}

// 行体单元格：多选列勾选框 / 展开列箭头 / 普通文本或自定义插槽。
// span 为空表示不合并；合并格只有块首行（或截断后的首可见行）画内容，数据与样式均取自真实起点
void emitBodyCell(const TableFrame& f, size_t viewRow, size_t row, int depth, size_t visual, const RowStyle& style,
                  const SpanCell* span) {
    const TableCtx& ctx = f.ctx;
    const TableProps& props = ctx.props;
    const size_t col = span ? span->originCol : ctx.layout.columnOf(visual);
    const size_t dataRow = span ? span->originRow : row;
    const TableColumn& column = ctx.columns[col];
    const size_t first = span ? span->first : visual;
    const size_t last = span ? span->last : visual + 1;
    const float width = ctx.layout.rightOf(last - 1) - ctx.layout.offsets[first];
    const bool head = !span || span->head;
    const bool leftEdge = first == 0 && (!span || span->leftEdge);
    const bool rightEdge = !span || span->rightEdge;
    const bool bottomEdge = !span || span->tail;
    const Color borderColor = ctx.border ? ctx.borderColor : Color(0u);
    if (column.selection) {
        const bool selectable = !props.isRowSelectable || props.isRowSelectable(row);
        emitCheckCell(width, ctx.rowHeight, selectable && f.selection.has(row), false, !selectable,
                      [selection = f.selection, row](bool) { selection.toggle(row); },
                      borderColor, ctx.border && leftEdge, ctx.border && rightEdge, ctx.border && bottomEdge);
        return;
    }
    if (column.expand) {
        // 展开列：普通模式切换展开区，树形模式切换子树（两者共用 expandedRows）
        if (ctx.plan.tree && !ctx.plan.branchAt(viewRow)) {
            if (!ctx.border) {
                Box(Modifier{}.fixedWidth(width).fixedHeight(ctx.rowHeight));
                return;
            }
            auto borderVis = std::make_shared<GridBorderVisual>();
            borderVis->color = borderColor;
            borderVis->left = leftEdge;
            borderVis->right = rightEdge;
            borderVis->bottom = bottomEdge;
            EmitSpec empty = specOf(LayoutKind::Leaf);
            empty.visual = borderVis;
            empty.drawOver = drawGridBorder;
            empty.hitTestable = false;
            Emit(empty, Modifier{}.fixedWidth(width).fixedHeight(ctx.rowHeight));
            return;
        }
        const bool open = ctx.plan.tree ? ctx.plan.openAt(viewRow) : f.expanded.has(row);
        emitExpandCell(width, ctx.rowHeight, open, [expanded = f.expanded, row] { expanded.toggle(row); },
                       borderColor, ctx.border && leftEdge, ctx.border && rightEdge, ctx.border && bottomEdge);
        return;
    }
    const Color fallback = col == 0 ? Tok::color(Tk::kColorTextPrimary) : ctx.bodyColor;
    const CellPaint paint = cellPaintOf(props, dataRow, col, style, fallback);
    const float indentStep = props.treeProps ? props.treeProps->indent : 16.f;
    const bool treeCol = col == ctx.treeHost && ctx.plan.tree;
    const bool treeArrow = treeCol && head && ctx.plan.branchAt(viewRow);
    const float indent = treeCol && head ? static_cast<float>(depth) * indentStep : 0.f;
    CellSpec cell{ .text = head && props.cellText ? props.cellText(dataRow, col) : std::wstring{},
                   .width = width,
                   .height = ctx.rowHeight,
                   .font = &ctx.bodyFont,
                   .color = paint.text,
                   .bg = paint.bg,
                   .align = column.align,
                   .indent = indent,
                   .arrow = treeArrow,
                   .arrowOpen = treeArrow && ctx.plan.openAt(viewRow),
                   .arrowSlot = treeCol,
                   .borderLeft = leftEdge,
                   .borderRight = rightEdge,
                   .borderBottom = bottomEdge };
    NodeRef node;
    const SemanticsOverride cellSem = SemanticsOf(Role::Cell)
                                          .label(cell.text)
                                          .gridCell(static_cast<int32_t>(dataRow), static_cast<int32_t>(col));
    if (head && f.edit.row == static_cast<int>(dataRow) && f.edit.col == static_cast<int>(col)) {
        const float padL = ctx.cellPadding + (treeCol ? indent + kArrowBox : 0.f);
        auto commit = [editSt = f.states.edit, onCommit = props.onCellEditCommit, dataRow, col]() mutable {
            const TableEditState cur = editSt.peek();
            if (cur.row != static_cast<int>(dataRow) || cur.col != static_cast<int>(col)) return;
            editSt.set(TableEditState{});
            if (onCommit) onCommit(dataRow, col, cur.draft);
        };
        EmitSpec editBoxSpec = specOf(LayoutKind::Row);
        if (ctx.border) {
            auto borderVis = std::make_shared<GridBorderVisual>();
            borderVis->color = borderColor;
            borderVis->left = leftEdge;
            borderVis->right = rightEdge;
            borderVis->bottom = bottomEdge;
            editBoxSpec.visual = borderVis;
            editBoxSpec.drawOver = drawGridBorder;
        }
        Emit(editBoxSpec,
             Modifier{}.fixedWidth(width).fixedHeight(ctx.rowHeight)
                 .padding(Edges{ padL, 2.f, ctx.cellPadding, 2.f })
                 .alignItems(Align::Center),
             [&] {
                 Input(InputProps{ .value = f.edit.draft,
                                   .onChange = [editSt = f.states.edit](std::wstring v) mutable {
                                       TableEditState next = editSt.peek();
                                       next.draft = std::move(v);
                                       editSt.set(std::move(next));
                                   },
                                   .onSubmit = commit,
                                   .size = ControlSize::Sm,
                                   .onBlur = commit,
                                   .onKeyDown = [editSt = f.states.edit](Event& ev) mutable -> bool {
                                       if (ev.vk == Key::kEscape) {
                                           editSt.set(TableEditState{});
                                           ev.stop();
                                           return true;
                                       }
                                       return false;
                                   },
                                   .selectAllOnFocus = true,
                                   .borderless = true,
                                   .autoFocus = true },
                       Modifier{}.growWeight(1.f));
             });
        return;
    }
    if (!props.cellSlot || !head) {
        WithSemantics(cellSem, [&] { node = emitCell(ctx.cellBase, cell); });
    } else {
        // 自定义插槽：树形缩进让给插槽，箭头位置留空，底色与网格线统一画在外层格子上
        const float padding = ctx.cellPadding + (treeCol ? indent + kArrowBox : 0.f);
        const Justify justify = column.align == Align::Center ? Justify::Center
                                : (column.align == Align::End ? Justify::End : Justify::Start);
        EmitSpec slotSpec = specOf(LayoutKind::Row);
        slotSpec.hitTestable = false;
        if (ctx.border || paint.bg.a() > 0) {
            auto borderVis = std::make_shared<GridBorderVisual>();
            borderVis->color = borderColor;
            borderVis->bg = paint.bg;
            borderVis->left = ctx.border && leftEdge;
            borderVis->right = ctx.border && rightEdge;
            borderVis->bottom = ctx.border && bottomEdge;
            slotSpec.visual = borderVis;
            if (paint.bg.a() > 0) slotSpec.draw = drawGridBg;
            if (ctx.border) slotSpec.drawOver = drawGridBorder;
        }
        WithSemantics(cellSem, [&] {
            node = Emit(slotSpec,
                        Modifier{}.fixedWidth(width).fixedHeight(ctx.rowHeight).padding(padding, 0.f)
                            .alignItems(Align::Center).justifyContent(justify),
                        [&] {
                            if (props.cellSlot(dataRow, col)) return;
                            CellVisual innerBase = ctx.cellBase;
                            innerBase.border = false;
                            innerBase.padding = 0.f;
                            cell.width = std::max(0.f, width - 2.f * padding);
                            cell.bg = Color(0u);
                            cell.indent = 0.f;
                            cell.borderLeft = false;
                            cell.borderRight = false;
                            cell.borderBottom = false;
                            emitCell(innerBase, cell);
                        });
        });
    }
    if (node.valid() && f.tip.open && f.tip.row == static_cast<int>(dataRow) && f.tip.col == static_cast<int>(col)) {
        *f.tipAnchor = node;
    }
}

// 单行：语义底色 + 窗口内的单元格；树形箭头的命中框交给共享 RowSink 行事件
void emitRow(const TableFrame& f, const std::shared_ptr<const RowSink>& sink, size_t viewRow,
             const ColumnWindow& win, const std::shared_ptr<const TableSpanPlan>& spans, float rowWidth,
             float xOrigin) {
    const TableCtx& ctx = f.ctx;
    const TableProps& props = ctx.props;
    const size_t row = ctx.plan.rowAt(viewRow);
    const int depth = ctx.plan.depthAt(viewRow);

    const RowStyle style = props.rowClassName ? rowStyleOf(props.rowClassName(row)) : RowStyle{};

    float treeEdge = 0.f;
    std::function<void()> onTreeToggle;
    if (ctx.plan.branchAt(viewRow) && ctx.treeHost < ctx.columns.size()) {
        const size_t treeVisual = ctx.layout.visualOfColumn(ctx.treeHost);
        const float indentStep = props.treeProps ? props.treeProps->indent : 16.f;
        const float arrowRight = ctx.layout.offsets[treeVisual] + ctx.cellPadding +
                                 static_cast<float>(depth) * indentStep + kArrowBox;
        if (arrowRight <= ctx.layout.rightOf(treeVisual)) {
            treeEdge = arrowRight;
            onTreeToggle = [expanded = f.expanded, row] { expanded.toggle(row); };
        }
    }

    const int activeRow = props.selectedRow >= 0 ? props.selectedRow
                                                 : (props.keyboardNavigation ? f.focusedRow : -1);
    const bool isSelected = activeRow >= 0 && static_cast<size_t>(activeRow) == row;
    auto visual = makeRowVisual(ctx.rowBase, props.striped && (row % 2) != 0, isSelected, style.bg,
                                ctx.border ? Color(0u) : ctx.rowHairline);
    if (f.rowDrag.active) {
        visual->dragging = (f.rowDrag.fromRow == static_cast<int>(row));
        // 源行紧邻前/后的无操作落点不画指示线，避免误导
        const bool isNoOpDrop =
            (f.rowDrag.insertBefore == f.rowDrag.fromRow || f.rowDrag.insertBefore == f.rowDrag.fromRow + 1);
        if (!isNoOpDrop) {
            visual->dropBefore = (f.rowDrag.insertBefore == static_cast<int>(viewRow));
            visual->dropAfter =
                (viewRow + 1 == ctx.plan.size && f.rowDrag.insertBefore == static_cast<int>(ctx.plan.size));
        }
    }

    Semantics rowSem;
    rowSem.role = Role::Row;
    rowSem.selectable = props.onRowClick != nullptr || props.selectedRow >= 0 || props.keyboardNavigation;
    rowSem.selected = isSelected;
    rowSem.setSize = static_cast<int32_t>(props.rowCount);
    rowSem.posInSet = static_cast<int32_t>(row) + 1;
    if (props.onRowClick) {
        auto onRowClick = props.onRowClick;
        rowSem.select = [onRowClick, row] { onRowClick(row); };
        rowSem.invoke = rowSem.select;
    }

    EmitSpec spec = specOf(LayoutKind::Row);
    spec.visual = visual;
    spec.draw = drawRow;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.semantics = &rowSem;
    spec.onEvent = table_ops::makeRowEvents(sink, viewRow, row, xOrigin, treeEdge, onTreeToggle);
    Modifier rowMod = Modifier{}.fixedWidth(rowWidth).fixedHeight(ctx.rowHeight);
    if (props.onRowClick || props.onCellClick || f.rowDragEnabled) rowMod.cursorShape(CursorShape::Hand);
    Emit(spec, std::move(rowMod), [&] {
        if (!spans->active) {
            emitWindowed(win, [&](size_t col) { emitBodyCell(f, viewRow, row, depth, col, style, nullptr); });
            return;
        }
        // 合并单元格：按区间切分后逐个发射，被覆盖的格子不再产生内容
        if (win.leftPad > 0.f) Box(Modifier{}.fixedWidth(win.leftPad));
        for (const SpanCell& cell : spans->row(viewRow - f.rows.first)) {
            emitBodyCell(f, viewRow, row, depth, cell.first, style, &cell);
        }
        if (win.rightPad > 0.f) Box(Modifier{}.fixedWidth(win.rightPad));
    });
}

// 展开行：紧跟在数据行下方，占满整行宽度、高度固定，内容由调用方在 expandSlot 里自绘
void emitExpandedRow(const TableFrame& f, size_t row, float width, bool leftEdge, bool rightEdge) {
    const TableCtx& ctx = f.ctx;
    const std::function<void(size_t)>& expandSlot = ctx.props.expandSlot;
    auto borderVis = std::make_shared<GridBorderVisual>();
    borderVis->color = ctx.border ? ctx.borderColor : ctx.rowHairline;
    borderVis->left = ctx.border && leftEdge;
    borderVis->right = ctx.border && rightEdge;
    borderVis->bottom = true;
    EmitSpec spec = specOf(LayoutKind::Column);
    spec.visual = borderVis;
    spec.drawOver = drawGridBorder;
    spec.hitTestable = false;
    Emit(spec, Modifier{}.fixedWidth(width).fixedHeight(f.expandHeight).background(Tok::color(Tk::kColorBgPage)), [&] {
        if (expandSlot) expandSlot(row);
    });
}

// 汇总行：固定表尾，不参与纵向滚动；rows 是当前可见行，虚拟滚动下不做全表扫描
void emitSummaryRow(const TableFrame& f, const ColumnWindow& win, float width) {
    const TableCtx& ctx = f.ctx;
    const std::vector<size_t>& rows = *f.summaryRows;
    auto borderVis = std::make_shared<GridBorderVisual>();
    borderVis->color = ctx.border ? ctx.borderColor : ctx.rowHairline;
    borderVis->top = true;
    EmitSpec spec = specOf(LayoutKind::Row);
    spec.visual = borderVis;
    spec.drawOver = drawGridBorder;
    spec.hitTestable = false;
    Modifier m = Modifier{}.fixedWidth(width).fixedHeight(ctx.rowHeight).background(ctx.headerBg);
    Emit(spec, std::move(m), [&] {
        emitWindowed(win, [&](size_t visual) {
            const size_t col = ctx.layout.columnOf(visual);
            CellSpec cell{ .text = ctx.props.summaryMethod
                                      ? ctx.props.summaryMethod(static_cast<int>(col), rows)
                                      : std::wstring{},
                           .width = ctx.layout.widths[visual],
                           .height = ctx.rowHeight,
                           .font = &ctx.summaryFont,
                           .color = ctx.bodyColor,
                           .align = ctx.columns[col].align,
                           .borderLeft = visual == 0 };
            emitCell(ctx.cellBase, cell);
        });
    });
}

void emitBodyScroll(const TableFrame& f, const ColumnWindow& win, const std::shared_ptr<const TableSpanPlan>& spans,
                    float width, float xOrigin, State<float> heightState);

// 表头样式：叶子层与组头层共用同一套格子基座，只是字体与高度不同
HeaderStyle headerStyleOf(const TableCtx& ctx) {
    HeaderStyle style;
    style.base = ctx.cellBase;
    style.base.font = ctx.headerFont;
    style.groupBase = ctx.cellBase;
    style.groupBase.font = ctx.headerFont;
    style.bg = ctx.headerBg;
    style.text = ctx.headerColor;
    style.activeText = ctx.sortActive;
    style.indicator = ctx.sortActive;
    style.leafHeight = ctx.headerHeight;
    style.groupHeight = ctx.groupHeight;
    return style;
}

// 表头 + 行体 + 汇总行：主层与固定层共用同一套列；heightState 只是行体视口回写的订阅者
void emitColumns(const TableFrame& f, const ColumnWindow& win, float width, float xOrigin, bool grow,
                 State<float> heightState) {
    const TableCtx& ctx = f.ctx;
    const TableProps& props = ctx.props;
    Modifier m = Modifier{}.fixedWidth(width);
    if (grow) m.growWeight(1.f);
    Column(std::move(m), [&] {
        if (props.showHeader) {
            const SelectionSummary& sum = f.selectionSummary;
            HeaderInput header{ props, ctx.columns, f.layout, f.flags, *f.headerPlan };
            header.style = headerStyleOf(ctx);
            header.states = HeaderStates{ f.states.internalWidths, f.states.resize, f.states.drag,
                                          f.states.filterPanel, f.states.filterValues };
            header.window = win;
            header.width = width;
            header.xOrigin = xOrigin;
            header.checked = sum.selectable > 0 && sum.selected == sum.selectable;
            header.indeterminate = sum.selected > 0 && sum.selected < sum.selectable;
            header.selectDisabled = sum.selectable == 0;
            header.toggleAll = [selection = f.selection, sum, selectable = props.isRowSelectable,
                                indeterminate = props.selectOnIndeterminate, rowCount = props.rowCount](bool) {
                toggleAllRows(rowCount, selectable, indeterminate, selection, sum);
            };
            header.reorder = f.reorder;
            emitHeader(header);
            // 网格线模式下表头底边由单元格自己画，再补分隔线会变成 2px
            if (!ctx.border) {
                Box(Modifier{}.fixedWidth(width).fixedHeight(ctx.borderWidth).background(Tok::color(Tk::kTableBorder)));
            }
        }
        // 没有数据时用空态占住行体那块地方，表头照旧显示
        if (ctx.plan.size == 0) {
            emitTableEmptyState(props, ctx.border, ctx.borderColor, width, win.first == 0,
                                win.last == ctx.layout.count());
            return;
        }
        // 合并单元格按当前层的列窗口切分：共享懒推进前缀缓存，跨窗口保留真实合并起点
        const auto spans = std::make_shared<const TableSpanPlan>(
            buildSpanPlan(TableSpanInput{ props, ctx.plan, ctx.layout, f.rows, win,
                                          f.spanCache, f.trustSpanUnchanged }));
        emitBodyScroll(f, win, spans, width, xOrigin, heightState);
        if (props.showSummary) emitSummaryRow(f, win, width);
    });
}

// 行体：纵向虚拟窗口只发射 [first, last)，首尾占位把内容总高补齐（11 §5）。
// 横向偏移由外层滚动施加，本节点宽度固定为内容总宽；滚动条由视口右缘的独立节点承担
void emitBodyScroll(const TableFrame& f, const ColumnWindow& win, const std::shared_ptr<const TableSpanPlan>& spans,
                    float width, float xOrigin, State<float> heightState) {
    const TableCtx& ctx = f.ctx;
    const bool leftEdge = win.first == 0;
    const bool rightEdge = win.last == ctx.layout.count();
    EmitSpec spec = specOf(LayoutKind::Scroll);
    if (heightState.valid() || ctx.border) {
        auto probe = makeProbe(State<float>{}, heightState);
        if (ctx.border) {
            probe->borderColor = ctx.borderColor;
            probe->borderTop = !ctx.props.showHeader;
            probe->borderBottom = !ctx.props.showSummary && (ctx.plan.contentHeight > f.bodyViewport + 0.5f);
            probe->borderLeft = ctx.props.showSummary && leftEdge;
            probe->borderRight = ctx.props.showSummary && rightEdge;
            spec.drawOver = drawProbeBorder;
        }
        spec.visual = probe;
        if (heightState.valid()) spec.draw = drawProbe;
    }
    spec.scroll.axis = Orientation::Vertical;
    spec.scroll.offset = f.scroll;
    spec.scroll.contentExtent = ctx.plan.contentHeight;
    spec.scroll.showBar = false;
    spec.scroll.onScroll = [state = f.states.scrollY, controlled = f.scrollControlled,
                            onScroll = ctx.props.onScroll, tipState = f.states.tip](float value) {
        closeTip(tipState);  // 滚动后单元格换位，提示立即收起
        if (controlled) {
            if (onScroll) onScroll(value);
        } else {
            state.set(value);
        }
    };
    const TableRowPlan::Window rows = f.rows;
    const auto layerSink = buildLayerRowSink(f, spans);
    NodeRef bodyNode = Emit(spec, Modifier{}.fixedWidth(width).growWeight(1.f), [&] {
        Column(Modifier{}.fixedWidth(width), [&] {
            if (rows.first > 0) Box(Modifier{}.fixedHeight(ctx.plan.topOf(rows.first)));
            for (size_t i = rows.first; i < rows.last; ++i) {
                // Key 保住行身份：窗口滚动时同一行仍落在同一节点上
                Key(static_cast<uint64_t>(ctx.plan.rowAt(i)) + 1,
                    [&] { emitRow(f, layerSink, i, win, spans, width, xOrigin); });
                if (ctx.plan.slotOpen(i)) emitExpandedRow(f, ctx.plan.rowAt(i), width, leftEdge, rightEdge);
            }
            const float tail = ctx.plan.contentHeight - ctx.plan.topOf(rows.last);
            if (rows.last < ctx.plan.size && tail > 0.f) Box(Modifier{}.fixedHeight(tail));
        });
    });
    if (heightState.valid() && f.bodyRef) *f.bodyRef = bodyNode;
}

// 横向滚动区：表头 + 行体 + 汇总行一起横移，纵向滚动只发生在行体
void emitScrollArea(const TableFrame& f) {
    const TableCtx& ctx = f.ctx;
    EmitSpec spec = specOf(LayoutKind::Scroll);
    spec.visual = makeProbe(f.states.viewportWidth, State<float>{});
    spec.draw = drawProbe;
    spec.scroll.axis = Orientation::Horizontal;
    spec.scroll.offset = f.scrollX;
    spec.scroll.contentExtent = ctx.layout.contentWidth;
    spec.scroll.onScroll = [state = f.states.scrollX](float value) { state.set(value); };
    Emit(spec, Modifier{}.growWeight(1.f), [&] {
        emitColumns(f, f.window, ctx.layout.contentWidth, 0.f, false, f.states.viewportHeight);
    });
}

// 固定列层：不随横向滚动移动，压在被滚走的列上（因此需要不透明底）
void emitFixedLayer(const TableFrame& f, bool left) {
    const TableCtx& ctx = f.ctx;
    const TableLayout& layout = ctx.layout;
    const float width = left ? layout.leftWidth : layout.rightWidth;
    ColumnWindow win;
    win.first = left ? 0 : layout.rightBegin;
    win.last = left ? layout.leftCount : layout.count();
    const float headerSep = ctx.border ? 0.f : ctx.borderWidth;
    const float headPart = ctx.props.showHeader ? ctx.headerTotalHeight + headerSep : 0.f;
    const float summaryPart = ctx.props.showSummary ? ctx.rowHeight : 0.f;
    Modifier layer = Modifier{}.fixedWidth(width)
                          .fixedHeight(headPart + f.bodyViewport + summaryPart)
                          .alignItems(left ? Align::Start : Align::End)
                          .background(ctx.cardBg);
    EmitSpec spec = specOf(LayoutKind::Column);
    spec.hitTestable = false;
    if (!left && ctx.border) {
        auto borderVis = std::make_shared<GridBorderVisual>();
        borderVis->color = ctx.borderColor;
        borderVis->left = true;
        spec.visual = borderVis;
        spec.drawOver = drawGridBorder;
    }
    Emit(spec, std::move(layer), [&] { emitColumns(f, win, width, layout.offsets[win.first], true, State<float>{}); });
}

// 纵向滚动条：横向滚动会把行体自带的滚动条带出视口，这里在视口右缘放一个只有滚动条的空节点，
// 与行体共用偏移、内容总高与回调，拖动 / 滚轮行为与普通滚动容器一致
void emitScrollBarStub(const TableFrame& f, float top) {
    EmitSpec spec = specOf(LayoutKind::Scroll);
    spec.scroll.axis = Orientation::Vertical;
    spec.scroll.offset = f.scroll;
    spec.scroll.contentExtent = f.ctx.plan.contentHeight;
    spec.scroll.onScroll = [state = f.states.scrollY, controlled = f.scrollControlled,
                            onScroll = f.ctx.props.onScroll, tipState = f.states.tip](float value) {
        closeTip(tipState);
        if (controlled) {
            if (onScroll) onScroll(value);
        } else {
            state.set(value);
        }
    };
    Modifier m = Modifier{}.fixedWidth(kBarStubWidth).fixedHeight(f.bodyViewport).alignItems(Align::End)
                      .margin(Edges{ 0.f, top, 0.f, 0.f });
    Emit(spec, std::move(m));
}

}  // namespace

void Table(const TableProps& props, Modifier m) {
    static const std::vector<TableColumn> kNoColumns;
    static const std::vector<std::vector<std::wstring>> kNoFilters;
    const std::vector<TableColumn>& columns = props.columns ? *props.columns : kNoColumns;
    const size_t columnCount = columns.size();
    const bool scrollControlled = props.scrollOffset >= 0.f;
    const float rowHeight = props.rowHeight > 0.f ? props.rowHeight : Tok::number(Tk::kTableRowHeight);
    const float expandHeight = props.expandHeight > 0.f ? props.expandHeight : kExpandRowHeight;

    // 状态按固定顺序申请：纵向偏移、横向偏移、视口宽、行体视口高、提示、列宽、拖拽、筛选面板、
    // 筛选值、双击判定、列顺序、展开保持；位置一经确定不再插入，保证组件重组合时槽位对得上
    auto internalExpanded = UseState<std::vector<size_t>>(std::vector<size_t>{});
    auto internalSelection = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{});
    auto internalOrder = UseState<std::vector<int>>(std::vector<int>{});
    auto preserveState = UseState<ExpandPreserve>(ExpandPreserve{});
    TableStates states;
    states.scrollY = UseState<float>(0.f);
    states.scrollX = UseState<float>(0.f);
    states.viewportWidth = UseState<float>(0.f);
    states.viewportHeight = UseState<float>(0.f);
    states.tip = UseState<TableTipState>(TableTipState{});
    states.internalWidths = UseState<std::vector<float>>(std::vector<float>{});
    states.resize = UseState<TableResizeState>(TableResizeState{});
    states.drag = UseState<TableColumnDrag>(TableColumnDrag{});
    states.filterPanel = UseState<TableFilterPanel>(TableFilterPanel{});
    states.filterValues = UseState<std::vector<std::vector<std::wstring>>>(std::vector<std::vector<std::wstring>>{});
    states.click = UseState<TableClickState>(TableClickState{});
    states.edit = UseState<TableEditState>(TableEditState{});
    states.rowDrag = UseState<TableRowDrag>(TableRowDrag{});
    states.focusedRow = UseState<int>(-1);
    auto defaultSortSent = UseState<int>(0);
    auto bodyRef = UseMemo<std::shared_ptr<NodeRef>>(1u, [] { return std::make_shared<NodeRef>(); });
    auto rowPress = UseMemo<std::shared_ptr<TableRowPress>>(2u, [] { return std::make_shared<TableRowPress>(); });

    if (!defaultSortSent.get() && props.defaultSortCol >= 0 && props.onSortChange) {
        defaultSortSent.set(1);
        props.onSortChange(props.defaultSortCol, props.defaultSortOrder);
    }

    ExpandHandle expanded;
    expanded.controlledRows = props.expandedRows;
    expanded.internal = internalExpanded;
    expanded.rows = props.expandedRows ? *props.expandedRows : internalExpanded.get();
    expanded.onChange = props.onExpandChange;
    expanded.tree = props.treeProps;
    if (props.preserveExpanded && props.rowId && !props.expandedRows) {
        // 数据刷新后保持展开：下标集合没变而行键变了，说明换了一批数据，按旧行键重新定位
        // 行键按当前行数取值：数据变短时越界的展开行直接丢掉
        auto keysOf = [rowId = props.rowId, rowCount = props.rowCount](const std::vector<size_t>& rows) {
            std::vector<std::wstring> keys;
            keys.reserve(rows.size());
            for (size_t row : rows) {
                if (row < rowCount) keys.push_back(rowId(row));
            }
            return keys;
        };
        const ExpandPreserve prev = preserveState.get();
        std::vector<size_t> rows = expanded.rows;
        std::vector<std::wstring> keys = keysOf(rows);
        if (prev.rows == rows && keys != prev.keys) {
            rows.clear();
            for (size_t row = 0; row < props.rowCount; ++row) {
                const std::wstring key = props.rowId(row);
                if (std::find(prev.keys.begin(), prev.keys.end(), key) != prev.keys.end()) rows.push_back(row);
            }
            keys = keysOf(rows);
            internalExpanded.set(rows);
        }
        if (rows != prev.rows || keys != prev.keys) preserveState.set(ExpandPreserve{ rows, keys });
        expanded.rows = rows;
    }

    // 筛选值按列下标对齐：比列数长说明是上一份列定义留下的，直接忽略
    const std::vector<std::vector<std::wstring>>& filters =
        states.filterValues.get().size() <= columnCount ? states.filterValues.get() : kNoFilters;
    const TableRowPlan plan =
        buildRowPlan(TableRowInput{ props, columns, filters, expanded.rows, rowHeight, expandHeight });
    // 列顺序：受控 columnOrder 优先，其次内部拖拽结果，最后退回列定义顺序
    const std::vector<int>& orderState = internalOrder.get();
    const std::vector<size_t> order = buildColumnOrder(columns, props.columnOrder ? props.columnOrder : &orderState);
    auto layout = std::make_shared<const TableLayout>(
        buildTableLayout(columns, order, props.widths, states.internalWidths.get(), states.viewportWidth.get()));
    auto headerPlan = std::make_shared<const HeaderPlan>(buildHeaderPlan(columns, props.headerGroups, order));
    const TableCtx ctx = makeTableCtx(props, columns, *layout, plan, rowHeight, headerPlan->depth());

    // 滚动偏移钳到内容范围：列宽 / 行数变化后不残留越界位置
    const float bodyViewport = states.viewportHeight.get();
    const float maxScroll = std::max(0.f, plan.contentHeight - bodyViewport);
    const float scroll = std::clamp(scrollControlled ? props.scrollOffset : states.scrollY.get(), 0.f, maxScroll);
    const float maxScrollX = std::max(0.f, layout->contentWidth - states.viewportWidth.get());
    const float scrollX = std::clamp(states.scrollX.get(), 0.f, maxScrollX);
    const bool coverLeft =
        plan.size > 0 && scrollX > 0.5f && layout->leftWidth > 0.f && layout->leftCount < layout->count();
    const bool coverRight = plan.size > 0 && layout->rightWidth > 0.f && scrollX < maxScrollX - 0.5f;

    const uint32_t scrollInteractSlots[10] = {
        states.scrollY.slotIndex(), states.scrollX.slotIndex(),
        states.viewportWidth.slotIndex(), states.viewportHeight.slotIndex(),
        states.tip.slotIndex(), states.internalWidths.slotIndex(),
        states.resize.slotIndex(), states.click.slotIndex(),
        states.rowDrag.slotIndex(), states.focusedRow.slotIndex()
    };
    const bool pureViewInteract = el::detail::isRecomposeOnlyFromSlots(scrollInteractSlots, 10);

    struct TableRuntimeCache {
        SpanPrefixCache spanCache;
        // 选中快照缓存（纯滚动 / 交互时避免每帧重建 unordered_set 与拷贝大向量）
        bool selSnapValid = false;
        const std::vector<std::string>* selCtrlPtr = nullptr;
        size_t selCount = 0;
        uint64_t selDigest = 0;
        std::shared_ptr<const SelectionSnapshot> selSnap;

        // 全选统计缓存（避免含选择列的大表滚动时反复遍历 rowCount）
        bool sumValid = false;
        size_t sumRowCount = 0;
        uint64_t sumDataVer = 0;
        const SelectionSnapshot* sumSnapPtr = nullptr;
        bool sumHasSelectable = false;
        bool sumHasRowId = false;
        SelectionSummary summary{};
    };
    auto& runtimeCache = UseMemo<TableRuntimeCache>(0u, [] { return TableRuntimeCache{}; });

    auto hashWideVec = [](const std::vector<std::wstring>& vec) -> uint64_t {
        uint64_t h = 14695981039346656037ull;
        for (const auto& s : vec) {
            h ^= static_cast<uint64_t>(s.size());
            h *= 1099511628211ull;
            for (wchar_t ch : s) {
                h ^= static_cast<uint64_t>(ch);
                h *= 1099511628211ull;
            }
        }
        return h;
    };
    auto hashUtf8Vec = [](const std::vector<std::string>& vec) -> uint64_t {
        uint64_t h = 14695981039346656037ull;
        for (const auto& s : vec) {
            h ^= static_cast<uint64_t>(s.size());
            h *= 1099511628211ull;
            for (unsigned char ch : s) {
                h ^= static_cast<uint64_t>(ch);
                h *= 1099511628211ull;
            }
        }
        return h;
    };

    const bool hasSelectionColumn =
        std::any_of(columns.begin(), columns.end(), [](const TableColumn& c) { return c.selection; });
    SelectionHandle selection;
    selection.controlledIds = props.selectedIds;
    selection.internal = internalSelection;
    selection.idOf = [rowId = props.rowId](size_t row) { return rowId ? rowId(row) : std::to_wstring(row); };
    selection.onChange = props.onSelectionChange;
    if (hasSelectionColumn) {
        if (props.selectedIds) {
            const size_t cnt = props.selectedIds->size();
            const bool canSkipDigest = pureViewInteract && runtimeCache.selSnapValid &&
                                       runtimeCache.selCtrlPtr == props.selectedIds && runtimeCache.selCount == cnt;
            if (!canSkipDigest) {
                const uint64_t dig = hashUtf8Vec(*props.selectedIds);
                if (!runtimeCache.selSnapValid || runtimeCache.selCtrlPtr != props.selectedIds ||
                    runtimeCache.selCount != cnt || runtimeCache.selDigest != dig) {
                    runtimeCache.selSnap = makeSelectionSnapshot(wideIds(*props.selectedIds));
                    runtimeCache.selCtrlPtr = props.selectedIds;
                    runtimeCache.selCount = cnt;
                    runtimeCache.selDigest = dig;
                    runtimeCache.selSnapValid = true;
                }
            }
        } else {
            const std::vector<std::wstring>& cur = internalSelection.get();
            const size_t cnt = cur.size();
            const bool canSkipDigest = pureViewInteract && runtimeCache.selSnapValid &&
                                       runtimeCache.selCtrlPtr == nullptr && runtimeCache.selCount == cnt;
            if (!canSkipDigest) {
                const uint64_t dig = hashWideVec(cur);
                if (!runtimeCache.selSnapValid || runtimeCache.selCtrlPtr != nullptr ||
                    runtimeCache.selCount != cnt || runtimeCache.selDigest != dig) {
                    runtimeCache.selSnap = makeSelectionSnapshot(cur);
                    runtimeCache.selCtrlPtr = nullptr;
                    runtimeCache.selCount = cnt;
                    runtimeCache.selDigest = dig;
                    runtimeCache.selSnapValid = true;
                }
            }
        }
        selection.snapshot = runtimeCache.selSnap;
    }

    SelectionSummary summary{};
    if (hasSelectionColumn) {
        const bool hasSelFn = static_cast<bool>(props.isRowSelectable);
        const bool hasIdFn = static_cast<bool>(props.rowId);
        const bool canReuseSummary =
            runtimeCache.sumValid && runtimeCache.sumRowCount == props.rowCount &&
            runtimeCache.sumSnapPtr == selection.snapshot.get() &&
            runtimeCache.sumHasSelectable == hasSelFn && runtimeCache.sumHasRowId == hasIdFn &&
            ((props.dataVersion != 0 && runtimeCache.sumDataVer == props.dataVersion) || pureViewInteract);
        if (canReuseSummary) {
            summary = runtimeCache.summary;
        } else {
            summary = summarizeRows(props, selection);
            runtimeCache.summary = summary;
            runtimeCache.sumValid = true;
            runtimeCache.sumRowCount = props.rowCount;
            runtimeCache.sumDataVer = props.dataVersion;
            runtimeCache.sumSnapPtr = selection.snapshot.get();
            runtimeCache.sumHasSelectable = hasSelFn;
            runtimeCache.sumHasRowId = hasIdFn;
        }
    }

    auto flags = std::make_shared<const std::vector<ColumnFlag>>(buildColumnFlags(columns));
    TipTracker tracker;
    tracker.state = states.tip;
    tracker.layout = layout;
    tracker.flags = flags;
    tracker.text = [formatter = props.tooltipFormatter, cellText = props.cellText](size_t row, size_t col) {
        if (formatter) {
            std::wstring text = formatter(row, col);
            if (!text.empty()) return text;
        }
        return cellText ? cellText(row, col) : std::wstring{};
    };
    tracker.font = ctx.bodyFont;
    tracker.padding = ctx.cellPadding;
    tracker.enabled = props.showOverflowTooltip && !props.spanMethod;  // 合并格的文字跨多列，暂不提示

    // 表头拖动整列：受控时只回调，非受控同时记在组件内部
    auto reorder = [orderState = internalOrder, controlled = props.columnOrder != nullptr,
                    onChange = props.onColumnOrderChange](const std::vector<int>& next) {
        if (!controlled) orderState.set(next);
        if (onChange) onChange(next);
    };

    // 排序、列筛选或树表启用时自动禁用行拖拽，避免插入语义与视觉顺序错位
    const bool hasActiveFilter = std::any_of(filters.begin(), filters.end(),
                                             [](const auto& vals) { return !vals.empty(); });
    const bool rowDragEnabled = props.rowDraggable && props.sortOrder == SortOrder::None &&
                                !hasActiveFilter && !props.treeProps && props.rowCount > 1;

    auto planPtr = std::make_shared<const TableRowPlan>(plan);

    NodeRef tipAnchor;  // 本帧单元格节点：跨帧元素 id 会变，只在采集到锚点时发射提示
    TableFrame frame{ ctx };
    frame.layout = layout;
    frame.plan = planPtr;
    frame.flags = flags;
    frame.summaryRows = std::make_shared<const std::vector<size_t>>(props.showSummary
                                                                       ? visibleRowsOf(plan, scroll, bodyViewport)
                                                                       : std::vector<size_t>{});
    frame.selection = selection;
    frame.expanded = expanded;
    frame.selectionSummary = summary;
    frame.headerPlan = headerPlan;
    frame.reorder = reorder;
    frame.window = windowOf(*layout, scrollX, states.viewportWidth.get(), coverLeft, coverRight);
    frame.rows = plan.window(scroll, bodyViewport);
    frame.states = states;
    frame.expandHeight = expandHeight;
    frame.scroll = scroll;
    frame.scrollX = scrollX;
    frame.bodyViewport = bodyViewport;
    frame.scrollControlled = scrollControlled;
    frame.tip = states.tip.get();
    frame.edit = states.edit.get();
    frame.rowDrag = rowDragEnabled ? states.rowDrag.get() : TableRowDrag{};
    frame.focusedRow = props.keyboardNavigation ? states.focusedRow.get() : -1;
    frame.rowDragEnabled = rowDragEnabled;
    frame.bodyRef = bodyRef;
    frame.rowPress = rowPress;
    frame.editKinds.reserve(columns.size());
    for (const auto& col : columns) frame.editKinds.push_back(col.editKind);
    frame.tipAnchor = &tipAnchor;
    frame.tracker = tracker;
    frame.spanCache = &runtimeCache.spanCache;
    frame.trustSpanUnchanged = pureViewInteract;

    Semantics tableSem;
    tableSem.role = Role::Table;
    tableSem.focusable = props.keyboardNavigation;
    tableSem.rowCount = static_cast<int32_t>(props.rowCount);
    tableSem.colCount = static_cast<int32_t>(ctx.columns.size());

    EmitSpec root = specOf(LayoutKind::Column);
    root.focusable = props.keyboardNavigation;
    root.customFocusRing = true;  // 表格内由活动行指示焦点，外沿不再叠加根焦环
    root.semantics = &tableSem;
    if (props.keyboardNavigation) {
        root.onEvent = table_ops::makeTableKeyHandler(
            planPtr, states.edit, states.focusedRow, states.scrollY, props.selectedRow, rowHeight, bodyViewport,
            scroll, scrollControlled, props.onScroll, props.onRowClick, props.onRowActivate);
    }
    Emit(root, std::move(m), [&] {
        // 视口层：横向滚动的表头 + 行体 + 汇总行，两侧固定层与纵向滚动条压在上面
        EmitSpec view = specOf(LayoutKind::Stack);
        const bool scrollXActive = layout->contentWidth > states.viewportWidth.get() + 0.5f;
        const bool needLeftEdge = ctx.border && scrollXActive && scrollX > 0.5f && !coverLeft;
        const bool needRightEdge = ctx.border && scrollXActive && scrollX < maxScrollX - 0.5f && !coverRight;
        if (needLeftEdge || needRightEdge) {
            auto edgeVis = std::make_shared<GridBorderVisual>();
            edgeVis->color = ctx.borderColor;
            edgeVis->left = needLeftEdge;
            edgeVis->right = needRightEdge;
            const float headH = props.showHeader ? ctx.headerTotalHeight : 0.f;
            if (!props.showSummary && plan.size > 0 && bodyViewport > 0.f) {
                edgeVis->maxHeight = headH + std::min(bodyViewport, plan.contentHeight);
            }
            view.visual = edgeVis;
            view.drawOver = drawGridBorder;
        }
        Emit(view, Modifier{}.growWeight(1.f), [&] {
            emitScrollArea(frame);
            if (coverLeft) emitFixedLayer(frame, true);
            if (coverRight) emitFixedLayer(frame, false);
            if (plan.contentHeight > bodyViewport + 0.5f) {
                emitScrollBarStub(frame, props.showHeader ? ctx.headerTotalHeight + (ctx.border ? 0.f : ctx.borderWidth) : 0.f);
            }
        });
        if (props.append) props.append();
    });

    if (frame.tip.open && tipAnchor.valid()) emitOverflowTip(props, frame.tip, tipAnchor, ctx.bodyFont);
    if (states.filterPanel.get().col >= 0) {
        emitTableFilterPanel(columns, states.filterPanel, states.filterValues, props.onFilterChange);
    }
}

}  // namespace el::ui
