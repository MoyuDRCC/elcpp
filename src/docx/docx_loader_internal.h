// Word (.docx) 加载器内部上下文声明（供 docx_loader.cpp 与 docx_table.cpp 共享）。
#pragma once

#include "el/docx/document.h"
#include "docx_numbering.h"
#include "docx_styles.h"
#include "drawing_theme.h"
#include "media_store_builder.h"
#include "ooxml_text_util.h"
#include "relationships.h"
#include "xml_cursor.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace el::docx {

inline constexpr size_t kMaxDocxTableCols = 256u;

template <typename Fn>
void unwrapSdtContent(ooxml::XmlCursor& cur, Fn&& onContent) {
    ooxml::forEachXmlChild(cur, "sdt", [&](const ooxml::XmlToken& st, bool isEmpty) {
        if (!isEmpty && st.name == "sdtContent") {
            onContent();
            return true;
        }
        return false;
    });
}

struct DocxParserCtx {
    const ooxml::LoadOptions& opt;
    const ooxml::RelMap& docRels;
    const ooxml::ThemePalette& theme;
    const DocxStyleSheet& styles;
    DocxNumbering& numbering;
    ooxml::MediaStoreBuilder& mediaBuilder;
    Document& doc;

    size_t paragraphCount = 0u;
    size_t tableCellCount = 0u;
    std::string headerRelId;
    std::string footerRelId;
    bool hasDefaultHeaderRef = false;
    bool hasDefaultFooterRef = false;

    uint32_t registerImageByRelId(std::string_view rId);
    std::wstring resolveHyperlinkUrl(std::string_view rawAttrs, const std::wstring& fallback) const;
    void parseSectPr(ooxml::XmlCursor& cur);
    void parseImageContainer(ooxml::XmlCursor& cur, std::string_view endTag, bool isVml,
                             const ooxml::RunStyle& style, const std::wstring& hyperlinkUrl,
                             std::vector<ooxml::InlineItem>& outInlines);
    void parseRun(ooxml::XmlCursor& cur, const RunPropsPatch& paraRunBase, const std::wstring& hyperlinkUrl,
                  bool allowPageSplit, std::vector<ooxml::InlineItem>& curInlines,
                  std::vector<std::vector<ooxml::InlineItem>>& splitSegments);
    bool dispatchParagraphToken(ooxml::XmlCursor& cur, const ooxml::XmlToken& tok, const RunPropsPatch& paraRunBase,
                                const std::wstring& hyperlinkUrl, bool allowPageSplit, std::wstring& outBookmarkId,
                                std::vector<ooxml::InlineItem>& curInlines,
                                std::vector<std::vector<ooxml::InlineItem>>& splitSegments, int depth);
    void parseInlineContainer(ooxml::XmlCursor& cur, std::string_view endTag, const RunPropsPatch& paraRunBase,
                              const std::wstring& hyperlinkUrl, bool allowPageSplit, std::wstring& outBookmarkId,
                              std::vector<ooxml::InlineItem>& curInlines,
                              std::vector<std::vector<ooxml::InlineItem>>& splitSegments, int depth);
    void parseParagraph(ooxml::XmlCursor& cur,
                        const ParaPropsPatch* tableParaPatch,
                        const RunPropsPatch* tableRunPatch,
                        float extraIndentDip,
                        bool topLevel,
                        std::vector<DocBlock>* outBlocks,
                        std::vector<ooxml::ParagraphBlock>* outParas);
    void parseTable(ooxml::XmlCursor& cur, std::vector<DocBlock>& outBlocks);
    void parseBodyBlocks(ooxml::XmlCursor& cur, std::string_view endTag, int depth);
};

}  // namespace el::docx
