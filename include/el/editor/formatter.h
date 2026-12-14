// el_editor 文档格式化注册表契约（与 el_format 解耦，支持上层自定义注入任意语言格式化实现）。
#pragma once

#include "el/editor/document.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace el::editor {

struct DocumentFormatRequest {
    std::string_view utf8Text;
    std::string_view language;
    std::string_view profile;
    int tabSize = 4;
    LineEnding lineEnding = LineEnding::LF;
};

struct DocumentFormatResult {
    bool ok = false;
    std::string formattedUtf8;
    std::string errorMessage;
};

using DocumentFormatterFn = std::function<DocumentFormatResult(const DocumentFormatRequest&)>;

// 注册格式化器（key 可为语言名如 "json" / "sql"，或自定义 profile 如 "mysql-report"）
void RegisterDocumentFormatter(std::string_view key, DocumentFormatterFn fn);
bool HasDocumentFormatter(std::string_view key);
DocumentFormatResult FormatDocumentText(const DocumentFormatRequest& req);

// 与 Prettier formatWithCursor 同源的非空白 UTF-8 字符索引映射：统计原文光标前非空白数，在结果中向前定位
size_t mapCursorByNonWhitespace(std::string_view beforeUtf8, size_t beforeByteOffset, std::string_view afterUtf8);

}  // namespace el::editor
