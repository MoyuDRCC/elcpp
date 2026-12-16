// SlideDeckView 原生 PowerPoint (.pptx) 高保真阅读组件：矢量缩略图栏、高清矢量主画布、缩放翻页、文本拖选复制与演讲者备注。
#pragma once

#include "el/core/composer.h"
#include "el/pptx/presentation.h"

#include <functional>
#include <memory>

namespace el::ui {

struct SlideDeckViewProps {
    std::shared_ptr<pptx::Presentation> presentation;
    bool showThumbnails = true;     // 初始是否显示左侧缩略图栏（窄容器 < 640 DIP 自动折叠）
    bool showNotes = true;          // 是否允许在底部展开演讲者备注区
    bool showControls = true;       // 是否显示底部页码导航与缩放工具条
    bool allowZoom = true;          // 是否启用 Ctrl+滚轮细节放大与适应画布复位
    std::function<void(size_t slideIndex)> onSlideChange;
};

void SlideDeckView(const SlideDeckViewProps& props, Modifier m = {});

}  // namespace el::ui
