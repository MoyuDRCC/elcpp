// Wadler-Lindig 通用 Doc IR 原语与紧凑内存池构建器（零 RTTI、线性时间折行）。
#pragma once

#include "el/format/options.h"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace el::format {

using DocId = uint32_t;
inline constexpr DocId kInvalidDoc = 0xFFFFFFFFu;

enum class DocKind : uint8_t {
    Text = 0,
    Concat,
    Indent,
    Dedent,
    Align,
    Group,
    Fill,
    IfBreak,
    Line,
    SoftLine,
    HardLine,
    LineSuffix,
};

struct DocNode {
    DocKind kind = DocKind::Text;
    bool flag = false;       // Group: shouldBreak
    int32_t value = 0;       // Align: spaces; Text: byte length
    uint32_t start = 0;      // Text: offset in textPool_; Concat/Fill: offset in childPool_
    uint32_t count = 0;      // Concat/Fill: child count
    DocId childA = kInvalidDoc;
    DocId childB = kInvalidDoc;
};

// 紧凑块状 Doc IR 分配池：零散小字符串均连续落入单缓冲 textPool_，严格控制内存峰值
class DocArena {
public:
    explicit DocArena(size_t reserveBytes = 0);

    DocId text(std::string_view s);
    DocId concat(std::initializer_list<DocId> items);
    DocId concatVec(const std::vector<DocId>& items);
    DocId indent(DocId child);
    DocId dedent(DocId child);
    DocId align(int spaces, DocId child);
    DocId group(DocId child, bool shouldBreak = false);
    DocId fill(const std::vector<DocId>& parts);
    DocId ifBreak(DocId breakDoc, DocId flatDoc = kInvalidDoc);
    DocId line();
    DocId softline();
    DocId hardline();
    DocId lineSuffix(DocId child);

    const std::vector<DocNode>& nodes() const { return nodes_; }
    const std::vector<DocId>& childPool() const { return childPool_; }
    std::string_view textSlice(const DocNode& n) const {
        return std::string_view(textPool_.data() + n.start, static_cast<size_t>(n.value));
    }

private:
    std::vector<DocNode> nodes_;
    std::vector<DocId> childPool_;
    std::string textPool_;
    DocId lineId_ = kInvalidDoc;
    DocId softlineId_ = kInvalidDoc;
    DocId hardlineId_ = kInvalidDoc;
};

// 以 Wadler-Lindig 两态（Flat/Break）线性遍历算法将 Doc IR 渲染为 UTF-8 文本
std::string printDoc(const DocArena& arena, DocId root, const FormatOptions& opts = {},
                     std::string_view sourceForAutoEol = {});

}  // namespace el::format
