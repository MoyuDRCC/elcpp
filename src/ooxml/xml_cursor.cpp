// 共享轻量零拷贝 XML 拉模式游标实现。
#include "xml_cursor.h"

#include <charconv>
#include <cctype>
#include <cstdlib>

namespace el::ooxml {
namespace {

bool isXmlSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

int hexVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

void appendUtf8Codepoint(std::string& dst, uint32_t cp) {
    // 过滤孤立 UTF-16 代理对码点（U+D800..U+DFFF），避免产出非法 UTF-8 字节序列
    if (cp >= 0xD800u && cp <= 0xDFFFu) return;
    if (cp <= 0x7Fu) {
        dst.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        dst.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        dst.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        dst.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

size_t findTagEnd(std::string_view xml, size_t from) noexcept {
    char quote = 0;
    for (size_t i = from; i < xml.size(); ++i) {
        const char c = xml[i];
        if (quote != 0) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return i;
        }
    }
    return std::string_view::npos;
}

}  // namespace

std::string_view stripXmlNamespace(std::string_view qname) noexcept {
    const size_t colon = qname.find(':');
    return colon == std::string_view::npos ? qname : qname.substr(colon + 1);
}

std::string decodeXmlText(std::string_view raw, bool decodeOoxmlEscape) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '&') {
            const size_t semi = raw.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 12u) {
                const std::string_view ent = raw.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos") { out.push_back('\''); i = semi; continue; }
                if (ent.size() >= 2u && ent[0] == '#') {
                    uint32_t cp = 0;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        for (size_t k = 2; k < ent.size(); ++k) {
                            const int d = hexVal(ent[k]);
                            if (d < 0) { cp = 0; break; }
                            cp = (cp << 4) | static_cast<uint32_t>(d);
                            if (cp > 0x10FFFFu) { cp = 0; break; }
                        }
                    } else {
                        for (size_t k = 1; k < ent.size(); ++k) {
                            if (ent[k] < '0' || ent[k] > '9') { cp = 0; break; }
                            cp = cp * 10u + static_cast<uint32_t>(ent[k] - '0');
                            if (cp > 0x10FFFFu) { cp = 0; break; }
                        }
                    }
                    if (cp > 0 && cp <= 0x10FFFFu) {
                        appendUtf8Codepoint(out, cp);
                        i = semi;
                        continue;
                    }
                }
            }
        }
        // OOXML 转义控制符 _xHHHH_（含相邻高低代理对 _xD8XX__xDCXX_ 合并为 4 字节 UTF-8）
        if (decodeOoxmlEscape && raw[i] == '_' && i + 6 < raw.size() &&
            (raw[i + 1] == 'x' || raw[i + 1] == 'X') && raw[i + 6] == '_') {
            auto parseHex4 = [&](size_t pos, uint32_t* val) -> bool {
                const int h0 = hexVal(raw[pos]);
                const int h1 = hexVal(raw[pos + 1]);
                const int h2 = hexVal(raw[pos + 2]);
                const int h3 = hexVal(raw[pos + 3]);
                if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return false;
                *val = static_cast<uint32_t>((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                return true;
            };
            uint32_t cp = 0;
            if (parseHex4(i + 2, &cp)) {
                if (cp >= 0xD800u && cp <= 0xDBFFu && i + 13 < raw.size() && raw[i + 7] == '_' &&
                    (raw[i + 8] == 'x' || raw[i + 8] == 'X') && raw[i + 13] == '_') {
                    uint32_t lo = 0;
                    if (parseHex4(i + 9, &lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
                        const uint32_t full = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                        appendUtf8Codepoint(out, full);
                        i += 13;
                        continue;
                    }
                }
                if (cp != 0x000Du && cp > 0) appendUtf8Codepoint(out, cp);
                i += 6;
                continue;
            }
        }
        out.push_back(raw[i]);
    }
    return out;
}

bool readXmlAttrRaw(std::string_view rawAttrs, std::string_view localName, std::string_view* outRaw) noexcept {
    size_t i = 0;
    const size_t n = rawAttrs.size();
    while (i < n) {
        while (i < n && isXmlSpace(rawAttrs[i])) ++i;
        if (i >= n) break;
        const size_t nameStart = i;
        while (i < n && !isXmlSpace(rawAttrs[i]) && rawAttrs[i] != '=') ++i;
        const std::string_view qname = rawAttrs.substr(nameStart, i - nameStart);
        while (i < n && isXmlSpace(rawAttrs[i])) ++i;
        if (i >= n || rawAttrs[i] != '=') {
            ++i;
            continue;
        }
        ++i;
        while (i < n && isXmlSpace(rawAttrs[i])) ++i;
        if (i >= n || (rawAttrs[i] != '"' && rawAttrs[i] != '\'')) break;
        const char quote = rawAttrs[i++];
        const size_t valStart = i;
        const size_t valEnd = rawAttrs.find(quote, valStart);
        if (valEnd == std::string_view::npos) break;
        if (stripXmlNamespace(qname) == localName) {
            if (outRaw) *outRaw = rawAttrs.substr(valStart, valEnd - valStart);
            return true;
        }
        i = valEnd + 1;
    }
    return false;
}

bool readXmlAttr(std::string_view rawAttrs, std::string_view localName, std::string* outValue) {
    std::string_view raw;
    if (!readXmlAttrRaw(rawAttrs, localName, &raw)) return false;
    if (outValue) *outValue = decodeXmlText(raw, false);
    return true;
}

std::string getXmlAttr(std::string_view rawAttrs, std::string_view localName) {
    std::string val;
    readXmlAttr(rawAttrs, localName, &val);
    return val;
}

std::string getXmlRelIdAttr(std::string_view rawAttrs, std::string_view localName) {
    size_t i = 0;
    const size_t n = rawAttrs.size();
    std::string fallback;
    while (i < n) {
        while (i < n && isXmlSpace(rawAttrs[i])) ++i;
        if (i >= n) break;
        const size_t nameStart = i;
        while (i < n && !isXmlSpace(rawAttrs[i]) && rawAttrs[i] != '=') ++i;
        const std::string_view qname = rawAttrs.substr(nameStart, i - nameStart);
        while (i < n && isXmlSpace(rawAttrs[i])) ++i;
        if (i >= n || rawAttrs[i] != '=') { ++i; continue; }
        ++i;
        while (i < n && isXmlSpace(rawAttrs[i])) ++i;
        if (i >= n || (rawAttrs[i] != '"' && rawAttrs[i] != '\'')) break;
        const char quote = rawAttrs[i++];
        const size_t valStart = i;
        const size_t valEnd = rawAttrs.find(quote, valStart);
        if (valEnd == std::string_view::npos) break;
        const std::string_view rawVal = rawAttrs.substr(valStart, valEnd - valStart);
        if (stripXmlNamespace(qname) == localName) {
            if (qname.find(':') != std::string_view::npos) return decodeXmlText(rawVal, false);
            if (fallback.empty()) fallback = decodeXmlText(rawVal, false);
        }
        i = valEnd + 1;
    }
    return fallback;
}

std::optional<int64_t> tryGetXmlAttrInt(std::string_view rawAttrs, std::string_view localName) noexcept {
    std::string_view s;
    if (!readXmlAttrRaw(rawAttrs, localName, &s)) return std::nullopt;
    while (!s.empty() && isXmlSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isXmlSpace(s.back())) s.remove_suffix(1);
    if (s.empty()) return std::nullopt;
    int64_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec == std::errc{} && ptr == s.data() + s.size()) return v;
    return std::nullopt;
}

int64_t getXmlAttrInt(std::string_view rawAttrs, std::string_view localName, int64_t fallback) noexcept {
    return tryGetXmlAttrInt(rawAttrs, localName).value_or(fallback);
}

double getXmlAttrDouble(std::string_view rawAttrs, std::string_view localName, double fallback) noexcept {
    std::string_view s;
    if (!readXmlAttrRaw(rawAttrs, localName, &s)) return fallback;
    while (!s.empty() && isXmlSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isXmlSpace(s.back())) s.remove_suffix(1);
    if (s.empty()) return fallback;
    double v = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return (ec == std::errc{} && ptr == s.data() + s.size()) ? v : fallback;
}

bool getXmlAttrBool(std::string_view rawAttrs, std::string_view localName, bool defaultWhenMissing,
                    bool defaultWhenEmpty) noexcept {
    std::string_view s;
    if (!readXmlAttrRaw(rawAttrs, localName, &s)) return defaultWhenMissing;
    while (!s.empty() && isXmlSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isXmlSpace(s.back())) s.remove_suffix(1);
    if (s.empty()) return defaultWhenEmpty;
    if (s == "0") return false;
    auto eqCi = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            char ca = a[i];
            if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
            if (ca != b[i]) return false;
        }
        return true;
    };
    return !eqCi(s, "false") && !eqCi(s, "off") && !eqCi(s, "none");
}

bool XmlCursor::next(XmlToken* out) {
    if (!out) return false;
    *out = XmlToken{};

    while (pos_ < xml_.size()) {
        if (xml_[pos_] != '<') {
            const size_t nextLt = xml_.find('<', pos_);
            const size_t end = (nextLt == std::string_view::npos) ? xml_.size() : nextLt;
            out->kind = XmlEventKind::Text;
            out->text = xml_.substr(pos_, end - pos_);
            pos_ = end;
            return true;
        }
        if (xml_.substr(pos_, 4) == "<!--") {
            const size_t end = xml_.find("-->", pos_ + 4);
            pos_ = (end == std::string_view::npos) ? xml_.size() : (end + 3);
            continue;
        }
        if (xml_.substr(pos_, 9) == "<![CDATA[") {
            const size_t end = xml_.find("]]>", pos_ + 9);
            const size_t textEnd = (end == std::string_view::npos) ? xml_.size() : end;
            out->kind = XmlEventKind::Text;
            out->text = xml_.substr(pos_ + 9, textEnd - (pos_ + 9));
            out->isCdata = true;
            pos_ = (end == std::string_view::npos) ? xml_.size() : (end + 3);
            return true;
        }
        if (pos_ + 1 < xml_.size() && (xml_[pos_ + 1] == '?' || xml_[pos_ + 1] == '!')) {
            const size_t end = xml_.find('>', pos_ + 2);
            pos_ = (end == std::string_view::npos) ? xml_.size() : (end + 1);
            continue;
        }

        const size_t gt = findTagEnd(xml_, pos_ + 1);
        if (gt == std::string_view::npos) {
            pos_ = xml_.size();
            return false;
        }
        std::string_view inner = xml_.substr(pos_ + 1, gt - pos_ - 1);
        pos_ = gt + 1;
        if (inner.empty()) continue;

        const bool closing = (inner.front() == '/');
        if (closing) inner.remove_prefix(1);
        const bool empty = (!closing && !inner.empty() && inner.back() == '/');
        if (empty) inner.remove_suffix(1);

        size_t sp = 0;
        while (sp < inner.size() && !isXmlSpace(inner[sp])) ++sp;
        out->name = stripXmlNamespace(inner.substr(0, sp));
        out->rawAttrs = (sp < inner.size()) ? inner.substr(sp) : std::string_view{};
        out->kind = closing ? XmlEventKind::EndTag : (empty ? XmlEventKind::EmptyTag : XmlEventKind::StartTag);
        return true;
    }
    return false;
}

std::string XmlCursor::readElementText(std::string_view localTagName, bool decodeOoxmlEscape) {
    std::string out;
    int depth = 1;
    XmlToken tok;
    while (depth > 0 && next(&tok)) {
        if (tok.kind == XmlEventKind::Text) {
            if (tok.isCdata) out.append(tok.text);
            else out.append(decodeXmlText(tok.text, decodeOoxmlEscape));
        } else if (tok.kind == XmlEventKind::StartTag) {
            if (tok.name == localTagName) ++depth;
        } else if (tok.kind == XmlEventKind::EndTag) {
            if (tok.name == localTagName) --depth;
        }
    }
    return out;
}

void XmlCursor::skipElement(std::string_view localTagName) {
    int depth = 1;
    XmlToken tok;
    while (depth > 0 && next(&tok)) {
        if (tok.kind == XmlEventKind::StartTag && tok.name == localTagName) ++depth;
        else if (tok.kind == XmlEventKind::EndTag && tok.name == localTagName) --depth;
    }
}

}  // namespace el::ooxml
