// 级联数据层实现：建模型、路径解析、勾选联动（含未加载懒节点判定）、受控回填、过滤。
#include "cascader_model.h"

#include <algorithm>
#include <cwctype>

namespace el::ui::detail {
namespace {

constexpr wchar_t kPathSep = 0x1F;

bool containsFold(const std::wstring& text, std::wstring_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > text.size()) return false;
    for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && std::towlower(text[i + k]) == std::towlower(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

int appendNode(CascaderModel& model, const CascaderOption& option, const std::wstring& pathKey, int parent, int depth,
               const CascaderChildCache& cache, bool lazy) {
    const int index = static_cast<int>(model.nodes.size());
    CascaderNode node;
    node.value = option.value;
    node.label = option.label;
    node.pathKey = pathKey;
    node.parent = parent;
    node.depth = depth;
    node.disabled = option.disabled;
    node.isLeaf = option.isLeaf;
    model.nodes.push_back(std::move(node));

    const std::vector<CascaderOption>* children = &option.children;
    bool loaded = true;
    if (lazy && !option.isLeaf) {
        loaded = false;
        const auto it = cache.find(pathKey);
        if (it != cache.end()) {
            children = &it->second;
            loaded = true;
        }
    }
    for (const CascaderOption& child : *children) {
        const std::wstring childKey = pathKey.empty() ? child.value : pathKey + kPathSep + child.value;
        const int childIndex = appendNode(model, child, childKey, index, depth + 1, cache, lazy);
        model.nodes[static_cast<size_t>(index)].children.push_back(childIndex);
    }
    model.nodes[static_cast<size_t>(index)].loaded = loaded;
    model.nodes[static_cast<size_t>(index)].expandable = !model.nodes[static_cast<size_t>(index)].children.empty() || !loaded;
    return index;
}

// 子树有效叶子：已确认无子节点才算叶子；未加载完的懒节点不参与父级"已全选"汇总
void collectLeaves(const CascaderModel& model, int index, bool enabledOnly, std::vector<int>& out) {
    const CascaderNode& node = model.nodes[static_cast<size_t>(index)];
    if (!node.loaded && !node.isLeaf) return;
    if (node.children.empty()) {
        if (!enabledOnly || !node.disabled) out.push_back(index);
        return;
    }
    for (int child : node.children) collectLeaves(model, child, enabledOnly, out);
}

}  // namespace

std::wstring cascaderPathKey(const std::vector<std::wstring>& values) {
    std::wstring key;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i > 0) key.push_back(kPathSep);
        key += values[i];
    }
    return key;
}

void buildCascaderModel(const std::vector<CascaderOption>& options, const CascaderChildCache& cache, bool lazy,
                        CascaderModel& out) {
    out.nodes.clear();
    out.roots.clear();
    for (const CascaderOption& option : options) {
        out.roots.push_back(appendNode(out, option, option.value, -1, 0, cache, lazy));
    }
}

void buildCascaderColumns(const CascaderModel& model, const std::vector<std::wstring>& expandPath,
                          std::vector<std::vector<int>>& out) {
    out.clear();
    out.push_back(model.roots);
    for (const std::wstring& value : expandPath) {
        int found = -1;
        for (int index : out.back()) {
            if (model.nodes[static_cast<size_t>(index)].value == value) {
                found = index;
                break;
            }
        }
        if (found < 0) break;
        const std::vector<int>& children = model.nodes[static_cast<size_t>(found)].children;
        if (children.empty()) break;
        out.push_back(children);
    }
}

int findCascaderNode(const CascaderModel& model, const std::vector<std::wstring>& values) {
    if (values.empty()) return -1;
    const std::vector<int>* level = &model.roots;
    int found = -1;
    for (const std::wstring& value : values) {
        found = -1;
        for (int index : *level) {
            if (model.nodes[static_cast<size_t>(index)].value == value) {
                found = index;
                break;
            }
        }
        if (found < 0) return -1;
        level = &model.nodes[static_cast<size_t>(found)].children;
    }
    return found;
}

int findCascaderNodeByValue(const CascaderModel& model, const std::wstring& value) {
    for (size_t i = 0; i < model.nodes.size(); ++i) {
        if (model.nodes[i].value == value) return static_cast<int>(i);
    }
    return -1;
}

std::vector<int> cascaderPathOf(const CascaderModel& model, int index) {
    std::vector<int> path;
    for (int i = index; i >= 0; i = model.nodes[static_cast<size_t>(i)].parent) path.push_back(i);
    std::reverse(path.begin(), path.end());
    return path;
}

std::vector<std::wstring> cascaderValuesOf(const CascaderModel& model, int index) {
    std::vector<std::wstring> values;
    for (int i : cascaderPathOf(model, index)) values.push_back(model.nodes[static_cast<size_t>(i)].value);
    return values;
}

std::wstring cascaderPathText(const CascaderModel& model, int index, std::wstring_view separator, bool allLevels) {
    if (index < 0 || static_cast<size_t>(index) >= model.nodes.size()) return {};
    if (!allLevels) return model.nodes[static_cast<size_t>(index)].label;
    std::wstring text;
    for (int i : cascaderPathOf(model, index)) {
        if (!text.empty()) text += separator;
        text += model.nodes[static_cast<size_t>(i)].label;
    }
    return text;
}

int cascaderCheckState(const CascaderModel& model, int index, bool strict, const CascaderChecked& checked) {
    const CascaderNode& node = model.nodes[static_cast<size_t>(index)];
    if (strict || node.children.empty()) return checked.count(node.pathKey) > 0 ? 2 : 0;
    std::vector<int> leaves;
    collectLeaves(model, index, true, leaves);
    if (leaves.empty()) return checked.count(node.pathKey) > 0 ? 2 : 0;
    int on = 0;
    for (int leaf : leaves) {
        if (checked.count(model.nodes[static_cast<size_t>(leaf)].pathKey) > 0) ++on;
    }
    if (on == 0) return 0;
    return on == static_cast<int>(leaves.size()) ? 2 : 1;
}

void toggleCascaderCheck(const CascaderModel& model, int index, bool strict, CascaderChecked& checked) {
    if (strict) {
        const std::wstring& key = model.nodes[static_cast<size_t>(index)].pathKey;
        if (checked.erase(key) == 0) checked.insert(key);
        return;
    }
    std::vector<int> leaves;
    collectLeaves(model, index, true, leaves);
    if (leaves.empty()) {
        const std::wstring& key = model.nodes[static_cast<size_t>(index)].pathKey;
        if (checked.erase(key) == 0) checked.insert(key);
        return;
    }
    const bool on = cascaderCheckState(model, index, false, checked) != 2;
    for (int leaf : leaves) {
        const std::wstring& key = model.nodes[static_cast<size_t>(leaf)].pathKey;
        if (on) checked.insert(key);
        else checked.erase(key);
    }
}

void cascaderCheckedFromValues(const CascaderModel& model, const std::vector<std::vector<std::wstring>>& paths,
                               bool strict, bool emitPath, CascaderChecked& out) {
    for (const std::vector<std::wstring>& path : paths) {
        int index = findCascaderNode(model, path);
        if (index < 0 && !emitPath && path.size() == 1) index = findCascaderNodeByValue(model, path.front());
        if (index < 0 || model.nodes[static_cast<size_t>(index)].disabled) continue;
        if (strict) {
            out.insert(model.nodes[static_cast<size_t>(index)].pathKey);
            continue;
        }
        std::vector<int> leaves;
        collectLeaves(model, index, true, leaves);
        if (leaves.empty()) out.insert(model.nodes[static_cast<size_t>(index)].pathKey);
        else {
            for (int leaf : leaves) out.insert(model.nodes[static_cast<size_t>(leaf)].pathKey);
        }
    }
}

std::vector<std::vector<std::wstring>> cascaderValuesOfChecked(const CascaderModel& model,
                                                               const CascaderChecked& checked, bool emitPath) {
    std::vector<std::vector<std::wstring>> out;
    for (size_t i = 0; i < model.nodes.size(); ++i) {
        if (checked.count(model.nodes[i].pathKey) == 0) continue;
        std::vector<std::wstring> values = cascaderValuesOf(model, static_cast<int>(i));
        if (!emitPath && !values.empty()) values.erase(values.begin(), values.end() - 1);
        out.push_back(std::move(values));
    }
    return out;
}

void matchCascader(const CascaderModel& model, std::wstring_view query, bool anyLevel,
                   const std::function<bool(std::wstring_view, std::wstring_view)>& method,
                   std::wstring_view separator, std::vector<CascaderMatch>& out) {
    out.clear();
    if (query.empty()) return;
    for (size_t i = 0; i < model.nodes.size(); ++i) {
        const CascaderNode& node = model.nodes[i];
        if (node.disabled) continue;
        if (node.expandable && !anyLevel) continue;
        std::wstring text = cascaderPathText(model, static_cast<int>(i), separator, true);
        const bool hit = method ? method(text, query) : containsFold(text, query);
        if (hit) out.push_back(CascaderMatch{ static_cast<int>(i), std::move(text) });
    }
}

}  // namespace el::ui::detail
