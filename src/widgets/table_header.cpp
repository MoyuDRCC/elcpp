// 表头与通用格子：一层表头 = 一行节点，组头层只画分组标题，叶子层承载排序 / 筛选 /
// 列宽拖拽 / 整列拖拽。表头宽度与列区间由 table_layout 给出，这里只发射与处理事件。
#include "table_header.h"

#include "el/widgets/interaction.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "el/widgets/toggle.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace el::ui {
namespace {

constexpr float kResizeHit = 6.f;       // 表头分隔线的拖拽命中宽度
constexpr float kDragThreshold = 4.f;   // 整列拖拽的启动阈值：小于此值仍是点击
constexpr float kFilterButton = 22.f;   // 表头筛选按钮宽度

EmitSpec headerSpec() {
    EmitSpec spec;
    spec.kind = ComponentKind::Table;
    spec.layout = LayoutKind::Row;
    return spec;
}

// 一层表头的可见格子：按窗口裁剪成连续区间，宽度取列宽之和，左右补占位对齐内容总宽
template <typename Fn>
void emitLevelCells(const HeaderInput& in, size_t level, Fn&& cell) {
    const TableLayout& layout = *in.layout;
    const ColumnWindow& win = in.window;
    if (win.leftPad > 0.f) Box(Modifier{}.fixedWidth(win.leftPad));
    for (const HeaderCell& group : in.plan.levels[level]) {
        if (group.last <= win.first || group.first >= win.last) continue;
        const size_t first = std::max(group.first, win.first);
        const size_t last = std::min(group.last, win.last);
        const float width = layout.rightOf(last - 1) - layout.offsets[first];
        cell(group, first, last, width);
    }
    if (win.rightPad > 0.f) Box(Modifier{}.fixedWidth(win.rightPad));
}

// 组头格：首列画左边线、格子右缘画列线，层与层之间用底边线分隔（网格线模式下由 base.border 接管）
void emitGroupCell(const HeaderInput& in, const HeaderCell& group, float width, bool leftEdge, bool rightEdge) {
    CellSpec spec{ .text = group.title ? *group.title : std::wstring{},
                   .width = width,
                   .height = in.style.groupHeight,
                   .color = in.style.text,
                   .align = Align::Center,
                   .header = true,
                   .borderLeft = leftEdge,
                   .borderRight = rightEdge,
                   .separator = !in.style.groupBase.border };
    emitCell(in.style.groupBase, spec);
}

// 筛选按钮：点击开合该列的筛选面板，面板贴着按钮下沿弹出
void emitFilterButton(const HeaderInput& in, size_t col, float width, float height) {
    const auto panel = in.states.panel;
    const int index = static_cast<int>(col);
    const std::vector<std::vector<std::wstring>>& chosen = in.states.filters.peek();
    const bool active = static_cast<size_t>(index) < chosen.size() && !chosen[static_cast<size_t>(index)].empty();
    EmitSpec spec = headerSpec();
    spec.layout = LayoutKind::Stack;
    spec.hitTestable = true;
    spec.onEvent = [panel, index](Event& e) {
        if (e.type == EventType::PointerDown && e.button == 0) {
            e.stop();
            return true;
        }
        if (e.type != EventType::PointerUp || e.button != 0 || !e.insideBounds()) return false;
        TableFilterPanel next = panel.peek();
        if (next.col == index) {
            next.col = -1;
        } else {
            next.col = index;
            next.at = Point{ e.bounds.x, e.bounds.bottom() };
        }
        panel.set(std::move(next));
        e.stop();
        return true;
    };
    Modifier m = Modifier{}.fixedWidth(width).fixedHeight(height).alignItems(Align::Center)
                      .justifyContent(Justify::Center).cursorShape(CursorShape::Hand);
    Emit(spec, std::move(m), [&] {
        Icon(IconProps{ .size = Tok::number(Tk::kIconSm),
                        .color = active ? Tk::kColorPrimary : Tk::kColorTextPlaceholder,
                        .name = L"filter" });
    });
}

// 叶子表头格：多选列是全选框，展开列留空，其余画标题与排序三角（可筛选列末尾带按钮）
void emitLeafCell(const HeaderInput& in, size_t visual, float width) {
    const TableLayout& layout = *in.layout;
    const size_t col = layout.columnOf(visual);
    const TableColumn& column = in.columns[col];
    const float height = in.style.leafHeight;
    const bool bordered = in.style.base.border;
    const Color borderColor = bordered ? in.style.base.borderColor : Color(0u);
    const bool leftEdge = visual == 0;
    if (column.selection) {
        emitCheckCell(width, height, in.checked, in.indeterminate, in.selectDisabled, in.toggleAll,
                      borderColor, leftEdge, bordered, bordered);
        return;
    }
    if (column.expand) {
        if (!bordered) {
            Box(Modifier{}.fixedWidth(width).fixedHeight(height));
            return;
        }
        auto borderVis = std::make_shared<table_visual::GridBorderVisual>();
        borderVis->color = borderColor;
        borderVis->left = leftEdge;
        borderVis->right = true;
        borderVis->bottom = true;
        EmitSpec spec;
        spec.kind = ComponentKind::Table;
        spec.layout = LayoutKind::Leaf;
        spec.visual = borderVis;
        spec.drawOver = table_visual::drawGridBorder;
        spec.hitTestable = false;
        Emit(spec, Modifier{}.fixedWidth(width).fixedHeight(height));
        return;
    }
    const bool filterable = (*in.flags)[col].filterable;
    const SortOrder order = in.props.sortCol == static_cast<int>(col) ? in.props.sortOrder : SortOrder::None;
    CellSpec spec{ .text = column.title,
                   .width = std::max(0.f, width - (filterable ? kFilterButton : 0.f)),
                   .height = height,
                   .color = order != SortOrder::None ? in.style.activeText : in.style.text,
                   .align = column.align,
                   .header = true,
                   .sortable = column.sortable,
                   .sortOrder = order,
                   .borderLeft = !filterable && leftEdge,
                   .borderRight = !filterable,
                   .borderBottom = !filterable };
    if (!filterable) {
        emitCell(in.style.base, spec);
        return;
    }
    // 可筛选列：标题格与筛选按钮同属一列，网格线画在整列外框上避免中间多出竖线
    EmitSpec wrap = headerSpec();
    wrap.hitTestable = false;
    if (bordered) {
        auto borderVis = std::make_shared<table_visual::GridBorderVisual>();
        borderVis->color = borderColor;
        borderVis->left = leftEdge;
        borderVis->right = true;
        borderVis->bottom = true;
        wrap.visual = borderVis;
        wrap.drawOver = table_visual::drawGridBorder;
    }
    Emit(wrap, Modifier{}.fixedWidth(width).fixedHeight(height), [&] {
        emitCell(in.style.base, spec);
        emitFilterButton(in, col, kFilterButton, height);
    });
}

// 表头事件共用部分：按指针内容坐标落到列（视觉位 → 列定义下标），
// 分隔线命中改宽，格内按住拖动则换列
struct HeaderSink {
    std::shared_ptr<const TableLayout> layout;
    std::shared_ptr<const std::vector<ColumnFlag>> flags;
    std::function<void(int)> headerClick;
    std::function<void(int, Point)> headerMenu;
    std::function<void(int, SortOrder)> onSort;
    std::function<void(int, float)> onResize;
    std::function<void(const std::vector<int>&)> reorder;
    const std::vector<float>* userWidths = nullptr;
    State<TableResizeState> resize;
    State<TableColumnDrag> drag;
    State<std::vector<float>> widths;
    int sortCol = -1;
    SortOrder sortOrder = SortOrder::None;

    // 改宽：受控宽度表由调用方回写，非受控记在组件内部（都按列定义下标存）
    void applyWidth(int col, float width) const {
        if (!userWidths || userWidths->size() != layout->count()) {
            std::vector<float> next = widths.peek();
            if (next.size() != layout->count()) next.assign(layout->count(), 0.f);
            next[static_cast<size_t>(col)] = width;
            widths.set(std::move(next));
        }
        if (onResize) onResize(col, width);
    }
    int dividerAt(float x) const {
        const int visual = layout->dividerAt(x, kResizeHit);
        return visual >= 0 && (*flags)[layout->columnOf(static_cast<size_t>(visual))].resizable ? visual : -1;
    }
    // 插入位置指示线：落在指针所在列的左半边还是右半边
    float dropLine(float x) const {
        const int visual = layout->columnAt(x);
        if (visual < 0) return -1.f;
        const size_t index = static_cast<size_t>(visual);
        return x < layout->offsets[index] + layout->widths[index] * 0.5f ? layout->offsets[index]
                                                                         : layout->rightOf(index);
    }
    // 提交换列：跳过被拖列后按插入位置重排，回报列定义下标顺序
    void dropAt(float x, int from) const {
        const size_t count = layout->count();
        size_t target = 0;
        for (size_t visual = 0; visual < count; ++visual) {
            if (static_cast<int>(visual) == from) continue;
            if (x > layout->offsets[visual] + layout->widths[visual] * 0.5f) ++target;
        }
        std::vector<int> order;
        order.reserve(count);
        for (size_t visual = 0; visual < count; ++visual) {
            if (static_cast<int>(visual) != from) order.push_back(static_cast<int>(layout->columnOf(visual)));
        }
        order.insert(order.begin() + static_cast<std::ptrdiff_t>(target),
                     static_cast<int>(layout->columnOf(static_cast<size_t>(from))));
        if (reorder) reorder(order);
    }
};

EventFn makeHeaderEvents(std::shared_ptr<const HeaderSink> sink, float xOrigin) {
    return [sink, xOrigin](Event& e) -> bool {
        const TableResizeState resizing = sink->resize.peek();
        const TableColumnDrag drag = sink->drag.peek();
        const float x = e.pos.x + xOrigin;
        if (e.type == EventType::PointerMove) {
            if (resizing.col >= 0) {
                sink->applyWidth(resizing.col, std::max(kMinColumnWidth, resizing.originWidth +
                                                                           (e.windowPos.x - resizing.originX)));
                return true;
            }
            if (drag.from >= 0) {
                if (std::fabs(e.windowPos.x - drag.originX) < kDragThreshold) return true;
                TableColumnDrag next = drag;
                next.dropX = sink->dropLine(x);
                sink->drag.set(next);
                return true;
            }
            const int visual = sink->layout->columnAt(x);
            const bool sortable = visual >= 0 && (*sink->flags)[sink->layout->columnOf(static_cast<size_t>(visual))].sortable;
            window().setCursor(sink->dividerAt(x) >= 0 ? CursorShape::SizeWE
                                                       : (sortable ? CursorShape::Hand : CursorShape::Arrow));
            return false;
        }
        if (e.type == EventType::PointerLeave) {
            if (drag.from >= 0 && drag.dropX < 0.f) sink->drag.set(TableColumnDrag{});
            return false;
        }
        if (e.type == EventType::PointerDown) {
            if (e.button == 1) {
                const int visual = sink->layout->columnAt(x);
                if (visual >= 0 && sink->headerMenu) {
                    sink->headerMenu(static_cast<int>(sink->layout->columnOf(static_cast<size_t>(visual))),
                                     e.windowPos);
                }
                e.stop();
                return true;
            }
            if (e.button != 0) return false;
            const int divider = sink->dividerAt(x);
            if (divider >= 0) {
                sink->resize.set(TableResizeState{ static_cast<int>(sink->layout->columnOf(static_cast<size_t>(divider))),
                                                   e.windowPos.x, sink->layout->widths[static_cast<size_t>(divider)] });
                e.stop();
                return true;
            }
            // 整列拖拽的候选：拖动超过阈值才换列，否则抬起时仍按普通表头点击处理
            const int visual = sink->layout->columnAt(x);
            if (!sink->reorder || visual < 0) return false;
            sink->drag.set(TableColumnDrag{ visual, e.windowPos.x, -1.f });
            e.stop();
            return true;
        }
        if (e.type != EventType::PointerUp) return false;
        if (resizing.col >= 0) {
            sink->resize.set(TableResizeState{});
            e.stop();
            return true;
        }
        if (drag.from >= 0) {
            const bool moved = drag.dropX >= 0.f;
            sink->drag.set(TableColumnDrag{});
            if (moved) {
                sink->dropAt(x, drag.from);
                e.stop();
                return true;
            }
        }
        if (e.button != 0 || !e.insideBounds()) return false;
        const int visual = sink->layout->columnAt(x);
        if (visual < 0) return false;
        const int col = static_cast<int>(sink->layout->columnOf(static_cast<size_t>(visual)));
        if (sink->headerClick) sink->headerClick(col);
        if ((*sink->flags)[static_cast<size_t>(col)].sortable && sink->onSort) {
            SortOrder next = SortOrder::Asc;
            if (sink->sortCol == col && sink->sortOrder == SortOrder::Asc) next = SortOrder::Desc;
            else if (sink->sortCol == col && sink->sortOrder == SortOrder::Desc) next = SortOrder::None;
            sink->onSort(next == SortOrder::None ? -1 : col, next);
        }
        e.stop();
        return true;
    };
}

}  // namespace

NodeRef emitCell(const table_visual::CellVisual& base, const CellSpec& spec) {
    auto visual = std::make_shared<table_visual::CellVisual>(base);
    visual->text = spec.text;
    if (spec.font) visual->font = *spec.font;
    visual->color = spec.color;
    visual->bg = spec.bg;
    visual->align = spec.align;
    visual->header = spec.header;
    visual->sortable = spec.sortable;
    visual->sortOrder = spec.sortOrder;
    visual->indent = spec.indent;
    visual->arrow = spec.arrow;
    visual->arrowOpen = spec.arrowOpen;
    visual->arrowSlot = spec.arrowSlot;
    visual->borderTop = spec.borderTop;
    visual->borderLeft = spec.borderLeft;
    visual->borderRight = spec.borderRight;
    visual->borderBottom = spec.borderBottom;
    visual->separator = spec.separator;

    EmitSpec node;
    node.kind = ComponentKind::Text;
    if (spec.header && spec.sortable) node.interactionPaint = InteractionPaintPolicy::Animated;
    node.visual = visual;
    node.measure = table_visual::measureCell;
    node.draw = table_visual::drawCell;
    node.hitTestable = spec.sortable;
    Modifier m = Modifier{}.fixedWidth(spec.width).fixedHeight(spec.height);
    if (spec.sortable) {
        // 只为让表头格子成为指针目标（悬停底色）与手形光标：点击继续冒泡到表头行
        node.onEvent = [](Event&) { return false; };
        m.cursorShape(CursorShape::Hand);
    }
    return Emit(node, std::move(m));
}

void emitCheckCell(float width, float height, bool checked, bool indeterminate, bool disabled,
                   std::function<void(bool)> onChange, Color borderColor,
                   bool borderLeft, bool borderRight, bool borderBottom) {
    EmitSpec spec = headerSpec();
    spec.hitTestable = false;
    if (borderColor.a() > 0 && (borderLeft || borderRight || borderBottom)) {
        auto borderVis = std::make_shared<table_visual::GridBorderVisual>();
        borderVis->color = borderColor;
        borderVis->left = borderLeft;
        borderVis->right = borderRight;
        borderVis->bottom = borderBottom;
        spec.visual = borderVis;
        spec.drawOver = table_visual::drawGridBorder;
    }
    Emit(spec,
         Modifier{}.fixedWidth(width).fixedHeight(height).alignItems(Align::Center).justifyContent(Justify::Center),
         [&] {
             Checkbox(CheckboxProps{ .checked = checked, .indeterminate = indeterminate, .disabled = disabled,
                                     .onChange = std::move(onChange) });
         });
}

void emitHeader(const HeaderInput& in) {
    const HeaderPlan& plan = in.plan;
    if (plan.depth() == 0) return;
    // 组头层：只有分组标题，不参与排序与点击
    for (size_t level = 0; level + 1 < plan.depth(); ++level) {
        auto visual = std::make_shared<table_visual::HeaderVisual>();
        visual->bg = in.style.bg;
        visual->indicatorColor = in.style.indicator;
        if (level == 0 && in.style.groupBase.border) {
            visual->borderTop = true;
            visual->borderColor = in.style.groupBase.borderColor;
        }
        EmitSpec spec = headerSpec();
        spec.visual = visual;
        spec.draw = table_visual::drawHeader;
        if (visual->borderTop) spec.drawOver = table_visual::drawHeaderOver;
        spec.hitTestable = false;
        Emit(spec, Modifier{}.fixedWidth(in.width).fixedHeight(in.style.groupHeight), [&] {
            emitLevelCells(in, level, [&](const HeaderCell& group, size_t first, size_t last, float width) {
                emitGroupCell(in, group, width, group.first == 0 && first == 0, group.last == last);
            });
        });
    }

    // 叶子层：排序三角 / 筛选按钮 / 列宽拖拽 / 整列拖拽都挂在这一行
    auto sink = std::make_shared<HeaderSink>();
    sink->layout = in.layout;
    sink->flags = in.flags;
    sink->headerClick = in.props.onHeaderClick;
    sink->headerMenu = in.props.onHeaderContextMenu;
    sink->onSort = in.props.onSortChange;
    sink->onResize = in.props.onColumnResize;
    sink->reorder = in.reorder;
    sink->userWidths = in.props.widths;
    sink->resize = in.states.resize;
    sink->drag = in.states.drag;
    sink->widths = in.states.widths;
    sink->sortCol = in.props.sortCol;
    sink->sortOrder = in.props.sortOrder;

    auto visual = std::make_shared<table_visual::HeaderVisual>();
    visual->bg = in.style.bg;
    visual->indicatorColor = in.style.indicator;
    if (plan.depth() == 1 && in.style.base.border) {
        visual->borderTop = true;
        visual->borderColor = in.style.base.borderColor;
    }
    // 拖拽指示线只画在本层可见范围内（固定层与滚动层各画自己那一段）
    const float localDrop = in.states.drag.peek().dropX - in.xOrigin;
    visual->indicatorX = localDrop >= 0.f && localDrop <= in.width ? localDrop : -1.f;
    EmitSpec spec = headerSpec();
    spec.visual = visual;
    spec.draw = table_visual::drawHeader;
    spec.drawOver = table_visual::drawHeaderOver;
    spec.onEvent = makeHeaderEvents(std::move(sink), in.xOrigin);
    Emit(spec, Modifier{}.fixedWidth(in.width).fixedHeight(in.style.leafHeight), [&] {
        emitLevelCells(in, plan.depth() - 1, [&](const HeaderCell&, size_t first, size_t, float width) {
            emitLeafCell(in, first, width);
        });
    });
}

namespace {
constexpr double kOverflowTipDelay = 0.6;
constexpr float kFilterPanelWidth = 176.f;
constexpr float kFilterItemHeight = 32.f;
constexpr float kFilterPanelMaxHeight = 280.f;
}  // namespace

RowStyle rowStyleOf(const std::wstring& name) {
    if (name == L"danger") return { Tok::color(Tk::kColorDangerSubtle), Color(0u) };
    if (name == L"warning") return { Tok::color(Tk::kColorWarningSubtle), Color(0u) };
    if (name == L"success") return { Tok::color(Tk::kColorSuccessSubtle), Color(0u) };
    if (name == L"muted") return { Color(0u), Tok::color(Tk::kColorTextSecondary) };
    return { Color(0u), Color(0u) };
}

CellPaint cellPaintOf(const TableProps& props, size_t row, size_t col, const RowStyle& rowStyle, Color fallback) {
    const TableCellStyle style = props.cellStyle ? props.cellStyle(row, col) : TableCellStyle{};
    const RowStyle named = props.cellClassName ? rowStyleOf(props.cellClassName(row, col)) : RowStyle{};
    CellPaint paint;
    paint.text = named.text.a() > 0 ? named.text : (style.text.a() > 0 ? style.text
                                               : (rowStyle.text.a() > 0 ? rowStyle.text : fallback));
    paint.bg = named.bg.a() > 0 ? named.bg : style.bg;
    return paint;
}

std::shared_ptr<const SelectionSnapshot> makeSelectionSnapshot(std::vector<std::wstring> ids) {
    auto snap = std::make_shared<SelectionSnapshot>();
    snap->idSet.reserve(ids.size());
    for (const auto& id : ids) snap->idSet.insert(id);
    snap->ids = std::move(ids);
    return snap;
}

void SelectionHandle::commit(std::vector<std::wstring> next) const {
    if (!controlledIds) internal.set(next);
    if (onChange) onChange(next);
}

void SelectionHandle::toggle(size_t row) const {
    std::vector<std::wstring> next = snapshot ? snapshot->ids : std::vector<std::wstring>{};
    const std::wstring id = idOf(row);
    const auto it = std::find(next.begin(), next.end(), id);
    if (it == next.end()) next.push_back(id);
    else next.erase(it);
    commit(std::move(next));
}

SelectionSummary summarizeRows(const TableProps& props, const SelectionHandle& selection) {
    SelectionSummary summary;
    const auto& chosen = selection.snapshot ? selection.snapshot->idSet : std::unordered_set<std::wstring>{};
    if (!props.isRowSelectable && !props.rowId) {
        summary.selectable = props.rowCount;
        if (!chosen.empty() && props.rowCount > 0) {
            for (const std::wstring& id : chosen) {
                if (id.empty()) continue;
                size_t val = 0;
                bool ok = true;
                for (wchar_t ch : id) {
                    if (ch < L'0' || ch > L'9') {
                        ok = false;
                        break;
                    }
                    const size_t digit = static_cast<size_t>(ch - L'0');
                    if (val > (props.rowCount - 1) / 10) {
                        ok = false;
                        break;
                    }
                    val = val * 10 + digit;
                    if (val >= props.rowCount) {
                        ok = false;
                        break;
                    }
                }
                if (ok && (id.size() == 1 || id[0] != L'0')) ++summary.selected;
            }
        }
        return summary;
    }
    for (size_t row = 0; row < props.rowCount; ++row) {
        if (props.isRowSelectable && !props.isRowSelectable(row)) continue;
        ++summary.selectable;
        if (!chosen.empty() && chosen.count(selection.idOf(row)) != 0) ++summary.selected;
    }
    return summary;
}

void toggleAllRows(size_t rowCount, const std::function<bool(size_t)>& selectable, bool selectOnIndeterminate,
                   const SelectionHandle& selection, const SelectionSummary& summary) {
    const bool all = summary.selectable > 0 && summary.selected == summary.selectable;
    const bool partial = summary.selected > 0 && !all;
    std::vector<std::wstring> next;
    if (!all && !(partial && !selectOnIndeterminate)) {
        next = selection.snapshot ? selection.snapshot->ids : std::vector<std::wstring>{};
        std::unordered_set<std::wstring> seen;
        seen.reserve(next.size() + rowCount);
        for (const auto& existing : next) seen.insert(existing);
        next.reserve(next.size() + rowCount);
        for (size_t row = 0; row < rowCount; ++row) {
            if (selectable && !selectable(row)) continue;
            std::wstring id = selection.idOf(row);
            if (seen.insert(id).second) next.push_back(std::move(id));
        }
    }
    selection.commit(std::move(next));
}

void closeTip(State<TableTipState> state) {
    const TableTipState s = state.peek();
    if (!s.open && !s.pending) return;
    state.set(TableTipState{ -1, -1, false, false, s.token + 1 });
}

void openTipLater(State<TableTipState> state, size_t row, size_t col) {
    const uint32_t token = state.peek().token + 1;
    state.set(TableTipState{ static_cast<int>(row), static_cast<int>(col), false, true, token });
    postDelayed(kOverflowTipDelay, [state, token] {
        if (!state.valid()) return;
        const TableTipState now = state.peek();
        if (!now.pending || now.token != token) return;
        state.set(TableTipState{ now.row, now.col, true, false, now.token });
    });
}

void TipTracker::hover(size_t row, float x) const {
    const int visual = layout ? layout->columnAt(x) : -1;
    if (visual < 0) {
        closeTip(state);
        return;
    }
    const size_t index = layout->columnOf(static_cast<size_t>(visual));
    if (!(*flags)[index].text) {
        closeTip(state);
        return;
    }
    const TableTipState s = state.peek();
    if (s.row == static_cast<int>(row) && s.col == static_cast<int>(index)) return;
    const std::wstring content = text ? text(row, index) : std::wstring{};
    if (content.empty() ||
        measureText(content, font, kInfinity, false).w <= layout->widths[static_cast<size_t>(visual)] -
                                                          2.f * padding) {
        closeTip(state);
        return;
    }
    openTipLater(state, row, index);
}

void emitTableEmptyState(const TableProps& props, bool border, Color borderColor, float width, bool leftEdge,
                         bool rightEdge) {
    EmitSpec spec = table_visual::specOf(LayoutKind::Column);
    spec.hitTestable = false;
    if (border) {
        auto borderVis = std::make_shared<table_visual::GridBorderVisual>();
        borderVis->color = borderColor;
        borderVis->top = !props.showHeader;
        borderVis->left = leftEdge;
        borderVis->right = rightEdge;
        borderVis->bottom = true;
        spec.visual = borderVis;
        spec.drawOver = table_visual::drawGridBorder;
    }
    if (props.emptySlot) {
        Emit(spec, Modifier{}.fixedWidth(width).growWeight(1.f), props.emptySlot);
        return;
    }
    Emit(spec, Modifier{}.fixedWidth(width).growWeight(1.f).alignItems(Align::Center).justifyContent(Justify::Center),
         [&] {
             Box(Modifier{}.fixedWidth(38.f).fixedHeight(38.f).radius(19.f).background(Tok::color(Tk::kColorBgHover))
                      .alignItems(Align::Center).justifyContent(Justify::Center),
                 [&] { Icon(IconProps{ .size = 20.f, .color = Tk::kColorTextPlaceholder, .name = L"inbox" }); });
             const std::wstring text = props.emptyText.empty() ? L"暂无数据" : std::wstring(props.emptyText);
             Text(TextProps{ text, Tk::kFontBase, Tk::kColorTextSecondary, 0, false, true, Align::Center },
                  Modifier{}.margin(Edges{ 0.f, Tok::number(Tk::kSpaceSm), 0.f, 0.f }));
         });
}

void emitOverflowTip(const TableProps& props, const TableTipState& tip, NodeRef anchor, FontSpec font) {
    std::wstring text = props.tooltipFormatter
                            ? props.tooltipFormatter(static_cast<size_t>(tip.row), static_cast<size_t>(tip.col))
                            : std::wstring{};
    if (text.empty() && props.cellText) text = props.cellText(static_cast<size_t>(tip.row), static_cast<size_t>(tip.col));
    if (text.empty()) return;
    font.size = Tok::number(Tk::kFontSizeSm);
    font.lineHeight = 0.f;

    auto panel = std::make_shared<table_visual::PanelVisual>();
    panel->radius = Tok::number(Tk::kRadiusMd);
    EmitSpec spec = table_visual::specOf(LayoutKind::Column);
    spec.visual = panel;
    spec.draw = table_visual::drawPanel;
    spec.hitTestable = false;

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZTooltip));
    os.placement = Placement::BelowStart;
    os.anchor = anchor.p;
    os.margin = Tok::number(Tk::kSpaceXs) + 2.f;
    EmitOverlay(os, spec,
                Modifier{}.padding(Tok::number(Tk::kSpaceSm)).maxSize(table_visual::kTipMaxWidth, kInfinity)
                    .alignItems(Align::Start),
                [&] {
                    Text(TextProps{ text, Tk::kFontBase, Tk::kColorTextRegular, 0, false, true, Align::Start, &font },
                         Modifier{});
                });
}

void emitTableFilterPanel(const std::vector<TableColumn>& columns, State<TableFilterPanel> filterPanel,
                          State<std::vector<std::vector<std::wstring>>> filterValues,
                          std::function<void(int, const std::vector<std::wstring>&)> onFilterChange) {
    const TableFilterPanel panel = filterPanel.peek();
    if (panel.col < 0 || static_cast<size_t>(panel.col) >= columns.size()) return;
    const size_t col = static_cast<size_t>(panel.col);
    if (!columns[col].filters || columns[col].filters->empty()) return;
    const std::vector<TableFilter>& options = *columns[col].filters;

    const int index = panel.col;
    const std::vector<std::vector<std::wstring>>& all = filterValues.peek();
    const std::vector<std::wstring> chosen = col < all.size() ? all[col] : std::vector<std::wstring>{};
    auto toggleValue = [filterValues, onFilterChange, index](const std::wstring& value) {
        std::vector<std::vector<std::wstring>> next = filterValues.peek();
        if (next.size() <= static_cast<size_t>(index)) next.resize(static_cast<size_t>(index) + 1);
        std::vector<std::wstring>& list = next[static_cast<size_t>(index)];
        const auto it = std::find(list.begin(), list.end(), value);
        if (it == list.end()) list.push_back(value);
        else list.erase(it);
        filterValues.set(next);
        if (onFilterChange) onFilterChange(index, list);
    };

    auto panelVisual = std::make_shared<table_visual::PanelVisual>();
    panelVisual->radius = Tok::number(Tk::kRadiusMd);
    EmitSpec spec = table_visual::specOf(LayoutKind::Column);
    spec.visual = panelVisual;
    spec.draw = table_visual::drawPanel;

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.placement = Placement::AtPoint;
    os.at = panel.at;
    os.offset = Point{ 0.f, Tok::number(Tk::kSpaceXs) };
    os.onDismiss = [state = filterPanel] {
        TableFilterPanel next = state.peek();
        next.col = -1;
        state.set(std::move(next));
    };

    const float pad = Tok::number(Tk::kSpaceXs);
    const float itemWidth = kFilterPanelWidth - 2.f * pad;
    const float items = static_cast<float>(options.size()) * kFilterItemHeight;
    EmitOverlay(os, spec, Modifier{}.padding(pad), [&] {
        Scroll(ScrollProps{ .axis = Orientation::Vertical, .contentExtent = items },
               Modifier{}.fixedWidth(itemWidth).fixedHeight(std::min(items, kFilterPanelMaxHeight)), [&] {
                   Column(Modifier{}.fixedWidth(itemWidth), [&] {
                       for (const TableFilter& option : options) {
                           const bool checked = std::find(chosen.begin(), chosen.end(), option.value) != chosen.end();
                           Row(Modifier{}.fixedWidth(itemWidth).fixedHeight(kFilterItemHeight).alignItems(Align::Center),
                               [&] {
                                   Checkbox(CheckboxProps{ .checked = checked, .label = option.text,
                                                           .onChange = [toggleValue, value = option.value](bool) {
                                                               toggleValue(value);
                                                           } });
                               });
                       }
                   });
               });
    });
}

}  // namespace el::ui
