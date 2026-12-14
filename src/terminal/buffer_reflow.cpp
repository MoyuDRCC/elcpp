// TerminalBuffer 尺寸变更与软折行重排（BufferReflow）：支持宽度放大合并与宽度缩小折行，并维护宽字符边界与光标位置。
#include "term_internal.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace el::terminal::detail {
namespace {

struct ReflowCell {
    Cell cell{};
    std::u32string combined;
    ExtendedAttr ext{};
    bool hasCombined = false;
    bool hasExt = false;
};

void extractLogicalCells(const TerminalLine& line, int limitCols, std::vector<ReflowCell>& out) {
    const int n = std::min(limitCols, line.trimmedLength());
    for (int c = 0; c < n; ++c) {
        const Cell& src = line.cells[static_cast<size_t>(c)];
        if (src.isWideTrail()) continue;  // 占位格在落盘时按 width==2 自动重新生成
        ReflowCell rc;
        rc.cell = src;
        if (src.isCombined()) {
            if (const auto* s = line.findCombined(c)) {
                rc.combined = *s;
                rc.hasCombined = true;
            }
        }
        if (src.hasExtended()) {
            if (const auto* e = line.findExtended(c)) {
                rc.ext = *e;
                rc.hasExt = true;
            }
        }
        out.push_back(std::move(rc));
    }
}

void emitWrappedChain(const std::vector<ReflowCell>& cells, int newCols, const Cell& blank,
                      std::deque<TerminalLine>& out, int cursorFlatIdx, int& outCursorLine, int& outCursorCol) {
    auto newLine = [&](bool wrapped) {
        TerminalLine l;
        l.cells.assign(static_cast<size_t>(newCols), blank);
        l.isWrapped = wrapped;
        l.version = 1;
        return l;
    };

    if (cells.empty()) {
        out.push_back(newLine(false));
        if (cursorFlatIdx >= 0) {
            outCursorLine = static_cast<int>(out.size()) - 1;
            outCursorCol = 0;
        }
        return;
    }

    TerminalLine cur = newLine(false);
    int col = 0;
    for (size_t i = 0; i < cells.size(); ++i) {
        const ReflowCell& rc = cells[i];
        const int w = std::max(1, rc.cell.width());
        if (col + w > newCols && col > 0) {
            out.push_back(std::move(cur));
            cur = newLine(true);
            col = 0;
        }
        if (static_cast<int>(i) == cursorFlatIdx) {
            outCursorLine = static_cast<int>(out.size());
            outCursorCol = col;
        }
        if (col < newCols) {
            cur.cells[static_cast<size_t>(col)] = rc.cell;
            if (rc.hasCombined || rc.hasExt) {
                if (!cur.sparse) cur.sparse = std::make_unique<LineSparseData>();
                if (rc.hasCombined) cur.sparse->combined[static_cast<uint16_t>(col)] = rc.combined;
                if (rc.hasExt) cur.sparse->extended[static_cast<uint16_t>(col)] = rc.ext;
            }
            if (w == 2 && col + 1 < newCols) {
                Cell trail = blank;
                trail.content = kCellWideTrailBit;
                trail.fg = rc.cell.fg;
                trail.bg = rc.cell.bg & ~kBgExtendedBit;
                cur.cells[static_cast<size_t>(col + 1)] = trail;
            }
            col += w;
        }
    }
    if (cursorFlatIdx >= static_cast<int>(cells.size())) {
        outCursorLine = static_cast<int>(out.size());
        outCursorCol = std::min(col, newCols - 1);
    }
    out.push_back(std::move(cur));
}

}  // namespace

void TerminalBuffer::resize(int newCols, int newRows, bool reflow, const TermAttr& fillAttr) {
    newCols = std::max(2, newCols);
    newRows = std::max(1, newRows);

    if (newCols != cols_) {
        if (reflow && !lines_.empty()) {
            const int oldAbsY = baseY() + y;
            int newAbsY = oldAbsY;
            int newX = x;

            std::deque<TerminalLine> rebuilt;
            std::vector<ReflowCell> chain;
            const Cell blank = makeBlankCell(fillAttr);

            size_t i = 0;
            while (i < lines_.size()) {
                chain.clear();
                int cursorFlat = -1;
                const size_t chainStart = i;
                size_t j = i;
                while (j < lines_.size()) {
                    if (j > chainStart && !lines_[j].isWrapped) break;
                    const size_t baseOffset = chain.size();
                    extractLogicalCells(lines_[j], cols_, chain);
                    if (static_cast<int>(j) == oldAbsY) {
                        // 将旧光标列映射进扁平单元偏移
                        int flatOffset = 0;
                        const int limit = std::min(x, lines_[j].trimmedLength());
                        for (int c = 0; c < limit; ++c) {
                            if (!lines_[j].cells[static_cast<size_t>(c)].isWideTrail()) ++flatOffset;
                        }
                        cursorFlat = static_cast<int>(baseOffset) + flatOffset;
                    }
                    ++j;
                }
                int outLine = 0;
                int outCol = 0;
                emitWrappedChain(chain, newCols, blank, rebuilt, cursorFlat, outLine, outCol);
                if (cursorFlat >= 0) {
                    newAbsY = outLine;
                    newX = outCol;
                }
                i = j;
            }

            // 先保留足够的上限以兼容后续 newRows 阶段（避免同时缩高时先按 newRows 截断再被 rows_ 补空行）
            const int maxTotal = std::max(rows_, newRows) + maxScrollback_;
            if (static_cast<int>(rebuilt.size()) > maxTotal) {
                const int drop = static_cast<int>(rebuilt.size()) - maxTotal;
                rebuilt.erase(rebuilt.begin(), rebuilt.begin() + drop);
                evicted_ += static_cast<uint64_t>(drop);
                newAbsY = std::max(0, newAbsY - drop);
            }
            lines_.swap(rebuilt);
            cols_ = newCols;

            // 补齐不足当前 rows_ 的行，保持 y 与当前 rows_ 下的 baseY() 一致，供后续 newRows 处理衔接
            while (static_cast<int>(lines_.size()) < rows_) {
                lines_.push_back(makeBlankLine(fillAttr));
            }
            const int curBase = std::max(0, static_cast<int>(lines_.size()) - rows_);
            y = std::clamp(newAbsY - curBase, 0, rows_ - 1);
            x = std::clamp(newX, 0, newCols - 1);
        } else {
            // AltBuffer 不重排软折行，只按新列宽截断或补空白
            const Cell blank = makeBlankCell(fillAttr);
            for (TerminalLine& line : lines_) {
                if (newCols < cols_) {
                    line.cells.resize(static_cast<size_t>(newCols));
                    bool clearedLastWide = false;
                    if (newCols > 0 && line.cells.back().width() == 2) {
                        line.cells.back() = blank;
                        clearedLastWide = true;
                    }
                    if (line.sparse) {
                        const int pruneFrom = clearedLastWide ? (newCols - 1) : newCols;
                        for (auto it = line.sparse->combined.begin(); it != line.sparse->combined.end();) {
                            it = (it->first >= pruneFrom) ? line.sparse->combined.erase(it) : std::next(it);
                        }
                        for (auto it = line.sparse->extended.begin(); it != line.sparse->extended.end();) {
                            it = (it->first >= pruneFrom) ? line.sparse->extended.erase(it) : std::next(it);
                        }
                    }
                } else {
                    line.cells.resize(static_cast<size_t>(newCols), blank);
                }
                ++line.version;
            }
            cols_ = newCols;
            x = std::clamp(x, 0, newCols - 1);
        }
        setupTabStops(0, 8);
    }

    if (newRows != rows_) {
        if (newRows > rows_) {
            const int add = newRows - rows_;
            if (reflow && baseY() > 0) {
                // Normal 缓冲拉高时把历史行重新拉入可视区
                const int pull = std::min(add, baseY());
                y = std::min(newRows - 1, y + pull);
                for (int i = pull; i < add; ++i) {
                    lines_.push_back(makeBlankLine(fillAttr));
                }
            } else {
                for (int i = 0; i < add; ++i) {
                    lines_.push_back(makeBlankLine(fillAttr));
                }
            }
        } else {
            const int shrink = rows_ - newRows;
            if (reflow) {
                const int oldAbsY = baseY() + y;
                const int overflow = std::max(0, y - (newRows - 1));
                int removableBottom = shrink - overflow;
                // 若尾部有多余空行（且在当前光标之后），优先回收，避免把内容无效顶入 scrollback
                while (removableBottom > 0 && static_cast<int>(lines_.size()) - 1 > oldAbsY &&
                       static_cast<int>(lines_.size()) > newRows && lines_.back().trimmedLength() == 0) {
                    lines_.pop_back();
                    --removableBottom;
                }
                rows_ = newRows;
                scrollTop = 0;
                scrollBottom = rows_ - 1;
                y = std::clamp(oldAbsY - baseY(), 0, rows_ - 1);
            } else {
                // AltBuffer 直接裁切到 newRows
                const int oldBase = baseY();
                if (oldBase > 0) {
                    lines_.erase(lines_.begin(), lines_.begin() + oldBase);
                }
                if (static_cast<int>(lines_.size()) > newRows) {
                    lines_.resize(static_cast<size_t>(newRows));
                }
                rows_ = newRows;
                scrollTop = 0;
                scrollBottom = rows_ - 1;
                y = std::clamp(y, 0, rows_ - 1);
            }
        }
        if (rows_ != newRows) {
            rows_ = newRows;
            scrollTop = 0;
            scrollBottom = rows_ - 1;
            y = std::clamp(y, 0, rows_ - 1);
        }
        if (reflow) {
            const int finalMaxTotal = rows_ + maxScrollback_;
            if (static_cast<int>(lines_.size()) > finalMaxTotal) {
                const int drop = static_cast<int>(lines_.size()) - finalMaxTotal;
                lines_.erase(lines_.begin(), lines_.begin() + drop);
                evicted_ += static_cast<uint64_t>(drop);
            }
        }
    }
}

}  // namespace el::terminal::detail
