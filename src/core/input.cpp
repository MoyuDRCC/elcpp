// 输入分发：命中 → 冒泡 → 焦点 → 快捷键 → 覆盖层（05）。
#include "runtime.h"

#include "composer_impl.h"
#include "el/core/animation.h"
#include "el/core/drag.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "layout.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>

namespace el {
std::function<bool(Event&)>& globalKeyHandler();
}

namespace el::detail {
namespace {

// 默认单格滚轮 DIP 距离（无平台实例时的兜底值，正常由 Platform::wheelStepDip 提供）
constexpr float kDefaultWheelStep = 96.f;
// 离散机械滚轮判定阈值：整格滚轮 |lines| >= 1.0，高精度触控板微增量为小数
constexpr float kDiscreteWheelThreshold = 0.85f;

void fillEvent(Event& e, const Node& target, Point windowPos) {
    e.pos = windowToNodeLocal(target, windowPos);
    e.windowPos = windowPos;
    e.bounds = target.abs;
}

// 安全调用节点事件回调：先拷贝到栈上再调，避免嵌套模态循环或重入重组覆写/析构正在执行的闭包；
// 同时维护当前事件节点栈（供 requestPaintFrame 精确局部标脏）并捕获业务异常，防止逃入 WndProc
bool invokeEvent(Node& n, Event& e) {
    if (!n.hasEvent()) return false;
    const EventFn handler = n.ext->onEvent;
    struct EventNodeGuard {
        View* v = nullptr;
        EventNodeGuard(View* viewIn, const Node* node) : v(viewIn) {
            if (v) v->pushEventNode(node);
        }
        ~EventNodeGuard() {
            if (v) v->popEventNode();
        }
    } guard{ currentViewOrNull(), &n };
    try {
        return handler(e) || e.handled;
    } catch (const std::exception& ex) {
        logMessage(LogLevel::Error, "core ", "event callback threw: %s", ex.what());
        return false;
    } catch (...) {
        logMessage(LogLevel::Error, "core ", "event callback threw unknown exception");
        return false;
    }
}

// 仅局部标脏指定滚动容器的轨道/滑块区域，避免滚动条悬停退化为整窗重绘
void markScrollBarPaintDirty(View& view, const Node* sb, bool horiz) {
    if (!sb) return;
    const ScrollExt* sc = sb->scrollExt();
    if (!sc) return;
    const Rect& track = (sc->spec.bothAxes && horiz) ? sc->trackX : sc->track;
    const Rect& thumb = (sc->spec.bothAxes && horiz) ? sc->thumbX : sc->thumb;
    const Rect& r = (track.w > 0.f && track.h > 0.f) ? track : thumb;
    if (r.w > 0.f && r.h > 0.f) view.markNodePaintDirty(*sb, r, 8.f);
}

void invokeVoid(std::function<void()> fn, const char* what) {
    if (!fn) return;
    try {
        fn();
    } catch (const std::exception& ex) {
        logMessage(LogLevel::Error, "core ", "%s threw: %s", what, ex.what());
    } catch (...) {
        logMessage(LogLevel::Error, "core ", "%s threw unknown exception", what);
    }
}

void invokeScroll(std::function<void(float)> fn, float value) {
    if (!fn) return;
    try {
        fn(value);
    } catch (const std::exception& ex) {
        logMessage(LogLevel::Error, "core ", "scroll callback threw: %s", ex.what());
    } catch (...) {
        logMessage(LogLevel::Error, "core ", "scroll callback threw unknown exception");
    }
}

// 跨回调节点快照：保存指针与稳定 id，配合 nodeDestroyEpoch_ 零成本检测悬空
struct NodeSlot {
    Node* ptr = nullptr;
    uint32_t id = 0;
};

bool isAncestorOrSame(const Node* anc, const Node* node) {
    for (const Node* p = node; p; p = p->parent) {
        if (p == anc) return true;
    }
    return false;
}

// 当前滚动偏移：受控容器以 spec 上的 offset 为准，非受控取节点自身
float inputScrollOffset(const Node& n, bool crossAxis, uint64_t epoch) {
    const ScrollExt* sc = n.scrollExt();
    if (!sc) return 0.f;
    const float controlled = crossAxis ? sc->spec.offsetX : sc->spec.offset;
    if (controlled < 0.f) return crossAxis ? sc->offsetX : sc->offset;
    if (sc->requestEpoch == epoch) return crossAxis ? sc->targetX : sc->target;
    return controlled;
}

// 视口主轴长度（去掉内边距与交叉轴滚动条预留槽）
float viewportExtent(const Node& n) {
    const ScrollExt* sc = n.scrollExt();
    const bool vertical = !sc || sc->spec.bothAxes || sc->spec.axis == Orientation::Vertical;
    const float gutterH = sc ? sc->reservedGutterH : 0.f;
    const float gutterV = sc ? sc->reservedGutterV : 0.f;
    return vertical ? std::max(0.f, n.abs.h - n.mod.pad.vertical() - gutterH)
                    : std::max(0.f, n.abs.w - n.mod.pad.horizontal() - gutterV);
}
float viewportExtentX(const Node& n) {
    const ScrollExt* sc = n.scrollExt();
    const float gutterV = sc ? sc->reservedGutterV : 0.f;
    return std::max(0.f, n.abs.w - n.mod.pad.horizontal() - gutterV);
}

// 命中的节点若不可聚焦，向上找最近的可聚焦祖先
Node* focusableFrom(Node* n) {
    for (; n; n = n->parent) {
        if (n->inert()) return nullptr;
        if (n->focusable()) return n;
    }
    return nullptr;
}

bool isOverlayLive(const Node& ov) {
    return ov.visible() && !ov.inert() && !ov.overlayAnchorHidden();
}

bool isUnderHiddenOverlay(const Node* n) {
    for (const Node* p = n; p; p = p->parent) {
        if (p->overlayAnchorHidden() || p->inert() || !p->visible()) return true;
    }
    return false;
}

Node* topModalOverlay(const std::vector<std::unique_ptr<Node>>& overlays) {
    for (auto it = overlays.rbegin(); it != overlays.rend(); ++it) {
        if (!isOverlayLive(**it)) continue;
        if ((*it)->modal()) return it->get();
    }
    return nullptr;
}

Node* resolveKeyTarget(const std::vector<std::unique_ptr<Node>>& overlays, Node* focused) {
    Node* liveFocused = isUnderHiddenOverlay(focused) ? nullptr : focused;
    if (Node* modal = topModalOverlay(overlays)) {
        if (!isAncestorOrSame(modal, liveFocused)) return modal;
    }
    return liveFocused;
}

}  // namespace

// 从命中节点向上冒泡，第一个消费的节点结束（05 §9）；每步校验父节点存活，防回调期重组析构节点
bool View::bubble(Node* from, Event& e, bool skipCaptureAncestors) {
    Node* n = from;
    while (n) {
        Node* next = n->parent;
        const uint32_t nextId = next ? next->a11yId : 0;
        const uint64_t epoch = nodeDestroyEpoch_;
        // 已在指针捕获阶段执行过的祖先（n->capture() && n != from）冒泡期跳过，避免 Popover 等观测型捕获器二次触发
        if (!skipCaptureAncestors || n == from || !n->capture()) {
            fillEvent(e, *n, e.windowPos);
            if (invokeEvent(*n, e)) return true;
        }
        n = resolveNode(next, nextId, epoch);
    }
    return false;
}

Node* View::hitAt(Point p) {
    // 覆盖层最后绘制，先命中；模态时外部节点一律收不到指针（05 §3、评审 R15）
    for (auto it = overlays_.rbegin(); it != overlays_.rend(); ++it) {
        if (!isOverlayLive(**it)) continue;
        if (Node* hit = hitTest(**it, p)) return hit;
        if ((*it)->modal()) return it->get();  // 模态遮罩吞掉外部点击
    }
    return hitTest(root_, p);
}

bool View::hasModalOverlay() const {
    return topModalOverlay(overlays_) != nullptr;
}

Node* View::overlayTopAt(Point p) {
    for (auto it = overlays_.rbegin(); it != overlays_.rend(); ++it) {
        if (isOverlayLive(**it) && (*it)->abs.contains(p)) return it->get();
    }
    return nullptr;
}

void View::updateHover(Point p) {
    // 滚动条悬停：加宽拇指并切换方向光标；仅局部标脏新旧滚动条区域，避免整窗重绘
    bool barHoriz = false;
    Node* bar = scrollBarAt(p, &barHoriz);
    if (barHovered_ != bar || barHoveredHorizontal_ != barHoriz) {
        if (barHovered_) {
            markScrollBarPaintDirty(*this, barHovered_, barHoveredHorizontal_);
            if (ScrollExt* sc = barHovered_->scrollExt()) {
                sc->barHovered = false;
                sc->barHoveredX = false;
            }
        }
        barHovered_ = bar;
        barHoveredHorizontal_ = barHoriz;
        if (barHovered_) {
            if (ScrollExt* sc = barHovered_->scrollExt()) {
                if (sc->spec.bothAxes && barHoriz) sc->barHoveredX = true;
                else sc->barHovered = true;
            }
            markScrollBarPaintDirty(*this, barHovered_, barHoveredHorizontal_);
        }
    }
    Node* hoverable = nullptr;
    if (bar) {
        // 标准桌面滚动条悬停使用箭头光标（SizeNS 会误导用户以为能拖拽调整容器高度）
        if (window_) window_->setCursor(CursorShape::Arrow);
        if (ScrollExt* sc = bar->scrollExt()) {
            if (sc->spec.bothAxes && barHoriz) sc->barLastActiveMsX = animationNowMs();
            else sc->barLastActiveMs = animationNowMs();
        }
        // 滑上滚动条时仅将悬停目标回退到滚动容器或其外层事件祖先，保证内部列表行与浮层触发器走完标准 PointerLeave 链路
        hoverable = bar;
        while (hoverable && !hoverable->hasEvent() && !hoverable->focusable()) hoverable = hoverable->parent;
    } else {
        Node* target = hitAt(p);
        hoverable = target;
        while (hoverable && !hoverable->hasEvent() && !hoverable->focusable()) hoverable = hoverable->parent;

        // 光标形状从实际命中叶子向上查找（含非事件叶子，05 §8）
        CursorShape shape = CursorShape::Arrow;
        for (Node* n = target; n; n = n->parent) {
            if (n->mod.set & kModCursor) {
                shape = n->mod.cursor;
                break;
            }
        }
        if (window_) window_->setCursor(shape);
    }

    if (hovered_ == hoverable) return;

    Node* old = hovered_;
    const uint32_t oldId = old ? old->a11yId : 0;
    const uint32_t newId = hoverable ? hoverable->a11yId : 0;
    // 在触发任何回调前预计算 Leave/Enter 链，避免 Leave 回调销毁 old 后 Enter 阶段遍历悬空指针
    std::vector<NodeSlot> leaveChain;
    if (old) {
        for (Node* n = old; n && !isAncestorOrSame(n, hoverable); n = n->parent) {
            leaveChain.push_back(NodeSlot{ n, n->a11yId });
        }
    }
    std::vector<NodeSlot> enterChain;
    if (hoverable) {
        for (Node* n = hoverable; n && !isAncestorOrSame(n, old); n = n->parent) {
            enterChain.push_back(NodeSlot{ n, n->a11yId });
        }
    }
    const uint64_t epoch = nodeDestroyEpoch_;

    hovered_ = hoverable;
    if (old) {
        old->setFlag(kNodeHovered, false);
        old->state &= ~kHover;
        // 向上冒泡 PointerLeave 至共同祖先为止，确保 Tooltip 包裹 Button 时移出即关闭
        for (const NodeSlot& slot : leaveChain) {
            Node* n = resolveNode(slot.ptr, slot.id, epoch);
            if (!n) continue;
            Event out{ EventType::PointerLeave };
            out.windowPos = p;
            fillEvent(out, *n, p);
            invokeEvent(*n, out);
            if (hovered_ != resolveNode(hoverable, newId, epoch)) return;  // 回调重入改变了悬停目标
        }
    }
    if (Node* liveHover = resolveNode(hoverable, newId, epoch)) {
        liveHover->setFlag(kNodeHovered, true);
        liveHover->state |= kHover;
        for (const NodeSlot& slot : enterChain) {
            Node* n = resolveNode(slot.ptr, slot.id, epoch);
            if (!n) continue;
            Event in{ EventType::PointerEnter };
            in.windowPos = p;
            fillEvent(in, *n, p);
            invokeEvent(*n, in);
            if (!hovered_ || hovered_ != resolveNode(hoverable, newId, epoch)) return;
        }
    }
    if (Node* liveOld = resolveNode(old, oldId, epoch)) {
        if (nodeInteractionPaintPolicy(*liveOld) != InteractionPaintPolicy::None) {
            markNodePaintDirty(*liveOld, liveOld->abs, 16.f);
        }
    }
    if (Node* liveNew = resolveNode(hoverable, newId, epoch)) {
        if (nodeInteractionPaintPolicy(*liveNew) != InteractionPaintPolicy::None) {
            markNodePaintDirty(*liveNew, liveNew->abs, 16.f);
        }
    }
}

void View::dispatchPointer(Point p, EventType type, int button, Node* explicitTarget) {
    Node* target = explicitTarget ? explicitTarget : (captured_ ? captured_ : hitAt(p));
    if (!target) return;
    Event e{ type };
    e.button = button;
    e.shift = shift_;
    e.ctrl = ctrl_;
    e.alt = alt_;
    e.windowPos = p;

    // 捕获阶段：祖先自上而下先拿一次（Dropdown / Popover 的包裹层靠它接管被触发器吞掉的点击）
    const NodeSlot targetSlot{ target, target->a11yId };
    std::vector<NodeSlot> chain;
    for (Node* n = target->parent; n; n = n->parent) chain.push_back(NodeSlot{ n, n->a11yId });
    const uint64_t epoch = nodeDestroyEpoch_;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        Node* n = resolveNode(it->ptr, it->id, epoch);
        if (!n || !n->capture()) continue;
        fillEvent(e, *n, p);
        if (invokeEvent(*n, e)) return;  // 捕获阶段消费即终止，目标不再收到
    }
    if (Node* liveTarget = resolveNode(targetSlot.ptr, targetSlot.id, epoch)) {
        bubble(liveTarget, e, true);
    }
}

void View::scrollBy(Node* from, float linesY, float linesX, bool shift) {
    auto dirtyScroll = [&](Node& n) {
        if (!overlays_.empty() || !nativeSurfaces_.empty() || hasVisibleRootFocusRing()) markPaintDirty();
        else markNodePaintDirty(n, n.abs, 8.f);
    };
    const float wheelStep = platform_ ? platform_->wheelStepDip() : kDefaultWheelStep;
    auto scrollAxis = [&](Node& n, bool horiz, float delta, bool discrete) -> bool {
        ScrollExt* sc = n.scrollExt();
        if (!sc) return false;
        if (horiz && sc->spec.bothAxes) {
            const float maxOffset = std::max(0.f, sc->spec.contentExtentX - viewportExtentX(n));
            if (maxOffset <= 0.f) return false;
            if (sc->spec.offsetX >= 0.f) {
                const float current = inputScrollOffset(n, true, scrollInputEpoch_);
                const float next = std::clamp(current + delta, 0.f, maxOffset);
                if (next == current) return false;
                sc->barLastActiveMsX = animationNowMs();
                applyScrollOffsetX(n, next);
                return true;
            }
            if (!discrete || isReducedMotion()) {
                const float next = std::clamp(sc->offsetX + delta, 0.f, maxOffset);
                if (next == sc->offsetX && !sc->animatingX) return false;
                applyScrollOffsetX(n, next);
                return true;
            }
            if (!pushSmoothScrollDelta(sc->offsetX, delta, maxOffset, sc->targetX, sc->velocityX, sc->animatingX)) {
                return false;
            }
            sc->barLastActiveMsX = animationNowMs();
            dirtyScroll(n);
            return true;
        }
        const bool nodeIsHoriz = !sc->spec.bothAxes && sc->spec.axis == Orientation::Horizontal;
        if (horiz != nodeIsHoriz) return false;
        const float maxOffset = std::max(0.f, sc->spec.contentExtent - viewportExtent(n));
        if (maxOffset <= 0.f) return false;
        if (sc->spec.offset >= 0.f) {
            if (sc->spec.onWheel) {
                const uint32_t nodeId = n.a11yId;
                const uint64_t epoch = nodeDestroyEpoch_;
                auto onWheelCopy = sc->spec.onWheel;
                bool consumed = false;
                try {
                    consumed = onWheelCopy(delta, discrete);
                } catch (const std::exception& e) {
                    logMessage(LogLevel::Error, "core ", "onWheel callback threw: %s", e.what());
                } catch (...) {
                    logMessage(LogLevel::Error, "core ", "onWheel callback threw unknown exception");
                }
                if (consumed) {
                    if (Node* liveNode = resolveNode(&n, nodeId, epoch)) {
                        if (ScrollExt* liveSc = liveNode->scrollExt()) {
                            liveSc->barLastActiveMs = animationNowMs();
                        }
                    }
                    return true;
                }
                return false;
            }
            const float current = inputScrollOffset(n, false, scrollInputEpoch_);
            const float next = std::clamp(current + delta, 0.f, maxOffset);
            if (next == current) return false;
            sc->barLastActiveMs = animationNowMs();
            applyScrollOffset(n, next);
            return true;
        }
        if (!discrete || isReducedMotion()) {
            const float next = std::clamp(sc->offset + delta, 0.f, maxOffset);
            if (next == sc->offset && !sc->animating) return false;
            applyScrollOffset(n, next);
            return true;
        }
        if (!pushSmoothScrollDelta(sc->offset, delta, maxOffset, sc->target, sc->velocity, sc->animating)) {
            return false;
        }
        sc->barLastActiveMs = animationNowMs();
        dirtyScroll(n);
        return true;
    };

    const bool discreteY = std::fabs(linesY) >= kDiscreteWheelThreshold;
    const bool discreteX = std::fabs(linesX) >= kDiscreteWheelThreshold;

    // Shift + 纵向滚轮优先映射为横向滚动；若祖先链上无横向可滚容器则回退为纵向滚动
    if (linesX == 0.f && shift && linesY != 0.f) {
        const float shiftDeltaX = -linesY * wheelStep;
        for (Node* n = from; n; n = n->parent) {
            if (n->layout != LayoutKind::Scroll) continue;
            if (scrollAxis(*n, true, shiftDeltaX, discreteY)) return;
        }
    }

    // 滚轮从命中节点向上冒泡，到边界不消费、交给外层（11 §5）
    if (linesX != 0.f) {
        const uint32_t fromId = from ? from->a11yId : 0;
        const uint64_t destroyEpoch = nodeDestroyEpoch_;
        const float deltaX = linesX * wheelStep;
        for (Node* n = from; n; n = n->parent) {
            if (n->layout != LayoutKind::Scroll) continue;
            if (scrollAxis(*n, true, deltaX, discreteX)) break;
        }
        // 横向滚动回调可能卸载节点，纵向分发前重新确认原命中节点。
        from = resolveNode(from, fromId, destroyEpoch);
    }
    if (linesY != 0.f) {
        const float deltaY = -linesY * wheelStep;
        for (Node* n = from; n; n = n->parent) {
            if (n->layout != LayoutKind::Scroll) continue;
            const ScrollExt* sc = n->scrollExt();
            if (!sc) continue;
            // 单轴水平容器也接受普通纵向滚轮（兼容既有横向滚动条交互）
            if (!sc->spec.bothAxes && sc->spec.axis == Orientation::Horizontal) {
                if (scrollAxis(*n, true, deltaY, discreteY)) return;
            } else if (scrollAxis(*n, false, deltaY, discreteY)) {
                return;
            }
        }
    }
}

// ---------------- 滚动条（11 §5：拇指拖动 / 轨道翻屏与滚轮共用一套偏移写入） ----------------

Node* View::scrollBarAt(Point p, bool* outHorizontal) {
    for (auto it = overlays_.rbegin(); it != overlays_.rend(); ++it) {
        if (!isOverlayLive(**it)) continue;
        if (Node* hit = scrollBarHit(**it, p, outHorizontal)) {
            // 同子树内存在覆盖于滚动条之上的高层可命中节点（如分隔条热区、浮窗）时不穿透抢占
            Node* topHit = hitTest(**it, p);
            if (topHit && !isAncestorOrSame(hit, topHit)) return nullptr;
            return hit;
        }
        if (hitTest(**it, p)) return nullptr;  // 上层浮层已遮住该坐标，避免穿透命中底层滚动条
        if ((*it)->modal()) return nullptr;
    }
    if (Node* hit = scrollBarHit(root_, p, outHorizontal)) {
        Node* topHit = hitTest(root_, p);
        if (topHit && !isAncestorOrSame(hit, topHit)) return nullptr;
        return hit;
    }
    return nullptr;
}

void View::beginControlledScrollRequest(Node& n) {
    ScrollExt* sc = n.scrollExt();
    if (!sc || sc->requestEpoch == scrollInputEpoch_) return;
    sc->requestEpoch = scrollInputEpoch_;
    // 本轮输入用最近一次请求累计增量，实际布局仍使用调用方提交的偏移。
    if (sc->spec.offset >= 0.f) sc->target = sc->spec.offset;
    if (sc->spec.offsetX >= 0.f) sc->targetX = sc->spec.offsetX;
    if (window_) window_->requestFrame();
}

// 写入滚动偏移：受控容器回调 onScroll 由业务保存，非受控支持同步落位或临界阻尼平滑过渡
void View::applyScrollOffset(Node& n, float value, bool smooth) {
    ScrollExt* sc = n.scrollExt();
    if (!sc) return;
    const float maxOffset = std::max(0.f, sc->spec.contentExtent - viewportExtent(n));
    const float next = std::clamp(value, 0.f, maxOffset);
    sc->barLastActiveMs = animationNowMs();
    if (sc->spec.offset >= 0.f) {
        if (sc->spec.onScroll) {
            beginControlledScrollRequest(n);
            sc->target = next;
            invokeScroll(sc->spec.onScroll, next);
        }
        return;
    }
    if (smooth && !isReducedMotion()) {
        if (setSmoothScrollTarget(sc->offset, next, maxOffset, sc->target, sc->velocity, sc->animating)) {
            if (!overlays_.empty() || !nativeSurfaces_.empty() || hasVisibleRootFocusRing()) markPaintDirty();
            else markNodePaintDirty(n, n.abs, 8.f);
            return;
        }
    }
    sc->target = next;
    sc->velocity = 0.f;
    sc->animating = false;
    if (next == sc->offset) return;
    sc->offset = next;
    // 在任何可能触发用户回调的逻辑之前拷贝观察回调与偏移并完成局部标脏，严禁回调后再解引用 n 或 sc
    auto onObserved = sc->spec.onOffsetObserved;
    const float observedOffset = sc->offset;
    computeAbs(n, Point{ n.abs.x - n.frame.x, n.abs.y - n.frame.y });
    if (!overlays_.empty() || !nativeSurfaces_.empty() || hasVisibleRootFocusRing()) markPaintDirty();
    else markNodePaintDirty(n, n.abs, 8.f);
    if (!overlays_.empty()) layoutOverlays();
    // 非受控偏移发生真实变化后通知轻量观察回调（按值拷贝防重入，不自动强制重组）
    if (onObserved) {
        invokeScroll(std::move(onObserved), observedOffset);
    }
}

void View::applyScrollOffsetX(Node& n, float value, bool smooth) {
    ScrollExt* sc = n.scrollExt();
    if (!sc) return;
    const float maxOffset = std::max(0.f, sc->spec.contentExtentX - viewportExtentX(n));
    const float next = std::clamp(value, 0.f, maxOffset);
    sc->barLastActiveMsX = animationNowMs();
    if (sc->spec.offsetX >= 0.f) {
        if (sc->spec.onScrollX) {
            beginControlledScrollRequest(n);
            sc->targetX = next;
            invokeScroll(sc->spec.onScrollX, next);
        }
        return;
    }
    if (smooth && !isReducedMotion()) {
        if (setSmoothScrollTarget(sc->offsetX, next, maxOffset, sc->targetX, sc->velocityX, sc->animatingX)) {
            if (!overlays_.empty() || !nativeSurfaces_.empty() || hasVisibleRootFocusRing()) markPaintDirty();
            else markNodePaintDirty(n, n.abs, 8.f);
            return;
        }
    }
    sc->targetX = next;
    sc->velocityX = 0.f;
    sc->animatingX = false;
    if (next == sc->offsetX) return;
    sc->offsetX = next;
    computeAbs(n, Point{ n.abs.x - n.frame.x, n.abs.y - n.frame.y });
    if (!overlays_.empty() || !nativeSurfaces_.empty() || hasVisibleRootFocusRing()) markPaintDirty();
    else markNodePaintDirty(n, n.abs, 8.f);
    if (!overlays_.empty()) layoutOverlays();
}

void View::beginScrollBarPress(Node* bar, bool horizontal, Point p) {
    ScrollExt* sc = bar ? bar->scrollExt() : nullptr;
    if (!sc) return;
    // 上一次按下可能还挂在别的节点上：先释放它的按下态，再接管本次手势
    if (captured_ && captured_ != bar) {
        captured_->setFlag(kNodePressed, false);
        captured_->state &= ~kActive;
        captured_ = nullptr;
        captureButton_ = -1;
    }
    const Point local = windowToNodeLocal(*bar, p);
    const Point barAbs{ bar->abs.x + local.x, bar->abs.y + local.y };
    const bool useDualX = sc->spec.bothAxes && horizontal;
    const bool vertical = !horizontal;
    const float axis = vertical ? barAbs.y : barAbs.x;
    const Rect& thumb = useDualX ? sc->thumbX : sc->thumb;
    const float thumbStart = vertical ? thumb.y : thumb.x;
    const float thumbEnd = vertical ? thumb.bottom() : thumb.right();

    if (axis < thumbStart || axis > thumbEnd) {
        // 按在轨道空白：朝点击方向翻一屏（视口的 90%，留一点上下文），非受控容器平滑过渡
        const float dir = axis < thumbStart ? -1.f : 1.f;
        if (useDualX) {
            const float base = (sc->spec.offsetX < 0.f && sc->animatingX && (sc->targetX - sc->offsetX) * dir >= 0.f)
                                   ? sc->targetX
                                   : inputScrollOffset(*bar, true, scrollInputEpoch_);
            applyScrollOffsetX(*bar, base + dir * viewportExtentX(*bar) * 0.9f, true);
        } else {
            const float base = (sc->spec.offset < 0.f && sc->animating && (sc->target - sc->offset) * dir >= 0.f)
                                   ? sc->target
                                   : inputScrollOffset(*bar, false, scrollInputEpoch_);
            applyScrollOffset(*bar, base + dir * viewportExtent(*bar) * 0.9f, true);
        }
        return;
    }

    scrollBar_ = bar;
    scrollBarHorizontal_ = horizontal;
    scrollBarDragging_ = true;
    scrollBarAnchor_ = axis;
    scrollBarStartOffset_ = inputScrollOffset(*bar, useDualX, scrollInputEpoch_);
    if (useDualX) {
        sc->barDraggingX = true;
        sc->barLastActiveMsX = animationNowMs();
    } else {
        sc->barDragging = true;
        sc->barLastActiveMs = animationNowMs();
    }
    markScrollBarPaintDirty(*this, bar, horizontal);
    // 指针捕获到滚动条宿主：拖动不惊动内容节点，松手也不会误点到拇指下面的控件
    captured_ = bar;
    captureButton_ = 0;
}

void View::dragScrollBar(Point p) {
    Node& bar = *scrollBar_;
    ScrollExt* sc = bar.scrollExt();
    if (!sc) return;
    const Point local = windowToNodeLocal(bar, p);
    const Point barAbs{ bar.abs.x + local.x, bar.abs.y + local.y };
    const bool useDualX = sc->spec.bothAxes && scrollBarHorizontal_;
    const bool vertical = !scrollBarHorizontal_;
    const float axis = vertical ? barAbs.y : barAbs.x;
    const Rect& track = useDualX ? sc->trackX : sc->track;
    const Rect& thumb = useDualX ? sc->thumbX : sc->thumb;
    const float trackLen = vertical ? track.h : track.w;
    const float thumbLen = vertical ? thumb.h : thumb.w;
    const float span = trackLen - thumbLen;
    if (span <= 0.f) return;
    // 拇指可移动的距离对应全部可滚动距离，按比例换算，拖动与内容位移 1:1 跟手
    if (useDualX) {
        const float maxOffset = std::max(0.f, sc->spec.contentExtentX - viewportExtentX(bar));
        applyScrollOffsetX(bar, scrollBarStartOffset_ + (axis - scrollBarAnchor_) * maxOffset / span);
    } else {
        const float maxOffset = std::max(0.f, sc->spec.contentExtent - viewportExtent(bar));
        applyScrollOffset(bar, scrollBarStartOffset_ + (axis - scrollBarAnchor_) * maxOffset / span);
    }
}

void View::endScrollBarPress() {
    if (scrollBar_) {
        if (ScrollExt* sc = scrollBar_->scrollExt()) {
            const double now = animationNowMs();
            if (sc->barDragging) sc->barLastActiveMs = now;
            if (sc->barDraggingX) sc->barLastActiveMsX = now;
            sc->barDragging = false;
            sc->barDraggingX = false;
        }
        markScrollBarPaintDirty(*this, scrollBar_, scrollBarHorizontal_);
    }
    if (scrollBar_ && captured_ == scrollBar_) {
        captured_->setFlag(kNodePressed, false);
        captured_->state &= ~kActive;
        captured_ = nullptr;
        captureButton_ = -1;
    }
    scrollBar_ = nullptr;
    scrollBarHorizontal_ = false;
    scrollBarDragging_ = false;
}

void View::setFocus(Node* node, bool keyboard) {
    if (focused_ == node) {
        if (focused_ && keyboard && !focused_->focusVisible()) {
            focused_->setFlag(kNodeFocusVisible, true);
            markPaintDirty();
        }
        return;
    }
    Node* prev = focused_;
    const uint32_t newId = node ? node->a11yId : 0;
    std::vector<NodeSlot> outChain;
    if (prev) {
        for (Node* n = prev; n && !isAncestorOrSame(n, node); n = n->parent) {
            outChain.push_back(NodeSlot{ n, n->a11yId });
        }
    }
    std::vector<NodeSlot> inChain;
    if (node) {
        for (Node* n = node; n && !isAncestorOrSame(n, prev); n = n->parent) {
            inChain.push_back(NodeSlot{ n, n->a11yId });
        }
    }
    const uint64_t epoch = nodeDestroyEpoch_;

    imeComposing_ = false;
    if (prev && prev->textInput() && window_) {
        window_->cancelImeComposition();  // 窗口内切焦点时取消输入法组合态（13 §4 场景 B）
    }
    focused_ = node;
    if (prev) {
        prev->setFlag(kNodeFocused, false);
        prev->setFlag(kNodeFocusVisible, false);
        prev->state &= ~kFocus;
        // 沿公共祖先链向上冒泡 FocusOut，使 Tooltip/Popover(Focus) 包裹 Button/Input 时稳定感知失焦
        for (const NodeSlot& slot : outChain) {
            Node* n = resolveNode(slot.ptr, slot.id, epoch);
            if (!n) continue;
            Event out{ EventType::FocusOut };
            fillEvent(out, *n, mouse_);
            invokeEvent(*n, out);
            if (focused_ != resolveNode(node, newId, epoch)) return;  // 回调重入改变了焦点
        }
    }
    if (Node* liveFocus = resolveNode(node, newId, epoch)) {
        liveFocus->setFlag(kNodeFocused, true);
        liveFocus->state |= kFocus;
        // 键盘导航一律显焦点环；指针点击仅输入类/下拉类控件显聚焦光晕，按钮/开关不留粘滞蓝框
        const bool isField = liveFocus->kind == ComponentKind::Input || liveFocus->kind == ComponentKind::Select;
        liveFocus->setFlag(kNodeFocusVisible, keyboard || isField);
        for (const NodeSlot& slot : inChain) {
            Node* n = resolveNode(slot.ptr, slot.id, epoch);
            if (!n) continue;
            Event in{ EventType::FocusIn };
            fillEvent(in, *n, mouse_);
            invokeEvent(*n, in);
            if (!focused_ || focused_ != resolveNode(node, newId, epoch)) return;
        }
    }
    // 非文本控件获得焦点时关闭 IME（13 §4.1）
    syncImeEnabled(focused_ != nullptr && focused_->textInput());
    caretNextToggle_ = 0.0;
    caretVisible_ = true;
    markPaintDirty();
}

void View::focusFirst() {
    if (!focusables_.empty()) setFocus(focusables_.front(), true);
}

void View::moveFocus(int dir) {
    if (focusables_.empty()) return;
    std::vector<Node*> scope = focusables_;
    if (Node* modal = topModalOverlay(overlays_)) {
        // 仅在最顶层非惰性模态弹层内循环焦点（05 §5）
        scope.clear();
        collectFocusables(*modal, scope);
        if (scope.empty()) return;
    }
    auto it = std::find(scope.begin(), scope.end(), focused_);
    int index = 0;
    if (it == scope.end()) {
        index = dir >= 0 ? 0 : (int)scope.size() - 1;
    } else {
        const int cur = (int)(it - scope.begin());
        index = (cur + dir + (int)scope.size()) % (int)scope.size();
    }
    setFocus(scope[(size_t)index], true);
}

bool View::dismissTopOverlay() {
    for (auto it = overlays_.rbegin(); it != overlays_.rend(); ++it) {
        if (!isOverlayLive(**it)) continue;
        if (const OverlayExt* ov = (*it)->overlayExt(); ov && ov->spec.onDismiss) {
            invokeVoid(ov->spec.onDismiss, "overlay onDismiss");
            return true;
        }
        // 模态覆盖层即使未注册 onDismiss 也必须拦截 Esc，阻断穿透关闭下层弹窗或浮层
        if ((*it)->modal()) return true;
    }
    return false;
}

void View::scheduleChordExpiry(double nowMs) {
    if (!shortcuts_.hasPendingChord()) return;
    const int timeout = shortcuts_.chordTimeoutMs();
    postTimer(nowMs + static_cast<double>(timeout), [this] {
        shortcuts_.expireIfNeeded(animationNowMs());
    });
    if (window_) window_->requestFrameAt(static_cast<double>(timeout) / 1000.0);
}

void View::onInput(const InputEvent& ev) {
    switch (ev.type) {
        case InputType::PointerMove:
            mouse_ = ev.pos;
            shift_ = ev.shift;
            ctrl_ = ev.ctrl;
            alt_ = ev.alt;
            if (isDragging()) {
                dragOnMove(*this, ev.pos, ev.shift, ev.ctrl, ev.alt);
                break;
            }
            if (selectingText_) {
                extendTextSelection(ev.pos);
                break;
            }
            if (scrollBarDragging_) {
                dragScrollBar(ev.pos);
                break;
            }
            updateHover(ev.pos);
            // 指针停在滚动条轨道上时，不再向下方内容节点透传 PointerMove，避免撤销已派发的 PointerLeave
            if (!barHovered_) dispatchPointer(ev.pos, EventType::PointerMove, 0);
            break;

        case InputType::PointerLeave:
            mouse_ = Point{ -1.f, -1.f };
            if (barHovered_) {
                markScrollBarPaintDirty(*this, barHovered_, barHoveredHorizontal_);
                if (ScrollExt* sc = barHovered_->scrollExt()) {
                    sc->barHovered = false;
                    sc->barHoveredX = false;
                }
                barHovered_ = nullptr;
            }
            if (hovered_) {
                Node* old = hovered_;
                const uint32_t oldId = old->a11yId;
                old->setFlag(kNodeHovered, false);
                old->state &= ~kHover;
                hovered_ = nullptr;
                // 离开窗口时逐级通知全部祖先，避免内部节点消费导致外层浮层/行悬停态残留
                std::vector<NodeSlot> chain;
                for (Node* n = old; n; n = n->parent) chain.push_back(NodeSlot{ n, n->a11yId });
                const uint64_t epoch = nodeDestroyEpoch_;
                for (const NodeSlot& slot : chain) {
                    Node* n = resolveNode(slot.ptr, slot.id, epoch);
                    if (!n) continue;
                    Event e{ EventType::PointerLeave };
                    fillEvent(e, *n, mouse_);
                    invokeEvent(*n, e);
                }
                if (Node* liveOld = resolveNode(old, oldId, epoch)) {
                    if (nodeInteractionPaintPolicy(*liveOld) != InteractionPaintPolicy::None) {
                        markNodePaintDirty(*liveOld, liveOld->abs, 16.f);
                    }
                }
            }
            break;

        case InputType::PointerDown: {
            mouse_ = ev.pos;
            shortcuts_.resetDoubleTap();
            if (scrollBarDragging_) break;  // 其他按键不能夺走拇指拖拽的捕获
            // 文本选择（05 §10）：Alt + 左键选任意文本；默认可选的文本（Text.selectable）免 Alt
            if (ev.button == 0 && beginTextSelection(ev.pos, !ev.alt)) break;
            if (textSel_.active) clearTextSelection();   // 点到别处：收起选区
            // 点击覆盖层外部：逆序查找最顶层需要点击外部收起的弹层，跳过被动浮层与嵌套父弹层内部点击
            if (!overlays_.empty()) {
                auto isPassive = [](ComponentKind k) {
                    return k == ComponentKind::Message || k == ComponentKind::Notification ||
                           k == ComponentKind::Tooltip || k == ComponentKind::Loading;
                };
                auto hitInOverlayOrParent = [&](const Node* ov) -> bool {
                    const Node* cur = ov;
                    while (cur) {
                        if (isOverlayLive(*cur) &&
                            (hitTestNode(*const_cast<Node*>(cur), ev.pos) != nullptr || cur->abs.contains(ev.pos))) {
                            return true;
                        }
                        const OverlayExt* curOv = cur->overlayExt();
                        if (curOv && curOv->spec.dismissIgnoreAnchor && curOv->spec.anchor) {
                            const uint32_t anchorId = (uint32_t)(uintptr_t)curOv->spec.anchor;
                            Node* anchorNode = findNodeByElement(anchorId);
                            if (anchorNode && !anchorNode->inert() && !isUnderHiddenOverlay(anchorNode) &&
                                (hitTestNode(*anchorNode, ev.pos) != nullptr ||
                                 nodeLocalToWindowRect(*anchorNode, { 0.f, 0.f, anchorNode->abs.w, anchorNode->abs.h })
                                     .contains(ev.pos))) {
                                return true;
                            }
                        }
                        if (!curOv || curOv->parentOverlayId == 0) break;
                        const Node* parentOv = nullptr;
                        for (const auto& cand : overlays_) {
                            if (cand->elementId == curOv->parentOverlayId) {
                                parentOv = cand.get();
                                break;
                            }
                        }
                        // 全屏模态祖先（Dialog/Drawer/MessageBox）不得算作子弹窗的"内部面板"，否则内部 Popover 点击外部永不关闭
                        if (!parentOv || !isOverlayLive(*parentOv) || parentOv->modal()) break;
                        cur = parentOv;
                    }
                    return false;
                };
                bool dismissedOutside = false;
                for (auto it = overlays_.rbegin(); it != overlays_.rend(); ++it) {
                    Node* top = it->get();
                    if (!isOverlayLive(*top)) continue;
                    if (isPassive(top->kind)) continue;
                    // 模态层内部处理自己的背景遮罩点击，且阻断下层弹层的外部点击判定
                    if (top->modal()) break;
                    const OverlayExt* topOv = top->overlayExt();
                    if (!topOv || !topOv->spec.onDismiss || !topOv->spec.dismissOnOutsideClick) {
                        if (top->abs.contains(ev.pos)) break;
                        continue;
                    }
                    if (hitInOverlayOrParent(top)) break;
                    invokeVoid(topOv->spec.onDismiss, "overlay onDismiss");
                    dismissedOutside = true;
                    break;
                }
                // 左键点外部收起并吞掉点击防止误触底层控件；右键点外部收起旧菜单后继续派发，支持一次右键直切到新行菜单
                if (dismissedOutside && ev.button != 1) break;
            }
            shift_ = ev.shift;
            ctrl_ = ev.ctrl;
            alt_ = ev.alt;
            // 滚动条优先：按在轨道/拇指上不惊动内容节点，也不抢焦点
            bool barHoriz = false;
            if (Node* bar = ev.button == 0 ? scrollBarAt(ev.pos, &barHoriz) : nullptr) {
                beginScrollBarPress(bar, barHoriz, ev.pos);
                markPaintDirty();
                break;
            }
            Node* target = hitAt(ev.pos);
            Node* handler = target;
            while (handler && !handler->hasEvent() && !handler->focusable()) handler = handler->parent;
            const bool hadHandler = (handler != nullptr);
            const uint32_t handlerId = handler ? handler->a11yId : 0;
            const uint64_t epoch = nodeDestroyEpoch_;
            // 点击空白区域时清除当前输入焦点，避免输入框光标长期滞留
            setFocus(focusableFrom(handler ? handler : target), false);
            handler = resolveNode(handler, handlerId, epoch);
            if (captured_ && captured_ != handler) {
                captured_->setFlag(kNodePressed, false);
                captured_->state &= ~kActive;
            }
            captured_ = handler;
            captureButton_ = handler ? ev.button : -1;
            if (handler) {
                handler->setFlag(kNodePressed, true);
                handler->state |= kActive;
            }
            // 若原点击目标在 FocusOut 回调期被卸载，不再对下方新暴露的无关节点误派发 PointerDown
            if (!hadHandler || handler != nullptr) {
                dispatchPointer(ev.pos, EventType::PointerDown, ev.button);
            }
            markPaintDirty();
            break;
        }

        case InputType::PointerUp: {
            shift_ = ev.shift;
            ctrl_ = ev.ctrl;
            alt_ = ev.alt;
            if (isDragging() && (ev.button == 0 || ev.button < 0)) {
                dragOnDrop(*this, ev.pos, ev.shift, ev.ctrl, ev.alt);
                markPaintDirty();
                break;
            }
            if (selectingText_) {   // 拖选结束：选区留在原地，通知视图重组以显现划词浮动工具栏
                selectingText_ = false;
                markPaintDirty();
                if (textSel_.active) markAllDirty();
                break;
            }
            if (scrollBar_) {  // 拖动滚动条结束：指针捕获就地释放，不向内容派发抬起
                if (ev.button == captureButton_) {
                    endScrollBarPress();
                    markPaintDirty();
                }
                break;
            }
            // 仅向按下时捕获的节点派发 PointerUp，并先释放捕获态再回调：
            // 避免外部点击收起浮层、滚轨翻屏或空白处按下后抬起误触发下方控件的点击，
            // 也避免回调内同步打开模态框时失焦合成第二次 PointerUp 或粘滞按下态
            Node* target = captured_;
            if (captured_ && (captureButton_ < 0 || ev.button == captureButton_)) {
                captured_->setFlag(kNodePressed, false);
                captured_->state &= ~kActive;
                captured_ = nullptr;
                captureButton_ = -1;
            }
            if (target) dispatchPointer(ev.pos, EventType::PointerUp, ev.button, target);
            markPaintDirty();
            break;
        }

        case InputType::Wheel: {
            mouse_ = ev.pos;
            Node* target = hitAt(ev.pos);
            const uint32_t targetId = target ? target->a11yId : 0;
            const uint64_t epoch = nodeDestroyEpoch_;
            // 先给节点（可滚动的自定义控件，如 TextArea），未消费再交给滚动容器（11 §5）
            Event e{ EventType::Wheel };
            e.wheel = ev.wheel;
            e.wheelX = ev.wheelX;
            e.windowPos = ev.pos;
            e.shift = ev.shift;
            e.ctrl = ev.ctrl;
            e.alt = ev.alt;
            if (!target || !bubble(target, e)) {
                if (Node* liveTarget = resolveNode(target, targetId, epoch)) {
                    scrollBy(liveTarget, ev.wheel, ev.wheelX, ev.shift);
                }
            }
            updateHover(ev.pos);
            break;
        }

        case InputType::KeyDown: {
            suppressChar_ = false;
            shift_ = ev.shift;
            ctrl_ = ev.ctrl;
            alt_ = ev.alt;
            if (!focused_ || !focused_->textInput()) imeComposing_ = false;
            Event e{ EventType::KeyDown };
            e.vk = ev.vk;
            e.shift = ev.shift;
            e.ctrl = ev.ctrl;
            e.alt = ev.alt;
            e.repeat = ev.repeat;
            e.windowPos = mouse_;
            // 选区在时先吃掉复制与取消键：焦点停在哪都不影响"复制我选中的这段"
            if (textSel_.active) {
                if (ev.ctrl && ev.vk == Key::kC) {
                    const std::wstring picked = textSelectionContent();
                    if (!picked.empty()) platform_->setClipboardText(picked);
                    suppressChar_ = true;
                    break;
                }
                if (ev.vk == Key::kEscape) {
                    clearTextSelection();
                    suppressChar_ = true;
                    break;
                }
            }
            // 快捷键和弦 Capture 阶段：IME 组合态与录制态自动跳过，不误吃中文输入或按键录制
            const KeyStroke stroke{ ev.vk, ev.ctrl, ev.shift, ev.alt };
            const double keyNowMs = animationNowMs();
            Node* keyTarget = resolveKeyTarget(overlays_, focused_);
            const bool inModal = hasModalOverlay();
            const bool textOrCapturedFocus =
                keyTarget && (keyTarget->textInput() || keyTarget->captureKeys());
            if (ShortcutManager::isModifierKey(ev.vk)) {
                if (isDragging()) {
                    dragOnModifiersChanged(ev.shift, ev.ctrl, ev.alt);
                }
                if (!imeComposing_ && !shortcuts_.isRecording()) {
                    const bool otherMods =
                        (ev.ctrl && ev.vk != Key::kCtrl && ev.vk != Key::kLCtrl && ev.vk != Key::kRCtrl) ||
                        (ev.shift && ev.vk != Key::kShift && ev.vk != Key::kLShift && ev.vk != Key::kRShift) ||
                        (ev.alt && ev.vk != Key::kAlt && ev.vk != Key::kLAlt && ev.vk != Key::kRAlt);
                    shortcuts_.dispatchModifierKey(ev.vk, true, ev.repeat, otherMods, keyNowMs,
                                                   textOrCapturedFocus, inModal);
                }
            } else {
                shortcuts_.resetDoubleTap();
                if (ev.vk == Key::kEscape && isDragging()) {
                    cancelDrag();
                    suppressChar_ = true;
                    break;
                }
                if (!imeComposing_ && !shortcuts_.isRecording()) {
                    if (shortcuts_.dispatchCapture(stroke, textOrCapturedFocus, ev.repeat, keyNowMs, inModal)) {
                        suppressChar_ = true;
                        scheduleChordExpiry(keyNowMs);
                        break;
                    }
                }
            }
            // 优先级：焦点节点 → 祖先 → 全局（05 §6）；模态遮罩开启时阻断背景输入目标
            if (keyTarget && bubble(keyTarget, e)) break;
            if (!imeComposing_ && !shortcuts_.isRecording()) {
                if (shortcuts_.dispatchBubble(stroke, ev.repeat, keyNowMs, textOrCapturedFocus, inModal)) {
                    suppressChar_ = true;
                    scheduleChordExpiry(keyNowMs);
                    break;
                }
            }
            if (globalKey_) {
                const auto handler = globalKey_;
                Event ge{ EventType::KeyDown };
                ge.vk = ev.vk;
                ge.shift = ev.shift;
                ge.ctrl = ev.ctrl;
                ge.alt = ev.alt;
                ge.repeat = ev.repeat;
                ge.windowPos = mouse_;
                bool handled = false;
                try {
                    handled = handler(ge) || ge.handled;
                } catch (const std::exception& ex) {
                    logMessage(LogLevel::Error, "core ", "global key handler threw: %s", ex.what());
                } catch (...) {
                    logMessage(LogLevel::Error, "core ", "global key handler threw unknown exception");
                }
                if (handled) {
                    suppressChar_ = true;
                    break;
                }
            }
            if (ev.vk == Key::kTab) {
                moveFocus(ev.shift ? -1 : 1);
                suppressChar_ = true;
                break;
            }
            if (ev.vk == Key::kEscape) {
                // IME 组合中按 Esc 不应穿透关闭外层弹层（避免打中文按 Esc 取消拼音把整个弹窗关掉）
                if (!imeComposing_ && !dismissTopOverlay()) setFocus(nullptr);
                suppressChar_ = true;
                break;
            }
            break;
        }

        case InputType::KeyUp: {
            suppressChar_ = false;
            shift_ = ev.shift;
            ctrl_ = ev.ctrl;
            alt_ = ev.alt;
            if (ShortcutManager::isModifierKey(ev.vk)) {
                if (isDragging()) {
                    dragOnModifiersChanged(ev.shift, ev.ctrl, ev.alt);
                }
                if (!imeComposing_ && !shortcuts_.isRecording()) {
                    Node* keyTarget = resolveKeyTarget(overlays_, focused_);
                    const bool textOrCapturedFocus =
                        keyTarget && (keyTarget->textInput() || keyTarget->captureKeys());
                    const bool inModal = hasModalOverlay();
                    if (shortcuts_.dispatchModifierKey(ev.vk, false, false, false, animationNowMs(),
                                                       textOrCapturedFocus, inModal)) {
                        break;
                    }
                }
            }
            Event e{ EventType::KeyUp };
            e.vk = ev.vk;
            e.shift = ev.shift;
            e.ctrl = ev.ctrl;
            e.alt = ev.alt;
            e.windowPos = mouse_;
            if (Node* target = resolveKeyTarget(overlays_, focused_)) bubble(target, e);
            break;
        }

        case InputType::Char: {
            if (suppressChar_) break;
            Event e{ EventType::Char };
            e.ch = ev.ch;
            e.text = ev.text;
            e.textLength = ev.textLength;
            e.shift = ev.shift;
            e.ctrl = ev.ctrl;
            e.alt = ev.alt;
            e.windowPos = mouse_;
            if (Node* target = resolveKeyTarget(overlays_, focused_)) bubble(target, e);
            break;
        }

        case InputType::ImeStart:
        case InputType::ImeUpdate:
        case InputType::ImeCommit: {
            if (ev.type == InputType::ImeStart) imeComposing_ = true;
            else if (ev.type == InputType::ImeUpdate) imeComposing_ = (ev.textLength > 0);
            else if (ev.type == InputType::ImeCommit) imeComposing_ = false;
            Event e{ ev.type == InputType::ImeCommit ? EventType::CompositionCommit
                                                     : EventType::CompositionUpdate };
            e.text = ev.text;
            e.textLength = ev.textLength;
            e.windowPos = mouse_;
            if (Node* target = resolveKeyTarget(overlays_, focused_)) bubble(target, e);
            break;
        }

        case InputType::ImeEnd: {
            imeComposing_ = false;
            Event e{ EventType::CompositionCommit };
            e.text = nullptr;
            e.textLength = 0;
            e.windowPos = mouse_;
            if (Node* target = resolveKeyTarget(overlays_, focused_)) bubble(target, e);
            break;
        }

        case InputType::FocusLost: {
            // 失焦时释放捕获、取消挂起和弦与进行中拖拽，并柔和弱化窗口边框
            imeComposing_ = false;
            suppressChar_ = false;
            shortcuts_.cancelPendingChord();
            shortcuts_.resetDoubleTap();
            cancelDrag();
            windowActive_ = false;
            if (window_) {
                const Color bg = Tok::color(Tk::kColorBgPage);
                const Color muted = Tok::color(Tk::kColorBorderBase).compositeOver(bg).mix(bg, 0.45f);
                window_->setChromeAppearance(resolveChromeDark(window_->chromeThemeMode(), Theme::current().dark()), muted);
            }
            endScrollBarPress();
            if (captured_) {
                Node* wasCaptured = captured_;
                const int btn = captureButton_ >= 0 ? captureButton_ : 0;
                captured_->setFlag(kNodePressed, false);
                captured_->state &= ~kActive;
                captured_ = nullptr;
                captureButton_ = -1;
                // 用视口外坐标结束拖拽态，同时避免按钮类的 bounds.contains 误触发 onClick
                Event cancelUp{ EventType::PointerUp };
                cancelUp.button = btn;
                cancelUp.shift = shift_;
                cancelUp.ctrl = ctrl_;
                cancelUp.alt = alt_;
                cancelUp.windowPos = Point{ -1e6f, -1e6f };
                bubble(wasCaptured, cancelUp);
            }
            Event e{ EventType::CompositionCommit };
            e.text = nullptr;
            e.windowPos = mouse_;
            if (focused_) bubble(focused_, e);
            markPaintDirty();
            break;
        }

        case InputType::FocusGained: {
            windowActive_ = true;
            if (window_) {
                const Color chromeBorder = Tok::color(Tk::kColorBorderBase).compositeOver(Tok::color(Tk::kColorBgPage));
                window_->setChromeAppearance(resolveChromeDark(window_->chromeThemeMode(), Theme::current().dark()),
                                             chromeBorder);
            }
            if (focused_ && focused_->textInput()) resetCaretBlink();
            markPaintDirty();
            break;
        }

        case InputType::Resize:
            syncWindowMetrics(ev.size, true);
            break;

        case InputType::DpiChanged:
            dpi_ = ev.dpi;
            if (ev.size.w > 0.f) windowSize_ = ev.size;
            ++composer_.memoEpoch;
            markComposeDirty();
            break;

        case InputType::Redraw:
            markPaintDirty();
            break;

        case InputType::FileDragEnter: {
            fileDragActive_ = true;
            fileDragCount_ = std::max(0, ev.fileCount);
            markAllDirty();
            Event e{ EventType::FileDragEnter };
            e.windowPos = ev.pos;
            e.fileCount = fileDragCount_;
            Node* target = hitAt(ev.pos);
            bubble(target ? target : &root_, e);
            break;
        }

        case InputType::FileDragOver: {
            if (!fileDragActive_) {
                fileDragActive_ = true;
                markAllDirty();
            }
            Event e{ EventType::FileDragOver };
            e.windowPos = ev.pos;
            e.fileCount = fileDragCount_;
            Node* target = hitAt(ev.pos);
            bubble(target ? target : &root_, e);
            break;
        }

        case InputType::FileDragLeave: {
            if (fileDragActive_) {
                fileDragActive_ = false;
                fileDragCount_ = 0;
                markAllDirty();
            }
            Event e{ EventType::FileDragLeave };
            bubble(&root_, e);
            break;
        }

        case InputType::DropFiles: {
            if (fileDragActive_) {
                fileDragActive_ = false;
                fileDragCount_ = 0;
                markAllDirty();
            }
            // 拖放文件：按落点命中节点派发，未命中任何节点时交给根（05 §7）
            if (ev.fileCount <= 0 || !ev.files) break;
            Event e{ EventType::DropFiles };
            e.files = ev.files;
            e.fileCount = ev.fileCount;
            e.windowPos = ev.pos;
            Node* target = hitAt(ev.pos);
            bubble(target ? target : &root_, e);
            break;
        }

        default:
            break;
    }
    // 输入可能只改了交互状态（hover/焦点/滚动），必须主动唤醒一次帧循环（回调期若主窗已关则跳过）
    if (window_ && takeFrameRequest()) window_->requestFrame();
}

}  // namespace el::detail

namespace el {

void setGlobalKeyHandler(std::function<bool(Event&)> handler) {
    // 每个窗口一套快捷键：作用在当前视图上（05 §6）
    if (detail::View* view = detail::currentViewOrNull()) view->setGlobalKey(std::move(handler));
}

std::function<bool(Event&)>& globalKeyHandler() {
    EL_ASSERT(detail::currentViewOrNull() != nullptr);
    return detail::currentView().globalKey();
}
}  // namespace el
