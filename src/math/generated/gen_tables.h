// 自动生成的数据表声明（由 tools/gen_math_data/gen_katex_tables.py 产出数据实现）。
#pragma once

#include "el/gfx/font_registry.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace el::math::gen {

enum class MetricFontId : uint8_t {
    AmsRegular = 0,
    CaligraphicRegular,
    FrakturRegular,
    MainBold,
    MainBoldItalic,
    MainItalic,
    MainRegular,
    MathBoldItalic,
    MathItalic,
    SansSerifBold,
    SansSerifItalic,
    SansSerifRegular,
    ScriptRegular,
    Size1Regular,
    Size2Regular,
    Size3Regular,
    Size4Regular,
    TypewriterRegular,
    Count_
};

struct CharMetricEntry {
    char32_t cp;
    float depth;
    float height;
    float italic;
    float skew;
    float width;
};

enum class SymbolFont : uint8_t { Main = 0, Ams = 1 };

enum class SymbolGroup : uint8_t {
    AccentToken = 0,
    Bin,
    Close,
    Inner,
    MathOrd,
    OpToken,
    Open,
    Punct,
    Rel,
    Spacing,
    TextOrd,
};

struct SymbolEntry {
    std::string_view key;
    SymbolFont font;
    SymbolGroup group;
    char32_t replace;  // 0 表示使用 key 自身首码位
};

struct MacroEntry {
    std::string_view name;
    std::string_view expansion;
};

struct SvgPathEntry {
    std::string_view name;
    std::string_view d;
};

const CharMetricEntry* lookupCharMetric(MetricFontId font, char32_t cp);
const SymbolEntry* lookupMathSymbol(std::string_view key);
const SymbolEntry* lookupTextSymbol(std::string_view key);
const MacroEntry* lookupStaticMacro(std::string_view name);
std::string_view lookupStaticSvgPath(std::string_view name);

// 注册全部 20 套内置 KaTeX TTF 字体（幂等，首次调用触发）
void ensureKatexFontsRegistered();

}  // namespace el::math::gen
