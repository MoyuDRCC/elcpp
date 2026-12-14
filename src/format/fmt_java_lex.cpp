// Java 词法分析器：支持 Javadoc、文本块 """..."""、字符/字符串字面量、数值后缀与括号平衡校验。
#include "fmt_java_internal.h"

#include <unordered_set>

namespace el::format::detail {

namespace {

bool isJavaIdentStart(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80u;
}

bool isJavaIdentContinue(unsigned char c) {
    return isJavaIdentStart(c) || (c >= '0' && c <= '9');
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool isHexDigit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

}  // namespace

bool isJavaKeyword(std::string_view word) {
    static const std::unordered_set<std::string_view> kWords = {
        "abstract",   "assert",   "boolean",   "break",      "byte",       "case",
        "catch",      "char",     "class",     "const",      "continue",   "default",
        "do",         "double",   "else",      "enum",       "exports",    "extends",
        "false",      "final",    "finally",   "float",      "for",        "goto",
        "if",         "implements", "import",  "instanceof", "int",        "interface",
        "long",       "module",   "native",    "new",        "non-sealed", "null",
        "open",       "opens",    "package",   "permits",    "private",    "protected",
        "provides",   "public",   "record",    "requires",   "return",     "sealed",
        "short",      "static",   "strictfp",  "super",      "switch",     "synchronized",
        "this",       "throw",    "throws",    "to",         "transient",  "transitive",
        "true",       "try",      "uses",      "var",        "void",       "volatile",
        "when",       "while",    "with",      "yield",
    };
    return kWords.count(word) > 0;
}

bool lexJavaTokens(std::string_view src, std::vector<JavaToken>& outTokens, FormatResult& outErr) {
    outTokens.clear();
    size_t pos = 0;
    int line = 1;
    struct Bracket {
        char ch;
        size_t offset;
    };
    std::vector<Bracket> brackets;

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
            outTokens.push_back(JavaToken{ JavaTokKind::LineComment,
                                           std::string(src.substr(tokStart, pos - tokStart)),
                                           tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // Javadoc /** ... */ 与块注释 /* ... */
        if (c == '/' && pos + 1 < src.size() && src[pos + 1] == '*') {
            const bool isDoc = (pos + 2 < src.size() && src[pos + 2] == '*' &&
                                !(pos + 3 < src.size() && src[pos + 3] == '/'));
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
                outErr = makeErrorAt(src, tokStart, "Unterminated block comment '/*' in Java");
                return false;
            }
            outTokens.push_back(JavaToken{ isDoc ? JavaTokKind::Javadoc : JavaTokKind::BlockComment,
                                           std::string(src.substr(tokStart, pos - tokStart)),
                                           tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // Java 15+ 文本块 """ ... """
        if (c == '"' && pos + 2 < src.size() && src[pos + 1] == '"' && src[pos + 2] == '"') {
            pos += 3;
            bool closed = false;
            while (pos < src.size()) {
                if (src[pos] == '\\') {
                    if (pos + 1 >= src.size()) break;
                    if (src[pos + 1] == '\n') ++line;
                    pos += 2;
                    continue;
                }
                if (src[pos] == '"' && pos + 2 < src.size() && src[pos + 1] == '"' && src[pos + 2] == '"') {
                    pos += 3;
                    closed = true;
                    break;
                }
                if (src[pos] == '\n') ++line;
                ++pos;
            }
            if (!closed) {
                outErr = makeErrorAt(src, tokStart, "Unterminated Java text block '\"\"\"'");
                return false;
            }
            outTokens.push_back(JavaToken{ JavaTokKind::TextBlock,
                                           std::string(src.substr(tokStart, pos - tokStart)),
                                           tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // 普通字符串 "..." 与字符字面量 '...'
        if (c == '"' || c == '\'') {
            const char q = c;
            ++pos;
            bool closed = false;
            while (pos < src.size()) {
                const char sc = src[pos];
                if (sc == '\n') break;
                if (sc == '\\') {
                    if (pos + 1 >= src.size() || src[pos + 1] == '\n') break;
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
                outErr = makeErrorAt(src, tokStart,
                                     q == '"' ? "Unterminated string literal in Java"
                                              : "Unterminated character literal in Java");
                return false;
            }
            outTokens.push_back(JavaToken{ q == '"' ? JavaTokKind::String : JavaTokKind::Char,
                                           std::string(src.substr(tokStart, pos - tokStart)),
                                           tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // 数字字面量
        if (isDigit(c) || (c == '.' && pos + 1 < src.size() && isDigit(src[pos + 1]))) {
            if (c == '0' && pos + 1 < src.size() &&
                (src[pos + 1] == 'x' || src[pos + 1] == 'X' || src[pos + 1] == 'b' || src[pos + 1] == 'B')) {
                pos += 2;
                while (pos < src.size() && (isHexDigit(src[pos]) || src[pos] == '_')) ++pos;
                if (pos < src.size() && (src[pos] == 'p' || src[pos] == 'P')) {
                    ++pos;
                    if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                    while (pos < src.size() && (isDigit(src[pos]) || src[pos] == '_')) ++pos;
                }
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
            if (pos < src.size() &&
                (src[pos] == 'L' || src[pos] == 'l' || src[pos] == 'f' || src[pos] == 'F' ||
                 src[pos] == 'd' || src[pos] == 'D')) {
                ++pos;
            }
            outTokens.push_back(JavaToken{ JavaTokKind::Number,
                                           std::string(src.substr(tokStart, pos - tokStart)),
                                           tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // 标识符与关键字
        if (isJavaIdentStart(static_cast<unsigned char>(c))) {
            while (pos < src.size() && isJavaIdentContinue(static_cast<unsigned char>(src[pos]))) ++pos;
            const std::string word(src.substr(tokStart, pos - tokStart));
            const bool kw = isJavaKeyword(word);
            outTokens.push_back(JavaToken{ kw ? JavaTokKind::Keyword : JavaTokKind::Identifier, word,
                                           tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // 标点与括号配对
        if (c == '(' || c == '[' || c == '{' || c == ')' || c == ']' || c == '}' ||
            c == ',' || c == ';' || c == ':' || c == '@' || c == '?') {
            if (c == ':' && pos + 1 < src.size() && src[pos + 1] == ':') {
                pos += 2;
                outTokens.push_back(JavaToken{ JavaTokKind::Operator, "::", tokStart, tokLine, hadNl, blankNl });
                continue;
            }
            ++pos;
            if (c == '(' || c == '[' || c == '{') {
                brackets.push_back(Bracket{ c, tokStart });
            } else if (c == ')' || c == ']' || c == '}') {
                const char expected = (c == ')') ? '(' : (c == ']' ? '[' : '{');
                if (brackets.empty() || brackets.back().ch != expected) {
                    outErr = makeErrorAt(src, tokStart, std::string("Unmatched '") + c + "' in Java");
                    return false;
                }
                brackets.pop_back();
            }
            outTokens.push_back(JavaToken{ JavaTokKind::Punct, std::string(1, c),
                                           tokStart, tokLine, hadNl, blankNl });
            continue;
        }

        // 多字符运算符与可变参数 `...`
        static constexpr std::string_view kMultiOps[] = {
            ">>>=", ">>>", "...", "->=", "->", "<<=", ">>=", "<<", ">>",
            "<=",   ">=",  "==",  "!=",  "&&",  "||",  "++",  "--", "+=",
            "-=",   "*=",  "/=",  "%=",  "&=",  "|=",  "^=",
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
            if (c == '.') {
                ++pos;
                outTokens.push_back(JavaToken{ JavaTokKind::Punct, ".", tokStart, tokLine, hadNl, blankNl });
                continue;
            }
            if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '=' ||
                c == '<' || c == '>' || c == '!' || c == '&' || c == '|' || c == '^' || c == '~') {
                ++pos;
                opStr = std::string(1, c);
            } else {
                outErr = makeErrorAt(src, tokStart, std::string("Unexpected character in Java: '") + c + "'");
                return false;
            }
        }
        outTokens.push_back(JavaToken{ JavaTokKind::Operator, std::move(opStr),
                                       tokStart, tokLine, hadNl, blankNl });
    }

    if (!brackets.empty()) {
        outErr = makeErrorAt(src, brackets.back().offset, "Unclosed bracket in Java");
        return false;
    }

    outTokens.push_back(JavaToken{ JavaTokKind::Eof, "", src.size(), line, false, false });
    return true;
}

}  // namespace el::format::detail
