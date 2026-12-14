# 22 Mermaid 图表引擎与组件设计（`el_mermaid` + `Mermaid`）

> 唯一设计来源（对齐 `el_math` / `Formula` 工程规范）：纯 C++20、`-fno-rtti`、零平台头、零外部运行时依赖、D2D / Cairo / Vulkan 三后端一致、原生支持亮/暗主题瞬切并与 `el_math` 无缝联动渲染 `$$...$$` 数学公式。

---

## 1. 设计目标与范围界定

### 1.1 覆盖范围（12 种日常高频图种，覆盖 >95% 技术文档与 AI 输出场景）

| 路径 | 图种 | 语法入口 | 布局与渲染方式 |
|---|---|---|---|
| **原生核心（6 种）** | **Flowchart 流程图** | `flowchart` / `graph` | 自研 `layered + compound`（Sugiyama 分层复合布局）+ 矢量形状/路由 |
| | **Sequence 时序图** | `sequenceDiagram` | 专用泳道 + 垂直时间轴引擎（含激活条、嵌套控制块、Note、自调用） |
| | **State 状态图** | `stateDiagram-v2` / `stateDiagram` | 复用 `layered + compound` + 起止态/复合态/选择菱形/分叉条 |
| | **Class 类图** | `classDiagram` | 复用 `layered + compound` + 三段式类卡片 + 8 种 UML 关系箭头/基数 |
| | **ER 实体关系图** | `erDiagram` | 复用 `layered + compound` + 实体属性表 + 乌鸦脚基数标记 |
| | **Gantt 甘特图** | `gantt` | 专用日期时间轴 + 分组任务条 + `after` 依赖拓扑 + 里程碑 |
| **既有图表桥接（6 种）** | **Pie 饼图** | `pie` | 轻量 Parser → `el::ui::PieChart` |
| | **XYChart 折柱图** | `xychart-beta` / `xychart` | 轻量 Parser → `el::ui::ComboChart` |
| | **Radar 雷达图** | `radar-beta` / `radar` | 轻量 Parser → `el::ui::RadarChart` |
| | **Sankey 桑基图** | `sankey-beta` / `sankey` | 轻量 Parser → `el::ui::SankeyChart` |
| | **Treemap 矩形树图** | `treemap-beta` / `treemap` | 轻量 Parser → `el::ui::TreemapChart` |
| | **Mindmap 思维导图** | `mindmap` | 缩进树 Parser → `el::ui::TreeChart`（支持正交/径向与点击折叠） |

### 1.2 明确非目标（Non-Goals）
- 不移植 `dagre` / `elkjs` / `cytoscape`、不嵌入 JS 引擎或 WebView；
- 不支持任意 HTML `foreignObject`、完整 CSS 选择器引擎、`roughjs` 手绘滤镜、`@iconify` 图标包；
- 不移植其余 20+ 冷门图种（Wardley / Cynefin / Railroad / Ishikawa / Venn / C4 / Architecture 等），遇到未支持图种时以清晰的提示卡片优雅降级。

---

## 2. 架构分层（与 `el_math` 完全对称）

```
include/el/
  ├── mermaid/diagram.h        // 公开纯引擎接口（对标 include/el/math/formula.h）
  └── widgets/mermaid.h        // 声明式组件接口（对标 include/el/widgets/formula.h）

src/mermaid/                   // 独立静态库 el_mermaid（option EL_ENABLE_MERMAID ON）
  ├── mermaid_ir.h             // 扁平无 RTTI 中间表示（GraphIR / SequenceIR / GanttIR / ChartBridgeData）
  ├── rich_label.h / .cpp      // 统一富文本标签（多行 + 轻 Markdown + $$...$$ 联动 el_math）
  ├── preprocess.cpp           // frontmatter / %%{init}%% / 注释剥离 / 图类型检测
  ├── parser_flow.cpp          // Flowchart 上下文敏感解析器 -> GraphIR
  ├── parser_uml.cpp           // State / Class / ER 解析器 -> GraphIR
  ├── parser_seq.cpp           // Sequence 解析器 -> SequenceIR
  ├── parser_gantt.cpp         // Gantt 解析器 -> GanttIR
  ├── parser_charts.cpp        // Pie / XY / Radar / Sankey / Treemap / Mindmap -> ChartBridgeData
  ├── layout_layered.cpp       // 移植 Mermaid layered + compound 分层复合图布局（纯数值，零依赖）
  ├── layout_seq_gantt.cpp     // Sequence 泳道布局 + Gantt 时间轴布局
  ├── shapes_route.cpp         // 14+ 节点形状路径、轮廓求交、routePath 曲线/折线与箭头绘制
  └── compiler_paint.cpp       // compileDiagram + paintDiagram + hitTestNode 统一入口

src/widgets/mermaid.cpp        // 薄组件包装：UseMemo 缓存、Roam 缩放平移、Toolbar、桥接已有 Chart
```

### 依赖边界
- `el_mermaid` 仅依赖 `el_iface`、`el_support`，并在 `EL_ENABLE_MATH=ON` 时条件链接 `el_math`（`EL_HAS_MATH=1`）。
- 严格零平台头（无 `<windows.h>` / X11 / `#ifdef`），不依赖 `el_core` 私有实现。
- `el_widgets` 链接 `${EL_OPT_MERMAID_LIB}`；`EL_SDK_COMPONENT_LIBS` 与 Windows/Linux SDK 合并规则同步包含 `el_mermaid`。

---

## 3. 公开 API 规格

### 3.1 引擎层：`include/el/mermaid/diagram.h`
- `DiagramType` 枚举（12 种常见图 + `Unknown`）
- `CompileOptions`：`baseFontSize`、`wrappingWidth`（默认 200 DIP）、`nodeSpacing`、`rankSpacing`、`maxInputBytes`（64 KB）、`maxNodes`（400）、`maxEdges`（1500）、`maxSubgraphDepth`（8）、`TextShaper*`、`FontSpec uiFont`
- `MermaidPalette`：完整语义色板（画布底、节点底/边框/文本、子图底/边框/标题、连线/边标签底、强调色、泳道激活条、甘特状态色、错误卡片色），支持从 `bool dark` 一键生成默认亮/暗色板
- `CompiledDiagram`：不可变编译产物（`std::shared_ptr<const Impl>`），包含 `type`、`ok`、`errorLine`、`errorColumn`、`errorMessage`、逻辑画布宽高 `width` / `height`、可选统计图桥接数据
- 核心函数：
  - `compileDiagram(std::wstring_view code, const CompileOptions& opt)`
  - `compileDiagramUtf8(std::string_view codeUtf8, const CompileOptions& opt)`
  - `paintDiagram(Canvas&, TextShaper&, const CompiledDiagram&, const MermaidPalette&, const PaintState&)`
  - `hitTestDiagram(const CompiledDiagram&, Point logicPos, HitResult* out)`

### 3.2 组件层：`include/el/widgets/mermaid.h`
- `MermaidProps`：`code`（`std::wstring_view`）、`theme`（全零走 `Tok::*`）、`fontSize`、`padding`、`framed`、`interactive`、`ctrlWheelZoom`（默认 `true`，避免劫持外层滚动页）、`fitToView`、`showToolbar`（悬停淡入缩放/复位/复制按钮）、`showErrorDetail`、`minZoom` / `maxZoom`、`onNodeClick`、`onNodeHover`、`onParsed`
- 便捷入口：`Mermaid(const MermaidProps&, Modifier)`、`Mermaid(std::wstring_view, Modifier)`、`MermaidUtf8(std::string_view, Modifier)`

---

## 4. 核心算法与 `el_math` 联动细节

### 4.1 `RichLabel`（多行文本 + `$$...$$` KaTeX 混排）
1. 按 `<br>` / `<br/>` / `\n` 拆分逻辑行；
2. 行内扫描 `$$...$$` 分隔符（与 Mermaid 官方 `katexRegex` 一致），切分为 `TextRun` 与 `MathRun`：
   - 整行仅含单个 `$$...$$` → `el::math::compileFormula(..., displayMode=true)`；
   - 图文同行混排 → `el::math::compileFormula(..., displayMode=false)`；
3. 按 `ascent = baseline`、`descent = height - baseline` 逐行对齐基线，汇总精确包围盒 `{ width, height }`；
4. 所有 `CompiledFormula` 随 `CompiledDiagram` 一起缓存；绘制期动态传入当前主题色或节点自定义文字色，**亮暗切换 0 重新编译**；
5. 当 `EL_ENABLE_MATH=OFF` 时降级为纯文本，保证零硬依赖。

### 4.2 分层复合图布局（`layered + compound`）
1. **去环（Feedback Arc Set）**：DFS 识别回边并临时反转，同时剥离自环；
2. **层级分配（Longest-Path + Tightening）**：按最长路径分配初始 `rank`，再将无下行束缚的源节点向汇节点拉紧以压缩跨度；
3. **跨层边拆分为虚拟节点（Dummy & Label Nodes）**：长边每跨一层插入 1 个虚拟节点，有标签的边在中间层插入带真实 `(labelW, labelH)` 的标签虚拟节点；
4. **层内排序与交叉最小化**：多轮上下扫掠（重心法 Barycenter + 相邻交换局部优化），并保持同一子图成员在层内连续；
5. **坐标分配与居中对齐**：按 `nodeSpacing` / `rankSpacing` 分配垂直/水平位置，经多轮中值对齐使父子节点与长边尽量拉直；
6. **端口分散与路由生成**：同侧多边按目标顺序均匀分散在节点可分配跨度 `span` 内，生成带轴向标记的路由点，交由 `routePath` 输出平滑圆角折线或三次贝塞尔曲线（`QuadTo` 无损升阶为 `CubicTo`），终点按形状外轮廓精确求交并退让箭头长度；
7. **嵌套 Subgraph 复合布局**：递归自底向上测量/布局每个子图（支持独立 `direction`），把子图打包为父图中的复合盒，再将跨子图边界的边重新拼接为完整连续路由；支持 `TB` / `TD` / `BT` / `LR` / `RL` 四方向。

---

## 5. 架构审查：合理性与优雅度评审

编码前对上述方案逐项进行严格自审，确认无架构短板并直接将改进写入实现规范：

| 审查维度 | 评审结论 | 发现的问题与优化落点 |
|---|---|---|
| **1. 逻辑布局与容器尺寸解耦** | **关键优点** | 若把容器 `bounds` 混入编译缓存键，拖窗口缩放会反复触发图布局重算。**定案**：`CompiledDiagram` 只依赖 `(code, fontSize, wrappingWidth, uiFont)`，与容器宽高彻底无关；窗口缩放只重算 `fitToView` 2D 仿射矩阵，耗时 < 0.01 ms。 |
| **2. 亮暗主题与缓存解耦** | **关键优点** | 主题色板仅在 `paintDiagram` 阶段生效，不进入 `CompiledDiagram` 缓存键；切换亮/暗模式**零重新解析、零重新布局、零重编公式**。 |
| **3. 滚轮缩放与外层 `Scroll` 冲突** | **已预防** | 若 Mermaid 放在文档流 `Scroll` 中直接吞滚轮，会导致页面无法滚动。**定案**：默认 `ctrlWheelZoom = true`（`Ctrl+滚轮`缩放，普通滚轮冒泡给外层滚动），同时右上角悬浮轻量工具条提供点击 `+ / - / 适应 / 1:1 / 复制` 操作；独立大图画布可设为 `ctrlWheelZoom = false`。 |
| **4. 桥接统计图与原生图的边界** | **合理清晰** | Pie / XY / Radar / Sankey / Treemap / Mindmap 在 `Mermaid()` 内部直接派发到现有 `el::ui::*Chart`，自动继承 ECharts 级交互、动画、Tooltip 与亮暗主题；同时在 `el_mermaid` 引擎层仍输出结构化 `ChartBridgeData`，便于纯引擎单测验证解析正确性。 |
| **5. 节点文本/公式内反斜杠保护** | **已修正** | Flowchart 标签内如 `A["$$\frac{a}{b}$$"]`，词法扫描进入 `$$...$$` 必须保留原始 `\`，不得把 `\f`/`\t`/`\n` 当普通转义吃掉。 |
| **6. 内存与性能硬上限** | **已补齐** | 强制限制单次输入 ≤ 64 KB、节点 ≤ 400、边 ≤ 1,500、子图深度 ≤ 8，且交叉最小化迭代轮数随规模自适应收敛，杜绝畸形输入拖慢 UI 线程。 |
| **7. 代码优雅度与维护性** | **达标** | 模块职责单一：解析只管产出 IR、布局只管算纯数值坐标、形状只管生成 `el::Path` 与求交、绘制只管调 `Canvas`、Widget 只管状态/事件/缓存，任何一层都可独立测试与替换。 |

---

## 6. 性能与资源验收目标

实现完成后将在 `el_demo` 与独立性能基准程序中进行实测并记录：
- **单次编译+布局耗时**：常规 10–30 节点流程图 / 时序图 < 1 ms；100 节点复合大图 < 10 ms；
- **渲染缓存命中**：源码未变时每帧编译耗时 0 ms，静止态 0 重绘；
- **增量体积与内存**：零外部依赖，无内存泄漏，单张常规图表常驻内存数十 KB 级；
- **三后端与主题验证**：Windows Direct2D + Vulkan（及亮/暗主题切换）正常渲染无崩溃、无断言失败。
