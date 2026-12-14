// WorkspaceDock 组件：IDE 四边 ToolWindow Stripe 图标条 + 可调尺寸工具窗抽屉 + 中心 DockSpace 编辑区。
#pragma once

#include "el/core/composer.h"
#include "el/dock/workspace.h"
#include "el/widgets/dock_space.h"

#include <functional>
#include <memory>

namespace el::ui {

struct WorkspaceDockProps {
    std::shared_ptr<dock::WorkspaceDockModel> model;
    std::function<void(const dock::ToolWindowItem& tool)> renderTool;
    // 可选：在统一 28px 工具窗标题栏右侧（视图模式与隐藏按钮之前）注入面板专属动作，消除双层标题栏
    std::function<void(const dock::ToolWindowItem& tool)> renderToolHeaderActions;
    // 可选：独立 OS 窗口模式（ToolMode::Window）宿主回调；设置后齿轮菜单开放“独立窗口”且支持拖出主窗分离
    std::function<void(const dock::ToolWindowItem& tool, Point screenDip)> onDetachToolWindow;
    // 可选：点击已打开且处于 ToolMode::Window 的条带按钮时回调（置前激活对应独立窗口而非关闭）
    std::function<void(const dock::ToolWindowItem& tool)> onFocusToolWindow;
    DockSpaceProps editorProps;       // model 字段由 WorkspaceDock 自动绑定 editorAreaPtr()
    float stripeWidth = 36.f;
    float bottomStripeHeight = 30.f;
    float splitterThickness = 5.f;
    float toolHeaderHeight = 28.f;
    bool showStripeTooltips = true;
    bool allowDragToolBetweenEdges = true;
    bool autoCollapseUnpinnedOnEditorClick = true;
    bool islandsMode = false;          // Islands 浮岛外观：圆角面板卡片 + 透明间距槽 + 融合画布条带
    float islandRadius = 10.f;
    bool verticalStripesOnly = false;  // New UI 纵向条带布局：底部工具收编至左右垂直条带下半区，隐藏底栏
    Color canvasBg{ 0u };              // 外部画布底色（alpha==0 时按 kColorBgCard / 主题自动推导）
    Color panelBg{ 0u };               // 工具面板卡片底色（alpha==0 时取 kColorBgPage）
    Slot editorEmptySlot;
};

// 可复用 28px 工具窗标题栏：供独立 OS 工具窗口渲染与停靠面板一致的标题、自定义操作、模式切换菜单与关闭按钮
struct WorkspaceToolHeaderProps {
    std::shared_ptr<dock::WorkspaceDockModel> model;
    std::wstring toolId;
    std::function<void(const dock::ToolWindowItem& tool)> renderActions;
    bool enableWindowDrag = true;   // 独立窗口模式下按下标题栏拖窗，双击切换最大化
    float height = 28.f;
    std::function<void(const dock::ToolWindowItem& tool)> onDockBack;
    std::function<void(const dock::ToolWindowItem& tool)> onClose;
    std::function<void(const dock::ToolWindowItem& tool, Point screenDip)> onDetachToolWindow;
};

void WorkspaceToolHeader(const WorkspaceToolHeaderProps& props, Modifier m = {});
void WorkspaceDock(const WorkspaceDockProps& props, Modifier m = {});

}  // namespace el::ui
