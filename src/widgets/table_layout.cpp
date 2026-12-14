// 表格布局计算：列宽、内容坐标、固定区、可见列区间与视图行序。
#include "table_layout.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace el::ui {
namespace {

// 列定义里的固定宽：width >= 0 优先，其次多选列 / 展开列的缺省宽；其余返回 -1 表示自适应
float fixedWidthOf(const TableColumn& column) {
    if (column.width >= 0.f) return column.width;
    if (column.selection) return 44.f;
    if (column.expand) return 36.f;
    return -1.f;
}

float growOf(const TableColumn& column) { return column.grow > 0.f ? column.grow : 1.f; }

// 外部宽度表里这一项有效时优先用它（受控 widths 与内部拖拽结果走同一条判定）
bool overrideAt(const std::vector<float>* source, size_t index, size_t count, float* out) {
    if (!source || source->size() != count) return false;
    const float value = (*source)[index];
    if (value <= 0.f) return false;
    *out = value;
    return true;
}

bool containsRow(const std::vector<size_t>& rows, size_t row) {
    return std::find(rows.begin(), rows.end(), row) != rows.end();
}

// 列的筛选：该列挂上 filterMethod 且选中了值时，行必须通过它
bool passesFilters(const TableRowInput& in, size_t row) {
    const size_t count = std::min(in.columns.size(), in.filters.size());
    for (size_t col = 0; col < count; ++col) {
        const TableColumn& column = in.columns[col];
        const std::vector<std::wstring>& values = in.filters[col];
        if (!column.filterMethod || values.empty()) continue;
        if (!column.filterMethod(row, values)) return false;
    }
    return true;
}

TableLayout::Range visibleRange(const TableLayout& layout, float scrollX, float viewport) {
    return layout.visibleColumns(scrollX, viewport);
}

}  // namespace

int TableLayout::columnAt(float x) const {
    if (widths.empty() || x < 0.f) return -1;
    size_t lo = 0, hi = widths.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (offsets[mid] + widths[mid] <= x) lo = mid + 1;
        else hi = mid;
    }
    return lo < widths.size() ? static_cast<int>(lo) : -1;
}

int TableLayout::dividerAt(float x, float tol) const {
    for (size_t col = 0; col < widths.size(); ++col) {
        if (std::fabs(x - rightOf(col)) <= tol) return static_cast<int>(col);
    }
    return -1;
}

TableLayout::Range TableLayout::visibleColumns(float scrollX, float viewport) const {
    Range range;
    range.last = widths.size();
    if (widths.empty()) return range;
    const float from = std::max(0.f, scrollX);
    const float to = scrollX + std::max(0.f, viewport);
    while (range.first < range.last && rightOf(range.first) <= from) ++range.first;
    range.last = range.first;
    while (range.last < widths.size() && offsets[range.last] < to) ++range.last;
    // 左右各带一列缓冲，快速滚动时不出现空白列
    if (range.first > 0) --range.first;
    if (range.last < widths.size()) ++range.last;
    return range;
}

std::vector<size_t> buildColumnOrder(const std::vector<TableColumn>& columns, const std::vector<int>* order) {
    const size_t count = columns.size();
    // 受控顺序必须是列定义下标的完整排列，否则整表退回列定义顺序
    bool valid = order != nullptr && order->size() == count;
    std::vector<char> seen(count, 0);
    for (size_t i = 0; valid && i < count; ++i) {
        const int col = (*order)[i];
        if (col < 0 || static_cast<size_t>(col) >= count || seen[static_cast<size_t>(col)]) valid = false;
        else seen[static_cast<size_t>(col)] = 1;
    }
    auto at = [&](size_t visual) { return valid ? static_cast<size_t>((*order)[visual]) : visual; };

    // 固定列提到两端：左固定在前、右固定在后，中间保持调用方给的相对顺序
    std::vector<size_t> visual;
    visual.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (columns[at(i)].fixed == TableFixed::Left) visual.push_back(at(i));
    }
    for (size_t i = 0; i < count; ++i) {
        if (columns[at(i)].fixed == TableFixed::None) visual.push_back(at(i));
    }
    for (size_t i = 0; i < count; ++i) {
        if (columns[at(i)].fixed == TableFixed::Right) visual.push_back(at(i));
    }
    return visual;
}

TableLayout buildTableLayout(const std::vector<TableColumn>& columns, const std::vector<size_t>& order,
                             const std::vector<float>* userWidths, const std::vector<float>& internalWidths,
                             float viewportWidth) {
    TableLayout layout;
    const size_t count = order.size();
    layout.order = order;
    layout.visualOf.assign(columns.size(), 0);
    for (size_t visual = 0; visual < count; ++visual) layout.visualOf[order[visual]] = visual;
    layout.widths.assign(count, 0.f);
    layout.offsets.assign(count, 0.f);

    float fixedSum = 0.f;
    float growSum = 0.f;
    float pinned = 0.f;
    for (size_t visual = 0; visual < count; ++visual) {
        const size_t index = order[visual];
        const float fixed = overrideAt(userWidths, index, count, &pinned) ||
                                    overrideAt(&internalWidths, index, count, &pinned)
                                ? pinned
                                : fixedWidthOf(columns[index]);
        if (fixed >= 0.f) fixedSum += fixed;
        else growSum += growOf(columns[index]);
    }

    const float fluidWidth = std::max(0.f, viewportWidth - fixedSum);
    float acc = 0.f;
    for (size_t visual = 0; visual < count; ++visual) {
        const size_t index = order[visual];
        const float fixed = overrideAt(userWidths, index, count, &pinned) ||
                                    overrideAt(&internalWidths, index, count, &pinned)
                                ? pinned
                                : fixedWidthOf(columns[index]);
        layout.offsets[visual] = acc;
        layout.widths[visual] =
            fixed >= 0.f ? fixed : (growSum > 0.f ? fluidWidth * growOf(columns[index]) / growSum : 0.f);
        acc += layout.widths[visual];
    }
    layout.contentWidth = acc;

    while (layout.leftCount < count && columns[order[layout.leftCount]].fixed == TableFixed::Left) ++layout.leftCount;
    layout.leftWidth = layout.leftCount < count ? layout.offsets[layout.leftCount] : acc;
    layout.rightBegin = count;
    while (layout.rightBegin > layout.leftCount && columns[order[layout.rightBegin - 1]].fixed == TableFixed::Right) {
        --layout.rightBegin;
    }
    layout.rightWidth = layout.rightBegin < count ? acc - layout.offsets[layout.rightBegin] : 0.f;
    return layout;
}

ColumnWindow windowOf(const TableLayout& layout, float scrollX, float viewport, bool coverLeft, bool coverRight) {
    const TableLayout::Range range = visibleRange(layout, scrollX, viewport);
    ColumnWindow win;
    win.first = coverLeft ? std::max(range.first, layout.leftCount) : range.first;
    win.last = coverRight ? std::min(range.last, layout.rightBegin) : range.last;
    if (win.last < win.first) win.last = win.first;
    win.leftPad = win.first < layout.count() ? layout.offsets[win.first] : layout.contentWidth;
    win.rightPad = win.last < layout.count() ? layout.contentWidth - layout.offsets[win.last] : 0.f;
    return win;
}

std::vector<ColumnFlag> buildColumnFlags(const std::vector<TableColumn>& columns) {
    std::vector<ColumnFlag> flags(columns.size());
    for (size_t i = 0; i < columns.size(); ++i) {
        const TableColumn& column = columns[i];
        flags[i].sortable = column.sortable;
        flags[i].resizable = column.resizable;
        flags[i].filterable = column.filters && !column.filters->empty() && static_cast<bool>(column.filterMethod);
        flags[i].text = !column.selection && !column.expand;
    }
    return flags;
}

bool TableRowPlan::slotOpen(size_t index) const {
    const auto it = std::lower_bound(slotRows.begin(), slotRows.end(), index);
    return it != slotRows.end() && *it == index;
}

float TableRowPlan::topOf(size_t index) const {
    float slots = 0.f;
    for (size_t slot : slotRows) {
        if (slot >= index) break;
        slots += expandHeight;
    }
    return static_cast<float>(index) * rowHeight + slots;
}

TableRowPlan::Window TableRowPlan::window(float scroll, float viewport) const {
    Window win;
    if (size == 0) return win;
    // 行顶单调递增：二分出第一行落在滚动位置上方的行，再各留一行缓冲
    size_t lo = 0, hi = size;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (topOf(mid) <= scroll) lo = mid + 1;
        else hi = mid;
    }
    const size_t firstVisible = lo > 0 ? lo - 1 : 0;
    win.visible = firstVisible;
    win.first = firstVisible > 0 ? firstVisible - 1 : 0;
    win.last = win.first;
    const float limit = scroll + std::max(0.f, viewport) + rowHeight;
    while (win.last < size && topOf(win.last) < limit) ++win.last;
    return win;
}

TableRowPlan buildRowPlan(const TableRowInput& in) {
    TableRowPlan plan;
    plan.rowHeight = in.rowHeight;
    plan.expandHeight = in.expandHeight;
    const size_t roots = in.props.rowCount;
    plan.size = roots;

    const TableTreeProps* tree = in.props.treeProps;
    const bool treeMode = tree != nullptr && static_cast<bool>(tree->children);
    bool filtered = false;
    for (size_t col = 0; col < in.columns.size(); ++col) {
        if (in.columns[col].filterMethod && col < in.filters.size() && !in.filters[col].empty()) filtered = true;
    }

    if (!treeMode && !filtered) {
        // 视图行就是数据行：只收集展开区打开的行，避免每帧铺开整张表
        for (size_t row : in.expanded) {
            if (row < roots) plan.slotRows.push_back(row);
        }
        std::sort(plan.slotRows.begin(), plan.slotRows.end());
        plan.slotRows.erase(std::unique(plan.slotRows.begin(), plan.slotRows.end()), plan.slotRows.end());
        plan.contentHeight = static_cast<float>(plan.size) * plan.rowHeight +
                             static_cast<float>(plan.slotRows.size()) * plan.expandHeight;
        return plan;
    }

    plan.plain = false;
    plan.tree = treeMode;
    if (treeMode) {
        // 行模型是扁平表 + children 索引：先把每行的子行缓存下来，被引用过的行不是根。
        // 这样 rowCount 始终等于数据总行数，调用方不必额外声明根集合。
        std::vector<std::vector<size_t>> kids(roots);
        std::vector<char> isChild(roots, 0);
        for (size_t row = 0; row < roots; ++row) {
            if (!tree->children) continue;
            kids[row] = tree->children(row);
            for (size_t kid : kids[row]) {
                if (kid < roots) isChild[kid] = 1;
            }
        }
        // 树形用显式栈做先序遍历（与递归结果一致，且不受数据深度影响）
        std::vector<std::pair<size_t, int>> stack;
        stack.reserve(roots);
        for (size_t row = roots; row-- > 0;) {
            if (!isChild[row]) stack.emplace_back(row, 0);
        }
        while (!stack.empty()) {
            const std::pair<size_t, int> item = stack.back();
            stack.pop_back();
            if (!passesFilters(in, item.first)) continue;
            const bool branch = tree->hasChildren ? tree->hasChildren(item.first) : !kids[item.first].empty();
            const bool open = branch && containsRow(in.expanded, item.first);
            plan.rows.push_back(TableViewRow{ item.first, item.second, branch, open });
            if (!open) continue;
            const std::vector<size_t>& childRows = kids[item.first];
            for (size_t i = childRows.size(); i-- > 0;) {
                if (childRows[i] < roots) stack.emplace_back(childRows[i], item.second + 1);
            }
        }
    } else {
        // 只有筛选：视图行是数据行的子序列，展开区按数据行标出
        for (size_t row = 0; row < roots; ++row) {
            if (!passesFilters(in, row)) continue;
            plan.rows.push_back(TableViewRow{ row, 0, false, false });
        }
        for (size_t i = 0; i < plan.rows.size(); ++i) {
            if (containsRow(in.expanded, plan.rows[i].row)) plan.slotRows.push_back(i);
        }
    }
    plan.size = plan.rows.size();
    plan.contentHeight =
        static_cast<float>(plan.size) * plan.rowHeight + static_cast<float>(plan.slotRows.size()) * plan.expandHeight;
    return plan;
}

std::vector<size_t> visibleRowsOf(const TableRowPlan& plan, float scroll, float viewport) {
    const TableRowPlan::Window win = plan.window(scroll, viewport);
    std::vector<size_t> rows;
    rows.reserve(win.last - win.first);
    for (size_t i = win.first; i < win.last; ++i) rows.push_back(plan.rowAt(i));
    return rows;
}

namespace {

// 组头的嵌套深度：被多少个组严格包含（外层为 0，叶子层在最后）
size_t groupDepth(const std::vector<TableHeaderGroup>& groups, size_t index) {
    size_t depth = 0;
    for (size_t i = 0; i < groups.size(); ++i) {
        if (i == index) continue;
        const TableHeaderGroup& outer = groups[i];
        const TableHeaderGroup& inner = groups[index];
        if (outer.first <= inner.first && inner.last <= outer.last &&
            (outer.first < inner.first || inner.last < outer.last)) {
            ++depth;
        }
    }
    return depth;
}

}  // namespace

HeaderPlan buildHeaderPlan(const std::vector<TableColumn>& columns, const std::vector<TableHeaderGroup>* groups,
                           const std::vector<size_t>& order) {
    HeaderPlan plan;
    const size_t count = order.size();
    std::vector<size_t> depths;
    size_t levels = 0;
    if (groups) {
        depths.resize(groups->size());
        for (size_t i = 0; i < groups->size(); ++i) {
            depths[i] = groupDepth(*groups, i);
            levels = std::max(levels, depths[i] + 1);
        }
    }
    // 同一层的组互不包含：按视觉列扫描，同一 owner 的连续列合成一格，未分组列留空占位
    auto ownerAt = [&](size_t level, size_t column) -> const TableHeaderGroup* {
        for (size_t i = 0; i < depths.size(); ++i) {
            const TableHeaderGroup& group = (*groups)[i];
            if (depths[i] == level && column >= group.first && column < group.last) return &group;
        }
        return nullptr;
    };
    plan.levels.resize(levels + 1);
    for (size_t level = 0; level < levels; ++level) {
        std::vector<HeaderCell>& cells = plan.levels[level];
        size_t visual = 0;
        while (visual < count) {
            const TableHeaderGroup* owner = ownerAt(level, order[visual]);
            size_t end = visual + 1;
            while (end < count && ownerAt(level, order[end]) == owner) ++end;
            cells.push_back(HeaderCell{ visual, end, owner ? &owner->title : nullptr });
            visual = end;
        }
    }
    // 叶子层：一列一格，列宽 / 固定列 / 排序 / 筛选仍按列定义走
    std::vector<HeaderCell>& leaf = plan.levels.back();
    for (size_t visual = 0; visual < count; ++visual) {
        leaf.push_back(HeaderCell{ visual, visual + 1, &columns[order[visual]].title });
    }
    return plan;
}

size_t TableSpanPlan::headColumn(size_t row, size_t col) const {
    if (row >= rows.size()) return col;
    for (const SpanCell& cell : rows[row]) {
        if (col >= cell.first && col < cell.last) return cell.first;
    }
    return col;
}

bool TableSpanPlan::resolveCell(size_t relRow, size_t visualCol, size_t* outOriginRow, size_t* outOriginCol) const {
    if (relRow >= rows.size()) return false;
    for (const SpanCell& cell : rows[relRow]) {
        if (visualCol >= cell.first && visualCol < cell.last) {
            if (outOriginRow) *outOriginRow = cell.originRow;
            if (outOriginCol) *outOriginCol = cell.originCol;
            return true;
        }
    }
    return false;
}

namespace {

uint64_t hashRowPlanShape(const TableRowPlan& plan) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&h](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(plan.plain ? 1ull : 0ull);
    mix(plan.tree ? 1ull : 0ull);
    mix(plan.size);
    if (!plan.plain) {
        for (const auto& r : plan.rows) mix(r.row);
    }
    return h;
}

void advanceSpanCache(SpanPrefixCache& cache, const TableSpanInput& in) {
    const size_t totalRows = in.plan.size;
    const size_t colCount = in.layout.count();
    const uint64_t pHash = hashRowPlanShape(in.plan);
    const bool shapeMatch = cache.totalRows == totalRows && cache.colCount == colCount &&
                            cache.planHash == pHash && cache.order == in.layout.order;
    const bool versionMatch = in.props.dataVersion != 0 ? (cache.dataVersion == in.props.dataVersion) : in.trustUnchanged;
    if (!shapeMatch || !versionMatch) {
        cache.reset();
        cache.totalRows = totalRows;
        cache.colCount = colCount;
        cache.dataVersion = in.props.dataVersion;
        cache.planHash = pHash;
        cache.order = in.layout.order;
        cache.colBlockedUntil.assign(colCount, 0u);
    }
    const size_t targetRow = std::min(totalRows, in.rows.last);
    for (size_t r = cache.scannedRows; r < targetRow; ++r) {
        const size_t dataRow = in.plan.rowAt(r);
        size_t c = 0;
        while (c < colCount) {
            if (cache.colBlockedUntil[c] > r) {
                ++c;
                continue;
            }
            const size_t colIdx = in.layout.columnOf(c);
            const TableSpan sp = in.props.spanMethod(dataRow, colIdx);
            if (sp.rowSpan <= 0 || sp.colSpan <= 0) {
                ++c;
                continue;
            }
            const size_t rowSpan = std::clamp<size_t>(static_cast<size_t>(sp.rowSpan), 1u, totalRows - r);
            size_t colSpan = std::clamp<size_t>(static_cast<size_t>(sp.colSpan), 1u, colCount - c);
            // 不覆盖已由上方跨行合并格占据的列
            for (size_t k = 1; k < colSpan; ++k) {
                if (cache.colBlockedUntil[c + k] > r) {
                    colSpan = k;
                    break;
                }
            }
            if (rowSpan > 1) {
                cache.multiRowBlocks.push_back(SpanBlock{ r, r + rowSpan, dataRow, c, c + colSpan, colIdx });
                for (size_t k = c; k < c + colSpan; ++k) cache.colBlockedUntil[k] = r + rowSpan;
            } else if (colSpan > 1) {
                cache.singleRowBlocks.push_back(SpanBlock{ r, r + 1, dataRow, c, c + colSpan, colIdx });
            }
            c += colSpan;
        }
    }
    if (targetRow > cache.scannedRows) cache.scannedRows = targetRow;
}

}  // namespace

TableSpanPlan buildSpanPlan(const TableSpanInput& in) {
    TableSpanPlan out;
    const size_t rowCount = in.rows.last > in.rows.first ? in.rows.last - in.rows.first : 0;
    const size_t colCount = in.columns.last > in.columns.first ? in.columns.last - in.columns.first : 0;
    if (!in.props.spanMethod || rowCount == 0 || colCount == 0) return out;
    out.active = true;

    SpanPrefixCache localCache;
    SpanPrefixCache& cache = in.cache ? *in.cache : localCache;
    advanceSpanCache(cache, in);

    // 将与当前窗口 [rows.first, rows.last) × [columns.first, columns.last) 相交的合并块投影到网格
    const size_t total = rowCount * colCount;
    std::vector<const SpanBlock*> owner(total, nullptr);
    auto projectBlock = [&](const SpanBlock& blk) {
        if (blk.endViewRow <= in.rows.first || blk.startViewRow >= in.rows.last) return;
        if (blk.endVisualCol <= in.columns.first || blk.startVisualCol >= in.columns.last) return;
        const size_t r0 = std::max(blk.startViewRow, in.rows.first);
        const size_t r1 = std::min(blk.endViewRow, in.rows.last);
        const size_t c0 = std::max(blk.startVisualCol, in.columns.first);
        const size_t c1 = std::min(blk.endVisualCol, in.columns.last);
        for (size_t r = r0; r < r1; ++r) {
            const size_t base = (r - in.rows.first) * colCount;
            for (size_t c = c0; c < c1; ++c) {
                owner[base + (c - in.columns.first)] = &blk;
            }
        }
    };
    for (const SpanBlock& blk : cache.multiRowBlocks) {
        if (blk.startViewRow >= in.rows.last) break;
        projectBlock(blk);
    }
    auto itSingle = std::lower_bound(cache.singleRowBlocks.begin(), cache.singleRowBlocks.end(), in.rows.first,
                                     [](const SpanBlock& b, size_t r) { return b.startViewRow < r; });
    for (; itSingle != cache.singleRowBlocks.end() && itSingle->startViewRow < in.rows.last; ++itSingle) {
        projectBlock(*itSingle);
    }

    // 块的真实首行在视口内就画在首行；若首行已滚出视口顶边，内容落在本窗口首个可见行，并保留真实起点身份
    const size_t visibleRel = in.rows.visible > in.rows.first ? in.rows.visible - in.rows.first : 0;
    out.rows.resize(rowCount);
    for (size_t i = 0; i < rowCount; ++i) {
        const size_t viewRow = in.rows.first + i;
        const size_t dataRow = in.plan.rowAt(viewRow);
        size_t j = 0;
        while (j < colCount) {
            const SpanBlock* blk = owner[i * colCount + j];
            size_t end = j + 1;
            if (blk) {
                while (end < colCount && owner[i * colCount + end] == blk) ++end;
            }
            SpanCell cell;
            cell.first = in.columns.first + j;
            cell.last = in.columns.first + end;
            if (blk) {
                cell.originViewRow = blk->startViewRow;
                cell.originRow = blk->originRow;
                cell.originCol = blk->originCol;
                cell.head = (blk->startViewRow == viewRow) || (i == visibleRel && blk->startViewRow < viewRow);
                cell.tail = (blk->endViewRow == viewRow + 1);
                cell.leftEdge = (cell.first == blk->startVisualCol);
                cell.rightEdge = (cell.last == blk->endVisualCol);
            } else {
                cell.originViewRow = viewRow;
                cell.originRow = dataRow;
                cell.originCol = in.layout.columnOf(cell.first);
                cell.head = true;
                cell.tail = true;
                cell.leftEdge = true;
                cell.rightEdge = true;
            }
            out.rows[i].push_back(cell);
            j = end;
        }
    }
    return out;
}

std::vector<std::wstring> wideIds(const std::vector<std::string>& ids) {
    std::vector<std::wstring> out;
    out.reserve(ids.size());
    for (const std::string& text : ids) out.push_back(el::detail::utf8ToWide(text));
    return out;
}

}  // namespace el::ui
