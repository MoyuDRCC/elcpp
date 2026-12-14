// 声明式节点图视图 NodeGraph 与缩略小地图 MiniMap（04/26 §5）：仅在 EL_ENABLE_GRAPH 开启时可用。
#pragma once

#include "el/config.h"

#if !defined(EL_NO_GRAPH)

#include "el/core/composer.h"
#include "el/graph/commands.h"
#include "el/graph/layout.h"
#include "el/graph/model.h"
#include "el/graph/routing.h"
#include "el/support/undo_stack.h"
#include "el/widgets/viewport_canvas.h"

#include <functional>
#include <memory>
#include <vector>

namespace el::ui {

enum class MiniMapPosition : uint8_t { BottomRight = 0, BottomLeft, TopRight, TopLeft };

struct MiniMapProps {
    el::graph::GraphModel* model = nullptr;
    ViewportController* viewport = nullptr;
    Size size{ 184.f, 128.f };
    Color bgColor{ 0u };
    Color nodeColor{ 0u };
    Color activeColor{ 0u };
};

// 实时矢量缩略小地图：支持点击跳转与视口红框拖拽平移
void MiniMap(const MiniMapProps& props, Modifier m = {});

// 节点通用视觉外观参数（不感知上层业务枚举）
struct NodeVisualStyle {
    Color borderColor{ 0u };                        // alpha==0 时跟随默认边框/主色
    Color highlightColor{ 0u };                     // 非零时叠加外侧高光环
    float cornerRadius = 8.f;
    float borderWidth = 1.5f;
    bool shadow = true;
    bool dimmed = false;
};

struct NodeContext {
    bool selected = false;
    bool hovered = false;
    bool dragging = false;
    el::graph::PortId hoveredPort = el::graph::kInvalidPortId;
    float zoom = 1.f;
    const NodeVisualStyle* style = nullptr;
};

struct PortEndpoint {
    el::graph::NodeId node = el::graph::kInvalidNodeId;
    el::graph::PortId port = el::graph::kInvalidPortId;
    Point worldPos{};
};

// 节点图外部控制器：绑定视口、触发自动布局与选区管理，并提供 composeCount 诊断
class NodeGraphController {
public:
    NodeGraphController();

    ViewportController& viewport();
    const ViewportController& viewport() const;

    void fitAll(float padding = 36.f);
    void autoLayout(const el::graph::LayoutOptions& opt = {});
    void selectNodes(std::vector<el::graph::NodeId> ids);
    void clearSelection();

    // 诊断计数：供性能验收确认热路径平移/缩放/拖拽期间 compose = 0
    size_t composeCount() const;

    struct State;
    std::shared_ptr<State> state() const { return state_; }

private:
    std::shared_ptr<State> state_;
};

struct NodeGraphProps {
    el::graph::GraphModel* model = nullptr;
    el::UndoStack* undoStack = nullptr;
    NodeGraphController* controller = nullptr;

    ViewportGridStyle gridStyle = ViewportGridStyle::Adaptive;
    bool snapToGrid = false;
    float gridStep = 16.f;
    bool enableAlignGuides = true;
    bool showMiniMap = true;
    MiniMapPosition minimapPosition = MiniMapPosition::BottomRight;
    Size minimapSize{ 184.f, 128.f };

    // 通用节点内容渲染插槽（为每个可见节点发射绑定 ui::Key(node.id) 的子树）
    std::function<void(const el::graph::GraphNode&, const NodeContext&)> renderNode;
    // 边中点浮动覆盖插槽（标签、开关、操作按钮）
    std::function<void(const el::graph::GraphEdge&, Point midPoint, bool hovered)> renderEdgeOverlay;
    // 连线前校验回调（空则仅校验方向兼容、同节点非默认禁止及端口容量）
    std::function<bool(const PortEndpoint& from, const PortEndpoint& to)> canConnect;
    // 通用外观覆写
    std::function<NodeVisualStyle(const el::graph::GraphNode&, const NodeContext&)> resolveNodeStyle;

    // 受控重排与幽灵预览扩展钩子（不内置具体树业务）
    std::function<void(el::graph::NodeId dragging, Point worldPt)> onNodeDragOver;
    std::function<void(Canvas&, const ViewportController&)> renderDragGhost;

    // 交互通知
    std::function<void(const std::vector<el::graph::NodeId>&)> onSelectionChange;
    std::function<void(el::graph::EdgeId)> onConnect;
    std::function<void(const std::vector<el::graph::NodeId>&, const std::vector<el::graph::EdgeId>&)> onDelete;

    Slot emptyOverlay;                              // 空画布引导插槽
};

NodeRef NodeGraph(const NodeGraphProps& props, Modifier m = {});

}  // namespace el::ui

#endif  // !EL_NO_GRAPH
