// 级联数据层：选项树展平、路径解析、勾选联动、懒加载缓存与过滤。
// 纯数据推导，不碰组合、布局与绘制；cascader.cpp 只负责组装与事件分派（与 tree_model 同一分工）。
#pragma once

#include "el/widgets/cascader.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui::detail {

// 路径键：各级 value 用 0x1F 连接，作为懒加载缓存与勾选集合的键
std::wstring cascaderPathKey(const std::vector<std::wstring>& values);

// 展平后的节点：children 存下标，懒加载取到的子节点也挂在这里（不存指向栈拷贝缓存的裸指针）
struct CascaderNode {
    std::wstring value;
    std::wstring label;
    std::wstring pathKey;
    int parent = -1;
    int depth = 0;
    std::vector<int> children;
    bool disabled = false;
    bool isLeaf = false;
    bool loaded = false;      // 懒加载已取过（含空结果）
    bool expandable = false;  // 有子节点，或懒加载还没取
};

struct CascaderModel {
    std::vector<CascaderNode> nodes;
    std::vector<int> roots;
};

using CascaderChildCache = std::map<std::wstring, std::vector<CascaderOption>>;
using CascaderChecked = std::set<std::wstring>;

void buildCascaderModel(const std::vector<CascaderOption>& options, const CascaderChildCache& cache, bool lazy,
                        CascaderModel& out);

// 按展开路径逐级取子列：out[0] 是根列，out[d+1] 是第 d 级展开节点的子列
void buildCascaderColumns(const CascaderModel& model, const std::vector<std::wstring>& expandPath,
                          std::vector<std::vector<int>>& out);

int findCascaderNode(const CascaderModel& model, const std::vector<std::wstring>& values);
int findCascaderNodeByValue(const CascaderModel& model, const std::wstring& value);  // emitPath 为假时的末级值查找
std::vector<int> cascaderPathOf(const CascaderModel& model, int index);              // 根在前
std::vector<std::wstring> cascaderValuesOf(const CascaderModel& model, int index);
std::wstring cascaderPathText(const CascaderModel& model, int index, std::wstring_view separator, bool allLevels);

// 勾选：严格模式只勾自身，否则勾整个子树的叶子；disabled 节点不参与
// 行内三态：0 未选 / 1 半选 / 2 全选
int cascaderCheckState(const CascaderModel& model, int index, bool strict, const CascaderChecked& checked);
void toggleCascaderCheck(const CascaderModel& model, int index, bool strict, CascaderChecked& checked);
// 受控值回填：严格模式原样采纳，否则把父路径展开成叶子路径
void cascaderCheckedFromValues(const CascaderModel& model, const std::vector<std::vector<std::wstring>>& paths,
                               bool strict, bool emitPath, CascaderChecked& out);
std::vector<std::vector<std::wstring>> cascaderValuesOfChecked(const CascaderModel& model,
                                                               const CascaderChecked& checked, bool emitPath);

// 过滤：平铺出可选节点的完整路径文本（anyLevel 为真时任意层级可选，用于多选）
struct CascaderMatch {
    int node = -1;
    std::wstring text;
};
void matchCascader(const CascaderModel& model, std::wstring_view query, bool anyLevel,
                   const std::function<bool(std::wstring_view, std::wstring_view)>& method,
                   std::wstring_view separator, std::vector<CascaderMatch>& out);

}  // namespace el::ui::detail
