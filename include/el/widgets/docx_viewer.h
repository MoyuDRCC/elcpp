// DocumentView 原生 Word (.docx) 高保真阅读组件：自适应白纸/主题表面、块级与表格行级虚拟化、大纲目录跳转、缩放与文本拖选复制。
#pragma once

#include "el/core/composer.h"
#include "el/docx/document.h"

#include <functional>
#include <memory>
#include <string>

namespace el::ui {

struct DocumentViewProps {
    std::shared_ptr<docx::Document> document;
    bool paperWhite = true;         // true = 经典白纸文档质感；false = 跟随应用浅/暗主题
    bool showToolbar = true;        // 是否显示顶部轻量阅读工具栏（大纲切换、缩放与统计）
    bool showOutline = false;       // 初始是否展开左侧大纲目录抽屉（窄容器自动折叠）
    bool allowZoom = true;          // 是否启用 Ctrl+滚轮缩放与 Ctrl+0 复位
    std::function<void(const std::wstring& url)> onOpenLink;
};

void DocumentView(const DocumentViewProps& props, Modifier m = {});

}  // namespace el::ui
