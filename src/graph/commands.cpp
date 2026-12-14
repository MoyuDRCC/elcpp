// el_graph UndoStack 命令工厂实现：无损失节点删除快照、同键拖拽合并。
#include "el/graph/commands.h"

#include <algorithm>
#include <memory>
#include <unordered_set>

namespace el::graph {

UndoCommand makeMoveNodesCommand(GraphModel& model, std::vector<NodeBoundsSnapshot> items,
                                 uint64_t mergeKey) {
    // 不在 State 内保存捕获自身的 std::function，杜绝 shared_ptr 循环引用；合并时仅追加后续增量 DAG
    struct State {
        GraphModel& model;
        std::vector<NodeBoundsSnapshot> items;
        std::vector<std::function<void()>> mergedRedos;
    };
    auto st = std::make_shared<State>(State{ model, std::move(items), {} });

    UndoCommand cmd;
    cmd.label = "Move Nodes";
    cmd.mergeKey = mergeKey;
    cmd.undo = [st] {
        for (const auto& it : st->items) st->model.setNodeBounds(it.id, it.before);
    };
    cmd.redo = [st] {
        for (const auto& it : st->items) st->model.setNodeBounds(it.id, it.after);
        for (const auto& fn : st->mergedRedos) {
            if (fn) fn();
        }
    };
    cmd.mergeWith = [st](const UndoCommand& newer) {
        if (newer.redo) {
            st->mergedRedos.push_back(newer.redo);
            return true;
        }
        return false;
    };
    return cmd;
}

UndoCommand makeResizeNodeCommand(GraphModel& model, NodeId id, const Rect& before, const Rect& after,
                                  uint64_t mergeKey) {
    return makeMoveNodesCommand(model, { NodeBoundsSnapshot{ id, before, after } }, mergeKey);
}

UndoCommand makeAddNodeCommand(GraphModel& model, GraphNode node) {
    auto st = std::make_shared<GraphNode>(std::move(node));
    auto m = &model;
    UndoCommand cmd;
    cmd.label = "Add Node";
    cmd.redo = [m, st] {
        if (st->id == kInvalidNodeId) {
            st->id = m->addNode(*st);
            if (const auto* added = m->findNode(st->id)) st->parentId = added->parentId;
        } else if (!m->restoreNode(*st)) {
            st->id = m->addNode(*st);
            if (const auto* added = m->findNode(st->id)) st->parentId = added->parentId;
        }
    };
    cmd.undo = [m, st] {
        if (st->id != kInvalidNodeId) m->removeNode(st->id, true);
    };
    return cmd;
}

UndoCommand makeRemoveNodesCommand(GraphModel& model, std::vector<NodeId> ids) {
    struct State {
        GraphModel& model;
        std::vector<NodeId> targetIds;
        std::vector<GraphNode> savedNodes;
        std::vector<GraphEdge> savedEdges;
        bool captured = false;

        void capture() {
            if (captured) return;
            captured = true;
            std::unordered_set<NodeId> removeSet(targetIds.begin(), targetIds.end());
            bool added = true;
            while (added) {
                added = false;
                for (const auto& n : model.nodes()) {
                    if (!removeSet.count(n.id) && removeSet.count(n.parentId)) {
                        removeSet.insert(n.id);
                        added = true;
                    }
                }
            }
            // 按祖先先于子孙排序，保证 restoreNode 时父子引用顺序清晰
            std::vector<GraphNode> flat;
            for (const auto& n : model.nodes()) {
                if (removeSet.count(n.id)) flat.push_back(n);
            }
            std::unordered_set<NodeId> placed;
            while (savedNodes.size() < flat.size()) {
                bool progress = false;
                for (const auto& n : flat) {
                    if (placed.count(n.id)) continue;
                    if (!removeSet.count(n.parentId) || placed.count(n.parentId)) {
                        savedNodes.push_back(n);
                        placed.insert(n.id);
                        progress = true;
                    }
                }
                if (!progress) {
                    for (const auto& n : flat) {
                        if (!placed.count(n.id)) {
                            savedNodes.push_back(n);
                            placed.insert(n.id);
                        }
                    }
                }
            }
            for (const auto& e : model.edges()) {
                if (removeSet.count(e.fromNode) || removeSet.count(e.toNode)) {
                    savedEdges.push_back(e);
                }
            }
        }
    };
    auto st = std::make_shared<State>(State{ model, std::move(ids), {}, {}, false });

    UndoCommand cmd;
    cmd.label = "Delete Nodes";
    cmd.redo = [st] {
        st->capture();
        for (NodeId id : st->targetIds) {
            st->model.removeNode(id, true);
        }
    };
    cmd.undo = [st] {
        for (const auto& n : st->savedNodes) st->model.restoreNode(n);
        for (const auto& e : st->savedEdges) st->model.restoreEdge(e);
    };
    return cmd;
}

UndoCommand makeAddEdgeCommand(GraphModel& model, GraphEdge edge) {
    auto st = std::make_shared<GraphEdge>(std::move(edge));
    auto m = &model;
    UndoCommand cmd;
    cmd.label = "Add Edge";
    cmd.redo = [m, st] {
        if (st->id == kInvalidEdgeId) {
            st->id = m->addEdge(*st);
        } else if (!m->restoreEdge(*st)) {
            st->id = m->addEdge(*st);
        }
    };
    cmd.undo = [m, st] {
        if (st->id != kInvalidEdgeId) m->removeEdge(st->id);
    };
    return cmd;
}

UndoCommand makeRemoveEdgesCommand(GraphModel& model, std::vector<EdgeId> ids) {
    struct State {
        GraphModel& model;
        std::vector<EdgeId> targetIds;
        std::vector<GraphEdge> savedEdges;
        bool captured = false;
    };
    auto st = std::make_shared<State>(State{ model, std::move(ids), {}, false });

    UndoCommand cmd;
    cmd.label = "Delete Edges";
    cmd.redo = [st] {
        if (!st->captured) {
            st->captured = true;
            for (EdgeId id : st->targetIds) {
                if (const auto* e = st->model.findEdge(id)) st->savedEdges.push_back(*e);
            }
        }
        for (EdgeId id : st->targetIds) st->model.removeEdge(id);
    };
    cmd.undo = [st] {
        for (const auto& e : st->savedEdges) st->model.restoreEdge(e);
    };
    return cmd;
}

UndoCommand makeReconnectEdgeCommand(GraphModel& model, EdgeId id,
                                     NodeId nextFromNode, PortId nextFromPort,
                                     NodeId nextToNode, PortId nextToPort) {
    struct State {
        GraphModel& model;
        EdgeId id;
        NodeId oldFrom = kInvalidNodeId;
        PortId oldFromPort = kInvalidPortId;
        NodeId oldTo = kInvalidNodeId;
        PortId oldToPort = kInvalidPortId;
        NodeId newFrom;
        PortId newFromPort;
        NodeId newTo;
        PortId newToPort;
        bool captured = false;
    };
    auto st = std::make_shared<State>(State{
        model, id, kInvalidNodeId, kInvalidPortId, kInvalidNodeId, kInvalidPortId,
        nextFromNode, nextFromPort, nextToNode, nextToPort, false
    });

    UndoCommand cmd;
    cmd.label = "Reconnect Edge";
    cmd.redo = [st] {
        if (!st->captured) {
            st->captured = true;
            if (const auto* e = st->model.findEdge(st->id)) {
                st->oldFrom = e->fromNode;
                st->oldFromPort = e->fromPort;
                st->oldTo = e->toNode;
                st->oldToPort = e->toPort;
            }
        }
        st->model.reconnectEdge(st->id, st->newFrom, st->newFromPort, st->newTo, st->newToPort);
    };
    cmd.undo = [st] {
        if (st->captured && st->oldFrom != kInvalidNodeId && st->oldTo != kInvalidNodeId) {
            st->model.reconnectEdge(st->id, st->oldFrom, st->oldFromPort, st->oldTo, st->oldToPort);
        }
    };
    return cmd;
}

UndoCommand makeReparentNodeCommand(GraphModel& model, NodeId child, NodeId newParent,
                                    bool preserveWorldPosition) {
    struct State {
        GraphModel& model;
        NodeId child;
        NodeId oldParent = kInvalidNodeId;
        NodeId newParent;
        Rect oldBounds{};
        Rect newBounds{};
        bool preserveWorld;
        bool valid = false;
        bool captured = false;
    };
    auto st = std::make_shared<State>(State{
        model, child, kInvalidNodeId, newParent, {}, {}, preserveWorldPosition, false, false
    });

    UndoCommand cmd;
    cmd.label = "Reparent Node";
    cmd.redo = [st] {
        if (!st->captured) {
            st->captured = true;
            if (const auto* n = st->model.findNode(st->child)) {
                st->oldParent = n->parentId;
                st->oldBounds = n->bounds;
                if (st->model.setParent(st->child, st->newParent, st->preserveWorld)) {
                    st->valid = true;
                    if (const auto* after = st->model.findNode(st->child)) st->newBounds = after->bounds;
                }
            }
            return;
        }
        if (st->valid && st->model.setParent(st->child, st->newParent, false)) {
            st->model.setNodeBounds(st->child, st->newBounds);
        }
    };
    cmd.undo = [st] {
        if (st->valid && st->model.setParent(st->child, st->oldParent, false)) {
            st->model.setNodeBounds(st->child, st->oldBounds);
        }
    };
    return cmd;
}

}  // namespace el::graph
