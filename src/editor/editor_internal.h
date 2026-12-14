// el_editor 内部辅助：UTF-8 解码/边界判定、单调时钟与轻量字符串哈希（零平台头、零 RTTI）。
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace el::editor::detail {

inline double monotonicMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

inline bool isUtf8Cont(unsigned char b) {
    return (b & 0xC0u) == 0x80u;
}

inline size_t utf8CharLen(unsigned char lead) {
    if (lead < 0x80u) return 1;
    if ((lead & 0xE0u) == 0xC0u) return 2;
    if ((lead & 0xF0u) == 0xE0u) return 3;
    if ((lead & 0xF8u) == 0xF0u) return 4;
    return 1;
}

inline uint32_t decodeUtf8(std::string_view s, size_t pos, size_t* outLen = nullptr) {
    if (pos >= s.size()) {
        if (outLen) *outLen = 0;
        return 0;
    }
    const unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80u) {
        if (outLen) *outLen = 1;
        return b0;
    }
    const size_t len = utf8CharLen(b0);
    if (len == 1 || pos + len > s.size()) {
        if (outLen) *outLen = 1;
        return 0xFFFDu;
    }
    if (len == 2) {
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1Fu) << 6) | static_cast<uint32_t>(b1 & 0x3Fu);
        if (!isUtf8Cont(b1) || cp < 0x80u) {
            if (outLen) *outLen = 1;
            return 0xFFFDu;
        }
        if (outLen) *outLen = 2;
        return cp;
    }
    if (len == 3) {
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        const unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
        const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
                            (static_cast<uint32_t>(b1 & 0x3Fu) << 6) |
                            static_cast<uint32_t>(b2 & 0x3Fu);
        if (!isUtf8Cont(b1) || !isUtf8Cont(b2) || cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            if (outLen) *outLen = 1;
            return 0xFFFDu;
        }
        if (outLen) *outLen = 3;
        return cp;
    }
    const unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
    const unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
    const unsigned char b3 = static_cast<unsigned char>(s[pos + 3]);
    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07u) << 18) |
                        (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
                        (static_cast<uint32_t>(b2 & 0x3Fu) << 6) |
                        static_cast<uint32_t>(b3 & 0x3Fu);
    if (!isUtf8Cont(b1) || !isUtf8Cont(b2) || !isUtf8Cont(b3) || cp < 0x10000u || cp > 0x10FFFFu) {
        if (outLen) *outLen = 1;
        return 0xFFFDu;
    }
    if (outLen) *outLen = 4;
    return cp;
}

inline size_t clampUtf8BoundaryInStr(std::string_view s, size_t pos) {
    if (pos >= s.size()) return s.size();
    if (!isUtf8Cont(static_cast<unsigned char>(s[pos]))) return pos;
    // 最多向前探 3 个续字节寻找多字节前导字节；若前导字节无法完整解码覆盖 pos，则 pos 自身为孤立非法字节边界
    size_t start = pos;
    size_t back = 0;
    while (start > 0 && back < 3 && isUtf8Cont(static_cast<unsigned char>(s[start]))) {
        --start;
        ++back;
    }
    if (!isUtf8Cont(static_cast<unsigned char>(s[start]))) {
        size_t seqLen = 0;
        decodeUtf8(s, start, &seqLen);
        if (start + seqLen > pos) return start;
    }
    return pos;
}

inline size_t prevUtf8InStr(std::string_view s, size_t pos) {
    if (pos == 0) return 0;
    if (pos > s.size()) pos = s.size();
    return clampUtf8BoundaryInStr(s, pos - 1);
}

inline size_t nextUtf8InStr(std::string_view s, size_t pos) {
    if (pos >= s.size()) return s.size();
    size_t len = 0;
    decodeUtf8(s, pos, &len);
    return pos + (len > 0 ? len : 1);
}

inline char asciiLowerChar(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool asciiEqualsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLowerChar(a[i]) != asciiLowerChar(b[i])) return false;
    }
    return true;
}

inline uint64_t fnv1a64(std::string_view s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

inline std::string normalizeNewlines(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (size_t i = 0; i < utf8.size(); ++i) {
        const char c = utf8[i];
        if (c == '\r') {
            if (i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace el::editor::detail

namespace el::editor {
struct LanguageDef;
struct LineLexerState;
struct TokenSpan;
namespace detail {
void tokenizeSingleLanguageLine(const LanguageDef& lang, std::string_view text, LineLexerState& state,
                              std::vector<TokenSpan>& outSpans);
void tokenizeLineWithEmbedded(const LanguageDef& host, std::string_view text, LineLexerState& state,
                              std::vector<TokenSpan>& outSpans);
}  // namespace detail
}  // namespace el::editor
