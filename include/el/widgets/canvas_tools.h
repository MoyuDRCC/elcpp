// 通用画布交互原语（04/26 §4.2）：TransformBox 变换框 / DropIndicator 拖放指示 / MarqueeBox 框选。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>

namespace el::ui {

// 变换框缩放手柄模式：无手柄 / 四角手柄 / 八向手柄（四角+四边中点）
enum class TransformHandleMode : uint8_t { None = 0, FourWay, EightWay };

struct TransformBoxProps {
    Rect bounds{};                                  // 目标项在所在坐标系（如 WorldBox 局部坐标）中的包围盒
    bool selected = false;
    bool hovered = false;
    std::wstring badgeText;                         // 左上角角色/名称徽章（空串时不绘制）
    TransformHandleMode handles = TransformHandleMode::EightWay;
    Size minSize{ 24.f, 24.f };
    bool keepAspectRatio = false;
    float snapStep = 0.f;                           // >0 时缩放对齐步长
    Slot toolbarSlot;                               // 右上角浮动操作栏插槽（仅 selected && toolbarSlot 时挂载）

    std::function<void()> onResizeBegin;
    std::function<void(const Rect& nextBounds)> onResize;
    std::function<void(const Rect& finalBounds)> onResizeEnd;
    std::function<void(Event&)> onBodyEvent;        // 点击/选中主体时的事件转发
};

// 通用选中/变换框：选中实线框、悬停虚线框、角标徽章、浮动工具栏与 4/8 向拖拽缩放手柄
void TransformBox(const TransformBoxProps& props, Modifier m = {});

// 容器拖放落点相对目标项的位置关系
enum class DropPlacement : uint8_t { Before = 0, Inside, After };

// 纯几何落点判定：按目标项主轴将矩形分为前后边缘区（edgeRatio）与可选内部嵌合区（Inside）
DropPlacement computeDropPlacement(const Rect& itemBounds, Point localPt, Orientation axis,
                                   bool allowInside = false, float edgeRatio = 0.25f);

struct DropIndicatorProps {
    bool active = false;
    Rect targetRect{};                              // 目标项所在视口/容器内矩形
    Orientation axis = Orientation::Vertical;
    DropPlacement placement = DropPlacement::Before;
    Color accentColor{ 0u };                        // alpha==0 时跟随主题主色
};

// 声明式拖放指示叠层：Before/After 画 2px 高亮线与端点圆点，Inside 画内部虚线高亮框
void DropIndicatorOverlay(const DropIndicatorProps& props, Modifier m = {});

struct MarqueeBoxProps {
    bool enabled = true;
    Color fillColor{ 0u };                          // alpha==0 时按主色 12% 透明填充
    Color strokeColor{ 0u };                        // alpha==0 时按主色实线描边
    // 框选拖拽过程中（additive=Shift, toggle=Ctrl）
    std::function<void(const Rect& rect, bool additive, bool toggle)> onSelectRect;
    // 框选松手完成时
    std::function<void(const Rect& rect, bool additive, bool toggle)> onSelectionEnd;
    Slot content;                                   // 被包裹的可框选区域内容
};

// 通用橡皮筋框选容器：空白区按下拖曳绘制半透明选框并上报选中矩形（自动穿透已有子控件的命中）
NodeRef MarqueeBox(const MarqueeBoxProps& props, Modifier m = {});

}  // namespace el::ui
