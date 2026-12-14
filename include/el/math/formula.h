// 数学公式引擎公开接口（纯 C++20，零平台头）：
// 编译 LaTeX 为缓存友好的扁平绘制指令与精确基线度量，并直接绘制到 el::Canvas。
#pragma once

#include "el/base.h"
#include "el/gfx/canvas.h"
#include "el/gfx/text_shaper.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace el::math {

struct CompileOptions {
    bool displayMode = false;          // true = 块级居中大样式；false = 行内紧凑样式
    float baseFontSize = 14.f;         // 宿主正文基准字号（DIP），引擎按 KaTeX 约定乘 1.21
    float maxWidth = kInfinity;        // 有限值时在外层运算符处自动折行
    bool fleqn = false;                // displayMode 下左对齐
    bool leqno = false;                // 公式编号置左
    int maxExpand = 1000;              // 宏最大展开次数，防止死循环
    size_t maxInputBytes = 65536;      // 单次 LaTeX 输入最大字节数，防御异常超长输入
    size_t maxAstNodes = 32768;        // 单次解析最大 AST 节点数，防御超大矩阵/嵌套膨胀
    float minRuleThickness = 0.04f;    // 最小线宽（em）
    TextShaper* shaper = nullptr;      // 可选：用于测量 CJK 等非 KaTeX 回退字符宽度
    FontSpec fallbackUiFont{};         // 回退 UI 字体（如主题正文字体）
};

struct FormulaMetrics {
    float width = 0.f;
    float height = 0.f;                // 基线以上高度（DIP）
    float depth = 0.f;                 // 基线以下深度（DIP）
    float baseline = 0.f;              // 顶边到首行基线距离（DIP）
    bool wrapped = false;              // 是否因 maxWidth 约束发生了外层折行
    float totalHeight() const { return height + depth; }
};

struct CompiledFormula {
    FormulaMetrics metrics;
    bool ok = true;
    std::wstring errorMessage;
    size_t errorOffset = 0;

    struct Impl;
    std::shared_ptr<const Impl> impl;
};

// 编译 LaTeX 公式（支持宽字符与 UTF-8 两种入口；失败时返回 ok=false 与错误位置，不抛异常）
CompiledFormula compileFormula(std::wstring_view latex, const CompileOptions& opt = {});
CompiledFormula compileFormulaUtf8(std::string_view latexUtf8, const CompileOptions& opt = {});

// 将已编译公式绘制到 Canvas（defaultColor 用于未显式 \color 覆盖的数学元素，支持亮/暗主题瞬切）
void paintFormula(Canvas& canvas, TextShaper& shaper, const CompiledFormula& formula,
                  Point topLeft, Color defaultColor, const FontSpec& fallbackUiFont);

}  // namespace el::math
