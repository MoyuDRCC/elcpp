// 通用撤销重做栈（纯 C++20，零 UI / 内核 / 平台头，零 RTTI）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace el {

// 单条可撤销命令：支持基于时间窗与 mergeKey 的连续操作合并
struct UndoCommand {
    std::string label;
    uint64_t mergeKey = 0;
    std::function<void()> undo;
    std::function<void()> redo;
    std::function<bool(const UndoCommand& newer)> mergeWith;
};

// 通用命令历史栈：支持嵌套事务组（beginGroup/endGroup）、容量上限裁剪与脏基线追踪
class UndoStack {
public:
    explicit UndoStack(size_t maxSteps = 200, int mergeWindowMs = 450);
    ~UndoStack();

    UndoStack(const UndoStack&) = delete;
    UndoStack& operator=(const UndoStack&) = delete;
    UndoStack(UndoStack&&) noexcept;
    UndoStack& operator=(UndoStack&&) noexcept;

    void push(UndoCommand cmd);
    void beginGroup(std::string label);
    void endGroup();

    bool canUndo() const;
    bool canRedo() const;
    bool undo();
    bool redo();
    void clear();

    void markClean();
    bool isClean() const;

    size_t count() const;
    size_t index() const;
    std::string undoLabel() const;
    std::string redoLabel() const;

    void setOnChange(std::function<void()> cb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace el
