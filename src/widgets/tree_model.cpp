// 树数据层实现：键推导、查找、可见行、勾选三态与结构变更（17 §14）。
#include "tree_model.h"

#include <algorithm>
#include <cstddef>
#include <cwctype>

namespace el::ui::detail {
namespace {

const std::vector<TreeNode>& emptyRoots() {
    static const std::vector<TreeNode> kEmpty;
    return kEmpty;
}

// 兜底键：父路径 + 下标，key 为空的节点也有稳定标识
std::wstring childKey(const std::wstring& parentKey, size_t index) {
    return parentKey.empty() ? std::to_wstring(index) : parentKey + L"/" + std::to_wstring(index);
}

std::wstring keyOf(const TreeNode& node, const std::wstring& fallback) {
    return node.key.empty() ? fallback : node.key;
}

// 大小写无关子串匹配：默认过滤规则
bool containsFold(std::wstring_view text, std::wstring_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > text.size()) return false;
    for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && std::towlower(text[i + k]) == std::towlower(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

// 递归查找：父键一路带下去，空 key 的节点也能用兜底键命中
const TreeNode* findIn(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, const ChildCache& cache,
                       const std::wstring& key) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const std::wstring k = keyOf(nodes[i], childKey(parentKey, i));
        if (k == key) return &nodes[i];
        if (const std::vector<TreeNode>* kids = childrenOf(nodes[i], cache, k)) {
            if (const TreeNode* hit = findIn(*kids, k, cache, key)) return hit;
        }
    }
    return nullptr;
}

// 祖先链：命中时返回 true，chain 上是从根到直接父节点的键
bool chainTo(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, const ChildCache& cache,
             const std::wstring& key, std::vector<std::wstring>& chain) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const std::wstring k = keyOf(nodes[i], childKey(parentKey, i));
        if (k == key) return true;
        if (const std::vector<TreeNode>* kids = childrenOf(nodes[i], cache, k)) {
            chain.push_back(k);
            if (chainTo(*kids, k, cache, key, chain)) return true;
            chain.pop_back();
        }
    }
    return false;
}

// 命中规则：调用方给的规则优先，否则按标签子串（大小写无关）
bool isFilterHit(const TreeNode& node, std::wstring_view text, const TreeFilterFn& method) {
    return method ? method(node, text) : containsFold(node.label, text);
}

// 命中集合：命中节点与其祖先都要显示，返回子树内是否有命中
bool collectHits(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, std::wstring_view text,
                 const TreeFilterFn& method, const ChildCache& cache, std::set<std::wstring>& keep) {
    bool any = false;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const std::wstring key = keyOf(nodes[i], childKey(parentKey, i));
        const bool self = isFilterHit(nodes[i], text, method);
        // 懒加载已取回的子节点同样参与过滤，否则展开过就搜不到它们
        const std::vector<TreeNode>* kids = childrenOf(nodes[i], cache, key);
        const bool child = kids != nullptr && collectHits(*kids, key, text, method, cache, keep);
        if (self || child) {
            keep.insert(key);
            any = true;
        }
    }
    return any;
}

// 三态：2 全选 / 1 半选 / 0 未选；严格模式没有半选
int markOf(const TreeNode& node, const std::wstring& key, const ChildCache& cache, const std::set<std::wstring>& checked,
           bool strict, std::map<std::wstring, int>& marks) {
    bool anyChild = false;
    if (const std::vector<TreeNode>* kids = childrenOf(node, cache, key)) {
        for (size_t i = 0; i < kids->size(); ++i) {
            const TreeNode& child = (*kids)[i];
            const int mark = markOf(child, keyOf(child, childKey(key, i)), cache, checked, strict, marks);
            if (!child.disabled && mark != 0) anyChild = true;
        }
    }
    const int mark = checked.count(key) != 0 ? 2 : ((!strict && anyChild) ? 1 : 0);
    marks[key] = mark;
    return mark;
}

// 按数据顺序展开分析结果：全选 / 半选键表，半选节点按需复制
void collectMarked(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, const ChildCache& cache,
                   const std::map<std::wstring, int>& marks, bool wantNodes, TreeCheckAnalysis& out) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const std::wstring key = keyOf(nodes[i], childKey(parentKey, i));
        const auto it = marks.find(key);
        if (it != marks.end()) {
            if (it->second == 2) {
                out.full.push_back(key);
            } else if (it->second == 1) {
                out.half.push_back(key);
                if (wantNodes) out.halfNodes.push_back(nodes[i]);
            }
        }
        if (const std::vector<TreeNode>* kids = childrenOf(nodes[i], cache, key)) {
            collectMarked(*kids, key, cache, marks, wantNodes, out);
        }
    }
}

// 可写定位：节点所在的兄弟列表与下标
struct Located {
    std::vector<TreeNode>* siblings = nullptr;
    size_t index = 0;
};

// 懒加载来的子节点先落到 children 上，之后的下标才有稳定归属
std::vector<TreeNode>* writableChildren(TreeNode& node, const ChildCache& cache, const std::wstring& key) {
    if (node.children.empty()) {
        const auto it = cache.find(key);
        if (it != cache.end()) node.children = it->second;
    }
    return &node.children;
}

bool locate(std::vector<TreeNode>& nodes, const std::wstring& parentKey, const ChildCache& cache,
            const std::wstring& key, Located& out) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const std::wstring k = keyOf(nodes[i], childKey(parentKey, i));
        if (k == key) {
            out.siblings = &nodes;
            out.index = i;
            return true;
        }
        if (locate(*writableChildren(nodes[i], cache, k), k, cache, key, out)) return true;
    }
    return false;
}

// 键必须唯一：同键节点会让勾选 / 展开集合失去意义
bool keyTaken(const std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& key) {
    return key.empty() || findIn(roots, L"", cache, key) != nullptr;
}

}  // namespace

int TreeModel::indexOf(const std::wstring& key) const {
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].key == key) return static_cast<int>(i);
    }
    return -1;
}

const TreeNode* TreeModel::node(const std::wstring& key) const {
    const int index = indexOf(key);
    return index < 0 ? nullptr : rows[static_cast<size_t>(index)].node;
}

const std::vector<TreeNode>& dataOrEmpty(const std::vector<TreeNode>* data) {
    return data ? *data : emptyRoots();
}

const std::vector<TreeNode>& currentRoots(const TreeStore& store, const std::vector<TreeNode>* data) {
    return store.active ? store.roots : dataOrEmpty(data);
}

std::vector<TreeNode>& mutableRoots(TreeStore& store, const std::vector<TreeNode>* data) {
    if (!store.active) {
        store.roots = dataOrEmpty(data);
        store.active = true;
        store.source = data;
    }
    return store.roots;
}

const std::vector<TreeNode>* childrenOf(const TreeNode& node, const ChildCache& cache, const std::wstring& key) {
    if (!node.children.empty()) return &node.children;
    const auto it = cache.find(key);
    return it == cache.end() ? nullptr : &it->second;
}

const TreeNode* findNode(const std::vector<TreeNode>& nodes, const ChildCache& cache, const std::wstring& key) {
    return findIn(nodes, L"", cache, key);
}

std::vector<std::wstring> ancestorsOf(const std::vector<TreeNode>& nodes, const ChildCache& cache,
                                      const std::wstring& key) {
    std::vector<std::wstring> chain;
    chainTo(nodes, L"", cache, key, chain);
    return chain;
}

void collectMatches(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, std::wstring_view text,
                    const TreeFilterFn& method, const ChildCache& cache, std::set<std::wstring>& keep) {
    collectHits(nodes, parentKey, text, method, cache, keep);
}

void flattenRows(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, int depth, const ChildCache& cache,
                 const std::set<std::wstring>& expanded, const std::set<std::wstring>* keep, bool lazy,
                 std::vector<TreeRow>& out) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const TreeNode& node = nodes[i];
        const std::wstring key = keyOf(node, childKey(parentKey, i));
        if (keep && keep->count(key) == 0) continue;
        const std::vector<TreeNode>* kids = childrenOf(node, cache, key);
        const bool hasChildren = kids ? !kids->empty() : (lazy && !node.isLeaf);
        // 懒加载子节点尚未取回时保持收起：展开动作本身才会触发 loadChildren
        const bool expandedNow = hasChildren && kids && (keep ? true : expanded.count(key) != 0);
        out.push_back(TreeRow{ &node, key, parentKey, depth, hasChildren, expandedNow, NodeRef{} });
        if (expandedNow) flattenRows(*kids, key, depth + 1, cache, expanded, keep, lazy, out);
    }
}

void collectAllKeys(const std::vector<TreeNode>& nodes, const std::wstring& parentKey, std::set<std::wstring>& out) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const std::wstring key = keyOf(nodes[i], childKey(parentKey, i));
        out.insert(key);
        collectAllKeys(nodes[i].children, key, out);
    }
}

void applySubtree(const TreeNode& node, const std::wstring& key, bool on, const ChildCache& cache,
                  std::set<std::wstring>& checked) {
    if (node.disabled) return;
    if (on) checked.insert(key);
    else checked.erase(key);
    const std::vector<TreeNode>* kids = childrenOf(node, cache, key);
    if (!kids) return;
    for (size_t i = 0; i < kids->size(); ++i) {
        applySubtree((*kids)[i], keyOf((*kids)[i], childKey(key, i)), on, cache, checked);
    }
}

namespace {

// 自底向上同步父子关系；返回该节点是否选中
bool syncNode(const TreeNode& node, const std::wstring& key, const ChildCache& cache, std::set<std::wstring>& checked) {
    bool any = false;
    bool all = true;
    if (const std::vector<TreeNode>* kids = childrenOf(node, cache, key)) {
        for (size_t i = 0; i < kids->size(); ++i) {
            const TreeNode& child = (*kids)[i];
            const bool childAll = syncNode(child, keyOf(child, childKey(key, i)), cache, checked);
            if (child.disabled) continue;
            any = true;
            all = all && childAll;
        }
    }
    // 没有可勾选子节点（叶子，或子节点全部禁用）时保持自身已有状态
    if (any && all) checked.insert(key);
    else if (any) checked.erase(key);
    return checked.count(key) != 0;
}

}  // namespace

void syncAll(const std::vector<TreeNode>& roots, const ChildCache& cache, std::set<std::wstring>& checked) {
    for (size_t i = 0; i < roots.size(); ++i) {
        syncNode(roots[i], keyOf(roots[i], childKey(L"", i)), cache, checked);
    }
}

std::set<std::wstring> normalizedChecked(const std::vector<std::wstring>& keys, const ChildCache& cache,
                                         const std::vector<TreeNode>& roots, bool strict) {
    std::set<std::wstring> set;
    for (const std::wstring& wanted : keys) {
        const TreeNode* node = findNode(roots, cache, wanted);
        if (!node) continue;
        if (strict) set.insert(wanted);
        else applySubtree(*node, wanted, true, cache, set);
    }
    if (!strict) syncAll(roots, cache, set);
    return set;
}

TreeCheckAnalysis analyzeChecked(const std::vector<TreeNode>& roots, const ChildCache& cache,
                                 const std::set<std::wstring>& checked, bool strict, bool wantNodes) {
    TreeCheckAnalysis out;
    for (size_t i = 0; i < roots.size(); ++i) {
        markOf(roots[i], keyOf(roots[i], childKey(L"", i)), cache, checked, strict, out.marks);
    }
    collectMarked(roots, L"", cache, out.marks, wantNodes, out);
    return out;
}

bool appendChild(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& parentKey,
                 const TreeNode& node) {
    if (keyTaken(roots, cache, node.key)) return false;
    if (parentKey.empty()) {
        roots.push_back(node);
        return true;
    }
    Located at;
    if (!locate(roots, L"", cache, parentKey, at)) return false;
    TreeNode& parent = (*at.siblings)[at.index];
    writableChildren(parent, cache, parentKey)->push_back(node);
    return true;
}

bool insertSibling(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& targetKey,
                   const TreeNode& node, bool before) {
    if (keyTaken(roots, cache, node.key)) return false;
    Located at;
    if (!locate(roots, L"", cache, targetKey, at)) return false;
    std::vector<TreeNode>& list = *at.siblings;
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(at.index + (before ? 0 : 1)), node);
    return true;
}

bool removeNode(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& key) {
    Located at;
    if (!locate(roots, L"", cache, key, at)) return false;
    std::vector<TreeNode>& list = *at.siblings;
    list.erase(list.begin() + static_cast<std::ptrdiff_t>(at.index));
    return true;
}

bool replaceChildren(std::vector<TreeNode>& roots, const ChildCache& cache, const std::wstring& key,
                     const std::vector<TreeNode>& children) {
    Located at;
    if (!locate(roots, L"", cache, key, at)) return false;
    (*at.siblings)[at.index].children = children;
    return true;
}

}  // namespace el::ui::detail
