// header-only 零耦合桥接：将 el_format 内置多语言格式化器注入 el_editor 注册表。
// 仅在同时启用 EL_ENABLE_FORMAT 与 EL_ENABLE_EDITOR 时由上层显式包含，el_format 静态库保持零 el_editor 依赖。
#pragma once

#include "el/editor/formatter.h"
#include "el/format/formatter.h"

namespace el::format {

inline void registerAllWithEditor(const FormatOptions& baseOptions = {}) {
    static constexpr const char* kBuiltinFmtLangs[] = {
        "json", "jsonc", "xml", "sql", "mysql", "postgres", "postgresql", "oracle",
        "css", "scss", "html", "vue", "sfc", "js", "javascript", "ts", "typescript", "java",
    };
    for (const char* lang : kBuiltinFmtLangs) {
        std::string key(lang);
        el::editor::RegisterDocumentFormatter(
            key, [key, baseOptions](const el::editor::DocumentFormatRequest& req)
                     -> el::editor::DocumentFormatResult {
                FormatOptions opts = baseOptions;
                opts.tabWidth = req.tabSize > 0 ? req.tabSize : baseOptions.tabWidth;
                opts.endOfLine = (req.lineEnding == el::editor::LineEnding::CRLF) ? EndOfLine::CRLF
                                                                                   : EndOfLine::LF;
                // 始终按命中注册表的 key 分发，确保 formatProfile 覆盖（如 sql->mysql / plaintext->json）生效
                const FormatResult r = formatDocument(key, req.utf8Text, opts);
                el::editor::DocumentFormatResult out;
                out.ok = r.ok;
                out.formattedUtf8 = r.formatted;
                if (!r.ok && r.errorLine > 0) {
                    out.errorMessage = "L" + std::to_string(r.errorLine) + ":C" + std::to_string(r.errorCol) +
                                       " " + r.errorMessage;
                } else {
                    out.errorMessage = r.errorMessage;
                }
                return out;
            });
    }
}

}  // namespace el::format
