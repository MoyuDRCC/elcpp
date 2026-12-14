// TerminalModel 门面：线程安全输入队列、双水位背压、时间片解析、同步输出超时保护与选区文本提取。
#include "term_internal.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>

namespace el::terminal {
namespace {

double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

struct TerminalModel::Impl {
    explicit Impl(const TerminalOptions& opt) : core(opt) {}

    detail::TerminalCore core;

    std::mutex queueMutex;
    std::deque<std::string> pending;
    size_t pendingBytes = 0;
    bool flowPaused = false;
    bool queueOverflowed = false;
    bool recentUserInput = false;
    std::function<void()> wakeCb;
    std::function<void(bool)> flowCb;

    bool prevSync = false;
    double syncStartMs = 0.0;

    void updateFlowControlLocked(std::function<void(bool)>& cbOut, bool& callOut, bool& valOut) {
        callOut = false;
        if (!flowCb) return;
        if (!flowPaused && pendingBytes >= core.opt.flowPauseBytes) {
            flowPaused = true;
            cbOut = flowCb;
            callOut = true;
            valOut = true;
        } else if (flowPaused && pendingBytes <= core.opt.flowResumeBytes) {
            flowPaused = false;
            cbOut = flowCb;
            callOut = true;
            valOut = false;
        }
    }
};

TerminalModel::TerminalModel(const TerminalOptions& opt) : impl_(std::make_unique<Impl>(opt)) {}
TerminalModel::~TerminalModel() = default;

void TerminalModel::write(std::string_view utf8Bytes) {
    if (utf8Bytes.empty()) return;
    std::function<void()> wake;
    std::function<void(bool)> flowCb;
    bool callFlow = false;
    bool flowPause = false;
    bool dropped = false;

    {
        std::lock_guard<std::mutex> lock(impl_->queueMutex);
        const bool wasEmpty = impl_->pending.empty();
        if (impl_->pendingBytes + utf8Bytes.size() > impl_->core.opt.maxPendingBytes) {
            // 远端无背压触及硬上限：丢弃最旧数据块，并在 drain 首步强制复位解析器至 GROUND
            while (!impl_->pending.empty() &&
                   impl_->pendingBytes + utf8Bytes.size() > impl_->core.opt.maxPendingBytes) {
                impl_->pendingBytes -= impl_->pending.front().size();
                impl_->pending.pop_front();
                dropped = true;
            }
        }
        if (utf8Bytes.size() <= impl_->core.opt.maxPendingBytes) {
            // 将超大单次写入拆成 <= 64 KB 子块，确保 drain(budgetMs) 严格遵循单帧时间片上限
            constexpr size_t kWriteSliceBytes = 65536u;
            for (size_t off = 0; off < utf8Bytes.size(); off += kWriteSliceBytes) {
                const size_t len = std::min(kWriteSliceBytes, utf8Bytes.size() - off);
                impl_->pending.emplace_back(utf8Bytes.substr(off, len));
            }
            impl_->pendingBytes += utf8Bytes.size();
        } else {
            // 单次写入即超过硬上限：整块丢弃并强制下次 drain 复位解析器至 GROUND
            dropped = true;
        }
        if (dropped) {
            impl_->queueOverflowed = true;
        }
        if (wasEmpty && !impl_->pending.empty()) {
            wake = impl_->wakeCb;
        }
        impl_->updateFlowControlLocked(flowCb, callFlow, flowPause);
    }

    if (callFlow && flowCb) flowCb(flowPause);
    if (wake) wake();
}

void TerminalModel::setWakeCallback(std::function<void()> wakeCb) {
    bool triggerNow = false;
    std::function<void()> cbCopy;
    {
        std::lock_guard<std::mutex> lock(impl_->queueMutex);
        impl_->wakeCb = std::move(wakeCb);
        if (!impl_->pending.empty() && impl_->wakeCb) {
            triggerNow = true;
            cbCopy = impl_->wakeCb;
        }
    }
    if (triggerNow && cbCopy) cbCopy();
}

void TerminalModel::setFlowControlCallback(std::function<void(bool pause)> cb) {
    std::lock_guard<std::mutex> lock(impl_->queueMutex);
    impl_->flowCb = std::move(cb);
}

bool TerminalModel::drain(double budgetMs) {
    const double start = nowMs();
    bool hasMore = false;
    std::vector<std::string> batch;

    for (;;) {
        batch.clear();
        std::function<void(bool)> flowCb;
        bool callFlow = false;
        bool flowPause = false;
        bool needResetParser = false;
        {
            std::lock_guard<std::mutex> lock(impl_->queueMutex);
            needResetParser = std::exchange(impl_->queueOverflowed, false);
            // 每次取出 1 个 <= 64 KB 分片，保证高分辨率检查 budgetMs
            if (!impl_->pending.empty()) {
                impl_->pendingBytes -= impl_->pending.front().size();
                batch.push_back(std::move(impl_->pending.front()));
                impl_->pending.pop_front();
            }
            hasMore = !impl_->pending.empty();
            impl_->updateFlowControlLocked(flowCb, callFlow, flowPause);
        }
        if (needResetParser) {
            impl_->core.parser_.reset();
            impl_->core.utf8_.reset();
        }
        if (callFlow && flowCb) flowCb(flowPause);
        if (batch.empty()) break;

        for (const std::string& chunk : batch) {
            impl_->core.writeBytes(chunk);
        }
        if (!hasMore) break;
        if (budgetMs > 0.0 && (nowMs() - start) >= budgetMs) break;
    }

    // 跟踪同步输出进入时刻（用于 200ms 超时保护）
    const bool syncNow = impl_->core.synchronizedOutput_;
    if (syncNow && !impl_->prevSync) {
        impl_->syncStartMs = nowMs();
    }
    impl_->prevSync = syncNow;

    impl_->recentUserInput = false;
    return hasMore;
}

void TerminalModel::flushAllSync() {
    drain(0.0);
}

void TerminalModel::resize(int cols, int rows) { impl_->core.resize(cols, rows); }
void TerminalModel::reset(bool hard) { impl_->core.reset(hard); }

void TerminalModel::clearScrollback() {
    impl_->core.normal_.clearScrollback();
    impl_->core.bumpVersion();
}

void TerminalModel::sendUserText(std::wstring_view text) {
    if (text.empty()) return;
    impl_->recentUserInput = true;
    impl_->core.emitReply(detail::wideToUtf8(text));
}

void TerminalModel::sendPaste(std::wstring_view text) {
    if (text.empty()) return;
    std::string utf8 = detail::wideToUtf8(text);
    if (impl_->core.bracketedPaste_) {
        // 防粘贴注入逃逸：移除文本中任何自带的 \x1b[201~
        constexpr std::string_view kEndMarker = "\x1b[201~";
        size_t pos = 0;
        while ((pos = utf8.find(kEndMarker, pos)) != std::string::npos) {
            utf8.erase(pos, kEndMarker.size());
        }
        std::string wrapped;
        wrapped.reserve(utf8.size() + 16);
        wrapped.append("\x1b[200~");
        wrapped.append(utf8);
        wrapped.append("\x1b[201~");
        impl_->core.emitReply(wrapped);
    } else {
        // 换行规范化：\r\n / \n -> \r
        std::string norm;
        norm.reserve(utf8.size());
        for (size_t i = 0; i < utf8.size(); ++i) {
            if (utf8[i] == '\r') {
                norm.push_back('\r');
                if (i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
            } else if (utf8[i] == '\n') {
                norm.push_back('\r');
            } else {
                norm.push_back(utf8[i]);
            }
        }
        impl_->core.emitReply(norm);
    }
}

bool TerminalModel::handleKeyDown(int vk, bool shift, bool ctrl, bool alt, bool repeat) {
    (void)repeat;
    std::string seq;
    if (!detail::encodeKeyDown(impl_->core, vk, shift, ctrl, alt, seq)) return false;
    impl_->recentUserInput = true;
    impl_->core.emitReply(seq);
    return true;
}

bool TerminalModel::handleMouse(MouseAction action, int button, int col, int row, bool shift, bool ctrl, bool alt) {
    std::string seq;
    if (!detail::encodeMouse(impl_->core, action, button, col, row, shift, ctrl, alt, seq)) return false;
    impl_->core.emitReply(seq);
    return true;
}

void TerminalModel::notifyFocus(bool focused) {
    if (!impl_->core.focusEvents_) return;
    impl_->core.emitReply(focused ? "\x1b[I" : "\x1b[O");
}

void TerminalModel::setOnData(std::function<void(std::string_view)> cb) { impl_->core.onData = std::move(cb); }
void TerminalModel::setOnTitleChange(std::function<void(std::wstring_view)> cb) {
    impl_->core.onTitleChange = std::move(cb);
}
void TerminalModel::setOnBell(std::function<void()> cb) { impl_->core.onBell = std::move(cb); }
void TerminalModel::setOnResize(std::function<void(int cols, int rows)> cb) { impl_->core.onResize = std::move(cb); }
void TerminalModel::setOnClipboardWrite(std::function<void(std::wstring_view)> cb) {
    impl_->core.onClipboardWrite = std::move(cb);
}

int TerminalModel::cols() const { return impl_->core.activeBuf().cols(); }
int TerminalModel::rows() const { return impl_->core.activeBuf().rows(); }
int TerminalModel::totalLines() const { return impl_->core.activeBuf().totalLines(); }
uint64_t TerminalModel::evictedLines() const { return impl_->core.activeBuf().evictedLines(); }
uint64_t TerminalModel::baseSeqLine() const {
    const auto& b = impl_->core.activeBuf();
    return b.evictedLines() + static_cast<uint64_t>(b.baseY());
}
uint64_t TerminalModel::endSeqLine() const {
    const auto& b = impl_->core.activeBuf();
    return b.evictedLines() + static_cast<uint64_t>(b.totalLines());
}
int TerminalModel::cursorX() const { return impl_->core.activeBuf().x; }
int TerminalModel::cursorY() const { return impl_->core.activeBuf().y; }
bool TerminalModel::cursorVisible() const { return impl_->core.cursorVisible_; }
bool TerminalModel::cursorBlinkFromVt() const { return impl_->core.cursorBlinkVt_; }
CursorShape TerminalModel::cursorShapeFromVt() const { return impl_->core.cursorShapeVt_; }
bool TerminalModel::isAltBuffer() const { return impl_->core.inAlt_; }
bool TerminalModel::isMouseTrackingActive() const {
    return impl_->core.mouseProtocol_ != detail::TerminalCore::MouseProtocol::None;
}
bool TerminalModel::isSynchronizedOutput() const { return impl_->core.synchronizedOutput_; }
bool TerminalModel::synchronizedOutputTimedOut(double curMs) const {
    return impl_->core.synchronizedOutput_ && (curMs - impl_->syncStartMs) >= 200.0;
}
void TerminalModel::expireSynchronizedOutput() {
    impl_->core.synchronizedOutput_ = false;
    impl_->prevSync = false;
}
uint64_t TerminalModel::contentVersion() const { return impl_->core.version_; }
bool TerminalModel::alternateScrollEnabled() const { return impl_->core.alternateScroll_; }
uint32_t TerminalModel::kittyKeyboardFlags() const { return impl_->core.activeKittyFlags(); }

void TerminalModel::setThemeRgb(uint32_t fgRgb, uint32_t bgRgb, uint32_t cursorRgb, const uint32_t* ansi16Rgb) {
    impl_->core.themeFgRgb_ = fgRgb & 0xFFFFFFu;
    impl_->core.themeBgRgb_ = bgRgb & 0xFFFFFFu;
    impl_->core.themeCursorRgb_ = cursorRgb & 0xFFFFFFu;
    if (ansi16Rgb) {
        for (int i = 0; i < 16; ++i) {
            impl_->core.defaultPaletteRgb_[static_cast<size_t>(i)] = ansi16Rgb[i] & 0xFFFFFFu;
        }
    }
}

bool TerminalModel::hasPaletteOverride(uint8_t index, uint32_t& outRgb) const {
    if (!impl_->core.paletteOverridden_[index]) return false;
    outRgb = impl_->core.paletteOverrideRgb_[index];
    return true;
}

bool TerminalModel::hasForegroundOverride(uint32_t& outRgb) const {
    if (!impl_->core.hasFgOverride_) return false;
    outRgb = impl_->core.fgOverrideRgb_;
    return true;
}

bool TerminalModel::hasBackgroundOverride(uint32_t& outRgb) const {
    if (!impl_->core.hasBgOverride_) return false;
    outRgb = impl_->core.bgOverrideRgb_;
    return true;
}

bool TerminalModel::hasCursorColorOverride(uint32_t& outRgb) const {
    if (!impl_->core.hasCursorOverride_) return false;
    outRgb = impl_->core.cursorOverrideRgb_;
    return true;
}

std::vector<TerminalSearchResult> TerminalModel::search(std::wstring_view query,
                                                        const TerminalSearchOptions& opt) const {
    std::vector<TerminalSearchResult> results;
    if (query.empty()) return results;

    auto fold = [caseSens = opt.caseSensitive](wchar_t ch) -> wchar_t {
        if (caseSens) return ch;
        if (ch >= L'A' && ch <= L'Z') return static_cast<wchar_t>(ch - L'A' + L'a');
        return ch;
    };
    auto isWordBound = [](wchar_t ch) -> bool {
        if (ch == L'_' || (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z')) {
            return false;
        }
        return static_cast<uint32_t>(ch) < 0x80u;
    };

    std::wstring needle;
    needle.reserve(query.size());
    for (wchar_t ch : query) needle.push_back(fold(ch));

    const uint64_t minSeq = evictedLines();
    const uint64_t endSeq = endSeqLine();
    std::wstring rowText;
    std::vector<int> charToCol;

    for (uint64_t seq = minSeq; seq < endSeq; ++seq) {
        const TerminalLine* line = lineBySeq(seq);
        if (!line) continue;
        const int trimmed = line->trimmedLength();
        if (trimmed <= 0) continue;

        rowText.clear();
        charToCol.clear();
        for (int c = 0; c < trimmed; ++c) {
            const Cell& cell = line->cells[static_cast<size_t>(c)];
            if (cell.isWideTrail()) continue;
            const uint32_t cp = cell.codepoint();
            const wchar_t wc = cp == 0 ? L' ' : static_cast<wchar_t>(cp <= 0xFFFFu ? cp : 0xFFFDu);
            rowText.push_back(fold(wc));
            charToCol.push_back(c);
        }
        if (rowText.size() < needle.size()) continue;

        size_t pos = 0;
        while ((pos = rowText.find(needle, pos)) != std::wstring::npos) {
            const size_t endPos = pos + needle.size();
            bool ok = true;
            if (opt.wholeWord) {
                if (pos > 0 && !isWordBound(rowText[pos - 1])) ok = false;
                if (endPos < rowText.size() && !isWordBound(rowText[endPos])) ok = false;
            }
            if (ok) {
                const int cStart = charToCol[pos];
                const int lastIdx = static_cast<int>(endPos - 1);
                const int lastCol = charToCol[static_cast<size_t>(lastIdx)];
                const int lastW = std::max(1, line->cells[static_cast<size_t>(lastCol)].width());
                results.push_back(TerminalSearchResult{ seq, cStart, lastCol + lastW });
            }
            pos += std::max<size_t>(1u, needle.size());
        }
    }
    return results;
}

std::string TerminalModel::serialize(bool includeScrollback, bool includeAnsi) const {
    const uint64_t startSeq = includeScrollback ? evictedLines() : baseSeqLine();
    const uint64_t endSeq = endSeqLine();
    std::string out;
    if (endSeq <= startSeq) return out;

    uint32_t lastFg = 0;
    uint32_t lastBg = 0;
    bool hasPrevStyle = false;

    for (uint64_t seq = startSeq; seq < endSeq; ++seq) {
        const TerminalLine* line = lineBySeq(seq);
        if (!line) continue;
        const int trimmed = line->trimmedLength();
        for (int c = 0; c < trimmed; ++c) {
            const Cell& cell = line->cells[static_cast<size_t>(c)];
            if (cell.isWideTrail()) continue;
            if (includeAnsi && (!hasPrevStyle || cell.fg != lastFg || cell.bg != lastBg)) {
                out.append("\x1b[0");
                if (cell.isBold()) out.append(";1");
                if (cell.isDim()) out.append(";2");
                if (cell.isItalic()) out.append(";3");
                if (cell.isUnderline()) out.append(";4");
                if (cell.isBlink()) out.append(";5");
                if (cell.isInverse()) out.append(";7");
                if (cell.isInvisible()) out.append(";8");
                if (cell.isStrikethrough()) out.append(";9");
                if (cell.fgMode() == TermColorMode::Palette16) {
                    const uint32_t idx = cell.fgColor() & 0xFu;
                    out.append(";" + std::to_string(idx < 8 ? (30 + idx) : (90 + idx - 8)));
                } else if (cell.fgMode() == TermColorMode::Palette256) {
                    out.append(";38;5;" + std::to_string(cell.fgColor() & 0xFFu));
                } else if (cell.fgMode() == TermColorMode::Rgb24) {
                    const uint32_t v = cell.fgColor();
                    out.append(";38;2;" + std::to_string((v >> 16) & 0xFFu) + ";" +
                               std::to_string((v >> 8) & 0xFFu) + ";" + std::to_string(v & 0xFFu));
                }
                if (cell.bgMode() == TermColorMode::Palette16) {
                    const uint32_t idx = cell.bgColor() & 0xFu;
                    out.append(";" + std::to_string(idx < 8 ? (40 + idx) : (100 + idx - 8)));
                } else if (cell.bgMode() == TermColorMode::Palette256) {
                    out.append(";48;5;" + std::to_string(cell.bgColor() & 0xFFu));
                } else if (cell.bgMode() == TermColorMode::Rgb24) {
                    const uint32_t v = cell.bgColor();
                    out.append(";48;2;" + std::to_string((v >> 16) & 0xFFu) + ";" +
                               std::to_string((v >> 8) & 0xFFu) + ";" + std::to_string(v & 0xFFu));
                }
                out.push_back('m');
                lastFg = cell.fg;
                lastBg = cell.bg;
                hasPrevStyle = true;
            }
            if (cell.isCombined()) {
                if (const auto* comb = line->findCombined(c)) {
                    for (char32_t ch : *comb) detail::appendUtf8(static_cast<uint32_t>(ch), out);
                    continue;
                }
            }
            const uint32_t cp = cell.codepoint();
            detail::appendUtf8(cp == 0 ? static_cast<uint32_t>(' ') : cp, out);
        }
        if (seq + 1 < endSeq) {
            const TerminalLine* next = lineBySeq(seq + 1);
            if (!next || !next->isWrapped) {
                if (includeAnsi && hasPrevStyle && (lastFg != 0 || lastBg != 0)) {
                    out.append("\x1b[0m");
                    lastFg = 0;
                    lastBg = 0;
                }
                out.push_back('\n');
            }
        }
    }
    if (includeAnsi && hasPrevStyle && (lastFg != 0 || lastBg != 0)) {
        out.append("\x1b[0m");
    }
    return out;
}

const TerminalLine* TerminalModel::lineBySeq(uint64_t seqLine) const {
    return impl_->core.activeBuf().lineBySeq(seqLine);
}

std::wstring TerminalModel::extractText(uint64_t startSeq, int startCol, uint64_t endSeq, int endCol,
                                        bool blockMode) const {
    if (startSeq > endSeq || (startSeq == endSeq && startCol > endCol)) {
        std::swap(startSeq, endSeq);
        std::swap(startCol, endCol);
    }
    const uint64_t minSeq = evictedLines();
    const uint64_t maxSeq = endSeqLine();
    if (maxSeq <= minSeq) return {};
    startSeq = std::max(startSeq, minSeq);
    if (endSeq >= maxSeq) endSeq = maxSeq - 1;
    if (startSeq > endSeq) return {};

    const int nCols = cols();
    std::wstring out;
    auto pushCp = [&](uint32_t cp) {
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp <= 0xFFFFu) {
                out.push_back(static_cast<wchar_t>(cp));
            } else {
                cp -= 0x10000u;
                out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
                out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
            }
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    };

    for (uint64_t seq = startSeq; seq <= endSeq; ++seq) {
        const TerminalLine* line = lineBySeq(seq);
        if (!line) continue;
        const int cFrom = blockMode ? std::clamp(startCol, 0, nCols)
                                    : (seq == startSeq ? std::clamp(startCol, 0, nCols) : 0);
        const int trimmed = line->trimmedLength();
        const int cTo = blockMode ? std::clamp(endCol, 0, std::min(nCols, trimmed))
                                  : (seq == endSeq ? std::clamp(endCol, 0, std::min(nCols, trimmed)) : trimmed);

        for (int c = cFrom; c < cTo; ++c) {
            const Cell& cell = line->cells[static_cast<size_t>(c)];
            if (cell.isWideTrail()) continue;
            if (cell.isCombined()) {
                if (const auto* comb = line->findCombined(c)) {
                    for (char32_t ch : *comb) pushCp(static_cast<uint32_t>(ch));
                    continue;
                }
            }
            const uint32_t cp = cell.codepoint();
            pushCp(cp == 0 ? static_cast<uint32_t>(' ') : cp);
        }
        if (seq < endSeq) {
            const TerminalLine* nextLine = lineBySeq(seq + 1);
            if (blockMode || !nextLine || !nextLine->isWrapped) {
                out.push_back(L'\n');
            }
        }
    }
    return out;
}

std::wstring TerminalModel::oscLinkUrl(uint32_t linkId) const {
    if (linkId == 0 || linkId >= impl_->core.oscLinks_.size()) return {};
    return impl_->core.oscLinks_[linkId];
}

TerminalStats TerminalModel::stats() const {
    TerminalStats s;
    s.bytesParsed = impl_->core.bytesParsed_;
    s.evictedLines = evictedLines();
    s.totalLines = totalLines();
    s.cols = cols();
    s.rows = rows();
    s.inAltBuffer = impl_->core.inAlt_;
    s.synchronizedOutput = impl_->core.synchronizedOutput_;
    {
        std::lock_guard<std::mutex> lock(impl_->queueMutex);
        s.pendingBytes = impl_->pendingBytes;
        s.flowPaused = impl_->flowPaused;
    }
    return s;
}

}  // namespace el::terminal
