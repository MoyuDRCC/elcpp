// 手写 UTF-8/UTF-32 TeX 词法扫描器（零 std::regex 依赖，对齐 KaTeX Lexer.ts）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace el::math {

struct Token {
    std::string text;
    size_t start = 0;
    size_t end = 0;
    bool noexpand = false;
    bool treatAsRelax = false;

    bool isEof() const { return text == "EOF"; }
};

class Lexer {
public:
    explicit Lexer(std::string input);

    Token lex();
    void setCatcode(char ch, int code) { catcodes_[ch] = code; }
    int catcode(char ch) const {
        const auto it = catcodes_.find(ch);
        return it != catcodes_.end() ? it->second : 12;
    }
    const std::string& input() const { return input_; }

private:
    std::string input_;
    size_t pos_ = 0;
    std::unordered_map<char, int> catcodes_;
};

}  // namespace el::math
