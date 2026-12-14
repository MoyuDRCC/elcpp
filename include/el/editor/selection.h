// 多光标选区模型（对标 CodeMirror 6 @codemirror/state/selection.ts）。
#pragma once

#include "el/editor/change.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace el::editor {

enum class CharCategory : uint8_t {
    Word = 0,
    Space = 1,
    Other = 2,
};

CharCategory classifyCodepoint(uint32_t cp);

// 单条选区/光标：anchor == head 表示纯光标；anchor > head 表示反向选区
struct SelectionRange {
    size_t anchor = 0;
    size_t head = 0;
    int goalColumn = -1;  // 上下移动时记住的视觉列；< 0 表示未设定
    int8_t assoc = 0;     // 软换行边界贴合方向：-1 贴前一行末尾，1 贴下一行行首

    size_t from() const { return anchor <= head ? anchor : head; }
    size_t to() const { return anchor <= head ? head : anchor; }
    bool empty() const { return anchor == head; }

    static SelectionRange cursor(size_t pos, int8_t assocVal = 0, int goalCol = -1) {
        return SelectionRange{ pos, pos, goalCol, assocVal };
    }
    static SelectionRange range(size_t anchorPos, size_t headPos, int goalCol = -1) {
        int8_t a = 0;
        if (anchorPos < headPos) a = -1;
        else if (anchorPos > headPos) a = 1;
        return SelectionRange{ anchorPos, headPos, goalCol, a };
    }

    SelectionRange extend(size_t newHead, int newGoalCol = -1) const {
        return SelectionRange::range(anchor, newHead, newGoalCol);
    }

    SelectionRange map(const ChangeDesc& change, int assocOverride = 0) const;

    bool operator==(const SelectionRange& o) const {
        return anchor == o.anchor && head == o.head && assoc == o.assoc;
    }
    bool operator!=(const SelectionRange& o) const { return !(*this == o); }
};

// 规范化的多光标选区集合：非空、按 from 升序、互不重叠
class EditorSelection {
public:
    EditorSelection();
    EditorSelection(const EditorSelection&) = default;
    EditorSelection(EditorSelection&& other) noexcept;
    EditorSelection& operator=(const EditorSelection&) = default;
    EditorSelection& operator=(EditorSelection&& other) noexcept;

    static EditorSelection single(size_t anchor, size_t head);
    static EditorSelection cursor(size_t pos, int8_t assoc = 0, int goalColumn = -1);
    static EditorSelection create(std::vector<SelectionRange> ranges, size_t mainIndex = 0);

    const SelectionRange& main() const {
        static constexpr SelectionRange kEmpty{ 0, 0, -1, 0 };
        return ranges_.empty() ? kEmpty : ranges_[mainIndex_];
    }
    const std::vector<SelectionRange>& ranges() const { return ranges_; }
    size_t mainIndex() const { return mainIndex_; }
    size_t size() const { return ranges_.size(); }

    EditorSelection map(const ChangeDesc& change) const;
    EditorSelection addRange(SelectionRange range, bool makeMain = true) const;
    EditorSelection replaceRange(SelectionRange range, size_t which) const;
    EditorSelection asSingle() const;

    bool operator==(const EditorSelection& o) const;
    bool operator!=(const EditorSelection& o) const { return !(*this == o); }

private:
    EditorSelection(std::vector<SelectionRange> normalized, size_t mainIdx);
    std::vector<SelectionRange> ranges_;
    size_t mainIndex_ = 0;
};

// 词与行边界查询（对齐桌面 IDE 与 CodeMirror 规则）
size_t findWordStart(const Text& doc, size_t pos);
size_t findWordEnd(const Text& doc, size_t pos);
SelectionRange wordRangeAt(const Text& doc, size_t pos);

}  // namespace el::editor
