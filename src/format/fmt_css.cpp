// CSS / SCSS 格式化器：规则树、选择器列表、声明列表、@media/@use/@mixin 与 SCSS 嵌套块排版。
#include "format_internal.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace el::format::detail {

namespace {

struct CssItem {
    enum Kind : uint8_t { Block = 0, Statement, Comment } kind = Statement;
    std::string header;
    std::vector<CssItem> children;
    bool blockComment = false;
    std::string trailingLineComment;
};

struct CssParser {
    std::string_view src;
    bool isScss = false;
    size_t pos = 0;
    FormatResult err;

    void skipWs(bool* sawBlankLine = nullptr) {
        int nl = 0;
        while (pos < src.size() &&
               (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) {
            if (src[pos] == '\n') ++nl;
            ++pos;
        }
        if (sawBlankLine) *sawBlankLine = (nl >= 2);
    }

    bool parseBlock(std::vector<CssItem>& out, bool expectClosingBrace) {
        while (pos < src.size()) {
            skipWs();
            if (pos >= src.size()) break;

            if (src[pos] == '}') {
                if (!expectClosingBrace) {
                    err = makeErrorAt(src, pos, "Unexpected '}' in CSS/SCSS");
                    return false;
                }
                ++pos;
                return true;
            }

            if (src[pos] == '/' && pos + 1 < src.size() && src[pos + 1] == '*') {
                const size_t st = pos;
                const size_t end = src.find("*/", pos + 2);
                if (end == std::string_view::npos) {
                    err = makeErrorAt(src, st, "Unterminated CSS block comment '/*'");
                    return false;
                }
                pos = end + 2;
                CssItem c;
                c.kind = CssItem::Comment;
                c.blockComment = true;
                c.header = std::string(src.substr(st, pos - st));
                out.push_back(std::move(c));
                continue;
            }

            if (isScss && src[pos] == '/' && pos + 1 < src.size() && src[pos + 1] == '/') {
                const size_t st = pos;
                while (pos < src.size() && src[pos] != '\n' && src[pos] != '\r') ++pos;
                CssItem c;
                c.kind = CssItem::Comment;
                c.blockComment = false;
                c.header = std::string(src.substr(st, pos - st));
                out.push_back(std::move(c));
                continue;
            }

            const size_t itemStart = pos;
            std::string rawHeader;
            int parenDepth = 0;
            int interpDepth = 0;
            bool inUnquotedUrl = false;
            char stopChar = '\0';

            while (pos < src.size()) {
                const char c = src[pos];
                if (c == '"' || c == '\'') {
                    const size_t qStart = pos++;
                    bool closed = false;
                    while (pos < src.size()) {
                        const char sc = src[pos++];
                        if (sc == '\\' && pos < src.size()) {
                            ++pos;
                            continue;
                        }
                        if (sc == c) {
                            closed = true;
                            break;
                        }
                    }
                    if (!closed) {
                        err = makeErrorAt(src, qStart, "Unterminated string literal in CSS/SCSS");
                        return false;
                    }
                    rawHeader.append(src.substr(qStart, pos - qStart));
                    continue;
                }
                if (c == '/' && pos + 1 < src.size() && src[pos + 1] == '*') {
                    const size_t cStart = pos;
                    const size_t cEnd = src.find("*/", pos + 2);
                    if (cEnd == std::string_view::npos) {
                        err = makeErrorAt(src, cStart, "Unterminated CSS block comment");
                        return false;
                    }
                    rawHeader.push_back(' ');
                    rawHeader.append(src.substr(cStart, cEnd + 2 - cStart));
                    rawHeader.push_back(' ');
                    pos = cEnd + 2;
                    continue;
                }
                if (isScss && !inUnquotedUrl && c == '/' && pos + 1 < src.size() && src[pos + 1] == '/') {
                    const size_t cs = pos;
                    while (pos < src.size() && src[pos] != '\n' && src[pos] != '\r') ++pos;
                    if (trimAscii(rawHeader).empty()) {
                        CssItem cmt;
                        cmt.kind = CssItem::Comment;
                        cmt.blockComment = false;
                        cmt.header = std::string(src.substr(cs, pos - cs));
                        out.push_back(std::move(cmt));
                    } else {
                        rawHeader.push_back(' ');
                        rawHeader.append(src.substr(cs, pos - cs));
                        rawHeader.push_back('\n');
                    }
                    continue;
                }
                if (isScss && c == '#' && pos + 1 < src.size() && src[pos + 1] == '{') {
                    ++interpDepth;
                    rawHeader.append("#{");
                    pos += 2;
                    continue;
                }
                if (c == '{' && interpDepth > 0) {
                    ++interpDepth;
                } else if (c == '}' && interpDepth > 0) {
                    --interpDepth;
                    rawHeader.push_back(c);
                    ++pos;
                    continue;
                }
                if (c == '(') {
                    if (parenDepth == 0 && rawHeader.size() >= 3 &&
                        asciiEqIgnoreCase(std::string_view(rawHeader).substr(rawHeader.size() - 3), "url")) {
                        inUnquotedUrl = true;
                    }
                    ++parenDepth;
                } else if (c == ')') {
                    if (parenDepth == 0) {
                        err = makeErrorAt(src, pos, "Unmatched ')' in CSS/SCSS");
                        return false;
                    }
                    --parenDepth;
                    if (parenDepth == 0) inUnquotedUrl = false;
                } else if (parenDepth == 0 && interpDepth == 0 && (c == '{' || c == ';' || c == '}')) {
                    stopChar = c;
                    break;
                }
                rawHeader.push_back(c);
                ++pos;
            }

            if (parenDepth > 0) {
                err = makeErrorAt(src, itemStart, "Unclosed '(' in CSS/SCSS");
                return false;
            }

            const std::string_view trimmed = trimAscii(rawHeader);
            if (stopChar == '{') {
                ++pos;
                CssItem blk;
                blk.kind = CssItem::Block;
                blk.header = std::string(trimmed);
                if (!parseBlock(blk.children, true)) return false;
                out.push_back(std::move(blk));
            } else if (stopChar == ';') {
                ++pos;
                if (!trimmed.empty()) {
                    CssItem stmt;
                    stmt.kind = CssItem::Statement;
                    stmt.header = std::string(trimmed);
                    // 检查同行尾注释
                    while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t')) ++pos;
                    if (isScss && pos + 1 < src.size() && src[pos] == '/' && src[pos + 1] == '/') {
                        const size_t cs = pos;
                        while (pos < src.size() && src[pos] != '\n' && src[pos] != '\r') ++pos;
                        stmt.trailingLineComment = std::string(src.substr(cs, pos - cs));
                    } else if (pos + 1 < src.size() && src[pos] == '/' && src[pos + 1] == '*') {
                        const size_t cs = pos;
                        const size_t ce = src.find("*/", pos + 2);
                        if (ce != std::string_view::npos &&
                            src.substr(cs, ce - cs).find('\n') == std::string_view::npos) {
                            pos = ce + 2;
                            stmt.trailingLineComment = std::string(src.substr(cs, pos - cs));
                        }
                    }
                    out.push_back(std::move(stmt));
                }
            } else if (stopChar == '}') {
                if (!trimmed.empty()) {
                    CssItem stmt;
                    stmt.kind = CssItem::Statement;
                    stmt.header = std::string(trimmed);
                    out.push_back(std::move(stmt));
                }
                if (!expectClosingBrace) {
                    err = makeErrorAt(src, pos, "Unexpected '}' in CSS/SCSS");
                    return false;
                }
                ++pos;
                return true;
            } else if (!trimmed.empty()) {
                err = makeErrorAt(src, itemStart, "Missing ';' or '{' in CSS/SCSS rule");
                return false;
            }
        }

        if (expectClosingBrace) {
            err = makeErrorAt(src, src.size(), "Unclosed '{' block in CSS/SCSS");
            return false;
        }
        return true;
    }
};

std::string normalizeCssWsPreservingStrings(std::string_view s, bool singleQuote) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        const char c = s[i];
        if (c == '"' || c == '\'') {
            const char q = c;
            const size_t qStart = i++;
            std::string inner;
            bool closed = false;
            bool hasTargetQuoteUnescaped = false;
            const char targetQ = singleQuote ? '\'' : '"';
            while (i < s.size()) {
                const char sc = s[i++];
                if (sc == '\\' && i < s.size()) {
                    inner.push_back(sc);
                    inner.push_back(s[i++]);
                    continue;
                }
                if (sc == q) {
                    closed = true;
                    break;
                }
                if (sc == targetQ) hasTargetQuoteUnescaped = true;
                inner.push_back(sc);
            }
            if (closed && !hasTargetQuoteUnescaped) {
                out.push_back(targetQ);
                out.append(inner);
                out.push_back(targetQ);
            } else {
                out.append(s.substr(qStart, i - qStart));
            }
            continue;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const size_t end = s.find("*/", i + 2);
            if (end != std::string_view::npos) {
                out.append(s.substr(i, end + 2 - i));
                i = end + 2;
                continue;
            }
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            const size_t nl = s.find('\n', i + 2);
            const size_t end = (nl == std::string_view::npos) ? s.size() : nl + 1;
            out.append(s.substr(i, end - i));
            i = end;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
            if (!out.empty() && i < s.size()) out.push_back(' ');
            continue;
        }
        out.push_back(c);
        ++i;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string formatCssDeclaration(std::string_view stmt, bool singleQuote) {
    // 跳过标准规则中的疑似属性声明 "prop: val"（跳过注释/插值/引号）
    const std::string clean = normalizeCssWsPreservingStrings(stmt, singleQuote);
    size_t colon = std::string::npos;
    int depth = 0;
    int interp = 0;
    char quote = '\0';
    for (size_t i = 0; i < clean.size(); ++i) {
        const char c = clean[i];
        if (quote != '\0') {
            if (c == '\\' && i + 1 < clean.size()) ++i;
            else if (c == quote) quote = '\0';
            continue;
        }
        if (c == '/' && i + 1 < clean.size() && clean[i + 1] == '*') {
            const size_t end = clean.find("*/", i + 2);
            if (end != std::string_view::npos) {
                i = end + 1;
                continue;
            }
        }
        if (c == '"' || c == '\'') { quote = c; continue; }
        if (c == '#' && i + 1 < clean.size() && clean[i + 1] == '{') { ++interp; ++i; continue; }
        if (c == '{' && interp > 0) { ++interp; continue; }
        if (c == '}' && interp > 0) { --interp; continue; }
        if (c == '(') ++depth;
        else if (c == ')' && depth > 0) --depth;
        else if (depth == 0 && interp == 0 && c == ':') {
            colon = i;
            break;
        }
    }
    if (colon == std::string::npos || clean.starts_with('@')) return clean;

    const std::string_view lhs = trimAscii(std::string_view(clean).substr(0, colon));
    const std::string_view rhs = trimAscii(std::string_view(clean).substr(colon + 1));
    return std::string(lhs) + ": " + std::string(rhs);
}

DocId formatSelectorHeader(DocArena& a, std::string_view raw, bool singleQuote) {
    const std::string clean = normalizeCssWsPreservingStrings(raw, singleQuote);
    std::vector<std::string_view> selectors;
    size_t start = 0;
    int paren = 0;
    int interp = 0;
    char quote = '\0';
    for (size_t i = 0; i < clean.size(); ++i) {
        const char c = clean[i];
        if (quote != '\0') {
            if (c == '\\' && i + 1 < clean.size()) ++i;
            else if (c == quote) quote = '\0';
            continue;
        }
        if (c == '/' && i + 1 < clean.size() && clean[i + 1] == '*') {
            const size_t end = clean.find("*/", i + 2);
            if (end != std::string_view::npos) {
                i = end + 1;
                continue;
            }
        }
        if (c == '"' || c == '\'') quote = c;
        else if (c == '#' && i + 1 < clean.size() && clean[i + 1] == '{') { ++interp; ++i; }
        else if (c == '{' && interp > 0) ++interp;
        else if (c == '}' && interp > 0) --interp;
        else if (c == '(') ++paren;
        else if (c == ')' && paren > 0) --paren;
        else if (paren == 0 && interp == 0 && c == ',') {
            selectors.push_back(trimAscii(std::string_view(clean).substr(start, i - start)));
            start = i + 1;
        }
    }
    selectors.push_back(trimAscii(std::string_view(clean).substr(start)));
    if (selectors.size() <= 1) return a.text(clean);

    std::vector<DocId> parts;
    for (size_t i = 0; i < selectors.size(); ++i) {
        parts.push_back(a.text(selectors[i]));
        if (i + 1 < selectors.size()) {
            parts.push_back(a.text(","));
            parts.push_back(a.line());
        }
    }
    return a.group(a.concatVec(parts));
}

DocId buildCssItems(DocArena& a, const std::vector<CssItem>& items, bool singleQuote) {
    std::vector<DocId> parts;
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        if (i > 0) {
            parts.push_back(a.hardline());
            if (it.kind == CssItem::Block || items[i - 1].kind == CssItem::Block) {
                parts.push_back(a.hardline());
            }
        }
        if (it.kind == CssItem::Comment) {
            parts.push_back(a.text(it.header));
        } else if (it.kind == CssItem::Statement) {
            parts.push_back(a.text(formatCssDeclaration(it.header, singleQuote) + ";"));
            if (!it.trailingLineComment.empty()) {
                parts.push_back(a.lineSuffix(a.text(" " + it.trailingLineComment)));
            }
        } else {
            const DocId headDoc = formatSelectorHeader(a, it.header, singleQuote);
            if (it.children.empty()) {
                parts.push_back(a.concat({ headDoc, a.text(" {}") }));
            } else {
                parts.push_back(a.concat({
                    headDoc,
                    a.text(" {"),
                    a.indent(a.concat({ a.hardline(), buildCssItems(a, it.children, singleQuote) })),
                    a.hardline(),
                    a.text("}"),
                }));
            }
        }
    }
    return a.concatVec(parts);
}

}  // namespace

FormatResult formatCss(std::string_view text, const FormatOptions& opts, bool isScss) {
    const std::string norm = normalizeLf(stripUtf8Bom(text));
    CssParser parser{ norm, isScss, 0, {} };
    std::vector<CssItem> items;
    if (!parser.parseBlock(items, false)) return parser.err;
    if (items.empty()) return { true, "", 0, 0, {} };

    DocArena arena(norm.size() * 2 + 64);
    const DocId root = arena.concat({ buildCssItems(arena, items, opts.singleQuote), arena.hardline() });

    FormatResult res;
    res.ok = true;
    res.formatted = printDoc(arena, root, opts, text);
    return res;
}

}  // namespace el::format::detail
