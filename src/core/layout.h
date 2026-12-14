// 布局内部接口：单遍测量 + 显式约束（02 §2）。
#pragma once

#include "node.h"

#include <functional>
#include <vector>

namespace el::detail {

// 约束类型是对外公开的值类型（el/base.h），内核与自定义测量回调共用同一份定义
using Constraints = el::Constraints;

// 布局期因视口/内容变化发生偏移钳制的滚动观察回调条目（按值拷贝，于布局递归结束后派发）
struct LayoutScrollObserve {
    const Node* node = nullptr;
    std::function<void(float)> callback;
    float offset = 0.f;
};

// RAII 布局阶段作用域：以栈式保存/恢复当前线程的布局代际、统计槽与滚动观察队列，
// 杜绝跨窗口悬空 stats 指针、异常泄漏及重入互相覆盖。
class LayoutPassScope {
public:
    explicit LayoutPassScope(uint64_t epoch, FrameWorkStats* stats = nullptr);
    ~LayoutPassScope();
    LayoutPassScope(const LayoutPassScope&) = delete;
    LayoutPassScope& operator=(const LayoutPassScope&) = delete;

    // 取出本轮布局测量中收集的滚动偏移钳制观察回调并清空队列
    std::vector<LayoutScrollObserve> takeObserves();

private:
    uint64_t prevEpoch_ = 0;
    FrameWorkStats* prevStats_ = nullptr;
    std::vector<LayoutScrollObserve>* prevObserves_ = nullptr;
    std::vector<LayoutScrollObserve> observes_;
};
// 递归失效子树布局缓存（DPI / 字体 / 主题布局变化时调用）
void invalidateLayoutSubtree(Node& n);
// 纯函数叶子测量（不修改节点状态）：供协调阶段判定自定义测量节点视觉替换是否改变尺寸
Size measureLeafPure(const Modifier& mod, MeasureFn measureFn, const void* visual, const Constraints& parent);
// 测量：返回含内边距的外框尺寸，同时算出子节点相对偏移
Size measureNode(Node& n, const Constraints& c);
// 放置：把 frame 落定并递归子节点（x/y 相对父内容区）
void placeNode(Node& n, float x, float y);

}  // namespace el::detail
