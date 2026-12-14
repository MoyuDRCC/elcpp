// WorkspaceDockModel：IDE 级四边工具窗（ToolWindow Stripe）+ 中心编辑区模型（纯 C++20，零平台头）。
#pragma once

#include "el/dock/model.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace el::dock {

enum class ToolAnchor : uint8_t { Left = 0, Right = 1, Bottom = 2 };
enum class ToolSlot : uint8_t { Primary = 0, Secondary = 1 };
enum class ToolMode : uint8_t {
    DockedPinned = 0,   // 固定占主布局空间
    DockedUnpinned,     // 浮动抽屉盖在编辑区之上，失去焦点可收起
    Float,              // 主窗口内任意位置浮动
    Window,             // 已拖出为独立 OS 窗口
};

struct ToolWindowItem {
    std::wstring id;         // 唯一工具窗标识（如 L"project", L"terminal", L"debug"）
    std::wstring title;
    std::wstring iconName;
    std::wstring shortcutHint{};  // 条带悬停提示中展示的快捷键（如 L"Alt+1"）
    ToolAnchor anchor = ToolAnchor::Left;
    ToolSlot slot = ToolSlot::Primary;
    ToolMode mode = ToolMode::DockedPinned;
    bool open = false;
    Rect floatRect{ 80.f, 80.f, 380.f, 320.f };
    Rect windowRect{ 120.f, 120.f, 640.f, 480.f };  // ToolMode::Window 独立窗口屏幕逻辑坐标（DIP）
};

struct AnchorStripeState {
    bool open = false;
    std::wstring activePrimaryId;
    std::wstring activeSecondaryId;
    float extent = 260.f;      // Left/Right 为像素宽度，Bottom 为像素高度
    float splitFraction = 0.5f; // Primary / Secondary 切分比例
};

class WorkspaceDockModel {
public:
    WorkspaceDockModel();

    DockModel& editorArea() { return *editorArea_; }
    const DockModel& editorArea() const { return *editorArea_; }
    const std::shared_ptr<DockModel>& editorAreaPtr() const { return editorArea_; }

    uint64_t version() const { return version_; }

    // 工具窗注册与管理
    void registerTool(ToolWindowItem item);
    bool removeTool(std::wstring_view id);
    const ToolWindowItem* findTool(std::wstring_view id) const;
    std::vector<const ToolWindowItem*> toolsAt(ToolAnchor anchor, ToolSlot slot) const;
    const std::vector<ToolWindowItem>& allTools() const { return tools_; }

    // 交互控制
    bool activateTool(std::wstring_view id);
    bool toggleTool(std::wstring_view id);
    bool closeTool(std::wstring_view id);
    bool collapseEdge(ToolAnchor anchor);
    bool moveTool(std::wstring_view id, ToolAnchor anchor, ToolSlot slot = ToolSlot::Primary);
    bool setToolMode(std::wstring_view id, ToolMode mode);
    bool setToolFloatRect(std::wstring_view id, const Rect& rect);
    bool setToolWindowRect(std::wstring_view id, const Rect& screenRect);
    void setEdgeExtent(ToolAnchor anchor, float extent);
    void setEdgeSplitFraction(ToolAnchor anchor, float fraction);

    const AnchorStripeState& edgeState(ToolAnchor anchor) const;

    // 序列化与恢复（中心编辑区 + 工具窗布局状态）
    std::string saveToJson() const;
    bool loadFromJson(std::string_view json);

    // 多播变更监听：支持 WorkspaceDock 与业务宿主同时订阅，避免互相覆盖
    uint64_t addChangeListener(std::function<void()> cb);
    void removeChangeListener(uint64_t token);
    void setOnChange(std::function<void()> cb) { onChange_ = std::move(cb); }

private:
    ToolWindowItem* findToolMut(std::wstring_view id);
    AnchorStripeState& edgeMut(ToolAnchor anchor);
    void syncEdgeActiveFromTools(ToolAnchor anchor);
    void notifyChanged();

    std::shared_ptr<DockModel> editorArea_;
    std::vector<ToolWindowItem> tools_;
    AnchorStripeState edges_[3];  // Left / Right / Bottom
    uint64_t version_ = 1;
    std::function<void()> onChange_;
    uint64_t nextListenerToken_ = 1;
    std::vector<std::pair<uint64_t, std::function<void()>>> listeners_;
};

}  // namespace el::dock
