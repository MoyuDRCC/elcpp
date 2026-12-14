// Tree 交互、选区、内联重命名、懒加载、键盘与拖拽路由实现。
#include "tree_ops.h"

#include "el/widgets/interaction.h"

#include <algorithm>
#include <chrono>

namespace el::ui::detail {

using el::ui::invokeCopy;

std::set<std::wstring> treeToSet(const std::vector<std::wstring>& keys) {
    return std::set<std::wstring>(keys.begin(), keys.end());
}

const std::vector<TreeNode>& treeRootsOrEmpty(const TreeCtx& ctx) {
    return dataOrEmpty(ctx.roots);
}

uint64_t treeKeySeed(const std::wstring& key) {
    uint64_t seed = 1469598103934665603ull;
    for (const wchar_t ch : key) {
        seed ^= static_cast<uint64_t>(ch);
        seed *= 1099511628211ull;
    }
    return seed == 0 ? 1 : seed;
}

std::set<std::wstring> treeInitialExpanded(const TreeProps& props, const std::vector<TreeNode>& data) {
    std::set<std::wstring> set;
    if (props.defaultExpandedKeys) set.insert(props.defaultExpandedKeys->begin(), props.defaultExpandedKeys->end());
    if (props.defaultExpandAll) collectAllKeys(data, L"", set);
    return set;
}

std::set<std::wstring> treeInitialChecked(const TreeProps& props, const std::vector<TreeNode>& data) {
    if (!props.defaultCheckedKeys || props.defaultCheckedKeys->empty()) return {};
    return normalizedChecked(*props.defaultCheckedKeys, ChildCache{}, data, props.checkStrictly);
}

std::set<std::wstring> treeInitialSelected(const TreeProps& props) {
    if (props.defaultSelectedKeys && !props.defaultSelectedKeys->empty()) return treeToSet(*props.defaultSelectedKeys);
    if (!props.currentKey.empty()) return { std::wstring(props.currentKey) };
    return {};
}

std::set<std::wstring> treeBaseExpanded(const TreeCtx& ctx, const TreeStates& st) {
    return ctx.controlledExpand ? ctx.expandedKeys : st.expanded.peek();
}

std::set<std::wstring> treeBaseChecked(const TreeCtx& ctx, const TreeStates& st) {
    return ctx.controlledCheck ? ctx.checkedKeys : st.checked.peek();
}

std::set<std::wstring> treeBaseSelected(const TreeCtx& ctx, const TreeStates& st) {
    return ctx.controlledSelect ? ctx.selectedKeys : st.selected.peek();
}

void treeUpdateSelection(const TreeCtx& ctx, TreeStates st, const std::set<std::wstring>& next,
                         const std::wstring& anchor) {
    if (!ctx.controlledSelect) st.selected.set(next);
    if (!anchor.empty()) st.selectionAnchor.set(anchor);
    if (ctx.onSelectionChange) {
        std::vector<std::wstring> out(next.begin(), next.end());
        invokeCopy(ctx.onSelectionChange, out);
    }
}

namespace {

void applyRowSelection(const TreeCtx& ctx, TreeStates st, const TreeModel& model, size_t index, bool ctrl,
                       bool shift) {
    const TreeRow& row = model.rows[index];
    if (ctx.selectionMode == TreeSelectionMode::Single) {
        treeUpdateSelection(ctx, st, { row.key }, row.key);
        return;
    }
    std::set<std::wstring> next = treeBaseSelected(ctx, st);
    std::wstring anchor = st.selectionAnchor.peek();
    if (shift && !anchor.empty()) {
        const int anchorIdx = model.indexOf(anchor);
        if (anchorIdx >= 0) {
            if (!ctrl) next.clear();
            const size_t lo = std::min(static_cast<size_t>(anchorIdx), index);
            const size_t hi = std::max(static_cast<size_t>(anchorIdx), index);
            for (size_t i = lo; i <= hi; ++i) {
                if (!model.rows[i].node->disabled) next.insert(model.rows[i].key);
            }
        } else {
            next = { row.key };
            anchor = row.key;
        }
    } else if (ctrl) {
        if (next.count(row.key) != 0) next.erase(row.key);
        else next.insert(row.key);
        anchor = row.key;
    } else {
        next = { row.key };
        anchor = row.key;
    }
    treeUpdateSelection(ctx, st, next, anchor);
}

void loadLazy(const TreeCtx& ctx, TreeStates st, const TreeNode& node, const std::wstring& key, bool retry = false) {
    if (!ctx.lazy || node.isLeaf || !node.children.empty() || node.loading) return;
    if (!retry && (node.error || st.children.peek().count(key) != 0)) return;
    std::vector<TreeNode> kids;
    if (ctx.loadChildren) invokeCopy(ctx.loadChildren, node, kids);
    st.children.mutate()[key] = std::move(kids);
    st.children.touch();
    if (ctx.cache) ++ctx.cache->childrenRev;
}

void expandAncestors(const TreeCtx& ctx, State<std::set<std::wstring>> expanded, const std::vector<TreeNode>& roots,
                     const ChildCache& cache, const std::wstring& key) {
    if (!ctx.autoExpandParent || ctx.controlledExpand) return;
    const std::vector<std::wstring> chain = ancestorsOf(roots, cache, key);
    if (chain.empty()) return;
    std::set<std::wstring> next = expanded.peek();
    next.insert(chain.begin(), chain.end());
    expanded.set(std::move(next));
}

void activateRow(const TreeCtx& ctx, TreeStates st, const std::shared_ptr<TreeModel>& model, size_t index,
                 Point local, bool ctrl, bool shift) {
    const TreeRow& row = model->rows[index];
    const TreeNode& node = *row.node;
    if (node.disabled) return;
    st.active.set(row.key);

    const float padLeft = kTreeRowPadX + ctx.indent * static_cast<float>(row.depth);
    const float checkStart = padLeft + kTreeArrowSize + kTreeItemGap;
    if (row.hasChildren && local.x < padLeft + kTreeArrowSize) {
        treeSetExpanded(ctx, st, model, index, !row.expanded);
        return;
    }
    if (ctx.showCheckbox && local.x >= checkStart && local.x < checkStart + ctx.checkboxSize) {
        treeToggleCheck(ctx, st, node, row.key);
        return;
    }
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const bool isDoubleClick = !ctrl && !shift && ctx.lastClickKey == row.key && (now - ctx.lastClickSec) <= 0.4;
    ctx.lastClickKey = isDoubleClick ? std::wstring{} : row.key;
    ctx.lastClickSec = isDoubleClick ? 0.0 : now;

    applyRowSelection(ctx, st, *model, index, ctrl, shift);
    st.current.set(row.key);
    if (ctx.onCurrentChange) invokeCopy(ctx.onCurrentChange, row.key);
    if (ctx.onNodeClick) invokeCopy(ctx.onNodeClick, node);
    const bool clickChecks = !ctx.checkOnClickLeaf || !row.hasChildren;
    if (ctx.showCheckbox && ctx.checkOnClickNode && clickChecks) treeToggleCheck(ctx, st, node, row.key);
    if (isDoubleClick) {
        if (row.hasChildren && !ctx.expandOnClickNode) {
            treeSetExpanded(ctx, st, model, index, !row.expanded);
        }
        if (ctx.onNodeActivate) invokeCopy(ctx.onNodeActivate, node);
        return;
    }
    if (row.hasChildren && ctx.expandOnClickNode && !ctrl && !shift) treeSetExpanded(ctx, st, model, index, !row.expanded);
}

int edgeEnabled(const TreeModel& model, int dir) {
    for (size_t i = 0; i < model.rows.size(); ++i) {
        const size_t index = dir > 0 ? i : model.rows.size() - 1 - i;
        if (!model.rows[index].node->disabled) return static_cast<int>(index);
    }
    return -1;
}

bool moveActive(const TreeModel& model, TreeStates st, int index, int dir, int steps) {
    std::vector<int> rows;
    for (size_t i = 0; i < model.rows.size(); ++i) {
        if (!model.rows[i].node->disabled) rows.push_back(static_cast<int>(i));
    }
    if (rows.empty()) return false;
    const int total = static_cast<int>(rows.size());
    int cur = dir > 0 ? -1 : total;
    if (index >= 0) {
        const auto it = std::find(rows.begin(), rows.end(), index);
        cur = it != rows.end() ? static_cast<int>(it - rows.begin()) : (dir > 0 ? -1 : total);
    }
    int next = (cur + dir * steps) % total;
    if (next < 0) next += total;
    st.active.set(model.rows[static_cast<size_t>(rows[static_cast<size_t>(next)])].key);
    return true;
}

bool handleKey(const TreeCtx& ctx, TreeStates st, const std::shared_ptr<TreeModel>& model, Event& e) {
    // 禁用键盘导航或正处于行内 F2 重命名时，交还给内联输入框或上层处理
    if (!ctx.keyboardNavigation || !st.renamingKey.peek().empty() || model->rows.empty()) return false;
    const int index = model->indexOf(st.active.peek());
    const size_t cur = static_cast<size_t>(index < 0 ? 0 : index);

    switch (e.vk) {
        case Key::kDown:
        case Key::kUp:
            if (!moveActive(*model, st, index, e.vk == Key::kDown ? 1 : -1, 1)) return false;
            e.stop();
            return true;
        case Key::kPageDown:
        case Key::kPageUp:
            if (!moveActive(*model, st, index, e.vk == Key::kPageDown ? 1 : -1, kTreePageRows)) return false;
            e.stop();
            return true;
        case Key::kHome:
        case Key::kEnd: {
            const int row = edgeEnabled(*model, e.vk == Key::kHome ? 1 : -1);
            if (row < 0) return false;
            st.active.set(model->rows[static_cast<size_t>(row)].key);
            e.stop();
            return true;
        }
        case Key::kRight: {
            const TreeRow& row = model->rows[cur];
            if (!row.hasChildren) return false;
            e.stop();
            if (!row.expanded) {
                treeSetExpanded(ctx, st, model, cur, true);
            } else if (cur + 1 < model->rows.size() && model->rows[cur + 1].depth > row.depth) {
                st.active.set(model->rows[cur + 1].key);
            }
            return true;
        }
        case Key::kLeft: {
            const TreeRow& row = model->rows[cur];
            if (row.hasChildren && row.expanded) {
                treeSetExpanded(ctx, st, model, cur, false);
                e.stop();
                return true;
            }
            const int parent = row.parentKey.empty() ? -1 : model->indexOf(row.parentKey);
            if (parent < 0) return false;
            st.active.set(model->rows[static_cast<size_t>(parent)].key);
            e.stop();
            return true;
        }
        case Key::kEnter: {
            const TreeRow& row = model->rows[cur];
            if (row.node->disabled) return false;
            // 预先拷贝节点快照，防止 onCurrentChange / onExpand 触发外部数据源重建导致 row.node 悬垂
            const TreeNode nodeCopy = *row.node;
            const std::wstring keyCopy = row.key;
            const bool hasChildren = row.hasChildren;
            const bool wasExpanded = row.expanded;
            st.current.set(keyCopy);
            if (ctx.onCurrentChange) invokeCopy(ctx.onCurrentChange, keyCopy);
            if (ctx.onNodeActivate) {
                if (hasChildren) treeSetExpanded(ctx, st, model, cur, !wasExpanded);
                invokeCopy(ctx.onNodeActivate, nodeCopy);
            } else if (ctx.showCheckbox) {
                treeToggleCheck(ctx, st, nodeCopy, keyCopy);
            } else if (hasChildren) {
                treeSetExpanded(ctx, st, model, cur, !wasExpanded);
            }
            e.stop();
            return true;
        }
        case Key::kSpace: {
            const TreeRow& row = model->rows[cur];
            if (row.node->disabled) return false;
            if (ctx.showCheckbox) treeToggleCheck(ctx, st, *row.node, row.key);
            else if (row.hasChildren) treeSetExpanded(ctx, st, model, cur, !row.expanded);
            e.stop();
            return true;
        }
        case Key::kF2: {
            const TreeRow& row = model->rows[cur];
            if (!ctx.onRename || row.node->disabled) return false;
            treeStartRename(ctx, st, *row.node, row.key);
            e.stop();
            return true;
        }
        case 'A': {
            if (!e.ctrl || ctx.selectionMode != TreeSelectionMode::Multiple) return false;
            std::set<std::wstring> all;
            for (const TreeRow& r : model->rows) {
                if (!r.node->disabled) all.insert(r.key);
            }
            treeUpdateSelection(ctx, st, all, model->rows[cur].key);
            e.stop();
            return true;
        }
        default: return false;
    }
}

TreeDragEvent dragEvent(const TreeModel& model, const std::wstring& dragKey, const std::wstring& dropKey,
                        TreeDropType type, Point pos) {
    TreeDragEvent event;
    event.dragging = model.node(dragKey);
    event.target = model.node(dropKey);
    event.draggingKey = dragKey;
    event.targetKey = dropKey;
    event.dropType = type;
    event.windowPos = pos;
    return event;
}

bool resolveDrop(const TreeCtx& ctx, const TreeModel& model, const std::wstring& dragKey, Point pos,
                 std::wstring& dropKey, TreeDropType& type) {
    const int dragIndex = model.indexOf(dragKey);
    if (dragIndex < 0) return false;
    const TreeNode& dragNode = *model.rows[static_cast<size_t>(dragIndex)].node;
    for (size_t i = 0; i < model.rows.size(); ++i) {
        const TreeRow& row = model.rows[i];
        Rect rect;
        if (!nodeRect(row.ref, &rect) || !rect.contains(pos)) continue;
        if (row.key == dragKey) return false;
        for (std::wstring up = row.parentKey; !up.empty();) {
            if (up == dragKey) return false;
            const int upIndex = model.indexOf(up);
            if (upIndex < 0) break;
            up = model.rows[static_cast<size_t>(upIndex)].parentKey;
        }
        const float t = rect.h > 0.f ? (pos.y - rect.y) / rect.h : 0.5f;
        TreeDropType want = t < kTreeDropEdgeRatio ? TreeDropType::Before
                            : (t > 1.f - kTreeDropEdgeRatio ? TreeDropType::After : TreeDropType::Inner);
        auto allowed = [&](TreeDropType candidate) {
            return !ctx.allowDrop || invokeCopy(ctx.allowDrop, dragNode, *row.node, candidate);
        };
        if (want == TreeDropType::Inner && (!row.hasChildren || !allowed(TreeDropType::Inner))) {
            want = t < 0.5f ? TreeDropType::Before : TreeDropType::After;
        }
        if (!allowed(want)) return false;
        dropKey = row.key;
        type = want;
        return true;
    }
    return false;
}

}  // namespace

void treeStartRename(const TreeCtx& ctx, TreeStates st, const TreeNode& node, const std::wstring& key) {
    if (node.disabled || !ctx.onRename) return;
    if (ctx.allowRename && !invokeCopy(ctx.allowRename, node)) return;
    st.renamingKey.set(key);
    st.renameDraft.set(node.label);
}

void treeCommitRename(const TreeCtx& ctx, TreeStates st, const std::wstring& key, const std::wstring& oldLabel) {
    if (st.renamingKey.peek() != key) return;
    const std::wstring draft = st.renameDraft.peek();
    st.renamingKey.set(std::wstring{});
    if (!draft.empty() && draft != oldLabel && ctx.onRename) invokeCopy(ctx.onRename, key, draft);
}

void treeRetryLazy(const TreeCtx& ctx, TreeStates st, const TreeNode& node, const std::wstring& key) {
    if (ctx.onRetry) {
        invokeCopy(ctx.onRetry, node);
        return;
    }
    loadLazy(ctx, st, node, key, true);
}

void treeSetExpanded(const TreeCtx& ctx, TreeStates st, const std::shared_ptr<TreeModel>& model, size_t index,
                     bool expand) {
    const TreeRow& row = model->rows[index];
    if (expand) loadLazy(ctx, st, *row.node, row.key);
    std::set<std::wstring> next = treeBaseExpanded(ctx, st);
    if (expand) {
        if (ctx.accordion) {
            for (const TreeRow& sibling : model->rows) {
                if (sibling.parentKey == row.parentKey && sibling.key != row.key) next.erase(sibling.key);
            }
        }
        next.insert(row.key);
    } else {
        next.erase(row.key);
    }
    if (!ctx.controlledExpand) st.expanded.set(next);
    if (ctx.onExpand) invokeCopy(ctx.onExpand, *row.node, expand);
}

void treeToggleCheck(const TreeCtx& ctx, TreeStates st, const TreeNode& node, const std::wstring& key) {
    if (node.disabled) return;
    const std::vector<TreeNode>& roots = treeRootsOrEmpty(ctx);
    const ChildCache& cache = st.children.peek();
    std::set<std::wstring> next = treeBaseChecked(ctx, st);
    const bool on = next.count(key) == 0;
    if (ctx.checkStrictly) {
        if (on) next.insert(key);
        else next.erase(key);
    } else {
        applySubtree(node, key, on, cache, next);
        syncAll(roots, cache, next);
    }
    if (!ctx.controlledCheck) st.checked.set(next);
    if (ctx.onCheckChange) {
        const TreeCheckAnalysis analysis = analyzeChecked(roots, cache, next, ctx.checkStrictly, false);
        invokeCopy(ctx.onCheckChange, analysis.full, analysis.half);
    }
    if (on) expandAncestors(ctx, st.expanded, roots, cache, key);
}

void treeExpandAncestors(const TreeCtx& ctx, State<std::set<std::wstring>> expanded, const std::vector<TreeNode>& roots,
                         const ChildCache& cache, const std::wstring& key) {
    expandAncestors(ctx, expanded, roots, cache, key);
}

EventFn makeTreeRowHandler(const std::shared_ptr<const TreeCtx>& shared, TreeStates st,
                           std::shared_ptr<TreeModel> model, size_t index) {
    return [shared, st, model, index](Event& e) -> bool {
        const TreeCtx& ctx = *shared;
        const TreeRow& row = model->rows[index];
        switch (e.type) {
            case EventType::PointerDown: {
                if (e.button == 1) {
                    if (!ctx.onNodeContextMenu) return false;
                    invokeCopy(ctx.onNodeContextMenu, row.key, e.windowPos);
                    e.stop();
                    return true;
                }
                if (e.button != 0) return false;
                if (ctx.draggable && !row.node->disabled &&
                    (!ctx.allowDrag || invokeCopy(ctx.allowDrag, *row.node))) {
                    ctx.pendingDragKey = row.key;
                    ctx.pendingDragOrigin = e.windowPos;
                }
                e.stop();
                return true;
            }
            case EventType::PointerMove: {
                if (!ctx.draggable) return false;
                TreeDragState session = st.drag.peek();
                if (!session.active) {
                    if (ctx.pendingDragKey != row.key) return false;
                    const float dx = e.windowPos.x - ctx.pendingDragOrigin.x;
                    const float dy = e.windowPos.y - ctx.pendingDragOrigin.y;
                    if (dx * dx + dy * dy <= kTreeDragThreshold * kTreeDragThreshold) return false;
                    session.dragKey = ctx.pendingDragKey;
                    session.origin = ctx.pendingDragOrigin;
                    session.active = true;
                    ctx.pendingDragKey.clear();
                    if (ctx.onDragStart)
                        invokeCopy(ctx.onDragStart,
                                   dragEvent(*model, session.dragKey, L"", TreeDropType::None, e.windowPos));
                    if (!ctx.externalDragMime.empty() || ctx.onMakeDragPayload) {
                        DragPayload payload;
                        if (ctx.onMakeDragPayload) {
                            payload = invokeCopy(ctx.onMakeDragPayload, *row.node);
                        } else {
                            payload.mimeType = ctx.externalDragMime;
                            payload.summary = row.node->label;
                            payload.filePaths = { row.key };
                        }
                        if (el::beginDrag(std::move(payload), row.ref)) {
                            session.external = true;
                            st.drag.set(session);
                            e.stop();
                            return true;
                        }
                    }
                    st.drag.set(session);
                } else {
                    if (session.dragKey != row.key || session.external) return false;
                }
                std::wstring dropKey;
                TreeDropType type = TreeDropType::None;
                resolveDrop(ctx, *model, session.dragKey, e.windowPos, dropKey, type);
                if (session.dropKey != dropKey || session.dropType != type) {
                    if (ctx.onDragLeave && !session.dropKey.empty()) {
                        invokeCopy(ctx.onDragLeave,
                                   dragEvent(*model, session.dragKey, session.dropKey, session.dropType, e.windowPos));
                    }
                    session.dropKey = dropKey;
                    session.dropType = type;
                    st.drag.set(session);
                    if (ctx.onDragEnter && !dropKey.empty()) {
                        invokeCopy(ctx.onDragEnter,
                                   dragEvent(*model, session.dragKey, dropKey, type, e.windowPos));
                    }
                }
                if (ctx.onDragOver && !dropKey.empty()) {
                    invokeCopy(ctx.onDragOver, dragEvent(*model, session.dragKey, dropKey, type, e.windowPos));
                }
                if (Window* w = currentWindow()) {
                    w->setCursor(type == TreeDropType::None ? CursorShape::NotAllowed : CursorShape::Hand);
                }
                e.stop();
                return true;
            }
            case EventType::DragEnd: {
                TreeDragState session = st.drag.peek();
                if (!session.dragKey.empty()) {
                    if (session.active && ctx.onDragEnd) {
                        invokeCopy(ctx.onDragEnd,
                                   dragEvent(*model, session.dragKey, L"", TreeDropType::None, e.windowPos));
                    }
                    st.drag.set(TreeDragState{});
                    e.stop();
                    return true;
                }
                return false;
            }
            case EventType::PointerUp: {
                ctx.pendingDragKey.clear();
                TreeDragState session = st.drag.peek();
                if (!session.dragKey.empty()) {
                    const bool dragging = session.active;
                    const bool dropped = dragging && !session.external && session.dropType != TreeDropType::None;
                    if (dragging) {
                        if (ctx.onDragEnd) {
                            invokeCopy(ctx.onDragEnd,
                                       dragEvent(*model, session.dragKey, session.dropKey, session.dropType,
                                                 e.windowPos));
                        }
                        if (dropped && ctx.onDrop) {
                            invokeCopy(ctx.onDrop, session.dragKey, session.dropKey, session.dropType);
                        }
                    }
                    st.drag.set(TreeDragState{});
                    if (dragging) {
                        e.stop();
                        return true;
                    }
                }
                if (e.button != 0 || !e.insideBounds()) return false;
                activateRow(ctx, st, model, index, e.pos, e.ctrl, e.shift);
                e.stop();
                return true;
            }
            default: return false;
        }
    };
}

EventFn makeTreeRootHandler(const std::shared_ptr<const TreeCtx>& shared, TreeStates st,
                            std::shared_ptr<TreeModel> model) {
    return [shared, st, model](Event& e) -> bool {
        const TreeCtx& ctx = *shared;
        switch (e.type) {
            case EventType::FocusIn:
                if (!st.focused.peek()) st.focused.set(true);
                return false;
            case EventType::FocusOut:
                if (st.focused.peek()) st.focused.set(false);
                return false;
            case EventType::KeyDown: return handleKey(ctx, st, model, e);
            default: return false;
        }
    };
}

}  // namespace el::ui::detail
