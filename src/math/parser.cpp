// KaTeX 递归下降主解析器实现（核心表达式、原子、上下标、函数、中缀重写与符号解析）。
#include "parser.h"
#include "generated/gen_tables.h"

#include <algorithm>
#include <cstdlib>
#include <unordered_map>

namespace el::math {
namespace {

bool isBreakToken(const std::string& t, const char* breakOnToken) {
    if (t == "EOF" || t == "}" || t == "&" || t == "\\end" || t == "\\cr" || t == "\\\\" ||
        t == "\\endgroup" || t == "\\right") {
        return true;
    }
    if (breakOnToken && t == breakOnToken) return true;
    return false;
}

bool isValidUnit(std::string_view u) {
    static constexpr const char* kUnits[] = {
        "pt", "mm", "cm", "in", "bp", "pc", "dd", "cc", "nd", "nc", "sp", "px", "ex", "em", "mu",
    };
    for (const char* x : kUnits) {
        if (u == x) return true;
    }
    return false;
}

}  // namespace

using detail::isStretchyAccentCmd;
using detail::isXArrowCmd;
using detail::lookupBigOp;
using detail::lookupDelimSizingCmd;
using detail::lookupExplicitSpace;
using detail::lookupMathFontCmd;
using detail::lookupSimpleAccent;
using detail::lookupSizingCmd;
using detail::lookupStylingCmd;
using detail::lookupTextOp;

Parser::Parser(std::string input, AstArena& arena, int maxExpand, size_t maxNodes)
    : arena_(arena), gullet_(std::move(input), Mode::Math, maxExpand), maxNodes_(maxNodes) {}

void Parser::setError(std::string msg, size_t offset) {
    if (!hasError_) {
        hasError_ = true;
        errorMsg_ = std::move(msg);
        errorOffset_ = offset;
    }
}

Token Parser::fetch() {
    if (!hasNext_) {
        nextTok_ = gullet_.expandNextToken();
        hasNext_ = true;
    }
    return nextTok_;
}

void Parser::consume() { hasNext_ = false; }

bool Parser::expect(const char* text, bool doConsume) {
    const Token t = fetch();
    if (t.text != text) {
        setError(std::string("Expected '") + text + "', got '" + t.text + "'", t.start);
        return false;
    }
    if (doConsume) consume();
    return true;
}

void Parser::switchMode(Mode m) {
    mode_ = m;
    gullet_.switchMode(m);
}

std::vector<AstNode*> Parser::parse() {
    gullet_.beginGroup();
    std::vector<AstNode*> expr = parseExpression(false, nullptr);
    if (!hasError()) {
        const Token t = fetch();
        if (!t.isEof()) {
            setError("Unexpected token '" + t.text + "'", t.start);
        }
    }
    gullet_.endGroups();
    return expr;
}

std::vector<AstNode*> Parser::parseExpression(bool breakOnInfix, const char* breakOnToken) {
    std::vector<AstNode*> body;
    if (++recursionDepth_ > 160) {
        setError("Expression nesting too deep", fetch().start);
        --recursionDepth_;
        return body;
    }

    while (!hasError()) {
        if (maxNodes_ > 0 && arena_.size() >= maxNodes_) {
            setError("Formula AST exceeds maximum node limit", fetch().start);
            break;
        }
        if (mode_ == Mode::Math) {
            while (fetch().text == " ") consume();
        }
        const Token lex = fetch();
        if (isBreakToken(lex.text, breakOnToken)) break;
        if (breakOnInfix && (lex.text == "\\over" || lex.text == "\\choose" || lex.text == "\\atop" ||
                             lex.text == "\\brace" || lex.text == "\\brack" || lex.text == "\\above")) {
            break;
        }

        // 前缀样式/字号/颜色开关：作用域延续到当前分组结束
        Style st;
        if (lookupStylingCmd(lex.text, st)) {
            consume();
            AstNode* n = arena_.make(AstKind::Styling, mode_);
            n->style = st;
            n->body = parseExpression(true, breakOnToken);
            body.push_back(n);
            continue;
        }
        int szIdx = 6;
        if (lookupSizingCmd(lex.text, szIdx)) {
            consume();
            AstNode* n = arena_.make(AstKind::Sizing, mode_);
            n->sizeIndex = szIdx;
            n->body = parseExpression(true, breakOnToken);
            body.push_back(n);
            continue;
        }
        if (lex.text == "\\color") {
            consume();
            const std::string colStr = parseStringGroup("\\color");
            Color c{};
            AstNode* n = arena_.make(AstKind::Color, mode_);
            n->hasColor = parseMathColor(colStr, c);
            n->color = c;
            n->body = parseExpression(true, breakOnToken);
            body.push_back(n);
            continue;
        }
        if (lex.text == "\\rm" || lex.text == "\\bf" || lex.text == "\\it" ||
            lex.text == "\\sf" || lex.text == "\\tt") {
            consume();
            AstNode* n = arena_.make(AstKind::Font, mode_);
            if (lex.text == "\\rm") n->mathFont = MathFontKind::MathRm;
            else if (lex.text == "\\bf") n->mathFont = MathFontKind::MathBf;
            else if (lex.text == "\\it") n->mathFont = MathFontKind::MathIt;
            else if (lex.text == "\\sf") n->mathFont = MathFontKind::MathSf;
            else n->mathFont = MathFontKind::MathTt;
            AstNode* grp = arena_.make(AstKind::OrdGroup, mode_);
            grp->body = parseExpression(true, breakOnToken);
            n->base = grp;
            body.push_back(n);
            continue;
        }

        AstNode* atom = parseAtom(breakOnToken);
        if (!atom) break;
        if (atom->kind == AstKind::Tag) {
            // 将 \tag 提升到顶层
            atom->body = std::move(body);
            body.clear();
            body.push_back(atom);
            continue;
        }
        body.push_back(atom);
    }

    --recursionDepth_;
    if (mode_ == Mode::Math) {
        return handleInfixNodes(std::move(body));
    }
    return body;
}

std::vector<AstNode*> Parser::handleInfixNodes(std::vector<AstNode*> body) {
    int infixIdx = -1;
    for (int i = 0; i < static_cast<int>(body.size()); ++i) {
        if (body[static_cast<size_t>(i)]->kind == AstKind::Infix) {
            if (infixIdx >= 0) {
                setError("Only one infix operator per group", 0);
                return body;
            }
            infixIdx = i;
        }
    }
    if (infixIdx < 0) return body;

    AstNode* inf = body[static_cast<size_t>(infixIdx)];
    AstNode* numer = arena_.make(AstKind::OrdGroup, Mode::Math);
    numer->body.assign(body.begin(), body.begin() + infixIdx);
    AstNode* denom = arena_.make(AstKind::OrdGroup, Mode::Math);
    denom->body.assign(body.begin() + infixIdx + 1, body.end());

    AstNode* frac = arena_.make(AstKind::GenFrac, Mode::Math);
    frac->numer = numer;
    frac->denom = denom;
    if (inf->text == "\\over") {
        frac->hasBarLine = true;
    } else if (inf->text == "\\atop") {
        frac->hasBarLine = false;
    } else if (inf->text == "\\choose") {
        frac->hasBarLine = false;
        frac->leftDelim = "(";
        frac->rightDelim = ")";
    } else if (inf->text == "\\brace") {
        frac->hasBarLine = false;
        frac->leftDelim = "\\{";
        frac->rightDelim = "\\}";
    } else if (inf->text == "\\brack") {
        frac->hasBarLine = false;
        frac->leftDelim = "[";
        frac->rightDelim = "]";
    } else if (inf->text == "\\above") {
        frac->hasBarLine = true;
        frac->dim1 = inf->dim1;
    }
    return { frac };
}

AstNode* Parser::parseAtom(const char* breakOnToken) {
    AstNode* base = parseGroup("atom", false);
    if (hasError()) return nullptr;
    if (mode_ == Mode::Text) return base;

    AstNode* sup = nullptr;
    AstNode* sub = nullptr;
    while (!hasError()) {
        while (fetch().text == " ") consume();
        const Token lex = fetch();
        if (lex.text == "\\limits" || lex.text == "\\nolimits") {
            if (base && (base->kind == AstKind::Op || base->kind == AstKind::OperatorName)) {
                base->limits = (lex.text == "\\limits");
                base->alwaysHandleSupSub = true;
            }
            consume();
        } else if (lex.text == "^") {
            if (sup) {
                setError("Double superscript", lex.start);
                return base;
            }
            consume();
            sup = parseGroup("superscript", false);
        } else if (lex.text == "_") {
            if (sub) {
                setError("Double subscript", lex.start);
                return base;
            }
            consume();
            sub = parseGroup("subscript", false);
        } else if (lex.text == "'") {
            if (sup) {
                setError("Double superscript", lex.start);
                return base;
            }
            AstNode* primeGrp = arena_.make(AstKind::OrdGroup, Mode::Math);
            while (fetch().text == "'") {
                consume();
                AstNode* p = arena_.make(AstKind::Symbol, Mode::Math);
                p->text = "\\prime";
                p->symFont = gen::SymbolFont::Main;
                p->symGroup = gen::SymbolGroup::TextOrd;
                p->replaceCp = 0x2032u;
                primeGrp->body.push_back(p);
            }
            // 允许 f'^2 合并到同一上标
            while (fetch().text == " ") consume();
            if (fetch().text == "^") {
                consume();
                AstNode* extra = parseGroup("superscript", false);
                if (extra) primeGrp->body.push_back(extra);
            }
            sup = primeGrp;
        } else {
            (void)breakOnToken;
            break;
        }
    }

    if (sup || sub) {
        AstNode* ss = arena_.make(AstKind::SupSub, Mode::Math);
        ss->base = base;
        ss->sup = sup;
        ss->sub = sub;
        return ss;
    }
    return base;
}

AstNode* Parser::parseOptionalGroup() {
    if (mode_ == Mode::Math) {
        while (fetch().text == " ") consume();
    }
    if (fetch().text != "[") return nullptr;
    consume();
    AstNode* grp = arena_.make(AstKind::OrdGroup, mode_);
    grp->body = parseExpression(false, "]");
    expect("]");
    return grp;
}

std::string Parser::parseStringGroup(const char*, bool optional) {
    while (fetch().text == " ") consume();
    if (optional) {
        if (fetch().text != "[") return {};
        consume();
        std::string out;
        while (!hasError()) {
            Token t = fetch();
            if (t.isEof() || t.text == "]") break;
            consume();
            out += t.text;
        }
        expect("]");
        return out;
    }
    Token t = fetch();
    if (t.text == "{") {
        consume();
        std::string out;
        int depth = 1;
        while (!hasError() && depth > 0) {
            Token cur = fetch();
            if (cur.isEof()) {
                setError("Unclosed '{' in string argument", t.start);
                break;
            }
            consume();
            if (cur.text == "{") { ++depth; out += cur.text; }
            else if (cur.text == "}") {
                --depth;
                if (depth > 0) out += cur.text;
            } else {
                out += cur.text;
            }
        }
        return out;
    }
    consume();
    return t.text;
}

Measurement Parser::parseSizeGroup(bool optional) {
    Measurement m{};
    while (fetch().text == " ") consume();
    if (optional && fetch().text != "[") return m;

    std::string raw;
    if (optional) {
        raw = parseStringGroup("size", true);
    } else {
        // 支持带前导符号的花括号形式（如 +{3mu}、-{.1667em}）及无花括号 TeX 尺寸（如 -1.2mu、2mu）
        while (fetch().text == "+" || fetch().text == "-") {
            raw += fetch().text;
            consume();
            while (fetch().text == " ") consume();
        }
        if (fetch().text == "{") {
            raw += parseStringGroup("size", false);
        } else {
            // 读取无花括号数字部分（0-9 与 '.'）+ 2 字母单位（pt/em/mu/ex/px 等）
            while (!hasError()) {
                const Token t = fetch();
                if (t.text.size() == 1 && ((t.text[0] >= '0' && t.text[0] <= '9') || t.text[0] == '.')) {
                    raw += t.text;
                    consume();
                } else {
                    break;
                }
            }
            while (fetch().text == " ") consume();
            for (int k = 0; k < 2 && !hasError(); ++k) {
                const Token t = fetch();
                if (t.text.size() == 1 && ((t.text[0] >= 'a' && t.text[0] <= 'z') || (t.text[0] >= 'A' && t.text[0] <= 'Z'))) {
                    raw += t.text;
                    consume();
                } else {
                    break;
                }
            }
        }
    }
    if (raw.empty()) return m;
    // 去掉内部空白并规约多个前导 +/- 符号
    std::string s;
    for (char c : raw) if (c != ' ' && c != '\t') s.push_back(c);
    float sign = 1.f;
    size_t pos = 0;
    while (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
        if (s[pos] == '-') sign = -sign;
        ++pos;
    }
    s = s.substr(pos);
    if (s.size() < 3) return m;
    const std::string_view unit = std::string_view(s).substr(s.size() - 2);
    if (!isValidUnit(unit)) return m;
    const std::string numStr = s.substr(0, s.size() - 2);
    char* endPtr = nullptr;
    const float val = std::strtof(numStr.c_str(), &endPtr);
    if (endPtr == numStr.c_str()) return m;
    m.number = sign * val;
    m.unit[0] = unit[0];
    m.unit[1] = unit[1];
    m.unit[2] = '\0';
    m.valid = true;
    return m;
}

std::string Parser::parseDelimiterGroup() {
    while (fetch().text == " ") consume();
    Token t = fetch();
    if (t.isEof()) {
        setError("Expected delimiter, got EOF", t.start);
        return ".";
    }
    consume();
    if (t.text == "\\lbrace") return "\\{";
    if (t.text == "\\rbrace") return "\\}";
    if (t.text == "\\lbrack") return "[";
    if (t.text == "\\rbrack") return "]";
    if (t.text == "\\lvert" || t.text == "\\rvert") return "|";
    if (t.text == "\\lVert" || t.text == "\\rVert") return "\\|";
    if (t.text == "<") return "\\langle";
    if (t.text == ">") return "\\rangle";
    return t.text;
}

AstNode* Parser::parseGroup(const char* name, bool optional) {
    if (optional) return parseOptionalGroup();
    if (mode_ == Mode::Math) {
        while (fetch().text == " ") consume();
    }
    const Token lex = fetch();
    if (lex.isEof()) return nullptr;

    if (lex.text == "{") {
        consume();
        gullet_.beginGroup();
        AstNode* grp = arena_.make(AstKind::OrdGroup, mode_);
        grp->body = parseExpression(false, "}");
        expect("}");
        gullet_.endGroup();
        return grp;
    }
    if (lex.text == "\\begingroup") {
        consume();
        gullet_.beginGroup();
        AstNode* grp = arena_.make(AstKind::OrdGroup, mode_);
        grp->body = parseExpression(false, "\\endgroup");
        expect("\\endgroup");
        gullet_.endGroup();
        return grp;
    }

    // 尝试按已知命令/函数解析
    if (AstNode* fn = parseFunction(lex, nullptr)) {
        return fn;
    }
    if (hasError()) return nullptr;

    // 符号与普通字符
    consume();
    (void)name;
    return parseSymbol(lex);
}

AstNode* Parser::parseAccentOrArrow(const std::string& name, bool isUnder, bool isStretchy, bool isShifty) {
    AstNode* n = arena_.make(isUnder ? AstKind::AccentUnder : AstKind::Accent, mode_);
    n->label = name;
    n->isStretchy = isStretchy;
    n->isShifty = isShifty;
    n->base = parseGroup("accent");
    return n;
}

AstNode* Parser::parseFunction(const Token& tok, const char*) {
    const std::string& cmd = tok.text;

    // ---- 1. 忽略/空操作与文本内嵌数学模式（$...$ / \(...\)） ----
    if (mode_ == Mode::Text && (cmd == "$" || cmd == "\\(")) {
        const char* endTok = (cmd == "$") ? "$" : "\\)";
        consume();
        gullet_.beginGroup();
        switchMode(Mode::Math);
        AstNode* grp = arena_.make(AstKind::OrdGroup, Mode::Math);
        grp->body = parseExpression(false, endTok);
        expect(endTok);
        switchMode(Mode::Text);
        gullet_.endGroup();
        return grp;
    }
    if (cmd == "\\relax" || cmd == "\\nonumber" || cmd == "\\notag" || cmd == "\\allowbreak" ||
        cmd == "\\nobreak" || cmd == "\\limits" || cmd == "\\nolimits") {
        consume();
        AstNode* n = arena_.make(AstKind::OrdGroup, mode_);
        return n;
    }

    // ---- 2. 中缀运算符（\over / \choose / \atop / \brace / \brack / \above） ----
    if (cmd == "\\over" || cmd == "\\choose" || cmd == "\\atop" ||
        cmd == "\\brace" || cmd == "\\brack" || cmd == "\\above") {
        consume();
        AstNode* n = arena_.make(AstKind::Infix, mode_);
        n->text = cmd;
        if (cmd == "\\above") n->dim1 = parseSizeGroup(false);
        return n;
    }

    // ---- 3. 显式间距 ----
    Measurement sp{};
    if (lookupExplicitSpace(cmd, sp)) {
        consume();
        AstNode* n = arena_.make(AstKind::Kern, mode_);
        n->dim1 = sp;
        return n;
    }
    if (cmd == "\\kern" || cmd == "\\mkern" || cmd == "\\mskip" || cmd == "\\hspace" || cmd == "\\hskip") {
        consume();
        if (cmd == "\\hspace" && fetch().text == "*") consume();
        AstNode* n = arena_.make(AstKind::Kern, mode_);
        n->dim1 = parseSizeGroup(false);
        return n;
    }
    if (cmd == "\\html@mathml") {
        consume();
        AstNode* visual = parseGroup("html-branch");
        (void)parseGroup("mathml-branch");
        return visual ? visual : arena_.make(AstKind::OrdGroup, mode_);
    }
    if (cmd == "\\cdots" || cmd == "\\ldots" || cmd == "\\dots" || cmd == "\\dotso" || cmd == "\\dotsc") {
        consume();
        AstNode* n = arena_.make(AstKind::Symbol, mode_);
        n->text = cmd;
        n->symFont = gen::SymbolFont::Main;
        n->symGroup = gen::SymbolGroup::Inner;
        n->replaceCp = (cmd == "\\cdots") ? 0x22EFu : 0x2026u;
        return n;
    }

    // ---- 4. 分式与二项式 ----
    if (cmd == "\\frac" || cmd == "\\dfrac" || cmd == "\\tfrac" ||
        cmd == "\\binom" || cmd == "\\dbinom" || cmd == "\\tbinom" ||
        cmd == "\\cfrac" || cmd == "\\genfrac") {
        consume();
        AstNode* frac = arena_.make(AstKind::GenFrac, Mode::Math);
        Style forcedStyle = Style::Text();
        bool hasForced = false;
        if (cmd == "\\genfrac") {
            frac->leftDelim = parseStringGroup("leftDelim");
            frac->rightDelim = parseStringGroup("rightDelim");
            frac->dim1 = parseSizeGroup(false);
            frac->hasBarLine = !frac->dim1.valid || frac->dim1.number > 0.f;
            const std::string stStr = parseStringGroup("style");
            if (stStr == "0") { forcedStyle = Style::Display(); hasForced = true; }
            else if (stStr == "1") { forcedStyle = Style::Text(); hasForced = true; }
            else if (stStr == "2") { forcedStyle = Style::Script(); hasForced = true; }
            else if (stStr == "3") { forcedStyle = Style::ScriptScript(); hasForced = true; }
            frac->numer = parseGroup("numer");
            frac->denom = parseGroup("denom");
        } else {
            if (cmd == "\\cfrac") {
                (void)parseStringGroup("cfrac-align", true);
                frac->continued = true;
                forcedStyle = Style::Display();
                hasForced = true;
            }
            frac->numer = parseGroup("numer");
            frac->denom = parseGroup("denom");
            frac->hasBarLine = (cmd != "\\binom" && cmd != "\\dbinom" && cmd != "\\tbinom");
            if (!frac->hasBarLine) {
                frac->leftDelim = "(";
                frac->rightDelim = ")";
            }
            if (cmd == "\\dfrac" || cmd == "\\dbinom") { forcedStyle = Style::Display(); hasForced = true; }
            else if (cmd == "\\tfrac" || cmd == "\\tbinom") { forcedStyle = Style::Text(); hasForced = true; }
        }
        if (hasForced) {
            AstNode* wrap = arena_.make(AstKind::Styling, Mode::Math);
            wrap->style = forcedStyle;
            wrap->body.push_back(frac);
            return wrap;
        }
        return frac;
    }

    // ---- 5. 根号 ----
    if (cmd == "\\sqrt") {
        consume();
        AstNode* n = arena_.make(AstKind::Sqrt, Mode::Math);
        n->index = parseOptionalGroup();
        n->base = parseGroup("sqrt");
        return n;
    }

    // ---- 6. 大型运算符与命名运算符 ----
    std::string opStr;
    bool opLimits = false;
    if (lookupBigOp(cmd, opStr, opLimits)) {
        consume();
        AstNode* n = arena_.make(AstKind::Op, Mode::Math);
        n->isOpSymbol = true;
        n->text = cmd;
        n->label = opStr;
        n->limits = opLimits;
        return n;
    }
    if (lookupTextOp(cmd, opStr, opLimits)) {
        consume();
        AstNode* n = arena_.make(AstKind::Op, Mode::Math);
        n->isOpSymbol = false;
        n->text = cmd;
        n->label = opStr;
        n->limits = opLimits;
        return n;
    }
    if (cmd == "\\operatorname") {
        consume();
        AstNode* n = arena_.make(AstKind::OperatorName, Mode::Math);
        if (fetch().text == "*") {
            consume();
            n->limits = true;
            n->alwaysHandleSupSub = true;
        }
        AstNode* arg = parseGroup("operatorname");
        if (arg) {
            if (arg->kind == AstKind::OrdGroup) n->body = std::move(arg->body);
            else n->body.push_back(arg);
        }
        return n;
    }

    // ---- 7. 自动与固定定界符 ----
    if (cmd == "\\left") {
        consume();
        AstNode* n = arena_.make(AstKind::LeftRight, Mode::Math);
        n->leftDelim = parseDelimiterGroup();
        ++leftRightDepth_;
        n->body = parseExpression(false, "\\right");
        --leftRightDepth_;
        if (expect("\\right")) {
            n->rightDelim = parseDelimiterGroup();
        }
        return n;
    }
    if (cmd == "\\middle") {
        consume();
        if (leftRightDepth_ == 0) {
            setError("\\middle without preceding \\left", tok.start);
            return nullptr;
        }
        AstNode* n = arena_.make(AstKind::Middle, Mode::Math);
        n->leftDelim = parseDelimiterGroup();
        return n;
    }
    int dSize = 1;
    AtomClass dCls = AtomClass::Ord;
    if (lookupDelimSizingCmd(cmd, dSize, dCls)) {
        consume();
        AstNode* n = arena_.make(AstKind::DelimSizing, Mode::Math);
        n->delimSize = dSize;
        n->atomClass = dCls;
        n->leftDelim = parseDelimiterGroup();
        return n;
    }

    // ---- 8. 数学字体与文本模式 ----
    MathFontKind mfk = MathFontKind::Default;
    if (lookupMathFontCmd(cmd, mfk)) {
        consume();
        AstNode* n = arena_.make(AstKind::Font, mode_);
        n->mathFont = mfk;
        n->base = parseGroup("font");
        return n;
    }
    if (cmd == "\\text" || cmd == "\\textrm" || cmd == "\\textbf" || cmd == "\\textit" ||
        cmd == "\\textsf" || cmd == "\\texttt" || cmd == "\\mbox" || cmd == "\\hbox") {
        consume();
        const Mode prev = mode_;
        switchMode(Mode::Text);
        AstNode* inner = parseGroup("text");
        switchMode(prev);
        AstNode* n = arena_.make(AstKind::Text, Mode::Text);
        if (cmd == "\\textrm") n->textFamily = TextFamilyKind::Rm;
        else if (cmd == "\\textsf") n->textFamily = TextFamilyKind::Sf;
        else if (cmd == "\\texttt") n->textFamily = TextFamilyKind::Tt;
        else if (cmd == "\\textbf") n->textBold = true;
        else if (cmd == "\\textit") n->textItalic = true;
        if (inner) {
            if (inner->kind == AstKind::OrdGroup) n->body = std::move(inner->body);
            else n->body.push_back(inner);
        }
        return n;
    }

    // ---- 9. 颜色与框线 ----
    if (cmd == "\\textcolor") {
        consume();
        const std::string colStr = parseStringGroup("\\textcolor");
        Color c{};
        AstNode* n = arena_.make(AstKind::Color, mode_);
        n->hasColor = parseMathColor(colStr, c);
        n->color = c;
        AstNode* body = parseGroup("textcolor-body");
        if (body) n->body.push_back(body);
        return n;
    }
    if (cmd == "\\colorbox" || cmd == "\\fcolorbox" || cmd == "\\boxed" || cmd == "\\fbox" ||
        cmd == "\\cancel" || cmd == "\\bcancel" || cmd == "\\xcancel" || cmd == "\\cancelto" ||
        cmd == "\\sout" || cmd == "\\xout" || cmd == "\\uuline" || cmd == "\\uwave" ||
        cmd == "\\phase" || cmd == "\\angl") {
        consume();
        AstNode* n = arena_.make(AstKind::Enclose, mode_);
        n->label = cmd;
        if (cmd == "\\colorbox") {
            Color bg{};
            n->hasBgColor = parseMathColor(parseStringGroup("bg"), bg);
            n->bgColor = bg;
        } else if (cmd == "\\fcolorbox") {
            Color bd{}, bg{};
            n->hasBorderColor = parseMathColor(parseStringGroup("border"), bd);
            n->borderColor = bd;
            n->hasBgColor = parseMathColor(parseStringGroup("bg"), bg);
            n->bgColor = bg;
        } else if (cmd == "\\cancelto") {
            n->sup = parseGroup("cancelto-val");
        }
        // \fbox 按 LaTeX/KaTeX 语义进入文本模式（\boxed 宏会展开为 \fbox{$\displaystyle{#1}$}）
        if (cmd == "\\fbox") {
            const Mode prev = mode_;
            switchMode(Mode::Text);
            n->base = parseGroup("enclose");
            switchMode(prev);
        } else {
            n->base = parseGroup("enclose");
        }
        return n;
    }

    // ---- 10. 重音、上下划线、水平花括号、可拉伸箭头、\overset/\underset/\stackrel ----
    std::string accSym;
    bool shifty = true;
    if (lookupSimpleAccent(cmd, accSym, shifty)) {
        consume();
        return parseAccentOrArrow(cmd, false, false, shifty);
    }
    bool isUnder = false;
    if (isStretchyAccentCmd(cmd, isUnder)) {
        consume();
        return parseAccentOrArrow(cmd, isUnder, true, false);
    }
    if (cmd == "\\overline" || cmd == "\\underline") {
        consume();
        AstNode* n = arena_.make(cmd == "\\overline" ? AstKind::Overline : AstKind::Underline, Mode::Math);
        n->base = parseGroup("line");
        return n;
    }
    if (cmd == "\\overbrace" || cmd == "\\underbrace") {
        consume();
        AstNode* n = arena_.make(AstKind::HorizBrace, Mode::Math);
        n->label = cmd;
        n->isOver = (cmd == "\\overbrace");
        n->base = parseGroup("brace");
        return n;
    }
    if (isXArrowCmd(cmd)) {
        consume();
        AstNode* n = arena_.make(AstKind::XArrow, Mode::Math);
        n->label = cmd;
        n->sub = parseOptionalGroup();
        n->sup = parseGroup("xarrow");
        return n;
    }
    if (cmd == "\\overset" || cmd == "\\underset" || cmd == "\\stackrel") {
        consume();
        AstNode* modifier = parseGroup("over-under");
        AstNode* base = parseGroup("base");
        AstNode* op = arena_.make(AstKind::Op, Mode::Math);
        op->isOpSymbol = false;
        op->limits = true;
        op->alwaysHandleSupSub = true;
        op->base = base;
        op->label = "__wrap__";
        AstNode* ss = arena_.make(AstKind::SupSub, Mode::Math);
        ss->base = op;
        if (cmd == "\\underset") ss->sub = modifier;
        else ss->sup = modifier;
        if (cmd == "\\stackrel") {
            AstNode* rel = arena_.make(AstKind::MathClass, Mode::Math);
            rel->atomClass = AtomClass::Rel;
            rel->body.push_back(ss);
            return rel;
        }
        return ss;
    }

    // ---- 11. 环境 \begin{...} ----
    if (cmd == "\\begin") {
        consume();
        const std::string envName = parseStringGroup("\\begin");
        return parseEnvironment(envName, tok.start);
    }

    // ---- 12. 杂项盒与原子类 ----
    if (cmd == "\\mathord" || cmd == "\\mathop" || cmd == "\\mathbin" || cmd == "\\mathrel" ||
        cmd == "\\mathopen" || cmd == "\\mathclose" || cmd == "\\mathpunct" || cmd == "\\mathinner") {
        consume();
        AstNode* n = arena_.make(AstKind::MathClass, Mode::Math);
        if (cmd == "\\mathord") n->atomClass = AtomClass::Ord;
        else if (cmd == "\\mathop") n->atomClass = AtomClass::Op;
        else if (cmd == "\\mathbin") n->atomClass = AtomClass::Bin;
        else if (cmd == "\\mathrel") n->atomClass = AtomClass::Rel;
        else if (cmd == "\\mathopen") n->atomClass = AtomClass::Open;
        else if (cmd == "\\mathclose") n->atomClass = AtomClass::Close;
        else if (cmd == "\\mathpunct") n->atomClass = AtomClass::Punct;
        else n->atomClass = AtomClass::Inner;
        AstNode* inner = parseGroup("mclass");
        if (inner) n->body.push_back(inner);
        return n;
    }
    if (cmd == "\\phantom" || cmd == "\\hphantom" || cmd == "\\vphantom") {
        consume();
        AstNode* n = arena_.make(AstKind::Phantom, mode_);
        n->phantomH = (cmd != "\\vphantom");
        n->phantomV = (cmd != "\\hphantom");
        AstNode* inner = parseGroup("phantom");
        if (inner) n->body.push_back(inner);
        return n;
    }
    if (cmd == "\\smash") {
        consume();
        AstNode* n = arena_.make(AstKind::Smash, mode_);
        const std::string opt = parseStringGroup("smash", true);
        n->smashHeight = opt.empty() || opt.find('t') != std::string::npos;
        n->smashDepth = opt.empty() || opt.find('b') != std::string::npos;
        n->base = parseGroup("smash");
        return n;
    }
    if (cmd == "\\llap" || cmd == "\\rlap" || cmd == "\\clap" ||
        cmd == "\\mathllap" || cmd == "\\mathrlap" || cmd == "\\mathclap") {
        consume();
        AstNode* n = arena_.make(AstKind::Lap, mode_);
        if (cmd.find("llap") != std::string::npos) n->lapAlign = 'l';
        else if (cmd.find("rlap") != std::string::npos) n->lapAlign = 'r';
        else n->lapAlign = 'c';
        n->base = parseGroup("lap");
        return n;
    }
    if (cmd == "\\raisebox") {
        consume();
        AstNode* n = arena_.make(AstKind::RaiseBox, mode_);
        n->dim1 = parseSizeGroup(false);
        const Mode prev = mode_;
        switchMode(Mode::Text);
        n->base = parseGroup("raisebox");
        switchMode(prev);
        return n;
    }
    if (cmd == "\\reflectbox") {
        consume();
        AstNode* n = arena_.make(AstKind::ReflectBox, mode_);
        n->base = parseGroup("reflectbox");
        return n;
    }
    if (cmd == "\\vcenter") {
        consume();
        AstNode* n = arena_.make(AstKind::VCenter, Mode::Math);
        n->base = parseGroup("vcenter");
        return n;
    }
    if (cmd == "\\rule") {
        consume();
        AstNode* n = arena_.make(AstKind::Rule, mode_);
        n->dim1 = parseSizeGroup(true);   // shift
        n->dim2 = parseSizeGroup(false);  // width
        n->dim3 = parseSizeGroup(false);  // height
        return n;
    }
    if (cmd == "\\pmb") {
        consume();
        AstNode* n = arena_.make(AstKind::Pmb, mode_);
        AstNode* inner = parseGroup("pmb");
        if (inner) n->body.push_back(inner);
        return n;
    }
    if (cmd == "\\mathchoice") {
        consume();
        AstNode* n = arena_.make(AstKind::MathChoice, Mode::Math);
        if (AstNode* a = parseGroup("d")) n->choiceDisplay.push_back(a);
        if (AstNode* a = parseGroup("t")) n->choiceText.push_back(a);
        if (AstNode* a = parseGroup("s")) n->choiceScript.push_back(a);
        if (AstNode* a = parseGroup("ss")) n->choiceScriptScript.push_back(a);
        return n;
    }
    if (cmd == "\\tag" || cmd == "\\tag@literal") {
        consume();
        AstNode* n = arena_.make(AstKind::Tag, mode_);
        if (cmd == "\\tag@literal") {
            n->star = true;
        } else {
            n->star = (fetch().text == "*");
            if (n->star) consume();
        }
        AstNode* tb = parseGroup("tag");
        if (tb) n->tagBody.push_back(tb);
        return n;
    }
    if (cmd == "\\newline") {
        consume();
        AstNode* n = arena_.make(AstKind::Cr, mode_);
        n->newLine = true;
        return n;
    }
    if (cmd.rfind("\\verb", 0) == 0 && cmd.size() >= 7) {
        consume();
        AstNode* n = arena_.make(AstKind::Verb, Mode::Text);
        n->star = (cmd[5] == '*');
        const size_t bodyStart = n->star ? 7u : 6u;
        n->text = (cmd.size() > bodyStart + 1) ? cmd.substr(bodyStart, cmd.size() - bodyStart - 1) : std::string();
        return n;
    }

    return nullptr;
}

AstNode* Parser::parseSymbol(const Token& tok) {
    const std::string& text = tok.text;

    // 查 KaTeX 静态符号表
    const gen::SymbolEntry* sym = (mode_ == Mode::Math) ? gen::lookupMathSymbol(text) : gen::lookupTextSymbol(text);
    if (sym) {
        AstNode* n = arena_.make(AstKind::Symbol, mode_);
        n->text = text;
        n->symFont = sym->font;
        n->symGroup = sym->group;
        n->replaceCp = sym->replace;
        return n;
    }

    // 文本模式或回退脚本（中文/日文/韩文/西里尔/标点）直接作为 TextOrd 保留，绘制期走主题 UI 字体
    size_t p = 0;
    const char32_t cp = decodeUtf8One(text, p);
    if (mode_ == Mode::Text || isFallbackScriptCodepoint(cp) || (!text.empty() && text[0] != '\\')) {
        AstNode* n = arena_.make(AstKind::Symbol, mode_);
        n->text = text;
        n->symFont = gen::SymbolFont::Main;
        n->symGroup = gen::SymbolGroup::TextOrd;
        n->replaceCp = cp;
        return n;
    }

    // 未知控制序列：报错（由上层按 throwOnError 决定是否高亮渲染源码）
    setError("Undefined control sequence: " + text, tok.start);
    return nullptr;
}

}  // namespace el::math
