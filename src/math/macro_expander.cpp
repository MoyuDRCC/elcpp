// TeX 宏展开器实现：支持全部 314 条 KaTeX 静态宏以及 \def/\newcommand/\let/\@ifstar 等动态宏。
#include "macro_expander.h"
#include "generated/gen_tables.h"

#include <algorithm>

namespace el::math {
namespace {

int countMaxParam(const std::vector<Token>& revTokens) {
    int maxArg = 0;
    for (size_t i = revTokens.size(); i > 0; --i) {
        if (revTokens[i - 1].text == "#" && i >= 2) {
            const std::string& next = revTokens[i - 2].text;
            if (next.size() == 1 && next[0] >= '1' && next[0] <= '9') {
                maxArg = std::max(maxArg, next[0] - '0');
            }
            --i;  // 跳过参数号或 ##
        }
    }
    return maxArg;
}

}  // namespace

MacroExpander::MacroExpander(std::string input, Mode mode, int maxExpand)
    : lexer_(std::move(input)), mode_(mode), maxExpand_(maxExpand > 0 ? maxExpand : 1000) {}

void MacroExpander::setError(std::string msg, size_t offset) {
    if (!hasError_) {
        hasError_ = true;
        errorMsg_ = std::move(msg);
        errorOffset_ = offset;
    }
}

void MacroExpander::beginGroup() {
    if (undoStack_.size() >= 128) {
        setError("Too many nested groups", future().start);
        return;
    }
    undoStack_.emplace_back();
}

void MacroExpander::endGroup() {
    if (undoStack_.empty()) return;
    for (auto& [k, prev] : undoStack_.back()) {
        if (prev.first) {
            current_[k] = std::move(prev.second);
        } else {
            current_.erase(k);
        }
    }
    undoStack_.pop_back();
}

void MacroExpander::endGroups() {
    while (!undoStack_.empty()) endGroup();
}

void MacroExpander::defineUserMacro(const std::string& name, MacroDef def, bool global) {
    if (global) {
        for (auto& frame : undoStack_) frame.erase(name);
    } else if (!undoStack_.empty()) {
        auto& top = undoStack_.back();
        if (top.find(name) == top.end()) {
            const auto it = current_.find(name);
            if (it != current_.end()) {
                top.emplace(name, std::make_pair(true, it->second));
            } else {
                top.emplace(name, std::make_pair(false, MacroDef{}));
            }
        }
    }
    current_[name] = std::move(def);
}

Token MacroExpander::future() {
    if (stack_.empty()) {
        stack_.push_back(lexer_.lex());
    }
    return stack_.back();
}

Token MacroExpander::popToken() {
    future();
    Token t = std::move(stack_.back());
    stack_.pop_back();
    return t;
}

void MacroExpander::pushToken(Token t) { stack_.push_back(std::move(t)); }

void MacroExpander::pushTokens(const std::vector<Token>& revTokens) {
    stack_.insert(stack_.end(), revTokens.begin(), revTokens.end());
}

void MacroExpander::consumeSpaces() {
    while (!hasError_ && future().text == " ") {
        popToken();
    }
}

std::vector<Token> MacroExpander::tokenizeReversed(std::string_view src) {
    Lexer sub{ std::string(src) };
    std::vector<Token> out;
    for (;;) {
        Token t = sub.lex();
        if (t.isEof()) break;
        out.push_back(std::move(t));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::vector<Token> MacroExpander::consumeArg(const char* delim) {
    std::vector<Token> tokens;
    if (delim == nullptr) {
        consumeSpaces();
        Token t = popToken();
        if (t.isEof()) {
            setError("Unexpected end of input in macro argument", t.start);
            return tokens;
        }
        if (t.text == "{") {
            int depth = 1;
            while (depth > 0 && !hasError_) {
                Token cur = popToken();
                if (cur.isEof()) {
                    setError("Unclosed '{' in macro argument", t.start);
                    break;
                }
                if (cur.text == "{") {
                    ++depth;
                    tokens.push_back(std::move(cur));
                } else if (cur.text == "}") {
                    --depth;
                    if (depth > 0) tokens.push_back(std::move(cur));
                } else {
                    tokens.push_back(std::move(cur));
                }
            }
        } else {
            tokens.push_back(std::move(t));
        }
    } else {
        int depth = 0;
        while (!hasError_) {
            Token cur = popToken();
            if (cur.isEof()) {
                setError(std::string("Expected '") + delim + "' before end of input", cur.start);
                break;
            }
            if (depth == 0 && cur.text == delim) break;
            if (cur.text == "{") ++depth;
            else if (cur.text == "}" && depth > 0) --depth;
            tokens.push_back(std::move(cur));
        }
    }
    std::reverse(tokens.begin(), tokens.end());
    return tokens;
}

std::vector<std::vector<Token>> MacroExpander::consumeArgs(int numArgs) {
    std::vector<std::vector<Token>> args;
    args.reserve(static_cast<size_t>(std::max(0, numArgs)));
    for (int i = 0; i < numArgs && !hasError_; ++i) {
        args.push_back(consumeArg());
    }
    return args;
}

bool MacroExpander::lookupMacro(const std::string& name, MacroDef& out) const {
    const auto it = current_.find(name);
    if (it != current_.end()) {
        out = it->second;
        return true;
    }
    if (const gen::MacroEntry* sm = gen::lookupStaticMacro(name)) {
        out.tokens = tokenizeReversed(sm->expansion);
        out.numArgs = countMaxParam(out.tokens);
        out.unexpandable = false;
        return true;
    }
    return false;
}

bool MacroExpander::isExpandable(const std::string& name) const {
    if (name == "\\noexpand" || name == "\\expandafter" || name == "\\@firstoftwo" ||
        name == "\\@secondoftwo" || name == "\\@ifnextchar" || name == "\\TextOrMath" ||
        name == "\\char" || name == "\\newcommand" || name == "\\renewcommand" ||
        name == "\\providecommand" || name == "\\def" || name == "\\gdef" ||
        name == "\\edef" || name == "\\xdef" || name == "\\let" || name == "\\global" ||
        name == "\\long" || name == "\\outer" || name == "\\protected" ||
        name == "\\DeclareMathOperator") {
        return true;
    }
    const auto it = current_.find(name);
    if (it != current_.end()) return !it->second.unexpandable;
    return gen::lookupStaticMacro(name) != nullptr;
}

bool MacroExpander::tryExpandBuiltinDynamic(const Token& tok) {
    const std::string& name = tok.text;

    if (name == "\\noexpand") {
        Token t = popToken();
        if (isExpandable(t.text)) {
            t.noexpand = true;
            t.treatAsRelax = true;
        }
        pushToken(std::move(t));
        return true;
    }
    if (name == "\\expandafter") {
        Token t = popToken();
        expandOnce(true);
        pushToken(std::move(t));
        return true;
    }
    if (name == "\\@firstoftwo") {
        auto args = consumeArgs(2);
        if (args.size() == 2) pushTokens(args[0]);
        return true;
    }
    if (name == "\\@secondoftwo") {
        auto args = consumeArgs(2);
        if (args.size() == 2) pushTokens(args[1]);
        return true;
    }
    if (name == "\\@ifnextchar") {
        auto args = consumeArgs(3);
        consumeSpaces();
        const Token nxt = future();
        if (args.size() == 3) {
            if (args[0].size() == 1 && args[0][0].text == nxt.text) {
                pushTokens(args[1]);
            } else {
                pushTokens(args[2]);
            }
        }
        return true;
    }
    if (name == "\\TextOrMath") {
        auto args = consumeArgs(2);
        if (args.size() == 2) pushTokens(mode_ == Mode::Text ? args[0] : args[1]);
        return true;
    }
    if (name == "\\global" || name == "\\long" || name == "\\outer" || name == "\\protected") {
        // 前缀修饰：暂吸收并继续展开下一命令（\global\def 等）
        if (name == "\\global") {
            consumeSpaces();
            const Token nxt = future();
            if (nxt.text == "\\def") {
                popToken();
                Token g = nxt;
                g.text = "\\gdef";
                pushToken(std::move(g));
            }
        }
        return true;
    }
    if (name == "\\def" || name == "\\gdef" || name == "\\edef" || name == "\\xdef") {
        const bool isGlobal = (name == "\\gdef" || name == "\\xdef");
        consumeSpaces();
        const Token cmdTok = popToken();
        if (cmdTok.isEof()) {
            setError("Expected macro name after " + name, cmdTok.start);
            return true;
        }
        int numArgs = 0;
        while (!hasError_) {
            Token t = future();
            if (t.isEof() || t.text == "{") break;
            popToken();
            if (t.text == "#") {
                Token d = popToken();
                if (d.text.size() == 1 && d.text[0] >= '1' && d.text[0] <= '9') {
                    numArgs = std::max(numArgs, d.text[0] - '0');
                }
            }
        }
        std::vector<Token> body = consumeArg();
        defineUserMacro(cmdTok.text, MacroDef{ std::move(body), numArgs, false, {} }, isGlobal);
        return true;
    }
    if (name == "\\let") {
        consumeSpaces();
        const Token lhs = popToken();
        consumeSpaces();
        if (future().text == "=") {
            popToken();
            consumeSpaces();
        }
        const Token rhs = popToken();
        if (!lhs.isEof() && !rhs.isEof()) {
            MacroDef existing;
            if (lookupMacro(rhs.text, existing)) {
                defineUserMacro(lhs.text, std::move(existing), false);
            } else {
                MacroDef aliasDef;
                aliasDef.tokens = { rhs };
                aliasDef.numArgs = 0;
                defineUserMacro(lhs.text, std::move(aliasDef), false);
            }
        }
        return true;
    }
    if (name == "\\newcommand" || name == "\\renewcommand" || name == "\\providecommand") {
        consumeSpaces();
        if (future().text == "*") popToken();
        const auto nameArg = consumeArg();
        if (nameArg.empty()) {
            setError("Invalid macro name in " + name, tok.start);
            return true;
        }
        const std::string macroName = nameArg.back().text;
        int numArgs = 0;
        consumeSpaces();
        if (future().text == "[") {
            popToken();
            const auto numToks = consumeArg("]");
            if (!numToks.empty() && numToks.back().text.size() == 1 &&
                numToks.back().text[0] >= '0' && numToks.back().text[0] <= '9') {
                numArgs = numToks.back().text[0] - '0';
            }
            consumeSpaces();
            if (future().text == "[") {
                // 可选默认参数（跳过默认槽占位）
                popToken();
                consumeArg("]");
            }
        }
        std::vector<Token> body = consumeArg();
        const bool exists = isExpandable(macroName);
        if (name != "\\providecommand" || !exists) {
            defineUserMacro(macroName, MacroDef{ std::move(body), numArgs, false, {} }, false);
        }
        return true;
    }
    if (name == "\\DeclareMathOperator") {
        consumeSpaces();
        const bool starred = (future().text == "*");
        if (starred) popToken();
        const auto nameArg = consumeArg();
        const auto bodyArg = consumeArg();
        if (!nameArg.empty()) {
            std::vector<Token> exp;
            exp.push_back(Token{ "}", tok.start, tok.end });
            exp.insert(exp.end(), bodyArg.begin(), bodyArg.end());
            exp.push_back(Token{ "{", tok.start, tok.end });
            if (starred) exp.push_back(Token{ "*", tok.start, tok.end });
            exp.push_back(Token{ "\\operatorname", tok.start, tok.end });
            defineUserMacro(nameArg.back().text, MacroDef{ std::move(exp), 0, false, {} }, false);
        }
        return true;
    }
    if (name == "\\char") {
        Token t = popToken();
        uint32_t code = 0;
        int base = 10;
        if (t.text == "'") { base = 8; t = popToken(); }
        else if (t.text == "\"") { base = 16; t = popToken(); }
        else if (t.text == "`") {
            t = popToken();
            if (!t.text.empty()) {
                size_t p = (t.text[0] == '\\' && t.text.size() > 1) ? 1u : 0u;
                code = static_cast<uint32_t>(decodeUtf8One(t.text, p));
            }
            std::string s;
            appendUtf8(s, code ? code : 0xFFFDu);
            pushToken(Token{ std::move(s), tok.start, tok.end, true, false });
            return true;
        }
        auto digitVal = [&](const std::string& s) -> int {
            if (s.size() != 1) return -1;
            const char c = s[0];
            if (c >= '0' && c <= '9') return (c - '0' < base) ? (c - '0') : -1;
            if (base == 16 && c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (base == 16 && c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        int d = digitVal(t.text);
        if (d >= 0) {
            code = static_cast<uint32_t>(d);
            while (true) {
                const int nd = digitVal(future().text);
                if (nd < 0) break;
                popToken();
                code = code * static_cast<uint32_t>(base) + static_cast<uint32_t>(nd);
            }
            if (future().text == " ") popToken();
        }
        std::string s;
        appendUtf8(s, code ? code : 0xFFFDu);
        pushToken(Token{ std::move(s), tok.start, tok.end, true, false });
        return true;
    }
    return false;
}

bool MacroExpander::expandOnce(bool onlyOnce) {
    if (hasError_) return false;
    Token top = popToken();
    if (top.noexpand || top.isEof()) {
        pushToken(std::move(top));
        return false;
    }
    if (!isExpandable(top.text)) {
        if (onlyOnce) pushToken(std::move(top));
        else pushToken(std::move(top));
        return false;
    }

    if (++expansionCount_ > maxExpand_) {
        setError("Too many expansions: infinite loop or need to increase maxExpand", top.start);
        return false;
    }

    if (tryExpandBuiltinDynamic(top)) {
        return true;
    }

    MacroDef def;
    const auto uit = current_.find(top.text);
    if (uit != current_.end()) {
        def = uit->second;
    } else if (const gen::MacroEntry* sm = gen::lookupStaticMacro(top.text)) {
        auto cit = parsedStaticCache_.find(top.text);
        if (cit == parsedStaticCache_.end()) {
            MacroDef d;
            d.tokens = tokenizeReversed(sm->expansion);
            d.numArgs = countMaxParam(d.tokens);
            cit = parsedStaticCache_.emplace(top.text, std::move(d)).first;
        }
        def = cit->second;
    } else {
        pushToken(std::move(top));
        return false;
    }

    if (def.numArgs == 0) {
        pushTokens(def.tokens);
        return true;
    }

    const auto args = consumeArgs(def.numArgs);
    if (hasError_) return false;

    // 逆序模板中替换 #1..#9 与 ##
    std::vector<Token> expanded;
    expanded.reserve(def.tokens.size() + 8);
    // def.tokens 是逆序的，即逻辑上从高下标到低下标读取
    std::vector<Token> forward(def.tokens.rbegin(), def.tokens.rend());
    for (size_t i = 0; i < forward.size(); ++i) {
        if (forward[i].text == "#" && i + 1 < forward.size()) {
            const std::string& nxt = forward[i + 1].text;
            if (nxt == "#") {
                expanded.push_back(forward[i]);
                ++i;
                continue;
            }
            if (nxt.size() == 1 && nxt[0] >= '1' && nxt[0] <= '9') {
                const size_t argIdx = static_cast<size_t>(nxt[0] - '1');
                if (argIdx < args.size()) {
                    // args[argIdx] 是逆序的，这里按正向追加再统一反转
                    for (auto rit = args[argIdx].rbegin(); rit != args[argIdx].rend(); ++rit) {
                        expanded.push_back(*rit);
                    }
                }
                ++i;
                continue;
            }
        }
        expanded.push_back(forward[i]);
    }
    std::reverse(expanded.begin(), expanded.end());
    pushTokens(expanded);
    return true;
}

Token MacroExpander::expandNextToken() {
    while (!hasError_) {
        const Token top = future();
        if (top.isEof()) return popToken();
        if (!top.noexpand && isExpandable(top.text)) {
            if (!expandOnce(false)) break;
            continue;
        }
        Token res = popToken();
        if (res.treatAsRelax) res.text = "\\relax";
        return res;
    }
    return Token{ "EOF", errorOffset_, errorOffset_ };
}

}  // namespace el::math
