// 括号匹配（跳过注释/字符串）、代码折叠（花括号与缩进模式）、彩虹括号与吸顶作用域实现。
#include "el/editor/language.h"

#include <algorithm>
#include <vector>

namespace el::editor {

namespace {

bool isOpenBracket(char c) { return c == '(' || c == '[' || c == '{'; }
bool isCloseBracket(char c) { return c == ')' || c == ']' || c == '}'; }

char matchingOf(char c) {
    switch (c) {
        case '(': return ')';
        case '[': return ']';
        case '{': return '}';
        case ')': return '(';
        case ']': return '[';
        case '}': return '{';
        default: return '\0';
    }
}

int leadingIndentCols(std::string_view line, int tabSize, bool* outBlank = nullptr) {
    int cols = 0;
    size_t i = 0;
    while (i < line.size()) {
        if (line[i] == ' ') {
            ++cols;
            ++i;
        } else if (line[i] == '\t') {
            cols += tabSize - (cols % tabSize);
            ++i;
        } else {
            break;
        }
    }
    if (outBlank) *outBlank = (i >= line.size());
    return cols;
}

}  // namespace

BracketMatch matchBrackets(const Text& doc, SyntaxHighlighter& hl, size_t bytePos) {
    BracketMatch res;
    if (doc.isEmpty()) return res;
    bytePos = std::min(bytePos, doc.length());

    const LineInfo curLine = doc.lineAt(bytePos);
    std::vector<TokenSpan> spans;
    hl.tokensForLine(doc, curLine.number, spans);
    const size_t rel = bytePos - curLine.from;

    size_t anchorLineNum = curLine.number;
    size_t anchorByte = 0;
    char anchorCh = '\0';

    auto tryPick = [&](size_t idx) -> bool {
        if (idx >= curLine.text.size()) return false;
        const char ch = curLine.text[idx];
        if (!isOpenBracket(ch) && !isCloseBracket(ch)) return false;
        if (isTokenMaskedAt(spans, idx, curLine.text)) return false;
        anchorCh = ch;
        anchorByte = curLine.from + idx;
        return true;
    };

    if (!tryPick(rel) && !(rel > 0 && tryPick(rel - 1))) {
        return res;
    }

    res.found = true;
    res.openFrom = anchorByte;
    res.openTo = anchorByte + 1;

    const char target = matchingOf(anchorCh);
    const bool forward = isOpenBracket(anchorCh);
    constexpr size_t kMaxScanBytes = 32768;
    size_t scanned = 0;
    int depth = 0;

    if (forward) {
        const size_t totalLines = doc.lines();
        for (size_t ln = anchorLineNum; ln <= totalLines && scanned < kMaxScanBytes; ++ln) {
            const LineInfo li = (ln == anchorLineNum) ? curLine : doc.line(ln);
            if (ln != anchorLineNum) hl.tokensForLine(doc, ln, spans);
            size_t startCol = (ln == anchorLineNum) ? (anchorByte - li.from + 1) : 0;
            for (size_t c = startCol; c < li.text.size() && scanned < kMaxScanBytes; ++c, ++scanned) {
                const char ch = li.text[c];
                if (ch != anchorCh && ch != target) continue;
                if (isTokenMaskedAt(spans, c, li.text)) continue;
                if (ch == anchorCh) {
                    ++depth;
                } else if (depth == 0) {
                    res.matched = true;
                    res.closeFrom = li.from + c;
                    res.closeTo = res.closeFrom + 1;
                    return res;
                } else {
                    --depth;
                }
            }
            ++scanned;
        }
    } else {
        for (size_t ln = anchorLineNum; ln >= 1 && scanned < kMaxScanBytes; --ln) {
            const LineInfo li = (ln == anchorLineNum) ? curLine : doc.line(ln);
            if (ln != anchorLineNum) hl.tokensForLine(doc, ln, spans);
            const size_t limit = (ln == anchorLineNum) ? (anchorByte - li.from) : li.text.size();
            for (size_t idx = limit; idx > 0 && scanned < kMaxScanBytes; --idx, ++scanned) {
                const size_t c = idx - 1;
                const char ch = li.text[c];
                if (ch != anchorCh && ch != target) continue;
                if (isTokenMaskedAt(spans, c, li.text)) continue;
                if (ch == anchorCh) {
                    ++depth;
                } else if (depth == 0) {
                    res.matched = true;
                    res.openFrom = li.from + c;
                    res.openTo = res.openFrom + 1;
                    res.closeFrom = anchorByte;
                    res.closeTo = anchorByte + 1;
                    return res;
                } else {
                    --depth;
                }
            }
            ++scanned;
            if (ln == 1) break;
        }
    }
    return res;
}

std::optional<FoldRange> foldableAtLine(const Text& doc, SyntaxHighlighter& hl, size_t oneBasedLine, int tabSize) {
    tabSize = std::clamp(tabSize, 1, 16);
    const size_t totalLines = doc.lines();
    if (oneBasedLine < 1 || oneBasedLine >= totalLines) return std::nullopt;

    const LineInfo li = doc.line(oneBasedLine);
    std::vector<TokenSpan> spans;
    hl.tokensForLine(doc, oneBasedLine, spans);

    if (!hl.language().indentFolding) {
        int openRel = -1;
        char openCh = '\0';
        int balance = 0;
        for (size_t i = li.text.size(); i > 0; --i) {
            const size_t idx = i - 1;
            const char ch = li.text[idx];
            if (ch != '{' && ch != '}' && ch != '[' && ch != ']') continue;
            if (isTokenMaskedAt(spans, idx, li.text)) continue;
            if (ch == '}' || ch == ']') {
                ++balance;
            } else {
                if (balance > 0) {
                    --balance;
                } else {
                    openRel = static_cast<int>(idx);
                    openCh = ch;
                    break;
                }
            }
        }
        if (openRel >= 0) {
            const char closeCh = (openCh == '{') ? '}' : ']';
            int depth = 1;
            const size_t maxLookahead = std::min(totalLines, oneBasedLine + 2000);
            std::optional<FoldRange> found;
            hl.scanLines(doc, oneBasedLine + 1, maxLookahead,
                         [&](const LineInfo& nextLi, const std::vector<TokenSpan>& nextSpans) {
                             for (size_t c = 0; c < nextLi.text.size(); ++c) {
                                 const char ch = nextLi.text[c];
                                 if (ch != openCh && ch != closeCh) continue;
                                 if (isTokenMaskedAt(nextSpans, c, nextLi.text)) continue;
                                 if (ch == openCh) {
                                     ++depth;
                                 } else if (--depth == 0) {
                                     if (nextLi.number > oneBasedLine) {
                                         FoldRange fr{ oneBasedLine, nextLi.number,
                                                       li.from + static_cast<size_t>(openRel) + 1, nextLi.from + c };
                                         if (fr.toPos > fr.fromPos) found = fr;
                                     }
                                     return false;
                                 }
                             }
                             return true;
                         });
            return found;
        }
    }

    bool blank = false;
    const int baseIndent = leadingIndentCols(li.text, tabSize, &blank);
    if (blank) return std::nullopt;

    size_t lastNonBlank = oneBasedLine;
    const size_t maxLookahead = std::min(totalLines, oneBasedLine + 1000);
    doc.forEachLine(oneBasedLine + 1, maxLookahead, [&](const LineInfo& nextLi) {
        bool nextBlank = false;
        const int nextIndent = leadingIndentCols(nextLi.text, tabSize, &nextBlank);
        if (nextBlank) return true;
        if (nextIndent > baseIndent) {
            lastNonBlank = nextLi.number;
            return true;
        }
        return false;
    });
    if (lastNonBlank > oneBasedLine) {
        const LineInfo endLi = doc.line(lastNonBlank);
        return FoldRange{ oneBasedLine, lastNonBlank, li.to, endLi.to };
    }
    return std::nullopt;
}

std::vector<FoldRange> allFoldableRanges(const Text& doc, SyntaxHighlighter& hl, size_t maxLinesToScan, int tabSize) {
    tabSize = std::clamp(tabSize, 1, 16);
    std::vector<FoldRange> out;
    const size_t limit = std::min(doc.lines(), maxLinesToScan);
    if (limit <= 1) return out;

    // 花括号/方括号语言：O(N) 单遍括号栈线性扫描
    if (!hl.language().indentFolding) {
        struct OpenEntry {
            size_t line = 0;
            size_t fromPos = 0;
            char openCh = '{';
        };
        std::vector<OpenEntry> stack;
        stack.reserve(64);
        std::vector<FoldRange> collected;

        hl.scanLines(doc, 1, limit, [&](const LineInfo& li, const std::vector<TokenSpan>& spans) {
            for (size_t c = 0; c < li.text.size(); ++c) {
                const char ch = li.text[c];
                if (ch != '{' && ch != '}' && ch != '[' && ch != ']') continue;
                if (isTokenMaskedAt(spans, c, li.text)) continue;
                if (ch == '{' || ch == '[') {
                    stack.push_back(OpenEntry{ li.number, li.from + c + 1, ch });
                } else {
                    const char need = (ch == '}') ? '{' : '[';
                    if (!stack.empty() && stack.back().openCh == need) {
                        const OpenEntry open = stack.back();
                        stack.pop_back();
                        const size_t toPos = li.from + c;
                        if (li.number > open.line && toPos > open.fromPos) {
                            collected.push_back(FoldRange{ open.line, li.number, open.fromPos, toPos });
                        }
                    }
                }
            }
            return true;
        });
        std::stable_sort(collected.begin(), collected.end(), [](const FoldRange& a, const FoldRange& b) {
            if (a.fromLine != b.fromLine) return a.fromLine < b.fromLine;
            return a.toLine > b.toLine;
        });
        for (const auto& fr : collected) {
            if (!out.empty() && out.back().fromLine == fr.fromLine) continue;
            out.push_back(fr);
        }
        return out;
    }

    // 缩进语言：O(N) 单遍缩进栈扫描
    struct IndentFrame {
        size_t startLine = 0;
        size_t startLineTo = 0;
        int indent = 0;
    };
    std::vector<IndentFrame> istack;
    size_t prevNonBlankLine = 0;
    size_t prevNonBlankTo = 0;
    for (size_t ln = 1; ln <= limit; ++ln) {
        const LineInfo li = doc.line(ln);
        bool blank = false;
        const int ind = leadingIndentCols(li.text, tabSize, &blank);
        if (blank) continue;
        while (!istack.empty() && ind <= istack.back().indent) {
            const IndentFrame closed = istack.back();
            istack.pop_back();
            if (prevNonBlankLine > closed.startLine) {
                out.push_back(FoldRange{ closed.startLine, prevNonBlankLine, closed.startLineTo, prevNonBlankTo });
            }
        }
        istack.push_back(IndentFrame{ ln, li.to, ind });
        prevNonBlankLine = ln;
        prevNonBlankTo = li.to;
    }
    while (!istack.empty()) {
        const IndentFrame closed = istack.back();
        istack.pop_back();
        if (prevNonBlankLine > closed.startLine) {
            out.push_back(FoldRange{ closed.startLine, prevNonBlankLine, closed.startLineTo, prevNonBlankTo });
        }
    }
    std::sort(out.begin(), out.end(), [](const FoldRange& a, const FoldRange& b) {
        return a.fromLine < b.fromLine;
    });
    return out;
}

int computeAutoIndent(const Text& doc, size_t bytePos, int tabSize) {
    tabSize = std::clamp(tabSize, 1, 16);
    const LineInfo li = doc.lineAt(bytePos);
    const size_t rel = std::min(bytePos - li.from, li.text.size());
    int indent = leadingIndentCols(li.text, tabSize);

    size_t scan = rel;
    while (scan > 0 && (li.text[scan - 1] == ' ' || li.text[scan - 1] == '\t')) --scan;
    if (scan > 0) {
        const char prev = li.text[scan - 1];
        if (prev == '{' || prev == '(' || prev == '[' || prev == ':') {
            indent += tabSize;
        }
    }
    return indent;
}

std::vector<BracketColorSpan> computeLineBracketDepths(const Text& doc, SyntaxHighlighter& hl,
                                                       size_t oneBasedLine, int /*maxLookbackLines*/) {
    std::vector<BracketColorSpan> out;
    if (doc.isEmpty() || oneBasedLine < 1 || oneBasedLine > doc.lines()) return out;

    const LineInfo targetLi = doc.line(oneBasedLine);
    bool hasAny = false;
    for (char ch : targetLi.text) {
        if (isOpenBracket(ch) || isCloseBracket(ch)) {
            hasAny = true;
            break;
        }
    }
    if (!hasAny) return out;

    std::string stack = hl.bracketStackBeforeLine(doc, oneBasedLine);

    std::vector<TokenSpan> curSpans;
    hl.tokensForLine(doc, oneBasedLine, curSpans);
    for (size_t i = 0; i < targetLi.text.size(); ++i) {
        const char ch = targetLi.text[i];
        if (!isOpenBracket(ch) && !isCloseBracket(ch)) continue;
        if (isTokenMaskedAt(curSpans, i, targetLi.text)) continue;
        if (isOpenBracket(ch)) {
            const uint8_t d = static_cast<uint8_t>(stack.size() % 6u);
            stack.push_back(ch);
            out.push_back(BracketColorSpan{ static_cast<uint32_t>(i), d, false });
        } else {
            const char need = matchingOf(ch);
            bool matched = false;
            uint8_t d = 0;
            if (!stack.empty() && stack.back() == need) {
                stack.pop_back();
                d = static_cast<uint8_t>(stack.size() % 6u);
                matched = true;
            } else {
                for (size_t k = stack.size(); k > 0; --k) {
                    if (stack[k - 1] == need) {
                        stack.resize(k - 1);
                        d = static_cast<uint8_t>(stack.size() % 6u);
                        matched = true;
                        break;
                    }
                }
            }
            out.push_back(BracketColorSpan{ static_cast<uint32_t>(i), d, !matched });
        }
    }
    return out;
}

std::vector<StickyScopeLine> computeStickyScopes(const Text& doc, SyntaxHighlighter& hl,
                                                 size_t topVisibleLogicalLine, int maxDepth,
                                                 int maxLookbackLines, int tabSize) {
    tabSize = std::clamp(tabSize, 1, 16);
    std::vector<StickyScopeLine> out;
    if (doc.isEmpty() || topVisibleLogicalLine <= 1 || maxDepth <= 0) return out;
    topVisibleLogicalLine = std::min(topVisibleLogicalLine, doc.lines());

    const size_t lookback = static_cast<size_t>(std::max(16, maxLookbackLines));
    const size_t startLine = (topVisibleLogicalLine > lookback) ? (topVisibleLogicalLine - lookback) : 1;

    if (!hl.language().indentFolding) {
        std::vector<size_t> scopeLines;
        scopeLines.reserve(16);
        size_t prevNonBlankLine = 0;
        if (startLine > 1) {
            const LineInfo pre = doc.line(startLine - 1);
            if (pre.text.find_first_not_of(" \t") != std::string_view::npos) prevNonBlankLine = startLine - 1;
        }

        if (startLine < topVisibleLogicalLine) {
            hl.scanLines(doc, startLine, topVisibleLogicalLine - 1,
                         [&](const LineInfo& li, const std::vector<TokenSpan>& spans) {
                             for (size_t i = 0; i < li.text.size(); ++i) {
                                 const char ch = li.text[i];
                                 if (ch != '{' && ch != '}') continue;
                                 if (isTokenMaskedAt(spans, i, li.text)) continue;
                                 if (ch == '{') {
                                     bool onlyBrace = true;
                                     for (size_t k = 0; k < i; ++k) {
                                         if (li.text[k] != ' ' && li.text[k] != '\t') {
                                             onlyBrace = false;
                                             break;
                                         }
                                     }
                                     const size_t headerLine =
                                         (onlyBrace && prevNonBlankLine == li.number - 1) ? prevNonBlankLine : li.number;
                                     scopeLines.push_back(headerLine);
                                 } else if (!scopeLines.empty()) {
                                     scopeLines.pop_back();
                                 }
                             }
                             if (li.text.find_first_not_of(" \t") != std::string_view::npos) {
                                 prevNonBlankLine = li.number;
                             }
                             return true;
                         });
        }
        for (size_t sLine : scopeLines) {
            if (!out.empty() && out.back().logicalLine == sLine) continue;
            out.push_back(StickyScopeLine{ sLine, std::string(doc.line(sLine).text) });
            if (static_cast<int>(out.size()) >= maxDepth) break;
        }
        return out;
    }

    bool topBlank = false;
    int curIndent = leadingIndentCols(doc.line(topVisibleLogicalLine).text, tabSize, &topBlank);
    if (topBlank) {
        for (size_t ln = topVisibleLogicalLine + 1; ln <= std::min(doc.lines(), topVisibleLogicalLine + 16); ++ln) {
            bool b = false;
            const int ind = leadingIndentCols(doc.line(ln).text, tabSize, &b);
            if (!b) {
                curIndent = ind;
                break;
            }
        }
    }
    std::vector<StickyScopeLine> rev;
    for (size_t ln = topVisibleLogicalLine - 1; ln >= startLine; --ln) {
        const LineInfo li = doc.line(ln);
        bool b = false;
        const int ind = leadingIndentCols(li.text, tabSize, &b);
        if (!b && ind < curIndent) {
            rev.push_back(StickyScopeLine{ ln, li.text });
            curIndent = ind;
            if (curIndent == 0 || static_cast<int>(rev.size()) >= maxDepth) break;
        }
        if (ln == 1) break;
    }
    std::reverse(rev.begin(), rev.end());
    return rev;
}

}  // namespace el::editor
