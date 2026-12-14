// XML 格式化器：保留声明/PI/DOCTYPE/注释/CDATA，支持 Strict / Ignore / Preserve 三态空白策略与严格错误行列号。
#include "format_internal.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace el::format::detail {

namespace {

struct XmlAttr {
    std::string_view name;
    std::string_view eqAndValue;  // 空表示无值属性（防御扩展）
};

struct XmlNode {
    enum Kind : uint8_t {
        Element = 0,
        Text,
        Comment,
        CData,
        ProcessingInst,
        DocType,
    } kind = Element;

    std::string_view raw;         // Comment / CData / PI / DocType / Text 原始文本
    std::string_view tagName;
    std::vector<XmlAttr> attrs;
    bool selfClosing = false;
    std::vector<XmlNode> children;
};

struct XmlParser {
    std::string_view src;
    size_t pos = 0;
    FormatResult err;

    bool atEof() const { return pos >= src.size(); }

    void skipWs() {
        while (pos < src.size() &&
               (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) {
            ++pos;
        }
    }

    static bool isNameChar(char c) {
        const unsigned char u = static_cast<unsigned char>(c);
        return std::isalnum(u) || c == '_' || c == '-' || c == ':' || c == '.' || u >= 0x80u;
    }

    std::string_view parseName() {
        const size_t st = pos;
        while (pos < src.size() && isNameChar(src[pos])) ++pos;
        return src.substr(st, pos - st);
    }

    bool parseChildren(std::vector<XmlNode>& out, std::string_view expectedClosingTag) {
        while (!atEof()) {
            if (src[pos] == '<') {
                if (src.substr(pos).starts_with("</")) {
                    const size_t closeStart = pos;
                    pos += 2;
                    const std::string_view closeName = parseName();
                    skipWs();
                    if (atEof() || src[pos] != '>') {
                        err = makeErrorAt(src, closeStart, "Malformed closing XML tag '</" + std::string(closeName) + "'");
                        return false;
                    }
                    ++pos;
                    if (expectedClosingTag.empty()) {
                        err = makeErrorAt(src, closeStart, "Unexpected closing XML tag '</" + std::string(closeName) + ">'");
                        return false;
                    }
                    if (closeName != expectedClosingTag) {
                        err = makeErrorAt(src, closeStart,
                                          "Mismatched closing tag '</" + std::string(closeName) + ">', expected '</" +
                                              std::string(expectedClosingTag) + ">'");
                        return false;
                    }
                    return true;
                }

                if (src.substr(pos).starts_with("<!--")) {
                    const size_t st = pos;
                    const size_t end = src.find("-->", pos + 4);
                    if (end == std::string_view::npos) {
                        err = makeErrorAt(src, st, "Unterminated XML comment '<!--'");
                        return false;
                    }
                    pos = end + 3;
                    XmlNode n;
                    n.kind = XmlNode::Comment;
                    n.raw = src.substr(st, pos - st);
                    out.push_back(std::move(n));
                    continue;
                }

                if (src.substr(pos).starts_with("<![CDATA[")) {
                    const size_t st = pos;
                    const size_t end = src.find("]]>", pos + 9);
                    if (end == std::string_view::npos) {
                        err = makeErrorAt(src, st, "Unterminated XML CDATA section");
                        return false;
                    }
                    pos = end + 3;
                    XmlNode n;
                    n.kind = XmlNode::CData;
                    n.raw = src.substr(st, pos - st);
                    out.push_back(std::move(n));
                    continue;
                }

                if (src.substr(pos).starts_with("<?")) {
                    const size_t st = pos;
                    const size_t end = src.find("?>", pos + 2);
                    if (end == std::string_view::npos) {
                        err = makeErrorAt(src, st, "Unterminated XML processing instruction '<?'");
                        return false;
                    }
                    pos = end + 2;
                    XmlNode n;
                    n.kind = XmlNode::ProcessingInst;
                    n.raw = src.substr(st, pos - st);
                    out.push_back(std::move(n));
                    continue;
                }

                if (src.substr(pos).starts_with("<!")) {
                    const size_t st = pos;
                    char q = '\0';
                    int bracketDepth = 0;
                    pos += 2;
                    bool closed = false;
                    while (pos < src.size()) {
                        const char c = src[pos++];
                        if (q != '\0') {
                            if (c == q) q = '\0';
                        } else {
                            if (c == '"' || c == '\'') q = c;
                            else if (c == '[') ++bracketDepth;
                            else if (c == ']' && bracketDepth > 0) --bracketDepth;
                            else if (c == '>' && bracketDepth == 0) {
                                closed = true;
                                break;
                            }
                        }
                    }
                    if (!closed) {
                        err = makeErrorAt(src, st, "Unterminated XML declaration '<!'");
                        return false;
                    }
                    XmlNode n;
                    n.kind = XmlNode::DocType;
                    n.raw = src.substr(st, pos - st);
                    out.push_back(std::move(n));
                    continue;
                }

                // 常规开始标签 <Tag ...> 或 <Tag .../>
                const size_t tagStart = pos;
                ++pos;
                const std::string_view tagName = parseName();
                if (tagName.empty()) {
                    err = makeErrorAt(src, tagStart, "Expected XML element tag name after '<'");
                    return false;
                }

                XmlNode elem;
                elem.kind = XmlNode::Element;
                elem.tagName = tagName;

                while (true) {
                    skipWs();
                    if (atEof()) {
                        err = makeErrorAt(src, tagStart, "Unclosed XML start tag '<" + std::string(tagName) + "'");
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
                    const std::string_view attrName = parseName();
                    if (attrName.empty()) {
                        err = makeErrorAt(src, pos, "Invalid attribute name inside XML tag '<" + std::string(tagName) + "'");
                        return false;
                    }
                    skipWs();
                    if (atEof() || src[pos] != '=') {
                        err = makeErrorAt(src, pos, "Expected '=' after XML attribute '" + std::string(attrName) + "'");
                        return false;
                    }
                    ++pos;
                    skipWs();
                    if (atEof() || (src[pos] != '"' && src[pos] != '\'')) {
                        err = makeErrorAt(src, pos, "Expected quoted XML attribute value");
                        return false;
                    }
                    const char quote = src[pos];
                    const size_t valStart = pos++;
                    while (pos < src.size() && src[pos] != quote) ++pos;
                    if (atEof()) {
                        err = makeErrorAt(src, valStart, "Unterminated XML attribute value");
                        return false;
                    }
                    ++pos;
                    elem.attrs.push_back(XmlAttr{ attrName, src.substr(valStart, pos - valStart) });
                }

                if (!elem.selfClosing) {
                    if (!parseChildren(elem.children, elem.tagName)) return false;
                }
                out.push_back(std::move(elem));
                continue;
            }

            // 文本节点
            const size_t textStart = pos;
            while (pos < src.size() && src[pos] != '<') ++pos;
            XmlNode t;
            t.kind = XmlNode::Text;
            t.raw = src.substr(textStart, pos - textStart);
            out.push_back(std::move(t));
        }

        if (!expectedClosingTag.empty()) {
            err = makeErrorAt(src, src.size(), "Missing closing XML tag '</" + std::string(expectedClosingTag) + ">'");
            return false;
        }
        return true;
    }
};

bool isAllWhitespace(std::string_view s) {
    for (char c : s) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return false;
    }
    return true;
}

std::string collapseInlineText(std::string_view s) {
    std::string out;
    bool inWs = false;
    for (char c : s) {
        const bool ws = (c == ' ' || c == '\t' || c == '\r' || c == '\n');
        if (ws) {
            if (!inWs && !out.empty()) {
                out.push_back(' ');
                inWs = true;
            }
        } else {
            out.push_back(c);
            inWs = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool hasPreserveSpaceAttr(const XmlNode& n) {
    for (const auto& attr : n.attrs) {
        if (attr.name == "xml:space" &&
            (attr.eqAndValue == "\"preserve\"" || attr.eqAndValue == "'preserve'")) {
            return true;
        }
    }
    return false;
}

DocId buildXmlOpenTag(DocArena& a, const XmlNode& n, const FormatOptions& opts) {
    std::vector<DocId> parts;
    parts.push_back(a.text("<"));
    parts.push_back(a.text(n.tagName));
    if (!n.attrs.empty()) {
        std::vector<DocId> attrDocs;
        for (size_t i = 0; i < n.attrs.size(); ++i) {
            attrDocs.push_back((opts.singleAttributePerLine && n.attrs.size() > 1) ? a.hardline() : a.line());
            attrDocs.push_back(a.text(std::string(n.attrs[i].name) + "=" + std::string(n.attrs[i].eqAndValue)));
        }
        parts.push_back(a.indent(a.concatVec(attrDocs)));
    }
    if (n.selfClosing) {
        if (!n.attrs.empty()) parts.push_back(a.softline());
        parts.push_back(a.text(n.attrs.empty() ? " />" : "/>"));
    } else {
        if (!n.attrs.empty()) parts.push_back(a.softline());
        parts.push_back(a.text(">"));
    }
    return a.group(a.concatVec(parts), opts.singleAttributePerLine && n.attrs.size() > 1);
}

DocId buildXmlNodeDoc(DocArena& a, const XmlNode& n, const FormatOptions& opts) {
    switch (n.kind) {
        case XmlNode::Comment:
        case XmlNode::CData:
        case XmlNode::ProcessingInst:
        case XmlNode::DocType:
            return a.text(n.raw);
        case XmlNode::Text: {
            if (opts.xmlWhitespaceSensitivity == XmlWhitespaceSensitivity::Ignore) {
                return a.text(collapseInlineText(n.raw));
            }
            if (opts.xmlWhitespaceSensitivity == XmlWhitespaceSensitivity::Preserve) {
                return a.text(n.raw);
            }
            return a.text(trimAscii(n.raw));
        }
        case XmlNode::Element:
            break;
    }

    const DocId openTag = buildXmlOpenTag(a, n, opts);
    if (n.selfClosing) return openTag;

    const std::string closeStr = "</" + std::string(n.tagName) + ">";
    const bool forcePreserve = hasPreserveSpaceAttr(n);
    const XmlWhitespaceSensitivity effSens =
        forcePreserve ? XmlWhitespaceSensitivity::Preserve : opts.xmlWhitespaceSensitivity;
    FormatOptions childOpts = opts;
    childOpts.xmlWhitespaceSensitivity = effSens;

    bool hasElemChild = false;
    bool hasNonWsText = false;
    bool hasInlineSpaceText = false;
    for (const auto& ch : n.children) {
        if (ch.kind == XmlNode::Element) hasElemChild = true;
        else if (ch.kind == XmlNode::Text) {
            if (!isAllWhitespace(ch.raw)) hasNonWsText = true;
            else if (ch.raw.find('\n') == std::string_view::npos) hasInlineSpaceText = true;
        }
    }

    // Preserve 模式下保留纯文本或无换行内联空格；含换行的缩进空白（由格式化注入）在有子元素时不重复纳入
    std::vector<const XmlNode*> effective;
    for (const auto& ch : n.children) {
        if (ch.kind == XmlNode::Text && isAllWhitespace(ch.raw)) {
            if (effSens == XmlWhitespaceSensitivity::Preserve &&
                (!hasElemChild || ch.raw.find('\n') == std::string_view::npos)) {
                effective.push_back(&ch);
            }
            continue;
        }
        effective.push_back(&ch);
    }

    if (effective.empty()) {
        return a.concat({ openTag, a.text(closeStr) });
    }

    // 仅含单个纯文本/CDATA 子节点且无多行时保持紧凑内联或受控缩进
    if (effective.size() == 1 && (effective[0]->kind == XmlNode::Text || effective[0]->kind == XmlNode::CData)) {
        const XmlNode* only = effective[0];
        if (effSens == XmlWhitespaceSensitivity::Preserve) {
            return a.concat({ openTag, a.text(only->raw), a.text(closeStr) });
        }
        std::string txt = (effSens == XmlWhitespaceSensitivity::Ignore) ? collapseInlineText(only->raw)
                                                                        : std::string(trimAscii(only->raw));
        if (only->kind == XmlNode::CData) txt = std::string(only->raw);
        if (txt.find('\n') == std::string::npos) {
            return a.group(a.concat({
                openTag,
                a.indent(a.concat({ a.softline(), a.text(txt) })),
                a.softline(),
                a.text(closeStr),
            }));
        }
        return a.concat({ openTag, a.indent(a.concat({ a.hardline(), a.text(txt) })), a.hardline(), a.text(closeStr) });
    }

    // Preserve 或 Strict 模式下若含混合内联文本或元素间单行空格，保持邻接语义不强行拆行
    if ((hasNonWsText && (effSens == XmlWhitespaceSensitivity::Preserve ||
                          effSens == XmlWhitespaceSensitivity::Strict)) ||
        (hasElemChild && hasInlineSpaceText && effSens == XmlWhitespaceSensitivity::Preserve)) {
        std::vector<DocId> rawParts;
        rawParts.push_back(openTag);
        for (const auto& ch : n.children) {
            if (ch.kind == XmlNode::Element) rawParts.push_back(buildXmlNodeDoc(a, ch, childOpts));
            else rawParts.push_back(a.text(ch.raw));
        }
        rawParts.push_back(a.text(closeStr));
        return a.concatVec(rawParts);
    }

    // 结构化子元素逐行对齐缩进
    std::vector<DocId> bodyParts;
    for (size_t i = 0; i < effective.size(); ++i) {
        if (i > 0) bodyParts.push_back(a.hardline());
        bodyParts.push_back(buildXmlNodeDoc(a, *effective[i], childOpts));
    }
    return a.concat({
        openTag,
        a.indent(a.concat({ a.hardline(), a.concatVec(bodyParts) })),
        a.hardline(),
        a.text(closeStr),
    });
}

}  // namespace

FormatResult formatXml(std::string_view text, const FormatOptions& opts) {
    const std::string norm = normalizeLf(text);
    std::string_view src = norm;
    if (src.size() >= 3 && static_cast<unsigned char>(src[0]) == 0xEF &&
        static_cast<unsigned char>(src[1]) == 0xBB && static_cast<unsigned char>(src[2]) == 0xBF) {
        src.remove_prefix(3);
    }

    XmlParser parser{ src, 0, {} };
    std::vector<XmlNode> roots;
    if (!parser.parseChildren(roots, {})) return parser.err;

    std::vector<const XmlNode*> top;
    for (const auto& n : roots) {
        if (n.kind == XmlNode::Text && isAllWhitespace(n.raw)) continue;
        top.push_back(&n);
    }
    if (top.empty()) return { true, "", 0, 0, {} };

    DocArena arena(src.size() * 2 + 64);
    std::vector<DocId> parts;
    for (size_t i = 0; i < top.size(); ++i) {
        if (i > 0) parts.push_back(arena.hardline());
        parts.push_back(buildXmlNodeDoc(arena, *top[i], opts));
    }
    parts.push_back(arena.hardline());

    FormatResult res;
    res.ok = true;
    res.formatted = printDoc(arena, arena.concatVec(parts), opts, text);
    return res;
}

}  // namespace el::format::detail
