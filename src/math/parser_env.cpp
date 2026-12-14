// KaTeX 环境解析器：覆盖 array、matrix/pmatrix/bmatrix/Bmatrix/vmatrix/Vmatrix/smallmatrix、
// cases/rcases/dcases/drcases、aligned/align/align*/alignedat/split/gathered/gather/equation/subarray。
#include "parser.h"

namespace el::math {
namespace {

std::vector<ArrayColSpec> parseColFormat(std::string_view spec) {
    std::vector<ArrayColSpec> cols;
    for (char c : spec) {
        if (c == 'l' || c == 'c' || c == 'r') {
            ArrayColSpec cs;
            cs.type = ArrayColSpec::Type::Align;
            cs.align = c;
            cols.push_back(cs);
        } else if (c == '|' || c == ':') {
            ArrayColSpec cs;
            cs.type = ArrayColSpec::Type::Separator;
            cs.dashed = (c == ':');
            cols.push_back(cs);
        }
    }
    return cols;
}

}  // namespace

AstNode* Parser::parseEnvironment(const std::string& envName, size_t startOffset) {
    AstNode* res = parseArrayEnv(envName, startOffset);
    if (!hasError()) {
        if (expect("\\end")) {
            const std::string endName = parseStringGroup("\\end");
            if (!hasError() && endName != envName) {
                setError("Mismatched \\begin{" + envName + "} and \\end{" + endName + "}", startOffset);
            }
        }
    }
    return res;
}

AstNode* Parser::parseArrayEnv(const std::string& envName, size_t startOffset) {
    AstNode* arr = arena_.make(AstKind::Array, Mode::Math);
    arr->label = envName;

    std::string wrapLeft;
    std::string wrapRight;
    bool autoAlignRL = false;
    bool defaultLeftAlign = false;
    bool displayCells = false;
    bool smallCells = false;

    if (envName == "array" || envName == "darray") {
        (void)parseStringGroup("array-pos", true);
        arr->cols = parseColFormat(parseStringGroup("array-cols", false));
        displayCells = (envName == "darray");
    } else if (envName == "matrix") {
        // 默认全部居中
    } else if (envName == "pmatrix") {
        wrapLeft = "("; wrapRight = ")";
    } else if (envName == "bmatrix") {
        wrapLeft = "["; wrapRight = "]";
    } else if (envName == "Bmatrix") {
        wrapLeft = "\\{"; wrapRight = "\\}";
    } else if (envName == "vmatrix") {
        wrapLeft = "|"; wrapRight = "|";
    } else if (envName == "Vmatrix") {
        wrapLeft = "\\|"; wrapRight = "\\|";
    } else if (envName == "smallmatrix") {
        smallCells = true;
        arr->isSmallMatrix = true;
        arr->colSepEm = 0.2778f;
        arr->arrayStretch = 0.5f;
    } else if (envName == "cases" || envName == "dcases" || envName == "rcases" || envName == "drcases") {
        const bool isRight = (envName == "rcases" || envName == "drcases");
        wrapLeft = isRight ? "." : "\\{";
        wrapRight = isRight ? "\\}" : ".";
        defaultLeftAlign = true;
        arr->isCases = true;
        arr->arrayStretch = 1.2f;
        arr->colSepEm = 0.5f;
        displayCells = (envName == "dcases" || envName == "drcases");
    } else if (envName == "aligned" || envName == "align" || envName == "align*" ||
               envName == "split" || envName == "alignedat" || envName == "alignat" || envName == "alignat*") {
        if (envName == "alignedat" || envName == "alignat" || envName == "alignat*") {
            (void)parseStringGroup("alignat-cols", false);
        }
        autoAlignRL = true;
        displayCells = true;
        arr->addJot = true;
        arr->colSepEm = 0.f;
        arr->hskipBeforeAfter = false;
    } else if (envName == "gathered" || envName == "gather" || envName == "gather*" ||
               envName == "equation" || envName == "equation*") {
        displayCells = true;
        arr->addJot = true;
    } else if (envName == "subarray") {
        const std::string alignSpec = parseStringGroup("subarray", false);
        ArrayColSpec cs;
        cs.type = ArrayColSpec::Type::Align;
        cs.align = (!alignSpec.empty() && alignSpec[0] == 'l') ? 'l' : 'c';
        arr->cols.push_back(cs);
        smallCells = true;
        arr->arrayStretch = 0.5f;
    } else if (envName == "CD") {
        displayCells = true;
        arr->addJot = true;
    } else {
        setError("Unknown environment: " + envName, startOffset);
        return nullptr;
    }

    auto readHLines = [&]() -> std::vector<bool> {
        std::vector<bool> lines;
        while (!hasError()) {
            while (fetch().text == " ") consume();
            const Token t = fetch();
            if (t.text == "\\hline") {
                consume();
                lines.push_back(false);
            } else if (t.text == "\\hdashline") {
                consume();
                lines.push_back(true);
            } else {
                break;
            }
        }
        return lines;
    };

    arr->hLinesBeforeRow.push_back(readHLines());
    size_t maxCols = 0;

    while (!hasError()) {
        std::vector<AstNode*> row;
        bool rowHasExplicitTag = false;
        std::vector<AstNode*> rowTagNodes;

        while (!hasError()) {
            gullet_.beginGroup();
            AstNode* cell = arena_.make(AstKind::OrdGroup, Mode::Math);
            std::vector<AstNode*> cellBody = parseExpression(false, nullptr);
            gullet_.endGroup();

            // 提取行内 \tag
            for (auto it = cellBody.begin(); it != cellBody.end();) {
                if ((*it)->kind == AstKind::Tag) {
                    rowHasExplicitTag = true;
                    rowTagNodes = (*it)->tagBody;
                    it = cellBody.erase(it);
                } else {
                    ++it;
                }
            }

            // align/aligned 右侧奇数列开头补空 mord，使 &= b 的等号左侧获得标准 5mu 关系间距
            if (autoAlignRL && (row.size() % 2 == 1) && !cellBody.empty()) {
                AstNode* emptyOrd = arena_.make(AstKind::OrdGroup, Mode::Math);
                cellBody.insert(cellBody.begin(), emptyOrd);
            }

            if (displayCells || smallCells) {
                AstNode* sty = arena_.make(AstKind::Styling, Mode::Math);
                sty->style = displayCells ? Style::Display() : Style::Script();
                sty->body = std::move(cellBody);
                cell->body.push_back(sty);
            } else {
                cell->body = std::move(cellBody);
            }
            row.push_back(cell);

            const Token next = fetch();
            if (next.text == "&") {
                consume();
                continue;
            }
            break;
        }

        const Token sep = fetch();
        const bool isRowEmpty = (row.size() == 1 && row[0]->body.empty() && !rowHasExplicitTag);
        if (sep.text == "\\\\" || sep.text == "\\cr") {
            consume();
            if (sep.text == "\\\\" && fetch().text == "*") consume();
            const Measurement gap = parseSizeGroup(true);
            maxCols = std::max(maxCols, row.size());
            arr->rows.push_back(std::move(row));
            arr->rowGaps.push_back(gap);
            arr->rowHasTag.push_back(rowHasExplicitTag);
            arr->rowTags.push_back(std::move(rowTagNodes));
            arr->hLinesBeforeRow.push_back(readHLines());
            continue;
        }

        if (!isRowEmpty || arr->rows.empty()) {
            maxCols = std::max(maxCols, row.size());
            arr->rows.push_back(std::move(row));
            arr->rowGaps.push_back(Measurement{});
            arr->rowHasTag.push_back(rowHasExplicitTag);
            arr->rowTags.push_back(std::move(rowTagNodes));
            arr->hLinesBeforeRow.push_back(readHLines());
        }
        break;
    }

    // 未显式声明列规范时按环境语义自动补齐
    if (arr->cols.empty()) {
        for (size_t c = 0; c < maxCols; ++c) {
            ArrayColSpec cs;
            cs.type = ArrayColSpec::Type::Align;
            if (autoAlignRL) {
                cs.align = (c % 2 == 0) ? 'r' : 'l';
                if (c > 0 && c % 2 == 0) cs.preGap = 1.0f;  // align 多列组间距 1em
            } else if (defaultLeftAlign) {
                cs.align = 'l';
                if (c > 0) cs.preGap = 0.5f;
            } else {
                cs.align = 'c';
            }
            arr->cols.push_back(cs);
        }
    }

    if (!wrapLeft.empty() || !wrapRight.empty()) {
        AstNode* lr = arena_.make(AstKind::LeftRight, Mode::Math);
        lr->leftDelim = wrapLeft.empty() ? "." : wrapLeft;
        lr->rightDelim = wrapRight.empty() ? "." : wrapRight;
        lr->body.push_back(arr);
        return lr;
    }
    return arr;
}

namespace detail {

bool lookupBigOp(std::string_view name, std::string& symOut, bool& defaultLimits) {
    struct Row { const char* cmd; const char* sym; bool limits; };
    static constexpr Row kOps[] = {
        { "\\coprod",    "\xE2\x88\x90", true },  // U+2210
        { "\\bigvee",    "\xE2\x8B\x81", true },  // U+22C1
        { "\\bigwedge",  "\xE2\x8B\x80", true },  // U+22C0
        { "\\biguplus",  "\xE2\xA8\x84", true },  // U+2A04
        { "\\bigcap",    "\xE2\x8B\x82", true },  // U+22C2
        { "\\bigcup",    "\xE2\x8B\x83", true },  // U+22C3
        { "\\intop",     "\xE2\x88\xAB", false }, // U+222B
        { "\\int",       "\xE2\x88\xAB", false },
        { "\\prod",      "\xE2\x88\x8F", true },  // U+220F
        { "\\sum",       "\xE2\x88\x91", true },  // U+2211
        { "\\bigotimes", "\xE2\xA8\x82", true },  // U+2A02
        { "\\bigoplus",  "\xE2\xA8\x81", true },  // U+2A01
        { "\\bigodot",   "\xE2\xA8\x80", true },  // U+2A00
        { "\\ointop",    "\xE2\x88\xAE", false }, // U+222E
        { "\\oint",      "\xE2\x88\xAE", false },
        { "\\iint",      "\xE2\x88\xAC", false }, // U+222C
        { "\\iiint",     "\xE2\x88\xAD", false }, // U+222D
        { "\\oiint",     "\xE2\x88\xAF", false }, // U+222F
        { "\\oiiint",    "\xE2\x88\xB0", false }, // U+2230
        { "\\bigsqcup",  "\xE2\xA8\x86", true },  // U+2A06
        { "\\smallint",  "\xE2\x88\xAB", false },
    };
    for (const Row& r : kOps) {
        if (name == r.cmd) { symOut = r.sym; defaultLimits = r.limits; return true; }
    }
    return false;
}

bool lookupTextOp(std::string_view name, std::string& labelOut, bool& defaultLimits) {
    struct Row { const char* cmd; const char* text; bool limits; };
    static constexpr Row kOps[] = {
        { "\\arcsin", "arcsin", false }, { "\\arccos", "arccos", false }, { "\\arctan", "arctan", false },
        { "\\arctg",  "arctg",  false }, { "\\arcctg", "arcctg", false }, { "\\arg",    "arg",    false },
        { "\\ch",     "ch",     false }, { "\\cos",    "cos",    false }, { "\\cosec",  "cosec",  false },
        { "\\cosh",   "cosh",   false }, { "\\cot",    "cot",    false }, { "\\cotg",   "cotg",   false },
        { "\\coth",   "coth",   false }, { "\\csc",    "csc",    false }, { "\\ctg",    "ctg",    false },
        { "\\cth",    "cth",    false }, { "\\deg",    "deg",    false }, { "\\dim",    "dim",    false },
        { "\\exp",    "exp",    false }, { "\\hom",    "hom",    false }, { "\\ker",    "ker",    false },
        { "\\lg",     "lg",     false }, { "\\ln",     "ln",     false }, { "\\log",    "log",    false },
        { "\\sec",    "sec",    false }, { "\\sin",    "sin",    false }, { "\\sinh",   "sinh",   false },
        { "\\sh",     "sh",     false }, { "\\tan",    "tan",    false }, { "\\tanh",   "tanh",   false },
        { "\\tg",     "tg",     false }, { "\\th",     "th",     false },
        { "\\det",    "det",    true },  { "\\gcd",    "gcd",    true },  { "\\inf",    "inf",    true },
        { "\\lim",    "lim",    true },  { "\\liminf", "lim inf",true },  { "\\limsup", "lim sup",true },
        { "\\max",    "max",    true },  { "\\min",    "min",    true },  { "\\Pr",     "Pr",     true },
        { "\\sup",    "sup",    true },  { "\\injlim", "inj lim",true },  { "\\projlim","proj lim",true },
        { "\\varliminf","lim",  true },  { "\\varlimsup","lim",  true },
    };
    for (const Row& r : kOps) {
        if (name == r.cmd) { labelOut = r.text; defaultLimits = r.limits; return true; }
    }
    return false;
}

bool lookupMathFontCmd(std::string_view cmd, MathFontKind& out) {
    if (cmd == "\\mathrm" || cmd == "\\textnormal") { out = MathFontKind::MathRm; return true; }
    if (cmd == "\\mathit")     { out = MathFontKind::MathIt; return true; }
    if (cmd == "\\mathbf")     { out = MathFontKind::MathBf; return true; }
    if (cmd == "\\boldsymbol" || cmd == "\\bm") { out = MathFontKind::BoldSymbol; return true; }
    if (cmd == "\\mathbb" || cmd == "\\Bbb")    { out = MathFontKind::MathBb; return true; }
    if (cmd == "\\mathcal" || cmd == "\\cal")   { out = MathFontKind::MathCal; return true; }
    if (cmd == "\\mathfrak" || cmd == "\\frak") { out = MathFontKind::MathFrak; return true; }
    if (cmd == "\\mathscr")    { out = MathFontKind::MathScr; return true; }
    if (cmd == "\\mathsf")     { out = MathFontKind::MathSf; return true; }
    if (cmd == "\\mathtt")     { out = MathFontKind::MathTt; return true; }
    if (cmd == "\\mathnormal") { out = MathFontKind::MathNormal; return true; }
    return false;
}

bool lookupSizingCmd(std::string_view cmd, int& sizeIdx) {
    struct Row { const char* cmd; int sz; };
    static constexpr Row kRows[] = {
        { "\\tiny", 1 }, { "\\sixptsize", 2 }, { "\\scriptsize", 3 }, { "\\footnotesize", 4 },
        { "\\small", 5 }, { "\\normalsize", 6 }, { "\\large", 7 }, { "\\Large", 8 },
        { "\\LARGE", 9 }, { "\\huge", 10 }, { "\\Huge", 11 },
    };
    for (const Row& r : kRows) {
        if (cmd == r.cmd) { sizeIdx = r.sz; return true; }
    }
    return false;
}

bool lookupStylingCmd(std::string_view cmd, Style& st) {
    if (cmd == "\\displaystyle")      { st = Style::Display(); return true; }
    if (cmd == "\\textstyle")         { st = Style::Text(); return true; }
    if (cmd == "\\scriptstyle")       { st = Style::Script(); return true; }
    if (cmd == "\\scriptscriptstyle") { st = Style::ScriptScript(); return true; }
    return false;
}

bool lookupDelimSizingCmd(std::string_view cmd, int& sizeOut, AtomClass& clsOut) {
    struct Row { const char* cmd; int sz; AtomClass cls; };
    static constexpr Row kRows[] = {
        { "\\bigl", 1, AtomClass::Open },  { "\\Bigl", 2, AtomClass::Open },
        { "\\biggl", 3, AtomClass::Open }, { "\\Biggl", 4, AtomClass::Open },
        { "\\bigr", 1, AtomClass::Close }, { "\\Bigr", 2, AtomClass::Close },
        { "\\biggr", 3, AtomClass::Close },{ "\\Biggr", 4, AtomClass::Close },
        { "\\bigm", 1, AtomClass::Rel },   { "\\Bigm", 2, AtomClass::Rel },
        { "\\biggm", 3, AtomClass::Rel },  { "\\Biggm", 4, AtomClass::Rel },
        { "\\big", 1, AtomClass::Ord },    { "\\Big", 2, AtomClass::Ord },
        { "\\bigg", 3, AtomClass::Ord },   { "\\Bigg", 4, AtomClass::Ord },
    };
    for (const Row& r : kRows) {
        if (cmd == r.cmd) { sizeOut = r.sz; clsOut = r.cls; return true; }
    }
    return false;
}

bool lookupSimpleAccent(std::string_view cmd, std::string& symOut, bool& isShifty) {
    struct Row { const char* cmd; const char* sym; bool shifty; };
    static constexpr Row kRows[] = {
        { "\\acute",     "\xCB\x8A", true },       // U+02CA
        { "\\grave",     "\xCB\x8B", true },       // U+02CB
        { "\\ddot",      "\xC2\xA8", true },       // U+00A8
        { "\\tilde",     "\xCB\x9C", true },       // U+02DC
        { "\\bar",       "\xCB\x89", true },       // U+02C9
        { "\\breve",     "\xCB\x98", true },       // U+02D8
        { "\\check",     "\xCB\x87", true },       // U+02C7
        { "\\hat",       "\xCB\x86", true },       // U+02C6
        { "\\vec",       "\xE2\x83\x97", true },   // builder 改用 KaTeX 静态 SVG "vec"
        { "\\dot",       "\xCB\x99", true },       // U+02D9
        { "\\mathring",  "\xCB\x9A", true },       // U+02DA
    };
    for (const Row& r : kRows) {
        if (cmd == r.cmd) { symOut = r.sym; isShifty = r.shifty; return true; }
    }
    return false;
}

bool isStretchyAccentCmd(std::string_view cmd, bool& isUnder) {
    static constexpr const char* kOver[] = {
        "\\widehat", "\\widecheck", "\\widetilde", "\\overrightarrow", "\\overleftarrow",
        "\\overleftrightarrow", "\\Overrightarrow", "\\overleftharpoon", "\\overrightharpoon",
        "\\overlinesegment", "\\overgroup", "\\overbracket",
    };
    static constexpr const char* kUnder[] = {
        "\\utilde", "\\underrightarrow", "\\underleftarrow", "\\underleftrightarrow",
        "\\underlinesegment", "\\undergroup", "\\underbracket",
    };
    for (const char* x : kOver)  if (cmd == x) { isUnder = false; return true; }
    for (const char* x : kUnder) if (cmd == x) { isUnder = true;  return true; }
    return false;
}

bool isXArrowCmd(std::string_view cmd) {
    static constexpr const char* kArrows[] = {
        "\\xleftarrow", "\\xrightarrow", "\\xLeftarrow", "\\xRightarrow", "\\xleftrightarrow",
        "\\xLeftrightarrow", "\\xhookleftarrow", "\\xhookrightarrow", "\\xmapsto",
        "\\xrightharpoondown", "\\xrightharpoonup", "\\xleftharpoondown", "\\xleftharpoonup",
        "\\xrightleftharpoons", "\\xleftrightharpoons", "\\xlongequal", "\\xtwoheadrightarrow",
        "\\xtwoheadleftarrow", "\\xtofrom",
    };
    for (const char* x : kArrows) if (cmd == x) return true;
    return false;
}

bool lookupExplicitSpace(std::string_view cmd, Measurement& mOut) {
    struct Row { const char* cmd; float num; const char* unit; };
    static constexpr Row kSpaces[] = {
        { "\\,",       3.f,  "mu" }, { "\\thinspace",  3.f,  "mu" },
        { "\\:",       4.f,  "mu" }, { "\\>",          4.f,  "mu" }, { "\\medspace",   4.f, "mu" },
        { "\\;",       5.f,  "mu" }, { "\\thickspace", 5.f,  "mu" },
        { "\\!",      -3.f,  "mu" }, { "\\negthinspace",-3.f,"mu" },
        { "\\negmedspace", -4.f, "mu" }, { "\\negthickspace", -5.f, "mu" },
        { "\\quad",    1.f,  "em" }, { "\\qquad",      2.f,  "em" },
        { "\\enspace", 0.5f, "em" }, { "\\ ",          0.25f,"em" }, { "\\space", 0.25f, "em" },
        { "~",         0.25f,"em" }, { "\\nobreakspace",0.25f,"em" },
    };
    for (const Row& r : kSpaces) {
        if (cmd == r.cmd) {
            mOut.number = r.num;
            mOut.unit[0] = r.unit[0];
            mOut.unit[1] = r.unit[1];
            mOut.unit[2] = '\0';
            mOut.valid = true;
            return true;
        }
    }
    return false;
}

}  // namespace detail

}  // namespace el::math
