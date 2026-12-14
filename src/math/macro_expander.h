// TeX 宏展开器（Gullet）：逆序 token 栈、分组作用域、静态与动态宏展开、防死循环守卫。
#pragma once

#include "lexer.h"
#include "math_types.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace el::math {

struct MacroDef {
    std::vector<Token> tokens;  // 逆序存储，与 TeX/KaTeX 一致
    int numArgs = 0;
    bool unexpandable = false;  // 用于 \let 指向非宏原语
    std::string alias;          // 用于 \let\a\b 别名
};

class MacroExpander {
public:
    MacroExpander(std::string input, Mode mode, int maxExpand);

    void switchMode(Mode m) { mode_ = m; }
    Mode mode() const { return mode_; }

    void beginGroup();
    void endGroup();
    void endGroups();

    Token future();
    Token popToken();
    void pushToken(Token t);
    void pushTokens(const std::vector<Token>& revTokens);
    void consumeSpaces();

    // 读取单个宏参数（若带花括号则脱去外层花括号）；返回逆序 token 列表
    std::vector<Token> consumeArg(const char* delim = nullptr);
    std::vector<std::vector<Token>> consumeArgs(int numArgs);

    // 展开并返回下一个非宏 token
    Token expandNextToken();
    bool expandOnce(bool onlyOnce = false);

    bool isExpandable(const std::string& name) const;
    void defineUserMacro(const std::string& name, MacroDef def, bool global);

    bool hasError() const { return hasError_; }
    const std::string& errorMessage() const { return errorMsg_; }
    size_t errorOffset() const { return errorOffset_; }
    void setError(std::string msg, size_t offset);

    // 将原始 LaTeX 串分词并逆序返回（供静态宏/动态宏展开）
    static std::vector<Token> tokenizeReversed(std::string_view src);

private:
    bool lookupMacro(const std::string& name, MacroDef& out) const;
    bool tryExpandBuiltinDynamic(const Token& tok);

    Lexer lexer_;
    Mode mode_ = Mode::Math;
    int maxExpand_ = 1000;
    int expansionCount_ = 0;
    std::vector<Token> stack_;  // 逆序栈：back() 是下一个要读的 token
    std::unordered_map<std::string, MacroDef> current_;
    std::vector<std::unordered_map<std::string, std::pair<bool, MacroDef>>> undoStack_;
    std::unordered_map<std::string, MacroDef> parsedStaticCache_;

    bool hasError_ = false;
    std::string errorMsg_;
    size_t errorOffset_ = 0;
};

}  // namespace el::math
