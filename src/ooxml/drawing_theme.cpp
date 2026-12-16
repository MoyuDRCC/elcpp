// DrawingML 公共主题色板、字体方案与颜色变换实现。
#include "drawing_theme.h"

#include "utf.h"
#include "xml_cursor.h"

#include <algorithm>
#include <cmath>

namespace el::ooxml {
namespace {

constexpr std::array<uint32_t, 12> kOfficeDefaultThemeColors = {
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

int slotIndexForName(std::string_view name) noexcept {
    if (name == "lt1" || name == "bg1") return 0;
    if (name == "dk1" || name == "tx1") return 1;
    if (name == "lt2" || name == "bg2") return 2;
    if (name == "dk2" || name == "tx2") return 3;
    if (name == "accent1") return 4;
    if (name == "accent2") return 5;
    if (name == "accent3") return 6;
    if (name == "accent4") return 7;
    if (name == "accent5") return 8;
    if (name == "accent6") return 9;
    if (name == "hlink") return 10;
    if (name == "folHlink") return 11;
    return -1;
}

void rgbToHls(uint32_t argb, double& h, double& l, double& s) noexcept {
    const double r = static_cast<double>((argb >> 16) & 0xFFu) / 255.0;
    const double g = static_cast<double>((argb >> 8) & 0xFFu) / 255.0;
    const double b = static_cast<double>(argb & 0xFFu) / 255.0;
    const double mx = std::max({ r, g, b });
    const double mn = std::min({ r, g, b });
    l = (mx + mn) * 0.5;
    if (mx == mn) {
        h = 0.0;
        s = 0.0;
    } else {
        const double d = mx - mn;
        s = (l > 0.5) ? (d / (2.0 - mx - mn)) : (d / (mx + mn));
        if (mx == r) h = (g - b) / d + (g < b ? 6.0 : 0.0);
        else if (mx == g) h = (b - r) / d + 2.0;
        else h = (r - g) / d + 4.0;
        h /= 6.0;
    }
}

uint32_t hlsToRgb(uint32_t alphaByte, double h, double l, double s) noexcept {
    auto hue2rgb = [](double p, double q, double t) {
        if (t < 0.0) t += 1.0;
        if (t > 1.0) t -= 1.0;
        if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
        if (t < 0.5) return q;
        if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        return p;
    };
    double nr = l, ng = l, nb = l;
    if (s > 1e-6) {
        const double q = (l < 0.5) ? (l * (1.0 + s)) : (l + s - l * s);
        const double p = 2.0 * l - q;
        nr = hue2rgb(p, q, h + 1.0 / 3.0);
        ng = hue2rgb(p, q, h);
        nb = hue2rgb(p, q, h - 1.0 / 3.0);
    }
    const auto toByte = [](double v) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(std::lround(v * 255.0), 0l, 255l));
    };
    return (alphaByte << 24) | (toByte(nr) << 16) | (toByte(ng) << 8) | toByte(nb);
}

}  // namespace

ThemePalette::ThemePalette() : colors(kOfficeDefaultThemeColors) {}

bool parseHexRgbColor(std::string_view hex, uint32_t* outArgb) noexcept {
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
        // 8 位十六进制保留显式 alpha（含 00 全透明），不再强改不透明
        *outArgb = v;
    }
    return true;
}

bool parsePresetColor(std::string_view name, uint32_t* outArgb) noexcept {
    struct Entry {
        const char* k;
        uint32_t v;
    };
    static constexpr Entry kPresets[] = {
        { "black", 0xFF000000u },          { "white", 0xFFFFFFFFu },
        { "red", 0xFFFF0000u },            { "green", 0xFF008000u },
        { "lime", 0xFF00FF00u },           { "blue", 0xFF0000FFu },
        { "yellow", 0xFFFFFF00u },         { "cyan", 0xFF00FFFFu },
        { "aqua", 0xFF00FFFFu },           { "magenta", 0xFFFF00FFu },
        { "fuchsia", 0xFFFF00FFu },        { "gray", 0xFF808080u },
        { "grey", 0xFF808080u },           { "dkGray", 0xFFA9A9A9u },
        { "darkGray", 0xFFA9A9A9u },       { "ltGray", 0xFFD3D3D3u },
        { "lightGray", 0xFFD3D3D3u },      { "silver", 0xFFC0C0C0u },
        { "dimGray", 0xFF696969u },        { "orange", 0xFFFFA500u },
        { "darkOrange", 0xFFFF8C00u },     { "gold", 0xFFFFD700u },
        { "purple", 0xFF800080u },         { "violet", 0xFFEE82EEu },
        { "indigo", 0xFF4B0082u },         { "navy", 0xFF000080u },
        { "darkBlue", 0xFF00008Bu },       { "dkBlue", 0xFF00008Bu },
        { "royalBlue", 0xFF4169E1u },      { "cornflowerBlue", 0xFF6495EDu },
        { "steelBlue", 0xFF4682B4u },      { "skyBlue", 0xFF87CEEBu },
        { "lightBlue", 0xFFADD8E6u },      { "teal", 0xFF008080u },
        { "darkCyan", 0xFF008B8Bu },       { "dkCyan", 0xFF008B8Bu },
        { "darkGreen", 0xFF006400u },      { "dkGreen", 0xFF006400u },
        { "forestGreen", 0xFF228B22u },    { "seaGreen", 0xFF2E8B57u },
        { "lightGreen", 0xFF90EE90u },     { "olive", 0xFF808000u },
        { "maroon", 0xFF800000u },         { "darkRed", 0xFF8B0000u },
        { "dkRed", 0xFF8B0000u },          { "crimson", 0xFFDC143Cu },
        { "coral", 0xFFFF7F50u },          { "tomato", 0xFFFF6347u },
        { "pink", 0xFFFFC0CBu },           { "hotPink", 0xFFFF69B4u },
        { "brown", 0xFFA52A2Au },          { "chocolate", 0xFFD2691Eu },
        { "tan", 0xFFD2B48Cu },            { "beige", 0xFFF5F5DCu },
        { "ivory", 0xFFFFFFF0u },          { "slateGray", 0xFF708090u },
        { "darkSlateGray", 0xFF2F4F4Fu },  { "whiteSmoke", 0xFFF5F5F5u },
    };
    for (const auto& e : kPresets) {
        if (name == e.k) {
            *outArgb = e.v;
            return true;
        }
    }
    return false;
}

uint32_t resolveSchemeColor(std::string_view schemeName,
                            const ThemePalette& theme,
                            const ColorAliasMap* clrMap,
                            uint32_t phClr) noexcept {
    if (schemeName == "phClr") return phClr != 0 ? phClr : theme.colors[4];
    std::string_view resolved = schemeName;
    if (clrMap) {
        // 透明哈希 find(string_view) 零堆分配，严格保证 noexcept
        if (auto it = clrMap->find(schemeName); it != clrMap->end()) {
            resolved = it->second;
        }
    }
    const int idx = slotIndexForName(resolved);
    return (idx >= 0 && idx < 12) ? theme.colors[static_cast<size_t>(idx)] : 0u;
}

uint32_t applyColorTint(uint32_t argb, double tint) noexcept {
    if (argb == 0 || std::fabs(tint) < 1e-6) return argb;
    double h = 0.0, l = 0.0, s = 0.0;
    rgbToHls(argb, h, l, s);
    if (tint < 0.0) l = l * (1.0 + tint);
    else l = l * (1.0 - tint) + tint;
    l = std::clamp(l, 0.0, 1.0);
    return hlsToRgb((argb >> 24) & 0xFFu, h, l, s);
}

uint32_t applyDrawingTint(uint32_t argb, double tintRatio) noexcept {
    if (argb == 0) return 0u;
    const double f = std::clamp(tintRatio, 0.0, 1.0);
    auto mixWhite = [f](uint32_t ch) -> uint32_t {
        const double v = static_cast<double>(ch) * f + 255.0 * (1.0 - f);
        return static_cast<uint32_t>(std::clamp(std::lround(v), 0l, 255l));
    };
    return (argb & 0xFF000000u) | (mixWhite((argb >> 16) & 0xFFu) << 16) |
           (mixWhite((argb >> 8) & 0xFFu) << 8) | mixWhite(argb & 0xFFu);
}

uint32_t applyColorShade(uint32_t argb, double shade) noexcept {
    if (argb == 0) return 0u;
    const double f = std::clamp(shade, 0.0, 1.0);
    const auto scaleCh = [f](uint32_t ch) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(std::lround(static_cast<double>(ch) * f), 0l, 255l));
    };
    return (argb & 0xFF000000u) | (scaleCh((argb >> 16) & 0xFFu) << 16) |
           (scaleCh((argb >> 8) & 0xFFu) << 8) | scaleCh(argb & 0xFFu);
}

uint32_t applyColorLumModOff(uint32_t argb, double lumMod, double lumOff) noexcept {
    if (argb == 0) return 0u;
    double h = 0.0, l = 0.0, s = 0.0;
    rgbToHls(argb, h, l, s);
    l = std::clamp(l * lumMod + lumOff, 0.0, 1.0);
    return hlsToRgb((argb >> 24) & 0xFFu, h, l, s);
}

uint32_t applyColorSatModOff(uint32_t argb, double satMod, double satOff) noexcept {
    if (argb == 0) return 0u;
    double h = 0.0, l = 0.0, s = 0.0;
    rgbToHls(argb, h, l, s);
    s = std::clamp(s * satMod + satOff, 0.0, 1.0);
    return hlsToRgb((argb >> 24) & 0xFFu, h, l, s);
}

uint32_t applyColorHueMod(uint32_t argb, double hueMod) noexcept {
    if (argb == 0) return 0u;
    double h = 0.0, l = 0.0, s = 0.0;
    rgbToHls(argb, h, l, s);
    // rgbToHls / hlsToRgb 色相均归一化在 [0.0, 1.0)
    h = std::fmod(h * hueMod, 1.0);
    if (h < 0.0) h += 1.0;
    return hlsToRgb((argb >> 24) & 0xFFu, h, l, s);
}

uint32_t applyColorAlpha(uint32_t argb, double alphaRatio) noexcept {
    if (argb == 0) return 0u;
    const uint32_t newA = static_cast<uint32_t>(
        std::clamp(std::lround(255.0 * std::clamp(alphaRatio, 0.0, 1.0)), 0l, 255l));
    return (newA << 24) | (argb & 0x00FFFFFFu);
}

void parseThemeXml(std::string_view xml, ThemePalette* out) {
    if (!out) return;
    XmlCursor cur(xml);
    XmlToken tok;
    bool inThemeElements = false;
    bool inClrScheme = false;
    bool parsedPrimaryClrScheme = false;
    int activeSlot = -1;
    bool inMajorFont = false;
    bool inMinorFont = false;
    bool majorEaExplicit = false;
    bool minorEaExplicit = false;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::StartTag) {
            if (tok.name == "themeElements") {
                inThemeElements = true;
            } else if (tok.name == "clrScheme" && inThemeElements && !parsedPrimaryClrScheme) {
                inClrScheme = true;
            } else if (inClrScheme) {
                if (const int slot = slotIndexForName(tok.name); slot >= 0) {
                    activeSlot = slot;
                }
            } else if (inThemeElements && tok.name == "majorFont") {
                inMajorFont = true;
            } else if (inThemeElements && tok.name == "minorFont") {
                inMinorFont = true;
            } else if (inThemeElements && (tok.name == "fillStyleLst" || tok.name == "bgFillStyleLst")) {
                auto& dstList = (tok.name == "fillStyleLst") ? out->fillStyles : out->bgFillStyles;
                dstList.clear();
                forEachXmlChild(cur, tok.name, [&](const XmlToken& ft, bool fEmpty) {
                    ThemeFillStyleDef def;
                    if (ft.name == "solidFill" && !fEmpty) {
                        def.kind = ThemeFillStyleDef::Kind::Solid;
                        forEachXmlChild(cur, "solidFill", [&](const XmlToken& ct, bool cEmpty) {
                            if (ct.name == "schemeClr") {
                                std::string_view sv;
                                if (readXmlAttrRaw(ct.rawAttrs, "val", &sv) && sv == "phClr") def.usesPhClr = true;
                            }
                            if (ct.name == "srgbClr" || ct.name == "schemeClr" || ct.name == "prstClr" || ct.name == "sysClr") {
                                def.colorArgb = parseDrawingColorToken(cur, ct.name, ct.rawAttrs, cEmpty, *out);
                                return true;
                            }
                            return false;
                        });
                        dstList.push_back(std::move(def));
                        return true;
                    }
                    if (ft.name == "gradFill" && !fEmpty) {
                        def.kind = ThemeFillStyleDef::Kind::LinearGradient;
                        forEachXmlChild(cur, "gradFill", [&](const XmlToken& gt, bool gEmpty) {
                            if (gt.name == "gsLst" && !gEmpty) {
                                forEachXmlChild(cur, "gsLst", [&](const XmlToken& gs, bool gsEmpty) {
                                    if (gs.name != "gs" || gsEmpty) return false;
                                    ThemeFillStyleDef::Stop st;
                                    st.pos = std::clamp(static_cast<float>(getXmlAttrInt(gs.rawAttrs, "pos", 0)) / 100000.f, 0.f, 1.f);
                                    forEachXmlChild(cur, "gs", [&](const XmlToken& ct, bool cEmpty) {
                                        if (ct.name == "schemeClr") {
                                            std::string_view sv;
                                            if (readXmlAttrRaw(ct.rawAttrs, "val", &sv) && sv == "phClr") {
                                                st.usesPhClr = true;
                                                if (!cEmpty) {
                                                    forEachXmlChild(cur, "schemeClr", [&](const XmlToken& mod, bool /*mEmpty*/) {
                                                        const double r = static_cast<double>(getXmlAttrInt(mod.rawAttrs, "val", 0)) / 100000.0;
                                                        if (mod.name == "tint") st.tintRatio = r;
                                                        else if (mod.name == "shade") st.shadeRatio = r;
                                                        else if (mod.name == "lumMod") st.lumMod *= r;
                                                        else if (mod.name == "lumOff") st.lumOff += r;
                                                        else if (mod.name == "satMod") st.satMod *= r;
                                                        else if (mod.name == "alpha") st.alphaRatio = r;
                                                        return false;
                                                    });
                                                }
                                                return true;
                                            }
                                        }
                                        if (ct.name == "srgbClr" || ct.name == "schemeClr" || ct.name == "prstClr" || ct.name == "sysClr") {
                                            st.colorArgb = parseDrawingColorToken(cur, ct.name, ct.rawAttrs, cEmpty, *out);
                                            return true;
                                        }
                                        return false;
                                    });
                                    def.stops.push_back(st);
                                    return true;
                                });
                                return true;
                            }
                            if (gt.name == "lin") {
                                def.gradAngleDeg = static_cast<float>(getXmlAttrInt(gt.rawAttrs, "ang", 0)) / 60000.f;
                            }
                            return false;
                        });
                        std::sort(def.stops.begin(), def.stops.end(), [](const auto& a, const auto& b) { return a.pos < b.pos; });
                        dstList.push_back(std::move(def));
                        return true;
                    }
                    dstList.push_back(ThemeFillStyleDef{});
                    return false;
                });
            }
        } else if (tok.kind == XmlEventKind::EndTag) {
            if (tok.name == "themeElements") {
                inThemeElements = false;
                inClrScheme = false;
                activeSlot = -1;
                inMajorFont = false;
                inMinorFont = false;
            } else if (tok.name == "clrScheme" && inClrScheme) {
                inClrScheme = false;
                parsedPrimaryClrScheme = true;
                activeSlot = -1;
            } else if (activeSlot >= 0 && slotIndexForName(tok.name) == activeSlot) {
                activeSlot = -1;
            } else if (tok.name == "majorFont") {
                inMajorFont = false;
            } else if (tok.name == "minorFont") {
                inMinorFont = false;
            }
        }
        if (tok.kind == XmlEventKind::StartTag || tok.kind == XmlEventKind::EmptyTag) {
            if (inClrScheme && activeSlot >= 0) {
                uint32_t col = 0;
                if (tok.name == "srgbClr") {
                    if (parseHexRgbColor(getXmlAttr(tok.rawAttrs, "val"), &col)) {
                        out->colors[static_cast<size_t>(activeSlot)] = col;
                    }
                } else if (tok.name == "sysClr") {
                    if (parseHexRgbColor(getXmlAttr(tok.rawAttrs, "lastClr"), &col)) {
                        out->colors[static_cast<size_t>(activeSlot)] = col;
                    }
                }
            }
            if (inMajorFont || inMinorFont) {
                if (tok.name == "latin") {
                    const std::string tf = getXmlAttr(tok.rawAttrs, "typeface");
                    if (!tf.empty()) {
                        if (inMajorFont) out->majorLatinFont = el::detail::utf8ToWide(tf);
                        else out->minorLatinFont = el::detail::utf8ToWide(tf);
                    }
                } else if (tok.name == "ea") {
                    const std::string tf = getXmlAttr(tok.rawAttrs, "typeface");
                    if (!tf.empty()) {
                        if (inMajorFont) { out->majorEastAsiaFont = el::detail::utf8ToWide(tf); majorEaExplicit = true; }
                        else { out->minorEastAsiaFont = el::detail::utf8ToWide(tf); minorEaExplicit = true; }
                    }
                } else if (tok.name == "font" && getXmlAttr(tok.rawAttrs, "script") == "Hans") {
                    const std::string tf = getXmlAttr(tok.rawAttrs, "typeface");
                    if (!tf.empty()) {
                        if (inMajorFont && !majorEaExplicit) out->majorEastAsiaFont = el::detail::utf8ToWide(tf);
                        else if (inMinorFont && !minorEaExplicit) out->minorEastAsiaFont = el::detail::utf8ToWide(tf);
                    }
                }
            }
        }
    }
}

uint32_t parseDrawingColorToken(XmlCursor& cur,
                                std::string_view tagName,
                                std::string_view rawAttrs,
                                bool isEmptyTag,
                                const ThemePalette& theme,
                                const ColorAliasMap* clrMap,
                                uint32_t phClr) {
    uint32_t col = 0;
    if (tagName == "srgbClr") {
        parseHexRgbColor(getXmlAttr(rawAttrs, "val"), &col);
    } else if (tagName == "schemeClr") {
        col = resolveSchemeColor(getXmlAttr(rawAttrs, "val"), theme, clrMap, phClr);
    } else if (tagName == "prstClr") {
        parsePresetColor(getXmlAttr(rawAttrs, "val"), &col);
    } else if (tagName == "sysClr") {
        if (!parseHexRgbColor(getXmlAttr(rawAttrs, "lastClr"), &col)) {
            const std::string v = getXmlAttr(rawAttrs, "val");
            col = (v == "window") ? 0xFFFFFFFFu : 0xFF000000u;
        }
    }

    if (isEmptyTag) return col;

    // 严格按 ECMA-376 XML 子节点顺序即时应用 DrawingML 颜色修饰（tint / shade / lum / sat / hue / alpha）
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::EndTag && tok.name == tagName) break;
        if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;
        const int64_t val = getXmlAttrInt(tok.rawAttrs, "val", 0);
        const double ratio = static_cast<double>(val) / 100000.0;
        if (col != 0) {
            if (tok.name == "tint") {
                col = applyDrawingTint(col, ratio);
            } else if (tok.name == "shade") {
                col = applyColorShade(col, ratio);
            } else if (tok.name == "lumMod") {
                col = applyColorLumModOff(col, ratio, 0.0);
            } else if (tok.name == "lumOff") {
                col = applyColorLumModOff(col, 1.0, ratio);
            } else if (tok.name == "satMod") {
                col = applyColorSatModOff(col, ratio, 0.0);
            } else if (tok.name == "satOff") {
                col = applyColorSatModOff(col, 1.0, ratio);
            } else if (tok.name == "hueMod") {
                col = applyColorHueMod(col, ratio);
            } else if (tok.name == "alpha") {
                col = applyColorAlpha(col, ratio);
            } else if (tok.name == "alphaMod") {
                const uint32_t origA = (col >> 24) & 0xFFu;
                const uint32_t newA = static_cast<uint32_t>(
                    std::clamp(std::lround(static_cast<double>(origA) * std::clamp(ratio, 0.0, 1.0)), 0l, 255l));
                col = (newA << 24) | (col & 0x00FFFFFFu);
            }
        }
        if (tok.kind == XmlEventKind::StartTag) cur.skipElement(tok.name);
    }
    return col;
}

uint32_t parseDrawingColorInContainer(XmlCursor& cur,
                                      std::string_view containerEndTag,
                                      const ThemePalette& theme,
                                      const ColorAliasMap* clrMap,
                                      uint32_t phClr) {
    uint32_t col = 0;
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::EndTag && tok.name == containerEndTag) break;
        if (tok.kind == XmlEventKind::StartTag || tok.kind == XmlEventKind::EmptyTag) {
            if (tok.name == "srgbClr" || tok.name == "schemeClr" || tok.name == "prstClr" || tok.name == "sysClr") {
                col = parseDrawingColorToken(cur, tok.name, tok.rawAttrs,
                                             tok.kind == XmlEventKind::EmptyTag, theme, clrMap, phClr);
            } else if (tok.kind == XmlEventKind::StartTag) {
                cur.skipElement(tok.name);
            }
        }
    }
    return col;
}

}  // namespace el::ooxml
