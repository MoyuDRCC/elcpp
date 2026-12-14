// 组件规范 · Markdown 文档渲染器（GFM + KaTeX 公式 + Mermaid 双视图 + CodeBlock 增强 + codeXRender + AI 流式演练场）。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "ui/primitives.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace showcase {
namespace {

constexpr const wchar_t* kBasicGfmDoc = LR"(# Markdown 原生引擎演示

欢迎使用 ![logo](images/elcpp-studio-64.png) **elcpp Markdown** 渲染组件！支持 *斜体*、**粗体**、***粗斜体***、~~删除线~~、行内真图片基线混排，以及 `const engine = "el_markdown"` 行内代码。可直接**跨段落连续拖选**并用 <kbd>Ctrl</kbd>+<kbd>C</kbd> 复制整篇文本。

<tip>点击我测试自定义标签回调</tip>

## 1. 安全 HTML 子集、按键胶囊与超长 URL 自动硬断行

- 快捷键组合：<kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>P</kbd> 打开命令面板，支持 <mark>荧光重点高亮</mark>、化学式 H<sub>2</sub>O 与幂次 2<sup>32</sup>。
- 支持安全内联着色：<span style="color:#3b82f6">语义蓝色提示</span> 与 <span style="color:#16a34a">成功绿色状态</span>，自动过滤危险协议与脚本。
- 外链与超长自动链接：[elcpp 文档示例](https://example.com/elcpp/markdown-guide) · https://example.com/very/long/unbroken/path/segment/verification/overflow_wrap_anywhere_test_20261127

## 2. 引用与嵌套任务列表

> 这是一个**多级引用块**，内部支持 `行内代码` 与公式 $E = mc^2$。
>
> > 二级嵌套引用：亮/暗主题切换 **0 重解析、0 重排版**，仅触发极速重绘。

- [x] CommonMark + GFM 全语法（标题 / 列表 / 引用 / 表格 / 任务列表）
- [x] 联动 `el_math`（KaTeX 原生数学公式）
  - 行内公式与正文基线严格对齐
  - 块级公式居中显示并支持点击复制源码
- [x] 联动 `el_mermaid`（12 种图表 + 预览/代码切换 + 全屏弹层 + 无损 SVG 导出）
- [ ] 更多自定义 `codeXRender` 插件等你扩展

## 3. 智能列宽 GFM 表格（含对齐与行内公式）

| 模块 | 对齐方式 | 核心能力说明 | 状态 |
|:---|:---:|---|---:|
| `el_markdown` | 居中对齐 | 支持 **流式增量解析**、*词元淡入* 与 *同行文本合并优化* | ✅ 稳定 |
| `el_math` | 居中对齐 | 完整 KaTeX 引擎，支持 $\sum_{i=1}^n i = \frac{n(n+1)}{2}$ | ✅ 稳定 |
| `el_mermaid` | 居中对齐 | 覆盖 Flowchart / Sequence / Gantt / ER / Pie 等 **12 类图种** | ✅ 稳定 |

<details open>
<summary>点击折叠 / 展开：HTML details 交互块</summary>

在 `<details>` 内部同样支持完整 Markdown 块级语法，例如有序列表：

1. 第一级支持自动编号与 `tabularNums` 等宽数字对齐
2. 支持 **跨段划词拖选** 与 <kbd>Ctrl</kbd>+<kbd>A</kbd> / <kbd>Ctrl</kbd>+<kbd>C</kbd> 复制纯文本内容

</details>
)";

constexpr const wchar_t* kCodeAndCustomDoc = LR"md(## 多语言代码高亮、折叠、限高滚动与 `codeXRender`

行内代码自动按词法着色：`std::vector<int> xs = {1, 2, 3};`、`async function run(id: number)`。

```cpp
// C++20 增量编译示例：前缀已闭合块零拷贝复用
#include "el/widgets/markdown.h"

void renderChatBubble(std::wstring_view streamText, bool isStreaming) {
    el::ui::Markdown({
        .markdown = streamText,
        .enableLatex = true,
        .enableMermaid = true,
        .enableAnimate = true,
        .streaming = isStreaming,
        .codeLineNumberStart = 10,
        .codeMaxHeight = 220.f,
    }, el::Mod().fillMaxWidth());
}

// 演示超出 codeMaxHeight 时的内部纵向滚动（到顶/底自动冒泡外层滚动）
int fibonacci(int n) {
    if (n <= 1) return n;
    int a = 0, b = 1;
    for (int i = 2; i <= n; ++i) {
        int c = a + b;
        a = b;
        b = c;
    }
    return b;
}
```

### 通过 `codeXRender` 将 `echarts` 代码块直连 `elcpp` 原生图表

```echarts
{ "title": "前端/桌面 Markdown 渲染帧耗时对比 (ms)", "series": ["elcpp 原生", "WebView"] }
```
)md";

constexpr const wchar_t* kLatexDoc = LR"(## LaTeX 数学公式全场景（联动原生 `el_math`）

行内公式支持 `$...$` 与 `\(...\)`，并与中英文正文精确基线对齐：欧拉恒等式 $e^{i\pi} + 1 = 0$，高斯积分 \(\int_{-\infty}^{+\infty} e^{-x^2}\,dx = \sqrt{\pi}\)，同时智能避开货币金额（例如商品价格 $5 与 $10 不会被误判为公式）。

### 块级公式（`$$...$$` 与 `\[...\]`）

$$
\text{Attention}(Q, K, V) = \text{softmax}\!\left(\frac{QK^\top}{\sqrt{d_k}}\right)V
$$

\[
\nabla \times \mathbf{E} = -\frac{\partial \mathbf{B}}{\partial t}, \qquad
\nabla \times \mathbf{B} = \mu_0 \mathbf{J} + \mu_0 \varepsilon_0 \frac{\partial \mathbf{E}}{\partial t}
\]

| 公式名称 | 表达式 | 适用场景 |
|---|---|---|
| 正态分布密度 | $f(x) = \frac{1}{\sigma\sqrt{2\pi}} e^{-\frac{(x-\mu)^2}{2\sigma^2}}$ | 概率统计 |
| 交叉熵损失 | $\mathcal{L} = -\sum_{c=1}^{C} y_c \log \hat{y}_c$ | 分类模型 |
| 矩阵特征分解 | $A = Q \Lambda Q^{-1}$ | 线性代数 |
)";

constexpr const wchar_t* kMermaidDoc = LR"(## Mermaid 图表集成（预览 / 代码双视图 + 全屏弹层 + 公式联动）

```mermaid
flowchart LR
    M[Markdown 输入] --> P[增量块解析器<br/>$$O(\text{active block})$$]
    P --> R{块类型分发}
    R -->|公式| K([el_math KaTeX])
    R -->|图表| D([el_mermaid 12 类])
    R -->|代码| C([CodeBlock / codeXRender])
    R -->|段落| F([InlineFlowLayout])
```

```mermaid
sequenceDiagram
    autonumber
    actor User as 用户
    participant MD as Markdown 组件
    participant Engine as el_markdown
    User->>MD: 流式追加 Token
    MD->>Engine: compileMarkdownIncremental()
    Engine-->>MD: 复用前序已闭合块 + 新尾部块
    MD-->>User: 60fps 平滑淡入渲染
```
)";

constexpr const wchar_t* kStreamingSampleDoc = LR"(# 🤖 AI 流式对话输出演示

下面演示 **elcpp Markdown** 在大模型 SSE 逐字流式场景下的实时渲染表现：

## 1. 核心推导结论

对于长度为 $n$ 的输入序列，增量块编译将单次解析复杂度从 $O(n)$ 降至 $O(b_{\text{tail}})$：

$$
T_{\text{stream}} = \sum_{k=1}^{m} O(\Delta_k) \ll O(m \cdot n)
$$

## 2. 实时代码示例

```typescript
interface StreamChunk {
  delta: string
  done: boolean
}

export async function* consumeSSE(url: string): AsyncGenerator<StreamChunk> {
  const res = await fetch(url)
  const reader = res.body!.getReader()
  const decoder = new TextDecoder()
  while (true) {
    const { value, done } = await reader.read()
    if (done) break
    yield { delta: decoder.decode(value, { stream: true }), done: false }
  }
}
```

## 3. 架构流程图（流式未闭合自动防闪烁）

```mermaid
flowchart LR
    A[SSE Token 流] --> B[增量 AST 缓存]
    B --> C[InlineFlow 淡入]
    B --> D[Mermaid 防闪烁渲染]
```

| 指标 | 目标预算 | 实测表现 |
|---|:---:|---:|
| 增量解析耗时 | < 0.2 ms | **< 0.05 ms** |
| 静止态 CPU 占用 | 0% | **0%** |

> 流式结束后所有淡入动画自动收敛停帧，零后台空转。
)";

// 示例 1：GFM 基础全语法 + 安全 HTML 子集 + 跨段拖选 + 行内真图
void demoBasicGfm() {
    auto lastClick = UseState<std::wstring>(L"支持跨段拖选 + Ctrl+C 复制；可点击上方链接或 <tip> 自定义标签查看回调");

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Markdown(MarkdownProps{
                     .markdown = kBasicGfmDoc,
                     .enableGfm = true,
                     .enableLatex = true,
                     .enableBreaks = true,
                     .allowHtml = true,
                     .sanitize = true,
                     .onLinkClick = [lastClick](std::wstring_view url) mutable {
                         lastClick.set(L"拦截链接点击: " + std::wstring(url));
                     },
                     .onHtmlTagClick = [lastClick](std::wstring_view tag, std::wstring_view text) mutable {
                         lastClick.set(L"触发自定义标签 <" + std::wstring(tag) + L">: " + std::wstring(text));
                     },
                 },
                 Mod().fillMaxWidth());
        Text(TextProps{ .content = lastClick.get(), .color = Tk::kColorTextSecondary });
    });
}

// 示例 2：代码块增强 + codeXRender 自定义渲染器
void demoCodeAndCustom() {
    auto actionLog = UseState<std::wstring>(L"可点击代码块顶栏左侧箭头折叠、拖拽纵向滚动或点击自定义「运行」按钮");

    auto actions = UseMemo<std::vector<CodeBlockAction>>(1, [actionLog]() mutable {
        std::vector<CodeBlockAction> list;
        list.push_back(CodeBlockAction{
            .key = L"run",
            .label = L"运行",
            .onClick = [actionLog](std::wstring_view code, std::wstring_view lang) mutable {
                actionLog.set(L"触发自定义动作 [运行] · 语言: " + std::wstring(lang) +
                              L" · 代码长度 " + std::to_wstring(code.size()) + L" 字符");
            },
        });
        return list;
    });

    auto customRenderers =
        UseMemo<std::unordered_map<std::wstring, std::function<void(const MarkdownCodeContext&)>>>(2, [] {
            std::unordered_map<std::wstring, std::function<void(const MarkdownCodeContext&)>> map;
            map[L"echarts"] = [](const MarkdownCodeContext&) {
                LineChartProps lp;
                lp.title.text = L"渲染单帧耗时对比 (ms · 越低越好)";
                lp.xCategories = { L"1 KB", L"5 KB", L"10 KB", L"25 KB", L"50 KB" };
                lp.series = {
                    LineSeries{ .name = L"elcpp 原生", .data = { 0.12, 0.24, 0.38, 0.62, 0.91 }, .smooth = true, .areaFill = true },
                    LineSeries{ .name = L"传统 WebView", .data = { 1.80, 3.10, 5.40, 9.80, 16.5 }, .smooth = true, .dashed = true },
                };
                lp.legend.show = true;
                lp.tooltip.show = true;
                Column(Mod().fillMaxWidth()
                           .padding(12.f)
                           .radius(8.f)
                           .background(Tok::color(Tk::kColorBgCard))
                           .border(Tok::color(Tk::kColorBorderLight), 1.f),
                       [&] {
                           LineChart(lp, Mod().fillMaxWidth().fixedHeight(240.f));
                       });
            };
            return map;
        });

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Markdown(MarkdownProps{
                     .markdown = kCodeAndCustomDoc,
                     .enableInlineCodeHighlight = true,
                     .showCodeBlockHeader = true,
                     .enableCodeCollapse = true,
                     .enableCodeLineNumber = true,
                     .codeLineNumberStart = 10,
                     .codeMaxHeight = 200.f,
                     .codeBlockActions = &actions,
                     .codeXRender = &customRenderers,
                 },
                 Mod().fillMaxWidth());
        Text(TextProps{ .content = actionLog.get(), .color = Tk::kColorTextSecondary });
    });
}

// 示例 3：LaTeX 数学公式混排
void demoLatex() {
    Markdown(MarkdownProps{
                 .markdown = kLatexDoc,
                 .enableGfm = true,
                 .enableLatex = true,
             },
             Mod().fillMaxWidth());
}

// 示例 4：Mermaid 图表深度集成
void demoMermaidInMarkdown() {
    auto logMsg = UseState<std::wstring>(L"点击右上角「全屏」打开大图弹层，或点击「代码」切换高亮源码");
    auto mActions = UseMemo<std::vector<MarkdownMermaidAction>>(1, [logMsg]() mutable {
        std::vector<MarkdownMermaidAction> list;
        list.push_back(MarkdownMermaidAction{
            .key = L"inspect",
            .label = L"统计",
            .onClick = [logMsg](std::wstring_view raw, bool showingCode) mutable {
                logMsg.set(L"Mermaid 源码长度 " + std::to_wstring(raw.size()) +
                           (showingCode ? L" 字符（当前：源码视图）" : L" 字符（当前：图表视图）"));
            },
        });
        return list;
    });

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Markdown(MarkdownProps{
                     .markdown = kMermaidDoc,
                     .enableLatex = true,
                     .enableMermaid = true,
                     .mermaidHeight = 300.f,
                     .mermaidActions = &mActions,
                 },
                 Mod().fillMaxWidth());
        Text(TextProps{ .content = logMsg.get(), .color = Tk::kColorTextSecondary });
    });
}

// 示例 5：AI 流式演练场（波浪淡入 + 呼吸光标 + 未闭合语法稳定 + 块入场 + 模拟网络抖动）
struct StreamPlayState {
    bool running = false;
    size_t cursor = 0;
    uint32_t session = 0;
};

void demoStreamingPlayground() {
    auto src = UseState<std::wstring>(kStreamingSampleDoc);
    auto stream = UseState<StreamPlayState>(StreamPlayState{});
    auto enableAnimate = UseState<bool>(true);
    auto showCaret = UseState<bool>(true);
    auto autoClose = UseState<bool>(true);
    auto blockEnter = UseState<bool>(true);
    auto jitterMode = UseState<bool>(false);
    auto enableLatex = UseState<bool>(true);
    auto enableMermaid = UseState<bool>(true);
    auto enableHighlight = UseState<bool>(true);
    auto enableLineNum = UseState<bool>(true);
    auto allowHtml = UseState<bool>(true);
    auto useEnglish = UseState<bool>(false);
    auto statsText = UseState<std::wstring>(L"就绪 · 点击「流式演示」体验零离屏层多段波浪淡入、呼吸光标与增量代码高亮");

    auto scheduleNext = [src, stream, jitterMode](uint32_t sid) {
        auto stepFn = std::make_shared<std::function<void()>>();
        auto tickIdx = std::make_shared<size_t>(0);
        *stepFn = [src, stream, jitterMode, sid, stepFn, tickIdx]() mutable {
            if (!stream.valid() || !src.valid()) return;
            const auto st = stream.peek();
            if (!st.running || st.session != sid) return;
            const std::wstring_view full(kStreamingSampleDoc);
            const bool jitter = jitterMode.valid() && jitterMode.peek();
            const size_t t = (*tickIdx)++;
            const size_t step = jitter ? ((t % 5 == 0) ? 24 : 3) : 6;
            const double delaySec = jitter ? ((t % 5 == 0) ? 0.085 : 0.022) : 0.028;
            size_t next = std::min(full.size(), st.cursor + step);
            // 避免劈开 UTF-16 代理对
            if (sizeof(wchar_t) == 2 && next < full.size()) {
                const uint32_t lead = static_cast<uint32_t>(full[next - 1]);
                if (lead >= 0xD800u && lead <= 0xDBFFu) ++next;
            }
            src.set(std::wstring(full.substr(0, next)));
            if (next >= full.size()) {
                auto done = st;
                done.running = false;
                done.cursor = full.size();
                stream.set(done);
                return;
            }
            auto adv = st;
            adv.cursor = next;
            stream.set(adv);
            postDelayed(delaySec, [stepFn] { (*stepFn)(); });
        };
        postDelayed(0.028, [stepFn] { (*stepFn)(); });
    };

    Column(Mod().fillMaxWidth().gapSize(12.f), [&] {
        // 控制条
        Row(Mod().fillMaxWidth().gapSize(8.f).wrapItems(true).alignItems(Align::Center), [&] {
            Button(ButtonProps{
                .label = stream.get().running ? L"⏹ 停止流式" : L"▶ 流式演示",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [src, stream, scheduleNext]() mutable {
                    auto cur = stream.peek();
                    if (cur.running) {
                        cur.running = false;
                        ++cur.session;
                        stream.set(cur);
                    } else {
                        cur.running = true;
                        cur.cursor = 0;
                        ++cur.session;
                        stream.set(cur);
                        src.set(L"");
                        scheduleNext(cur.session);
                    }
                },
            });
            Button(ButtonProps{
                .label = L"🔄 重置全文",
                .size = ControlSize::Sm,
                .onClick = [src, stream]() mutable {
                    auto cur = stream.peek();
                    cur.running = false;
                    cur.cursor = 0;
                    ++cur.session;
                    stream.set(cur);
                    src.set(kStreamingSampleDoc);
                },
            });
            Checkbox(CheckboxProps{
                .checked = enableAnimate.get(),
                .label = L"波浪淡入",
                .onChange = [enableAnimate](bool v) mutable { enableAnimate.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = showCaret.get(),
                .label = L"呼吸光标",
                .onChange = [showCaret](bool v) mutable { showCaret.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = autoClose.get(),
                .label = L"未闭合稳定",
                .onChange = [autoClose](bool v) mutable { autoClose.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = blockEnter.get(),
                .label = L"块入场",
                .onChange = [blockEnter](bool v) mutable { blockEnter.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = jitterMode.get(),
                .label = L"模拟网络抖动",
                .onChange = [jitterMode](bool v) mutable { jitterMode.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = enableLatex.get(),
                .label = L"LaTeX",
                .onChange = [enableLatex](bool v) mutable { enableLatex.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = enableMermaid.get(),
                .label = L"Mermaid",
                .onChange = [enableMermaid](bool v) mutable { enableMermaid.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = enableHighlight.get(),
                .label = L"代码高亮",
                .onChange = [enableHighlight](bool v) mutable { enableHighlight.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = enableLineNum.get(),
                .label = L"行号",
                .onChange = [enableLineNum](bool v) mutable { enableLineNum.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = useEnglish.get(),
                .label = L"English UI",
                .onChange = [useEnglish](bool v) mutable { useEnglish.set(v); },
            });
        });

        Text(TextProps{ .content = statsText.get(), .color = Tk::kColorTextSecondary });

        // 实时编辑输入框
        Input(InputProps{
                  .value = src.get(),
                  .placeholder = L"直接编辑 Markdown 源码，下方实时增量渲染...",
                  .multiline = true,
                  .minLines = 5,
                  .maxLines = 8,
                  .onChange = [src](std::wstring v) mutable { src.set(std::move(v)); },
              },
              Mod().fillMaxWidth());

        // 预览区
        Box(Mod().fillMaxWidth()
                .padding(16.f)
                .radius(8.f)
                .background(Tok::color(Tk::kColorBgCard))
                .border(Tok::color(Tk::kColorBorderLight), 1.f),
            [&] {
                Markdown(MarkdownProps{
                             .markdown = src.get(),
                             .enableGfm = true,
                             .enableLatex = enableLatex.get(),
                             .enableBreaks = true,
                             .enableCodeHighlight = enableHighlight.get(),
                             .enableMermaid = enableMermaid.get(),
                             .allowHtml = allowHtml.get(),
                             .enableAnimate = enableAnimate.get(),
                             .streaming = stream.get().running,
                             .showStreamingCaret = showCaret.get(),
                             .streamingAutoClose = autoClose.get(),
                             .animateBlockEnter = blockEnter.get(),
                             .enableCodeLineNumber = enableLineNum.get(),
                             .mermaidHeight = 260.f,
                             .locale = useEnglish.get() ? &markdownLocaleEnUS() : &markdownLocaleZhCN(),
                             .onCompiled = [statsText](const MarkdownStats& st) mutable {
                                 wchar_t buf[160]{};
                                 std::swprintf(buf, std::size(buf),
                                               L"字符 %zu · 顶层块 %zu (复用 %zu) · 编译耗时 %.3f ms",
                                               st.sourceLength, st.topBlocks, st.reusedBlocks, st.compileMs);
                                 statsText.set(buf);
                             },
                         },
                         Mod().fillMaxWidth());
            });
    });
}

// 示例 6：AI 流式对话流（VirtualList 阻尼平滑追底 + 丝滑流式 Markdown 综合演示）
constexpr const wchar_t* kChatStreamReply = LR"(好的，下面为你拆解 **elcpp 原生流式 Markdown 渲染管线** 的三大核心优化，并附完整 C++20 示例：

### 1. 零离屏层多段波浪淡入
不再为文字淡入分配离屏 RenderTarget，直接复用 `TextShaper` 缓存的完整 `TextLayout`，通过精确 `caretRect` 裁剪带与 **Per-Color Alpha** 在单 Pass Uber SDF 管线内合批绘制；同时对未闭合的 **加粗文本**、`行内代码` 与 [文档链接](https://example.com/elcpp/streaming) 自动虚拟闭合，消除符号闪跳。

### 2. 代码块行级增量词法扫描
流式追加代码时，冻结前序安全闭合行的词法结果与实测宽度，仅增量扫描并测量末尾新增行：

```cpp
// 零离屏层流式 Markdown + 阻尼贴底示例
el::ui::VirtualListProps vl;
vl.variableHeight = true;
vl.stickToBottom = true;
vl.smoothStick = true;        // 指数阻尼平滑追底
vl.stickSmoothingMs = 68.f;   // 响应时间常数

el::ui::MarkdownProps mp;
mp.markdown = streamBuffer;
mp.streaming = isRunning;
mp.enableAnimate = true;      // 多段波浪淡入 + 新增代码行渐入
mp.showStreamingCaret = true; // 末尾柔和呼吸圆点
mp.streamingAutoClose = true; // 未闭合语法稳定
mp.animateBlockEnter = true;  // 新顶层块柔和滑入
```

### 3. 性能指标对比

| 场景 | 优化前 | 优化后 |
|---|---:|---:|
| 文字淡入离屏 Pass | 3~6 / 帧 | **0 / 帧** |
| 200 行流式代码块 | 全量重扫 $O(L^2)$ | **增量 $O(\Delta L)$** |
| 换行滚底体感 | 0ms 硬切瞬移 | **指数阻尼平滑追随** |

> 试试在吐字过程中向上滚动鼠标滚轮：列表会立即脱离追底交还阅读控制权，滚回底部时自动重新吸底。)";

struct ChatStreamDemoMsg {
    uint64_t id = 0;
    bool isUser = false;
    std::wstring text;
};

void demoStreamingChatStream() {
    auto messages = UseState<std::vector<ChatStreamDemoMsg>>({
        { 1, true, L"请介绍 elcpp 流式 Markdown 的顺滑动效与性能优化方案。" },
        { 2, false, L"点击上方「▶ 模拟流式回复」即可在限高虚拟列表中体验 **阻尼追底**、**波浪淡入**、**呼吸光标** 与 **代码块行级渐入** 的综合效果。" },
    });
    auto stream = UseState<StreamPlayState>(StreamPlayState{});
    auto liveText = UseState<std::wstring>(L"");
    auto smoothStick = UseState<bool>(true);
    auto enableAnimate = UseState<bool>(true);
    auto showCaret = UseState<bool>(true);
    auto stickingNow = UseState<bool>(true);

    auto startReply = [messages, stream, liveText]() mutable {
        auto list = messages.peek();
        const uint64_t nextId = list.empty() ? 1u : (list.back().id + 1u);
        list.push_back(ChatStreamDemoMsg{ nextId, true, L"演示一段包含标题、行内代码、代码块与表格的流式回复。" });
        messages.set(std::move(list));
        liveText.set(L"");

        auto st = stream.peek();
        st.running = true;
        st.cursor = 0;
        ++st.session;
        const uint32_t sid = st.session;
        stream.set(st);

        auto stepFn = std::make_shared<std::function<void()>>();
        *stepFn = [messages, stream, liveText, sid, stepFn]() mutable {
            if (!stream.valid() || !liveText.valid() || !messages.valid()) return;
            const auto cur = stream.peek();
            if (!cur.running || cur.session != sid) return;
            const std::wstring_view full(kChatStreamReply);
            size_t next = std::min(full.size(), cur.cursor + 7);
            if (sizeof(wchar_t) == 2 && next < full.size()) {
                const uint32_t lead = static_cast<uint32_t>(full[next - 1]);
                if (lead >= 0xD800u && lead <= 0xDBFFu) ++next;
            }
            liveText.set(std::wstring(full.substr(0, next)));
            if (next >= full.size()) {
                auto done = cur;
                done.running = false;
                done.cursor = full.size();
                stream.set(done);
                auto committed = messages.peek();
                const uint64_t aid = committed.empty() ? 1u : (committed.back().id + 1u);
                committed.push_back(ChatStreamDemoMsg{ aid, false, std::wstring(full) });
                messages.set(std::move(committed));
                liveText.set(L"");
                return;
            }
            auto adv = cur;
            adv.cursor = next;
            stream.set(adv);
            postDelayed(0.028, [stepFn] { (*stepFn)(); });
        };
        postDelayed(0.028, [stepFn] { (*stepFn)(); });
    };

    const bool running = stream.get().running;
    const auto& msgList = messages.get();
    const size_t totalRows = msgList.size() + (running ? 1u : 0u);

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).wrapItems(true).alignItems(Align::Center), [&] {
            Button(ButtonProps{
                .label = running ? L"⏹ 停止生成" : L"▶ 模拟流式回复",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [stream, liveText, startReply]() mutable {
                    auto cur = stream.peek();
                    if (cur.running) {
                        cur.running = false;
                        ++cur.session;
                        stream.set(cur);
                        liveText.set(L"");
                    } else {
                        startReply();
                    }
                },
            });
            Checkbox(CheckboxProps{
                .checked = smoothStick.get(),
                .label = L"平滑阻尼追底 (smoothStick)",
                .onChange = [smoothStick](bool v) mutable { smoothStick.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = enableAnimate.get(),
                .label = L"波浪淡入 & 块入场",
                .onChange = [enableAnimate](bool v) mutable { enableAnimate.set(v); },
            });
            Checkbox(CheckboxProps{
                .checked = showCaret.get(),
                .label = L"呼吸光标",
                .onChange = [showCaret](bool v) mutable { showCaret.set(v); },
            });
            Text(TextProps{
                .content = stickingNow.get() ? L"状态：吸底跟随中" : L"状态：手动回看（滚回底部恢复吸底）",
                .color = Tk::kColorTextSecondary,
            });
        });

        Box(Mod().fillMaxWidth()
                .fixedHeight(420.f)
                .radius(10.f)
                .background(Tok::color(Tk::kColorBgCard))
                .border(Tok::color(Tk::kColorBorderLight), 1.f)
                .clipContent(true),
            [&] {
                VirtualListProps vl;
                vl.itemCount = totalRows;
                vl.variableHeight = true;
                vl.itemSize = 84.f;
                vl.gap = 12.f;
                vl.overscan = 4;
                vl.stickToBottom = true;
                vl.smoothStick = smoothStick.get();
                vl.stickSmoothingMs = 68.f;
                vl.onStickChange = [stickingNow](bool st) mutable { stickingNow.set(st); };
                vl.itemKey = [messages, running](size_t idx) -> uint64_t {
                    const auto& list = messages.peek();
                    if (running && idx >= list.size()) return 0xFFFF'FFFE'0000'0001ULL;
                    return idx < list.size() ? list[idx].id : 0u;
                };
                vl.item = [messages, liveText, running, enableAnimate, showCaret](size_t idx) {
                    const auto& list = messages.peek();
                    const bool isLive = running && idx >= list.size();
                    if (isLive) {
                        Box(Mod().fillMaxWidth().padding(16.f, 6.f), [&] {
                            Markdown(MarkdownProps{
                                         .markdown = liveText.get(),
                                         .enableGfm = true,
                                         .enableLatex = true,
                                         .enableAnimate = enableAnimate.get(),
                                         .streaming = true,
                                         .showStreamingCaret = showCaret.get(),
                                         .streamingAutoClose = true,
                                         .animateBlockEnter = enableAnimate.get(),
                                         .proseCleanStyle = true,
                                     },
                                     Mod().fillMaxWidth());
                        });
                        return;
                    }
                    if (idx >= list.size()) return;
                    const auto& msg = list[idx];
                    if (msg.isUser) {
                        Row(Mod().fillMaxWidth().padding(16.f, 4.f).justifyContent(Justify::End), [&] {
                            Box(Mod().maxSize(520.f, kInfinity)
                                    .padding(14.f, 9.f)
                                    .radius(16.f)
                                    .background(Tok::color(Tk::kColorPrimary).withAlpha(0.12f)),
                                [&] {
                                    Text(TextProps{ .content = msg.text, .color = Tk::kColorTextPrimary });
                                });
                        });
                    } else {
                        Box(Mod().fillMaxWidth().padding(16.f, 6.f), [&] {
                            Markdown(MarkdownProps{
                                         .markdown = msg.text,
                                         .enableGfm = true,
                                         .enableLatex = true,
                                         .proseCleanStyle = true,
                                     },
                                     Mod().fillMaxWidth());
                        });
                    }
                };
                VirtualList(vl, Mod().fillMaxSize().padding(0.f, 12.f));
            });
    });
}

const Example kMarkdownExamples[] = {
    { "GFM 全语法 + 变高富文本表格 + 安全 HTML 子集",
      "完整覆盖标题、强调、删除线、行内代码、链接、嵌套引用、任务列表、富文本表格以及 <details>/<kbd>/<mark>/<sub>/<sup>/<tip>。",
      demoBasicGfm,
      R"code(Markdown({
    .markdown = doc,
    .enableGfm = true,
    .enableLatex = true,
    .allowHtml = true,
    .onLinkClick = [](std::wstring_view url) { /* 自定义跳转 */ },
}, Mod().fillMaxWidth());)code" },
    { "代码块增强 + codeXRender 自定义语言渲染",
      "支持折叠/展开、自定义起始行号、最大高度纵向滚动、自定义顶栏按钮，并可通过 codeXRender 将 echarts 块直连 elcpp 原生图表。",
      demoCodeAndCustom,
      R"code(Markdown({
    .markdown = doc,
    .enableCodeCollapse = true,
    .codeLineNumberStart = 10,
    .codeMaxHeight = 200.f,
    .codeBlockActions = &actions,
    .codeXRender = &renderers,
}, Mod().fillMaxWidth());)code" },
    { "LaTeX 数学公式全场景（联动 el_math）",
      "支持 $...$ / \\(...\\) 行内公式基线混排与 $$...$$ / \\[...\\] 块级公式，智能规避货币 $ 误判并支持表格内公式。",
      demoLatex,
      R"code(Markdown({ .markdown = LR"(行内 $e^{i\pi}+1=0$ 与块级 $$E=mc^2$$)", .enableLatex = true });)code" },
    { "Mermaid 图表深度集成（预览 / 代码双视图 + 全屏）",
      "内置「预览 / 代码」分段切换、全屏查看弹层、复制源码与自定义动作，完整支持 el_mermaid 12 类图种与公式联动。",
      demoMermaidInMarkdown,
      R"code(Markdown({ .markdown = mermaidMd, .enableMermaid = true, .mermaidHeight = 300.f });)code" },
    { "AI 流式输出 & 实时演练场",
      "零离屏层多段波浪淡入、呼吸光标、未闭合语法稳定、代码块行级增量扫描与新块柔和入场，并支持模拟网络突发抖动对比。",
      demoStreamingPlayground,
      R"code(Markdown({
    .markdown = streamText,
    .enableAnimate = true,
    .streaming = isStreaming,
    .showStreamingCaret = true,
    .streamingAutoClose = true,
    .animateBlockEnter = true,
}, Mod().fillMaxWidth());)code" },
    { "AI 流式对话流（VirtualList 阻尼追底 + 丝滑 Markdown）",
      "演示 VirtualList 开启 smoothStick 指数阻尼追底后，流式吐字换行与代码块增高时的丝滑视觉体验，以及上滚立即脱离追底交互。",
      demoStreamingChatStream,
      R"code(VirtualList({
    .itemCount = rows,
    .variableHeight = true,
    .stickToBottom = true,
    .smoothStick = true,
    .stickSmoothingMs = 68.f,
    .item = [&](size_t i) { /* Markdown(streaming=true, enableAnimate=true, showStreamingCaret=true) */ },
}, Mod().fillMaxSize());)code" },
};

const ApiRow kMarkdownProps[] = {
    { "markdown",             "wstring_view", "",      "Markdown 原文（亦提供 MarkdownUtf8 便捷入口）" },
    { "enableGfm",            "bool",         "true",  "启用 GFM 表格、删除线（~~）、任务列表与自动链接" },
    { "enableLatex",          "bool",         "true",  "启用行内 $ / \\(\\) 与块级 $$ / \\[\\] KaTeX 公式" },
    { "enableMermaid",        "bool",         "true",  "启用 ```mermaid 代码块原生渲染（含预览/代码切换与全屏）" },
    { "enableCodeHighlight",       "bool",         "true",  "启用围栏代码块语法高亮" },
    { "enableInlineCodeHighlight", "bool",         "false", "启用行内代码（`...`）词法高亮（默认关闭）" },
    { "enableAnimate",        "bool",         "false", "启用零离屏层多段波浪淡入与代码行渐入动画（结束后 0 CPU）" },
    { "streaming",            "bool",         "false", "标明流式输出态（开启增量扫描与 Mermaid 防闪烁）" },
    { "showStreamingCaret",   "bool",         "false", "在流式末行尾部绘制柔和呼吸圆点光标" },
    { "streamingAutoClose",   "bool",         "true",  "流式输出时虚拟闭合末尾未闭合行内标记，消除 **/`/[ 闪烁" },
    { "animateBlockEnter",    "bool",         "true",  "流式新增顶层块叠加柔和微入场过渡（零布局重排）" },
    { "allowHtml / sanitize", "bool",         "false / true", "安全 HTML 文档标签子集与 URL 协议白名单清洗" },
    { "codeLineNumberStart",  "int",          "1",     "代码块起始行号" },
    { "codeMaxHeight",        "float",        "0",     ">0 时代码块内部纵向滚动" },
    { "codeXRender",          "map<wstr,fn>", "null",  "按语言名自定义代码块渲染器（优先于 Mermaid / CodeBlock）" },
    { "locale",               "MarkdownLocale*", "zhCN", "UI 文案国际化（内置 zhCN / enUS，支持局部覆盖）" },
};

const ApiRow kMarkdownEvents[] = {
    { "onLinkClick",         "fn(url)",        "", "点击超链接时回调（未提供时经安全校验交 Platform::openUrl）" },
    { "imageLoader",         "fn(url)->Handle","", "远程图片异步加载钩子（本地图片直连 ui::Image）" },
    { "customBlockRenderer", "fn(block,ctx)",  "", "块级渲染覆写回调，返回 true 接管任意块（对标 slots）" },
    { "onCompiled",          "fn(stats)",      "", "文档重新编译后上报块数、增量复用块数与耗时" },
};

const char* const kMarkdownTokens[] = {
    "color.primary", "color.bg.card", "color.border.light", "color.text.primary", "color.text.secondary", "font.base", "font.mono",
};

}  // namespace

void RegisterMarkdown(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "markdown",
        .group = "文档",
        .title = "标记文档渲染",
        .desc = "原生 C++20 Markdown 引擎，集成 GFM、KaTeX 数学公式、Mermaid 图表与 AI 流式增量渲染。",
        .intro = "纯 C++20 零外部依赖实现 CommonMark + GFM + LaTeX + 安全 HTML 子集解析与段落级富文本流排版，原生联动 el_math、el_mermaid 与增强版 CodeBlock；支持顶层块前缀增量复用与零节点膨胀流式淡入。",
        .points = "两级缓存解耦：顶层已闭合块流式零拷贝复用，亮暗主题切换 0 重解析 0 重排版\n"
                  "单节点 InlineFlowLayout 统一混排图文、粗斜删除线、行内代码（支持按需词法着色）、超链接与 KaTeX 公式基线对齐\n"
                  "完整支持 codeXRender 自定义语言渲染器、Mermaid 预览/源码切换与全屏查看、中英文 Locale 覆盖",
        .examples = kMarkdownExamples,
        .exampleCount = std::size(kMarkdownExamples),
        .props = kMarkdownProps,
        .propCount = std::size(kMarkdownProps),
        .events = kMarkdownEvents,
        .eventCount = std::size(kMarkdownEvents),
        .tokens = kMarkdownTokens,
        .tokenCount = std::size(kMarkdownTokens),
        .status = "稳定",
    });
}

}  // namespace showcase
