// JS / TS 格式化器内部词法与共享结构定义（零平台头、零 RTTI）。
#pragma once

#include "format_internal.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace el::format::detail {

enum class JsTokKind : uint8_t {
    Identifier = 0,
    Keyword,
    Number,
    String,
    TemplateNoSub,   // `abc`
    TemplateHead,    // `abc ${
    TemplateMiddle,  // } mid ${
    TemplateTail,    // } end`
    Regex,           // /pat/flags
    Operator,
    Punct,
    LineComment,
    BlockComment,
    Hashbang,
    Eof,
};

struct JsToken {
    JsTokKind kind = JsTokKind::Eof;
    std::string text;
    size_t offset = 0;
    int line = 1;
    bool hadNewlineBefore = false;
    bool blankLineBefore = false;
};

// 对已归一化为 '\n' 的 JS/TS 源码分词，严格校验字符串/模板/正则/注释与括号平衡
bool lexJsTokens(std::string_view normSrc, bool isTypeScript, std::vector<JsToken>& outTokens,
                 FormatResult& outErr);

bool isJsKeyword(std::string_view word);

}  // namespace el::format::detail
