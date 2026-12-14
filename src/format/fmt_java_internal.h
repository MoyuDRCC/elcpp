// Java 格式化器内部词法与共享结构定义（零平台头、零 RTTI）。
#pragma once

#include "format_internal.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace el::format::detail {

enum class JavaTokKind : uint8_t {
    Identifier = 0,
    Keyword,
    Number,
    String,
    TextBlock,    // """ ... """
    Char,         // 'a'
    Operator,
    Punct,
    LineComment,
    BlockComment,
    Javadoc,      // /** ... */
    Eof,
};

struct JavaToken {
    JavaTokKind kind = JavaTokKind::Eof;
    std::string text;
    size_t offset = 0;
    int line = 1;
    bool hadNewlineBefore = false;
    bool blankLineBefore = false;
};

bool lexJavaTokens(std::string_view normSrc, std::vector<JavaToken>& outTokens, FormatResult& outErr);
bool isJavaKeyword(std::string_view word);

}  // namespace el::format::detail
