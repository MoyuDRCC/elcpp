// NodeGraph 内部运行时共享状态（仅 src/widgets/node_graph*.cpp 使用）。
#pragma once

#include "el/widgets/node_graph.h"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace el::ui::detail {

struct NodeGraphRuntime {
    NodeGraphProps props;
    std::shared_ptr<NodeGraphController> ctrl;
    ViewportController viewport;

    uint64_t composedTopologyRev = 0;
    std::vector<el::graph::NodeId> visibleNodeIds;
    std::vector<el::graph::EdgeId> visibleOverlayEdgeIds;
    std::unordered_map<el::graph::NodeId, NodeRef> nodeRefs;
    std::unordered_map<el::graph::NodeId, Size> composedNodeSizes;
    std::unordered_map<el::graph::EdgeId, NodeRef> edgeOverlayRefs;

    // 边几何与平行边索引双修订号缓存（O(1) 失效，避免热路径每帧 O(E*(N+E)) 重算）
    mutable uint64_t cachedTopoRev = 0;
    mutable uint64_t cachedGeomRev = 0;
    mutable std::vector<std::pair<int, int>> cachedParallelIndices;
    mutable std::vector<el::graph::EdgeGeometry> cachedEdgeGeoms;

    // 交互热路径状态（变更只调用 requestRedraw / setNodeTransform，绝不触发 requestCompose）
    bool draggingNodes = false;
    el::graph::NodeId primaryDragNode = el::graph::kInvalidNodeId;
    Point dragStartWorld{};
    std::vector<el::graph::NodeBoundsSnapshot> dragInitialBounds;
    std::vector<el::graph::AlignGuide> alignGuides;

    bool connecting = false;
    PortEndpoint connectFrom{};
    Point connectCursorWorld{};
    std::optional<PortEndpoint> connectSnapTarget;

    bool marqueeActive = false;
    Point marqueeStartWorld{};
    Point marqueeEndWorld{};

    el::graph::NodeId hoveredNode = el::graph::kInvalidNodeId;
    el::graph::PortId hoveredPort = el::graph::kInvalidPortId;
    el::graph::EdgeId hoveredEdge = el::graph::kInvalidEdgeId;

    size_t composeCount = 0;
    bool fallbackViewportMigrated = false;
};

// 同步双修订号边几何缓存
void ensureEdgeCache(const NodeGraphRuntime& rt);

// 仅修改节点几何时原地更新已挂载 NodeRef 位移，尺寸变化时触发重组
void syncNodeGeometryToRefs(NodeGraphRuntime& rt);

// 可见性裁剪计算（带屏幕空间折算后的滞回边距，按层级深度与 zOrder 排序）
std::vector<el::graph::NodeId> computeVisibleGraphNodes(const el::graph::GraphModel& model,
                                                        const Rect& worldRect,
                                                        float zoom = 1.f,
                                                        const std::vector<el::graph::NodeId>* prevVisible = nullptr);

// 计算当前视口可见边覆盖层 Id（用于判断是否需重组挂载/卸载覆盖层）
std::vector<el::graph::EdgeId> computeVisibleOverlayEdges(const NodeGraphRuntime& rt);

// 仅在可见节点/边覆盖集合或 topologyRevision 变化时才申请重组
void syncGraphVisibility(NodeGraphRuntime& rt);

// 坐标命中辅助
el::graph::NodeId hitTestGraphNode(const el::graph::GraphModel& model, Point worldPt);
std::optional<PortEndpoint> hitTestGraphPort(const el::graph::GraphModel& model, Point worldPt, float radius);
el::graph::EdgeId hitTestGraphEdgeCached(const NodeGraphRuntime& rt, Point worldPt, float tolerance);
bool defaultCanConnect(const el::graph::GraphModel& model, const PortEndpoint& from,
                       const PortEndpoint& to);

// 绘制通道（node_graph_paint.cpp）
void paintGraphBackground(Canvas& c, const Rect& viewportRect, const ViewportController& vc,
                          const NodeGraphRuntime& rt);
void paintGraphForeground(Canvas& c, const Rect& viewportRect, const ViewportController& vc,
                          const NodeGraphRuntime& rt);

// 事件分发（node_graph_interact.cpp）
bool handleGraphPointerEvent(NodeGraphRuntime& rt, Event& e, Point worldPt);
bool handleGraphKeyEvent(NodeGraphRuntime& rt, Event& e);

}  // namespace el::ui::detail
