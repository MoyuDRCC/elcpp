// DockSpace 声明式停靠与浮窗工作区组件（对接 el_dock 引擎）：
// 支持递归水平/垂直分栏、拖拽分隔条、标签跨窗格拖拽分栏与重排、浮出窗格（FloatPane）与边界回弹、
// 以及基于稳定 Key 槽位的 keepMounted 保活（切标签/分栏/浮出不销毁 Terminal/CodeEditor 等重状态）。
#pragma once

#include "el/core/composer.h"
#include "el/core/drag.h"
#include "el/dock/model.h"
#include "el/widgets/dropdown.h"

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace el::ui {

struct DockSpaceProps {
    std::shared_ptr<dock::DockModel> model;
    // 渲染单个标签的正文内容（在稳定 ui::Key(tab.id.v) 槽内发射，keepMounted=true 时切换不销毁）
    std::function<void(const dock::DockTab& tab, bool active)> renderTab;
    // 可选自定义标签前置矢量图标绘制（返回 true 表示已自行绘制并占用 15px 图标槽，返回 false 回退内置 iconName）
    std::function<bool(const dock::DockTab& tab, Canvas& canvas, const Rect& iconRect, Color color)> renderTabIcon;
    // 点击窗格标签条右侧 "+" 按钮时的回调（空则不显示 "+" 按钮）
    std::function<void(dock::PaneId paneId)> onAddTab;
    // 可选判定某窗格当前是否显示 "+" 按钮（空则只要 onAddTab 非空即显示）
    std::function<bool(dock::PaneId paneId)> canAddTab;
    // 可选自定义窗格标签栏右侧动作区（设置后替代默认文字型“分栏/浮出”按钮）
    std::function<void(dock::PaneId paneId, bool isTopRight)> renderPaneActions;
    // 可选带当前窗格宽度的右侧动作区（优先于 renderPaneActions，用于实现最小宽度分屏校验）
    std::function<void(dock::PaneId paneId, bool isTopRight, float paneWidth)> renderPaneActionsWithWidth;
    // 标签关闭前的可选拦截（返回 false 阻止关闭）
    std::function<bool(const dock::DockTab& tab)> beforeClose;
    // 标签关闭完成后的可选通知（用于释放多实例终端 / 浏览器等重资源）
    std::function<void(const dock::DockTab& tab)> onTabClosed;
    // 可选标签栏空白区拖动/双击回调（用于自定义无边框窗口拖动）
    std::function<bool(Event&)> onTabBarEvent;
    // 窗格交互/聚焦通知（用于宿主追踪右侧栏键盘焦点作用域）
    std::function<void(dock::PaneId paneId)> onPaneInteract;
    // 浮窗停靠回归停靠区时的通知（用于宿主自动展开收起的右侧栏）
    std::function<void(dock::PaneId floatPaneId)> onFloatDocked;
    // 任意布局变更提交后的通知（标签重排、分栏、浮出、分隔条调宽、浮窗移位/缩放，用于宿主收起空栏与持久化）
    std::function<void()> onLayoutChanged;
    // 空窗格占位内容（可选）
    Slot emptySlot;

    float tabBarHeight = 34.f;
    float handleThickness = 5.f;
    bool allowSplit = true;
    bool horizontalSplitOnly = false; // 仅允许左右水平分栏（对齐 DSH dropZones="horizontal"）
    bool allowFloat = true;
    bool renderFloats = true;         // 设为 false 时由外部 DockFloatOverlay 在全窗口顶层渲染浮窗
    bool allowPinTab = true;          // 右键菜单是否提供固定标签页项
    bool showUndoRedo = false;        // 是否在右上角内建撤销/重做布局小按钮
    bool flatChrome = false;          // 现代扁平胶囊标签栏风格（无灰底、无外框、胶囊激活态、单不可关标签静默态）
    bool ideaTabs = false;            // IDEA New UI 标签风格：齐平底线 + 激活标签底部 3px 主色指示条
    bool islandsMode = false;         // Islands 浮岛卡片边框与透明分栏间隙
    float islandRadius = 10.f;
    bool wrapTabs = false;            // 多行平铺标签页（关闭单行滚动，改用折行显示全部标签）
    Color paneBg{ 0u };               // 可选窗格内容/标签栏底色覆盖（alpha==0 跟随 kColorBgCard）
    bool englishLabels = false;       // 菜单与落区预览文案语言
    float floatTopInset = 0.f;        // 浮窗顶部安全边界（如 Windows 自定义标题栏高度 40px）
    std::wstring closeShortcutHint;   // 右键菜单关闭项快捷键提示（如 L"Ctrl+W"）
    std::wstring addTabTooltip;       // "+" 新建标签按钮悬停提示文案

    // 重复揭示已显示标签时的 600ms 窗格内/外发光闪烁信号
    dock::PaneId flashPaneId{};
    uint64_t flashSerial = 0;

    // 标签右键菜单扩展：在默认菜单项基础上追加或改写自定义菜单项
    std::function<void(const dock::DockTab& tab, std::vector<DropdownItem>& items)> buildTabContextMenu;
    // 自定义菜单命令回调（内置 close/close_others/close_right/toggle_pin 由组件自动处理）
    std::function<void(const dock::DockTab& tab, std::wstring_view command)> onTabContextCommand;

    // 跨 OS 窗口分离与外部拖放接缝
    // 当 allowDetachWindow 为真的标签拖出当前窗口客户区释放时触发（screenDip 为松手全局逻辑坐标）
    std::function<void(const dock::DockTab& tab, Point screenDip)> onDetachTabToWindow;
    // 从外部组件（如 Tree）或另一独立窗口拖入 DockSpace 落区并松手时触发；返回 true 表示已接收并处理
    std::function<bool(const DragPayload& payload, dock::PaneId targetPane, dock::DropZone zone)> onAcceptExternalDrop;
};

void DockSpace(const DockSpaceProps& props, Modifier m = {});
// 独立全窗口浮窗叠加层（与停靠 DockSpace 共享同一 DockModel，不拦截空白区事件）
void DockFloatOverlay(const DockSpaceProps& props, Modifier m = {});

}  // namespace el::ui
