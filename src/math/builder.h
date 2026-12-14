// TeX 数学排版构建器：将 AstNode 树转换为精确度量的 MathBox 树（对齐 KaTeX buildHTML/buildCommon/delimiter）。
#pragma once

#include "ast.h"
#include "el/math/formula.h"
#include "math_box.h"

#include <vector>

namespace el::math {

class MathBuilder {
public:
    MathBuilder(BoxArena& arena, const CompileOptions& compileOpt);

    MathBox* buildRoot(const std::vector<AstNode*>& tree, const Options& opt);
    std::vector<MathBox*> buildExpression(const std::vector<AstNode*>& expr, const Options& opt,
                                          bool isRealGroup);
    MathBox* buildGroup(const AstNode* node, const Options& opt);

    // 供 builder_constructs.cpp 复用的底层构造方法
    MathBox* makeGlyph(char32_t cp, KatexFontId fontId, Mode mode, const Options& opt,
                       AtomClass cls = AtomClass::Ord);
    MathBox* makeTextRun(std::string_view utf8, KatexFontId fontId, Mode mode, const Options& opt,
                         AtomClass cls = AtomClass::Ord);
    MathBox* makeHBox(std::vector<MathBox*> children, const Options& opt, AtomClass cls = AtomClass::Ord);
    MathBox* makeKern(float widthEm, bool isSpace = true);
    MathBox* makeRule(float widthEm, float heightEm, bool stretchW, bool dashed, const Options& opt);
    MathBox* makeNullDelimiter(const Options& opt, AtomClass cls);

    enum class VListPosType : uint8_t { IndividualShift, Top, Bottom, Shift, FirstBaseline };
    MathBox* makeVList(VListPosType posType, float posData, std::vector<VListItem> items,
                       const Options& opt, AtomClass cls = AtomClass::Ord);

    // 复杂构造实现（分布于 builder_constructs.cpp）
    MathBox* buildSupSub(const AstNode* node, const Options& opt);
    MathBox* buildGenFrac(const AstNode* node, const Options& opt);
    MathBox* buildSqrt(const AstNode* node, const Options& opt);
    MathBox* buildOp(const AstNode* node, const Options& opt,
                     const AstNode* supNode = nullptr, const AstNode* subNode = nullptr);
    MathBox* buildOperatorName(const AstNode* node, const Options& opt,
                               const AstNode* supNode = nullptr, const AstNode* subNode = nullptr);
    MathBox* buildAccent(const AstNode* node, const Options& opt, bool isUnder);
    MathBox* buildHorizBrace(const AstNode* node, const Options& opt,
                             const AstNode* supNode = nullptr, const AstNode* subNode = nullptr);
    MathBox* buildXArrow(const AstNode* node, const Options& opt);
    MathBox* buildLeftRight(const AstNode* node, const Options& opt);
    MathBox* buildDelimSizing(const AstNode* node, const Options& opt);
    MathBox* buildArray(const AstNode* node, const Options& opt);
    MathBox* buildEnclose(const AstNode* node, const Options& opt);

    // 定界符与拉伸 SVG 算法
    MathBox* makeSizedDelim(std::string_view delim, int size1To4, const Options& opt, AtomClass cls);
    MathBox* makeCustomSizedDelim(std::string_view delim, float heightTotalEm, bool center,
                                  const Options& opt, AtomClass cls);
    MathBox* makeLeftRightDelim(std::string_view delim, float heightEm, float depthEm,
                                const Options& opt, AtomClass cls);
    MathBox* makeStretchySvgBox(std::string_view label, float minWidthEm, const Options& opt);

    static bool isCharacterBox(const AstNode* node);
    static AtomClass atomClassOfSymbol(gen::SymbolGroup g);

private:
    MathBox* buildSymbol(const AstNode* node, const Options& opt);
    void combineConsecutiveGlyphs(std::vector<MathBox*>& nodes);
    void applyBinaryCancellationAndSpacing(std::vector<MathBox*>& nodes, const Options& opt);

    BoxArena& arena_;
    const CompileOptions& compileOpt_;
    float rootEmPx_ = 16.94f;
};

}  // namespace el::math
