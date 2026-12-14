// SQL 子句与子查询 AST -> Doc IR 排版（大小写转换、子句折行、子查询缩进、错误括号校验与注释完整保留）。
#include "fmt_sql_internal.h"

#include <algorithm>
#include <string>
#include <vector>

namespace el::format::detail {

namespace {

std::string formatSqlWord(const SqlTok& t, const SqlFormatOptions& opts) {
    if (t.kind != SqlTokKind::ReservedMajor && t.kind != SqlTokKind::ReservedInline) {
        return t.text;
    }
    switch (opts.keywordCase) {
        case SqlKeywordCase::Upper: return toUpperAscii(t.text);
        case SqlKeywordCase::Lower: return toLowerAscii(t.text);
        case SqlKeywordCase::Preserve:
        default: return t.text;
    }
}

bool isJoinModifierUpper(std::string_view up) {
    return up == "LEFT" || up == "RIGHT" || up == "INNER" || up == "FULL" ||
           up == "OUTER" || up == "CROSS" || up == "NATURAL";
}

bool isCompoundStartUpper(std::string_view up) {
    return up == "GROUP" || up == "ORDER" || up == "PARTITION";
}

struct SqlFmt {
    DocArena& arena;
    std::string_view src;
    const std::vector<SqlTok>& toks;
    const SqlFormatOptions& sqlOpts;
    size_t idx = 0;

    bool peekIsUpper(size_t offset, std::string_view target) const {
        if (idx + offset >= toks.size()) return false;
        const auto& tk = toks[idx + offset];
        return (tk.kind == SqlTokKind::ReservedMajor || tk.kind == SqlTokKind::ReservedInline ||
                tk.kind == SqlTokKind::Word) &&
               asciiEqIgnoreCase(tk.text, target);
    }

    bool startsClauseBreak() const {
        if (idx >= toks.size()) return false;
        const auto& t = toks[idx];
        const std::string up = toUpperAscii(t.text);
        if (t.kind == SqlTokKind::ReservedMajor) return true;
        if (isCompoundStartUpper(up) && peekIsUpper(1, "BY")) return true;
        if (isJoinModifierUpper(up)) {
            if (peekIsUpper(1, "JOIN")) return true;
            if (peekIsUpper(1, "OUTER") && peekIsUpper(2, "JOIN")) return true;
        }
        return false;
    }

    static bool isFunctionCallOpenParen(const SqlTok* prevTok) {
        if (!prevTok) return false;
        return prevTok->kind == SqlTokKind::Word || prevTok->kind == SqlTokKind::ReservedInline ||
               prevTok->kind == SqlTokKind::ReservedMajor;
    }

    // 排版单个表达式序列或括号内部子块，遇 RParen / Semicolon 返回
    DocId formatSeq(bool stopAtRParen, bool insideParen) {
        std::vector<DocId> out;
        std::vector<DocId> clauseTail;
        bool inClauseBody = false;

        auto flushClause = [&]() {
            if (!inClauseBody) return;
            if (!clauseTail.empty()) {
                out.push_back(arena.indent(arena.concatVec(clauseTail)));
                clauseTail.clear();
            }
            inClauseBody = false;
        };

        const SqlTok* prevPrinted = nullptr;
        auto pushToken = [&](DocId d, const SqlTok* tok) {
            if (inClauseBody) clauseTail.push_back(d);
            else out.push_back(d);
            if (tok) prevPrinted = tok;
        };

        while (idx < toks.size()) {
            const SqlTok& t = toks[idx];
            if (t.kind == SqlTokKind::Semicolon) {
                if (stopAtRParen) break;
                flushClause();
                out.push_back(arena.text(";"));
                prevPrinted = nullptr;
                ++idx;
                while (idx < toks.size() && toks[idx].kind == SqlTokKind::LineComment &&
                       toks[idx].line == t.line) {
                    out.push_back(arena.lineSuffix(arena.text(" " + toks[idx].text)));
                    ++idx;
                }
                if (idx < toks.size()) {
                    out.push_back(arena.hardline());
                    out.push_back(arena.hardline());
                }
                continue;
            }
            if (t.kind == SqlTokKind::RParen) {
                if (stopAtRParen) break;
                ++idx;
                continue;
            }

            if (t.kind == SqlTokKind::LineComment) {
                const bool inlineCmt = prevPrinted != nullptr && prevPrinted->line == t.line;
                if (inlineCmt) {
                    const bool directlyAfterClause = (inClauseBody && clauseTail.empty());
                    pushToken(arena.lineSuffix(arena.text(" " + t.text)), nullptr);
                    if (directlyAfterClause) {
                        // 子句关键字行尾注释后紧跟正文时强制换行刷出后缀，防止 SELECTa 粘连
                        pushToken(arena.hardline(), nullptr);
                    }
                } else {
                    const bool hasTrailingBreak = !out.empty() &&
                        (toks[idx - 1].kind == SqlTokKind::Semicolon ||
                         (toks[idx - 1].kind == SqlTokKind::LineComment && prevPrinted && prevPrinted->line != toks[idx - 1].line));
                    if ((!out.empty() || !clauseTail.empty()) && !hasTrailingBreak) pushToken(arena.hardline(), nullptr);
                    pushToken(arena.text(t.text), nullptr);
                    if (idx + 1 < toks.size() && toks[idx + 1].kind != SqlTokKind::RParen &&
                        toks[idx + 1].kind != SqlTokKind::Semicolon &&
                        toks[idx + 1].kind != SqlTokKind::ReservedMajor &&
                        !asciiEqIgnoreCase(toks[idx + 1].text, "AND") &&
                        !asciiEqIgnoreCase(toks[idx + 1].text, "OR")) {
                        pushToken(arena.hardline(), nullptr);
                    }
                }
                ++idx;
                continue;
            }
            if (t.kind == SqlTokKind::BlockComment) {
                if (prevPrinted && prevPrinted->kind != SqlTokKind::LParen &&
                    prevPrinted->kind != SqlTokKind::Dot) {
                    pushToken(t.hadNewlineBefore ? arena.hardline() : arena.text(" "), nullptr);
                }
                pushToken(arena.text(t.text), &t);
                if (idx + 1 < toks.size() && toks[idx + 1].kind != SqlTokKind::Comma &&
                    toks[idx + 1].kind != SqlTokKind::RParen && toks[idx + 1].kind != SqlTokKind::Semicolon) {
                    pushToken(toks[idx + 1].hadNewlineBefore ? arena.hardline() : arena.text(" "), nullptr);
                }
                ++idx;
                continue;
            }

            // 主子句（SELECT / FROM / LEFT JOIN / WHERE / GROUP BY / ORDER BY ...）起新行并接缩进体
            if (startsClauseBreak()) {
                flushClause();
                if (!out.empty()) out.push_back(arena.hardline());
                std::string clauseKw = formatSqlWord(t, sqlOpts);
                ++idx;
                const std::string up = toUpperAscii(t.text);
                if (isCompoundStartUpper(up) && idx < toks.size() && asciiEqIgnoreCase(toks[idx].text, "BY")) {
                    clauseKw.push_back(' ');
                    clauseKw.append(formatSqlWord(toks[idx], sqlOpts));
                    ++idx;
                } else if (isJoinModifierUpper(up)) {
                    if (idx < toks.size() && asciiEqIgnoreCase(toks[idx].text, "OUTER")) {
                        clauseKw.push_back(' ');
                        clauseKw.append(formatSqlWord(toks[idx], sqlOpts));
                        ++idx;
                    }
                    if (idx < toks.size() && asciiEqIgnoreCase(toks[idx].text, "JOIN")) {
                        clauseKw.push_back(' ');
                        clauseKw.append(formatSqlWord(toks[idx], sqlOpts));
                        ++idx;
                    }
                }
                out.push_back(arena.text(clauseKw));
                prevPrinted = &t;
                inClauseBody = true;
                // 若下个记号非立即结束，子句头部后给一个可折行空白
                if (idx < toks.size() && toks[idx].kind != SqlTokKind::Semicolon &&
                    toks[idx].kind != SqlTokKind::RParen && toks[idx].kind != SqlTokKind::LineComment) {
                    clauseTail.push_back(insideParen ? arena.line() : arena.text(" "));
                }
                continue;
            }

            // 括号子块（函数调用 vs 子查询 / IN 列表）
            if (t.kind == SqlTokKind::LParen) {
                const bool callLike = (prevPrinted != nullptr && isFunctionCallOpenParen(prevPrinted) &&
                                       prevPrinted->kind != SqlTokKind::ReservedMajor &&
                                       !asciiEqIgnoreCase(prevPrinted->text, "AND") &&
                                       !asciiEqIgnoreCase(prevPrinted->text, "OR") &&
                                       !asciiEqIgnoreCase(prevPrinted->text, "IN"));
                if (!callLike && prevPrinted && prevPrinted->kind != SqlTokKind::LParen &&
                    (!inClauseBody || clauseTail.size() > 1)) {
                    pushToken(arena.text(" "), nullptr);
                }
                ++idx;
                const bool subSelect = (idx < toks.size() && asciiEqIgnoreCase(toks[idx].text, "SELECT")) ||
                                       (idx < toks.size() && asciiEqIgnoreCase(toks[idx].text, "WITH"));
                const DocId inner = formatSeq(true, true);
                const SqlTok* closeTok = &t;
                if (idx < toks.size() && toks[idx].kind == SqlTokKind::RParen) {
                    closeTok = &toks[idx++];
                }
                DocId parenDoc = kInvalidDoc;
                if (subSelect) {
                    parenDoc = arena.concat({
                        arena.text("("),
                        arena.indent(arena.concat({ arena.hardline(), inner })),
                        arena.hardline(),
                        arena.text(")"),
                    });
                } else {
                    parenDoc = arena.group(arena.concat({
                        arena.text("("),
                        arena.indent(arena.concat({ arena.softline(), inner })),
                        arena.softline(),
                        arena.text(")"),
                    }));
                }
                pushToken(parenDoc, closeTok);
                continue;
            }

            if (t.kind == SqlTokKind::Comma) {
                pushToken(arena.text(","), &t);
                ++idx;
                if (idx < toks.size() && toks[idx].kind == SqlTokKind::LineComment && toks[idx].line == t.line) {
                    pushToken(arena.lineSuffix(arena.text(" " + toks[idx].text)), nullptr);
                    ++idx;
                }
                if (idx < toks.size() && toks[idx].kind != SqlTokKind::RParen) {
                    pushToken(arena.line(), nullptr);
                }
                continue;
            }

            if (t.kind == SqlTokKind::Dot) {
                pushToken(arena.text("."), &t);
                ++idx;
                continue;
            }

            // AND / OR / ON 等子句内折行关键字
            const std::string upWord = toUpperAscii(t.text);
            if (inClauseBody && (upWord == "AND" || upWord == "OR") && !clauseTail.empty()) {
                pushToken(arena.line(), nullptr);
                pushToken(arena.text(formatSqlWord(t, sqlOpts)), &t);
                ++idx;
                continue;
            }

            auto isCompactArrow = [](const SqlTok& tk) {
                return tk.kind == SqlTokKind::Operator &&
                       (tk.text == "::" || tk.text == "->" || tk.text == "->>" ||
                        tk.text == "#>" || tk.text == "#>>");
            };
            const bool needSpace = prevPrinted != nullptr &&
                                   prevPrinted->kind != SqlTokKind::LParen &&
                                   prevPrinted->kind != SqlTokKind::Dot &&
                                   prevPrinted->kind != SqlTokKind::Comma &&
                                   !(!inClauseBody && out.empty()) &&
                                   !(inClauseBody && clauseTail.size() <= 1);
            if (needSpace && !isCompactArrow(t) && !isCompactArrow(*prevPrinted)) {
                pushToken(arena.text(" "), nullptr);
            }
            pushToken(arena.text(formatSqlWord(t, sqlOpts)), &t);
            ++idx;
        }

        flushClause();
        return arena.concatVec(out);
    }
};

}  // namespace

FormatResult formatSql(std::string_view text, const FormatOptions& opts) {
    const std::string norm = normalizeLf(stripUtf8Bom(text));
    std::vector<SqlTok> toks;
    FormatResult err;
    if (!lexSql(norm, opts.sql, toks, err)) return err;

    // 校验括号严格平衡
    int depth = 0;
    for (const auto& t : toks) {
        if (t.kind == SqlTokKind::LParen) {
            ++depth;
        } else if (t.kind == SqlTokKind::RParen) {
            --depth;
            if (depth < 0) {
                return makeErrorAt(norm, t.start, "Unmatched closing ')' in SQL");
            }
        }
    }
    if (depth > 0) {
        for (auto it = toks.rbegin(); it != toks.rend(); ++it) {
            if (it->kind == SqlTokKind::LParen) {
                return makeErrorAt(norm, it->start, "Unclosed '(' in SQL");
            }
        }
    }

    if (toks.empty()) return { true, "", 0, 0, {} };

    DocArena arena(norm.size() * 3 + 64);
    SqlFmt fmt{ arena, norm, toks, opts.sql, 0 };
    const DocId body = fmt.formatSeq(false, false);
    const DocId root = arena.concat({ body, arena.hardline() });

    FormatResult res;
    res.ok = true;
    res.formatted = printDoc(arena, root, opts, text);
    return res;
}

}  // namespace el::format::detail
