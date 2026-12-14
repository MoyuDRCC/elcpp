// el_graph 原子编辑命令（接入 el::UndoStack，纯值函数工厂 + 零 RTTI）。
#pragma once

#include "el/graph/model.h"
#include "el/support/undo_stack.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace el::graph {

struct NodeBoundsSnapshot {
    NodeId id = kInvalidNodeId;
    Rect before{};
    Rect after{};
};

// 构造批量移动命令（mergeKey != 0 时，短时间窗口内可与上次移动合并为单步 Undo）
UndoCommand makeMoveNodesCommand(GraphModel& model, std::vector<NodeBoundsSnapshot> items,
                                 uint64_t mergeKey = 0);

// 构造单节点尺寸/位置变更命令
UndoCommand makeResizeNodeCommand(GraphModel& model, NodeId id, const Rect& before, const Rect& after,
                                  uint64_t mergeKey = 0);

// 构造新增节点命令（首次 redo 分配/恢复 node，undo 移除）
UndoCommand makeAddNodeCommand(GraphModel& model, GraphNode node);

// 构造删除节点命令（自动快照全部子孙节点与关联边，保证无损撤销与重做）
UndoCommand makeRemoveNodesCommand(GraphModel& model, std::vector<NodeId> ids);

// 构造新增连线命令
UndoCommand makeAddEdgeCommand(GraphModel& model, GraphEdge edge);

// 构造删除连线命令
UndoCommand makeRemoveEdgesCommand(GraphModel& model, std::vector<EdgeId> ids);

// 构造重连边端点命令
UndoCommand makeReconnectEdgeCommand(GraphModel& model, EdgeId id,
                                     NodeId nextFromNode, PortId nextFromPort,
                                     NodeId nextToNode, PortId nextToPort);

// 构造重设父容器命令（防环校验失败时命令成为安全空操作）
UndoCommand makeReparentNodeCommand(GraphModel& model, NodeId child, NodeId newParent,
                                    bool preserveWorldPosition = true);

// 便捷辅助：立即执行命令并压入 UndoStack（stack 为空时直接执行 redo）
inline void executeGraphCommand(UndoStack* stack, UndoCommand cmd) {
    if (cmd.redo) cmd.redo();
    if (stack) stack->push(std::move(cmd));
}

}  // namespace el::graph
