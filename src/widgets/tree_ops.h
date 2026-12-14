// Tree 交互、状态、多选/重命名、键盘导航与拖拽逻辑声明（仅 widgets 内部使用）。
#pragma once

#include "el/core/drag.h"
#include "el/widgets/tree.h"
#include "tree_model.h"

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace el::ui::detail {

inline constexpr float kTreeDragThreshold = 4.f;
inline constexpr float kTreeDropEdgeRatio = 0.25f;
inline constexpr int kTreePageRows = 10;
inline constexpr float kTreeArrowSize = 16.f;
inline constexpr float kTreeItemGap = 4.f;
inline constexpr float kTreeRowPadX = 4.f;

struct TreeDragState {
    std::wstring dragKey;
    Point origin;
    bool active = false;
    bool external = false;
    std::wstring dropKey;
    TreeDropType dropType = TreeDropType::None;
};

struct TreeFlattenCache {
    const std::vector<TreeNode>* dataPtr = nullptr;
    uint64_t dataVersion = 0;
    uint64_t storeRev = 0;
    uint64_t childrenRev = 0;
    uint64_t cachedStoreRev = UINT64_MAX;
    uint64_t cachedChildrenRev = UINT64_MAX;
    bool storeActive = false;
    bool lazy = false;
    bool hasPropFilterMethod = false;
    uint64_t filterCmdRev = 0;
    std::set<std::wstring> expanded;
    std::wstring filter;
    std::shared_ptr<TreeModel> model;
};

struct TreeCtx {
    bool mounted = true;
    const std::vector<TreeNode>* data = nullptr;
    const std::vector<TreeNode>* roots = nullptr;
    bool showCheckbox = false;
    bool checkStrictly = false;
    bool checkOnClickNode = false;
    bool checkOnClickLeaf = false;
    bool autoExpandParent = false;
    bool expandOnClickNode = true;
    bool accordion = false;
    bool lazy = false;
    bool draggable = false;
    bool keyboardNavigation = true;
    float indent = 18.f;
    float checkboxSize = 15.f;
    TreeFilterFn filterMethod;
    std::function<void(const TreeNode&)> nodeSlot;
    std::function<void(const TreeNode&)> onNodeClick;
    std::function<void(const TreeNode&)> onNodeActivate;
    std::function<void(const TreeNode&, bool)> onExpand;
    std::function<void(const std::vector<std::wstring>&, const std::vector<std::wstring>&)> onCheckChange;
    std::function<void(const std::wstring&)> onCurrentChange;
    std::function<void(const std::wstring&, Point)> onNodeContextMenu;
    std::function<void(const std::wstring&, const std::wstring&, TreeDropType)> onDrop;
    std::function<void(const TreeDragEvent&)> onDragStart;
    std::function<void(const TreeDragEvent&)> onDragEnter;
    std::function<void(const TreeDragEvent&)> onDragLeave;
    std::function<void(const TreeDragEvent&)> onDragOver;
    std::function<void(const TreeDragEvent&)> onDragEnd;
    std::function<void(const TreeNode&)> onRetry;
    std::function<bool(const TreeNode&)> allowDrag;
    std::function<bool(const TreeNode&, const TreeNode&, TreeDropType)> allowDrop;
    std::function<void(const TreeNode&, std::vector<TreeNode>&)> loadChildren;
    TreeSelectionMode selectionMode = TreeSelectionMode::Single;
    std::string externalDragMime;
    std::function<DragPayload(const TreeNode&)> onMakeDragPayload;
    std::function<void(const std::vector<std::wstring>&)> onSelectionChange;
    std::function<bool(const TreeNode&)> allowRename;
    std::function<void(const std::wstring&, const std::wstring&)> onRename;
    std::shared_ptr<TreeFlattenCache> cache;
    mutable std::wstring lastClickKey;
    mutable double lastClickSec = 0.0;
    // 未越过 4px 拖拽阈值前的按压态仅存于本帧共享上下文，避免普通单击触发整树重组
    mutable std::wstring pendingDragKey;
    mutable Point pendingDragOrigin{};

    std::set<std::wstring> expandedKeys;
    std::set<std::wstring> checkedKeys;
    std::set<std::wstring> selectedKeys;
    bool controlledExpand = false;
    bool controlledCheck = false;
    bool controlledSelect = false;
};

struct TreeStates {
    State<std::set<std::wstring>> expanded;
    State<std::set<std::wstring>> checked;
    State<std::set<std::wstring>> selected;
    State<std::wstring> selectionAnchor;
    State<ChildCache> children;
    State<std::wstring> current;
    State<std::wstring> active;
    State<bool> focused;
    State<TreeDragState> drag;
    State<std::wstring> renamingKey;
    State<std::wstring> renameDraft;
};

struct FilterCmd {
    std::wstring text;
    TreeFilterFn method;
    uint64_t rev = 0;
};

std::set<std::wstring> treeToSet(const std::vector<std::wstring>& keys);
const std::vector<TreeNode>& treeRootsOrEmpty(const TreeCtx& ctx);
uint64_t treeKeySeed(const std::wstring& key);

std::set<std::wstring> treeInitialExpanded(const TreeProps& props, const std::vector<TreeNode>& data);
std::set<std::wstring> treeInitialChecked(const TreeProps& props, const std::vector<TreeNode>& data);
std::set<std::wstring> treeInitialSelected(const TreeProps& props);

std::set<std::wstring> treeBaseExpanded(const TreeCtx& ctx, const TreeStates& st);
std::set<std::wstring> treeBaseChecked(const TreeCtx& ctx, const TreeStates& st);
std::set<std::wstring> treeBaseSelected(const TreeCtx& ctx, const TreeStates& st);

void treeUpdateSelection(const TreeCtx& ctx, TreeStates st, const std::set<std::wstring>& next,
                         const std::wstring& anchor);
void treeStartRename(const TreeCtx& ctx, TreeStates st, const TreeNode& node, const std::wstring& key);
void treeCommitRename(const TreeCtx& ctx, TreeStates st, const std::wstring& key, const std::wstring& oldLabel);
void treeRetryLazy(const TreeCtx& ctx, TreeStates st, const TreeNode& node, const std::wstring& key);
void treeSetExpanded(const TreeCtx& ctx, TreeStates st, const std::shared_ptr<TreeModel>& model, size_t index,
                     bool expand);
void treeExpandAncestors(const TreeCtx& ctx, State<std::set<std::wstring>> expanded, const std::vector<TreeNode>& roots,
                         const ChildCache& cache, const std::wstring& key);
void treeToggleCheck(const TreeCtx& ctx, TreeStates st, const TreeNode& node, const std::wstring& key);
EventFn makeTreeRowHandler(const std::shared_ptr<const TreeCtx>& shared, TreeStates st,
                           std::shared_ptr<TreeModel> model, size_t index);
EventFn makeTreeRootHandler(const std::shared_ptr<const TreeCtx>& shared, TreeStates st,
                            std::shared_ptr<TreeModel> model);

}  // namespace el::ui::detail
