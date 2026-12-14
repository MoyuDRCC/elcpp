// HTML / Vue SFC 打印器：空白敏感度策略、<style> CSS/SCSS 内置排版与 <script> 外部格式化委托联动。
#include "fmt_html_internal.h"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <vector>

namespace el::format::detail {

namespace {

bool isAllHtmlWs(std::string_view s) {
    for (char c : s) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return false;
    }
    return true;
}

std::string collapseHtmlText(std::string_view s) {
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

bool isInlineHtmlTag(std::string_view tagLower) {
    static const std::unordered_set<std::string_view> kInline = {
        "a", "abbr", "b", "bdi", "bdo", "br", "cite", "code", "data", "del", "dfn",
        "em", "i", "ins", "kbd", "label", "mark", "q", "s", "samp", "small", "span",
        "strong", "sub", "sup", "time", "u", "var", "wbr", "slot",
    };
    return kInline.count(tagLower) > 0;
}

std::string attrValueUnquoted(const HtmlNode& n, std::string_view attrName) {
    for (const auto& a : n.attrs) {
        if (!asciiEqIgnoreCase(a.name, attrName) || !a.hasValue) continue;
        std::string_view v = a.rawValue;
        if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') || (v.front() == '\'' && v.back() == '\''))) {
            v = v.substr(1, v.size() - 2);
        }
        return std::string(v);
    }
    return {};
}

// 剥离共同前导缩进，保证未注册外部脚本格式化器时能做幂等的区块外层规范化而不改动脚本语句本身
void dedentBlockLines(std::string_view raw, std::vector<std::string>& outLines) {
    outLines.clear();
    std::vector<std::string_view> lines;
    size_t pos = 0;
    while (pos <= raw.size()) {
        const size_t nl = raw.find('\n', pos);
        if (nl == std::string_view::npos) {
            lines.push_back(raw.substr(pos));
            break;
        }
        lines.push_back(raw.substr(pos, nl - pos));
        pos = nl + 1;
    }
    while (!lines.empty() && isAllHtmlWs(lines.front())) lines.erase(lines.begin());
    while (!lines.empty() && isAllHtmlWs(lines.back())) lines.pop_back();
    if (lines.empty()) return;

    size_t minIndent = SIZE_MAX;
    for (const auto& ln : lines) {
        if (isAllHtmlWs(ln)) continue;
        size_t sp = 0;
        while (sp < ln.size() && (ln[sp] == ' ' || ln[sp] == '\t')) ++sp;
        minIndent = std::min(minIndent, sp);
    }
    if (minIndent == SIZE_MAX) minIndent = 0;

    outLines.reserve(lines.size());
    for (const auto& ln : lines) {
        if (isAllHtmlWs(ln)) {
            outLines.emplace_back();
        } else {
            size_t tail = ln.size();
            while (tail > minIndent && (ln[tail - 1] == ' ' || ln[tail - 1] == '\t')) --tail;
            outLines.emplace_back(ln.substr(minIndent, tail - minIndent));
        }
    }
}

DocId buildHtmlOpenTag(DocArena& a, const HtmlNode& n, const FormatOptions& opts) {
    std::vector<DocId> parts;
    parts.push_back(a.text("<" + n.tagName));
    if (!n.attrs.empty()) {
        std::vector<DocId> attrDocs;
        for (const auto& attr : n.attrs) {
            attrDocs.push_back((opts.singleAttributePerLine && n.attrs.size() > 1) ? a.hardline() : a.line());
            std::string s = attr.name;
            if (attr.hasValue) {
                s.push_back('=');
                s.append(attr.rawValue);
            }
            attrDocs.push_back(a.text(s));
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

DocId buildMultiLineRawBody(DocArena& a, const std::vector<std::string>& lines) {
    std::vector<DocId> inner;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) inner.push_back(a.hardline());
        if (!lines[i].empty()) inner.push_back(a.text(lines[i]));
    }
    return a.indent(a.concat({ a.hardline(), a.concatVec(inner) }));
}

DocId emitSubFormattedRawBlock(DocArena& a, DocId openTag, DocId closeTag, std::string_view formatted,
                               bool preserveBacktickLines) {
    if (preserveBacktickLines && formatted.find('`') != std::string_view::npos &&
        formatted.find('\n') != std::string_view::npos) {
        std::string_view body = formatted;
        while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.remove_suffix(1);
        while (!body.empty() && (body.front() == '\n' || body.front() == '\r')) body.remove_prefix(1);
        if (body.empty()) return a.concat({ openTag, closeTag });
        return a.concat({ openTag, a.hardline(), a.text(body), a.hardline(), closeTag });
    }
    std::vector<std::string> lines;
    dedentBlockLines(formatted, lines);
    if (lines.empty()) return a.concat({ openTag, closeTag });
    return a.concat({ openTag, buildMultiLineRawBody(a, lines), a.hardline(), closeTag });
}

bool buildRawElementDoc(DocArena& a, const HtmlNode& n, const FormatOptions& opts,
                        DocId& outDoc, FormatResult& outErr) {
    const std::string lowerTag = toLowerAscii(n.tagName);
    const DocId openTag = buildHtmlOpenTag(a, n, opts);
    const DocId closeTag = a.text("</" + n.tagName + ">");

    // <pre> 与 <textarea> 内部文本严格零改动
    if (lowerTag == "pre" || lowerTag == "textarea") {
        outDoc = a.concat({ openTag, a.text(n.rawContent), closeTag });
        return true;
    }

    if (lowerTag == "style") {
        const std::string langAttr = toLowerAscii(attrValueUnquoted(n, "lang"));
        const bool isScss = (langAttr == "scss" || langAttr == "less");
        if (isAllHtmlWs(n.rawContent)) {
            outDoc = a.concat({ openTag, closeTag });
            return true;
        }
        FormatOptions innerOpts = opts;
        innerOpts.endOfLine = EndOfLine::LF;
        innerOpts.printWidth = std::max(40, opts.printWidth - opts.tabWidth);
        const FormatResult sub = formatCss(n.rawContent, innerOpts, isScss);
        if (!sub.ok) {
            outErr = sub;
            outErr.errorLine += std::max(0, n.contentStartLine - 1);
            return false;
        }
        outDoc = emitSubFormattedRawBlock(a, openTag, closeTag, sub.formatted, false);
        return true;
    }

    // <script>：根据 type/lang 路由至 JS/TS/JSON 格式化器；其余类型或未注册外部格式化器时保留原始字面安全不改
    if (isAllHtmlWs(n.rawContent)) {
        outDoc = a.concat({ openTag, closeTag });
        return true;
    }
    const std::string langAttr = toLowerAscii(attrValueUnquoted(n, "lang"));
    const std::string typeAttr = toLowerAscii(attrValueUnquoted(n, "type"));
    std::string targetScriptLang;
    if (typeAttr.find("json") != std::string::npos || langAttr == "json") {
        targetScriptLang = "json";
    } else if (!typeAttr.empty() && typeAttr != "module" &&
               typeAttr.find("javascript") == std::string::npos &&
               typeAttr.find("ecmascript") == std::string::npos &&
               typeAttr.find("typescript") == std::string::npos) {
        targetScriptLang.clear();
    } else if (langAttr == "ts" || langAttr == "tsx" || langAttr == "typescript") {
        targetScriptLang = HasFormatter("typescript") ? "typescript" : (HasFormatter("ts") ? "ts" : "");
    } else {
        targetScriptLang = HasFormatter("javascript") ? "javascript" : (HasFormatter("js") ? "js" : "");
    }

    if (!targetScriptLang.empty()) {
        FormatOptions innerOpts = opts;
        innerOpts.endOfLine = EndOfLine::LF;
        innerOpts.printWidth = std::max(40, opts.printWidth - opts.tabWidth);
        const FormatResult sub = formatDocument(targetScriptLang, n.rawContent, innerOpts);
        if (!sub.ok) {
            outErr = sub;
            outErr.errorLine += std::max(0, n.contentStartLine - 1);
            return false;
        }
        outDoc = emitSubFormattedRawBlock(a, openTag, closeTag, sub.formatted, true);
        return true;
    }

    // 未注册 JS/TS 格式化器时：若存在多行反引号模板串，原样保留内部缩进避免改写字面值，否则规整外层最小公共缩进
    if (n.rawContent.find('`') != std::string_view::npos && n.rawContent.find('\n') != std::string_view::npos) {
        outDoc = a.concat({ openTag, a.text(n.rawContent), closeTag });
        return true;
    }
    std::vector<std::string> lines;
    dedentBlockLines(n.rawContent, lines);
    if (lines.empty()) {
        outDoc = a.concat({ openTag, closeTag });
        return true;
    }
    outDoc = a.concat({ openTag, buildMultiLineRawBody(a, lines), a.hardline(), closeTag });
    return true;
}

bool buildHtmlNodeDoc(DocArena& a, const HtmlNode& n, const FormatOptions& opts,
                      bool isVueSfc, DocId& outDoc, FormatResult& outErr) {
    if (n.kind == HtmlNode::Comment || n.kind == HtmlNode::DocType) {
        outDoc = a.text(n.rawContent);
        return true;
    }
    if (n.kind == HtmlNode::Text) {
        if (opts.htmlWhitespaceSensitivity == HtmlWhitespaceSensitivity::Strict) {
            outDoc = a.text(n.rawContent);
        } else {
            outDoc = a.text(collapseHtmlText(n.rawContent));
        }
        return true;
    }
    if (n.kind == HtmlNode::RawTextElement) {
        return buildRawElementDoc(a, n, opts, outDoc, outErr);
    }

    const DocId openTag = buildHtmlOpenTag(a, n, opts);
    if (n.selfClosing || n.isVoid) {
        outDoc = openTag;
        return true;
    }

    const DocId closeTag = a.text("</" + n.tagName + ">");
    const std::string lowerTag = toLowerAscii(n.tagName);
    const bool inlineTag = (opts.htmlWhitespaceSensitivity == HtmlWhitespaceSensitivity::Strict) ||
                           (opts.htmlWhitespaceSensitivity == HtmlWhitespaceSensitivity::Css &&
                            isInlineHtmlTag(lowerTag));

    std::vector<const HtmlNode*> effective;
    for (const auto& ch : n.children) {
        if (ch.kind == HtmlNode::Text && isAllHtmlWs(ch.rawContent)) continue;
        effective.push_back(&ch);
    }

    if (effective.empty()) {
        outDoc = a.concat({ openTag, closeTag });
        return true;
    }

    if (inlineTag) {
        // Strict 或内联 HTML 元素下尽量保留文本相邻关系，仅压缩非 Strict 空白
        std::vector<DocId> inlineParts;
        for (size_t ci = 0; ci < n.children.size(); ++ci) {
            const auto& ch = n.children[ci];
            if (ch.kind == HtmlNode::Text) {
                if (opts.htmlWhitespaceSensitivity == HtmlWhitespaceSensitivity::Strict) {
                    inlineParts.push_back(a.text(ch.rawContent));
                } else {
                    const std::string collapsed = collapseHtmlText(ch.rawContent);
                    if (!collapsed.empty()) {
                        const bool leadSpace = !ch.rawContent.empty() &&
                                               (ch.rawContent.front() == ' ' || ch.rawContent.front() == '\n' ||
                                                ch.rawContent.front() == '\t');
                        const bool trailSpace = !ch.rawContent.empty() &&
                                                (ch.rawContent.back() == ' ' || ch.rawContent.back() == '\n' ||
                                                 ch.rawContent.back() == '\t');
                        if (leadSpace && !inlineParts.empty()) inlineParts.push_back(a.text(" "));
                        inlineParts.push_back(a.text(collapsed));
                        if (trailSpace && ci + 1 < n.children.size()) inlineParts.push_back(a.text(" "));
                    } else if (!ch.rawContent.empty() && !inlineParts.empty() && ci + 1 < n.children.size()) {
                        // 相邻内联标签之间的纯空白文本（如 <b>Hello</b> <i>World</i>）保留单个分隔空格
                        inlineParts.push_back(a.text(" "));
                    }
                }
            } else {
                DocId childDoc = kInvalidDoc;
                if (!buildHtmlNodeDoc(a, ch, opts, isVueSfc, childDoc, outErr)) return false;
                inlineParts.push_back(childDoc);
            }
        }
        outDoc = a.concat({ openTag, a.concatVec(inlineParts), closeTag });
        return true;
    }

    // 单纯文本短节点可按 printWidth 在单行与折行间自动切换
    if (effective.size() == 1 && effective[0]->kind == HtmlNode::Text) {
        const std::string t = collapseHtmlText(effective[0]->rawContent);
        if (t.find('\n') == std::string::npos) {
            outDoc = a.group(a.concat({
                openTag,
                a.indent(a.concat({ a.softline(), a.text(t) })),
                a.softline(),
                closeTag,
            }));
            return true;
        }
    }

    std::vector<DocId> childDocs;
    for (size_t i = 0; i < effective.size(); ++i) {
        if (i > 0) childDocs.push_back(a.hardline());
        DocId cd = kInvalidDoc;
        if (!buildHtmlNodeDoc(a, *effective[i], opts, isVueSfc, cd, outErr)) return false;
        childDocs.push_back(cd);
    }

    outDoc = a.concat({
        openTag,
        a.indent(a.concat({ a.hardline(), a.concatVec(childDocs) })),
        a.hardline(),
        closeTag,
    });
    return true;
}

}  // namespace

FormatResult formatHtml(std::string_view text, const FormatOptions& opts, bool isVueSfc) {
    const std::string norm = normalizeLf(stripUtf8Bom(text));
    std::vector<HtmlNode> roots;
    FormatResult err;
    if (!parseHtmlDocument(norm, isVueSfc, roots, err)) return err;

    std::vector<const HtmlNode*> top;
    for (const auto& n : roots) {
        if (n.kind == HtmlNode::Text && isAllHtmlWs(n.rawContent)) continue;
        top.push_back(&n);
    }
    if (top.empty()) return { true, "", 0, 0, {} };

    DocArena arena(norm.size() * 2 + 64);
    std::vector<DocId> parts;
    for (size_t i = 0; i < top.size(); ++i) {
        if (i > 0) {
            parts.push_back(arena.hardline());
            // Vue SFC 顶层区块（<template> / <script> / <style>）之间空一行提升可读性
            if (isVueSfc) parts.push_back(arena.hardline());
        }
        DocId docId = kInvalidDoc;
        if (!buildHtmlNodeDoc(arena, *top[i], opts, isVueSfc, docId, err)) return err;
        parts.push_back(docId);
    }
    parts.push_back(arena.hardline());

    FormatResult res;
    res.ok = true;
    res.formatted = printDoc(arena, arena.concatVec(parts), opts, text);
    return res;
}

}  // namespace el::format::detail
