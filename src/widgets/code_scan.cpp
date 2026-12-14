// 代码扫描器：语言规则表驱动的一套词法扫描，产出按行分段的着色片段。
// 新增语言只加一张表，扫描核心不感知具体语言。
#include "code_internal.h"
#include "el/core/composer.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::ui::detail {
namespace {

constexpr int kTabWidth = 4;  // 制表位宽度：扫描期就展开成空格，绘制期不再处理 Tab

bool equalsWord(std::wstring_view word, const wchar_t* target, bool ignoreCase) {
    if (!target) return false;
    const size_t len = std::wcslen(target);
    if (word.size() != len) return false;
    if (!ignoreCase) return word.compare(0, len, target, len) == 0;
    for (size_t i = 0; i < len; ++i) {
        if (asciiLower(word[i]) != asciiLower(target[i])) return false;
    }
    return true;
}

bool matchWordList(std::wstring_view word, const wchar_t* const* list, size_t count, bool ignoreCase) {
    for (size_t i = 0; i < count; ++i) {
        if (equalsWord(word, list[i], ignoreCase)) return true;
    }
    return false;
}

bool isIdentStart(wchar_t c) {
    return std::iswalpha(static_cast<wint_t>(c)) != 0 || c == L'_' || c > 0x7F;
}

bool isIdentBody(wchar_t c) {
    return isIdentStart(c) || std::iswdigit(static_cast<wint_t>(c)) != 0;
}

bool isAsciiDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

bool isHexDigit(wchar_t c) {
    return isAsciiDigit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

bool isPascalCase(std::wstring_view w) {
    if (w.size() < 2 || w[0] < L'A' || w[0] > L'Z') return false;
    bool hasLower = false;
    for (size_t i = 1; i < w.size(); ++i) {
        if (w[i] >= L'a' && w[i] <= L'z') hasLower = true;
    }
    return hasLower;
}

bool isAllCapsMacro(std::wstring_view w) {
    if (w.size() < 2) return false;
    bool hasUpper = false;
    for (const wchar_t c : w) {
        if (c >= L'A' && c <= L'Z') {
            hasUpper = true;
        } else if (!(c >= L'0' && c <= L'9') && c != L'_') {
            return false;
        }
    }
    return hasUpper;
}

bool matchesAt(const std::wstring& code, size_t pos, const wchar_t* token) {
    if (!token || !*token) return false;
    const size_t len = std::wcslen(token);
    return pos + len <= code.size() && code.compare(pos, len, token) == 0;
}

size_t skipHorizSpace(const std::wstring& code, size_t pos) {
    while (pos < code.size() && (code[pos] == L' ' || code[pos] == L'\t')) ++pos;
    return pos;
}

struct Scanner {
    const std::wstring& code;
    const CodeLanguage& lang;
    ScannedLines lines{ 1 };
    std::vector<uint8_t> lineCleanEnd;
    std::vector<size_t> lineEndOffsets;
    size_t i = 0;
    int col = 0;
    bool lineBegin = true;
    bool inPreprocLine = false;
    bool inXmlTag = false;
    int braceDepth = 0;

    // 轻量上下文状态（用于识别 .prop / ::Type / Enum::Member）
    CodeToken prevToken = CodeToken::Plain;
    CodeToken scopeLeftToken = CodeToken::Plain;
    bool afterDot = false;
    bool afterScope = false;

    void appendSpan(CodeToken kind, std::wstring_view slice) {
        if (slice.empty()) return;
        auto& spans = lines.back();
        if (!spans.empty() && spans.back().kind == kind) {
            spans.back().text.append(slice);
        } else {
            spans.push_back(CodeSpanText{ kind, std::wstring(slice) });
        }
    }

    void emit(CodeToken kind, size_t begin, size_t end) {
        size_t cursor = begin;
        while (cursor < end) {
            const wchar_t ch = code[cursor];
            if (ch == L'\r') {
                ++cursor;
                continue;
            }
            if (ch == L'\n') {
                // 跨行 token 内部换行：明确标记行末非干净顶层状态（覆盖块注释/三引号/原始串/模板串中间空行）
                lineCleanEnd.push_back(0u);
                lineEndOffsets.push_back(cursor + 1);
                lines.emplace_back();
                col = 0;
                ++cursor;
                continue;
            }
            if (ch == L'\t') {
                const int spaces = kTabWidth - (col % kTabWidth);
                appendSpan(kind, std::wstring(static_cast<size_t>(spaces), L' '));
                col += spaces;
                ++cursor;
                continue;
            }
            size_t run = cursor + 1;
            while (run < end && code[run] != L'\r' && code[run] != L'\n' && code[run] != L'\t') ++run;
            appendSpan(kind, std::wstring_view(code.data() + cursor, run - cursor));
            col += static_cast<int>(run - cursor);
            cursor = run;
        }
    }

    void resetContext() {
        afterDot = false;
        afterScope = false;
    }

    void finishNewline() {
        const bool continued = (i > 0 && code[i - 1] == L'\\');
        const bool cleanEnd = !continued && !inPreprocLine && !inXmlTag && (!lang.cssRules || braceDepth == 0);
        lineCleanEnd.push_back(cleanEnd ? 1u : 0u);
        lineEndOffsets.push_back(i + 1);
        lines.emplace_back();
        col = 0;
        ++i;
        lineBegin = true;
        if (!continued) inPreprocLine = false;
        resetContext();
    }

    bool tryScanComments() {
        if (matchesAt(code, i, lang.lineComment)) {
            const size_t newline = code.find(L'\n', i);
            const size_t stop = newline == std::wstring::npos ? code.size() : newline;
            emit(CodeToken::Comment, i, stop);
            i = stop;
            lineBegin = false;
            resetContext();
            return true;
        }
        if (matchesAt(code, i, lang.blockCommentOpen)) {
            const size_t openLen = std::wcslen(lang.blockCommentOpen);
            const size_t close = code.find(lang.blockCommentClose, i + openLen);
            const size_t stop = close == std::wstring::npos
                                    ? code.size()
                                    : close + std::wcslen(lang.blockCommentClose);
            emit(CodeToken::Comment, i, stop);
            i = stop;
            lineBegin = false;
            resetContext();
            return true;
        }
        return false;
    }

    bool tryScanPreprocessor() {
        if (!lang.preprocessor || code[i] != L'#' || !lineBegin) return false;
        size_t j = skipHorizSpace(code, i + 1);
        const size_t wordStart = j;
        while (j < code.size() && isIdentBody(code[j])) ++j;
        const std::wstring_view directive(code.data() + wordStart, j - wordStart);
        emit(CodeToken::Preproc, i, j);
        i = j;
        lineBegin = false;
        inPreprocLine = true;
        resetContext();

        // #include <...> / #import <...> 路径单独着为 String 色
        if (directive == L"include" || directive == L"import") {
            const size_t afterSpace = skipHorizSpace(code, i);
            if (afterSpace > i) {
                emit(CodeToken::Plain, i, afterSpace);
                i = afterSpace;
            }
            if (i < code.size() && code[i] == L'<') {
                size_t close = i + 1;
                while (close < code.size() && code[close] != L'>' && code[close] != L'\n') ++close;
                if (close < code.size() && code[close] == L'>') ++close;
                emit(CodeToken::String, i, close);
                i = close;
            }
        }
        return true;
    }

    // 解析 C++ R"delim(...)delim" 或带前缀 LR"..." / u8R"..."
    bool tryScanRawCppString() {
        if (!lang.rawCppString) return false;
        size_t p = i;
        if (matchesAt(code, p, L"u8R\"")) {
            p += 3;
        } else if ((code[p] == L'L' || code[p] == L'u' || code[p] == L'U') && matchesAt(code, p + 1, L"R\"")) {
            p += 2;
        } else if (matchesAt(code, p, L"R\"")) {
            p += 1;
        } else {
            return false;
        }
        // p 指向 '"'
        const size_t delimStart = p + 1;
        size_t paren = delimStart;
        while (paren < code.size() && paren - delimStart <= 16 && code[paren] != L'(') {
            const wchar_t d = code[paren];
            if (d == L' ' || d == L'\t' || d == L'\r' || d == L'\n' || d == L')' || d == L'\\') return false;
            ++paren;
        }
        if (paren >= code.size() || code[paren] != L'(') return false;
        const std::wstring closeSeq = L")" + code.substr(delimStart, paren - delimStart) + L"\"";
        const size_t close = code.find(closeSeq, paren + 1);
        const size_t stop = close == std::wstring::npos ? code.size() : close + closeSeq.size();
        emit(CodeToken::String, i, stop);
        i = stop;
        lineBegin = false;
        prevToken = CodeToken::String;
        resetContext();
        return true;
    }

    // 解析 Python 三引号 """...""" / '''...'''（含 f/r/b 前缀）
    bool tryScanTripleQuote() {
        if (!lang.tripleQuoteString) return false;
        size_t p = i;
        if (lang.stringPrefix) {
            while (p < code.size() && p - i < 2) {
                const wchar_t lc = asciiLower(code[p]);
                if (lc == L'f' || lc == L'r' || lc == L'b' || lc == L'u') {
                    ++p;
                } else {
                    break;
                }
            }
        }
        const wchar_t* quote3 = nullptr;
        if (matchesAt(code, p, L"\"\"\"")) quote3 = L"\"\"\"";
        else if (matchesAt(code, p, L"'''")) quote3 = L"'''";
        else return false;

        size_t j = p + 3;
        while (j < code.size()) {
            if (code[j] == L'\\' && j + 1 < code.size()) {
                j += 2;
                continue;
            }
            if (matchesAt(code, j, quote3)) {
                j += 3;
                break;
            }
            ++j;
        }
        emit(CodeToken::String, i, j);
        i = j;
        lineBegin = false;
        prevToken = CodeToken::String;
        resetContext();
        return true;
    }

    size_t scanQuoted(size_t quotePos, wchar_t quote, bool allowMultiline, bool doubleQuoteEscape) {
        size_t j = quotePos + 1;
        while (j < code.size()) {
            const wchar_t ch = code[j];
            if (!allowMultiline && ch == L'\n') break;
            if (!doubleQuoteEscape && ch == L'\\' && j + 1 < code.size()) {
                j += 2;
                continue;
            }
            if (ch == quote) {
                if (doubleQuoteEscape && j + 1 < code.size() && code[j + 1] == quote) {
                    j += 2;
                    continue;
                }
                ++j;
                break;
            }
            ++j;
        }
        return j;
    }

    bool tryScanStringOrChar() {
        // 1. 字符串前缀（L"..." / u8"..." / f"..." / r"..." / @"..." / $"..."）
        if (lang.stringPrefix) {
            size_t q = i;
            if (matchesAt(code, i, L"u8") && (code[i + 2] == L'"' || (lang.charLiteral && code[i + 2] == L'\''))) {
                q = i + 2;
            } else if ((code[i] == L'L' || code[i] == L'u' || code[i] == L'U' ||
                        asciiLower(code[i]) == L'f' || asciiLower(code[i]) == L'r' ||
                        asciiLower(code[i]) == L'b' || code[i] == L'@' || code[i] == L'$') &&
                       i + 1 < code.size()) {
                if (code[i + 1] == L'"' ||
                    ((lang.singleQuoteString || lang.charLiteral) && code[i + 1] == L'\'')) {
                    q = i + 1;
                } else if (i + 2 < code.size() && (code[i + 2] == L'"' || (lang.singleQuoteString && code[i + 2] == L'\''))) {
                    const wchar_t a = asciiLower(code[i]);
                    const wchar_t b = asciiLower(code[i + 1]);
                    if ((a == L'f' && b == L'r') || (a == L'r' && b == L'f') ||
                        (a == L'b' && b == L'r') || (a == L'r' && b == L'b') ||
                        (a == L'$' && b == L'@') || (a == L'@' && b == L'$')) {
                        q = i + 2;
                    }
                }
            }
            // Rust 原始字符串 r#"..."# / r##"..."##
            if (q == i && asciiLower(code[i]) == L'r' && i + 1 < code.size() && code[i + 1] == L'#') {
                size_t hashes = 0;
                while (i + 1 + hashes < code.size() && code[i + 1 + hashes] == L'#') ++hashes;
                if (i + 1 + hashes < code.size() && code[i + 1 + hashes] == L'"') {
                    const std::wstring closeSeq = L"\"" + std::wstring(hashes, L'#');
                    const size_t close = code.find(closeSeq, i + 2 + hashes);
                    const size_t stop = close == std::wstring::npos ? code.size() : close + closeSeq.size();
                    emit(CodeToken::String, i, stop);
                    i = stop;
                    lineBegin = false;
                    prevToken = CodeToken::String;
                    resetContext();
                    return true;
                }
            }
            if (q > i) {
                const bool singleLine = !lang.tripleQuoteString;
                const size_t stop = scanQuoted(q, code[q], !singleLine, false);
                emit(CodeToken::String, i, stop);
                i = stop;
                lineBegin = false;
                prevToken = CodeToken::String;
                resetContext();
                return true;
            }
        }

        const wchar_t c = code[i];
        if (c == L'"' || (lang.singleQuoteString && c == L'\'')) {
            const bool sqlDoubleQuote = lang.ignoreCase && c == L'\'' && lang.singleQuoteString;
            const size_t stop = scanQuoted(i, c, false, sqlDoubleQuote);
            CodeToken kind = CodeToken::String;
            if (lang.keyColonProperty && c == L'"') {
                const size_t after = skipHorizSpace(code, stop);
                if (after < code.size() && code[after] == L':') kind = CodeToken::Property;
            }
            emit(kind, i, stop);
            i = stop;
            lineBegin = false;
            prevToken = kind;
            resetContext();
            return true;
        }
        if (lang.backtickString && c == L'`') {
            const size_t stop = scanQuoted(i, L'`', !lang.markdownRules, false);
            emit(CodeToken::String, i, stop);
            i = stop;
            lineBegin = false;
            prevToken = CodeToken::String;
            resetContext();
            return true;
        }
        if (lang.charLiteral && c == L'\'') {
            // Rust 生命周期 'a / 'static：单引号后是标识符且后面没有紧跟闭合单引号
            if (i + 1 < code.size() && isIdentStart(code[i + 1])) {
                size_t p = i + 1;
                while (p < code.size() && isIdentBody(code[p])) ++p;
                if (p >= code.size() || code[p] != L'\'') {
                    emit(CodeToken::Type, i, p);
                    i = p;
                    lineBegin = false;
                    prevToken = CodeToken::Type;
                    resetContext();
                    return true;
                }
            }
            const size_t stop = scanQuoted(i, L'\'', false, false);
            emit(CodeToken::String, i, stop);
            i = stop;
            lineBegin = false;
            prevToken = CodeToken::String;
            resetContext();
            return true;
        }
        return false;
    }

    bool tryScanXml() {
        if (!lang.xmlTags) return false;
        const wchar_t c = code[i];
        if (!inXmlTag) {
            if (c == L'<') {
                if (matchesAt(code, i, L"<!") || matchesAt(code, i, L"<?")) {
                    const size_t close = code.find(L'>', i + 2);
                    const size_t stop = close == std::wstring::npos ? code.size() : close + 1;
                    emit(CodeToken::Preproc, i, stop);
                    i = stop;
                    lineBegin = false;
                    return true;
                }
                size_t p = i + 1;
                if (p < code.size() && code[p] == L'/') ++p;
                emit(CodeToken::Punct, i, p);
                i = p;
                if (i < code.size() && isIdentStart(code[i])) {
                    size_t j = i + 1;
                    while (j < code.size() && (isIdentBody(code[j]) || code[j] == L'-' || code[j] == L':')) ++j;
                    emit(CodeToken::Keyword, i, j);
                    i = j;
                    inXmlTag = true;
                }
                lineBegin = false;
                return true;
            }
            if (c == L'&') {
                size_t j = i + 1;
                if (j < code.size() && code[j] == L'#') ++j;
                while (j < code.size() && isIdentBody(code[j])) ++j;
                if (j > i + 1 && j < code.size() && code[j] == L';') {
                    emit(CodeToken::Macro, i, j + 1);
                    i = j + 1;
                    lineBegin = false;
                    return true;
                }
            }
            size_t j = i + 1;
            while (j < code.size() && code[j] != L'<' && code[j] != L'&' && code[j] != L'\n' &&
                   code[j] != L'\r' && code[j] != L'\t') {
                ++j;
            }
            emit(CodeToken::Plain, i, j);
            i = j;
            lineBegin = false;
            return true;
        }
        // 在 <tag ...> 内部
        if (matchesAt(code, i, L"/>")) {
            emit(CodeToken::Punct, i, i + 2);
            i += 2;
            inXmlTag = false;
            return true;
        }
        if (c == L'>') {
            emit(CodeToken::Punct, i, i + 1);
            ++i;
            inXmlTag = false;
            return true;
        }
        if (c == L'"' || c == L'\'') {
            const size_t stop = scanQuoted(i, c, false, false);
            emit(CodeToken::String, i, stop);
            i = stop;
            return true;
        }
        if (isIdentStart(c)) {
            size_t j = i + 1;
            while (j < code.size() && (isIdentBody(code[j]) || code[j] == L'-' || code[j] == L':')) ++j;
            emit(CodeToken::Property, i, j);
            i = j;
            return true;
        }
        emit(CodeToken::Punct, i, i + 1);
        ++i;
        return true;
    }

    bool tryScanMarkdown() {
        if (!lang.markdownRules) return false;
        const wchar_t c = code[i];
        if (lineBegin) {
            if (matchesAt(code, i, L"```")) {
                const size_t nl = code.find(L'\n', i);
                const size_t stop = nl == std::wstring::npos ? code.size() : nl;
                emit(CodeToken::Preproc, i, stop);
                i = stop;
                lineBegin = false;
                return true;
            }
            if (c == L'#') {
                size_t p = i;
                while (p < code.size() && code[p] == L'#') ++p;
                if (p - i <= 6 && p < code.size() && code[p] == L' ') {
                    const size_t nl = code.find(L'\n', i);
                    const size_t stop = nl == std::wstring::npos ? code.size() : nl;
                    emit(CodeToken::Keyword, i, stop);
                    i = stop;
                    lineBegin = false;
                    return true;
                }
            }
            if (c == L'>') {
                const size_t nl = code.find(L'\n', i);
                const size_t stop = nl == std::wstring::npos ? code.size() : nl;
                emit(CodeToken::Comment, i, stop);
                i = stop;
                lineBegin = false;
                return true;
            }
            if ((c == L'-' || c == L'*' || c == L'+') && i + 1 < code.size() && code[i + 1] == L' ') {
                emit(CodeToken::Keyword, i, i + 1);
                ++i;
                lineBegin = false;
                return true;
            }
        }
        if (c == L'`') {
            const size_t stop = scanQuoted(i, L'`', false, false);
            emit(CodeToken::String, i, stop);
            i = stop;
            lineBegin = false;
            return true;
        }
        if (c == L'[' || c == L']' || c == L'(' || c == L')') {
            emit(CodeToken::Punct, i, i + 1);
            ++i;
            lineBegin = false;
            return true;
        }
        size_t j = i + 1;
        while (j < code.size() && code[j] != L'`' && code[j] != L'[' && code[j] != L']' &&
               code[j] != L'(' && code[j] != L')' && code[j] != L'\n' && code[j] != L'\r' && code[j] != L'\t') {
            ++j;
        }
        emit(CodeToken::Plain, i, j);
        i = j;
        lineBegin = false;
        return true;
    }

    bool tryScanSpecialTokens() {
        const wchar_t c = code[i];
        // @decorator / @media
        if (lang.atDirective && c == L'@' && i + 1 < code.size() && isIdentStart(code[i + 1])) {
            size_t j = i + 2;
            while (j < code.size() && (isIdentBody(code[j]) || code[j] == L'-')) ++j;
            emit(CodeToken::Preproc, i, j);
            i = j;
            lineBegin = false;
            prevToken = CodeToken::Preproc;
            resetContext();
            return true;
        }
        // $VAR / ${VAR}
        if (lang.shellVars && c == L'$' && i + 1 < code.size()) {
            size_t j = i + 1;
            if (code[j] == L'{') {
                const size_t close = code.find(L'}', j + 1);
                const size_t nl = code.find(L'\n', j + 1);
                if (close != std::wstring::npos && (nl == std::wstring::npos || close < nl)) {
                    j = close + 1;
                } else {
                    ++j;
                }
            } else if (isIdentStart(code[j])) {
                ++j;
                while (j < code.size() && isIdentBody(code[j])) ++j;
            } else {
                ++j;  // $?, $!, $1 等
            }
            emit(CodeToken::Property, i, j);
            i = j;
            lineBegin = false;
            prevToken = CodeToken::Property;
            resetContext();
            return true;
        }
        // CSS #hex 颜色或 #id 选择器
        if (lang.cssRules && c == L'#' && i + 1 < code.size()) {
            size_t j = i + 1;
            bool allHex = true;
            while (j < code.size() && (isIdentBody(code[j]) || code[j] == L'-')) {
                if (!isHexDigit(code[j])) allHex = false;
                ++j;
            }
            const size_t hexLen = j - (i + 1);
            const CodeToken kind =
                (allHex && (hexLen == 3 || hexLen == 4 || hexLen == 6 || hexLen == 8))
                    ? CodeToken::Number
                    : CodeToken::Function;
            emit(kind, i, j);
            i = j;
            lineBegin = false;
            prevToken = kind;
            resetContext();
            return true;
        }
        // YAML 文档分割线 --- / ...
        if (lang.keyColonProperty && !lang.cFamilyHeuristics && lineBegin &&
            (matchesAt(code, i, L"---") || matchesAt(code, i, L"..."))) {
            emit(CodeToken::Preproc, i, i + 3);
            i += 3;
            lineBegin = false;
            return true;
        }
        return false;
    }

    bool tryScanNumber() {
        const wchar_t c = code[i];
        const bool dotFloat = (c == L'.' && i + 1 < code.size() && isAsciiDigit(code[i + 1]));
        if (!isAsciiDigit(c) && !dotFloat) return false;

        size_t j = i;
        if (c == L'0' && j + 1 < code.size() &&
            (asciiLower(code[j + 1]) == L'x' || asciiLower(code[j + 1]) == L'b' || asciiLower(code[j + 1]) == L'o')) {
            j += 2;
            while (j < code.size() && (isHexDigit(code[j]) || code[j] == L'\'' || code[j] == L'_')) ++j;
        } else {
            if (dotFloat) ++j;
            while (j < code.size()) {
                const wchar_t d = code[j];
                if (isAsciiDigit(d) || d == L'.' || d == L'\'' || d == L'_') {
                    // 不吞掉 .. 范围运算符（Rust/YAML）
                    if (d == L'.' && j + 1 < code.size() && code[j + 1] == L'.') break;
                    ++j;
                    continue;
                }
                if ((asciiLower(d) == L'e' || asciiLower(d) == L'p') && j + 1 < code.size() &&
                    (isAsciiDigit(code[j + 1]) || code[j + 1] == L'+' || code[j + 1] == L'-')) {
                    j += 2;
                    continue;
                }
                break;
            }
        }
        // 数字后缀（u / ull / f / i32 / px / rem / % 等）
        if (j < code.size() && code[j] == L'%') {
            ++j;
        } else {
            while (j < code.size() && isIdentBody(code[j])) ++j;
        }
        emit(CodeToken::Number, i, j);
        i = j;
        lineBegin = false;
        prevToken = CodeToken::Number;
        resetContext();
        return true;
    }

    bool tryScanIdentifier() {
        const wchar_t c = code[i];
        if (!isIdentStart(c)) return false;

        size_t j = i + 1;
        const bool allowDash = lang.cssRules || (lang.keyColonProperty && !lang.cFamilyHeuristics);
        while (j < code.size() && (isIdentBody(code[j]) || (allowDash && code[j] == L'-'))) ++j;

        // Rust 宏调用 println!(...) / vec![...]
        if (lang.cFamilyHeuristics && j < code.size() && code[j] == L'!') {
            const size_t afterBang = skipHorizSpace(code, j + 1);
            const wchar_t openCh = afterBang < code.size() ? code[afterBang] : L'\0';
            if (openCh == L'(' || openCh == L'[' || openCh == L'{') {
                ++j;
                emit(CodeToken::Macro, i, j);
                i = j;
                lineBegin = false;
                prevToken = CodeToken::Macro;
                resetContext();
                return true;
            }
        }

        const std::wstring_view word(code.data() + i, j - i);
        CodeToken kind = CodeToken::Plain;

        if (matchWordList(word, lang.controlKeywords, lang.controlKeywordCount, lang.ignoreCase)) {
            kind = CodeToken::ControlKeyword;
        } else if (matchWordList(word, lang.keywords, lang.keywordCount, lang.ignoreCase)) {
            kind = CodeToken::Keyword;
        } else if (matchWordList(word, lang.types, lang.typeCount, lang.ignoreCase)) {
            kind = CodeToken::Type;
        } else {
            const size_t after = skipHorizSpace(code, j);
            const wchar_t nextCh = after < code.size() ? code[after] : L'\0';
            const bool nextIsDoubleColon = (after + 1 < code.size() && code[after] == L':' && code[after + 1] == L':');

            if (lang.keyColonProperty && nextCh == L':' && !nextIsDoubleColon &&
                (!lang.cssRules || braceDepth > 0)) {
                kind = CodeToken::Property;
            } else if (lang.cFamilyHeuristics) {
                if (nextCh == L'(') {
                    kind = CodeToken::Function;
                } else if (afterDot) {
                    kind = CodeToken::Property;
                } else if (isAllCapsMacro(word)) {
                    kind = CodeToken::Macro;
                } else if (isPascalCase(word)) {
                    // Align::Start 左侧已是类型时，右侧 Start 视为枚举值(Plain)；demo::AppState 左侧为命名空间，右侧为类型
                    if (afterScope && scopeLeftToken == CodeToken::Type) {
                        kind = CodeToken::Plain;
                    } else {
                        kind = CodeToken::Type;
                    }
                }
            }
        }

        emit(kind, i, j);
        i = j;
        lineBegin = false;
        prevToken = kind;
        resetContext();
        return true;
    }

    void scanPunct() {
        const wchar_t c = code[i];
        if (c == L'{') ++braceDepth;
        else if (c == L'}' && braceDepth > 0) --braceDepth;

        if (matchesAt(code, i, L"::")) {
            emit(CodeToken::Punct, i, i + 2);
            i += 2;
            scopeLeftToken = prevToken;
            afterScope = true;
            afterDot = false;
        } else if (matchesAt(code, i, L"->")) {
            emit(CodeToken::Punct, i, i + 2);
            i += 2;
            afterDot = true;
            afterScope = false;
        } else if (c == L'.') {
            emit(CodeToken::Punct, i, i + 1);
            ++i;
            afterDot = true;
            afterScope = false;
        } else {
            // CSS 类选择器 .btn（在 { 外部）
            if (lang.cssRules && braceDepth == 0 && c == L'.' && i + 1 < code.size() && isIdentStart(code[i + 1])) {
                size_t j = i + 2;
                while (j < code.size() && (isIdentBody(code[j]) || code[j] == L'-')) ++j;
                emit(CodeToken::Type, i, j);
                i = j;
                prevToken = CodeToken::Type;
                resetContext();
                lineBegin = false;
                return;
            }
            emit(CodeToken::Punct, i, i + 1);
            ++i;
            resetContext();
        }
        prevToken = CodeToken::Punct;
        lineBegin = false;
    }

    ScannedLines run() {
        while (i < code.size()) {
            const wchar_t c = code[i];
            if (c == L'\n') {
                finishNewline();
                continue;
            }
            if (c == L' ' || c == L'\t' || c == L'\r') {
                emit(CodeToken::Plain, i, i + 1);
                ++i;
                continue;
            }
            if (tryScanComments()) continue;
            if (tryScanXml()) continue;
            if (tryScanMarkdown()) continue;
            if (tryScanPreprocessor()) continue;
            if (tryScanRawCppString()) continue;
            if (tryScanTripleQuote()) continue;
            if (tryScanStringOrChar()) continue;
            if (tryScanSpecialTokens()) continue;
            if (tryScanNumber()) continue;
            if (tryScanIdentifier()) continue;
            scanPunct();
        }
        // 代码常以换行结尾：去掉尾部空行，避免多画一行空行号
        while (lines.size() > 1 && lines.back().empty()) lines.pop_back();
        if (lineCleanEnd.size() > lines.size()) lineCleanEnd.resize(lines.size());
        if (lineEndOffsets.size() > lines.size()) lineEndOffsets.resize(lines.size());
        return std::move(lines);
    }
};

}  // namespace

namespace {

// 代码词法高亮 LRU 缓存：条数 + UTF-16 文本字节双上限，支持窗口空闲/切会话温裁剪
struct CodeScanCache {
    static constexpr size_t kMaxEntries = 64;
    static constexpr size_t kMaxBytes = 1024ull * 1024ull;

    struct Entry {
        std::wstring key;
        std::shared_ptr<const ScannedLines> lines;
        size_t bytes = 0;
    };

    std::list<Entry> lru;
    std::unordered_map<std::wstring, std::list<Entry>::iterator> index;
    size_t totalBytes = 0;

    void evictTo(size_t maxEntries, size_t maxBytes) {
        while (!lru.empty() && (lru.size() > maxEntries || totalBytes > maxBytes)) {
            const size_t b = lru.back().bytes;
            totalBytes = totalBytes > b ? (totalBytes - b) : 0u;
            index.erase(lru.back().key);
            lru.pop_back();
        }
    }
};

CodeScanCache& codeScanCache() {
    static CodeScanCache cache;
    static const bool hookRegistered = [] {
        el::detail::registerMemoryTrimHook([](bool aggressive) {
            codeScanCache().evictTo(aggressive ? 0u : 16u, aggressive ? 0u : 256ull * 1024ull);
        });
        return true;
    }();
    (void)hookRegistered;
    return cache;
}

}  // namespace

std::shared_ptr<const ScannedLines> scanCode(const std::wstring& code, const CodeLanguage& language) {
    CodeScanCache& cache = codeScanCache();

    std::wstring key = std::to_wstring(languageRegistryVersion());
    key += L'\x1f';
    key += language.name ? language.name : L"text";
    key += L'\x1f';
    key += code;
    auto it = cache.index.find(key);
    if (it != cache.index.end()) {
        cache.lru.splice(cache.lru.begin(), cache.lru, it->second);
        return it->second->lines;
    }

    auto scanned = std::make_shared<ScannedLines>(Scanner{ code, language }.run());
    const size_t entryBytes = key.size() * sizeof(wchar_t) * 2u;  // key + 扫描行片段近似文本开销
    // 超过单条预算的超长代码块直接返回而不长期驻留静态缓存
    if (entryBytes > CodeScanCache::kMaxBytes / 2u) {
        return scanned;
    }
    cache.evictTo(CodeScanCache::kMaxEntries - 1u,
                  CodeScanCache::kMaxBytes > entryBytes ? (CodeScanCache::kMaxBytes - entryBytes) : 0u);
    cache.totalBytes += entryBytes;
    cache.lru.push_front(CodeScanCache::Entry{ std::move(key), scanned, entryBytes });
    cache.index[cache.lru.front().key] = cache.lru.begin();
    return scanned;
}

IncrementalCodeScan scanCodeWithState(std::wstring_view code, const CodeLanguage& language) {
    const std::wstring owned(code);
    Scanner sc{ owned, language };
    auto lines = std::make_shared<ScannedLines>(sc.run());
    return IncrementalCodeScan{
        .lines = std::move(lines),
        .lineCleanEnd = std::move(sc.lineCleanEnd),
        .lineEndOffsets = std::move(sc.lineEndOffsets),
    };
}

IncrementalCodeScan scanCodeIncremental(const std::wstring& prevCode,
                                        const IncrementalCodeScan& prevScan,
                                        std::wstring_view newCode,
                                        const CodeLanguage& language,
                                        size_t* reusedLinesOut) {
    if (reusedLinesOut) *reusedLinesOut = 0;
    if (!prevScan.lines || prevScan.lines->size() < 2 || prevScan.lineCleanEnd.empty() ||
        prevScan.lineEndOffsets.size() < prevScan.lineCleanEnd.size() || prevCode.empty() ||
        newCode.size() <= prevCode.size() || newCode.compare(0, prevCode.size(), prevCode) != 0) {
        return scanCodeWithState(newCode, language);
    }

    // 倒序 O(1) 查找最后一个明确处于顶层干净词法态且严格位于前次末行之前的完整行
    const size_t maxFreeze = std::min(prevScan.lines->size() - 1, prevScan.lineCleanEnd.size());
    size_t safeLineCount = 0;
    size_t safeResumeOffset = 0;
    for (size_t idx = maxFreeze; idx > 0; --idx) {
        const size_t lineIdx = idx - 1;
        if (prevScan.lineCleanEnd[lineIdx] != 0u && prevScan.lineEndOffsets[lineIdx] <= prevCode.size()) {
            safeLineCount = idx;
            safeResumeOffset = prevScan.lineEndOffsets[lineIdx];
            break;
        }
    }

    if (safeLineCount == 0 || safeResumeOffset == 0) {
        return scanCodeWithState(newCode, language);
    }

    const std::wstring tailCode(newCode.substr(safeResumeOffset));
    Scanner sc{ tailCode, language };
    ScannedLines tailLines = sc.run();

    auto merged = std::make_shared<ScannedLines>();
    merged->reserve(safeLineCount + tailLines.size());
    for (size_t i = 0; i < safeLineCount; ++i) {
        merged->push_back((*prevScan.lines)[i]);
    }
    for (auto& ln : tailLines) {
        merged->push_back(std::move(ln));
    }
    while (merged->size() > 1 && merged->back().empty()) merged->pop_back();

    std::vector<uint8_t> mergedClean;
    std::vector<size_t> mergedOffsets;
    mergedClean.reserve(safeLineCount + sc.lineCleanEnd.size());
    mergedOffsets.reserve(safeLineCount + sc.lineEndOffsets.size());
    for (size_t i = 0; i < safeLineCount; ++i) {
        mergedClean.push_back(prevScan.lineCleanEnd[i]);
        mergedOffsets.push_back(prevScan.lineEndOffsets[i]);
    }
    for (size_t i = 0; i < sc.lineCleanEnd.size(); ++i) {
        mergedClean.push_back(sc.lineCleanEnd[i]);
        mergedOffsets.push_back(safeResumeOffset + sc.lineEndOffsets[i]);
    }
    if (mergedClean.size() > merged->size()) mergedClean.resize(merged->size());
    if (mergedOffsets.size() > merged->size()) mergedOffsets.resize(merged->size());

    if (reusedLinesOut) *reusedLinesOut = safeLineCount;
    return IncrementalCodeScan{
        .lines = std::move(merged),
        .lineCleanEnd = std::move(mergedClean),
        .lineEndOffsets = std::move(mergedOffsets),
    };
}

}  // namespace el::ui::detail
