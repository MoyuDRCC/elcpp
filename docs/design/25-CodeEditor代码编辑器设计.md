# 25 CodeEditor 代码编辑器引擎与组件设计（`el_editor` + `CodeEditor`）

> 唯一设计来源（对齐 `el_math` / `el_mermaid` / `el_markdown` / `el_terminal` 工程规范）：纯 C++20、`-fno-rtti`（D8）、引擎层严格零平台头（R2）、零外部运行时依赖、D2D / Cairo / Vulkan 三后端一致、亮/暗主题零重编瞬切、高频编辑零重组、静止态 0 出帧；完整复刻 CodeMirror 6 核心数据结构与编辑能力，舍弃浏览器 DOM/`contenteditable` 适配层，原生融入 `elcpp`。

---

## 1. 设计目标与功能范围

- **不可变文本绳索 `Text`**：32 叉 B-Tree 行绳索（内部统一 UTF-8），$O(\log N)$ 按行/按字节偏移定位、结构共享、十万行零卡顿。
- **变更集 `ChangeDesc` / `ChangeSet`**：紧凑整数对数组 `(oldLen, newLen|-1)`，支持 `apply` / `invert` / `compose` / `mapPos(pos, assoc, MapMode)` / `iterChangedRanges`。
- **多光标选区 `EditorSelection`**：有序去重/合并、`goalColumn` 上下移动列记忆、`assoc` 软换行边界贴合、`Ctrl+Click` / `Ctrl+D` / `Alt+Drag` 列块选区。
- **分块区间树 `RangeSet` 与 `Decoration`**：250 项分块 B-Tree + `maxPoint` 剪枝、随 `ChangeDesc` 增量映射；统一承载高亮 Mark、整行背景 Line、折叠 Replace、行内 Widget。
- **事务与历史 `Transaction` + `HistoryState`**：基于 `ChangeSet::invert()` 的 500ms 时间窗口分组撤销/重做、选区回退与历史字节/深度护栏。
- **流式增量语言引擎 `StreamLanguage`**：有状态行扫描 + 每 64 行词法状态检查点缓存（编辑后仅重扫脏行直至状态收敛），内置 15+ 主流语言并支持自定义语言注册。
- **语言交互能力**：括号匹配（跳过注释与字符串）、自动闭合括号/引号、花括号与缩进代码折叠、智能自动缩进、行注释切换（`Ctrl+/`）。
- **查找替换与选中词高亮**：字面量快路径 + 异常保护安全正则（单行长度与结果数护栏）、全部替换单事务可撤销、选中词自动高亮。
- **模糊自动补全**：复刻 CodeMirror 6 `FuzzyMatcher` 打分算法，支持语言关键字 + 文档标识符 + 自定义 `CompletionProvider` 回调。
- **诊断（Lint）**：Error / Warning / Info / Hint 四级波浪下划线、Gutter 圆点与悬停诊断提示气泡。
- **视口高度树 `HeightMap`**：支持代码折叠隐藏行与软换行（Word Wrap）的 $O(\log N)$ 双向映射。
- **原生组件 `ui::CodeEditor`**：零重组自绘、`TextShaper::createLayout()` 可视行本地缓存（0 污染全局 4096 LRU）、基准布局锚定多色绘制（0 漂移）、完整自定义 `RangeSet` 装饰渲染（`Line`/`Mark`/`Widget` 行内提示胶囊）、右侧 **Minimap 矢量缩略图**（0 `TextShaper` 开销、滑块拖拽、诊断与搜索标尺点）、`Ctrl+滚轮` 字号缩放、滚动条轨道跳转、完整 IME 组合串与候选窗跟随、`EmitOverlay` 浮层（查找替换条、跳转行、补全弹窗、诊断悬浮提示）。
- **只读双栏 / 统一 Diff 视图（`el::editor::computeDiff` + `ui::CodeDiffView`）**：纯 C++20 Myers 行级 + 行内字符级差异引擎，支持双栏并排与统一单栏切换、左右同步语法高亮、行内精准变更底色与点击展开未变更上下文。

---

## 2. 目录结构与依赖边界（R1–R5 / D8）

- `include/el/editor/{text,change,selection,decoration,language,document}.h`：纯 C++20 引擎公开头（零平台头、零 UI 依赖）。
- `src/editor/`：静态库 `el_editor`（`option EL_ENABLE_EDITOR ON`），仅依赖 `el_iface` 与 `el_support`。
- `include/el/widgets/code_editor.h` + `src/widgets/code_editor*.cpp`：组件实现，归属 `el_widgets`（`EL_HAS_EDITOR=1`）。
- `tools/editor_bench/editor_test.cpp`：无头单元测试与 100,000 行性能/内存压测。
- `demos/demo/content/sections_code_editor.cpp`：交互演示页（`--section codeeditor`）。

---

## 3. 性能与资源验收预算

| 验收项 | 目标预算 |
|---|---|
| 100,000 行（~5 MB）加载 | ≤ 60 ms，进程增量内存 ≤ 25 MB |
| 100,000 行中段单次按键插入 + 增量高亮 | ≤ 0.5 ms |
| 10,000 次随机编辑 + 全量撤销回滚 | 100% 字节一致，耗时 ≤ 80 ms |
| 100,000 行全量字面量搜索 | ≤ 15 ms |
| 静止态（失焦或 `cursorBlink=false`） | 0 出帧、0% CPU |
| 高频键入 / 滚动 | `compose = 0`（零重组）、全局 Layout LRU 0 污染 |
| 架构与编译审计 | MSVC `/W4` 0 警告、0 平台头、0 RTTI、SDK 单库合并通过 |
