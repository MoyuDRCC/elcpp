// PdfViewer 声明式 PDF 阅读器组件：后台单线程异步光栅化、16M 像素封顶、LRU 纹理缓存、缩放工具栏与文本拖选复制。
#pragma once

#include "el/core/composer.h"
#include "el/pdf/document.h"

#include <functional>
#include <memory>
#include <string>

namespace el::ui {

struct PdfViewerProps {
    std::shared_ptr<pdf::PdfDocument> document;
    float initialZoom = 1.0f;          // 0.25 .. 4.0（fitWidth=false 时生效）
    bool fitWidth = false;             // 默认按视口宽度自适应缩放（容器变化自动贴合，手动缩放后切为固定倍率）
    bool showToolbar = true;           // 固定顶栏（含页码/缩放按钮，兼容独立演示场景）
    bool floatingZoomControls = false; // 底部悬浮自动显隐缩放胶囊（底部 72px 悬停或 Ctrl+滚轮呼出）
    bool englishLabels = false;        // 悬浮缩放栏与下拉菜单文案语言
    int maxCachedPages = 6;            // LRU 常驻页面位图数量上限
    std::function<void(int currentPage, int totalPages)> onPageChange;
    std::function<void(float zoom)> onZoomChange;
};

void PdfViewer(const PdfViewerProps& props, Modifier m = {});

}  // namespace el::ui
