// UTF-8 ↔ std::wstring 编解码：编译期按 sizeof(wchar_t) 区分 UTF-16 与 UTF-32，零 OS 依赖。
#include "utf.h"

#include <cstdint>

namespace el::detail {

namespace {

void appendCodePoint(std::wstring& out, uint32_t cp) {
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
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

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

}  // namespace

std::wstring utf8ToWide(std::string_view utf8) {
    std::wstring out;
    out.reserve(utf8.size());
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = 0;
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 < 0x80u) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
            const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
                if (cp >= 0x80u) {
                    i += 2;
                } else {
                    cp = 0xFFFDu;
                    i += 1;
                }
            } else {
                cp = 0xFFFDu;
                i += 1;
            }
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
            const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                    i += 3;
                } else {
                    cp = 0xFFFDu;
                    i += 1;
                }
            } else {
                cp = 0xFFFDu;
                i += 1;
            }
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < utf8.size()) {
            const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
            const unsigned char b3 = static_cast<unsigned char>(utf8[i + 3]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
                if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                    i += 4;
                } else {
                    cp = 0xFFFDu;
                    i += 1;
                }
            } else {
                cp = 0xFFFDu;
                i += 1;
            }
        } else {
            cp = 0xFFFDu;
            i += 1;
        }
        appendCodePoint(out, cp);
    }
    return out;
}

std::string wideToUtf8(std::wstring_view wide) {
    std::string out;
    out.reserve(wide.size());
    size_t i = 0;
    while (i < wide.size()) {
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        ++i;
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp >= 0xD800u && cp <= 0xDBFFu && i < wide.size()) {
                const uint32_t low = static_cast<uint32_t>(wide[i]);
                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    ++i;
                } else {
                    cp = 0xFFFDu;
                }
            }
        }
        appendUtf8(out, cp);
    }
    return out;
}

std::filesystem::path pathFromWide(std::wstring_view wide) {
    if constexpr (sizeof(wchar_t) == 2) {
        return std::filesystem::path(wide);
    } else {
        return std::filesystem::path(wideToUtf8(wide));
    }
}

std::filesystem::path pathFromUtf8(std::string_view utf8) {
    if constexpr (sizeof(wchar_t) == 2) {
        return std::filesystem::path(utf8ToWide(utf8));
    } else {
        return std::filesystem::path(utf8);
    }
}

}  // namespace el::detail
