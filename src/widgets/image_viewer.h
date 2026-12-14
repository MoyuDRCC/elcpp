// 图片查看器的私有契约：查看器是覆盖层，几何、状态与事件都在 image_viewer.cpp；
// Image 组件（image.cpp）只借用它的状态类型与三个入口来打开/驱动查看器（17 §15）。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/image.h"

#include <cstddef>
#include <functional>
#include <vector>

namespace el::ui::detail {

// 查看器状态（跨帧保存在槽位里）：切换、缩放、旋转与拖动只写这一份
struct ViewerState {
    std::size_t index = 0;
    float scale = 1.f;
    int rotation = 0;  // 0 / 90 / 180 / 270
    float panX = 0.f;
    float panY = 0.f;
    int hover = -1;    // 悬停热区
    int pressed = -1;  // 按下热区
    bool dragging = false;
    Point last;        // 拖动时上一次指针位置（窗口坐标）
};

// 查看器的动作参数：工具栏、键盘与滚轮共用同一份实现
struct ViewerOps {
    State<ViewerState> state;
    const std::vector<std::wstring>* urls = nullptr;
    float zoomRate = 1.2f;
    float minScale = 0.2f;
    float maxScale = 7.f;
    bool infinite = true;  // 首尾循环切换；false 时到边界停住
    std::function<void(std::size_t)> onSwitch;
    std::function<void()> onClose;
};

// 定位到某张图：尺寸可能不同，缩放回到适配值并清空旋转与偏移
void viewerGoTo(const ViewerOps& ops, std::size_t index);

// 键盘：Esc 由引擎按 onDismiss 关闭，这里处理切换、缩放与旋转
bool viewerKey(const ViewerOps& ops, Event& e);

// 打开查看器：未 open 或图集为空时什么都不发射
void emitViewer(const ImageViewerProps& props, State<ViewerState> view);

}  // namespace el::ui::detail
