// 流式增量语法高亮引擎（对标 CodeMirror 6 StreamLanguage + StringStream + 64 行词法状态检查点）。
#include "el/editor/language.h"
#include "el/editor/decoration.h"
#include "editor_internal.h"

#include <algorithm>
#include <cctype>

namespace el::editor {

// ---------------- StringStream ----------------

char StringStream::next() {
    if (pos_ >= line_.size()) return '\0';
    return line_[pos_++];
}

bool StringStream::eat(char ch) {
    if (pos_ < line_.size() && line_[pos_] == ch) {
        ++pos_;
        return true;
    }
    return false;
}

bool StringStream::eatWhile(const std::function<bool(char)>& pred) {
    const size_t startPos = pos_;
    while (pos_ < line_.size() && pred(line_[pos_])) ++pos_;
    return pos_ > startPos;
}

bool StringStream::eatSpace() {
    const size_t startPos = pos_;
    while (pos_ < line_.size() && (line_[pos_] == ' ' || line_[pos_] == '\t')) ++pos_;
    return pos_ > startPos;
}

bool StringStream::skipTo(char ch) {
    const size_t found = line_.find(ch, pos_);
    if (found == std::string_view::npos) return false;
    pos_ = found;
    return true;
}

bool StringStream::match(std::string_view prefix, bool consume, bool caseInsensitive) {
    if (prefix.empty() || pos_ + prefix.size() > line_.size()) return false;
    const std::string_view sub = line_.substr(pos_, prefix.size());
    const bool ok = caseInsensitive ? detail::asciiEqualsIgnoreCase(sub, prefix) : (sub == prefix);
    if (ok && consume) pos_ += prefix.size();
    return ok;
}

bool isTokenMaskedAt(const std::vector<TokenSpan>& spans, size_t relPos, std::string_view lineText) {
    const uint32_t rel = static_cast<uint32_t>(relPos);
    auto it = std::upper_bound(spans.begin(), spans.end(), rel,
                               [](uint32_t pos, const TokenSpan& sp) { return pos < sp.from; });
    if (it == spans.begin()) return false;
    --it;
    if (rel < it->from || rel >= it->to) return false;
    if (it->kind == TokenKind::Comment || it->kind == TokenKind::String || it->kind == TokenKind::Escape) {
        return true;
    }
    if (it->kind == TokenKind::Property && it->from < lineText.size()) {
        const char q = lineText[it->from];
        return q == '"' || q == '\'';
    }
    return false;
}

// ---------------- 默认规则表词法扫描器 ----------------

namespace {

bool isAsciiAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool isAsciiDigit(char c) { return c >= '0' && c <= '9'; }
bool isHexDigit(char c) {
    return isAsciiDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
bool isIdentStart(char c) {
    return isAsciiAlpha(c) || c == '_' || static_cast<unsigned char>(c) >= 0x80u;
}
bool isIdentBody(char c) { return isIdentStart(c) || isAsciiDigit(c); }

bool isPascalCase(std::string_view w) {
    if (w.size() < 2 || w[0] < 'A' || w[0] > 'Z') return false;
    for (size_t i = 1; i < w.size(); ++i) {
        if (w[i] >= 'a' && w[i] <= 'z') return true;
    }
    return false;
}

bool isAllCapsMacro(std::string_view w) {
    if (w.size() < 2) return false;
    bool hasUpper = false;
    for (char c : w) {
        if (c >= 'A' && c <= 'Z') hasUpper = true;
        else if (!isAsciiDigit(c) && c != '_') return false;
    }
    return hasUpper;
}

bool matchWordInList(std::string_view word, const std::vector<std::string>& list, bool ignoreCase) {
    for (const auto& kw : list) {
        if (ignoreCase ? detail::asciiEqualsIgnoreCase(word, kw) : (word == kw)) return true;
    }
    return false;
}

uint32_t packRawDelim(std::string_view delim) {
    const uint32_t len = static_cast<uint32_t>(std::min<size_t>(delim.size(), 16));
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<unsigned char>(delim[i]);
        h *= 16777619u;
    }
    return (len << 24) | (h & 0x00FFFFFFu);
}

bool isValidCppRawDelim(std::string_view delim) {
    if (delim.size() > 16) return false;
    for (unsigned char c : delim) {
        if (c <= 0x20u || c >= 0x7Fu || c == '"' || c == '(' || c == ')' || c == '\\') return false;
    }
    return true;
}

void scanDefaultLine(const LanguageDef& lang, std::string_view line, LineLexerState& state,
                     std::vector<TokenSpan>& out) {
    out.clear();
    if (line.empty()) {
        if (state.mode == 0 && state.subMode == 1) state.subMode = 0;
        return;
    }

    auto push = [&](size_t from, size_t to, TokenKind kind, uint8_t style = 0) {
        if (from >= to) return;
        if (!out.empty() && out.back().kind == kind && out.back().style == style &&
            out.back().to == static_cast<uint32_t>(from)) {
            out.back().to = static_cast<uint32_t>(to);
        } else {
            out.push_back(TokenSpan{ static_cast<uint32_t>(from), static_cast<uint32_t>(to), kind, style });
        }
    };

    const size_t n = line.size();
    size_t i = 0;
    bool lineBegin = true;
    bool afterDot = false;
    bool afterScope = false;

    if (lang.markdownRules) {
        size_t ws = 0;
        while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;
        if (ws + 3 <= n && ((line[ws] == '`' && line[ws + 1] == '`' && line[ws + 2] == '`') ||
                            (line[ws] == '~' && line[ws + 1] == '~' && line[ws + 2] == '~'))) {
            push(0, n, TokenKind::Preproc);
            state.mode = (state.mode == 7) ? 0 : 7;
            return;
        }
        if (state.mode == 7) {
            push(0, n, TokenKind::String);
            return;
        }
        if (ws < n && line[ws] == '#') {
            push(0, n, TokenKind::Heading, kStyleBold);
            return;
        }
        if (ws < n && line[ws] == '>') {
            push(0, n, TokenKind::Comment, kStyleItalic);
            return;
        }
        while (i < n) {
            if (line[i] == '`') {
                const size_t start = i++;
                while (i < n && line[i] != '`') ++i;
                if (i < n) ++i;
                push(start, i, TokenKind::String);
            } else if (i + 1 < n && line[i] == '*' && line[i + 1] == '*') {
                const size_t start = i;
                i += 2;
                const size_t end = line.find("**", i);
                if (end != std::string_view::npos) {
                    i = end + 2;
                    push(start, i, TokenKind::Keyword, kStyleBold);
                } else {
                    push(start, i, TokenKind::Plain);
                }
            } else if (line[i] == '[') {
                const size_t start = i;
                const size_t closeB = line.find("](", i + 1);
                if (closeB != std::string_view::npos) {
                    const size_t closeP = line.find(')', closeB + 2);
                    if (closeP != std::string_view::npos) {
                        push(start, closeB + 1, TokenKind::Link);
                        push(closeB + 1, closeP + 1, TokenKind::String);
                        i = closeP + 1;
                        continue;
                    }
                }
                push(i, i + 1, TokenKind::Plain);
                ++i;
            } else {
                const size_t start = i++;
                while (i < n && line[i] != '`' && line[i] != '*' && line[i] != '[') ++i;
                push(start, i, TokenKind::Plain);
            }
        }
        return;
    }

    auto matchesAt = [&](size_t pos, std::string_view tok) -> bool {
        return !tok.empty() && pos + tok.size() <= n && line.substr(pos, tok.size()) == tok;
    };

    bool inPreprocLine = (state.mode == 0 && state.subMode == 1);

    while (i < n) {
        if (state.mode == 1) {
            const size_t start = i;
            while (i < n) {
                if (lang.nestedBlockComments && matchesAt(i, lang.blockCommentOpen)) {
                    ++state.depth;
                    i += lang.blockCommentOpen.size();
                    continue;
                }
                if (matchesAt(i, lang.blockCommentClose)) {
                    i += lang.blockCommentClose.size();
                    if (state.depth > 1) {
                        --state.depth;
                    } else {
                        state.mode = 0;
                        state.depth = 0;
                        break;
                    }
                    continue;
                }
                ++i;
            }
            push(start, i, TokenKind::Comment, kStyleItalic);
            lineBegin = false;
            continue;
        }

        if (state.mode == 2 || state.mode == 3 || state.mode == 4) {
            const size_t start = i;
            const char quote = (state.mode == 2) ? '"' : (state.mode == 3 ? '\'' : '`');
            const bool triple = (state.subMode == 3);
            while (i < n) {
                if (line[i] == '\\' && i + 1 < n) {
                    i += 2;
                    continue;
                }
                if (triple) {
                    if (i + 2 < n && line[i] == quote && line[i + 1] == quote && line[i + 2] == quote) {
                        i += 3;
                        state.mode = 0;
                        state.subMode = 0;
                        break;
                    }
                } else if (line[i] == quote) {
                    ++i;
                    state.mode = 0;
                    state.subMode = 0;
                    break;
                }
                ++i;
            }
            push(start, i, TokenKind::String);
            lineBegin = false;
            continue;
        }

        if (state.mode == 5) {
            const size_t start = i;
            const size_t delimLen = static_cast<size_t>((state.delimHash >> 24) & 0xFFu);
            bool closed = false;
            size_t searchFrom = i;
            while (searchFrom < n) {
                const size_t rp = line.find(')', searchFrom);
                if (rp == std::string_view::npos || rp + 1 + delimLen >= n) break;
                const std::string_view candDelim = line.substr(rp + 1, delimLen);
                if (line[rp + 1 + delimLen] == '"' && isValidCppRawDelim(candDelim) &&
                    packRawDelim(candDelim) == state.delimHash) {
                    i = rp + 2 + delimLen;
                    state.mode = 0;
                    state.delimHash = 0;
                    closed = true;
                    break;
                }
                searchFrom = rp + 1;
            }
            if (!closed) i = n;
            push(start, i, TokenKind::String);
            lineBegin = false;
            continue;
        }

        if (line[i] == ' ' || line[i] == '\t') {
            const size_t start = i;
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            push(start, i, TokenKind::Plain);
            continue;
        }

        if (!lang.blockCommentOpen.empty() && matchesAt(i, lang.blockCommentOpen)) {
            const size_t start = i;
            i += lang.blockCommentOpen.size();
            state.mode = 1;
            state.depth = 1;
            while (i < n) {
                if (lang.nestedBlockComments && matchesAt(i, lang.blockCommentOpen)) {
                    ++state.depth;
                    i += lang.blockCommentOpen.size();
                    continue;
                }
                if (matchesAt(i, lang.blockCommentClose)) {
                    i += lang.blockCommentClose.size();
                    if (state.depth > 1) {
                        --state.depth;
                    } else {
                        state.mode = 0;
                        state.depth = 0;
                        break;
                    }
                    continue;
                }
                ++i;
            }
            push(start, i, TokenKind::Comment, kStyleItalic);
            lineBegin = false;
            continue;
        }

        if (!lang.lineComment.empty() && matchesAt(i, lang.lineComment)) {
            push(i, n, TokenKind::Comment, kStyleItalic);
            i = n;
            break;
        }

        if (lang.preprocessor && lineBegin && line[i] == '#') {
            inPreprocLine = true;
            const size_t start = i++;
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            while (i < n && isIdentBody(line[i])) ++i;
            push(start, i, TokenKind::Preproc);
            lineBegin = false;
            continue;
        }

        if (inPreprocLine && line[i] == '<') {
            const size_t close = line.find('>', i + 1);
            if (close != std::string_view::npos) {
                push(i, close + 1, TokenKind::String);
                i = close + 1;
                continue;
            }
        }

        if (lang.xmlTags) {
            if (line[i] == '<') {
                state.mode = 6;
                const size_t start = i++;
                if (i < n && (line[i] == '/' || line[i] == '!' || line[i] == '?')) ++i;
                while (i < n && (isIdentBody(line[i]) || line[i] == '-' || line[i] == ':')) ++i;
                push(start, i, TokenKind::Tag);
                lineBegin = false;
                continue;
            }
            if (state.mode == 6) {
                if (line[i] == '>' || (line[i] == '/' && i + 1 < n && line[i + 1] == '>')) {
                    const size_t start = i;
                    i += (line[i] == '/') ? 2 : 1;
                    push(start, i, TokenKind::Tag);
                    state.mode = 0;
                    continue;
                }
                if (isIdentStart(line[i])) {
                    const size_t start = i++;
                    while (i < n && (isIdentBody(line[i]) || line[i] == '-' || line[i] == ':')) ++i;
                    push(start, i, TokenKind::Attribute);
                    continue;
                }
            }
        }

        if (lang.atDirective && line[i] == '@' && i + 1 < n && isIdentStart(line[i + 1])) {
            const size_t start = i++;
            while (i < n && (isIdentBody(line[i]) || line[i] == '-')) ++i;
            push(start, i, TokenKind::Preproc);
            lineBegin = false;
            continue;
        }

        if (lang.shellVars && line[i] == '$') {
            const size_t start = i++;
            if (i < n && line[i] == '{') {
                ++i;
                while (i < n && line[i] != '}') ++i;
                if (i < n) ++i;
                push(start, i, TokenKind::Variable);
                lineBegin = false;
                continue;
            }
            if (i < n && (isIdentStart(line[i]) || isAsciiDigit(line[i]) || line[i] == '?' || line[i] == '@')) {
                ++i;
                while (i < n && isIdentBody(line[i])) ++i;
                push(start, i, TokenKind::Variable);
                lineBegin = false;
                continue;
            }
        }

        if (lang.cssRules && line[i] == '#' && i + 1 < n && isHexDigit(line[i + 1])) {
            const size_t start = i++;
            while (i < n && isHexDigit(line[i])) ++i;
            push(start, i, TokenKind::Number);
            lineBegin = false;
            continue;
        }

        // C++ 原始字符串 [L|u|U|u8]R"delim(...)delim"（按标准校验定界符字符集合）
        if (lang.rawCppString) {
            size_t rPos = std::string_view::npos;
            if (line[i] == 'R' && i + 1 < n && line[i + 1] == '"') {
                rPos = i;
            } else if ((line[i] == 'L' || line[i] == 'u' || line[i] == 'U') &&
                       i + 2 < n && line[i + 1] == 'R' && line[i + 2] == '"') {
                rPos = i + 1;
            } else if (line[i] == 'u' && i + 3 < n && line[i + 1] == '8' &&
                       line[i + 2] == 'R' && line[i + 3] == '"') {
                rPos = i + 2;
            }
            if (rPos != std::string_view::npos) {
                const size_t openP = line.find('(', rPos + 2);
                if (openP != std::string_view::npos && openP - (rPos + 2) <= 16) {
                    const std::string_view delim = line.substr(rPos + 2, openP - (rPos + 2));
                    if (isValidCppRawDelim(delim)) {
                        const std::string endSeq = ")" + std::string(delim) + "\"";
                        const size_t start = i;
                        const size_t closeP = line.find(endSeq, openP + 1);
                        if (closeP != std::string_view::npos) {
                            i = closeP + endSeq.size();
                        } else {
                            i = n;
                            state.mode = 5;
                            state.delimHash = packRawDelim(delim);
                        }
                        push(start, i, TokenKind::String);
                        lineBegin = false;
                        continue;
                    }
                }
            }
        }

        if (lang.stringPrefix && isAsciiAlpha(line[i])) {
            size_t pLen = 0;
            if (i + 2 < n && line[i] == 'u' && line[i + 1] == '8' && line[i + 2] == '"') {
                pLen = 2;
            } else if (i + 1 < n && (line[i + 1] == '"' || (lang.singleQuoteString && line[i + 1] == '\'') ||
                                     (lang.charLiteral && line[i + 1] == '\'')) &&
                       (line[i] == 'L' || line[i] == 'u' || line[i] == 'U' || line[i] == 'f' ||
                        line[i] == 'r' || line[i] == 'b' || line[i] == 'F' || line[i] == 'R' ||
                        line[i] == 'B')) {
                pLen = 1;
            }
            if (pLen > 0) {
                push(i, i + pLen, TokenKind::String);
                i += pLen;
                lineBegin = false;
                continue;
            }
        }

        const bool isDQuote = (line[i] == '"');
        const bool isSQuote = (line[i] == '\'') && (lang.singleQuoteString || lang.charLiteral);
        const bool isBQuote = (line[i] == '`') && lang.backtickString;
        if (isDQuote || isSQuote || isBQuote) {
            const char q = line[i];
            const size_t start = i;
            if (lang.tripleQuoteString && (isDQuote || isSQuote) && i + 2 < n &&
                line[i + 1] == q && line[i + 2] == q) {
                i += 3;
                bool closed = false;
                while (i < n) {
                    if (line[i] == '\\' && i + 1 < n) {
                        i += 2;
                        continue;
                    }
                    if (i + 2 < n && line[i] == q && line[i + 1] == q && line[i + 2] == q) {
                        i += 3;
                        closed = true;
                        break;
                    }
                    ++i;
                }
                if (!closed) {
                    state.mode = isDQuote ? 2 : 3;
                    state.subMode = 3;
                }
                push(start, i, TokenKind::String);
                lineBegin = false;
                continue;
            }

            ++i;
            bool closed = false;
            while (i < n) {
                if (line[i] == '\\' && i + 1 < n) {
                    i += 2;
                    continue;
                }
                if (line[i] == q) {
                    ++i;
                    closed = true;
                    break;
                }
                ++i;
            }
            if (!closed && isBQuote) {
                state.mode = 4;
                state.subMode = 0;
            }
            TokenKind tok = TokenKind::String;
            if (lang.keyColonProperty && isDQuote && closed) {
                size_t k = i;
                while (k < n && (line[k] == ' ' || line[k] == '\t')) ++k;
                if (k < n && line[k] == ':') tok = TokenKind::Property;
            }
            push(start, i, tok);
            lineBegin = false;
            afterDot = false;
            afterScope = false;
            continue;
        }

        if (isAsciiDigit(line[i]) || (line[i] == '.' && i + 1 < n && isAsciiDigit(line[i + 1]))) {
            const size_t start = i;
            if (line[i] == '0' && i + 1 < n && (line[i + 1] == 'x' || line[i + 1] == 'X')) {
                i += 2;
                while (i < n && (isHexDigit(line[i]) || line[i] == '_' || line[i] == '\'')) ++i;
            } else if (line[i] == '0' && i + 1 < n && (line[i + 1] == 'b' || line[i + 1] == 'B')) {
                i += 2;
                while (i < n && (line[i] == '0' || line[i] == '1' || line[i] == '_' || line[i] == '\'')) ++i;
            } else {
                while (i < n && (isAsciiDigit(line[i]) || line[i] == '_' || line[i] == '\'')) ++i;
                if (i < n && line[i] == '.' && (i + 1 == n || line[i + 1] != '.')) {
                    ++i;
                    while (i < n && (isAsciiDigit(line[i]) || line[i] == '_' || line[i] == '\'')) ++i;
                }
                if (i < n && (line[i] == 'e' || line[i] == 'E')) {
                    ++i;
                    if (i < n && (line[i] == '+' || line[i] == '-')) ++i;
                    while (i < n && isAsciiDigit(line[i])) ++i;
                }
            }
            while (i < n && (isAsciiAlpha(line[i]) || (lang.cssRules && line[i] == '%'))) ++i;
            push(start, i, TokenKind::Number);
            lineBegin = false;
            afterDot = false;
            afterScope = false;
            continue;
        }

        if (isIdentStart(line[i])) {
            const size_t start = i++;
            while (i < n && (isIdentBody(line[i]) || (lang.cssRules && line[i] == '-'))) ++i;
            const std::string_view word = line.substr(start, i - start);
            TokenKind kind = TokenKind::Plain;

            if (matchWordInList(word, lang.controlKeywords, lang.ignoreCase)) {
                kind = TokenKind::ControlKeyword;
            } else if (matchWordInList(word, lang.keywords, lang.ignoreCase)) {
                kind = TokenKind::Keyword;
            } else if (matchWordInList(word, lang.types, lang.ignoreCase)) {
                kind = TokenKind::Type;
            } else if (matchWordInList(word, lang.constants, lang.ignoreCase)) {
                kind = TokenKind::Constant;
            } else if (matchWordInList(word, lang.builtins, lang.ignoreCase)) {
                kind = TokenKind::Builtin;
            } else if (lang.keyColonProperty) {
                size_t k = i;
                while (k < n && (line[k] == ' ' || line[k] == '\t')) ++k;
                if (k < n && line[k] == ':') kind = TokenKind::Property;
            }

            if (kind == TokenKind::Plain && lang.cFamilyHeuristics) {
                size_t k = i;
                while (k < n && (line[k] == ' ' || line[k] == '\t')) ++k;
                if (k < n && line[k] == '(') {
                    kind = TokenKind::Function;
                } else if (afterDot) {
                    kind = TokenKind::Property;
                } else if (isAllCapsMacro(word)) {
                    kind = TokenKind::Macro;
                } else if (isPascalCase(word) || afterScope) {
                    kind = isPascalCase(word) ? TokenKind::Type : TokenKind::Plain;
                }
            }

            push(start, i, kind);
            lineBegin = false;
            afterDot = false;
            afterScope = false;
            continue;
        }

        const char ch = line[i];
        if (ch == '.' || (ch == '-' && i + 1 < n && line[i + 1] == '>')) {
            const size_t len = (ch == '-') ? 2 : 1;
            push(i, i + len, TokenKind::Punct);
            i += len;
            afterDot = true;
            afterScope = false;
            lineBegin = false;
            continue;
        }
        if (ch == ':' && i + 1 < n && line[i + 1] == ':') {
            push(i, i + 2, TokenKind::Punct);
            i += 2;
            afterScope = true;
            afterDot = false;
            lineBegin = false;
            continue;
        }
        const bool isOp = (ch == '+' || ch == '-' || ch == '*' || ch == '/' || ch == '%' || ch == '=' ||
                           ch == '!' || ch == '<' || ch == '>' || ch == '&' || ch == '|' || ch == '^' ||
                           ch == '~' || ch == '?');
        push(i, i + 1, isOp ? TokenKind::Operator : TokenKind::Punct);
        ++i;
        afterDot = false;
        afterScope = false;
        lineBegin = false;
    }

    if (state.mode == 0) {
        size_t tail = n;
        while (tail > 0 && (line[tail - 1] == ' ' || line[tail - 1] == '\t')) --tail;
        state.subMode = (inPreprocLine && tail > 0 && line[tail - 1] == '\\') ? 1 : 0;
    }
}

}  // namespace

// ---------------- SyntaxHighlighter（64 行检查点 + 增量收敛） ----------------

SyntaxHighlighter::SyntaxHighlighter(std::string_view languageName)
    : lang_(FindLanguage(languageName)) {
    checkpoints_.push_back(LineLexerState{});
    validCheckpointCount_ = 1;
}

void SyntaxHighlighter::setLanguage(std::string_view languageName) {
    auto next = FindLanguage(languageName);
    if (next.get() == lang_.get()) return;
    lang_ = std::move(next);
    checkpoints_.assign(1, LineLexerState{});
    validCheckpointCount_ = 1;
    dirtyCheckpointStart_ = SIZE_MAX;
    dirtyCheckpointUntil_ = 0;
    lineCache_.clear();
    bracketCheckpoints_.clear();
    lastBracketLine_ = 0;
    lastBracketStack_.clear();
    streamNextLine_ = 0;
}

void SyntaxHighlighter::reset(const Text& doc) {
    checkpoints_.assign(1, LineLexerState{});
    validCheckpointCount_ = 1;
    cachedLineCount_ = doc.lines();
    dirtyCheckpointStart_ = SIZE_MAX;
    dirtyCheckpointUntil_ = 0;
    lineCache_.clear();
    bracketCheckpoints_.clear();
    lastBracketLine_ = 0;
    lastBracketStack_.clear();
    streamNextLine_ = 0;
}

void SyntaxHighlighter::applyChanges(const Text& newDoc, const ChangeDesc& changes) {
    if (changes.empty()) return;

    size_t earliestByte = newDoc.length();
    size_t latestByte = 0;
    changes.iterChangedRanges(
        [&](size_t fromA, size_t /*toA*/, size_t fromB, size_t toB) {
            earliestByte = std::min(earliestByte, std::min(fromA, fromB));
            latestByte = std::max(latestByte, toB);
        },
        false);
    const size_t dirtyLine = newDoc.lineAt(std::min(earliestByte, newDoc.length())).number;
    const size_t dirtyEndLine = newDoc.lineAt(std::min(latestByte, newDoc.length())).number;
    const size_t keepCp = ((dirtyLine - 1) / kCheckpointStride) + 1;

    if (newDoc.lines() == cachedLineCount_ && keepCp < validCheckpointCount_) {
        dirtyCheckpointStart_ = std::min(dirtyCheckpointStart_, keepCp);
        const size_t endCp = ((dirtyEndLine - 1) / kCheckpointStride) + 1;
        dirtyCheckpointUntil_ = std::max(dirtyCheckpointUntil_, std::min(endCp, validCheckpointCount_ - 1));
    } else {
        if (keepCp < validCheckpointCount_) {
            validCheckpointCount_ = keepCp;
            checkpoints_.resize(validCheckpointCount_);
        }
        if (dirtyCheckpointStart_ >= validCheckpointCount_) {
            dirtyCheckpointStart_ = SIZE_MAX;
            dirtyCheckpointUntil_ = 0;
        }
    }
    cachedLineCount_ = newDoc.lines();

    for (auto it = lineCache_.begin(); it != lineCache_.end();) {
        if (it->first >= dirtyLine) it = lineCache_.erase(it);
        else ++it;
    }

    if (keepCp < bracketCheckpoints_.size()) {
        bracketCheckpoints_.resize(keepCp);
    }
    if (lastBracketLine_ >= dirtyLine) {
        lastBracketLine_ = 0;
        lastBracketStack_.clear();
    }
    if (streamNextLine_ >= dirtyLine) {
        streamNextLine_ = 0;
    }
}

void SyntaxHighlighter::tokenizeLine(std::string_view text, LineLexerState& state,
                                     std::vector<TokenSpan>& outSpans) {
    ++totalLinesScanned_;
    if (!lang_->embeddedRules.empty()) {
        detail::tokenizeLineWithEmbedded(*lang_, text, state, outSpans);
        return;
    }
    detail::tokenizeSingleLanguageLine(*lang_, text, state, outSpans);
}

void SyntaxHighlighter::ensureCheckpointsUpTo(const Text& doc, size_t targetCheckpointIdx) {
    const size_t totalLines = doc.lines();
    const size_t maxCp = (totalLines - 1) / kCheckpointStride;
    targetCheckpointIdx = std::min(targetCheckpointIdx, maxCp);

    if (checkpoints_.empty()) {
        checkpoints_.push_back(LineLexerState{});
        validCheckpointCount_ = 1;
    }

    if (dirtyCheckpointStart_ != SIZE_MAX && dirtyCheckpointStart_ <= targetCheckpointIdx) {
        const size_t limitCp = std::min(targetCheckpointIdx, validCheckpointCount_ - 1);
        std::vector<TokenSpan> scratch;
        size_t cp = dirtyCheckpointStart_;
        while (cp <= limitCp) {
            const size_t segStart = (cp - 1) * kCheckpointStride + 1;
            const size_t segEnd = cp * kCheckpointStride;
            LineLexerState st = checkpoints_[cp - 1];
            doc.forEachLine(segStart, segEnd, [&](const LineInfo& li) {
                tokenizeLine(li.text, st, scratch);
                return true;
            });
            const bool converged = (cp >= dirtyCheckpointUntil_) && (st == checkpoints_[cp]);
            checkpoints_[cp] = st;
            ++cp;
            if (converged) {
                dirtyCheckpointStart_ = SIZE_MAX;
                dirtyCheckpointUntil_ = 0;
                break;
            }
        }
        if (dirtyCheckpointStart_ != SIZE_MAX) {
            if (cp < validCheckpointCount_) {
                dirtyCheckpointStart_ = cp;
            } else {
                dirtyCheckpointStart_ = SIZE_MAX;
                dirtyCheckpointUntil_ = 0;
            }
        }
    }

    if (targetCheckpointIdx < validCheckpointCount_) return;
    checkpoints_.resize(targetCheckpointIdx + 1);

    const size_t startLine = (validCheckpointCount_ - 1) * kCheckpointStride + 1;
    const size_t endLine = targetCheckpointIdx * kCheckpointStride;
    LineLexerState st = checkpoints_[validCheckpointCount_ - 1];
    std::vector<TokenSpan> scratch;

    doc.forEachLine(startLine, endLine, [&](const LineInfo& li) {
        tokenizeLine(li.text, st, scratch);
        if ((li.number % kCheckpointStride) == 0) {
            const size_t nextCp = li.number / kCheckpointStride;
            if (nextCp < checkpoints_.size()) {
                checkpoints_[nextCp] = st;
            }
        }
        return true;
    });
    validCheckpointCount_ = targetCheckpointIdx + 1;
}

void SyntaxHighlighter::evictLineCacheIfNeeded(size_t protectLine) {
    constexpr size_t kMaxCachedLines = 1024;
    if (lineCache_.size() < kMaxCachedLines) return;
    std::vector<std::pair<uint64_t, size_t>> ages;
    ages.reserve(lineCache_.size());
    for (const auto& kv : lineCache_) {
        if (kv.first == protectLine) continue;
        ages.emplace_back(kv.second.lastUsedTick, kv.first);
    }
    const size_t drop = ages.size() / 2;
    std::nth_element(ages.begin(), ages.begin() + static_cast<ptrdiff_t>(drop), ages.end());
    for (size_t i = 0; i < drop; ++i) {
        lineCache_.erase(ages[i].second);
    }
}

LineLexerState SyntaxHighlighter::stateBeforeLine(const Text& doc, size_t oneBasedLine) {
    const size_t clamped = std::clamp<size_t>(oneBasedLine, 1, doc.lines());
    const size_t cpIdx = (clamped - 1) / kCheckpointStride;
    ensureCheckpointsUpTo(doc, cpIdx);

    const size_t cpStartLine = cpIdx * kCheckpointStride + 1;
    if (clamped == cpStartLine) return checkpoints_[cpIdx];

    const auto prevIt = lineCache_.find(clamped - 1);
    if (prevIt != lineCache_.end()) {
        const LineInfo prevLi = doc.line(clamped - 1);
        if (prevIt->second.lineHash == detail::fnv1a64(prevLi.text)) {
            prevIt->second.lastUsedTick = ++cacheTick_;
            return prevIt->second.endState;
        }
    }

    LineLexerState st = checkpoints_[cpIdx];
    doc.forEachLine(cpStartLine, clamped - 1, [&](const LineInfo& li) {
        const uint64_t h = detail::fnv1a64(li.text);
        auto it = lineCache_.find(li.number);
        if (it != lineCache_.end() && it->second.lineHash == h && it->second.startState == st) {
            it->second.lastUsedTick = ++cacheTick_;
            st = it->second.endState;
            return true;
        }
        evictLineCacheIfNeeded(li.number);
        CachedLine entry;
        entry.lineNumber = li.number;
        entry.lineHash = h;
        entry.lastUsedTick = ++cacheTick_;
        entry.startState = st;
        tokenizeLine(li.text, st, entry.spans);
        entry.endState = st;
        lineCache_.insert_or_assign(li.number, std::move(entry));
        return true;
    });
    return st;
}

const SyntaxHighlighter::CachedLine& SyntaxHighlighter::ensureCachedLine(const Text& doc, size_t oneBasedLine) {
    const size_t clamped = std::clamp<size_t>(oneBasedLine, 1, doc.lines());
    const LineInfo li = doc.line(clamped);
    const uint64_t hash = detail::fnv1a64(li.text);
    const LineLexerState startState = stateBeforeLine(doc, clamped);

    auto it = lineCache_.find(clamped);
    if (it != lineCache_.end() && it->second.lineHash == hash && it->second.startState == startState) {
        it->second.lastUsedTick = ++cacheTick_;
        return it->second;
    }

    evictLineCacheIfNeeded(clamped);

    CachedLine entry;
    entry.lineNumber = clamped;
    entry.lineHash = hash;
    entry.lastUsedTick = ++cacheTick_;
    entry.startState = startState;
    LineLexerState endState = startState;
    tokenizeLine(li.text, endState, entry.spans);
    entry.endState = endState;

    auto [insIt, _] = lineCache_.insert_or_assign(clamped, std::move(entry));
    return insIt->second;
}

void SyntaxHighlighter::tokensForLine(const Text& doc, size_t oneBasedLine, std::vector<TokenSpan>& out) {
    const CachedLine& entry = ensureCachedLine(doc, oneBasedLine);
    out.assign(entry.spans.begin(), entry.spans.end());
}

std::vector<TokenSpan> SyntaxHighlighter::tokensForLine(const Text& doc, size_t oneBasedLine) {
    std::vector<TokenSpan> out;
    tokensForLine(doc, oneBasedLine, out);
    return out;
}

void SyntaxHighlighter::tokenizeLineTransient(const Text& doc, size_t oneBasedLine, std::vector<TokenSpan>& out) {
    const size_t clamped = std::clamp<size_t>(oneBasedLine, 1, doc.lines());
    const LineInfo li = doc.line(clamped);
    if (streamNextLine_ != clamped) {
        streamState_ = stateBeforeLine(doc, clamped);
    }
    tokenizeLine(li.text, streamState_, out);
    streamNextLine_ = clamped + 1;
}

void SyntaxHighlighter::scanLines(
    const Text& doc, size_t fromLine, size_t toLine,
    const std::function<bool(const LineInfo& li, const std::vector<TokenSpan>& spans)>& visitor) {
    if (doc.isEmpty() || fromLine > toLine) return;
    const size_t total = doc.lines();
    const size_t sLine = std::clamp<size_t>(fromLine, 1, total);
    const size_t eLine = std::clamp<size_t>(toLine, sLine, total);

    LineLexerState st = (streamNextLine_ == sLine) ? streamState_ : stateBeforeLine(doc, sLine);
    std::vector<TokenSpan> scratch;
    scratch.reserve(32);
    doc.forEachLine(sLine, eLine, [&](const LineInfo& li) {
        tokenizeLine(li.text, st, scratch);
        streamState_ = st;
        streamNextLine_ = li.number + 1;
        return visitor(li, scratch);
    });
}

uint64_t SyntaxHighlighter::tokenSummaryHashForLine(const Text& doc, size_t oneBasedLine) {
    const CachedLine& entry = ensureCachedLine(doc, oneBasedLine);
    uint64_t h = 14695981039346656037ull ^ static_cast<uint64_t>(entry.spans.size());
    for (const auto& sp : entry.spans) {
        const uint64_t packed = (static_cast<uint64_t>(sp.from) << 32) |
                                (static_cast<uint64_t>(sp.to) << 8) |
                                (static_cast<uint64_t>(sp.kind) << 2) |
                                static_cast<uint64_t>(sp.style & 0x3u);
        h ^= packed;
        h *= 1099511628211ull;
    }
    return h;
}

namespace {

void advanceBracketsWithSpans(std::string_view text, const std::vector<TokenSpan>& spans, std::string& stack) {
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch != '(' && ch != ')' && ch != '[' && ch != ']' && ch != '{' && ch != '}') continue;
        if (isTokenMaskedAt(spans, i, text)) continue;
        if (ch == '(' || ch == '[' || ch == '{') {
            if (stack.size() < 512) stack.push_back(ch);
        } else {
            const char need = (ch == ')') ? '(' : ((ch == ']') ? '[' : '{');
            if (!stack.empty() && stack.back() == need) {
                stack.pop_back();
            } else {
                for (size_t k = stack.size(); k > 0; --k) {
                    if (stack[k - 1] == need) {
                        stack.resize(k - 1);
                        break;
                    }
                }
            }
        }
    }
}

bool lineContainsAnyBracket(std::string_view text) {
    for (char ch : text) {
        if (ch == '(' || ch == ')' || ch == '[' || ch == ']' || ch == '{' || ch == '}') return true;
    }
    return false;
}

}  // namespace

void SyntaxHighlighter::advanceBracketStackOnLine(const Text& doc, size_t oneBasedLine, std::string& stack) {
    const LineInfo li = doc.line(oneBasedLine);
    if (!lineContainsAnyBracket(li.text)) return;
    std::vector<TokenSpan> spans;
    tokenizeLineTransient(doc, oneBasedLine, spans);
    advanceBracketsWithSpans(li.text, spans, stack);
}

const std::string& SyntaxHighlighter::bracketStackRefBeforeLine(const Text& doc, size_t oneBasedLine) {
    const size_t clamped = std::clamp<size_t>(oneBasedLine, 1, doc.lines());
    if (clamped == 1) {
        lastBracketLine_ = 1;
        lastBracketStack_.clear();
        return lastBracketStack_;
    }

    if (lastBracketLine_ == clamped) return lastBracketStack_;
    if (lastBracketLine_ + 1 == clamped && lastBracketLine_ >= 1) {
        advanceBracketStackOnLine(doc, lastBracketLine_, lastBracketStack_);
        lastBracketLine_ = clamped;
        return lastBracketStack_;
    }

    const size_t targetCp = (clamped - 1) / kCheckpointStride;
    ensureCheckpointsUpTo(doc, targetCp);
    if (bracketCheckpoints_.empty()) {
        bracketCheckpoints_.emplace_back();
    }
    if (bracketCheckpoints_.size() <= targetCp) {
        const size_t firstCp = bracketCheckpoints_.size() - 1;
        const size_t buildStart = firstCp * kCheckpointStride + 1;
        const size_t buildEnd = std::min(doc.lines(), targetCp * kCheckpointStride);
        std::string st = bracketCheckpoints_[firstCp];
        LineLexerState lexSt = checkpoints_[firstCp];
        std::vector<TokenSpan> scratch;
        scratch.reserve(32);
        bracketCheckpoints_.reserve(targetCp + 1);
        doc.forEachLine(buildStart, buildEnd, [&](const LineInfo& li) {
            tokenizeLine(li.text, lexSt, scratch);
            if (lineContainsAnyBracket(li.text)) {
                advanceBracketsWithSpans(li.text, scratch, st);
            }
            if ((li.number % kCheckpointStride) == 0 && bracketCheckpoints_.size() <= targetCp) {
                bracketCheckpoints_.push_back(st);
            }
            return true;
        });
        while (bracketCheckpoints_.size() <= targetCp) {
            bracketCheckpoints_.push_back(st);
        }
    }

    lastBracketStack_ = bracketCheckpoints_[targetCp];
    const size_t cpStartLine = targetCp * kCheckpointStride + 1;
    if (cpStartLine < clamped) {
        LineLexerState lexSt = checkpoints_[targetCp];
        std::vector<TokenSpan> scratch;
        scratch.reserve(32);
        doc.forEachLine(cpStartLine, clamped - 1, [&](const LineInfo& li) {
            tokenizeLine(li.text, lexSt, scratch);
            if (lineContainsAnyBracket(li.text)) {
                advanceBracketsWithSpans(li.text, scratch, lastBracketStack_);
            }
            return true;
        });
    }
    lastBracketLine_ = clamped;
    return lastBracketStack_;
}

std::string SyntaxHighlighter::bracketStackBeforeLine(const Text& doc, size_t oneBasedLine) {
    return bracketStackRefBeforeLine(doc, oneBasedLine);
}

uint64_t SyntaxHighlighter::bracketStateHashBeforeLine(const Text& doc, size_t oneBasedLine) {
    const std::string& st = bracketStackRefBeforeLine(doc, oneBasedLine);
    return detail::fnv1a64(st) ^ (static_cast<uint64_t>(st.size()) << 32);
}

bool SyntaxHighlighter::isCommentOrStringAt(const Text& doc, size_t bytePos) {
    const LineInfo li = doc.lineAt(bytePos);
    const size_t rel = bytePos - li.from;
    const CachedLine& cached = ensureCachedLine(doc, li.number);
    return isTokenMaskedAt(cached.spans, rel, li.text);
}

namespace detail {

void tokenizeSingleLanguageLine(const LanguageDef& lang, std::string_view text, LineLexerState& state,
                                std::vector<TokenSpan>& outSpans) {
    if (lang.customTokenizer) {
        outSpans.clear();
        StringStream stream(text);
        while (!stream.eol()) {
            stream.advanceStart();
            uint8_t style = 0;
            const TokenKind kind = lang.customTokenizer(stream, state, style);
            if (stream.pos() == stream.start()) {
                stream.next();
            }
            if (!outSpans.empty() && outSpans.back().kind == kind && outSpans.back().style == style &&
                outSpans.back().to == static_cast<uint32_t>(stream.start())) {
                outSpans.back().to = static_cast<uint32_t>(stream.pos());
            } else {
                outSpans.push_back(TokenSpan{ static_cast<uint32_t>(stream.start()),
                                              static_cast<uint32_t>(stream.pos()), kind, style });
            }
        }
        return;
    }
    scanDefaultLine(lang, text, state, outSpans);
}

}  // namespace detail

}  // namespace el::editor
