// 通用无限二维交互视口与编辑原语（04/26 §4.1）：支持平移、光标中心缩放、分级网格与受控/非受控双模式。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"

#include <functional>
#include <memory>
#include <optional>

namespace el::ui {

// 视口背景网格风格：无网格 / 点阵 / 网格线 / 随缩放自适应稀疏网格
enum class ViewportGridStyle : uint8_t { None = 0, Dots, Lines, Adaptive };

// 外部视口控制器（可跨帧安全持有；未绑定画布时返回安全默认值）
class ViewportController {
public:
    ViewportController();

    Point pan() const;
    float zoom() const;
    Size viewportSize() const;
    // 当前视口在世界坐标系下的可见矩形
    Rect visibleWorldRect() const;

    // 将指定世界坐标居中显示在视口中心
    void panTo(Point worldCenter);
    // 设置缩放倍率（可选以窗口客户区/视口局部锚点为中心保持屏幕点不漂移）
    void zoomTo(float zoom, std::optional<Point> anchorViewportDip = std::nullopt);
    // 自适应缩放到包络 worldBounds，保持边距 padding
    void fitRect(const Rect& worldBounds, float padding = 32.f);
    // 重置为原点平移 (0, 0)、1.0 倍缩放
    void resetView();

    // 视口局部坐标（左上角为 0,0）与世界坐标相互换算
    Point screenToWorld(Point viewportPt) const;
    Point worldToScreen(Point worldPt) const;

    struct State;
    std::shared_ptr<State> state() const { return state_; }

private:
    std::shared_ptr<State> state_;
};

struct ViewportCanvasProps {
    ViewportController* controller = nullptr;       // 可选外部控制器；为空时内部自动管理
    std::optional<Point> pan;                       // 受控平移（非空时启用受控模式）
    std::optional<float> zoom;                      // 受控缩放
    std::function<void(Point pan, float zoom)> onViewportChange;

    float minZoom = 0.1f;
    float maxZoom = 4.0f;
    ViewportGridStyle gridStyle = ViewportGridStyle::Adaptive;
    float gridStep = 24.f;                          // 世界坐标基准网格间距
    Color gridColor{ 0u };                          // alpha==0 时跟随主题边框色
    Color bgColor{ 0u };                            // alpha==0 时跟随主题页面底色
    bool panOnEmptyDrag = false;                    // 为 true 时左键拖空白区直接平移（否则需按住 Space 或中键）
    bool wheelZoomRequiresCtrl = true;              // true: Ctrl+滚轮缩放，普通滚轮平移；false: 直接滚轮缩放
    bool focusable = true;                          // 允许聚焦以响应 Space 临时抓手

    // 视口底层绘制回调（已推入世界坐标系变换，处于裁剪视口内、子节点下方）
    std::function<void(Canvas&, const Rect& viewportRect, const ViewportController&)> onBackgroundPaint;
    // 视口前景绘制回调（处于子节点上方、裁剪视口内，用于框选/吸附参考线/临时连线预览等）
    std::function<void(Canvas&, const Rect& viewportRect, const ViewportController&)> onForegroundPaint;
    // 视口完成布局且尺寸变化时回调（用于首帧及窗口缩放后刷新裁剪集合）
    std::function<void(Size viewportSize)> onViewportLayout;
    // 可选空白区指针前置回调（返回 true 表示外部已消费，ViewportCanvas 不再触发默认框选/平移）
    std::function<bool(Event&, Point worldPos)> onPointerEvent;

    Slot content;
};

// 双层无限二维视口：外层固定尺寸裁剪 + 背景网格；内层 LayoutKind::World 无界变换承载子 Slot
NodeRef ViewportCanvas(const ViewportCanvasProps& props, Modifier m = {});

}  // namespace el::ui
