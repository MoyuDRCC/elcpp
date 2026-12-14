// SQL 多方言词法器：覆盖 Standard / MySQL / Oracle / PostgreSQL 引号规则、参数与透传块识别。
#include "fmt_sql_internal.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace el::format::detail {

namespace {

bool isSqlIdentStart(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalpha(u) || c == '_' || u >= 0x80u;
}

bool isSqlIdentBody(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '_' || c == '$' || u >= 0x80u;
}

const std::unordered_set<std::string_view>& majorClausesSingle() {
    static const std::unordered_set<std::string_view> kSet = {
        "SELECT", "FROM", "WHERE", "HAVING", "LIMIT", "OFFSET", "VALUES", "SET",
        "RETURNING", "JOIN", "USING", "INTO", "UPDATE", "DELETE", "INSERT",
        "CREATE", "ALTER", "DROP", "WITH", "UNION", "INTERSECT", "EXCEPT",
    };
    return kSet;
}

const std::unordered_set<std::string_view>& inlineReservedWords() {
    static const std::unordered_set<std::string_view> kSet = {
        "DISTINCT", "ALL", "AS", "ON", "AND", "OR", "NOT", "IN", "IS", "NULL", "TRUE", "FALSE",
        "LIKE", "ILIKE", "BETWEEN", "EXISTS", "ANY", "SOME", "CASE", "WHEN", "THEN", "ELSE", "END",
        "INNER", "LEFT", "RIGHT", "FULL", "OUTER", "CROSS", "NATURAL", "GROUP", "ORDER", "BY",
        "ASC", "DESC", "NULLS", "FIRST", "LAST", "OVER", "PARTITION", "ROWS", "RANGE",
        "TABLE", "INDEX", "VIEW", "IF", "DEFAULT", "PRIMARY", "KEY", "FOREIGN", "REFERENCES",
        "CONSTRAINT", "UNIQUE", "CHECK", "AUTO_INCREMENT", "RETURNING", "CONFLICT", "DO", "NOTHING",
        "COUNT", "SUM", "AVG", "MIN", "MAX", "COALESCE", "CAST",
    };
    return kSet;
}

}  // namespace

bool lexSql(std::string_view src, const SqlFormatOptions& opts,
            std::vector<SqlTok>& outTokens, FormatResult& outErr) {
    outTokens.clear();
    const size_t n = src.size();
    size_t pos = 0;
    int line = 1;
    bool pendingNl = false;

    auto advancePos = [&](size_t to) {
        while (pos < to) {
            if (src[pos] == '\n') ++line;
            ++pos;
        }
    };

    while (pos < n) {
        const char c = src[pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (c == '\n') {
                ++line;
                pendingNl = true;
            }
            ++pos;
            continue;
        }

        // 1. 优先匹配自定义透传区块（如 <% ... %> 等模板块）
        bool matchedPassthrough = false;
        for (const auto& delim : opts.passthroughDelimiters) {
            if (delim.first.empty() || delim.second.empty()) continue;
            if (src.substr(pos).starts_with(delim.first)) {
                const size_t endPos = src.find(delim.second, pos + delim.first.size());
                if (endPos == std::string_view::npos) {
                    outErr = makeErrorAt(src, pos, "Unterminated SQL passthrough block '" + delim.first + "'");
                    return false;
                }
                const size_t fullEnd = endPos + delim.second.size();
                outTokens.push_back(SqlTok{ SqlTokKind::Passthrough,
                                            std::string(src.substr(pos, fullEnd - pos)), pos, line, pendingNl });
                pendingNl = false;
                advancePos(fullEnd);
                matchedPassthrough = true;
                break;
            }
        }
        if (matchedPassthrough) continue;

        // 2. 自定义参数定界符（如 ${param} / #{param}）
        bool matchedCustomParam = false;
        for (const auto& delim : opts.customParamDelimiters) {
            if (delim.first.empty() || delim.second.empty()) continue;
            if (src.substr(pos).starts_with(delim.first)) {
                const size_t endPos = src.find(delim.second, pos + delim.first.size());
                if (endPos == std::string_view::npos) {
                    outErr = makeErrorAt(src, pos, "Unterminated SQL custom parameter '" + delim.first + "'");
                    return false;
                }
                const size_t fullEnd = endPos + delim.second.size();
                outTokens.push_back(SqlTok{ SqlTokKind::Param,
                                            std::string(src.substr(pos, fullEnd - pos)), pos, line, pendingNl });
                pendingNl = false;
                advancePos(fullEnd);
                matchedCustomParam = true;
                break;
            }
        }
        if (matchedCustomParam) continue;

        // 3. 注释（-- / # / /* ... */）
        if ((c == '-' && pos + 1 < n && src[pos + 1] == '-') ||
            (c == '#' && opts.dialect == SqlDialect::MySQL)) {
            const size_t st = pos;
            while (pos < n && src[pos] != '\n' && src[pos] != '\r') ++pos;
            outTokens.push_back(SqlTok{ SqlTokKind::LineComment,
                                        std::string(src.substr(st, pos - st)), st, line, pendingNl });
            pendingNl = false;
            continue;
        }
        if (c == '/' && pos + 1 < n && src[pos + 1] == '*') {
            const size_t st = pos;
            const int stLine = line;
            pos += 2;
            bool closed = false;
            while (pos + 1 < n) {
                if (src[pos] == '\n') ++line;
                if (src[pos] == '*' && src[pos + 1] == '/') {
                    pos += 2;
                    closed = true;
                    break;
                }
                ++pos;
            }
            if (!closed) {
                outErr = makeErrorAt(src, st, "Unterminated SQL block comment '/*'");
                return false;
            }
            outTokens.push_back(SqlTok{ SqlTokKind::BlockComment,
                                        std::string(src.substr(st, pos - st)), st, stLine, pendingNl });
            pendingNl = false;
            continue;
        }

        // 4. PostgreSQL $$...$$ / $tag$...$tag$ 美元引号字符串
        if (opts.dialect == SqlDialect::PostgreSQL && c == '$') {
            size_t tagEnd = pos + 1;
            while (tagEnd < n && (isSqlIdentBody(src[tagEnd]) && src[tagEnd] != '$')) ++tagEnd;
            if (tagEnd < n && src[tagEnd] == '$') {
                const std::string_view delim = src.substr(pos, tagEnd - pos + 1);
                const size_t closePos = src.find(delim, tagEnd + 1);
                if (closePos == std::string_view::npos) {
                    outErr = makeErrorAt(src, pos, "Unterminated PostgreSQL dollar-quoted string");
                    return false;
                }
                const size_t fullEnd = closePos + delim.size();
                outTokens.push_back(SqlTok{ SqlTokKind::String,
                                            std::string(src.substr(pos, fullEnd - pos)), pos, line, pendingNl });
                pendingNl = false;
                advancePos(fullEnd);
                continue;
            }
        }

        // 5. 字符串（含 N'...' / E'...' / X'...' / B'...' 前缀字面量）与转义标识符
        const char lc = asciiLower(c);
        const bool isPrefixedQuote =
            (lc == 'n' || lc == 'e' || lc == 'x' || lc == 'b') && pos + 1 < n && src[pos + 1] == '\'';
        if (c == '\'' || c == '"' || c == '`' || isPrefixedQuote) {
            const size_t st = pos;
            const int stLine = line;
            if (isPrefixedQuote) ++pos;
            const char q = src[pos++];
            const bool allowBackslash = (opts.dialect == SqlDialect::MySQL) || (isPrefixedQuote && lc == 'e');
            bool closed = false;
            while (pos < n) {
                const char sc = src[pos++];
                if (sc == '\n') ++line;
                if (sc == '\\' && allowBackslash && pos < n) {
                    if (src[pos] == '\n') ++line;
                    ++pos;
                    continue;
                }
                if (sc == q) {
                    if (pos < n && src[pos] == q) {
                        ++pos;
                        continue;
                    }
                    closed = true;
                    break;
                }
            }
            if (!closed) {
                outErr = makeErrorAt(src, st, std::string("Unterminated SQL quoted literal starting with ") + q);
                return false;
            }
            outTokens.push_back(SqlTok{ SqlTokKind::String,
                                        std::string(src.substr(st, pos - st)), st, stLine, pendingNl });
            pendingNl = false;
            continue;
        }
        if (c == '[') {
            const size_t st = pos++;
            const int stLine = line;
            const size_t closePos = src.find(']', pos);
            if (closePos == std::string_view::npos) {
                outErr = makeErrorAt(src, st, "Unterminated bracket identifier '['");
                return false;
            }
            for (size_t k = pos; k < closePos; ++k) {
                if (src[k] == '\n') ++line;
            }
            pos = closePos + 1;
            outTokens.push_back(SqlTok{ SqlTokKind::String,
                                        std::string(src.substr(st, pos - st)), st, stLine, pendingNl });
            pendingNl = false;
            continue;
        }

        // 6. 命名参数（如 :id / @user / $1），优先于 ':' 单字符运算符检查
        bool matchedNamedParam = false;
        for (const auto& prefix : opts.namedParamPrefixes) {
            if (prefix.empty() || !src.substr(pos).starts_with(prefix)) continue;
            const size_t afterPrefix = pos + prefix.size();
            if (afterPrefix < n && (isSqlIdentBody(src[afterPrefix]) || std::isdigit(static_cast<unsigned char>(src[afterPrefix])))) {
                const size_t st = pos;
                pos = afterPrefix;
                while (pos < n && isSqlIdentBody(src[pos])) ++pos;
                outTokens.push_back(SqlTok{ SqlTokKind::Param,
                                            std::string(src.substr(st, pos - st)), st, line, pendingNl });
                pendingNl = false;
                matchedNamedParam = true;
                break;
            }
        }
        if (matchedNamedParam) continue;
        if (opts.dialect == SqlDialect::PostgreSQL && c == '$' && pos + 1 < n &&
            std::isdigit(static_cast<unsigned char>(src[pos + 1]))) {
            const size_t st = pos++;
            while (pos < n && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
            outTokens.push_back(SqlTok{ SqlTokKind::Param, std::string(src.substr(st, pos - st)),
                                        st, line, pendingNl });
            pendingNl = false;
            continue;
        }
        if (c == '?') {
            outTokens.push_back(SqlTok{ SqlTokKind::Param, "?", pos, line, pendingNl });
            pendingNl = false;
            ++pos;
            continue;
        }

        // 7. 分隔符与括号
        if (c == '(') { outTokens.push_back({ SqlTokKind::LParen, "(", pos++, line, pendingNl }); pendingNl = false; continue; }
        if (c == ')') { outTokens.push_back({ SqlTokKind::RParen, ")", pos++, line, pendingNl }); pendingNl = false; continue; }
        if (c == ',') { outTokens.push_back({ SqlTokKind::Comma, ",", pos++, line, pendingNl }); pendingNl = false; continue; }
        if (c == ';') { outTokens.push_back({ SqlTokKind::Semicolon, ";", pos++, line, pendingNl }); pendingNl = false; continue; }
        if (c == '.') { outTokens.push_back({ SqlTokKind::Dot, ".", pos++, line, pendingNl }); pendingNl = false; continue; }

        // 8. 数字（含科学计数法 1e-5 / 1.5E+3）
        if (std::isdigit(static_cast<unsigned char>(c))) {
            const size_t st = pos++;
            while (pos < n) {
                const char nc = src[pos];
                if (std::isalnum(static_cast<unsigned char>(nc)) || nc == '.') {
                    if ((nc == 'e' || nc == 'E') && pos + 1 < n && (src[pos + 1] == '+' || src[pos + 1] == '-')) {
                        pos += 2;
                        continue;
                    }
                    ++pos;
                } else {
                    break;
                }
            }
            outTokens.push_back(SqlTok{ SqlTokKind::Number, std::string(src.substr(st, pos - st)), st, line, pendingNl });
            pendingNl = false;
            continue;
        }

        // 9. 标识符与 SQL 关键字
        if (isSqlIdentStart(c)) {
            const size_t st = pos++;
            while (pos < n && isSqlIdentBody(src[pos])) ++pos;
            const std::string_view raw = src.substr(st, pos - st);
            const std::string upper = toUpperAscii(raw);
            SqlTokKind k = SqlTokKind::Word;
            if (majorClausesSingle().count(upper)) k = SqlTokKind::ReservedMajor;
            else if (inlineReservedWords().count(upper)) k = SqlTokKind::ReservedInline;
            outTokens.push_back(SqlTok{ k, std::string(raw), st, line, pendingNl });
            pendingNl = false;
            continue;
        }

        // 10. 多字符运算符（||, ::, <>, !=, <=, >=, ->>, #>>, :=）
        static constexpr const char* kMultiOps[] = { "->>", "#>>", "->", "#>", "<>", "!=", "<=", ">=", "||", "::", ":=", "=>" };
        bool matchedOp = false;
        for (const char* op : kMultiOps) {
            const std::string_view sv(op);
            if (src.substr(pos).starts_with(sv)) {
                outTokens.push_back(SqlTok{ SqlTokKind::Operator, std::string(sv), pos, line, pendingNl });
                pendingNl = false;
                pos += sv.size();
                matchedOp = true;
                break;
            }
        }
        if (matchedOp) continue;

        outTokens.push_back(SqlTok{ SqlTokKind::Operator, std::string(1, c), pos++, line, pendingNl });
        pendingNl = false;
    }

    return true;
}

}  // namespace el::format::detail
