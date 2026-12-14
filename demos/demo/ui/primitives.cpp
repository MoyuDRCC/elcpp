// demo 通用原语实现。
#include "ui/primitives.h"

#include <cstdint>
#include <cstring>
#include <cwctype>
#include <memory>

namespace demo {

std::wstring widen(const char* text) {
    if (!text) return {};
    const size_t len = std::strlen(text);
    if (len == 0) return {};
    std::wstring out;
    out.reserve(len);
    size_t i = 0;
    while (i < len) {
        uint32_t cp = 0;
        const unsigned char b0 = static_cast<unsigned char>(text[i]);
        if (b0 < 0x80u) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < len) {
            cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < len) {
            cp = ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < len) {
            cp = ((b0 & 0x07u) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            i += 4;
        } else {
            cp = 0xFFFDu;
            i += 1;
        }
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp <= 0xFFFFu) {
                out.push_back(static_cast<wchar_t>(cp));
            } else {
                cp -= 0x10000u;
                out.push_back(static_cast<wchar_t>(0xD800u | (cp >> 10)));
                out.push_back(static_cast<wchar_t>(0xDC00u | (cp & 0x3FFu)));
            }
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

std::wstring trimCode(const char* text) {
    std::wstring s = widen(text);
    while (!s.empty() && (s.front() == L'\r' || s.front() == L'\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ')) s.pop_back();
    return s;
}

bool containsIgnoreCase(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty()) return true;
    if (needle.size() > hay.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && std::towlower(hay[i + k]) == std::towlower(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

FontSpec makeFont(TokenId sizeTok, int weight, float lineH) {
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(sizeTok);
    f.weight = weight;
    f.lineHeight = lineH;
    return f;
}

FontSpec makeMono(float size, float lineH) {
    FontSpec f = Tok::font(Tk::kFontBase);
    f.family = Theme::current().internFamily(Tok::text(Tk::kFontFamilyMono));
    f.size = size;
    f.lineHeight = lineH;
    return f;
}

void StyledText(std::wstring_view text, FontSpec font, TokenId color, Modifier m, Align align, int maxLines) {
    Text(TextProps{ text, Tk::kFontBase, color, maxLines, maxLines == 1, maxLines != 1, align, &font }, m);
}

namespace {

struct HairlineVisual : VisualBase {
    Color color;
};

Size measureHairlineH(const void*, const Constraints& c) {
    return { isFinite(c.maxW) ? c.maxW : 0.f, 1.f };
}

void drawHairlineH(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const HairlineVisual*>(raw);
    c.fillRect(v.bounds, v.color);
}

}  // namespace

void HairlineH(TokenId color) {
    auto v = std::make_shared<HairlineVisual>();
    v->color = Tok::color(color);
    EmitSpec spec;
    spec.kind = ComponentKind::Divider;
    spec.visual = v;
    spec.measure = measureHairlineH;
    spec.draw = drawHairlineH;
    spec.hitTestable = false;
    Emit(spec, Mod());
}

void HairlineV(TokenId color, float height) {
    Modifier m = Mod().fixedWidth(1.f).background(Tok::color(color));
    if (height > 0.f) m.fixedHeight(height);
    Box(m);
}

}  // namespace demo
