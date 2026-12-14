// TeX 高级数学构造构建器：supsub / genfrac / sqrt / op / delimiter / leftright / accent / xArrow / array / enclose。
#include "builder.h"
#include "generated/gen_tables.h"
#include "svg_path.h"

#include <algorithm>
#include <cmath>

namespace el::math {
namespace {

// 定界符符号名 → 码位与高拉伸标签
struct DelimMeta {
    char32_t cp = 0;
    const char* tallSvg = nullptr;
    bool isStackable = false;
};

DelimMeta resolveDelim(std::string_view d) {
    if (d == "(") return { '(', "lparen", false };
    if (d == ")") return { ')', "rparen", false };
    if (d == "[" || d == "\\lbrack") return { '[', "lbrack", false };
    if (d == "]" || d == "\\rbrack") return { ']', "rbrack", false };
    if (d == "\\{" || d == "\\lbrace") return { '{', nullptr, true };
    if (d == "\\}" || d == "\\rbrace") return { '}', nullptr, true };
    if (d == "|" || d == "\\vert" || d == "\\lvert" || d == "\\rvert") return { 0x2223u, "vert", false };
    if (d == "\\|" || d == "\\Vert" || d == "\\lVert" || d == "\\rVert") return { 0x2225u, "doublevert", false };
    if (d == "\\lfloor") return { 0x230Au, "lfloor", false };
    if (d == "\\rfloor") return { 0x230Bu, "rfloor", false };
    if (d == "\\lceil") return { 0x2308u, "lceil", false };
    if (d == "\\rceil") return { 0x2309u, "rceil", false };
    if (d == "\\langle" || d == "<") return { 0x27E8u, nullptr, false };
    if (d == "\\rangle" || d == ">") return { 0x27E9u, nullptr, false };
    if (d == "/") return { '/', nullptr, false };
    if (d == "\\backslash") return { '\\', nullptr, false };
    if (d == "\\uparrow") return { 0x2191u, nullptr, true };
    if (d == "\\downarrow") return { 0x2193u, nullptr, true };
    if (d == "\\updownarrow") return { 0x2195u, nullptr, true };
    if (d == "\\Uparrow") return { 0x21D1u, nullptr, true };
    if (d == "\\Downarrow") return { 0x21D3u, nullptr, true };
    if (d == "\\Updownarrow") return { 0x21D5u, nullptr, true };
    if (d == "\\ulcorner") return { 0x231Cu, nullptr, false };
    if (d == "\\urcorner") return { 0x231Du, nullptr, false };
    if (d == "\\llcorner") return { 0x231Eu, nullptr, false };
    if (d == "\\lrcorner") return { 0x231Fu, nullptr, false };
    if (const gen::SymbolEntry* s = gen::lookupMathSymbol(d)) {
        size_t p = 0;
        const char32_t cp = s->replace ? s->replace : decodeUtf8One(d, p);
        return { cp, nullptr, false };
    }
    size_t p = 0;
    return { decodeUtf8One(d, p), nullptr, false };
}

KatexFontId sizeFontFor(int size1To4) {
    switch (size1To4) {
        case 1: return KatexFontId::Size1Regular;
        case 2: return KatexFontId::Size2Regular;
        case 3: return KatexFontId::Size3Regular;
        default: return KatexFontId::Size4Regular;
    }
}

// 简单重音符对应的 KaTeX_Main 码位（对齐 KaTeX symbols.ts，使用高置重音码位）
char32_t accentCodepoint(std::string_view label) {
    if (label == "\\hat")      return 0x02C6u;
    if (label == "\\bar")      return 0x02C9u;
    if (label == "\\tilde")    return 0x02DCu;
    if (label == "\\dot")      return 0x02D9u;
    if (label == "\\ddot")     return 0x00A8u;
    if (label == "\\acute")    return 0x02CAu;
    if (label == "\\grave")    return 0x02CBu;
    if (label == "\\breve")    return 0x02D8u;
    if (label == "\\check")    return 0x02C7u;
    if (label == "\\mathring") return 0x02DAu;
    return 0x02C6u;
}

}  // namespace

// ---------------- 定界符 ----------------

MathBox* MathBuilder::makeSizedDelim(std::string_view delim, int size1To4, const Options& opt, AtomClass cls) {
    if (delim.empty() || delim == ".") return makeNullDelimiter(opt, cls);
    const DelimMeta dm = resolveDelim(delim);
    const Options baseOpt = opt.havingBaseSizing();
    const int sz = std::clamp(size1To4, 1, 4);
    // KaTeX Size2..4 不含单/双竖线字形，需走 tallDelim SVG 拉伸
    if (sz >= 2 && dm.tallSvg &&
        (std::string_view(dm.tallSvg) == "vert" || std::string_view(dm.tallSvg) == "doublevert")) {
        static constexpr float kTargetEm[4] = { 1.2f, 1.8f, 2.4f, 3.0f };
        return makeCustomSizedDelim(delim, kTargetEm[sz - 1] * baseOpt.sizeMultiplier(), true, opt, cls);
    }
    const KatexFontId fid = sizeFontFor(sz);
    MathBox* g = makeGlyph(dm.cp, fid, Mode::Math, baseOpt, cls);
    // 按公式轴线垂直居中
    const float axis = baseOpt.fontMetrics().axisHeight * baseOpt.sizeMultiplier();
    const float shift = 0.5f * (g->height - g->depth) - axis;
    return makeVList(VListPosType::Shift, shift, { { g, 0.f, HAlign::Left, 0.f, 0.f } }, opt, cls);
}

MathBox* MathBuilder::makeCustomSizedDelim(std::string_view delim, float heightTotalEm, bool center,
                                           const Options& opt, AtomClass cls) {
    if (delim.empty() || delim == ".") return makeNullDelimiter(opt, cls);
    const DelimMeta dm = resolveDelim(delim);
    const Options baseOpt = opt.havingBaseSizing();
    const float m = baseOpt.sizeMultiplier();

    // 1. 尝试普通字体（MainRegular）
    if (const gen::CharMetricEntry* met = gen::lookupCharMetric(gen::MetricFontId::MainRegular, dm.cp)) {
        if ((met->height + met->depth) * m >= heightTotalEm) {
            MathBox* g = makeGlyph(dm.cp, KatexFontId::MainRegular, Mode::Math, opt, cls);
            return g;
        }
    }
    // 2. 尝试 Size1..Size4 预设字号
    for (int sz = 1; sz <= 4; ++sz) {
        const KatexFontId fid = sizeFontFor(sz);
        const gen::MetricFontId mf = kKatexFontMeta[static_cast<size_t>(fid)].metricFont;
        if (const gen::CharMetricEntry* met = gen::lookupCharMetric(mf, dm.cp)) {
            if ((met->height + met->depth) * m >= heightTotalEm) {
                MathBox* g = makeGlyph(dm.cp, fid, Mode::Math, baseOpt, cls);
                if (center) {
                    const float axis = baseOpt.fontMetrics().axisHeight * m;
                    const float shift = 0.5f * (g->height - g->depth) - axis;
                    return makeVList(VListPosType::Shift, shift, { { g, 0.f, HAlign::Left, 0.f, 0.f } }, opt, cls);
                }
                return g;
            }
        }
    }
    // 3. 超高括号/方括号/竖线走 SVG tallDelim 拉伸
    if (dm.tallSvg) {
        const std::string_view lbl(dm.tallSvg);
        float vbW = 667.f;
        float topBotH = 3600.f;
        if (lbl == "lparen" || lbl == "rparen") { vbW = 875.f; topBotH = 3520.f; }
        else if (lbl == "lbrack" || lbl == "rbrack") { vbW = 667.f; topBotH = 3686.f; }
        else if (lbl == "lfloor" || lbl == "rfloor" || lbl == "lceil" || lbl == "rceil") {
            vbW = 667.f; topBotH = 2401.f;
        } else if (lbl == "vert") { vbW = 333.f; topBotH = 1200.f; }
        else if (lbl == "doublevert") { vbW = 556.f; topBotH = 1200.f; }

        const float targetVbH = std::max(topBotH, heightTotalEm * 1000.f / m);
        const float midH = std::max(0.f, targetVbH - topBotH);
        MathBox* svg = arena_.make(BoxKind::Svg);
        svg->atomClass = cls;
        svg->svgMode = SvgStretchMode::FixedViewBox;
        svg->svgPathD[0] = buildTallDelimSvgPath(lbl, midH);
        svg->svgPathCount = 1;
        svg->svgViewBoxW = vbW;
        svg->svgViewBoxH = targetVbH;
        svg->width = (vbW / 1000.f) * m;
        svg->height = (targetVbH / 1000.f) * m;
        svg->depth = 0.f;
        svg->hasColor = opt.hasColor;
        svg->color = opt.color;

        const float axis = baseOpt.fontMetrics().axisHeight * m;
        const float shift = center ? (0.5f * svg->height - axis) : 0.f;
        return makeVList(VListPosType::Shift, shift, { { svg, 0.f, HAlign::Left, 0.f, 0.f } }, opt, cls);
    }
    // 4. 花括号 \{ \} 等多段字形堆叠（Size4 顶/中/底/延展件）
    if (dm.cp == '{' || dm.cp == '}') {
        const bool isLeft = (dm.cp == '{');
        const char32_t topCp = isLeft ? 0x23A7u : 0x23ABu;
        const char32_t midCp = isLeft ? 0x23A8u : 0x23ACu;
        const char32_t botCp = isLeft ? 0x23A9u : 0x23ADu;
        const char32_t repCp = 0x23AAu;

        MathBox* topG = makeGlyph(topCp, KatexFontId::Size4Regular, Mode::Math, baseOpt);
        MathBox* midG = makeGlyph(midCp, KatexFontId::Size4Regular, Mode::Math, baseOpt);
        MathBox* botG = makeGlyph(botCp, KatexFontId::Size4Regular, Mode::Math, baseOpt);
        MathBox* repG = makeGlyph(repCp, KatexFontId::Size4Regular, Mode::Math, baseOpt);

        const float baseH = (topG->height + topG->depth) + (midG->height + midG->depth) + (botG->height + botG->depth);
        const float repH = std::max(0.15f * m, repG->height + repG->depth - 0.04f * m);
        const int halfReps = std::max(0, static_cast<int>(std::ceil((heightTotalEm - baseH) / (2.f * repH))));

        std::vector<VListItem> items;
        items.push_back({ botG, 0.f, HAlign::Center, 0.f, 0.f });
        for (int i = 0; i < halfReps; ++i) {
            items.push_back({ makeGlyph(repCp, KatexFontId::Size4Regular, Mode::Math, baseOpt), 0.f, HAlign::Center, 0.f, 0.f });
        }
        items.push_back({ midG, 0.f, HAlign::Center, 0.f, 0.f });
        for (int i = 0; i < halfReps; ++i) {
            items.push_back({ makeGlyph(repCp, KatexFontId::Size4Regular, Mode::Math, baseOpt), 0.f, HAlign::Center, 0.f, 0.f });
        }
        items.push_back({ topG, 0.f, HAlign::Center, 0.f, 0.f });

        MathBox* stacked = makeVList(VListPosType::Bottom, 0.f, std::move(items), opt, cls);
        const float axis = baseOpt.fontMetrics().axisHeight * m;
        const float shift = center ? (0.5f * (stacked->height - stacked->depth) - axis) : 0.f;
        return makeVList(VListPosType::Shift, shift, { { stacked, 0.f, HAlign::Left, 0.f, 0.f } }, opt, cls);
    }

    // 兜底：Size4 居中
    return makeSizedDelim(delim, 4, opt, cls);
}

MathBox* MathBuilder::makeLeftRightDelim(std::string_view delim, float heightEm, float depthEm,
                                         const Options& opt, AtomClass cls) {
    const float axis = opt.fontMetrics().axisHeight * opt.sizeMultiplier();
    const float maxDist = std::max(heightEm - axis, depthEm + axis);
    // TeX \delimiterfactor = 901, \delimitershortfall = 5pt (0.5em)
    const float totalHeight = std::max(maxDist / 500.f * 901.f, 2.f * maxDist - 0.5f * opt.sizeMultiplier());
    return makeCustomSizedDelim(delim, totalHeight, true, opt, cls);
}

MathBox* MathBuilder::buildDelimSizing(const AstNode* node, const Options& opt) {
    return makeSizedDelim(node->leftDelim, node->delimSize, opt, node->atomClass);
}

MathBox* MathBuilder::buildLeftRight(const AstNode* node, const Options& opt) {
    std::vector<MathBox*> inner = buildExpression(node->body, opt, true);
    float maxH = 0.f, maxD = 0.f;
    for (const MathBox* b : inner) {
        if (!b) continue;
        maxH = std::max(maxH, b->height);
        maxD = std::max(maxD, b->depth);
    }
    // 替换内部的 \middle 定界符以匹配整体高度
    for (size_t i = 0; i < node->body.size() && i < inner.size(); ++i) {
        if (node->body[i] && node->body[i]->kind == AstKind::Middle) {
            inner[i] = makeLeftRightDelim(node->body[i]->leftDelim, maxH, maxD, opt, AtomClass::Rel);
        }
    }
    MathBox* leftB = makeLeftRightDelim(node->leftDelim, maxH, maxD, opt, AtomClass::Open);
    MathBox* rightB = makeLeftRightDelim(node->rightDelim, maxH, maxD, opt, AtomClass::Close);
    std::vector<MathBox*> all;
    all.reserve(inner.size() + 2);
    all.push_back(leftB);
    for (MathBox* b : inner) all.push_back(b);
    all.push_back(rightB);
    return makeHBox(std::move(all), opt, AtomClass::Inner);
}

// ---------------- 上下标（TeXbook Rules 18a–f） ----------------

MathBox* MathBuilder::buildSupSub(const AstNode* node, const Options& opt) {
    // 委派给支持 limits 的 Op / OperatorName / HorizBrace
    if (node->base) {
        if (node->base->kind == AstKind::Op) {
            const bool useLimits = node->base->limits &&
                                   (opt.style.size == 0 || node->base->alwaysHandleSupSub);
            if (useLimits) return buildOp(node->base, opt, node->sup, node->sub);
        } else if (node->base->kind == AstKind::OperatorName) {
            const bool useLimits = node->base->alwaysHandleSupSub &&
                                   (opt.style.size == 0 || node->base->limits);
            if (useLimits) return buildOperatorName(node->base, opt, node->sup, node->sub);
        } else if (node->base->kind == AstKind::HorizBrace) {
            const bool isSupOnly = (node->sup != nullptr && node->sub == nullptr);
            const bool isSubOnly = (node->sub != nullptr && node->sup == nullptr);
            if ((node->base->isOver && isSupOnly) || (!node->base->isOver && isSubOnly)) {
                return buildHorizBrace(node->base, opt, node->sup, node->sub);
            }
        }
    }

    MathBox* baseBox = node->base ? buildGroup(node->base, opt) : makeHBox({}, opt);
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();
    const bool charBox = isCharacterBox(node->base);

    MathBox* supBox = nullptr;
    MathBox* subBox = nullptr;
    float supShift = 0.f;
    float subShift = 0.f;

    if (node->sup) {
        const Options supOpt = opt.havingStyle(opt.style.sup());
        supBox = buildGroup(node->sup, supOpt);
        if (!charBox) supShift = baseBox->height - supOpt.fontMetrics().supDrop * supOpt.sizeMultiplier();
    }
    if (node->sub) {
        const Options subOpt = opt.havingStyle(opt.style.sub());
        subBox = buildGroup(node->sub, subOpt);
        if (!charBox) subShift = baseBox->depth + subOpt.fontMetrics().subDrop * subOpt.sizeMultiplier();
    }

    float minSupShift = fm.sup2 * m;
    if (opt.style == Style::Display()) minSupShift = fm.sup1 * m;
    else if (opt.style.cramped) minSupShift = fm.sup3 * m;

    const float scriptSpace = 0.05f;  // 0.5pt / 10ptPerEm（不随字号缩放）
    const float subMarginLeft = (baseBox->kind == BoxKind::Glyph || baseBox->italic > 0.f) ? -baseBox->italic : 0.f;

    MathBox* scriptsBox = nullptr;
    if (supBox && subBox) {
        supShift = std::max({ supShift, minSupShift, supBox->depth + 0.25f * fm.xHeight * m });
        subShift = std::max(subShift, fm.sub2 * m);
        const float minGap = 4.f * fm.defaultRuleThickness * m;
        if ((supShift - supBox->depth) - (subBox->height - subShift) < minGap) {
            subShift = minGap - (supShift - supBox->depth) + subBox->height;
            const float psi = 0.8f * fm.xHeight * m - (supShift - supBox->depth);
            if (psi > 0.f) {
                supShift += psi;
                subShift -= psi;
            }
        }
        scriptsBox = makeVList(VListPosType::IndividualShift, 0.f, {
            { subBox, subShift, HAlign::Left, subMarginLeft, scriptSpace },
            { supBox, -supShift, HAlign::Left, 0.f, scriptSpace },
        }, opt);
    } else if (subBox) {
        subShift = std::max({ subShift, fm.sub1 * m, subBox->height - 0.8f * fm.xHeight * m });
        scriptsBox = makeVList(VListPosType::Shift, subShift, {
            { subBox, 0.f, HAlign::Left, subMarginLeft, scriptSpace },
        }, opt);
    } else if (supBox) {
        supShift = std::max({ supShift, minSupShift, supBox->depth + 0.25f * fm.xHeight * m });
        scriptsBox = makeVList(VListPosType::Shift, -supShift, {
            { supBox, 0.f, HAlign::Left, 0.f, scriptSpace },
        }, opt);
    }

    if (!scriptsBox) return baseBox;
    return makeHBox({ baseBox, scriptsBox }, opt, baseBox->atomClass);
}

// ---------------- 分式与二项式（TeXbook Rules 15a–e） ----------------

MathBox* MathBuilder::buildGenFrac(const AstNode* node, const Options& opt) {
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();
    const Options numOpt = opt.havingStyle(opt.style.fracNum());
    const Options denOpt = opt.havingStyle(opt.style.fracDen());

    MathBox* numBox = buildGroup(node->numer, numOpt);
    MathBox* denBox = buildGroup(node->denom, denOpt);
    if (node->continued) {
        numBox->height = std::max(numBox->height, 0.85f * m);
        numBox->depth = std::max(numBox->depth, 0.35f * m);
    }

    float ruleW = 0.f;
    float ruleSp = fm.defaultRuleThickness * m;
    MathBox* ruleBox = nullptr;
    if (node->hasBarLine) {
        const float rawTh = node->dim1.valid ? (calculateSize(node->dim1, opt) * m) : (fm.defaultRuleThickness * m);
        ruleBox = makeRule(std::max(numBox->width, denBox->width), rawTh, true, false, opt);
        ruleW = ruleBox->height;
        ruleSp = ruleBox->height;
    }

    float numShift = 0.f, denShift = 0.f, clearance = 0.f;
    if (opt.style.size == 0) {
        numShift = fm.num1 * m;
        denShift = fm.denom1 * m;
        clearance = (ruleW > 0.f) ? (3.f * ruleSp) : (7.f * ruleSp);
    } else {
        numShift = (ruleW > 0.f) ? (fm.num2 * m) : (fm.num3 * m);
        denShift = fm.denom2 * m;
        clearance = (ruleW > 0.f) ? ruleSp : (3.f * ruleSp);
    }

    MathBox* fracVList = nullptr;
    if (!ruleBox) {
        const float cand = (numShift - numBox->depth) - (denBox->height - denShift);
        if (cand < clearance) {
            numShift += 0.5f * (clearance - cand);
            denShift += 0.5f * (clearance - cand);
        }
        fracVList = makeVList(VListPosType::IndividualShift, 0.f, {
            { denBox, denShift, HAlign::Center, 0.f, 0.f },
            { numBox, -numShift, HAlign::Center, 0.f, 0.f },
        }, opt);
    } else {
        const float axis = fm.axisHeight * m;
        if ((numShift - numBox->depth) - (axis + 0.5f * ruleW) < clearance) {
            numShift += clearance - ((numShift - numBox->depth) - (axis + 0.5f * ruleW));
        }
        if ((axis - 0.5f * ruleW) - (denBox->height - denShift) < clearance) {
            denShift += clearance - ((axis - 0.5f * ruleW) - (denBox->height - denShift));
        }
        const float midShift = -(axis - 0.5f * ruleW);
        fracVList = makeVList(VListPosType::IndividualShift, 0.f, {
            { denBox, denShift, HAlign::Center, 0.f, 0.f },
            { ruleBox, midShift, HAlign::Center, 0.f, 0.f },
            { numBox, -numShift, HAlign::Center, 0.f, 0.f },
        }, opt);
    }

    const float delimSize = (opt.style.size == 0) ? (fm.delim1 * m) : (fm.delim2 * m);
    MathBox* leftD = node->leftDelim.empty()
                         ? makeNullDelimiter(opt, AtomClass::Open)
                         : makeCustomSizedDelim(node->leftDelim, delimSize, true, opt, AtomClass::Open);
    MathBox* rightD = node->continued
                          ? makeKern(0.f, false)
                          : (node->rightDelim.empty()
                                 ? makeNullDelimiter(opt, AtomClass::Close)
                                 : makeCustomSizedDelim(node->rightDelim, delimSize, true, opt, AtomClass::Close));
    return makeHBox({ leftD, fracVList, rightD }, opt, AtomClass::Ord);
}

// ---------------- 根号（TeXbook Rule 11 + KaTeX SVG sqrt） ----------------

MathBox* MathBuilder::buildSqrt(const AstNode* node, const Options& opt) {
    MathBox* inner = buildGroup(node->base, opt.havingCrampedStyle());
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();
    if (inner->height <= 0.f) inner->height = fm.xHeight * m;

    const float theta = fm.defaultRuleThickness * m;
    const float phi = (opt.style.size == 0) ? (fm.xHeight * m) : theta;
    float lineClearance = theta + phi * 0.25f;
    const float minDelimH = inner->height + inner->depth + lineClearance + theta;

    // 挑选合适的根号 SVG 档位（以基字号 em 为参考）
    const float baseM = opt.havingBaseSizing().sizeMultiplier();
    const float relH = minDelimH / baseM;
    const char* sizeName = "sqrtTall";
    float vbH = 1000.f * relH + 80.f;
    float advLocal = 0.742f;
    if (relH <= 1.0f)      { sizeName = "sqrtMain";  vbH = 1080.f; advLocal = 0.833f; }
    else if (relH <= 1.2f) { sizeName = "sqrtSize1"; vbH = 1280.f; advLocal = 1.000f; }
    else if (relH <= 1.8f) { sizeName = "sqrtSize2"; vbH = 1880.f; advLocal = 1.000f; }
    else if (relH <= 2.4f) { sizeName = "sqrtSize3"; vbH = 2480.f; advLocal = 1.000f; }
    else if (relH <= 3.0f) { sizeName = "sqrtSize4"; vbH = 3080.f; advLocal = 1.000f; }

    const float extraVincLocal = std::max(0.f, opt.minRuleThickness - fm.sqrtRuleThickness);
    const float ruleWidth = (fm.sqrtRuleThickness + extraVincLocal) * baseM;
    const float padEm = 0.08f * baseM;
    const float advWidth = advLocal * baseM;
    const float imgTotalH = (vbH / 1000.f) * baseM;
    const float delimInnerH = imgTotalH - padEm - ruleWidth;

    if (delimInnerH > inner->height + inner->depth + lineClearance) {
        lineClearance = 0.5f * (lineClearance + delimInnerH - inner->height - inner->depth);
    }

    MathBox* svg = arena_.make(BoxKind::Svg);
    svg->svgMode = SvgStretchMode::SliceAlign;
    svg->svgPathD[0] = buildSqrtSvgPath(sizeName, extraVincLocal, vbH);
    svg->svgPathCount = 1;
    svg->svgViewBoxW = 400000.f;
    svg->svgViewBoxH = vbH;
    svg->svgAlign = 0;  // xMin
    svg->stretchWidth = true;
    svg->svgMinWidth = advWidth + inner->width;
    svg->width = advWidth + inner->width;
    svg->height = imgTotalH;
    svg->depth = 0.f;
    svg->hasColor = opt.hasColor;
    svg->color = opt.color;

    // 令横线底边恰好落在 inner->height + lineClearance 处
    const float svgShiftDown = imgTotalH - (inner->height + lineClearance + ruleWidth + padEm);
    MathBox* body = makeVList(VListPosType::IndividualShift, 0.f, {
        { inner, 0.f, HAlign::Left, advWidth, 0.f },
        { svg, svgShiftDown, HAlign::Left, 0.f, 0.f },
    }, opt, AtomClass::Ord);

    if (!node->index) return body;

    const Options rootOpt = opt.havingStyle(Style::ScriptScript());
    MathBox* rootBox = buildGroup(node->index, rootOpt);
    const float toShift = 0.6f * (body->height - body->depth);
    const float mu = fm.cssEmPerMu * m;
    MathBox* rootV = makeVList(VListPosType::Shift, -toShift, {
        { rootBox, 0.f, HAlign::Left, 5.f * mu, -10.f * mu },
    }, opt);
    return makeHBox({ rootV, body }, opt, AtomClass::Ord);
}

// ---------------- 大型运算符与命名运算符 ----------------

MathBox* MathBuilder::buildOp(const AstNode* node, const Options& opt,
                              const AstNode* supNode, const AstNode* subNode) {
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();
    MathBox* baseBox = nullptr;
    float slant = 0.f;

    if (node->label == "__wrap__" && node->base) {
        baseBox = buildGroup(node->base, opt);
    } else if (node->isOpSymbol) {
        const bool large = (opt.style.size == 0) && (node->text != "\\smallint");
        const KatexFontId fid = large ? KatexFontId::Size2Regular : KatexFontId::Size1Regular;
        size_t p = 0;
        const char32_t cp = decodeUtf8One(node->label, p);
        MathBox* symBox = nullptr;
        if (cp == 0x222Fu || cp == 0x2230u) {
            // KaTeX Size1/Size2 不直接含 \oiint / \oiiint，组合 \oint + \int 还原
            const int extras = (cp == 0x2230u) ? 2 : 1;
            std::vector<MathBox*> parts;
            MathBox* first = makeGlyph(0x222Eu, fid, Mode::Math, opt, AtomClass::Op);
            parts.push_back(first);
            MathBox* last = first;
            for (int k = 0; k < extras; ++k) {
                parts.push_back(makeKern(-0.36f * m, true));
                last = makeGlyph(0x222Bu, fid, Mode::Math, opt, AtomClass::Op);
                parts.push_back(last);
            }
            symBox = makeHBox(std::move(parts), opt, AtomClass::Op);
            slant = last->italic;
        } else {
            MathBox* g = makeGlyph(cp, fid, Mode::Math, opt, AtomClass::Op);
            slant = g->italic;
            symBox = g;
        }
        const float axis = fm.axisHeight * m;
        const float shift = 0.5f * (symBox->height - symBox->depth) - axis;
        baseBox = makeVList(VListPosType::Shift, shift, { { symBox, 0.f, HAlign::Left, 0.f, 0.f } }, opt, AtomClass::Op);
        baseBox->italic = slant;
    } else {
        baseBox = makeTextRun(node->label, KatexFontId::MainRegular, Mode::Text, opt, AtomClass::Op);
    }

    if (!supNode && !subNode) return baseBox;

    // Limits 垂直堆叠（TeXbook Rule 13a）
    std::vector<VListItem> items;
    MathBox* subBox = subNode ? buildGroup(subNode, opt.havingStyle(opt.style.sub())) : nullptr;
    MathBox* supBox = supNode ? buildGroup(supNode, opt.havingStyle(opt.style.sup())) : nullptr;

    float baseShiftDown = 0.f;
    if (subBox) {
        const float gap = std::max(fm.bigOpSpacing2 * m, fm.bigOpSpacing4 * m - subBox->height);
        const float subShift = baseBox->depth + gap + subBox->height;
        items.push_back({ subBox, subShift, HAlign::Center, -0.5f * slant, 0.f });
    }
    items.push_back({ baseBox, baseShiftDown, HAlign::Center, 0.f, 0.f });
    if (supBox) {
        const float gap = std::max(fm.bigOpSpacing1 * m, fm.bigOpSpacing3 * m - supBox->depth);
        const float supShift = -(baseBox->height + gap + supBox->depth);
        items.push_back({ supBox, supShift, HAlign::Center, 0.5f * slant, 0.f });
    }
    MathBox* v = makeVList(VListPosType::IndividualShift, 0.f, std::move(items), opt, AtomClass::Op);
    v->height += (supBox ? fm.bigOpSpacing5 * m : 0.f);
    v->depth += (subBox ? fm.bigOpSpacing5 * m : 0.f);
    return v;
}

MathBox* MathBuilder::buildOperatorName(const AstNode* node, const Options& opt,
                                        const AstNode* supNode, const AstNode* subNode) {
    Options rmOpt = opt.withMathFont(MathFontKind::MathRm);
    auto ch = buildExpression(node->body, rmOpt, false);
    MathBox* baseBox = makeHBox(std::move(ch), opt, AtomClass::Op);
    if (!supNode && !subNode) return baseBox;

    AstNode temp = *node;
    temp.kind = AstKind::Op;
    temp.isOpSymbol = false;
    temp.label = "__wrap__";
    // 复用 limits 堆叠
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();
    std::vector<VListItem> items;
    if (subNode) {
        MathBox* subBox = buildGroup(subNode, opt.havingStyle(opt.style.sub()));
        const float gap = std::max(fm.bigOpSpacing2 * m, fm.bigOpSpacing4 * m - subBox->height);
        items.push_back({ subBox, baseBox->depth + gap + subBox->height, HAlign::Center, 0.f, 0.f });
    }
    items.push_back({ baseBox, 0.f, HAlign::Center, 0.f, 0.f });
    if (supNode) {
        MathBox* supBox = buildGroup(supNode, opt.havingStyle(opt.style.sup()));
        const float gap = std::max(fm.bigOpSpacing1 * m, fm.bigOpSpacing3 * m - supBox->depth);
        items.push_back({ supBox, -(baseBox->height + gap + supBox->depth), HAlign::Center, 0.f, 0.f });
    }
    return makeVList(VListPosType::IndividualShift, 0.f, std::move(items), opt, AtomClass::Op);
}

// ---------------- 拉伸 SVG、重音、水平花括号与可拉伸箭头 ----------------

MathBox* MathBuilder::makeStretchySvgBox(std::string_view label, float minWidthEm, const Options& opt) {
    std::string_view clean = (!label.empty() && label[0] == '\\') ? label.substr(1) : label;
    const float m = opt.sizeMultiplier();
    MathBox* svg = arena_.make(BoxKind::Svg);
    svg->stretchWidth = true;
    svg->hasColor = opt.hasColor;
    svg->color = opt.color;

    if (clean == "widehat" || clean == "widecheck" || clean == "widetilde" || clean == "utilde") {
        const bool isTilde = (clean == "widetilde" || clean == "utilde");
        const char* pName = isTilde ? "tilde3" : (clean == "widehat" ? "widehat3" : "widecheck3");
        const float vbW = isTilde ? 2339.f : 2364.f;
        const float vbH = isTilde ? 306.f : 360.f;
        const float hEm = (isTilde ? 0.306f : 0.36f) * m;
        svg->svgMode = SvgStretchMode::StretchXY;
        svg->svgPathD[0] = std::string(gen::lookupStaticSvgPath(pName));
        svg->svgPathCount = 1;
        svg->svgViewBoxW = vbW;
        svg->svgViewBoxH = vbH;
        svg->svgMinWidth = minWidthEm;
        svg->width = minWidthEm;
        svg->height = hEm;
        return svg;
    }

    StretchySvgInfo info{};
    if (lookupStretchySvgInfo(clean, info)) {
        svg->svgPathCount = info.pathCount;
        for (int i = 0; i < info.pathCount; ++i) {
            svg->svgPathD[i] = std::string(gen::lookupStaticSvgPath(info.paths[i]));
        }
        svg->svgViewBoxW = 400000.f;
        svg->svgViewBoxH = info.viewBoxHeight;
        svg->svgMinWidth = std::max(minWidthEm, info.minWidthEm * m);
        svg->svgAlign = info.alignMode;
        if (info.pathCount == 1) svg->svgMode = SvgStretchMode::SliceAlign;
        else if (info.pathCount == 2) svg->svgMode = SvgStretchMode::Segmented2;
        else svg->svgMode = SvgStretchMode::Segmented3;
        svg->width = svg->svgMinWidth;
        svg->height = (info.viewBoxHeight / 1000.f) * m;
        return svg;
    }
    svg->kind = BoxKind::Kern;
    return svg;
}

MathBox* MathBuilder::buildAccent(const AstNode* node, const Options& opt, bool isUnder) {
    MathBox* baseBox = buildGroup(node->base, isUnder ? opt : opt.havingCrampedStyle());
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();

    if (node->isStretchy) {
        MathBox* acc = makeStretchySvgBox(node->label, baseBox->width, opt);
        const float gap = (isUnder ? 0.08f : 0.05f) * m;
        if (isUnder) {
            return makeVList(VListPosType::IndividualShift, 0.f, {
                { acc, baseBox->depth + gap + acc->height, HAlign::Center, 0.f, 0.f },
                { baseBox, 0.f, HAlign::Center, 0.f, 0.f },
            }, opt, AtomClass::Ord);
        }
        return makeVList(VListPosType::IndividualShift, 0.f, {
            { baseBox, 0.f, HAlign::Center, 0.f, 0.f },
            { acc, -(baseBox->height + gap), HAlign::Center, 0.f, 0.f },
        }, opt, AtomClass::Ord);
    }

    // 常规字符重音（\hat / \bar / \vec / \dot / \ddot / \tilde 等）
    // KaTeX 0.9+ 使用静态 SVG "vec"（0.471×0.714em）替代组合字符 U+20D7，避免负左支撑偏移导致箭头左漂
    MathBox* accBox = nullptr;
    if (node->label == "\\vec") {
        MathBox* svg = arena_.make(BoxKind::Svg);
        svg->svgMode = SvgStretchMode::FixedViewBox;
        svg->svgPathD[0] = std::string(gen::lookupStaticSvgPath("vec"));
        svg->svgPathCount = 1;
        svg->svgViewBoxW = 471.f;
        svg->svgViewBoxH = 714.f;
        svg->width = 0.471f * m;
        svg->height = 0.714f * m;
        svg->depth = 0.f;
        svg->hasColor = opt.hasColor;
        svg->color = opt.color;
        accBox = svg;
    } else {
        const char32_t cp = accentCodepoint(node->label);
        accBox = makeGlyph(cp, KatexFontId::MainRegular, Mode::Math, opt);
    }
    const float clearance = std::min(baseBox->height, fm.xHeight * m);
    const float shiftUp = baseBox->height - clearance;
    const float skewShift = node->isShifty ? baseBox->skew : 0.f;
    return makeVList(VListPosType::IndividualShift, 0.f, {
        { baseBox, 0.f, HAlign::Center, 0.f, 0.f },
        { accBox, -shiftUp, HAlign::Center, 2.f * skewShift, 0.f },
    }, opt, AtomClass::Ord);
}

MathBox* MathBuilder::buildHorizBrace(const AstNode* node, const Options& opt,
                                      const AstNode* supNode, const AstNode* subNode) {
    MathBox* baseBox = buildGroup(node->base, opt);
    const float m = opt.sizeMultiplier();
    MathBox* brace = makeStretchySvgBox(node->label, baseBox->width, opt);
    const float gap = 0.06f * m;

    std::vector<VListItem> items;
    if (node->isOver) {
        items.push_back({ baseBox, 0.f, HAlign::Center, 0.f, 0.f });
        const float braceShift = -(baseBox->height + gap);
        items.push_back({ brace, braceShift, HAlign::Center, 0.f, 0.f });
        if (supNode) {
            MathBox* supB = buildGroup(supNode, opt.havingStyle(opt.style.sup()));
            items.push_back({ supB, braceShift - brace->height - 0.1f * m - supB->depth, HAlign::Center, 0.f, 0.f });
        }
    } else {
        const float braceShift = baseBox->depth + gap + brace->height;
        if (subNode) {
            MathBox* subB = buildGroup(subNode, opt.havingStyle(opt.style.sub()));
            items.push_back({ subB, braceShift + 0.1f * m + subB->height, HAlign::Center, 0.f, 0.f });
        }
        items.push_back({ brace, braceShift, HAlign::Center, 0.f, 0.f });
        items.push_back({ baseBox, 0.f, HAlign::Center, 0.f, 0.f });
    }
    return makeVList(VListPosType::IndividualShift, 0.f, std::move(items), opt, AtomClass::Op);
}

MathBox* MathBuilder::buildXArrow(const AstNode* node, const Options& opt) {
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();
    const Options scOpt = opt.havingStyle(Style::Script());
    MathBox* supBox = node->sup ? buildGroup(node->sup, scOpt) : nullptr;
    MathBox* subBox = node->sub ? buildGroup(node->sub, scOpt) : nullptr;

    const float pad = 0.5f * m;
    float contentW = 0.f;
    if (supBox) contentW = std::max(contentW, supBox->width + 2.f * pad);
    if (subBox) contentW = std::max(contentW, subBox->width + 2.f * pad);

    MathBox* arrow = makeStretchySvgBox(node->label, contentW, opt);
    const float axis = fm.axisHeight * m;
    const float arrowShift = -(axis - 0.5f * arrow->height);

    std::vector<VListItem> items;
    if (subBox) {
        const float subShift = -(axis - 0.5f * arrow->height) + 0.14f * m + subBox->height;
        items.push_back({ subBox, subShift, HAlign::Center, pad, pad });
    }
    items.push_back({ arrow, arrowShift, HAlign::Center, 0.f, 0.f });
    if (supBox) {
        const float supShift = -(axis + 0.5f * arrow->height + 0.14f * m + supBox->depth);
        items.push_back({ supBox, supShift, HAlign::Center, pad, pad });
    }
    return makeVList(VListPosType::IndividualShift, 0.f, std::move(items), opt, AtomClass::Rel);
}

// ---------------- 框线与删除线（\boxed / \fbox / \colorbox / \fcolorbox / \cancel / \cancelto / \sout / \angl / \phase / ulem） ----------------

MathBox* MathBuilder::buildEnclose(const AstNode* node, const Options& opt) {
    MathBox* inner = buildGroup(node->base, opt);
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();
    MathBox* fr = arena_.make(BoxKind::Frame);
    fr->inner = inner;
    fr->hasColor = opt.hasColor;
    fr->color = opt.color;

    const std::string_view lbl = node->label;
    if (lbl == "\\boxed" || lbl == "\\fbox" || lbl == "\\colorbox" || lbl == "\\fcolorbox") {
        const float bw = (lbl == "\\colorbox") ? 0.f : std::max(fm.fboxrule * m, opt.minRuleThickness);
        const float pad = fm.fboxsep * m;
        fr->padLeft = fr->padRight = fr->padTop = fr->padBottom = pad;
        fr->borderWidth = bw;
        fr->hasBgColor = node->hasBgColor;
        fr->bgColor = node->bgColor;
        fr->hasBorderColor = node->hasBorderColor;
        fr->borderColor = node->borderColor;
    } else if (lbl == "\\sout") {
        // 对齐 KaTeX enclose.ts + katex.scss：零边距不改变字距与行高，删除线固定在基线上 0.5*xHeight 共线
        fr->encloseFlags = kEncloseSout;
        fr->decorThickness = std::max(0.08f * m, opt.minRuleThickness);
        fr->strikeOffsetUp = 0.5f * fm.xHeight * m;
    } else if (lbl == "\\cancel" || lbl == "\\bcancel" || lbl == "\\xcancel" || lbl == "\\cancelto") {
        // 对齐 KaTeX cancel-lap：斜线轻微外扩以穿过首尾笔画，但不撑大外层占位宽高深
        const bool singleChar = isCharacterBox(node->base);
        fr->strokeOutsetX = (lbl == "\\cancelto") ? (0.14f * m) : (singleChar ? (0.04f * m) : (0.16f * m));
        fr->strokeOutsetY = (lbl == "\\cancelto") ? (0.14f * m) : (singleChar ? (0.16f * m) : (0.06f * m));
        fr->decorThickness = std::max(0.046f * m, opt.minRuleThickness);
        if (lbl == "\\cancel")        fr->encloseFlags = kEncloseCancel;
        else if (lbl == "\\bcancel")  fr->encloseFlags = kEncloseBCancel;
        else if (lbl == "\\xcancel")  fr->encloseFlags = static_cast<uint16_t>(kEncloseCancel | kEncloseBCancel);
        else                          fr->encloseFlags = kEncloseCancelArrow;
    } else if (lbl == "\\phase") {
        // 对齐 KaTeX steinmetz 参数：按相角斜线高度预留左内边距，避免斜线压字
        const float lineWeight = 0.06f * m;
        const float clearance = 0.35f * fm.xHeight * m;
        const float angleH = inner->height + inner->depth + lineWeight + clearance;
        fr->padLeft = angleH * 0.5f + lineWeight;
        fr->padRight = 0.04f * m;
        fr->padBottom = lineWeight + clearance;
        fr->decorThickness = std::max(lineWeight, opt.minRuleThickness);
        fr->encloseFlags = kEnclosePhase;
    } else if (lbl == "\\angl") {
        // 对齐 KaTeX actuarialangle：顶边 + 右边直角折线，左右各留 1mu 呼吸空间
        const float ruleTh = std::max(fm.defaultRuleThickness * m, opt.minRuleThickness);
        const float oneMu = 0.03889f * m;
        fr->padLeft = oneMu;
        fr->padRight = oneMu + ruleTh;
        fr->padTop = 4.f * ruleTh;
        fr->padBottom = std::max(0.f, 0.25f * m - inner->depth);
        fr->decorThickness = ruleTh;
        fr->encloseFlags = kEncloseAngl;
    } else if (lbl == "\\xout") {
        fr->decorThickness = std::max(0.05f * m, opt.minRuleThickness);
        fr->strikeOffsetUp = fm.xHeight * m;
        fr->encloseFlags = kEncloseXOut;
    } else if (lbl == "\\uuline") {
        const float ruleTh = std::max(0.052f * m, opt.minRuleThickness);
        fr->padBottom = std::max(0.f, 0.32f * m - inner->depth);
        fr->decorThickness = ruleTh;
        fr->encloseFlags = kEncloseUuline;
    } else if (lbl == "\\uwave") {
        const float ruleTh = std::max(0.05f * m, opt.minRuleThickness);
        fr->padBottom = std::max(0.f, 0.30f * m - inner->depth);
        fr->decorThickness = ruleTh;
        fr->encloseFlags = kEncloseUwave;
    }

    fr->width = inner->width + fr->padLeft + fr->padRight + 2.f * fr->borderWidth;
    fr->height = inner->height + fr->padTop + fr->borderWidth;
    fr->depth = inner->depth + fr->padBottom + fr->borderWidth;

    // \cancelto{val}{expr}：在斜箭头右上端点旁挂载约分目标值
    if (lbl == "\\cancelto" && node->sup) {
        MathBox* valBox = buildGroup(node->sup, opt.havingStyle(opt.style.sup()));
        const float shiftUp = fr->height + fr->strokeOutsetY - 0.12f * m + valBox->depth;
        MathBox* valV = makeVList(VListPosType::Shift, -shiftUp, {
            { valBox, 0.f, HAlign::Left, 0.10f * m, 0.f },
        }, opt);
        return makeHBox({ fr, valV }, opt, AtomClass::Ord);
    }
    return fr;
}

// ---------------- 矩阵、数组与对齐环境（TableBox） ----------------

MathBox* MathBuilder::buildArray(const AstNode* node, const Options& opt) {
    const float m = opt.sizeMultiplier();
    const auto& fm = opt.fontMetrics();

    MathBox* tb = arena_.make(BoxKind::Table);
    tb->atomClass = AtomClass::Ord;
    tb->hasColor = opt.hasColor;
    tb->color = opt.color;
    tb->tableColSep = node->colSepEm * m;
    tb->tableHskipBeforeAfter = node->hskipBeforeAfter;
    tb->tableAxisHeight = fm.axisHeight * m;
    tb->tableLeqno = compileOpt_.leqno;

    const float baseSkip = 1.2f * node->arrayStretch * m;
    const float jot = node->addJot ? (0.3f * m) : 0.f;
    tb->tableRowBaselineSkip = baseSkip + jot;

    // 构建列定义
    for (const ArrayColSpec& cs : node->cols) {
        TableCol col;
        if (cs.type == ArrayColSpec::Type::Separator) {
            col.isSeparator = true;
            col.dashed = cs.dashed;
            col.computedWidth = fm.arrayRuleWidth * m;
        } else {
            col.isSeparator = false;
            col.align = (cs.align == 'l') ? HAlign::Left : (cs.align == 'r' ? HAlign::Right : HAlign::Center);
            col.preGap = cs.preGap * m;
            col.postGap = cs.postGap * m;
        }
        tb->tableCols.push_back(col);
    }

    // 构建单元格并统计列宽、行高/行深
    const float minRowH = 0.7f * baseSkip;
    const float minRowD = 0.3f * baseSkip;

    for (size_t r = 0; r < node->rows.size(); ++r) {
        TableRow tr;
        if (r < node->hLinesBeforeRow.size()) tr.hLinesBefore = node->hLinesBeforeRow[r];
        if (r < node->rowGaps.size() && node->rowGaps[r].valid) {
            tr.extraGapAfter = std::max(0.f, calculateSize(node->rowGaps[r], opt) * m);
        }
        tr.computedHeight = minRowH;
        tr.computedDepth = minRowD + jot;

        size_t dataColIdx = 0;
        for (size_t c = 0; c < node->rows[r].size(); ++c) {
            MathBox* cellBox = buildGroup(node->rows[r][c], opt);
            tr.cells.push_back(cellBox);
            tr.computedHeight = std::max(tr.computedHeight, cellBox->height + 0.1f * m);
            tr.computedDepth = std::max(tr.computedDepth, cellBox->depth + 0.1f * m);

            while (dataColIdx < tb->tableCols.size() && tb->tableCols[dataColIdx].isSeparator) ++dataColIdx;
            if (dataColIdx >= tb->tableCols.size()) {
                TableCol extra;
                extra.align = HAlign::Center;
                tb->tableCols.push_back(extra);
            }
            tb->tableCols[dataColIdx].computedWidth = std::max(tb->tableCols[dataColIdx].computedWidth, cellBox->width);
            ++dataColIdx;
        }

        if (r < node->rowHasTag.size() && node->rowHasTag[r] && r < node->rowTags.size()) {
            auto tBoxes = buildExpression(node->rowTags[r], opt, true);
            tBoxes.insert(tBoxes.begin(), makeGlyph('(', KatexFontId::MainRegular, Mode::Text, opt));
            tBoxes.push_back(makeGlyph(')', KatexFontId::MainRegular, Mode::Text, opt));
            tr.tagBox = makeHBox(std::move(tBoxes), opt);
        }
        tb->tableRows.push_back(std::move(tr));
    }
    if (node->hLinesBeforeRow.size() > node->rows.size()) {
        tb->tableBottomHLines = node->hLinesBeforeRow.back();
    }

    // 计算表格总宽、总高与按 axisHeight 垂直居中后的 height/depth（与 emitTable 保持对称竖线留白）
    float totalW = 0.f;
    float maxTagW = 0.f;
    bool firstDataCol = true;
    bool prevWasSep = false;
    for (size_t i = 0; i < tb->tableCols.size(); ++i) {
        const TableCol& col = tb->tableCols[i];
        if (col.isSeparator) {
            if (!firstDataCol && !prevWasSep) {
                totalW += tb->tableColSep;
            } else if (prevWasSep) {
                totalW += 0.16f * m;
            }
            totalW += col.computedWidth;
            prevWasSep = true;
        } else {
            if (firstDataCol) {
                if (tb->tableHskipBeforeAfter || prevWasSep) totalW += tb->tableColSep;
                firstDataCol = false;
            } else if (prevWasSep) {
                totalW += tb->tableColSep;
            } else {
                totalW += 2.f * tb->tableColSep;
            }
            prevWasSep = false;
            totalW += col.preGap + col.computedWidth + col.postGap;
        }
    }
    if (!firstDataCol && !prevWasSep && tb->tableHskipBeforeAfter) totalW += tb->tableColSep;

    float totalH = 0.f;
    const float hlineStep = 0.22f;
    for (const TableRow& tr : tb->tableRows) {
        totalH += static_cast<float>(tr.hLinesBefore.size()) * hlineStep;
        totalH += tr.computedHeight + tr.computedDepth + tr.extraGapAfter;
        if (tr.tagBox) maxTagW = std::max(maxTagW, tr.tagBox->width + 1.2f * m);
    }
    totalH += static_cast<float>(tb->tableBottomHLines.size()) * hlineStep;

    tb->width = totalW + maxTagW;
    tb->height = totalH * 0.5f + tb->tableAxisHeight;
    tb->depth = std::max(0.f, totalH * 0.5f - tb->tableAxisHeight);
    return tb;
}

}  // namespace el::math
