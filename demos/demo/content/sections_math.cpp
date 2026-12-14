// 组件规范 · 数学公式（KaTeX 原生复刻）：经典公式、矩阵与对齐、重音/箭头/中英混排、实时交互演练场。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "ui/primitives.h"

#include <string>

namespace showcase {
namespace {

void formulaCard(const wchar_t* label, const wchar_t* latex, bool displayMode = true, float fontSize = 16.f) {
    Column(Mod().fillMaxWidth().padding(12.f).gapSize(6.f).radius(8.f)
               .background(Tok::color(Tk::kColorBgHover).withAlpha(0.55f))
               .border(Tok::color(Tk::kColorBorderLight), 1.f),
           [&] {
               Text({ .content = label, .color = Tk::kColorTextSecondary });
               Formula({ .latex = latex,
                         .displayMode = displayMode,
                         .fontSize = fontSize,
                         .copyable = true },
                       Mod().fillMaxWidth());
           });
}

void demoClassicFormulas() {
    Column(Mod().gapSize(10.f).fillMaxWidth(), [] {
        formulaCard(L"欧拉恒等式 & 傅里叶变换（点击可复制 LaTeX）",
                    LR"(e^{i\pi} + 1 = 0, \qquad \hat{f}(\xi) = \int_{-\infty}^{\infty} f(x)\, e^{-2\pi i x \xi}\, dx)");
        formulaCard(L"二次求根公式 & 高斯积分",
                    LR"(x = \frac{-b \pm \sqrt{b^2 - 4ac}}{2a}, \qquad \int_{-\infty}^{+\infty} e^{-x^2}\,dx = \sqrt{\pi})");
        formulaCard(L"泰勒级数 & 连分式",
                    LR"(e^x = \sum_{n=0}^{\infty} \frac{x^n}{n!} = 1 + x + \frac{x^2}{2!} + \cdots, \qquad \frac{4}{\pi} = 1 + \cfrac{1^2}{2 + \cfrac{3^2}{2 + \cfrac{5^2}{2 + \cdots}}})");
        formulaCard(L"薛定谔方程 & 嵌套根号/二项式",
                    LR"(i\hbar \frac{\partial}{\partial t}\Psi(\mathbf{r},t) = \left[-\frac{\hbar^2}{2m}\nabla^2 + V(\mathbf{r},t)\right]\Psi(\mathbf{r},t), \qquad \binom{n}{k} = \frac{n!}{k!(n-k)!})");
    });
}

void demoMatricesAndAlign() {
    Column(Mod().gapSize(10.f).fillMaxWidth(), [] {
        formulaCard(L"矩阵乘法与自动伸缩定界符（pmatrix / bmatrix / vmatrix）",
                    LR"(\begin{pmatrix} a & b \\ c & d \end{pmatrix} \begin{bmatrix} x \\ y \end{bmatrix} = \begin{bmatrix} ax + by \\ cx + dy \end{bmatrix}, \quad \det A = \begin{vmatrix} a & b \\ c & d \end{vmatrix} = ad - bc)");
        formulaCard(L"分段函数（cases）与方程组对齐（aligned）",
                    LR"(f(x) = \begin{cases} x^2 + 1, & x \ge 0 \\ -x, & x < 0 \end{cases} \qquad \begin{aligned} \nabla \cdot \mathbf{E} &= \frac{\rho}{\varepsilon_0} \\ \nabla \times \mathbf{B} &= \mu_0 \mathbf{J} + \mu_0 \varepsilon_0 \frac{\partial \mathbf{E}}{\partial t} \end{aligned})");
        formulaCard(L"增广矩阵表格（array 含竖线与 \\hline / \\hdashline）",
                    LR"(\left[\begin{array}{cc|c} 1 & 2 & 5 \\ \hline 3 & 4 & 11 \\ \hdashline 0 & -2 & -4 \end{array}\right])");
    });
}

void demoAccentsColorsCjk() {
    Column(Mod().gapSize(10.f).fillMaxWidth(), [] {
        formulaCard(L"可拉伸箭头、上下花括号、重音与框线",
                    LR"(\overbrace{a + b + \cdots + z}^{26\text{ 项}} \xrightarrow[\text{极限 } n\to\infty]{\text{收敛}} \boxed{\widehat{E} = \widetilde{m} c^2} + \cancelto{0}{\Delta x})");
        formulaCard(L"删除线、划除与专业标注（\\sout / \\cancel / \\bcancel / \\xcancel / \\xout / \\uuline / \\uwave / \\phase / \\angl）",
                    LR"(\text{原价 }\sout{100}\text{ 现价 }80,\; \sout{g(y)+A},\; \bcancel{x} + \xcancel{y^2},\; \xout{\text{废弃项}},\; \uuline{\text{强调}},\; \uwave{\text{波浪}},\; Z = 5\phase{30^\circ},\; a_{\angl{n}})");
        formulaCard(L"多数学字族、高亮框与颜色（\\mathbb / \\mathcal / \\mathfrak / \\colorbox / \\fcolorbox）",
                    LR"(\color{#1971c2}{\forall x \in \mathbb{R}},\; \color{#2f9e44}{\mathcal{L}\{f(t)\}} = \mathfrak{F}(s),\; \fcolorbox{#2563eb}{#dbeafe}{\color{#1e3a8a}{\mathsf{Re}(z) + \mathtt{Im}(z)}})");
        formulaCard(L"中英文混排与行内样式（Display / Inline 对照）",
                    LR"(\text{牛顿第二定律：}\vec{F} = m\vec{a},\quad \text{动能 } E_k = \tfrac{1}{2}mv^2,\quad \text{设 $x > 0$ 恒成立})");
    });
}

void demoInteractivePlayground() {
    auto expr = UseState<std::wstring>(
        LR"(\lim_{n \to \infty} \left(1 + \frac{1}{n}\right)^n = e \approx 2.71828)");
    auto disp = UseState<bool>(true);
    auto fsize = UseState<float>(18.f);

    Column(Mod().gapSize(10.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"高斯积分", .size = ControlSize::Sm,
                     .onClick = [expr]() mutable {
                         expr.set(LR"(\int_{-\infty}^{\infty} e^{-\alpha x^2}\,dx = \sqrt{\frac{\pi}{\alpha}})");
                     } });
            Button({ .label = L"特征值矩阵", .size = ControlSize::Sm,
                     .onClick = [expr]() mutable {
                         expr.set(LR"(\det(\mathbf{A} - \lambda \mathbf{I}) = \begin{vmatrix} a-\lambda & b \\ c & d-\lambda \end{vmatrix} = 0)");
                     } });
            Button({ .label = L"自定义宏", .size = ControlSize::Sm,
                     .onClick = [expr]() mutable {
                         expr.set(LR"(\def\pd#1#2{\frac{\partial #1}{\partial #2}} \pd{u}{t} = \alpha \pd{^2 u}{x^2})");
                     } });
            Button({ .label = L"语法容错示例", .size = ControlSize::Sm,
                     .onClick = [expr]() mutable {
                         expr.set(LR"(\frac{1}{2 + \unknowncmd{x}})");
                     } });
            Switch({ .checked = disp.get(),
                     .onChange = [disp](bool v) mutable { disp.set(v); },
                     .activeText = L"块级",
                     .inactiveText = L"行内" });
        });

        Input({ .value = expr.get(),
                .placeholder = L"输入任意 LaTeX 数学公式，实时渲染...",
                .onChange = [expr](std::wstring v) mutable { expr.set(std::move(v)); } },
              Mod().fillMaxWidth());

        Row(Mod().gapSize(10.f).alignItems(Align::Center), [&] {
            Text({ .content = L"字号", .color = Tk::kColorTextSecondary });
            Slider({ .value = fsize.get(), .min = 12.f, .max = 28.f, .step = 1.f,
                     .onChange = [fsize](float v, float) mutable { fsize.set(v); } },
                   Mod().fixedWidth(180.f));
            Text({ .content = std::to_wstring(static_cast<int>(fsize.get())) + L" px",
                   .color = Tk::kColorTextSecondary });
        });

        Box(Mod().fillMaxWidth().padding(16.f).radius(8.f)
                .background(Tok::color(Tk::kColorBgCard))
                .border(Tok::color(Tk::kColorBorderBase), 1.f),
            [&] {
                Formula({ .latex = expr.get(),
                          .displayMode = disp.get(),
                          .fontSize = fsize.get(),
                          .copyable = true },
                        Mod().fillMaxWidth());
            });
    });
}

const Example kFormulaExamples[] = {
    { "经典数学与物理公式",
      "覆盖上下标、积分、求和、连分式、嵌套根号与二项式，支持点击复制源码。",
      demoClassicFormulas,
      R"code(Formula({ .latex = LR"(e^{i\pi} + 1 = 0, \quad x = \frac{-b \pm \sqrt{b^2-4ac}}{2a})",
          .displayMode = true, .fontSize = 16.f, .copyable = true });)code" },
    { "矩阵、分段函数与对齐环境",
      "原生二维 TableBox 测量列宽与行高，支持 pmatrix/bmatrix/vmatrix/cases/aligned/array。",
      demoMatricesAndAlign,
      R"code(Formula(LR"(\begin{pmatrix} a & b \\ c & d \end{pmatrix} \begin{bmatrix} x \\ y \end{bmatrix})", true);)code" },
    { "重音、可拉伸矢量、字族与中英混排",
      "内置 KaTeX 20 套专用字体 + 矢量 SVG 路径预缩放裁切，CJK 字符自动分流至主题字体。",
      demoAccentsColorsCjk,
      R"code(Formula(LR"(\overbrace{a+\cdots+z}^{n\text{ 项}} \xrightarrow{\text{收敛}} \boxed{\widehat{E}=mc^2})", true);)code" },
    { "实时演练场与错误容错",
      "支持自定义 \\def 宏展开、块级/行内切换、字号实时调节，语法错误时优雅降级提示。",
      demoInteractivePlayground,
      R"code(Formula({ .latex = latexState.get(), .displayMode = true, .fontSize = 18.f });)code" },
};

const ApiRow kFormulaProps[] = {
    { "latex",       "wstring_view", "",           "LaTeX 源码（亦提供 FormulaUtf8 便捷重载）" },
    { "displayMode", "bool",         "false",      "true 为块级大样式，false 为行内紧凑样式" },
    { "fontSize",    "float",        "0",          "基准字号 DIP（<=0 时取主题正文基准字号）" },
    { "color",       "TokenId",      "textPrimary","默认公式前景色（自动跟随亮/暗主题切换）" },
    { "customColor", "Color",        "0",          "alpha > 0 时覆写 color token" },
    { "wrap",        "bool",         "true",       "超宽时在二元/关系运算符处自动折行" },
    { "copyable",    "bool",         "false",      "开启后点击公式复制原始 LaTeX 源码" },
    { "align",       "Align",        "Center",     "displayMode 下的水平对齐方式" },
};

const char* const kFormulaTokens[] = {
    "color.text.primary", "color.danger", "color.bg.hover", "font.base",
};

}  // namespace

void RegisterMath(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "formula",
        .group = "文档",
        .title = "数学公式",
        .desc = "原生复刻 KaTeX 数学排版引擎，零外部依赖、三后端一致、支持亮暗主题瞬切。",
        .intro = "内置 20 套 KaTeX 专用数学字体（首次使用懒加载）与 TeXbook 排版规则，通过原生 MathBox 与 el::Canvas 直接渲染，不依赖浏览器或 WebView。",
        .points = "支持上下标、分式、根号、大型运算符、自动伸缩定界符、矩阵/对齐环境与自定义 \\def 宏\n"
                  "CJK 字符自动分流至系统主题字体，\\text{中文} 混排清晰无掉字\n"
                  "采用 UseMemo 编译缓存与扁平绘制指令，亮暗主题切换无需重新解析排版",
        .examples = kFormulaExamples,
        .exampleCount = std::size(kFormulaExamples),
        .props = kFormulaProps,
        .propCount = std::size(kFormulaProps),
        .tokens = kFormulaTokens,
        .tokenCount = std::size(kFormulaTokens),
        .status = "稳定",
    });
}

}  // namespace showcase
