// JS / TS 词法分析器：支持 ES2022/TS 字面量、模板插值嵌套栈、正则/除号消歧与括号平衡校验。
#include "fmt_js_internal.h"

#include <unordered_set>

namespace el::format::detail {

namespace {

bool isIdentStart(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80u;
}

bool isIdentContinue(unsigned char c) {
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool isHexDigit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

enum class BracketKind : uint8_t { Paren = 0, Square, Brace, TemplateExpr };

struct BracketEntry {
    BracketKind kind = BracketKind::Paren;
    size_t offset = 0;
    int braceDepthBase = 0;
    bool isControlParen = false;  // if/while/for/with 后的 (...)
    bool braceIsBlock = false;
};

bool canPrecedeRegex(const JsToken* prev, const BracketEntry* lastClosed) {
    if (!prev) return true;
    if (prev->kind == JsTokKind::Punct) {
        const std::string_view t = prev->text;
        if (t == "(" || t == "[" || t == "{" || t == "," || t == ";" || t == ":" || t == "?") {
            return true;
        }
        if (t == ")") return lastClosed && lastClosed->isControlParen;
        if (t == "}") return lastClosed && lastClosed->braceIsBlock;
        return false;
    }
    if (prev->kind == JsTokKind::Operator) {
        return prev->text != "++" && prev->text != "--";
    }
    if (prev->kind == JsTokKind::TemplateHead || prev->kind == JsTokKind::TemplateMiddle) {
        return true;
    }
    if (prev->kind == JsTokKind::Keyword) {
        const std::string_view k = prev->text;
        return k == "return" || k == "throw" || k == "case" || k == "default" || k == "in" ||
               k == "of" || k == "instanceof" || k == "typeof" || k == "void" || k == "delete" ||
               k == "await" || k == "yield" || k == "new" || k == "else" || k == "do" ||
               k == "export";
    }
    return false;
}

bool looksLikeBlockStart(const JsToken* prev, bool isParenHeaderAfterKeyword) {
    if (!prev) return true;
    if (isParenHeaderAfterKeyword) return true;
    if (prev->kind == JsTokKind::Keyword) {
        const std::string_view k = prev->text;
        return k == "else" || k == "try" || k == "finally" || k == "do" || k == "static";
    }
    if (prev->kind == JsTokKind::Operator) return prev->text == "=>";
    if (prev->kind == JsTokKind::Punct) {
        return prev->text == ";" || prev->text == "{" || prev->text == "}";
    }
    if (prev->kind == JsTokKind::Identifier) {
        // 如 function foo() {} 后面是 ), 而 class Foo {} / interface Foo {} / namespace Foo {} 后面是标识符
        return true;
    }
    return false;
}

}  // namespace

bool isJsKeyword(std::string_view word) {
    static const std::unordered_set<std::string_view> kWords = {
        "abstract",   "any",        "as",         "asserts",    "async",    "await",
        "bigint",     "boolean",    "break",      "case",       "catch",    "class",
        "const",      "continue",   "debugger",   "declare",    "default",  "delete",
        "do",         "else",       "enum",       "export",     "extends",  "false",
        "finally",    "for",        "from",       "function",   "get",      "if",
        "implements", "import",     "in",         "infer",      "instanceof", "interface",
        "is",         "keyof",      "let",        "module",     "namespace", "never",
        "new",        "null",       "number",     "object",     "of",       "override",
        "package",    "private",    "protected",  "public",     "readonly", "return",
        "satisfies",  "set",        "static",     "string",     "super",    "switch",
        "symbol",     "this",       "throw",      "true",       "try",      "type",
        "typeof",     "undefined",  "unique",     "unknown",    "var",      "void",
        "while",      "with",       "yield",
    };
    return kWords.count(word) > 0;
}

bool lexJsTokens(std::string_view src, bool /*isTypeScript*/, std::vector<JsToken>& outTokens,
                 FormatResult& outErr) {
    outTokens.clear();
    size_t pos = 0;
    int line = 1;
    std::vector<BracketEntry> brackets;
    const JsToken* lastSigPtr = nullptr;
    std::vector<JsToken> sigBackup;  // 仅保留最近 2 个有效非注释 token 用作启发式判断
    BracketEntry lastClosed{};
    bool hasLastClosed = false;

    auto pushSig = [&](const JsToken& tk) {
        if (tk.kind == JsTokKind::LineComment || tk.kind == JsTokKind::BlockComment ||
            tk.kind == JsTokKind::Hashbang) {
            return;
        }
        sigBackup.push_back(tk);
        if (sigBackup.size() > 3) sigBackup.erase(sigBackup.begin());
        lastSigPtr = &sigBackup.back();
    };

    auto prevSigBefore = [&](size_t back) -> const JsToken* {
        if (sigBackup.size() <= back) return nullptr;
        return &sigBackup[sigBackup.size() - 1 - back];
    };

    // 从指定偏移开始扫描模板字面量余段（` 或 } 后）
    auto scanTemplateFragment = [&](size_t startOff, bool isContinuation, bool hadNl, bool blankNl) -> bool {
        const size_t n = src.size();
        size_t i = startOff + 1;
        int startLine = line;
        while (i < n) {
            const char c = src[i];
            if (c == '\\') {
                if (i + 1 >= n) {
                    outErr = makeErrorAt(src, startOff, "Unterminated template literal escape");
                    return false;
                }
                if (src[i + 1] == '\n') ++line;
                i += 2;
                continue;
            }
            if (c == '`') {
                ++i;
                JsToken tk;
                tk.kind = isContinuation ? JsTokKind::TemplateTail : JsTokKind::TemplateNoSub;
                tk.text = std::string(src.substr(startOff, i - startOff));
                tk.offset = startOff;
                tk.line = startLine;
                tk.hadNewlineBefore = hadNl;
                tk.blankLineBefore = blankNl;
                pos = i;
                outTokens.push_back(tk);
                pushSig(tk);
                return true;
            }
            if (c == '$' && i + 1 < n && src[i + 1] == '{') {
                i += 2;
                JsToken tk;
                tk.kind = isContinuation ? JsTokKind::TemplateMiddle : JsTokKind::TemplateHead;
                tk.text = std::string(src.substr(startOff, i - startOff));
                tk.offset = startOff;
                tk.line = startLine;
                tk.hadNewlineBefore = hadNl;
                tk.blankLineBefore = blankNl;
                pos = i;
                brackets.push_back(BracketEntry{ BracketKind::TemplateExpr, startOff, 0, false, false });
                outTokens.push_back(tk);
                pushSig(tk);
                return true;
            }
            if (c == '\n') ++line;
            ++i;
        }
        outErr = makeErrorAt(src, startOff, "Unterminated template literal");
        return false;
    };

    // 首行 Hashbang
    if (src.size() >= 2 && src[0] == '#' && src[1] == '!') {
        while (pos < src.size() && src[pos] != '\n') ++pos;
        outTokens.push_back(JsToken{ JsTokKind::Hashbang, std::string(src.substr(0, pos)), 0, 1, false, false });
    }

    while (pos < src.size()) {
        int nlCount = 0;
        while (pos < src.size() &&
               (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\n' || src[pos] == '\r')) {
            if (src[pos] == '\n') {
                ++line;
                ++nlCount;
            }
            ++pos;
        }
        if (pos >= src.size()) break;

        const bool hadNl = (nlCount >= 1);
        const bool blankNl = (nlCount >= 2);
        const size_t tokStart = pos;
        const int tokLine = line;
        const char c = src[pos];

        // 行注释
        if (c == '/' && pos + 1 < src.size() && src[pos + 1] == '/') {
            while (pos < src.size() && src[pos] != '\n') ++pos;
            outTokens.push_back(JsToken{ JsTokKind::LineComment, std::string(src.substr(tokStart, pos - tokStart)),
                                         tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // 块注释
        if (c == '/' && pos + 1 < src.size() && src[pos + 1] == '*') {
            pos += 2;
            bool closed = false;
            while (pos + 1 < src.size()) {
                if (src[pos] == '\n') ++line;
                if (src[pos] == '*' && src[pos + 1] == '/') {
                    pos += 2;
                    closed = true;
                    break;
                }
                ++pos;
            }
            if (!closed) {
                outErr = makeErrorAt(src, tokStart, "Unterminated block comment '/*'");
                return false;
            }
            outTokens.push_back(JsToken{ JsTokKind::BlockComment, std::string(src.substr(tokStart, pos - tokStart)),
                                         tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // 字符串 '...' / "..."
        if (c == '\'' || c == '"') {
            const char q = c;
            ++pos;
            bool closed = false;
            while (pos < src.size()) {
                const char sc = src[pos];
                if (sc == '\n') {
                    outErr = makeErrorAt(src, tokStart, "Unterminated string literal");
                    return false;
                }
                if (sc == '\\') {
                    if (pos + 1 >= src.size()) break;
                    if (src[pos + 1] == '\n') ++line;
                    pos += 2;
                    continue;
                }
                ++pos;
                if (sc == q) {
                    closed = true;
                    break;
                }
            }
            if (!closed) {
                outErr = makeErrorAt(src, tokStart, "Unterminated string literal");
                return false;
            }
            JsToken tk{ JsTokKind::String, std::string(src.substr(tokStart, pos - tokStart)),
                        tokStart, tokLine, hadNl, blankNl };
            outTokens.push_back(tk);
            pushSig(tk);
            hasLastClosed = false;
            continue;
        }

        // 模板字面量 `...`
        if (c == '`') {
            if (!scanTemplateFragment(tokStart, false, hadNl, blankNl)) return false;
            hasLastClosed = false;
            continue;
        }

        // 正则字面量 vs 除法 '/'
        if (c == '/' && canPrecedeRegex(lastSigPtr, hasLastClosed ? &lastClosed : nullptr)) {
            ++pos;
            bool inClass = false;
            bool closed = false;
            while (pos < src.size()) {
                const char rc = src[pos];
                if (rc == '\n') break;
                if (rc == '\\') {
                    if (pos + 1 >= src.size() || src[pos + 1] == '\n') break;
                    pos += 2;
                    continue;
                }
                if (rc == '[') {
                    inClass = true;
                } else if (rc == ']') {
                    inClass = false;
                } else if (rc == '/' && !inClass) {
                    ++pos;
                    closed = true;
                    break;
                }
                ++pos;
            }
            if (!closed) {
                outErr = makeErrorAt(src, tokStart, "Unterminated regular expression literal");
                return false;
            }
            while (pos < src.size() && ((src[pos] >= 'a' && src[pos] <= 'z') || (src[pos] >= 'A' && src[pos] <= 'Z'))) {
                ++pos;
            }
            JsToken tk{ JsTokKind::Regex, std::string(src.substr(tokStart, pos - tokStart)),
                        tokStart, tokLine, hadNl, blankNl };
            outTokens.push_back(tk);
            pushSig(tk);
            hasLastClosed = false;
            continue;
        }

        // 数字字面量（含 .5 简写）
        if (isDigit(c) || (c == '.' && pos + 1 < src.size() && isDigit(src[pos + 1]))) {
            if (c == '0' && pos + 1 < src.size() &&
                (src[pos + 1] == 'x' || src[pos + 1] == 'X' || src[pos + 1] == 'b' || src[pos + 1] == 'B' ||
                 src[pos + 1] == 'o' || src[pos + 1] == 'O')) {
                pos += 2;
                while (pos < src.size() && (isHexDigit(src[pos]) || src[pos] == '_')) ++pos;
            } else {
                while (pos < src.size() && (isDigit(src[pos]) || src[pos] == '_')) ++pos;
                if (pos < src.size() && src[pos] == '.' && !(pos + 1 < src.size() && src[pos + 1] == '.')) {
                    ++pos;
                    while (pos < src.size() && (isDigit(src[pos]) || src[pos] == '_')) ++pos;
                }
                if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                    ++pos;
                    if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                    while (pos < src.size() && (isDigit(src[pos]) || src[pos] == '_')) ++pos;
                }
            }
            if (pos < src.size() && src[pos] == 'n') ++pos;
            JsToken tk{ JsTokKind::Number, std::string(src.substr(tokStart, pos - tokStart)),
                        tokStart, tokLine, hadNl, blankNl };
            outTokens.push_back(tk);
            pushSig(tk);
            hasLastClosed = false;
            continue;
        }

        // 私有字段 #ident 或标识符/关键字
        if (isIdentStart(static_cast<unsigned char>(c)) ||
            (c == '#' && pos + 1 < src.size() && isIdentStart(static_cast<unsigned char>(src[pos + 1])))) {
            if (c == '#') ++pos;
            while (pos < src.size() && isIdentContinue(static_cast<unsigned char>(src[pos]))) ++pos;
            const std::string word(src.substr(tokStart, pos - tokStart));
            const bool kw = (c != '#') && isJsKeyword(word);
            JsToken tk{ kw ? JsTokKind::Keyword : JsTokKind::Identifier, word,
                        tokStart, tokLine, hadNl, blankNl };
            outTokens.push_back(tk);
            pushSig(tk);
            hasLastClosed = false;
            continue;
        }

        // 标点与括号配对
        if (c == '(' || c == '[' || c == '{' || c == ')' || c == ']' || c == '}' ||
            c == ',' || c == ';' || c == ':') {
            ++pos;
            if (c == '(') {
                const bool ctrl = lastSigPtr && lastSigPtr->kind == JsTokKind::Keyword &&
                                  (lastSigPtr->text == "if" || lastSigPtr->text == "while" ||
                                   lastSigPtr->text == "for" || lastSigPtr->text == "with" ||
                                   lastSigPtr->text == "switch");
                brackets.push_back(BracketEntry{ BracketKind::Paren, tokStart, 0, ctrl, false });
            } else if (c == '[') {
                brackets.push_back(BracketEntry{ BracketKind::Square, tokStart, 0, false, false });
            } else if (c == '{') {
                const bool ctrlBrace = lastSigPtr &&
                                       looksLikeBlockStart(lastSigPtr, hasLastClosed && lastClosed.isControlParen);
                brackets.push_back(BracketEntry{ BracketKind::Brace, tokStart, 0, false, ctrlBrace });
            } else if (c == ')') {
                if (brackets.empty() || brackets.back().kind != BracketKind::Paren) {
                    outErr = makeErrorAt(src, tokStart, "Unmatched ')' in JS/TS");
                    return false;
                }
                lastClosed = brackets.back();
                hasLastClosed = true;
                brackets.pop_back();
            } else if (c == ']') {
                if (brackets.empty() || brackets.back().kind != BracketKind::Square) {
                    outErr = makeErrorAt(src, tokStart, "Unmatched ']' in JS/TS");
                    return false;
                }
                lastClosed = brackets.back();
                hasLastClosed = true;
                brackets.pop_back();
            } else if (c == '}') {
                if (!brackets.empty() && brackets.back().kind == BracketKind::TemplateExpr) {
                    brackets.pop_back();
                    if (!scanTemplateFragment(tokStart, true, hadNl, blankNl)) return false;
                    hasLastClosed = false;
                    continue;
                }
                if (brackets.empty() || brackets.back().kind != BracketKind::Brace) {
                    outErr = makeErrorAt(src, tokStart, "Unmatched '}' in JS/TS");
                    return false;
                }
                lastClosed = brackets.back();
                hasLastClosed = true;
                brackets.pop_back();
            } else {
                hasLastClosed = false;
            }
            JsToken tk{ JsTokKind::Punct, std::string(1, c), tokStart, tokLine, hadNl, blankNl };
            outTokens.push_back(tk);
            pushSig(tk);
            continue;
        }

        // 多字符运算符与展开/可选链
        static constexpr std::string_view kMultiOps[] = {
            ">>>=", ">>>", "===", "!==", "&&=", "||=", "??=", "**=", "...",
            "=>",  "??",  "?.",  "&&",  "||",  "**",  "++",  "--",  "<<=",
            ">>=", "<<",  ">>",  "<=",  ">=",  "==",  "!=",  "+=",  "-=",
            "*=",  "/=",  "%=",  "&=",  "|=",  "^=",
        };
        std::string opStr;
        for (std::string_view op : kMultiOps) {
            if (pos + op.size() <= src.size() && src.substr(pos, op.size()) == op) {
                opStr = std::string(op);
                pos += op.size();
                break;
            }
        }
        if (opStr.empty()) {
            // 仅当 '?' 是三元问号（非 '?.' / '??'）或 '.' 时归为标点/运算符
            if (c == '?' || c == '.') {
                ++pos;
                JsToken tk{ JsTokKind::Punct, std::string(1, c), tokStart, tokLine, hadNl, blankNl };
                outTokens.push_back(tk);
                pushSig(tk);
                hasLastClosed = false;
                continue;
            }
            if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '=' ||
                c == '<' || c == '>' || c == '!' || c == '&' || c == '|' || c == '^' || c == '~') {
                ++pos;
                opStr = std::string(1, c);
            } else if (c == '@') {
                // TS 装饰器 @Decorator
                ++pos;
                JsToken tk{ JsTokKind::Punct, "@", tokStart, tokLine, hadNl, blankNl };
                outTokens.push_back(tk);
                pushSig(tk);
                hasLastClosed = false;
                continue;
            } else {
                outErr = makeErrorAt(src, tokStart, std::string("Unexpected character in JS/TS: '") + c + "'");
                return false;
            }
        }

        // 避开把 `>=` 在泛型嵌套 `Foo<Bar<Baz>>` 中误吞或不影响，后续格式化器能按需处理
        (void)prevSigBefore;
        JsToken tk{ JsTokKind::Operator, std::move(opStr), tokStart, tokLine, hadNl, blankNl };
        outTokens.push_back(tk);
        pushSig(tk);
        hasLastClosed = false;
    }

    if (!brackets.empty()) {
        outErr = makeErrorAt(src, brackets.back().offset, "Unclosed bracket or template expression in JS/TS");
        return false;
    }

    outTokens.push_back(JsToken{ JsTokKind::Eof, "", src.size(), line, false, false });
    return true;
}

}  // namespace el::format::detail
