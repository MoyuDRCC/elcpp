// 撤销/重做历史状态机实现（对标 CodeMirror 6 commands/src/history.ts）。
#include "el/editor/document.h"
#include "editor_internal.h"

#include <algorithm>

namespace el::editor {

namespace {

void computeEditSpan(const ChangeDesc& changes, size_t& outFromA, size_t& outToA,
                     size_t& outFromB, size_t& outToB, bool& outHas) {
    outHas = false;
    changes.iterChangedRanges(
        [&](size_t fa, size_t ta, size_t fb, size_t tb) {
            if (!outHas) {
                outFromA = fa;
                outToA = ta;
                outFromB = fb;
                outToB = tb;
                outHas = true;
            } else {
                outFromA = std::min(outFromA, fa);
                outToA = std::max(outToA, ta);
                outFromB = std::min(outFromB, fb);
                outToB = std::max(outToB, tb);
            }
        },
        false);
}

}  // namespace

void HistoryState::clear() {
    done_.clear();
    undone_.clear();
    doneBytes_ = 0;
    undoneBytes_ = 0;
}

void HistoryState::trimToBudget(std::deque<Entry>& stack, size_t& stackBytes, int maxDepth, size_t maxBytes) {
    const size_t limit = maxDepth > 0 ? static_cast<size_t>(maxDepth) : 1;
    while (stack.size() > limit) {
        stackBytes = (stackBytes > stack.front().bytes) ? (stackBytes - stack.front().bytes) : 0;
        stack.pop_front();
    }
    while (stack.size() > 1 && stackBytes > maxBytes) {
        stackBytes = (stackBytes > stack.front().bytes) ? (stackBytes - stack.front().bytes) : 0;
        stack.pop_front();
    }
}

void HistoryState::record(const Transaction& tr, const Text& docBefore, const EditorSelection& selBefore,
                          int maxDepth, size_t maxBytes, double groupDelayMs) {
    if (!tr.docChanged) return;

    if (!tr.addToHistory) {
        // 非入栈编辑（如远端同步或外部程序化修改）：按 CM6 历史代数逐层通过 ChangeDesc 映射现有撤销/重做栈，
        // 在不丢失历史的前提下严格维持每条记录的文档长度不变式。
        auto mapStack = [&](std::deque<Entry>& stack, size_t& stackBytes) {
            if (stack.empty()) return;
            ChangeDesc ext = tr.changes.desc();
            std::deque<Entry> kept;
            stackBytes = 0;
            // 从栈顶（距当前态最近）向栈底逆序推进
            for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
                Entry e = std::move(*it);
                if (e.changes.length() != ext.length()) {
                    break;
                }
                const ChangeDesc oldChangeDesc = e.changes.desc();
                ChangeSet mapped = e.changes.map(ext, true);
                ChangeDesc nextExt = ext.mapDesc(oldChangeDesc, false);
                e.selection = e.selection.map(nextExt);
                e.hasEditSpan = false;
                ext = std::move(nextExt);
                if (!mapped.empty()) {
                    e.changes = std::move(mapped);
                    e.bytes = e.changes.approxMemoryBytes() + sizeof(Entry);
                    stackBytes += e.bytes;
                    kept.push_front(std::move(e));
                }
            }
            stack = std::move(kept);
        };
        mapStack(done_, doneBytes_);
        mapStack(undone_, undoneBytes_);
        trimToBudget(done_, doneBytes_, maxDepth, maxBytes);
        trimToBudget(undone_, undoneBytes_, maxDepth, maxBytes);
        return;
    }

    // 新的编辑清空重做栈
    undone_.clear();
    undoneBytes_ = 0;

    const bool isoBefore =
        tr.isolateHistory == HistoryIsolation::Before || tr.isolateHistory == HistoryIsolation::Full;
    const bool isoAfter =
        tr.isolateHistory == HistoryIsolation::After || tr.isolateHistory == HistoryIsolation::Full;

    ChangeSet inv = tr.changes.invert(docBefore);
    const double now = tr.timestampMs > 0.0 ? tr.timestampMs : detail::monotonicMs();

    size_t fromA = 0, toA = 0, fromB = 0, toB = 0;
    bool hasSpan = false;
    computeEditSpan(tr.changes.desc(), fromA, toA, fromB, toB, hasSpan);

    // 与栈顶尝试时间窗口 + 位置相邻性合并（对齐 CM6 isAdjacent：跨行点击后的输入不会误并入上一段撤销组）
    if (!done_.empty() && !isoBefore && !done_.back().isolated) {
        Entry& top = done_.back();
        const bool sameEvent = !tr.userEvent.empty() && top.userEvent == tr.userEvent &&
                               (tr.userEvent == "input.type" || tr.userEvent == "delete.backward" ||
                                tr.userEvent == "delete.forward");
        const bool withinTime = (now >= top.timestampMs) && ((now - top.timestampMs) <= groupDelayMs);
        const bool adjacent = hasSpan && top.hasEditSpan &&
                              (fromA <= top.lastEditTo && toA >= top.lastEditFrom);
        if (sameEvent && withinTime && adjacent) {
            ChangeSet composed = inv.compose(top.changes);
            const size_t newBytes = composed.approxMemoryBytes() + sizeof(Entry);
            doneBytes_ = (doneBytes_ > top.bytes) ? (doneBytes_ - top.bytes) : 0;
            top.changes = std::move(composed);
            top.timestampMs = now;
            top.isolated = isoAfter;
            top.bytes = newBytes;
            top.lastEditFrom = std::min(fromB, tr.changes.mapPos(top.lastEditFrom, -1));
            top.lastEditTo = std::max(toB, tr.changes.mapPos(top.lastEditTo, 1));
            top.hasEditSpan = true;
            doneBytes_ += newBytes;
            trimToBudget(done_, doneBytes_, maxDepth, maxBytes);
            return;
        }
    }

    Entry e;
    e.bytes = inv.approxMemoryBytes() + sizeof(Entry);
    e.changes = std::move(inv);
    e.selection = selBefore;
    e.timestampMs = now;
    e.userEvent = tr.userEvent;
    e.isolated = isoAfter;
    e.lastEditFrom = fromB;
    e.lastEditTo = toB;
    e.hasEditSpan = hasSpan;
    doneBytes_ += e.bytes;
    done_.push_back(std::move(e));
    trimToBudget(done_, doneBytes_, maxDepth, maxBytes);
}

std::optional<HistoryState::PopResult> HistoryState::popUndo(const Text& currentDoc,
                                                             const EditorSelection& currentSel,
                                                             int maxDepth, size_t maxBytes) {
    if (done_.empty()) return std::nullopt;
    Entry top = std::move(done_.back());
    done_.pop_back();
    doneBytes_ = (doneBytes_ > top.bytes) ? (doneBytes_ - top.bytes) : 0;

    // 反向入重做栈
    Entry redoEntry;
    redoEntry.changes = top.changes.invert(currentDoc);
    redoEntry.selection = currentSel;
    redoEntry.timestampMs = detail::monotonicMs();
    redoEntry.isolated = true;
    redoEntry.bytes = redoEntry.changes.approxMemoryBytes() + sizeof(Entry);
    undoneBytes_ += redoEntry.bytes;
    undone_.push_back(std::move(redoEntry));
    trimToBudget(undone_, undoneBytes_, maxDepth, maxBytes);

    return PopResult{ std::move(top.changes), std::move(top.selection) };
}

std::optional<HistoryState::PopResult> HistoryState::popRedo(const Text& currentDoc,
                                                             const EditorSelection& currentSel,
                                                             int maxDepth, size_t maxBytes) {
    if (undone_.empty()) return std::nullopt;
    Entry top = std::move(undone_.back());
    undone_.pop_back();
    undoneBytes_ = (undoneBytes_ > top.bytes) ? (undoneBytes_ - top.bytes) : 0;

    Entry undoEntry;
    undoEntry.changes = top.changes.invert(currentDoc);
    undoEntry.selection = currentSel;
    undoEntry.timestampMs = detail::monotonicMs();
    undoEntry.isolated = true;
    undoEntry.bytes = undoEntry.changes.approxMemoryBytes() + sizeof(Entry);
    doneBytes_ += undoEntry.bytes;
    done_.push_back(std::move(undoEntry));
    trimToBudget(done_, doneBytes_, maxDepth, maxBytes);

    return PopResult{ std::move(top.changes), std::move(top.selection) };
}

}  // namespace el::editor
