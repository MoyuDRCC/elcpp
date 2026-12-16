// Word (.docx) 纯 C++20 只读文档模型与加载接口（零 UI 与平台头依赖）。
#pragma once

#include "el/ooxml/media_store.h"
#include "el/ooxml/rich_doc.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace el::docx {

enum class BlockKind : uint8_t {
    Paragraph = 0,
    Table = 1,
    PageBreak = 2,
    HorizontalRule = 3,
};

// 按 variant 承载块载荷（兼容 /GR- 零 RTTI），避免每段额外携带空白 TableBlock 内存
struct DocBlock {
    BlockKind kind = BlockKind::Paragraph;
    std::variant<std::monostate, ooxml::ParagraphBlock, ooxml::TableBlock> payload;

    static DocBlock makeParagraph(ooxml::ParagraphBlock p, BlockKind k = BlockKind::Paragraph) {
        DocBlock b;
        b.kind = k;
        b.payload.emplace<ooxml::ParagraphBlock>(std::move(p));
        return b;
    }

    static DocBlock makeTable(ooxml::TableBlock t) {
        DocBlock b;
        b.kind = BlockKind::Table;
        b.payload.emplace<ooxml::TableBlock>(std::move(t));
        return b;
    }

    static DocBlock makePageBreak() {
        DocBlock b;
        b.kind = BlockKind::PageBreak;
        return b;
    }

    const ooxml::ParagraphBlock* asParagraph() const noexcept {
        return std::get_if<ooxml::ParagraphBlock>(&payload);
    }
    ooxml::ParagraphBlock* asParagraph() noexcept {
        return std::get_if<ooxml::ParagraphBlock>(&payload);
    }
    const ooxml::TableBlock* asTable() const noexcept {
        return std::get_if<ooxml::TableBlock>(&payload);
    }
    ooxml::TableBlock* asTable() noexcept {
        return std::get_if<ooxml::TableBlock>(&payload);
    }
};

struct SectionPageSpec {
    float pageWidthDip = 794.f;    // 默认 A4 (210mm @ 96DPI)
    float pageHeightDip = 1123.f;
    float marginTop = 72.f;
    float marginBottom = 72.f;
    float marginLeft = 72.f;
    float marginRight = 72.f;
    std::wstring headerSummary;
    std::wstring footerSummary;
};

struct OutlineEntry {
    uint8_t level = 1;             // 1..6 对应 Heading 1..6
    size_t blockIndex = 0;         // 对应 Document::blocks 下标
    std::wstring title;
};

struct Document {
    std::wstring title;
    SectionPageSpec pageSpec;
    std::vector<DocBlock> blocks;
    std::vector<OutlineEntry> outline;
    std::shared_ptr<ooxml::MediaStore> media;

    static bool parseDocx(std::span<const uint8_t> bytes,
                          Document* out,
                          const ooxml::LoadOptions& opt = {},
                          std::string* outError = nullptr);

    static bool loadDocxFile(const std::wstring& path,
                             Document* out,
                             const ooxml::LoadOptions& opt = {},
                             std::string* outError = nullptr);

    bool empty() const noexcept { return blocks.empty(); }
};

}  // namespace el::docx
