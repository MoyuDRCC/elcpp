// 导航与分段控件：Tabs（选项卡）、Breadcrumb（面包屑）、Segmented（分段控制器）。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/dropdown.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// ---- Tabs ----
enum class TabType : uint8_t { Line, Card, BorderCard };
// 标签条位置：Top / Bottom 横排（Bottom 时内容在上），Left / Right 竖排（内容在另一侧）
enum class TabPosition : uint8_t { Top, Bottom, Left, Right };

struct TabItem {
    std::wstring key;
    std::wstring label;
    std::wstring iconName{};
    bool disabled = false;
    bool closable = false;
    // 自定义标签内容：非空时替代 label 的文字绘制（label 仍参与宽度测算与可读名称）
    Slot labelSlot;
};

struct TabsProps {
    std::wstring activeKey;
    const std::vector<TabItem>* items = nullptr;
    TabType type = TabType::Line;
    bool stretch = false;              // 均分选项卡头部宽度
    std::function<void(std::wstring)> onChange;
    std::function<void(std::wstring)> onRemove;
    TabPosition tabPosition = TabPosition::Top;  // 标签条位置
    bool editable = false;                       // 全部标签可关闭（禁用项除外）
    bool addable = false;                        // 标签条末尾显示 + 按钮
    std::function<void()> onAdd;                 // 点击 + 按钮
    std::function<bool(std::wstring_view nextKey)> beforeLeave;  // 返回 false 则不切换、不回调

    // ---- 交互增强 ----
    std::function<void(std::wstring)> onTabClick;  // 每次点击标签都回调（含当前标签）
    Slot addIcon;                                  // + 按钮的自定义内容，为空画 plus 图标
    bool middleClickClose = true;                  // 可关闭标签上按鼠标中键直接关闭（触发 onRemove）
    bool overflowMenu = true;                      // 横向标签溢出时在右侧显示更多下拉菜单，可一键跳转任意标签

    // 命令式句柄：onReady 首次挂载交付一次，组件卸载后失效
    struct Api {
        std::function<void()> scrollToActiveTab;   // 把激活标签滚入可视区
    };
    std::function<void(const Api&)> onReady;
};

void Tabs(const TabsProps& props, Modifier m = {}, Slot content = {});

// ---- Breadcrumb ----
struct BreadcrumbItem {
    std::wstring label;
    std::wstring iconName{};
    bool disabled = false;
};

struct BreadcrumbProps {
    const std::vector<BreadcrumbItem>* items = nullptr;
    std::wstring_view separator = L"/";
    std::wstring_view separatorIcon{};  // 非空时优先渲染内置矢量图标（如 L"chevron-right"）
    std::function<void(size_t index)> onClick;
    // 同级下拉选择器：点击面包屑节点时按需拉取同级候选并弹出菜单（返回空则退回普通 onClick）
    std::function<std::vector<DropdownItem>(size_t index)> onFetchMenu;
    std::function<void(size_t index, std::wstring command)> onSelectMenu;
};

void Breadcrumb(const BreadcrumbProps& props, Modifier m = {});

// ---- Segmented ----
struct SegmentedOption {
    std::wstring value;
    std::wstring label;
    std::wstring iconName{};
    bool disabled = false;
};

struct SegmentedProps {
    std::wstring value;
    const std::vector<SegmentedOption>* options = nullptr;
    ControlSize size = ControlSize::Md;
    bool block = false;
    bool disabled = false;
    std::function<void(std::wstring)> onChange;
    Orientation direction = Orientation::Horizontal;  // Vertical 时轨道竖排、分段铺满轨道宽
};

void Segmented(const SegmentedProps& props, Modifier m = {});

}  // namespace el::ui
