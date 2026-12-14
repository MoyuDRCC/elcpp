// 数学公式组件（复刻移植 KaTeX 核心引擎，原生 Canvas 渲染、三后端一致、亮暗主题自适应）。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"

#include <string_view>

namespace el::ui {

struct FormulaProps {
    std::wstring_view latex;                  // LaTeX 源码
    bool displayMode = false;                 // true = 块级大样式；false = 行内紧凑样式
    float fontSize = 0.f;                     // 基准字号 DIP（<= 0 时自动取主题正文基准字号）
    TokenId color = Tk::kColorTextPrimary;    // 主题文字色 token（自动跟随亮/暗切换）
    Color customColor{ 0u };                  // alpha > 0 时覆盖 color token
    Color errorColor{ 0u };                   // 解析错误色；alpha == 0 时取主题 danger 色
    bool wrap = true;                         // 超出容器宽度时在运算符处自动折行
    bool fleqn = false;                       // displayMode 下左对齐
    bool leqno = false;                       // 公式编号置左
    bool copyable = false;                    // 点击复制原始 LaTeX 源码到剪贴板
    Align align = Align::Center;              // displayMode 下的水平对齐
};

void Formula(const FormulaProps& props, Modifier m = {});

inline void Formula(std::wstring_view latex, bool displayMode = false, Modifier m = {}) {
    Formula(FormulaProps{ .latex = latex, .displayMode = displayMode }, m);
}

void FormulaUtf8(std::string_view latexUtf8, bool displayMode = false, Modifier m = {});

}  // namespace el::ui
