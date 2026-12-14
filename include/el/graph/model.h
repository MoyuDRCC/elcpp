// 通用复合有向图模型（04/26 §5.2）：纯 C++20，零 UI/平台依赖，支持嵌套父子防环与双修订号追踪。
#pragma once

#include "el/base.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::graph {

using NodeId = uint64_t;
using PortId = uint32_t;
using EdgeId = uint64_t;

inline constexpr NodeId kInvalidNodeId = 0;
inline constexpr PortId kInvalidPortId = 0;
inline constexpr EdgeId kInvalidEdgeId = 0;

enum class PortSide : uint8_t { Left = 0, Right, Top, Bottom };
enum class PortDirection : uint8_t { In = 0, Out, Bidirectional };

struct GraphPort {
    PortId id = 0;
    PortSide side = PortSide::Right;
    float offsetRatio = 0.5f;                       // 沿所在边的归一化位置 [0, 1]
    PortDirection direction = PortDirection::Bidirectional;
    std::string typeTag;                            // 通用类型标签，供外部相容性校验
    uint32_t maxConnections = 0;                    // 0 = 不限连接数
};

enum class EdgeRouting : uint8_t { Bezier = 0, Orthogonal, Straight };

struct EdgeStyle {
    Color color{ 0u };                              // alpha==0 时跟随主题配色
    float strokeWidth = 1.8f;
    bool arrowStart = false;
    bool arrowEnd = true;
};

struct GraphNode {
    NodeId id = kInvalidNodeId;
    NodeId parentId = kInvalidNodeId;               // 0 表示顶层画布；非 0 表示父容器节点局部坐标
    Rect bounds{ 0.f, 0.f, 180.f, 84.f };
    std::vector<GraphPort> ports;
    Size minSize{ 80.f, 40.f };
    bool isContainer = false;
    bool collapsed = false;
    bool draggable = true;
    bool selectable = true;
    bool pinned = false;
    int zOrder = 0;
};

struct GraphEdge {
    EdgeId id = kInvalidEdgeId;
    NodeId fromNode = kInvalidNodeId;
    PortId fromPort = kInvalidPortId;
    NodeId toNode = kInvalidNodeId;
    PortId toPort = kInvalidPortId;
    EdgeRouting routing = EdgeRouting::Bezier;
    bool dashed = false;
    bool animated = false;
    EdgeStyle style{};
};

class GraphModel {
public:
    GraphModel() = default;

    void clear();

    // 节点增删与恢复（返回实际分配的 NodeId；若入参 id==0 则自动分配）
    NodeId addNode(GraphNode node);
    bool removeNode(NodeId id, bool cascadeChildren = true);
    bool restoreNode(GraphNode node);

    // 边增删与恢复（若两端节点缺失则拒绝）
    EdgeId addEdge(GraphEdge edge);
    bool removeEdge(EdgeId id);
    bool restoreEdge(GraphEdge edge);
    bool reconnectEdge(EdgeId id, NodeId fromNode, PortId fromPort, NodeId toNode, PortId toPort);

    // 父子嵌套与几何操作（setParent 强制执行祖先链防环校验）
    bool setParent(NodeId child, NodeId newParent, bool preserveWorldPosition = true);
    bool setNodeBounds(NodeId id, const Rect& localBounds);
    bool moveNode(NodeId id, Point delta);
    bool isDescendantOf(NodeId candidate, NodeId ancestor) const;

    // 坐标解析
    Rect worldBounds(NodeId id) const;
    Point worldToLocal(NodeId parentId, Point worldPt) const;
    Point portLocalPosition(const GraphNode& node, PortId portId, PortSide* outSide = nullptr) const;
    Point portWorldPosition(NodeId nodeId, PortId portId, PortSide* outSide = nullptr) const;
    PortSide resolveEdgeEndpointSide(const GraphEdge& edge, bool isSource) const;

    // 查询
    const std::vector<GraphNode>& nodes() const { return nodes_; }
    const std::vector<GraphEdge>& edges() const { return edges_; }
    const GraphNode* findNode(NodeId id) const;
    GraphNode* findNode(NodeId id);
    const GraphEdge* findEdge(EdgeId id) const;
    GraphEdge* findEdge(EdgeId id);
    std::vector<NodeId> childrenOf(NodeId parentId) const;
    std::vector<EdgeId> edgesForNode(NodeId id) const;
    uint32_t portConnectionCount(NodeId nodeId, PortId portId) const;
    bool isNodeVisibleInHierarchy(NodeId id) const;

    // 选区状态
    const std::vector<NodeId>& selectedNodes() const { return selectedNodes_; }
    const std::vector<EdgeId>& selectedEdges() const { return selectedEdges_; }
    bool isNodeSelected(NodeId id) const;
    bool isEdgeSelected(EdgeId id) const;
    void setSelectedNodes(std::vector<NodeId> ids);
    void setSelectedEdges(std::vector<EdgeId> ids);
    void clearSelection();

    // 双修订号（拓扑变化才增 topologyRevision，坐标平移/改尺寸仅增 geometryRevision）
    uint64_t topologyRevision() const { return topologyRevision_; }
    uint64_t geometryRevision() const { return geometryRevision_; }
    void bumpTopology() { ++topologyRevision_; ++geometryRevision_; }
    void bumpGeometry() { ++geometryRevision_; }

private:
    void rebuildNodeIndex();
    void rebuildEdgeIndex();

    std::vector<GraphNode> nodes_;
    std::vector<GraphEdge> edges_;
    std::unordered_map<NodeId, size_t> nodeIndex_;
    std::unordered_map<EdgeId, size_t> edgeIndex_;
    std::vector<NodeId> selectedNodes_;
    std::vector<EdgeId> selectedEdges_;
    NodeId nextNodeId_ = 1;
    EdgeId nextEdgeId_ = 1;
    uint64_t topologyRevision_ = 1;
    uint64_t geometryRevision_ = 1;
};

}  // namespace el::graph
