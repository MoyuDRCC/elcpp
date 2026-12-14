// 通用撤销重做栈实现：支持同键时间窗合并、嵌套事务组与脏基线追踪。
#include "el/support/undo_stack.h"

#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>

namespace el {

struct UndoStack::Impl {
    struct GroupFrame {
        std::string label;
        std::vector<UndoCommand> commands;
    };

    size_t maxSteps = 200;
    int mergeWindowMs = 450;
    std::vector<UndoCommand> items;
    size_t cursor = 0;
    size_t cleanIndex = 0;
    bool cleanValid = true;
    std::chrono::steady_clock::time_point lastPushTime{};
    bool hasLastPush = false;
    std::vector<GroupFrame> groupStack;
    std::function<void()> onChange;

    void notify() {
        if (onChange) onChange();
    }

    void pushFinal(UndoCommand cmd) {
        const auto now = std::chrono::steady_clock::now();

        // 若 redo 分支已被放弃且 cleanIndex 位于其上，基线将永远不可达
        if (cursor < items.size()) {
            if (cleanValid && cleanIndex > cursor) {
                cleanValid = false;
            }
            items.erase(items.begin() + static_cast<std::ptrdiff_t>(cursor), items.end());
        }

        // 仅在 mergeWindowMs > 0 时启用时间窗同键合并
        if (mergeWindowMs > 0 && cmd.mergeKey != 0 && cursor > 0 && cursor == items.size() && hasLastPush &&
            !(cleanValid && cleanIndex == cursor)) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPushTime).count();
            UndoCommand& top = items.back();
            if (elapsed <= mergeWindowMs && top.mergeKey == cmd.mergeKey && top.mergeWith && top.mergeWith(cmd)) {
                lastPushTime = now;
                notify();
                return;
            }
        }

        items.push_back(std::move(cmd));
        cursor = items.size();
        lastPushTime = now;
        hasLastPush = true;

        // 超出容量上限时从底部裁剪最旧命令，并同步平移 cleanIndex
        if (maxSteps > 0 && items.size() > maxSteps) {
            const size_t drop = items.size() - maxSteps;
            items.erase(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(drop));
            cursor -= drop;
            if (cleanValid) {
                if (cleanIndex < drop) {
                    cleanValid = false;
                } else {
                    cleanIndex -= drop;
                }
            }
        }
        notify();
    }
};

UndoStack::UndoStack(size_t maxSteps, int mergeWindowMs) : impl_(std::make_unique<Impl>()) {
    impl_->maxSteps = maxSteps;
    impl_->mergeWindowMs = std::max(0, mergeWindowMs);
}

UndoStack::~UndoStack() = default;
UndoStack::UndoStack(UndoStack&&) noexcept = default;
UndoStack& UndoStack::operator=(UndoStack&&) noexcept = default;

void UndoStack::push(UndoCommand cmd) {
    if (!impl_->groupStack.empty()) {
        impl_->groupStack.back().commands.push_back(std::move(cmd));
        return;
    }
    impl_->pushFinal(std::move(cmd));
}

void UndoStack::beginGroup(std::string label) {
    impl_->groupStack.push_back(Impl::GroupFrame{ std::move(label), {} });
}

void UndoStack::endGroup() {
    if (impl_->groupStack.empty()) return;
    Impl::GroupFrame frame = std::move(impl_->groupStack.back());
    impl_->groupStack.pop_back();
    if (frame.commands.empty()) return;

    UndoCommand grouped;
    grouped.label = std::move(frame.label);
    if (frame.commands.size() == 1) {
        if (grouped.label.empty()) grouped.label = std::move(frame.commands[0].label);
        grouped.mergeKey = frame.commands[0].mergeKey;
        grouped.undo = std::move(frame.commands[0].undo);
        grouped.redo = std::move(frame.commands[0].redo);
        grouped.mergeWith = std::move(frame.commands[0].mergeWith);
    } else {
        auto sharedCmds = std::make_shared<std::vector<UndoCommand>>(std::move(frame.commands));
        grouped.undo = [sharedCmds]() {
            for (auto it = sharedCmds->rbegin(); it != sharedCmds->rend(); ++it) {
                if (it->undo) it->undo();
            }
        };
        grouped.redo = [sharedCmds]() {
            for (auto& c : *sharedCmds) {
                if (c.redo) c.redo();
            }
        };
    }

    if (!impl_->groupStack.empty()) {
        impl_->groupStack.back().commands.push_back(std::move(grouped));
    } else {
        impl_->pushFinal(std::move(grouped));
    }
}

bool UndoStack::canUndo() const {
    return impl_->cursor > 0;
}

bool UndoStack::canRedo() const {
    return impl_->cursor < impl_->items.size();
}

bool UndoStack::undo() {
    if (!impl_->groupStack.empty() || !canUndo()) return false;
    --impl_->cursor;
    impl_->hasLastPush = false;
    // 拷贝回调后再执行，防止回调重入 clear()/push() 引发悬垂引用
    std::function<void()> fn = impl_->items[impl_->cursor].undo;
    if (fn) fn();
    impl_->notify();
    return true;
}

bool UndoStack::redo() {
    if (!impl_->groupStack.empty() || !canRedo()) return false;
    std::function<void()> fn = impl_->items[impl_->cursor].redo;
    ++impl_->cursor;
    impl_->hasLastPush = false;
    if (fn) fn();
    impl_->notify();
    return true;
}

void UndoStack::clear() {
    impl_->items.clear();
    impl_->groupStack.clear();
    impl_->cursor = 0;
    impl_->cleanIndex = 0;
    impl_->cleanValid = true;
    impl_->hasLastPush = false;
    impl_->notify();
}

void UndoStack::markClean() {
    impl_->cleanIndex = impl_->cursor;
    impl_->cleanValid = true;
    impl_->notify();
}

bool UndoStack::isClean() const {
    return impl_->cleanValid && impl_->cursor == impl_->cleanIndex;
}

size_t UndoStack::count() const {
    return impl_->items.size();
}

size_t UndoStack::index() const {
    return impl_->cursor;
}

std::string UndoStack::undoLabel() const {
    return canUndo() ? impl_->items[impl_->cursor - 1].label : std::string{};
}

std::string UndoStack::redoLabel() const {
    return canRedo() ? impl_->items[impl_->cursor].label : std::string{};
}

void UndoStack::setOnChange(std::function<void()> cb) {
    impl_->onChange = std::move(cb);
}

}  // namespace el
