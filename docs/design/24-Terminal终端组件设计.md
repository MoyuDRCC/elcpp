# 24 Terminal 终端引擎与组件设计（`el_terminal` + `Terminal`）

> 唯一设计来源（对齐 `el_math` / `el_mermaid` / `el_markdown` 工程规范）：纯 C++20、`-fno-rtti`（D8）、引擎层严格零平台头（R2）、零外部运行时依赖、D2D / Cairo / Vulkan 三后端一致、亮/暗主题零重编瞬切、静止态 0 出帧、高频刷屏零重组；完整复刻 `xterm.js` 核心协议与双缓冲能力，并通过最小通用接缝无缝融入 `elcpp`。

---

## 1. 设计目标与范围界定

### 1.1 对标 `xterm.js` 核心功能清单

| 类别 | 目标特性 | 在 `elcpp` 中的原生落点 |
|---|---|---|
| **VT500 协议解析** | C0/C1 控制码、ESC、CSI、OSC、DCS、APC、UTF-8 跨包增量解码、未知序列安全忽略与可注册扩展钩子 | `el_terminal`：`constexpr` 表驱动 `VtParser`（对齐 `xterm.js` `TransitionTable`）+ 增量 UTF-8 状态机 |
| **终端指令集** | 光标定位与保存/恢复（CUP/CUU..D/DECSC/DECRC）、擦除与插删（ED/EL/ECH/IL/DL/ICH/DCH）、滚动区（DECSTBM）、自动换行（DECAWM）、TabStops、双缓冲切换（`?47`/`?1047`/`?1049`）、软/硬复位（DECSTR/RIS）、DA1/DA2/DSR 响应 | `el_terminal`：`VtExecutor` 统一状态转移 + 行级版本号脏追踪 |
| **色彩与属性（SGR）** | 默认色、ANSI 16 色、256 调色板、24-bit TrueColor（`;` 与 `:` 参数语法）、Bold/Dim/Italic/Underline（单/双/波浪/点/虚线及自定义色）/Blink/Inverse/Invisible/Strikethrough/Overline | 12 字节紧凑 `Cell`（3×`uint32_t`）+ 稀疏 `ExtendedAttr` 表 |
| **缓冲与重排** | Normal 环形历史缓冲（默认 5,000 行，可配上限 100,000 行）、Alt 备用屏（无历史）、CJK 全角/Emoji/组合字符宽度计算、列数变化时的 `BufferReflow` 软折行重排 | `TerminalBuffer`（环形行池复用）+ `UnicodeWidth` + `BufferReflow` |
| **现代终端交互协议** | 鼠标上报（X10/Normal/Button/Any + SGR 1006）、Bracketed Paste（`?2004`）、焦点事件上报（`?1004`）、Synchronized Output 同步帧（`?2026`）、Application Cursor/Keypad、OSC 0/2 标题、OSC 8 超链接、DECTCEM 光标显隐与 DECSCUSR 光标样式 | `TerminalModel` 模式位掩码 + `KeyEncoder` / `MouseEncoder` |
| **桌面交互与绘制** | 零重组高刷重绘、防缓存污染等宽渲染、制表符/块元素矢量直绘、流式/双击选词/三击选行/`Alt` 列块选区、`Ctrl+C`/`Ctrl+Shift+C`/`Ctrl+V`/右键粘贴、IME 候选窗跟随与组合串叠绘、滚轮/滚动条查看历史、拖放文件自动转义路径 | `ui::Terminal`（`ComponentKind::Terminal`）+ `TerminalViewState` |
| **跨平台本地 PTY（可选）** | Windows ConPTY（`CreatePseudoConsole`）与 Linux POSIX（`openpty` + `fork`/`exec` + `TIOCSWINSZ`）异步读写与安全退出 | `el_plat_win` / `el_plat_linux` 实现 `PtyProcess`，与 `el_terminal` 解耦 |

### 1.2 明确非目标（Non-Goals）
- 不移植 `xterm.js` 浏览器层（DOM/CSS 渲染器、隐藏 `<textarea>`、WebGL 纹理图集）；
- 不内置 SSH / Telnet / 串口网络栈（`TerminalModel` 仅暴露纯 UTF-8 字节流 `write()` 与 `onData` 回调，业务层可自由接入本地 PTY、libssh2、串口或日志流）；
- V1 不实现 Sixel / Kitty / iTerm2 内联图像协议、BiDi 阿拉伯语双向重排、冷门 DEC 打印机/Tektronix 模式及复杂自定义连字（Ligatures）；
- 默认禁止不安全的终端查询/写入（如 `OSC 52` 静默读取系统剪贴板、窗口尺寸/位置操控 `CSI ... t` 写操作，仅开放只读行列查询 `18`/`19`），`OSC 52` 写剪贴板需显式开启白名单选项。

---

## 2. 架构分层与依赖边界

### 2.1 目录与目标划分（严格遵守 R1–R5 / D8）

```text
include/el/
  ├── terminal/
  │   ├── model.h            // 纯引擎公开接口：TerminalModel、Cell/Line 只读快照、选项、主题色板
  │   └── pty.h              // 可选本地伪终端抽象：PtyOptions、PtyProcess（零平台头，句柄 Pimpl 隔离）
  └── widgets/
      └── terminal.h         // 声明式组件接口：TerminalProps、TerminalTheme、ui::Terminal

src/terminal/                // 独立静态库 el_terminal（option EL_ENABLE_TERMINAL ON）
  ├── term_internal.h        // 内部常量、Cell 位布局工具、UTF-8 增量解码器
  ├── unicode_width.cpp      // 紧凑分段二分表：wcwidth（East Asian Wide / Combining / Emoji 基础宽度）
  ├── vt_parser.cpp          // VT500 constexpr 查表状态机 + CSI/ESC/OSC/DCS/APC 分发
  ├── vt_executor.cpp        // 指令执行中心（光标、擦除、滚动区、SGR、DECSET/DECRST、OSC）
  ├── buffer.cpp             // Normal/Alt 双缓冲、环形行池、脏行版本号
  ├── buffer_reflow.cpp      // 列宽变化时的软换行合并/重折与宽字符边界修复
  ├── key_encoder.cpp        // 键盘/鼠标/粘贴序列编码器（VT / Application Cursor / SGR 1006）
  └── model.cpp              // TerminalModel 门面：线程安全输入队列、时间片解析、同步输出控制

src/plat/
  ├── win/pty_win.cpp        // Windows ConPTY 实现（仅编入 el_plat_win）
  └── linux/pty_linux.cpp    // Linux openpty/forkpty 实现（仅编入 el_plat_linux）

src/widgets/
  └── terminal.cpp           // ui::Terminal：布局/防抖 resize、等宽绘制、框线直绘、选区/IME/滚动条
```

### 2.2 依赖规则检查（R1–R5）
- **`el_terminal`**：仅依赖 `el_iface` 与 `el_support`。**零平台头、零 `#ifdef _WIN32/__linux__`、不依赖 `el_core` / `el_widgets` / `el_gfx_*` / `el_plat_*`**，可独立编译并运行无头单元测试；
- **`PtyProcess` 实现**：归属 `el_plat_win` / `el_plat_linux`（遵循 R4），向上仅暴露 `include/el/terminal/pty.h` 纯接口；`el_terminal` 不依赖 `PtyProcess`；
- **`src/widgets/terminal.cpp`**：归属 `el_widgets`（由 `EL_HAS_TERMINAL=1` 条件启用），仅依赖 `el_core` 公开头与 `el_terminal`；
- **SDK 合并**：`CMakeLists.txt` 的 `EL_SDK_COMPONENT_LIBS`、Windows `lib.exe` 与 Linux `ar -M` 合并清单同步条件纳入 `${EL_OPT_TERMINAL_LIB}`。

---

## 3. 最小框架接缝增强（面向全框架的 4 项通用补齐）

为了避免在终端组件里写脆弱的绕路 hack，需对既有框架做 **4 处极克制、零终端特化逻辑的通用增强**，且 100% 保持既有 API 行为不变：

### 3.1 跨线程视图投递（零重组通道，遵循 R5 宿主反转）
- **背景**：当前 [app.cpp](../../src/app/app.cpp#L451-L455) 的 `App::post(Window*, Slot)` 每次都会无条件调用 `requestCompose()`，导致高频 PTY 输出触发整窗全量重组；且在 `RunApp(window, root)` 模式下组件内拿不到 `App&`。
- **增强**（复用 [modal_window.h](../../include/el/core/modal_window.h) 的宿主反转模式，保证 `el_core` 零向上依赖 `el_app`）：
  - 在 `include/el/core/composer.h` 新增不透明值类型 `WindowPostToken`（内部仅持有一个 `std::weak_ptr<detail::PostChannel>`，由 `App` 启动时注入宿主实现、关窗与 `App::~App()` 时自动释放，跨线程调用绝无裸指针悬空风险），提供 UI 线程查询 `WindowPostToken currentWindowPostToken();`；
  - 新增投递模式与函数：
    ```cpp
    enum class PostScope : uint8_t { Recompose, RedrawOnly, CallbackOnly };
    bool postToWindow(const WindowPostToken& token, Slot fn, PostScope scope = PostScope::RedrawOnly);
    ```
  - `App::Impl::flushPosted()` 按 `PostScope` 决定事后调 `requestCompose()`、`requestRedraw()`，或在 `CallbackOnly` 模式下仅当回调内部显式标脏时才向窗口要帧（从而完整支撑 `?2026h` 同步输出暂缓重绘）；窗口关闭或 `App` 析构时 `weak_ptr` 锁定失败，未执行投递自动丢弃；
  - 既有 `App::post(Window*, Slot)` 保持 `PostScope::Recompose` 默认行为不变。

### 3.2 `EmitSpec` 解耦 IME 与系统呼吸光标
- **背景**：当前 [runtime.cpp](../../src/core/runtime.cpp#L731-L772) 的 `View::updateCaretBlink()` 只要 `focused_->textInput` 为真就无条件以 45fps 驱动呼吸重绘，会与终端的 `cursorBlink = false` 及 `DECTCEM`（隐藏光标）冲突，破坏“静止态 0 出帧”。
- **增强**：
  - 在 [composer.h](../../include/el/core/composer.h#L134) 的 `EmitSpec` 末尾追加 `bool autoCaretBlink = true;`（同步到 `Node`）；
  - `View::updateCaretBlink()` 判定改为 `focused_ && focused_->textInput && focused_->autoCaretBlink && windowActive_`；
  - `Input` 等既有控件保持默认 `true` 不变；`Terminal` 设置 `textInput = true, autoCaretBlink = false`，光标定时完全由终端按需驱动。

### 3.3 跨平台键盘事件完整性补齐
1. **透传 `Char` 修饰键**：[input.cpp](../../src/core/input.cpp#L736-L741) 转发 `InputType::Char` 时同步拷贝 `e.shift = ev.shift; e.ctrl = ev.ctrl; e.alt = ev.alt;`；
2. **拦截 Win32 `WM_SYSCHAR`**：[platform_win.cpp](../../src/plat/win/platform_win.cpp#L843-L859) 对非系统热键（排除 `Alt+F4` 与 `Alt+Space`）产生的 `WM_SYSCHAR` 直接返回 `0`，避免在终端按 `Alt+B`/`Alt+F` 触发系统警告铃声；
3. **补全 `el::Key` 与 Linux 映射**：在 [input.h](../../include/el/core/input.h#L34-L48) 增补 `kInsert` 及常用符号虚拟键（`kOemSemicolon`、`kOemComma`、`kOemPeriod`、`kOemSlash`、`kOemBacktick`、`kOemLBracket`、`kOemBackslash`、`kOemRBracket`、`kOemQuote`，数值与 Win32 `VK_OEM_*` 一致），并同步补全 [window_linux.cpp](../../src/plat/linux/window_linux.cpp#L52-L102) 的 `keysymToVk()`。

### 3.4 组件类型注册与防缓存污染排版接口
- 在 [composer.h](../../include/el/core/composer.h#L20-L36) 的 `ComponentKind` 枚举末尾追加 `Terminal`；
- 在 [text_shaper.h](../../include/el/gfx/text_shaper.h#L44-L58) 的 `TextShaper` 基类提供带默认实现的可选虚函数：
  ```cpp
  // 非全局缓存排版：复用后端字体格式缓存，但不写进全局 4096 Layout LRU，避免高频动态文本洗白 UI 缓存
  virtual std::unique_ptr<TextLayout> createLayout(const std::wstring& text, const FontSpec& font,
                                                   float maxWidth, bool wrap, bool ellipsis) {
      return nullptr; // 三后端（D2D/Pango/Vulkan）各自覆写，调用方在返回空时回退 layout()
  }
  ```
  组件侧可借此为可视区维护独立、按行版本号（`line.version`）失效的本地 Run 缓存，既把每帧 `drawText` 调用数压到 100–300 次，又保证 0% 污染全局 4096 级 UI 排版缓存。

---

## 4. 核心数据结构与公开 API 规格

### 4.1 紧凑 12 字节 `Cell` 精确位布局
完全覆盖 VT/SGR 全部 11 个属性标志位，无位重叠、无逐格堆分配：

```cpp
// 颜色编码模式（占高 2 位）
enum class TermColorMode : uint32_t {
    Default = 0u,
    Palette16 = 1u,
    Palette256 = 2u,
    Rgb24 = 3u,
};

struct Cell {
    // [31:30] width (0=控制/空, 1=窄, 2=宽字符左半格)
    // [29]    isCombined  (1=完整 UTF-32 串存于 TerminalLine::combined[col])
    // [28]    wideTrail   (1=宽字符右半占位格，不单独绘制)
    // [27:21] reserved
    // [20:0]  Unicode 码点 (0..0x10FFFF)
    uint32_t content = 0;

    // [31:30] FgColorMode
    // [29] Bold | [28] Underline | [27] Blink | [26] Inverse | [25] Invisible | [24] Strikethrough
    // [23:0]  Palette 索引 (0..255) 或 0xRRGGBB
    uint32_t fg = 0;

    // [31:30] BgColorMode
    // [29] Italic | [28] Dim | [27] Overline | [26] Protected | [25] HasExtended | [24] reserved
    // [23:0]  Palette 索引 (0..255) 或 0xRRGGBB
    uint32_t bg = 0;
};

struct ExtendedAttr {
    uint8_t underlineStyle = 0; // 0=None, 1=Single, 2=Double, 3=Curly, 4=Dotted, 5=Dashed
    uint32_t underlineColor = 0; // [31:30] TermColorMode | [23:0] color
    uint32_t oscLinkId = 0;      // 0 表示无链接；非 0 查 OscLinkTable
};
```

### 4.2 模型与视图状态严格解耦

| 层级 | 持有对象 | 职责范围 | 线程模型 |
|---|---|---|---|
| **会话模型** | `std::shared_ptr<terminal::TerminalModel>` | 输入字节队列、VT500 解析器、Normal/Alt 双缓冲、光标与保存状态、DEC/鼠标/粘贴/同步模式、OSC 标题与链接表、`onData`/`onResize`/`onTitle`/`onBell` 回调 | `write()` 线程安全（内部锁队列）；其余方法与 `drain()` 仅在 UI 线程执行 |
| **视图状态** | `TerminalViewState`（组件槽内私有） | `viewportSeqLine`（单调绝对行号，防止历史淘汰时视口跳屏）、`stickToBottom`、选区起止绝对行号与选区模式（流/词/行/列块）、可视行 Run 本地缓存、悬停 OSC 8 链接 ID、IME 组合串预览、本地光标闪烁相位、resize 防抖状态、滚动条拖拽状态 | 仅 UI 线程，随 `Terminal` 节点生命周期管理 |
| **本地 PTY（可选）** | `std::shared_ptr<terminal::PtyProcess>` | 子进程创建、主端管道异步读写、窗口行列同步、显式/析构安全停机 | 内部读线程独立运行，不阻塞 UI 线程 |

### 4.3 引擎层公开接口：`include/el/terminal/model.h`

```cpp
namespace el::terminal {

enum class CursorShape : uint8_t { Block, Underline, Bar };

struct TerminalOptions {
    int cols = 80;
    int rows = 24;
    int scrollback = 5000;            // 允许范围 [0, 100000]
    int tabStopWidth = 8;
    bool convertEol = false;          // 日志只读模式可开启 \n -> \r\n
    bool allowOsc52Write = false;     // 默认关闭，按需显式允许远端写剪贴板
    size_t maxPendingBytes = 16u * 1024u * 1024u; // 16 MB 队列上限防爆内存
};

struct TerminalStats {
    uint64_t bytesParsed = 0;
    uint64_t framesRendered = 0;
    size_t pendingBytes = 0;
    int totalLines = 0;
    int cols = 0;
    int rows = 0;
    bool inAltBuffer = false;
    bool synchronizedOutput = false;
};

class TerminalModel {
public:
    explicit TerminalModel(const TerminalOptions& opt = {});
    ~TerminalModel();
    TerminalModel(const TerminalModel&) = delete;
    TerminalModel& operator=(const TerminalModel&) = delete;

    // ---- 任意线程可调用：入队 UTF-8 字节，仅空→非空时触发 wakeCb ----
    void write(std::string_view utf8Bytes);
    // 绑定唤醒回调；若绑定瞬间队列已非空，会立刻触发一次以防“先写后挂”丢失首帧
    void setWakeCallback(std::function<void()> wakeCb);
    // 可选双水位背压回调（默认高水位 4 MB 暂停、低水位 512 KB 恢复），本地 PTY 可直接停读实现零丢包流控
    void setFlowControlCallback(std::function<void(bool pause)> cb);

    // ---- 仅 UI 线程调用：消费队列并解析，单次最多消耗 budgetMs ----
    // 返回 true 表示队列仍有剩余字节，调用方需在下一帧继续 drain
    bool drain(double budgetMs = 10.0);
    void flushAllSync(); // 单元测试或 resize 前同步排空

    void resize(int cols, int rows);
    void reset(bool hard = false);
    void clearScrollback();

    // ---- 输入侧编码（结果通过 onData 回调发往 PTY/远端） ----
    void sendUserText(std::wstring_view text);
    void sendPaste(std::wstring_view text); // 自动处理 Bracketed Paste 与注入过滤
    bool handleKeyDown(int vk, bool shift, bool ctrl, bool alt, bool repeat);
    bool handleMouse(int action, int button, int col, int row, bool shift, bool ctrl, bool alt);
    void notifyFocus(bool focused);

    // ---- 事件回调 ----
    void setOnData(std::function<void(std::string_view)> cb);
    void setOnTitleChange(std::function<void(std::wstring_view)> cb);
    void setOnBell(std::function<void()> cb);
    void setOnResize(std::function<void(int cols, int rows)> cb);
    void setOnClipboardWrite(std::function<void(std::wstring_view)> cb);

    // ---- 只读视图查询（行号统一采用单调递增绝对行号 seqLine，防止 scrollback 淘汰导致选区/视口漂移） ----
    int cols() const;
    int rows() const;
    int totalLines() const;           // normal = scrollback + rows；alt = rows
    uint64_t evictedLines() const;    // 已从环形缓冲头部淘汰的累计行数（alt 屏恒为 0）
    uint64_t baseSeqLine() const;     // 活动屏幕首行的单调绝对行号 = evictedLines() + baseY
    uint64_t endSeqLine() const;      // 当前总尾行单调绝对行号（开区间）= evictedLines() + totalLines()
    int cursorX() const;
    int cursorY() const;
    bool cursorVisible() const;
    bool cursorBlinkFromVt() const;   // DECSCUSR 指定的闪烁态
    CursorShape cursorShapeFromVt() const;
    bool isAltBuffer() const;
    bool isMouseTrackingActive() const;
    bool isSynchronizedOutput() const;
    uint64_t contentVersion() const;  // 任意可见变更递增，用于快速跳过绘制

    const TerminalLine* lineBySeq(uint64_t seqLine) const; // 已淘汰或越界返回 nullptr
    std::wstring extractText(uint64_t startSeq, int startCol, uint64_t endSeq, int endCol, bool blockMode) const;
    std::wstring oscLinkUrl(uint32_t linkId) const;
    TerminalStats stats() const;
};

} // namespace el::terminal
```

### 4.4 组件层公开接口：`include/el/widgets/terminal.h`

```cpp
namespace el::ui {

struct TerminalTheme {
    Color background{};
    Color foreground{};
    Color cursor{};
    Color cursorText{};
    Color selection{};
    Color ansi[16]{};  // 0..7 标准色，8..15 高亮色
};

// 内置默认明/暗两套终端配色（高对比度，与 elcpp 主题体系融合）
const TerminalTheme& defaultTerminalTheme(bool dark);

struct TerminalProps {
    std::shared_ptr<terminal::TerminalModel> model; // 为空时组件内自动托管一份只读/回环模型
    const wchar_t* fontFamily = L"Cascadia Mono";   // 运行期自动校验等宽并回退 Consolas / Courier New
    float fontSize = 13.f;
    float lineHeightScale = 1.2f;
    float padding = 8.f;
    bool framed = true;                             // 是否绘制组件圆角边框
    bool cursorBlink = true;                        // 总开关；false 时强制常亮（0 闪烁唤醒）
    terminal::CursorShape defaultCursor = terminal::CursorShape::Block;
    const TerminalTheme* theme = nullptr;           // 空则自动跟随 Theme::current().dark()
    bool copyOnSelect = false;
    bool rightClickPaste = true;
    bool dropFilesAsPath = true;                    // 拖入文件时自动按 shell 安全引用拼入终端
    bool showScrollbar = true;
    std::function<void(std::wstring_view url)> onLinkClick; // 空则默认 platform().openUrl(url)
};

void Terminal(const TerminalProps& props, Modifier m = {});

} // namespace el::ui
```

---

## 5. 核心算法与关键时序设计

### 5.1 跨线程数据流与时间片限流（零重组闭环）
```text
PTY 读线程                     TerminalModel 队列                    UI 线程 (View::tick)
   │                                  │                                       │
   ├─ write(chunk) ──────────────────►│ push + 判断 wasEmpty                  │
   │                                  ├─(仅 wasEmpty 时) postToWindow(RedrawOnly)─►│
   │                                  │                                       ├─ runDueTimers / posted:
   │                                  │                                       │    more = model->drain(10ms)
   │                                  │                                       │    if (more) postDelayed(0, ...)
   │                                  │                                       │    if (!syncOutput) requestRedraw()
   │                                  │                                       ├─ paintAll() [跳过 compose & layout!]
```
- **挂载/切换标签页防卡死与后台持续消费**：
  - 绑定 `wakeCb` 时若 `pendingBytes > 0`，立即补发一次唤醒，消除“先写后挂”导致首屏不刷新的竞态；
  - `wakeCb` 绑定的是窗口级 `WindowPostToken` + `weak_ptr<TerminalModel>`（不依赖组件节点存活），即使终端所在 Tab 被切到后台卸载，只要窗口存活就会在帧首继续低开销 `drain()`，切回标签页瞬时展示最新状态；
- **低延迟回显优化**：当 `sendUserText` / `handleKeyDown` 刚触发输入后标记 `recentUserInput = true`，下一次收到首包响应时直接完成解析并立刻出帧；
- **同步输出保护（`DECSET 2026`）**：收到 `\x1b[?2026h` 后进入 `synchronizedOutput` 状态，继续解析并写入后备行缓冲，但暂缓触发视觉重绘；收到 `\x1b[?2026l` 或超过 **200ms 超时兜底** 时立即释放并重绘，彻底消除全屏 TUI 撕裂且防止坏程序锁死界面。

### 5.2 防 LRU 污染、低调用数且零漂移的等宽绘制管线
1. **等宽基准校验与矩形裁剪**：
   - 首次初始化及 DPI/字号变更时，按 `用户指定字体 → Cascadia Mono → Consolas → Courier New` 顺序检测：用 `shaper().measure(L"i", ...)` 与 `measure(L"W", ...)` 比对宽度（差值 `<= 0.5 DIP` 视为真等宽）；将 `cellW = std::round(m.width * dpiScale) / dpiScale`、`cellH = std::round(m.height * lineHeightScale * dpiScale) / dpiScale` 对齐到物理像素网格；
   - **避免离屏透明层惩罚**：`framed = true` 时只画圆角背景/描边，终端内容区使用直角 `pushClip(contentRect)`（绝不套整区 `pushRoundRectClip`），既保留 D2D/Vulkan 亮色 ClearType 清晰度，又省去整屏离屏合成层开销（见 [canvas_d2d.cpp](../../src/gfx/d2d/canvas_d2d.cpp#L1075-L1080)）。
2. **Pass 1 — 背景与选区合批**：遍历可视行 `[viewportSeqLine, viewportSeqLine + rows)`，合并同行连续相同最终背景色（已综合 `Inverse`、默认底色和选区高亮色）的单元格为单个 `Rect`，一次 `Canvas::fillRect` 画完。
3. **Pass 2 — 行级本地缓存 Run 合批（兼顾低调用数、零漂移与 0% 全局 LRU 污染）**：
   - `TerminalViewState` 为可视区维护 `rows` 个行级缓存槽（key = `(seqLine, line.version, fontEpoch)`）；仅当行版本号变化、滚入新行或字号/DPI 变更时重建该行的绘制片段，静止或单行更新时其余行 0 排版开销；
   - 单行切分三类片段：
     - **制表符与块元素（`U+2500..U+259F`、Powerline `U+E0B0..U+E0B3`）**：跳过字体，直接按 cell 像素矩形用 `Canvas::fillRect` / `drawLine` / `fillPath` 绘制，确保 `tmux` 分隔线、`htop` 进度条、`btop` 边框在三后端零 1px 缝隙；
     - **ASCII 连续同属性 Run（分段锚定）**：将同行同前景色、同粗斜体的连续 ASCII 可打印字符合并为 Run（单段长度上限 **16 列**，每段起点强制锚定到精确网格坐标 `originX + startCol * cellW`），通过 `TextShaper::createLayout()`（见 §3.4，不污染全局 4096 LRU）生成并缓存在行槽内。满屏 `120×40` 彩色终端仅需约 **100–350 次 `drawText`**（相比逐字符 4,800 次降低 **15×+**），且 16 列分段锚定把任何亚像素误差锁死在 `< 0.5px`；
     - **非 ASCII（CJK 全角 / Emoji / 组合字形）**：跳过 `wideTrail == 1` 占位格，按 `1×cellW` 或 `2×cellW` 格子边界独立创建片段并水平对齐，保证中英文混排表格列对齐丝毫不乱。
4. **Pass 3 — 文本装饰线、悬停链接与光标**：
   - 合并同行连续同色同样式下划线（Single/Double/Dotted/Dashed/Curly 波浪 `Path`）、删除线、上划线绘制；
   - 悬停在 `OSC 8` 链接上时切手型光标并补画下划线；
   - 光标绘制：聚焦且可见时画实心块/下划线/竖线（实心块内字符自动反色为 `cursorText`）；失焦时画 1px 空心块边框；
   - IME 预编辑串（`composition` 非空时）：在当前光标格上方叠加带背景衬底与下划线的组合串浮层，并调用 `window().setImeCompositionRect(caretDipRect)`。

### 5.3 键盘、鼠标与粘贴严格时序
- **`KeyDown` 与 `Char` 去重规则**：
  - `KeyDown` 优先处理：功能键（方向键、Home/End/PgUp/PgDn/Insert/Delete/F1–F12）、`Tab`/`Shift+Tab`、`Enter`、`Backspace`、`Escape`、所有 `Ctrl` 组合键（`Ctrl+A..Z`、`Ctrl+[`、`Ctrl+\`、`Ctrl+]`、`Ctrl+Space`）、以及所有 `Alt+键`（发送 `ESC + 字符/序列`）和剪贴板快捷键（`Ctrl+Shift+C/V`、有选区时的 `Ctrl+C`）；
  - `Char` 仅处理普通可打印字符（过滤 `ch < 0x20 || ch == 0x7F` 以及 `ctrl || alt` 修饰态），在 Windows 下遇到高代理项（`0xD800..0xDBFF`）暂存 1 步并与紧随的低代理项（`0xDC00..0xDFFF`）拼合为完整 UTF-32 后编码为 UTF-8 发送。
- **鼠标交互仲裁**：
  - 当 `model->isMouseTrackingActive() && !ev.shift` 时，按下/拖动/抬起/滚轮编码为 SGR 1006 序列发给远端；
  - 否则进入本地交互：左键单击清选区并聚焦、双击按分隔符选词、三击选整逻辑行（跨 `isWrapped` 自动连选）、按住 `Alt` 拖动切换为列块选区；滚轮滚动 `viewportSeqLine`（进入 AltBuffer 时，若应用未开鼠标模式且开启 `alternateScroll`，滚轮自动映射为 `↑/↓` 方向键，方便翻阅 `less`/`man`）。
- **粘贴安全与换行规范化**：
  - 开启 `?2004h` 时：先清除文本内任何 `\x1b[201~`（防粘贴注入逃逸），再以 `\x1b[200~` + 内容 + `\x1b[201~` 发送；
  - 未开启 `?2004h` 时：将 `\r\n` 和 `\n` 统一转换为 `\r` 发送。

### 5.4 防抖 Resize 时序（杜绝绘制期副作用）
1. `DrawFn` 保持纯只读，仅根据当前内容区尺寸计算 `(targetCols, targetRows)`（钳制到最小 `2×1`）；
2. 若 `(targetCols, targetRows)` 与 `model` 当前尺寸不同，且尚无待执行的 resize 定时器：
   - 首次初始化（`!hasInitialResize`）安排 `postDelayed(0.0, ...)` 在下一帧首立即生效；
   - 窗口拖拽缩放期间安排 `postDelayed(0.04, ...)`（40ms 防抖合并），到期在 `runDueTimers()` 中安全执行 `model->resize(c, r)`，再由 `onResize` 同步到 PTY，避免绘制期重入与 ConPTY 缩放风暴。

### 5.5 跨平台 `PtyProcess` 生命周期规范
- **接口**：`include/el/terminal/pty.h` 提供 `PtyProcess::spawn(const PtyOptions&)`、`write(bytes)`、`resize(cols, rows)`、`close()`、`isAlive()`、`exitCode()`、`setOnOutput(cb)`、`setOnExit(cb)`；
- **Windows（`src/plat/win/pty_win.cpp`）**：`CreatePipe` × 2 + `CreatePseudoConsole` + `UpdateProcThreadAttribute(PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE)` + `CreateProcessW`，后台读线程阻塞读出端管道；
- **Linux（`src/plat/linux/pty_linux.cpp`）**：`openpty` + `fork`/`setsid`/`TIOCSCTTY`/`execvp` + `ioctl(TIOCSWINSZ)`，后台读线程用 `poll(masterFd, wakePipeFd)` 实现可瞬间中断的读取；
- **安全停机铁律**：`close()` 与析构函数必须遵循 **“设停止标志 → 关闭管道主端 / 写 `wakePipe` 立即打断阻塞读 → `join()` 读线程 → `ClosePseudoConsole` / `waitpid(WNOHANG)` 回收进程”**，保证析构在毫秒级完成，绝不阻塞 UI 线程，绝不留僵尸进程。
- **使用范式**：`PtyProcess` 归业务控制器/视图模型显式持有（**不**在 `UseMemo` 渲染闭包里隐式 `spawn`），关窗/切页时显式 `pty->close()`。

---

## 6. 安全护栏、性能预算与验收标准

### 6.1 安全护栏
| 风险面 | 护栏策略 |
|---|---|
| **恶意超大控制序列** | 单个 OSC / DCS / APC 载荷上限 **1 MB**，超限立即丢弃并复位到 `GROUND` 状态 |
| **海量输出 OOM 与背压** | 本地 PTY 优先走双水位背压（4 MB 暂停管道读取 / 512 KB 恢复，**零丢包**）；无法背压的远端流触及 `maxPendingBytes`（16 MB）硬上限时丢弃旧块，并**立即复位 `VtParser` 至 `GROUND` 且清空 UTF-8 解码器**防止半截序列损坏状态 |
| **剪贴板窃取（OSC 52）** | 默认关闭 `OSC 52`；即使开启 `allowOsc52Write`，也**永久禁止**远端查询（`?`）读取本地剪贴板 |
| **窗口操控与信息探测** | `CSI Ps t` 窗口移动/最大化/标题查询默认静默忽略，仅允许只读字符网格尺寸查询 `18`/`19` |
| **粘贴逃逸注入** | Bracketed Paste 严格剥离载荷中的 `\x1b[201~` |

### 6.2 性能与资源预算（对齐 `00 §5`）
| 验收项 | 预算目标 |
|---|---|
| **VT500 纯内核解析吞吐**（10 MB 混合 ANSI 彩色日志） | ≥ 150 MB/s（单次 10ms 时间片可消化 ≥ 1.5 MB） |
| **高频刷屏单帧绘制耗时**（120×40 彩色满屏，D2D / Cairo / Vulkan） | ≤ 2.0 ms，且 `compose = 0, layout = 0`（`EL_TRACE_FRAMES=1` 验证） |
| **静止态 CPU 与出帧**（隐藏光标或关闭闪烁） | **0 出帧、0% CPU** |
| **10,000 行 × 120 列历史内存占用** | ≤ 18 MB（`12B × 120 × 10000 ≈ 14.4 MB` + 行结构开销） |
| **全局 `TextShaper` 缓存占用** | 常规可视行 Run 走 `createLayout` + 行级本地缓存，**0 条占用全局 4096 UI 缓存**，满屏 `120×40` 绘制 ≤ 350 次 `drawText` |
| **架构规则审计（R1–R5 / D8）** | `include/el/terminal/`、`src/terminal/`、`src/widgets/terminal.cpp` 0 平台头、0 RTTI、MSVC `/W4` 与 GCC/Clang `-Wall -Wextra` 0 新增警告 |

### 6.3 端到端验证矩阵
1. **纯内核单元测试**（无窗口）：VT500 状态转移、UTF-8 跨包断字、SGR 256/RGB/组合样式、DECSTBM 局部滚动、AltBuffer 切入切出、宽字符行末折行与 `BufferReflow`、`DECSET 2026` 同步输出、Bracketed Paste 注入过滤；
2. **真实交互场景**：Windows `pwsh.exe` / `cmd.exe` 与 Linux `bash` / `zsh`；全屏 TUI（`vim`、`htop`、`less`、`git diff --color`）；中文输入法（Win IMM32 + Linux Fcitx5/IBus）候选窗跟随与组合串取消；100%/125%/150%/200% DPI 切换；亮/暗主题瞬切；多窗口同时运行终端与快速关闭窗口无崩溃/无僵尸进程。

---

## 7. 分阶段实施路线图

1. **Phase 0 — 最小框架接缝补齐**：落地第 3 节的 4 项通用增强（`WindowPostToken` 零重组投递、`EmitSpec::autoCaretBlink`、键码与 `WM_SYSCHAR`/`Char` 修饰键补齐、`ComponentKind::Terminal` 与 `TextShaper::createLayout()`），跑通现有 `el_demo` 零回归。
2. **Phase 1 — `el_terminal` 纯 C++20 内核 + 单元测试**：实现 `VtParser`、`VtExecutor`、`TerminalBuffer`、`UnicodeWidth`、`KeyEncoder`、`TerminalModel`，通过全套纯 C++ 协议与吞吐单测。
3. **Phase 2 — `ui::Terminal` 组件与等宽渲染器**：实现 `src/widgets/terminal.cpp`（等宽字体探测、直角裁剪、行级本地 Run 缓存与 ASCII ≤16 列分段锚定、宽字符对齐、制表符直绘、选区/剪贴板/滚动条/IME/防抖 resize），先用内置模拟输出和回环模式验收视觉与交互。
4. **Phase 3 — 跨平台 `PtyProcess` 与 `el_demo` 集成**：落地 `pty_win.cpp` 与 `pty_linux.cpp`，在 `el_demo` 集成真实交互终端演示页，完成 Windows + Linux 双平台与 D2D/Cairo/Vulkan 三后端验收。
5. **Phase 4 — 进阶能力补强**：已首批落地 `BufferReflow`、滚动区搜索高亮（`Ctrl+Shift+F`）、Kitty 键盘增强协议栈（`CSI =/?/>/< u`，主/备屏独立）、`OSC 4/10/11/12` 动态色板查询与覆写、`DCS $q`（DECRQSS）及 ANSI 序列化导出；后续按需补充面向极端吞吐的 `Canvas::drawGlyphCells` 批处理加速接口。

---

## 8. 架构审查与打磨记录

本设计在定稿前对照 `elcpp` 源码（`app.cpp`、`runtime.cpp`、`input.cpp`、`platform_win.cpp`、`window_linux.cpp`、`text_shaper_d2d.cpp`、`text_shaper_pango.cpp`）完成逐项复核，以下隐性缺陷已在定稿中全部闭环修正：

| 编号 | 审查发现的隐患 | 定稿闭环措施 |
|---|---|---|
| **A1** | 原设计使用 `App::post(win, ...)` 会在 [app.cpp](../../src/app/app.cpp#L451-L455) 无条件触发 `requestCompose()`，打破零重组，且在 `RunApp` 模式下拿不到 `App&`；直接存 `App::Impl*` 又违反 R5 | 复用 `ModalWindowHost` 宿主反转模式 + `WindowPostToken`（内置 `weak_ptr<PostChannel>`）+ `PostScope::RedrawOnly`，零向上依赖、零悬空且不破坏既有 `App::post` |
| **A2** | 直接复用 `View::updateCaretBlink()` 会导致 `cursorBlink=false` 或隐藏光标时仍以 45fps 空转重绘 | 在 `EmitSpec` 增加 `autoCaretBlink` 字段与 `textInput` 解耦，静止或隐藏光标时严格 0 唤醒 |
| **A3** | Win32 `WM_KEYDOWN` + `WM_CHAR` 会双发 `Ctrl+字母`、`input.cpp` 丢弃了 `Char` 修饰键、`WM_SYSCHAR` 引起 `Alt+键` 响铃、Linux `keysymToVk` 缺符号键与 `Insert` | 明确 3 处平台补齐 + `KeyDown`/`Char` 互斥分工 + UTF-16 代理对拼接 |
| **A4** | 动态长 Run 会洗白全局 4096 LRU；纯逐字 `drawText` 在 `120×40` 满屏又高达 4,800 次调用；`pushRoundRectClip` 触发 D2D 离屏图层并退化 ClearType | 新增 `TextShaper::createLayout()` + 可视行本地 Run 缓存（ASCII ≤16 列分段锚定，压至 ≤350 次调用且 0 污染全局 LRU）+ 直角 `pushClip` + 制表符几何直绘 |
| **A5** | 绘制期同步 `resize()` 存在重入/ConPTY 抖动风险；`UseMemo` 内 `spawn` 子进程存在析构阻塞；`viewportY`/选区用相对行号会在 scrollback 淘汰时漂移；先写后挂会漏唤醒 | `DrawFn` 纯只读 + 40ms 防抖 `resize()`；拆清 Model / ViewState / 显式 `PtyProcess`；统一采用单调绝对行号 `seqLine`；绑定 `wakeCb` 时检查非空补发 |
| **A6** | 初稿漏掉 `Cell` 完整 11 位属性排布、`DECSET 2026` 同步输出、本地 PTY 零丢包背压及丢弃后解析器复位 | 补齐精确 12 字节位图、2026 同步帧（200ms 兜底）、双水位背压回调与超限复位 `GROUND` + `\x1b[201~` 注入剥离 |
