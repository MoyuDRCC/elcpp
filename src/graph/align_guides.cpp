// el_graph 节点拖拽吸附与边缘/中心辅助对齐线计算。
#include "el/graph/layout.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace el::graph {

void computeAlignGuides(const GraphModel& model, const std::vector<NodeId>& movingIds,
                        Point proposedWorldDelta, float snapThreshold,
                        Point* outSnappedDelta, std::vector<AlignGuide>* outGuides) {
    if (outSnappedDelta) *outSnappedDelta = proposedWorldDelta;
    if (outGuides) outGuides->clear();
    if (movingIds.empty()) return;

    std::unordered_set<NodeId> movingSet(movingIds.begin(), movingIds.end());
    // 拖拽容器时连同其所有后代一并排除，避免容器向内部子节点吸附
    bool expanded = true;
    while (expanded) {
        expanded = false;
        for (const auto& node : model.nodes()) {
            if (!movingSet.count(node.id) && movingSet.count(node.parentId)) {
                movingSet.insert(node.id);
                expanded = true;
            }
        }
    }
    Rect movingUnion{};
    bool hasMoving = false;
    for (NodeId id : movingIds) {
        if (!model.isNodeVisibleInHierarchy(id)) continue;
        Rect wb = model.worldBounds(id);
        wb.x += proposedWorldDelta.x;
        wb.y += proposedWorldDelta.y;
        if (!hasMoving) {
            movingUnion = wb;
            hasMoving = true;
        } else {
            const float x0 = std::min(movingUnion.x, wb.x);
            const float y0 = std::min(movingUnion.y, wb.y);
            const float x1 = std::max(movingUnion.right(), wb.right());
            const float y1 = std::max(movingUnion.bottom(), wb.bottom());
            movingUnion = { x0, y0, x1 - x0, y1 - y0 };
        }
    }
    if (!hasMoving) return;

    const float mx[3] = { movingUnion.x, movingUnion.x + movingUnion.w * 0.5f, movingUnion.right() };
    const float my[3] = { movingUnion.y, movingUnion.y + movingUnion.h * 0.5f, movingUnion.bottom() };

    float bestDx = 0.f;
    float bestAbsDx = snapThreshold + 0.001f;
    float bestGuideX = 0.f;
    float bestMinY = 0.f;
    float bestMaxY = 0.f;
    bool foundX = false;

    float bestDy = 0.f;
    float bestAbsDy = snapThreshold + 0.001f;
    float bestGuideY = 0.f;
    float bestMinX = 0.f;
    float bestMaxX = 0.f;
    bool foundY = false;

    for (const auto& other : model.nodes()) {
        if (movingSet.count(other.id) || !model.isNodeVisibleInHierarchy(other.id)) continue;
        const Rect ob = model.worldBounds(other.id);
        const float ox[3] = { ob.x, ob.x + ob.w * 0.5f, ob.right() };
        const float oy[3] = { ob.y, ob.y + ob.h * 0.5f, ob.bottom() };

        for (float a : mx) {
            for (float b : ox) {
                const float diff = b - a;
                const float ad = std::fabs(diff);
                if (ad < bestAbsDx) {
                    bestAbsDx = ad;
                    bestDx = diff;
                    bestGuideX = b;
                    bestMinY = std::min(movingUnion.y, ob.y) - 12.f;
                    bestMaxY = std::max(movingUnion.bottom(), ob.bottom()) + 12.f;
                    foundX = true;
                }
            }
        }
        for (float a : my) {
            for (float b : oy) {
                const float diff = b - a;
                const float ad = std::fabs(diff);
                if (ad < bestAbsDy) {
                    bestAbsDy = ad;
                    bestDy = diff;
                    bestGuideY = b;
                    bestMinX = std::min(movingUnion.x, ob.x) - 12.f;
                    bestMaxX = std::max(movingUnion.right(), ob.right()) + 12.f;
                    foundY = true;
                }
            }
        }
    }

    if (outSnappedDelta) {
        outSnappedDelta->x = proposedWorldDelta.x + (foundX ? bestDx : 0.f);
        outSnappedDelta->y = proposedWorldDelta.y + (foundY ? bestDy : 0.f);
    }
    if (outGuides) {
        if (foundX) {
            outGuides->push_back(AlignGuide{ Orientation::Vertical, bestGuideX, bestMinY, bestMaxY });
        }
        if (foundY) {
            outGuides->push_back(AlignGuide{ Orientation::Horizontal, bestGuideY, bestMinX, bestMaxX });
        }
    }
}

}  // namespace el::graph
