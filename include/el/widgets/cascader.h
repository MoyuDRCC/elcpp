// Cascader 级联选择与独立 CascaderPanel（08 §5.3、17 的组件详规口径）。
// 支持点击 / 悬停展开、单选任意级（checkStrictly）、多选勾选策略（Child / Parent）、异步懒加载、活动路径高亮与独立面板。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

enum class CascaderExpandTrigger : uint8_t { Click, Hover };
enum class CascaderCheckedStrategy : uint8_t { Child, Parent };

struct CascaderOption {
    std::wstring value;                 // 同级唯一，路径由各级 value 串起来
    std::wstring label;
    std::vector<CascaderOption> children;
    bool disabled = false;
    bool isLeaf = false;                // 显式叶子：lazy 模式下不再请求子节点
};

struct CascaderProps {
    // ---- 受控值 ----
    std::vector<std::wstring> value;                  // 单选：一条路径
    std::vector<std::vector<std::wstring>> values;    // 多选：每条路径一项
    const std::vector<CascaderOption>* options = nullptr;

    bool multiple = false;
    bool checkStrictly = false;       // 单选/多选均可任意层级选中（多选不与父子联动）
    bool emitPath = true;             // 回调回传完整路径；为假只回传末级值
    bool lazy = false;                // children 为空且非 isLeaf 的节点按需取子节点
    std::function<void(const CascaderOption& node, std::vector<CascaderOption>& out)> lazyLoad;
    bool filterable = false;          // 触发器内输入过滤串，面板改为平铺匹配路径
    std::function<bool(std::wstring_view pathText, std::wstring_view query)> filterMethod;
    std::wstring_view separator = L" / ";
    bool showAllLevels = true;        // 回显全部层级；为假只回显末级
    bool collapseTags = false;        // 多选标签折叠
    int maxCollapseTags = 2;          // 折叠时最多保留几个标签
    bool clearable = false;
    bool disabled = false;
    ControlSize size = ControlSize::Md;
    std::wstring_view placeholder{};  // 空则按 locale().selectPlaceholder
    std::wstring_view emptyText{};    // 空则按 locale().noMatch

    // ---- 回调：路径都按 emitPath 约定成形 ----
    std::function<void(const std::vector<std::wstring>&)> onChange;                       // 单选选中
    std::function<void(const std::vector<std::vector<std::wstring>>&)> onChangeMultiple;  // 多选勾选变更
    std::function<void(const std::vector<std::wstring>&)> onExpandChange;                // 展开某级，回传该节点全路径
    std::function<void(bool)> onVisibleChange;

    // ---- 扩展 ----
    CascaderExpandTrigger expandTrigger = CascaderExpandTrigger::Click;
    CascaderCheckedStrategy showCheckedStrategy = CascaderCheckedStrategy::Child;
    bool checkOnClickNode = false;    // 点击行文本区域也同步勾选 / 选中该级
    Placement placement = Placement::BelowStart;
    std::wstring_view clearIcon = L"x-circle";
    float dropdownHeight = 0.f;
    bool fitInputWidth = false;
    bool invalid = false;
    // 异步懒加载：传出节点、层级 depth、全路径值与异步回填回调 resolve(children)
    std::function<void(const CascaderOption& node, int level, const std::vector<std::wstring>& pathValues,
                       std::function<void(std::vector<CascaderOption>)> resolve)> lazyLoadAsync;
    std::function<void()> onClear;
    std::function<void(const std::vector<std::wstring>& removedPath)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void(const CascaderOption& node, bool isLeaf, int level)> nodeSlot;
    Slot header;
    Slot footer;
    Slot emptySlot;
};

void Cascader(const CascaderProps& props, Modifier m = {});
void CascaderPanel(const CascaderProps& props, Modifier m = {});

}  // namespace el::ui
