// 纯 C++20 行级 + 行内字符级 Diff 引擎（零平台头、零 UI 依赖、无 RTTI）。
// 支持双栏对齐（Side-by-Side）、统一视图、行内精准字符级差异区间与未变更上下文折叠。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace el::editor {

enum class DiffRowKind : uint8_t {
    Equal = 0,
    Added = 1,
    Removed = 2,
    Modified = 3,
};

struct InlineDiffSpan {
    uint32_t from = 0;  // 行内 UTF-8 字节起始偏移
    uint32_t to = 0;    // 行内 UTF-8 字节结束偏移
};

struct DiffRow {
    DiffRowKind kind = DiffRowKind::Equal;
    size_t leftLine = 0;    // 1-based 原文件行号（0 表示空白对齐占位）
    size_t rightLine = 0;   // 1-based 新文件行号（0 表示空白对齐占位）
    std::string leftText;
    std::string rightText;
    std::vector<InlineDiffSpan> leftInline;   // Modified 行的左侧差异高亮区间
    std::vector<InlineDiffSpan> rightInline;  // Modified 行的右侧差异高亮区间
};

struct DiffHunk {
    size_t startRow = 0;  // 在 DiffResult::rows 中的起始下标
    size_t endRow = 0;    // 开区间结束下标
};

struct DiffOptions {
    bool ignoreTrailingWhitespace = false;
    bool ignoreWhitespace = false;       // 忽略全部空格与制表符差异（对标 git diff -w）
    bool computeInlineDiff = true;
    size_t maxMyersEditDistance = 2048;  // 超大编辑距离时分段回退，控制单次对角线追踪在 8 MB 预算内
};

struct DiffResult {
    std::vector<DiffRow> rows;
    std::vector<DiffHunk> hunks;
    size_t addedLines = 0;
    size_t removedLines = 0;
    size_t modifiedLines = 0;
    size_t equalLines = 0;
};

// 计算两段 UTF-8 文本的对齐双栏 Diff（自动规范化 \r\n → \n）
DiffResult computeDiff(std::string_view leftUtf8, std::string_view rightUtf8, const DiffOptions& opt = {});

// 计算单行内的字符/词级差异高亮区间（前后公共缀剥离 + LCS 细化）
void computeInlineDiff(std::string_view leftLine, std::string_view rightLine,
                       std::vector<InlineDiffSpan>& outLeft, std::vector<InlineDiffSpan>& outRight);

// ---------------- 三路合并引擎（3-Way Merge） ----------------

enum class MergeHunkKind : uint8_t {
    Common = 0,       // 三方一致（未改动）
    LocalChange = 1,  // 仅本地改动（自动采纳本地）
    RemoteChange = 2, // 仅远端改动（自动采纳远端）
    BothEqual = 3,    // 双方做出完全相同的修改（自动合并）
    Conflict = 4,     // 双方冲突（待人工或策略裁决）
};

struct MergeHunk {
    MergeHunkKind kind = MergeHunkKind::Common;
    size_t baseFrom = 0;   // 1-based 闭开区间起点 [baseFrom, baseTo)
    size_t baseTo = 0;
    size_t localFrom = 0;
    size_t localTo = 0;
    size_t remoteFrom = 0;
    size_t remoteTo = 0;
    std::vector<std::string> baseLines;
    std::vector<std::string> localLines;
    std::vector<std::string> remoteLines;
    std::vector<std::string> resolvedLines;  // 默认预填结果（Conflict 时含冲突标记或本地侧）
};

struct MergeResult {
    std::vector<MergeHunk> hunks;
    size_t conflictCount = 0;
    std::string mergedUtf8() const;
};

MergeResult computeMerge3Way(std::string_view baseUtf8, std::string_view localUtf8,
                             std::string_view remoteUtf8, const DiffOptions& opt = {});

}  // namespace el::editor
