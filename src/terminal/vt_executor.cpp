// VT 指令执行中心：处理打印（宽字符/组合字符/自动折行）、C0/ESC/CSI/SGR/DECSET/OSC 状态转移。
#include "term_internal.h"

#include <algorithm>
#include <cstdio>

namespace el::terminal::detail {
namespace {

uint32_t mapDecGraphics(uint32_t cp) {
    if (cp < 0x5Fu || cp > 0x7Eu) return cp;
    static constexpr uint32_t kDecTable[32] = {
        0x00A0, 0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0x00B0,
        0x00B1, 0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C,
        0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534,
        0x252C, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00B7,
    };
    return kDecTable[cp - 0x5Fu];
}

void clearCellAt(TerminalLine& line, int col, const Cell& blank) {
    if (col < 0 || col >= static_cast<int>(line.cells.size())) return;
    line.cells[static_cast<size_t>(col)] = blank;
    if (line.sparse) {
        line.sparse->combined.erase(static_cast<uint16_t>(col));
        line.sparse->extended.erase(static_cast<uint16_t>(col));
    }
}

void clearWidePairAt(TerminalLine& line, int col, const Cell& blank) {
    if (col < 0 || col >= static_cast<int>(line.cells.size())) return;
    const Cell& c = line.cells[static_cast<size_t>(col)];
    if (c.isWideTrail() && col > 0) {
        clearCellAt(line, col - 1, blank);
    } else if (c.width() == 2 && col + 1 < static_cast<int>(line.cells.size())) {
        clearCellAt(line, col + 1, blank);
    }
    clearCellAt(line, col, blank);
}

void remapSparseColumns(TerminalLine& line, int fromCol, int endCol, int delta) {
    if (!line.sparse) return;
    auto remapMap = [&](auto& mp) {
        if (mp.empty()) return;
        std::remove_reference_t<decltype(mp)> updated;
        updated.reserve(mp.size());
        for (auto& kv : mp) {
            const int col = static_cast<int>(kv.first);
            if (col < fromCol || col >= endCol) {
                updated.emplace(kv.first, std::move(kv.second));
            } else {
                const int nextCol = col + delta;
                if (nextCol >= 0 && nextCol < static_cast<int>(line.cells.size())) {
                    updated.emplace(static_cast<uint16_t>(nextCol), std::move(kv.second));
                }
            }
        }
        mp.swap(updated);
    };
    remapMap(line.sparse->combined);
    remapMap(line.sparse->extended);
}

void shiftLineCellsRight(TerminalLine& line, int startCol, int count, const Cell& blank) {
    const int cols = static_cast<int>(line.cells.size());
    if (startCol < 0 || startCol >= cols || count <= 0) return;
    count = std::min(count, cols - startCol);
    // 若插入点恰好落在宽字符后半格，先清掉被劈开的宽字符对
    if (line.cells[static_cast<size_t>(startCol)].isWideTrail()) {
        clearWidePairAt(line, startCol, blank);
    }
    if (line.sparse) {
        for (int c = cols - count; c < cols; ++c) {
            line.sparse->combined.erase(static_cast<uint16_t>(c));
            line.sparse->extended.erase(static_cast<uint16_t>(c));
        }
    }
    for (int c = cols - 1; c >= startCol + count; --c) {
        line.cells[static_cast<size_t>(c)] = line.cells[static_cast<size_t>(c - count)];
    }
    remapSparseColumns(line, startCol, cols - count, count);
    for (int c = startCol; c < startCol + count; ++c) {
        clearCellAt(line, c, blank);
    }
    // 宽字符左半被挤到最后一列导致右半越界时，清掉残缺左半
    if (cols > 0 && line.cells[static_cast<size_t>(cols - 1)].width() == 2) {
        clearCellAt(line, cols - 1, blank);
    }
}

void shiftLineCellsLeft(TerminalLine& line, int startCol, int count, const Cell& blank) {
    const int cols = static_cast<int>(line.cells.size());
    if (startCol < 0 || startCol >= cols || count <= 0) return;
    count = std::min(count, cols - startCol);
    // 删除区两端若切开宽字符对，先成对清理
    clearWidePairAt(line, startCol, blank);
    if (startCol + count < cols && line.cells[static_cast<size_t>(startCol + count)].isWideTrail()) {
        clearWidePairAt(line, startCol + count, blank);
    }
    if (line.sparse) {
        for (int c = startCol; c < startCol + count; ++c) {
            line.sparse->combined.erase(static_cast<uint16_t>(c));
            line.sparse->extended.erase(static_cast<uint16_t>(c));
        }
    }
    for (int c = startCol; c < cols - count; ++c) {
        line.cells[static_cast<size_t>(c)] = line.cells[static_cast<size_t>(c + count)];
    }
    remapSparseColumns(line, startCol + count, cols, -count);
    for (int c = cols - count; c < cols; ++c) {
        clearCellAt(line, c, blank);
    }
}

uint32_t packColor24(TermColorMode mode, uint32_t val) {
    return (static_cast<uint32_t>(mode) << kColorModeShift) | (val & kColorValueMask);
}

int parseExtendedColor(const CsiParams& params, int& i, TermColorMode& outMode, uint32_t& outVal) {
    // 支持分号形式（38;5;n / 38;2;r;g;b）和冒号子参数形式（38:5:n / 38:2::r:g:b / 38:2:r:g:b）
    const int subCnt = params.subCount[i];
    if (subCnt > 0) {
        const int kind = params.getSub(i, 0, -1);
        if (kind == 5 && subCnt >= 2) {
            outMode = TermColorMode::Palette256;
            outVal = static_cast<uint32_t>(std::clamp(params.getSub(i, 1, 0), 0, 255));
            return 1;
        }
        if (kind == 2 && subCnt >= 4) {
            const int base = (subCnt >= 5) ? 2 : 1;  // 跳过可选 colorspace ID
            const int r = std::clamp(params.getSub(i, base, 0), 0, 255);
            const int g = std::clamp(params.getSub(i, base + 1, 0), 0, 255);
            const int b = std::clamp(params.getSub(i, base + 2, 0), 0, 255);
            outMode = TermColorMode::Rgb24;
            outVal = (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
            return 1;
        }
        return 1;
    }

    if (i + 1 >= params.count) return 1;
    const int kind = params.get(i + 1, -1);
    if (kind == 5 && i + 2 < params.count) {
        outMode = TermColorMode::Palette256;
        outVal = static_cast<uint32_t>(std::clamp(params.get(i + 2, 0), 0, 255));
        i += 2;
    } else if (kind == 2 && i + 4 < params.count) {
        const int r = std::clamp(params.get(i + 2, 0), 0, 255);
        const int g = std::clamp(params.get(i + 3, 0), 0, 255);
        const int b = std::clamp(params.get(i + 4, 0), 0, 255);
        outMode = TermColorMode::Rgb24;
        outVal = (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        i += 4;
    }
    return 1;
}

bool parseStrictUint(std::string_view s, int& out) {
    if (s.empty()) return false;
    int acc = 0;
    for (char ch : s) {
        if (ch < '0' || ch > '9') return false;
        if (acc < 1000000) acc = acc * 10 + (ch - '0');
    }
    out = acc;
    return true;
}

int parseHexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

uint8_t scaleHexComponent(std::string_view part) {
    if (part.empty() || part.size() > 4) return 0;
    uint32_t v = 0;
    for (char c : part) {
        const int d = parseHexDigit(c);
        if (d < 0) return 0;
        v = (v << 4) | static_cast<uint32_t>(d);
    }
    if (part.size() == 1) return static_cast<uint8_t>(v * 17u);
    if (part.size() == 2) return static_cast<uint8_t>(v);
    if (part.size() == 3) return static_cast<uint8_t>(v >> 4);
    return static_cast<uint8_t>(v >> 8);
}

bool parseXColorSpec(std::string_view spec, uint32_t& outRgb) {
    if (spec.rfind("rgb:", 0) == 0) {
        const std::string_view body = spec.substr(4);
        const size_t s1 = body.find('/');
        if (s1 == std::string_view::npos) return false;
        const size_t s2 = body.find('/', s1 + 1);
        if (s2 == std::string_view::npos) return false;
        const std::string_view r = body.substr(0, s1);
        const std::string_view g = body.substr(s1 + 1, s2 - s1 - 1);
        const std::string_view b = body.substr(s2 + 1);
        auto allHex = [](std::string_view s) {
            if (s.empty() || s.size() > 4) return false;
            for (char c : s) {
                if (parseHexDigit(c) < 0) return false;
            }
            return true;
        };
        if (!allHex(r) || !allHex(g) || !allHex(b)) return false;
        outRgb = (static_cast<uint32_t>(scaleHexComponent(r)) << 16) |
                 (static_cast<uint32_t>(scaleHexComponent(g)) << 8) |
                 static_cast<uint32_t>(scaleHexComponent(b));
        return true;
    }
    if (!spec.empty() && spec.front() == '#') {
        const std::string_view hex = spec.substr(1);
        for (char c : hex) {
            if (parseHexDigit(c) < 0) return false;
        }
        if (hex.size() == 3 || hex.size() == 6 || hex.size() == 9 || hex.size() == 12) {
            const size_t n = hex.size() / 3;
            outRgb = (static_cast<uint32_t>(scaleHexComponent(hex.substr(0, n))) << 16) |
                     (static_cast<uint32_t>(scaleHexComponent(hex.substr(n, n))) << 8) |
                     static_cast<uint32_t>(scaleHexComponent(hex.substr(n * 2, n)));
            return true;
        }
    }
    return false;
}

std::string formatOscColorRgb(uint32_t rgb) {
    const uint32_t r = ((rgb >> 16) & 0xFFu) * 0x0101u;
    const uint32_t g = ((rgb >> 8) & 0xFFu) * 0x0101u;
    const uint32_t b = (rgb & 0xFFu) * 0x0101u;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "rgb:%04x/%04x/%04x", r, g, b);
    return std::string(buf);
}

void initDefaultPalette256(std::array<uint32_t, 256>& pal) {
    static constexpr uint32_t kAnsi16[16] = {
        0x1E222Au, 0xE06C75u, 0x98C379u, 0xE5C07Bu, 0x61AFEFu, 0xC678DDu, 0x56B6C2u, 0xABB2BFu,
        0x5C6370u, 0xF47067u, 0xA9DC76u, 0xFFD866u, 0x78DCE8u, 0xAB9DF2u, 0x66D9EFu, 0xFFFFFFu,
    };
    for (int i = 0; i < 16; ++i) pal[static_cast<size_t>(i)] = kAnsi16[i];
    for (int i = 16; i < 232; ++i) {
        const int c = i - 16;
        const auto ch = [](int v) -> uint32_t { return v == 0 ? 0u : static_cast<uint32_t>(55 + v * 40); };
        pal[static_cast<size_t>(i)] = (ch(c / 36) << 16) | (ch((c / 6) % 6) << 8) | ch(c % 6);
    }
    for (int i = 232; i < 256; ++i) {
        const uint32_t v = static_cast<uint32_t>(8 + (i - 232) * 10);
        pal[static_cast<size_t>(i)] = (v << 16) | (v << 8) | v;
    }
}

}  // namespace

TerminalCore::TerminalCore(const TerminalOptions& options)
    : opt(options),
      normal_(options.cols, options.rows, options.scrollback),
      alt_(options.cols, options.rows, 0),
      alternateScroll_(options.alternateScroll) {
    oscLinks_.emplace_back();  // 0 号位保留
    initDefaultPalette256(defaultPaletteRgb_);
}

void TerminalCore::writeBytes(std::string_view utf8Bytes) {
    bytesParsed_ += utf8Bytes.size();
    decodeScratch_.clear();
    utf8_.feed(utf8Bytes, [&](uint32_t cp) { decodeScratch_.push_back(cp); });
    if (!decodeScratch_.empty()) {
        parser_.parse(decodeScratch_.data(), decodeScratch_.size(), *this);
    }
}

void TerminalCore::reset(bool hard) {
    curAttr.reset();
    wrapPending_ = false;
    wraparoundMode_ = true;
    insertMode_ = false;
    originMode_ = false;
    appCursorMode_ = false;
    appKeypadMode_ = false;
    bracketedPaste_ = false;
    focusEvents_ = false;
    synchronizedOutput_ = false;
    alternateScroll_ = opt.alternateScroll;
    cursorVisible_ = true;
    cursorBlinkVt_ = true;
    cursorShapeVt_ = CursorShape::Block;
    mouseProtocol_ = MouseProtocol::None;
    mouseSgr_ = false;
    g0Charset_ = 0;
    g1Charset_ = 0;
    gLevel_ = 0;
    lastPrintedCp_ = 0;
    parser_.reset();
    utf8_.reset();

    if (hard) {
        inAlt_ = false;
        normal_.reset(normal_.cols(), normal_.rows(), opt.scrollback);
        alt_.reset(alt_.cols(), alt_.rows(), 0);
        oscLinks_.resize(1);
        oscLinkLookup_.clear();
        kittyMainFlags_ = 0;
        kittyAltFlags_ = 0;
        kittyMainStack_.clear();
        kittyAltStack_.clear();
        hasFgOverride_ = false;
        hasBgOverride_ = false;
        hasCursorOverride_ = false;
        paletteOverridden_.fill(false);
    } else {
        TerminalBuffer& buf = activeBuf();
        buf.scrollTop = 0;
        buf.scrollBottom = buf.rows() - 1;
        buf.saved = SavedCursor{};
    }
    bumpVersion();
}

void TerminalCore::resize(int newCols, int newRows) {
    newCols = std::max(2, newCols);
    newRows = std::max(1, newRows);
    if (newCols == normal_.cols() && newRows == normal_.rows()) return;
    wrapPending_ = false;
    normal_.resize(newCols, newRows, true, curAttr);
    alt_.resize(newCols, newRows, false, curAttr);
    bumpVersion();
    if (onResize) onResize(newCols, newRows);
}

void TerminalCore::emitReply(std::string_view bytes) {
    if (onData && !bytes.empty()) onData(bytes);
}

uint32_t TerminalCore::internOscLink(std::string_view url) {
    if (url.empty()) return 0;
    std::string key(url);
    const auto it = oscLinkLookup_.find(key);
    if (it != oscLinkLookup_.end()) return it->second;
    if (oscLinks_.size() >= 4096) return 0;  // 上限保护
    const uint32_t id = static_cast<uint32_t>(oscLinks_.size());
    oscLinks_.push_back(utf8ToWide(url));
    oscLinkLookup_.emplace(std::move(key), id);
    return id;
}

void TerminalCore::lineFeed() {
    TerminalBuffer& buf = activeBuf();
    wrapPending_ = false;
    if (buf.y == buf.scrollBottom) {
        buf.scrollUp(buf.scrollTop, buf.scrollBottom, 1, curAttr, !inAlt_);
    } else if (buf.y < buf.rows() - 1) {
        ++buf.y;
    }
    bumpVersion();
}

void TerminalCore::reverseIndex() {
    TerminalBuffer& buf = activeBuf();
    wrapPending_ = false;
    if (buf.y == buf.scrollTop) {
        buf.scrollDown(buf.scrollTop, buf.scrollBottom, 1, curAttr);
    } else if (buf.y > 0) {
        --buf.y;
    }
    bumpVersion();
}

void TerminalCore::onPrint(const uint32_t* cps, size_t count) {
    TerminalBuffer& buf = activeBuf();
    const int cols = buf.cols();
    const uint8_t charset = (gLevel_ == 1) ? g1Charset_ : g0Charset_;
    const Cell blank = makeBlankCell(curAttr);
    const uint32_t packedFg = curAttr.fg;
    const uint32_t packedBg = curAttr.packedBg();
    const bool hasExt = curAttr.hasExtended();

    size_t i = 0;
    while (i < count) {
        // ASCII 连续可打印热路径：直接批量写入同行连续空闲格
        if (!insertMode_ && !wrapPending_ && charset == 0 && cps[i] >= 0x20u && cps[i] <= 0x7Eu && buf.x < cols) {
            TerminalLine& line = buf.screenLine(buf.y);
            const int avail = cols - buf.x;
            int run = 0;
            while (i + static_cast<size_t>(run) < count && run < avail) {
                const uint32_t c = cps[i + static_cast<size_t>(run)];
                if (c < 0x20u || c > 0x7Eu) break;
                const int col = buf.x + run;
                Cell& dst = line.cells[static_cast<size_t>(col)];
                if (dst.isWideTrail() || dst.width() == 2) {
                    clearWidePairAt(line, col, blank);
                } else if (line.sparse && (dst.isCombined() || dst.hasExtended())) {
                    line.sparse->combined.erase(static_cast<uint16_t>(col));
                    line.sparse->extended.erase(static_cast<uint16_t>(col));
                }
                Cell cell{};
                cell.content = (1u << kCellWidthShift) | c;
                cell.fg = packedFg;
                cell.bg = packedBg;
                dst = cell;
                if (hasExt) {
                    if (!line.sparse) line.sparse = std::make_unique<LineSparseData>();
                    line.sparse->extended[static_cast<uint16_t>(col)] = curAttr.ext;
                }
                ++run;
            }
            if (run > 0) {
                ++line.version;
                buf.x += run;
                if (buf.x >= cols) {
                    buf.x = cols - 1;
                    wrapPending_ = true;
                }
                lastPrintedCp_ = cps[i + static_cast<size_t>(run - 1)];
                i += static_cast<size_t>(run);
                continue;
            }
        }

        uint32_t cp = cps[i++];
        if (charset == 1 && cp >= 0x5Fu && cp <= 0x7Eu) {
            cp = mapDecGraphics(cp);
        }
        const int w = wcwidth(cp);

        // 零宽组合字符：追加到前一个有效字符的 combined 槽
        if (w == 0) {
            if (cp == 0) continue;
            int targetCol = wrapPending_ ? (cols - 1) : (buf.x > 0 ? buf.x - 1 : 0);
            TerminalLine& line = buf.screenLine(buf.y);
            if (targetCol > 0 && line.cells[static_cast<size_t>(targetCol)].isWideTrail()) {
                --targetCol;
            }
            Cell& prev = line.cells[static_cast<size_t>(targetCol)];
            if (prev.codepoint() != 0) {
                if (!line.sparse) line.sparse = std::make_unique<LineSparseData>();
                auto& str = line.sparse->combined[static_cast<uint16_t>(targetCol)];
                if (!prev.isCombined()) {
                    str.assign(1, static_cast<char32_t>(prev.codepoint()));
                    prev.content |= kCellCombinedBit;
                }
                if (str.size() < 16) str.push_back(static_cast<char32_t>(cp));
                ++line.version;
            }
            continue;
        }

        if (wrapPending_) {
            if (wraparoundMode_) {
                lineFeed();
                buf.x = 0;
                buf.screenLine(buf.y).isWrapped = true;
            } else {
                buf.x = cols - 1;
            }
            wrapPending_ = false;
        }

        // 宽字符在最后一列放不下：先补空再自动折到下一行
        if (w == 2 && buf.x + 1 >= cols) {
            if (wraparoundMode_) {
                TerminalLine& curLine = buf.screenLine(buf.y);
                clearWidePairAt(curLine, buf.x, blank);
                ++curLine.version;
                lineFeed();
                buf.x = 0;
                buf.screenLine(buf.y).isWrapped = true;
            } else {
                buf.x = cols - 2;
            }
        }

        TerminalLine& line = buf.screenLine(buf.y);
        if (insertMode_) {
            // IRM 插入模式：右移当前位置右侧单元（含 sparse 索引与宽字符边界）
            shiftLineCellsRight(line, buf.x, w, blank);
        }

        clearWidePairAt(line, buf.x, blank);
        if (w == 2 && buf.x + 1 < cols) {
            clearWidePairAt(line, buf.x + 1, blank);
        }

        Cell cell{};
        cell.content = (static_cast<uint32_t>(w) << kCellWidthShift) | (cp & kCellCodepointMask);
        cell.fg = packedFg;
        cell.bg = packedBg;
        line.cells[static_cast<size_t>(buf.x)] = cell;
        if (hasExt) {
            if (!line.sparse) line.sparse = std::make_unique<LineSparseData>();
            line.sparse->extended[static_cast<uint16_t>(buf.x)] = curAttr.ext;
        }

        if (w == 2 && buf.x + 1 < cols) {
            Cell trail{};
            trail.content = kCellWideTrailBit;
            trail.fg = packedFg;
            trail.bg = packedBg & ~kBgExtendedBit;
            line.cells[static_cast<size_t>(buf.x + 1)] = trail;
        }
        ++line.version;

        if (buf.x + w >= cols) {
            buf.x = cols - 1;
            wrapPending_ = true;
        } else {
            buf.x += w;
        }
        lastPrintedCp_ = cp;
    }
    bumpVersion();
}

void TerminalCore::onExecute(uint8_t c0) {
    lastPrintedCp_ = 0;
    TerminalBuffer& buf = activeBuf();
    switch (c0) {
        case 0x07:  // BEL
            if (onBell) onBell();
            break;
        case 0x08:  // BS
            wrapPending_ = false;
            if (buf.x > 0) --buf.x;
            break;
        case 0x09:  // HT
            wrapPending_ = false;
            buf.x = buf.nextTabStop(buf.x);
            break;
        case 0x0A:  // LF
        case 0x0B:  // VT
        case 0x0C:  // FF
            if (opt.convertEol) buf.x = 0;
            lineFeed();
            break;
        case 0x0D:  // CR
            wrapPending_ = false;
            buf.x = 0;
            break;
        case 0x0E:  // SO (G1)
            gLevel_ = 1;
            break;
        case 0x0F:  // SI (G0)
            gLevel_ = 0;
            break;
        case 0x84:  // IND
            lineFeed();
            break;
        case 0x85:  // NEL
            buf.x = 0;
            lineFeed();
            break;
        case 0x88:  // HTS
            buf.setTabStop(buf.x, true);
            break;
        case 0x8D:  // RI
            reverseIndex();
            break;
        default:
            break;
    }
    bumpVersion();
}

void TerminalCore::onEscDispatch(uint8_t intermediate, uint8_t finalByte) {
    lastPrintedCp_ = 0;
    TerminalBuffer& buf = activeBuf();
    if (intermediate == 0) {
        switch (finalByte) {
            case '7':  // DECSC
                buf.saved.x = buf.x;
                buf.saved.y = buf.y;
                buf.saved.attr = curAttr;
                buf.saved.originMode = originMode_;
                buf.saved.wraparoundMode = wraparoundMode_;
                buf.saved.g0Charset = g0Charset_;
                buf.saved.g1Charset = g1Charset_;
                buf.saved.gLevel = gLevel_;
                break;
            case '8':  // DECRC
                wrapPending_ = false;
                buf.x = std::clamp(buf.saved.x, 0, buf.cols() - 1);
                buf.y = std::clamp(buf.saved.y, 0, buf.rows() - 1);
                curAttr = buf.saved.attr;
                originMode_ = buf.saved.originMode;
                wraparoundMode_ = buf.saved.wraparoundMode;
                g0Charset_ = buf.saved.g0Charset;
                g1Charset_ = buf.saved.g1Charset;
                gLevel_ = buf.saved.gLevel;
                bumpVersion();
                break;
            case 'D': lineFeed(); break;
            case 'E':
                buf.x = 0;
                lineFeed();
                break;
            case 'H': buf.setTabStop(buf.x, true); break;
            case 'M': reverseIndex(); break;
            case '=': appKeypadMode_ = true; break;
            case '>': appKeypadMode_ = false; break;
            case 'c': reset(true); break;
            default: break;
        }
    } else if (intermediate == '(') {
        g0Charset_ = (finalByte == '0') ? 1 : 0;
    } else if (intermediate == ')') {
        g1Charset_ = (finalByte == '0') ? 1 : 0;
    } else if (intermediate == '#' && finalByte == '8') {
        // DECALN 屏幕对齐测试填充 'E'
        for (int r = 0; r < buf.rows(); ++r) {
            TerminalLine& line = buf.screenLine(r);
            for (int c = 0; c < buf.cols(); ++c) {
                Cell cell{};
                cell.content = (1u << kCellWidthShift) | static_cast<uint32_t>('E');
                line.cells[static_cast<size_t>(c)] = cell;
            }
            if (line.sparse) {
                line.sparse->combined.clear();
                line.sparse->extended.clear();
            }
            ++line.version;
        }
        bumpVersion();
    }
}

void TerminalCore::eraseInLine(int mode, bool selective) {
    TerminalBuffer& buf = activeBuf();
    TerminalLine& line = buf.screenLine(buf.y);
    const Cell blank = makeBlankCell(curAttr);
    const int cols = buf.cols();
    int start = 0;
    int end = cols;
    if (mode == 0) start = buf.x;
    else if (mode == 1) end = std::min(cols, buf.x + 1);
    else if (mode != 2) return;

    for (int c = start; c < end; ++c) {
        const Cell& cur = line.cells[static_cast<size_t>(c)];
        if (selective) {
            if (cur.isProtected()) continue;
            if (cur.isWideTrail() && c > 0 && line.cells[static_cast<size_t>(c - 1)].isProtected()) continue;
            if (cur.width() == 2 && c + 1 < cols && line.cells[static_cast<size_t>(c + 1)].isProtected()) continue;
        }
        clearWidePairAt(line, c, blank);
    }
    ++line.version;
}

void TerminalCore::eraseInDisplay(int mode, bool selective) {
    TerminalBuffer& buf = activeBuf();
    const Cell blank = makeBlankCell(curAttr);
    auto clearRow = [&](int r) {
        TerminalLine& line = buf.screenLine(r);
        if (selective) {
            const int cols = buf.cols();
            for (int c = 0; c < cols; ++c) {
                const Cell& cur = line.cells[static_cast<size_t>(c)];
                if (cur.isProtected()) continue;
                if (cur.isWideTrail() && c > 0 && line.cells[static_cast<size_t>(c - 1)].isProtected()) continue;
                if (cur.width() == 2 && c + 1 < cols && line.cells[static_cast<size_t>(c + 1)].isProtected()) continue;
                clearWidePairAt(line, c, blank);
            }
        } else {
            line.cells.assign(static_cast<size_t>(buf.cols()), blank);
            if (line.sparse) {
                line.sparse->combined.clear();
                line.sparse->extended.clear();
            }
            line.isWrapped = false;
        }
        ++line.version;
    };
    if (mode == 0) {
        eraseInLine(0, selective);
        for (int r = buf.y + 1; r < buf.rows(); ++r) clearRow(r);
    } else if (mode == 1) {
        eraseInLine(1, selective);
        for (int r = 0; r < buf.y; ++r) clearRow(r);
    } else if (mode == 2) {
        for (int r = 0; r < buf.rows(); ++r) clearRow(r);
    } else if (mode == 3 && !inAlt_ && !selective) {
        normal_.clearScrollback();
    }
}

void TerminalCore::handleModeReport(int mode, bool ansi) {
    // DECRPM 状态值：0=未知, 1=已设置, 2=未设置, 3=永久设置, 4=永久复位
    int v = 0;
    auto b2v = [](bool on) -> int { return on ? 1 : 2; };
    if (ansi) {
        if (mode == 2) v = 4;
        else if (mode == 4) v = b2v(insertMode_);
        else if (mode == 12) v = 3;
        else if (mode == 20) v = b2v(opt.convertEol);
    } else {
        switch (mode) {
            case 1: v = b2v(appCursorMode_); break;
            case 6: v = b2v(originMode_); break;
            case 7: v = b2v(wraparoundMode_); break;
            case 8: v = 3; break;
            case 9: v = b2v(mouseProtocol_ == MouseProtocol::X10); break;
            case 12: v = b2v(cursorBlinkVt_); break;
            case 25: v = b2v(cursorVisible_); break;
            case 66: v = b2v(appKeypadMode_); break;
            case 1000: v = b2v(mouseProtocol_ == MouseProtocol::Normal); break;
            case 1002: v = b2v(mouseProtocol_ == MouseProtocol::Button); break;
            case 1003: v = b2v(mouseProtocol_ == MouseProtocol::Any); break;
            case 1004: v = b2v(focusEvents_); break;
            case 1006: v = b2v(mouseSgr_); break;
            case 1007: v = b2v(alternateScroll_); break;
            case 47:
            case 1047:
            case 1049: v = b2v(inAlt_); break;
            case 1048: v = 1; break;
            case 2004: v = b2v(bracketedPaste_); break;
            case 2026: v = b2v(synchronizedOutput_); break;
            default: v = 0; break;
        }
    }
    char reply[32];
    std::snprintf(reply, sizeof(reply), "\x1b[%s%d;%d$y", ansi ? "" : "?", mode, v);
    emitReply(reply);
}

void TerminalCore::handleDecPrivateMode(int mode, bool enable) {
    switch (mode) {
        case 1: appCursorMode_ = enable; break;
        case 6:
            originMode_ = enable;
            activeBuf().x = 0;
            activeBuf().y = originMode_ ? activeBuf().scrollTop : 0;
            wrapPending_ = false;
            break;
        case 7: wraparoundMode_ = enable; break;
        case 12: cursorBlinkVt_ = enable; break;
        case 25: cursorVisible_ = enable; break;
        case 47:
        case 1047:
        case 1049: {
            if (enable) {
                if (mode == 1049) onEscDispatch(0, '7');
                if (!inAlt_) {
                    inAlt_ = true;
                    alt_.reset(normal_.cols(), normal_.rows(), 0);
                    kittyAltFlags_ = 0;
                    kittyAltStack_.clear();
                    wrapPending_ = false;
                }
            } else {
                if (inAlt_) {
                    inAlt_ = false;
                    alt_.reset(normal_.cols(), normal_.rows(), 0);
                    kittyAltFlags_ = 0;
                    kittyAltStack_.clear();
                    wrapPending_ = false;
                }
                if (mode == 1049) onEscDispatch(0, '8');
            }
            break;
        }
        case 1048: onEscDispatch(0, enable ? '7' : '8'); break;
        case 1000: mouseProtocol_ = enable ? MouseProtocol::Normal : MouseProtocol::None; break;
        case 1002: mouseProtocol_ = enable ? MouseProtocol::Button : MouseProtocol::None; break;
        case 1003: mouseProtocol_ = enable ? MouseProtocol::Any : MouseProtocol::None; break;
        case 1004: focusEvents_ = enable; break;
        case 1006: mouseSgr_ = enable; break;
        case 1007: alternateScroll_ = enable; break;
        case 2004: bracketedPaste_ = enable; break;
        case 2026: synchronizedOutput_ = enable; break;
        default: break;
    }
}

void TerminalCore::handleSgr(const CsiParams& params) {
    if (params.count == 0) {
        curAttr.reset();
        return;
    }
    for (int i = 0; i < params.count; ++i) {
        const int p = params.get(i, 0);
        if (p == 0) {
            curAttr.reset();
        } else if (p == 1) {
            curAttr.fg |= kFgBoldBit;
        } else if (p == 2) {
            curAttr.bg |= kBgDimBit;
        } else if (p == 3) {
            curAttr.bg |= kBgItalicBit;
        } else if (p == 4) {
            curAttr.fg |= kFgUnderlineBit;
            if (params.subCount[i] > 0) {
                const int st = std::clamp(params.getSub(i, 0, 1), 0, 5);
                curAttr.ext.underlineStyle = static_cast<UnderlineStyle>(st);
                if (st == 0) curAttr.fg &= ~kFgUnderlineBit;
            } else {
                curAttr.ext.underlineStyle = UnderlineStyle::Single;
            }
        } else if (p == 5 || p == 6) {
            curAttr.fg |= kFgBlinkBit;
        } else if (p == 7) {
            curAttr.fg |= kFgInverseBit;
        } else if (p == 8) {
            curAttr.fg |= kFgInvisibleBit;
        } else if (p == 9) {
            curAttr.fg |= kFgStrikeBit;
        } else if (p == 21) {
            curAttr.fg |= kFgUnderlineBit;
            curAttr.ext.underlineStyle = UnderlineStyle::Double;
        } else if (p == 22) {
            curAttr.fg &= ~kFgBoldBit;
            curAttr.bg &= ~kBgDimBit;
        } else if (p == 23) {
            curAttr.bg &= ~kBgItalicBit;
        } else if (p == 24) {
            curAttr.fg &= ~kFgUnderlineBit;
            curAttr.ext.underlineStyle = UnderlineStyle::None;
        } else if (p == 25) {
            curAttr.fg &= ~kFgBlinkBit;
        } else if (p == 27) {
            curAttr.fg &= ~kFgInverseBit;
        } else if (p == 28) {
            curAttr.fg &= ~kFgInvisibleBit;
        } else if (p == 29) {
            curAttr.fg &= ~kFgStrikeBit;
        } else if (p == 53) {
            curAttr.bg |= kBgOverlineBit;
        } else if (p == 55) {
            curAttr.bg &= ~kBgOverlineBit;
        } else if (p >= 30 && p <= 37) {
            curAttr.fg = (curAttr.fg & ~((3u << kColorModeShift) | kColorValueMask)) |
                         packColor24(TermColorMode::Palette16, static_cast<uint32_t>(p - 30));
        } else if (p == 38) {
            TermColorMode m = TermColorMode::Default;
            uint32_t val = 0;
            parseExtendedColor(params, i, m, val);
            if (m != TermColorMode::Default) {
                curAttr.fg = (curAttr.fg & ~((3u << kColorModeShift) | kColorValueMask)) | packColor24(m, val);
            }
        } else if (p == 39) {
            curAttr.fg &= ~((3u << kColorModeShift) | kColorValueMask);
        } else if (p >= 40 && p <= 47) {
            curAttr.bg = (curAttr.bg & ~((3u << kColorModeShift) | kColorValueMask)) |
                         packColor24(TermColorMode::Palette16, static_cast<uint32_t>(p - 40));
        } else if (p == 48) {
            TermColorMode m = TermColorMode::Default;
            uint32_t val = 0;
            parseExtendedColor(params, i, m, val);
            if (m != TermColorMode::Default) {
                curAttr.bg = (curAttr.bg & ~((3u << kColorModeShift) | kColorValueMask)) | packColor24(m, val);
            }
        } else if (p == 49) {
            curAttr.bg &= ~((3u << kColorModeShift) | kColorValueMask);
        } else if (p == 58) {
            TermColorMode m = TermColorMode::Default;
            uint32_t val = 0;
            parseExtendedColor(params, i, m, val);
            if (m != TermColorMode::Default) curAttr.ext.underlineColor = packColor24(m, val);
        } else if (p == 59) {
            curAttr.ext.underlineColor = 0;
        } else if (p >= 90 && p <= 97) {
            curAttr.fg = (curAttr.fg & ~((3u << kColorModeShift) | kColorValueMask)) |
                         packColor24(TermColorMode::Palette16, static_cast<uint32_t>(8 + p - 90));
        } else if (p >= 100 && p <= 107) {
            curAttr.bg = (curAttr.bg & ~((3u << kColorModeShift) | kColorValueMask)) |
                         packColor24(TermColorMode::Palette16, static_cast<uint32_t>(8 + p - 100));
        }
    }
}

void TerminalCore::onCsiDispatch(uint8_t prefix, uint8_t intermediate, uint8_t finalByte, const CsiParams& params) {
    TerminalBuffer& buf = activeBuf();
    const int cols = buf.cols();
    const int rows = buf.rows();
    const int p0 = params.get(0, 1);

    if (prefix == '?' && intermediate == 0) {
        if (finalByte == 'h' || finalByte == 'l') {
            lastPrintedCp_ = 0;
            const bool enable = (finalByte == 'h');
            for (int i = 0; i < params.count; ++i) {
                handleDecPrivateMode(params.get(i, 0), enable);
            }
            bumpVersion();
        } else if (finalByte == 'J') {
            lastPrintedCp_ = 0;
            eraseInDisplay(params.get(0, 0), true);
            bumpVersion();
        } else if (finalByte == 'K') {
            lastPrintedCp_ = 0;
            eraseInLine(params.get(0, 0), true);
            bumpVersion();
        } else if (finalByte == 'u' && opt.kittyKeyboard) {
            lastPrintedCp_ = 0;
            char reply[24];
            std::snprintf(reply, sizeof(reply), "\x1b[?%uu", activeKittyFlags());
            emitReply(reply);
        }
        return;
    }
    if (prefix == '?' && intermediate == '$' && finalByte == 'p') {
        lastPrintedCp_ = 0;
        handleModeReport(params.get(0, 0), false);
        return;
    }
    if (prefix == 0 && intermediate == '$' && finalByte == 'p') {
        lastPrintedCp_ = 0;
        handleModeReport(params.get(0, 0), true);
        return;
    }
    if ((prefix == '=' || prefix == '>' || prefix == '<') && intermediate == 0 && finalByte == 'u' && opt.kittyKeyboard) {
        lastPrintedCp_ = 0;
        auto& stack = inAlt_ ? kittyAltStack_ : kittyMainStack_;
        uint32_t& curFlags = activeKittyFlagsRef();
        if (prefix == '=') {
            const uint32_t flags = static_cast<uint32_t>(std::max(0, params.get(0, 0)));
            const int mode = params.get(1, 1);
            if (mode == 1) curFlags = flags;
            else if (mode == 2) curFlags |= flags;
            else if (mode == 3) curFlags &= ~flags;
        } else if (prefix == '>') {
            const uint32_t flags = static_cast<uint32_t>(std::max(0, params.get(0, 0)));
            if (stack.size() >= 16) stack.erase(stack.begin());
            stack.push_back(curFlags);
            curFlags = flags;
        } else {
            const int count = std::max(1, params.get(0, 1));
            int popped = 0;
            while (popped < count && !stack.empty()) {
                curFlags = stack.back();
                stack.pop_back();
                ++popped;
            }
            if (popped < count) curFlags = 0;
        }
        return;
    }
    if (prefix == '>' && intermediate == 0 && finalByte == 'c') {
        lastPrintedCp_ = 0;
        emitReply("\x1b[>0;276;0c");  // DA2
        return;
    }
    if (prefix == '>' && intermediate == 0 && finalByte == 'q') {
        lastPrintedCp_ = 0;
        if (params.get(0, 0) == 0) emitReply("\x1bP>|elcpp_terminal(1.0)\x1b\\");
        return;
    }
    if (prefix == 0 && intermediate == ' ' && (finalByte == '@' || finalByte == 'A')) {
        lastPrintedCp_ = 0;
        wrapPending_ = false;
        const int n = std::clamp(p0, 1, cols);
        const Cell blank = makeBlankCell(curAttr);
        for (int r = buf.scrollTop; r <= buf.scrollBottom; ++r) {
            TerminalLine& line = buf.screenLine(r);
            if (finalByte == '@') shiftLineCellsLeft(line, 0, n, blank);
            else shiftLineCellsRight(line, 0, n, blank);
            ++line.version;
        }
        bumpVersion();
        return;
    }
    if (prefix == 0 && intermediate == '\'' && (finalByte == '}' || finalByte == '~')) {
        lastPrintedCp_ = 0;
        wrapPending_ = false;
        const int n = std::clamp(p0, 1, std::max(1, cols - buf.x));
        const Cell blank = makeBlankCell(curAttr);
        for (int r = buf.scrollTop; r <= buf.scrollBottom; ++r) {
            TerminalLine& line = buf.screenLine(r);
            if (finalByte == '}') shiftLineCellsRight(line, buf.x, n, blank);
            else shiftLineCellsLeft(line, buf.x, n, blank);
            ++line.version;
        }
        bumpVersion();
        return;
    }
    if (prefix == 0 && intermediate == '"' && finalByte == 'q') {
        lastPrintedCp_ = 0;
        const int p = params.get(0, 0);
        if (p == 1) curAttr.bg |= kBgProtectedBit;
        else if (p == 0 || p == 2) curAttr.bg &= ~kBgProtectedBit;
        return;
    }
    if (intermediate == ' ' && finalByte == 'q') {
        lastPrintedCp_ = 0;
        // DECSCUSR 光标形态设置
        const int v = params.get(0, 1);
        switch (v) {
            case 0:
            case 1: cursorShapeVt_ = CursorShape::Block; cursorBlinkVt_ = true; break;
            case 2: cursorShapeVt_ = CursorShape::Block; cursorBlinkVt_ = false; break;
            case 3: cursorShapeVt_ = CursorShape::Underline; cursorBlinkVt_ = true; break;
            case 4: cursorShapeVt_ = CursorShape::Underline; cursorBlinkVt_ = false; break;
            case 5: cursorShapeVt_ = CursorShape::Bar; cursorBlinkVt_ = true; break;
            case 6: cursorShapeVt_ = CursorShape::Bar; cursorBlinkVt_ = false; break;
            default: break;
        }
        bumpVersion();
        return;
    }
    if (intermediate == '!' && finalByte == 'p') {
        reset(false);
        return;
    }
    if (prefix != 0 || intermediate != 0) return;

    const Cell blank = makeBlankCell(curAttr);
    switch (finalByte) {
        case '@': {  // ICH 插入空白字符
            wrapPending_ = false;
            const int n = std::clamp(p0, 1, cols - buf.x);
            TerminalLine& line = buf.screenLine(buf.y);
            shiftLineCellsRight(line, buf.x, n, blank);
            ++line.version;
            break;
        }
        case 'A':  // CUU
            wrapPending_ = false;
            buf.y = std::max(buf.y >= buf.scrollTop ? buf.scrollTop : 0, buf.y - std::max(1, p0));
            break;
        case 'B':  // CUD
        case 'e':  // VPR
            wrapPending_ = false;
            buf.y = std::min(buf.y <= buf.scrollBottom ? buf.scrollBottom : rows - 1, buf.y + std::max(1, p0));
            break;
        case 'C':  // CUF
        case 'a':  // HPR
            wrapPending_ = false;
            buf.x = std::min(cols - 1, buf.x + std::max(1, p0));
            break;
        case 'D':  // CUB
            wrapPending_ = false;
            buf.x = std::max(0, buf.x - std::max(1, p0));
            break;
        case 'E':  // CNL
            wrapPending_ = false;
            buf.y = std::min(buf.y <= buf.scrollBottom ? buf.scrollBottom : rows - 1, buf.y + std::max(1, p0));
            buf.x = 0;
            break;
        case 'F':  // CPL
            wrapPending_ = false;
            buf.y = std::max(buf.y >= buf.scrollTop ? buf.scrollTop : 0, buf.y - std::max(1, p0));
            buf.x = 0;
            break;
        case 'G':  // CHA
        case '`':  // HPA
            wrapPending_ = false;
            buf.x = std::clamp(std::max(1, p0) - 1, 0, cols - 1);
            break;
        case 'H':  // CUP
        case 'f': {  // HVP
            wrapPending_ = false;
            const int r = std::max(1, params.get(0, 1)) - 1;
            const int c = std::max(1, params.get(1, 1)) - 1;
            const int baseRow = originMode_ ? buf.scrollTop : 0;
            const int maxRow = originMode_ ? buf.scrollBottom : (rows - 1);
            buf.y = std::clamp(baseRow + r, baseRow, maxRow);
            buf.x = std::clamp(c, 0, cols - 1);
            break;
        }
        case 'I':  // CHT
            wrapPending_ = false;
            for (int n = std::max(1, p0); n > 0; --n) buf.x = buf.nextTabStop(buf.x);
            break;
        case 'J': eraseInDisplay(params.get(0, 0)); break;
        case 'K': eraseInLine(params.get(0, 0)); break;
        case 'L':  // IL
            if (buf.y >= buf.scrollTop && buf.y <= buf.scrollBottom) {
                wrapPending_ = false;
                buf.scrollDown(buf.y, buf.scrollBottom, std::max(1, p0), curAttr);
                buf.x = 0;
            }
            break;
        case 'M':  // DL
            if (buf.y >= buf.scrollTop && buf.y <= buf.scrollBottom) {
                wrapPending_ = false;
                buf.scrollUp(buf.y, buf.scrollBottom, std::max(1, p0), curAttr, false);
                buf.x = 0;
            }
            break;
        case 'P': {  // DCH
            wrapPending_ = false;
            const int n = std::clamp(p0, 1, cols - buf.x);
            TerminalLine& line = buf.screenLine(buf.y);
            shiftLineCellsLeft(line, buf.x, n, blank);
            ++line.version;
            break;
        }
        case 'S': buf.scrollUp(buf.scrollTop, buf.scrollBottom, std::max(1, p0), curAttr, !inAlt_); break;
        case 'T': buf.scrollDown(buf.scrollTop, buf.scrollBottom, std::max(1, p0), curAttr); break;
        case 'X': {  // ECH
            wrapPending_ = false;
            const int n = std::clamp(p0, 1, cols - buf.x);
            TerminalLine& line = buf.screenLine(buf.y);
            for (int c = buf.x; c < buf.x + n; ++c) clearWidePairAt(line, c, blank);
            ++line.version;
            break;
        }
        case 'Z':  // CBT
            wrapPending_ = false;
            for (int n = std::max(1, p0); n > 0; --n) buf.x = buf.prevTabStop(buf.x);
            break;
        case 'b': {  // REP 重复上一打印字符
            if (lastPrintedCp_ != 0) {
                const uint32_t repCp = lastPrintedCp_;
                const int cnt = std::clamp(p0, 1, cols * rows);
                std::vector<uint32_t> rep(static_cast<size_t>(cnt), repCp);
                onPrint(rep.data(), rep.size());
                lastPrintedCp_ = repCp;
                return;
            }
            break;
        }
        case 'c':  // DA1
            lastPrintedCp_ = 0;
            if (params.get(0, 0) == 0) emitReply("\x1b[?62;22c");
            return;
        case 'd': {  // VPA
            wrapPending_ = false;
            const int baseRow = originMode_ ? buf.scrollTop : 0;
            const int maxRow = originMode_ ? buf.scrollBottom : (rows - 1);
            buf.y = std::clamp(baseRow + std::max(1, p0) - 1, baseRow, maxRow);
            break;
        }
        case 'g':  // TBC
            if (params.get(0, 0) == 0) buf.setTabStop(buf.x, false);
            else if (params.get(0, 0) == 3) buf.clearTabStops();
            break;
        case 'h':
            if (params.get(0, 0) == 4) insertMode_ = true;
            break;
        case 'l':
            if (params.get(0, 0) == 4) insertMode_ = false;
            break;
        case 'm': handleSgr(params); break;
        case 'n': {  // DSR
            const int q = params.get(0, 0);
            if (q == 5) emitReply("\x1b[0n");
            else if (q == 6) {
                char reply[32];
                const int r = (originMode_ ? (buf.y - buf.scrollTop) : buf.y) + 1;
                std::snprintf(reply, sizeof(reply), "\x1b[%d;%dR", r, buf.x + 1);
                emitReply(reply);
            }
            return;
        }
        case 'r': {  // DECSTBM
            const int top = std::max(1, params.get(0, 1)) - 1;
            const int bot = std::min(rows, params.get(1, rows)) - 1;
            if (top < bot) {
                buf.scrollTop = top;
                buf.scrollBottom = bot;
            } else {
                buf.scrollTop = 0;
                buf.scrollBottom = rows - 1;
            }
            buf.x = 0;
            buf.y = originMode_ ? buf.scrollTop : 0;
            wrapPending_ = false;
            break;
        }
        case 's': onEscDispatch(0, '7'); break;
        case 't': {  // XTWINOPS 只读查询子集
            const int op = params.get(0, 0);
            if (op == 18 || op == 19) {
                char reply[32];
                std::snprintf(reply, sizeof(reply), "\x1b[%d;%d;%dt", op == 18 ? 8 : 9, rows, cols);
                emitReply(reply);
                return;
            }
            break;
        }
        case 'u': onEscDispatch(0, '8'); break;
        default: break;
    }
    lastPrintedCp_ = 0;
    bumpVersion();
}

void TerminalCore::onDcsDispatch(uint8_t prefix, uint8_t intermediate, uint8_t finalByte, const CsiParams& params,
                                 std::string_view payload) {
    (void)prefix;
    (void)params;
    lastPrintedCp_ = 0;
    // DECRQSS: DCS $ q Pt ST
    if (intermediate == '$' && finalByte == 'q') {
        const TerminalBuffer& buf = activeBuf();
        char reply[128];
        if (payload == "\"q") {
            std::snprintf(reply, sizeof(reply), "\x1bP1$r%d\"q\x1b\\", (curAttr.bg & kBgProtectedBit) ? 1 : 0);
            emitReply(reply);
        } else if (payload == "\"p") {
            emitReply("\x1bP1$r62;1\"p\x1b\\");
        } else if (payload == "r") {
            std::snprintf(reply, sizeof(reply), "\x1bP1$r%d;%dr\x1b\\", buf.scrollTop + 1, buf.scrollBottom + 1);
            emitReply(reply);
        } else if (payload == " q") {
            int st = 2;
            if (cursorShapeVt_ == CursorShape::Block) st = cursorBlinkVt_ ? 1 : 2;
            else if (cursorShapeVt_ == CursorShape::Underline) st = cursorBlinkVt_ ? 3 : 4;
            else st = cursorBlinkVt_ ? 5 : 6;
            std::snprintf(reply, sizeof(reply), "\x1bP1$r%d q\x1b\\", st);
            emitReply(reply);
        } else if (payload == "m") {
            std::string sgr = "0";
            if (curAttr.fg & kFgBoldBit) sgr += ";1";
            if (curAttr.bg & kBgDimBit) sgr += ";2";
            if (curAttr.bg & kBgItalicBit) sgr += ";3";
            if (curAttr.fg & kFgUnderlineBit) sgr += ";4";
            if (curAttr.fg & kFgBlinkBit) sgr += ";5";
            if (curAttr.fg & kFgInverseBit) sgr += ";7";
            if (curAttr.fg & kFgInvisibleBit) sgr += ";8";
            if (curAttr.fg & kFgStrikeBit) sgr += ";9";
            const auto fgMode = static_cast<TermColorMode>((curAttr.fg >> kColorModeShift) & 0x3u);
            const uint32_t fgVal = curAttr.fg & kColorValueMask;
            if (fgMode == TermColorMode::Palette16) {
                const uint32_t idx = fgVal & 0xFu;
                sgr += ";" + std::to_string(idx < 8 ? (30 + idx) : (90 + idx - 8));
            } else if (fgMode == TermColorMode::Palette256) {
                sgr += ";38;5;" + std::to_string(fgVal & 0xFFu);
            } else if (fgMode == TermColorMode::Rgb24) {
                sgr += ";38;2;" + std::to_string((fgVal >> 16) & 0xFFu) + ";" +
                       std::to_string((fgVal >> 8) & 0xFFu) + ";" + std::to_string(fgVal & 0xFFu);
            }
            const auto bgMode = static_cast<TermColorMode>((curAttr.bg >> kColorModeShift) & 0x3u);
            const uint32_t bgVal = curAttr.bg & kColorValueMask;
            if (bgMode == TermColorMode::Palette16) {
                const uint32_t idx = bgVal & 0xFu;
                sgr += ";" + std::to_string(idx < 8 ? (40 + idx) : (100 + idx - 8));
            } else if (bgMode == TermColorMode::Palette256) {
                sgr += ";48;5;" + std::to_string(bgVal & 0xFFu);
            } else if (bgMode == TermColorMode::Rgb24) {
                sgr += ";48;2;" + std::to_string((bgVal >> 16) & 0xFFu) + ";" +
                       std::to_string((bgVal >> 8) & 0xFFu) + ";" + std::to_string(bgVal & 0xFFu);
            }
            emitReply("\x1bP1$r" + sgr + "m\x1b\\");
        } else {
            emitReply("\x1bP0$r\x1b\\");
        }
    }
}

void TerminalCore::onOscDispatch(int ident, std::string_view payload) {
    lastPrintedCp_ = 0;
    if (ident == 0 || ident == 2) {
        if (onTitleChange) onTitleChange(utf8ToWide(payload));
    } else if (ident == 4) {
        // OSC 4 ; index ; spec|? [; index ; spec|?]...
        size_t pos = 0;
        bool changed = false;
        while (pos <= payload.size()) {
            const size_t s1 = payload.find(';', pos);
            if (s1 == std::string_view::npos) break;
            const std::string_view idxStr = payload.substr(pos, s1 - pos);
            const size_t s2 = payload.find(';', s1 + 1);
            const std::string_view spec =
                (s2 == std::string_view::npos) ? payload.substr(s1 + 1) : payload.substr(s1 + 1, s2 - s1 - 1);
            int idx = -1;
            if (!parseStrictUint(idxStr, idx)) idx = -1;
            if (idx >= 0 && idx < 256) {
                const uint32_t cur = paletteOverridden_[static_cast<size_t>(idx)]
                                         ? paletteOverrideRgb_[static_cast<size_t>(idx)]
                                         : defaultPaletteRgb_[static_cast<size_t>(idx)];
                if (spec == "?") {
                    emitReply("\x1b]4;" + std::to_string(idx) + ";" + formatOscColorRgb(cur) + "\x1b\\");
                } else {
                    uint32_t rgb = 0;
                    if (parseXColorSpec(spec, rgb)) {
                        paletteOverridden_[static_cast<size_t>(idx)] = true;
                        paletteOverrideRgb_[static_cast<size_t>(idx)] = rgb;
                        changed = true;
                    }
                }
            }
            if (s2 == std::string_view::npos) break;
            pos = s2 + 1;
        }
        if (changed) bumpVersion();
    } else if (ident >= 10 && ident <= 12) {
        int slot = ident - 10;
        size_t pos = 0;
        bool changed = false;
        while (pos <= payload.size() && slot < 3) {
            const size_t next = payload.find(';', pos);
            const std::string_view spec =
                (next == std::string_view::npos) ? payload.substr(pos) : payload.substr(pos, next - pos);
            if (spec == "?") {
                uint32_t rgb = themeFgRgb_;
                if (slot == 0) rgb = hasFgOverride_ ? fgOverrideRgb_ : themeFgRgb_;
                else if (slot == 1) rgb = hasBgOverride_ ? bgOverrideRgb_ : themeBgRgb_;
                else rgb = hasCursorOverride_ ? cursorOverrideRgb_ : themeCursorRgb_;
                emitReply("\x1b]" + std::to_string(10 + slot) + ";" + formatOscColorRgb(rgb) + "\x1b\\");
            } else {
                uint32_t rgb = 0;
                if (parseXColorSpec(spec, rgb)) {
                    if (slot == 0) { hasFgOverride_ = true; fgOverrideRgb_ = rgb; }
                    else if (slot == 1) { hasBgOverride_ = true; bgOverrideRgb_ = rgb; }
                    else { hasCursorOverride_ = true; cursorOverrideRgb_ = rgb; }
                    changed = true;
                }
            }
            if (next == std::string_view::npos) break;
            pos = next + 1;
            ++slot;
        }
        if (changed) bumpVersion();
    } else if (ident == 104) {
        if (payload.empty()) {
            paletteOverridden_.fill(false);
        } else {
            size_t pos = 0;
            while (pos <= payload.size()) {
                const size_t next = payload.find(';', pos);
                const std::string_view tok =
                    (next == std::string_view::npos) ? payload.substr(pos) : payload.substr(pos, next - pos);
                int idx = -1;
                if (parseStrictUint(tok, idx) && idx >= 0 && idx < 256) {
                    paletteOverridden_[static_cast<size_t>(idx)] = false;
                }
                if (next == std::string_view::npos) break;
                pos = next + 1;
            }
        }
        bumpVersion();
    } else if (ident == 110) {
        hasFgOverride_ = false;
        bumpVersion();
    } else if (ident == 111) {
        hasBgOverride_ = false;
        bumpVersion();
    } else if (ident == 112) {
        hasCursorOverride_ = false;
        bumpVersion();
    } else if (ident == 8) {
        const size_t semi = payload.find(';');
        if (semi == std::string_view::npos) {
            curAttr.ext.oscLinkId = 0;
        } else {
            const std::string_view uri = payload.substr(semi + 1);
            curAttr.ext.oscLinkId = internOscLink(uri);
        }
    } else if (ident == 52 && opt.allowOsc52Write) {
        const size_t semi = payload.find(';');
        if (semi != std::string_view::npos) {
            const std::string_view b64 = payload.substr(semi + 1);
            // 永久禁止远端 '?' 读取系统剪贴板
            if (b64 != "?" && onClipboardWrite) {
                // 简洁 Base64 解码
                static constexpr int kDec[256] = {
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
                    52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
                    -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
                    15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
                    -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
                    41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                };
                std::string decoded;
                decoded.reserve(b64.size() * 3 / 4);
                int val = 0;
                int bits = -8;
                for (unsigned char ch : b64) {
                    const int d = kDec[ch];
                    if (d < 0) continue;
                    val = (val << 6) + d;
                    bits += 6;
                    if (bits >= 0) {
                        decoded.push_back(static_cast<char>((val >> bits) & 0xFF));
                        bits -= 8;
                    }
                }
                onClipboardWrite(utf8ToWide(decoded));
            }
        }
    }
}

}  // namespace el::terminal::detail
