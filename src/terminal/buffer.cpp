// TerminalBuffer：Normal/Alt 双缓冲、环形 Scrollback 行池、区域滚屏与 TabStops 管理。
#include "term_internal.h"

#include <algorithm>

namespace el::terminal {

int TerminalLine::trimmedLength() const {
    int len = static_cast<int>(cells.size());
    while (len > 0) {
        const Cell& c = cells[static_cast<size_t>(len - 1)];
        if (c.codepoint() != 0 || c.isWideTrail() || c.isCombined()) break;
        --len;
    }
    return len;
}

}  // namespace el::terminal

namespace el::terminal::detail {

TerminalBuffer::TerminalBuffer(int cols, int rows, int maxScrollback) {
    reset(cols, rows, maxScrollback);
}

TerminalLine TerminalBuffer::makeBlankLine(const TermAttr& attr) const {
    TerminalLine line;
    line.cells.assign(static_cast<size_t>(cols_), makeBlankCell(attr));
    line.version = 1;
    return line;
}

void TerminalBuffer::reset(int cols, int rows, int maxScrollback) {
    cols_ = std::max(2, cols);
    rows_ = std::max(1, rows);
    maxScrollback_ = std::clamp(maxScrollback, 0, 100000);
    evicted_ = 0;
    lines_.clear();
    const TermAttr def{};
    for (int i = 0; i < rows_; ++i) {
        lines_.push_back(makeBlankLine(def));
    }
    x = 0;
    y = 0;
    scrollTop = 0;
    scrollBottom = rows_ - 1;
    saved = SavedCursor{};
    setupTabStops(0, 8);
}

void TerminalBuffer::clearScrollback() {
    const int base = baseY();
    if (base <= 0) return;
    lines_.erase(lines_.begin(), lines_.begin() + base);
    evicted_ += static_cast<uint64_t>(base);
}

TerminalLine& TerminalBuffer::lineAt(int absRow) {
    const int clamped = std::clamp(absRow, 0, std::max(0, totalLines() - 1));
    return lines_[static_cast<size_t>(clamped)];
}

const TerminalLine& TerminalBuffer::lineAt(int absRow) const {
    const int clamped = std::clamp(absRow, 0, std::max(0, totalLines() - 1));
    return lines_[static_cast<size_t>(clamped)];
}

const TerminalLine* TerminalBuffer::lineBySeq(uint64_t seqLine) const {
    if (seqLine < evicted_) return nullptr;
    const uint64_t rel = seqLine - evicted_;
    if (rel >= lines_.size()) return nullptr;
    return &lines_[static_cast<size_t>(rel)];
}

void TerminalBuffer::scrollUp(int top, int bottom, int count, const TermAttr& fillAttr, bool pushToHistory) {
    top = std::clamp(top, 0, rows_ - 1);
    bottom = std::clamp(bottom, top, rows_ - 1);
    const int regionH = bottom - top + 1;
    count = std::clamp(count, 1, regionH);

    const int base = baseY();
    if (pushToHistory && top == 0 && bottom == rows_ - 1 && maxScrollback_ > 0) {
        // 整屏向上滚且允许历史：达到上限时直接原地复用头部淘汰行，避免频繁堆分配
        const int maxTotal = rows_ + maxScrollback_;
        const Cell blank = makeBlankCell(fillAttr);
        for (int i = 0; i < count; ++i) {
            if (static_cast<int>(lines_.size()) >= maxTotal) {
                TerminalLine recycled = std::move(lines_.front());
                lines_.pop_front();
                ++evicted_;
                recycled.cells.assign(static_cast<size_t>(cols_), blank);
                if (recycled.sparse) {
                    recycled.sparse->combined.clear();
                    recycled.sparse->extended.clear();
                }
                recycled.isWrapped = false;
                ++recycled.version;
                lines_.push_back(std::move(recycled));
            } else {
                lines_.push_back(makeBlankLine(fillAttr));
            }
        }
        return;
    }

    // 局部滚动区（DECSTBM）或无历史 AltBuffer：原地搬移并复用滑出顶行
    const Cell blank = makeBlankCell(fillAttr);
    for (int i = 0; i < count; ++i) {
        TerminalLine recycled = std::move(lines_[static_cast<size_t>(base + top)]);
        for (int r = top; r < bottom; ++r) {
            lines_[static_cast<size_t>(base + r)] = std::move(lines_[static_cast<size_t>(base + r + 1)]);
            ++lines_[static_cast<size_t>(base + r)].version;
        }
        recycled.cells.assign(static_cast<size_t>(cols_), blank);
        if (recycled.sparse) {
            recycled.sparse->combined.clear();
            recycled.sparse->extended.clear();
        }
        recycled.isWrapped = false;
        ++recycled.version;
        lines_[static_cast<size_t>(base + bottom)] = std::move(recycled);
    }
}

void TerminalBuffer::scrollDown(int top, int bottom, int count, const TermAttr& fillAttr) {
    top = std::clamp(top, 0, rows_ - 1);
    bottom = std::clamp(bottom, top, rows_ - 1);
    const int regionH = bottom - top + 1;
    count = std::clamp(count, 1, regionH);
    const int base = baseY();
    const Cell blank = makeBlankCell(fillAttr);

    for (int i = 0; i < count; ++i) {
        TerminalLine recycled = std::move(lines_[static_cast<size_t>(base + bottom)]);
        for (int r = bottom; r > top; --r) {
            lines_[static_cast<size_t>(base + r)] = std::move(lines_[static_cast<size_t>(base + r - 1)]);
            ++lines_[static_cast<size_t>(base + r)].version;
        }
        recycled.cells.assign(static_cast<size_t>(cols_), blank);
        if (recycled.sparse) {
            recycled.sparse->combined.clear();
            recycled.sparse->extended.clear();
        }
        recycled.isWrapped = false;
        ++recycled.version;
        lines_[static_cast<size_t>(base + top)] = std::move(recycled);
    }
}

void TerminalBuffer::setupTabStops(int fromCol, int tabWidth) {
    tabWidth = std::max(1, tabWidth);
    tabs_.resize(static_cast<size_t>(cols_), 0);
    for (int c = std::max(0, fromCol); c < cols_; ++c) {
        tabs_[static_cast<size_t>(c)] = (c > 0 && (c % tabWidth) == 0) ? 1 : 0;
    }
}

int TerminalBuffer::nextTabStop(int col) const {
    for (int c = col + 1; c < cols_; ++c) {
        if (c < static_cast<int>(tabs_.size()) && tabs_[static_cast<size_t>(c)]) return c;
    }
    return cols_ - 1;
}

int TerminalBuffer::prevTabStop(int col) const {
    for (int c = col - 1; c >= 0; --c) {
        if (c < static_cast<int>(tabs_.size()) && tabs_[static_cast<size_t>(c)]) return c;
    }
    return 0;
}

void TerminalBuffer::setTabStop(int col, bool on) {
    if (col >= 0 && col < static_cast<int>(tabs_.size())) {
        tabs_[static_cast<size_t>(col)] = on ? 1 : 0;
    }
}

void TerminalBuffer::clearTabStops() {
    std::fill(tabs_.begin(), tabs_.end(), static_cast<uint8_t>(0));
}

}  // namespace el::terminal::detail
