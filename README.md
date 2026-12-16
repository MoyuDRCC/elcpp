<div align="center">

<img src="res/icons/elcpp-studio-128.png" width="88" height="88" alt="elcpp logo" />

# elcpp

**轻量、高性能的声明式跨平台 C++20 原生 UI 框架**

Direct2D · Vulkan · Cairo/Pango 三图形后端 ｜ Compose 式声明式内核 ｜ 127 个内置组件与 14 大零依赖原生引擎

**中文** | [English](README.en.md)

[![License](https://img.shields.io/badge/License-Apache%202.0-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![Platforms](https://img.shields.io/badge/Platforms-Windows%20x64%2Fx86%20%7C%20Linux%20x64%2FARM64%2FARMv7-2EA44F)](#构建与交叉编译)
[![Renderers](https://img.shields.io/badge/Backends-Direct2D%20%7C%20Vulkan%20%7C%20Cairo-4A6682)](#架构概览)
[![CMake](https://img.shields.io/badge/CMake-3.25%2B-064F8C?logo=cmake&logoColor=white)](CMakePresets.json)
[![Components](https://img.shields.io/badge/Showcase-127%20Components%20%7C%20708%20Icons-5A67D8)](#组件生态与按需裁剪)

[核心特性](#核心特性) · [界面预览](#界面预览) · [性能基准](#性能基准) · [快速上手](#快速上手) · [组件与模块](#组件生态与按需裁剪) · [架构概览](#架构概览) · [构建与交叉编译](#构建与交叉编译) · [SDK 集成](#sdk-集成) · [设计文档](#设计文档)

<br />

<img src="docs/screenshots/studio-workspace-dark.png" alt="elcpp Studio 暗色工作台" width="96%" />

*elcpp Studio 工作台（暗色主题）：自绘无边框融合窗体、10,000 行虚拟化服务表格与实时配置面板，零 Web 运行时依赖*

</div>

---

## 核心特性

- **Compose 式声明式 C++20 内核**：基于线程局部 `Composer`、稳定槽表（SlotTable）与 `UseState` / `UseMemo` / `MemoScope`，仅对脏作用域增量重组；保留节点精简至 **416 字节**，支持多脏区局部重绘、零重组动效（FLIP / Pose）、临界阻尼平滑滚轮与跨透明层毛玻璃预捕获，**静止态 0% CPU、0 帧唤醒**。
- **三图形后端与跨平台架构**：通过四个纯抽象接缝彻底隔离平台与渲染实现（核心层零平台头文件、零 `#ifdef`）：
  - **Windows（x64 / x86）**：Direct2D + DirectWrite + WIC + DirectComposition（支持硬件加速与 WIC 软件回退）+ Win32 / IMM32 / UIA 无障碍。
  - **Linux（x64 / ARM64 / ARMv7）**：Cairo + Pango + HarfBuzz + X11/MIT-SHM + Fcitx5/IBus/XIM 三级输入法 + SNI/XEmbed 系统托盘 + AT-SPI 无障碍。
  - **自研 Vulkan 后端**：零外部 Vulkan SDK 依赖，运行期按 `--backend vulkan` 动态加载驱动，内置双区 Glyph Atlas 与单 Pass 合批渲染。
- **14 大零外部依赖原生重型引擎**：无需嵌入 Electron/Chromium，开箱即用原生 C++20 实现的 **CodeEditor**（对标 CodeMirror 6，19 种语言）、**Markdown**（GFM + 流式增量）、**KaTeX 数学公式**（内嵌 20 套 TTF）、**Mermaid 图表**（12 类图种）、**18 类交互图表**（对齐 ECharts）、**NodeGraph 节点图**、**VT500 终端 + PTY**、**多语言代码格式化器**、**DockSpace 分栏停靠**、**原生 Office 三件套（`.xlsx` 电子表格 / `.docx` 文档 / `.pptx` 幻灯片）**、**PDF 阅读器** 与 **原生 WebView 宿主**（支持 DirectComposition 无 Airspace 合成、GPU 虚拟视口仿真与新标签/弹窗原生接管），全部支持 CMake 选项零开销按需裁剪。
- **四级主题定制与毫秒级换肤**：内置 **145 个语义设计 Token**，支持运行期动态注册扩展 Token、`@token` 级联引用、JSON 热重载与亮/暗主题 **0.016 ms** 瞬切；提供 `L1 Token 数据 → L2 Props 参数 → L3 Template 模板替换 → L4 组合扩展` 四级定制体系。
- **完整桌面应用与 AI Agent 能力**：支持自绘无边框窗体（保留系统阴影/吸附/缩放）、多窗口共享图形设备、系统级越界浮层（`openFlyout`）、单实例互斥锁、跨线程安全投递（`App::post` / `WindowPostToken`）、内嵌 DevTools Inspector 与本机命名管道自动化协议（`el_auto`，Release 默认零字节剔除）。

---

## 界面预览

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-workspace-light.png" alt="亮色工作台" />
      <br /><sub><b>亮色主题工作台</b> · 与顶部暗色模式仅切 Token（0.016 ms / 次）</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-overview.png" alt="124 个组件全景总览" />
      <br /><sub><b>127 个组件全景索引</b> · 基础 / 表单 / 数据 / 文档与 Office / 图表 / 导航 / 反馈 / AI Agent</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-code-editor.png" alt="原生代码编辑器" />
      <br /><sub><b>CodeEditor（el_editor）</b> · 19 种语言、Minimap、彩虹括号、折叠与双栏/三路 Diff</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-markdown.png" alt="原生 Markdown 引擎" />
      <br /><sub><b>Markdown（el_markdown）</b> · GFM、安全 HTML 子集、行内 KaTeX 与 AI 流式增量渲染</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-mermaid.png" alt="原生 Mermaid + KaTeX 联动" />
      <br /><sub><b>Mermaid（el_mermaid）</b> · 12 类图种、Sugiyama 分层布局、节点内嵌 LaTeX 公式与 SVG 导出</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-charts.png" alt="原生交互图表画廊" />
      <br /><sub><b>原生图表引擎</b> · 18 类 ECharts 风格图表（DataZoom / MarkLine / VisualMap / 平滑形变）</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-canvas.png" alt="原生复合节点图与无限画布" />
      <br /><sub><b>NodeGraph & ViewportCanvas（el_graph）</b> · 复合容器、端口路由、MiniMap 与零重组平移缩放</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-agent.png" alt="AI Agent 三栏一体化工作台" />
      <br /><sub><b>AI Agent 一体化工作台</b> · Frontmatter + Markdown + RichComposer + DockSpace + CodeEditor + PTY 终端</sub>
    </td>
  </tr>
</table>

---

## 性能基准

以下数据均在 **Windows x64 Release（MSVC + LTCG）** 环境下由仓库自带的基准与预算套件实测采集，可在本地一键复现：

### 1. 运行时内核与资源占用

| 指标项 | 实测结果 | 说明 |
| --- | --- | --- |
| 保留节点体积（`sizeof(Node)`） | **416 B** | 紧凑扁平布局，避免高频堆碎片 |
| 亮/暗主题切换（含动态扩展 Token 与 `@引用`） | **0.016 ms / 次** | 1,000 次切换总计 16.48 ms |
| 50,000 行变高虚拟列表索引构建（Fenwick Tree） | **0.126 ms** | 20 万次高度更新 + 二分查找均值 **118.5 ns / op** |
| 2,400 节点流式帧 Compose + Reconcile | **0.553 ms / 帧** | 启用 `MemoScope` 相对无缓存提速 **1.54×** |
| 10,000 Keyed SlotGroups 协调 | **0.44 ms / 帧** | $O(1)$ 哈希身份查找 |
| 10,000 行虚拟表格全选（`SelectAll`） | **1.00 ms** | $O(N)$ 批量状态提交 |
| 5,000 行虚拟树常驻保留节点数 | **49 个** | 严格视口虚拟化 |
| 静止态 CPU 占用 / 绘制次数 | **0% / 0 帧** | 无脏区事件不触发唤醒与重绘 |
| 全功能演示台 `el_demo` 运行内存（含全部 12 大引擎） | **49.7 MB** 私有字节 | 含 124 页组件示例 + 20 套 KaTeX 字体 + 706 枚矢量图标；可执行文件 Windows x64 **11.5 MB**，Linux `.deb` 包 **1.42 MB (arm64) / 2.78 MB (amd64)** |

### 2. 内置纯 C++20 引擎吞吐基准

| 引擎 | 压测场景 | 实测结果 |
| --- | --- | --- |
| `el_editor`（代码编辑器） | 100,000 行（9.52 MB UTF-8）全量加载 | **24.48 ms**（进程私有内存增量 15.95 MB） |
| `el_editor`（增量词法） | 10 万行中段编辑 + 检查点增量重扫 | **0.067 ms**（仅重扫 16 行） |
| `el_editor`（全文搜索 & Diff） | 10 万行字面量搜索 / 1 万行 Myers+行内 Diff | **8.90 ms** / **5.31 ms** |
| `el_terminal`（VT500 终端） | 10 MB 混合 ANSI + CJK 流解析吞吐 | **112.7 MB/s**（88.76 ms），单单元格 **12 B** |
| `el_graph`（节点图引擎） | 500 节点 / 700 边平移缩放 30 帧 | **2.97 ms**（~0.10 ms/帧，热路径 `compose = 0`） |
| `el_format`（代码格式化） | 6,254 行 JSON / 5k+ 行 JS / 5k+ 行 Java | **4.75 ms** / **8.15 ms** / **6.36 ms** |
| `el_spreadsheet`（电子表格） | 100,000 行指标表 10,000 次二分命中 | **0.54 ms** |

<details>
<summary>复现基准与回归测试命令</summary>

```powershell
# 构建 Windows x64 Release（同时生成演示台与全部基准测试目标）
.\build.ps1 -Preset win-x64-release

# 运行框架内核基准与 F01–F14 回归套件
.\build\win-x64\release\framework_bench.exe

# 运行预算采样（体积、工作集内存、节点数与帧统计）
.\tools\budget\run.ps1

# 运行各内置引擎专项压测与单元测试
.\build\win-x64\release\editor_test.exe
.\build\win-x64\release\terminal_test.exe
.\build\win-x64\release\graph_test.exe
.\build\win-x64\release\format_test.exe
.\build\win-x64\release\sys_test.exe
```

</details>

---

## 组件生态与按需裁剪

框架源码规模约 **559 个核心文件 / 24.1 万行 C++20**，提供 **75 个组件头模块**、**127 个演示台展示项**、**708 枚内置矢量图标**（206 枚线性 + 502 枚双色动态图标）与 **18 类原生图表**：

| 领域 | 代表组件与能力 |
| --- | --- |
| **基础与布局** | `Row` / `Column` / `Stack` / `Grid` / `Grid24` / `Scroll` / `Space` / `Splitter` / `Button` / `Link` / `Text` / `RichText` / `Icon` / `Image` / `SvgDocument` / `GifDecoder` / `Divider` |
| **表单与选择器** | `Input` / `TextArea` / `InputNumber` / `InputTag` / `InputOtp` / `Select` / `TreeSelect` / `Cascader` / `Autocomplete` / `Checkbox` / `Radio` / `Switch` / `Slider` / `Rate` / `Mention` / `DatePicker` / `TimePicker` / `ColorPicker` / `Transfer` / `Upload` / `Form` / `ShortcutRecorder` |
| **数据展示与可视化** | `Table`（万行虚拟化、行内编辑、合并单元格）/ `VirtualList`（变高 Fenwick Tree）/ `Tree` / `Pagination` / `Descriptions` / `Statistic` / `Timeline` / `Calendar` / `Carousel` / `Collapse` / `Tag` / `Badge` / `Progress` / `Avatar` / **18 类原生图表**（折线、柱状、饼图、散点、雷达、仪表盘、折柱混合、热力、漏斗、蜡烛、盒须、矩形树图、桑基、旭日、关系、树图、平行坐标、主题河流） |
| **导航与反馈** | `Tabs` / `Menu` / `MenuBar` / `Toolbar` / `Breadcrumb` / `Steps` / `Dropdown` / `ContextMenu` / `CommandPalette` / `StatusBar` / `Anchor` / `Tour` / `Dialog` / `Drawer` / `Popover` / `Tooltip` / `Popconfirm` / `Message` / `Notification` / `Skeleton` / `Loading` / `Watermark` / `FileDialog` |
| **IDE / 文档 / AI Agent** | `CodeEditor` / `CodeDiff` / `CodeMerge` / `Markdown` / `Formula`（KaTeX）/ `Mermaid` / `Terminal` / `NodeGraph` / `ViewportCanvas` / `DockSpace` / `WorkspaceDock` / `SpreadsheetView`（`.xlsx`/CSV）/ `DocumentView`（`.docx`）/ `SlideDeckView`（`.pptx`）/ `PdfViewer` / `NativeWebView` / `RichComposer` |

### CMake 可选模块按需裁剪

所有重型内置引擎均默认开启，并可通过 CMake 开关独立关闭实现**零编译、零链接体积开销**（构建期自动生成 `el/config.h` 裁剪宏）：

| CMake 选项 | 默认值 | 模块目标 | 说明 |
| --- | :---: | --- | --- |
| `EL_ENABLE_VULKAN` | `ON` | `el_gfx_vulkan` | 轻量自研 Vulkan 渲染后端（零外部 SDK 依赖） |
| `EL_ENABLE_MATH` | `ON` | `el_math` | 原生 KaTeX 数学公式引擎（含 20 套内嵌 TTF 字体） |
| `EL_ENABLE_MERMAID` | `ON` | `el_mermaid` | 原生 Mermaid 12 类图表引擎（可联动 `el_math`） |
| `EL_ENABLE_MARKDOWN` | `ON` | `el_markdown` | 原生 GFM / LaTeX / Mermaid / 流式增量 Markdown 引擎 |
| `EL_ENABLE_GRAPH` | `ON` | `el_graph` | 复合有向节点图引擎（驱动 `NodeGraph` / `MiniMap`） |
| `EL_ENABLE_EDITOR` | `ON` | `el_editor` | 原生 CodeEditor 引擎（19 种内置语言 + Diff/Merge） |
| `EL_ENABLE_FORMAT` | `ON` | `el_format` | 多语言代码格式化引擎（JSON/XML/SQL/CSS/HTML/Vue/JS/TS/Java） |
| `EL_ENABLE_TERMINAL` | `ON` | `el_terminal` | VT500/SGR 终端引擎 + 跨平台 PTY |
| `EL_ENABLE_DOCK` | `ON` | `el_dock` | 递归分栏与浮窗停靠布局引擎 |
| `EL_ENABLE_SPREADSHEET` | `ON` | `el_spreadsheet` | 虚拟二维电子表格与原生 OOXML `.xlsx` / CSV / TSV 引擎 |
| `EL_ENABLE_DOCX` | `ON` | `el_docx` | 原生 Word（`.docx`）文档解析、OMML 公式转写与 `DocumentView` |
| `EL_ENABLE_PPTX` | `ON` | `el_pptx` | 原生 PowerPoint（`.pptx`）解析、矢量版面与 `SlideDeckView` |
| `EL_ENABLE_PDF` | `ON` | `el_pdf` | PDF 阅读引擎（动态加载 PDFium + Windows.Data.Pdf + 矢量回退） |
| `EL_ENABLE_WEBVIEW` | `ON` | `el_webview` | WebView2 / WebKitGTK 宿主（DComp 无 Airspace 合成、GPU 虚拟视口仿真与新窗口原生接管） |
| `EL_ENABLE_SYS` | `ON` | `el_sys` | 异步目录监控 / 子进程管道 / 本机 IPC / 线程池 |
| `EL_ENABLE_INSPECTOR` | `OFF` | `el_devtools` | 内嵌 DevTools Inspector（`F12` 唤出，Release 零字节剔除） |
| `EL_ENABLE_AUTOMATION` | `OFF` | `el_automation` | 本机 LocalPipe 自动化服务端 + `el_auto` CLI（Release 零字节剔除） |

---

## 快速上手

### 1. 最小声明式应用

应用只需包含统一入口头文件 `#include "el/ui.h"`：

```cpp
#include "el/ui.h"
using namespace el;
using namespace el::ui;

int main() {
    WindowConfig window;
    window.title = L"Hello elcpp";
    window.size = { 640.f, 420.f };

    return RunApp(window, [] {
        auto name = UseState<std::wstring>(L"");
        Column(Mod().padding(24.f).gapSize(12.f).background(Tok::color(Tk::kColorBgPage)), [&] {
            Text(L"你好，elcpp");
            Input({ .value = name.get(),
                    .placeholder = L"输入点什么...",
                    .onChange = [name](std::wstring v) { name.set(std::move(v)); } },
                  Mod().growWeight(1.f));
            Row(Mod().gapSize(8.f), [&] {
                Button({ .label = L"确定", .type = ButtonType::Primary, .onClick = [] {} });
                Button({ .label = L"取消" });
            });
        });
    });
}
```

> **编码约定**：组件函数返回 `void`，通过线程局部 `Composer` 隐式发射；子插槽统一传 lambda；事件回调与延后执行的 lambda **必须按值捕获状态句柄**（详见 [01-运行时内核](docs/design/01-运行时内核.md)）。

### 2. 多窗口与系统托盘

使用 `App` 可在单进程内创建多个独立窗口，共享图形设备、主题与剪贴板，状态与焦点链各自独立：

```cpp
App app({ .dark = true });
app.openWindow({ .title = L"主窗口", .size = { 960.f, 640.f } }, [] { /* 根闭包 A */ });
app.openWindow({ .title = L"设置", .size = { 480.f, 360.f } }, [] { /* 根闭包 B */ });
app.createTray({ .tooltip = L"我的应用", .menu = { { .label = L"显示主窗口", .command = 1 } } });
return app.run();
```

<details>
<summary><b>3. 无边框窗口（自绘融合标题栏）示例</b></summary>

将 `WindowConfig::customChrome = true` 即可关闭系统标题栏绘制，保留原生阴影、贴边吸附与四周 `resizeBorder`（默认 6 DIP）缩放命中：

```cpp
WindowConfig window;
window.customChrome = true;
RunApp(window, [] {
    Column({}, [] {
        Row(Mod().fixedHeight(40.f).background(Tok::color(Tk::kColorBgCard)), [] {
            Box(Mod().growWeight(1.f).alignItems(Align::Center).padding(0.f, 12.f),
                [](Event& e) {
                    if (e.type == EventType::PointerDown && e.button == 0) {
                        windowBeginDrag();
                        e.stop();
                        return true;
                    }
                    return false;
                },
                [] { Text(L"我的无边框应用"); });
            Button({ .label = L"—", .type = ButtonType::Text, .onClick = [] { windowMinimize(); } });
            Button({ .label = L"□", .type = ButtonType::Text, .onClick = [] { windowToggleMaximize(); } });
            Button({ .label = L"✕", .type = ButtonType::Text, .onClick = [] { windowClose(); } });
        });
        // 主内容区...
    });
});
```

</details>

---

## 架构概览

```mermaid
flowchart TD
    App["上层应用 / elcpp Studio"] --> Widgets["组件层 (src/widgets · 75 个模块)"]
    App --> Engines["纯 C++20 内置引擎<br/>el_editor · el_markdown · el_math · el_mermaid · el_graph<br/>el_terminal · el_format · el_dock · el_spreadsheet · el_docx · el_pptx · el_pdf"]
    Widgets --> Core["运行时内核 (src/core + src/support)<br/>Composer · SlotTable · State · Layout · Input · Focus · Animation · Theme"]
    Engines --> Core
    Core --> GfxIf["图形接口接缝 (include/el/gfx)<br/>Canvas · TextShaper · Renderer · Path"]
    Core --> PlatIf["平台接口接缝 (include/el/plat)<br/>Platform · Window · Tray · IME · A11y"]
    GfxIf --> D2D["Windows: Direct2D + DirectWrite + WIC"]
    GfxIf --> VK["跨平台: 自研 Vulkan 后端"]
    GfxIf --> Cairo["Linux: Cairo + Pango + HarfBuzz"]
    PlatIf --> Win32["Windows: Win32 + IMM32 + UIA"]
    PlatIf --> Linux["Linux: X11/SHM + Fcitx5/IBus/XIM + SNI/XEmbed"]
```

### 目录结构

```text
include/el/            公开头文件（按域组织：core / gfx / plat / widgets / 14 大引擎接口）
src/core/              运行时内核、布局、输入、主题、动画、帧流水线（零平台头与 #ifdef）
src/support/           JSON 解析、UTF-8/16/32 编解码、文件系统与轻量 OS 原语
src/gfx/               图形共享层（9-slice 柔化阴影、SVG、GIF、708 枚矢量图标）与三图形后端（d2d / cairo / vulkan）
src/plat/              平台实现层（win / linux）
src/widgets/           UI 组件实现
src/{math,mermaid,markdown,graph,terminal,editor,format,dock,ooxml,spreadsheet,docx,pptx,pdf,sys,devtools}/
                       可独立裁剪的纯 C++20 引擎库
src/app/               App / RunApp 装配与跨平台主题热重载
demos/demo/            统一演示台 elcpp Studio（组件规范 / 万行工作台 / L01–L17 布局基准）
themes/                主题 JSON（base.json 亮色基底 / dark.json 暗色差异 / override.sample.json）
cmake/                 SDK 导出配置、静态库合并脚本与 Linux 交叉工具链
tools/                 基准测试、预算校验、Token/图标/公式表生成器、Linux 打包脚本与 el_auto CLI
docs/                  公开设计文档（design/）、展示截图（screenshots/）与示例图片（images/）
```

---

## 构建与交叉编译

### 环境要求

- **通用工具**：CMake 3.25+、Ninja
- **Windows**：Visual Studio 2022+（MSVC C++20 工具集 + Windows SDK）与 PowerShell 7（`pwsh`）
- **Linux（Debian / Ubuntu）**：GCC 11+ 或 Clang + `pkg-config` 与以下开发包：
  ```bash
  sudo apt install -y ninja-build pkg-config \
    libcairo2-dev libpango1.0-dev libfontconfig1-dev libharfbuzz-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxkbcommon-dev libdbus-1-dev
  ```

### 一键构建预设

Windows 下可直接运行 `build.bat` 打开交互式菜单，或使用 `build.ps1` / `cmake --preset` 指定预设（中间产物在 `build/<平台-架构>/<配置>/`，交付物在 `dist/<平台-架构>/{demo,sdk}/`）：

```powershell
# Windows 演示台 / SDK
.\build.ps1 -Preset win-x64-release
.\build.ps1 -Preset win-x64-release,win-x64-sdk
.\build.ps1 -Preset win-x64-release -Fresh            # 清空构建目录后全量重编

# Windows 宿主交叉编译 Linux（需设置 EL_CROSS_ROOT 指向交叉工具链与 sysroot 根目录）
$env:EL_CROSS_ROOT = "<交叉工具链根目录>"
.\build.ps1 -Preset cross-linux-x64-release
.\build.ps1 -Preset cross-linux-arm64-release
```

```bash
# Linux 本机编译
cmake --preset linux-x64-release
cmake --build --preset linux-x64-release
./build/linux-x64/release/el_demo
```

| 目标平台 | 演示台预设 | 静态 SDK 预设 |
| --- | --- | --- |
| Windows x64 | `win-x64-release`（`-mt` / `-debug`） | `win-x64-sdk`（`-mt` / `-debug`） |
| Windows x86 | `win-x86-release`（`-mt` / `-debug`） | `win-x86-sdk`（`-mt` / `-debug`） |
| Linux x64（Windows 交叉） | `cross-linux-x64-release` | `cross-linux-x64-sdk` |
| Linux ARM64（Windows 交叉） | `cross-linux-arm64-release` | `cross-linux-arm64-sdk` |
| Linux ARMv7（Windows 交叉） | `cross-linux-armv7-release` | `cross-linux-armv7-sdk` |
| Linux 本机编译 | `linux-{x64,arm64,armv7}-release` | `linux-{x64,arm64,armv7}-sdk` |

> **交叉编译路径配置**：所有交叉工具链文件（`cmake/toolchains/*.cmake`）均不硬编码本机路径。Windows 交叉构建通过环境变量或 CMake 参数 `EL_CROSS_ROOT` 指定工具链与 sysroot 根目录（也支持单独设置 `EL_X64_SYSROOT` / `EL_ARM64_SYSROOT` / `EL_ARMV7_SYSROOT` / `EL_NINJA`）；Linux 宿主机按 multiarch 或 `EL_ARM64_SYSROOT` 构建，详见 [09-工程结构与构建](docs/design/09-工程结构与构建.md)。

### 运行演示台与诊断开关

```bash
# Windows: dist\win-x64\demo\el_demo.exe   Linux: dist/linux-x64/demo/el_demo
el_demo                              # 启动 elcpp Studio（默认暗色模式）
el_demo --light                      # 亮色模式启动（运行期可随时切换）
el_demo --mode workspace             # 直接进入万行分页服务工作台
el_demo --mode bench                 # 进入 L01–L17 布局基准视图（←/→ 与 1-9/0 翻页）
el_demo --section markdown           # 直接跳转到指定组件演示页
el_demo --backend vulkan             # 使用自研 Vulkan 渲染后端（d2d / vulkan / cairo / d2d-soft）
el_demo --fps 0 --no-stats           # 跟随屏幕刷新率并隐藏底部帧统计浮层
el_demo --screenshot out.png         # 自动导出当前视口高分辨率 PNG 并退出
```

> 主窗口按 `F9` 可体验独立子窗口与模态窗口联动；关闭主窗口默认最小化至系统托盘。

<details>
<summary><b>诊断环境变量、Linux 安装包与托盘后端说明</b></summary>

#### 诊断环境变量

- `EL_DUMP_TREE=1`：首帧后将保留节点树输出到 `el_tree_<id>.txt`
- `EL_TRACE_COMPOSE=1`：跟踪组件发射与重组树
- `EL_TRACE_FRAMES=1`：逐帧打印 tick 耗时与累计绘制次数（验证“静止态 0 出帧”）
- `EL_CRASH_TRACE=1`：崩溃时打印调用栈（Windows 走 DbgHelp，Linux 走 `backtrace_symbols_fd`）
- `EL_DPI=<值>` / `EL_DISABLE_SHM=1`（Linux）：覆盖 DPI 缩放 / 强制禁用 MIT-SHM 走 `XPutImage` 回退
- `EL_TRAY_BACKEND=sni|xembed` / `EL_TRACE_TRAY=1`（Linux）：指定或诊断托盘后端

#### Linux `.deb` / `.tar.gz` 打包与图标生成

```powershell
# 基于已构建的 Linux 演示台生成 .deb 安装包与免安装 .tar.gz（输出至 dist\<tag>\package\）
.\tools\package\build-deb.ps1 -Tag linux-x64
.\tools\package\build-deb.ps1 -Tag linux-arm64

# 重新生成 SVG / 16–1024 PNG / 多尺寸 ICO 图标至 res\icons\
python tools\icons\make_icons.py
```

#### 系统托盘后端策略

| 平台 / 桌面宿主 | 托盘后端 | 特性 |
| --- | --- | --- |
| Windows | Win32 `Shell_NotifyIcon` | 监听 `TaskbarCreated`，`explorer.exe` 重启后自动重挂；支持 `.ico` 与 WIC 解码 `.png` |
| Linux（存在 `StatusNotifierWatcher`） | SNI + `dbusmenu` | 面板原生渲染，监听 `NameOwnerChanged` 自动重注册 |
| Linux（传统 `_NET_SYSTEM_TRAY`） | XEmbed 自绘 | 框架自绘明暗自适应菜单（Cairo + Pango），监听 `MANAGER` 广播自动重嵌入 |

</details>

---

## SDK 集成

elcpp 支持 **预编译单库静态 SDK** 与 **CMake 源码子目录嵌入** 两种接入方式：

### 方式 A：消费静态二进制 SDK（推荐）

先导出对应平台架构的独立 SDK（产物含 `include/`、`lib/elcpp.lib` 或 `libelcpp.a`、`lib/cmake/elcpp/` 与 `themes/`）：

```powershell
# 导出 Windows x64 Release SDK（支持 -Config release / release-mt / debug / debug-and-release）
.\export-sdk.ps1 -Arch x64 -Config release -OutDir .\out\elcpp-sdk
```

业务工程的 `CMakeLists.txt` 只需两行即可接入（自动传递 C++20、UTF-8 与平台系统库依赖）：

```cmake
find_package(elcpp REQUIRED)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE elcpp::elcpp)
```

### 方式 B：作为 CMake 子目录源码嵌入

```cmake
set(EL_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
# 可按需关闭不需要的内置重型引擎以压缩编译时间与二进制体积
# set(EL_ENABLE_PDF OFF CACHE BOOL "" FORCE)
# set(EL_ENABLE_WEBVIEW OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/elcpp)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE el_app)
```

---

## 设计文档

设计与验收标准的唯一权威来源位于 [`docs/design/`](docs/design/)（完整导读见 [`docs/README.md`](docs/README.md)）：

| 模块 | 文档 |
| --- | --- |
| 总览与核心架构 | [00-总览与模块地图](docs/design/00-总览与模块地图.md) · [01-运行时内核](docs/design/01-运行时内核.md) · [02-布局系统](docs/design/02-布局系统.md) · [12-槽表身份规则](docs/design/12-槽表身份规则.md) |
| 图形、文本与平台 | [03-绘制与后端](docs/design/03-绘制与后端.md) · [04-文本与输入法](docs/design/04-文本与输入法.md) · [06-窗口与平台层](docs/design/06-窗口与平台层.md) · [13-IME交互时序](docs/design/13-IME交互时序.md) · [20-多窗口与托盘](docs/design/20-多窗口与托盘.md) |
| 主题与组件规范 | [07-主题与样式](docs/design/07-主题与样式.md) · [08-组件规范](docs/design/08-组件规范.md) · [16-主题完整token表](docs/design/16-主题完整token表.md) · [17-组件详规](docs/design/17-组件详规.md) · [21-新增组件详规](docs/design/21-新增组件详规.md) |
| 内置重型引擎设计 | [22-Mermaid图表](docs/design/22-Mermaid图表组件设计.md) · [23-Markdown组件](docs/design/23-Markdown组件设计.md) · [24-Terminal终端](docs/design/24-Terminal终端组件设计.md) · [25-CodeEditor编辑器](docs/design/25-CodeEditor代码编辑器设计.md) · [26-桌面应用与可视化编辑](docs/design/26-桌面应用与可视化编辑能力演进设计.md) |
| 工程与质量保障 | [09-工程结构与构建](docs/design/09-工程结构与构建.md) · [10-诊断与演进](docs/design/10-诊断与演进.md) · [11-布局边界判定表](docs/design/11-布局边界判定表.md) · [15-预算验证方案](docs/design/15-预算验证方案.md) · [19-无障碍与语义树](docs/design/19-无障碍与语义树.md) |

---

## 开源协议

本项目基于 [Apache License 2.0](LICENSE) 协议开源。

仓库内第三方组件遵循其各自原有许可协议（如 `src/third_party/stb/stb_image.h` 采用 MIT / Public Domain，内置 KaTeX 字体与度量表源自 KaTeX 项目并遵循其原有开源许可）。
