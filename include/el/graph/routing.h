// el_graph 边路径路由、自环/平行边错开与精确几何命中测试。
#pragma once

#include "el/graph/model.h"

#include <utility>
#include <vector>

namespace el::graph {

struct EdgeGeometry {
    // 若 isCubicBezier == true，每 4 个点或按 [p0, c1, c2, p3]（单段）形式存控制点；
    // 否则为按顺序连接的折线段点列
    std::vector<Point> points;
    bool isCubicBezier = false;
    bool isSelfLoop = false;
    Point startDir{ 1.f, 0.f };
    Point endDir{ 1.f, 0.f };
    Point midPoint{};
    Point midTangent{ 1.f, 0.f };
    Rect bounds{};
};

// 计算模型中每条边所属平行边组的 (组内序号, 同组总数)，用于法向错开避免完全遮挡
std::vector<std::pair<int, int>> computeParallelEdgeIndices(const GraphModel& model);

// 根据端点位置、端口方向、路由类型与平行边索引生成几何路径
EdgeGeometry computeEdgeGeometry(const GraphModel& model, const GraphEdge& edge,
                                 int parallelIndex = 0, int parallelCount = 1);

// 计算世界坐标点到边几何路径的最近欧氏距离
float distanceToEdge(const EdgeGeometry& geom, Point worldPt);

// 按视觉优先级（倒序）命中第一条在 tolerance 半径内的边
EdgeId hitTestEdge(const GraphModel& model, Point worldPt, float tolerance = 6.f);

}  // namespace el::graph
