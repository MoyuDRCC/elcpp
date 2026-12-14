// TreeSelect：Select 触发器 + 浮层 + Tree 的层级选择（直接复用 TreeProps，支持单选/多选/父子联动/标签缓存）。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/tree.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct TreeSelectProps {
    std::wstring value;                        // 单选受控选中节点 key
    const std::vector<TreeNode>* data = nullptr;
    std::wstring_view placeholder{};           // 空则按 locale().selectPlaceholder
    bool clearable = false;
    bool disabled = false;
    bool filterable = false;                   // 打开后可在触发器内输入，按 Tree 的过滤规则裁剪
    TreeProps treeProps;                       // 面板内 Tree 的完整配置（data 以本结构体的 data 为准）
    std::function<void(std::wstring)> onChange;  // 单选选中节点 / 清空（传空串）
    std::function<void(bool)> onVisibleChange;   // 面板开合回调
    std::wstring_view separator = L" / ";      // showAllLevels=true 时层级路径分隔符
    float dropdownWidth = 0.f;                 // >0 固定面板宽；<=0 对齐触发器宽度
    float dropdownMaxHeight = 0.f;             // >0 面板最高；0 取 select.dropdown.maxHeight
    Placement placement = Placement::BelowStart;
    std::wstring_view clearIcon = L"x-circle"; // 清空按钮图标名
    // ---- 扩展 ----
    bool multiple = false;                                 // 多选模式（自动启用勾选框与标签展示）
    std::vector<std::wstring> values{};                    // 多选受控选中 key 集合
    std::function<void(std::vector<std::wstring>)> onChangeMultiple;
    bool checkStrictly = false;                            // false 时单选仅叶子可选；true 时任意级可选且多选父子不联动
    bool showAllLevels = true;                             // true 拼接祖先路径；false 仅显示当前节点名
    bool collapseTags = false;
    int maxCollapseTags = 2;
    ControlSize size = ControlSize::Md;
    bool invalid = false;
    const std::vector<TreeNode>* cacheData = nullptr;      // 懒加载场景下已选中但未加载子节点的 label 兜底数据源
    std::function<void()> onClear;
    std::function<void(std::wstring_view key)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    Slot header;
    Slot footer;
};

void TreeSelect(const TreeSelectProps& props, Modifier m = {});

}  // namespace el::ui
