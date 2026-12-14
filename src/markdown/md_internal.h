// el_markdown 内部公共工具：字符分类、哈希、HTML 实体解码、颜色解析与子解析器声明。
#pragma once

#include "el/markdown/document.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::markdown::detail {

inline wchar_t asciiLower(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}

inline bool isAsciiSpace(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

inline bool isAsciiAlnum(wchar_t c) {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

inline bool isAsciiAlpha(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

inline bool isAsciiDigit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

inline bool isAsciiPunct(wchar_t c) {
    return (c >= 0x21 && c <= 0x2F) || (c >= 0x3A && c <= 0x40) ||
           (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E);
}

inline bool isCjkCodepoint(uint32_t cp) {
    return (cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu) ||
           (cp >= 0x3000u && cp <= 0x30FFu) || (cp >= 0xFF00u && cp <= 0xFFEFu) ||
           (cp >= 0xAC00u && cp <= 0xD7AFu);
}

inline std::wstring toLowerAscii(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) out.push_back(asciiLower(c));
    return out;
}

inline std::wstring_view trimSpaces(std::wstring_view s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == L' ' || s[b] == L'\t')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t' || s[e - 1] == L'\r')) --e;
    return s.substr(b, e - b);
}

inline std::wstring_view trimAllSpace(std::wstring_view s) {
    size_t b = 0;
    while (b < s.size() && isAsciiSpace(s[b])) ++b;
    size_t e = s.size();
    while (e > b && isAsciiSpace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

inline uint64_t fnvMix(uint64_t h, uint64_t v) {
    h ^= v;
    return h * 1099511628211ull;
}

inline uint64_t hashWide(std::wstring_view s, uint64_t seed = 14695981039346656037ull) {
    uint64_t h = seed;
    for (wchar_t c : s) h = fnvMix(h, static_cast<uint64_t>(c));
    return h;
}

std::wstring normalizeLinkLabel(std::wstring_view raw);
std::wstring decodeHtmlEntities(std::wstring_view s);
Color parseCssColor(std::wstring_view s);

struct BlockParseContext {
    const ParseOptions& opt;
    const std::unordered_map<std::wstring, MdLinkDef>& linkDefs;
    size_t baseOffset = 0;
    size_t totalSourceLength = 0;
    size_t blockCount = 0;
    uint64_t nextStableId = 1;
    bool truncated = false;
};

// 扫描引用式链接定义 [label]: url "title"
void scanLinkDefinitions(std::wstring_view src, std::unordered_map<std::wstring, MdLinkDef>& out);

// 解析文本块范围到顶层块列表
void parseBlocks(std::wstring_view src, size_t baseOffset, int depth, BlockParseContext& ctx,
                 std::vector<std::shared_ptr<const MdBlock>>& out);

// 解析行内文本为 MdInline 序列（allowAutoClose 仅对文档最末未闭合块生效）
void parseInlines(std::wstring_view text, size_t baseOffset, const ParseOptions& opt,
                  const std::unordered_map<std::wstring, MdLinkDef>& linkDefs,
                  std::vector<MdInline>& out, bool allowAutoClose = false);

}  // namespace el::markdown::detail
