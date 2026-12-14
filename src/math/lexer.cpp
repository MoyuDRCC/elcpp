// 手写 TeX 词法扫描器实现：处理空白、控制序列、控制空格、\verb、组合重音与 % 注释。
#include "lexer.h"
#include "math_types.h"

namespace el::math {
namespace {

inline bool isSpace(char c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t'; }
inline bool isControlLetter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '@';
}
inline bool isCombiningMark(char32_t cp) { return cp >= 0x0300u && cp <= 0x036Fu; }

}  // namespace

Lexer::Lexer(std::string input) : input_(std::move(input)) {
    catcodes_['%'] = 14;  // 注释符
    catcodes_['~'] = 13;  // 活跃字符
}

Token Lexer::lex() {
    const size_t n = input_.size();
    for (;;) {
        if (pos_ >= n) return Token{ "EOF", n, n };
        const size_t start = pos_;
        const unsigned char c = static_cast<unsigned char>(input_[pos_]);

        // 1. 空白折叠为单个 " "
        if (isSpace(static_cast<char>(c))) {
            while (pos_ < n && isSpace(input_[pos_])) ++pos_;
            return Token{ " ", start, pos_ };
        }

        // 2. 注释字符（catcode 14，默认 %）跳到行尾
        if (c < 0x80u && catcode(static_cast<char>(c)) == 14) {
            while (pos_ < n && input_[pos_] != '\n') ++pos_;
            if (pos_ < n) ++pos_;
            continue;
        }

        // 3. 反斜杠控制序列 / 控制符号 / \verb
        if (c == '\\') {
            ++pos_;
            if (pos_ >= n) {
                return Token{ "\\", start, pos_ };
            }
            if (isSpace(input_[pos_])) {
                // \ + 空白（控制空格）
                const bool hadNewline = (input_[pos_] == '\n');
                ++pos_;
                if (!hadNewline) {
                    while (pos_ < n && (input_[pos_] == ' ' || input_[pos_] == '\r' || input_[pos_] == '\t')) ++pos_;
                    if (pos_ < n && input_[pos_] == '\n') ++pos_;
                }
                while (pos_ < n && (input_[pos_] == ' ' || input_[pos_] == '\r' || input_[pos_] == '\t')) ++pos_;
                return Token{ "\\ ", start, pos_ };
            }
            if (isControlLetter(input_[pos_])) {
                const size_t wordStart = pos_;
                while (pos_ < n && isControlLetter(input_[pos_])) ++pos_;
                std::string word = input_.substr(start, pos_ - start);

                // 特判 \verb*d...d 与 \verbd...d
                if (word == "\\verb" && pos_ < n) {
                    size_t p = pos_;
                    if (p < n && input_[p] == '*') ++p;
                    if (p < n) {
                        const char delim = input_[p++];
                        const size_t close = input_.find(delim, p);
                        if (close != std::string::npos) {
                            pos_ = close + 1;
                            return Token{ input_.substr(start, pos_ - start), start, pos_ };
                        }
                    }
                }

                // 控制词吸收紧跟的空白（TeX 标准规则）
                while (pos_ < n && isSpace(input_[pos_])) ++pos_;
                (void)wordStart;
                return Token{ std::move(word), start, pos_ };
            }
            // 控制符号：取一个完整 UTF-8 码位（如 \{, \}, \\, \,, \;, \', \" 等）
            decodeUtf8One(input_, pos_);
            return Token{ input_.substr(start, pos_ - start), start, pos_ };
        }

        // 4. 普通字符（单码位 + 后续组合重音符 U+0300..U+036F）
        decodeUtf8One(input_, pos_);
        while (pos_ < n) {
            size_t peek = pos_;
            const char32_t nextCp = decodeUtf8One(input_, peek);
            if (isCombiningMark(nextCp)) {
                pos_ = peek;
            } else {
                break;
            }
        }
        return Token{ input_.substr(start, pos_ - start), start, pos_ };
    }
}

bool parseMathColor(std::string_view spec, Color& out) {
    while (!spec.empty() && spec.front() == ' ') spec.remove_prefix(1);
    while (!spec.empty() && spec.back() == ' ') spec.remove_suffix(1);
    if (spec.empty()) return false;

    std::string lower;
    lower.reserve(spec.size());
    for (char c : spec) {
        lower.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
    }

    auto parseHex = [](std::string_view h, Color& dst) -> bool {
        if (h.size() == 3) {
            uint32_t rgb = 0;
            for (char c : h) {
                uint32_t v = 0;
                if (c >= '0' && c <= '9') v = static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') v = static_cast<uint32_t>(c - 'a' + 10);
                else return false;
                rgb = (rgb << 8) | (v * 17u);
            }
            dst = Color::rgb(rgb);
            return true;
        }
        if (h.size() == 6) {
            uint32_t rgb = 0;
            for (char c : h) {
                uint32_t v = 0;
                if (c >= '0' && c <= '9') v = static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') v = static_cast<uint32_t>(c - 'a' + 10);
                else return false;
                rgb = (rgb << 4) | v;
            }
            dst = Color::rgb(rgb);
            return true;
        }
        return false;
    };

    if (lower[0] == '#') {
        return parseHex(std::string_view(lower).substr(1), out);
    }
    if (lower.size() == 6 && parseHex(lower, out)) return true;

    struct Named { const char* name; uint32_t rgb; };
    static constexpr Named kNamed[] = {
        { "black", 0x000000 }, { "white", 0xFFFFFF }, { "red", 0xE03131 }, { "green", 0x2F9E44 },
        { "blue", 0x1971C2 },  { "cyan", 0x0C8599 },  { "magenta", 0xAE3EC9 }, { "yellow", 0xF08C00 },
        { "orange", 0xE8590C },{ "purple", 0x7950F2 },{ "violet", 0x7048E8 }, { "pink", 0xD6336C },
        { "brown", 0x8B4513 }, { "gray", 0x868E96 },  { "grey", 0x868E96 },   { "lightgray", 0xCED4DA },
        { "darkgray", 0x495057 }, { "teal", 0x099268 }, { "olive", 0x808000 }, { "navy", 0x000080 },
        { "maroon", 0x800000 }, { "lime", 0x66A80F }, { "gold", 0xFAB005 },   { "indigo", 0x4263EB },
        { "crimson", 0xDC143C }, { "coral", 0xFF7F50 }, { "salmon", 0xFA8072 }, { "silver", 0xC0C0C0 },
    };
    for (const Named& n : kNamed) {
        if (lower == n.name) {
            out = Color::rgb(n.rgb);
            return true;
        }
    }
    return false;
}

}  // namespace el::math
