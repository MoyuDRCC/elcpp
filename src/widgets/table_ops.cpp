// Table 行事件分派、行拖拽重排与键盘行导航实现。
#include "table_ops.h"

#include "el/core/input.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace el::ui::table_ops {
namespace {

constexpr double kDoubleClickGap = 0.4;

struct ResolvedCell {
    size_t row = 0;
    int col = -1;
};

ResolvedCell resolveEventCell(const RowSink& sink, size_t viewRow, size_t row, float x) {
    ResolvedCell out{ row, -1 };
    const int visual = sink.layout->columnAt(x);
    if (visual < 0) return out;
    const size_t index = static_cast<size_t>(visual);
    if (sink.spans && sink.spans->active && viewRow >= sink.rowFirst) {
        size_t originRow = row;
        size_t originCol = 0;
        if (sink.spans->resolveCell(viewRow - sink.rowFirst, index, &originRow, &originCol)) {
            out.row = originRow;
            out.col = static_cast<int>(originCol);
            return out;
        }
    }
    out.col = static_cast<int>(sink.layout->columnOf(index));
    return out;
}

// 依据内容纵坐标二分定位行拖拽的插入前下标（[0, plan.size]）
int resolveRowInsertBefore(const TableRowPlan& plan, float contentY, float rowHeight) {
    if (plan.size == 0) return 0;
    size_t lo = 0;
    size_t hi = plan.size;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const float midCenter = plan.topOf(mid) + rowHeight * 0.5f;
        if (contentY < midCenter) hi = mid;
        else lo = mid + 1;
    }
    return static_cast<int>(lo);
}

}  // namespace

EventFn makeRowEvents(std::shared_ptr<const RowSink> sink, size_t viewRow, size_t row, float xOrigin, float treeEdge,
                      std::function<void()> onTreeToggle) {
    const TipTracker tracker = sink->tracker;
    return [sink, viewRow, row, xOrigin, treeEdge, onTreeToggle, tracker](Event& e) -> bool {
        const float x = e.pos.x + xOrigin;
        const bool onArrow = treeEdge > 0.f && x >= treeEdge - table_visual::kArrowBox && x < treeEdge;
        if (e.type == EventType::Wheel) {
            // 拖拽行激活期间吞掉滚轮，防止源行滚出虚拟滚动窗口导致释放事件丢失
            if (sink->rowDragEnabled && sink->rowDrag.valid() && sink->rowDrag.peek().active) {
                e.stop();
                return true;
            }
            return false;
        }
        if (e.type == EventType::PointerMove) {
            if (sink->rowDragEnabled && sink->rowDrag.valid()) {
                TableRowDrag d = sink->rowDrag.peek();
                const bool matchesActive = d.active && d.fromRow == static_cast<int>(row);
                const bool matchesPress = !d.active && sink->press && sink->press->fromRow == static_cast<int>(row);
                if (matchesPress) {
                    const float dx = e.windowPos.x - sink->press->startWin.x;
                    const float dy = e.windowPos.y - sink->press->startWin.y;
                    if (dx * dx + dy * dy >= 16.f) {
                        d.fromRow = sink->press->fromRow;
                        d.startWin = sink->press->startWin;
                        d.active = true;
                        sink->press->fromRow = -1;
                    }
                }
                if ((matchesActive || d.active) && d.fromRow == static_cast<int>(row) && sink->plan) {
                    Rect bodyRect{};
                    const bool hasBody = sink->bodyRef && sink->bodyRef->valid() && nodeRect(*sink->bodyRef, &bodyRect);
                    const float relY = hasBody ? (e.windowPos.y - bodyRect.y + sink->scroll)
                                               : (sink->plan->topOf(viewRow) + e.pos.y);
                    const int target = resolveRowInsertBefore(*sink->plan, relY, sink->rowHeight);
                    const TableRowDrag cur = sink->rowDrag.peek();
                    if (!cur.active || cur.fromRow != d.fromRow || cur.insertBefore != target) {
                        d.insertBefore = target;
                        sink->rowDrag.set(d);
                    }
                    if (Window* w = currentWindow()) w->setCursor(CursorShape::Move);
                    e.stop();
                    return true;
                }
            }
            if (tracker.enabled) tracker.hover(row, x);
            return false;
        }
        if (e.type == EventType::PointerLeave) {
            if (tracker.enabled) closeTip(tracker.state);
            return false;
        }
        if (e.type == EventType::PointerDown) {
            if (e.button == 1) {
                const ResolvedCell hit = resolveEventCell(*sink, viewRow, row, x);
                if (hit.col >= 0 && sink->cellMenu) sink->cellMenu(hit.row, static_cast<size_t>(hit.col), e.windowPos);
                if (sink->rowMenu) sink->rowMenu(row, e.windowPos);
                e.stop();
                return true;
            }
            if (e.button == 0 && onArrow && onTreeToggle) {
                onTreeToggle();
                e.stop();
                return true;
            }
            if (e.button == 0 && sink->rowDragEnabled && sink->press &&
                (!sink->canDragRow || sink->canDragRow(row))) {
                sink->press->fromRow = static_cast<int>(row);
                sink->press->startWin = e.windowPos;
                e.stop();
                return true;
            }
            return false;
        }
        if (e.type != EventType::PointerUp || e.button != 0) return false;
        if (sink->press && sink->press->fromRow == static_cast<int>(row)) {
            sink->press->fromRow = -1;
        }
        if (sink->rowDragEnabled && sink->rowDrag.valid()) {
            const TableRowDrag d = sink->rowDrag.peek();
            if (d.active && d.fromRow == static_cast<int>(row)) {
                sink->rowDrag.set(TableRowDrag{});
                if (Window* w = currentWindow()) w->setCursor(CursorShape::Arrow);
                if (sink->onRowReorder && d.insertBefore >= 0 &&
                    d.insertBefore != d.fromRow && d.insertBefore != d.fromRow + 1) {
                    sink->onRowReorder(static_cast<size_t>(d.fromRow), static_cast<size_t>(d.insertBefore));
                }
                e.stop();
                return true;
            }
        }
        if (!e.insideBounds()) return false;
        if (onArrow) {
            e.stop();
            return true;
        }
        if (sink->focusedRow.valid()) sink->focusedRow.set(static_cast<int>(row));
        const ResolvedCell hit = resolveEventCell(*sink, viewRow, row, x);
        TableClickState click = sink->click.peek();
        const double now =
            std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const bool twice = click.row == static_cast<int>(hit.row) && click.col == hit.col &&
                           now - click.time <= kDoubleClickGap;
        click.time = now;
        click.row = static_cast<int>(hit.row);
        click.col = hit.col;
        sink->click.set(click);
        if (hit.col >= 0 && sink->cellClick) sink->cellClick(hit.row, static_cast<size_t>(hit.col));
        if (hit.col >= 0 && sink->editOnSingleClick && sink->beginEdit) {
            sink->beginEdit(hit.row, static_cast<size_t>(hit.col));
        }
        if (sink->rowClick) sink->rowClick(row);
        if (twice) {
            if (hit.col >= 0 && sink->cellDblClick) sink->cellDblClick(hit.row, static_cast<size_t>(hit.col));
            if (hit.col >= 0 && !sink->editOnSingleClick && sink->beginEdit) {
                sink->beginEdit(hit.row, static_cast<size_t>(hit.col));
            }
            if (sink->rowDblClick) sink->rowDblClick(row);
        }
        e.stop();
        return true;
    };
}

EventFn makeTableKeyHandler(std::shared_ptr<const TableRowPlan> planSnap, State<TableEditState> editState,
                            State<int> focusedRowState, State<float> scrollYState, int selectedRow,
                            float rowHeight, float bodyViewport, float currentScroll, bool scrollControlled,
                            std::function<void(float)> onScroll, std::function<void(size_t)> onRowClick,
                            std::function<void(size_t)> onRowActivate) {
    return [planSnap, editState, focusedRowState, scrollYState, selectedRow, rowHeight, bodyViewport,
            currentScroll, scrollControlled, onScroll = std::move(onScroll),
            onRowClick = std::move(onRowClick), onRowActivate = std::move(onRowActivate)](Event& e) -> bool {
        if (e.type != EventType::KeyDown || !planSnap || planSnap->size == 0 || editState.peek().row >= 0) {
            return false;
        }
        const int curDataRow = selectedRow >= 0 ? selectedRow : focusedRowState.peek();
        int curView = -1;
        if (curDataRow >= 0) {
            for (size_t i = 0; i < planSnap->size; ++i) {
                if (planSnap->rowAt(i) == static_cast<size_t>(curDataRow)) {
                    curView = static_cast<int>(i);
                    break;
                }
            }
        }
        if (e.vk == Key::kEnter) {
            const size_t targetView = static_cast<size_t>(curView >= 0 ? curView : 0);
            if (onRowActivate) onRowActivate(planSnap->rowAt(targetView));
            e.stop();
            return true;
        }
        const int pageStep = std::max(1, static_cast<int>(bodyViewport / std::max(1.f, rowHeight)));
        const int lastIdx = static_cast<int>(planSnap->size) - 1;
        int nextView = -1;
        if (e.vk == Key::kDown) nextView = (curView < 0) ? 0 : std::min(lastIdx, curView + 1);
        else if (e.vk == Key::kUp) nextView = (curView < 0) ? 0 : std::max(0, curView - 1);
        else if (e.vk == Key::kPageDown) nextView = std::min(lastIdx, std::max(0, curView) + pageStep);
        else if (e.vk == Key::kPageUp) nextView = std::max(0, std::max(0, curView) - pageStep);
        else if (e.vk == Key::kHome) nextView = 0;
        else if (e.vk == Key::kEnd) nextView = lastIdx;
        else return false;

        const size_t nextRow = planSnap->rowAt(static_cast<size_t>(nextView));
        focusedRowState.set(static_cast<int>(nextRow));
        // 以当帧生效的 currentScroll（兼容受控与非受控模式）自动滚入目标行
        if (bodyViewport > 0.f) {
            const float rTop = planSnap->topOf(static_cast<size_t>(nextView));
            const float rBot = rTop + rowHeight;
            float wantScroll = currentScroll;
            if (rTop < currentScroll) wantScroll = rTop;
            else if (rBot > currentScroll + bodyViewport) wantScroll = std::max(0.f, rBot - bodyViewport);
            if (std::fabs(wantScroll - currentScroll) > 0.5f) {
                if (scrollControlled) {
                    if (onScroll) onScroll(wantScroll);
                } else {
                    scrollYState.set(wantScroll);
                }
            }
        }
        if (onRowClick) onRowClick(nextRow);
        e.stop();
        return true;
    };
}

}  // namespace el::ui::table_ops
