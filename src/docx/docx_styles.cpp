// WordprocessingML 样式表解析、basedOn 递归级联继承与表格条件样式合成实现。
#include "docx_styles.h"

#include "units.h"
#include "utf.h"

#include <algorithm>
#include <charconv>
#include <string>

namespace el::docx {
namespace {

constexpr int kMaxStyleDepth = 16;

// 解析 2 位十六进制 Word tint/shade 系数（0x00..0xFF -> 0.0..1.0）
bool parseHexByteRatio(std::string_view hex, double* outRatio) noexcept {
    if (hex.empty() || hex.size() > 2u) return false;
    uint32_t v = 0;
    for (char c : hex) {
        uint32_t d = 0;
        if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(10 + c - 'a');
        else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(10 + c - 'A');
        else return false;
        v = (v << 4) | d;
    }
    *outRatio = static_cast<double>(v) / 255.0;
    return true;
}

// WordprocessingML ST_ThemeColor 别名映射到 DrawingML 12 槽位短名
std::string_view mapWordThemeColorName(std::string_view name) noexcept {
    if (name == "dark1" || name == "text1") return "dk1";
    if (name == "light1" || name == "background1") return "lt1";
    if (name == "dark2" || name == "text2") return "dk2";
    if (name == "light2" || name == "background2") return "lt2";
    if (name == "hyperlink") return "hlink";
    if (name == "followedHyperlink") return "folHlink";
    return name;
}

uint32_t resolveWordThemeColor(std::string_view themeColor,
                               std::string_view tintHex,
                               std::string_view shadeHex,
                               const ooxml::ThemePalette& theme) noexcept {
    if (themeColor.empty() || themeColor == "none") return 0u;
    uint32_t col = ooxml::resolveSchemeColor(mapWordThemeColorName(themeColor), theme);
    if (col == 0u) return 0u;
    double ratio = 0.0;
    if (!tintHex.empty() && parseHexByteRatio(tintHex, &ratio)) {
        // Word themeTint=CC(0.8) 表示保留 80% 原色并向白混合 20%
        col = ooxml::applyColorTint(col, 1.0 - std::clamp(ratio, 0.0, 1.0));
    } else if (!shadeHex.empty() && parseHexByteRatio(shadeHex, &ratio)) {
        col = ooxml::applyColorShade(col, std::clamp(ratio, 0.0, 1.0));
    }
    return col;
}

std::wstring resolveThemeFont(std::string_view themeAttr, const ooxml::ThemePalette& theme) {
    if (themeAttr == "majorAscii" || themeAttr == "majorHAnsi" || themeAttr == "majorBidi") return theme.majorLatinFont;
    if (themeAttr == "minorAscii" || themeAttr == "minorHAnsi" || themeAttr == "minorBidi") return theme.minorLatinFont;
    if (themeAttr == "majorEastAsia") return theme.majorEastAsiaFont;
    if (themeAttr == "minorEastAsia") return theme.minorEastAsiaFont;
    return {};
}

// 按样式名或 styleId 推断标题大纲级别（Heading 1..6 / 标题 1..6，零分配 noexcept）
uint8_t inferOutlineLevelFromName(std::string_view name) noexcept {
    if (name.empty()) return 0u;
    auto matchPrefixDigit = [](std::string_view s, std::string_view prefix, bool ci) noexcept -> uint8_t {
        if (s.size() <= prefix.size()) return 0u;
        const bool ok = ci ? ooxml::startsWithIgnoreCaseAscii(s, prefix) : (s.substr(0, prefix.size()) == prefix);
        if (!ok) return 0u;
        size_t p = prefix.size();
        while (p < s.size() && s[p] == ' ') ++p;
        return (p + 1u == s.size() && s[p] >= '1' && s[p] <= '6') ? static_cast<uint8_t>(s[p] - '0') : 0u;
    };
    if (const uint8_t lv = matchPrefixDigit(name, "heading", true); lv != 0u) return lv;
    return matchPrefixDigit(name, "\xE6\xA0\x87\xE9\xA2\x98", false);  // UTF-8 "标题"
}

bool parseTblCondRegion(std::string_view type, TableCondRegion* out) noexcept {
    if (type == "firstRow") { *out = TableCondRegion::FirstRow; return true; }
    if (type == "lastRow") { *out = TableCondRegion::LastRow; return true; }
    if (type == "firstCol") { *out = TableCondRegion::FirstCol; return true; }
    if (type == "lastCol") { *out = TableCondRegion::LastCol; return true; }
    if (type == "band1Horz") { *out = TableCondRegion::Band1Horz; return true; }
    if (type == "band2Horz") { *out = TableCondRegion::Band2Horz; return true; }
    if (type == "band1Vert") { *out = TableCondRegion::Band1Vert; return true; }
    if (type == "band2Vert") { *out = TableCondRegion::Band2Vert; return true; }
    return false;
}

void mergeCondStyle(TableCondStyle& dst, const TableCondStyle& src) {
    if (!src.present) return;
    dst.present = true;
    dst.rPr.applyOver(src.rPr);
    dst.pPr.applyOver(src.pPr);
    if (src.shadingArgb) dst.shadingArgb = src.shadingArgb;
    dst.borders.applyOver(src.borders);
    dst.cellMar.applyOver(src.cellMar);
}

void applyCondToCell(ResolvedTableCellStyle& dst, const TableCondStyle& cond) {
    if (!cond.present) return;
    if (cond.shadingArgb) dst.shadingArgb = cond.shadingArgb;
    dst.borders.applyOver(cond.borders);
    dst.cellMar.applyOver(cond.cellMar);
    dst.rPr.applyOver(cond.rPr);
    dst.pPr.applyOver(cond.pPr);
}

std::optional<float> parseMarginSideDip(std::string_view rawAttrs) noexcept {
    std::string_view type;
    ooxml::readXmlAttrRaw(rawAttrs, "type", &type);
    if (type == "nil") return 0.f;
    const int64_t w = ooxml::getXmlAttrInt(rawAttrs, "w", -1);
    return (w < 0) ? std::nullopt : std::optional<float>(ooxml::twipToDip(w));
}

// 解析样式定义内部的 <w:tblPr> 或 <w:tcPr> 公共底纹/边框/边距/对齐属性
void parseStyleTableBoxPr(ooxml::XmlCursor& cur,
                          std::string_view endTag,
                          const ooxml::ThemePalette& theme,
                          std::optional<uint32_t>* outShd,
                          BordersPatch* outBorders,
                          CellMarginPatch* outMar,
                          std::optional<ooxml::DocHAlign>* outAlign) {
    ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if ((tok.name == "tblBorders" || tok.name == "tcBorders") && !isEmpty) {
            parseBordersContainer(cur, tok.name, theme, outBorders);
            return true;
        }
        if ((tok.name == "tblCellMar" || tok.name == "tcMar") && !isEmpty) {
            parseCellMarginContainer(cur, tok.name, outMar);
            return true;
        }
        if (tok.name == "shd" && outShd) {
            *outShd = parseShadingColor(tok.rawAttrs, theme);
        } else if (tok.name == "jc" && outAlign) {
            std::string_view v;
            if (ooxml::readXmlAttrRaw(tok.rawAttrs, "val", &v)) *outAlign = parseWordHAlign(v);
        }
        return false;
    });
}

}  // namespace

void RunPropsPatch::applyOver(const RunPropsPatch& over) {
    if (over.family) family = over.family;
    if (over.eastAsiaFamily) eastAsiaFamily = over.eastAsiaFamily;
    if (over.sizePt) sizePt = over.sizePt;
    if (over.colorArgb) colorArgb = over.colorArgb;
    if (over.highlightArgb) highlightArgb = over.highlightArgb;
    if (over.bold) bold = over.bold;
    if (over.italic) italic = over.italic;
    if (over.strike) strike = over.strike;
    if (over.underline) underline = over.underline;
    if (over.vertAlign) vertAlign = over.vertAlign;
}

ooxml::RunStyle RunPropsPatch::toRunStyle(const ooxml::ThemePalette& theme) const {
    ooxml::RunStyle st;
    st.family = family.value_or(theme.minorLatinFont);
    st.eastAsiaFamily = eastAsiaFamily.value_or(theme.minorEastAsiaFont);
    st.sizePt = sizePt.value_or(10.5f);
    st.colorArgb = colorArgb.value_or(0u);
    st.highlightArgb = highlightArgb.value_or(0u);
    st.bold = bold.value_or(false);
    st.italic = italic.value_or(false);
    st.strike = strike.value_or(false);
    st.underline = underline.value_or(ooxml::DocUnderline::None);
    st.vertAlign = vertAlign.value_or(0);
    return st;
}

void BordersPatch::applyOver(const BordersPatch& over) {
    if (over.top) top = over.top;
    if (over.bottom) bottom = over.bottom;
    if (over.left) left = over.left;
    if (over.right) right = over.right;
    if (over.insideH) insideH = over.insideH;
    if (over.insideV) insideV = over.insideV;
}

void CellMarginPatch::applyOver(const CellMarginPatch& over) {
    if (over.top) top = over.top;
    if (over.bottom) bottom = over.bottom;
    if (over.left) left = over.left;
    if (over.right) right = over.right;
}

void ParaPropsPatch::applyOver(const ParaPropsPatch& over) {
    if (over.align) align = over.align;
    if (over.spaceBeforeDip) spaceBeforeDip = over.spaceBeforeDip;
    if (over.spaceAfterDip) spaceAfterDip = over.spaceAfterDip;
    if (over.lineHeightFactor) lineHeightFactor = over.lineHeightFactor;
    if (over.exactLineDip) exactLineDip = over.exactLineDip;
    if (over.lineRuleExact) lineRuleExact = over.lineRuleExact;
    if (over.indentLeftDip) indentLeftDip = over.indentLeftDip;
    if (over.indentRightDip) indentRightDip = over.indentRightDip;
    if (over.firstLineIndentDip) firstLineIndentDip = over.firstLineIndentDip;
    if (over.shadingArgb) shadingArgb = over.shadingArgb;
    border.applyOver(over.border);
    if (over.outlineLevel) outlineLevel = over.outlineLevel;
}

ooxml::ParagraphStyle ParaPropsPatch::toParagraphStyle() const {
    ooxml::ParagraphStyle st;
    if (align) st.align = *align;
    if (spaceBeforeDip) st.spaceBeforeDip = *spaceBeforeDip;
    if (spaceAfterDip) st.spaceAfterDip = *spaceAfterDip;
    if (lineHeightFactor) st.lineHeightFactor = *lineHeightFactor;
    if (exactLineDip) st.exactLineDip = *exactLineDip;
    if (lineRuleExact) st.lineRuleExact = *lineRuleExact;
    if (indentLeftDip) st.indentLeftDip = *indentLeftDip;
    if (indentRightDip) st.indentRightDip = *indentRightDip;
    if (firstLineIndentDip) st.firstLineIndentDip = *firstLineIndentDip;
    if (shadingArgb) st.shadingArgb = *shadingArgb;
    if (border.top) st.border.top = *border.top;
    if (border.bottom) st.border.bottom = *border.bottom;
    if (border.left) st.border.left = *border.left;
    if (border.right) st.border.right = *border.right;
    if (outlineLevel) st.outlineLevel = *outlineLevel;
    return st;
}

uint32_t parseHighlightColor(std::string_view name) noexcept {
    struct Entry { const char* k; uint32_t v; };
    static constexpr Entry kTable[] = {
        { "yellow", 0xFFFFFF00u },      { "green", 0xFF00FF00u },
        { "cyan", 0xFF00FFFFu },        { "magenta", 0xFFFF00FFu },
        { "blue", 0xFF0000FFu },        { "red", 0xFFFF0000u },
        { "darkBlue", 0xFF000080u },    { "darkCyan", 0xFF008080u },
        { "darkGreen", 0xFF008000u },   { "darkMagenta", 0xFF800080u },
        { "darkRed", 0xFF800000u },     { "darkYellow", 0xFF808000u },
        { "darkGray", 0xFFA9A9A9u },    { "lightGray", 0xFFD3D3D3u },
        { "black", 0xFF000000u },       { "white", 0xFFFFFFFFu },
    };
    for (const auto& e : kTable) {
        if (name == e.k) return e.v;
    }
    return 0u;
}

uint32_t resolveWordColor(std::string_view rawAttrs, const ooxml::ThemePalette& theme) noexcept {
    std::string_view themeColor;
    if (ooxml::readXmlAttrRaw(rawAttrs, "themeColor", &themeColor) && !themeColor.empty()) {
        std::string_view tintHex, shadeHex;
        ooxml::readXmlAttrRaw(rawAttrs, "themeTint", &tintHex);
        ooxml::readXmlAttrRaw(rawAttrs, "themeShade", &shadeHex);
        if (const uint32_t col = resolveWordThemeColor(themeColor, tintHex, shadeHex, theme); col != 0u) return col;
    }
    std::string_view val;
    if (!ooxml::readXmlAttrRaw(rawAttrs, "val", &val) || val.empty() || val == "auto" || val == "none") return 0u;
    uint32_t col = 0u;
    return ooxml::parseHexRgbColor(val, &col) ? col : 0u;
}

uint32_t parseShadingColor(std::string_view rawAttrs, const ooxml::ThemePalette& theme) noexcept {
    std::string_view val;
    ooxml::readXmlAttrRaw(rawAttrs, "val", &val);
    if (val == "nil") return 0u;

    std::string_view themeFill;
    if (ooxml::readXmlAttrRaw(rawAttrs, "themeFill", &themeFill) && !themeFill.empty()) {
        std::string_view tintHex, shadeHex;
        ooxml::readXmlAttrRaw(rawAttrs, "themeFillTint", &tintHex);
        ooxml::readXmlAttrRaw(rawAttrs, "themeFillShade", &shadeHex);
        if (const uint32_t col = resolveWordThemeColor(themeFill, tintHex, shadeHex, theme); col != 0u) return col;
    }
    std::string_view fill;
    if (ooxml::readXmlAttrRaw(rawAttrs, "fill", &fill) && !fill.empty() &&
        fill != "auto" && fill != "none" && fill != "nil") {
        uint32_t col = 0u;
        if (ooxml::parseHexRgbColor(fill, &col)) return col;
    }
    if (val == "solid") {
        std::string_view themeColor;
        if (ooxml::readXmlAttrRaw(rawAttrs, "themeColor", &themeColor) && !themeColor.empty()) {
            std::string_view tintHex, shadeHex;
            ooxml::readXmlAttrRaw(rawAttrs, "themeTint", &tintHex);
            ooxml::readXmlAttrRaw(rawAttrs, "themeShade", &shadeHex);
            if (const uint32_t col = resolveWordThemeColor(themeColor, tintHex, shadeHex, theme); col != 0u) return col;
        }
        std::string_view colorAttr;
        uint32_t col = 0u;
        if (ooxml::readXmlAttrRaw(rawAttrs, "color", &colorAttr) && ooxml::parseHexRgbColor(colorAttr, &col)) return col;
    }
    return 0u;
}

ooxml::DocBorderEdge parseWordBorderEdge(std::string_view rawAttrs, const ooxml::ThemePalette& theme) noexcept {
    ooxml::DocBorderEdge edge;
    std::string_view val;
    if (!ooxml::readXmlAttrRaw(rawAttrs, "val", &val) || val.empty()) return edge;
    if (val == "none" || val == "nil") {
        edge.explicitNone = true;
        return edge;
    }

    const int64_t sz = ooxml::getXmlAttrInt(rawAttrs, "sz", 4);
    if (sz > 0) edge.widthDip = ooxml::ptToDip(static_cast<float>(sz) / 8.f);
    if (const int64_t sp = ooxml::getXmlAttrInt(rawAttrs, "space", 0); sp > 0) {
        edge.spaceDip = ooxml::ptToDip(static_cast<float>(sp));
    }

    if (val == "dotted") edge.style = ooxml::DocBorderStyle::Dotted;
    else if (val == "dashed" || val == "dashSmallGap" || val == "dotDash" || val == "dotDotDash")
        edge.style = ooxml::DocBorderStyle::Dashed;
    else if (val == "double" || val == "triple" || val == "thinThickSmallGap" || val == "thickThinSmallGap")
        edge.style = ooxml::DocBorderStyle::Double;
    else if (sz >= 18) edge.style = ooxml::DocBorderStyle::Thick;
    else if (sz >= 10) edge.style = ooxml::DocBorderStyle::Medium;
    else edge.style = ooxml::DocBorderStyle::Thin;

    std::string_view themeColor;
    if (ooxml::readXmlAttrRaw(rawAttrs, "themeColor", &themeColor) && !themeColor.empty()) {
        std::string_view tintHex, shadeHex;
        ooxml::readXmlAttrRaw(rawAttrs, "themeTint", &tintHex);
        ooxml::readXmlAttrRaw(rawAttrs, "themeShade", &shadeHex);
        edge.colorArgb = resolveWordThemeColor(themeColor, tintHex, shadeHex, theme);
    }
    if (edge.colorArgb == 0u) {
        std::string_view colorAttr;
        if (ooxml::readXmlAttrRaw(rawAttrs, "color", &colorAttr) && colorAttr != "auto" && colorAttr != "none") {
            ooxml::parseHexRgbColor(colorAttr, &edge.colorArgb);
        }
    }
    return edge;
}

ooxml::DocHAlign parseWordHAlign(std::string_view val, ooxml::DocHAlign fallback) noexcept {
    if (val == "left" || val == "start") return ooxml::DocHAlign::Left;
    if (val == "center") return ooxml::DocHAlign::Center;
    if (val == "right" || val == "end") return ooxml::DocHAlign::Right;
    if (val == "both" || val == "distribute") return ooxml::DocHAlign::Justify;
    return fallback;
}

ooxml::DocVAlign parseWordVAlign(std::string_view val, ooxml::DocVAlign fallback) noexcept {
    if (val == "top") return ooxml::DocVAlign::Top;
    if (val == "center" || val == "middle") return ooxml::DocVAlign::Middle;
    if (val == "bottom") return ooxml::DocVAlign::Bottom;
    return fallback;
}

uint16_t parseTblLookAttrs(std::string_view rawAttrs) noexcept {
    uint16_t mask = 0u;
    std::string_view valHex;
    if (ooxml::readXmlAttrRaw(rawAttrs, "val", &valHex) && !valHex.empty()) {
        uint32_t parsed = 0u;
        const auto [ptr, ec] = std::from_chars(valHex.data(), valHex.data() + valHex.size(), parsed, 16);
        if (ec == std::errc{} && ptr == valHex.data() + valHex.size()) mask = static_cast<uint16_t>(parsed & 0xFFFFu);
    }
    auto applyFlag = [&](std::string_view attr, uint16_t bit) {
        std::string_view v;
        if (ooxml::readXmlAttrRaw(rawAttrs, attr, &v)) {
            mask = (v != "0" && v != "false") ? static_cast<uint16_t>(mask | bit) : static_cast<uint16_t>(mask & ~bit);
        }
    };
    applyFlag("firstRow", kTblLookFirstRow);
    applyFlag("lastRow", kTblLookLastRow);
    applyFlag("firstColumn", kTblLookFirstCol);
    applyFlag("lastColumn", kTblLookLastCol);
    applyFlag("noHBand", kTblLookNoHBand);
    applyFlag("noVBand", kTblLookNoVBand);
    return mask;
}

void parseBordersContainer(ooxml::XmlCursor& cur,
                           std::string_view endTag,
                           const ooxml::ThemePalette& theme,
                           BordersPatch* out) {
    ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool) {
        if (out) {
            if (tok.name == "top") out->top = parseWordBorderEdge(tok.rawAttrs, theme);
            else if (tok.name == "bottom") out->bottom = parseWordBorderEdge(tok.rawAttrs, theme);
            else if (tok.name == "left" || tok.name == "start") out->left = parseWordBorderEdge(tok.rawAttrs, theme);
            else if (tok.name == "right" || tok.name == "end") out->right = parseWordBorderEdge(tok.rawAttrs, theme);
            else if (tok.name == "insideH") out->insideH = parseWordBorderEdge(tok.rawAttrs, theme);
            else if (tok.name == "insideV") out->insideV = parseWordBorderEdge(tok.rawAttrs, theme);
        }
        return false;
    });
}

void parseCellMarginContainer(ooxml::XmlCursor& cur, std::string_view endTag, CellMarginPatch* out) {
    ooxml::forEachXmlChild(cur, endTag, [&](const ooxml::XmlToken& tok, bool) {
        if (out) {
            if (tok.name == "top") { if (auto v = parseMarginSideDip(tok.rawAttrs)) out->top = *v; }
            else if (tok.name == "bottom") { if (auto v = parseMarginSideDip(tok.rawAttrs)) out->bottom = *v; }
            else if (tok.name == "left" || tok.name == "start") { if (auto v = parseMarginSideDip(tok.rawAttrs)) out->left = *v; }
            else if (tok.name == "right" || tok.name == "end") { if (auto v = parseMarginSideDip(tok.rawAttrs)) out->right = *v; }
        }
        return false;
    });
}

void parseRunProps(ooxml::XmlCursor& cur,
                   const ooxml::ThemePalette& theme,
                   RunPropsPatch* out,
                   std::string* outCharStyleId) {
    // Word 中 <w:highlight> 荧光笔优先级高于字符底纹 <w:shd>
    bool hasHighlight = false;
    ooxml::forEachXmlChild(cur, "rPr", [&](const ooxml::XmlToken& tok, bool) {
        if (tok.name == "rStyle") {
            if (outCharStyleId) *outCharStyleId = ooxml::getXmlAttr(tok.rawAttrs, "val");
        } else if (out) {
            if (tok.name == "rFonts") {
                std::string_view latinTheme;
                if (!ooxml::readXmlAttrRaw(tok.rawAttrs, "asciiTheme", &latinTheme) || latinTheme.empty()) {
                    ooxml::readXmlAttrRaw(tok.rawAttrs, "hAnsiTheme", &latinTheme);
                }
                if (!latinTheme.empty()) {
                    if (std::wstring tf = resolveThemeFont(latinTheme, theme); !tf.empty()) out->family = std::move(tf);
                } else {
                    std::string f = ooxml::getXmlAttr(tok.rawAttrs, "ascii");
                    if (f.empty()) f = ooxml::getXmlAttr(tok.rawAttrs, "hAnsi");
                    if (!f.empty()) out->family = el::detail::utf8ToWide(f);
                }
                std::string_view eaTheme;
                if (ooxml::readXmlAttrRaw(tok.rawAttrs, "eastAsiaTheme", &eaTheme) && !eaTheme.empty()) {
                    if (std::wstring tf = resolveThemeFont(eaTheme, theme); !tf.empty()) out->eastAsiaFamily = std::move(tf);
                } else if (const std::string ea = ooxml::getXmlAttr(tok.rawAttrs, "eastAsia"); !ea.empty()) {
                    out->eastAsiaFamily = el::detail::utf8ToWide(ea);
                }
            } else if (tok.name == "sz") {
                if (const int64_t halfPt = ooxml::getXmlAttrInt(tok.rawAttrs, "val", 0); halfPt > 0) {
                    out->sizePt = ooxml::halfPtToPt(static_cast<int>(halfPt));
                }
            } else if (tok.name == "b") {
                out->bold = ooxml::getXmlAttrBool(tok.rawAttrs, "val", true, true);
            } else if (tok.name == "i") {
                out->italic = ooxml::getXmlAttrBool(tok.rawAttrs, "val", true, true);
            } else if (tok.name == "strike" || tok.name == "dstrike") {
                out->strike = ooxml::getXmlAttrBool(tok.rawAttrs, "val", true, true);
            } else if (tok.name == "u") {
                std::string_view v;
                if (!ooxml::readXmlAttrRaw(tok.rawAttrs, "val", &v) || v.empty()) out->underline = ooxml::DocUnderline::Single;
                else if (v == "none") out->underline = ooxml::DocUnderline::None;
                else if (v == "double") out->underline = ooxml::DocUnderline::Double;
                else if (v == "dash" || v == "dashedHeavy" || v == "dashLong" || v == "dotted" ||
                         v == "dotDash" || v == "dotDotDash") out->underline = ooxml::DocUnderline::Dashed;
                else out->underline = ooxml::DocUnderline::Single;
            } else if (tok.name == "vertAlign") {
                std::string_view v;
                if (ooxml::readXmlAttrRaw(tok.rawAttrs, "val", &v)) {
                    out->vertAlign = static_cast<int8_t>((v == "superscript") ? 1 : (v == "subscript" ? -1 : 0));
                }
            } else if (tok.name == "color") {
                out->colorArgb = resolveWordColor(tok.rawAttrs, theme);
            } else if (tok.name == "highlight") {
                std::string_view v;
                if (ooxml::readXmlAttrRaw(tok.rawAttrs, "val", &v)) {
                    const uint32_t hl = parseHighlightColor(v);
                    if (hl != 0u || !out->highlightArgb) out->highlightArgb = hl;
                    if (hl != 0u) hasHighlight = true;
                }
            } else if (tok.name == "shd") {
                if (!hasHighlight) out->highlightArgb = parseShadingColor(tok.rawAttrs, theme);
            }
        }
        return false;
    });
}

void parseParaProps(ooxml::XmlCursor& cur,
                    const ooxml::ThemePalette& theme,
                    ParaPropsPatch* out,
                    ParsedParaPrExtra* extra) {
    ooxml::forEachXmlChild(cur, "pPr", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (tok.name == "pStyle") {
            if (extra) extra->pStyleId = ooxml::getXmlAttr(tok.rawAttrs, "val");
        } else if (tok.name == "pageBreakBefore") {
            if (extra) extra->pageBreakBefore = ooxml::getXmlAttrBool(tok.rawAttrs, "val", true, true);
        } else if (tok.name == "numPr" && !isEmpty) {
            ooxml::forEachXmlChild(cur, "numPr", [&](const ooxml::XmlToken& nt, bool) {
                if (extra) {
                    if (nt.name == "ilvl") extra->ilvl = static_cast<int>(ooxml::getXmlAttrInt(nt.rawAttrs, "val", 0));
                    else if (nt.name == "numId") extra->numId = static_cast<int>(ooxml::getXmlAttrInt(nt.rawAttrs, "val", 0));
                }
                return false;
            });
            return true;
        } else if (tok.name == "rPr" && !isEmpty) {
            if (extra) parseRunProps(cur, theme, &extra->paraRPr);
            else cur.skipElement("rPr");
            return true;
        } else if (tok.name == "pBdr" && !isEmpty) {
            parseBordersContainer(cur, "pBdr", theme, out ? &out->border : nullptr);
            return true;
        } else if (tok.name == "sectPr" && !isEmpty) {
            bool isContinuous = false;
            ooxml::forEachXmlChild(cur, "sectPr", [&](const ooxml::XmlToken& st, bool) {
                if (st.name == "type") {
                    std::string_view tv;
                    if (ooxml::readXmlAttrRaw(st.rawAttrs, "val", &tv) && tv == "continuous") isContinuous = true;
                } else if (extra && (st.name == "headerReference" || st.name == "footerReference")) {
                    const std::string rId = ooxml::getXmlRelIdAttr(st.rawAttrs, "id");
                    const std::string tp = ooxml::getXmlAttr(st.rawAttrs, "type");
                    std::string& dst = (st.name == "headerReference") ? extra->sectHeaderRelId : extra->sectFooterRelId;
                    if (!rId.empty() && (dst.empty() || tp == "default")) dst = rId;
                }
                return false;
            });
            if (extra && !isContinuous) extra->hasSectionBreak = true;
            return true;
        } else if (out) {
            if (tok.name == "jc") {
                std::string_view v;
                if (ooxml::readXmlAttrRaw(tok.rawAttrs, "val", &v)) out->align = parseWordHAlign(v);
            } else if (tok.name == "spacing") {
                if (auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "before")) {
                    out->spaceBeforeDip = std::max(0.f, ooxml::twipToDip(*v));
                }
                if (auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "after")) {
                    out->spaceAfterDip = std::max(0.f, ooxml::twipToDip(*v));
                }
                if (auto lineVal = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "line"); lineVal && *lineVal > 0) {
                    std::string_view rule;
                    ooxml::readXmlAttrRaw(tok.rawAttrs, "lineRule", &rule);
                    if (rule == "exact" || rule == "atLeast") {
                        out->exactLineDip = ooxml::twipToDip(*lineVal);
                        out->lineRuleExact = (rule == "exact");
                    } else {
                        out->lineHeightFactor = std::clamp(static_cast<float>(*lineVal) / 240.f, 0.8f, 4.0f);
                        out->exactLineDip = 0.f;
                        out->lineRuleExact = false;
                    }
                }
            } else if (tok.name == "ind") {
                if (auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "left")) out->indentLeftDip = ooxml::twipToDip(*v);
                else if (auto s = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "start")) out->indentLeftDip = ooxml::twipToDip(*s);
                if (auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "right")) out->indentRightDip = ooxml::twipToDip(*v);
                else if (auto e = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "end")) out->indentRightDip = ooxml::twipToDip(*e);
                if (auto v = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "firstLine")) out->firstLineIndentDip = ooxml::twipToDip(*v);
                else if (auto h = ooxml::tryGetXmlAttrInt(tok.rawAttrs, "hanging")) out->firstLineIndentDip = -ooxml::twipToDip(*h);
            } else if (tok.name == "shd") {
                out->shadingArgb = parseShadingColor(tok.rawAttrs, theme);
            } else if (tok.name == "outlineLvl") {
                const int64_t lv = ooxml::getXmlAttrInt(tok.rawAttrs, "val", 9);
                out->outlineLevel = (lv >= 0 && lv <= 5) ? static_cast<uint8_t>(lv + 1) : static_cast<uint8_t>(0u);
            }
        }
        return false;
    });
}

void DocxStyleSheet::parse(std::string_view stylesXml, const ooxml::ThemePalette& theme) {
    theme_ = theme;
    defaultRPr_ = {};
    defaultPPr_ = {};
    defaultParaStyleId_.clear();
    defaultTableStyleId_.clear();
    styles_.clear();
    if (stylesXml.empty()) return;

    ooxml::XmlCursor cur(stylesXml);
    ooxml::XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != ooxml::XmlEventKind::StartTag) continue;

        if (tok.name == "docDefaults") {
            ooxml::XmlToken dt;
            while (cur.next(&dt)) {
                if (dt.kind == ooxml::XmlEventKind::EndTag && dt.name == "docDefaults") break;
                if (dt.kind != ooxml::XmlEventKind::StartTag) continue;
                if (dt.name == "rPr") parseRunProps(cur, theme_, &defaultRPr_);
                else if (dt.name == "pPr") parseParaProps(cur, theme_, &defaultPPr_);
            }
        } else if (tok.name == "style") {
            StyleDef def;
            const std::string typeStr = ooxml::getXmlAttr(tok.rawAttrs, "type");
            if (typeStr == "paragraph") def.type = StyleType::Paragraph;
            else if (typeStr == "character") def.type = StyleType::Character;
            else if (typeStr == "table") def.type = StyleType::Table;
            else if (typeStr == "numbering") def.type = StyleType::Numbering;
            def.id = ooxml::getXmlAttr(tok.rawAttrs, "styleId");
            def.isDefault = ooxml::getXmlAttrBool(tok.rawAttrs, "default", false, true);

            ooxml::XmlToken st;
            while (cur.next(&st)) {
                if (st.kind == ooxml::XmlEventKind::EndTag && st.name == "style") break;
                if (st.kind != ooxml::XmlEventKind::StartTag && st.kind != ooxml::XmlEventKind::EmptyTag) continue;

                if (st.name == "name") {
                    def.name = ooxml::getXmlAttr(st.rawAttrs, "val");
                    if (st.kind == ooxml::XmlEventKind::StartTag) cur.skipElement(st.name);
                } else if (st.name == "basedOn") {
                    def.basedOn = ooxml::getXmlAttr(st.rawAttrs, "val");
                    if (st.kind == ooxml::XmlEventKind::StartTag) cur.skipElement(st.name);
                } else if (st.name == "pPr" && st.kind == ooxml::XmlEventKind::StartTag) {
                    ParsedParaPrExtra extra;
                    parseParaProps(cur, theme_, &def.pPr, &extra);
                    if (extra.numId) def.numId = extra.numId;
                    if (extra.ilvl) def.ilvl = extra.ilvl;
                } else if (st.name == "rPr" && st.kind == ooxml::XmlEventKind::StartTag) {
                    parseRunProps(cur, theme_, &def.rPr);
                } else if ((st.name == "tblPr" || st.name == "tcPr") && st.kind == ooxml::XmlEventKind::StartTag) {
                    parseStyleTableBoxPr(cur, st.name, theme_, &def.tblShadingArgb, &def.tblBorders,
                                         &def.tblCellMar, st.name == "tblPr" ? &def.tblAlign : nullptr);
                } else if (st.name == "tblStylePr" && st.kind == ooxml::XmlEventKind::StartTag) {
                    TableCondRegion region = TableCondRegion::FirstRow;
                    TableCondStyle* target = parseTblCondRegion(ooxml::getXmlAttr(st.rawAttrs, "type"), &region)
                                                 ? &def.cond[static_cast<size_t>(region)]
                                                 : nullptr;
                    if (target) target->present = true;
                    ooxml::XmlToken ct;
                    while (cur.next(&ct)) {
                        if (ct.kind == ooxml::XmlEventKind::EndTag && ct.name == "tblStylePr") break;
                        if (ct.kind != ooxml::XmlEventKind::StartTag) continue;
                        if (!target) { cur.skipElement(ct.name); continue; }
                        if (ct.name == "rPr") parseRunProps(cur, theme_, &target->rPr);
                        else if (ct.name == "pPr") parseParaProps(cur, theme_, &target->pPr);
                        else if (ct.name == "tcPr") {
                            parseStyleTableBoxPr(cur, "tcPr", theme_, &target->shadingArgb,
                                                 &target->borders, &target->cellMar, nullptr);
                        } else {
                            cur.skipElement(ct.name);
                        }
                    }
                } else if (st.kind == ooxml::XmlEventKind::StartTag) {
                    cur.skipElement(st.name);
                }
            }

            if (!def.id.empty()) {
                if (def.isDefault) {
                    if (def.type == StyleType::Paragraph && defaultParaStyleId_.empty()) defaultParaStyleId_ = def.id;
                    else if (def.type == StyleType::Table && defaultTableStyleId_.empty()) defaultTableStyleId_ = def.id;
                }
                std::string key = def.id;
                styles_.insert_or_assign(std::move(key), std::move(def));
            }
        }
    }
}

const DocxStyleSheet::StyleDef* DocxStyleSheet::findStyle(std::string_view id) const noexcept {
    if (id.empty()) return nullptr;
    const auto it = styles_.find(id);
    return (it == styles_.end()) ? nullptr : &it->second;
}

std::optional<int> DocxStyleSheet::findStyleNumId(std::string_view styleId) const noexcept {
    std::string_view curId = styleId;
    for (int depth = 0; depth < kMaxStyleDepth && !curId.empty(); ++depth) {
        const StyleDef* def = findStyle(curId);
        if (!def) break;
        if (def->numId) return def->numId;
        if (def->basedOn == def->id) break;
        curId = def->basedOn;
    }
    return std::nullopt;
}

void DocxStyleSheet::collectParaChain(std::string_view id, std::string_view stopAtStyleId, int depth,
                                      ParaPropsPatch* outP, RunPropsPatch* outR,
                                      std::optional<int>* outNumId, std::optional<int>* outIlvl,
                                      uint8_t* outInferredOutline) const {
    if (depth >= kMaxStyleDepth) return;
    if (!stopAtStyleId.empty() && id == stopAtStyleId) return;
    const StyleDef* def = findStyle(id);
    if (!def) return;
    if (!def->basedOn.empty() && def->basedOn != def->id) {
        collectParaChain(def->basedOn, stopAtStyleId, depth + 1, outP, outR, outNumId, outIlvl, outInferredOutline);
    }
    outP->applyOver(def->pPr);
    outR->applyOver(def->rPr);
    if (outNumId && def->numId) *outNumId = def->numId;
    if (outIlvl && def->ilvl) *outIlvl = def->ilvl;
    if (outInferredOutline) {
        uint8_t lv = inferOutlineLevelFromName(def->name);
        if (lv == 0u) lv = inferOutlineLevelFromName(def->id);
        if (lv != 0u) *outInferredOutline = lv;
    }
}

void DocxStyleSheet::collectCharChain(std::string_view id, int depth, RunPropsPatch* outR) const {
    if (depth >= kMaxStyleDepth) return;
    const StyleDef* def = findStyle(id);
    if (!def) return;
    if (!def->basedOn.empty() && def->basedOn != def->id) collectCharChain(def->basedOn, depth + 1, outR);
    outR->applyOver(def->rPr);
}

void DocxStyleSheet::collectTableChain(std::string_view id, int depth, ResolvedTableBase* out) const {
    if (depth >= kMaxStyleDepth) return;
    const StyleDef* def = findStyle(id);
    if (!def) return;
    if (!def->basedOn.empty() && def->basedOn != def->id) collectTableChain(def->basedOn, depth + 1, out);
    if (def->tblAlign) out->align = *def->tblAlign;
    if (def->tblShadingArgb) out->shadingArgb = def->tblShadingArgb;
    out->borders.applyOver(def->tblBorders);
    out->cellMar.applyOver(def->tblCellMar);
    out->rPr.applyOver(def->rPr);
    out->pPr.applyOver(def->pPr);
}

void DocxStyleSheet::collectTableCondChain(std::string_view id, int depth, TableCondRegion region,
                                           TableCondStyle* out) const {
    if (depth >= kMaxStyleDepth) return;
    const StyleDef* def = findStyle(id);
    if (!def) return;
    if (!def->basedOn.empty() && def->basedOn != def->id) {
        collectTableCondChain(def->basedOn, depth + 1, region, out);
    }
    mergeCondStyle(*out, def->cond[static_cast<size_t>(region)]);
}

void DocxStyleSheet::resolveParagraph(std::string_view styleId, const ParaPropsPatch* directPPr,
                                      const ParaPropsPatch* tableParaPatch, const RunPropsPatch* tableRunPatch,
                                      ooxml::ParagraphStyle* outPara, RunPropsPatch* outRunBase,
                                      std::optional<int>* outNumId, std::optional<int>* outIlvl) const {
    ParaPropsPatch pPatch = defaultPPr_;
    RunPropsPatch rPatch = defaultRPr_;
    uint8_t inferredOutline = 0u;
    // ECMA-376 §17.7.2: docDefaults -> Normal -> tableStyle -> 显式段落样式(在 Normal 处截断防覆盖表条件样式) -> directPPr
    if (!defaultParaStyleId_.empty()) {
        collectParaChain(defaultParaStyleId_, {}, 0, &pPatch, &rPatch, outNumId, outIlvl, &inferredOutline);
    }
    if (tableParaPatch) pPatch.applyOver(*tableParaPatch);
    if (tableRunPatch) rPatch.applyOver(*tableRunPatch);
    if (!styleId.empty() && styleId != defaultParaStyleId_) {
        collectParaChain(styleId, defaultParaStyleId_, 0, &pPatch, &rPatch, outNumId, outIlvl, &inferredOutline);
    }
    if (directPPr) pPatch.applyOver(*directPPr);

    if (outPara) {
        *outPara = pPatch.toParagraphStyle();
        if (outPara->outlineLevel == 0u && inferredOutline != 0u) outPara->outlineLevel = inferredOutline;
    }
    if (outRunBase) *outRunBase = std::move(rPatch);
}

void DocxStyleSheet::collectCharStylePatch(std::string_view charStyleId, RunPropsPatch* out) const {
    if (out && !charStyleId.empty()) collectCharChain(charStyleId, 0, out);
}

ooxml::RunStyle DocxStyleSheet::resolveRun(const RunPropsPatch& baseRunPatch, std::string_view charStyleId,
                                           const RunPropsPatch* directRPr) const {
    RunPropsPatch merged = defaultRPr_;
    merged.applyOver(baseRunPatch);
    if (!charStyleId.empty()) collectCharChain(charStyleId, 0, &merged);
    if (directRPr) merged.applyOver(*directRPr);
    return merged.toRunStyle(theme_);
}

void DocxStyleSheet::resolveTableBase(std::string_view tableStyleId, ResolvedTableBase* out) const {
    if (!out) return;
    *out = {};
    const std::string_view eff = tableStyleId.empty() ? std::string_view(defaultTableStyleId_) : tableStyleId;
    if (!eff.empty()) collectTableChain(eff, 0, out);
}

void DocxStyleSheet::resolveTableCell(std::string_view tableStyleId, uint16_t tblLook, size_t row, size_t rowCount,
                                      size_t col, size_t colCount, ResolvedTableCellStyle* out) const {
    if (!out) return;
    *out = {};
    const std::string_view eff = tableStyleId.empty() ? std::string_view(defaultTableStyleId_) : tableStyleId;
    if (eff.empty()) return;

    auto applyRegion = [&](TableCondRegion r) {
        TableCondStyle cond;
        collectTableCondChain(eff, 0, r, &cond);
        applyCondToCell(*out, cond);
    };

    const bool hasFirstRow = (tblLook & kTblLookFirstRow) != 0u;
    const bool hasLastRow = (tblLook & kTblLookLastRow) != 0u;
    const bool hasFirstCol = (tblLook & kTblLookFirstCol) != 0u;
    const bool hasLastCol = (tblLook & kTblLookLastCol) != 0u;
    const bool hasHBand = (tblLook & kTblLookNoHBand) == 0u;
    const bool hasVBand = (tblLook & kTblLookNoVBand) == 0u;

    const bool isFirstRow = hasFirstRow && (row == 0u);
    const bool isLastRow = hasLastRow && rowCount > 1u && (row + 1u == rowCount);
    const bool isFirstCol = hasFirstCol && (col == 0u);
    const bool isLastCol = hasLastCol && colCount > 1u && (col + 1u == colCount);

    // 按 OOXML 表格条件优先级自低到高叠加：列条纹 -> 行条纹 -> 首末列 -> 首末行
    if (hasVBand && !isFirstCol && !isLastCol) {
        const size_t bandCol = hasFirstCol ? (col - 1u) : col;
        applyRegion((bandCol % 2u == 0u) ? TableCondRegion::Band1Vert : TableCondRegion::Band2Vert);
    }
    if (hasHBand && !isFirstRow && !isLastRow) {
        const size_t bandRow = hasFirstRow ? (row - 1u) : row;
        applyRegion((bandRow % 2u == 0u) ? TableCondRegion::Band1Horz : TableCondRegion::Band2Horz);
    }
    if (isFirstCol) applyRegion(TableCondRegion::FirstCol);
    if (isLastCol) applyRegion(TableCondRegion::LastCol);
    if (isFirstRow) applyRegion(TableCondRegion::FirstRow);
    if (isLastRow) applyRegion(TableCondRegion::LastRow);
}

}  // namespace el::docx
