// el_format 通用格式化入口与可扩展注册表（支持 JSON/JSONC/XML/SQL/CSS/SCSS/HTML/Vue/JS/TS/Java 与外部注册语言）。
#pragma once

#include "el/format/options.h"

#include <functional>
#include <string>
#include <string_view>

namespace el::format {

struct FormatResult {
    bool ok = false;
    std::string formatted;
    int errorLine = 0;      // 1-based 语法错误行号（成功时为 0）
    int errorCol = 0;       // 1-based 语法错误列号
    std::string errorMessage;
};

using FormatterFn = std::function<FormatResult(std::string_view text, const FormatOptions& opts)>;

// 格式化给定语言与文档文本（支持 json/jsonc/xml/sql/css/scss/html/vue/sfc/js/ts/java 及外部注册语言）
FormatResult formatDocument(std::string_view language, std::string_view text,
                            const FormatOptions& opts = {});

// 扩展注册自定义语言格式化器（例如外部 JS/TS 或 Java 实现，亦可供 <script> 区块委托联动）
void RegisterFormatter(std::string_view language, FormatterFn fn);
bool HasFormatter(std::string_view language);

}  // namespace el::format
