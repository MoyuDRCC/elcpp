// 多光标选区规整、映射与词/行边界计算实现（对标 CodeMirror 6 selection.ts）。
#include "el/editor/selection.h"
#include "editor_internal.h"

#include <algorithm>

namespace el::editor {

CharCategory classifyCodepoint(uint32_t cp) {
    if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n' || cp == 0x00A0u || cp == 0x3000u) {
        return CharCategory::Space;
    }
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') || cp == '_') {
        return CharCategory::Word;
    }
    // 排除 Latin-1 乘除号 × (U+00D7) 与 ÷ (U+00F7)
    if (cp == 0x00D7u || cp == 0x00F7u) return CharCategory::Other;
    // 拉丁扩展、希腊、西里尔、假名、韩文及 CJK 统一表意文字归类为 Word，便于按词跳跃与双击选词
    if (cp >= 0x00C0u && cp <= 0x02AFu) return CharCategory::Word;
    if (cp >= 0x0370u && cp <= 0x052Fu) return CharCategory::Word;
    if (cp >= 0x1100u && cp <= 0x11FFu) return CharCategory::Word;
    if (cp >= 0x3040u && cp <= 0x30FFu) return CharCategory::Word;
    if (cp >= 0x3400u && cp <= 0x4DBFu) return CharCategory::Word;
    if (cp >= 0x4E00u && cp <= 0x9FFFu) return CharCategory::Word;
    if (cp >= 0xAC00u && cp <= 0xD7AFu) return CharCategory::Word;
    return CharCategory::Other;
}

SelectionRange SelectionRange::map(const ChangeDesc& change, int assocOverride) const {
    if (empty()) {
        const int a = assocOverride != 0 ? assocOverride : (assoc != 0 ? static_cast<int>(assoc) : 1);
        const size_t mapped = change.mapPos(head, a);
        return SelectionRange::cursor(mapped, assoc);
    }
    const size_t newFrom = change.mapPos(from(), 1);
    const size_t newTo = change.mapPos(to(), -1);
    if (newTo < newFrom) {
        return SelectionRange::cursor(newFrom);
    }
    if (anchor <= head) {
        return SelectionRange::range(newFrom, newTo);
    }
    return SelectionRange::range(newTo, newFrom);
}

EditorSelection::EditorSelection() : ranges_{ SelectionRange::cursor(0) }, mainIndex_(0) {}

EditorSelection::EditorSelection(EditorSelection&& other) noexcept
    : ranges_(std::move(other.ranges_)),
      mainIndex_(other.mainIndex_) {
    if (ranges_.empty()) mainIndex_ = 0;
    else if (mainIndex_ >= ranges_.size()) mainIndex_ = ranges_.size() - 1;
    other.mainIndex_ = 0;
}

EditorSelection& EditorSelection::operator=(EditorSelection&& other) noexcept {
    if (this != &other) {
        ranges_ = std::move(other.ranges_);
        if (ranges_.empty()) mainIndex_ = 0;
        else mainIndex_ = std::min(other.mainIndex_, ranges_.size() - 1);
        other.mainIndex_ = 0;
    }
    return *this;
}

EditorSelection::EditorSelection(std::vector<SelectionRange> normalized, size_t mainIdx)
    : ranges_(std::move(normalized)), mainIndex_(mainIdx) {}

EditorSelection EditorSelection::single(size_t anchor, size_t head) {
    return EditorSelection({ SelectionRange::range(anchor, head) }, 0);
}

EditorSelection EditorSelection::cursor(size_t pos, int8_t assoc, int goalColumn) {
    return EditorSelection({ SelectionRange::cursor(pos, assoc, goalColumn) }, 0);
}

EditorSelection EditorSelection::create(std::vector<SelectionRange> ranges, size_t mainIndex) {
    if (ranges.empty()) return EditorSelection();
    if (mainIndex >= ranges.size()) mainIndex = ranges.size() - 1;

    struct Tagged {
        SelectionRange r;
        bool isMain = false;
    };
    std::vector<Tagged> items;
    items.reserve(ranges.size());
    for (size_t i = 0; i < ranges.size(); ++i) {
        items.push_back(Tagged{ ranges[i], i == mainIndex });
    }
    std::stable_sort(items.begin(), items.end(), [](const Tagged& a, const Tagged& b) {
        if (a.r.from() != b.r.from()) return a.r.from() < b.r.from();
        return a.r.to() < b.r.to();
    });

    std::vector<SelectionRange> merged;
    merged.reserve(items.size());
    size_t newMain = 0;

    for (const auto& item : items) {
        if (!merged.empty()) {
            SelectionRange& prev = merged.back();
            // 重叠或相同光标自动合并（对齐 CM6 normalize）
            const bool touches = prev.to() > item.r.from() ||
                                 (prev.to() == item.r.from() && (prev.empty() || item.r.empty()));
            if (touches) {
                const size_t f = std::min(prev.from(), item.r.from());
                const size_t t = std::max(prev.to(), item.r.to());
                const bool reversed = (item.isMain ? (item.r.anchor > item.r.head) : (prev.anchor > prev.head));
                prev = reversed ? SelectionRange::range(t, f) : SelectionRange::range(f, t);
                if (item.isMain) newMain = merged.size() - 1;
                continue;
            }
        }
        if (item.isMain) newMain = merged.size();
        merged.push_back(item.r);
    }

    return EditorSelection(std::move(merged), newMain);
}

EditorSelection EditorSelection::map(const ChangeDesc& change) const {
    if (change.empty()) return *this;
    std::vector<SelectionRange> mapped;
    mapped.reserve(ranges_.size());
    for (const auto& r : ranges_) mapped.push_back(r.map(change));
    return create(std::move(mapped), mainIndex_);
}

EditorSelection EditorSelection::addRange(SelectionRange range, bool makeMain) const {
    std::vector<SelectionRange> next = ranges_;
    next.push_back(range);
    const size_t targetMain = makeMain ? (next.size() - 1) : mainIndex_;
    return create(std::move(next), targetMain);
}

EditorSelection EditorSelection::replaceRange(SelectionRange range, size_t which) const {
    std::vector<SelectionRange> next = ranges_;
    if (which >= next.size()) which = mainIndex_;
    next[which] = range;
    return create(std::move(next), mainIndex_);
}

EditorSelection EditorSelection::asSingle() const {
    if (ranges_.size() == 1) return *this;
    return EditorSelection({ ranges_[mainIndex_] }, 0);
}

bool EditorSelection::operator==(const EditorSelection& o) const {
    return mainIndex_ == o.mainIndex_ && ranges_ == o.ranges_;
}

size_t findWordStart(const Text& doc, size_t pos) {
    pos = doc.clampBoundary(pos);
    if (pos == 0) return 0;
    const LineInfo li = doc.lineAt(pos);
    if (pos == li.from) return pos - 1;  // 跨过上一行换行符

    size_t cur = pos - li.from;
    // 先跳过紧邻的空格
    while (cur > 0) {
        const size_t prev = detail::prevUtf8InStr(li.text, cur);
        if (classifyCodepoint(detail::decodeUtf8(li.text, prev)) != CharCategory::Space) break;
        cur = prev;
    }
    if (cur == 0) return li.from;
    const size_t firstPrev = detail::prevUtf8InStr(li.text, cur);
    const CharCategory cat = classifyCodepoint(detail::decodeUtf8(li.text, firstPrev));
    cur = firstPrev;
    while (cur > 0) {
        const size_t prev = detail::prevUtf8InStr(li.text, cur);
        if (classifyCodepoint(detail::decodeUtf8(li.text, prev)) != cat) break;
        cur = prev;
    }
    return li.from + cur;
}

size_t findWordEnd(const Text& doc, size_t pos) {
    pos = doc.clampBoundary(pos);
    if (pos >= doc.length()) return doc.length();
    const LineInfo li = doc.lineAt(pos);
    if (pos == li.to) return std::min(doc.length(), pos + 1);

    size_t cur = pos - li.from;
    while (cur < li.text.size()) {
        size_t len = 0;
        const uint32_t cp = detail::decodeUtf8(li.text, cur, &len);
        if (classifyCodepoint(cp) != CharCategory::Space) break;
        cur += len > 0 ? len : 1;
    }
    if (cur >= li.text.size()) return li.to;
    size_t len = 0;
    const CharCategory cat = classifyCodepoint(detail::decodeUtf8(li.text, cur, &len));
    cur += len > 0 ? len : 1;
    while (cur < li.text.size()) {
        const uint32_t cp = detail::decodeUtf8(li.text, cur, &len);
        if (classifyCodepoint(cp) != cat) break;
        cur += len > 0 ? len : 1;
    }
    return li.from + cur;
}

SelectionRange wordRangeAt(const Text& doc, size_t pos) {
    pos = doc.clampBoundary(pos);
    const LineInfo li = doc.lineAt(pos);
    if (li.text.empty()) return SelectionRange::cursor(li.from);

    size_t rel = pos - li.from;
    if (rel >= li.text.size()) rel = detail::prevUtf8InStr(li.text, li.text.size());
    size_t len = 0;
    const CharCategory cat = classifyCodepoint(detail::decodeUtf8(li.text, rel, &len));

    size_t start = rel;
    while (start > 0) {
        const size_t prev = detail::prevUtf8InStr(li.text, start);
        if (classifyCodepoint(detail::decodeUtf8(li.text, prev)) != cat) break;
        start = prev;
    }
    size_t end = rel + (len > 0 ? len : 1);
    while (end < li.text.size()) {
        const uint32_t cp = detail::decodeUtf8(li.text, end, &len);
        if (classifyCodepoint(cp) != cat) break;
        end += len > 0 ? len : 1;
    }
    return SelectionRange::range(li.from + start, li.from + end);
}

}  // namespace el::editor
