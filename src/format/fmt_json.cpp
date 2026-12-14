// 保序 JSON / JSONC 解析与 Doc IR 打印（严格保留键序、数字原始字面量、JSONC 行/块注释与错误行列号）。
#include "format_internal.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace el::format::detail {

namespace {

enum class JTokKind : uint8_t {
    Eof = 0,
    LBrace, RBrace, LBracket, RBracket, Colon, Comma,
    String, Number, BoolNull,
    LineComment, BlockComment,
};

struct JTok {
    JTokKind kind = JTokKind::Eof;
    size_t start = 0;
    size_t end = 0;
    int line = 1;
    int col = 1;
    std::string_view slice(std::string_view src) const { return src.substr(start, end - start); }
};

struct JNode {
    enum Kind { Object, Array, Scalar } kind = Scalar;
    std::string_view raw;
    std::vector<JTok> leadingComments;
    std::vector<JTok> trailingComments;
    std::vector<JTok> postComments;           // 紧跟值后的跨行注释，与同行 lineSuffix 分离
    std::vector<JTok> trailingInnerComments;  // 空对象/空数组尾部注释

    struct Member {
        JTok key;
        std::vector<JTok> keyLeadingComments;
        std::vector<JTok> afterColonComments;
        size_t valIdx = 0;
        std::vector<JTok> trailingComments;
        std::vector<JTok> postComments;
    };
    std::vector<Member> members;
    std::vector<size_t> elements;
};

struct JsonLex {
    std::string_view src;
    size_t pos = 0;
    int curLine = 1;
    size_t lineStart = 0;
    bool allowComments = false;
    std::vector<JTok> toks;
    FormatResult err;

    void advanceOne() {
        if (src[pos] == '\n') {
            ++curLine;
            lineStart = pos + 1;
        }
        ++pos;
    }

    bool tokenize() {
        const size_t n = src.size();
        while (pos < n) {
            const char c = src[pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                advanceOne();
                continue;
            }
            if (c == '/' && pos + 1 < n) {
                if (src[pos + 1] == '/') {
                    if (!allowComments) {
                        err = makeErrorAt(src, pos, "Comments are not allowed in strict JSON");
                        return false;
                    }
                    const size_t st = pos;
                    const int stLine = curLine;
                    const int stCol = static_cast<int>(st - lineStart) + 1;
                    pos += 2;
                    while (pos < n && src[pos] != '\n' && src[pos] != '\r') ++pos;
                    toks.push_back(JTok{ JTokKind::LineComment, st, pos, stLine, stCol });
                    continue;
                }
                if (src[pos + 1] == '*') {
                    if (!allowComments) {
                        err = makeErrorAt(src, pos, "Comments are not allowed in strict JSON");
                        return false;
                    }
                    const size_t st = pos;
                    const int stLine = curLine;
                    const int stCol = static_cast<int>(st - lineStart) + 1;
                    pos += 2;
                    bool closed = false;
                    while (pos + 1 < n) {
                        if (src[pos] == '*' && src[pos + 1] == '/') {
                            pos += 2;
                            closed = true;
                            break;
                        }
                        advanceOne();
                    }
                    if (!closed) {
                        err = makeErrorAt(src, st, "Unterminated block comment");
                        return false;
                    }
                    toks.push_back(JTok{ JTokKind::BlockComment, st, pos, stLine, stCol });
                    continue;
                }
            }

            const size_t st = pos;
            const int stLine = curLine;
            const int stCol = static_cast<int>(st - lineStart) + 1;
            if (c == '{') { ++pos; toks.push_back(JTok{ JTokKind::LBrace, st, pos, stLine, stCol }); continue; }
            if (c == '}') { ++pos; toks.push_back(JTok{ JTokKind::RBrace, st, pos, stLine, stCol }); continue; }
            if (c == '[') { ++pos; toks.push_back(JTok{ JTokKind::LBracket, st, pos, stLine, stCol }); continue; }
            if (c == ']') { ++pos; toks.push_back(JTok{ JTokKind::RBracket, st, pos, stLine, stCol }); continue; }
            if (c == ':') { ++pos; toks.push_back(JTok{ JTokKind::Colon, st, pos, stLine, stCol }); continue; }
            if (c == ',') { ++pos; toks.push_back(JTok{ JTokKind::Comma, st, pos, stLine, stCol }); continue; }

            if (c == '"') {
                ++pos;
                bool closed = false;
                while (pos < n) {
                    const unsigned char sc = static_cast<unsigned char>(src[pos]);
                    if (sc == '\\') {
                        ++pos;
                        if (pos >= n) break;
                        const char esc = src[pos++];
                        if (esc == 'u') {
                            for (int h = 0; h < 4; ++h) {
                                if (pos >= n || !std::isxdigit(static_cast<unsigned char>(src[pos]))) {
                                    err = makeErrorAt(src, pos, "Invalid \\uXXXX escape in string");
                                    return false;
                                }
                                ++pos;
                            }
                        } else if (esc != '"' && esc != '\\' && esc != '/' && esc != 'b' &&
                                   esc != 'f' && esc != 'n' && esc != 'r' && esc != 't') {
                            err = makeErrorAt(src, pos - 1, "Invalid escape sequence in JSON string");
                            return false;
                        }
                        continue;
                    }
                    if (sc == '"') {
                        ++pos;
                        closed = true;
                        break;
                    }
                    if (sc < 0x20u) {
                        err = makeErrorAt(src, pos, "Unescaped control character in JSON string");
                        return false;
                    }
                    ++pos;
                }
                if (!closed) {
                    err = makeErrorAt(src, st, "Unterminated JSON string");
                    return false;
                }
                toks.push_back(JTok{ JTokKind::String, st, pos, stLine, stCol });
                continue;
            }

            if (c == '-' || (c >= '0' && c <= '9')) {
                if (c == '-') {
                    ++pos;
                    if (pos >= n || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
                        err = makeErrorAt(src, st, "Invalid JSON number after '-'");
                        return false;
                    }
                }
                if (src[pos] == '0') {
                    ++pos;
                    if (pos < n && std::isdigit(static_cast<unsigned char>(src[pos]))) {
                        err = makeErrorAt(src, st, "Leading zeros are not allowed in JSON numbers");
                        return false;
                    }
                } else {
                    while (pos < n && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
                }
                if (pos < n && src[pos] == '.') {
                    ++pos;
                    if (pos >= n || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
                        err = makeErrorAt(src, pos, "Expected digits after decimal point");
                        return false;
                    }
                    while (pos < n && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
                }
                if (pos < n && (src[pos] == 'e' || src[pos] == 'E')) {
                    ++pos;
                    if (pos < n && (src[pos] == '+' || src[pos] == '-')) ++pos;
                    if (pos >= n || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
                        err = makeErrorAt(src, pos, "Expected digits in JSON number exponent");
                        return false;
                    }
                    while (pos < n && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
                }
                toks.push_back(JTok{ JTokKind::Number, st, pos, stLine, stCol });
                continue;
            }

            if (src.substr(pos).starts_with("true")) {
                pos += 4;
                if (pos < n && std::isalnum(static_cast<unsigned char>(src[pos]))) {
                    err = makeErrorAt(src, st, "Unexpected trailing identifier after true");
                    return false;
                }
                toks.push_back(JTok{ JTokKind::BoolNull, st, pos, stLine, stCol });
                continue;
            }
            if (src.substr(pos).starts_with("false")) {
                pos += 5;
                if (pos < n && std::isalnum(static_cast<unsigned char>(src[pos]))) {
                    err = makeErrorAt(src, st, "Unexpected trailing identifier after false");
                    return false;
                }
                toks.push_back(JTok{ JTokKind::BoolNull, st, pos, stLine, stCol });
                continue;
            }
            if (src.substr(pos).starts_with("null")) {
                pos += 4;
                if (pos < n && std::isalnum(static_cast<unsigned char>(src[pos]))) {
                    err = makeErrorAt(src, st, "Unexpected trailing identifier after null");
                    return false;
                }
                toks.push_back(JTok{ JTokKind::BoolNull, st, pos, stLine, stCol });
                continue;
            }

            err = makeErrorAt(src, st, std::string("Unexpected token in JSON: '") + c + "'");
            return false;
        }
        toks.push_back(JTok{ JTokKind::Eof, src.size(), src.size(), curLine,
                             static_cast<int>(src.size() - lineStart) + 1 });
        return true;
    }
};

struct JsonParser {
    std::string_view src;
    const std::vector<JTok>& toks;
    bool allowComments = false;
    size_t idx = 0;
    std::vector<JNode> pool;
    FormatResult err;

    static bool isComment(JTokKind k) {
        return k == JTokKind::LineComment || k == JTokKind::BlockComment;
    }

    std::vector<JTok> takeComments() {
        std::vector<JTok> out;
        while (idx < toks.size() && isComment(toks[idx].kind)) {
            out.push_back(toks[idx++]);
        }
        return out;
    }

    void takeSameLineComment(int line, std::vector<JTok>& dst) {
        while (idx < toks.size() && isComment(toks[idx].kind) && toks[idx].line == line) {
            dst.push_back(toks[idx++]);
        }
    }

    bool parseValue(size_t& outIdx) {
        std::vector<JTok> lead = takeComments();
        if (idx >= toks.size() || toks[idx].kind == JTokKind::Eof) {
            err = makeErrorAt(src, src.size(), "Unexpected end of JSON input");
            return false;
        }
        const JTok& t = toks[idx];
        outIdx = pool.size();
        pool.emplace_back();
        pool[outIdx].leadingComments = std::move(lead);

        if (t.kind == JTokKind::String || t.kind == JTokKind::Number || t.kind == JTokKind::BoolNull) {
            pool[outIdx].kind = JNode::Scalar;
            pool[outIdx].raw = t.slice(src);
            ++idx;
            return true;
        }

        if (t.kind == JTokKind::LBrace) {
            pool[outIdx].kind = JNode::Object;
            ++idx;
            while (true) {
                std::vector<JTok> mLead = takeComments();
                if (idx >= toks.size() || toks[idx].kind == JTokKind::Eof) {
                    err = makeErrorAt(src, t.start, "Unterminated JSON object '{'");
                    return false;
                }
                if (toks[idx].kind == JTokKind::RBrace) {
                    pool[outIdx].trailingInnerComments = std::move(mLead);
                    ++idx;
                    return true;
                }
                if (toks[idx].kind != JTokKind::String) {
                    err = makeErrorAt(src, toks[idx].start, "Expected object property key string");
                    return false;
                }
                JNode::Member mem;
                mem.keyLeadingComments = std::move(mLead);
                mem.key = toks[idx++];
                std::vector<JTok> preColon = takeComments();
                mem.afterColonComments = std::move(preColon);
                if (idx >= toks.size() || toks[idx].kind != JTokKind::Colon) {
                    err = makeErrorAt(src, toks[std::min(idx, toks.size() - 1)].start, "Expected ':' after JSON key");
                    return false;
                }
                ++idx;
                size_t valIdx = 0;
                if (!parseValue(valIdx)) return false;
                mem.valIdx = valIdx;

                const int valLine = toks[idx - 1].line;
                takeSameLineComment(valLine, mem.trailingComments);
                pool[outIdx].members.push_back(std::move(mem));

                std::vector<JTok> postC = takeComments();
                if (!postC.empty()) {
                    for (auto& c : postC) pool[outIdx].members.back().postComments.push_back(c);
                }
                if (idx < toks.size() && toks[idx].kind == JTokKind::Comma) {
                    const int commaLine = toks[idx].line;
                    ++idx;
                    takeSameLineComment(commaLine, pool[outIdx].members.back().trailingComments);
                    // strict JSON 不允许尾部逗号，JSONC 允许尾部逗号
                    std::vector<JTok> peekC = takeComments();
                    if (idx < toks.size() && toks[idx].kind == JTokKind::RBrace) {
                        if (!allowComments) {
                            err = makeErrorAt(src, toks[idx].start, "Trailing comma is not allowed in strict JSON");
                            return false;
                        }
                        pool[outIdx].trailingInnerComments = std::move(peekC);
                        ++idx;
                        return true;
                    }
                    // 把未消费的 peek 注释退回下一个 member 的 leading：回退 idx 到首个注释
                    if (!peekC.empty()) idx -= peekC.size();
                    continue;
                }
                if (idx < toks.size() && toks[idx].kind == JTokKind::RBrace) {
                    ++idx;
                    return true;
                }
                err = makeErrorAt(src, toks[std::min(idx, toks.size() - 1)].start, "Expected ',' or '}' in JSON object");
                return false;
            }
        }

        if (t.kind == JTokKind::LBracket) {
            pool[outIdx].kind = JNode::Array;
            ++idx;
            while (true) {
                std::vector<JTok> eLead = takeComments();
                if (idx >= toks.size() || toks[idx].kind == JTokKind::Eof) {
                    err = makeErrorAt(src, t.start, "Unterminated JSON array '['");
                    return false;
                }
                if (toks[idx].kind == JTokKind::RBracket) {
                    pool[outIdx].trailingInnerComments = std::move(eLead);
                    ++idx;
                    return true;
                }
                if (!eLead.empty()) idx -= eLead.size();
                size_t elemIdx = 0;
                if (!parseValue(elemIdx)) return false;
                const int endLine = toks[idx - 1].line;
                takeSameLineComment(endLine, pool[elemIdx].trailingComments);
                pool[outIdx].elements.push_back(elemIdx);

                std::vector<JTok> postC = takeComments();
                for (auto& c : postC) pool[elemIdx].postComments.push_back(c);

                if (idx < toks.size() && toks[idx].kind == JTokKind::Comma) {
                    const int commaLine = toks[idx].line;
                    ++idx;
                    takeSameLineComment(commaLine, pool[elemIdx].trailingComments);
                    std::vector<JTok> peekC = takeComments();
                    if (idx < toks.size() && toks[idx].kind == JTokKind::RBracket) {
                        if (!allowComments) {
                            err = makeErrorAt(src, toks[idx].start, "Trailing comma is not allowed in strict JSON");
                            return false;
                        }
                        pool[outIdx].trailingInnerComments = std::move(peekC);
                        ++idx;
                        return true;
                    }
                    if (!peekC.empty()) idx -= peekC.size();
                    continue;
                }
                if (idx < toks.size() && toks[idx].kind == JTokKind::RBracket) {
                    ++idx;
                    return true;
                }
                err = makeErrorAt(src, toks[std::min(idx, toks.size() - 1)].start, "Expected ',' or ']' in JSON array");
                return false;
            }
        }

        err = makeErrorAt(src, t.start, "Unexpected token while parsing JSON value");
        return false;
    }
};

DocId emitCommentsBlock(DocArena& a, std::string_view src, const std::vector<JTok>& cmts) {
    if (cmts.empty()) return kInvalidDoc;
    std::vector<DocId> parts;
    for (const auto& c : cmts) {
        parts.push_back(a.text(c.slice(src)));
        parts.push_back(a.hardline());
    }
    return a.concatVec(parts);
}

DocId emitCommentsLines(DocArena& a, std::string_view src, const std::vector<JTok>& cmts) {
    if (cmts.empty()) return kInvalidDoc;
    std::vector<DocId> parts;
    for (size_t i = 0; i < cmts.size(); ++i) {
        if (i > 0) parts.push_back(a.hardline());
        parts.push_back(a.text(cmts[i].slice(src)));
    }
    return a.concatVec(parts);
}

bool nodeHasAnyComment(const std::vector<JNode>& pool, size_t nodeIdx) {
    const auto& n = pool[nodeIdx];
    if (!n.leadingComments.empty() || !n.trailingComments.empty() || !n.postComments.empty() ||
        !n.trailingInnerComments.empty()) {
        return true;
    }
    for (const auto& m : n.members) {
        if (!m.keyLeadingComments.empty() || !m.afterColonComments.empty() || !m.trailingComments.empty() ||
            !m.postComments.empty() || nodeHasAnyComment(pool, m.valIdx)) {
            return true;
        }
    }
    for (size_t ch : n.elements) {
        if (nodeHasAnyComment(pool, ch)) return true;
    }
    return false;
}

DocId buildJsonDoc(DocArena& a, std::string_view src, const std::vector<JNode>& pool, size_t nodeIdx,
                   bool allowTrailingComma, bool allowBreakInline) {
    const JNode& n = pool[nodeIdx];
    std::vector<DocId> prefix;
    if (!n.leadingComments.empty()) {
        prefix.push_back(emitCommentsBlock(a, src, n.leadingComments));
    }

    DocId body = kInvalidDoc;
    if (n.kind == JNode::Scalar) {
        body = a.text(n.raw);
    } else if (n.kind == JNode::Object) {
        if (n.members.empty()) {
            if (n.trailingInnerComments.empty()) {
                body = a.text("{}");
            } else {
                body = a.concat({
                    a.text("{"),
                    a.indent(a.concat({ a.hardline(), emitCommentsLines(a, src, n.trailingInnerComments) })),
                    a.hardline(),
                    a.text("}"),
                });
            }
        } else {
            bool hasComments = !n.trailingInnerComments.empty();
            std::vector<DocId> inner;
            for (size_t i = 0; i < n.members.size(); ++i) {
                const auto& m = n.members[i];
                if (!m.keyLeadingComments.empty() || !m.afterColonComments.empty() ||
                    !m.trailingComments.empty() || !m.postComments.empty() ||
                    nodeHasAnyComment(pool, m.valIdx)) {
                    hasComments = true;
                }
                std::vector<DocId> mParts;
                if (!m.keyLeadingComments.empty()) {
                    mParts.push_back(emitCommentsBlock(a, src, m.keyLeadingComments));
                }
                mParts.push_back(a.text(m.key.slice(src)));
                mParts.push_back(a.text(": "));
                if (!m.afterColonComments.empty()) {
                    mParts.push_back(emitCommentsBlock(a, src, m.afterColonComments));
                }
                mParts.push_back(buildJsonDoc(a, src, pool, m.valIdx, allowTrailingComma, allowBreakInline));
                const bool isLast = (i + 1 == n.members.size());
                if (!isLast) {
                    mParts.push_back(a.text(","));
                } else if (allowTrailingComma) {
                    mParts.push_back(a.ifBreak(a.text(",")));
                }
                for (const auto& tc : m.trailingComments) {
                    mParts.push_back(a.lineSuffix(a.text(" " + std::string(tc.slice(src)))));
                }
                inner.push_back(a.concatVec(mParts));
                if (!m.postComments.empty()) {
                    inner.push_back(a.hardline());
                    inner.push_back(emitCommentsLines(a, src, m.postComments));
                }
                if (!isLast) inner.push_back(a.line());
            }
            if (!n.trailingInnerComments.empty()) {
                inner.push_back(a.hardline());
                inner.push_back(emitCommentsLines(a, src, n.trailingInnerComments));
            }
            const bool forceBreak = hasComments || (n.members.size() > 1 && allowBreakInline);
            body = a.group(a.concat({
                               a.text("{"),
                               a.indent(a.concat({ a.line(), a.concatVec(inner) })),
                               a.line(),
                               a.text("}"),
                           }),
                           forceBreak);
        }
    } else {
        if (n.elements.empty()) {
            if (n.trailingInnerComments.empty()) {
                body = a.text("[]");
            } else {
                body = a.concat({
                    a.text("["),
                    a.indent(a.concat({ a.hardline(), emitCommentsLines(a, src, n.trailingInnerComments) })),
                    a.hardline(),
                    a.text("]"),
                });
            }
        } else {
            bool hasComments = !n.trailingInnerComments.empty();
            std::vector<DocId> inner;
            for (size_t i = 0; i < n.elements.size(); ++i) {
                const auto& child = pool[n.elements[i]];
                if (nodeHasAnyComment(pool, n.elements[i])) {
                    hasComments = true;
                }
                std::vector<DocId> eParts;
                eParts.push_back(buildJsonDoc(a, src, pool, n.elements[i], allowTrailingComma, allowBreakInline));
                const bool isLast = (i + 1 == n.elements.size());
                if (!isLast) {
                    eParts.push_back(a.text(","));
                } else if (allowTrailingComma) {
                    eParts.push_back(a.ifBreak(a.text(",")));
                }
                for (const auto& tc : child.trailingComments) {
                    eParts.push_back(a.lineSuffix(a.text(" " + std::string(tc.slice(src)))));
                }
                inner.push_back(a.concatVec(eParts));
                if (!child.postComments.empty()) {
                    inner.push_back(a.hardline());
                    inner.push_back(emitCommentsLines(a, src, child.postComments));
                }
                if (!isLast) inner.push_back(a.line());
            }
            if (!n.trailingInnerComments.empty()) {
                inner.push_back(a.hardline());
                inner.push_back(emitCommentsLines(a, src, n.trailingInnerComments));
            }
            const bool forceBreak = hasComments;
            body = a.group(a.concat({
                               a.text("["),
                               a.indent(a.concat({ a.softline(), a.concatVec(inner) })),
                               a.softline(),
                               a.text("]"),
                           }),
                           forceBreak);
        }
    }

    prefix.push_back(body);
    return a.concatVec(prefix);
}

}  // namespace

FormatResult formatJson(std::string_view text, const FormatOptions& opts, bool allowComments) {
    const std::string norm = normalizeLf(text);
    std::string_view src = norm;
    // 跳过 UTF-8 BOM
    if (src.size() >= 3 && static_cast<unsigned char>(src[0]) == 0xEF &&
        static_cast<unsigned char>(src[1]) == 0xBB && static_cast<unsigned char>(src[2]) == 0xBF) {
        src.remove_prefix(3);
    }

    JsonLex lex{ src, 0, 1, 0, allowComments, {}, {} };
    if (!lex.tokenize()) return lex.err;

    if (lex.toks.size() == 1 && lex.toks[0].kind == JTokKind::Eof) {
        return { true, "", 0, 0, {} };
    }

    JsonParser parser{ src, lex.toks, allowComments, 0, {}, {} };
    size_t rootIdx = 0;
    if (!parser.parseValue(rootIdx)) return parser.err;
    auto rootTrailing = parser.takeComments();
    if (parser.idx < lex.toks.size() && lex.toks[parser.idx].kind != JTokKind::Eof) {
        return makeErrorAt(src, lex.toks[parser.idx].start, "Unexpected trailing content after JSON root");
    }

    DocArena arena(src.size() * 2 + 64);
    const bool useTrailingComma = allowComments && (opts.trailingComma == TrailingComma::All);
    std::vector<DocId> docParts;
    docParts.push_back(buildJsonDoc(arena, src, parser.pool, rootIdx, useTrailingComma, true));
    for (const auto& tc : rootTrailing) {
        docParts.push_back(arena.hardline());
        docParts.push_back(arena.text(tc.slice(src)));
    }
    docParts.push_back(arena.hardline());
    const DocId docRoot = arena.concatVec(docParts);

    FormatResult res;
    res.ok = true;
    res.formatted = printDoc(arena, docRoot, opts, text);
    return res;
}

}  // namespace el::format::detail
