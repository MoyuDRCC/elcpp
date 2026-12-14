// 纯 C++20 终端引擎公开接口：紧凑 12 字节 Cell、双缓冲只读快照、线程安全写入与输入编码。
// 严格零平台头、零 UI 依赖（R2），可供无头单测、远端流或 ui::Terminal 组件共用。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::terminal {

enum class CursorShape : uint8_t { Block = 0, Underline = 1, Bar = 2 };

enum class UnderlineStyle : uint8_t {
    None = 0,
    Single = 1,
    Double = 2,
    Curly = 3,
    Dotted = 4,
    Dashed = 5,
};

enum class TermColorMode : uint32_t {
    Default = 0u,
    Palette16 = 1u,
    Palette256 = 2u,
    Rgb24 = 3u,
};

// 12 字节紧凑单元格（3×uint32_t）
struct Cell {
    // [31:30] width (0=空, 1=窄, 2=宽字符左半格)
    // [29]    isCombined  (1=完整 UTF-32 串存于 TerminalLine::combined[col])
    // [28]    wideTrail   (1=宽字符右半占位格，不单独绘制)
    // [20:0]  Unicode 码点 (0..0x10FFFF)
    uint32_t content = 0;

    // [31:30] FgColorMode
    // [29] Bold | [28] Underline | [27] Blink | [26] Inverse | [25] Invisible | [24] Strikethrough
    // [23:0]  Palette 索引 (0..255) 或 0xRRGGBB
    uint32_t fg = 0;

    // [31:30] BgColorMode
    // [29] Italic | [28] Dim | [27] Overline | [26] Protected | [25] HasExtended
    // [23:0]  Palette 索引 (0..255) 或 0xRRGGBB
    uint32_t bg = 0;

    uint32_t codepoint() const { return content & 0x1FFFFFu; }
    int width() const { return static_cast<int>((content >> 30) & 0x3u); }
    bool isCombined() const { return (content & (1u << 29)) != 0; }
    bool isWideTrail() const { return (content & (1u << 28)) != 0; }

    TermColorMode fgMode() const { return static_cast<TermColorMode>((fg >> 30) & 0x3u); }
    uint32_t fgColor() const { return fg & 0xFFFFFFu; }
    bool isBold() const { return (fg & (1u << 29)) != 0; }
    bool isUnderline() const { return (fg & (1u << 28)) != 0; }
    bool isBlink() const { return (fg & (1u << 27)) != 0; }
    bool isInverse() const { return (fg & (1u << 26)) != 0; }
    bool isInvisible() const { return (fg & (1u << 25)) != 0; }
    bool isStrikethrough() const { return (fg & (1u << 24)) != 0; }

    TermColorMode bgMode() const { return static_cast<TermColorMode>((bg >> 30) & 0x3u); }
    uint32_t bgColor() const { return bg & 0xFFFFFFu; }
    bool isItalic() const { return (bg & (1u << 29)) != 0; }
    bool isDim() const { return (bg & (1u << 28)) != 0; }
    bool isOverline() const { return (bg & (1u << 27)) != 0; }
    bool isProtected() const { return (bg & (1u << 26)) != 0; }
    bool hasExtended() const { return (bg & (1u << 25)) != 0; }
};

struct ExtendedAttr {
    UnderlineStyle underlineStyle = UnderlineStyle::None;
    uint32_t underlineColor = 0;  // [31:30] TermColorMode | [23:0] color
    uint32_t oscLinkId = 0;       // 0 表示无链接
};

struct LineSparseData {
    std::unordered_map<uint16_t, std::u32string> combined;
    std::unordered_map<uint16_t, ExtendedAttr> extended;
};

struct TerminalLine {
    std::vector<Cell> cells;
    std::unique_ptr<LineSparseData> sparse;
    bool isWrapped = false;
    uint64_t version = 1;

    const std::u32string* findCombined(int col) const {
        if (!sparse) return nullptr;
        const auto it = sparse->combined.find(static_cast<uint16_t>(col));
        return it == sparse->combined.end() ? nullptr : &it->second;
    }
    const ExtendedAttr* findExtended(int col) const {
        if (!sparse) return nullptr;
        const auto it = sparse->extended.find(static_cast<uint16_t>(col));
        return it == sparse->extended.end() ? nullptr : &it->second;
    }

    // 最后一个非空白有效列（用于裁剪尾部空白与复制去尾空）
    int trimmedLength() const;
};

struct TerminalOptions {
    int cols = 80;
    int rows = 24;
    int scrollback = 5000;                          // 允许范围 [0, 100000]
    int tabStopWidth = 8;
    bool convertEol = false;                        // 日志模式可开启 \n -> \r\n
    bool allowOsc52Write = false;                   // 默认禁止远端静默写剪贴板
    bool alternateScroll = true;                    // AltBuffer 且未开鼠标追踪时滚轮映射为方向键
    bool kittyKeyboard = true;                      // 支持 Kitty 键盘增强协议栈 (CSI =/?/>/< u)
    size_t maxPendingBytes = 16u * 1024u * 1024u;   // 队列硬上限 16 MB
    size_t flowPauseBytes = 4u * 1024u * 1024u;     // 背压高水位 4 MB
    size_t flowResumeBytes = 512u * 1024u;          // 背压低水位 512 KB
};

struct TerminalSearchOptions {
    bool caseSensitive = false;
    bool wholeWord = false;
};

struct TerminalSearchResult {
    uint64_t seqLine = 0;
    int startCol = 0;
    int endCol = 0;  // 半开区间 [startCol, endCol)
};

struct TerminalStats {
    uint64_t bytesParsed = 0;
    uint64_t evictedLines = 0;
    size_t pendingBytes = 0;
    int totalLines = 0;
    int cols = 0;
    int rows = 0;
    bool inAltBuffer = false;
    bool synchronizedOutput = false;
    bool flowPaused = false;
};

enum class MouseAction : uint8_t { Down = 0, Up = 1, Move = 2, WheelUp = 3, WheelDown = 4 };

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
    // 可选双水位背压回调（true=暂停上游读取，false=恢复）
    void setFlowControlCallback(std::function<void(bool pause)> cb);

    // ---- 仅 UI 线程调用：消费队列并解析，单次最多消耗 budgetMs ----
    // 返回 true 表示队列仍有剩余字节，调用方需在下一帧继续 drain
    bool drain(double budgetMs = 10.0);
    void flushAllSync();

    void resize(int cols, int rows);
    void reset(bool hard = false);
    void clearScrollback();

    // ---- 输入侧编码（结果通过 onData 回调发往 PTY/远端） ----
    void sendUserText(std::wstring_view text);
    void sendPaste(std::wstring_view text);
    bool handleKeyDown(int vk, bool shift, bool ctrl, bool alt, bool repeat);
    bool handleMouse(MouseAction action, int button, int col, int row, bool shift, bool ctrl, bool alt);
    void notifyFocus(bool focused);

    // ---- 事件回调 ----
    void setOnData(std::function<void(std::string_view)> cb);
    void setOnTitleChange(std::function<void(std::wstring_view)> cb);
    void setOnBell(std::function<void()> cb);
    void setOnResize(std::function<void(int cols, int rows)> cb);
    void setOnClipboardWrite(std::function<void(std::wstring_view)> cb);

    // ---- 只读视图查询（单调递增绝对行号 seqLine，防止 scrollback 淘汰导致选区/视口漂移） ----
    int cols() const;
    int rows() const;
    int totalLines() const;
    uint64_t evictedLines() const;
    uint64_t baseSeqLine() const;
    uint64_t endSeqLine() const;
    int cursorX() const;
    int cursorY() const;
    bool cursorVisible() const;
    bool cursorBlinkFromVt() const;
    CursorShape cursorShapeFromVt() const;
    bool isAltBuffer() const;
    bool isMouseTrackingActive() const;
    bool isSynchronizedOutput() const;
    bool synchronizedOutputTimedOut(double nowMs) const;
    void expireSynchronizedOutput();
    uint64_t contentVersion() const;

    const TerminalLine* lineBySeq(uint64_t seqLine) const;
    std::wstring extractText(uint64_t startSeq, int startCol, uint64_t endSeq, int endCol, bool blockMode) const;
    std::wstring oscLinkUrl(uint32_t linkId) const;
    TerminalStats stats() const;

    // 滚动缓冲检索与 VT/纯文本导出（对应 xterm addon-search / addon-serialize）
    std::vector<TerminalSearchResult> search(std::wstring_view query, const TerminalSearchOptions& opt = {}) const;
    std::string serialize(bool includeScrollback = true, bool includeAnsi = true) const;

    // 动态配色同步与 OSC 4/10/11/12 覆写查询
    void setThemeRgb(uint32_t fgRgb, uint32_t bgRgb, uint32_t cursorRgb, const uint32_t* ansi16Rgb = nullptr);
    bool hasPaletteOverride(uint8_t index, uint32_t& outRgb) const;
    bool hasForegroundOverride(uint32_t& outRgb) const;
    bool hasBackgroundOverride(uint32_t& outRgb) const;
    bool hasCursorColorOverride(uint32_t& outRgb) const;

    // 解析器扩展钩子：按需判断 AltBuffer+无鼠标追踪时是否把滚轮映射为方向键
    bool alternateScrollEnabled() const;
    uint32_t kittyKeyboardFlags() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace el::terminal
