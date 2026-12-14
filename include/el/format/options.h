// el_format 通用多语言格式化选项（纯 C++20，零 UI / 零 editor 依赖）。
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace el::format {

enum class EndOfLine : uint8_t { Auto = 0, LF, CRLF };
enum class XmlWhitespaceSensitivity : uint8_t { Strict = 0, Ignore, Preserve };
enum class HtmlWhitespaceSensitivity : uint8_t { Css = 0, Strict, Ignore };
enum class SqlKeywordCase : uint8_t { Preserve = 0, Upper, Lower };
enum class SqlDialect : uint8_t { Standard = 0, MySQL, Oracle, PostgreSQL };
enum class TrailingComma : uint8_t { None = 0, All };
enum class ArrowParens : uint8_t { Always = 0, Avoid };

struct SqlFormatOptions {
    SqlDialect dialect = SqlDialect::Standard;
    SqlKeywordCase keywordCase = SqlKeywordCase::Upper;
    // 命名参数前缀集（例如 ":", "@", "$"）
    std::vector<std::string> namedParamPrefixes{ ":", "@" };
    // 自定义成对参数定界符（如 {"${", "}"}、{"#{", "}"}），内部原样保留
    std::vector<std::pair<std::string, std::string>> customParamDelimiters{
        { "${", "}" }, { "#{", "}" }
    };
    // 透传模板块定界符（如 {"<%", "%>"} 或自定义标签），格式化期间整体遮蔽并原样还原
    std::vector<std::pair<std::string, std::string>> passthroughDelimiters{};
};

struct FormatOptions {
    int printWidth = 80;
    int tabWidth = 2;
    bool useTabs = false;
    bool singleQuote = false;
    bool semi = true;
    EndOfLine endOfLine = EndOfLine::Auto;
    TrailingComma trailingComma = TrailingComma::None;
    ArrowParens arrowParens = ArrowParens::Always;

    XmlWhitespaceSensitivity xmlWhitespaceSensitivity = XmlWhitespaceSensitivity::Strict;
    HtmlWhitespaceSensitivity htmlWhitespaceSensitivity = HtmlWhitespaceSensitivity::Css;
    bool singleAttributePerLine = false;

    SqlFormatOptions sql{};
};

}  // namespace el::format
