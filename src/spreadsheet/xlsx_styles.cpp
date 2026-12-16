// OOXML 主题色板、64 色调色板、HLS tint、cellStyleXfs 继承与 styles.xml 解析实现。
#include "xlsx_styles.h"

#include "utf.h"
#include "xml_cursor.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace el::spreadsheet::detail {
namespace {

constexpr uint32_t kIndexedPalette[64] = {
    0xFF000000u, 0xFFFFFFFFu, 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFF00u, 0xFFFF00FFu, 0xFF00FFFFu,
    0xFF000000u, 0xFFFFFFFFu, 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFF00u, 0xFFFF00FFu, 0xFF00FFFFu,
    0xFF800000u, 0xFF008000u, 0xFF000080u, 0xFF808000u, 0xFF800080u, 0xFF008080u, 0xFFC0C0C0u, 0xFF808080u,
    0xFF9999FFu, 0xFF993366u, 0xFFFFFFCCu, 0xFFCCFFFFu, 0xFF660066u, 0xFFFF8080u, 0xFF0066CCu, 0xFFCCCCFFu,
    0xFF000080u, 0xFFFF00FFu, 0xFFFFFF00u, 0xFF00FFFFu, 0xFF800080u, 0xFF800000u, 0xFF008080u, 0xFF0000FFu,
    0xFF00CCFFu, 0xFFCCFFFFu, 0xFFCCFFCCu, 0xFFFFFF99u, 0xFF99CCFFu, 0xFFFF99CCu, 0xFFCC99FFu, 0xFFFFCC99u,
    0xFF3366FFu, 0xFF33CCCCu, 0xFF99CC00u, 0xFFFFCC00u, 0xFFFF9900u, 0xFFFF6600u, 0xFF666699u, 0xFF969696u,
    0xFF003366u, 0xFF339966u, 0xFF003300u, 0xFF333300u, 0xFF993300u, 0xFF993366u, 0xFF333399u, 0xFF333333u,
};

constexpr std::array<uint32_t, 12> kDefaultThemeColors = {
    0xFFFFFFFFu,  // 0: lt1
    0xFF000000u,  // 1: dk1
    0xFFE7E6E6u,  // 2: lt2
    0xFF44546Au,  // 3: dk2
    0xFF4472C4u,  // 4: accent1
    0xFFED7D31u,  // 5: accent2
    0xFFA5A5A5u,  // 6: accent3
    0xFFFFC000u,  // 7: accent4
    0xFF5B9BD5u,  // 8: accent5
    0xFF70AD47u,  // 9: accent6
    0xFF0563C1u,  // 10: hlink
    0xFF954F72u,  // 11: folHlink
};

bool parseHexColor(std::string_view hex, uint32_t* outArgb) noexcept {
    if (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() != 6u && hex.size() != 8u) return false;
    uint32_t v = 0;
    for (char c : hex) {
        uint32_t d = 0;
        if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(10 + c - 'a');
        else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(10 + c - 'A');
        else return false;
        v = (v << 4) | d;
    }
    if (hex.size() == 6u) {
        *outArgb = 0xFF000000u | v;
    } else {
        const uint32_t a = (v >> 24) & 0xFFu;
        *outArgb = (a == 0u ? 0xFF000000u : (a << 24)) | (v & 0x00FFFFFFu);
    }
    return true;
}

int parseIntOr(std::string_view s, int fallback) noexcept {
    if (s.empty()) return fallback;
    int v = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return (ec == std::errc{} && ptr == s.data() + s.size()) ? v : fallback;
}

double parseDoubleOr(std::string_view s, double fallback) noexcept {
    if (s.empty()) return fallback;
    double v = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return (ec == std::errc{} && ptr == s.data() + s.size()) ? v : fallback;
}

bool isAttrTrue(std::string_view val, bool defaultWhenEmpty = true) noexcept {
    if (val.empty()) return defaultWhenEmpty;
    return val != "0" && val != "false" && val != "FALSE";
}

BorderStyle mapBorderStyle(std::string_view s) noexcept {
    if (s.empty() || s == "none") return BorderStyle::None;
    if (s == "hair") return BorderStyle::Hair;
    if (s == "thin") return BorderStyle::Thin;
    if (s == "medium") return BorderStyle::Medium;
    if (s == "thick") return BorderStyle::Thick;
    if (s == "double") return BorderStyle::Double;
    if (s == "dotted") return BorderStyle::Dotted;
    if (s == "dashed" || s == "dashDot" || s == "dashDotDot" || s == "mediumDashed" ||
        s == "mediumDashDot" || s == "mediumDashDotDot" || s == "slantDashDot") {
        return BorderStyle::Dashed;
    }
    return BorderStyle::Thin;
}

HAlign mapHAlign(std::string_view s) noexcept {
    if (s == "left") return HAlign::Left;
    if (s == "center" || s == "centerContinuous") return HAlign::Center;
    if (s == "right") return HAlign::Right;
    if (s == "fill") return HAlign::Fill;
    if (s == "justify" || s == "distributed") return HAlign::Justify;
    return HAlign::Auto;
}

VAlign mapVAlign(std::string_view s) noexcept {
    if (s == "top") return VAlign::Top;
    if (s == "center" || s == "distributed" || s == "justify") return VAlign::Middle;
    return VAlign::Bottom;
}

int themeSlotIndex(std::string_view tagName) noexcept {
    if (tagName == "lt1") return 0;
    if (tagName == "dk1") return 1;
    if (tagName == "lt2") return 2;
    if (tagName == "dk2") return 3;
    if (tagName == "accent1") return 4;
    if (tagName == "accent2") return 5;
    if (tagName == "accent3") return 6;
    if (tagName == "accent4") return 7;
    if (tagName == "accent5") return 8;
    if (tagName == "accent6") return 9;
    if (tagName == "hlink") return 10;
    if (tagName == "folHlink") return 11;
    return -1;
}

struct XfRaw {
    int fontId = 0;
    int fillId = 0;
    int borderId = 0;
    int numFmtId = 0;
    int xfId = -1;
    bool hasFontId = false;
    bool hasFillId = false;
    bool hasBorderId = false;
    bool hasNumFmtId = false;
    bool applyFont = true;
    bool applyFill = true;
    bool applyBorder = true;
    bool applyNumFmt = true;
    bool applyAlignment = true;
    bool hasAlignment = false;
    bool hasHAlign = false;
    bool hasVAlign = false;
    bool hasWrap = false;
    bool hasIndent = false;
    bool hasRot = false;
    HAlign hAlign = HAlign::Auto;
    VAlign vAlign = VAlign::Bottom;
    bool wrapText = false;
    uint8_t indent = 0;
    int16_t textRotation = 0;
};

XfRaw parseXfElement(XmlCursor& cur, const XmlToken& openTok) {
    XfRaw xf;
    std::string_view raw;
    if (readXmlAttrRaw(openTok.rawAttrs, "fontId", &raw)) { xf.hasFontId = true; xf.fontId = parseIntOr(raw, 0); }
    if (readXmlAttrRaw(openTok.rawAttrs, "fillId", &raw)) { xf.hasFillId = true; xf.fillId = parseIntOr(raw, 0); }
    if (readXmlAttrRaw(openTok.rawAttrs, "borderId", &raw)) { xf.hasBorderId = true; xf.borderId = parseIntOr(raw, 0); }
    if (readXmlAttrRaw(openTok.rawAttrs, "numFmtId", &raw)) { xf.hasNumFmtId = true; xf.numFmtId = parseIntOr(raw, 0); }
    if (readXmlAttrRaw(openTok.rawAttrs, "xfId", &raw)) { xf.xfId = parseIntOr(raw, -1); }
    if (readXmlAttrRaw(openTok.rawAttrs, "applyFont", &raw)) xf.applyFont = isAttrTrue(raw, true);
    if (readXmlAttrRaw(openTok.rawAttrs, "applyFill", &raw)) xf.applyFill = isAttrTrue(raw, true);
    if (readXmlAttrRaw(openTok.rawAttrs, "applyBorder", &raw)) xf.applyBorder = isAttrTrue(raw, true);
    if (readXmlAttrRaw(openTok.rawAttrs, "applyNumberFormat", &raw)) xf.applyNumFmt = isAttrTrue(raw, true);
    if (readXmlAttrRaw(openTok.rawAttrs, "applyAlignment", &raw)) xf.applyAlignment = isAttrTrue(raw, true);

    if (openTok.kind == XmlEventKind::StartTag) {
        XmlToken tok;
        while (cur.next(&tok)) {
            if (tok.kind == XmlEventKind::EndTag && tok.name == "xf") break;
            if ((tok.kind == XmlEventKind::EmptyTag || tok.kind == XmlEventKind::StartTag) &&
                tok.name == "alignment") {
                xf.hasAlignment = true;
                if (readXmlAttrRaw(tok.rawAttrs, "horizontal", &raw) && !raw.empty()) {
                    xf.hasHAlign = true;
                    xf.hAlign = mapHAlign(raw);
                }
                if (readXmlAttrRaw(tok.rawAttrs, "vertical", &raw) && !raw.empty()) {
                    xf.hasVAlign = true;
                    xf.vAlign = mapVAlign(raw);
                }
                if (readXmlAttrRaw(tok.rawAttrs, "wrapText", &raw) && !raw.empty()) {
                    xf.hasWrap = true;
                    xf.wrapText = isAttrTrue(raw, false);
                }
                if (readXmlAttrRaw(tok.rawAttrs, "indent", &raw) && !raw.empty()) {
                    xf.hasIndent = true;
                    xf.indent = static_cast<uint8_t>(std::clamp(parseIntOr(raw, 0), 0, 15));
                }
                if (readXmlAttrRaw(tok.rawAttrs, "textRotation", &raw) && !raw.empty()) {
                    xf.hasRot = true;
                    const int rot = parseIntOr(raw, 0);
                    if (rot == 255) xf.textRotation = 255;
                    else if (rot >= 1 && rot <= 90) xf.textRotation = static_cast<int16_t>(rot);
                    else if (rot >= 91 && rot <= 180) xf.textRotation = static_cast<int16_t>(-(rot - 90));
                }
            }
        }
    }
    return xf;
}

}  // namespace

XlsxStyleContext::XlsxStyleContext() : themeColors(kDefaultThemeColors) {}

uint32_t applyColorTint(uint32_t argb, double tint) noexcept {
    if (std::fabs(tint) < 1e-6) return argb;
    tint = std::clamp(tint, -1.0, 1.0);
    const double r = static_cast<double>((argb >> 16) & 0xFFu) / 255.0;
    const double g = static_cast<double>((argb >> 8) & 0xFFu) / 255.0;
    const double b = static_cast<double>(argb & 0xFFu) / 255.0;
    const double maxc = std::max({ r, g, b });
    const double minc = std::min({ r, g, b });
    const double d = maxc - minc;

    double h = 0.0, s = 0.0;
    double l = (maxc + minc) * 0.5;
    if (d > 1e-9) {
        s = (l > 0.5) ? (d / (2.0 - maxc - minc)) : (d / (maxc + minc));
        if (maxc == r) h = (g - b) / d + (g < b ? 6.0 : 0.0);
        else if (maxc == g) h = (b - r) / d + 2.0;
        else h = (r - g) / d + 4.0;
        h /= 6.0;
    }

    l = (tint < 0.0) ? (l * (1.0 + tint)) : (l * (1.0 - tint) + tint);
    l = std::clamp(l, 0.0, 1.0);

    auto hue2rgb = [](double p, double q, double t) {
        if (t < 0.0) t += 1.0;
        if (t > 1.0) t -= 1.0;
        if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
        if (t < 0.5) return q;
        if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        return p;
    };
    double nr = l, ng = l, nb = l;
    if (s > 1e-9) {
        const double q = (l < 0.5) ? (l * (1.0 + s)) : (l + s - l * s);
        const double p = 2.0 * l - q;
        nr = hue2rgb(p, q, h + 1.0 / 3.0);
        ng = hue2rgb(p, q, h);
        nb = hue2rgb(p, q, h - 1.0 / 3.0);
    }
    const auto toByte = [](double v) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(std::lround(v * 255.0), 0l, 255l));
    };
    return (argb & 0xFF000000u) | (toByte(nr) << 16) | (toByte(ng) << 8) | toByte(nb);
}

uint32_t XlsxStyleContext::resolveColorAttrs(std::string_view rawAttrs) const noexcept {
    if (rawAttrs.empty()) return 0;
    uint32_t base = 0;
    std::string val;
    if (readXmlAttr(rawAttrs, "rgb", &val) && parseHexColor(val, &base)) {
        // 已直接获得 ARGB
    } else if (readXmlAttr(rawAttrs, "theme", &val)) {
        const int idx = parseIntOr(val, -1);
        if (idx >= 0 && idx < static_cast<int>(themeColors.size())) {
            base = themeColors[static_cast<size_t>(idx)];
        }
    } else if (readXmlAttr(rawAttrs, "indexed", &val)) {
        const int idx = parseIntOr(val, -1);
        if (idx >= 0 && idx < 64) base = kIndexedPalette[idx];
    }
    if (base == 0) return 0;
    if (readXmlAttr(rawAttrs, "tint", &val)) {
        const double tint = parseDoubleOr(val, 0.0);
        if (std::fabs(tint) > 1e-6) base = applyColorTint(base, tint);
    }
    return base;
}

std::string_view XlsxStyleContext::findCustomNumFmt(int numFmtId) const noexcept {
    auto it = customNumFmts.find(numFmtId);
    return it == customNumFmts.end() ? std::string_view{} : std::string_view(it->second);
}

RichFontOverride parseFontSubtree(XmlCursor& cur, std::string_view endTag, const XlsxStyleContext& ctx) {
    RichFontOverride f;
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::EndTag && tok.name == endTag) break;
        if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;

        if (tok.name == "b") {
            f.bold = isAttrTrue(getXmlAttr(tok.rawAttrs, "val"), true);
        } else if (tok.name == "i") {
            f.italic = isAttrTrue(getXmlAttr(tok.rawAttrs, "val"), true);
        } else if (tok.name == "strike") {
            f.strike = isAttrTrue(getXmlAttr(tok.rawAttrs, "val"), true);
        } else if (tok.name == "u") {
            const std::string v = getXmlAttr(tok.rawAttrs, "val");
            if (v == "none") f.underline = UnderlineStyle::None;
            else if (v == "double" || v == "doubleAccounting") f.underline = UnderlineStyle::Double;
            else f.underline = UnderlineStyle::Single;
        } else if (tok.name == "sz") {
            const double pt = parseDoubleOr(getXmlAttr(tok.rawAttrs, "val"), 0.0);
            if (pt > 0.0) f.sizePt = static_cast<float>(pt);
        } else if (tok.name == "name" || tok.name == "rFont") {
            const std::string fam = getXmlAttr(tok.rawAttrs, "val");
            if (!fam.empty()) f.family = el::detail::utf8ToWide(fam);
        } else if (tok.name == "color") {
            f.colorArgb = ctx.resolveColorAttrs(tok.rawAttrs);
        }
    }
    return f;
}

void parseThemeXml(std::string_view xml, XlsxStyleContext* ctx) {
    if (!ctx || xml.empty()) return;
    XmlCursor cur(xml);
    XmlToken tok;
    bool inClrScheme = false;
    int activeSlot = -1;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::StartTag && tok.name == "clrScheme") {
            inClrScheme = true;
            continue;
        }
        if (tok.kind == XmlEventKind::EndTag && tok.name == "clrScheme") {
            inClrScheme = false;
            activeSlot = -1;
            continue;
        }
        if (!inClrScheme) continue;

        if (tok.kind == XmlEventKind::StartTag) {
            const int slot = themeSlotIndex(tok.name);
            if (slot >= 0) { activeSlot = slot; continue; }
        } else if (tok.kind == XmlEventKind::EndTag) {
            if (themeSlotIndex(tok.name) == activeSlot) { activeSlot = -1; continue; }
        }
        if (activeSlot >= 0 && (tok.kind == XmlEventKind::EmptyTag || tok.kind == XmlEventKind::StartTag)) {
            uint32_t col = 0;
            if (tok.name == "srgbClr" && parseHexColor(getXmlAttr(tok.rawAttrs, "val"), &col)) {
                ctx->themeColors[static_cast<size_t>(activeSlot)] = col;
            } else if (tok.name == "sysClr" && parseHexColor(getXmlAttr(tok.rawAttrs, "lastClr"), &col)) {
                ctx->themeColors[static_cast<size_t>(activeSlot)] = col;
            }
        }
    }
}

void parseStylesXml(std::string_view xml, XlsxStyleContext* ctx, StyleTable* styles) {
    if (!ctx || !styles || xml.empty()) return;

    std::vector<CellFont> fonts;
    std::vector<uint32_t> fills;
    std::vector<CellBorder> borders;
    std::vector<XfRaw> styleXfs;
    std::vector<XfRaw> rawCellXfs;

    XmlCursor cur(xml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag) continue;

        if (tok.name == "numFmts") {
            while (cur.next(&tok)) {
                if (tok.kind == XmlEventKind::EndTag && tok.name == "numFmts") break;
                if ((tok.kind == XmlEventKind::EmptyTag || tok.kind == XmlEventKind::StartTag) &&
                    tok.name == "numFmt") {
                    const int id = parseIntOr(getXmlAttr(tok.rawAttrs, "numFmtId"), -1);
                    std::string code = getXmlAttr(tok.rawAttrs, "formatCode");
                    if (id >= 0 && !code.empty()) ctx->customNumFmts[id] = std::move(code);
                }
            }
        } else if (tok.name == "fonts") {
            while (cur.next(&tok)) {
                if (tok.kind == XmlEventKind::EndTag && tok.name == "fonts") break;
                if (tok.kind == XmlEventKind::EmptyTag && tok.name == "font") {
                    fonts.emplace_back();
                } else if (tok.kind == XmlEventKind::StartTag && tok.name == "font") {
                    const RichFontOverride ov = parseFontSubtree(cur, "font", *ctx);
                    fonts.push_back(ov.applyTo(CellFont{}));
                }
            }
        } else if (tok.name == "fills") {
            while (cur.next(&tok)) {
                if (tok.kind == XmlEventKind::EndTag && tok.name == "fills") break;
                if (tok.kind == XmlEventKind::EmptyTag && tok.name == "fill") {
                    fills.push_back(0u);
                } else if (tok.kind == XmlEventKind::StartTag && tok.name == "fill") {
                    uint32_t fillArgb = 0;
                    std::string patType;
                    uint32_t fgCol = 0;
                    uint32_t bgCol = 0;
                    uint32_t gradCol = 0;
                    bool inGradient = false;
                    while (cur.next(&tok)) {
                        if (tok.kind == XmlEventKind::EndTag && tok.name == "fill") break;
                        if (tok.kind == XmlEventKind::EndTag && tok.name == "gradientFill") {
                            inGradient = false;
                            continue;
                        }
                        if (tok.kind == XmlEventKind::StartTag || tok.kind == XmlEventKind::EmptyTag) {
                            if (tok.name == "patternFill") {
                                patType = getXmlAttr(tok.rawAttrs, "patternType");
                            } else if (tok.name == "gradientFill") {
                                inGradient = true;
                            } else if (tok.name == "fgColor") {
                                fgCol = ctx->resolveColorAttrs(tok.rawAttrs);
                            } else if (tok.name == "bgColor") {
                                bgCol = ctx->resolveColorAttrs(tok.rawAttrs);
                            } else if (inGradient && tok.name == "color" && gradCol == 0) {
                                // 渐变填充取首个有效 stop 颜色作近似实底，避免白字白底丢失
                                gradCol = ctx->resolveColorAttrs(tok.rawAttrs);
                            }
                        }
                    }
                    if (patType == "solid") fillArgb = (fgCol != 0) ? fgCol : bgCol;
                    else if (patType == "gray125") fillArgb = 0xFFECEFF4u;
                    else if (patType == "gray0625") fillArgb = 0xFFF5F7FAu;
                    else if (gradCol != 0) fillArgb = gradCol;
                    fills.push_back(fillArgb);
                }
            }
        } else if (tok.name == "borders") {
            while (cur.next(&tok)) {
                if (tok.kind == XmlEventKind::EndTag && tok.name == "borders") break;
                if (tok.kind == XmlEventKind::EmptyTag && tok.name == "border") {
                    borders.emplace_back();
                } else if (tok.kind == XmlEventKind::StartTag && tok.name == "border") {
                    CellBorder bd;
                    BorderEdge* activeEdge = nullptr;
                    while (cur.next(&tok)) {
                        if (tok.kind == XmlEventKind::EndTag && tok.name == "border") break;
                        if (tok.kind == XmlEventKind::StartTag || tok.kind == XmlEventKind::EmptyTag) {
                            BorderEdge* target = nullptr;
                            if (tok.name == "left" || tok.name == "start") target = &bd.left;
                            else if (tok.name == "right" || tok.name == "end") target = &bd.right;
                            else if (tok.name == "top") target = &bd.top;
                            else if (tok.name == "bottom") target = &bd.bottom;
                            if (target) {
                                target->style = mapBorderStyle(getXmlAttr(tok.rawAttrs, "style"));
                                activeEdge = (tok.kind == XmlEventKind::StartTag) ? target : nullptr;
                            } else if (tok.name == "color" && activeEdge) {
                                activeEdge->argb = ctx->resolveColorAttrs(tok.rawAttrs);
                            }
                        } else if (tok.kind == XmlEventKind::EndTag) {
                            if (tok.name == "left" || tok.name == "start" || tok.name == "right" ||
                                tok.name == "end" || tok.name == "top" || tok.name == "bottom") {
                                activeEdge = nullptr;
                            }
                        }
                    }
                    borders.push_back(bd);
                }
            }
        } else if (tok.name == "cellStyleXfs") {
            while (cur.next(&tok)) {
                if (tok.kind == XmlEventKind::EndTag && tok.name == "cellStyleXfs") break;
                if ((tok.kind == XmlEventKind::EmptyTag || tok.kind == XmlEventKind::StartTag) &&
                    tok.name == "xf") {
                    styleXfs.push_back(parseXfElement(cur, tok));
                }
            }
        } else if (tok.name == "cellXfs") {
            while (cur.next(&tok)) {
                if (tok.kind == XmlEventKind::EndTag && tok.name == "cellXfs") break;
                if ((tok.kind == XmlEventKind::EmptyTag || tok.kind == XmlEventKind::StartTag) &&
                    tok.name == "xf") {
                    rawCellXfs.push_back(parseXfElement(cur, tok));
                }
            }
        }
    }

    // 结合 cellStyleXfs 基底与 apply* 标志按字段合成最终 cellXfs 享元样式表
    ctx->cellXfs.reserve(rawCellXfs.size());
    for (const XfRaw& cxf : rawCellXfs) {
        const XfRaw* base = (cxf.xfId >= 0 && static_cast<size_t>(cxf.xfId) < styleXfs.size())
                                ? &styleXfs[static_cast<size_t>(cxf.xfId)]
                                : nullptr;
        const int fontId = (cxf.applyFont && cxf.hasFontId) ? cxf.fontId : (base ? base->fontId : 0);
        const int fillId = (cxf.applyFill && cxf.hasFillId) ? cxf.fillId : (base ? base->fillId : 0);
        const int borderId = (cxf.applyBorder && cxf.hasBorderId) ? cxf.borderId : (base ? base->borderId : 0);
        const int numFmtId = (cxf.applyNumFmt && cxf.hasNumFmtId) ? cxf.numFmtId : (base ? base->numFmtId : 0);

        CellStyle st;
        if (fontId >= 0 && static_cast<size_t>(fontId) < fonts.size()) st.font = fonts[static_cast<size_t>(fontId)];
        if (fillId >= 0 && static_cast<size_t>(fillId) < fills.size()) st.bgArgb = fills[static_cast<size_t>(fillId)];
        if (borderId >= 0 && static_cast<size_t>(borderId) < borders.size()) st.border = borders[static_cast<size_t>(borderId)];
        const std::string_view fmtCode = ctx->findCustomNumFmt(numFmtId);
        if (!fmtCode.empty()) st.numFmtCode = el::detail::utf8ToWide(fmtCode);

        // 先继承基底对齐字段，再按 applyAlignment 逐字段覆写
        if (base && base->hasAlignment) {
            if (base->hasHAlign) st.hAlign = base->hAlign;
            if (base->hasVAlign) st.vAlign = base->vAlign;
            if (base->hasWrap) st.wrapText = base->wrapText;
            if (base->hasIndent) st.indent = base->indent;
            if (base->hasRot) st.textRotation = base->textRotation;
        }
        if (cxf.applyAlignment && cxf.hasAlignment) {
            if (cxf.hasHAlign) st.hAlign = cxf.hAlign;
            if (cxf.hasVAlign) st.vAlign = cxf.vAlign;
            if (cxf.hasWrap) st.wrapText = cxf.wrapText;
            if (cxf.hasIndent) st.indent = cxf.indent;
            if (cxf.hasRot) st.textRotation = cxf.textRotation;
        }

        XfEntry entry;
        entry.styleId = styles->intern(std::move(st));
        entry.numFmtId = numFmtId;
        ctx->cellXfs.push_back(entry);
    }
}

}  // namespace el::spreadsheet::detail
