// OOXML 内部公共文本、透明哈希、XML 遍历与符号归一化辅助（供 el_ooxml / el_docx / el_pptx 共享）。
#pragma once

#include "utf.h"
#include "xml_cursor.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace el::ooxml {

// C++20 异构透明哈希与比较：支持 unordered_map<std::string, V, ...>::find(std::string_view) 零分配查找
struct TransparentStringHash {
    using is_transparent = void;
    size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
    size_t operator()(const std::string& s) const noexcept { return std::hash<std::string_view>{}(s); }
    size_t operator()(const char* s) const noexcept { return std::hash<std::string_view>{}(s); }
};

struct TransparentStringEq {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept { return a == b; }
};

inline std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

inline bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

inline bool startsWithIgnoreCaseAscii(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && equalsIgnoreCaseAscii(s.substr(0, prefix.size()), prefix);
}

// 统一流式遍历当前容器的直接子元素直至匹配 endTag；fn(tok, isEmpty) 返回 true 表示已消费 StartTag 子树
template <typename Fn>
inline void forEachXmlChild(XmlCursor& cur, std::string_view endTag, Fn&& fn) {
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::EndTag && tok.name == endTag) break;
        if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;
        const bool isEmpty = (tok.kind == XmlEventKind::EmptyTag);
        const bool consumed = fn(tok, isEmpty);
        if (!consumed && !isEmpty) cur.skipElement(tok.name);
    }
}

// 统一解析 mc:AlternateContent：优先尝试 Choice，若未产出有效内容则自动回落 Fallback
template <typename Fn>
inline void parseAlternateContent(XmlCursor& cur, Fn&& parseBranch) {
    bool choiceUsed = false;
    forEachXmlChild(cur, "AlternateContent", [&](const XmlToken& ac, bool acEmpty) {
        if (acEmpty) return false;
        if (ac.name == "Choice" && !choiceUsed) {
            choiceUsed = parseBranch("Choice");
            return true;
        }
        if (ac.name == "Fallback" && !choiceUsed) {
            (void)parseBranch("Fallback");
            return true;
        }
        return false;
    });
}

// 阿拉伯数字转罗马数字（1..3999，供 Word/PPT 编号共用）
inline std::wstring toRomanNumeral(int n, bool upper) {
    if (n <= 0 || n >= 4000) return std::to_wstring(n);
    static constexpr struct {
        int val;
        const wchar_t* u;
        const wchar_t* l;
    } kTbl[] = {
        { 1000, L"M", L"m" }, { 900, L"CM", L"cm" }, { 500, L"D", L"d" }, { 400, L"CD", L"cd" },
        { 100, L"C", L"c" },  { 90, L"XC", L"xc" },  { 50, L"L", L"l" },  { 40, L"XL", L"xl" },
        { 10, L"X", L"x" },   { 9, L"IX", L"ix" },   { 5, L"V", L"v" },   { 4, L"IV", L"iv" },
        { 1, L"I", L"i" },
    };
    std::wstring out;
    for (const auto& item : kTbl) {
        while (n >= item.val) {
            out += upper ? item.u : item.l;
            n -= item.val;
        }
    }
    return out;
}

// 统一去除首尾空白
inline std::wstring trimWideWhitespace(std::wstring_view s) {
    size_t b = 0;
    size_t e = s.size();
    auto isSp = [](wchar_t ch) { return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n'; };
    while (b < e && isSp(s[b])) ++b;
    while (e > b && isSp(s[e - 1u])) --e;
    return std::wstring(s.substr(b, e - b));
}

// 统一解析 docProps/core.xml 中的 <dc:title>
inline std::wstring extractCoreTitleXml(std::string_view coreXml) {
    XmlCursor cur(coreXml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::StartTag && tok.name == "title") {
            return trimWideWhitespace(el::detail::utf8ToWide(cur.readElementText("title", false)));
        }
    }
    return {};
}

// 统一将 Symbol / Wingdings 私有区与常用项目符号归一化为标准 Unicode，避免无该字体时显示豆腐块
inline void normalizeOfficeBulletChar(std::wstring* text, std::wstring* fontFamily) {
    if (!text || text->empty()) return;
    const bool isSymbolFont =
        fontFamily && (*fontFamily == L"Symbol" || *fontFamily == L"Wingdings" ||
                       *fontFamily == L"Wingdings 2" || *fontFamily == L"Wingdings 3" ||
                       *fontFamily == L"Webdings");
    const bool isCourierBullet =
        fontFamily && (*fontFamily == L"Courier New" || *fontFamily == L"Courier") && (*text == L"o");
    if (isCourierBullet) {
        *text = L"\u25E6";
        fontFamily->clear();
        return;
    }
    bool mapped = false;
    for (wchar_t& ch : *text) {
        switch (ch) {
            case 0xF0B7:
            case 0xF06C:
            case 0xF09F:
                ch = L'\u2022';
                mapped = true;
                break;
            case 0xF06F:
                ch = L'\u25E6';
                mapped = true;
                break;
            case 0xF0A7:
            case 0xF0A8:
            case 0xF06E:
            case 0xF071:
                ch = L'\u25AA';
                mapped = true;
                break;
            case 0xF076:
            case 0xF075:
                ch = L'\u25C6';
                mapped = true;
                break;
            case 0xF0D8:
            case 0xF0E0:
            case 0xF0F0:
                ch = L'\u27A2';
                mapped = true;
                break;
            case 0xF0FC:
                ch = L'\u2713';
                mapped = true;
                break;
            default:
                if (isSymbolFont && ch >= 0xF000 && ch <= 0xF0FF) {
                    ch = L'\u2022';
                    mapped = true;
                }
                break;
        }
    }
    if (mapped && fontFamily) fontFamily->clear();
}

}  // namespace el::ooxml
