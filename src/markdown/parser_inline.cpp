// 行内语法解析器：强调/加粗/斜体/删除线/行内代码/链接/图片/自动链接/LaTeX/安全 HTML 标签与实体解码。
#include "md_internal.h"

#include <algorithm>

namespace el::markdown::detail {
namespace {

bool decodeSingleEntity(std::wstring_view ent, std::wstring& out) {
    if (ent.empty()) return false;
    if (ent[0] == L'#') {
        uint32_t cp = 0;
        if (ent.size() >= 2 && (ent[1] == L'x' || ent[1] == L'X')) {
            if (ent.size() == 2) return false;
            for (size_t i = 2; i < ent.size(); ++i) {
                wchar_t c = ent[i];
                uint32_t d = 0;
                if (c >= L'0' && c <= L'9') d = static_cast<uint32_t>(c - L'0');
                else if (c >= L'a' && c <= L'f') d = static_cast<uint32_t>(10 + c - L'a');
                else if (c >= L'A' && c <= L'F') d = static_cast<uint32_t>(10 + c - L'A');
                else return false;
                cp = (cp << 4) | d;
                if (cp > 0x10FFFFu) return false;
            }
        } else {
            if (ent.size() == 1) return false;
            for (size_t i = 1; i < ent.size(); ++i) {
                if (!isAsciiDigit(ent[i])) return false;
                cp = cp * 10u + static_cast<uint32_t>(ent[i] - L'0');
                if (cp > 0x10FFFFu) return false;
            }
        }
        if (cp == 0) cp = 0xFFFDu;
        if (sizeof(wchar_t) == 2 && cp > 0xFFFFu) {
            cp -= 0x10000u;
            out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
        return true;
    }

    struct Named {
        const wchar_t* name;
        const wchar_t* repl;
    };
    static constexpr Named kNamed[] = {
        { L"amp", L"&" },       { L"lt", L"<" },        { L"gt", L">" },       { L"quot", L"\"" },
        { L"apos", L"'" },      { L"nbsp", L"\u00A0" }, { L"copy", L"\u00A9" },{ L"reg", L"\u00AE" },
        { L"trade", L"\u2122" },{ L"mdash", L"\u2014" },{ L"ndash", L"\u2013" },{ L"hellip", L"\u2026" },
        { L"laquo", L"\u00AB" },{ L"raquo", L"\u00BB" },{ L"times", L"\u00D7" },{ L"divide", L"\u00F7" },
        { L"plusmn", L"\u00B1" },{ L"middot", L"\u00B7" },{ L"bull", L"\u2022" },{ L"larr", L"\u2190" },
        { L"rarr", L"\u2192" }, { L"uarr", L"\u2191" }, { L"darr", L"\u2193" }, { L"harr", L"\u2194" },
        { L"le", L"\u2264" },   { L"ge", L"\u2265" },   { L"ne", L"\u2260" },   { L"approx", L"\u2248" },
        { L"infin", L"\u221E" },
    };
    for (const auto& kv : kNamed) {
        if (ent == kv.name) {
            out.append(kv.repl);
            return true;
        }
    }
    return false;
}

// 查找匹配的 ']'（跳过行内代码与转义）
size_t findClosingBracket(std::wstring_view s, size_t openPos) {
    int depth = 0;
    for (size_t i = openPos; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            ++i;
            continue;
        }
        if (s[i] == L'`') {
            size_t k = i;
            while (k < s.size() && s[k] == L'`') ++k;
            const size_t ticks = k - i;
            size_t close = s.find(std::wstring(ticks, L'`'), k);
            if (close != std::wstring_view::npos) {
                i = close + ticks - 1;
                continue;
            }
        }
        if (s[i] == L'[') {
            ++depth;
        } else if (s[i] == L']') {
            --depth;
            if (depth == 0) return i;
        }
    }
    return std::wstring_view::npos;
}

// 解析 (url "title")
bool parseLinkDestination(std::wstring_view s, size_t openParen, size_t* closeParenOut,
                          std::wstring* urlOut, std::wstring* titleOut) {
    if (openParen >= s.size() || s[openParen] != L'(') return false;
    size_t i = openParen + 1;
    while (i < s.size() && isAsciiSpace(s[i])) ++i;
    if (i >= s.size()) return false;

    std::wstring url;
    if (s[i] == L'<') {
        ++i;
        const size_t start = i;
        while (i < s.size() && s[i] != L'>' && s[i] != L'\n') ++i;
        if (i >= s.size() || s[i] != L'>') return false;
        url = decodeHtmlEntities(s.substr(start, i - start));
        ++i;
    } else {
        int parenDepth = 0;
        const size_t start = i;
        while (i < s.size()) {
            if (s[i] == L'\\' && i + 1 < s.size()) {
                ++i;
            } else if (s[i] == L'(') {
                ++parenDepth;
            } else if (s[i] == L')') {
                if (parenDepth == 0) break;
                --parenDepth;
            } else if (isAsciiSpace(s[i])) {
                break;
            }
            ++i;
        }
        url = decodeHtmlEntities(s.substr(start, i - start));
    }

    while (i < s.size() && isAsciiSpace(s[i])) ++i;
    std::wstring title;
    if (i < s.size() && (s[i] == L'"' || s[i] == L'\'')) {
        const wchar_t quote = s[i++];
        const size_t tStart = i;
        while (i < s.size() && s[i] != quote) {
            if (s[i] == L'\\' && i + 1 < s.size()) ++i;
            ++i;
        }
        if (i >= s.size()) return false;
        title = decodeHtmlEntities(s.substr(tStart, i - tStart));
        ++i;
        while (i < s.size() && isAsciiSpace(s[i])) ++i;
    }

    if (i >= s.size() || s[i] != L')') return false;
    *closeParenOut = i;
    *urlOut = std::move(url);
    *titleOut = std::move(title);
    return true;
}

// 从 HTML 属性串中提取指定属性（如 href="..." / src='...' / style="..."）
std::wstring extractHtmlAttr(std::wstring_view attrs, std::wstring_view attrName) {
    const std::wstring low = toLowerAscii(attrs);
    const std::wstring needle = toLowerAscii(attrName);
    size_t pos = 0;
    while ((pos = low.find(needle, pos)) != std::wstring::npos) {
        if (pos > 0 && isAsciiAlnum(low[pos - 1])) {
            pos += needle.size();
            continue;
        }
        size_t k = pos + needle.size();
        while (k < attrs.size() && isAsciiSpace(attrs[k])) ++k;
        if (k >= attrs.size() || attrs[k] != L'=') {
            pos += needle.size();
            continue;
        }
        ++k;
        while (k < attrs.size() && isAsciiSpace(attrs[k])) ++k;
        if (k >= attrs.size()) return {};
        if (attrs[k] == L'"' || attrs[k] == L'\'') {
            const wchar_t q = attrs[k++];
            const size_t end = attrs.find(q, k);
            if (end == std::wstring_view::npos) return {};
            return decodeHtmlEntities(attrs.substr(k, end - k));
        }
        const size_t start = k;
        while (k < attrs.size() && !isAsciiSpace(attrs[k]) && attrs[k] != L'>' && attrs[k] != L'/') ++k;
        return decodeHtmlEntities(attrs.substr(start, k - start));
    }
    return {};
}

// 从 style="color:#xxx; ..." 中提取前景色
Color extractInlineStyleColor(std::wstring_view styleAttr) {
    const std::wstring low = toLowerAscii(styleAttr);
    size_t pos = low.find(L"color");
    while (pos != std::wstring::npos) {
        if (pos > 0 && (isAsciiAlnum(low[pos - 1]) || low[pos - 1] == L'-')) {
            pos = low.find(L"color", pos + 5);
            continue;
        }
        size_t k = pos + 5;
        while (k < styleAttr.size() && isAsciiSpace(styleAttr[k])) ++k;
        if (k < styleAttr.size() && styleAttr[k] == L':') {
            ++k;
            size_t end = styleAttr.find(L';', k);
            std::wstring_view val = trimSpaces(
                end == std::wstring_view::npos ? styleAttr.substr(k) : styleAttr.substr(k, end - k));
            return parseCssColor(val);
        }
        pos = low.find(L"color", pos + 5);
    }
    return Color{ 0u };
}

// 判断流式未闭合括号内片段是否像 URL/路径（避免误吞中文括号说明如 "[注](下面解释...)"）
bool looksLikePartialUrl(std::wstring_view part) {
    if (part.empty()) return true;
    for (wchar_t c : part) {
        if (isAsciiSpace(c) || static_cast<uint32_t>(c) >= 0x80u) return false;
    }
    const std::wstring low = toLowerAscii(part);
    auto starts = [&](std::wstring_view pfx) {
        return low.size() <= pfx.size() ? (pfx.compare(0, low.size(), low) == 0)
                                        : (low.compare(0, pfx.size(), pfx) == 0);
    };
    if (part[0] == L'/' || part[0] == L'.' || part[0] == L'#' || part[0] == L'<') return true;
    if (part.size() >= 2 && isAsciiAlpha(part[0]) && part[1] == L':') return true;
    return starts(L"http://") || starts(L"https://") || starts(L"mailto:") || starts(L"file://");
}

void parseInlinesImpl(std::wstring_view text, size_t baseOffset, uint16_t curStyle,
                      const std::wstring& curLinkUrl, const std::wstring& curLinkTitle, Color curColor,
                      int depth, const ParseOptions& opt,
                      const std::unordered_map<std::wstring, MdLinkDef>& linkDefs,
                      std::vector<MdInline>& out, bool allowAutoClose) {
    if (depth > opt.maxNestingDepth) {
        if (!text.empty()) {
            out.push_back(MdInline{
                .kind = curLinkUrl.empty() ? MdInline::Kind::Text : MdInline::Kind::Link,
                .style = curStyle,
                .text = std::wstring(text.begin(), text.end()),
                .url = curLinkUrl,
                .title = curLinkTitle,
                .customColor = curColor,
                .sourceOffset = baseOffset,
            });
        }
        return;
    }

    const size_t n = text.size();
    size_t i = 0;
    std::wstring buf;
    size_t bufStartOffset = baseOffset;

    auto flushBuf = [&] {
        if (buf.empty()) return;
        out.push_back(MdInline{
            .kind = curLinkUrl.empty() ? MdInline::Kind::Text : MdInline::Kind::Link,
            .style = curStyle,
            .text = std::move(buf),
            .url = curLinkUrl,
            .title = curLinkTitle,
            .customColor = curColor,
            .sourceOffset = bufStartOffset,
        });
        buf.clear();
    };

    auto pushChar = [&](wchar_t c, size_t relIdx) {
        if (buf.empty()) bufStartOffset = baseOffset + relIdx;
        buf.push_back(c);
    };

    while (i < n) {
        const wchar_t ch = text[i];

        // 1. 换行（硬换行 vs 软换行）
        if (ch == L'\n') {
            bool hard = false;
            if (buf.size() >= 2 && buf[buf.size() - 1] == L' ' && buf[buf.size() - 2] == L' ') {
                while (!buf.empty() && buf.back() == L' ') buf.pop_back();
                hard = true;
            } else if (!buf.empty() && buf.back() == L'\\' && (i == 1 || text[i - 2] != L'\\')) {
                buf.pop_back();
                hard = true;
            }
            flushBuf();
            if (hard || opt.enableBreaks) {
                out.push_back(MdInline{ .kind = MdInline::Kind::HardBreak, .sourceOffset = baseOffset + i });
            } else {
                out.push_back(MdInline{ .kind = MdInline::Kind::SoftBreak, .text = L" ", .sourceOffset = baseOffset + i });
            }
            ++i;
            continue;
        }

        // 2. 反斜杠转义 & 行内 LaTeX \(...\)
        if (ch == L'\\' && i + 1 < n) {
            if (opt.enableLatex && text[i + 1] == L'(') {
                const size_t close = text.find(L"\\)", i + 2);
                if (close != std::wstring_view::npos && close > i + 2) {
                    flushBuf();
                    out.push_back(MdInline{
                        .kind = MdInline::Kind::Math,
                        .style = curStyle,
                        .text = std::wstring(trimSpaces(text.substr(i + 2, close - (i + 2)))),
                        .sourceOffset = baseOffset + i,
                    });
                    i = close + 2;
                    continue;
                }
            }
            if (isAsciiPunct(text[i + 1])) {
                pushChar(text[i + 1], i);
                i += 2;
                continue;
            }
        }

        // 3. 行内代码（支持多反引号）
        if (ch == L'`') {
            size_t k = i;
            while (k < n && text[k] == L'`') ++k;
            const size_t ticks = k - i;
            // 查找长度精确等于 ticks 的闭合反引号串
            size_t search = k;
            size_t close = std::wstring_view::npos;
            while (search < n) {
                size_t p = text.find(L'`', search);
                if (p == std::wstring_view::npos) break;
                size_t pe = p;
                while (pe < n && text[pe] == L'`') ++pe;
                if (pe - p == ticks) {
                    close = p;
                    break;
                }
                search = pe;
            }
            if (close != std::wstring_view::npos) {
                flushBuf();
                std::wstring_view codeView = text.substr(k, close - k);
                std::wstring codeStr;
                codeStr.reserve(codeView.size());
                for (wchar_t cc : codeView) codeStr.push_back(cc == L'\n' ? L' ' : cc);
                if (codeStr.size() >= 2 && codeStr.front() == L' ' && codeStr.back() == L' ') {
                    bool allSpace = true;
                    for (wchar_t cc : codeStr) {
                        if (cc != L' ') {
                            allSpace = false;
                            break;
                        }
                    }
                    if (!allSpace) codeStr = codeStr.substr(1, codeStr.size() - 2);
                }
                out.push_back(MdInline{
                    .kind = curLinkUrl.empty() ? MdInline::Kind::Code : MdInline::Kind::Link,
                    .style = static_cast<uint16_t>(curStyle | kStyleCode),
                    .text = std::move(codeStr),
                    .url = curLinkUrl,
                    .title = curLinkTitle,
                    .customColor = curColor,
                    .sourceOffset = baseOffset + i,
                });
                i = close + ticks;
                continue;
            }
            // 流式未闭合单反引号行内代码：仅对文档末尾短窗虚拟闭合，跳过纯空白避免空胶囊闪烁
            if (allowAutoClose && ticks == 1 && k < n && (n - k) <= 120 &&
                text.find(L'\n', k) == std::wstring_view::npos) {
                const std::wstring_view codeBody = text.substr(k);
                if (!trimAllSpace(codeBody).empty()) {
                    flushBuf();
                    out.push_back(MdInline{
                        .kind = curLinkUrl.empty() ? MdInline::Kind::Code : MdInline::Kind::Link,
                        .style = static_cast<uint16_t>(curStyle | kStyleCode),
                        .text = std::wstring(codeBody),
                        .url = curLinkUrl,
                        .title = curLinkTitle,
                        .customColor = curColor,
                        .sourceOffset = baseOffset + i,
                    });
                    i = n;
                    continue;
                }
            }
        }

        // 4. 行内 LaTeX $...$（避开货币 $5 / $10）
        if (opt.enableLatex && ch == L'$') {
            const bool isDouble = (i + 1 < n && text[i + 1] == L'$');
            if (isDouble) {
                const size_t close = text.find(L"$$", i + 2);
                if (close != std::wstring_view::npos && close > i + 2) {
                    flushBuf();
                    out.push_back(MdInline{
                        .kind = MdInline::Kind::Math,
                        .style = curStyle,
                        .text = std::wstring(trimSpaces(text.substr(i + 2, close - (i + 2)))),
                        .sourceOffset = baseOffset + i,
                    });
                    i = close + 2;
                    continue;
                }
            } else if (i + 1 < n && !isAsciiSpace(text[i + 1])) {
                size_t close = std::wstring_view::npos;
                for (size_t k = i + 1; k < n; ++k) {
                    if (text[k] == L'\\' && k + 1 < n) {
                        ++k;
                        continue;
                    }
                    if (text[k] == L'$') {
                        const bool prevSpace = isAsciiSpace(text[k - 1]);
                        const bool nextDigit = (k + 1 < n && isAsciiDigit(text[k + 1]));
                        if (!prevSpace && !nextDigit) {
                            close = k;
                        }
                        // LaTeX 行内公式内不允许未转义的 '$'：首个 '$' 若不合法即终止，避免货币 $5 吞并后续公式
                        break;
                    }
                }
                if (close != std::wstring_view::npos && close > i + 1) {
                    flushBuf();
                    out.push_back(MdInline{
                        .kind = MdInline::Kind::Math,
                        .style = curStyle,
                        .text = std::wstring(text.substr(i + 1, close - (i + 1))),
                        .sourceOffset = baseOffset + i,
                    });
                    i = close + 1;
                    continue;
                }
            }
        }

        // 5. 图片 ![alt](url "title")
        if (ch == L'!' && i + 1 < n && text[i + 1] == L'[') {
            const size_t closeBr = findClosingBracket(text, i + 1);
            if (closeBr != std::wstring_view::npos) {
                std::wstring_view alt = text.substr(i + 2, closeBr - (i + 2));
                std::wstring url, title;
                size_t endIdx = 0;
                bool ok = false;
                if (closeBr + 1 < n && text[closeBr + 1] == L'(') {
                    ok = parseLinkDestination(text, closeBr + 1, &endIdx, &url, &title);
                } else if (closeBr + 1 < n && text[closeBr + 1] == L'[') {
                    const size_t refEnd = text.find(L']', closeBr + 2);
                    if (refEnd != std::wstring_view::npos) {
                        const std::wstring lbl = normalizeLinkLabel(
                            refEnd == closeBr + 2 ? alt : text.substr(closeBr + 2, refEnd - (closeBr + 2)));
                        auto it = linkDefs.find(lbl);
                        if (it != linkDefs.end()) {
                            url = it->second.url;
                            title = it->second.title;
                            endIdx = refEnd;
                            ok = true;
                        }
                    }
                }
                if (ok) {
                    if (!opt.sanitize || isSafeUrl(url)) {
                        flushBuf();
                        out.push_back(MdInline{
                            .kind = MdInline::Kind::Image,
                            .style = curStyle,
                            .text = decodeHtmlEntities(alt),
                            .url = std::move(url),
                            .title = std::move(title),
                            .sourceOffset = baseOffset + i,
                        });
                    }
                    i = endIdx + 1;
                    continue;
                }
                // 流式未闭合图片 ![alt](url...：仅当括号内像路径/URL 时暂以 alt 占位，避免露出半截地址与孤立感叹号
                if (allowAutoClose && closeBr + 1 < n && text[closeBr + 1] == L'(' &&
                    alt.find(L'\n') == std::wstring_view::npos && (n - closeBr) <= 200 &&
                    looksLikePartialUrl(text.substr(closeBr + 2))) {
                    flushBuf();
                    if (!alt.empty()) {
                        out.push_back(MdInline{
                            .kind = MdInline::Kind::Text,
                            .style = curStyle,
                            .text = decodeHtmlEntities(alt),
                            .customColor = curColor,
                            .sourceOffset = baseOffset + i + 2,
                        });
                    }
                    i = n;
                    continue;
                }
            }
        }

        // 6. 链接 [text](url "title") 或 [text][ref]
        if (ch == L'[' && curLinkUrl.empty()) {
            const size_t closeBr = findClosingBracket(text, i);
            if (closeBr != std::wstring_view::npos) {
                const std::wstring_view inner = text.substr(i + 1, closeBr - (i + 1));
                std::wstring url, title;
                size_t endIdx = 0;
                bool ok = false;
                if (closeBr + 1 < n && text[closeBr + 1] == L'(') {
                    ok = parseLinkDestination(text, closeBr + 1, &endIdx, &url, &title);
                } else if (closeBr + 1 < n && text[closeBr + 1] == L'[') {
                    const size_t refEnd = text.find(L']', closeBr + 2);
                    if (refEnd != std::wstring_view::npos) {
                        const std::wstring lbl = normalizeLinkLabel(
                            refEnd == closeBr + 2 ? inner : text.substr(closeBr + 2, refEnd - (closeBr + 2)));
                        auto it = linkDefs.find(lbl);
                        if (it != linkDefs.end()) {
                            url = it->second.url;
                            title = it->second.title;
                            endIdx = refEnd;
                            ok = true;
                        }
                    }
                } else {
                    const std::wstring lbl = normalizeLinkLabel(inner);
                    auto it = linkDefs.find(lbl);
                    if (it != linkDefs.end()) {
                        url = it->second.url;
                        title = it->second.title;
                        endIdx = closeBr;
                        ok = true;
                    }
                }
                if (ok) {
                    flushBuf();
                    if (opt.sanitize && !isSafeUrl(url)) url.clear();
                    parseInlinesImpl(inner, baseOffset + i + 1, curStyle, url, title, curColor,
                                     depth + 1, opt, linkDefs, out, false);
                    i = endIdx + 1;
                    continue;
                }
                // 流式未闭合链接 [label](url...：仅当括号内像 URL/路径时暂隐半截地址，不误吞普通括号正文
                if (allowAutoClose && closeBr + 1 < n && text[closeBr + 1] == L'(' &&
                    inner.find(L'\n') == std::wstring_view::npos &&
                    (n - closeBr) <= 200 && looksLikePartialUrl(text.substr(closeBr + 2))) {
                    flushBuf();
                    parseInlinesImpl(inner, baseOffset + i + 1, curStyle, std::wstring{}, std::wstring{}, curColor,
                                     depth + 1, opt, linkDefs, out, false);
                    i = n;
                    continue;
                }
            }
        }

        // 7. 尖括号自动链接 <https://...> / <email@host> 与安全 HTML 行内标签
        if (ch == L'<') {
            const size_t gt = text.find(L'>', i + 1);
            if (gt != std::wstring_view::npos && gt > i + 1) {
                const std::wstring_view inside = text.substr(i + 1, gt - (i + 1));
                // 自动链接
                const std::wstring lowInside = toLowerAscii(inside);
                if (inside.find(L' ') == std::wstring_view::npos &&
                    (lowInside.rfind(L"http://", 0) == 0 || lowInside.rfind(L"https://", 0) == 0 ||
                     lowInside.rfind(L"mailto:", 0) == 0 || lowInside.rfind(L"file://", 0) == 0)) {
                    flushBuf();
                    out.push_back(MdInline{
                        .kind = MdInline::Kind::Link,
                        .style = curStyle,
                        .text = std::wstring(inside.begin(), inside.end()),
                        .url = std::wstring(inside.begin(), inside.end()),
                        .sourceOffset = baseOffset + i,
                    });
                    i = gt + 1;
                    continue;
                }

                // 安全 HTML 行内标签
                if (opt.allowHtml && isAsciiAlpha(inside[0])) {
                    size_t nameEnd = 0;
                    while (nameEnd < inside.size() &&
                           (isAsciiAlnum(inside[nameEnd]) || inside[nameEnd] == L'-')) {
                        ++nameEnd;
                    }
                    const std::wstring tag = toLowerAscii(inside.substr(0, nameEnd));
                    const std::wstring_view attrs = inside.substr(nameEnd);

                    if (tag == L"br") {
                        flushBuf();
                        out.push_back(MdInline{ .kind = MdInline::Kind::HardBreak, .sourceOffset = baseOffset + i });
                        i = gt + 1;
                        continue;
                    }
                    if (tag == L"img") {
                        const std::wstring srcUrl = extractHtmlAttr(attrs, L"src");
                        const std::wstring altStr = extractHtmlAttr(attrs, L"alt");
                        if (!srcUrl.empty() && (!opt.sanitize || isSafeUrl(srcUrl))) {
                            flushBuf();
                            out.push_back(MdInline{
                                .kind = MdInline::Kind::Image,
                                .style = curStyle,
                                .text = altStr,
                                .url = srcUrl,
                                .sourceOffset = baseOffset + i,
                            });
                        }
                        i = gt + 1;
                        continue;
                    }
                    // 成对标签查找 </tag>
                    const std::wstring closePat = std::wstring(L"</") + tag + L">";
                    const std::wstring lowRest = toLowerAscii(text.substr(gt + 1));
                    const size_t relClose = lowRest.find(closePat);
                    if (relClose != std::wstring::npos) {
                        const std::wstring_view body = text.substr(gt + 1, relClose);
                        const size_t nextPos = gt + 1 + relClose + closePat.size();
                        if (opt.sanitize && (tag == L"script" || tag == L"style" || tag == L"iframe")) {
                            i = nextPos;
                            continue;
                        }
                        flushBuf();
                        if (tag == L"b" || tag == L"strong") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleBold, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"i" || tag == L"em") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleItalic, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"u" || tag == L"ins") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleUnderline, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"s" || tag == L"del" || tag == L"strike") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleStrike, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"code") {
                            out.push_back(MdInline{
                                .kind = MdInline::Kind::Code,
                                .style = static_cast<uint16_t>(curStyle | kStyleCode),
                                .text = decodeHtmlEntities(body),
                                .sourceOffset = baseOffset + gt + 1,
                            });
                        } else if (tag == L"mark") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleMark, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"kbd") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleKbd, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"sub") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleSub, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"sup") {
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle | kStyleSup, curLinkUrl,
                                             curLinkTitle, curColor, depth + 1, opt, linkDefs, out, false);
                        } else if (tag == L"a") {
                            std::wstring href = extractHtmlAttr(attrs, L"href");
                            if (opt.sanitize && !isSafeUrl(href)) href.clear();
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle, href,
                                             extractHtmlAttr(attrs, L"title"), curColor, depth + 1, opt, linkDefs, out,
                                             false);
                        } else if (tag == L"span") {
                            const Color sc = extractInlineStyleColor(extractHtmlAttr(attrs, L"style"));
                            parseInlinesImpl(body, baseOffset + gt + 1, curStyle, curLinkUrl, curLinkTitle,
                                             sc.a() > 0 ? sc : curColor, depth + 1, opt, linkDefs, out, false);
                        } else {
                            // 自定义安全标签（例如 <tip>角标</tip> / <self-btn>按钮</self-btn>）
                            out.push_back(MdInline{
                                .kind = MdInline::Kind::HtmlTag,
                                .style = curStyle,
                                .text = decodeHtmlEntities(body),
                                .tagName = tag,
                                .customColor = curColor,
                                .sourceOffset = baseOffset + i,
                            });
                        }
                        i = nextPos;
                        continue;
                    }
                }
            }
        }

        // 8. GFM 裸 URL 自动链接（http:// / https://）
        if (opt.enableGfm && curLinkUrl.empty() &&
            (text.substr(i, 7) == L"http://" || text.substr(i, 8) == L"https://") &&
            (i == 0 || !isAsciiAlnum(text[i - 1]))) {
            size_t k = i;
            while (k < n && !isAsciiSpace(text[k]) && text[k] != L'<' && text[k] != L'>' &&
                   text[k] != L'"' && text[k] != L'\'') {
                ++k;
            }
            while (k > i && (text[k - 1] == L'.' || text[k - 1] == L',' || text[k - 1] == L';' ||
                             text[k - 1] == L':' || text[k - 1] == L'!' || text[k - 1] == L'?' ||
                             text[k - 1] == L')')) {
                --k;
            }
            if (k > i + 8) {
                flushBuf();
                std::wstring u(text.substr(i, k - i));
                out.push_back(MdInline{
                    .kind = MdInline::Kind::Link,
                    .style = curStyle,
                    .text = u,
                    .url = std::move(u),
                    .sourceOffset = baseOffset + i,
                });
                i = k;
                continue;
            }
        }

        // 9. 删除线 ~~...~~（singleTilde=false）
        if (opt.enableGfm && ch == L'~' && i + 1 < n && text[i + 1] == L'~' &&
            (i + 2 < n && !isAsciiSpace(text[i + 2]))) {
            const size_t close = text.find(L"~~", i + 2);
            if (close != std::wstring_view::npos && close > i + 2 && !isAsciiSpace(text[close - 1])) {
                flushBuf();
                parseInlinesImpl(text.substr(i + 2, close - (i + 2)), baseOffset + i + 2,
                                 curStyle | kStyleStrike, curLinkUrl, curLinkTitle, curColor, depth + 1, opt,
                                 linkDefs, out, false);
                i = close + 2;
                continue;
            }
            // 流式未闭合删除线 ~~text...：仅对文档末尾短窗虚拟闭合
            if (allowAutoClose && (n - (i + 2)) <= 120 &&
                text.find(L'\n', i + 2) == std::wstring_view::npos) {
                std::wstring_view body = text.substr(i + 2);
                if (!body.empty() && body.back() == L'~') body.remove_suffix(1);
                if (!body.empty()) {
                    flushBuf();
                    parseInlinesImpl(body, baseOffset + i + 2, curStyle | kStyleStrike, curLinkUrl, curLinkTitle,
                                     curColor, depth + 1, opt, linkDefs, out, true);
                    i = n;
                    continue;
                }
            }
        }

        // 10. 粗斜体 / 加粗 / 斜体（*** / ** / * / ___ / __ / _）
        if (ch == L'*' || ch == L'_') {
            // 词内下划线不触发斜体（如 foo_bar_baz）
            const bool wordBefore = (i > 0 && isAsciiAlnum(text[i - 1]));
            if (ch == L'_' && wordBefore) {
                pushChar(ch, i++);
                continue;
            }

            size_t runLen = 1;
            while (i + runLen < n && text[i + runLen] == ch && runLen < 3) ++runLen;

            // 依次尝试 3(粗斜) -> 2(粗) -> 1(斜)
            bool matched = false;
            for (size_t tryLen = runLen; tryLen >= 1; --tryLen) {
                if (i + tryLen >= n || isAsciiSpace(text[i + tryLen])) continue;
                const std::wstring delim(tryLen, ch);
                size_t search = i + tryLen;
                size_t close = std::wstring_view::npos;
                while (search < n) {
                    size_t p = text.find(delim, search);
                    if (p == std::wstring_view::npos) break;
                    if (p > i + tryLen && !isAsciiSpace(text[p - 1])) {
                        const bool wordAfter = (p + tryLen < n && isAsciiAlnum(text[p + tryLen]));
                        if (ch == L'*' || !wordAfter) {
                            // 跳过行内代码内部的星号/下划线
                            size_t ticksBefore = 0;
                            for (size_t q = i + tryLen; q < p; ++q) {
                                if (text[q] == L'`') ++ticksBefore;
                            }
                            if ((ticksBefore % 2) == 0) {
                                close = p;
                                break;
                            }
                        }
                    }
                    search = p + 1;
                }
                if (close != std::wstring_view::npos) {
                    flushBuf();
                    uint16_t add = 0;
                    if (tryLen == 3) add = kStyleBold | kStyleItalic;
                    else if (tryLen == 2) add = kStyleBold;
                    else add = kStyleItalic;
                    parseInlinesImpl(text.substr(i + tryLen, close - (i + tryLen)), baseOffset + i + tryLen,
                                     static_cast<uint16_t>(curStyle | add), curLinkUrl, curLinkTitle, curColor,
                                     depth + 1, opt, linkDefs, out, false);
                    i = close + tryLen;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;
            // 流式未闭合双/三星号强调 ** / ***：仅对文档末尾短窗虚拟闭合（排除单 * 以免误伤 *ptr / 2*3）
            if (allowAutoClose && ch == L'*' && runLen >= 2 && i + runLen < n && !isAsciiSpace(text[i + runLen]) &&
                (n - (i + runLen)) <= 120 && text.find(L'\n', i + runLen) == std::wstring_view::npos) {
                std::wstring_view body = text.substr(i + runLen);
                size_t trailStars = 0;
                while (!body.empty() && body.back() == L'*' && trailStars < runLen) {
                    body.remove_suffix(1);
                    ++trailStars;
                }
                if (!body.empty()) {
                    flushBuf();
                    const uint16_t add = (runLen == 3) ? (kStyleBold | kStyleItalic) : kStyleBold;
                    parseInlinesImpl(body, baseOffset + i + runLen, static_cast<uint16_t>(curStyle | add),
                                     curLinkUrl, curLinkTitle, curColor, depth + 1, opt, linkDefs, out, true);
                    i = n;
                    continue;
                }
            }
        }

        // 11. HTML 实体 &...;
        if (ch == L'&') {
            const size_t semi = text.find(L';', i + 1);
            if (semi != std::wstring_view::npos && semi > i + 1 && semi - i <= 12) {
                std::wstring decoded;
                if (decodeSingleEntity(text.substr(i + 1, semi - (i + 1)), decoded)) {
                    if (buf.empty()) bufStartOffset = baseOffset + i;
                    buf.append(decoded);
                    i = semi + 1;
                    continue;
                }
            }
        }

        pushChar(ch, i++);
    }

    flushBuf();
}

}  // namespace

std::wstring normalizeLinkLabel(std::wstring_view raw) {
    std::wstring out;
    out.reserve(raw.size());
    bool prevSpace = true;
    for (wchar_t c : raw) {
        if (isAsciiSpace(c)) {
            if (!prevSpace) {
                out.push_back(L' ');
                prevSpace = true;
            }
        } else {
            out.push_back(asciiLower(c));
            prevSpace = false;
        }
    }
    if (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

std::wstring decodeHtmlEntities(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'&') {
            const size_t semi = s.find(L';', i + 1);
            if (semi != std::wstring_view::npos && semi > i + 1 && semi - i <= 12) {
                if (decodeSingleEntity(s.substr(i + 1, semi - (i + 1)), out)) {
                    i = semi;
                    continue;
                }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

Color parseCssColor(std::wstring_view s) {
    s = trimSpaces(s);
    if (s.empty()) return Color{ 0u };
    if (s[0] == L'#') {
        auto hex = [](wchar_t c) -> int {
            if (c >= L'0' && c <= L'9') return c - L'0';
            if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
            if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
            return -1;
        };
        if (s.size() == 4) {
            const int r = hex(s[1]), g = hex(s[2]), b = hex(s[3]);
            if (r >= 0 && g >= 0 && b >= 0) {
                const uint32_t argb = 0xFF000000u |
                                      (static_cast<uint32_t>(r * 17) << 16) |
                                      (static_cast<uint32_t>(g * 17) << 8) |
                                      static_cast<uint32_t>(b * 17);
                return Color(argb);
            }
        } else if (s.size() == 7) {
            const int r1 = hex(s[1]), r2 = hex(s[2]), g1 = hex(s[3]), g2 = hex(s[4]), b1 = hex(s[5]), b2 = hex(s[6]);
            if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0) {
                const uint32_t argb = 0xFF000000u |
                                      (static_cast<uint32_t>((r1 << 4) | r2) << 16) |
                                      (static_cast<uint32_t>((g1 << 4) | g2) << 8) |
                                      static_cast<uint32_t>((b1 << 4) | b2);
                return Color(argb);
            }
        }
        return Color{ 0u };
    }
    const std::wstring low = toLowerAscii(s);
    if (low == L"red") return Color(0xFFEF4444u);
    if (low == L"green") return Color(0xFF22C55Eu);
    if (low == L"blue") return Color(0xFF3B82F6u);
    if (low == L"orange") return Color(0xFFF97316u);
    if (low == L"purple") return Color(0xFFA855F7u);
    if (low == L"gray" || low == L"grey") return Color(0xFF6B7280u);
    return Color{ 0u };
}

void parseInlines(std::wstring_view text, size_t baseOffset, const ParseOptions& opt,
                  const std::unordered_map<std::wstring, MdLinkDef>& linkDefs,
                  std::vector<MdInline>& out, bool allowAutoClose) {
    out.clear();
    parseInlinesImpl(text, baseOffset, kStyleNone, std::wstring{}, std::wstring{}, Color{ 0u }, 0, opt, linkDefs, out,
                     allowAutoClose);
}

}  // namespace el::markdown::detail
