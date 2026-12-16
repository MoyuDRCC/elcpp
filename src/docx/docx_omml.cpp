// Office Math Markup Language (OMML) 递归解析与 LaTeX 线性转写实现。
#include "docx_omml.h"

#include "ooxml_text_util.h"
#include "utf.h"

#include <optional>
#include <vector>

namespace el::docx {
namespace {

constexpr int kMaxOmmlDepth = 32;

// 将 OMML 文本串转义为安全 LaTeX，并将常见 Unicode 数学符号转写为标准 LaTeX 命令
void appendEscapedMathText(std::wstring& out, std::wstring_view text, bool inEqArr) {
    for (wchar_t ch : text) {
        const uint32_t cp = static_cast<uint32_t>(ch);
        switch (cp) {
        case L'\\': out.append(L"\\backslash "); continue;
        case L'{':  out.append(L"\\{"); continue;
        case L'}':  out.append(L"\\}"); continue;
        case L'$':  out.append(L"\\$"); continue;
        case L'%':  out.append(L"\\%"); continue;
        case L'#':  out.append(L"\\#"); continue;
        case L'&':  out.append(inEqArr ? L"&" : L"\\&"); continue;
        case L'_':  out.append(L"\\_"); continue;
        case L'^':  out.append(L"\\^{}"); continue;
        case L'~':  out.append(L"\\sim "); continue;
        case 0x00B1u: out.append(L"\\pm "); continue;      // ±
        case 0x00D7u: out.append(L"\\times "); continue;   // ×
        case 0x00F7u: out.append(L"\\div "); continue;     // ÷
        case 0x00B7u:
        case 0x22C5u: out.append(L"\\cdot "); continue;    // · ⋅
        case 0x2212u: out.push_back(L'-'); continue;       // −
        case 0x221Eu: out.append(L"\\infty "); continue;   // ∞
        case 0x2202u: out.append(L"\\partial "); continue; // ∂
        case 0x2207u: out.append(L"\\nabla "); continue;   // ∇
        case 0x2248u: out.append(L"\\approx "); continue;  // ≈
        case 0x2260u: out.append(L"\\ne "); continue;      // ≠
        case 0x2264u: out.append(L"\\le "); continue;      // ≤
        case 0x2265u: out.append(L"\\ge "); continue;      // ≥
        case 0x2192u: out.append(L"\\to "); continue;      // →
        case 0x2190u: out.append(L"\\leftarrow "); continue;
        case 0x21D2u: out.append(L"\\Rightarrow "); continue;
        case 0x21D4u: out.append(L"\\Leftrightarrow "); continue;
        case 0x2208u: out.append(L"\\in "); continue;      // ∈
        case 0x2209u: out.append(L"\\notin "); continue;   // ∉
        case 0x2282u: out.append(L"\\subset "); continue;  // ⊂
        case 0x2286u: out.append(L"\\subseteq "); continue;// ⊆
        case 0x222Au: out.append(L"\\cup "); continue;     // ∪
        case 0x2229u: out.append(L"\\cap "); continue;     // ∩
        case 0x2200u: out.append(L"\\forall "); continue;  // ∀
        case 0x2203u: out.append(L"\\exists "); continue;  // ∃
        case 0x2205u: out.append(L"\\emptyset "); continue;// ∅
        case 0x2026u: out.append(L"\\dots "); continue;    // …
        // 常用小写希腊字母
        case 0x03B1u: out.append(L"\\alpha "); continue;
        case 0x03B2u: out.append(L"\\beta "); continue;
        case 0x03B3u: out.append(L"\\gamma "); continue;
        case 0x03B4u: out.append(L"\\delta "); continue;
        case 0x03B5u: out.append(L"\\varepsilon "); continue;
        case 0x03B6u: out.append(L"\\zeta "); continue;
        case 0x03B7u: out.append(L"\\eta "); continue;
        case 0x03B8u: out.append(L"\\theta "); continue;
        case 0x03B9u: out.append(L"\\iota "); continue;
        case 0x03BAu: out.append(L"\\kappa "); continue;
        case 0x03BBu: out.append(L"\\lambda "); continue;
        case 0x03BCu: out.append(L"\\mu "); continue;
        case 0x03BDu: out.append(L"\\nu "); continue;
        case 0x03BEu: out.append(L"\\xi "); continue;
        case 0x03C0u: out.append(L"\\pi "); continue;
        case 0x03C1u: out.append(L"\\rho "); continue;
        case 0x03C3u: out.append(L"\\sigma "); continue;
        case 0x03C4u: out.append(L"\\tau "); continue;
        case 0x03C5u: out.append(L"\\upsilon "); continue;
        case 0x03C6u: out.append(L"\\varphi "); continue;
        case 0x03C7u: out.append(L"\\chi "); continue;
        case 0x03C8u: out.append(L"\\psi "); continue;
        case 0x03C9u: out.append(L"\\omega "); continue;
        // 常用大写希腊字母
        case 0x0393u: out.append(L"\\Gamma "); continue;
        case 0x0394u: out.append(L"\\Delta "); continue;
        case 0x0398u: out.append(L"\\Theta "); continue;
        case 0x039Bu: out.append(L"\\Lambda "); continue;
        case 0x039Eu: out.append(L"\\Xi "); continue;
        case 0x03A0u: out.append(L"\\Pi "); continue;
        case 0x03A3u: out.append(L"\\Sigma "); continue;
        case 0x03A6u: out.append(L"\\Phi "); continue;
        case 0x03A8u: out.append(L"\\Psi "); continue;
        case 0x03A9u: out.append(L"\\Omega "); continue;
        default:
            break;
        }
        out.push_back(ch);
    }
}

// 将纯 ASCII 字母函数名/极限算子转为标准正体 LaTeX 命令或 \operatorname{...}
std::wstring formatOperatorName(const std::wstring& raw) {
    std::wstring_view s = raw;
    while (!s.empty() && s.front() == L' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == L' ') s.remove_suffix(1);
    if (s.size() > 9u && s.substr(0, 8) == L"\\mathrm{" && s.back() == L'}') {
        s = s.substr(8, s.size() - 9u);
    }
    if (s.size() < 2u) return raw;
    for (wchar_t ch : s) {
        if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z'))) return raw;
    }
    static constexpr std::wstring_view kBuiltinOps[] = {
        L"sin", L"cos", L"tan", L"cot", L"sec", L"csc",
        L"arcsin", L"arccos", L"arctan", L"sinh", L"cosh", L"tanh", L"coth",
        L"log", L"ln", L"lg", L"lim", L"limsup", L"liminf",
        L"max", L"min", L"sup", L"inf", L"exp", L"det", L"dim",
        L"gcd", L"hom", L"ker", L"arg", L"deg", L"Pr",
    };
    for (std::wstring_view op : kBuiltinOps) {
        if (s == op) return L"\\" + std::wstring(s);
    }
    return L"\\operatorname{" + std::wstring(s) + L"}";
}

std::wstring mapNaryOperator(std::wstring_view chr) {
    if (chr.empty()) return L"\\int";
    const uint32_t cp = static_cast<uint32_t>(chr.front());
    switch (cp) {
    case 0x2211u: return L"\\sum";
    case 0x220Fu: return L"\\prod";
    case 0x2210u: return L"\\coprod";
    case 0x222Bu: return L"\\int";
    case 0x222Cu: return L"\\iint";
    case 0x222Du: return L"\\iiint";
    case 0x222Eu: return L"\\oint";
    case 0x22C3u:
    case 0x222Au: return L"\\bigcup";
    case 0x22C2u:
    case 0x2229u: return L"\\bigcap";
    default: return L"\\int";
    }
}

// 仅输出 LaTeX \left/\right 合法定界符，未知字符回退为空定界符 "." 防止 KaTeX 报错
std::wstring mapDelimiter(std::wstring_view delim) {
    if (delim.empty()) return L".";
    const uint32_t cp = static_cast<uint32_t>(delim.front());
    switch (cp) {
    case L'{': return L"\\{";
    case L'}': return L"\\}";
    case L'(': return L"(";
    case L')': return L")";
    case L'[': return L"[";
    case L']': return L"]";
    case L'|': return L"|";
    case L'/': return L"/";
    case L'\\': return L"\\backslash";
    case L'.': return L".";
    case 0x2016u: return L"\\|";
    case 0x2329u:
    case 0x27E8u: return L"\\langle";
    case 0x232Au:
    case 0x27E9u: return L"\\rangle";
    case 0x2308u: return L"\\lceil";
    case 0x2309u: return L"\\rceil";
    case 0x230Au: return L"\\lfloor";
    case 0x230Bu: return L"\\rfloor";
    default: return L".";
    }
}

std::wstring mapAccentCmd(std::wstring_view chr) {
    if (chr.empty()) return L"\\hat";
    const uint32_t cp = static_cast<uint32_t>(chr.front());
    switch (cp) {
    case 0x0302u:
    case L'^': return L"\\hat";
    case 0x0303u:
    case L'~': return L"\\tilde";
    case 0x0304u:
    case 0x0305u:
    case 0x00AFu: return L"\\bar";
    case 0x20D7u:
    case 0x2192u: return L"\\vec";
    case 0x0307u: return L"\\dot";
    case 0x0308u: return L"\\ddot";
    default: return L"\\hat";
    }
}

bool endsWithPr(std::string_view tag) noexcept {
    return tag.size() >= 2u && tag[tag.size() - 2u] == 'P' && tag[tag.size() - 1u] == 'r';
}

std::wstring applyRunStyleWrapper(std::wstring body, bool nor, std::string_view sty, std::string_view scr) {
    if (body.empty()) return body;
    bool hasScr = false;
    if (scr == "double-struck") {
        body = L"\\mathbb{" + body + L"}";
        hasScr = true;
    } else if (scr == "fraktur") {
        body = L"\\mathfrak{" + body + L"}";
        hasScr = true;
    } else if (scr == "script") {
        body = L"\\mathcal{" + body + L"}";
        hasScr = true;
    }

    if (sty == "bi") {
        body = L"\\boldsymbol{" + body + L"}";
    } else if (sty == "b") {
        body = (hasScr ? L"\\boldsymbol{" : L"\\mathbf{") + body + L"}";
    } else if (sty == "p") {
        if (!hasScr) body = L"\\mathrm{" + body + L"}";
    } else if (nor && !hasScr) {
        body = L"\\mathrm{" + body + L"}";
    }
    return body;
}

std::wstring parseContainer(ooxml::XmlCursor& cur, std::string_view endTag, int depth, bool inEqArr);

// 解析 <m:r>：读取 <m:rPr> 字体风格（nor/sty/scr）与 <m:t> 文本，eqArr 中保留裸对齐符 &
std::wstring parseRun(ooxml::XmlCursor& cur, bool inEqArr) {
    bool nor = false;
    std::string sty;
    std::string scr;
    std::wstring rawText;

    ooxml::forEachXmlChild(cur, "r", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (tok.name == "rPr" && !isEmpty) {
            ooxml::forEachXmlChild(cur, "rPr", [&](const ooxml::XmlToken& pt, bool) {
                if (pt.name == "nor") {
                    nor = ooxml::getXmlAttrBool(pt.rawAttrs, "val", true, true);
                } else if (pt.name == "sty") {
                    sty = ooxml::getXmlAttr(pt.rawAttrs, "val");
                } else if (pt.name == "scr") {
                    scr = ooxml::getXmlAttr(pt.rawAttrs, "val");
                }
                return false;
            });
            return true;
        }
        if (tok.name == "t" && !isEmpty) {
            rawText.append(el::detail::utf8ToWide(cur.readElementText("t", false)));
            return true;
        }
        return false;
    });

    if (rawText.empty()) return {};
    const bool needWrap = nor || !sty.empty() || !scr.empty();
    if (!inEqArr || !needWrap) {
        std::wstring escaped;
        appendEscapedMathText(escaped, rawText, inEqArr);
        return needWrap ? applyRunStyleWrapper(std::move(escaped), nor, sty, scr) : escaped;
    }

    // eqArr 内若含对齐符 &，按 & 分段包裹样式，防止生成非法 \mathrm{&}
    std::wstring out;
    size_t pos = 0;
    while (pos <= rawText.size()) {
        const size_t amp = rawText.find(L'&', pos);
        const std::wstring_view seg = (amp == std::wstring::npos)
                                          ? std::wstring_view(rawText).substr(pos)
                                          : std::wstring_view(rawText).substr(pos, amp - pos);
        if (!seg.empty()) {
            std::wstring escaped;
            appendEscapedMathText(escaped, seg, false);
            out.append(applyRunStyleWrapper(std::move(escaped), nor, sty, scr));
        }
        if (amp == std::wstring::npos) break;
        out.push_back(L'&');
        pos = amp + 1u;
    }
    return out;
}

std::wstring parseFraction(ooxml::XmlCursor& cur, int depth) {
    bool noBar = false;
    std::wstring num;
    std::wstring den;
    ooxml::forEachXmlChild(cur, "f", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "fPr") {
            ooxml::forEachXmlChild(cur, "fPr", [&](const ooxml::XmlToken& pt, bool) {
                if (pt.name == "type" && ooxml::getXmlAttr(pt.rawAttrs, "val") == "noBar") noBar = true;
                return false;
            });
            return true;
        }
        if (tok.name == "num") { num = parseContainer(cur, "num", depth + 1, false); return true; }
        if (tok.name == "den") { den = parseContainer(cur, "den", depth + 1, false); return true; }
        return false;
    });
    return (noBar ? L"\\binom{" : L"\\frac{") + num + L"}{" + den + L"}";
}

std::wstring parseScript(ooxml::XmlCursor& cur, std::string_view tag, int depth) {
    std::wstring base;
    std::wstring sub;
    std::wstring sup;
    ooxml::forEachXmlChild(cur, tag, [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "e") { base = parseContainer(cur, "e", depth + 1, false); return true; }
        if (tok.name == "sub") { sub = parseContainer(cur, "sub", depth + 1, false); return true; }
        if (tok.name == "sup") { sup = parseContainer(cur, "sup", depth + 1, false); return true; }
        return false;
    });
    if (tag == "sPre") {
        std::wstring out = L"{}";
        if (!sub.empty()) out += L"_{" + sub + L"}";
        if (!sup.empty()) out += L"^{" + sup + L"}";
        out += L"{" + base + L"}";
        return out;
    }
    std::wstring out = L"{" + base + L"}";
    if (!sub.empty()) out += L"_{" + sub + L"}";
    if (!sup.empty()) out += L"^{" + sup + L"}";
    return out;
}

std::wstring parseRadical(ooxml::XmlCursor& cur, int depth) {
    std::wstring deg;
    std::wstring expr;
    ooxml::forEachXmlChild(cur, "rad", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "deg") { deg = parseContainer(cur, "deg", depth + 1, false); return true; }
        if (tok.name == "e") { expr = parseContainer(cur, "e", depth + 1, false); return true; }
        return false;
    });
    if (!deg.empty()) return L"\\sqrt[" + deg + L"]{" + expr + L"}";
    return L"\\sqrt{" + expr + L"}";
}

std::wstring parseNary(ooxml::XmlCursor& cur, int depth) {
    std::wstring chr;
    std::wstring sub;
    std::wstring sup;
    std::wstring expr;
    ooxml::forEachXmlChild(cur, "nary", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "naryPr") {
            ooxml::forEachXmlChild(cur, "naryPr", [&](const ooxml::XmlToken& pt, bool) {
                if (pt.name == "chr") chr = el::detail::utf8ToWide(ooxml::getXmlAttr(pt.rawAttrs, "val"));
                return false;
            });
            return true;
        }
        if (tok.name == "sub") { sub = parseContainer(cur, "sub", depth + 1, false); return true; }
        if (tok.name == "sup") { sup = parseContainer(cur, "sup", depth + 1, false); return true; }
        if (tok.name == "e") { expr = parseContainer(cur, "e", depth + 1, false); return true; }
        return false;
    });
    std::wstring out = mapNaryOperator(chr);
    if (!sub.empty()) out += L"_{" + sub + L"}";
    if (!sup.empty()) out += L"^{" + sup + L"}";
    if (!expr.empty()) out += L" " + expr;
    return out;
}

std::wstring parseDelimited(ooxml::XmlCursor& cur, int depth) {
    std::wstring begChr = L"(";
    std::wstring endChr = L")";
    std::wstring sepChr = L",";
    std::vector<std::wstring> items;
    ooxml::forEachXmlChild(cur, "d", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "dPr") {
            ooxml::forEachXmlChild(cur, "dPr", [&](const ooxml::XmlToken& pt, bool) {
                std::string val;
                if (pt.name == "begChr" && ooxml::readXmlAttr(pt.rawAttrs, "val", &val)) {
                    begChr = el::detail::utf8ToWide(val);
                } else if (pt.name == "endChr" && ooxml::readXmlAttr(pt.rawAttrs, "val", &val)) {
                    endChr = el::detail::utf8ToWide(val);
                } else if (pt.name == "sepChr" && ooxml::readXmlAttr(pt.rawAttrs, "val", &val)) {
                    sepChr = el::detail::utf8ToWide(val);
                }
                return false;
            });
            return true;
        }
        if (tok.name == "e") {
            items.push_back(parseContainer(cur, "e", depth + 1, false));
            return true;
        }
        return false;
    });
    std::wstring escapedSep;
    appendEscapedMathText(escapedSep, sepChr, false);
    std::wstring out = L"\\left" + mapDelimiter(begChr) + L" ";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0u) out += escapedSep + L" ";
        out += items[i];
    }
    out += L" \\right" + mapDelimiter(endChr);
    return out;
}

std::wstring parseMatrix(ooxml::XmlCursor& cur, int depth) {
    std::vector<std::vector<std::wstring>> rows;
    ooxml::forEachXmlChild(cur, "m", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (!isEmpty && tok.name == "mr") {
            std::vector<std::wstring> cells;
            ooxml::forEachXmlChild(cur, "mr", [&](const ooxml::XmlToken& rt, bool rEmpty) {
                if (!rEmpty && rt.name == "e") {
                    cells.push_back(parseContainer(cur, "e", depth + 1, false));
                    return true;
                }
                return false;
            });
            rows.push_back(std::move(cells));
            return true;
        }
        return false;
    });
    std::wstring out = L"\\begin{matrix}";
    for (size_t r = 0; r < rows.size(); ++r) {
        if (r > 0u) out.append(L" \\\\ ");
        for (size_t c = 0; c < rows[r].size(); ++c) {
            if (c > 0u) out.append(L" & ");
            out.append(rows[r][c]);
        }
    }
    out.append(L"\\end{matrix}");
    return out;
}

std::wstring parseAccent(ooxml::XmlCursor& cur, int depth) {
    std::wstring chr;
    std::wstring expr;
    ooxml::forEachXmlChild(cur, "acc", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "accPr") {
            ooxml::forEachXmlChild(cur, "accPr", [&](const ooxml::XmlToken& pt, bool) {
                if (pt.name == "chr") chr = el::detail::utf8ToWide(ooxml::getXmlAttr(pt.rawAttrs, "val"));
                return false;
            });
            return true;
        }
        if (tok.name == "e") { expr = parseContainer(cur, "e", depth + 1, false); return true; }
        return false;
    });
    return mapAccentCmd(chr) + L"{" + expr + L"}";
}

std::wstring parseBar(ooxml::XmlCursor& cur, int depth) {
    bool isBottom = false;
    std::wstring expr;
    ooxml::forEachXmlChild(cur, "bar", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "barPr") {
            ooxml::forEachXmlChild(cur, "barPr", [&](const ooxml::XmlToken& pt, bool) {
                if (pt.name == "pos" && ooxml::getXmlAttr(pt.rawAttrs, "val") == "bot") isBottom = true;
                return false;
            });
            return true;
        }
        if (tok.name == "e") { expr = parseContainer(cur, "e", depth + 1, false); return true; }
        return false;
    });
    return (isBottom ? L"\\underline{" : L"\\overline{") + expr + L"}";
}

// 解析 <m:groupChr>（默认下方大括号 \underbrace，pos="top" 或 ⏞ 转为 \overbrace）
std::wstring parseGroupChr(ooxml::XmlCursor& cur, int depth) {
    std::wstring chr;
    std::optional<bool> posTop;
    std::wstring expr;
    ooxml::forEachXmlChild(cur, "groupChr", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "groupChrPr") {
            ooxml::forEachXmlChild(cur, "groupChrPr", [&](const ooxml::XmlToken& pt, bool) {
                if (pt.name == "chr") {
                    chr = el::detail::utf8ToWide(ooxml::getXmlAttr(pt.rawAttrs, "val"));
                } else if (pt.name == "pos") {
                    const std::string v = ooxml::getXmlAttr(pt.rawAttrs, "val");
                    if (v == "top") posTop = true;
                    else if (v == "bot") posTop = false;
                }
                return false;
            });
            return true;
        }
        if (tok.name == "e") { expr = parseContainer(cur, "e", depth + 1, false); return true; }
        return false;
    });
    const uint32_t cp = chr.empty() ? 0x23DFu : static_cast<uint32_t>(chr.front());
    const bool isTop = posTop.value_or(cp == 0x23DEu);
    if (cp == 0x2192u && isTop) return L"\\overrightarrow{" + expr + L"}";
    if (cp == 0x2190u && isTop) return L"\\overleftarrow{" + expr + L"}";
    return (isTop ? L"\\overbrace{" : L"\\underbrace{") + expr + L"}";
}

std::wstring parseLimit(ooxml::XmlCursor& cur, std::string_view tag, bool upper, int depth) {
    std::wstring expr;
    std::wstring lim;
    ooxml::forEachXmlChild(cur, tag, [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "e") { expr = parseContainer(cur, "e", depth + 1, false); return true; }
        if (tok.name == "lim") { lim = parseContainer(cur, "lim", depth + 1, false); return true; }
        return false;
    });
    expr = formatOperatorName(expr);
    if (lim.empty()) return expr;
    return (upper ? L"\\overset{" : L"\\underset{") + lim + L"}{" + expr + L"}";
}

std::wstring parseFunc(ooxml::XmlCursor& cur, int depth) {
    std::wstring fname;
    std::wstring expr;
    ooxml::forEachXmlChild(cur, "func", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "fName") { fname = parseContainer(cur, "fName", depth + 1, false); return true; }
        if (tok.name == "e") { expr = parseContainer(cur, "e", depth + 1, false); return true; }
        return false;
    });
    fname = formatOperatorName(fname);
    return fname + L" " + expr;
}

std::wstring parseEqArr(ooxml::XmlCursor& cur, int depth) {
    std::vector<std::wstring> lines;
    ooxml::forEachXmlChild(cur, "eqArr", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (!isEmpty && tok.name == "e") {
            lines.push_back(parseContainer(cur, "e", depth + 1, true));
            return true;
        }
        return false;
    });
    std::wstring out = L"\\begin{aligned}";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0u) out.append(L" \\\\ ");
        out.append(lines[i]);
    }
    out.append(L"\\end{aligned}");
    return out;
}

std::wstring parseContainer(ooxml::XmlCursor& cur, std::string_view endTag, int depth, bool inEqArr) {
    if (depth > kMaxOmmlDepth) {
        cur.skipElement(endTag);
        return {};
    }
    std::wstring out;
    ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "r") { out.append(parseRun(cur, inEqArr)); return true; }
        if (tok.name == "f") { out.append(parseFraction(cur, depth)); return true; }
        if (tok.name == "sSup" || tok.name == "sSub" || tok.name == "sSubSup" || tok.name == "sPre") {
            out.append(parseScript(cur, tok.name, depth));
            return true;
        }
        if (tok.name == "rad") { out.append(parseRadical(cur, depth)); return true; }
        if (tok.name == "nary") { out.append(parseNary(cur, depth)); return true; }
        if (tok.name == "d") { out.append(parseDelimited(cur, depth)); return true; }
        if (tok.name == "m") { out.append(parseMatrix(cur, depth)); return true; }
        if (tok.name == "acc") { out.append(parseAccent(cur, depth)); return true; }
        if (tok.name == "bar") { out.append(parseBar(cur, depth)); return true; }
        if (tok.name == "groupChr") { out.append(parseGroupChr(cur, depth)); return true; }
        if (tok.name == "limLow") { out.append(parseLimit(cur, "limLow", false, depth)); return true; }
        if (tok.name == "limUpp") { out.append(parseLimit(cur, "limUpp", true, depth)); return true; }
        if (tok.name == "func") { out.append(parseFunc(cur, depth)); return true; }
        if (tok.name == "eqArr") { out.append(parseEqArr(cur, depth)); return true; }
        if (tok.name == "e" || tok.name == "box" || tok.name == "borderBox" || tok.name == "oMath") {
            out.append(parseContainer(cur, tok.name, depth + 1, inEqArr));
            return true;
        }
        if (endsWithPr(tok.name)) return false;
        // 未知容器继续向下提取内部公式，避免丢弃合法子表达式
        out.append(parseContainer(cur, tok.name, depth + 1, inEqArr));
        return true;
    });
    return out;
}

}  // namespace

std::wstring parseOmmlToLatex(ooxml::XmlCursor& cur, std::string_view endTag) {
    return parseContainer(cur, endTag, 0, false);
}

}  // namespace el::docx
