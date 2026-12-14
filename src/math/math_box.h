// 原生 TeX 布局盒（MathBox）：所有尺寸统一以根 em 为单位（1.0 = baseFontSize * 1.21 DIP），
// 彻底消除 CSS 嵌套缩放与 inline-table 技巧，支持两阶段 Measure -> Arrange -> 扁平化绘制。
#pragma once

#include "math_types.h"

#include <deque>
#include <string>
#include <vector>

namespace el::math {

enum class BoxKind : uint8_t {
    HBox = 0,
    Glyph,
    VList,
    Rule,
    Svg,
    Table,
    Frame,
    Transform,
    Kern,
};

enum class HAlign : uint8_t { Left = 0, Center, Right };

// 框线与划除/装饰标志（可组合，几何尺寸统一在 buildEnclose 阶段以根 em 预计算）
enum EncloseMask : uint16_t {
    kEncloseNone        = 0u,
    kEncloseCancel      = 1u << 0,  // \cancel（左下→右上斜线）
    kEncloseBCancel     = 1u << 1,  // \bcancel（左上→右下斜线）
    kEncloseSout        = 1u << 2,  // \sout（基线 + 0.5*xHeight 水平删除线）
    kEnclosePhase       = 1u << 3,  // \phase（相角折线 SVG）
    kEncloseAngl        = 1u << 4,  // \angl（精算顶+右直角折线）
    kEncloseCancelArrow = 1u << 5,  // \cancelto（左下→右上带箭头斜线）
    kEncloseXOut        = 1u << 6,  // \xout（ulem 连续斜线划除）
    kEncloseUuline      = 1u << 7,  // \uuline（ulem 双下划线）
    kEncloseUwave       = 1u << 8,  // \uwave（ulem 波浪下划线）
};

enum class SvgStretchMode : uint8_t {
    StretchXY = 0,   // 非等比满铺（\widehat, \widetilde, \widecheck）
    SliceAlign,      // 等比锁高 + 水平对齐 + pushClip 裁切超长尾迹（\sqrt, \overrightarrow, \overleftarrow）
    Segmented2,      // 两段 50%/50% 拼接（\overleftrightarrow 等）
    Segmented3,      // 三段 25%/50%/25% 拼接（\overbrace, \underbrace）
    FixedViewBox,    // 按 viewBox 比例等比绘制（tallDelim 等）
};

struct MathBox;

struct VListItem {
    MathBox* box = nullptr;
    float shiftDown = 0.f;    // 正值向下偏移（根 em），与 KaTeX individualShift 同号
    HAlign align = HAlign::Left;
    float marginLeft = 0.f;
    float marginRight = 0.f;
};

struct TableCol {
    bool isSeparator = false;
    bool dashed = false;
    HAlign align = HAlign::Center;
    float preGap = 0.f;
    float postGap = 0.f;
    float computedWidth = 0.f;
};

struct TableRow {
    std::vector<MathBox*> cells;
    float extraGapAfter = 0.f;
    std::vector<bool> hLinesBefore;  // true=dashed, false=solid
    MathBox* tagBox = nullptr;
    float computedHeight = 0.f;
    float computedDepth = 0.f;
};

struct MathBox {
    BoxKind kind = BoxKind::HBox;
    AtomClass atomClass = AtomClass::Ord;
    bool isTight = false;
    bool isSpace = false;         // 显式间距，不参与原子间距邻接判定
    bool allowBreakAfter = false; // 外层折行点（mbin / mrel / \newline）
    bool forceNewline = false;

    // 统一根 em 度量
    float width = 0.f;
    float height = 0.f;   // 基线以上
    float depth = 0.f;    // 基线以下
    float italic = 0.f;   // 斜体右边距修正
    float skew = 0.f;     // 重音水平偏斜

    // 颜色（hasColor=false 继承宿主 defaultColor，支持亮暗主题无重排瞬切）
    bool hasColor = false;
    Color color{ 0u };

    // Glyph 属性
    KatexFontId fontId = KatexFontId::MainRegular;
    float fontScale = 1.f;
    std::string text;
    bool fallbackBold = false;
    bool fallbackItalic = false;

    // HBox / 子节点
    std::vector<MathBox*> children;
    bool isPartialGroup = false;  // 如 \color 透传外层间距计算

    // VList 属性
    std::vector<VListItem> vItems;

    // Rule 属性
    float ruleThickness = 0.04f;
    float ruleWidth = 0.f;
    float ruleHeight = 0.f;
    bool stretchWidth = false;
    bool stretchHeight = false;
    bool ruleDashed = false;

    // Svg 属性
    SvgStretchMode svgMode = SvgStretchMode::SliceAlign;
    std::string svgPathD[3];      // 直接路径串（动态路径或查表结果）
    int svgPathCount = 0;
    float svgViewBoxW = 1000.f;
    float svgViewBoxH = 1000.f;
    float svgMinWidth = 0.f;
    int svgAlign = 0;             // 0=xMin, 1=xMid, 2=xMax

    // Table 属性
    std::vector<TableCol> tableCols;
    std::vector<TableRow> tableRows;
    std::vector<bool> tableBottomHLines;
    float tableColSep = 0.5f;
    float tableRowBaselineSkip = 1.2f;
    float tableAxisHeight = 0.25f;
    bool tableHskipBeforeAfter = true;
    bool tableLeqno = false;

    // Frame 属性（\boxed / \fbox / \colorbox / \fcolorbox / \cancel / \cancelto / \sout / \angl / \phase / ulem）
    MathBox* inner = nullptr;
    float padLeft = 0.f;           // 左内边距（根 em；\phase 需按斜线高度独立留白）
    float padRight = 0.f;          // 右内边距（根 em）
    float padTop = 0.f;            // 上内边距（根 em）
    float padBottom = 0.f;         // 下内边距（根 em）
    float borderWidth = 0.f;       // 四边框线宽（根 em，0 表示无四边框）
    float strokeOutsetX = 0.f;     // 斜线视觉外扩（根 em，不计入外层占位宽度，对齐 KaTeX cancel-lap）
    float strokeOutsetY = 0.f;     // 斜线视觉外扩（根 em，不计入外层占位高深）
    float decorThickness = 0.046f; // 装饰线宽（根 em，已按字号与 minRuleThickness 预计算）
    float strikeOffsetUp = 0.215f; // \sout 基线向上偏移（根 em = 0.5 * xHeight * m）
    bool hasBgColor = false;
    Color bgColor{ 0u };
    bool hasBorderColor = false;
    Color borderColor{ 0u };
    uint16_t encloseFlags = kEncloseNone;

    // Transform 属性（\reflectbox / \phantom / \smash / \raisebox / \llap / \rlap / \clap / \pmb）
    bool reflectX = false;
    bool invisible = false;
    bool pmbBold = false;
    float shiftY = 0.f;       // 正值向上移动（如 \raisebox）
    char lapAlign = '\0';     // 'l' / 'r' / 'c' 零宽重叠
    bool zeroWidth = false;
    bool zeroHeight = false;
    bool zeroDepth = false;
};

class BoxArena {
public:
    MathBox* make(BoxKind kind) {
        boxes_.emplace_back();
        MathBox& b = boxes_.back();
        b.kind = kind;
        return &b;
    }

private:
    std::deque<MathBox> boxes_;
};

}  // namespace el::math
