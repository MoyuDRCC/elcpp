// Skeleton / SkeletonItem 实现：占位块的尺寸、圆角与渐变动画。
#include "el/widgets/skeleton.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

// 主题表还没有骨架屏条目，几何细节集中在这里
constexpr float kTextBar = 16.f;      // 文本占位条高度
constexpr float kRectHeight = 80.f;   // 矩形占位块默认高度
constexpr float kCircleSize = 40.f;   // 圆形占位块边长
constexpr float kAvatarSize = 48.f;   // 头像占位块边长
constexpr float kShimmerCycle = 1.2f;  // 高亮扫过一轮的秒数
constexpr float kShimmerBand = 0.45f; // 高亮带宽（占块宽比例）

// 变体默认尺寸：宽为 0 表示撑满可用宽度
float variantWidth(SkeletonVariant variant) {
    switch (variant) {
        case SkeletonVariant::Circle: return kCircleSize;
        case SkeletonVariant::Avatar: return kAvatarSize;
        default: return 0.f;
    }
}

float variantHeight(SkeletonVariant variant) {
    switch (variant) {
        case SkeletonVariant::Text: return kTextBar;
        case SkeletonVariant::Circle: return kCircleSize;
        case SkeletonVariant::Avatar: return kAvatarSize;
        default: return kRectHeight;
    }
}

float variantRadius(SkeletonVariant variant, const Size& size) {
    switch (variant) {
        case SkeletonVariant::Circle: return size.w * 0.5f;
        case SkeletonVariant::Avatar: return Tok::number(Tk::kRadiusLg);
        default: return Tok::number(Tk::kRadiusSm);
    }
}

struct SkeletonItemVisual : VisualBase {
    float width = 0.f;    // 0 表示撑满可用宽度
    float height = kTextBar;
    float radius = 0.f;
    bool animated = false;
    Color base;
    Color highlight;
};

Size measureSkeletonItem(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const SkeletonItemVisual*>(raw);
    const float w = v.width > 0.f ? v.width : (isFinite(c.maxW) ? c.maxW : 200.f);
    return { w, v.height };
}

void drawSkeletonItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SkeletonItemVisual*>(raw);
    c.fillRoundRect(v.bounds, v.radius, v.base);
    if (!v.animated) return;

    // 丝滑缓动扫光：使用动画库 sampleLoop + Smooth 曲线，自然呼吸感替代呆板匀速扫描
    const Rect& box = v.bounds;
    c.pushRoundRectClip(box, v.radius);
    const float phase = sampleLoop(animationNowMs(), kShimmerCycle * 1000.0, RepeatMode::Loop, Easing::Smooth);
    const float band = std::max(28.f, box.w * kShimmerBand);
    const float x = box.x - band + (box.w + band) * phase;
    const Rect shimmer{ x, box.y, band, box.h };
    LinearGradient grad;
    grad.start = { shimmer.x, shimmer.y };
    grad.end = { shimmer.right(), shimmer.y };
    grad.stops[0] = { 0.f, v.highlight.withAlpha(0.f) };
    grad.stops[1] = { 0.5f, v.highlight.withAlpha(0.45f) };
    grad.stops[2] = { 1.f, v.highlight.withAlpha(0.f) };
    grad.count = 3;
    c.fillRectGradient(shimmer, grad);
    c.popClip();
    requestPaintFrame();
}

}  // namespace

void SkeletonItem(const SkeletonItemProps& props, Modifier m) {
    const float height = props.height > 0.f ? props.height : variantHeight(props.variant);
    const float width = props.width > 0.f ? props.width : variantWidth(props.variant);

    auto v = std::make_shared<SkeletonItemVisual>();
    v->width = width;
    v->height = height;
    v->radius = variantRadius(props.variant, Size{ width > 0.f ? width : height, height });
    v->animated = props.animated;
    v->base = Tok::color(Tk::kColorBgHover);
    const bool dark = Theme::current().dark();
    v->highlight = v->base.mix(Color(0xFFFFFFFFu), dark ? 0.10f : 0.55f);

    EmitSpec spec;
    spec.kind = ComponentKind::Skeleton;
    spec.visual = v;
    spec.measure = measureSkeletonItem;
    spec.draw = drawSkeletonItem;
    spec.hitTestable = false;
    Emit(spec, std::move(m));
}

void Skeleton(const SkeletonProps& props, Modifier m, Slot content) {
    if (!props.loading) {
        if (content) content();
        return;
    }

    const int count = std::max(1, props.count);
    const int rows = std::max(1, props.rows);

    Semantics sem;
    sem.role = Role::Group;
    sem.label = locale().loading;

    Modifier root = std::move(m);
    if (!(root.set & kModGap)) root.gapSize(Tok::number(Tk::kSpaceSm));
    root.alignItems(Align::Stretch);

    EmitSpec spec;
    spec.kind = ComponentKind::Skeleton;
    spec.layout = LayoutKind::Column;
    spec.semantics = &sem;
    spec.hitTestable = false;

    Emit(spec, std::move(root), [&] {
        SkeletonItemProps ip;
        ip.variant = props.variant;
        ip.animated = props.animated;
        for (int c = 0; c < count; ++c) {
            Key(static_cast<uint64_t>(c) + 1, [&] {
                if (props.variant != SkeletonVariant::Text) {
                    SkeletonItem(ip);
                    return;
                }
                for (int r = 0; r < rows; ++r) {
                    const bool last = r + 1 == rows && rows > 1;
                    if (!last) {
                        SkeletonItem(ip);
                        continue;
                    }
                    // 末行短一截：Row 里 3 : 2 的权重就是 60% 宽
                    Row(Modifier{}, [&] {
                        SkeletonItem(ip, Modifier{}.growWeight(3.f));
                        Box(Modifier{}.growWeight(2.f));
                    });
                }
            });
        }
    });
}

}  // namespace el::ui
