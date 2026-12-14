// HTML / Vue SFC 内部 AST 定义（供 fmt_html_parse.cpp 与 fmt_html_print.cpp 共用）。
#pragma once

#include "format_internal.h"

#include <cstdint>
#include <string>
#include <vector>

namespace el::format::detail {

struct HtmlAttr {
    std::string name;
    bool hasValue = false;
    std::string rawValue;  // 含外围引号（如 "ts" 或 'app'）
};

struct HtmlNode {
    enum Kind : uint8_t {
        Element = 0,
        Text,
        Comment,
        DocType,
        RawTextElement,  // <script> / <style> / <pre> / <textarea>
    } kind = Element;

    std::string tagName;
    std::vector<HtmlAttr> attrs;
    bool selfClosing = false;
    bool isVoid = false;
    int contentStartLine = 1; // 原始文档中内容起点 1-based 行号（供子区块报错映射外层行号）
    std::string rawContent;   // Text / Comment / DocType / RawTextElement 内文
    std::vector<HtmlNode> children;
};

bool isHtmlVoidTag(std::string_view tagLower);
bool parseHtmlDocument(std::string_view src, bool isVueSfc,
                       std::vector<HtmlNode>& outRoots, FormatResult& outErr);

}  // namespace el::format::detail
