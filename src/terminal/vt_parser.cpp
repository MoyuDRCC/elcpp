// VT500 转义序列解析器：采用静态查表驱动，单码点 O(1) 完成状态转移与动作分发（对齐 xterm.js）。
#include "term_internal.h"

#include <cstdlib>

namespace el::terminal::detail {
namespace {

enum Action : uint8_t {
    ActIgnore = 0,
    ActError = 1,
    ActPrint = 2,
    ActExecute = 3,
    ActClear = 4,
    ActCollect = 5,
    ActParam = 6,
    ActEscDispatch = 7,
    ActCsiDispatch = 8,
    ActOscStart = 9,
    ActOscPut = 10,
    ActOscEnd = 11,
    ActDcsHook = 12,
    ActDcsPut = 13,
    ActDcsUnhook = 14,
    ActApcStart = 15,
    ActApcPut = 16,
    ActApcEnd = 17,
};

// 状态索引：0..16（与 VtParser::State 对应），码点映射区间 0..160（>=0xA0 归并到 0xA0 作为非 ASCII 可打印）
constexpr uint32_t kNonAsciiSlot = 0xA0u;
constexpr size_t kTableCols = 161u;
constexpr size_t kStateCount = 17u;

constexpr uint16_t pack(Action act, uint8_t nextState) {
    return static_cast<uint16_t>((static_cast<uint16_t>(act) << 8) | nextState);
}

struct TableData {
    uint16_t cells[kStateCount * kTableCols]{};
};

constexpr TableData buildVt500Table() {
    TableData t{};
    auto set = [&](uint8_t s, uint32_t lo, uint32_t hi, Action a, uint8_t ns) {
        for (uint32_t c = lo; c <= hi && c < kTableCols; ++c) {
            t.cells[s * kTableCols + c] = pack(a, ns);
        }
    };
    auto setOne = [&](uint8_t s, uint32_t c, Action a, uint8_t ns) {
        if (c < kTableCols) t.cells[s * kTableCols + c] = pack(a, ns);
    };

    // 默认全部为 Ignore -> Ground，再按标准 VT500 规则填充
    for (uint8_t s = 0; s < kStateCount; ++s) {
        set(s, 0, kTableCols - 1, ActError, 0);
    }

    // Ground = 0, Escape = 1, EscapeIntermediate = 2, CsiEntry = 3, CsiParam = 4,
    // CsiIntermediate = 5, CsiIgnore = 6, DcsEntry = 7, DcsIntermediate = 8,
    // DcsParam = 9, DcsPassthrough = 10, DcsIgnore = 11, OscString = 12,
    // SosPmString = 13, ApcEntry = 14, ApcIntermediate = 15, ApcPassthrough = 16

    // 可打印字符（含非 ASCII 槽 0xA0）
    set(0, 0x20, 0x7E, ActPrint, 0);
    setOne(0, kNonAsciiSlot, ActPrint, 0);

    // 全局 Anywhere 规则
    for (uint8_t s = 0; s < kStateCount; ++s) {
        setOne(s, 0x18, ActExecute, 0);  // CAN
        setOne(s, 0x1A, ActExecute, 0);  // SUB
        set(s, 0x80, 0x8F, ActExecute, 0);
        set(s, 0x91, 0x97, ActExecute, 0);
        setOne(s, 0x99, ActExecute, 0);
        setOne(s, 0x9A, ActExecute, 0);
        setOne(s, 0x9C, ActIgnore, 0);   // ST
        setOne(s, 0x1B, ActClear, 1);    // ESC
        setOne(s, 0x9D, ActOscStart, 12); // OSC
        setOne(s, 0x98, ActIgnore, 13);   // SOS
        setOne(s, 0x9E, ActIgnore, 13);   // PM
        setOne(s, 0x9F, ActClear, 14);    // APC
        setOne(s, 0x9B, ActClear, 3);     // CSI
        setOne(s, 0x90, ActClear, 7);     // DCS
    }

    auto setExec = [&](uint8_t s, Action a, uint8_t ns) {
        set(s, 0x00, 0x17, a, ns);
        setOne(s, 0x19, a, ns);
        set(s, 0x1C, 0x1F, a, ns);
    };

    setExec(0, ActExecute, 0);
    setExec(1, ActExecute, 1);
    setOne(1, 0x7F, ActIgnore, 1);
    setExec(2, ActExecute, 2);
    setOne(2, 0x7F, ActIgnore, 2);
    setExec(3, ActExecute, 3);
    setOne(3, 0x7F, ActIgnore, 3);
    setExec(4, ActExecute, 4);
    setOne(4, 0x7F, ActIgnore, 4);
    setExec(5, ActExecute, 5);
    setOne(5, 0x7F, ActIgnore, 5);
    setExec(6, ActExecute, 6);
    setOne(6, 0x7F, ActIgnore, 6);

    // Escape (1)
    set(1, 0x20, 0x2F, ActCollect, 2);
    set(1, 0x30, 0x4F, ActEscDispatch, 0);
    setOne(1, 0x50, ActClear, 7);        // DCS
    set(1, 0x51, 0x57, ActEscDispatch, 0);
    setOne(1, 0x58, ActIgnore, 13);      // SOS
    setOne(1, 0x59, ActEscDispatch, 0);
    setOne(1, 0x5A, ActEscDispatch, 0);
    setOne(1, 0x5B, ActClear, 3);        // CSI
    setOne(1, 0x5C, ActEscDispatch, 0);
    setOne(1, 0x5D, ActOscStart, 12);    // OSC
    setOne(1, 0x5E, ActIgnore, 13);      // PM
    setOne(1, 0x5F, ActClear, 14);       // APC
    set(1, 0x60, 0x7E, ActEscDispatch, 0);

    // EscapeIntermediate (2)
    set(2, 0x20, 0x2F, ActCollect, 2);
    set(2, 0x30, 0x7E, ActEscDispatch, 0);

    // CsiEntry (3)
    set(3, 0x20, 0x2F, ActCollect, 5);
    set(3, 0x30, 0x3B, ActParam, 4);
    set(3, 0x3C, 0x3F, ActCollect, 4);
    set(3, 0x40, 0x7E, ActCsiDispatch, 0);

    // CsiParam (4)
    set(4, 0x20, 0x2F, ActCollect, 5);
    set(4, 0x30, 0x3B, ActParam, 4);
    set(4, 0x3C, 0x3F, ActIgnore, 6);
    set(4, 0x40, 0x7E, ActCsiDispatch, 0);

    // CsiIntermediate (5)
    set(5, 0x20, 0x2F, ActCollect, 5);
    set(5, 0x30, 0x3F, ActIgnore, 6);
    set(5, 0x40, 0x7E, ActCsiDispatch, 0);

    // CsiIgnore (6)
    set(6, 0x20, 0x3F, ActIgnore, 6);
    set(6, 0x40, 0x7E, ActIgnore, 0);

    // OSC (12)：0x7F 忽略；CAN/SUB 继承 Anywhere 规则中止并不派发
    setExec(12, ActIgnore, 12);
    set(12, 0x20, 0x7E, ActOscPut, 12);
    setOne(12, 0x7F, ActIgnore, 12);
    setOne(12, kNonAsciiSlot, ActOscPut, 12);
    setOne(12, 0x07, ActOscEnd, 0);   // BEL 终止
    setOne(12, 0x9C, ActOscEnd, 0);   // ST 终止
    setOne(12, 0x1B, ActOscEnd, 1);   // ESC \（先结束 OSC 并进入 Escape）

    // SOS/PM (13)
    setExec(13, ActIgnore, 13);
    set(13, 0x20, 0x7F, ActIgnore, 13);
    setOne(13, kNonAsciiSlot, ActIgnore, 13);

    // DCS (7..11)
    setExec(7, ActIgnore, 7);
    setOne(7, 0x7F, ActIgnore, 7);
    set(7, 0x20, 0x2F, ActCollect, 8);
    set(7, 0x30, 0x3B, ActParam, 9);
    set(7, 0x3C, 0x3F, ActCollect, 9);
    set(7, 0x40, 0x7E, ActDcsHook, 10);

    setExec(8, ActIgnore, 8);
    setOne(8, 0x7F, ActIgnore, 8);
    set(8, 0x20, 0x2F, ActCollect, 8);
    set(8, 0x30, 0x3F, ActIgnore, 11);
    set(8, 0x40, 0x7E, ActDcsHook, 10);

    setExec(9, ActIgnore, 9);
    setOne(9, 0x7F, ActIgnore, 9);
    set(9, 0x20, 0x2F, ActCollect, 8);
    set(9, 0x30, 0x3B, ActParam, 9);
    set(9, 0x3C, 0x3F, ActIgnore, 11);
    set(9, 0x40, 0x7E, ActDcsHook, 10);

    set(10, 0x00, 0x17, ActDcsPut, 10);
    setOne(10, 0x19, ActDcsPut, 10);
    set(10, 0x1C, 0x7E, ActDcsPut, 10);
    setOne(10, kNonAsciiSlot, ActDcsPut, 10);
    setOne(10, 0x7F, ActIgnore, 10);
    setOne(10, 0x1B, ActDcsUnhook, 1);
    setOne(10, 0x9C, ActDcsUnhook, 0);

    setExec(11, ActIgnore, 11);
    set(11, 0x20, 0x3F, ActIgnore, 11);
    set(11, 0x40, 0x7E, ActIgnore, 10);

    // APC (14..16)
    setExec(14, ActIgnore, 14);
    setOne(14, 0x7F, ActIgnore, 14);
    set(14, 0x20, 0x2F, ActCollect, 15);
    set(14, 0x30, 0x7E, ActApcStart, 16);
    setExec(15, ActIgnore, 15);
    setOne(15, 0x7F, ActIgnore, 15);
    set(15, 0x20, 0x2F, ActCollect, 15);
    set(15, 0x30, 0x7E, ActApcStart, 16);
    setExec(16, ActIgnore, 16);
    set(16, 0x08, 0x0D, ActApcPut, 16);
    set(16, 0x20, 0x7E, ActApcPut, 16);
    setOne(16, kNonAsciiSlot, ActApcPut, 16);
    setOne(16, 0x1B, ActApcEnd, 1);
    setOne(16, 0x9C, ActApcEnd, 0);

    return t;
}

constexpr TableData kVt500Table = buildVt500Table();

}  // namespace

void VtParser::reset() {
    state_ = Ground;
    intermediate_ = 0;
    prefix_ = 0;
    dcsFinal_ = 0;
    params_.reset();
    payload_.clear();
    payloadOverflow_ = false;
}

void VtParser::dispatchOsc(VtSink& sink) {
    if (payloadOverflow_) {
        payload_.clear();
        payloadOverflow_ = false;
        return;
    }
    const size_t semi = payload_.find(';');
    const std::string_view head = (semi == std::string::npos) ? std::string_view(payload_)
                                                              : std::string_view(payload_).substr(0, semi);
    const std::string_view data = (semi == std::string::npos) ? std::string_view()
                                                              : std::string_view(payload_).substr(semi + 1);
    int ident = -1;
    if (!head.empty()) {
        int acc = 0;
        bool valid = true;
        for (char ch : head) {
            if (ch < '0' || ch > '9') {
                valid = false;
                break;
            }
            if (acc < 100000) acc = acc * 10 + (ch - '0');
        }
        if (valid) ident = acc;
    }
    if (ident >= 0) sink.onOscDispatch(ident, data);
    payload_.clear();
}

void VtParser::parse(const uint32_t* codepoints, size_t count, VtSink& sink) {
    size_t printStart = count;
    auto flushPrint = [&](size_t endIdx) {
        if (printStart < endIdx) {
            sink.onPrint(codepoints + printStart, endIdx - printStart);
            printStart = count;
        }
    };
    for (size_t i = 0; i < count; ++i) {
        const uint32_t cp = codepoints[i];
        // 热路径优化：Ground 状态下连续可打印字符零拷贝直通切片
        if (state_ == Ground && ((cp >= 0x20u && cp != 0x7Fu && cp < 0x80u) || cp >= 0xA0u)) {
            if (printStart == count) printStart = i;
            continue;
        }
        const uint32_t slot = cp >= 0xA0u ? kNonAsciiSlot : cp;
        const uint16_t transition = kVt500Table.cells[static_cast<size_t>(state_) * kTableCols + slot];
        const Action act = static_cast<Action>(transition >> 8);
        const State next = static_cast<State>(transition & 0xFFu);

        switch (act) {
            case ActPrint:
                if (printStart == count) printStart = i;
                break;
            case ActExecute:
                flushPrint(i);
                sink.onExecute(static_cast<uint8_t>(cp));
                break;
            case ActClear:
                flushPrint(i);
                intermediate_ = 0;
                prefix_ = 0;
                params_.reset();
                payload_.clear();
                payloadOverflow_ = false;
                break;
            case ActCollect:
                flushPrint(i);
                if (cp >= 0x3Cu && cp <= 0x3Fu) prefix_ = static_cast<uint8_t>(cp);
                else intermediate_ = static_cast<uint8_t>(cp);
                break;
            case ActParam:
                flushPrint(i);
                if (cp == ';') params_.commitParam();
                else if (cp == ':') params_.pushColon();
                else params_.pushDigit(static_cast<int>(cp - '0'));
                break;
            case ActEscDispatch:
                flushPrint(i);
                sink.onEscDispatch(intermediate_, static_cast<uint8_t>(cp));
                break;
            case ActCsiDispatch:
                flushPrint(i);
                params_.finalize();
                sink.onCsiDispatch(prefix_, intermediate_, static_cast<uint8_t>(cp), params_);
                break;
            case ActOscStart:
                flushPrint(i);
                payload_.clear();
                payloadOverflow_ = false;
                break;
            case ActOscPut:
                if (!payloadOverflow_) {
                    if (payload_.size() + 4 > kMaxPayloadBytes) {
                        payload_.clear();
                        payloadOverflow_ = true;
                    } else {
                        appendUtf8(cp, payload_);
                    }
                }
                break;
            case ActOscEnd:
                flushPrint(i);
                dispatchOsc(sink);
                break;
            case ActDcsHook:
                flushPrint(i);
                params_.finalize();
                dcsFinal_ = static_cast<uint8_t>(cp);
                payload_.clear();
                payloadOverflow_ = false;
                break;
            case ActDcsPut:
                if (!payloadOverflow_) {
                    if (payload_.size() + 4 > kMaxPayloadBytes) {
                        payload_.clear();
                        payloadOverflow_ = true;
                    } else {
                        appendUtf8(cp, payload_);
                    }
                }
                break;
            case ActDcsUnhook:
                flushPrint(i);
                if (!payloadOverflow_) {
                    sink.onDcsDispatch(prefix_, intermediate_, dcsFinal_, params_, payload_);
                }
                dcsFinal_ = 0;
                payload_.clear();
                payloadOverflow_ = false;
                break;
            case ActApcStart:
            case ActApcEnd:
                flushPrint(i);
                payload_.clear();
                payloadOverflow_ = false;
                break;
            case ActApcPut:
                break;
            case ActIgnore:
            case ActError:
            default:
                flushPrint(i);
                break;
        }
        state_ = next;
    }
    flushPrint(count);
}

}  // namespace el::terminal::detail
