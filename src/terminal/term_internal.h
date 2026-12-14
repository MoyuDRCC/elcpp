// el_terminal 内部共享类型、Cell 位打包辅助、UTF-8 增量解码器与 VT500 状态机/缓冲声明。
#pragma once

#include "el/terminal/model.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::terminal::detail {

// ---- Cell 位域打包掩码 ----
inline constexpr uint32_t kCellWidthShift = 30u;
inline constexpr uint32_t kCellCombinedBit = 1u << 29;
inline constexpr uint32_t kCellWideTrailBit = 1u << 28;
inline constexpr uint32_t kCellCodepointMask = 0x1FFFFFu;

inline constexpr uint32_t kColorModeShift = 30u;
inline constexpr uint32_t kColorValueMask = 0xFFFFFFu;

inline constexpr uint32_t kFgBoldBit = 1u << 29;
inline constexpr uint32_t kFgUnderlineBit = 1u << 28;
inline constexpr uint32_t kFgBlinkBit = 1u << 27;
inline constexpr uint32_t kFgInverseBit = 1u << 26;
inline constexpr uint32_t kFgInvisibleBit = 1u << 25;
inline constexpr uint32_t kFgStrikeBit = 1u << 24;

inline constexpr uint32_t kBgItalicBit = 1u << 29;
inline constexpr uint32_t kBgDimBit = 1u << 28;
inline constexpr uint32_t kBgOverlineBit = 1u << 27;
inline constexpr uint32_t kBgProtectedBit = 1u << 26;
inline constexpr uint32_t kBgExtendedBit = 1u << 25;

struct TermAttr {
    uint32_t fg = 0;
    uint32_t bg = 0;
    ExtendedAttr ext{};

    void reset() {
        fg = 0;
        bg = 0;
        ext = ExtendedAttr{};
    }
    bool hasExtended() const {
        return ext.underlineStyle != UnderlineStyle::None || ext.underlineColor != 0 || ext.oscLinkId != 0;
    }
    uint32_t packedBg() const {
        return hasExtended() ? (bg | kBgExtendedBit) : (bg & ~kBgExtendedBit);
    }
};

inline Cell makeBlankCell(const TermAttr& attr) {
    Cell c{};
    // VT BCE（Background Color Erase）仅保留当前背景色，清除前景色、样式位与扩展属性标记
    c.fg = 0;
    c.bg = attr.bg & ~(kBgItalicBit | kBgDimBit | kBgOverlineBit | kBgProtectedBit | kBgExtendedBit);
    return c;
}

// ---- 编码辅助 ----
int wcwidth(uint32_t cp);
void appendUtf8(uint32_t cp, std::string& out);
std::string wideToUtf8(std::wstring_view w);
std::wstring utf8ToWide(std::string_view u8);

// 增量 UTF-8 → UTF-32 解码器：支持任意位置断包，非法字节序列替换为 U+FFFD
class Utf8Decoder {
public:
    void reset() {
        expected_ = 0;
        cp_ = 0;
        minCp_ = 0;
    }

    template <typename EmitFn>
    void feed(std::string_view bytes, EmitFn&& emit) {
        for (unsigned char b : bytes) {
            if (expected_ == 0) {
                if (b < 0x80u) {
                    emit(static_cast<uint32_t>(b));
                } else if ((b & 0xE0u) == 0xC0u) {
                    expected_ = 1;
                    cp_ = b & 0x1Fu;
                    minCp_ = 0x80u;
                } else if ((b & 0xF0u) == 0xE0u) {
                    expected_ = 2;
                    cp_ = b & 0x0Fu;
                    minCp_ = 0x800u;
                } else if ((b & 0xF8u) == 0xF0u) {
                    expected_ = 3;
                    cp_ = b & 0x07u;
                    minCp_ = 0x10000u;
                } else {
                    emit(0xFFFDu);
                }
            } else {
                if ((b & 0xC0u) == 0x80u) {
                    cp_ = (cp_ << 6) | (b & 0x3Fu);
                    if (--expected_ == 0) {
                        if (cp_ < minCp_ || cp_ > 0x10FFFFu || (cp_ >= 0xD800u && cp_ <= 0xDFFFu)) {
                            emit(0xFFFDu);
                        } else {
                            emit(cp_);
                        }
                    }
                } else {
                    // 当前残缺序列作废，发出替换符并重新按首字节解释当前字节
                    emit(0xFFFDu);
                    expected_ = 0;
                    if (b < 0x80u) {
                        emit(static_cast<uint32_t>(b));
                    } else if ((b & 0xE0u) == 0xC0u) {
                        expected_ = 1;
                        cp_ = b & 0x1Fu;
                        minCp_ = 0x80u;
                    } else if ((b & 0xF0u) == 0xE0u) {
                        expected_ = 2;
                        cp_ = b & 0x0Fu;
                        minCp_ = 0x800u;
                    } else if ((b & 0xF8u) == 0xF0u) {
                        expected_ = 3;
                        cp_ = b & 0x07u;
                        minCp_ = 0x10000u;
                    } else {
                        emit(0xFFFDu);
                    }
                }
            }
        }
    }

private:
    int expected_ = 0;
    uint32_t cp_ = 0;
    uint32_t minCp_ = 0;
};

// ---- CSI 参数表（支持 ':' 子参数，如 38:2:r:g:b 或 4:3） ----
struct CsiParams {
    static constexpr int kMaxParams = 32;
    static constexpr int kMaxSubParams = 32;

    int32_t params[kMaxParams]{};
    int16_t subOffset[kMaxParams]{};  // -1 表示无子参数
    uint8_t subCount[kMaxParams]{};
    int32_t subParams[kMaxSubParams]{};
    int count = 0;
    int totalSub = 0;
    int32_t current = -1;
    bool subActive = false;
    bool subDropped = false;

    void reset() {
        count = 0;
        totalSub = 0;
        current = -1;
        subActive = false;
        subDropped = false;
    }
    void pushDigit(int d) {
        if (current < 0) current = 0;
        if (current < 100000000) current = current * 10 + d;
    }
    void commitParam() {
        if (subActive) {
            commitSubParam();
            subActive = false;
            subDropped = false;
            return;
        }
        if (count < kMaxParams) {
            params[count] = current;
            subOffset[count] = -1;
            subCount[count] = 0;
            ++count;
        }
        current = -1;
    }
    void pushColon() {
        if (!subActive) {
            if (count < kMaxParams) {
                params[count] = current;
                subOffset[count] = static_cast<int16_t>(totalSub);
                subCount[count] = 0;
                ++count;
                subDropped = false;
            } else {
                subDropped = true;
            }
            subActive = true;
            current = -1;
        } else {
            commitSubParam();
        }
    }
    void commitSubParam() {
        if (!subDropped && count > 0 && count <= kMaxParams && totalSub < kMaxSubParams) {
            subParams[totalSub++] = current;
            ++subCount[count - 1];
        }
        current = -1;
    }
    void finalize() {
        if (current >= 0 || subActive || count > 0) {
            commitParam();
        }
    }
    int32_t get(int idx, int32_t def = 0) const {
        if (idx < 0 || idx >= count) return def;
        return params[idx] < 0 ? def : params[idx];
    }
    int32_t getSub(int idx, int subIdx, int32_t def = 0) const {
        if (idx < 0 || idx >= count || subIdx < 0 || subIdx >= subCount[idx]) return def;
        const int32_t v = subParams[subOffset[idx] + subIdx];
        return v < 0 ? def : v;
    }
};

// ---- VT500 状态机 ----
class VtSink {
public:
    virtual ~VtSink() = default;
    virtual void onPrint(const uint32_t* cps, size_t count) = 0;
    virtual void onExecute(uint8_t c0) = 0;
    virtual void onEscDispatch(uint8_t intermediate, uint8_t finalByte) = 0;
    virtual void onCsiDispatch(uint8_t prefix, uint8_t intermediate, uint8_t finalByte, const CsiParams& params) = 0;
    virtual void onOscDispatch(int ident, std::string_view payload) = 0;
    virtual void onDcsDispatch(uint8_t prefix, uint8_t intermediate, uint8_t finalByte, const CsiParams& params,
                               std::string_view payload) = 0;
};

class VtParser {
public:
    static constexpr size_t kMaxPayloadBytes = 1024u * 1024u;  // 1 MB OSC/DCS/APC 上限

    void reset();
    void parse(const uint32_t* codepoints, size_t count, VtSink& sink);

private:
    enum State : uint8_t {
        Ground = 0,
        Escape = 1,
        EscapeIntermediate = 2,
        CsiEntry = 3,
        CsiParam = 4,
        CsiIntermediate = 5,
        CsiIgnore = 6,
        DcsEntry = 7,
        DcsIntermediate = 8,
        DcsParam = 9,
        DcsPassthrough = 10,
        DcsIgnore = 11,
        OscString = 12,
        SosPmString = 13,
        ApcEntry = 14,
        ApcIntermediate = 15,
        ApcPassthrough = 16,
        StateCount = 17,
    };

    void dispatchOsc(VtSink& sink);

    State state_ = Ground;
    uint8_t intermediate_ = 0;
    uint8_t prefix_ = 0;
    uint8_t dcsFinal_ = 0;
    CsiParams params_{};
    std::string payload_;
    bool payloadOverflow_ = false;
};

// ---- 双缓冲与重排 ----
struct SavedCursor {
    int x = 0;
    int y = 0;
    TermAttr attr{};
    bool originMode = false;
    bool wraparoundMode = true;
    uint8_t g0Charset = 0;  // 0=ASCII, 1=DEC Special Graphics
    uint8_t g1Charset = 0;
    int gLevel = 0;
};

class TerminalBuffer {
public:
    TerminalBuffer(int cols, int rows, int maxScrollback);

    void reset(int cols, int rows, int maxScrollback);
    void clearScrollback();
    void resize(int newCols, int newRows, bool reflow, const TermAttr& fillAttr);

    int cols() const { return cols_; }
    int rows() const { return rows_; }
    int totalLines() const { return static_cast<int>(lines_.size()); }
    int baseY() const { return totalLines() > rows_ ? totalLines() - rows_ : 0; }
    uint64_t evictedLines() const { return evicted_; }

    TerminalLine& lineAt(int absRow);
    const TerminalLine& lineAt(int absRow) const;
    TerminalLine& screenLine(int row) { return lineAt(baseY() + row); }
    const TerminalLine& screenLine(int row) const { return lineAt(baseY() + row); }
    const TerminalLine* lineBySeq(uint64_t seqLine) const;

    void scrollUp(int top, int bottom, int count, const TermAttr& fillAttr, bool pushToHistory);
    void scrollDown(int top, int bottom, int count, const TermAttr& fillAttr);

    void setupTabStops(int fromCol = 0, int tabWidth = 8);
    int nextTabStop(int col) const;
    int prevTabStop(int col) const;
    void setTabStop(int col, bool on);
    void clearTabStops();

    int x = 0;
    int y = 0;
    int scrollTop = 0;
    int scrollBottom = 0;
    SavedCursor saved{};

private:
    TerminalLine makeBlankLine(const TermAttr& attr) const;
    void reflowSmaller(int newCols, const TermAttr& fillAttr);
    void reflowLarger(int newCols);

    int cols_ = 80;
    int rows_ = 24;
    int maxScrollback_ = 5000;
    uint64_t evicted_ = 0;
    std::deque<TerminalLine> lines_;
    std::vector<uint8_t> tabs_;
};

// ---- 终端核心状态机上下文（Executor 与 Model 共享） ----
struct TerminalCore final : VtSink {
    explicit TerminalCore(const TerminalOptions& opt);

    void writeBytes(std::string_view utf8Bytes);
    void reset(bool hard);
    void resize(int newCols, int newRows);

    TerminalBuffer& activeBuf() { return inAlt_ ? alt_ : normal_; }
    const TerminalBuffer& activeBuf() const { return inAlt_ ? alt_ : normal_; }
    uint64_t bumpVersion() { return ++version_; }

    // VtSink
    void onPrint(const uint32_t* cps, size_t count) override;
    void onExecute(uint8_t c0) override;
    void onEscDispatch(uint8_t intermediate, uint8_t finalByte) override;
    void onCsiDispatch(uint8_t prefix, uint8_t intermediate, uint8_t finalByte, const CsiParams& params) override;
    void onOscDispatch(int ident, std::string_view payload) override;
    void onDcsDispatch(uint8_t prefix, uint8_t intermediate, uint8_t finalByte, const CsiParams& params,
                       std::string_view payload) override;

    void handleDecPrivateMode(int mode, bool enable);
    void handleModeReport(int mode, bool ansi);
    void handleSgr(const CsiParams& params);
    void lineFeed();
    void reverseIndex();
    void eraseInDisplay(int mode, bool selective = false);
    void eraseInLine(int mode, bool selective = false);
    uint32_t internOscLink(std::string_view url);
    void emitReply(std::string_view bytes);

    uint32_t activeKittyFlags() const { return inAlt_ ? kittyAltFlags_ : kittyMainFlags_; }
    uint32_t& activeKittyFlagsRef() { return inAlt_ ? kittyAltFlags_ : kittyMainFlags_; }

    TerminalOptions opt;
    TerminalBuffer normal_;
    TerminalBuffer alt_;
    bool inAlt_ = false;

    TermAttr curAttr{};
    bool wrapPending_ = false;
    bool wraparoundMode_ = true;
    bool insertMode_ = false;
    bool originMode_ = false;
    bool appCursorMode_ = false;
    bool appKeypadMode_ = false;
    bool bracketedPaste_ = false;
    bool focusEvents_ = false;
    bool synchronizedOutput_ = false;
    bool alternateScroll_ = true;
    bool cursorVisible_ = true;
    bool cursorBlinkVt_ = true;
    CursorShape cursorShapeVt_ = CursorShape::Block;

    uint32_t lastPrintedCp_ = 0;  // REP (CSI b) 重复上一打印字符

    // Kitty 键盘协议（主/备双屏独立标志与栈，上限各 16 层）
    uint32_t kittyMainFlags_ = 0;
    uint32_t kittyAltFlags_ = 0;
    std::vector<uint32_t> kittyMainStack_;
    std::vector<uint32_t> kittyAltStack_;

    // 动态颜色（由主题同步 + OSC 4/10/11/12 覆写）
    uint32_t themeFgRgb_ = 0xE5E7EBu;
    uint32_t themeBgRgb_ = 0x14161Bu;
    uint32_t themeCursorRgb_ = 0xE5E7EBu;
    std::array<uint32_t, 256> defaultPaletteRgb_{};
    bool hasFgOverride_ = false;
    bool hasBgOverride_ = false;
    bool hasCursorOverride_ = false;
    uint32_t fgOverrideRgb_ = 0;
    uint32_t bgOverrideRgb_ = 0;
    uint32_t cursorOverrideRgb_ = 0;
    std::array<bool, 256> paletteOverridden_{};
    std::array<uint32_t, 256> paletteOverrideRgb_{};

    enum class MouseProtocol : uint8_t { None = 0, X10 = 1, Normal = 2, Button = 3, Any = 4 };
    MouseProtocol mouseProtocol_ = MouseProtocol::None;
    bool mouseSgr_ = false;

    uint8_t g0Charset_ = 0;  // 0=ASCII, 1=DEC Special Graphics
    uint8_t g1Charset_ = 0;
    int gLevel_ = 0;

    std::vector<std::wstring> oscLinks_;  // 1-based id -> url（index 0 未使用）
    std::unordered_map<std::string, uint32_t> oscLinkLookup_;

    Utf8Decoder utf8_;
    VtParser parser_;
    std::vector<uint32_t> decodeScratch_;
    uint64_t bytesParsed_ = 0;
    uint64_t version_ = 1;

    std::function<void(std::string_view)> onData;
    std::function<void(std::wstring_view)> onTitleChange;
    std::function<void()> onBell;
    std::function<void(int, int)> onResize;
    std::function<void(std::wstring_view)> onClipboardWrite;
};

// 键盘与鼠标编码
bool encodeKeyDown(const TerminalCore& core, int vk, bool shift, bool ctrl, bool alt, std::string& out);
bool encodeMouse(const TerminalCore& core, MouseAction action, int button, int col, int row, bool shift, bool ctrl,
                 bool alt, std::string& out);

}  // namespace el::terminal::detail
