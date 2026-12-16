<div align="center">

<img src="res/icons/elcpp-studio-128.png" width="88" height="88" alt="elcpp logo" />

# elcpp

**A lightweight, high-performance declarative cross-platform C++20 native UI framework**

Direct2D · Vulkan · Cairo/Pango Renderers ｜ Compose-style Declarative Core ｜ 127 Built-in Components & 14 Zero-Dependency Native Engines

[中文](README.md) | **English**

[![License](https://img.shields.io/badge/License-Apache%202.0-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![Platforms](https://img.shields.io/badge/Platforms-Windows%20x64%2Fx86%20%7C%20Linux%20x64%2FARM64%2FARMv7-2EA44F)](#building--cross-compiling)
[![Renderers](https://img.shields.io/badge/Backends-Direct2D%20%7C%20Vulkan%20%7C%20Cairo-4A6682)](#architecture)
[![CMake](https://img.shields.io/badge/CMake-3.25%2B-064F8C?logo=cmake&logoColor=white)](CMakePresets.json)
[![Components](https://img.shields.io/badge/Showcase-127%20Components%20%7C%20708%20Icons-5A67D8)](#components--modular-trimming)

[Highlights](#highlights) · [Screenshots](#screenshots) · [Benchmarks](#benchmarks) · [Quick Start](#quick-start) · [Components & Modules](#components--modular-trimming) · [Architecture](#architecture) · [Building](#building--cross-compiling) · [SDK Integration](#sdk-integration) · [Docs](#documentation)

<br />

<img src="docs/screenshots/studio-workspace-dark.png" alt="elcpp Studio Dark Workbench" width="96%" />

*elcpp Studio Workbench (Dark Theme): Borderless custom chrome, 10,000-row virtualized service table, and live inspector panel — zero Web runtime*

</div>

---

## Highlights

- **Compose-Style Declarative C++20 Core**: Built around a thread-local `Composer`, stable `SlotTable`, `UseState` / `UseMemo` / `MemoScope`, and dirty-scope incremental recomposition. Retained nodes are compact (**416 bytes**), supporting multi-dirty-rect partial repaint, zero-recompose animations (FLIP / Pose), critically damped smooth scrolling, and cross-layer frosted backdrop blur, achieving **0% CPU usage and 0 frames rendered when idle**.
- **Three Rendering Backends & Clean Cross-Platform Seams**: Four pure abstract seams keep the core runtime completely free of platform headers and `#ifdef` blocks:
  - **Windows (x64 / x86)**: Direct2D + DirectWrite + WIC + DirectComposition (hardware accelerated with automatic WIC software fallback) + Win32 / IMM32 / UIA accessibility.
  - **Linux (x64 / ARM64 / ARMv7)**: Cairo + Pango + HarfBuzz + X11/MIT-SHM + Fcitx5/IBus/XIM three-tier IME + SNI/XEmbed system tray + AT-SPI2 accessibility.
  - **Custom Vulkan Backend**: Zero external Vulkan SDK dependency; dynamically loads the driver at runtime (`--backend vulkan`) with a dual-zone Glyph Atlas and single-pass batched rendering.
- **14 Zero-Dependency Native C++20 Engines**: Ship rich desktop, IDE, Office, and AI Agent interfaces without Electron or Chromium — including **CodeEditor** (CodeMirror 6 architecture, 19 languages), **Markdown** (GFM + streaming incremental render), **KaTeX Math** (20 embedded TTF fonts), **Mermaid Diagrams** (12 diagram types), **18 Interactive Charts** (ECharts-aligned), **NodeGraph**, **VT500 Terminal + PTY**, **Multi-Language Formatter**, **DockSpace**, **Native Office Suite (`.xlsx` Spreadsheet / `.docx` Word / `.pptx` PowerPoint)**, **PDF Viewer**, and **Native WebView Host** (DirectComposition airspace-free compositing, GPU virtual viewport stage emulation, and native new-window deferral takeover). Every engine can be individually stripped at compile time via CMake options.
- **Four-Tier Theming & Sub-Millisecond Theme Switching**: **145 built-in semantic design tokens**, runtime dynamic token registration, `@token` cascading references, JSON hot-reload, and **0.016 ms** dark/light mode switching across four customization tiers (`L1 Tokens → L2 Props → L3 Paint Templates → L4 Composition`).
- **Production Desktop & AI Agent Primitives**: Borderless custom-chrome windows (preserving native shadow, Aero snap, and resize borders), multi-window shared GPU devices, screen-escaping flyouts (`openFlyout`), single-instance locking, thread-safe cross-thread posting (`App::post` / `WindowPostToken`), embedded DevTools Inspector, and local NamedPipe/UnixSocket automation (`el_auto`, zero-byte stripped in Release).

---

## Screenshots

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-workspace-light.png" alt="Light Theme Workbench" />
      <br /><sub><b>Light Theme Workbench</b> · Identical UI switched purely via tokens (0.016 ms / switch)</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-overview.png" alt="124 Components Overview" />
      <br /><sub><b>127-Component Catalog</b> · Basic / Form / Data / Docs & Office / Charts / Navigation / Feedback / AI Agent</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-code-editor.png" alt="Native CodeEditor" />
      <br /><sub><b>CodeEditor (el_editor)</b> · 19 languages, Minimap, rainbow brackets, folding & side-by-side/3-way Diff</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-markdown.png" alt="Native Markdown Engine" />
      <br /><sub><b>Markdown (el_markdown)</b> · GFM, safe HTML subset, inline KaTeX & AI streaming incremental render</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-mermaid.png" alt="Native Mermaid + KaTeX" />
      <br /><sub><b>Mermaid (el_mermaid)</b> · 12 diagram types, Sugiyama layered layout, embedded LaTeX formulas & SVG export</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-charts.png" alt="Native Interactive Charts" />
      <br /><sub><b>Native Charts</b> · 18 ECharts-aligned chart types (DataZoom / MarkLine / VisualMap / smooth morphing)</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-canvas.png" alt="Native NodeGraph & Infinite Canvas" />
      <br /><sub><b>NodeGraph & ViewportCanvas (el_graph)</b> · Compound groups, port routing, MiniMap & zero-recompose pan/zoom</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/studio-agent.png" alt="AI Agent Workbench" />
      <br /><sub><b>AI Agent Workbench</b> · Frontmatter + Markdown + RichComposer + DockSpace + CodeEditor + PTY Terminal</sub>
    </td>
  </tr>
</table>

---

## Benchmarks

All numbers below are measured on **Windows x64 Release (MSVC + LTCG)** using the repository's built-in benchmark and budget verification tools:

### 1. Core Runtime & Memory Footprint

| Metric | Measured | Notes |
| --- | --- | --- |
| Retained node size (`sizeof(Node)`) | **416 B** | Compact flat layout minimizing heap fragmentation |
| Dark/Light theme switch (with dynamic tokens & `@ref`) | **0.016 ms / switch** | 16.48 ms across 1,000 switches |
| 50,000-row variable-height index build (Fenwick Tree) | **0.126 ms** | 200k updates + binary lookups avg **118.5 ns / op** |
| 2,400-node streaming Compose + Reconcile | **0.553 ms / frame** | **1.54× speedup** with `MemoScope` |
| 10,000 keyed `SlotGroups` reconciliation | **0.44 ms / frame** | $O(1)$ hash identity lookup |
| 10,000-row virtual table `SelectAll` | **1.00 ms** | $O(N)$ batch state commit |
| Retained nodes for a 5,000-row virtual `Tree` | **49 nodes** | Strict viewport virtualization |
| Idle CPU / Frame wakeups | **0% / 0 frames** | Zero wakeups when no dirty region exists |
| Full `el_demo` private memory (all 12 engines loaded) | **49.7 MB** | Includes 124 showcase pages, 20 KaTeX TTFs & 706 vector icons; Windows x64 exe **11.5 MB**, Linux `.deb` **1.42 MB (arm64) / 2.78 MB (amd64)** |

### 2. Native C++20 Engine Throughput

| Engine | Benchmark Scenario | Measured |
| --- | --- | --- |
| `el_editor` (CodeEditor) | Load 100,000 lines (9.52 MB UTF-8) | **24.48 ms** (15.95 MB process private delta) |
| `el_editor` (Incremental Lexer) | Mid-file edit + checkpoint re-lex in 100k lines | **0.067 ms** (only 16 lines rescanned) |
| `el_editor` (Search & Diff) | 100k-line literal search / 10k-line Myers + inline diff | **8.90 ms** / **5.31 ms** |
| `el_terminal` (VT500) | 10 MB mixed ANSI + CJK stream parsing | **112.7 MB/s** (88.76 ms), **12 B** per cell |
| `el_graph` (NodeGraph) | 500-node / 700-edge pan & zoom × 30 frames | **2.97 ms** (~0.10 ms/frame, `compose = 0`) |
| `el_format` (Formatter) | 6,254-line JSON / 5k+ JS / 5k+ Java | **4.75 ms** / **8.15 ms** / **6.36 ms** |
| `el_spreadsheet` (Workbook) | 100,000-row sheet × 10,000 binary hit queries | **0.54 ms** |

<details>
<summary>Reproduce Benchmarks Locally</summary>

```powershell
# Build Windows x64 Release (builds el_demo and all benchmark executables)
.\build.ps1 -Preset win-x64-release

# Core runtime benchmarks & F01–F14 regression suite
.\build\win-x64\release\framework_bench.exe

# Binary size, working set, and frame metrics budget check
.\tools\budget\run.ps1

# Dedicated engine benchmarks & verification suites
.\build\win-x64\release\editor_test.exe
.\build\win-x64\release\terminal_test.exe
.\build\win-x64\release\graph_test.exe
.\build\win-x64\release\format_test.exe
.\build\win-x64\release\sys_test.exe
```

</details>

---

## Components & Modular Trimming

The framework spans **559 core source/header files (~241K LOC of C++20)**, delivering **75 widget modules**, **127 interactive showcase pages**, **708 built-in vector icons** (206 outline + 502 animated duotone icons), and **18 native chart types**:

| Domain | Representative Widgets & Capabilities |
| --- | --- |
| **Basic & Layout** | `Row`, `Column`, `Stack`, `Grid`, `Grid24`, `Scroll`, `Space`, `Splitter`, `Button`, `Link`, `Text`, `RichText`, `Icon`, `Image`, `SvgDocument`, `GifDecoder`, `Divider` |
| **Form & Pickers** | `Input`, `TextArea`, `InputNumber`, `InputTag`, `InputOtp`, `Select`, `TreeSelect`, `Cascader`, `Autocomplete`, `Checkbox`, `Radio`, `Switch`, `Slider`, `Rate`, `Mention`, `DatePicker`, `TimePicker`, `ColorPicker`, `Transfer`, `Upload`, `Form`, `ShortcutRecorder` |
| **Data & Visualization** | `Table` (10k+ virtualization, inline editing, merged cells), `VirtualList` (Fenwick Tree), `Tree`, `Pagination`, `Descriptions`, `Statistic`, `Timeline`, `Calendar`, `Carousel`, `Collapse`, `Tag`, `Badge`, `Progress`, `Avatar`, **18 Native Charts** (Line, Bar, Pie, Scatter, Radar, Gauge, Combo, Heatmap, Funnel, Candlestick, Boxplot, Treemap, Sankey, Sunburst, Graph, Tree, Parallel, ThemeRiver) |
| **Navigation & Feedback** | `Tabs`, `Menu`, `MenuBar`, `Toolbar`, `Breadcrumb`, `Steps`, `Dropdown`, `ContextMenu`, `CommandPalette`, `StatusBar`, `Anchor`, `Tour`, `Dialog`, `Drawer`, `Popover`, `Tooltip`, `Popconfirm`, `Message`, `Notification`, `Skeleton`, `Loading`, `Watermark`, `FileDialog` |
| **IDE / Docs / AI Agent** | `CodeEditor`, `CodeDiff`, `CodeMerge`, `Markdown`, `Formula` (KaTeX), `Mermaid`, `Terminal`, `NodeGraph`, `ViewportCanvas`, `DockSpace`, `WorkspaceDock`, `SpreadsheetView` (`.xlsx`/CSV), `DocumentView` (`.docx`), `SlideDeckView` (`.pptx`), `PdfViewer`, `NativeWebView`, `RichComposer` |

### CMake Feature Flags (Zero-Overhead Trimming)

Heavy engines are enabled by default and can be individually disabled at configure time (automatically emitting `el/config.h` feature macros):

| CMake Option | Default | Target | Description |
| --- | :---: | --- | --- |
| `EL_ENABLE_VULKAN` | `ON` | `el_gfx_vulkan` | Custom Vulkan renderer (zero external Vulkan SDK dependency) |
| `EL_ENABLE_MATH` | `ON` | `el_math` | Native KaTeX math layout engine (embeds 20 TTF fonts) |
| `EL_ENABLE_MERMAID` | `ON` | `el_mermaid` | Native Mermaid 12-diagram engine (links with `el_math`) |
| `EL_ENABLE_MARKDOWN` | `ON` | `el_markdown` | Native GFM / LaTeX / Mermaid / streaming Markdown engine |
| `EL_ENABLE_GRAPH` | `ON` | `el_graph` | Directed compound node-graph engine (`NodeGraph` / `MiniMap`) |
| `EL_ENABLE_EDITOR` | `ON` | `el_editor` | Native CodeEditor (19 built-in languages + Diff/Merge) |
| `EL_ENABLE_FORMAT` | `ON` | `el_format` | Multi-language code formatter (JSON/XML/SQL/CSS/HTML/Vue/JS/TS/Java) |
| `EL_ENABLE_TERMINAL` | `ON` | `el_terminal` | VT500/SGR terminal engine + cross-platform PTY |
| `EL_ENABLE_DOCK` | `ON` | `el_dock` | Recursive split & floating docking layout engine |
| `EL_ENABLE_SPREADSHEET` | `ON` | `el_spreadsheet` | Virtual 2D spreadsheet & native OOXML `.xlsx` / CSV / TSV engine |
| `EL_ENABLE_DOCX` | `ON` | `el_docx` | Native Word (`.docx`) parser, OMML math conversion & `DocumentView` |
| `EL_ENABLE_PPTX` | `ON` | `el_pptx` | Native PowerPoint (`.pptx`) parser, vector layout & `SlideDeckView` |
| `EL_ENABLE_PDF` | `ON` | `el_pdf` | PDF reader (dynamic PDFium + `Windows.Data.Pdf` + vector fallback) |
| `EL_ENABLE_WEBVIEW` | `ON` | `el_webview` | WebView2 / WebKitGTK host (DComp airspace-free compositing, GPU virtual viewport & native new-window takeover) |
| `EL_ENABLE_SYS` | `ON` | `el_sys` | Async file watcher, subprocess pipes, local IPC & thread pool |
| `EL_ENABLE_INSPECTOR` | `OFF` | `el_devtools` | Embedded DevTools Inspector (`F12`, zero-byte stripped in Release) |
| `EL_ENABLE_AUTOMATION` | `OFF` | `el_automation` | LocalPipe automation server + `el_auto` CLI (zero-byte stripped in Release) |

---

## Quick Start

### 1. Minimal Declarative App

Include the single umbrella header `#include "el/ui.h"`:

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
            Text(L"Hello, elcpp");
            Input({ .value = name.get(),
                    .placeholder = L"Type something...",
                    .onChange = [name](std::wstring v) { name.set(std::move(v)); } },
                  Mod().growWeight(1.f));
            Row(Mod().gapSize(8.f), [&] {
                Button({ .label = L"OK", .type = ButtonType::Primary, .onClick = [] {} });
                Button({ .label = L"Cancel" });
            });
        });
    });
}
```

> **Conventions**: Component functions return `void` and emit into the thread-local `Composer`; child slots are passed as lambdas; event handlers and deferred lambdas **must capture state handles by value** (see [01-Runtime Core](docs/design/01-运行时内核.md)).

### 2. Multi-Window & System Tray

Use `App` to host multiple windows sharing the same graphics device, theme, and clipboard with isolated node trees and focus chains:

```cpp
App app({ .dark = true });
app.openWindow({ .title = L"Main Window", .size = { 960.f, 640.f } }, [] { /* Root A */ });
app.openWindow({ .title = L"Settings", .size = { 480.f, 360.f } }, [] { /* Root B */ });
app.createTray({ .tooltip = L"My App", .menu = { { .label = L"Show Main Window", .command = 1 } } });
return app.run();
```

<details>
<summary><b>3. Borderless Window (Custom Title Bar) Example</b></summary>

Set `WindowConfig::customChrome = true` to draw your own title bar while keeping native drop shadows, window snapping, and edge resize borders (`resizeBorder`, default 6 DIP):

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
                [] { Text(L"Custom Chrome App"); });
            Button({ .label = L"—", .type = ButtonType::Text, .onClick = [] { windowMinimize(); } });
            Button({ .label = L"□", .type = ButtonType::Text, .onClick = [] { windowToggleMaximize(); } });
            Button({ .label = L"✕", .type = ButtonType::Text, .onClick = [] { windowClose(); } });
        });
        // Content...
    });
});
```

</details>

---

## Architecture

```mermaid
flowchart TD
    App["Application / elcpp Studio"] --> Widgets["Widgets (src/widgets · 75 modules)"]
    App --> Engines["Pure C++20 Built-in Engines<br/>el_editor · el_markdown · el_math · el_mermaid · el_graph<br/>el_terminal · el_format · el_dock · el_spreadsheet · el_docx · el_pptx · el_pdf"]
    Widgets --> Core["Runtime Core (src/core + src/support)<br/>Composer · SlotTable · State · Layout · Input · Focus · Animation · Theme"]
    Engines --> Core
    Core --> GfxIf["Graphics Seam (include/el/gfx)<br/>Canvas · TextShaper · Renderer · Path"]
    Core --> PlatIf["Platform Seam (include/el/plat)<br/>Platform · Window · Tray · IME · A11y"]
    GfxIf --> D2D["Windows: Direct2D + DirectWrite + WIC"]
    GfxIf --> VK["Cross-Platform: Custom Vulkan Backend"]
    GfxIf --> Cairo["Linux: Cairo + Pango + HarfBuzz"]
    PlatIf --> Win32["Windows: Win32 + IMM32 + UIA"]
    PlatIf --> Linux["Linux: X11/SHM + Fcitx5/IBus/XIM + SNI/XEmbed"]
```

### Repository Layout

```text
include/el/            Public headers (core / gfx / plat / widgets / 14 engine APIs)
src/core/              Runtime core, layout, input, theming, animation, frame pipeline (zero platform headers)
src/support/           JSON parser, UTF-8/16/32 codec, filesystem & lightweight OS primitives
src/gfx/               Shared gfx algorithms (9-slice shadow, SVG, GIF, 708 icons) & backends (d2d / cairo / vulkan)
src/plat/              Platform backends (win / linux)
src/widgets/           UI widget implementations
src/{math,mermaid,markdown,graph,terminal,editor,format,dock,ooxml,spreadsheet,docx,pptx,pdf,sys,devtools}/
                       Independently trimmable pure C++20 engines & optional devtools
src/app/               App / RunApp wiring & cross-platform theme hot-reload
cmake/                 SDK packaging configs, static archive merger & Linux cross toolchains
demos/demo/            elcpp Studio showcase (Catalog / 10k-Row Workbench / L01–L17 Layout Bench)
themes/                Theme JSON files (base.json / dark.json / override.sample.json)
tools/                 Benchmarks, budget runner, token/icon/math generators, deb packager & el_auto CLI
docs/                  Public design docs (design/), showcase screenshots (screenshots/) & demo images (images/)
```

---

## Building & Cross-Compiling

### Prerequisites

- **Common**: CMake 3.25+, Ninja
- **Windows**: Visual Studio 2022+ (MSVC C++20 toolset + Windows SDK) and PowerShell 7 (`pwsh`)
- **Linux (Debian / Ubuntu)**: GCC 11+ or Clang, `pkg-config`, and development headers:
  ```bash
  sudo apt install -y ninja-build pkg-config \
    libcairo2-dev libpango1.0-dev libfontconfig1-dev libharfbuzz-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxkbcommon-dev libdbus-1-dev
  ```

### Presets & Commands

On Windows, run `build.bat` for an interactive menu or invoke `build.ps1` directly (build trees go to `build/<platform-arch>/<config>/`, artifacts go to `dist/<platform-arch>/{demo,sdk}/`):

```powershell
# Windows Demo / Static SDK
.\build.ps1 -Preset win-x64-release
.\build.ps1 -Preset win-x64-release,win-x64-sdk
.\build.ps1 -Preset win-x64-release -Fresh

# Cross-compile Linux from Windows (set EL_CROSS_ROOT to your toolchain + sysroot directory)
$env:EL_CROSS_ROOT = "<path-to-cross-root>"
.\build.ps1 -Preset cross-linux-x64-release
.\build.ps1 -Preset cross-linux-arm64-release
```

```bash
# Native Linux build
cmake --preset linux-x64-release
cmake --build --preset linux-x64-release
./build/linux-x64/release/el_demo
```

| Target | Demo Preset | Static SDK Preset |
| --- | --- | --- |
| Windows x64 | `win-x64-release` (`-mt` / `-debug`) | `win-x64-sdk` (`-mt` / `-debug`) |
| Windows x86 | `win-x86-release` (`-mt` / `-debug`) | `win-x86-sdk` (`-mt` / `-debug`) |
| Linux x64 (Windows cross) | `cross-linux-x64-release` | `cross-linux-x64-sdk` |
| Linux ARM64 (Windows cross) | `cross-linux-arm64-release` | `cross-linux-arm64-sdk` |
| Linux ARMv7 (Windows cross) | `cross-linux-armv7-release` | `cross-linux-armv7-sdk` |
| Linux native | `linux-{x64,arm64,armv7}-release` | `linux-{x64,arm64,armv7}-sdk` |

### Running elcpp Studio

```bash
# Windows: dist\win-x64\demo\el_demo.exe   Linux: dist/linux-x64/demo/el_demo
el_demo                              # Launch elcpp Studio (dark mode by default)
el_demo --light                      # Launch in light mode
el_demo --mode workspace             # Jump directly to the 10,000-row workbench
el_demo --mode bench                 # Open L01–L17 layout benchmark pages
el_demo --section markdown           # Open a specific component showcase page
el_demo --backend vulkan             # Select renderer (d2d / vulkan / cairo / d2d-soft)
el_demo --fps 0 --no-stats           # Match monitor refresh rate & hide frame stats overlay
el_demo --screenshot out.png         # Capture viewport to PNG and exit
```

> Press `F9` to open an independent child settings window; closing the main window minimizes to the system tray.

---

## SDK Integration

elcpp supports both **precompiled single-library static SDKs** and **CMake `add_subdirectory` embedding**:

### Option A: Precompiled Static SDK (Recommended)

Download a prebuilt SDK from [GitHub Releases](../../releases) or export one locally (`include/`, `lib/elcpp.lib` or `libelcpp.a`, `lib/cmake/elcpp/`, `themes/`):

```powershell
.\export-sdk.ps1 -Arch x64 -Config release -OutDir .\out\elcpp-sdk
```

Consume it in your `CMakeLists.txt` (automatically propagates C++20, UTF-8, and platform libraries):

```cmake
find_package(elcpp REQUIRED)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE elcpp::elcpp)
```

### Option B: CMake Subdirectory Source Embedding

```cmake
set(EL_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
# Optionally disable unused heavy engines to minimize compile time & binary size:
# set(EL_ENABLE_PDF OFF CACHE BOOL "" FORCE)
# set(EL_ENABLE_WEBVIEW OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/elcpp)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE el_app)
```

---

## Documentation

Authoritative architecture and specification documents live in [`docs/design/`](docs/design/) (currently written in Chinese; see [`docs/README.md`](docs/README.md) for the full reading guide):

- **Core & Architecture**: [00-Overview](docs/design/00-总览与模块地图.md) · [01-Runtime Core](docs/design/01-运行时内核.md) · [02-Layout](docs/design/02-布局系统.md) · [12-Slot Identity](docs/design/12-槽表身份规则.md)
- **Rendering & Platform**: [03-Rendering Backends](docs/design/03-绘制与后端.md) · [04-Text & IME](docs/design/04-文本与输入法.md) · [06-Window & Platform](docs/design/06-窗口与平台层.md) · [20-Multi-Window & Tray](docs/design/20-多窗口与托盘.md)
- **Theming & Widgets**: [07-Theme & Style](docs/design/07-主题与样式.md) · [08-Widget Specs](docs/design/08-组件规范.md) · [16-Theme Tokens](docs/design/16-主题完整token表.md) · [17-Detailed Specs](docs/design/17-组件详规.md)
- **Built-in Engines**: [22-Mermaid](docs/design/22-Mermaid图表组件设计.md) · [23-Markdown](docs/design/23-Markdown组件设计.md) · [24-Terminal](docs/design/24-Terminal终端组件设计.md) · [25-CodeEditor](docs/design/25-CodeEditor代码编辑器设计.md) · [26-Canvas & NodeGraph](docs/design/26-桌面应用与可视化编辑能力演进设计.md)
- **Build & Diagnostics**: [09-Build & Structure](docs/design/09-工程结构与构建.md) · [10-Diagnostics](docs/design/10-诊断与演进.md) · [15-Budget Verification](docs/design/15-预算验证方案.md) · [19-Accessibility](docs/design/19-无障碍与语义树.md)

---

## License

Licensed under the [Apache License 2.0](LICENSE).

Third-party components bundled in this repository remain under their respective licenses (e.g., `src/third_party/stb/stb_image.h` under MIT / Public Domain, and embedded KaTeX font/metric tables derived from KaTeX under its open-source license).
