// WordprocessingML (word/styles.xml) 样式表、增量属性继承与表格条件样式解析接口。
#pragma once

#include "drawing_theme.h"
#include "el/ooxml/rich_doc.h"
#include "ooxml_text_util.h"
#include "xml_cursor.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace el::docx {

// 增量字符属性补丁（使用 optional 区分“未声明（继承）”与“显式关闭”）
struct RunPropsPatch {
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

    void applyOver(const RunPropsPatch& over);
    ooxml::RunStyle toRunStyle(const ooxml::ThemePalette& theme) const;
};

// 增量边框补丁（6 边，供段落边框与表格/单元格边框共用）
struct BordersPatch {
    std::optional<ooxml::DocBorderEdge> top;
    std::optional<ooxml::DocBorderEdge> bottom;
    std::optional<ooxml::DocBorderEdge> left;
    std::optional<ooxml::DocBorderEdge> right;
    std::optional<ooxml::DocBorderEdge> insideH;
    std::optional<ooxml::DocBorderEdge> insideV;

    void applyOver(const BordersPatch& over);
};

// 增量单元格内边距补丁（DIP）
struct CellMarginPatch {
    std::optional<float> top;
    std::optional<float> bottom;
    std::optional<float> left;
    std::optional<float> right;

    void applyOver(const CellMarginPatch& over);
};

// 增量段落属性补丁
struct ParaPropsPatch {
    std::optional<ooxml::DocHAlign> align;
    std::optional<float> spaceBeforeDip;
    std::optional<float> spaceAfterDip;
    std::optional<float> lineHeightFactor;
    std::optional<float> exactLineDip;
    std::optional<bool> lineRuleExact;
    std::optional<float> indentLeftDip;
    std::optional<float> indentRightDip;
    std::optional<float> firstLineIndentDip;
    std::optional<uint32_t> shadingArgb;
    BordersPatch border;
    std::optional<uint8_t> outlineLevel;

    void applyOver(const ParaPropsPatch& over);
    ooxml::ParagraphStyle toParagraphStyle() const;
};

// 表格条件样式覆盖区域（tblStylePr type）
enum class TableCondRegion : uint8_t {
    FirstRow = 0,
    LastRow = 1,
    FirstCol = 2,
    LastCol = 3,
    Band1Horz = 4,
    Band2Horz = 5,
    Band1Vert = 6,
    Band2Vert = 7,
    Count = 8,
};

struct TableCondStyle {
    bool present = false;
    RunPropsPatch rPr;
    ParaPropsPatch pPr;
    std::optional<uint32_t> shadingArgb;
    BordersPatch borders;
    CellMarginPatch cellMar;
};

// 表格样式合成结果（表级默认）
struct ResolvedTableBase {
    ooxml::DocHAlign align = ooxml::DocHAlign::Left;
    BordersPatch borders;
    CellMarginPatch cellMar;
    std::optional<uint32_t> shadingArgb;
    RunPropsPatch rPr;
    ParaPropsPatch pPr;
};

// 单个单元格经条件样式合成后的属性
struct ResolvedTableCellStyle {
    std::optional<uint32_t> shadingArgb;
    BordersPatch borders;
    CellMarginPatch cellMar;
    RunPropsPatch rPr;
    ParaPropsPatch pPr;
};

// tblLook 标准标志位（Word 2007/2010+ 通用位掩码）
inline constexpr uint16_t kTblLookFirstRow = 0x0020u;
inline constexpr uint16_t kTblLookLastRow = 0x0040u;
inline constexpr uint16_t kTblLookFirstCol = 0x0080u;
inline constexpr uint16_t kTblLookLastCol = 0x0100u;
inline constexpr uint16_t kTblLookNoHBand = 0x0200u;
inline constexpr uint16_t kTblLookNoVBand = 0x0400u;

// 通用 WordprocessingML 属性解析辅助（供样式表与文档主体加载共用）
uint32_t parseHighlightColor(std::string_view name) noexcept;
uint32_t resolveWordColor(std::string_view rawAttrs, const ooxml::ThemePalette& theme) noexcept;
uint32_t parseShadingColor(std::string_view rawAttrs, const ooxml::ThemePalette& theme) noexcept;
ooxml::DocBorderEdge parseWordBorderEdge(std::string_view rawAttrs, const ooxml::ThemePalette& theme) noexcept;
ooxml::DocHAlign parseWordHAlign(std::string_view val, ooxml::DocHAlign fallback = ooxml::DocHAlign::Left) noexcept;
ooxml::DocVAlign parseWordVAlign(std::string_view val, ooxml::DocVAlign fallback = ooxml::DocVAlign::Top) noexcept;
uint16_t parseTblLookAttrs(std::string_view rawAttrs) noexcept;

void parseRunProps(ooxml::XmlCursor& cur,
                   const ooxml::ThemePalette& theme,
                   RunPropsPatch* out,
                   std::string* outCharStyleId = nullptr);
void parseBordersContainer(ooxml::XmlCursor& cur,
                           std::string_view endTag,
                           const ooxml::ThemePalette& theme,
                           BordersPatch* out);
void parseCellMarginContainer(ooxml::XmlCursor& cur, std::string_view endTag, CellMarginPatch* out);

struct ParsedParaPrExtra {
    std::string pStyleId;
    std::optional<int> numId;
    std::optional<int> ilvl;
    bool pageBreakBefore = false;
    bool hasSectionBreak = false;
    std::string sectHeaderRelId;
    std::string sectFooterRelId;
    RunPropsPatch paraRPr;
};

void parseParaProps(ooxml::XmlCursor& cur,
                    const ooxml::ThemePalette& theme,
                    ParaPropsPatch* out,
                    ParsedParaPrExtra* extra = nullptr);

// Word 样式表：管理 docDefaults、段落/字符/表格样式与 basedOn 递归继承
class DocxStyleSheet {
public:
    void parse(std::string_view stylesXml, const ooxml::ThemePalette& theme);

    // 解析段落级联样式（docDefaults -> basedOn 链 -> directPPr），同时输出该段落继承的 run 补丁与编号属性
    void resolveParagraph(std::string_view styleId,
                          const ParaPropsPatch* directPPr,
                          const ParaPropsPatch* tableParaPatch,
                          const RunPropsPatch* tableRunPatch,
                          ooxml::ParagraphStyle* outPara,
                          RunPropsPatch* outRunBase,
                          std::optional<int>* outNumId = nullptr,
                          std::optional<int>* outIlvl = nullptr) const;

    // 解析内联字符级联样式（baseRunPatch -> charStyle 链 -> directRPr）
    ooxml::RunStyle resolveRun(const RunPropsPatch& baseRunPatch,
                               std::string_view charStyleId,
                               const RunPropsPatch* directRPr) const;

    // 仅合成字符样式链（供外部叠加）
    void collectCharStylePatch(std::string_view charStyleId, RunPropsPatch* out) const;

    // 合成表格级默认样式（含 basedOn 递归）
    void resolveTableBase(std::string_view tableStyleId, ResolvedTableBase* out) const;

    // 按单元格行列位置与 tblLook 合成最终条件样式
    void resolveTableCell(std::string_view tableStyleId,
                          uint16_t tblLook,
                          size_t row,
                          size_t rowCount,
                          size_t col,
                          size_t colCount,
                          ResolvedTableCellStyle* out) const;

    // 查询编号样式（type="numbering"）或段落样式绑定的 numId，未绑定返回 std::nullopt
    std::optional<int> findStyleNumId(std::string_view styleId) const noexcept;

    const ooxml::ThemePalette& theme() const noexcept { return theme_; }

private:
    enum class StyleType : uint8_t {
        Paragraph = 0,
        Character = 1,
        Table = 2,
        Numbering = 3,
        Other = 4,
    };

    struct StyleDef {
        StyleType type = StyleType::Other;
        std::string id;
        std::string name;
        std::string basedOn;
        bool isDefault = false;

        ParaPropsPatch pPr;
        RunPropsPatch rPr;
        std::optional<int> numId;
        std::optional<int> ilvl;

        // 表格样式专属属性
        std::optional<ooxml::DocHAlign> tblAlign;
        std::optional<uint32_t> tblShadingArgb;
        BordersPatch tblBorders;
        CellMarginPatch tblCellMar;
        TableCondStyle cond[static_cast<size_t>(TableCondRegion::Count)];
    };

    const StyleDef* findStyle(std::string_view id) const noexcept;
    void collectParaChain(std::string_view id,
                          std::string_view stopAtStyleId,
                          int depth,
                          ParaPropsPatch* outP,
                          RunPropsPatch* outR,
                          std::optional<int>* outNumId,
                          std::optional<int>* outIlvl,
                          uint8_t* outInferredOutline) const;
    void collectCharChain(std::string_view id, int depth, RunPropsPatch* outR) const;
    void collectTableChain(std::string_view id, int depth, ResolvedTableBase* out) const;
    void collectTableCondChain(std::string_view id,
                               int depth,
                               TableCondRegion region,
                               TableCondStyle* out) const;

    ooxml::ThemePalette theme_;
    RunPropsPatch defaultRPr_;
    ParaPropsPatch defaultPPr_;
    std::string defaultParaStyleId_;
    std::string defaultTableStyleId_;
    std::unordered_map<std::string, StyleDef, ooxml::TransparentStringHash, ooxml::TransparentStringEq> styles_;
};

}  // namespace el::docx
