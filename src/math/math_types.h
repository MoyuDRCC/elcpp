// el_math 内部核心类型：TeX 8 态样式、Options、字体映射、单位换算、Unicode 辅助与度量查询。
#pragma once

#include "el/base.h"
#include "el/gfx/text_shaper.h"
#include "generated/gen_tables.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace el::math {

enum class Mode : uint8_t { Math = 0, Text = 1 };

// TeX 原子类别（决定二元运算符降级与原子间隐式间距）
enum class AtomClass : uint8_t {
    None = 0,
    Ord,    // mord
    Op,     // mop
    Bin,    // mbin
    Rel,    // mrel
    Open,   // mopen
    Close,  // mclose
    Punct,  // mpunct
    Inner,  // minner
};

// 全部 20 套 KaTeX 专用字体 + 回退 UI 字体枚举（绘制期静态映射，避免悬垂指针）
enum class KatexFontId : uint8_t {
    MainRegular = 0,
    MainBold,
    MainItalic,
    MainBoldItalic,
    MathItalic,
    MathBoldItalic,
    AmsRegular,
    CaligraphicRegular,
    CaligraphicBold,
    FrakturRegular,
    FrakturBold,
    SansSerifRegular,
    SansSerifBold,
    SansSerifItalic,
    ScriptRegular,
    TypewriterRegular,
    Size1Regular,
    Size2Regular,
    Size3Regular,
    Size4Regular,
    FallbackUi,
    Count_
};

struct KatexFontMeta {
    const wchar_t* family;
    int weight;
    bool italic;
    gen::MetricFontId metricFont;
};

inline constexpr KatexFontMeta kKatexFontMeta[] = {
    { L"KaTeX_Main",        400, false, gen::MetricFontId::MainRegular },
    { L"KaTeX_Main",        700, false, gen::MetricFontId::MainBold },
    { L"KaTeX_Main",        400, true,  gen::MetricFontId::MainItalic },
    { L"KaTeX_Main",        700, true,  gen::MetricFontId::MainBoldItalic },
    { L"KaTeX_Math",        400, true,  gen::MetricFontId::MathItalic },
    { L"KaTeX_Math",        700, true,  gen::MetricFontId::MathBoldItalic },
    { L"KaTeX_AMS",         400, false, gen::MetricFontId::AmsRegular },
    { L"KaTeX_Caligraphic", 400, false, gen::MetricFontId::CaligraphicRegular },
    { L"KaTeX_Caligraphic", 700, false, gen::MetricFontId::CaligraphicRegular },
    { L"KaTeX_Fraktur",     400, false, gen::MetricFontId::FrakturRegular },
    { L"KaTeX_Fraktur",     700, false, gen::MetricFontId::FrakturRegular },
    { L"KaTeX_SansSerif",   400, false, gen::MetricFontId::SansSerifRegular },
    { L"KaTeX_SansSerif",   700, false, gen::MetricFontId::SansSerifBold },
    { L"KaTeX_SansSerif",   400, true,  gen::MetricFontId::SansSerifItalic },
    { L"KaTeX_Script",      400, false, gen::MetricFontId::ScriptRegular },
    { L"KaTeX_Typewriter",  400, false, gen::MetricFontId::TypewriterRegular },
    { L"KaTeX_Size1",       400, false, gen::MetricFontId::Size1Regular },
    { L"KaTeX_Size2",       400, false, gen::MetricFontId::Size2Regular },
    { L"KaTeX_Size3",       400, false, gen::MetricFontId::Size3Regular },
    { L"KaTeX_Size4",       400, false, gen::MetricFontId::Size4Regular },
    { L"Microsoft YaHei UI",400, false, gen::MetricFontId::MainRegular },
};

inline FontSpec resolveFontSpec(KatexFontId id, float sizeDip, bool fallbackBold, bool fallbackItalic,
                                const FontSpec& uiFallback) {
    if (id == KatexFontId::FallbackUi) {
        FontSpec f = uiFallback;
        f.size = sizeDip;
        f.lineHeight = 0.f;
        if (fallbackBold) f.weight = 700;
        if (fallbackItalic) f.italic = true;
        return f;
    }
    const KatexFontMeta& m = kKatexFontMeta[static_cast<size_t>(id)];
    FontSpec f;
    f.family = m.family;
    f.size = sizeDip;
    f.weight = m.weight;
    f.italic = m.italic;
    return f;
}

// TeX 8 种数学样式（Display/Text/Script/ScriptScript × cramped）
struct Style {
    uint8_t id = 2;       // 0=D, 1=Dc, 2=T, 3=Tc, 4=S, 5=Sc, 6=SS, 7=SSc
    uint8_t size = 1;     // 0=Display, 1=Text, 2=Script, 3=ScriptScript
    bool cramped = false;

    static constexpr Style Display()       { return { 0, 0, false }; }
    static constexpr Style DisplayCramp()  { return { 1, 0, true }; }
    static constexpr Style Text()          { return { 2, 1, false }; }
    static constexpr Style TextCramp()     { return { 3, 1, true }; }
    static constexpr Style Script()        { return { 4, 2, false }; }
    static constexpr Style ScriptCramp()   { return { 5, 2, true }; }
    static constexpr Style ScriptScript()  { return { 6, 3, false }; }
    static constexpr Style ScriptScriptC() { return { 7, 3, true }; }

    static constexpr Style fromId(uint8_t sid) {
        constexpr Style kAll[8] = {
            Display(), DisplayCramp(), Text(), TextCramp(),
            Script(), ScriptCramp(), ScriptScript(), ScriptScriptC(),
        };
        return kAll[sid & 7u];
    }

    constexpr Style sup() const {
        constexpr uint8_t kMap[8] = { 4, 5, 4, 5, 6, 7, 6, 7 };
        return fromId(kMap[id]);
    }
    constexpr Style sub() const {
        constexpr uint8_t kMap[8] = { 5, 5, 5, 5, 7, 7, 7, 7 };
        return fromId(kMap[id]);
    }
    constexpr Style fracNum() const {
        constexpr uint8_t kMap[8] = { 2, 3, 4, 5, 6, 7, 6, 7 };
        return fromId(kMap[id]);
    }
    constexpr Style fracDen() const {
        constexpr uint8_t kMap[8] = { 3, 3, 5, 5, 7, 7, 7, 7 };
        return fromId(kMap[id]);
    }
    constexpr Style cramp() const {
        constexpr uint8_t kMap[8] = { 1, 1, 3, 3, 5, 5, 7, 7 };
        return fromId(kMap[id]);
    }
    constexpr Style text() const {
        constexpr uint8_t kMap[8] = { 0, 1, 2, 3, 2, 3, 2, 3 };
        return fromId(kMap[id]);
    }
    constexpr bool isTight() const { return size >= 2; }
    constexpr bool operator==(const Style& o) const { return id == o.id; }
};

// TeX 全局字体参数（取自 cmsy10/7/5 与 cmex10，严格对齐 KaTeX fontMetrics.ts）
struct GlobalFontMetrics {
    float slant, space, stretch, shrink, xHeight, quad, extraSpace;
    float num1, num2, num3, denom1, denom2;
    float sup1, sup2, sup3, sub1, sub2, supDrop, subDrop;
    float delim1, delim2, axisHeight;
    float defaultRuleThickness;
    float bigOpSpacing1, bigOpSpacing2, bigOpSpacing3, bigOpSpacing4, bigOpSpacing5;
    float sqrtRuleThickness;
    float ptPerEm, doubleRuleSep, arrayRuleWidth, fboxsep, fboxrule;
    float cssEmPerMu;
};

inline const GlobalFontMetrics& getGlobalMetrics(int sizeIndex1To11) {
    static constexpr GlobalFontMetrics kMetrics[3] = {
        // size >= 5 (text/display)
        { 0.250f, 0.f, 0.f, 0.f, 0.431f, 1.000f, 0.f,
          0.677f, 0.394f, 0.444f, 0.686f, 0.345f,
          0.413f, 0.363f, 0.289f, 0.150f, 0.247f, 0.386f, 0.050f,
          2.390f, 1.010f, 0.250f, 0.040f,
          0.111f, 0.166f, 0.200f, 0.600f, 0.100f,
          0.040f, 10.0f, 0.2f, 0.04f, 0.3f, 0.04f, 1.000f / 18.f },
        // size 3..4 (script)
        { 0.250f, 0.f, 0.f, 0.f, 0.431f, 1.171f, 0.f,
          0.732f, 0.384f, 0.471f, 0.752f, 0.344f,
          0.503f, 0.431f, 0.286f, 0.143f, 0.286f, 0.353f, 0.071f,
          1.700f, 1.157f, 0.250f, 0.049f,
          0.111f, 0.166f, 0.200f, 0.611f, 0.143f,
          0.040f, 10.0f, 0.2f, 0.04f, 0.3f, 0.04f, 1.171f / 18.f },
        // size 1..2 (scriptscript)
        { 0.250f, 0.f, 0.f, 0.f, 0.431f, 1.472f, 0.f,
          0.925f, 0.387f, 0.504f, 1.025f, 0.532f,
          0.504f, 0.404f, 0.294f, 0.200f, 0.400f, 0.494f, 0.100f,
          1.980f, 1.420f, 0.250f, 0.049f,
          0.111f, 0.166f, 0.200f, 0.611f, 0.143f,
          0.040f, 10.0f, 0.2f, 0.04f, 0.3f, 0.04f, 1.472f / 18.f },
    };
    if (sizeIndex1To11 >= 5) return kMetrics[0];
    if (sizeIndex1To11 >= 3) return kMetrics[1];
    return kMetrics[2];
}

enum class MathFontKind : uint8_t {
    Default = 0,
    MathNormal,
    MathRm,
    MathIt,
    MathBf,
    BoldSymbol,
    MathBb,
    MathCal,
    MathFrak,
    MathBoldFrak,
    MathScr,
    MathSf,
    MathBoldSf,
    MathItSf,
    MathTt,
    AmsRm,
};

enum class TextFamilyKind : uint8_t { Default = 0, Rm, Sf, Tt };

struct Options {
    static constexpr int kBaseSize = 6;
    static constexpr float kSizeMultipliers[11] = {
        0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.2f, 1.44f, 1.728f, 2.074f, 2.488f,
    };
    static constexpr int kSizeStyleMap[11][3] = {
        { 1, 1, 1 }, { 2, 1, 1 }, { 3, 1, 1 }, { 4, 2, 1 }, { 5, 2, 1 },
        { 6, 3, 1 }, { 7, 4, 2 }, { 8, 6, 3 }, { 9, 7, 6 }, { 10, 8, 7 }, { 11, 10, 9 },
    };

    Style style = Style::Text();
    int size = kBaseSize;
    int textSize = kBaseSize;
    bool hasColor = false;
    Color color{ 0u };
    bool phantom = false;
    MathFontKind mathFont = MathFontKind::Default;
    TextFamilyKind textFamily = TextFamilyKind::Default;
    bool textBold = false;
    bool textItalic = false;
    float minRuleThickness = 0.04f;
    float maxSize = 1e6f;

    float sizeMultiplier() const {
        return kSizeMultipliers[std::clamp(size, 1, 11) - 1];
    }
    const GlobalFontMetrics& fontMetrics() const { return getGlobalMetrics(size); }

    static int sizeAtStyle(int sz, Style st) {
        const int idx = std::clamp(sz, 1, 11) - 1;
        return st.size < 2 ? std::clamp(sz, 1, 11) : kSizeStyleMap[idx][st.size - 1];
    }

    Options havingStyle(Style st) const {
        if (style == st) return *this;
        Options o = *this;
        o.style = st;
        o.size = sizeAtStyle(textSize, st);
        return o;
    }
    Options havingCrampedStyle() const { return havingStyle(style.cramp()); }
    Options havingSize(int sz) const {
        const int clamped = std::clamp(sz, 1, 11);
        Options o = *this;
        o.style = style.text();
        o.size = clamped;
        o.textSize = clamped;
        return o;
    }
    Options havingBaseStyle(Style st) const {
        Options o = *this;
        o.style = st;
        o.textSize = kBaseSize;
        o.size = sizeAtStyle(kBaseSize, st);
        return o;
    }
    Options havingBaseSizing() const {
        Options o = *this;
        o.style = style.text();
        if (style.id == 4 || style.id == 5) o.size = 3;
        else if (style.id == 6 || style.id == 7) o.size = 1;
        else o.size = kBaseSize;
        o.textSize = kBaseSize;
        return o;
    }
    Options withColor(Color c) const {
        Options o = *this;
        o.hasColor = true;
        o.color = c;
        return o;
    }
    Options withPhantom() const {
        Options o = *this;
        o.phantom = true;
        return o;
    }
    Options withMathFont(MathFontKind f) const {
        Options o = *this;
        o.mathFont = f;
        return o;
    }
    Options withTextFamily(TextFamilyKind tf) const {
        Options o = *this;
        o.textFamily = tf;
        o.mathFont = MathFontKind::Default;
        return o;
    }
    Options withTextBold(bool b) const {
        Options o = *this;
        o.textBold = b;
        o.mathFont = MathFontKind::Default;
        return o;
    }
    Options withTextItalic(bool it) const {
        Options o = *this;
        o.textItalic = it;
        o.mathFont = MathFontKind::Default;
        return o;
    }
};

struct Measurement {
    float number = 0.f;
    char unit[3] = { 'e', 'm', '\0' };  // pt/mm/cm/in/bp/pc/dd/cc/nd/nc/sp/px/ex/em/mu
    bool valid = false;
};

// 将 TeX Measurement 换算为当前 Options 下的 em 数值（对齐 KaTeX units.ts）
inline float calculateSize(const Measurement& m, const Options& opt) {
    if (!m.valid) return 0.f;
    const std::string_view u(m.unit);
    const auto& fm = opt.fontMetrics();
    float scale = 0.f;
    if (u == "pt") scale = 1.f / fm.ptPerEm;
    else if (u == "mm") scale = (72.27f / 25.4f) / fm.ptPerEm;
    else if (u == "cm") scale = (72.27f / 2.54f) / fm.ptPerEm;
    else if (u == "in") scale = 72.27f / fm.ptPerEm;
    else if (u == "bp") scale = (72.27f / 72.f) / fm.ptPerEm;
    else if (u == "pc") scale = 12.f / fm.ptPerEm;
    else if (u == "dd") scale = (1238.f / 1157.f) / fm.ptPerEm;
    else if (u == "cc") scale = (12.f * 1238.f / 1157.f) / fm.ptPerEm;
    else if (u == "nd") scale = (685.f / 642.f) / fm.ptPerEm;
    else if (u == "nc") scale = (12.f * 685.f / 642.f) / fm.ptPerEm;
    else if (u == "sp") scale = (1.f / 65536.f) / fm.ptPerEm;
    else if (u == "px") scale = (72.27f / 96.f) / fm.ptPerEm;
    else if (u == "ex") return m.number * fm.xHeight;
    else if (u == "em") return m.number * fm.quad;
    else if (u == "mu") return m.number * fm.cssEmPerMu;
    else return 0.f;
    // 绝对单位不随当前字号缩放，需除以 sizeMultiplier 折算为局部 em
    const float v = m.number * scale / opt.sizeMultiplier();
    return std::clamp(v, -opt.maxSize, opt.maxSize);
}

// 原子间隐式间距（mu）：对齐 KaTeX spacingData.ts
inline float implicitAtomSpacingMu(AtomClass prev, AtomClass next, bool tight) {
    if (tight) {
        if (prev == AtomClass::Ord && next == AtomClass::Op) return 3.f;
        if (prev == AtomClass::Op && (next == AtomClass::Ord || next == AtomClass::Op)) return 3.f;
        if (prev == AtomClass::Close && next == AtomClass::Op) return 3.f;
        if (prev == AtomClass::Inner && next == AtomClass::Op) return 3.f;
        return 0.f;
    }
    switch (prev) {
        case AtomClass::Ord:
            if (next == AtomClass::Op || next == AtomClass::Inner) return 3.f;
            if (next == AtomClass::Bin) return 4.f;
            if (next == AtomClass::Rel) return 5.f;
            return 0.f;
        case AtomClass::Op:
            if (next == AtomClass::Ord || next == AtomClass::Op || next == AtomClass::Inner) return 3.f;
            if (next == AtomClass::Rel) return 5.f;
            return 0.f;
        case AtomClass::Bin:
            if (next == AtomClass::Ord || next == AtomClass::Op || next == AtomClass::Open || next == AtomClass::Inner)
                return 4.f;
            return 0.f;
        case AtomClass::Rel:
            if (next == AtomClass::Ord || next == AtomClass::Op || next == AtomClass::Open || next == AtomClass::Inner)
                return 5.f;
            return 0.f;
        case AtomClass::Close:
            if (next == AtomClass::Op || next == AtomClass::Inner) return 3.f;
            if (next == AtomClass::Bin) return 4.f;
            if (next == AtomClass::Rel) return 5.f;
            return 0.f;
        case AtomClass::Punct:
            if (next == AtomClass::Rel) return 5.f;
            if (next != AtomClass::None && next != AtomClass::Bin) return 3.f;
            return 0.f;
        case AtomClass::Inner:
            if (next == AtomClass::Bin) return 4.f;
            if (next == AtomClass::Rel) return 5.f;
            if (next == AtomClass::Ord || next == AtomClass::Op || next == AtomClass::Open ||
                next == AtomClass::Punct || next == AtomClass::Inner)
                return 3.f;
            return 0.f;
        default:
            return 0.f;
    }
}

// UTF-8 ↔ UTF-32 轻量编解码（零平台依赖）
inline char32_t decodeUtf8One(std::string_view s, size_t& pos) {
    if (pos >= s.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(s[pos++]);
    if (b0 < 0x80u) return b0;
    if ((b0 & 0xE0u) == 0xC0u && pos < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos++]);
        return ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
    }
    if ((b0 & 0xF0u) == 0xE0u && pos + 1 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos++]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos++]);
        return ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
    }
    if ((b0 & 0xF8u) == 0xF0u && pos + 2 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos++]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos++]);
        const uint8_t b3 = static_cast<uint8_t>(s[pos++]);
        return ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
    }
    return 0xFFFDu;
}

inline void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline bool isFallbackScriptCodepoint(char32_t cp) {
    return (cp >= 0x3000u && cp <= 0x30FFu) || (cp >= 0x4E00u && cp <= 0x9FFFu) ||
           (cp >= 0xAC00u && cp <= 0xD7AFu) || (cp >= 0xFF00u && cp <= 0xFF60u) ||
           (cp >= 0x0400u && cp <= 0x04FFu) || (cp >= 0x0900u && cp <= 0x10FFu) ||
           (cp >= 0x0530u && cp <= 0x058Fu);
}

// 解析常用 CSS / LaTeX 颜色名与 #RGB / #RRGGBB
bool parseMathColor(std::string_view spec, Color& out);

}  // namespace el::math
