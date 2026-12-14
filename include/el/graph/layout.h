// el_graph 通用自动布局（Free / Sugiyama Layered / 对称 Tree）与对齐吸附参考线计算。
#pragma once

#include "el/graph/model.h"

#include <vector>

namespace el::graph {

enum class LayoutMode : uint8_t { Free = 0, Layered, Tree };
enum class LayoutDirection : uint8_t { TB = 0, LR, BT, RL };

struct LayoutOptions {
    LayoutMode mode = LayoutMode::Layered;
    LayoutDirection direction = LayoutDirection::LR;
    float nodeGap = 36.f;
    float rankGap = 72.f;
    float containerPadding = 24.f;
    float containerHeader = 32.f;
    bool respectPinned = true;
};

// 对指定 GraphModel 执行就地自动排版；Free 模式不改动节点坐标
void computeLayout(GraphModel& model, const LayoutOptions& opt = {});

// 对齐辅助线（屏幕绘制用：主轴方向、世界坐标位置与覆盖起止区间）
struct AlignGuide {
    Orientation axis = Orientation::Vertical;       // Vertical 表示竖直参考线 x = worldPos；Horizontal 表示 y = worldPos
    float worldPos = 0.f;
    float rangeStart = 0.f;
    float rangeEnd = 0.f;
};

// 拖拽节点集合移动时计算边缘/中心吸附位移与对齐线集合
void computeAlignGuides(const GraphModel& model, const std::vector<NodeId>& movingIds,
                        Point proposedWorldDelta, float snapThreshold,
                        Point* outSnappedDelta, std::vector<AlignGuide>* outGuides);

}  // namespace el::graph
