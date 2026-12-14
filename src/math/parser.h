// KaTeX 递归下降解析器：将宏展开后的 TeX token 流构建为 AstNode 树。
#pragma once

#include "ast.h"
#include "macro_expander.h"

#include <string>
#include <vector>

namespace el::math {

namespace detail {
bool lookupBigOp(std::string_view name, std::string& symOut, bool& defaultLimits);
bool lookupTextOp(std::string_view name, std::string& labelOut, bool& defaultLimits);
bool lookupMathFontCmd(std::string_view cmd, MathFontKind& out);
bool lookupSizingCmd(std::string_view cmd, int& sizeIdx);
bool lookupStylingCmd(std::string_view cmd, Style& st);
bool lookupDelimSizingCmd(std::string_view cmd, int& sizeOut, AtomClass& clsOut);
bool lookupSimpleAccent(std::string_view cmd, std::string& symOut, bool& isShifty);
bool isStretchyAccentCmd(std::string_view cmd, bool& isUnder);
bool isXArrowCmd(std::string_view cmd);
bool lookupExplicitSpace(std::string_view cmd, Measurement& mOut);
}  // namespace detail

class Parser {
public:
    Parser(std::string input, AstArena& arena, int maxExpand = 1000, size_t maxNodes = 32768);

    std::vector<AstNode*> parse();

    bool hasError() const { return hasError_ || gullet_.hasError(); }
    const std::string& errorMessage() const {
        return hasError_ ? errorMsg_ : gullet_.errorMessage();
    }
    size_t errorOffset() const {
        return hasError_ ? errorOffset_ : gullet_.errorOffset();
    }

private:
    Token fetch();
    void consume();
    bool expect(const char* text, bool doConsume = true);
    void setError(std::string msg, size_t offset);
    void switchMode(Mode m);

    std::vector<AstNode*> parseExpression(bool breakOnInfix = false, const char* breakOnToken = nullptr);
    std::vector<AstNode*> handleInfixNodes(std::vector<AstNode*> body);
    AstNode* parseAtom(const char* breakOnToken);
    AstNode* parseGroup(const char* name, bool optional = false);
    AstNode* parseOptionalGroup();
    std::string parseStringGroup(const char* name, bool optional = false);
    Measurement parseSizeGroup(bool optional = false);
    std::string parseDelimiterGroup();

    AstNode* parseFunction(const Token& funcTok, const char* breakOnToken);
    AstNode* parseSymbol(const Token& tok);
    AstNode* parseEnvironment(const std::string& envName, size_t startOffset);
    AstNode* parseArrayEnv(const std::string& envName, size_t startOffset);
    AstNode* parseAccentOrArrow(const std::string& name, bool isUnder, bool isStretchy, bool isShifty);

    AstArena& arena_;
    MacroExpander gullet_;
    Mode mode_ = Mode::Math;
    bool hasNext_ = false;
    Token nextTok_{};
    int leftRightDepth_ = 0;
    int recursionDepth_ = 0;
    size_t maxNodes_ = 32768;

    bool hasError_ = false;
    std::string errorMsg_;
    size_t errorOffset_ = 0;
};

}  // namespace el::math
