// el_format 内部共享接口与轻量字符串/行列定位辅助（零平台头、零 el_editor、零 RTTI）。
#pragma once

#include "el/format/doc.h"
#include "el/format/formatter.h"

#include <cctype>
#include <string_view>

namespace el::format::detail {

inline char asciiLower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline char asciiUpper(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

inline bool asciiEqIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

inline std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(asciiLower(c));
    return out;
}

inline std::string toUpperAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(asciiUpper(c));
    return out;
}

inline std::string_view trimAscii(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

inline void lineColForOffset(std::string_view src, size_t byteOff, int& outLine, int& outCol) {
    const size_t limit = byteOff < src.size() ? byteOff : src.size();
    int line = 1;
    int col = 1;
    for (size_t i = 0; i < limit; ++i) {
        if (src[i] == '\n') {
            ++line;
            col = 1;
        } else if (src[i] != '\r') {
            ++col;
        }
    }
    outLine = line;
    outCol = col;
}

inline FormatResult makeErrorAt(std::string_view src, size_t offset, std::string msg) {
    FormatResult r;
    r.ok = false;
    lineColForOffset(src, offset, r.errorLine, r.errorCol);
    r.errorMessage = std::move(msg);
    return r;
}

// 统一将换行归一化为 '\n' 以便解析阶段产生一致行号与结构
inline std::string normalizeLf(std::string_view src) {
    std::string out;
    out.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        if (src[i] == '\r') {
            if (i + 1 < src.size() && src[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else {
            out.push_back(src[i]);
        }
    }
    return out;
}

inline std::string_view stripUtf8Bom(std::string_view s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    return s;
}

// 估算 UTF-8 字符串显示列宽（ASCII 1 列，全角/CJK 2 列，组合附加符号 0 列）
inline int utf8DisplayWidth(std::string_view s) {
    int cols = 0;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        if (b < 0x80u) {
            if (b != '\r' && b != '\n') ++cols;
            ++i;
            continue;
        }
        uint32_t cp = 0;
        size_t len = 1;
        if ((b & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            cp = ((b & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
            len = 2;
        } else if ((b & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            cp = ((b & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
            len = 3;
        } else if ((b & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            cp = ((b & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
            len = 4;
        } else {
            ++cols;
            ++i;
            continue;
        }
        i += len;
        if (cp >= 0x0300u && cp <= 0x036Fu) continue;
        const bool wide =
            (cp >= 0x1100u && cp <= 0x115Fu) || (cp >= 0x2E80u && cp <= 0x9FFFu) ||
            (cp >= 0xAC00u && cp <= 0xD7AFu) || (cp >= 0xF900u && cp <= 0xFAFFu) ||
            (cp >= 0xFE10u && cp <= 0xFE6Fu) || (cp >= 0xFF00u && cp <= 0xFF60u) ||
            (cp >= 0xFFE0u && cp <= 0xFFE6u) || (cp >= 0x20000u && cp <= 0x3FFFDu);
        cols += wide ? 2 : 1;
    }
    return cols;
}

// 各内置语言格式化前端入口
FormatResult formatJson(std::string_view text, const FormatOptions& opts, bool allowComments);
FormatResult formatXml(std::string_view text, const FormatOptions& opts);
FormatResult formatSql(std::string_view text, const FormatOptions& opts);
FormatResult formatCss(std::string_view text, const FormatOptions& opts, bool isScss);
FormatResult formatHtml(std::string_view text, const FormatOptions& opts, bool isVueSfc);
FormatResult formatJs(std::string_view text, const FormatOptions& opts, bool isTypeScript);
FormatResult formatJava(std::string_view text, const FormatOptions& opts);

}  // namespace el::format::detail
