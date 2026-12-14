# 23 Markdown 引擎与组件设计（`el_markdown` + `Markdown`）

> 唯一设计来源（对齐 `el_math` / `el_mermaid` 工程规范）：纯 C++20、`-fno-rtti`、零平台头、零外部运行时依赖、D2D / Cairo / Vulkan 三后端一致、原生亮/暗主题零重编瞬切；完整复刻 `x-markdown` 核心能力并原生联动 `el_math`（KaTeX）、`el_mermaid`（12 类图表）、`CodeBlock`（语法高亮）与既有 18 类统计图表。

---

## 1. 设计目标与功能对标

### 1.1 全面对标 `x-markdown` 功能清单

| 类别 | 目标特性 | 在 `elcpp` 中的原生落点 |
|---|---|---|
| **CommonMark + GFM** | H1–H6（ATX/Setext）、段落、软换行转 `<br>`（`enableBreaks`）、硬换行、**加粗**、*斜体*、***粗斜体***、~~删除线~~（`singleTilde=false`）、行内代码、链接/引用链接/自动链接、图片、多级嵌套引用块、多级有序/无序列表、GFM 任务列表（`- [x]`/`- [ ]`）、GFM 表格（左/中/右对齐 + 单元格内富文本与折行）、分割线、反斜杠转义与 HTML 实体 | `el_markdown` 纯 C++20 块/行内解析器 + `InlineFlowLayout` 富文本段落排版器 |
| **LaTeX 数学公式** | 行内 `$...$` / `\(...\)` 与块级 `$$...$$` / `\[...\]`（`enableLatex` 开关、货币 `$5` 防误判、公式与文本精确基线对齐） | 条件联动原生 `el_math`（KaTeX 引擎），支持亮暗瞬切与 `EL_ENABLE_MATH=OFF` 优雅降级 |
| **Mermaid 图表** | 12 种高频图种、顶栏「预览 / 代码」分段切换、缩放/重置/全屏查看弹层、拖拽平移、`Ctrl+滚轮` 缩放、复制源码、自定义 `mermaidActions`、流式未闭合防闪烁 | 条件联动原生 `el_mermaid` + `ui::CodeBlock`，保留上一帧有效图防流式闪烁 |
| **代码块（`CodeX`）** | 语法高亮开关（`enableCodeHighlight`）、顶栏显隐、吸顶头部（`stickyCodeBlockHeader`）、折叠/展开、行号开关与起始行号（`codeLineNumberStart`）、最大高度纵向滚动（`codeMaxHeight`）、一键复制反馈、自定义按钮（`codeBlockActions`）、行内代码语法高亮、自定义语言渲染器 `codeXRender` | 增强既有 `ui::CodeBlock`（完全向后兼容）+ `codeXRender` 分发（示例接入 `echarts` → `elcpp` 原生图表） |
| **AI 流式体验** | 增量解析（前缀复用已闭合顶层块，仅重解析末尾活跃块）、词元级淡入动画（`enableAnimate`）、未闭合代码块/公式/Mermaid 平滑容错 | `compileMarkdownIncremental` + 零节点膨胀的绘制期透明度渐入（静止态 0 重绘） |
| **安全 HTML 子集与清洗** | `<details>`/`<summary>` 折叠块、`<br>`、`<sub>`、`<sup>`、`<kbd>`、`<mark>`、`<b>`/`<i>`/`<u>`/`<s>`/`<code>`/`<a>`/`<img>`/`<span>` 及自定义内嵌标签（如 `<tip>`）；URL 协议白名单清洗（`sanitize`） | `allowHtml` 安全白名单解析，无 JS 执行环境天然免疫 XSS；默认拦截非安全协议 |
| **定制、主题与国际化** | 亮/暗双主题自动适配、自定义 `Locale`（中/英/局部覆盖）、自定义块渲染器（对标 `slots`）、自定义行内标签插槽、远程图片 `imageLoader` 回调、链接点击 `onLinkClick`、段落文本拖选与 `Ctrl+C` 复制 | `MarkdownProps` 回调映射 + `MarkdownLocale` + `Tok::color` 主题 Token |

### 1.2 明确边界（Non-Goals）
- 不嵌入浏览器内核、JS 引擎或通用 CSS 布局引擎，不渲染任意复杂 HTML+CSS 网页布局（未知危险标签如 `<script>`/`<iframe>`/`<style>` 在 `sanitize=true` 时安全剥离）；
- 不内置 HTTP 网络栈，远程图片通过 `imageLoader` 回调交由业务层异步下载并交付 `ImageHandle`。

---

## 2. 架构分层（与 `el_math` / `el_mermaid` 完全对称）

```text
include/el/
  ├── markdown/document.h       // 公开纯引擎接口：AST、编译/增量编译、InlineFlowLayout 排版与绘制
  └── widgets/markdown.h        // 声明式组件接口：MarkdownProps、MarkdownLocale、ui::Markdown / MarkdownUtf8

src/markdown/                   // 独立静态库 el_markdown（option EL_ENABLE_MARKDOWN ON）
  ├── md_internal.h             // 内部字符工具、HTML 实体解码、安全 URL 过滤、哈希工具
  ├── parser_block.cpp          // CommonMark + GFM 块级解析器（含未闭合状态标记，支撑流式增量）
  ├── parser_inline.cpp         // 行内解析器（强调/代码/链接/图片/LaTeX/自动链接/安全 HTML 子集）
  ├── inline_layout.cpp         // 段落级富文本流排版与绘制器（图文/代码胶囊/行内公式基线对齐 + 折行 + 命中 + 选区 + 词元淡入）
  └── document.cpp              // compileMarkdown / compileMarkdownIncremental 顶层块缓存与增量拼接

src/widgets/
  ├── code.cpp                  // 增强既有 CodeBlock：折叠、起始行号、maxHeight 纵向滚动、自定义操作按钮、高亮开关、流式安全
  └── markdown.cpp              // 声明式组件装配：UseMemo 两级缓存、块渲染、CodeX/Mermaid 预览与源码双视图、Sticky 头部、流式动画与全屏弹层
```

### 依赖边界（严格遵循 R1–R5）
- `el_markdown` 仅依赖 `el_iface`、`el_support`，在 `EL_ENABLE_MATH=ON` 时条件链接 `el_math`（`EL_HAS_MATH=1`）；**不依赖 `el_core`、`el_widgets`、`el_mermaid` 或任何平台头**；
- 行内代码语法着色通过 `InlineCodeHighlighter` 纯函数回调由组件层注入（桥接 `el::ui::detail::scanCode`），保持严格单向依赖；
- `el_widgets` 链接 `${EL_OPT_MARKDOWN_LIB}` 并注入 `EL_HAS_MARKDOWN=1`；
- `EL_SDK_COMPONENT_LIBS` 与 Windows/Linux SDK 合并规则同步纳入 `el_markdown`。

---

## 3. 核心数据结构与公开 API

### 3.1 引擎层：`include/el/markdown/document.h`
- **块级节点 `MdBlock`**（扁平无 RTTI，`std::shared_ptr<const MdBlock>` 支持增量复用）：
  - `Kind`：`Heading`, `Paragraph`, `CodeBlock`, `MathBlock`, `Blockquote`, `List`, `ListItem`, `Table`, `ThematicBreak`, `Details`, `HtmlBlock`
  - 公共元信息：`uint64_t stableId`、`uint64_t contentHash`、`size_t sourceStart`、`size_t sourceEnd`、`bool closed`（流式增量关键标记：未闭合块不参与前缀冻结）
  - 专用载荷：标题级别 `headingLevel`、代码语言 `language` / `code` / `infoString`、列表 `ordered` / `listStart` / `isTask` / `taskChecked`、表格 `tableAligns` / `tableHeader` / `tableRows`、`<details>` 的 `summary` 与 `defaultOpen`、嵌套子块 `children`、行内节点序列 `inlines`。
- **行内节点 `MdInline`**：
  - `Kind`：`Text`, `SoftBreak`, `HardBreak`, `Code`, `Math`, `Link`, `Image`, `HtmlTag`（`<kbd>`/`<mark>`/`<sub>`/`<sup>`/`<span>`/自定义标签）
  - 样式位掩码 `MdStyleBits`：`Bold | Italic | Strike | Underline | Code | Mark | Kbd | Sub | Sup`
  - 属性：`text`、`url`、`title`、`tagName`、`customColor`（用于 `<span style="color:#...">`）、`sourceOffset`（用于流式词元淡入定位）。
- **核心函数**：
  - `CompiledDocument compileMarkdown(std::wstring_view markdown, const ParseOptions& opt = {})`
  - `CompiledDocument compileMarkdownUtf8(std::string_view markdownUtf8, const ParseOptions& opt = {})`
  - `CompiledDocument compileMarkdownIncremental(const CompiledDocument& prev, std::wstring_view markdown, const ParseOptions& opt = {})`
  - `InlineFlowLayout layoutInlines(const std::vector<MdInline>& inlines, const InlineLayoutOptions& opt)`
  - `void paintInlineFlow(Canvas& canvas, TextShaper& shaper, const InlineFlowLayout& flow, Point topLeft, const InlinePaintPalette& palette, const InlinePaintState& state = {})`
  - `InlineHitResult hitTestInlineFlow(const InlineFlowLayout& flow, Point localPos)`

### 3.2 组件层：`include/el/widgets/markdown.h`
- `MarkdownLocale`：中/英内置语言包（`markdownLocaleZhCN()` / `markdownLocaleEnUS()`），支持局部字段覆盖；空字段自动回落中文默认文案。
- `MarkdownCodeAction` / `MarkdownMermaidAction`：自定义按钮（`key`, `iconName`, `tooltip`, `disabled`, `onClick`）。
- `MarkdownProps`：
  - 核心输入：`markdown`（`std::wstring_view`）
  - 语法开关：`enableGfm`、`enableLatex`、`enableBreaks`、`enableCodeHighlight`、`enableMermaid`、`allowHtml`、`sanitize`
  - 流式与交互：`enableAnimate`、`streaming`（提示当前处于流式态，优化 Mermaid 防闪烁）、`selectable`、`fontSize`、`lineHeightScale`、`maxContentWidth`
  - 代码块配置：`showCodeBlockHeader`、`stickyCodeBlockHeader`、`enableCodeLineNumber`、`codeLineNumberStart`、`codeMaxHeight`、`codeThemeLight`、`codeThemeDark`、`codeBlockActions`
  - Mermaid 配置：`mermaidHeight`、`mermaidActions`、`mermaidCtrlWheelZoom`
  - 扩展点：`codeXRender`（按语言注册自定义渲染闭包，含 `"inline"`）、`customBlockRenderer`、`customInlineTagRenderer`、`imageLoader`、`onLinkClick`、`locale`
- 便捷入口：`Markdown(const MarkdownProps&, Modifier)`、`Markdown(std::wstring_view, Modifier)`、`MarkdownUtf8(std::string_view, Modifier)`。

---

## 4. 核心算法与流式优化设计

### 4.1 顶层块增量编译（`compileMarkdownIncremental`）
AI 流式输出时文本每 16–50 ms 末尾追加若干字符。为避免 O(N) 全文档反复解析：
1. 若 `prev` 与本次 `ParseOptions` 一致且存在有效前缀公共长度 `commonLen`；
2. 保留 `prev.blocks` 中满足 `block->closed && block->sourceEnd < commonLen` 且**至少留出末尾 1 个完整块作为边界缓冲**（防止新追加的 Setext `---` 或列表续行改变倒数第一块的语义）的所有前序顶层块；
3. 引用式链接定义表（`linkDefs`）一并继承；
4. 仅对 `markdown.substr(resumeOffset)` 调用块解析器，新块偏移量加上 `resumeOffset`，`stableId` 连续分配；
5. 结果：前序 99% 已闭合块零拷贝复用（`shared_ptr`），内存与 CPU 开销均收敛至 **O(活跃块)**。

### 4.2 `InlineFlowLayout`（段落级富文本 + 公式混排引擎）
1. **词元切分（Line-break Tokenization）**：
   - 文本节点按 CJK 字符、连续 Latin/数字词、空白与标点拆分为不可再拆最小原子片段（带 `sourceOffset`）；
   - 行内代码胶囊支持内部可选词法着色（通过注入的 `InlineCodeHighlighter`）并按胶囊左右内边距整体测量；
   - 行内 LaTeX 公式直接调用 `el::math::compileFormula(..., displayMode=false)` 获取 `{ width, height, depth, baseline }`；
   - `<sub>` / `<sup>` 按 0.72× 字号与 ±0.28em 基线偏移排版；`<kbd>` 绘制圆角按键底框与底部微阴影边框；`<mark>` 绘制荧光背景块。
2. **贪心折行 + 精确基线对齐**：
   - 超出 `maxWidth` 时换新行，行内所有片段按 `lineAscent = max(item.ascent)` 与 `lineDescent = max(item.descent)` 统一对齐到同一基线，公式分式/根号绝不切头断脚；
   - 记录每个片段的精确局部矩形 `Rect bounds` 与纯文本偏移区间 `[flatStart, flatEnd)`，天然支持：
     - **O(log L) 行二分命中测试**（超链接悬停变手型 + 点击跳转、图片点击预览）；
     - **段内鼠标拖选与 `Ctrl+C` 复制**（直接复用单节点自绘，避免一词一节点带来的布局树膨胀）。
3. **零节点膨胀的流式词元淡入（`enableAnimate`）**：
   - `MarkdownCache` 维护一个紧凑的增量到达时间区间数组 `ArrivalSpan { size_t startOffset, endOffset; double appearMs; }`（旧文本合并清理，只保留最近 400 ms 内新到达的区间）；
   - `paintInlineFlow` 绘制每个片段时查表得 `ageMs = nowMs - appearMs`，若 `ageMs < 280.0`，按 `ease(EaseOut, ageMs / 280.0)` 施加 `canvas.pushOpacity(alpha)` 并调用 `requestPaintFrame()`；一旦全部片段 `ageMs >= 280.0`，立即停止请求下一帧，**静止态 0 CPU / 0 重绘**。

### 4.3 `CodeBlock` 向后兼容增强
在 [code.h](../../include/el/widgets/code.h) 的 `CodeBlockProps` 末尾追加字段（全部提供与旧版完全等价的默认值）：
- `bool enableHighlight = true`（关闭时跳过词法着色走纯文本等宽渲染）；
- `int lineNumberStart = 1`（自定义起始行号，行号列宽按最大行号位数动态计算）；
- `bool collapsible = false` / `bool defaultCollapsed = false`（顶栏左侧折叠旋转箭头，折叠后隐藏代码体与底部圆角补齐）；
- `float maxHeight = 0.f`（>0 时代码区限高并启用内部纵向滚动与细滚动条，支持滚轮且到顶/底自动冒泡外层滚动）；
- `const std::vector<CodeBlockAction>* actions = nullptr`（顶栏右侧自定义操作按钮）。

### 4.4 Mermaid 外壳与 Sticky 头部
- **Mermaid 外壳**：在 `src/widgets/markdown.cpp` 中封装 `MarkdownMermaidBlock`，顶部绘制与 `CodeBlock` 视觉统一的圆角工具栏：
  - 左：带平滑指示块的「预览 / 代码」分段切换；
  - 右：代码视图显示「复制代码」；预览视图显示「缩小 / 放大 / 适应 / 全屏预览弹层」+ 自定义 `mermaidActions`；
  - **流式防闪烁**：缓存上一次 `ok == true` 的有效源码 `lastValidCode`，当 `streaming && !curOk`（或未闭合围栏）时，有历史有效图则继续展示历史图，无历史有效图则展示柔和的「图表生成中…」占位。
- **Sticky 吸顶头部**：当 `stickyCodeBlockHeader = true` 时，利用外层 `Scroll` 视口坐标（或 `Markdown` 自带视口检测），在绘制阶段若代码块顶部已滚出视口上沿且底边仍在视口内，将 Header 矩形 Y 坐标钳制在视口上沿（`std::clamp(viewportTop, blockTop, blockBottom - headerHeight)`），零布局抖动实现丝滑吸顶。

---

## 5. 架构审查：合理性与优雅度评审

编码前对上述方案逐项自审，确认无结构性隐患：

| 审查维度 | 结论 | 优化落点 |
|---|---|---|
| **1. 模块单向依赖（R1–R5）** | **通过** | `el_markdown` 不依赖 `el_core`/`el_widgets`/`el_mermaid`；行内代码词法着色通过回调注入，避免循环依赖。 |
| **2. 两级缓存彻底解耦** | **关键优点** | Level-1 `CompiledDocument` 仅依赖 `(markdown, parseOptions)`，增量编译复用前序块；Level-2 `InlineFlowLayout` 仅依赖 `(blockHash, availWidth, fontSize)`；切换亮/暗模式 **0 重解析、0 重排版，仅重绘**。 |
| **3. 槽位身份稳定性（12 §）** | **已预防** | 所有有状态子块（`CodeBlock`/`Mermaid`/`Details`/`Custom`）统一包 `ui::Key(block.stableId, ...)`，流式追加绝不串位，已折叠的代码块或已缩放的 Mermaid 图保持交互态。 |
| **4. 滚轮嵌套友好性** | **已预防** | `CodeBlock` 限高滚动到达顶部/底部时不吞 `Wheel` 事件，自然冒泡给外层 `Scroll`；`Mermaid` 默认 `ctrlWheelZoom = true`，普通滚轮顺畅浏览长文档。 |
| **5. `CodeBlockProps` 向后兼容** | **已确认** | 所有新字段严格追加在结构体末尾，默认值与旧行为 100% 一致，不影响任何既有调用方与指定初始化。 |
| **6. 畸形输入与安全护栏** | **已补齐** | 强制限制单次输入 ≤ 512 KB、嵌套深度 ≤ 16、顶层块 ≤ 4096、表格列 ≤ 64；URL 协议白名单防护 + 无 JS 执行环境。 |
| **7. 流式淡入零布局抖动** | **关键优点** | 淡入动画只走绘制期 `pushOpacity` + `requestPaintFrame`，不拆分布局节点、不触发布局与重组，确保 60fps 稳帧且结束后 0 CPU。 |

---

## 6. 性能与资源实测验收记录

基于 `win-x64-release`（MSVC 14.44 `/O2 /Os /GL /LTCG /GR-`）实测结果：

| 验收项 | 预算目标 | 实测结果 | 结论 |
|---|---|---|---|
| **10 KB 典型技术文档全量编译**（120 块，含表格/代码/公式） | < 1 ms | **0.270 ms** | ✅ 达标 |
| **100 KB 超长文档全量编译**（1,146 块） | < 8 ms | **2.676 ms** | ✅ 达标（3× 余量） |
| **20 KB AI 流式增量编译**（200 步，+32 字符/步） | < 0.1 ms/step | **0.009 ms/step**（均值复用 198 块，较全量提速 **39.8×**） | ✅ 达标 |
| **10 KB 段落富文本 + `el_math` 混排排版**（40 段，含同行合并） | < 4 ms | **1.163 ms**（35 汉字单行合并为 1 次 `drawText`） | ✅ 达标 |
| **独立引擎驻留内存增量**（同时持有 100 KB AST + 10 KB 排版） | < 8 MB | 私有字节 **+3.82 MB**（0.86 MB → 4.67 MB） | ✅ 达标 |
| **`el_demo` 双平台与双后端验证**（Win x64 + Linux x64） | 零警告无崩溃 | Win D2D 私有 **48.9 MB** / Vulkan **86.8 MB**；Win MSVC `/W4` 与 Linux Clang/GCC `-Wall -Wextra` 均零新增警告 | ✅ 达标 |
| **架构规则审计（R1–R5 / D8）** | 零平台头 / 零 RTTI | `include/el/markdown`、`src/markdown`、`src/widgets/markdown.cpp` 全项 0 违规 | ✅ 达标 |
