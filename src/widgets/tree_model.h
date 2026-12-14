// 树的数据层：可见行展开、过滤命中、勾选三态与结构变更（17 §14）。
// 纯数据推导，不碰组合、布局与绘制；tree.cpp 只负责组装与事件分派。
#pragma once

#include "el/widgets/tree.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui::detail {

// 懒加载结果缓存：键存在即"已加载"，结果为空视为叶子
using ChildCache = std::map<std::wstring, std::vector<TreeNode>>;
using TreeFilterFn = std::function<bool(const TreeNode&, std::wstring_view)>;

// 一次组装的可见行快照：绘制、命中与键盘导航共用同一份顺序
struct TreeRow {
    const TreeNode* node = nullptr;
    std::wstring key;
    std::wstring parentKey;
    int depth = 0;
    bool hasChildren = false;  // 有子节点或可懒加载：决定箭头是否出现
    bool expanded = false;     // 子节点是否已展开显示
    NodeRef ref;
};

struct TreeModel {
    std::vector<TreeRow> rows;

    int indexOf(const std::wstring& key) const;
    const TreeNode* node(const std::wstring& key) const;
};

// 内部可变树模型：data 是初始模型；首次结构变更时深拷贝，data 指针变化时重建
struct TreeStore {
    bool active = false;
    const std::vector<TreeNode>* source = nullptr;
    std::vector<TreeNode> roots;
};

// 勾选分析：marks 供行内三态绘制，full / half 供回调，halfNodes 供查询
struct TreeCheckAnalysis {
    std::map<std::wstring, int> marks;
    std::vector<std::wstring> full;
    std::vector<std::wstring> half;
    std::vector<TreeNode> halfNodes;
};

const std::vector<TreeNode>& dataOrEmpty(const std::vector<TreeNode>* data);
// 当帧生效的树根：未发生结构变更时直接用 data，调用方原地改数据也照样生效
const std::vector<TreeNode>& currentRoots(const TreeStore& store, const std::vector<TreeNode>* data);
// 可写树根：首次调用把 data 深拷贝进 store，之后由结构变更维护
std::vector<TreeNode>& mutableRoots(TreeStore& store, const std::vector<TreeNode>* data);

const std::vector<TreeNode>* childrenOf(const TreeNode& node, const ChildCache& cache, const std::wstring& key);
const TreeNode* findNode(const std::vector<TreeNode>& nodes, const ChildCache& cache, const std::wstring& key);
// 祖先键链：根在前、直接父节点在末；未命中返回空
std::vector<std::wstring> ancestorsOf(const std::vector<TreeNode>& nodes, const ChildCache& cache,
                                      const std::wstring& key);

// 过滤命中集合：命中节点与祖先都收进来
void collectMatches(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, std::wstring_view text,
                    const TreeFilterFn& method, const ChildCache& cache, std::set<std::wstring>& keep);
// 展开可见行：过滤态只走命中路径并恒展开，非过滤态按手工展开集合
void flattenRows(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, int depth, const ChildCache& cache,
                 const std::set<std::wstring>& expanded, const std::set<std::wstring>* keep, bool lazy,
                 std::vector<TreeRow>& out);
void collectAllKeys(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, std::set<std::wstring>& out);

// 外部给的勾选键归一化：严格模式原样采纳，否则补齐子树并自底向上同步祖先
std::set<std::wstring> normalizedChecked(const std::vector<std::wstring>& keys, const ChildCache& cache,
                                         const std::vector<TreeNode>& roots, bool strict);
// 子树整体勾选 / 取消；disabled 节点与 disabled 子树不参与
void applySubtree(const TreeNode& node, const std::wstring& key, bool on, const ChildCache& cache,
                  std::set<std::wstring>& checked);
// 自底向上同步父子关系：子节点全选中才置父节点选中
void syncAll(const std::vector<TreeNode>& roots, const ChildCache& cache, std::set<std::wstring>& checked);
TreeCheckAnalysis analyzeChecked(const std::vector<TreeNode>& roots, const ChildCache& cache,
                                 const std::set<std::wstring>& checked, bool strict, bool wantNodes);

// 结构变更：键重复或目标不存在时返回 false 且不改动模型
bool appendChild(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& parentKey,
                 const TreeNode& node);
bool insertSibling(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& targetKey,
                   const TreeNode& node, bool before);
bool removeNode(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& key);
bool replaceChildren(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& key,
                     const std::vector<TreeNode>& children);

}  // namespace el::ui::detail
