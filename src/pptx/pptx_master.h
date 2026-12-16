// PowerPoint 母版 (slideMaster) 与版式 (slideLayout) 样式继承及共享 DrawingML 属性解析。
#pragma once

#include "drawing_theme.h"
#include "el/pptx/presentation.h"
#include "media_store_builder.h"
#include "ooxml_text_util.h"
#include "relationships.h"
#include "xml_cursor.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::pptx {

inline constexpr int kMaxGroupDepth = 16;

// <a:ln> 解析结果（区分显式 noFill 与仅声明线宽/虚线/箭头而需继承颜色的场景）
struct ParsedStroke {
    StrokeStyle style;
    bool explicitNoFill = false;
    bool hasWidth = false;
    bool hasDash = false;
    bool hasHead = false;
    bool hasTail = false;
};

// 项目符号与自动编号定义
struct PptxBulletSpec {
    enum class Kind : uint8_t { Inherit = 0, None, Char, AutoNum };
    Kind kind = Kind::Inherit;
    std::wstring bulletChar;
    std::string autoNumType;
    int startAt = 1;
    std::wstring fontFamily;
    uint32_t colorArgb = 0;
    float sizePct = 0.f;
    float sizePt = 0.f;

    void mergeFrom(const PptxBulletSpec& u) {
        if (kind == Kind::Inherit) {
            kind = u.kind;
            bulletChar = u.bulletChar;
            autoNumType = u.autoNumType;
            startAt = u.startAt;
        }
        if (fontFamily.empty()) fontFamily = u.fontFamily;
        if (colorArgb == 0) colorArgb = u.colorArgb;
        if (sizePct <= 0.f && sizePt <= 0.f) {
            sizePct = u.sizePct;
            sizePt = u.sizePt;
        }
    }
};

// 可选字符样式覆写（仅合并未显式设置的字段，用于多级样式继承）
struct PptxRunOverride {
    std::optional<std::wstring> family;
    std::optional<std::wstring> eastAsiaFamily;
    std::optional<float> sizePt;
    std::optional<uint32_t> colorArgb;
    std::optional<uint32_t> highlightArgb;
    std::optional<bool> bold;
    std::optional<bool> italic;
    std::optional<bool> strike;
    std::optional<ooxml::DocUnderline> underline;
    std::optional<int8_t> vertAlign;

    void mergeFrom(const PptxRunOverride& u) {
        if (!family) family = u.family;
        if (!eastAsiaFamily) eastAsiaFamily = u.eastAsiaFamily;
        if (!sizePt) sizePt = u.sizePt;
        if (!colorArgb) colorArgb = u.colorArgb;
        if (!highlightArgb) highlightArgb = u.highlightArgb;
        if (!bold) bold = u.bold;
        if (!italic) italic = u.italic;
        if (!strike) strike = u.strike;
        if (!underline) underline = u.underline;
        if (!vertAlign) vertAlign = u.vertAlign;
    }

    void applyTo(ooxml::RunStyle* out) const {
        if (!out) return;
        if (family) out->family = *family;
        if (eastAsiaFamily) out->eastAsiaFamily = *eastAsiaFamily;
        if (sizePt) out->sizePt = *sizePt;
        if (colorArgb) out->colorArgb = *colorArgb;
        if (highlightArgb) out->highlightArgb = *highlightArgb;
        if (bold) out->bold = *bold;
        if (italic) out->italic = *italic;
        if (strike) out->strike = *strike;
        if (underline) out->underline = *underline;
        if (vertAlign) out->vertAlign = *vertAlign;
    }
};

// 9 级文本段落样式（lvl1pPr..lvl9pPr / defPPr）
struct PptxTextLevelStyle {
    std::optional<ooxml::DocHAlign> align;
    std::optional<float> indentLeftDip;
    std::optional<float> indentRightDip;
    std::optional<float> firstLineIndentDip;
    std::optional<float> spaceBeforeDip;
    std::optional<float> spaceBeforePct;
    std::optional<float> spaceAfterDip;
    std::optional<float> spaceAfterPct;
    std::optional<float> lineHeightFactor;
    std::optional<float> exactLineDip;
    PptxBulletSpec bullet;
    PptxRunOverride defRPr;

    void mergeFrom(const PptxTextLevelStyle& u) {
        if (!align) align = u.align;
        if (!indentLeftDip) indentLeftDip = u.indentLeftDip;
        if (!indentRightDip) indentRightDip = u.indentRightDip;
        if (!firstLineIndentDip) firstLineIndentDip = u.firstLineIndentDip;
        if (!spaceBeforeDip && !spaceBeforePct) {
            spaceBeforeDip = u.spaceBeforeDip;
            spaceBeforePct = u.spaceBeforePct;
        }
        if (!spaceAfterDip && !spaceAfterPct) {
            spaceAfterDip = u.spaceAfterDip;
            spaceAfterPct = u.spaceAfterPct;
        }
        if (!lineHeightFactor && !exactLineDip) {
            lineHeightFactor = u.lineHeightFactor;
            exactLineDip = u.exactLineDip;
        }
        bullet.mergeFrom(u.bullet);
        defRPr.mergeFrom(u.defRPr);
    }
};

// 文本样式表（含默认级与 9 级大纲样式）
struct PptxTextStyleList {
    PptxTextLevelStyle defLevel;
    std::array<PptxTextLevelStyle, 9> levels{};

    PptxTextLevelStyle resolveLevel(int lvl) const {
        const size_t idx = static_cast<size_t>(lvl < 0 ? 0 : (lvl > 8 ? 8 : lvl));
        PptxTextLevelStyle res = levels[idx];
        res.mergeFrom(defLevel);
        return res;
    }
};

// 母版/版式占位符默认定义
struct PptxPlaceholderDef {
    std::string type;
    int idx = -1;
    bool hasXfrm = false;
    Transform2D xfrm;
    bool hasGeom = false;
    std::string prstGeom;
    std::vector<float> adjustValues;
    bool hasCustGeom = false;
    std::vector<CustomPathCmd> customPath;
    float customCoordW = 0.f;
    float customCoordH = 0.f;
    bool hasFill = false;
    FillStyle fill;
    bool hasStroke = false;
    bool strokeExplicitNoFill = false;
    StrokeStyle stroke;
    uint32_t styleFontColor = 0;
    bool hasStyleFontRef = false;
    bool styleFontRefMajor = false;
    uint32_t styleFillColor = 0;
    int styleFillIdx = 0;
    uint32_t styleLineColor = 0;
    int styleLineIdx = 0;
    bool hasBodyPr = false;
    ooxml::DocVAlign vAlign = ooxml::DocVAlign::Top;
    float padLeft = 9.6f;
    float padRight = 9.6f;
    float padTop = 4.8f;
    float padBottom = 4.8f;
    bool wrap = true;
    PptxTextStyleList lstStyle;

    void mergeFrom(const PptxPlaceholderDef& u) {
        if (type.empty()) type = u.type;
        if (!hasXfrm && u.hasXfrm) {
            hasXfrm = true;
            xfrm = u.xfrm;
        }
        if (!hasCustGeom && !hasGeom) {
            if (u.hasCustGeom) {
                hasCustGeom = true;
                customPath = u.customPath;
                customCoordW = u.customCoordW;
                customCoordH = u.customCoordH;
            } else if (u.hasGeom) {
                hasGeom = true;
                prstGeom = u.prstGeom;
                adjustValues = u.adjustValues;
            }
        }
        if (!hasFill && u.hasFill) {
            hasFill = true;
            fill = u.fill;
        }
        if (!hasStroke && u.hasStroke) {
            hasStroke = true;
            strokeExplicitNoFill = u.strokeExplicitNoFill;
            stroke = u.stroke;
        }
        if (styleFontColor == 0) styleFontColor = u.styleFontColor;
        if (!hasStyleFontRef && u.hasStyleFontRef) {
            hasStyleFontRef = true;
            styleFontRefMajor = u.styleFontRefMajor;
        }
        if (styleFillColor == 0 && styleFillIdx == 0) {
            styleFillColor = u.styleFillColor;
            styleFillIdx = u.styleFillIdx;
        }
        if (styleLineColor == 0 && styleLineIdx == 0) {
            styleLineColor = u.styleLineColor;
            styleLineIdx = u.styleLineIdx;
        }
        if (!hasBodyPr && u.hasBodyPr) {
            hasBodyPr = true;
            vAlign = u.vAlign;
            wrap = u.wrap;
            padLeft = u.padLeft;
            padRight = u.padRight;
            padTop = u.padTop;
            padBottom = u.padBottom;
        }
        lstStyle.defLevel.mergeFrom(u.lstStyle.defLevel);
        for (size_t i = 0; i < 9; ++i) lstStyle.levels[i].mergeFrom(u.lstStyle.levels[i]);
    }
};

// 已解析的 slideMaster 缓存数据
struct PptxMasterData {
    std::string partPath;
    ooxml::ThemePalette theme;
    ooxml::ColorAliasMap clrMap;
    PptxTextStyleList titleStyle;
    PptxTextStyleList bodyStyle;
    PptxTextStyleList otherStyle;
    bool hasBg = false;
    FillStyle background;
    std::shared_ptr<const std::vector<SlideElement>> decorElements;
    std::vector<PptxPlaceholderDef> placeholders;
};

// 已解析的 slideLayout 缓存数据
struct PptxLayoutData {
    std::string partPath;
    std::string masterPartPath;
    bool showMasterSp = true;
    bool hasBg = false;
    ooxml::ColorAliasMap clrMapOvr;
    FillStyle background;
    std::shared_ptr<const std::vector<SlideElement>> decorElements;
    std::vector<PptxPlaceholderDef> placeholders;
};

struct PptxTableStyleDef;
using PptxTableStyleMap = std::unordered_map<std::string, PptxTableStyleDef,
                                             ooxml::TransparentStringHash, ooxml::TransparentStringEq>;

using TableStylesResolverFn = const PptxTableStyleMap* (*)(void* userData,
                                                           const ooxml::ThemePalette& theme,
                                                           const ooxml::ColorAliasMap* clrMap);

// DrawingML / PPTX 解析上下文
struct PptxParseContext {
    const ooxml::ThemePalette* theme = nullptr;
    const ooxml::ColorAliasMap* clrMap = nullptr;
    const ooxml::RelMap* rels = nullptr;
    ooxml::MediaStoreBuilder* mediaBuilder = nullptr;
    const PptxTextStyleList* defaultTextStyle = nullptr;
    const PptxMasterData* master = nullptr;
    const PptxLayoutData* layout = nullptr;
    const PptxTableStyleMap* tableStyles = nullptr;
    TableStylesResolverFn resolveTableStyles = nullptr;
    void* tableStylesUserData = nullptr;
    const ooxml::LoadOptions* opt = nullptr;
    size_t* paragraphCount = nullptr;
    size_t* tableCellCount = nullptr;
    uint32_t slideNumber = 1;
    int groupDepth = 0;
};

// 通过关系 ID 登记并解析媒体 ID
uint32_t resolveMediaFromRel(const PptxParseContext& ctx, std::string_view rId);

// 解析垂直对齐 anchor 属性
ooxml::DocVAlign parseAnchorVAlign(std::string_view anchor) noexcept;

// 解析 <a:bodyPr> 通用边距、对齐与换行属性
void parseBodyPrAttrs(std::string_view rawAttrs,
                      ooxml::DocVAlign* vAlign,
                      float* padLeft,
                      float* padRight,
                      float* padTop,
                      float* padBottom,
                      bool* wrap) noexcept;

// 解析 <p:clrMap> 颜色别名映射
void parseColorMap(std::string_view rawAttrs, ooxml::ColorAliasMap* out);

// 预扫描 XML 中首个指定颜色映射标签（如 clrMap / overrideClrMapping）
void prescanColorMap(std::string_view xml,
                     std::string_view tagName,
                     ooxml::ColorAliasMap* out1,
                     ooxml::ColorAliasMap* out2 = nullptr);

// 将 theme1.xml fmtScheme 的填充定义实例化为 FillStyle（含 phClr 与渐变色标修饰）
bool instantiateThemeFill(const ooxml::ThemeFillStyleDef& def, uint32_t phClr, FillStyle* out);

// 按 DrawingML fillRef/bgRef 的 idx（1..999 查 fillStyles，1001+ 查 bgFillStyles）实例化主题填充
bool resolveThemeFillByIdx(const ooxml::ThemePalette& theme, int idx, uint32_t phClr, FillStyle* out);

// 解析单个 DrawingML 填充节点（noFill / solidFill / gradFill / blipFill / pattFill）
bool parseFillNode(ooxml::XmlCursor& cur,
                   std::string_view tagName,
                   std::string_view rawAttrs,
                   bool isEmptyTag,
                   const PptxParseContext& ctx,
                   FillStyle* out,
                   uint32_t phClr = 0);

// 解析 <a:ln> 描边（保留 explicitNoFill 与无色时的线宽/虚线/箭头属性，便于调用方按规则补色）
void parseStrokeNode(ooxml::XmlCursor& cur,
                     std::string_view rawAttrs,
                     bool isEmptyTag,
                     const PptxParseContext& ctx,
                     ParsedStroke* out,
                     uint32_t phClr = 0);

// 解析 <a:xfrm> / <p:xfrm>（位置、尺寸、旋转、翻转，及可选群组 chOff/chExt）
void parseXfrm(ooxml::XmlCursor& cur,
               std::string_view rawAttrs,
               bool isEmptyTag,
               Transform2D* out,
               Rect* outChildCoord = nullptr);

// 解析 <a:custGeom> 自定义路径（支持多 <a:path> 独立坐标系归一化与 <a:close/> 游标复位）
void parseCustomGeom(ooxml::XmlCursor& cur,
                     bool isEmptyTag,
                     std::vector<CustomPathCmd>* outPath,
                     float* outCoordW,
                     float* outCoordH);

// 解析 <p:bg> 背景节点（支持 bgPr 与 bgRef 主题背景填充）
bool parseBgNode(ooxml::XmlCursor& cur,
                 std::string_view endTag,
                 const PptxParseContext& ctx,
                 FillStyle* out);

// 解析文本样式列表（titleStyle / bodyStyle / otherStyle / lstStyle / defaultTextStyle）
void parseTextStyleList(ooxml::XmlCursor& cur,
                        std::string_view endTag,
                        const PptxParseContext& ctx,
                        PptxTextStyleList* out);

// 解析 <p:txBody> / <a:txBody>（合并占位符样式、自动编号与多段富文本）
void parseTextBody(ooxml::XmlCursor& cur,
                   std::string_view endTag,
                   const PptxParseContext& ctx,
                   std::string_view phType,
                   int phIdx,
                   const PptxPlaceholderDef* resolvedPh,
                   uint32_t styleFontColor,
                   bool hasFontRef,
                   bool fontRefMajor,
                   SlideTextBody* out);

// 解析 spTree 内的 sp / cxnSp / pic / grpSp / graphicFrame
// collectPlaceholder 非空时，若当前节点是占位符，则输出至 *collectPlaceholder 并返回 false
bool parseShapeOrPicOrGroup(ooxml::XmlCursor& cur,
                            std::string_view tagName,
                            std::string_view rawAttrs,
                            bool isEmptyTag,
                            const PptxParseContext& ctx,
                            SlideElement* out,
                            PptxPlaceholderDef* collectPlaceholder = nullptr);

// 解析 slideMaster*.xml 与 slideLayout*.xml
void parseMasterXml(std::string_view xml,
                    std::string partPath,
                    const ooxml::ThemePalette& theme,
                    const ooxml::RelMap& rels,
                    ooxml::MediaStoreBuilder* mediaBuilder,
                    PptxMasterData* out);

void parseLayoutXml(std::string_view xml,
                    std::string partPath,
                    std::string masterPartPath,
                    const PptxMasterData* master,
                    const ooxml::RelMap& rels,
                    ooxml::MediaStoreBuilder* mediaBuilder,
                    PptxLayoutData* out);

// 三级查找辅助：合并 layout -> master 的占位符定义（按 layout 传播的有效 type 查 master）
std::optional<PptxPlaceholderDef> resolvePlaceholder(const PptxMasterData* master,
                                                     const PptxLayoutData* layout,
                                                     std::string_view phType,
                                                     int phIdx);

// 多级文本样式落定：para -> shape lstStyle -> resolvedPh -> fontRef -> txStyles -> defaultTextStyle
PptxTextLevelStyle resolveTextLevelStyle(const PptxParseContext& ctx,
                                         std::string_view phType,
                                         const PptxPlaceholderDef* resolvedPh,
                                         const PptxTextStyleList* shapeLstStyle,
                                         const PptxTextLevelStyle& paraLevel,
                                         int lvl,
                                         uint32_t styleFontColor,
                                         bool hasFontRef = false,
                                         bool fontRefMajor = false);

}  // namespace el::pptx
