// 虚拟列表实现：固定行高 O(1) 路径 + 变高 Fenwick Tree O(log N) 动态前缀和 + 贴底锚定 + 粘性分组头。
#include "el/widgets/virtual_list.h"
#include "virtual_list_heights.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

using virtual_list_detail::HeightIndex;

float contentOfFixed(size_t count, float itemSize, float gap) {
    if (count == 0) return 0.f;
    return static_cast<float>(count) * itemSize + gap * static_cast<float>(count - 1);
}

struct RowRange {
    size_t first = 0;
    size_t last = 0;
};

RowRange visibleRangeFixed(size_t count, float stride, float scroll, float viewport, size_t overscan) {
    RowRange range;
    if (count == 0) return range;
    const size_t top = std::min(count - 1, static_cast<size_t>(std::max(0.f, scroll) / stride));
    range.first = top > overscan ? top - overscan : 0;
    const float limit = scroll + std::max(0.f, viewport);
    size_t end = top;
    while (end < count && static_cast<float>(end) * stride < limit) ++end;
    range.last = std::min(count, end + overscan);
    return range;
}

RowRange visibleRangeVariable(const HeightIndex& idx, float scroll, float viewport, size_t overscan) {
    RowRange range;
    const size_t count = idx.count();
    if (count == 0) return range;
    const size_t top = idx.findIndexAt(scroll);
    range.first = top > overscan ? top - overscan : 0;
    const float limit = scroll + std::max(0.f, viewport);
    size_t end = top;
    while (end < count && idx.offsetOf(end) < limit) ++end;
    if (end == top && end < count) ++end;
    range.last = std::min(count, end + overscan);
    return range;
}

struct ViewportVisual;

struct VirtualListCtx : std::enable_shared_from_this<VirtualListCtx> {
    std::shared_ptr<ViewportVisual> viewportVisual;
    bool mounted = true;
    size_t count = 0;
    float itemSize = 0.f;
    float gap = 0.f;
    float viewport = 0.f;
    float lastViewportW = 0.f;
    float lastRenderedScroll = 0.f;
    bool controlled = false;
    bool variableHeight = false;
    bool stickToBottom = false;
    bool smoothStick = false;
    float stickSmoothingMs = 68.f;
    float stickThreshold = 24.f;
    bool sticking = false;
    bool stickInitialized = false;
    bool initialStickSnapped = false;
    uint8_t snapStickPasses = 0; // 视口尺寸变化收敛预算（最多覆盖同帧 4 趟收敛，绝不跨常规流式帧自续）
    bool stickChaseActive = false;
    bool stickFrameQueued = false;
    double stickLastStepMs = 0.0;
    bool scrollDispatchQueued = false;
    std::optional<float> pendingScroll;
    std::optional<float> observedOffset;
    std::optional<float> requestedOffset;
    float lastNotifiedStickMax = -1.f;

    // 跨未实测行跳转锚点：在可视窗口全部行实测稳定前持续锁定目标行顶边，收敛当帧自动释放
    std::optional<size_t> anchorTargetIndex;
    float anchorTopInset = 0.f;

    // 离散鼠标滚轮平滑惯性通道（帧率无关指数追随；触控板微增量与滚动条拖拽直通 1:1）
    bool wheelActive = false;
    bool wheelStepped = false;
    bool wheelFrameQueued = false;
    float wheelTarget = 0.f;
    double wheelLastStepMs = 0.0;

    // 命令式平滑滚动通道（EaseOutCubic，遇手动滚轮/拖拽立即中断）
    bool smoothActive = false;
    bool smoothToEnd = false;
    double smoothStartMs = 0.0;
    int smoothDurationMs = 220;
    float smoothStartOffset = 0.f;
    float smoothTargetOffset = 0.f;
    std::optional<size_t> smoothTargetIndex;
    float smoothTargetInset = 0.f;

    std::function<void(float)> onScroll;
    std::function<float(size_t)> estimatedHeight;
    std::function<void(size_t, float)> onMeasured;
    std::function<void(bool)> onStickChange;
    HeightIndex heights;
    std::vector<std::pair<size_t, float>> layoutRows;
    State<float> offsetState;
    State<float> viewportHeight;
    State<uint64_t> measureRev;
    // 粘性分组头有序索引表（O(log K) 二分查找，避免十万行稀疏分组头 O(N) 回扫）
    std::vector<size_t> stickyIndices;
    size_t stickyScannedCount = 0;
    uint64_t lastDataVersion = 0;
    bool stickyDirty = true;
    // 可视区间上报记忆
    bool reported = false;
    size_t first = 0;
    size_t last = 0;

    float stride() const { return itemSize + gap; }
    float content() const {
        return variableHeight ? heights.totalHeight() : contentOfFixed(count, itemSize, gap);
    }
    float maxScroll() const { return std::max(0.f, content() - viewport); }
    float offsetOf(size_t index) const {
        return variableHeight ? heights.offsetOf(index) : static_cast<float>(index) * stride();
    }
    float heightOf(size_t index) const {
        return variableHeight ? heights.heightOf(index) : itemSize;
    }
    void cancelProgrammaticNav() {
        smoothActive = false;
        smoothToEnd = false;
        smoothTargetIndex.reset();
        smoothTargetInset = 0.f;
        anchorTargetIndex.reset();
        anchorTopInset = 0.f;
        pendingScroll.reset();
        stickChaseActive = false;
        wheelActive = false;
        wheelStepped = false;
    }

    void setStickingInternal(bool next) {
        if (!stickToBottom) next = false;
        if (sticking == next) return;
        sticking = next;
        if (!next) snapStickPasses = 0;
        lastNotifiedStickMax = -1.f;
        if (onStickChange) invokeCopy(onStickChange, next);
    }

    void writeScroll(float target) {
        if (!mounted) return;
        if (!controlled) {
            offsetState.set(target);
            if (onScroll) invokeCopy(onScroll, target);
        } else if (onScroll) {
            requestedOffset = target;
            invokeCopy(onScroll, target);
        }
    }

    void scheduleControlledScroll(float target) {
        if (!controlled || !onScroll) return;
        pendingScroll = target;
        if (scrollDispatchQueued) return;
        scrollDispatchQueued = true;
        detail::postAfterLayout([weak = weak_from_this()] {
            if (auto self = weak.lock(); self && self->mounted) {
                self->scrollDispatchQueued = false;
                const auto pending = std::exchange(self->pendingScroll, std::nullopt);
                if (pending && self->controlled) self->writeScroll(*pending);
            }
        });
    }

    bool observeOffset(std::optional<float> value) {
        const bool changed = observedOffset != value;
        const bool acknowledgesRequest = requestedOffset && value && std::fabs(*requestedOffset - *value) <= 0.5f;
        // 回写本组件提出的位置时继续动画或测量，业务主动定位时取消旧请求。
        const bool external = changed && !acknowledgesRequest &&
                              (observedOffset || smoothActive || anchorTargetIndex);
        if (changed) requestedOffset.reset();
        observedOffset = value;
        if (external) cancelProgrammaticNav();
        return external;
    }

    void finishScroll(float target, std::optional<size_t> index, float topInset = 0.f) {
        if (variableHeight && index) {
            anchorTargetIndex = index;
            anchorTopInset = std::max(0.f, topInset);
            requestLayout();
        }
        if (stickToBottom) setStickingInternal(maxScroll() - target <= stickThreshold);
    }

    void startScroll(float value, int durationMs, std::optional<size_t> index = {}, bool toEnd = false,
                     float topInset = 0.f) {
        cancelProgrammaticNav();
        const float inset = std::max(0.f, topInset);
        const float target = std::clamp(value - inset, 0.f, maxScroll());
        const float current = controlled ? lastRenderedScroll : offsetState.peek();
        if (durationMs <= 0 || std::fabs(target - current) < 1.f) {
            finishScroll(target, index, inset);
            writeScroll(target);
            return;
        }
        smoothTargetIndex = index;
        smoothTargetInset = inset;
        smoothToEnd = toEnd;
        smoothStartOffset = current;
        smoothTargetOffset = target;
        smoothStartMs = animationNowMs();
        smoothDurationMs = durationMs;
        smoothActive = true;
        setStickingInternal(false);
        measureRev.touch();
    }
};

struct ViewportVisual : VisualBase {
    std::weak_ptr<VirtualListCtx> ctx;
};

struct MeasuredRowVisual : VisualBase {
    std::shared_ptr<VirtualListCtx> ctx;
    size_t index = 0;
};

void layoutMeasuredRow(const VisualBase& raw, Size size) {
    const auto& row = static_cast<const MeasuredRowVisual&>(raw);
    row.ctx->layoutRows.emplace_back(row.index, size.h);
}

void layoutViewport(const VisualBase& raw, Size size) {
    const auto& visual = static_cast<const ViewportVisual&>(raw);
    auto live = visual.ctx.lock();
    if (!live) return;
    auto& ctx = *live;
    // 最小化或容器折叠成 0 尺寸时直接丢弃测量，保护已有行高表与滚动锚点不被 0 宽污染
    if (size.w <= 1.f || size.h <= 1.f) {
        ctx.layoutRows.clear();
        return;
    }
    const float prevW = ctx.lastViewportW;
    const float prevH = ctx.viewportHeight.peek();
    const bool heightChanged = std::fabs(prevH - size.h) > 0.5f;
    const bool widthChanged = std::fabs(prevW - size.w) > 0.5f;
    const bool hadValidViewport = prevW > 1.f && prevH > 1.f;
    const bool viewportResized = hadValidViewport && (widthChanged || heightChanged);
    if (heightChanged) ctx.viewportHeight.set(size.h);
    if (widthChanged) ctx.lastViewportW = size.w;
    ctx.viewport = ctx.viewportHeight.peek();

    // 所有已放置的行（含视口外预渲染行）都参与测量，一轮布局只补偿一次偏移。
    const float current = ctx.pendingScroll.value_or(ctx.lastRenderedScroll);
    const size_t topRow = ctx.layoutRows.empty() ? 0 : ctx.heights.findIndexAt(current);
    float deltaAbove = 0.f;
    bool heightsChanged = false;
    for (const auto& [index, height] : ctx.layoutRows) {
        const float delta = ctx.heights.updateMeasured(index, height);
        if (delta == 0.f) continue;
        heightsChanged = true;
        if (index < topRow) deltaAbove += delta;
        if (ctx.onMeasured) {
            detail::postAfterLayout([weak = ctx.weak_from_this(), index, height] {
                if (auto live = weak.lock(); live && live->mounted && live->onMeasured) {
                    invokeCopy(live->onMeasured, index, height);
                }
            });
        }
    }
    ctx.layoutRows.clear();

    if (heightsChanged || viewportResized) {
        constexpr uint8_t kResizeSnapBudget = 4;
        const bool resizeStick = viewportResized && ctx.stickToBottom && ctx.sticking;
        const bool snapNow = (ctx.snapStickPasses > 0) || resizeStick;
        bool scrollAdjusted = false;
        if (ctx.smoothActive) {
            ctx.smoothStartOffset = std::max(0.f, ctx.smoothStartOffset + deltaAbove);
        } else if (ctx.wheelActive && !ctx.controlled) {
            // 惯性滚轮滑过未实测历史行时，同步平移目标与当前偏移，保持视觉速度恒定无回弹
            if (deltaAbove != 0.f) {
                const float maxS = ctx.maxScroll();
                ctx.wheelTarget = std::clamp(ctx.wheelTarget + deltaAbove, 0.f, maxS);
                const float compensated = std::clamp(current + deltaAbove, 0.f, maxS);
                if (std::fabs(compensated - current) > 0.5f) {
                    ctx.offsetState.set(compensated);
                    scrollAdjusted = true;
                }
            }
        } else if (ctx.sticking && ctx.smoothStick && !isReducedMotion() && !ctx.controlled &&
                   ctx.initialStickSnapped && !snapNow) {
            // 常规流式增长的阻尼追底模式：不在此处硬跳至 maxScroll，交由下一拍平滑指数追随吸收高度增量
            if (deltaAbove != 0.f) {
                const float compensated = std::clamp(current + deltaAbove, 0.f, ctx.maxScroll());
                if (std::fabs(compensated - current) > 0.5f) {
                    ctx.offsetState.set(compensated);
                    scrollAdjusted = true;
                }
            }
        } else {
            float target = current + deltaAbove;
            if (ctx.anchorTargetIndex) target = std::max(0.f, ctx.offsetOf(*ctx.anchorTargetIndex) - ctx.anchorTopInset);
            else if (ctx.sticking) target = ctx.maxScroll();
            target = std::clamp(target, 0.f, ctx.maxScroll());
            if (std::fabs(target - current) > 0.5f) {
                if (ctx.controlled) ctx.scheduleControlledScroll(target);
                else ctx.offsetState.set(target);
                scrollAdjusted = true;
            }
        }
        if (heightsChanged) ctx.measureRev.touch();
        // 仅在真正发生行高、视口高度或滚动偏移变化时请求绘制前同帧收敛；贴底直落预算仅由视口尺寸变化授予
        const bool needSettle = !ctx.controlled && (heightsChanged || scrollAdjusted || heightChanged);
        if (resizeStick && needSettle) {
            ctx.stickChaseActive = false;
            ctx.wheelActive = false;
            ctx.wheelStepped = false;
            ctx.snapStickPasses = kResizeSnapBudget;
        } else if (!needSettle) {
            ctx.snapStickPasses = 0;
        }
        if (needSettle && (snapNow || viewportResized || std::fabs(deltaAbove) > 0.5f)) {
            detail::requestSameFrameSettle();
        }
    } else if (!heightChanged && !widthChanged) {
        ctx.snapStickPasses = 0;
        ctx.anchorTargetIndex.reset();
    }
}

void emitEmpty(const Slot& empty, const Locale& loc, const std::shared_ptr<ViewportVisual>& viewport) {
    EmitSpec spec;
    spec.kind = ComponentKind::VirtualList;
    spec.layout = LayoutKind::Column;
    spec.visual = viewport;
    spec.onLayout = layoutViewport;
    spec.hitTestable = false;
    Emit(spec, Modifier{}.growWeight(1.f).alignItems(Align::Center).justifyContent(Justify::Center), [&] {
        if (empty) {
            empty();
            return;
        }
        Text(TextProps{ .content = loc.noData, .color = Tk::kColorTextPlaceholder }, Modifier{});
    });
}

// 句柄随挂载生命周期失效，外部长期保存句柄也不会持有业务回调。
auto mountedAction(std::weak_ptr<VirtualListCtx> weak, auto action) {
    return [weak = std::move(weak), action](auto... args) {
        if (auto live = weak.lock(); live && live->mounted) action(*live, args...);
    };
}

VirtualListProps::Api makeApi(const std::shared_ptr<VirtualListCtx>& live) {
    const std::weak_ptr<VirtualListCtx> weak = live;
    const auto scroll = mountedAction(weak, [](VirtualListCtx& ctx, float value, int durationMs) {
        ctx.startScroll(value, durationMs);
    });
    const auto scrollIndex = mountedAction(weak, [](VirtualListCtx& ctx, size_t index, float topInset, int durationMs) {
        if (ctx.count == 0) return;
        index = std::min(index, ctx.count - 1);
        ctx.startScroll(ctx.offsetOf(index), durationMs, index, false, topInset);
    });
    const auto scrollEnd = mountedAction(weak, [](VirtualListCtx& ctx, int durationMs) {
        ctx.startScroll(ctx.maxScroll(), durationMs, {}, true);
    });

    VirtualListProps::Api api;
    api.scrollToIndex = [scrollIndex](size_t index) { scrollIndex(index, 0.f, 0); };
    api.scrollToIndexSmooth = [scrollIndex](size_t index, int durationMs) { scrollIndex(index, 0.f, durationMs); };
    api.scrollToIndexWithInset = scrollIndex;
    api.scrollTo = [scroll](float offset) { scroll(offset, 0); };
    api.scrollToSmooth = scroll;
    api.scrollBy = mountedAction(weak, [](VirtualListCtx& ctx, float delta) {
        if (std::fabs(delta) < 0.01f) return;
        ctx.cancelProgrammaticNav();
        const float maxNow = ctx.maxScroll();
        const float cur = ctx.controlled ? ctx.lastRenderedScroll : ctx.offsetState.peek();
        const float next = std::clamp(cur + delta, 0.f, maxNow);
        if (ctx.stickToBottom) {
            // 向上微滚即立刻脱离吸底（兼容高精度触控板 0.4 DIP 级步进），仅向下滚入阈值时重新吸底
            if (delta < -0.01f && next < maxNow - 0.01f) {
                ctx.setStickingInternal(false);
            } else if (delta > 0.01f && maxNow - next <= ctx.stickThreshold) {
                ctx.setStickingInternal(true);
            }
        }
        ctx.writeScroll(next);
    });
    api.currentOffset = [weak] {
        auto live = weak.lock();
        return (live && live->mounted) ? live->lastRenderedScroll : 0.f;
    };
    api.maxScroll = [weak] {
        auto live = weak.lock();
        return (live && live->mounted) ? live->maxScroll() : 0.f;
    };
    api.scrollToEnd = [scrollEnd] { scrollEnd(0); };
    api.scrollToEndSmooth = scrollEnd;
    api.setSticking = mountedAction(weak, [](VirtualListCtx& ctx, bool stick) {
        if (!ctx.stickToBottom) return;
        if (stick) ctx.cancelProgrammaticNav();
        ctx.setStickingInternal(stick);
        if (stick) {
            ctx.initialStickSnapped = true;
            ctx.writeScroll(ctx.maxScroll());
        }
    });
    api.isSticking = [weak] {
        auto live = weak.lock();
        return live && live->mounted && live->sticking;
    };
    api.invalidateHeight = mountedAction(weak, [](VirtualListCtx& ctx, size_t index) {
        if (!ctx.variableHeight) return;
        ctx.heights.invalidate(index, ctx.itemSize, ctx.estimatedHeight);
        ctx.measureRev.touch();
    });
    api.invalidateAllHeights = mountedAction(weak, [](VirtualListCtx& ctx) {
        ctx.stickyScannedCount = 0;
        ctx.stickyIndices.clear();
        ctx.stickyDirty = true;
        if (ctx.variableHeight) ctx.heights.resetAll(ctx.itemSize, ctx.gap, ctx.estimatedHeight);
        ctx.measureRev.touch();
    });
    api.invalidateSticky = mountedAction(weak, [](VirtualListCtx& ctx) {
        ctx.stickyScannedCount = 0;
        ctx.stickyIndices.clear();
        ctx.stickyDirty = true;
        ctx.measureRev.touch();
    });
    return api;
}

}  // namespace

void VirtualList(const VirtualListProps& props, Modifier m) {
    // 槽位顺序固定：偏移、视口高、测量版本号
    auto offset = UseState<float>(0.f);
    auto viewportHeight = UseState<float>(0.f);
    auto measureRev = UseState<uint64_t>(0u);
    (void)measureRev.get();

    const bool controlled = props.offset >= 0.f;
    const Locale& loc = locale();

    std::shared_ptr<VirtualListCtx> live = UseMemo<std::shared_ptr<VirtualListCtx>>(0, [] {
        return std::make_shared<VirtualListCtx>();
    });
    VirtualListCtx& ctx = *live;
    ctx.count = props.itemCount;
    ctx.itemSize = props.itemSize > 0.f ? props.itemSize : Tok::number(Tk::kTableRowHeight);
    ctx.gap = std::max(0.f, props.gap);
    ctx.viewport = std::max(0.f, viewportHeight.get());
    ctx.controlled = controlled;
    ctx.variableHeight = props.variableHeight;
    ctx.stickToBottom = props.stickToBottom;
    ctx.smoothStick = props.smoothStick;
    ctx.stickSmoothingMs = std::max(16.f, props.stickSmoothingMs);
    ctx.stickThreshold = std::max(2.f, props.stickThreshold);
    ctx.onScroll = props.onScroll;
    ctx.estimatedHeight = props.estimatedHeight;
    ctx.onMeasured = props.onMeasured;
    ctx.onStickChange = props.onStickChange;
    ctx.offsetState = offset;
    ctx.viewportHeight = viewportHeight;
    ctx.measureRev = measureRev;

    if (ctx.count == 0) {
        ctx.initialStickSnapped = false;
        ctx.stickChaseActive = false;
        ctx.snapStickPasses = 0;
        ctx.wheelActive = false;
        ctx.wheelStepped = false;
    }
    if (props.stickToBottom && !ctx.stickInitialized) {
        ctx.stickInitialized = true;
        ctx.sticking = true;
    } else if (!props.stickToBottom) {
        ctx.sticking = false;
    }

    const uint32_t ownSlots[3] = { offset.slotIndex(), viewportHeight.slotIndex(), measureRev.slotIndex() };
    const bool internalOnly = el::detail::isRecomposeOnlyFromSlots(ownSlots, 3);
    const bool versionMatched = (props.dataVersion != 0 && props.dataVersion == ctx.lastDataVersion);
    // 纯内部滚动/测量重组或显式 dataVersion 未变时，信任底层数据键序列未变，跳过 O(N) 扫描
    const bool trustDataUnchanged = (props.dataVersion != 0) ? versionMatched : internalOnly;

    if (ctx.variableHeight) {
        // 顶部前插/移除行同帧阅读锚定：在 resize 迁移实测高度前记录当前首可见业务键及亚像素偏移，
        // 若该键在 resize 后发生下标位移（含保留顶部横幅行 0、在行 1 处插入历史消息），当帧直接平移偏移零闪烁
        uint64_t anchorKey = 0u;
        size_t anchorOldIdx = 0u;
        float anchorSubOffset = 0.f;
        uint64_t nextKey = 0u;
        size_t nextOldIdx = 0u;
        float nextSubOffset = 0.f;
        float anchorPreScroll = 0.f;
        const bool trackAnchor =
            props.itemKey && !trustDataUnchanged && ctx.heights.count() > 0 && ctx.count > 0 &&
            !(ctx.stickToBottom && ctx.sticking) && !ctx.smoothActive && !ctx.anchorTargetIndex;
        if (trackAnchor) {
            anchorPreScroll = controlled ? props.offset : offset.peek();
            anchorOldIdx = ctx.heights.findIndexAt(anchorPreScroll);
            anchorKey = ctx.heights.keyOf(anchorOldIdx);
            if (anchorKey != 0u) {
                anchorSubOffset = anchorPreScroll - ctx.heights.offsetOf(anchorOldIdx);
            }
            if (anchorOldIdx == 0u && ctx.heights.count() > 1u) {
                nextOldIdx = 1u;
                nextKey = ctx.heights.keyOf(1u);
                if (nextKey != 0u) {
                    nextSubOffset = anchorPreScroll - ctx.heights.offsetOf(1u);
                }
            }
        }

        ctx.heights.resize(ctx.count, ctx.itemSize, ctx.gap, ctx.estimatedHeight, props.itemKey,
                           trustDataUnchanged);

        if (trackAnchor) {
            std::optional<size_t> resolvedIdx;
            float resolvedSub = 0.f;
            if (anchorKey != 0u && ctx.heights.keyOf(anchorOldIdx) != anchorKey) {
                if (auto moved = ctx.heights.findIndexByKey(anchorKey); moved && *moved != anchorOldIdx) {
                    resolvedIdx = *moved;
                    resolvedSub = anchorSubOffset;
                }
            }
            // 若行 0 顶部横幅留驻原位或消失，但紧邻其后的首条内容行（原下标 1）发生了位移，以内容行作为精确锚点
            if (!resolvedIdx && nextKey != 0u && ctx.heights.keyOf(nextOldIdx) != nextKey) {
                if (auto moved = ctx.heights.findIndexByKey(nextKey); moved && *moved != nextOldIdx) {
                    resolvedIdx = *moved;
                    resolvedSub = nextSubOffset;
                }
            }
            if (resolvedIdx) {
                const float anchoredScroll =
                    std::clamp(ctx.heights.offsetOf(*resolvedIdx) + resolvedSub, 0.f, ctx.maxScroll());
                if (ctx.wheelActive) {
                    // 惯性滚轮滑行中顶部前插历史消息时同步平移滚轮目标，防止把视口拉回顶部
                    ctx.wheelTarget =
                        std::clamp(ctx.wheelTarget + (anchoredScroll - anchorPreScroll), 0.f, ctx.maxScroll());
                }
                if (controlled) ctx.scheduleControlledScroll(anchoredScroll);
                else offset.mutate() = anchoredScroll;
            }
        }
    }
    if (ctx.observeOffset(controlled ? std::optional{ props.offset } : std::nullopt) && controlled &&
        props.stickToBottom) {
        ctx.setStickingInternal(ctx.maxScroll() - props.offset <= ctx.stickThreshold);
    }
    // 宽度变化时不再清空全表实测行高（resetAll 会导致估算跳变与视口上窜），
    // 改为保留旧实测值作热初值，由可见行在同帧布局收敛中按新宽度原地平滑更新。
    if (ctx.anchorTargetIndex && *ctx.anchorTargetIndex >= ctx.count) ctx.anchorTargetIndex.reset();
    if (ctx.smoothTargetIndex && *ctx.smoothTargetIndex >= ctx.count) ctx.smoothTargetIndex.reset();

    const auto& api = UseMemo<VirtualListProps::Api>(0, [&] { return makeApi(live); });
    UseEffectCleanup(0, [api, weak = std::weak_ptr<VirtualListCtx>(live), onReady = props.onReady] {
        if (onReady) onReady(api);
        return [weak] {
            if (auto ctx = weak.lock()) {
                ctx->mounted = false;
                ctx->cancelProgrammaticNav();
            }
        };
    });

    const float content = ctx.content();
    const float maxS = ctx.maxScroll();
    float rawScroll = controlled ? props.offset : offset.get();
    if (ctx.smoothActive) {
        float dest = ctx.smoothTargetOffset;
        if (ctx.smoothToEnd) {
            dest = maxS;
        } else if (ctx.smoothTargetIndex && *ctx.smoothTargetIndex < ctx.count) {
            dest = std::max(0.f, ctx.offsetOf(*ctx.smoothTargetIndex) - ctx.smoothTargetInset);
        }
        dest = std::clamp(dest, 0.f, maxS);
        const double elapsed = std::max(0.0, animationNowMs() - ctx.smoothStartMs);
        const float t = ctx.smoothDurationMs > 0
                            ? std::clamp(static_cast<float>(elapsed / static_cast<double>(ctx.smoothDurationMs)), 0.f, 1.f)
                            : 1.f;
        const float eased = ease(Easing::EaseOutCubic, t);
        rawScroll = ctx.smoothStartOffset + (dest - ctx.smoothStartOffset) * eased;
        if (t >= 1.f) {
            rawScroll = dest;
            const auto targetIndex = ctx.smoothTargetIndex;
            const float targetInset = ctx.smoothTargetInset;
            ctx.smoothActive = false;
            ctx.smoothToEnd = false;
            ctx.smoothTargetIndex.reset();
            ctx.smoothTargetInset = 0.f;
            ctx.finishScroll(dest, targetIndex, targetInset);
        } else {
            detail::postAfterLayout(mountedAction(ctx.weak_from_this(), [](VirtualListCtx& live) {
                if (live.smoothActive) live.measureRev.touch();
            }));
        }
        if (controlled) ctx.scheduleControlledScroll(rawScroll);
        else offset.mutate() = rawScroll;
    } else if (ctx.wheelActive && !controlled) {
        // 离散鼠标滚轮平滑追随：首帧即走一拍零启动延迟，后续按真实 dt 指数平滑逼近目标（60/120/144Hz 一致手感）
        const float dest = (ctx.stickToBottom && ctx.sticking) ? maxS : std::clamp(ctx.wheelTarget, 0.f, maxS);
        ctx.wheelTarget = dest;
        const float diff = dest - rawScroll;
        if (std::fabs(diff) <= 0.4f) {
            rawScroll = dest;
            ctx.wheelActive = false;
            ctx.wheelStepped = false;
        } else {
            const double nowMs = animationNowMs();
            const double rawDt = nowMs - ctx.wheelLastStepMs;
            if (!ctx.wheelStepped || rawDt >= 0.5) {
                const double dtMs = ctx.wheelStepped ? std::clamp(rawDt, 1.0, 50.0) : 16.0;
                ctx.wheelStepped = true;
                ctx.wheelLastStepMs = nowMs;
                constexpr float kWheelSmoothTauMs = 42.f;
                const float factor = 1.f - std::exp(-static_cast<float>(dtMs) / kWheelSmoothTauMs);
                rawScroll += diff * factor;
            }
            if (std::fabs(dest - rawScroll) <= 0.4f) {
                rawScroll = dest;
                ctx.wheelActive = false;
                ctx.wheelStepped = false;
            } else if (!ctx.wheelFrameQueued) {
                ctx.wheelFrameQueued = true;
                detail::postAfterLayout(mountedAction(ctx.weak_from_this(), [](VirtualListCtx& live) {
                    live.wheelFrameQueued = false;
                    if (live.wheelActive) live.measureRev.touch();
                }));
            }
        }
        offset.mutate() = rawScroll;
    } else if (ctx.anchorTargetIndex && *ctx.anchorTargetIndex < ctx.count) {
        rawScroll = std::clamp(ctx.offsetOf(*ctx.anchorTargetIndex) - ctx.anchorTopInset, 0.f, maxS);
        if (controlled && std::fabs(rawScroll - props.offset) > 0.5f) {
            ctx.scheduleControlledScroll(rawScroll);
        }
    } else if (ctx.stickToBottom && ctx.sticking) {
        // 贴底锚定：首屏或视口缩放收敛期瞬间落位；常规流式增长按 smoothStick 选择指数阻尼追随
        const bool snapForResize = ctx.snapStickPasses > 0;
        if (snapForResize) --ctx.snapStickPasses;
        const bool useDamped =
            ctx.smoothStick && !isReducedMotion() && !controlled && ctx.initialStickSnapped && !snapForResize;
        if (!useDamped) {
            ctx.stickChaseActive = false;
            if (!controlled) {
                rawScroll = maxS;
            } else {
                if (std::fabs(maxS - rawScroll) > 0.5f && std::fabs(maxS - ctx.lastNotifiedStickMax) > 0.5f) {
                    ctx.lastNotifiedStickMax = maxS;
                    ctx.scheduleControlledScroll(maxS);
                }
                rawScroll = maxS;
            }
            if (ctx.viewport > 1.f && (maxS > 0.f || ctx.count > 0)) {
                ctx.initialStickSnapped = true;
            }
        } else if (maxS <= rawScroll + 0.5f) {
            rawScroll = maxS;
            ctx.stickChaseActive = false;
        } else {
            const double nowMs = animationNowMs();
            const double rawDt = nowMs - ctx.stickLastStepMs;
            if (!ctx.stickChaseActive || rawDt >= 0.5) {
                const double dtMs = ctx.stickChaseActive ? std::clamp(rawDt, 1.0, 50.0) : 16.0;
                ctx.stickLastStepMs = nowMs;
                // 单次高度激增超过 0.65 屏时封顶最大滞后，避免大块展开拖尾过慢
                const float maxLag = std::max(ctx.viewport * 0.65f, 360.f);
                if (maxS - rawScroll > maxLag) rawScroll = maxS - maxLag;
                const float factor = 1.f - std::exp(-static_cast<float>(dtMs) / ctx.stickSmoothingMs);
                rawScroll += (maxS - rawScroll) * factor;
            }
            if (maxS - rawScroll <= 0.5f) {
                rawScroll = maxS;
                ctx.stickChaseActive = false;
            } else {
                ctx.stickChaseActive = true;
                if (!ctx.stickFrameQueued) {
                    ctx.stickFrameQueued = true;
                    detail::postAfterLayout(mountedAction(ctx.weak_from_this(), [](VirtualListCtx& live) {
                        live.stickFrameQueued = false;
                        if (live.stickChaseActive && live.sticking) {
                            live.measureRev.touch();
                        }
                    }));
                }
            }
        }
    } else {
        ctx.stickChaseActive = false;
    }
    const float scroll = std::clamp(rawScroll, 0.f, maxS);
    ctx.lastRenderedScroll = scroll;
    if (!controlled && offset.peek() != scroll) offset.mutate() = scroll;

    const size_t overscan = props.overscan > 0 ? static_cast<size_t>(props.overscan) : 0u;
    const RowRange range = ctx.variableHeight
                               ? visibleRangeVariable(ctx.heights, scroll, ctx.viewport, overscan)
                               : visibleRangeFixed(ctx.count, ctx.stride(), scroll, ctx.viewport, overscan);

    if (props.onVisibleRange && (!ctx.reported || range.first != ctx.first || range.last != ctx.last)) {
        ctx.reported = true;
        ctx.first = range.first;
        ctx.last = range.last;
        props.onVisibleRange(range.first, range.last);
    }

    if (!ctx.viewportVisual) {
        ctx.viewportVisual = std::make_shared<ViewportVisual>();
        ctx.viewportVisual->ctx = live;
    }
    const auto& viewport = ctx.viewportVisual;

    Semantics listSem;
    listSem.role = Role::List;
    listSem.setSize = static_cast<int32_t>(ctx.count);

    // 有序粘性头索引表维护：
    // - 纯内部滚动/测量重组或显式 dataVersion 未变且 count 未缩容：O(1) 复用（尾部追加仅增量扫新增段）；
    // - 外部触发重组且未传 dataVersion（或 dataVersion 递增 / 显式 invalidateSticky）：全量重扫，
    //   保证视口之前任意位置原地新增/移除的吸顶行立即生效，绝不滞后
    if (!props.isSticky || ctx.count == 0) {
        ctx.stickyIndices.clear();
        ctx.stickyScannedCount = 0;
        ctx.stickyDirty = false;
    } else {
        const bool needFullRescan = ctx.stickyDirty || !trustDataUnchanged || ctx.count < ctx.stickyScannedCount;
        if (needFullRescan) {
            ctx.stickyIndices.clear();
            for (size_t i = 0; i < ctx.count; ++i) {
                if (props.isSticky(i)) ctx.stickyIndices.push_back(i);
            }
            ctx.stickyScannedCount = ctx.count;
            ctx.stickyDirty = false;
        } else if (ctx.count > ctx.stickyScannedCount) {
            for (size_t i = ctx.stickyScannedCount; i < ctx.count; ++i) {
                if (props.isSticky(i)) ctx.stickyIndices.push_back(i);
            }
            ctx.stickyScannedCount = ctx.count;
        }
    }
    ctx.lastDataVersion = props.dataVersion;

    bool hasPinnedHeader = false;
    size_t pinnedIndex = 0;
    float pinnedPushY = 0.f;
    if (props.isSticky && !ctx.stickyIndices.empty() && ctx.viewport > 0.f && scroll > 0.f) {
        const size_t topIdx = ctx.variableHeight
                                  ? ctx.heights.findIndexAt(scroll)
                                  : std::min(ctx.count - 1, static_cast<size_t>(std::max(0.f, scroll) / ctx.stride()));
        auto nextIt = std::upper_bound(ctx.stickyIndices.begin(), ctx.stickyIndices.end(), topIdx);
        if (nextIt != ctx.stickyIndices.begin()) {
            const size_t validIdx = *(nextIt - 1);
            const float pinnedTop = ctx.offsetOf(validIdx);
            if (pinnedTop < scroll - 0.5f) {
                hasPinnedHeader = true;
                pinnedIndex = validIdx;
                const float pinnedH = ctx.heightOf(validIdx);
                if (nextIt != ctx.stickyIndices.end()) {
                    const float dist = ctx.offsetOf(*nextIt) - scroll;
                    if (dist < pinnedH) pinnedPushY = dist - pinnedH;
                }
            }
        }
    }

    EmitSpec root;
    root.kind = ComponentKind::VirtualList;
    root.layout = LayoutKind::Stack;
    root.semantics = &listSem;
    Emit(root, std::move(m), [&] {
        if (ctx.count == 0) {
            emitEmpty(props.empty, loc, viewport);
            return;
        }

        EmitSpec scrollSpec;
        scrollSpec.kind = ComponentKind::VirtualList;
        scrollSpec.layout = LayoutKind::Scroll;
        scrollSpec.visual = viewport;
        scrollSpec.onLayout = layoutViewport;
        scrollSpec.scroll.axis = Orientation::Vertical;
        scrollSpec.scroll.offset = scroll;  // 恒给非负值：引擎只回调，偏移统一由组件持有
        scrollSpec.scroll.contentExtent = content;
        scrollSpec.scroll.showBar = props.showBar;
        scrollSpec.scroll.gutter = props.scrollbarGutter;
        scrollSpec.scroll.onScroll = [live](float value) {
            live->cancelProgrammaticNav();
            live->lastNotifiedStickMax = -1.f;
            if (live->stickToBottom) {
                const float maxNow = live->maxScroll();
                const float prev = live->lastRenderedScroll;
                if (value < prev - 0.01f && value < maxNow - 0.01f) {
                    live->setStickingInternal(false);
                } else if ((value > prev + 0.01f || value >= maxNow - 0.5f) &&
                           maxNow - value <= live->stickThreshold) {
                    live->setStickingInternal(true);
                }
            }
            live->writeScroll(value);
        };
        scrollSpec.scroll.onWheel = [live](float deltaDip, bool discrete) -> bool {
            if (std::fabs(deltaDip) < 0.01f) return false;
            const float maxNow = live->maxScroll();
            if (maxNow <= 0.f) return false;
            const float cur = live->controlled ? live->lastRenderedScroll : live->offsetState.peek();
            const bool canSmooth = discrete && !isReducedMotion() && !live->controlled;
            if (!canSmooth) {
                // 高精度触控板微增量、受控模式或减弱动效：1:1 直通跟手
                live->cancelProgrammaticNav();
                const float next = std::clamp(cur + deltaDip, 0.f, maxNow);
                if (std::fabs(next - cur) < 0.01f) return false;
                live->lastNotifiedStickMax = -1.f;
                if (live->stickToBottom) {
                    if (deltaDip < -0.01f && next < maxNow - 0.01f) {
                        live->setStickingInternal(false);
                    } else if (deltaDip > 0.01f && maxNow - next <= live->stickThreshold) {
                        live->setStickingInternal(true);
                    }
                }
                live->writeScroll(next);
                return true;
            }
            // 离散鼠标滚轮：同向连拨叠加目标实现平滑加速，反向立即从当前位点折返避免拖尾
            const bool sameDir = live->wheelActive && ((live->wheelTarget - cur) * deltaDip >= 0.f);
            const float base = sameDir ? live->wheelTarget : cur;
            const float nextTarget = std::clamp(base + deltaDip, 0.f, maxNow);
            if (std::fabs(nextTarget - cur) < 0.01f && !live->wheelActive) return false;

            const bool wasActive = live->wheelActive;
            live->smoothActive = false;
            live->smoothToEnd = false;
            live->smoothTargetIndex.reset();
            live->smoothTargetInset = 0.f;
            live->anchorTargetIndex.reset();
            live->anchorTopInset = 0.f;
            live->pendingScroll.reset();
            live->stickChaseActive = false;
            live->lastNotifiedStickMax = -1.f;
            if (live->stickToBottom) {
                if (deltaDip < -0.01f && nextTarget < maxNow - 0.01f) {
                    live->setStickingInternal(false);
                } else if (deltaDip > 0.01f && maxNow - nextTarget <= live->stickThreshold) {
                    live->setStickingInternal(true);
                }
            }
            live->wheelTarget = nextTarget;
            live->wheelActive = true;
            if (!wasActive) {
                live->wheelStepped = false;
                live->wheelLastStepMs = animationNowMs();
            }
            if (live->onScroll) invokeCopy(live->onScroll, nextTarget);
            live->measureRev.touch();
            return true;
        };

        Emit(scrollSpec, Modifier{}.fillMaxWidth().fillMaxHeight(), [&] {
            Column(Modifier{}.fillMaxWidth(), [&] {
                const float headPad = range.first > 0 ? ctx.offsetOf(range.first) : 0.f;
                if (headPad > 0.f) Box(Modifier{}.fillMaxWidth().fixedHeight(headPad));

                for (size_t i = range.first; i < range.last; ++i) {
                    const uint64_t customK = props.itemKey ? props.itemKey(i) : 0u;
                    const uint64_t rowKey = customK != 0u ? customK : (static_cast<uint64_t>(i) + 1u);
                    Key(rowKey, [&] {
                        WithSemantics(SemanticsOf(Role::ListItem)
                                          .setPosition(static_cast<int32_t>(i) + 1, static_cast<int32_t>(ctx.count)),
                                      [&] {
                                          if (ctx.variableHeight) {
                                              auto mv = std::make_shared<MeasuredRowVisual>();
                                              mv->ctx = live;
                                              mv->index = i;
                                              EmitSpec rowSpec;
                                              rowSpec.kind = ComponentKind::Box;
                                              rowSpec.layout = LayoutKind::Column;
                                              rowSpec.visual = mv;
                                               rowSpec.onLayout = layoutMeasuredRow;
                                              rowSpec.hitTestable = false;
                                              Emit(rowSpec, Modifier{}.fillMaxWidth(), [&] {
                                                  if (props.item) props.item(i);
                                              });
                                          } else {
                                              Row(Modifier{}.fillMaxWidth().fixedHeight(ctx.itemSize), [&] {
                                                  if (props.item) props.item(i);
                                              });
                                          }
                                      });
                    });
                    if (ctx.gap > 0.f && i + 1 < ctx.count) Box(Modifier{}.fillMaxWidth().fixedHeight(ctx.gap));
                }

                float renderedEnd = content;
                if (range.last < ctx.count) {
                    renderedEnd = ctx.offsetOf(range.last);
                }
                const float tail = content - renderedEnd;
                if (range.last < ctx.count && tail > 0.f) Box(Modifier{}.fillMaxWidth().fixedHeight(tail));
            });
        });

        // 粘性分组头覆盖层：始终贴在列表顶部，与正文卡片左右严格对齐，不拦截滚轮与滚动条
        if (hasPinnedHeader && props.item) {
            EmitSpec pinWrap{};
            pinWrap.kind = ComponentKind::Box;
            pinWrap.layout = LayoutKind::Column;
            pinWrap.hitTestable = false;
            Modifier pinWrapMod = Modifier{}.fillMaxWidth().clipContent(true);
            const bool hasRightGutter = props.showBar &&
                                        (props.scrollbarGutter == ScrollbarGutter::Stable ||
                                         (props.scrollbarGutter == ScrollbarGutter::Auto && ctx.viewport > 0.f &&
                                          content > ctx.viewport + 0.5f));
            if (hasRightGutter) pinWrapMod.padding(0.f, 0.f, detail::scrollBarGutterSize(), 0.f);
            Emit(pinWrap, std::move(pinWrapMod), [&] {
                Modifier pinMod = Modifier{}.fillMaxWidth().background(Tok::color(Tk::kColorBgPage));
                if (!ctx.variableHeight) pinMod.fixedHeight(ctx.itemSize);
                if (pinnedPushY != 0.f) pinMod.translate(0.f, pinnedPushY);
                Key(0x571C4B0000000000ull ^ static_cast<uint64_t>(pinnedIndex + 1u), [&] {
                    Column(std::move(pinMod), [&] { props.item(pinnedIndex); });
                });
            });
        }
    });
}

}  // namespace el::ui
