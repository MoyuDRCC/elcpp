// 虚拟列表：支持固定行高与变高测量两种模式、受控/非受控偏移、贴底锚定与粘性分组头（08 §5.5，11 §5）。
// - 固定行高（默认）：O(1) 计算可视窗口，兼容全部既有用法；
// - 变高测量（variableHeight=true）：Fenwick 树 O(log N) 维护动态前缀和，布局完成后回写实测高度并补偿滚动锚点；
// - 贴底锚定（stickToBottom=true）：AI 会话流/日志流新项与流式增长自动追底，用户上滚自动暂停吸底；
// - 粘性分组头（isSticky）：分组列表当前组头自动吸顶，遇下一组头平滑顶推。
#pragma once

#include "el/core/composer.h"

#include <cstddef>
#include <functional>

namespace el::ui {

struct VirtualListProps {
    size_t itemCount = 0;
    // 固定行高模式下的精确行高；变高模式下作为未提供 estimatedHeight 时的默认估算高度；<=0 取 table.row.height
    float itemSize = 32.f;
    float gap = 0.f;       // 行间距（不计入行高，只拉开相邻行）
    int overscan = 2;      // 视口上下各多发射的行数（滚轮一屏的缓冲）
    // 滚动偏移：>=0 受控（调用方持有并在 onScroll 里回写），<0 由组件内部维护（若传 onScroll 则在滚动变更时只读通知）
    float offset = -1.f;
    std::function<void(float)> onScroll;
    // 行内容工厂：只对可视行调用，回调内按普通组件函数发射该行；
    // 固定行高模式包裹固定高 Row，变高模式包裹自适应高度 Column（铺满视口宽）
    std::function<void(size_t index)> item;
    // 可选稳定行键回调（非 0）：提供后在中部折叠/过滤增删行时跨下标保留组件状态与已实测行高
    std::function<uint64_t(size_t index)> itemKey;
    // 可视区间变化回调（尾下标不含）；区间不变不重复上报
    std::function<void(size_t first, size_t last)> onVisibleRange;
    bool showBar = true;
    ScrollbarGutter scrollbarGutter = ScrollbarGutter::Auto;  // 滚动条留槽策略（默认溢出时占宽不遮挡内容）
    Slot empty;            // 0 行时的空态；未提供时显示 Locale::noData 居中提示

    // ---- 变高测量 / 贴底锚定 / 粘性分组头扩展（全部默认关闭，零破坏兼容既有调用） ----
    bool variableHeight = false;
    // 变高模式下的初始估算高度回调（空则使用 itemSize）；实测后自动覆盖
    std::function<float(size_t index)> estimatedHeight;
    // 某行实测高度变化时的可选通知
    std::function<void(size_t index, float measuredHeight)> onMeasured;
    // 贴底锚定：开启后数据追加或末项增高时自动贴底，用户主动上滚超过阈值则暂停吸底
    bool stickToBottom = false;
    float stickThreshold = 24.f;
    // 平滑阻尼追底：开启后流式内容增高时以指数阻尼柔和追随底端（遇手动滚动立即中断，首屏直达不拖慢）
    bool smoothStick = false;
    float stickSmoothingMs = 68.f;
    std::function<void(bool sticking)> onStickChange;
    // 粘性分组头判定：返回 true 的行在滚过视口顶边后自动吸顶显示，遇下一个粘性行平滑顶推
    std::function<bool(size_t index)> isSticky;
    // 可选数据修订号：非 0 时仅在修订号或 itemCount 变化时重建 itemKey / isSticky 索引（O(1) 滚动）
    uint64_t dataVersion = 0;

    // 命令式句柄：onReady 首次挂载交付一次，组件卸载后失效。
    // 落点都按内容范围钳制，受控时经 onScroll 回写、非受控时直接写内部偏移
    struct Api {
        std::function<void(size_t index)> scrollToIndex;                  // 行顶对齐（立即定位并锁定未实测行锚点）
        std::function<void(size_t index, int durationMs)> scrollToIndexSmooth; // 平滑滚动至目标行顶对齐
        std::function<void(size_t index, float topInset, int durationMs)> scrollToIndexWithInset; // 带顶部留白定位至目标行
        std::function<void(float)> scrollTo;                              // 绝对偏移
        std::function<void(float, int durationMs)> scrollToSmooth;        // 平滑滚动至绝对偏移
        std::function<void(float delta)> scrollBy;                        // 相对滚动增量（用于外部滚轮转发）
        std::function<float()> currentOffset;                             // 查询当前已渲染滚动偏移
        std::function<float()> maxScroll;                                 // 查询当前最大可滚偏移
        std::function<void()> scrollToEnd;                                // 滚至内容底端（开启 stickToBottom 时恢复吸底）
        std::function<void(int durationMs)> scrollToEndSmooth;            // 平滑滚至内容底端并恢复吸底
        std::function<void(bool)> setSticking;                            // 显式开启/暂停贴底锚定
        std::function<bool()> isSticking;                                 // 查询当前是否处于贴底态
        std::function<void(size_t index)> invalidateHeight;               // 重置单行测量高度为估算值（内容突变时用）
        std::function<void()> invalidateAllHeights;                       // 重置全部行测量高度（如宽度/字号突变时用）
        std::function<void()> invalidateSticky;                           // 重建粘性分组头索引（原地修改分组结构时用）
    };
    std::function<void(const Api&)> onReady;
};

void VirtualList(const VirtualListProps& props, Modifier m = {});

}  // namespace el::ui
