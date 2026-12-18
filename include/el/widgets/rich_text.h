// RichText 轻量行内富文本组件：单节点渲染多样式片段（前景/圆角背景高亮/粗斜体/下划线/可点击链接）。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// 单个行内样式片段
struct RichSpan {
    std::wstring text;
    Color fg{ 0u };         // alpha==0 继承默认文本色（linkKey 非空时默认主题主色）
    Color bg{ 0u };         // alpha>0 时绘制圆角内联背景胶囊（用于搜索命中或 ANSI 背景色）
    bool bold = false;
    bool italic = false;
    bool underline = false;
    std::wstring linkKey;   // 非空时可点击触发 onLinkClick，悬停显示手型光标与下划线
    bool mono = false;      // 使用等宽代码字体族（行内代码/斜杠指令）
    int weight = 0;         // >0 时覆盖字重（如 500 中等），0 继承基字体
};

struct RichTextProps {
    const std::vector<RichSpan>* spans = nullptr;
    const FontSpec* fontSpec = nullptr;
    TokenId defaultColor = Tk::kColorTextRegular;
    bool wrap = true;
    bool ellipsis = false;
    bool selectable = false;  // 支持拖选文本、Ctrl+A 全选与 Ctrl+C 复制
    std::function<void(std::wstring_view linkKey)> onLinkClick;
};

void RichText(const RichTextProps& props, Modifier m = {});

}  // namespace el::ui
