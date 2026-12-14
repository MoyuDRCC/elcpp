// HTML / Vue SFC 解析器：支持自闭合/空标签、指令属性（@/: /#/v-）、注释、DOCTYPE 与 raw 区块。
#include "fmt_html_internal.h"

#include <cctype>
#include <unordered_set>

namespace el::format::detail {

bool isHtmlVoidTag(std::string_view tagLower) {
    static const std::unordered_set<std::string_view> kVoid = {
        "area", "base", "br", "col", "embed", "hr", "img", "input",
        "link", "meta", "param", "source", "track", "wbr",
    };
    return kVoid.count(tagLower) > 0;
}

namespace {

bool isRawTextTag(std::string_view tagLower) {
    return tagLower == "script" || tagLower == "style" || tagLower == "pre" || tagLower == "textarea";
}

bool isAttrNameChar(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (std::isalnum(u) || u >= 0x80u) return true;
    return c == '-' || c == '_' || c == ':' || c == '.' || c == '@' || c == '#';
}

bool isTagNameChar(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '-' || c == '_' || c == ':';
}

struct HtmlParser {
    std::string_view src;
    bool isVueSfc = false;
    size_t pos = 0;
    FormatResult err;

    bool atEof() const { return pos >= src.size(); }

    void skipWs() {
        while (pos < src.size() &&
               (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) {
            ++pos;
        }
    }

    std::string_view parseWord(bool (*pred)(char)) {
        const size_t st = pos;
        while (pos < src.size() && pred(src[pos])) ++pos;
        return src.substr(st, pos - st);
    }

    size_t findRawCloseTag(std::string_view tagLower, size_t from) const {
        const std::string needle = "</" + std::string(tagLower);
        for (size_t i = from; i + needle.size() < src.size(); ++i) {
            if (src[i] == '<' && src[i + 1] == '/') {
                if (asciiEqIgnoreCase(src.substr(i, needle.size()), needle)) {
                    size_t k = i + needle.size();
                    while (k < src.size() && (src[k] == ' ' || src[k] == '\t')) ++k;
                    if (k < src.size() && src[k] == '>') return i;
                }
            }
        }
        return std::string_view::npos;
    }

    bool parseChildren(std::vector<HtmlNode>& out, std::string_view expectedClosingLower) {
        while (!atEof()) {
            if (src[pos] == '<') {
                if (src.substr(pos).starts_with("</")) {
                    const size_t closeStart = pos;
                    pos += 2;
                    const std::string_view rawClose = parseWord(isTagNameChar);
                    const std::string closeLower = toLowerAscii(rawClose);
                    skipWs();
                    if (atEof() || src[pos] != '>') {
                        err = makeErrorAt(src, closeStart, "Malformed closing HTML tag '</" + std::string(rawClose) + "'");
                        return false;
                    }
                    ++pos;
                    if (expectedClosingLower.empty()) {
                        err = makeErrorAt(src, closeStart, "Unexpected closing HTML tag '</" + std::string(rawClose) + ">'");
                        return false;
                    }
                    if (closeLower != expectedClosingLower) {
                        err = makeErrorAt(src, closeStart,
                                          "Mismatched closing tag '</" + std::string(rawClose) + ">', expected '</" +
                                              std::string(expectedClosingLower) + ">'");
                        return false;
                    }
                    return true;
                }

                if (src.substr(pos).starts_with("<!--")) {
                    const size_t st = pos;
                    const size_t end = src.find("-->", pos + 4);
                    if (end == std::string_view::npos) {
                        err = makeErrorAt(src, st, "Unterminated HTML comment '<!--'");
                        return false;
                    }
                    pos = end + 3;
                    HtmlNode c;
                    c.kind = HtmlNode::Comment;
                    c.rawContent = std::string(src.substr(st, pos - st));
                    out.push_back(std::move(c));
                    continue;
                }

                if (src.substr(pos).starts_with("<!")) {
                    const size_t st = pos;
                    const size_t end = src.find('>', pos + 2);
                    if (end == std::string_view::npos) {
                        err = makeErrorAt(src, st, "Unterminated HTML DOCTYPE declaration");
                        return false;
                    }
                    pos = end + 1;
                    HtmlNode dt;
                    dt.kind = HtmlNode::DocType;
                    dt.rawContent = std::string(src.substr(st, pos - st));
                    out.push_back(std::move(dt));
                    continue;
                }

                const size_t tagStart = pos++;
                const std::string_view rawName = parseWord(isTagNameChar);
                if (rawName.empty()) {
                    err = makeErrorAt(src, tagStart, "Expected HTML tag name after '<'");
                    return false;
                }
                const std::string lowerName = toLowerAscii(rawName);
                HtmlNode elem;
                elem.kind = isRawTextTag(lowerName) ? HtmlNode::RawTextElement : HtmlNode::Element;
                elem.tagName = std::string(rawName);
                elem.isVoid = isHtmlVoidTag(lowerName);

                while (true) {
                    skipWs();
                    if (atEof()) {
                        err = makeErrorAt(src, tagStart, "Unclosed HTML start tag '<" + elem.tagName + "'");
                        return false;
                    }
                    if (src[pos] == '>') {
                        ++pos;
                        break;
                    }
                    if (src.substr(pos).starts_with("/>")) {
                        pos += 2;
                        elem.selfClosing = true;
                        break;
                    }
                    const std::string_view attrName = parseWord(isAttrNameChar);
                    if (attrName.empty()) {
                        err = makeErrorAt(src, pos, "Invalid HTML attribute in '<" + elem.tagName + "'");
                        return false;
                    }
                    HtmlAttr attr;
                    attr.name = std::string(attrName);
                    skipWs();
                    if (!atEof() && src[pos] == '=') {
                        ++pos;
                        skipWs();
                        if (atEof()) {
                            err = makeErrorAt(src, pos, "Expected value after '=' for attribute '" + attr.name + "'");
                            return false;
                        }
                        attr.hasValue = true;
                        if (src[pos] == '"' || src[pos] == '\'') {
                            const char q = src[pos];
                            const size_t vSt = pos++;
                            while (pos < src.size() && src[pos] != q) ++pos;
                            if (atEof()) {
                                err = makeErrorAt(src, vSt, "Unterminated quoted attribute value");
                                return false;
                            }
                            ++pos;
                            attr.rawValue = std::string(src.substr(vSt, pos - vSt));
                        } else {
                            const size_t vSt = pos;
                            while (pos < src.size() && src[pos] != ' ' && src[pos] != '\t' &&
                                   src[pos] != '\n' && src[pos] != '\r' && src[pos] != '>' &&
                                   !src.substr(pos).starts_with("/>")) {
                                ++pos;
                            }
                            attr.rawValue = std::string(src.substr(vSt, pos - vSt));
                        }
                    }
                    elem.attrs.push_back(std::move(attr));
                }

                if (elem.selfClosing || elem.isVoid) {
                    out.push_back(std::move(elem));
                    continue;
                }

                if (elem.kind == HtmlNode::RawTextElement) {
                    const size_t closePos = findRawCloseTag(lowerName, pos);
                    if (closePos == std::string_view::npos) {
                        err = makeErrorAt(src, tagStart, "Missing closing '</" + elem.tagName + ">' tag");
                        return false;
                    }
                    int dummyCol = 1;
                    lineColForOffset(src, pos, elem.contentStartLine, dummyCol);
                    elem.rawContent = std::string(src.substr(pos, closePos - pos));
                    const size_t gtPos = src.find('>', closePos + 2);
                    pos = gtPos + 1;
                    out.push_back(std::move(elem));
                    continue;
                }

                if (!parseChildren(elem.children, lowerName)) return false;
                out.push_back(std::move(elem));
                continue;
            }

            const size_t tStart = pos;
            while (pos < src.size() && src[pos] != '<') {
                if (isVueSfc && src.substr(pos).starts_with("{{")) {
                    // Vue Mustache 插值内部允许比较符 '<'，跳过至配对 '}}'
                    const size_t endMustache = src.find("}}", pos + 2);
                    if (endMustache != std::string_view::npos) {
                        pos = endMustache + 2;
                        continue;
                    }
                }
                ++pos;
            }
            HtmlNode t;
            t.kind = HtmlNode::Text;
            t.rawContent = std::string(src.substr(tStart, pos - tStart));
            out.push_back(std::move(t));
        }

        if (!expectedClosingLower.empty()) {
            err = makeErrorAt(src, src.size(), "Missing closing HTML tag '</" + std::string(expectedClosingLower) + ">'");
            return false;
        }
        (void)isVueSfc;
        return true;
    }
};

}  // namespace

bool parseHtmlDocument(std::string_view src, bool isVueSfc,
                       std::vector<HtmlNode>& outRoots, FormatResult& outErr) {
    HtmlParser p{ src, isVueSfc, 0, {} };
    if (!p.parseChildren(outRoots, {})) {
        outErr = std::move(p.err);
        return false;
    }
    return true;
}

}  // namespace el::format::detail
