// 原语：Box / Text / Icon / Row / Column / Stack / Grid / Scroll（08 §1）。
#pragma once

#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

namespace el::ui {

struct TextProps {
    std::wstring_view content;
    TokenId font = Tk::kFontBase;
    TokenId color = Tk::kColorTextRegular;
    int maxLines = 0;          // 0 = 不限
    bool ellipsis = false;
    bool wrap = true;
    Align align = Align::Start;
    const FontSpec* fontSpec = nullptr;  // 非空时覆盖 font token（等宽代码块等）
    bool selectable = false;             // 免修饰键拖选 + Ctrl+C（05 §10）；任意文本也能 Alt+拖选
    bool strikethrough = false;          // 文本删除线（按真实排版行矩形逐行绘制，兼容多行折行）
};

void Text(const TextProps& props, Modifier m = {});
inline void Text(std::wstring_view content, Modifier m = {}) { Text(TextProps{ content }, m); }

// 纯容器：负责背景/边框/圆角与内容插槽；有内容时按 Stack 叠放子节点
inline NodeRef Box(Modifier m = {}, Slot content = {}) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = content ? LayoutKind::Stack : LayoutKind::Leaf;
    spec.hitTestable = content != nullptr;
    return Emit(spec, m, std::move(content));
}

// 带节点级零重组过渡的容器：开启 opacity / transform / FLIP position 自动动画且帧间 compose=0
inline NodeRef AnimatedBox(const TransitionSpec& transition, Modifier m = {}, Slot content = {}) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = content ? LayoutKind::Stack : LayoutKind::Leaf;
    spec.hitTestable = content != nullptr;
    spec.transition = transition;
    return Emit(spec, m, std::move(content));
}

// 带事件的容器：自绘标题栏拖拽区、整块可点卡片等（05 §5）。
// 内容按 Row 从左起排，避免依赖 Stack 的对齐默认值。
inline NodeRef Box(Modifier m, EventFn onEvent, Slot content = {}) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = content ? LayoutKind::Row : LayoutKind::Leaf;
    spec.hitTestable = true;
    spec.onEvent = std::move(onEvent);
    return Emit(spec, m, std::move(content));
}

struct IconProps {
    TokenId icon = Tk::kIconInfo;   // 字符串 token（图标名）
    float size = -1.f;             // <0 表示取 icon.md
    TokenId color = Tk::kColorTextRegular;
    std::wstring_view name{};      // 可选直指定图标名（如 L"settings"），非空时优先于 icon token
    IconStyle style = IconStyle::Outline;
    TokenId secondaryColor = kInvalidToken; // Duotone 可选辅色 token；kInvalidToken 时按主题底色自动推导
    bool animated = false;         // 是否启用独立悬停微动效（在可点击父容器内建议由父容器通过 animProgress 驱动）
    float animProgress = -1.f;     // >=0 时由外部直接驱动动效进度 [0, 1]
    Color customColor{ 0u };       // alpha > 0 时直接覆盖 color token
};
void Icon(const IconProps& props, Modifier m = {});

// 查询内置 Duotone（双色面性）图标集元数据（按名称字典序排列）
std::size_t duotoneIconCount();
const wchar_t* duotoneIconName(std::size_t index);
uint8_t duotoneIconCategory(std::size_t index);
std::size_t duotoneCategoryCount();
const wchar_t* duotoneCategoryName(uint8_t category);

// 图标悬停动效时序状态（由 UseMemo 持有，在绘制期零重组推进 480ms 入场 / 320ms 平滑复位）
struct IconMotionState {
    float progress = 0.f;
    bool returning = false;
    bool wasActive = false;
    double lastMs = 0.0;
};
void advanceIconMotion(IconMotionState& state, bool active, float enterMs = 480.f, float exitMs = 320.f);

// 容器：主轴排布 + gap/align/justify/wrap（02 §3）
// 返回节点引用，便于把整块当作锚点或覆盖层锚点使用。
// 带事件的重载与 Box 一致：整块可点/可拖动（自绘标题栏、整行点击），不必再套一层 Box
NodeRef Row(Modifier m, Slot content);
NodeRef Row(Modifier m, EventFn onEvent, Slot content);
NodeRef Column(Modifier m, Slot content);
NodeRef Column(Modifier m, EventFn onEvent, Slot content);
NodeRef Stack(Modifier m, Slot content);
NodeRef Stack(Modifier m, EventFn onEvent, Slot content);
// 双轴无界非裁剪世界容器（供 ViewportCanvas 承载无限画布内容）
NodeRef WorldBox(Modifier m, Slot content);

struct GridProps {
    const GridTrack* tracks = nullptr;
    uint16_t count = 1;
    float gap = 0.f;
};
void Grid(const GridProps& props, Modifier m, Slot content);

// 自绘节点（EX-1）：measure 决定它在父容器里的尺寸，paint 在自身矩形内作画。
// 裁剪到自身矩形；不参与命中测试——需要点击时外套带事件的 Box（08 §1 的 ClickableBox 形态）。
// measure 契约：返回尺寸，父容器只会按它自己给的 max 裁剪。constraints 的 max 可能是 kInfinity
// （放得下就不限），用 c.availableWidth()/availableHeight() 取"这一轴到底有多少空间"，
// 不要直接拿 c.maxW 当宽度——无界时会得到 kInfinity，一乘一除就变成 0 或 NaN，整块画不出来。
struct PaintBoxProps {
    std::function<Size(const Constraints&)> measure;  // 空表示尺寸完全交给 Modifier
    std::function<void(Canvas&, const Rect&)> paint;  // rect 是节点的绝对矩形（窗口坐标）
};
void PaintBox(const PaintBoxProps& props, Modifier m = {});

struct ScrollProps {
    Orientation axis = Orientation::Vertical;
    float offset = -1.f;                 // >=0 受控（虚拟列表）
    float contentExtent = 0.f;           // 受控时的内容总长
    std::function<void(float)> onScroll;
    bool showBar = true;
    float barOpacity = 1.f;              // 滚动条附加不透明度 [0, 1]
    ScrollbarGutter gutter = ScrollbarGutter::Auto;  // 滚动条留槽策略（默认溢出时占宽不遮挡内容）
    // ---- 双轴滚动扩展 ----
    bool bothAxes = false;               // true 时同时支持纵向与横向滚动（优先于 axis）
    float offsetX = -1.f;                // >=0 受控横向偏移
    float contentExtentX = 0.f;          // 受控横向内容总宽
    std::function<void(float)> onScrollX;
    // 非受控模式下的轻量滚动观察回调：偏移真实变化时触发，由调用方按需决定是否触发重组
    std::function<void(float)> onOffsetObserved;
};
// 返回节点引用：与 Anchor/AnchorNav 配合可做"跳转到锚点"（返回旧值不影响既有调用）
NodeRef Scroll(ScrollProps props, Modifier m, Slot content);
inline NodeRef ScrollBoth(ScrollProps props, Modifier m, Slot content) {
    props.bothAxes = true;
    return Scroll(std::move(props), std::move(m), std::move(content));
}

}  // namespace el::ui