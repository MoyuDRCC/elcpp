// Word (.docx) 流式加载器：ZIP 部件发现、样式/编号级联、表格归并与 OMML/媒体提取。
#include "el/docx/document.h"

#include "docx_loader_internal.h"
#include "docx_omml.h"
#include "ooxml_text_util.h"
#include "units.h"
#include "utf.h"
#include "zip_archive.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace el::docx {
namespace {

bool setError(std::string* out, std::string_view msg) {
    if (out) out->assign(msg);
    return false;
}

// 从 header*.xml / footer*.xml 提取压缩后的单行摘要文本
std::wstring extractHeaderFooterSummary(std::string_view xml) {
    ooxml::XmlCursor cur(xml);
    ooxml::XmlToken tok;
    std::wstring out;
    bool prevSpace = true;
    auto pushSpace = [&]() {
        if (!prevSpace && !out.empty()) {
            out.push_back(L' ');
            prevSpace = true;
        }
    };
    while (cur.next(&tok)) {
        if (tok.kind == ooxml::XmlEventKind::StartTag && tok.name == "t") {
            for (wchar_t ch : el::detail::utf8ToWide(cur.readElementText("t", false))) {
                if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n') pushSpace();
                else { out.push_back(ch); prevSpace = false; }
                if (out.size() >= 200u) return ooxml::trimWideWhitespace(out);
            }
        } else if (tok.kind != ooxml::XmlEventKind::EndTag && (tok.name == "tab" || tok.name == "br")) {
            pushSpace();
        }
    }
    return ooxml::trimWideWhitespace(out);
}

// 从 VML style 解析 CSS 尺寸属性（如 "width:240pt;height:120pt"）
float parseCssDimensionDip(std::string_view style, std::string_view prop) noexcept {
    auto trim = [](std::string_view s) {
        while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
        while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
        return s;
    };
    for (size_t pos = 0; pos < style.size();) {
        size_t semi = style.find(';', pos);
        if (semi == std::string_view::npos) semi = style.size();
        const std::string_view decl = style.substr(pos, semi - pos);
        pos = semi + 1u;
        const size_t colon = decl.find(':');
        if (colon == std::string_view::npos || trim(decl.substr(0, colon)) != prop) continue;
        const std::string_view val = trim(decl.substr(colon + 1u));
        double num = 0.0;
        const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), num);
        if (ec != std::errc{} || num <= 0.0) continue;
        const std::string_view unit(ptr, static_cast<size_t>((val.data() + val.size()) - ptr));
        if (unit == "pt") return ooxml::ptToDip(static_cast<float>(num));
        if (unit == "in") return static_cast<float>(num * 96.0);
        if (unit == "cm") return static_cast<float>(num * (96.0 / 2.54));
        if (unit == "mm") return static_cast<float>(num * (96.0 / 25.4));
        if (unit == "px" || unit.empty()) return static_cast<float>(num);
    }
    return 0.f;
}

std::wstring decodeWordSym(std::string_view rawAttrs) {
    std::string_view hex;
    if (!ooxml::readXmlAttrRaw(rawAttrs, "char", &hex) || hex.empty()) return {};
    uint32_t cp = 0u;
    const auto [ptr, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), cp, 16);
    if (ec != std::errc{} || ptr != hex.data() + hex.size() || cp == 0u) return {};
    std::wstring text(1u, static_cast<wchar_t>(cp <= 0xFFFFu ? cp : 0xFFFDu));
    std::wstring font = el::detail::utf8ToWide(ooxml::getXmlAttr(rawAttrs, "font"));
    if (font.empty() && cp >= 0xF000u && cp <= 0xF0FFu) font = L"Symbol";
    ooxml::normalizeOfficeBulletChar(&text, &font);
    return text;
}

void appendInlineText(std::vector<ooxml::InlineItem>& inlines, std::wstring_view text,
                      const ooxml::RunStyle& style, const std::wstring& hyperlinkUrl) {
    if (text.empty()) return;
    if (!inlines.empty()) {
        auto& prev = inlines.back();
        if (prev.kind == ooxml::InlineKind::Text && prev.style == style && prev.hyperlinkUrl == hyperlinkUrl) {
            prev.text.append(text);
            return;
        }
    }
    inlines.push_back(ooxml::InlineItem{ ooxml::InlineKind::Text, std::wstring(text), hyperlinkUrl, style, 0u, 0.f, 0.f });
}

}  // namespace

uint32_t DocxParserCtx::registerImageByRelId(std::string_view rId) {
    if (rId.empty()) return 0u;
    const ooxml::Relationship* rel = docRels.findRel(rId);
    return (rel && !rel->external) ? mediaBuilder.registerPart(rel->target) : 0u;
}

std::wstring DocxParserCtx::resolveHyperlinkUrl(std::string_view rawAttrs, const std::wstring& fallback) const {
    if (const std::string rId = ooxml::getXmlRelIdAttr(rawAttrs, "id"); !rId.empty()) {
        if (const ooxml::Relationship* rel = docRels.findRel(rId)) return el::detail::utf8ToWide(rel->target);
    }
    if (const std::string anchor = ooxml::getXmlAttr(rawAttrs, "anchor"); !anchor.empty()) {
        return L"#" + el::detail::utf8ToWide(anchor);
    }
    return fallback;
}

// 解析 <w:sectPr> 页面尺寸、页边距与页眉页脚引用
void DocxParserCtx::parseSectPr(ooxml::XmlCursor& cur) {
    ooxml::forEachXmlChild(cur, "sectPr", [&](const ooxml::XmlToken& tok, bool) {
        if (tok.name == "pgSz") {
            const int64_t w = ooxml::getXmlAttrInt(tok.rawAttrs, "w", 0);
            const int64_t h = ooxml::getXmlAttrInt(tok.rawAttrs, "h", 0);
            if (w > 0 && h > 0) {
                float wf = ooxml::twipToDip(w), hf = ooxml::twipToDip(h);
                if (ooxml::getXmlAttr(tok.rawAttrs, "orient") == "landscape" && wf < hf) std::swap(wf, hf);
                doc.pageSpec.pageWidthDip = wf;
                doc.pageSpec.pageHeightDip = hf;
            }
        } else if (tok.name == "pgMar") {
            if (const auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "top"); v && *v >= 0) doc.pageSpec.marginTop = ooxml::twipToDip(*v);
            if (const auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "bottom"); v && *v >= 0) doc.pageSpec.marginBottom = ooxml::twipToDip(*v);
            if (const auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "left"); v && *v >= 0) doc.pageSpec.marginLeft = ooxml::twipToDip(*v);
            if (const auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "right"); v && *v >= 0) doc.pageSpec.marginRight = ooxml::twipToDip(*v);
        } else if (tok.name == "headerReference" || tok.name == "footerReference") {
            const std::string rId = ooxml::getXmlRelIdAttr(tok.rawAttrs, "id");
            const std::string type = ooxml::getXmlAttr(tok.rawAttrs, "type");
            const bool isHdr = (tok.name == "headerReference");
            bool& hasDef = isHdr ? hasDefaultHeaderRef : hasDefaultFooterRef;
            std::string& dst = isHdr ? headerRelId : footerRelId;
            if (!rId.empty() && (!hasDef || type == "default")) {
                dst = rId;
                if (type == "default" || type.empty()) hasDef = true;
            }
        }
        return false;
    });
}

// 统一解析 <w:drawing>（支持组合多图、a:ext 尺寸回退及图文共存文本框）与旧版 VML 图像
void DocxParserCtx::parseImageContainer(ooxml::XmlCursor& cur, std::string_view endTag, bool isVml,
                                        const ooxml::RunStyle& style, const std::wstring& hyperlinkUrl,
                                        std::vector<ooxml::InlineItem>& outInlines) {
    struct PendingImage {
        uint32_t mediaId = 0u;
        float wDip = 0.f;
        float hDip = 0.f;
    };
    float wpW = 0.f, wpH = 0.f;
    float fallbackExtW = 0.f, fallbackExtH = 0.f;
    float vmlW = 0.f, vmlH = 0.f;
    std::vector<PendingImage> images;
    std::wstring txbxText;
    bool needTxbxParaSep = false;
    std::vector<std::pair<size_t, size_t>> acStack;
    int nestDepth = 0;

    ooxml::XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == ooxml::XmlEventKind::StartTag && tok.name == endTag) { ++nestDepth; continue; }
        if (tok.kind == ooxml::XmlEventKind::EndTag && tok.name == endTag) {
            if (nestDepth == 0) break;
            --nestDepth;
            continue;
        }
        if (!isVml && tok.kind == ooxml::XmlEventKind::EndTag) {
            if (tok.name == "p" && !txbxText.empty()) needTxbxParaSep = true;
            else if (tok.name == "AlternateContent" && !acStack.empty()) acStack.pop_back();
            continue;
        }
        if (tok.kind != ooxml::XmlEventKind::StartTag && tok.kind != ooxml::XmlEventKind::EmptyTag) continue;
        const bool isStart = (tok.kind == ooxml::XmlEventKind::StartTag);

        if (!isVml) {
            if (tok.name == "AlternateContent" && isStart) {
                acStack.emplace_back(images.size(), txbxText.size());
            } else if (tok.name == "Fallback" && isStart) {
                const bool produced = acStack.empty()
                                          ? (!images.empty() || !txbxText.empty())
                                          : (images.size() > acStack.back().first || txbxText.size() > acStack.back().second);
                if (produced) cur.skipElement("Fallback");
            } else if (tok.name == "extent" && wpW <= 0.f && wpH <= 0.f) {
                if (const int64_t cx = ooxml::getXmlAttrInt(tok.rawAttrs, "cx", 0); cx > 0) wpW = ooxml::emuToDip(cx);
                if (const int64_t cy = ooxml::getXmlAttrInt(tok.rawAttrs, "cy", 0); cy > 0) wpH = ooxml::emuToDip(cy);
            } else if (tok.name == "ext") {
                const int64_t cx = ooxml::getXmlAttrInt(tok.rawAttrs, "cx", 0);
                const int64_t cy = ooxml::getXmlAttrInt(tok.rawAttrs, "cy", 0);
                if (cx > 0 && cy > 0) {
                    const float ew = ooxml::emuToDip(cx);
                    const float eh = ooxml::emuToDip(cy);
                    if (!images.empty() && images.back().wDip <= 0.f && images.back().hDip <= 0.f) {
                        images.back().wDip = ew;
                        images.back().hDip = eh;
                    } else if (fallbackExtW <= 0.f && fallbackExtH <= 0.f) {
                        fallbackExtW = ew;
                        fallbackExtH = eh;
                    }
                }
            } else if (tok.name == "blip") {
                std::string rId = ooxml::getXmlAttr(tok.rawAttrs, "embed");
                if (rId.empty()) rId = ooxml::getXmlAttr(tok.rawAttrs, "link");
                if (const uint32_t mid = registerImageByRelId(rId); mid != 0u) {
                    images.push_back(PendingImage{ mid, 0.f, 0.f });
                }
            } else if (tok.name == "t" && isStart) {
                const std::wstring chunk = el::detail::utf8ToWide(cur.readElementText("t", false));
                if (!chunk.empty()) {
                    if (needTxbxParaSep && !txbxText.empty()) txbxText.push_back(L' ');
                    needTxbxParaSep = false;
                    txbxText += chunk;
                }
            }
        } else {
            if (tok.name == "shape" || tok.name == "rect" || tok.name == "oval") {
                const std::string st = ooxml::getXmlAttr(tok.rawAttrs, "style");
                if (const float w = parseCssDimensionDip(st, "width"); w > 0.f) vmlW = w;
                if (const float h = parseCssDimensionDip(st, "height"); h > 0.f) vmlH = h;
            } else if (tok.name == "imagedata") {
                std::string rId = ooxml::getXmlRelIdAttr(tok.rawAttrs, "id");
                if (rId.empty()) rId = ooxml::getXmlRelIdAttr(tok.rawAttrs, "relid");
                if (const uint32_t mid = registerImageByRelId(rId); mid != 0u) {
                    images.push_back(PendingImage{ mid, vmlW, vmlH });
                }
            }
        }
    }

    const bool singleImg = (images.size() == 1u);
    for (const PendingImage& img : images) {
        float w = 0.f;
        float h = 0.f;
        if (isVml) {
            w = img.wDip;
            h = img.hDip;
        } else if (singleImg) {
            w = (wpW > 1.f) ? wpW : ((img.wDip > 1.f) ? img.wDip : fallbackExtW);
            h = (wpH > 1.f) ? wpH : ((img.hDip > 1.f) ? img.hDip : fallbackExtH);
        } else {
            w = (img.wDip > 1.f) ? img.wDip : ((wpW > 1.f) ? wpW : fallbackExtW);
            h = (img.hDip > 1.f) ? img.hDip : ((wpH > 1.f) ? wpH : fallbackExtH);
        }
        outInlines.push_back(ooxml::InlineItem{
            ooxml::InlineKind::Image, {}, hyperlinkUrl, style, img.mediaId,
            w > 1.f ? w : 160.f, h > 1.f ? h : 120.f
        });
    }
    if (!txbxText.empty()) {
        appendInlineText(outInlines, txbxText, style, hyperlinkUrl);
    }
}

void DocxParserCtx::parseRun(ooxml::XmlCursor& cur, const RunPropsPatch& paraRunBase, const std::wstring& hyperlinkUrl,
                             bool allowPageSplit, std::vector<ooxml::InlineItem>& curInlines,
                             std::vector<std::vector<ooxml::InlineItem>>& splitSegments) {
    RunPropsPatch directRPr;
    std::string charStyleId;
    ooxml::RunStyle resolvedStyle;
    bool styleResolved = false;

    auto ensureStyle = [&]() -> const ooxml::RunStyle& {
        if (!styleResolved) {
            resolvedStyle = styles.resolveRun(paraRunBase, charStyleId, &directRPr);
            if (!hyperlinkUrl.empty()) {
                // 按字符级补丁判定：仅当未显式指定字符样式/直接属性颜色与下划线时应用主题超链接样式
                RunPropsPatch charPatch;
                styles.collectCharStylePatch(charStyleId, &charPatch);
                if (!directRPr.colorArgb && !charPatch.colorArgb) resolvedStyle.colorArgb = theme.colors[10];
                if (!directRPr.underline && !charPatch.underline) resolvedStyle.underline = ooxml::DocUnderline::Single;
            }
            styleResolved = true;
        }
        return resolvedStyle;
    };
    auto pushKind = [&](ooxml::InlineKind k) {
        curInlines.push_back({ k, {}, hyperlinkUrl, ensureStyle(), 0u, 0.f, 0.f });
    };

    ooxml::forEachXmlChild(cur, "r", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (tok.name == "rPr" && !isEmpty) {
            parseRunProps(cur, theme, &directRPr, &charStyleId);
            styleResolved = false;
            return true;
        }
        if (tok.name == "t" && !isEmpty) {
            appendInlineText(curInlines, el::detail::utf8ToWide(cur.readElementText("t", false)), ensureStyle(), hyperlinkUrl);
            return true;
        }
        if (tok.name == "tab") {
            pushKind(ooxml::InlineKind::Tab);
        } else if (tok.name == "br") {
            if (ooxml::getXmlAttr(tok.rawAttrs, "type") == "page" && allowPageSplit) {
                splitSegments.push_back(std::move(curInlines));
                curInlines.clear();
            } else {
                pushKind(ooxml::InlineKind::LineBreak);
            }
        } else if (tok.name == "cr") {
            pushKind(ooxml::InlineKind::LineBreak);
        } else if (tok.name == "noBreakHyphen") {
            appendInlineText(curInlines, L"-", ensureStyle(), hyperlinkUrl);
        } else if (tok.name == "sym") {
            if (const std::wstring sym = decodeWordSym(tok.rawAttrs); !sym.empty()) {
                appendInlineText(curInlines, sym, ensureStyle(), hyperlinkUrl);
            }
        } else if (tok.name == "drawing" && !isEmpty) {
            parseImageContainer(cur, "drawing", false, ensureStyle(), hyperlinkUrl, curInlines);
            return true;
        } else if ((tok.name == "pict" || tok.name == "object") && !isEmpty) {
            parseImageContainer(cur, tok.name, true, ensureStyle(), hyperlinkUrl, curInlines);
            return true;
        } else if (tok.name == "AlternateContent" && !isEmpty) {
            ooxml::parseAlternateContent(cur, [&](std::string_view branchEnd) {
                const size_t before = curInlines.size();
                ooxml::forEachXmlChild(cur, branchEnd, [&](const ooxml::XmlToken& sub, bool sEmpty) {
                    if (sEmpty) return false;
                    if (sub.name == "drawing") { parseImageContainer(cur, "drawing", false, ensureStyle(), hyperlinkUrl, curInlines); return true; }
                    if (sub.name == "pict") { parseImageContainer(cur, "pict", true, ensureStyle(), hyperlinkUrl, curInlines); return true; }
                    return false;
                });
                return curInlines.size() > before;
            });
            return true;
        }
        return false;
    });
}

bool DocxParserCtx::dispatchParagraphToken(ooxml::XmlCursor& cur, const ooxml::XmlToken& tok, const RunPropsPatch& paraRunBase,
                                           const std::wstring& hyperlinkUrl, bool allowPageSplit, std::wstring& outBookmarkId,
                                           std::vector<ooxml::InlineItem>& curInlines,
                                           std::vector<std::vector<ooxml::InlineItem>>& splitSegments, int depth) {
    const bool isStart = (tok.kind == ooxml::XmlEventKind::StartTag);
    if (tok.name == "r" && isStart) {
        parseRun(cur, paraRunBase, hyperlinkUrl, allowPageSplit, curInlines, splitSegments);
        return true;
    }
    if (tok.name == "hyperlink" && isStart) {
        parseInlineContainer(cur, "hyperlink", paraRunBase, resolveHyperlinkUrl(tok.rawAttrs, hyperlinkUrl),
                             allowPageSplit, outBookmarkId, curInlines, splitSegments, depth + 1);
        return true;
    }
    if (tok.name == "oMath" && isStart) {
        if (std::wstring latex = parseOmmlToLatex(cur, "oMath"); !latex.empty()) {
            curInlines.push_back(ooxml::InlineItem{
                ooxml::InlineKind::Math, std::move(latex), {}, styles.resolveRun(paraRunBase, "", nullptr), 0u, 0.f, 0.f
            });
        }
        return true;
    }
    if ((tok.name == "oMathPara" || tok.name == "ins" || tok.name == "smartTag" || tok.name == "fldSimple") && isStart) {
        parseInlineContainer(cur, tok.name, paraRunBase, hyperlinkUrl, allowPageSplit,
                             outBookmarkId, curInlines, splitSegments, depth + 1);
        return true;
    }
    if (tok.name == "bookmarkStart") {
        if (outBookmarkId.empty()) {
            const std::string name = ooxml::getXmlAttr(tok.rawAttrs, "name");
            if (!name.empty() && name.front() != '_') outBookmarkId = el::detail::utf8ToWide(name);
        }
        return false;
    }
    if (tok.name == "sdt" && isStart) {
        unwrapSdtContent(cur, [&]() {
            parseInlineContainer(cur, "sdtContent", paraRunBase, hyperlinkUrl, allowPageSplit,
                                 outBookmarkId, curInlines, splitSegments, depth + 1);
        });
        return true;
    }
    if (tok.name == "AlternateContent" && isStart) {
        ooxml::parseAlternateContent(cur, [&](std::string_view branchEnd) {
            const size_t before = curInlines.size() + splitSegments.size();
            parseInlineContainer(cur, branchEnd, paraRunBase, hyperlinkUrl, allowPageSplit,
                                 outBookmarkId, curInlines, splitSegments, depth + 1);
            return (curInlines.size() + splitSegments.size()) > before;
        });
        return true;
    }
    return false;
}

void DocxParserCtx::parseInlineContainer(ooxml::XmlCursor& cur, std::string_view endTag, const RunPropsPatch& paraRunBase,
                                         const std::wstring& hyperlinkUrl, bool allowPageSplit, std::wstring& outBookmarkId,
                                         std::vector<ooxml::InlineItem>& curInlines,
                                         std::vector<std::vector<ooxml::InlineItem>>& splitSegments, int depth) {
    if (depth > 16) { cur.skipElement(endTag); return; }
    ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool) {
        return dispatchParagraphToken(cur, tok, paraRunBase, hyperlinkUrl, allowPageSplit,
                                      outBookmarkId, curInlines, splitSegments, depth);
    });
}

// 解析完整 <w:p>（支持顶层分页符拆段、水平线识别、pPr/rPr 仅作用于列表标号及单元格复用）
void DocxParserCtx::parseParagraph(ooxml::XmlCursor& cur, const ParaPropsPatch* tableParaPatch,
                                   const RunPropsPatch* tableRunPatch, float extraIndentDip, bool topLevel,
                                   std::vector<DocBlock>* outBlocks, std::vector<ooxml::ParagraphBlock>* outCellParas) {
    if (paragraphCount >= opt.maxParagraphs) { cur.skipElement("p"); return; }

    ParaPropsPatch directPPr;
    ParsedParaPrExtra extra;
    ooxml::ParagraphBlock para;
    RunPropsPatch runBase;
    bool pPrResolved = false;

    auto finalizePPr = [&]() {
        if (pPrResolved) return;
        std::optional<int> styleNumId, styleIlvl;
        styles.resolveParagraph(extra.pStyleId, &directPPr, tableParaPatch, tableRunPatch,
                                &para.style, &runBase, &styleNumId, &styleIlvl);
        para.pageBreakBefore = extra.pageBreakBefore;

        // ECMA-376 §17.3.1.29：<w:pPr><w:rPr> 仅作用于段落标记/列表标号与空段行高，不污染正文 <w:r>
        RunPropsPatch markerRunBase = runBase;
        markerRunBase.applyOver(extra.paraRPr);
        if (extra.paraRPr.sizePt) para.emptyLineSizePt = *extra.paraRPr.sizePt;

        const int numId = extra.numId ? *extra.numId : styleNumId.value_or(0);
        const int ilvl = extra.ilvl ? *extra.ilvl : styleIlvl.value_or(0);
        if (numId > 0) {
            NumberingMarker mk;
            if (numbering.nextMarker(numId, ilvl, &mk)) {
                para.listMarker = std::move(mk.text);
                para.markerStyle = styles.resolveRun(markerRunBase, "", &mk.runPatch);
                if (!directPPr.indentLeftDip && mk.indentLeftDip) para.style.indentLeftDip = *mk.indentLeftDip;
                if (!directPPr.firstLineIndentDip && mk.firstLineIndentDip) para.style.firstLineIndentDip = *mk.firstLineIndentDip;
            }
        }
        if (extraIndentDip > 0.f) para.style.indentLeftDip += extraIndentDip;
        pPrResolved = true;
    };

    std::vector<ooxml::InlineItem> curInlines;
    std::vector<std::vector<ooxml::InlineItem>> splitSegments;
    ooxml::forEachXmlChild(cur, "p", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (tok.name == "pPr" && !isEmpty) {
            parseParaProps(cur, theme, &directPPr, &extra);
            return true;
        }
        finalizePPr();
        return dispatchParagraphToken(cur, tok, runBase, {}, topLevel, para.bookmarkId, curInlines, splitSegments, 0);
    });
    finalizePPr();

    if (!topLevel) {
        para.inlines = std::move(curInlines);
        if (outCellParas) { outCellParas->push_back(std::move(para)); ++paragraphCount; }
        return;
    }
    if (!outBlocks) return;

    if (!extra.sectHeaderRelId.empty() && !hasDefaultHeaderRef) headerRelId = extra.sectHeaderRelId;
    if (!extra.sectFooterRelId.empty() && !hasDefaultFooterRef) footerRelId = extra.sectFooterRelId;

    if (!splitSegments.empty()) {
        const ooxml::ParagraphStyle savedStyle = para.style;
        splitSegments.push_back(std::move(curInlines));
        for (size_t i = 0; i < splitSegments.size(); ++i) {
            if (i > 0u) outBlocks->push_back(DocBlock::makePageBreak());
            if (splitSegments[i].empty() && (i != 0u || para.listMarker.empty())) continue;
            if (paragraphCount >= opt.maxParagraphs) break;
            ooxml::ParagraphBlock seg;
            if (i == 0u) seg = std::move(para);
            else seg.style = savedStyle;
            seg.inlines = std::move(splitSegments[i]);
            outBlocks->push_back(DocBlock::makeParagraph(std::move(seg)));
            ++paragraphCount;
        }
        if (extra.hasSectionBreak) outBlocks->push_back(DocBlock::makePageBreak());
        return;
    }

    para.inlines = std::move(curInlines);
    const BlockKind k = (para.inlines.empty() && para.listMarker.empty() && !para.style.border.bottom.empty())
                            ? BlockKind::HorizontalRule
                            : BlockKind::Paragraph;
    outBlocks->push_back(DocBlock::makeParagraph(std::move(para), k));
    ++paragraphCount;
    if (extra.hasSectionBreak) outBlocks->push_back(DocBlock::makePageBreak());
}

void DocxParserCtx::parseBodyBlocks(ooxml::XmlCursor& cur, std::string_view endTag, int depth) {
    if (depth > 16) { cur.skipElement(endTag); return; }
    ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (isEmpty) return false;
        if (tok.name == "p") { parseParagraph(cur, nullptr, nullptr, 0.f, true, &doc.blocks, nullptr); return true; }
        if (tok.name == "tbl") { parseTable(cur, doc.blocks); return true; }
        if (tok.name == "sectPr") { parseSectPr(cur); return true; }
        if (tok.name == "sdt") {
            unwrapSdtContent(cur, [&]() { parseBodyBlocks(cur, "sdtContent", depth + 1); });
            return true;
        }
        return false;
    });
}

namespace {

template <typename ReadPartFn>
bool parseDocxCore(ReadPartFn&& readPart,
                   ooxml::MediaStoreBuilder& mediaBuilder,
                   Document* out,
                   const ooxml::LoadOptions& opt,
                   std::string* outError) {
    // 1. 定位主文档部件路径（优先 _rels/.rels 的 officeDocument，回退 word/document.xml）
    std::string docPath = "word/document.xml";
    if (std::string relsXml; readPart("_rels/.rels", &relsXml)) {
        if (std::string t = ooxml::findFirstRelTargetByTypeSuffix(ooxml::parseRelationships(relsXml, ""), "/officeDocument"); !t.empty()) {
            docPath = std::move(t);
        }
    }
    std::string documentXml;
    if (!readPart(docPath, &documentXml)) return setError(outError, "Missing main Word document XML part");
    if (std::string xml; readPart("docprops/core.xml", &xml)) out->title = ooxml::extractCoreTitleXml(xml);

    // 2. 解析主文档 .rels、主题、样式表与编号表（传入样式表以解析 numStyleLink）
    ooxml::RelMap docRels;
    if (std::string xml; readPart(ooxml::relsPathForPart(docPath), &xml)) {
        docRels = ooxml::parseRelationships(xml, ooxml::dirOfPart(docPath));
    }
    auto readRelPart = [&](std::string_view suffix, std::string_view fallback, std::string* dst) {
        std::string path = ooxml::findFirstRelTargetByTypeSuffix(docRels, suffix);
        return readPart(path.empty() ? fallback : std::string_view(path), dst);
    };

    ooxml::ThemePalette theme;
    if (std::string xml; readRelPart("/theme", "word/theme/theme1.xml", &xml)) ooxml::parseThemeXml(xml, &theme);

    DocxStyleSheet styles;
    std::string stylesXml;
    readRelPart("/styles", "word/styles.xml", &stylesXml);
    styles.parse(stylesXml, theme);

    DocxNumbering numbering;
    if (std::string xml; readRelPart("/numbering", "word/numbering.xml", &xml)) numbering.parse(xml, theme, &styles);

    // 3. 流式解析 w:body
    DocxParserCtx ctx{ opt, docRels, theme, styles, numbering, mediaBuilder, *out };
    ooxml::XmlCursor cur(documentXml);
    ooxml::XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == ooxml::XmlEventKind::StartTag && tok.name == "body") {
            ctx.parseBodyBlocks(cur, "body", 0);
            break;
        }
    }

    // 4. 提取首个非空页眉/页脚摘要（按 .rels 声明顺序遍历确保确定性）
    auto firstNonEmptySummary = [&](const std::string& prefRelId, std::string_view suffix) -> std::wstring {
        std::string tried;
        if (!prefRelId.empty()) {
            if (const ooxml::Relationship* rel = docRels.findRel(prefRelId); rel && !rel->external) {
                tried = rel->target;
                if (std::string xml; readPart(tried, &xml)) {
                    if (std::wstring text = extractHeaderFooterSummary(xml); !text.empty()) return text;
                }
            }
        }
        for (const ooxml::Relationship& rel : docRels.items) {
            if (rel.external || rel.target == tried || rel.type.size() < suffix.size()) continue;
            if (std::string_view(rel.type).substr(rel.type.size() - suffix.size()) != suffix) continue;
            if (std::string xml; readPart(rel.target, &xml)) {
                if (std::wstring text = extractHeaderFooterSummary(xml); !text.empty()) return text;
            }
        }
        return {};
    };
    out->pageSpec.headerSummary = firstNonEmptySummary(ctx.headerRelId, "/header");
    out->pageSpec.footerSummary = firstNonEmptySummary(ctx.footerRelId, "/footer");
    out->media = mediaBuilder.finish();

    // 5. 收集 1..6 级非空标题段落生成文档目录大纲
    for (size_t i = 0; i < out->blocks.size(); ++i) {
        const auto& blk = out->blocks[i];
        if (blk.kind != BlockKind::Paragraph) continue;
        const ooxml::ParagraphBlock* para = blk.asParagraph();
        if (!para) continue;
        const uint8_t lv = para->style.outlineLevel;
        if (lv < 1u || lv > 6u) continue;
        std::wstring title;
        for (const auto& inl : para->inlines) {
            if (inl.kind == ooxml::InlineKind::Text) title.append(inl.text);
        }
        title = ooxml::trimWideWhitespace(title);
        if (!title.empty()) out->outline.push_back(OutlineEntry{ lv, i, std::move(title) });
    }
    return true;
}

}  // namespace

bool Document::parseDocx(std::span<const uint8_t> bytes, Document* out,
                         const ooxml::LoadOptions& opt, std::string* outError) {
    if (!out) return setError(outError, "Null output Document");
    *out = {};
    if (bytes.empty()) return setError(outError, "Empty DOCX archive");
    if (bytes.size() > opt.maxArchiveBytes) return setError(outError, "DOCX archive exceeds maxArchiveBytes");

    ooxml::ZipEntryMap entries;
    const ooxml::ZipQuota quota{ opt.maxEntries, opt.maxSingleEntryBytes, opt.maxUncompressedTotal };
    if (!ooxml::indexZipArchive(bytes, quota, &entries, outError)) return false;

    auto readPart = [&](std::string_view p, std::string* dst) -> bool {
        if (!dst || p.empty()) return false;
        const std::string key = ooxml::toLowerAscii(p);
        const auto it = entries.find(key);
        return (it != entries.end()) && ooxml::extractZipEntry(bytes, it->second, opt.maxSingleEntryBytes, dst);
    };
    ooxml::MediaStoreBuilder mediaBuilder =
        ooxml::MediaStoreBuilder::createForMemory(bytes, entries, opt.maxSingleEntryBytes);
    return parseDocxCore(readPart, mediaBuilder, out, opt, outError);
}

bool Document::loadDocxFile(const std::wstring& path, Document* out,
                            const ooxml::LoadOptions& opt, std::string* outError) {
    if (!out) return setError(outError, "Null output Document");
    *out = {};

    // 流式打开 ZIP：仅读取尾部 EOCD 与 Central Directory，不将整包读入内存
    ooxml::ZipFileReader reader;
    const ooxml::ZipQuota quota{ opt.maxEntries, opt.maxSingleEntryBytes, opt.maxUncompressedTotal };
    if (!reader.open(path, opt.maxArchiveBytes, quota, outError)) return false;

    auto readPart = [&](std::string_view p, std::string* dst) -> bool {
        return reader.readEntryText(p, opt.maxSingleEntryBytes, dst);
    };
    ooxml::MediaStoreBuilder mediaBuilder =
        ooxml::MediaStoreBuilder::createForFile(reader, opt.maxSingleEntryBytes);
    return parseDocxCore(readPart, mediaBuilder, out, opt, outError);
}

}  // namespace el::docx
