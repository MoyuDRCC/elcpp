// PowerPoint 母版/版式样式继承体系、共享 DrawingML 属性解析与富文本体解析实现。
#include "pptx_master.h"

#include "units.h"
#include "utf.h"

#include <algorithm>

namespace el::pptx {
namespace {

using namespace el::ooxml;

const ThemePalette& safeTheme(const PptxParseContext& ctx) noexcept {
    static const ThemePalette kFallback;
    return ctx.theme ? *ctx.theme : kFallback;
}

bool isTitlePh(std::string_view phType) noexcept { return phType == "title" || phType == "ctrTitle"; }

bool isBodyPh(std::string_view phType) noexcept {
    return phType == "body" || phType == "obj" || phType == "subTitle" ||
           phType == "tbl" || phType == "chart" || phType == "dgm" || phType == "clipArt" || phType == "media";
}

// 展开 DrawingML 主题字体占位符 (+mj-lt / +mj-ea / +mn-lt / +mn-ea)
std::wstring resolveFontFace(std::string_view typeface, const ThemePalette& theme) {
    if (typeface.empty()) return {};
    if (typeface == "+mj-lt") return theme.majorLatinFont;
    if (typeface == "+mj-ea") return theme.majorEastAsiaFont;
    if (typeface == "+mn-lt") return theme.minorLatinFont;
    if (typeface == "+mn-ea") return theme.minorEastAsiaFont;
    return el::detail::utf8ToWide(typeface);
}

std::wstring formatAutoNumber(std::string_view type, int n) {
    if (n < 1) n = 1;
    if (type == "arabicParenR") return std::to_wstring(n) + L")";
    if (type == "arabicParenBoth") return L"(" + std::to_wstring(n) + L")";
    if (type == "arabicPlain") return std::to_wstring(n);
    if (type == "alphaLcPeriod" || type == "alphaLcParenR") {
        const wchar_t ch = static_cast<wchar_t>(L'a' + ((n - 1) % 26));
        return std::wstring(1, ch) + (type == "alphaLcParenR" ? L")" : L".");
    }
    if (type == "alphaUcPeriod" || type == "alphaUcParenR") {
        const wchar_t ch = static_cast<wchar_t>(L'A' + ((n - 1) % 26));
        return std::wstring(1, ch) + (type == "alphaUcParenR" ? L")" : L".");
    }
    if (type == "romanUcPeriod") return toRomanNumeral(n, true) + L".";
    if (type == "romanLcPeriod") return toRomanNumeral(n, false) + L".";
    return std::to_wstring(n) + L".";
}

DocHAlign parseHAlign(std::string_view algn) noexcept {
    if (algn == "ctr") return DocHAlign::Center;
    if (algn == "r") return DocHAlign::Right;
    if (algn == "just" || algn == "justLow" || algn == "dist") return DocHAlign::Justify;
    return DocHAlign::Left;
}

ArrowKind parseArrowKind(std::string_view type) noexcept {
    if (type == "triangle") return ArrowKind::Triangle;
    if (type == "stealth") return ArrowKind::Stealth;
    if (type == "arrow") return ArrowKind::Open;
    if (type == "oval" || type == "diamond") return ArrowKind::Oval;
    return ArrowKind::None;
}

StrokeDash parseDashKind(std::string_view val) noexcept {
    if (val == "dot" || val == "sysDot") return StrokeDash::Dot;
    if (val == "dash" || val == "sysDash" || val == "lgDash") return StrokeDash::Dash;
    if (val == "dashDot" || val == "sysDashDot" || val == "lgDashDot" || val == "lgDashDotDot")
        return StrokeDash::DashDot;
    return StrokeDash::Solid;
}

void parseSpacingContainer(XmlCursor& cur, std::string_view endTag, float* outPct, float* outPts) {
    forEachXmlChild(cur, endTag, [&](const XmlToken& tok, bool /*empty*/) {
        if (tok.name == "spcPct" && outPct) *outPct = pct100kToRatio(getXmlAttrInt(tok.rawAttrs, "val", 100000));
        else if (tok.name == "spcPts" && outPts) *outPts = hundredthPtToPt(static_cast<int>(getXmlAttrInt(tok.rawAttrs, "val", 0)));
        return false;
    });
}

// 解析 <a:rPr> / <a:defRPr> / <a:endParaRPr>
void parseRunProps(XmlCursor& cur, std::string_view endTag, std::string_view rawAttrs, bool isEmptyTag,
                   const PptxParseContext& ctx, PptxRunOverride* out, std::wstring* outHyperlink = nullptr) {
    const ThemePalette& theme = safeTheme(ctx);
    std::string_view rawVal;
    if (const auto sz = tryGetXmlAttrInt(rawAttrs, "sz"); sz && *sz > 0) out->sizePt = hundredthPtToPt(static_cast<int>(*sz));
    if (readXmlAttrRaw(rawAttrs, "b", &rawVal)) out->bold = getXmlAttrBool(rawAttrs, "b", false);
    if (readXmlAttrRaw(rawAttrs, "i", &rawVal)) out->italic = getXmlAttrBool(rawAttrs, "i", false);
    if (readXmlAttrRaw(rawAttrs, "u", &rawVal)) {
        if (rawVal == "none") out->underline = DocUnderline::None;
        else if (rawVal == "dbl") out->underline = DocUnderline::Double;
        else if (rawVal.find("dash") != std::string_view::npos || rawVal == "dotted") out->underline = DocUnderline::Dashed;
        else out->underline = DocUnderline::Single;
    }
    if (readXmlAttrRaw(rawAttrs, "strike", &rawVal)) out->strike = (rawVal != "noStrike" && rawVal != "none" && rawVal != "0");
    if (const auto bl = tryGetXmlAttrInt(rawAttrs, "baseline"); bl)
        out->vertAlign = (*bl > 0) ? static_cast<int8_t>(1) : (*bl < 0 ? static_cast<int8_t>(-1) : static_cast<int8_t>(0));
    if (isEmptyTag) return;

    forEachXmlChild(cur, endTag, [&](const XmlToken& tok, bool empty) {
        if (tok.name == "solidFill" && !empty) {
            if (const uint32_t col = parseDrawingColorInContainer(cur, "solidFill", theme, ctx.clrMap); col != 0)
                out->colorArgb = col;
            return true;
        }
        if (tok.name == "highlight" && !empty) {
            if (const uint32_t col = parseDrawingColorInContainer(cur, "highlight", theme, ctx.clrMap); col != 0)
                out->highlightArgb = col;
            return true;
        }
        if (tok.name == "latin") {
            if (auto f = resolveFontFace(getXmlAttr(tok.rawAttrs, "typeface"), theme); !f.empty()) out->family = std::move(f);
        } else if (tok.name == "ea") {
            if (auto f = resolveFontFace(getXmlAttr(tok.rawAttrs, "typeface"), theme); !f.empty()) out->eastAsiaFamily = std::move(f);
        } else if (tok.name == "hlinkClick" && outHyperlink && ctx.rels) {
            if (const Relationship* rel = ctx.rels->findRel(getXmlRelIdAttr(tok.rawAttrs, "id")); rel && !rel->target.empty())
                *outHyperlink = el::detail::utf8ToWide(rel->target);
        }
        return false;
    });
}

// 解析 <a:pPr> / <a:defPPr> / <a:lvl1pPr..lvl9pPr>
void parseParaProps(XmlCursor& cur, std::string_view endTag, std::string_view rawAttrs, bool isEmptyTag,
                    const PptxParseContext& ctx, PptxTextLevelStyle* out, int* outLvl = nullptr) {
    const ThemePalette& theme = safeTheme(ctx);
    std::string_view rawVal;
    if (outLvl) {
        if (const auto lvlVal = tryGetXmlAttrInt(rawAttrs, "lvl"); lvlVal) *outLvl = std::clamp(static_cast<int>(*lvlVal), 0, 8);
    }
    if (readXmlAttrRaw(rawAttrs, "algn", &rawVal)) out->align = parseHAlign(rawVal);
    if (const auto v = tryGetXmlAttrInt(rawAttrs, "marL"); v) out->indentLeftDip = emuToDip(*v);
    if (const auto v = tryGetXmlAttrInt(rawAttrs, "marR"); v) out->indentRightDip = emuToDip(*v);
    if (const auto v = tryGetXmlAttrInt(rawAttrs, "indent"); v) out->firstLineIndentDip = emuToDip(*v);
    if (isEmptyTag) return;

    forEachXmlChild(cur, endTag, [&](const XmlToken& tok, bool empty) {
        if (tok.name == "lnSpc" && !empty) {
            float pct = -1.f, pts = -1.f;
            parseSpacingContainer(cur, "lnSpc", &pct, &pts);
            if (pct > 0.f) { out->lineHeightFactor = pct; out->exactLineDip.reset(); }
            else if (pts > 0.f) { out->exactLineDip = ptToDip(pts); out->lineHeightFactor.reset(); }
            return true;
        }
        if ((tok.name == "spcBef" || tok.name == "spcAft") && !empty) {
            float pct = -1.f, pts = -1.f;
            parseSpacingContainer(cur, tok.name, &pct, &pts);
            auto& dipSlot = (tok.name == "spcBef") ? out->spaceBeforeDip : out->spaceAfterDip;
            auto& pctSlot = (tok.name == "spcBef") ? out->spaceBeforePct : out->spaceAfterPct;
            if (pts >= 0.f) { dipSlot = ptToDip(pts); pctSlot.reset(); }
            else if (pct >= 0.f) { pctSlot = pct; dipSlot.reset(); }
            return true;
        }
        if (tok.name == "buNone") out->bullet.kind = PptxBulletSpec::Kind::None;
        else if (tok.name == "buChar") {
            out->bullet.kind = PptxBulletSpec::Kind::Char;
            out->bullet.bulletChar = el::detail::utf8ToWide(getXmlAttr(tok.rawAttrs, "char"));
        } else if (tok.name == "buAutoNum") {
            out->bullet.kind = PptxBulletSpec::Kind::AutoNum;
            out->bullet.autoNumType = getXmlAttr(tok.rawAttrs, "type");
            out->bullet.startAt = static_cast<int>(getXmlAttrInt(tok.rawAttrs, "startAt", 1));
        } else if (tok.name == "buFont") {
            out->bullet.fontFamily = resolveFontFace(getXmlAttr(tok.rawAttrs, "typeface"), theme);
        } else if (tok.name == "buClr" && !empty) {
            out->bullet.colorArgb = parseDrawingColorInContainer(cur, "buClr", theme, ctx.clrMap);
            return true;
        } else if (tok.name == "buSzPct") {
            out->bullet.sizePct = pct100kToRatio(getXmlAttrInt(tok.rawAttrs, "val", 100000));
        } else if (tok.name == "buSzPts") {
            out->bullet.sizePt = hundredthPtToPt(static_cast<int>(getXmlAttrInt(tok.rawAttrs, "val", 0)));
        } else if (tok.name == "defRPr") {
            parseRunProps(cur, "defRPr", tok.rawAttrs, empty, ctx, &out->defRPr);
            return true;
        }
        return false;
    });
}

// ECMA-376 占位符匹配：优先 (type+idx)，再 idx，再 type（含 ctrTitle->title 与 obj/body 互退）
const PptxPlaceholderDef* findPlaceholderInList(const std::vector<PptxPlaceholderDef>& list,
                                                std::string_view phType, int phIdx) noexcept {
    auto findBy = [&](auto pred) -> const PptxPlaceholderDef* {
        for (const auto& p : list) { if (pred(p)) return &p; }
        return nullptr;
    };
    if (!phType.empty() && phIdx >= 0) {
        if (const auto* r = findBy([&](const auto& p) { return p.type == phType && p.idx == phIdx; })) return r;
    }
    if (phIdx >= 0) {
        if (const auto* r = findBy([&](const auto& p) { return p.idx == phIdx; })) return r;
    }
    if (!phType.empty()) {
        if (const auto* r = findBy([&](const auto& p) { return p.type == phType; })) return r;
        if (phType == "ctrTitle") return findBy([](const auto& p) { return p.type == "title"; });
        if (phType == "obj" || phType == "body")
            return findBy([](const auto& p) { return p.type == "body" || p.type == "obj"; });
    }
    return nullptr;
}

void parseSpTreeNodes(XmlCursor& cur, const PptxParseContext& ctx,
                      std::vector<SlideElement>* outDecor, std::vector<PptxPlaceholderDef>* outPlaceholders) {
    auto dispatchElem = [&](const XmlToken& tok, bool empty) -> bool {
        if (tok.name == "sp" || tok.name == "cxnSp" || tok.name == "pic" ||
            tok.name == "grpSp" || tok.name == "graphicFrame") {
            SlideElement elem;
            PptxPlaceholderDef phDef;
            if (parseShapeOrPicOrGroup(cur, tok.name, tok.rawAttrs, empty, ctx, &elem, &phDef)) {
                outDecor->push_back(std::move(elem));
            } else if (!phDef.type.empty() || phDef.idx >= 0) {
                outPlaceholders->push_back(std::move(phDef));
            }
            return true;
        }
        return false;
    };
    forEachXmlChild(cur, "spTree", [&](const XmlToken& tok, bool empty) {
        if (dispatchElem(tok, empty)) return true;
        if (tok.name == "AlternateContent" && !empty) {
            parseAlternateContent(cur, [&](std::string_view branch) {
                const size_t bd = outDecor->size(), bp = outPlaceholders->size();
                forEachXmlChild(cur, branch, dispatchElem);
                return outDecor->size() > bd || outPlaceholders->size() > bp;
            });
            return true;
        }
        return false;
    });
}

}  // namespace

// ---- 共享属性解析函数 ----

uint32_t resolveMediaFromRel(const PptxParseContext& ctx, std::string_view rId) {
    if (!ctx.rels || !ctx.mediaBuilder || rId.empty()) return 0;
    const Relationship* rel = ctx.rels->findRel(rId);
    if (!rel || rel->external) return 0;
    return ctx.mediaBuilder->registerPart(rel->target);
}

DocVAlign parseAnchorVAlign(std::string_view anchor) noexcept {
    if (anchor == "ctr") return DocVAlign::Middle;
    if (anchor == "b") return DocVAlign::Bottom;
    return DocVAlign::Top;
}

void parseBodyPrAttrs(std::string_view rawAttrs, DocVAlign* vAlign, float* padLeft, float* padRight,
                      float* padTop, float* padBottom, bool* wrap) noexcept {
    std::string_view rawA;
    if (readXmlAttrRaw(rawAttrs, "anchor", &rawA)) *vAlign = parseAnchorVAlign(rawA);
    if (const auto v = tryGetXmlAttrInt(rawAttrs, "lIns"); v) *padLeft = emuToDip(*v);
    if (const auto v = tryGetXmlAttrInt(rawAttrs, "rIns"); v) *padRight = emuToDip(*v);
    if (const auto v = tryGetXmlAttrInt(rawAttrs, "tIns"); v) *padTop = emuToDip(*v);
    if (const auto v = tryGetXmlAttrInt(rawAttrs, "bIns"); v) *padBottom = emuToDip(*v);
    if (readXmlAttrRaw(rawAttrs, "wrap", &rawA)) *wrap = (rawA != "none");
}

void parseColorMap(std::string_view rawAttrs, ColorAliasMap* out) {
    if (!out) return;
    static constexpr const char* kKeys[] = {
        "bg1", "tx1", "bg2", "tx2", "accent1", "accent2",
        "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"
    };
    for (const char* k : kKeys) {
        std::string val;
        if (readXmlAttr(rawAttrs, k, &val) && !val.empty()) (*out)[k] = std::move(val);
    }
}

void prescanColorMap(std::string_view xml, std::string_view tagName, ColorAliasMap* out1, ColorAliasMap* out2) {
    XmlCursor pre(xml);
    XmlToken tok;
    while (pre.next(&tok)) {
        if ((tok.kind == XmlEventKind::StartTag || tok.kind == XmlEventKind::EmptyTag) && tok.name == tagName) {
            parseColorMap(tok.rawAttrs, out1);
            if (out2) parseColorMap(tok.rawAttrs, out2);
            break;
        }
    }
}

bool instantiateThemeFill(const ThemeFillStyleDef& def, uint32_t phClr, FillStyle* out) {
    if (!out) return false;
    *out = FillStyle{};
    if (def.kind == ThemeFillStyleDef::Kind::Solid) {
        const uint32_t col = def.usesPhClr ? phClr : def.colorArgb;
        if (col == 0) return false;
        out->kind = FillStyle::Kind::Solid;
        out->colorArgb = col;
        return true;
    }
    if (def.kind == ThemeFillStyleDef::Kind::LinearGradient && !def.stops.empty()) {
        out->gradAngleDeg = def.gradAngleDeg;
        out->gradStops.reserve(def.stops.size());
        for (const auto& st : def.stops) {
            uint32_t col = st.usesPhClr ? phClr : st.colorArgb;
            if (st.usesPhClr && col != 0) {
                if (st.tintRatio >= 0.0) col = applyDrawingTint(col, st.tintRatio);
                if (st.shadeRatio >= 0.0) col = applyColorShade(col, st.shadeRatio);
                if (st.lumMod != 1.0 || st.lumOff != 0.0) col = applyColorLumModOff(col, st.lumMod, st.lumOff);
                if (st.satMod != 1.0) col = applyColorSatModOff(col, st.satMod, 0.0);
                if (st.alphaRatio < 1.0) col = applyColorAlpha(col, st.alphaRatio);
            }
            if (col != 0) out->gradStops.emplace_back(st.pos, col);
        }
        if (!out->gradStops.empty()) {
            out->kind = FillStyle::Kind::LinearGradient;
            out->colorArgb = out->gradStops.front().second;
            return true;
        }
    }
    return false;
}

bool resolveThemeFillByIdx(const ThemePalette& theme, int idx, uint32_t phClr, FillStyle* out) {
    if (!out || idx <= 0 || idx == 1000) return false;
    const ThemeFillStyleDef* def = nullptr;
    if (idx >= 1001) {
        const size_t i = static_cast<size_t>(idx - 1001);
        if (i < theme.bgFillStyles.size()) def = &theme.bgFillStyles[i];
    } else {
        const size_t i = static_cast<size_t>(idx - 1);
        if (i < theme.fillStyles.size()) def = &theme.fillStyles[i];
    }
    if (def && instantiateThemeFill(*def, phClr, out)) return true;
    if (phClr != 0) {
        *out = FillStyle{ FillStyle::Kind::Solid, phClr };
        return true;
    }
    return false;
}

bool parseFillNode(XmlCursor& cur, std::string_view tagName, std::string_view /*rawAttrs*/, bool isEmptyTag,
                   const PptxParseContext& ctx, FillStyle* out, uint32_t phClr) {
    const ThemePalette& theme = safeTheme(ctx);
    *out = FillStyle{};
    if (tagName == "noFill") {
        if (!isEmptyTag) cur.skipElement("noFill");
        return true;
    }
    if (tagName == "solidFill") {
        if (!isEmptyTag) {
            if (const uint32_t col = parseDrawingColorInContainer(cur, "solidFill", theme, ctx.clrMap, phClr); col != 0) {
                out->kind = FillStyle::Kind::Solid;
                out->colorArgb = col;
            }
        }
        return true;
    }
    if (tagName == "gradFill") {
        out->gradAngleDeg = 90.f;
        if (!isEmptyTag) {
            forEachXmlChild(cur, "gradFill", [&](const XmlToken& tok, bool empty) {
                if (tok.name == "gsLst" && !empty) {
                    forEachXmlChild(cur, "gsLst", [&](const XmlToken& gs, bool gsEmpty) {
                        if (gs.name == "gs" && !gsEmpty) {
                            const float pos = std::clamp(pct100kToRatio(getXmlAttrInt(gs.rawAttrs, "pos", 0)), 0.f, 1.f);
                            if (const uint32_t col = parseDrawingColorInContainer(cur, "gs", theme, ctx.clrMap, phClr); col != 0)
                                out->gradStops.emplace_back(pos, col);
                            return true;
                        }
                        return false;
                    });
                    return true;
                }
                if (tok.name == "lin") out->gradAngleDeg = angle60kToDeg(getXmlAttrInt(tok.rawAttrs, "ang", 5400000));
                return false;
            });
        }
        if (!out->gradStops.empty()) {
            std::sort(out->gradStops.begin(), out->gradStops.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            out->kind = FillStyle::Kind::LinearGradient;
            out->colorArgb = out->gradStops.front().second;
        }
        return true;
    }
    if (tagName == "blipFill") {
        if (!isEmptyTag) {
            forEachXmlChild(cur, "blipFill", [&](const XmlToken& tok, bool /*empty*/) {
                if (tok.name == "blip") {
                    if (const uint32_t mid = resolveMediaFromRel(ctx, getXmlAttr(tok.rawAttrs, "embed")); mid != 0) {
                        out->kind = FillStyle::Kind::Picture;
                        out->mediaId = mid;
                    }
                }
                return false;
            });
        }
        return true;
    }
    if (tagName == "pattFill") {
        if (!isEmptyTag) {
            uint32_t fg = 0, bg = 0;
            forEachXmlChild(cur, "pattFill", [&](const XmlToken& tok, bool empty) {
                if (tok.name == "fgClr" && !empty) { fg = parseDrawingColorInContainer(cur, "fgClr", theme, ctx.clrMap, phClr); return true; }
                if (tok.name == "bgClr" && !empty) { bg = parseDrawingColorInContainer(cur, "bgClr", theme, ctx.clrMap, phClr); return true; }
                return false;
            });
            if (const uint32_t col = fg != 0 ? fg : bg; col != 0) { out->kind = FillStyle::Kind::Solid; out->colorArgb = col; }
        }
        return true;
    }
    return false;
}

void parseStrokeNode(XmlCursor& cur, std::string_view rawAttrs, bool isEmptyTag,
                     const PptxParseContext& ctx, ParsedStroke* out, uint32_t phClr) {
    const ThemePalette& theme = safeTheme(ctx);
    *out = ParsedStroke{};
    if (const auto wEmu = tryGetXmlAttrInt(rawAttrs, "w"); wEmu && *wEmu > 0) {
        out->style.widthDip = emuToDip(*wEmu);
        out->hasWidth = true;
    } else {
        out->style.widthDip = 1.f;
    }

    if (!isEmptyTag) {
        XmlToken tok;
        while (cur.next(&tok)) {
            if (tok.kind == XmlEventKind::EndTag &&
                (tok.name == "ln" || tok.name == "lnL" || tok.name == "lnR" || tok.name == "lnT" || tok.name == "lnB"))
                break;
            if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;
            const bool empty = (tok.kind == XmlEventKind::EmptyTag);
            if (tok.name == "noFill") { out->explicitNoFill = true; if (!empty) cur.skipElement("noFill"); }
            else if (tok.name == "solidFill" && !empty) out->style.colorArgb = parseDrawingColorInContainer(cur, "solidFill", theme, ctx.clrMap, phClr);
            else if (tok.name == "gradFill") {
                FillStyle grad;
                parseFillNode(cur, "gradFill", tok.rawAttrs, empty, ctx, &grad, phClr);
                if (!grad.gradStops.empty()) out->style.colorArgb = grad.gradStops.front().second;
            } else if (tok.name == "prstDash") { out->style.dash = parseDashKind(getXmlAttr(tok.rawAttrs, "val")); out->hasDash = true; if (!empty) cur.skipElement("prstDash"); }
            else if (tok.name == "headEnd") { out->style.headArrow = parseArrowKind(getXmlAttr(tok.rawAttrs, "type")); out->hasHead = true; if (!empty) cur.skipElement("headEnd"); }
            else if (tok.name == "tailEnd") { out->style.tailArrow = parseArrowKind(getXmlAttr(tok.rawAttrs, "type")); out->hasTail = true; if (!empty) cur.skipElement("tailEnd"); }
            else if (!empty) cur.skipElement(tok.name);
        }
    }
    // 仅在显式 noFill 时清空样式；无颜色子节点时保留线宽/虚线/箭头供调用方继承配色
    if (out->explicitNoFill) out->style = StrokeStyle{};
}

void parseXfrm(XmlCursor& cur, std::string_view rawAttrs, bool isEmptyTag,
               Transform2D* out, Rect* outChildCoord) {
    *out = Transform2D{};
    out->rotationDeg = angle60kToDeg(getXmlAttrInt(rawAttrs, "rot", 0));
    out->flipH = getXmlAttrBool(rawAttrs, "flipH", false);
    out->flipV = getXmlAttrBool(rawAttrs, "flipV", false);
    if (isEmptyTag) return;

    forEachXmlChild(cur, "xfrm", [&](const XmlToken& tok, bool /*empty*/) {
        if (tok.name == "off") { out->x = emuToDip(getXmlAttrInt(tok.rawAttrs, "x", 0)); out->y = emuToDip(getXmlAttrInt(tok.rawAttrs, "y", 0)); }
        else if (tok.name == "ext") { out->w = emuToDip(getXmlAttrInt(tok.rawAttrs, "cx", 0)); out->h = emuToDip(getXmlAttrInt(tok.rawAttrs, "cy", 0)); }
        else if (tok.name == "chOff" && outChildCoord) { outChildCoord->x = emuToDip(getXmlAttrInt(tok.rawAttrs, "x", 0)); outChildCoord->y = emuToDip(getXmlAttrInt(tok.rawAttrs, "y", 0)); }
        else if (tok.name == "chExt" && outChildCoord) { outChildCoord->w = emuToDip(getXmlAttrInt(tok.rawAttrs, "cx", 0)); outChildCoord->h = emuToDip(getXmlAttrInt(tok.rawAttrs, "cy", 0)); }
        return false;
    });
}

bool parseBgNode(XmlCursor& cur, std::string_view endTag, const PptxParseContext& ctx, FillStyle* out) {
    const ThemePalette& theme = safeTheme(ctx);
    bool found = false;
    forEachXmlChild(cur, endTag, [&](const XmlToken& tok, bool empty) {
        if (tok.name == "bgPr" && !empty) {
            forEachXmlChild(cur, "bgPr", [&](const XmlToken& sub, bool sEmpty) {
                if (parseFillNode(cur, sub.name, sub.rawAttrs, sEmpty, ctx, out)) { found = true; return true; }
                return false;
            });
            return true;
        }
        if (tok.name == "bgRef") {
            const int idx = static_cast<int>(getXmlAttrInt(tok.rawAttrs, "idx", 0));
            const uint32_t phClr = empty ? 0u : parseDrawingColorInContainer(cur, "bgRef", theme, ctx.clrMap);
            if (!found && resolveThemeFillByIdx(theme, idx, phClr, out)) found = true;
            return true;
        }
        return false;
    });
    return found;
}

void parseTextStyleList(XmlCursor& cur, std::string_view endTag, const PptxParseContext& ctx, PptxTextStyleList* out) {
    forEachXmlChild(cur, endTag, [&](const XmlToken& tok, bool empty) {
        if (tok.name == "defPPr") { parseParaProps(cur, "defPPr", tok.rawAttrs, empty, ctx, &out->defLevel); return true; }
        if (tok.name.size() == 7 && tok.name.substr(0, 3) == "lvl" &&
            tok.name.substr(4) == "pPr" && tok.name[3] >= '1' && tok.name[3] <= '9') {
            parseParaProps(cur, tok.name, tok.rawAttrs, empty, ctx, &out->levels[static_cast<size_t>(tok.name[3] - '1')]);
            return true;
        }
        return false;
    });
}

std::optional<PptxPlaceholderDef> resolvePlaceholder(const PptxMasterData* master, const PptxLayoutData* layout,
                                                     std::string_view phType, int phIdx) {
    // 先查版式占位符，再以有效 type（layout 声明的 type 或默认 "body"）传播查找母版占位符
    const PptxPlaceholderDef* layPh = layout ? findPlaceholderInList(layout->placeholders, phType, phIdx) : nullptr;
    const std::string_view effType = !phType.empty()
                                         ? phType
                                         : (layPh && !layPh->type.empty() ? std::string_view(layPh->type) : std::string_view("body"));
    const PptxPlaceholderDef* masPh = master ? findPlaceholderInList(master->placeholders, effType, phIdx) : nullptr;
    if (!layPh && !masPh) return std::nullopt;
    PptxPlaceholderDef merged;
    if (layPh) merged = *layPh;
    if (masPh) merged.mergeFrom(*masPh);
    if (merged.type.empty()) merged.type = std::string(effType);
    if (merged.idx < 0) merged.idx = phIdx;
    return merged;
}

PptxTextLevelStyle resolveTextLevelStyle(const PptxParseContext& ctx, std::string_view phType,
                                         const PptxPlaceholderDef* resolvedPh, const PptxTextStyleList* shapeLstStyle,
                                         const PptxTextLevelStyle& paraLevel, int lvl,
                                         uint32_t styleFontColor, bool hasFontRef, bool fontRefMajor) {
    const ThemePalette& theme = safeTheme(ctx);
    PptxTextLevelStyle res = paraLevel;
    if (shapeLstStyle) res.mergeFrom(shapeLstStyle->resolveLevel(lvl));
    if (resolvedPh) res.mergeFrom(resolvedPh->lstStyle.resolveLevel(lvl));

    const bool isTbl = (phType == "tbl");
    // 形状 <p:style><a:fontRef> 优先于母版 otherStyle 与文稿 defaultTextStyle，避免白字彩色块被覆盖成黑字
    if (!isTbl) {
        if (styleFontColor != 0 && !res.defRPr.colorArgb) res.defRPr.colorArgb = styleFontColor;
        if (hasFontRef) {
            if (!res.defRPr.family) res.defRPr.family = fontRefMajor ? theme.majorLatinFont : theme.minorLatinFont;
            if (!res.defRPr.eastAsiaFamily) res.defRPr.eastAsiaFamily = fontRefMajor ? theme.majorEastAsiaFont : theme.minorEastAsiaFont;
        }
    }
    if (ctx.master && !isTbl) {
        if (isTitlePh(phType)) res.mergeFrom(ctx.master->titleStyle.resolveLevel(lvl));
        else if (isBodyPh(phType)) res.mergeFrom(ctx.master->bodyStyle.resolveLevel(lvl));
        else res.mergeFrom(ctx.master->otherStyle.resolveLevel(lvl));
    }
    if (ctx.defaultTextStyle) {
        PptxTextLevelStyle defLvl = ctx.defaultTextStyle->resolveLevel(lvl);
        if (isTbl) { defLvl.defRPr.colorArgb.reset(); defLvl.bullet = {}; }
        res.mergeFrom(defLvl);
    }

    if (!res.defRPr.sizePt) res.defRPr.sizePt = isTitlePh(phType) ? 44.f : ((!isTbl && isBodyPh(phType)) ? 18.f : 14.f);
    if (!res.defRPr.family) res.defRPr.family = isTitlePh(phType) ? theme.majorLatinFont : theme.minorLatinFont;
    if (!res.defRPr.eastAsiaFamily) res.defRPr.eastAsiaFamily = isTitlePh(phType) ? theme.majorEastAsiaFont : theme.minorEastAsiaFont;
    if (!res.defRPr.colorArgb && !isTbl)
        res.defRPr.colorArgb = (styleFontColor != 0) ? styleFontColor : resolveSchemeColor("tx1", theme, ctx.clrMap);
    return res;
}

void parseTextBody(XmlCursor& cur, std::string_view endTag, const PptxParseContext& ctx,
                   std::string_view phType, int /*phIdx*/, const PptxPlaceholderDef* resolvedPh,
                   uint32_t styleFontColor, bool hasFontRef, bool fontRefMajor, SlideTextBody* out) {
    if (resolvedPh && resolvedPh->hasBodyPr) {
        out->vAlign = resolvedPh->vAlign; out->wrap = resolvedPh->wrap;
        out->padLeft = resolvedPh->padLeft; out->padRight = resolvedPh->padRight;
        out->padTop = resolvedPh->padTop; out->padBottom = resolvedPh->padBottom;
    }

    PptxTextStyleList shapeLstStyle;
    std::array<int, 9> autoNumState{};
    std::array<std::string, 9> autoNumType{};
    auto resetAutoNum = [&](size_t idx) { autoNumState[idx] = 0; autoNumType[idx].clear(); };

    forEachXmlChild(cur, endTag, [&](const XmlToken& tok, bool empty) {
        if (tok.name == "bodyPr") {
            parseBodyPrAttrs(tok.rawAttrs, &out->vAlign, &out->padLeft, &out->padRight, &out->padTop, &out->padBottom, &out->wrap);
            if (!empty) {
                forEachXmlChild(cur, "bodyPr", [&](const XmlToken& sub, bool /*sEmpty*/) {
                    if (sub.name == "normAutofit") {
                        out->normAutofit = true;
                        if (const auto v = tryGetXmlAttrInt(sub.rawAttrs, "fontScale"); v) out->fontScale = std::clamp(pct100kToRatio(*v), 0.1f, 2.f);
                        if (const auto v = tryGetXmlAttrInt(sub.rawAttrs, "lnSpcReduction"); v) out->lineReduction = std::clamp(pct100kToRatio(*v), 0.f, 0.9f);
                    }
                    return false;
                });
            }
            return true;
        }
        if (tok.name == "lstStyle" && !empty) { parseTextStyleList(cur, "lstStyle", ctx, &shapeLstStyle); return true; }
        if (tok.name == "p") {
            if (ctx.paragraphCount && ctx.opt && *ctx.paragraphCount >= ctx.opt->maxParagraphs) return false;
            if (ctx.paragraphCount) ++(*ctx.paragraphCount);
            ParagraphBlock para;
            int lvl = 0;
            PptxTextLevelStyle paraLevel, resolvedLvl;
            bool levelReady = false;
            auto ensureLevel = [&]() {
                if (levelReady) return;
                resolvedLvl = resolveTextLevelStyle(ctx, phType, resolvedPh, &shapeLstStyle,
                                                    paraLevel, lvl, styleFontColor, hasFontRef, fontRefMajor);
                levelReady = true;
            };

            if (!empty) {
                forEachXmlChild(cur, "p", [&](const XmlToken& pt, bool pEmpty) {
                    if (pt.name == "pPr") { parseParaProps(cur, "pPr", pt.rawAttrs, pEmpty, ctx, &paraLevel, &lvl); return true; }
                    if (pt.name == "r" || pt.name == "fld") {
                        ensureLevel();
                        const bool isField = (pt.name == "fld");
                        const std::string fldType = isField ? getXmlAttr(pt.rawAttrs, "type") : std::string{};
                        PptxRunOverride runOv;
                        std::wstring hlink;
                        std::string utf8Text;
                        if (!pEmpty) {
                            forEachXmlChild(cur, pt.name, [&](const XmlToken& rt, bool rEmpty) {
                                if (rt.name == "rPr") { parseRunProps(cur, "rPr", rt.rawAttrs, rEmpty, ctx, &runOv, &hlink); return true; }
                                if (rt.name == "t" && !rEmpty) { utf8Text += cur.readElementText("t", false); return true; }
                                return false;
                            });
                        }
                        runOv.mergeFrom(resolvedLvl.defRPr);
                        InlineItem item;
                        item.kind = InlineKind::Text;
                        runOv.applyTo(&item.style);
                        item.hyperlinkUrl = std::move(hlink);
                        item.text = (isField && fldType == "slidenum" && (utf8Text.empty() || utf8Text == "<#>"))
                                        ? std::to_wstring(ctx.slideNumber) : el::detail::utf8ToWide(utf8Text);
                        if (!item.text.empty()) para.inlines.push_back(std::move(item));
                        return true;
                    }
                    if (pt.name == "br" || pt.name == "tab") {
                        ensureLevel();
                        InlineItem it;
                        it.kind = (pt.name == "br") ? InlineKind::LineBreak : InlineKind::Tab;
                        resolvedLvl.defRPr.applyTo(&it.style);
                        para.inlines.push_back(std::move(it));
                    } else if (pt.name == "endParaRPr") {
                        PptxRunOverride endOv;
                        parseRunProps(cur, "endParaRPr", pt.rawAttrs, pEmpty, ctx, &endOv);
                        if (para.inlines.empty()) {
                            endOv.mergeFrom(paraLevel.defRPr);
                            paraLevel.defRPr = std::move(endOv);
                            levelReady = false;
                        }
                        return true;
                    }
                    return false;
                });
            }

            ensureLevel();
            const float paraFontPt = resolvedLvl.defRPr.sizePt.value_or(14.f);
            if (resolvedLvl.align) para.style.align = *resolvedLvl.align;
            if (resolvedLvl.indentLeftDip) para.style.indentLeftDip = *resolvedLvl.indentLeftDip;
            if (resolvedLvl.indentRightDip) para.style.indentRightDip = *resolvedLvl.indentRightDip;
            if (resolvedLvl.firstLineIndentDip) para.style.firstLineIndentDip = *resolvedLvl.firstLineIndentDip;
            // spcPct 按段落落定后的真实字号换算，而非硬编码 14pt
            if (resolvedLvl.spaceBeforeDip) para.style.spaceBeforeDip = *resolvedLvl.spaceBeforeDip;
            else if (resolvedLvl.spaceBeforePct) para.style.spaceBeforeDip = ptToDip(*resolvedLvl.spaceBeforePct * paraFontPt);
            if (resolvedLvl.spaceAfterDip) para.style.spaceAfterDip = *resolvedLvl.spaceAfterDip;
            else if (resolvedLvl.spaceAfterPct) para.style.spaceAfterDip = ptToDip(*resolvedLvl.spaceAfterPct * paraFontPt);
            else para.style.spaceAfterDip = 0.f;
            if (resolvedLvl.exactLineDip && *resolvedLvl.exactLineDip > 0.f) {
                para.style.exactLineDip = *resolvedLvl.exactLineDip;
                para.style.lineRuleExact = true;
            } else if (resolvedLvl.lineHeightFactor) {
                para.style.lineHeightFactor = *resolvedLvl.lineHeightFactor;
            }

            const size_t uLvl = static_cast<size_t>(lvl);
            for (int k = lvl + 1; k < 9; ++k) resetAutoNum(static_cast<size_t>(k));
            auto applyMarkerStyle = [&]() {
                resolvedLvl.defRPr.applyTo(&para.markerStyle);
                if (resolvedLvl.bullet.colorArgb != 0) para.markerStyle.colorArgb = resolvedLvl.bullet.colorArgb;
                if (resolvedLvl.bullet.sizePt > 0.f) para.markerStyle.sizePt = resolvedLvl.bullet.sizePt;
                else if (resolvedLvl.bullet.sizePct > 0.f) para.markerStyle.sizePt *= resolvedLvl.bullet.sizePct;
            };
            if (!para.inlines.empty()) {
                if (resolvedLvl.bullet.kind == PptxBulletSpec::Kind::Char && !resolvedLvl.bullet.bulletChar.empty()) {
                    resetAutoNum(uLvl);
                    para.listMarker = resolvedLvl.bullet.bulletChar;
                    applyMarkerStyle();
                    if (!resolvedLvl.bullet.fontFamily.empty()) para.markerStyle.family = resolvedLvl.bullet.fontFamily;
                    normalizeOfficeBulletChar(&para.listMarker, &para.markerStyle.family);
                } else if (resolvedLvl.bullet.kind == PptxBulletSpec::Kind::AutoNum) {
                    int& cnt = autoNumState[uLvl];
                    if (cnt == 0 || autoNumType[uLvl] != resolvedLvl.bullet.autoNumType) {
                        cnt = resolvedLvl.bullet.startAt;
                        autoNumType[uLvl] = resolvedLvl.bullet.autoNumType;
                    } else {
                        ++cnt;
                    }
                    para.listMarker = formatAutoNumber(resolvedLvl.bullet.autoNumType, cnt);
                    applyMarkerStyle();
                } else {
                    resetAutoNum(uLvl);
                }
            } else {
                para.emptyLineSizePt = paraFontPt;
                resetAutoNum(uLvl);
            }
            out->paragraphs.push_back(std::move(para));
            return true;
        }
        return false;
    });
}

void parseMasterXml(std::string_view xml, std::string partPath, const ThemePalette& theme,
                    const RelMap& rels, MediaStoreBuilder* mediaBuilder, PptxMasterData* out) {
    *out = PptxMasterData{};
    out->partPath = std::move(partPath);
    out->theme = theme;
    prescanColorMap(xml, "clrMap", &out->clrMap);

    PptxParseContext ctx;
    ctx.theme = &out->theme; ctx.clrMap = &out->clrMap;
    ctx.rels = &rels; ctx.mediaBuilder = mediaBuilder;

    auto decor = std::make_shared<std::vector<SlideElement>>();
    XmlCursor cur(xml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag) continue;
        if (tok.name == "bg") out->hasBg = parseBgNode(cur, "bg", ctx, &out->background);
        else if (tok.name == "spTree") parseSpTreeNodes(cur, ctx, decor.get(), &out->placeholders);
        else if (tok.name == "titleStyle") parseTextStyleList(cur, "titleStyle", ctx, &out->titleStyle);
        else if (tok.name == "bodyStyle") parseTextStyleList(cur, "bodyStyle", ctx, &out->bodyStyle);
        else if (tok.name == "otherStyle") parseTextStyleList(cur, "otherStyle", ctx, &out->otherStyle);
    }
    if (!decor->empty()) out->decorElements = std::move(decor);
}

void parseLayoutXml(std::string_view xml, std::string partPath, std::string masterPartPath,
                    const PptxMasterData* master, const RelMap& rels, MediaStoreBuilder* mediaBuilder,
                    PptxLayoutData* out) {
    *out = PptxLayoutData{};
    out->partPath = std::move(partPath);
    out->masterPartPath = std::move(masterPartPath);

    // 预扫描版式级 clrMapOvr，使深色封面版式解析背景与装饰时即刻生效
    ColorAliasMap effClrMap = master ? master->clrMap : ColorAliasMap{};
    prescanColorMap(xml, "overrideClrMapping", &out->clrMapOvr, &effClrMap);

    PptxParseContext ctx;
    ctx.theme = master ? &master->theme : nullptr;
    ctx.clrMap = effClrMap.empty() ? nullptr : &effClrMap;
    ctx.rels = &rels; ctx.mediaBuilder = mediaBuilder; ctx.master = master;

    auto decor = std::make_shared<std::vector<SlideElement>>();
    XmlCursor cur(xml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;
        const bool empty = (tok.kind == XmlEventKind::EmptyTag);
        if (tok.name == "sldLayout") out->showMasterSp = getXmlAttrBool(tok.rawAttrs, "showMasterSp", true);
        else if (tok.name == "bg" && !empty) out->hasBg = parseBgNode(cur, "bg", ctx, &out->background);
        else if (tok.name == "spTree" && !empty) parseSpTreeNodes(cur, ctx, decor.get(), &out->placeholders);
    }
    if (!decor->empty()) out->decorElements = std::move(decor);
}

}  // namespace el::pptx
