// 无 RTTI 线性池分配的 KaTeX AST 定义（解析结束后整块释放，零内存碎片）。
#pragma once

#include "math_types.h"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace el::math {

enum class AstKind : uint8_t {
    OrdGroup = 0,
    Symbol,       // mathord / textord / atom / spacing / accent-token / op-token
    SupSub,
    GenFrac,
    Sqrt,
    Op,
    OperatorName,
    DelimSizing,
    LeftRight,
    Middle,
    Accent,
    AccentUnder,
    Overline,
    Underline,
    HorizBrace,
    XArrow,
    Array,
    Color,
    Font,
    Text,
    Sizing,
    Styling,
    MathClass,
    Kern,
    Rule,
    Enclose,
    Lap,
    Smash,
    Phantom,
    RaiseBox,
    ReflectBox,
    VCenter,
    Cr,
    Tag,
    Pmb,
    Verb,
    Infix,
    MathChoice,
};

struct ArrayColSpec {
    enum class Type : uint8_t { Align, Separator };
    Type type = Type::Align;
    char align = 'c';      // 'l' / 'c' / 'r'
    bool dashed = false;   // Separator 时：true=':' 虚线，false='|' 实线
    float preGap = 0.f;
    float postGap = 0.f;
};

struct AstNode {
    AstKind kind = AstKind::OrdGroup;
    Mode mode = Mode::Math;

    // 通用文本与符号属性
    std::string text;
    std::string label;
    gen::SymbolFont symFont = gen::SymbolFont::Main;
    gen::SymbolGroup symGroup = gen::SymbolGroup::MathOrd;
    char32_t replaceCp = 0;

    // 常用子树指针
    AstNode* base = nullptr;
    AstNode* sup = nullptr;
    AstNode* sub = nullptr;
    AstNode* numer = nullptr;
    AstNode* denom = nullptr;
    AstNode* index = nullptr;
    std::vector<AstNode*> body;
    std::vector<AstNode*> tagBody;

    // 样式 / 字体 / 颜色 / 尺寸
    Style style = Style::Text();
    int sizeIndex = 6;
    MathFontKind mathFont = MathFontKind::Default;
    TextFamilyKind textFamily = TextFamilyKind::Default;
    bool textBold = false;
    bool textItalic = false;
    bool hasColor = false;
    Color color{ 0u };
    bool hasBgColor = false;
    Color bgColor{ 0u };
    bool hasBorderColor = false;
    Color borderColor{ 0u };
    AtomClass atomClass = AtomClass::Ord;

    // 定界符 / 分式 / 运算符 / 特殊修饰标志
    std::string leftDelim;
    std::string rightDelim;
    int delimSize = 1;       // 1..4
    bool hasBarLine = true;
    bool continued = false;  // \cfrac
    bool limits = false;
    bool alwaysHandleSupSub = false;
    bool isOpSymbol = false;
    bool isStretchy = false;
    bool isShifty = false;
    bool isOver = true;
    bool smashHeight = false;
    bool smashDepth = false;
    bool phantomH = true;
    bool phantomV = true;
    bool newLine = false;
    bool star = false;
    char lapAlign = 'l';     // 'l' / 'r' / 'c'

    // 尺寸量度
    Measurement dim1{};
    Measurement dim2{};
    Measurement dim3{};

    // Array / 矩阵环境数据
    std::vector<ArrayColSpec> cols;
    std::vector<std::vector<AstNode*>> rows;
    std::vector<Measurement> rowGaps;
    std::vector<std::vector<bool>> hLinesBeforeRow;  // true=dashed, false=solid
    std::vector<bool> rowHasTag;
    std::vector<std::vector<AstNode*>> rowTags;
    float arrayStretch = 1.f;
    float colSepEm = 0.5f;
    bool hskipBeforeAfter = true;
    bool addJot = false;
    bool leqno = false;
    bool isCases = false;
    bool isSmallMatrix = false;

    // MathChoice 四分支
    std::vector<AstNode*> choiceDisplay;
    std::vector<AstNode*> choiceText;
    std::vector<AstNode*> choiceScript;
    std::vector<AstNode*> choiceScriptScript;
};

// 稳定地址线性池（std::deque 扩容不移动已有元素）
class AstArena {
public:
    AstNode* make(AstKind kind, Mode mode) {
        nodes_.emplace_back();
        AstNode& n = nodes_.back();
        n.kind = kind;
        n.mode = mode;
        return &n;
    }

    size_t size() const { return nodes_.size(); }

private:
    std::deque<AstNode> nodes_;
};

}  // namespace el::math
