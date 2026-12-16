// SpreadsheetView 交互实现：滚动、滚动条拖拽、Ctrl+滚轮缩放、表头拖拽调宽/双击自适应、整行整列选区、跳过隐藏行列导航与 TSV 复制。
#include "spreadsheet_internal.h"

#include "el/core/animation.h"

#include <algorithm>
#include <cmath>

namespace el::ui::spreadsheet_detail {
namespace {

using spreadsheet::Sheet;
using spreadsheet::Workbook;

constexpr float kResizeHitHalf = 4.5f;

int colAtWindowX(const Sheet& sh, const SheetViewState& st, const Rect& box, float baseRhW,
                 float winX, bool clampToViewport = false) {
    const float zoom = std::clamp(st.zoom, 0.5f, 2.f);
    const float rhW = effectiveRowHeaderW(baseRhW, zoom);
    float lx = winX - box.x - rhW;
    if (clampToViewport) lx = std::clamp(lx, 0.f, std::max(0.f, box.w - rhW - 1.f));
    if (lx < 0.f || sh.cols <= 0) return -1;
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenPxW = sh.colOffsets[static_cast<size_t>(fCols)] * zoom;
    const float docX = (lx < frozenPxW) ? (lx / zoom) : (lx / zoom + st.scrollX);
    if (clampToViewport && docX >= sh.totalWidth()) return stepVisibleCol(sh, sh.cols, -1);
    return sh.colAtX(docX);
}

int rowAtWindowY(const Sheet& sh, const SheetViewState& st, const Rect& box, float baseChH,
                 float winY, bool clampToViewport = false) {
    const float zoom = std::clamp(st.zoom, 0.5f, 2.f);
    const float chH = effectiveColHeaderH(baseChH, zoom);
    float ly = winY - box.y - chH;
    if (clampToViewport) ly = std::clamp(ly, 0.f, std::max(0.f, box.h - chH - 1.f));
    if (ly < 0.f || sh.rows <= 0) return -1;
    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const float frozenPxH = sh.rowOffsets[static_cast<size_t>(fRows)] * zoom;
    const float docY = (ly < frozenPxH) ? (ly / zoom) : (ly / zoom + st.scrollY);
    if (clampToViewport && docY >= sh.totalHeight()) return stepVisibleRow(sh, sh.rows, -1);
    return sh.rowAtY(docY);
}

// 命中列标题右分隔线（严格屏蔽被冻结列遮挡的底层滚动列分隔线）
int hitColResizeBorder(const Sheet& sh, const SheetViewState& st, const Rect& box,
                       float baseRhW, float baseChH, Point winPos) {
    const float zoom = std::clamp(st.zoom, 0.5f, 2.f);
    const float rhW = effectiveRowHeaderW(baseRhW, zoom);
    const float chH = effectiveColHeaderH(baseChH, zoom);
    if (winPos.y < box.y || winPos.y > box.y + chH || winPos.x < box.x + rhW) return -1;

    const float dataX = box.x + rhW;
    const int fCols = std::clamp(sh.frozenCols, 0, sh.cols);
    const float frozenPxW = sh.colOffsets[static_cast<size_t>(fCols)] * zoom;

    auto checkRange = [&](int c0, int c1, float offX, float minX) -> int {
        for (int c = c0; c < c1; ++c) {
            if (sh.isColHidden(c)) continue;
            const float rightX = dataX + (sh.colOffsets[static_cast<size_t>(c + 1)] - offX) * zoom;
            if (rightX < minX) continue;
            if (std::fabs(winPos.x - rightX) <= kResizeHitHalf) return c;
        }
        return -1;
    };
    if (winPos.x <= dataX + frozenPxW + kResizeHitHalf) {
        if (const int hit = checkRange(0, fCols, 0.f, dataX); hit >= 0) return hit;
    }
    const int visC0 = std::max(fCols, sh.colAtX(sh.colOffsets[static_cast<size_t>(fCols)] + st.scrollX));
    int visC1 = sh.colAtX(sh.colOffsets[static_cast<size_t>(fCols)] + st.scrollX + (box.w - rhW) / zoom);
    visC1 = (visC1 < 0) ? sh.cols : std::min(sh.cols, visC1 + 2);
    return checkRange(visC0, visC1, st.scrollX, dataX + frozenPxW + kResizeHitHalf);
}

// 命中行号底分隔线（严格屏蔽被冻结行遮挡的底层滚动行分隔线）
int hitRowResizeBorder(const Sheet& sh, const SheetViewState& st, const Rect& box,
                       float baseRhW, float baseChH, Point winPos) {
    const float zoom = std::clamp(st.zoom, 0.5f, 2.f);
    const float rhW = effectiveRowHeaderW(baseRhW, zoom);
    const float chH = effectiveColHeaderH(baseChH, zoom);
    if (winPos.x < box.x || winPos.x > box.x + rhW || winPos.y < box.y + chH) return -1;

    const float dataY = box.y + chH;
    const int fRows = std::clamp(sh.frozenRows, 0, sh.rows);
    const float frozenPxH = sh.rowOffsets[static_cast<size_t>(fRows)] * zoom;

    auto checkRange = [&](int r0, int r1, float offY, float minY) -> int {
        for (int r = r0; r < r1; ++r) {
            if (sh.isRowHidden(r)) continue;
            const float botY = dataY + (sh.rowOffsets[static_cast<size_t>(r + 1)] - offY) * zoom;
            if (botY < minY) continue;
            if (std::fabs(winPos.y - botY) <= kResizeHitHalf) return r;
        }
        return -1;
    };
    if (winPos.y <= dataY + frozenPxH + kResizeHitHalf) {
        if (const int hit = checkRange(0, fRows, 0.f, dataY); hit >= 0) return hit;
    }
    const int visR0 = std::max(fRows, sh.rowAtY(sh.rowOffsets[static_cast<size_t>(fRows)] + st.scrollY));
    int visR1 = sh.rowAtY(sh.rowOffsets[static_cast<size_t>(fRows)] + st.scrollY + (box.h - chH) / zoom);
    visR1 = (visR1 < 0) ? sh.rows : std::min(sh.rows, visR1 + 2);
    return checkRange(visR0, visR1, st.scrollY, dataY + frozenPxH + kResizeHitHalf);
}

bool hitGridCell(const Sheet& sh, const SheetViewState& st, const Rect& box,
                 float baseRhW, float baseChH, Point winPos, int* outR, int* outC,
                 bool clampToViewport = false) {
    const int r = rowAtWindowY(sh, st, box, baseChH, winPos.y, clampToViewport);
    const int c = colAtWindowX(sh, st, box, baseRhW, winPos.x, clampToViewport);
    if (r < 0 || c < 0) return false;
    if (const auto* mg = sh.findMerge(r, c)) {
        *outR = mg->r0;
        *outC = mg->c0;
    } else {
        *outR = r;
        *outC = c;
    }
    return true;
}

}  // namespace

bool handleSheetEvent(Event& e,
                      const std::shared_ptr<Workbook>& wb,
                      const std::shared_ptr<SheetViewState>& st,
                      State<uint64_t> uiRev,
                      const SpreadsheetViewProps& props) {
    if (!wb || wb->sheets.empty()) return false;
    Sheet& sh = wb->sheets[std::min(st->sheetIndex, wb->sheets.size() - 1)];
    sh.ensureMetrics();

    const float rhW = effectiveRowHeaderW(props.rowHeaderWidth, st->zoom);
    const float chH = effectiveColHeaderH(props.colHeaderHeight, st->zoom);
    // 统一转到与 e.bounds 同坐标系的布局坐标，避免 DockSpace translate 祖先导致滚动条与网格命中偏移
    const Point pos = e.layoutPos();

    if (e.type == EventType::Wheel) {
        if (props.allowZoom && e.ctrl && std::fabs(e.wheel) > 0.01f) {
            const float step = (e.wheel > 0.f) ? 0.1f : -0.1f;
            const float next = std::clamp(std::round((st->zoom + step) * 10.f) / 10.f, 0.5f, 2.f);
            if (std::fabs(next - st->zoom) > 0.001f) {
                st->zoom = next;
                clampScroll(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
                uiRev.set(uiRev.peek() + 1);
            }
            e.stop();
            return true;
        }
        const float prevX = st->scrollX;
        const float prevY = st->scrollY;
        const float stepPx = 64.f / std::max(0.5f, st->zoom);
        if (e.shift || std::fabs(e.wheelX) > 0.01f) {
            const float dx = (std::fabs(e.wheelX) > 0.01f ? e.wheelX : -e.wheel) * stepPx;
            st->scrollX += dx;
        } else {
            st->scrollY -= e.wheel * stepPx;
        }
        clampScroll(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
        if (std::fabs(st->scrollX - prevX) < 0.01f && std::fabs(st->scrollY - prevY) < 0.01f) {
            return false;
        }
        requestRedraw();
        e.stop();
        return true;
    }

    if (e.type == EventType::PointerDown && e.button == 0) {
        // 0. 叠加滚动条热区命中（滑块拖拽或点击轨道快速定位，屏蔽穿透到下方单元格）
        const SheetScrollHosts sb = syncSheetScrollbars(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
        if (st->vBar.beginPress(pos, true, sb.vHost, st->scrollY, sb.maxScrollY)) {
            if (st->vBar.dragging) st->dragMode = DragMode::ScrollV;
            clampScroll(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
            requestRedraw();
            e.stop();
            return true;
        }
        if (st->hBar.beginPress(pos, false, sb.hHost, st->scrollX, sb.maxScrollX)) {
            if (st->hBar.dragging) st->dragMode = DragMode::ScrollH;
            clampScroll(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
            requestRedraw();
            e.stop();
            return true;
        }

        // 1. 表头分隔线拖拽调宽 / 双击自适应列宽
        if (props.allowResizeHeaders) {
            if (const int rc = hitColResizeBorder(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight, pos);
                rc >= 0) {
                const double now = animationNowMs();
                if (rc == st->lastResizeClickCol && (now - st->lastResizeClickMs) < 350.0) {
                    sh.setColWidth(rc, measureAutoFitColWidth(*wb, sh, rc), false);
                    invalidateAutoWrapHeights(sh, *st);
                    sh.ensureMetrics();
                    st->lastResizeClickCol = -1;
                    requestRedraw();
                } else {
                    st->lastResizeClickCol = rc;
                    st->lastResizeClickMs = now;
                    st->dragMode = DragMode::ResizeCol;
                    st->resizeIndex = rc;
                    st->resizeStartWin = pos.x;
                    st->resizeOrigSize = sh.colWidth(rc);
                }
                e.stop();
                return true;
            }
            if (const int rr = hitRowResizeBorder(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight, pos);
                rr >= 0) {
                st->dragMode = DragMode::ResizeRow;
                st->resizeIndex = rr;
                st->resizeStartWin = pos.y;
                st->resizeOrigSize = sh.rowHeight(rr);
                e.stop();
                return true;
            }
        }

        const bool inCorner = (pos.x >= e.bounds.x && pos.x < e.bounds.x + rhW &&
                               pos.y >= e.bounds.y && pos.y < e.bounds.y + chH);
        const bool inColHdr = (pos.x >= e.bounds.x + rhW && pos.y >= e.bounds.y &&
                               pos.y < e.bounds.y + chH);
        const bool inRowHdr = (pos.x >= e.bounds.x && pos.x < e.bounds.x + rhW &&
                               pos.y >= e.bounds.y + chH);

        // 2. 左上全选角标（活动公式栏锚定首个可见单元格，不跳至表尾）
        if (inCorner && sh.rows > 0 && sh.cols > 0) {
            st->anchorRow = findFirstVisibleRow(sh);
            st->anchorCol = findFirstVisibleCol(sh);
            st->focusRow = sh.rows - 1;
            st->focusCol = sh.cols - 1;
            st->headerSel = HeaderSelectKind::All;
            uiRev.set(uiRev.peek() + 1);
            if (props.onSelectionChange) props.onSelectionChange(st->anchorRow, st->anchorCol);
            e.stop();
            return true;
        }
        // 3. 列标题整列选择
        if (inColHdr) {
            const int c = colAtWindowX(sh, *st, e.bounds, props.rowHeaderWidth, pos.x);
            if (c >= 0 && sh.rows > 0) {
                st->anchorRow = findFirstVisibleRow(sh);
                st->focusRow = sh.rows - 1;
                if (!e.shift) st->anchorCol = c;
                st->focusCol = c;
                st->headerSel = HeaderSelectKind::Cols;
                st->dragMode = DragMode::ColHeaders;
                uiRev.set(uiRev.peek() + 1);
                if (props.onSelectionChange) props.onSelectionChange(st->anchorRow, st->anchorCol);
                e.stop();
                return true;
            }
        }
        // 4. 行号整行选择
        if (inRowHdr) {
            const int r = rowAtWindowY(sh, *st, e.bounds, props.colHeaderHeight, pos.y);
            if (r >= 0 && sh.cols > 0) {
                st->anchorCol = findFirstVisibleCol(sh);
                st->focusCol = sh.cols - 1;
                if (!e.shift) st->anchorRow = r;
                st->focusRow = r;
                st->headerSel = HeaderSelectKind::Rows;
                st->dragMode = DragMode::RowHeaders;
                uiRev.set(uiRev.peek() + 1);
                if (props.onSelectionChange) props.onSelectionChange(st->anchorRow, st->anchorCol);
                e.stop();
                return true;
            }
        }
        // 5. 数据区单元格选择
        int r = 0, c = 0;
        if (hitGridCell(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight, pos, &r, &c)) {
            if (!e.shift) {
                st->anchorRow = r;
                st->anchorCol = c;
            }
            st->focusRow = r;
            st->focusCol = c;
            st->headerSel = HeaderSelectKind::None;
            st->dragMode = DragMode::Cells;
            uiRev.set(uiRev.peek() + 1);
            if (props.onSelectionChange) props.onSelectionChange(r, c);
            e.stop();
            return true;
        }
    }

    if (e.type == EventType::PointerMove) {
        if (st->dragMode == DragMode::ScrollV) {
            const SheetScrollHosts sb = syncSheetScrollbars(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
            window().setCursor(CursorShape::Arrow);
            const float vTrackH =
                std::max(1.f, sb.vHost.h - 4.f - (st->hBar.active() ? detail::kCodeScrollHot : 4.f));
            if (st->vBar.updateDrag(pos, true, vTrackH, st->scrollY, sb.maxScrollY)) {
                clampScroll(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::ScrollH) {
            const SheetScrollHosts sb = syncSheetScrollbars(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
            window().setCursor(CursorShape::Arrow);
            const float hTrackW =
                std::max(1.f, sb.hHost.w - 4.f - (st->vBar.active() ? detail::kCodeScrollHot : 4.f));
            if (st->hBar.updateDrag(pos, false, hTrackW, st->scrollX, sb.maxScrollX)) {
                clampScroll(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::ResizeCol && st->resizeIndex >= 0) {
            if (std::fabs(pos.x - st->resizeStartWin) > 2.f) st->lastResizeClickCol = -1;
            const float delta = (pos.x - st->resizeStartWin) / std::max(0.5f, st->zoom);
            sh.setColWidth(st->resizeIndex, std::clamp(st->resizeOrigSize + delta, 24.f, 720.f), false);
            invalidateAutoWrapHeights(sh, *st);
            sh.ensureMetrics();
            window().setCursor(CursorShape::SizeWE);
            requestRedraw();
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::ResizeRow && st->resizeIndex >= 0) {
            const float delta = (pos.y - st->resizeStartWin) / std::max(0.5f, st->zoom);
            sh.setRowHeight(st->resizeIndex, std::clamp(st->resizeOrigSize + delta, 14.f, 480.f), false);
            sh.customRowHeights.insert(st->resizeIndex);
            sh.ensureMetrics();
            window().setCursor(CursorShape::SizeNS);
            requestRedraw();
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::ColHeaders) {
            const int c = colAtWindowX(sh, *st, e.bounds, props.rowHeaderWidth, pos.x, true);
            if (c >= 0 && c != st->focusCol) {
                st->focusCol = c;
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::RowHeaders) {
            const int r = rowAtWindowY(sh, *st, e.bounds, props.colHeaderHeight, pos.y, true);
            if (r >= 0 && r != st->focusRow) {
                st->focusRow = r;
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::Cells) {
            int r = 0, c = 0;
            if (hitGridCell(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight, pos, &r, &c, true)) {
                if (r != st->focusRow || c != st->focusCol) {
                    st->focusRow = r;
                    st->focusCol = c;
                    requestRedraw();
                }
            }
            e.stop();
            return true;
        }
        // 悬停滚动条热区时触发 4px -> 8px 平滑展开并抑制表头缩放光标
        syncSheetScrollbars(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight);
        const bool overV = st->vBar.active() && st->vBar.trackRect.contains(pos);
        const bool overH = !overV && st->hBar.active() && st->hBar.trackRect.contains(pos);
        const bool hoverChanged = st->vBar.setHovered(overV) | st->hBar.setHovered(overH);
        if (hoverChanged) requestRedraw();
        if (overV || overH) {
            window().setCursor(CursorShape::Arrow);
            return false;
        }
        if (props.allowResizeHeaders) {
            if (hitColResizeBorder(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight, pos) >= 0) {
                window().setCursor(CursorShape::SizeWE);
            } else if (hitRowResizeBorder(sh, *st, e.bounds, props.rowHeaderWidth, props.colHeaderHeight, pos) >= 0) {
                window().setCursor(CursorShape::SizeNS);
            } else {
                window().setCursor(CursorShape::Arrow);
            }
        }
        return false;
    }

    if (e.type == EventType::PointerLeave && st->dragMode == DragMode::None) {
        if (st->vBar.setHovered(false) | st->hBar.setHovered(false)) requestRedraw();
        window().setCursor(CursorShape::Arrow);
        return false;
    }

    if (e.type == EventType::PointerUp && e.button == 0 && st->dragMode != DragMode::None) {
        const DragMode finished = st->dragMode;
        st->dragMode = DragMode::None;
        st->resizeIndex = -1;
        const bool canceled = (e.windowPos.x < -1e5f || e.windowPos.y < -1e5f);
        const bool barChanged = st->vBar.setDragging(false) | st->hBar.setDragging(false) |
                                st->vBar.setHovered(!canceled && st->vBar.active() && st->vBar.trackRect.contains(pos)) |
                                st->hBar.setHovered(!canceled && st->hBar.active() && st->hBar.trackRect.contains(pos));
        if (barChanged) requestRedraw();
        window().setCursor(CursorShape::Arrow);
        uiRev.set(uiRev.peek() + 1);
        if ((finished == DragMode::Cells || finished == DragMode::ColHeaders || finished == DragMode::RowHeaders) &&
            props.onSelectionChange) {
            props.onSelectionChange(st->hasHeaderFullSelection() ? st->anchorRow : st->focusRow,
                                    st->hasHeaderFullSelection() ? st->anchorCol : st->focusCol);
        }
        e.stop();
        return true;
    }

    if (e.type == EventType::KeyDown) {
        if (e.ctrl && (e.vk == 'C' || e.vk == 'c')) {
            const std::wstring tsv =
                sh.formatSelectionTsv(st->anchorRow, st->anchorCol, st->focusRow, st->focusCol);
            if (!tsv.empty()) {
                if (Platform* p = platformOrNull()) p->setClipboardText(tsv);
            }
            e.stop();
            return true;
        }
        if (e.ctrl && (e.vk == 'A' || e.vk == 'a') && sh.rows > 0 && sh.cols > 0) {
            st->anchorRow = findFirstVisibleRow(sh);
            st->anchorCol = findFirstVisibleCol(sh);
            st->focusRow = sh.rows - 1;
            st->focusCol = sh.cols - 1;
            st->headerSel = HeaderSelectKind::All;
            uiRev.set(uiRev.peek() + 1);
            if (props.onSelectionChange) props.onSelectionChange(st->anchorRow, st->anchorCol);
            e.stop();
            return true;
        }
        if (props.allowZoom && e.ctrl && e.vk == '0') {
            if (std::fabs(st->zoom - 1.f) > 0.001f) {
                st->zoom = 1.f;
                const Rect vp = st->lastViewport.empty() ? e.bounds : st->lastViewport;
                clampScroll(sh, *st, vp, props.rowHeaderWidth, props.colHeaderHeight);
                uiRev.set(uiRev.peek() + 1);
            }
            e.stop();
            return true;
        }
        if (e.vk == Key::kTab && e.ctrl) return false;

        // 整列/整行选中态下按 Shift + 方向键沿对应轴扩展整列或整行选区
        if (e.shift && sh.rows > 0 && sh.cols > 0) {
            if (st->headerSel == HeaderSelectKind::Cols && (e.vk == Key::kLeft || e.vk == Key::kRight)) {
                st->focusCol = stepVisibleCol(sh, st->focusCol, e.vk == Key::kRight ? 1 : -1);
                const Rect vp = st->lastViewport.empty() ? e.bounds : st->lastViewport;
                ensureCellVisible(sh, *st, vp, props.rowHeaderWidth, props.colHeaderHeight, st->anchorRow, st->focusCol);
                uiRev.set(uiRev.peek() + 1);
                if (props.onSelectionChange) props.onSelectionChange(st->anchorRow, st->anchorCol);
                e.stop();
                return true;
            }
            if (st->headerSel == HeaderSelectKind::Rows && (e.vk == Key::kUp || e.vk == Key::kDown)) {
                st->focusRow = stepVisibleRow(sh, st->focusRow, e.vk == Key::kDown ? 1 : -1);
                const Rect vp = st->lastViewport.empty() ? e.bounds : st->lastViewport;
                ensureCellVisible(sh, *st, vp, props.rowHeaderWidth, props.colHeaderHeight, st->focusRow, st->anchorCol);
                uiRev.set(uiRev.peek() + 1);
                if (props.onSelectionChange) props.onSelectionChange(st->anchorRow, st->anchorCol);
                e.stop();
                return true;
            }
        }

        const int curR = st->hasHeaderFullSelection() ? st->anchorRow : st->focusRow;
        const int curC = st->hasHeaderFullSelection() ? st->anchorCol : st->focusCol;
        const spreadsheet::MergedRange* curMg = sh.findMerge(curR, curC);
        int nr = curR;
        int nc = curC;
        bool moved = true;
        switch (e.vk) {
            case Key::kUp: nr = stepVisibleRow(sh, curMg ? curMg->r0 : nr, -1); break;
            case Key::kDown: nr = stepVisibleRow(sh, curMg ? curMg->r1 : nr, 1); break;
            case Key::kLeft: nc = stepVisibleCol(sh, curMg ? curMg->c0 : nc, -1); break;
            case Key::kRight: nc = stepVisibleCol(sh, curMg ? curMg->c1 : nc, 1); break;
            case Key::kTab: {
                const int baseC = e.shift ? (curMg ? curMg->c0 : nc) : (curMg ? curMg->c1 : nc);
                const int nextC = stepVisibleCol(sh, baseC, e.shift ? -1 : 1);
                if (nextC == baseC) return false;  // 已在首/末可见列，放行焦点给相邻控件
                nc = nextC;
                break;
            }
            case Key::kHome: nc = findFirstVisibleCol(sh); break;
            case Key::kEnd: nc = stepVisibleCol(sh, sh.cols, -1); break;
            case Key::kPageUp: nr = stepVisibleRow(sh, nr, -15); break;
            case Key::kPageDown: nr = stepVisibleRow(sh, nr, 15); break;
            default: moved = false; break;
        }
        if (moved && sh.rows > 0 && sh.cols > 0) {
            nr = std::clamp(nr, 0, sh.rows - 1);
            nc = std::clamp(nc, 0, sh.cols - 1);
            st->headerSel = HeaderSelectKind::None;
            if (!e.shift || e.vk == Key::kTab) {
                if (const auto* dstMg = sh.findMerge(nr, nc)) {
                    nr = dstMg->r0;
                    nc = dstMg->c0;
                }
                st->anchorRow = nr;
                st->anchorCol = nc;
            }
            st->focusRow = nr;
            st->focusCol = nc;
            const Rect vp = st->lastViewport.empty() ? e.bounds : st->lastViewport;
            ensureCellVisible(sh, *st, vp, props.rowHeaderWidth, props.colHeaderHeight, st->focusRow, st->focusCol);
            uiRev.set(uiRev.peek() + 1);
            if (props.onSelectionChange) props.onSelectionChange(st->focusRow, st->focusCol);
            e.stop();
            return true;
        }
    }

    return false;
}

}  // namespace el::ui::spreadsheet_detail
