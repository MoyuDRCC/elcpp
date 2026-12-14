// TeX 数学排版核心构建器：符号字体选择、连续字形合并、二元符降级、原子间距、VList 与通用节点分发。
#include "builder.h"
#include "generated/gen_tables.h"
#include "utf.h"

#include <algorithm>
#include <cmath>

namespace el::math {
namespace {

KatexFontId fontForMathStyle(MathFontKind kind, bool boldFallback = false) {
    switch (kind) {
        case MathFontKind::MathNormal:   return KatexFontId::MathItalic;
        case MathFontKind::MathRm:       return KatexFontId::MainRegular;
        case MathFontKind::MathIt:       return KatexFontId::MainItalic;
        case MathFontKind::MathBf:       return KatexFontId::MainBold;
        case MathFontKind::BoldSymbol:   return boldFallback ? KatexFontId::MainBold : KatexFontId::MathBoldItalic;
        case MathFontKind::MathBb:       return KatexFontId::AmsRegular;
        case MathFontKind::MathCal:      return KatexFontId::CaligraphicRegular;
        case MathFontKind::MathFrak:     return KatexFontId::FrakturRegular;
        case MathFontKind::MathBoldFrak: return KatexFontId::FrakturBold;
        case MathFontKind::MathScr:      return KatexFontId::ScriptRegular;
        case MathFontKind::MathSf:       return KatexFontId::SansSerifRegular;
        case MathFontKind::MathBoldSf:   return KatexFontId::SansSerifBold;
        case MathFontKind::MathItSf:     return KatexFontId::SansSerifItalic;
        case MathFontKind::MathTt:       return KatexFontId::TypewriterRegular;
        case MathFontKind::AmsRm:        return KatexFontId::AmsRegular;
        default:                         return KatexFontId::MainRegular;
    }
}

KatexFontId fontForTextStyle(const Options& opt, gen::SymbolFont symFont) {
    if (symFont == gen::SymbolFont::Ams) return KatexFontId::AmsRegular;
    switch (opt.textFamily) {
        case TextFamilyKind::Sf:
            if (opt.textBold) return KatexFontId::SansSerifBold;
            if (opt.textItalic) return KatexFontId::SansSerifItalic;
            return KatexFontId::SansSerifRegular;
        case TextFamilyKind::Tt:
            return KatexFontId::TypewriterRegular;
        case TextFamilyKind::Rm:
        case TextFamilyKind::Default:
        default:
            if (opt.textBold && opt.textItalic) return KatexFontId::MainBoldItalic;
            if (opt.textBold) return KatexFontId::MainBold;
            if (opt.textItalic) return KatexFontId::MainItalic;
            return KatexFontId::MainRegular;
    }
}

bool isBinLeftCanceller(AtomClass c) {
    return c == AtomClass::None || c == AtomClass::Bin || c == AtomClass::Open ||
           c == AtomClass::Rel || c == AtomClass::Op || c == AtomClass::Punct;
}

bool isBinRightCanceller(AtomClass c) {
    return c == AtomClass::None || c == AtomClass::Rel || c == AtomClass::Close || c == AtomClass::Punct;
}

// 将 Unicode 数学字母块 U+1D400..U+1D7FF 映射回对应 KaTeX 字体（对齐 wide-character.ts）
bool mapWideMathCodepoint(char32_t rawCp, KatexFontId& fontOut) {
    if (rawCp < 0x1D400u || rawCp > 0x1D7FFu) return false;
    if (rawCp <= 0x1D433u) { fontOut = KatexFontId::MainBold; return true; }
    if (rawCp <= 0x1D467u) { fontOut = KatexFontId::MathItalic; return true; }
    if (rawCp <= 0x1D49Bu) { fontOut = KatexFontId::MathBoldItalic; return true; }
    if (rawCp <= 0x1D4CFu) { fontOut = KatexFontId::ScriptRegular; return true; }
    if (rawCp >= 0x1D504u && rawCp <= 0x1D537u) { fontOut = KatexFontId::FrakturRegular; return true; }
    if (rawCp >= 0x1D538u && rawCp <= 0x1D56Bu) { fontOut = KatexFontId::AmsRegular; return true; }
    if (rawCp >= 0x1D56Cu && rawCp <= 0x1D59Fu) { fontOut = KatexFontId::FrakturBold; return true; }
    if (rawCp >= 0x1D5A0u && rawCp <= 0x1D5D3u) { fontOut = KatexFontId::SansSerifRegular; return true; }
    if (rawCp >= 0x1D5D4u && rawCp <= 0x1D607u) { fontOut = KatexFontId::SansSerifBold; return true; }
    if (rawCp >= 0x1D608u && rawCp <= 0x1D63Bu) { fontOut = KatexFontId::SansSerifItalic; return true; }
    if (rawCp >= 0x1D670u && rawCp <= 0x1D6A3u) { fontOut = KatexFontId::TypewriterRegular; return true; }
    if (rawCp >= 0x1D7CEu && rawCp <= 0x1D7D7u) { fontOut = KatexFontId::MainBold; return true; }
    if (rawCp >= 0x1D7E2u && rawCp <= 0x1D7EBu) { fontOut = KatexFontId::SansSerifRegular; return true; }
    if (rawCp >= 0x1D7ECu && rawCp <= 0x1D7F5u) { fontOut = KatexFontId::SansSerifBold; return true; }
    if (rawCp >= 0x1D7F6u && rawCp <= 0x1D7FFu) { fontOut = KatexFontId::TypewriterRegular; return true; }
    return false;
}

}  // namespace

MathBuilder::MathBuilder(BoxArena& arena, const CompileOptions& compileOpt)
    : arena_(arena),
      compileOpt_(compileOpt),
      rootEmPx_((compileOpt.baseFontSize > 0.f ? compileOpt.baseFontSize : 14.f) * 1.21f) {}

AtomClass MathBuilder::atomClassOfSymbol(gen::SymbolGroup g) {
    switch (g) {
        case gen::SymbolGroup::Bin:     return AtomClass::Bin;
        case gen::SymbolGroup::Rel:     return AtomClass::Rel;
        case gen::SymbolGroup::Open:    return AtomClass::Open;
        case gen::SymbolGroup::Close:   return AtomClass::Close;
        case gen::SymbolGroup::Punct:   return AtomClass::Punct;
        case gen::SymbolGroup::Inner:   return AtomClass::Inner;
        case gen::SymbolGroup::OpToken: return AtomClass::Op;
        default:                        return AtomClass::Ord;
    }
}

bool MathBuilder::isCharacterBox(const AstNode* node) {
    if (!node) return false;
    while (node->kind == AstKind::OrdGroup && node->body.size() == 1) node = node->body[0];
    if (node->kind == AstKind::Symbol) return true;
    if (node->kind == AstKind::Font && node->base) return isCharacterBox(node->base);
    if (node->kind == AstKind::Color && node->body.size() == 1) return isCharacterBox(node->body[0]);
    return false;
}

MathBox* MathBuilder::makeKern(float widthEm, bool isSpace) {
    MathBox* b = arena_.make(BoxKind::Kern);
    b->width = widthEm;
    b->isSpace = isSpace;
    b->atomClass = AtomClass::None;
    return b;
}

MathBox* MathBuilder::makeNullDelimiter(const Options& opt, AtomClass cls) {
    MathBox* b = makeKern(0.12f, false);  // $nulldelimiterspace = 1.2pt = 0.12em
    b->atomClass = cls;
    b->isTight = opt.style.isTight();
    return b;
}

MathBox* MathBuilder::makeRule(float widthEm, float heightEm, bool stretchW, bool dashed, const Options& opt) {
    MathBox* b = arena_.make(BoxKind::Rule);
    b->width = widthEm;
    b->ruleWidth = widthEm;
    const float h = std::max(heightEm, opt.minRuleThickness);
    b->height = h;
    b->ruleHeight = h;
    b->ruleThickness = h;
    b->stretchWidth = stretchW;
    b->ruleDashed = dashed;
    b->hasColor = opt.hasColor;
    b->color = opt.color;
    return b;
}

MathBox* MathBuilder::makeGlyph(char32_t cp, KatexFontId fontId, Mode mode, const Options& opt, AtomClass cls) {
    MathBox* b = arena_.make(BoxKind::Glyph);
    b->atomClass = cls;
    b->isTight = opt.style.isTight();
    b->fontScale = opt.sizeMultiplier();
    b->hasColor = opt.hasColor;
    b->color = opt.color;
    b->fallbackBold = opt.textBold || opt.mathFont == MathFontKind::MathBf || opt.mathFont == MathFontKind::BoldSymbol;
    b->fallbackItalic = opt.textItalic || opt.mathFont == MathFontKind::MathIt;

    appendUtf8(b->text, cp);
    const float m = opt.sizeMultiplier();

    if (fontId != KatexFontId::FallbackUi) {
        const gen::MetricFontId mf = kKatexFontMeta[static_cast<size_t>(fontId)].metricFont;
        if (const gen::CharMetricEntry* met = gen::lookupCharMetric(mf, cp)) {
            b->fontId = fontId;
            b->height = met->height * m;
            b->depth = met->depth * m;
            b->width = met->width * m;
            b->skew = met->skew * m;
            b->italic = (mode == Mode::Text || opt.mathFont == MathFontKind::MathIt) ? 0.f : (met->italic * m);
            // KaTeX 在 SymbolNode 右侧加上 italic 修正宽度
            b->width += b->italic;
            return b;
        }
        // 回退尝试 MainRegular
        if (fontId != KatexFontId::MainRegular) {
            if (const gen::CharMetricEntry* met = gen::lookupCharMetric(gen::MetricFontId::MainRegular, cp)) {
                b->fontId = KatexFontId::MainRegular;
                b->height = met->height * m;
                b->depth = met->depth * m;
                b->width = met->width * m;
                b->skew = met->skew * m;
                b->italic = (mode == Mode::Text) ? 0.f : (met->italic * m);
                b->width += b->italic;
                return b;
            }
        }
    }

    // CJK / 未收录 Unicode：显式分流到系统主题 UI 字体（避免 Windows 私有字体集掉中文）
    b->fontId = KatexFontId::FallbackUi;
    if (compileOpt_.shaper) {
        const float pxSize = rootEmPx_ * m;
        const FontSpec fs = resolveFontSpec(KatexFontId::FallbackUi, pxSize, b->fallbackBold, b->fallbackItalic,
                                            compileOpt_.fallbackUiFont);
        const std::wstring w = el::detail::utf8ToWide(b->text);
        const TextMetrics tm = compileOpt_.shaper->measure(w, fs, kInfinity, false);
        b->width = tm.width / rootEmPx_;
        b->height = tm.baseline / rootEmPx_;
        b->depth = std::max(0.f, (tm.height - tm.baseline) / rootEmPx_);
    } else {
        const bool wideCjk = cp >= 0x2E80u;
        b->width = (wideCjk ? 0.96f : 0.55f) * m;
        b->height = 0.72f * m;
        b->depth = 0.18f * m;
    }
    return b;
}

MathBox* MathBuilder::makeTextRun(std::string_view utf8, KatexFontId fontId, Mode mode, const Options& opt,
                                  AtomClass cls) {
    std::vector<MathBox*> chars;
    size_t p = 0;
    while (p < utf8.size()) {
        const char32_t cp = decodeUtf8One(utf8, p);
        chars.push_back(makeGlyph(cp, fontId, mode, opt, cls));
    }
    combineConsecutiveGlyphs(chars);
    if (chars.size() == 1) return chars[0];
    return makeHBox(std::move(chars), opt, cls);
}

MathBox* MathBuilder::makeHBox(std::vector<MathBox*> children, const Options& opt, AtomClass cls) {
    MathBox* b = arena_.make(BoxKind::HBox);
    b->atomClass = cls;
    b->isTight = opt.style.isTight();
    b->children = std::move(children);
    float w = 0.f, h = 0.f, d = 0.f;
    for (const MathBox* c : b->children) {
        if (!c) continue;
        w += c->width;
        h = std::max(h, c->height);
        d = std::max(d, c->depth);
    }
    b->width = w;
    b->height = h;
    b->depth = d;
    return b;
}

MathBox* MathBuilder::makeVList(VListPosType posType, float posData, std::vector<VListItem> items,
                                const Options& opt, AtomClass cls) {
    MathBox* b = arena_.make(BoxKind::VList);
    b->atomClass = cls;
    b->isTight = opt.style.isTight();
    if (items.empty()) return b;

    // 统一将所有定位模式归一化为每个子项的 shiftDown（正值向下，基线 = 0）
    if (posType != VListPosType::IndividualShift) {
        float totalH = 0.f;
        for (const auto& it : items) {
            if (it.box) totalH += it.box->height + it.box->depth;
        }
        float bottomY = 0.f;  // 向上为正坐标：bottomY 表示底部位置
        if (posType == VListPosType::Top) {
            bottomY = posData - totalH;
        } else if (posType == VListPosType::Bottom) {
            bottomY = -posData;
        } else if (posType == VListPosType::Shift) {
            const float firstD = items[0].box ? items[0].box->depth : 0.f;
            bottomY = -firstD - posData;
        } else {  // FirstBaseline
            const float firstD = items[0].box ? items[0].box->depth : 0.f;
            bottomY = -firstD;
        }
        float curY = bottomY;
        for (auto& it : items) {
            if (!it.box) continue;
            // 子项基线位于 curY + box->depth（向上为正），故 shiftDown = -(curY + box->depth)
            it.shiftDown = -(curY + it.box->depth);
            curY += it.box->height + it.box->depth;
        }
    }

    float maxW = 0.f;
    float maxH = 0.f;
    float maxD = 0.f;
    for (const auto& it : items) {
        if (!it.box) continue;
        if (!it.box->stretchWidth) {
            maxW = std::max(maxW, it.marginLeft + it.box->width + it.marginRight);
        }
        maxH = std::max(maxH, -it.shiftDown + it.box->height);
        maxD = std::max(maxD, it.shiftDown + it.box->depth);
    }
    // 拉伸宽度的横线/SVG 匹配最大非拉伸兄弟宽度
    for (auto& it : items) {
        if (it.box && it.box->stretchWidth) {
            it.box->width = std::max(maxW, it.box->svgMinWidth);
            maxW = std::max(maxW, it.box->width);
        }
    }

    b->vItems = std::move(items);
    b->width = maxW;
    b->height = maxH;
    b->depth = maxD;
    return b;
}

void MathBuilder::combineConsecutiveGlyphs(std::vector<MathBox*>& nodes) {
    if (nodes.size() < 2) return;
    size_t write = 0;
    for (size_t i = 0; i < nodes.size(); ++i) {
        MathBox* cur = nodes[i];
        if (write > 0 && cur && cur->kind == BoxKind::Glyph) {
            MathBox* prev = nodes[write - 1];
            const bool canMerge =
                prev && prev->kind == BoxKind::Glyph &&
                prev->fontId == cur->fontId &&
                prev->fontId != KatexFontId::FallbackUi &&  // 回退字体单独保留或仅在同文本模式合并
                std::fabs(prev->fontScale - cur->fontScale) < 1e-4f &&
                prev->hasColor == cur->hasColor &&
                (!prev->hasColor || prev->color == cur->color) &&
                prev->atomClass == cur->atomClass &&
                (prev->atomClass == AtomClass::Ord) &&
                prev->skew == 0.f && cur->skew == 0.f &&
                !(prev->italic > 0.f && prev->fontId == KatexFontId::MathItalic);
            if (canMerge) {
                // 合并同样式字形 run，保护 TextShaper 的 LRU 缓存
                prev->text += cur->text;
                prev->width += cur->width;
                prev->height = std::max(prev->height, cur->height);
                prev->depth = std::max(prev->depth, cur->depth);
                prev->italic = cur->italic;
                continue;
            }
        }
        nodes[write++] = cur;
    }
    nodes.resize(write);
}

void MathBuilder::applyBinaryCancellationAndSpacing(std::vector<MathBox*>& nodes, const Options& opt) {
    // 收集非空间节点索引以执行 TeXbook Rules 5-6 二元运算符降级
    std::vector<size_t> nonSpace;
    nonSpace.reserve(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i] && !nodes[i]->isSpace && !nodes[i]->forceNewline) {
            nonSpace.push_back(i);
        }
    }
    for (size_t k = 0; k < nonSpace.size(); ++k) {
        MathBox* cur = nodes[nonSpace[k]];
        if (cur->atomClass == AtomClass::Bin) {
            const AtomClass prevCls = (k == 0) ? AtomClass::None : nodes[nonSpace[k - 1]]->atomClass;
            const AtomClass nextCls = (k + 1 >= nonSpace.size()) ? AtomClass::None : nodes[nonSpace[k + 1]]->atomClass;
            if (isBinLeftCanceller(prevCls) || isBinRightCanceller(nextCls)) {
                cur->atomClass = AtomClass::Ord;
            }
        }
    }

    // 在相邻非空间原子之间插入 TeX 隐式间距（spacingData）
    std::vector<MathBox*> out;
    out.reserve(nodes.size() * 2);
    MathBox* prevNonSpace = nullptr;
    for (MathBox* cur : nodes) {
        if (!cur) continue;
        if (cur->forceNewline) {
            prevNonSpace = nullptr;
            out.push_back(cur);
            continue;
        }
        if (cur->isSpace) {
            out.push_back(cur);
            continue;
        }
        if (prevNonSpace) {
            const float mu = implicitAtomSpacingMu(prevNonSpace->atomClass, cur->atomClass, cur->isTight);
            if (mu > 0.f) {
                const float wEm = mu * opt.fontMetrics().cssEmPerMu * opt.sizeMultiplier();
                out.push_back(makeKern(wEm, true));
            }
        }
        if (cur->atomClass == AtomClass::Bin || cur->atomClass == AtomClass::Rel) {
            cur->allowBreakAfter = true;
        }
        out.push_back(cur);
        prevNonSpace = cur;
    }
    nodes = std::move(out);
}

MathBox* MathBuilder::buildRoot(const std::vector<AstNode*>& tree, const Options& opt) {
    // 顶层 \tag 分离处理
    const AstNode* tagNode = nullptr;
    std::vector<AstNode*> body = tree;
    if (tree.size() == 1 && tree[0] && tree[0]->kind == AstKind::Tag) {
        tagNode = tree[0];
        body = tagNode->body;
    }

    std::vector<MathBox*> built = buildExpression(body, opt, true);
    MathBox* root = makeHBox(std::move(built), opt, AtomClass::Ord);

    if (tagNode && !tagNode->tagBody.empty()) {
        std::vector<MathBox*> tagBoxes = buildExpression(tagNode->tagBody, opt, true);
        if (!tagNode->star) {
            // 非星号 \tag{1} 自动包括号 (1)
            tagBoxes.insert(tagBoxes.begin(), makeGlyph('(', KatexFontId::MainRegular, Mode::Text, opt));
            tagBoxes.push_back(makeGlyph(')', KatexFontId::MainRegular, Mode::Text, opt));
        }
        MathBox* tagH = makeHBox(std::move(tagBoxes), opt, AtomClass::Ord);
        std::vector<MathBox*> withTag;
        if (compileOpt_.leqno) {
            withTag = { tagH, makeKern(1.5f, true), root };
        } else {
            withTag = { root, makeKern(1.5f, true), tagH };
        }
        return makeHBox(std::move(withTag), opt, AtomClass::Ord);
    }
    return root;
}

std::vector<MathBox*> MathBuilder::buildExpression(const std::vector<AstNode*>& expr, const Options& opt,
                                                   bool isRealGroup) {
    std::vector<MathBox*> groups;
    groups.reserve(expr.size());
    for (const AstNode* n : expr) {
        if (!n) continue;
        MathBox* b = buildGroup(n, opt);
        if (!b) continue;
        if (b->isPartialGroup && b->kind == BoxKind::HBox) {
            for (MathBox* ch : b->children) groups.push_back(ch);
        } else {
            groups.push_back(b);
        }
    }
    combineConsecutiveGlyphs(groups);
    if (isRealGroup) {
        applyBinaryCancellationAndSpacing(groups, opt);
    }
    return groups;
}

MathBox* MathBuilder::buildSymbol(const AstNode* node, const Options& opt) {
    size_t p = 0;
    const char32_t rawCp = decodeUtf8One(node->text, p);
    const char32_t cp = node->replaceCp ? node->replaceCp : rawCp;
    const AtomClass cls = atomClassOfSymbol(node->symGroup);

    // 显式符号空格
    if (node->symGroup == gen::SymbolGroup::Spacing) {
        return makeKern(0.25f * opt.sizeMultiplier(), true);
    }

    // Unicode 数学字母块直接映射
    KatexFontId wideFont = KatexFontId::MainRegular;
    if (mapWideMathCodepoint(rawCp, wideFont)) {
        return makeGlyph(cp, wideFont, node->mode, opt, cls);
    }

    // 运算符/关系/定界符/标点：优先 MainRegular 或 AmsRegular（除非 boldsymbol）
    if (cls != AtomClass::Ord) {
        if (opt.mathFont == MathFontKind::BoldSymbol) {
            return makeGlyph(cp, KatexFontId::MainBold, node->mode, opt, cls);
        }
        const KatexFontId fid = (node->symFont == gen::SymbolFont::Ams)
                                    ? KatexFontId::AmsRegular
                                    : KatexFontId::MainRegular;
        return makeGlyph(cp, fid, node->mode, opt, cls);
    }

    // 普通符号（mathord / textord）
    const bool useMathFont = (node->mode == Mode::Math) || (opt.mathFont != MathFontKind::Default);
    if (useMathFont && opt.mathFont != MathFontKind::Default) {
        if (opt.mathFont == MathFontKind::BoldSymbol) {
            const bool hasMathBI = (node->symGroup != gen::SymbolGroup::TextOrd) &&
                                   (gen::lookupCharMetric(gen::MetricFontId::MathBoldItalic, cp) != nullptr);
            return makeGlyph(cp, hasMathBI ? KatexFontId::MathBoldItalic : KatexFontId::MainBold,
                             node->mode, opt, cls);
        }
        const KatexFontId fid = fontForMathStyle(opt.mathFont);
        return makeGlyph(cp, fid, node->mode, opt, cls);
    }

    if (node->mode == Mode::Math && node->symGroup == gen::SymbolGroup::MathOrd) {
        return makeGlyph(cp, KatexFontId::MathItalic, Mode::Math, opt, AtomClass::Ord);
    }
    const KatexFontId tfid = fontForTextStyle(opt, node->symFont);
    return makeGlyph(cp, tfid, node->mode, opt, AtomClass::Ord);
}

MathBox* MathBuilder::buildGroup(const AstNode* node, const Options& opt) {
    if (!node) return makeHBox({}, opt);

    switch (node->kind) {
        case AstKind::OrdGroup: {
            auto ch = buildExpression(node->body, opt, true);
            return makeHBox(std::move(ch), opt, AtomClass::Ord);
        }
        case AstKind::Symbol:
            return buildSymbol(node, opt);

        case AstKind::SupSub:
            return buildSupSub(node, opt);

        case AstKind::GenFrac:
            return buildGenFrac(node, opt);

        case AstKind::Sqrt:
            return buildSqrt(node, opt);

        case AstKind::Op:
            return buildOp(node, opt);

        case AstKind::OperatorName:
            return buildOperatorName(node, opt);

        case AstKind::DelimSizing:
            return buildDelimSizing(node, opt);

        case AstKind::LeftRight:
            return buildLeftRight(node, opt);

        case AstKind::Middle:
            return makeSizedDelim(node->leftDelim, 1, opt, AtomClass::Rel);

        case AstKind::Accent:
            return buildAccent(node, opt, false);

        case AstKind::AccentUnder:
            return buildAccent(node, opt, true);

        case AstKind::Overline: {
            MathBox* inner = buildGroup(node->base, opt.havingCrampedStyle());
            const float m = opt.sizeMultiplier();
            const float th = opt.fontMetrics().defaultRuleThickness * m;
            MathBox* line = makeRule(inner->width, th, true, false, opt);
            // TeXbook Rule 9：线上方留 1*th，线与内容之间留 3*th
            std::vector<VListItem> items;
            items.push_back({ inner, 0.f, HAlign::Left, 0.f, 0.f });
            items.push_back({ makeKern(3.f * th, true), 0.f, HAlign::Left, 0.f, 0.f });
            items.push_back({ line, 0.f, HAlign::Left, 0.f, 0.f });
            items.push_back({ makeKern(th, true), 0.f, HAlign::Left, 0.f, 0.f });
            return makeVList(VListPosType::FirstBaseline, 0.f, std::move(items), opt, AtomClass::Ord);
        }
        case AstKind::Underline: {
            MathBox* inner = buildGroup(node->base, opt);
            const float m = opt.sizeMultiplier();
            const float th = opt.fontMetrics().defaultRuleThickness * m;
            MathBox* line = makeRule(inner->width, th, true, false, opt);
            std::vector<VListItem> items;
            items.push_back({ makeKern(th, true), 0.f, HAlign::Left, 0.f, 0.f });
            items.push_back({ line, 0.f, HAlign::Left, 0.f, 0.f });
            items.push_back({ makeKern(3.f * th, true), 0.f, HAlign::Left, 0.f, 0.f });
            items.push_back({ inner, 0.f, HAlign::Left, 0.f, 0.f });
            return makeVList(VListPosType::Top, inner->height, std::move(items), opt, AtomClass::Ord);
        }
        case AstKind::HorizBrace:
            return buildHorizBrace(node, opt);

        case AstKind::XArrow:
            return buildXArrow(node, opt);

        case AstKind::Array:
            return buildArray(node, opt);

        case AstKind::Color: {
            Options subOpt = node->hasColor ? opt.withColor(node->color) : opt;
            auto ch = buildExpression(node->body, subOpt, false);
            MathBox* h = makeHBox(std::move(ch), subOpt, AtomClass::Ord);
            h->isPartialGroup = true;
            return h;
        }
        case AstKind::Font: {
            Options subOpt = opt.withMathFont(node->mathFont);
            return buildGroup(node->base, subOpt);
        }
        case AstKind::Text: {
            Options subOpt = opt;
            if (node->textFamily != TextFamilyKind::Default) subOpt = subOpt.withTextFamily(node->textFamily);
            if (node->textBold) subOpt = subOpt.withTextBold(true);
            if (node->textItalic) subOpt = subOpt.withTextItalic(true);
            auto ch = buildExpression(node->body, subOpt, false);
            return makeHBox(std::move(ch), subOpt, AtomClass::Ord);
        }
        case AstKind::Sizing: {
            Options subOpt = opt.havingSize(node->sizeIndex);
            auto ch = buildExpression(node->body, subOpt, true);
            return makeHBox(std::move(ch), subOpt, AtomClass::Ord);
        }
        case AstKind::Styling: {
            Options subOpt = opt.havingStyle(node->style);
            auto ch = buildExpression(node->body, subOpt, true);
            return makeHBox(std::move(ch), subOpt, AtomClass::Ord);
        }
        case AstKind::MathClass: {
            auto ch = buildExpression(node->body, opt, true);
            return makeHBox(std::move(ch), opt, node->atomClass);
        }
        case AstKind::Kern: {
            const float wEm = calculateSize(node->dim1, opt) * opt.sizeMultiplier();
            return makeKern(wEm, true);
        }
        case AstKind::Rule: {
            const float m = opt.sizeMultiplier();
            const float w = calculateSize(node->dim2, opt) * m;
            const float h = calculateSize(node->dim3, opt) * m;
            const float sh = node->dim1.valid ? calculateSize(node->dim1, opt) * m : 0.f;
            MathBox* r = makeRule(std::max(0.f, w), std::max(0.f, h), false, false, opt);
            if (std::fabs(sh) > 1e-4f) {
                MathBox* tf = arena_.make(BoxKind::Transform);
                tf->inner = r;
                tf->shiftY = sh;
                tf->width = r->width;
                tf->height = std::max(0.f, r->height + sh);
                tf->depth = std::max(0.f, -sh);
                return tf;
            }
            return r;
        }
        case AstKind::Enclose:
            return buildEnclose(node, opt);

        case AstKind::Lap: {
            MathBox* inner = buildGroup(node->base, opt);
            MathBox* tf = arena_.make(BoxKind::Transform);
            tf->inner = inner;
            tf->lapAlign = node->lapAlign;
            tf->zeroWidth = true;
            tf->width = 0.f;
            tf->height = inner->height;
            tf->depth = inner->depth;
            return tf;
        }
        case AstKind::Smash: {
            MathBox* inner = buildGroup(node->base, opt);
            MathBox* tf = arena_.make(BoxKind::Transform);
            tf->inner = inner;
            tf->zeroHeight = node->smashHeight;
            tf->zeroDepth = node->smashDepth;
            tf->width = inner->width;
            tf->height = node->smashHeight ? 0.f : inner->height;
            tf->depth = node->smashDepth ? 0.f : inner->depth;
            return tf;
        }
        case AstKind::Phantom: {
            auto ch = buildExpression(node->body, opt.withPhantom(), true);
            MathBox* inner = makeHBox(std::move(ch), opt, AtomClass::Ord);
            MathBox* tf = arena_.make(BoxKind::Transform);
            tf->inner = inner;
            tf->invisible = true;
            tf->width = node->phantomH ? inner->width : 0.f;
            tf->height = node->phantomV ? inner->height : 0.f;
            tf->depth = node->phantomV ? inner->depth : 0.f;
            return tf;
        }
        case AstKind::RaiseBox: {
            MathBox* inner = buildGroup(node->base, opt);
            const float dy = calculateSize(node->dim1, opt) * opt.sizeMultiplier();
            MathBox* tf = arena_.make(BoxKind::Transform);
            tf->inner = inner;
            tf->shiftY = dy;
            tf->width = inner->width;
            tf->height = std::max(0.f, inner->height + dy);
            tf->depth = std::max(0.f, inner->depth - dy);
            return tf;
        }
        case AstKind::ReflectBox: {
            MathBox* inner = buildGroup(node->base, opt);
            MathBox* tf = arena_.make(BoxKind::Transform);
            tf->inner = inner;
            tf->reflectX = true;
            tf->width = inner->width;
            tf->height = inner->height;
            tf->depth = inner->depth;
            return tf;
        }
        case AstKind::VCenter: {
            MathBox* inner = buildGroup(node->base, opt);
            const float axis = opt.fontMetrics().axisHeight * opt.sizeMultiplier();
            const float dy = axis - 0.5f * (inner->height - inner->depth);
            MathBox* tf = arena_.make(BoxKind::Transform);
            tf->inner = inner;
            tf->shiftY = dy;
            tf->width = inner->width;
            tf->height = std::max(0.f, inner->height + dy);
            tf->depth = std::max(0.f, inner->depth - dy);
            return tf;
        }
        case AstKind::Pmb: {
            auto ch = buildExpression(node->body, opt, true);
            MathBox* inner = makeHBox(std::move(ch), opt, AtomClass::Ord);
            MathBox* tf = arena_.make(BoxKind::Transform);
            tf->inner = inner;
            tf->pmbBold = true;
            tf->width = inner->width;
            tf->height = inner->height;
            tf->depth = inner->depth;
            return tf;
        }
        case AstKind::Verb:
            return makeTextRun(node->text, KatexFontId::TypewriterRegular, Mode::Text, opt, AtomClass::Ord);

        case AstKind::Cr: {
            MathBox* b = makeKern(0.f, true);
            b->forceNewline = node->newLine;
            return b;
        }
        case AstKind::MathChoice: {
            const std::vector<AstNode*>* chosen = &node->choiceText;
            if (opt.style.size == 0) chosen = &node->choiceDisplay;
            else if (opt.style.size == 2) chosen = &node->choiceScript;
            else if (opt.style.size >= 3) chosen = &node->choiceScriptScript;
            auto ch = buildExpression(*chosen, opt, true);
            return makeHBox(std::move(ch), opt, AtomClass::Ord);
        }
        default:
            return makeHBox({}, opt);
    }
}

}  // namespace el::math
