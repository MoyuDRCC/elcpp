// PowerPoint (.pptx) 主加载器：图元解析 (sp/cxnSp/pic/grpSp/tbl)、母版缓存、幻灯片装配与备注提取。
#include "el/pptx/presentation.h"

#include "drawing_theme.h"
#include "media_store_builder.h"
#include "ooxml_text_util.h"
#include "pptx_geometry.h"
#include "pptx_master.h"
#include "pptx_table.h"
#include "relationships.h"
#include "units.h"
#include "utf.h"
#include "xml_cursor.h"
#include "zip_archive.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::pptx {
namespace {

using namespace el::ooxml;

bool setErr(std::string* outError, std::string msg) {
    if (outError) *outError = std::move(msg);
    return false;
}

const ThemePalette& safeTheme(const PptxParseContext& ctx) noexcept {
    static const ThemePalette kFallback;
    return ctx.theme ? *ctx.theme : kFallback;
}

void parseAvLst(XmlCursor& cur, std::vector<float>* out) {
    forEachXmlChild(cur, "avLst", [&](const XmlToken& tok, bool /*empty*/) {
        if (tok.name == "gd") {
            std::string_view fmla;
            if (readXmlAttrRaw(tok.rawAttrs, "fmla", &fmla) && fmla.size() > 4 && fmla.substr(0, 4) == "val ") {
                std::string_view num = fmla.substr(4);
                int64_t val = 0;
                const auto [ptr, ec] = std::from_chars(num.data(), num.data() + num.size(), val);
                if (ec == std::errc{} && ptr == num.data() + num.size()) {
                    const float ratio = pct100kToRatio(val);
                    std::string_view gdName;
                    size_t slot = out->size();
                    if (readXmlAttrRaw(tok.rawAttrs, "name", &gdName)) {
                        if (gdName == "adj" || gdName == "adj1") slot = 0u;
                        else if (gdName.size() >= 4 && gdName.substr(0, 3) == "adj") {
                            size_t n = 0;
                            const auto [p2, e2] = std::from_chars(gdName.data() + 3, gdName.data() + gdName.size(), n);
                            if (e2 == std::errc{} && p2 == gdName.data() + gdName.size() && n >= 1u && n <= 8u) slot = n - 1u;
                        }
                    }
                    if (slot >= out->size()) out->resize(slot + 1u, std::numeric_limits<float>::quiet_NaN());
                    (*out)[slot] = ratio;
                }
            }
        }
        return false;
    });
}

struct ShapeStyleRefs {
    uint32_t fillColor = 0, lineColor = 0, fontColor = 0;
    int fillIdx = 0, lineIdx = 0;
    bool hasFontRef = false, fontRefMajor = false;
};

void parseShapeStyleRefs(XmlCursor& cur, const PptxParseContext& ctx, ShapeStyleRefs* out) {
    const ThemePalette& theme = safeTheme(ctx);
    forEachXmlChild(cur, "style", [&](const XmlToken& tok, bool empty) {
        if (tok.name == "fillRef") {
            out->fillIdx = static_cast<int>(getXmlAttrInt(tok.rawAttrs, "idx", 0));
            if (!empty) { out->fillColor = parseDrawingColorInContainer(cur, "fillRef", theme, ctx.clrMap); return true; }
        } else if (tok.name == "lnRef") {
            out->lineIdx = static_cast<int>(getXmlAttrInt(tok.rawAttrs, "idx", 0));
            if (!empty) { out->lineColor = parseDrawingColorInContainer(cur, "lnRef", theme, ctx.clrMap); return true; }
        } else if (tok.name == "fontRef") {
            std::string_view idxVal;
            if (readXmlAttrRaw(tok.rawAttrs, "idx", &idxVal) && idxVal != "none") {
                out->hasFontRef = true;
                out->fontRefMajor = (idxVal == "major");
            }
            if (!empty) { out->fontColor = parseDrawingColorInContainer(cur, "fontRef", theme, ctx.clrMap); return true; }
        }
        return false;
    });
}

void parseNvPropsForPlaceholder(XmlCursor& cur, std::string_view endTag,
                                bool* outHasPh, std::string* outPhType, int* outPhIdx) {
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::EndTag && tok.name == endTag) break;
        if ((tok.kind == XmlEventKind::StartTag || tok.kind == XmlEventKind::EmptyTag) && tok.name == "ph") {
            *outHasPh = true;
            *outPhType = getXmlAttr(tok.rawAttrs, "type");
            if (const auto idxVal = tryGetXmlAttrInt(tok.rawAttrs, "idx"); idxVal) *outPhIdx = static_cast<int>(*idxVal);
            if (outPhType->empty() && *outPhIdx < 0) *outPhType = "body";
            if (tok.kind == XmlEventKind::StartTag) cur.skipElement("ph");
        }
    }
}

struct ParsedSpPr {
    bool hasXfrm = false, hasPrstGeom = false, hasCustGeom = false, hasFill = false, hasStroke = false, hasShadow = false;
    Transform2D xfrm;
    std::string prstGeom;
    std::vector<float> adjustValues;
    std::vector<CustomPathCmd> customPath;
    float customCoordW = 0.f, customCoordH = 0.f;
    FillStyle fill;
    ParsedStroke stroke;
};

void parseSpPr(XmlCursor& cur, const PptxParseContext& ctx, ParsedSpPr* out) {
    forEachXmlChild(cur, "spPr", [&](const XmlToken& tok, bool empty) {
        if (tok.name == "xfrm") { out->hasXfrm = true; parseXfrm(cur, tok.rawAttrs, empty, &out->xfrm); return true; }
        if (tok.name == "prstGeom") {
            out->hasPrstGeom = true;
            out->prstGeom = getXmlAttr(tok.rawAttrs, "prst");
            if (!empty) {
                forEachXmlChild(cur, "prstGeom", [&](const XmlToken& sub, bool sEmpty) {
                    if (sub.name == "avLst" && !sEmpty) { parseAvLst(cur, &out->adjustValues); return true; }
                    return false;
                });
            }
            return true;
        }
        if (tok.name == "custGeom") { out->hasCustGeom = true; parseCustomGeom(cur, empty, &out->customPath, &out->customCoordW, &out->customCoordH); return true; }
        if (tok.name == "noFill" || tok.name == "solidFill" || tok.name == "gradFill" || tok.name == "blipFill" || tok.name == "pattFill") {
            out->hasFill = true;
            parseFillNode(cur, tok.name, tok.rawAttrs, empty, ctx, &out->fill);
            return true;
        }
        if (tok.name == "ln") { out->hasStroke = true; parseStrokeNode(cur, tok.rawAttrs, empty, ctx, &out->stroke); return true; }
        if (tok.name == "effectLst" && !empty) {
            forEachXmlChild(cur, "effectLst", [&](const XmlToken& sub, bool /*sEmpty*/) {
                if (sub.name == "outerShdw" || sub.name == "prstShdw") out->hasShadow = true;
                return false;
            });
            return true;
        }
        return false;
    });
}

void finalizeShapeGeometry(ShapeElement* shape) {
    if (!shape) return;
    if (!shape->customPath.empty()) {
        // 允许单轴为零的水平/垂直自定义线段执行缩放，避免残留原始百万 EMU 坐标
        if (shape->xfrm.w > 0.f || shape->xfrm.h > 0.f) {
            shape->customPath = transformCustomPath(shape->customPath, shape->customCoordW, shape->customCoordH,
                                                    shape->xfrm.w, shape->xfrm.h);
            shape->customCoordW = shape->xfrm.w;
            shape->customCoordH = shape->xfrm.h;
        }
        return;
    }
    if (!shape->prstGeom.empty() && (shape->xfrm.w > 0.f || shape->xfrm.h > 0.f)) {
        shape->customPath = buildPresetGeometry(shape->prstGeom, shape->adjustValues, shape->xfrm.w, shape->xfrm.h);
        shape->customCoordW = shape->xfrm.w;
        shape->customCoordH = shape->xfrm.h;
    }
}

void fillPlaceholderFromSpPr(std::string phType, int phIdx, ParsedSpPr& spPr, PptxPlaceholderDef* out) {
    out->type = std::move(phType);
    out->idx = phIdx;
    out->hasXfrm = spPr.hasXfrm; out->xfrm = spPr.xfrm;
    out->hasGeom = spPr.hasPrstGeom; out->prstGeom = std::move(spPr.prstGeom); out->adjustValues = std::move(spPr.adjustValues);
    out->hasCustGeom = spPr.hasCustGeom; out->customPath = std::move(spPr.customPath);
    out->customCoordW = spPr.customCoordW; out->customCoordH = spPr.customCoordH;
    out->hasFill = spPr.hasFill; out->fill = std::move(spPr.fill);
    out->hasStroke = spPr.hasStroke; out->strokeExplicitNoFill = spPr.stroke.explicitNoFill; out->stroke = spPr.stroke.style;
}

// 合并 spPr / 占位符 / styleRefs 描边：当 <a:ln> 缺省填充色时保留线宽/虚线/箭头并从占位符或 lnRef 补色
StrokeStyle resolveShapeStroke(const ParsedSpPr& spPr, const ShapeStyleRefs& styleRefs, const PptxPlaceholderDef* ph) {
    StrokeStyle st;
    if (spPr.hasStroke) {
        if (spPr.stroke.explicitNoFill) return st;
        st = spPr.stroke.style;
        if (st.colorArgb == 0) {
            if (ph && ph->hasStroke && !ph->strokeExplicitNoFill && ph->stroke.colorArgb != 0) {
                st.colorArgb = ph->stroke.colorArgb;
                if (!spPr.stroke.hasWidth && ph->stroke.widthDip > 0.f) st.widthDip = ph->stroke.widthDip;
                if (!spPr.stroke.hasDash) st.dash = ph->stroke.dash;
                if (!spPr.stroke.hasHead) st.headArrow = ph->stroke.headArrow;
                if (!spPr.stroke.hasTail) st.tailArrow = ph->stroke.tailArrow;
            } else if (styleRefs.lineIdx > 0 && styleRefs.lineColor != 0) {
                st.colorArgb = styleRefs.lineColor;
            } else if (ph && ph->styleLineIdx > 0 && ph->styleLineColor != 0) {
                st.colorArgb = ph->styleLineColor;
            }
            if (st.colorArgb == 0) st.widthDip = 0.f;
        }
        return st;
    }
    if (ph && ph->hasStroke) {
        if (ph->strokeExplicitNoFill) return st;
        st = ph->stroke;
        if (st.colorArgb == 0) {
            if (styleRefs.lineIdx > 0 && styleRefs.lineColor != 0) st.colorArgb = styleRefs.lineColor;
            else if (ph->styleLineIdx > 0 && ph->styleLineColor != 0) st.colorArgb = ph->styleLineColor;
            if (st.colorArgb == 0) st.widthDip = 0.f;
        }
        return st;
    }
    if (styleRefs.lineIdx > 0 && styleRefs.lineColor != 0) { st.colorArgb = styleRefs.lineColor; st.widthDip = 1.f; }
    else if (ph && ph->styleLineIdx > 0 && ph->styleLineColor != 0) { st.colorArgb = ph->styleLineColor; st.widthDip = 1.f; }
    return st;
}

bool tryParseSlideElem(XmlCursor& cur, const XmlToken& tok, bool empty,
                       const PptxParseContext& ctx, std::vector<SlideElement>* out) {
    auto dispatchOne = [&](const XmlToken& itemTok, bool itemEmpty) -> bool {
        if (itemTok.name == "sp" || itemTok.name == "cxnSp" || itemTok.name == "pic" ||
            itemTok.name == "grpSp" || itemTok.name == "graphicFrame") {
            SlideElement elem;
            if (parseShapeOrPicOrGroup(cur, itemTok.name, itemTok.rawAttrs, itemEmpty, ctx, &elem, nullptr))
                out->push_back(std::move(elem));
            return true;
        }
        return false;
    };
    if (dispatchOne(tok, empty)) return true;
    if (tok.name == "AlternateContent" && !empty) {
        parseAlternateContent(cur, [&](std::string_view branch) {
            const size_t before = out->size();
            forEachXmlChild(cur, branch, dispatchOne);
            return out->size() > before;
        });
        return true;
    }
    return false;
}

// 统一封装内存切片与流式文件两种 ZIP 读取源，避免 loadPptxFile 全包读入内存
struct ArchiveSource {
    std::span<const uint8_t> memBytes;
    const ZipEntryMap* memEntries = nullptr;
    const ZipFileReader* fileReader = nullptr;

    bool readEntry(std::string_view partPath, size_t maxSingleBytes, std::string* outXml) const {
        const std::string key = normalizePartPath("", partPath);
        if (fileReader) return fileReader->readEntryText(key, maxSingleBytes, outXml);
        if (!memEntries) return false;
        const auto it = memEntries->find(key);
        return (it != memEntries->end()) && extractZipEntry(memBytes, it->second, maxSingleBytes, outXml);
    }
};

uint64_t hashColorMap(const ColorAliasMap* clrMap) noexcept {
    if (!clrMap || clrMap->empty()) return 0u;
    static constexpr std::string_view kKeys[] = {
        "bg1", "tx1", "bg2", "tx2", "accent1", "accent2",
        "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"
    };
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](std::string_view s) {
        for (unsigned char ch : s) { h ^= ch; h *= 1099511628211ull; }
        h ^= 0xFFu; h *= 1099511628211ull;
    };
    for (std::string_view k : kKeys) {
        if (const auto it = clrMap->find(k); it != clrMap->end()) { mix(k); mix(it->second); }
    }
    return h;
}

struct TableStyleCacheKey {
    const ThemePalette* theme = nullptr;
    uint64_t clrMapHash = 0;
    bool operator==(const TableStyleCacheKey&) const = default;
};

struct TableStyleCacheKeyHash {
    size_t operator()(const TableStyleCacheKey& k) const noexcept {
        const size_t h1 = std::hash<const void*>{}(k.theme);
        const size_t h2 = std::hash<uint64_t>{}(k.clrMapHash);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ull + (h1 << 6) + (h1 >> 2));
    }
};

// 归档读取与部件级去重缓存（避免多页幻灯片重复解析同一 theme / slideMaster / slideLayout / tableStyles）
class PptxArchiveState {
public:
    PptxArchiveState(const ArchiveSource& source, const LoadOptions& opt, MediaStoreBuilder* mediaBuilder)
        : source_(source), opt_(opt), mediaBuilder_(mediaBuilder) {}

    void setPresentationPath(std::string presPath) { presPath_ = std::move(presPath); }
    bool readEntry(std::string_view partPath, std::string* outXml) const { return source_.readEntry(partPath, opt_.maxSingleEntryBytes, outXml); }

    const RelMap& getRels(std::string_view partPath) {
        const std::string key = normalizePartPath("", partPath);
        if (const auto it = relsCache_.find(key); it != relsCache_.end()) return it->second;
        RelMap map;
        std::string xml;
        if (readEntry(relsPathForPart(key), &xml)) map = parseRelationships(xml, dirOfPart(key));
        return relsCache_.emplace(key, std::move(map)).first->second;
    }

    const ThemePalette& getTheme(std::string_view themePath) {
        const std::string key = normalizePartPath("", themePath);
        if (const auto it = themeCache_.find(key); it != themeCache_.end()) return it->second;
        ThemePalette pal;
        std::string xml;
        if (!key.empty() && readEntry(key, &xml)) parseThemeXml(xml, &pal);
        return themeCache_.emplace(key, std::move(pal)).first->second;
    }

    const PptxMasterData* getMaster(std::string_view masterPath) {
        const std::string key = normalizePartPath("", masterPath);
        if (key.empty()) return nullptr;
        if (const auto it = masterCache_.find(key); it != masterCache_.end()) return &it->second;
        std::string xml;
        if (!readEntry(key, &xml)) return nullptr;
        const RelMap& masterRels = getRels(key);
        const std::string themePath = findFirstRelTargetByTypeSuffix(masterRels, "/theme");
        PptxMasterData data;
        parseMasterXml(xml, key, themePath.empty() ? defaultTheme_ : getTheme(themePath), masterRels, mediaBuilder_, &data);
        return &masterCache_.emplace(key, std::move(data)).first->second;
    }

    const PptxLayoutData* getLayout(std::string_view layoutPath) {
        const std::string key = normalizePartPath("", layoutPath);
        if (key.empty()) return nullptr;
        if (const auto it = layoutCache_.find(key); it != layoutCache_.end()) return &it->second;
        std::string xml;
        if (!readEntry(key, &xml)) return nullptr;
        const RelMap& layoutRels = getRels(key);
        const std::string masterPath = findFirstRelTargetByTypeSuffix(layoutRels, "/slideMaster");
        PptxLayoutData data;
        parseLayoutXml(xml, key, masterPath, getMaster(masterPath), layoutRels, mediaBuilder_, &data);
        return &layoutCache_.emplace(key, std::move(data)).first->second;
    }

    // 原始 tableStyles.xml 仅读一次，按 (themePtr, clrMapHash) 惰性缓存解析结果，防止深色封面 clrMapOvr 污染浅色页表格
    const PptxTableStyleMap* getTableStyles(const ThemePalette& theme, const ColorAliasMap* clrMap) {
        if (!tableStylesRawLoaded_) {
            tableStylesRawLoaded_ = true;
            std::string tsPath = findFirstRelTargetByTypeSuffix(getRels(presPath_), "/tableStyles");
            if (tsPath.empty()) tsPath = "ppt/tableStyles.xml";
            readEntry(tsPath, &tableStylesRawXml_);
        }
        if (tableStylesRawXml_.empty()) return nullptr;
        const TableStyleCacheKey key{ &theme, hashColorMap(clrMap) };
        if (const auto it = tableStylesCache_.find(key); it != tableStylesCache_.end())
            return it->second.empty() ? nullptr : &it->second;
        PptxTableStyleMap parsed;
        parseTableStylesXml(tableStylesRawXml_, theme, clrMap, &parsed);
        const auto res = tableStylesCache_.emplace(key, std::move(parsed));
        return res.first->second.empty() ? nullptr : &res.first->second;
    }

    static const PptxTableStyleMap* resolveTableStylesThunk(void* userData, const ThemePalette& theme, const ColorAliasMap* clrMap) {
        return static_cast<PptxArchiveState*>(userData)->getTableStyles(theme, clrMap);
    }

    const ThemePalette& fallbackTheme() const noexcept { return defaultTheme_; }
    MediaStoreBuilder* mediaBuilder() const noexcept { return mediaBuilder_; }
    const LoadOptions& options() const noexcept { return opt_; }
    size_t& paragraphCount() noexcept { return paragraphCount_; }
    size_t& tableCellCount() noexcept { return tableCellCount_; }

private:
    ArchiveSource source_;
    const LoadOptions& opt_;
    MediaStoreBuilder* mediaBuilder_ = nullptr;
    std::string presPath_ = "ppt/presentation.xml";
    ThemePalette defaultTheme_;
    std::unordered_map<std::string, RelMap> relsCache_;
    std::unordered_map<std::string, ThemePalette> themeCache_;
    std::unordered_map<std::string, PptxMasterData> masterCache_;
    std::unordered_map<std::string, PptxLayoutData> layoutCache_;
    std::string tableStylesRawXml_;
    bool tableStylesRawLoaded_ = false;
    std::unordered_map<TableStyleCacheKey, PptxTableStyleMap, TableStyleCacheKeyHash> tableStylesCache_;
    size_t paragraphCount_ = 0;
    size_t tableCellCount_ = 0;
};

// ---- 四类图元分拆解析器 ----

bool parseShapeElem(XmlCursor& cur, std::string_view tagName, const PptxParseContext& ctx,
                    SlideElement* out, PptxPlaceholderDef* collectPlaceholder) {
    const bool isConnector = (tagName == "cxnSp");
    bool hasPh = false, hasTxBody = false;
    std::string phType;
    int phIdx = -1;
    ParsedSpPr spPr;
    ShapeStyleRefs styleRefs;
    SlideTextBody txBody;
    PptxPlaceholderDef collectedPh;

    std::optional<PptxPlaceholderDef> resolvedPh;
    bool phResolved = false;
    auto getResolvedPh = [&]() -> const PptxPlaceholderDef* {
        if (!hasPh) return nullptr;
        if (!phResolved) { resolvedPh = resolvePlaceholder(ctx.master, ctx.layout, phType, phIdx); phResolved = true; }
        return resolvedPh ? &*resolvedPh : nullptr;
    };

    forEachXmlChild(cur, tagName, [&](const XmlToken& tok, bool empty) {
        if ((tok.name == "nvSpPr" || tok.name == "nvCxnSpPr") && !empty) { parseNvPropsForPlaceholder(cur, tok.name, &hasPh, &phType, &phIdx); return true; }
        if (tok.name == "spPr" && !empty) { parseSpPr(cur, ctx, &spPr); return true; }
        if (tok.name == "style" && !empty) { parseShapeStyleRefs(cur, ctx, &styleRefs); return true; }
        if (tok.name == "txBody" && !empty) {
            if (collectPlaceholder && hasPh) {
                forEachXmlChild(cur, "txBody", [&](const XmlToken& bt, bool bEmpty) {
                    if (bt.name == "bodyPr") {
                        collectedPh.hasBodyPr = true;
                        parseBodyPrAttrs(bt.rawAttrs, &collectedPh.vAlign, &collectedPh.padLeft, &collectedPh.padRight,
                                         &collectedPh.padTop, &collectedPh.padBottom, &collectedPh.wrap);
                    } else if (bt.name == "lstStyle" && !bEmpty) {
                        parseTextStyleList(cur, "lstStyle", ctx, &collectedPh.lstStyle);
                        return true;
                    }
                    return false;
                });
            } else {
                const PptxPlaceholderDef* ph = getResolvedPh();
                const std::string_view effPhType = (ph && !ph->type.empty()) ? std::string_view(ph->type) : std::string_view(phType);
                const uint32_t effFontCol = styleRefs.fontColor != 0 ? styleRefs.fontColor : (ph ? ph->styleFontColor : 0u);
                const bool effHasFontRef = styleRefs.hasFontRef || (ph && ph->hasStyleFontRef);
                const bool effFontMajor = styleRefs.hasFontRef ? styleRefs.fontRefMajor : (ph && ph->styleFontRefMajor);
                parseTextBody(cur, "txBody", ctx, effPhType, phIdx, ph, effFontCol, effHasFontRef, effFontMajor, &txBody);
                hasTxBody = true;
            }
            return true;
        }
        return false;
    });

    if (collectPlaceholder && hasPh) {
        fillPlaceholderFromSpPr(std::move(phType), phIdx, spPr, &collectedPh);
        collectedPh.styleFontColor = styleRefs.fontColor;
        collectedPh.hasStyleFontRef = styleRefs.hasFontRef; collectedPh.styleFontRefMajor = styleRefs.fontRefMajor;
        collectedPh.styleFillColor = styleRefs.fillColor; collectedPh.styleFillIdx = styleRefs.fillIdx;
        collectedPh.styleLineColor = styleRefs.lineColor; collectedPh.styleLineIdx = styleRefs.lineIdx;
        *collectPlaceholder = std::move(collectedPh);
        return false;
    }

    const PptxPlaceholderDef* ph = getResolvedPh();
    ShapeElement sh;
    sh.xfrm = spPr.hasXfrm ? spPr.xfrm : (ph && ph->hasXfrm ? ph->xfrm : Transform2D{});
    if (spPr.hasCustGeom) {
        sh.customPath = std::move(spPr.customPath); sh.customCoordW = spPr.customCoordW; sh.customCoordH = spPr.customCoordH;
    } else if (spPr.hasPrstGeom) {
        sh.prstGeom = std::move(spPr.prstGeom); sh.adjustValues = std::move(spPr.adjustValues);
    } else if (ph && ph->hasCustGeom) {
        sh.customPath = ph->customPath; sh.customCoordW = ph->customCoordW; sh.customCoordH = ph->customCoordH;
    } else if (ph && ph->hasGeom) {
        sh.prstGeom = ph->prstGeom; sh.adjustValues = ph->adjustValues;
    } else {
        sh.prstGeom = isConnector ? "line" : "rect";
    }

    if (!isConnector) {
        if (spPr.hasFill) sh.fill = std::move(spPr.fill);
        else if (ph && ph->hasFill) sh.fill = ph->fill;
        else if (styleRefs.fillIdx > 0) resolveThemeFillByIdx(safeTheme(ctx), styleRefs.fillIdx, styleRefs.fillColor, &sh.fill);
        else if (ph && ph->styleFillIdx > 0) resolveThemeFillByIdx(safeTheme(ctx), ph->styleFillIdx, ph->styleFillColor, &sh.fill);
    }
    sh.stroke = resolveShapeStroke(spPr, styleRefs, ph);
    sh.hasShadow = spPr.hasShadow;
    if (hasTxBody) sh.textBody = std::move(txBody);
    finalizeShapeGeometry(&sh);
    if (sh.xfrm.w <= 0.f && sh.xfrm.h <= 0.f) return false;
    *out = SlideElement::makeShape(std::move(sh));
    return true;
}

bool parsePicElem(XmlCursor& cur, const PptxParseContext& ctx,
                  SlideElement* out, PptxPlaceholderDef* collectPlaceholder) {
    bool hasPh = false;
    std::string phType;
    int phIdx = -1;
    ParsedSpPr spPr;
    PictureElement pic;
    forEachXmlChild(cur, "pic", [&](const XmlToken& tok, bool empty) {
        if (tok.name == "nvPicPr" && !empty) { parseNvPropsForPlaceholder(cur, "nvPicPr", &hasPh, &phType, &phIdx); return true; }
        if (tok.name == "blipFill" && !empty) {
            forEachXmlChild(cur, "blipFill", [&](const XmlToken& bt, bool bEmpty) {
                if (bt.name == "blip") {
                    pic.mediaId = resolveMediaFromRel(ctx, getXmlAttr(bt.rawAttrs, "embed"));
                    if (!bEmpty) {
                        forEachXmlChild(cur, "blip", [&](const XmlToken& at, bool /*aEmpty*/) {
                            if (at.name == "alphaModFix")
                                pic.opacity = std::clamp(pct100kToRatio(getXmlAttrInt(at.rawAttrs, "amt", 100000)), 0.f, 1.f);
                            return false;
                        });
                        return true;
                    }
                } else if (bt.name == "srcRect") {
                    pic.cropL = pct100kToRatio(getXmlAttrInt(bt.rawAttrs, "l", 0));
                    pic.cropT = pct100kToRatio(getXmlAttrInt(bt.rawAttrs, "t", 0));
                    pic.cropR = pct100kToRatio(getXmlAttrInt(bt.rawAttrs, "r", 0));
                    pic.cropB = pct100kToRatio(getXmlAttrInt(bt.rawAttrs, "b", 0));
                }
                return false;
            });
            return true;
        }
        if (tok.name == "spPr" && !empty) { parseSpPr(cur, ctx, &spPr); return true; }
        return false;
    });

    if (collectPlaceholder && hasPh) {
        PptxPlaceholderDef ph;
        fillPlaceholderFromSpPr(std::move(phType), phIdx, spPr, &ph);
        *collectPlaceholder = std::move(ph);
        return false;
    }

    const auto resolvedPh = hasPh ? resolvePlaceholder(ctx.master, ctx.layout, phType, phIdx) : std::nullopt;
    const PptxPlaceholderDef* ph = resolvedPh ? &*resolvedPh : nullptr;
    pic.xfrm = spPr.hasXfrm ? spPr.xfrm : (ph && ph->hasXfrm ? ph->xfrm : Transform2D{});
    if (spPr.hasPrstGeom) { pic.clipGeom = std::move(spPr.prstGeom); pic.clipAdjustValues = std::move(spPr.adjustValues); }
    else if (ph && ph->hasGeom) { pic.clipGeom = ph->prstGeom; pic.clipAdjustValues = ph->adjustValues; }
    else pic.clipGeom = "rect";
    pic.stroke = resolveShapeStroke(spPr, ShapeStyleRefs{}, ph);
    if (pic.mediaId == 0 || pic.xfrm.w <= 0.f || pic.xfrm.h <= 0.f) return false;
    *out = SlideElement::makePicture(std::move(pic));
    return true;
}

bool parseGroupElem(XmlCursor& cur, const PptxParseContext& ctx, SlideElement* out) {
    if (ctx.groupDepth >= kMaxGroupDepth) { cur.skipElement("grpSp"); return false; }
    GroupElement grp;
    PptxParseContext childCtx = ctx;
    childCtx.groupDepth = ctx.groupDepth + 1;
    forEachXmlChild(cur, "grpSp", [&](const XmlToken& tok, bool empty) {
        if (tok.name == "grpSpPr" && !empty) {
            forEachXmlChild(cur, "grpSpPr", [&](const XmlToken& gt, bool gEmpty) {
                if (gt.name == "xfrm") { parseXfrm(cur, gt.rawAttrs, gEmpty, &grp.xfrm, &grp.childCoord); return true; }
                return false;
            });
            return true;
        }
        return tryParseSlideElem(cur, tok, empty, childCtx, &grp.children);
    });
    if (grp.children.empty() || (grp.xfrm.w <= 0.f && grp.xfrm.h <= 0.f)) return false;
    if (grp.childCoord.w <= 0.f && grp.childCoord.h <= 0.f)
        grp.childCoord = { grp.xfrm.x, grp.xfrm.y, grp.xfrm.w, grp.xfrm.h };
    *out = SlideElement::makeGroup(std::move(grp));
    return true;
}

bool parseGraphicFrameElem(XmlCursor& cur, const PptxParseContext& ctx,
                           SlideElement* out, PptxPlaceholderDef* collectPlaceholder) {
    bool hasPh = false, hasXfrm = false, isTable = false;
    std::string phType;
    int phIdx = -1;
    Transform2D xfrm;
    TableBlock tbl;
    std::wstring phLabel;
    forEachXmlChild(cur, "graphicFrame", [&](const XmlToken& tok, bool empty) {
        if (tok.name == "nvGraphicFramePr" && !empty) { parseNvPropsForPlaceholder(cur, "nvGraphicFramePr", &hasPh, &phType, &phIdx); return true; }
        if (tok.name == "xfrm") { hasXfrm = true; parseXfrm(cur, tok.rawAttrs, empty, &xfrm); return true; }
        if (tok.name == "graphic" && !empty && !(collectPlaceholder && hasPh)) {
            forEachXmlChild(cur, "graphic", [&](const XmlToken& gt, bool gEmpty) {
                if (gt.name != "graphicData") return false;
                const std::string uri = getXmlAttr(gt.rawAttrs, "uri");
                if (uri.find("chart") != std::string::npos) phLabel = L"\u5D4C\u5165\u5F0F\u56FE\u8868";
                else if (uri.find("diagram") != std::string::npos) phLabel = L"SmartArt \u56FE\u5F62";
                else if (uri.find("oleObject") != std::string::npos) phLabel = L"\u5D4C\u5165\u5BF9\u8C61";
                if (!gEmpty) {
                    forEachXmlChild(cur, "graphicData", [&](const XmlToken& dt, bool dEmpty) {
                        if (dt.name == "tbl" && !dEmpty) { parseTableNode(cur, ctx, &tbl); isTable = true; return true; }
                        if (dt.name == "chart") phLabel = L"\u5D4C\u5165\u5F0F\u56FE\u8868";
                        else if (dt.name == "relIds") phLabel = L"SmartArt \u56FE\u5F62";
                        else if (dt.name == "oleObj") phLabel = L"\u5D4C\u5165\u5BF9\u8C61";
                        return false;
                    });
                }
                return true;
            });
            return true;
        }
        return false;
    });

    if (collectPlaceholder && hasPh) {
        PptxPlaceholderDef ph;
        ph.type = std::move(phType); ph.idx = phIdx; ph.hasXfrm = hasXfrm; ph.xfrm = xfrm;
        *collectPlaceholder = std::move(ph);
        return false;
    }
    if ((!hasXfrm || (xfrm.w <= 0.f && xfrm.h <= 0.f)) && hasPh) {
        if (const auto r = resolvePlaceholder(ctx.master, ctx.layout, phType, phIdx); r && r->hasXfrm) xfrm = r->xfrm;
    }
    if (xfrm.w <= 0.f && xfrm.h <= 0.f) return false;
    if (isTable) { *out = SlideElement::makeTable(TableElement{ xfrm, std::move(tbl) }); return true; }
    *out = SlideElement::makePlaceholder(PlaceholderElement{ xfrm, phLabel.empty() ? L"\u5D4C\u5165\u5BF9\u8C61" : std::move(phLabel) });
    return true;
}

// 提取 notesSlide*.xml 演讲者备注纯文本（忽略页码与幻灯片缩略图占位符）
std::wstring parseNotesText(std::string_view notesXml) {
    XmlCursor cur(notesXml);
    XmlToken tok;
    std::wstring result;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag || tok.name != "sp") continue;
        std::string phType;
        std::vector<std::wstring> paras;
        forEachXmlChild(cur, "sp", [&](const XmlToken& st, bool sEmpty) {
            if (st.name == "nvSpPr" && !sEmpty) {
                bool hasPh = false; int phIdx = -1;
                parseNvPropsForPlaceholder(cur, "nvSpPr", &hasPh, &phType, &phIdx);
                return true;
            }
            if (st.name == "txBody" && !sEmpty) {
                forEachXmlChild(cur, "txBody", [&](const XmlToken& bt, bool bEmpty) {
                    if (bt.name != "p" || bEmpty) return false;
                    std::string line;
                    XmlToken pt;
                    while (cur.next(&pt)) {
                        if (pt.kind == XmlEventKind::EndTag && pt.name == "p") break;
                        if (pt.kind == XmlEventKind::StartTag && pt.name == "t") line += cur.readElementText("t", false);
                        else if ((pt.kind == XmlEventKind::StartTag || pt.kind == XmlEventKind::EmptyTag) && pt.name == "br") {
                            line.push_back('\n');
                            if (pt.kind == XmlEventKind::StartTag) cur.skipElement("br");
                        }
                    }
                    if (!line.empty()) paras.push_back(el::detail::utf8ToWide(line));
                    return true;
                });
                return true;
            }
            return false;
        });
        if (phType == "sldNum" || phType == "sldImg" || phType == "hdr" || phType == "ftr" || phType == "dt") continue;
        for (const auto& p : paras) { if (!result.empty()) result.push_back(L'\n'); result += p; }
    }
    return result;
}

Slide parseSingleSlide(PptxArchiveState& state, std::string_view slidePath,
                       uint32_t slideIdx, const PptxTextStyleList& defaultTextStyle) {
    Slide slide;
    slide.index = slideIdx;
    std::string slideXml;
    if (!state.readEntry(slidePath, &slideXml)) return slide;

    const RelMap& slideRels = state.getRels(slidePath);
    const PptxLayoutData* layout = state.getLayout(findFirstRelTargetByTypeSuffix(slideRels, "/slideLayout"));
    const PptxMasterData* master = layout ? state.getMaster(layout->masterPartPath) : nullptr;

    ColorAliasMap effectiveClrMap = master ? master->clrMap : ColorAliasMap{};
    if (layout) { for (const auto& [k, v] : layout->clrMapOvr) effectiveClrMap[k] = v; }
    prescanColorMap(slideXml, "overrideClrMapping", &effectiveClrMap);

    PptxParseContext ctx;
    ctx.theme = master ? &master->theme : &state.fallbackTheme();
    ctx.clrMap = effectiveClrMap.empty() ? nullptr : &effectiveClrMap;
    ctx.rels = &slideRels; ctx.mediaBuilder = state.mediaBuilder(); ctx.defaultTextStyle = &defaultTextStyle;
    ctx.master = master; ctx.layout = layout;
    ctx.resolveTableStyles = &PptxArchiveState::resolveTableStylesThunk; ctx.tableStylesUserData = &state;
    ctx.opt = &state.options(); ctx.paragraphCount = &state.paragraphCount();
    ctx.tableCellCount = &state.tableCellCount(); ctx.slideNumber = slideIdx + 1u;

    bool slideShowMasterSp = true, slideHasBg = false;
    FillStyle slideBg;
    std::vector<SlideElement> slideElements;

    XmlCursor cur(slideXml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;
        const bool empty = (tok.kind == XmlEventKind::EmptyTag);
        if (tok.name == "sld") {
            slide.hidden = !getXmlAttrBool(tok.rawAttrs, "show", true);
            slideShowMasterSp = getXmlAttrBool(tok.rawAttrs, "showMasterSp", true);
        } else if (tok.name == "bg" && !empty) {
            slideHasBg = parseBgNode(cur, "bg", ctx, &slideBg);
        } else if (tok.name == "spTree" && !empty) {
            forEachXmlChild(cur, "spTree", [&](const XmlToken& st, bool sEmpty) {
                return tryParseSlideElem(cur, st, sEmpty, ctx, &slideElements);
            });
        }
    }

    // 背景三级回退：slide -> layout -> master -> 纯白
    if (slideHasBg) slide.background = std::move(slideBg);
    else if (layout && layout->hasBg) slide.background = layout->background;
    else if (master && master->hasBg) slide.background = master->background;
    else { slide.background.kind = FillStyle::Kind::Solid; slide.background.colorArgb = 0xFFFFFFFFu; }

    // 母版与版式装饰零拷贝共享挂载，单页图元直接移动
    if (slideShowMasterSp) {
        if (master && (!layout || layout->showMasterSp)) slide.masterDecor = master->decorElements;
        if (layout) slide.layoutDecor = layout->decorElements;
    }
    slide.elements = std::move(slideElements);

    if (const std::string notesPath = findFirstRelTargetByTypeSuffix(slideRels, "/notesSlide"); !notesPath.empty()) {
        std::string notesXml;
        if (state.readEntry(notesPath, &notesXml)) slide.notesText = parseNotesText(notesXml);
    }
    return slide;
}

bool parsePptxArchive(const ArchiveSource& source, MediaStoreBuilder& mediaBuilder,
                      Presentation* out, const LoadOptions& opt, std::string* outError) {
    *out = Presentation{};
    PptxArchiveState state(source, opt, &mediaBuilder);

    std::string presPath = "ppt/presentation.xml";
    if (const std::string t = findFirstRelTargetByTypeSuffix(state.getRels(""), "/officeDocument"); !t.empty()) presPath = t;
    state.setPresentationPath(presPath);

    std::string presXml;
    if (!state.readEntry(presPath, &presXml)) return setErr(outError, "Missing ppt/presentation.xml in PPTX archive");

    std::string coreXml;
    if (state.readEntry("docprops/core.xml", &coreXml)) out->title = extractCoreTitleXml(coreXml);

    const RelMap& presRels = state.getRels(presPath);
    const PptxMasterData* firstMaster = state.getMaster(findFirstRelTargetByTypeSuffix(presRels, "/slideMaster"));

    PptxParseContext presCtx;
    presCtx.theme = firstMaster ? &firstMaster->theme : &state.fallbackTheme();
    presCtx.clrMap = firstMaster ? &firstMaster->clrMap : nullptr;
    presCtx.rels = &presRels; presCtx.mediaBuilder = &mediaBuilder;

    std::vector<std::string> slidePaths;
    PptxTextStyleList defaultTextStyle;
    XmlCursor cur(presXml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;
        const bool empty = (tok.kind == XmlEventKind::EmptyTag);
        if (tok.name == "sldSz") {
            const float w = emuToDip(getXmlAttrInt(tok.rawAttrs, "cx", 0));
            const float h = emuToDip(getXmlAttrInt(tok.rawAttrs, "cy", 0));
            if (w > 0.f && h > 0.f) { out->slideWidthDip = w; out->slideHeightDip = h; }
            if (!empty) cur.skipElement("sldSz");
        } else if (tok.name == "sldId") {
            if (const Relationship* rel = presRels.findRel(getXmlRelIdAttr(tok.rawAttrs, "id"));
                rel && !rel->external && slidePaths.size() < opt.maxSlides) {
                slidePaths.push_back(rel->target);
            }
            if (!empty) cur.skipElement("sldId");
        } else if (tok.name == "defaultTextStyle" && !empty) {
            parseTextStyleList(cur, "defaultTextStyle", presCtx, &defaultTextStyle);
        }
    }

    out->slides.reserve(slidePaths.size());
    for (size_t i = 0; i < slidePaths.size(); ++i)
        out->slides.push_back(parseSingleSlide(state, slidePaths[i], static_cast<uint32_t>(i), defaultTextStyle));
    out->media = mediaBuilder.finish();
    return true;
}

}  // namespace

// 统一解析 spTree 内的形状、连接线、图片、群组与图形框（供母版/版式/单页复用）
bool parseShapeOrPicOrGroup(XmlCursor& cur, std::string_view tagName, std::string_view /*rawAttrs*/,
                            bool isEmptyTag, const PptxParseContext& ctx,
                            SlideElement* out, PptxPlaceholderDef* collectPlaceholder) {
    if (isEmptyTag) return false;
    if (tagName == "sp" || tagName == "cxnSp") return parseShapeElem(cur, tagName, ctx, out, collectPlaceholder);
    if (tagName == "pic") return parsePicElem(cur, ctx, out, collectPlaceholder);
    if (tagName == "grpSp") return parseGroupElem(cur, ctx, out);
    if (tagName == "graphicFrame") return parseGraphicFrameElem(cur, ctx, out, collectPlaceholder);
    cur.skipElement(tagName);
    return false;
}

bool Presentation::parsePptx(std::span<const uint8_t> bytes, Presentation* out,
                             const LoadOptions& opt, std::string* outError) {
    if (!out) return setErr(outError, "Null output Presentation pointer");
    if (bytes.empty()) return setErr(outError, "Empty PPTX input");
    if (bytes.size() > opt.maxArchiveBytes) return setErr(outError, "PPTX archive exceeds maxArchiveBytes quota");

    ZipQuota quota{ opt.maxEntries, opt.maxSingleEntryBytes, opt.maxUncompressedTotal };
    ZipEntryMap entries;
    if (!indexZipArchive(bytes, quota, &entries, outError)) return false;

    MediaStoreBuilder mediaBuilder = MediaStoreBuilder::createForMemory(bytes, entries, opt.maxSingleEntryBytes);
    ArchiveSource src{ bytes, &entries, nullptr };
    return parsePptxArchive(src, mediaBuilder, out, opt, outError);
}

bool Presentation::loadPptxFile(const std::wstring& path, Presentation* out,
                                const LoadOptions& opt, std::string* outError) {
    if (!out) return setErr(outError, "Null output Presentation pointer");
    if (path.empty()) return setErr(outError, "Empty PPTX file path");

    ZipQuota quota{ opt.maxEntries, opt.maxSingleEntryBytes, opt.maxUncompressedTotal };
    ZipFileReader reader;
    if (!reader.open(path, opt.maxArchiveBytes, quota, outError)) return false;

    // 文件模式流式打开 ZIP：不整包读入内存，媒体条目按需 seekg 解压
    MediaStoreBuilder mediaBuilder = MediaStoreBuilder::createForFile(reader, opt.maxSingleEntryBytes);
    ArchiveSource src{ {}, nullptr, &reader };
    return parsePptxArchive(src, mediaBuilder, out, opt, outError);
}

}  // namespace el::pptx
