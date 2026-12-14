// SQL 内部词法记号定义（供 fmt_sql_lex.cpp 与 fmt_sql_format.cpp 共用）。
#pragma once

#include "format_internal.h"

#include <cstdint>
#include <string>
#include <vector>

namespace el::format::detail {

enum class SqlTokKind : uint8_t {
    Word = 0,
    ReservedMajor,   // SELECT / FROM / WHERE / GROUP BY / ORDER BY / HAVING / UNION / JOIN / ON / SET / VALUES ...
    ReservedInline,  // AND / OR / AS / IN / IS / NOT / CASE / WHEN / THEN / ELSE / END / BY ...
    String,          // '...' / N'...' / $$...$$ / `...` / "..." / [...]
    Number,
    Param,           // :name / @var / $1 / ${foo} / #{bar}
    Passthrough,     // <% ... %> 透传原样块
    Operator,        // >=, <=, <>, !=, ::, ->>, +, *, =, ...
    Comma,
    Semicolon,
    Dot,
    LParen,
    RParen,
    LineComment,     // -- ... / # ...
    BlockComment,    // /* ... */
};

struct SqlTok {
    SqlTokKind kind = SqlTokKind::Word;
    std::string text;
    size_t start = 0;
    int line = 1;
    bool hadNewlineBefore = false;
};

bool lexSql(std::string_view src, const SqlFormatOptions& opts,
            std::vector<SqlTok>& outTokens, FormatResult& outErr);

}  // namespace el::format::detail
