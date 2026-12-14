// Tour 实现：整窗遮罩按高亮区切四块挖洞，气泡以模态覆盖层锚定目标节点。
// 键盘 Esc / ← / → 由气泡节点处理：气泡是模态层，焦点停在主树时也能收到按键。
#include "el/widgets/tour.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

// 一次渲染内的导航上下文：不可变，交给事件闭包按值捕获
struct TourNav {
    int current = 0;
    int count = 0;
    std::function<void(int)> onChange;
    std::function<void()> onClose;
    std::function<void()> onFinish;
};

void tourPrev(const TourNav& nav) {
    if (nav.current > 0 && nav.onChange) nav.onChange(nav.current - 1);
}

// 还有后续步骤就切步；最后一步走完成，没有完成回调时退化为关闭
void tourNext(const TourNav& nav) {
    if (nav.current + 1 < nav.count) {
        if (nav.onChange) nav.onChange(nav.current + 1);
        return;
    }
    if (nav.onFinish) nav.onFinish();
    else if (nav.onClose) nav.onClose();
}

// 遮罩：整窗一块，按高亮区切成上 / 下 / 左 / 右四块，目标区域完全透出并环绕主色聚光框
struct TourMaskVisual : VisualBase {
    Rect hole;   // 高亮区（窗口坐标）；空表示整窗压暗
    Color color;
    Color ringColor;
    float opacity = 1.f;
};

void drawTourMask(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TourMaskVisual*>(raw);
    const Rect b = v.bounds;
    const float op = std::clamp(v.opacity, 0.f, 1.f);
    if (op <= 0.004f) return;
    const Color fill = v.color.withAlpha((static_cast<float>(v.color.a()) / 255.f) * op);
    const Rect hole = v.hole.intersect(b);
    if (hole.empty()) {
        c.fillRect(b, fill);
        return;
    }
    // 四块之间不留缝：宽高由边界差得出，不做独立取整（11 §7）
    if (hole.y > b.y) c.fillRect(Rect{ b.x, b.y, b.w, hole.y - b.y }, fill);
    if (hole.bottom() < b.bottom()) c.fillRect(Rect{ b.x, hole.bottom(), b.w, b.bottom() - hole.bottom() }, fill);
    if (hole.x > b.x) c.fillRect(Rect{ b.x, hole.y, hole.x - b.x, hole.h }, fill);
    if (hole.right() < b.right()) {
        c.fillRect(Rect{ hole.right(), hole.y, b.right() - hole.right(), hole.h }, fill);
    }
    // 聚光灯外框：随 UseSpringRect 丝滑追踪目标节点
    c.strokeRoundRect(hole, Tok::number(Tk::kRadiusMd),
                      v.ringColor.withAlpha((static_cast<float>(v.ringColor.a()) / 255.f) * op), 2.f);
}

EventFn makeTourKeyHandler(const TourNav& nav, bool closeOnEsc) {
    return [nav, closeOnEsc](Event& e) -> bool {
        if (e.type != EventType::KeyDown) return false;
        switch (e.vk) {
            case Key::kLeft:
                if (nav.current <= 0) return false;
                tourPrev(nav);
                break;
            case Key::kRight: tourNext(nav); break;
            case Key::kEscape:
                if (!closeOnEsc) return false;
                if (nav.onClose) nav.onClose();
                break;
            default: return false;
        }
        e.stop();
        return true;
    };
}

}  // namespace

void Tour(const TourProps& props) {
    const bool active = props.open && props.steps && !props.steps->empty();
    PresenceSpec pspec;
    pspec.enterMs = 220;
    pspec.exitMs = 150;
    pspec.useSpringEnter = true;
    pspec.enterSpring = SpringSpec::gentle();
    const PresenceState ps = UsePresence(active, pspec);
    auto hadHoleState = UseState<bool>(false);

    // 高亮区：取目标上一帧的矩形（NodeRef 是元素 id，跨帧可查）后按 holePadding 外扩
    Rect targetHole{};
    bool hasHole = false;
    int count = 0;
    int cur = 0;
    if (active) {
        count = (int)props.steps->size();
        cur = std::clamp(props.current, 0, count - 1);
        const TourStep& step = (*props.steps)[(size_t)cur];
        if (step.target.valid()) {
            Rect target;
            if (nodeRect(step.target, &target) && !target.empty()) {
                const float pad = props.holePadding > 0.f ? props.holePadding : Tok::number(Tk::kSpaceXs);
                targetHole = target.inset(-pad);
                hasHole = true;
            }
        }
    }
    const bool prevHadHole = hadHoleState.peek();
    if (prevHadHole != hasHole) hadHoleState.mutate() = hasHole;
    const Rect animHole =
        UseSpringRect(hasHole ? targetHole : Rect{}, SpringSpec::gentle(),
                      SpringOptions{ .snap = !prevHadHole || !hasHole });

    if (!ps.mounted || !props.steps || props.steps->empty()) return;
    count = (int)props.steps->size();
    cur = std::clamp(props.current, 0, count - 1);
    const TourStep& step = (*props.steps)[(size_t)cur];
    const Size win = currentWindow()->size();
    const Rect hole = hasHole ? animHole : Rect{};

    // ---- 遮罩：只压暗，不参与命中（气泡以模态层接管点击与键盘） ----
    if (props.mask) {
        auto mask = std::make_shared<TourMaskVisual>();
        mask->hole = hole;
        mask->color = Tok::color(Tk::kColorMask);
        mask->ringColor = Tok::color(Tk::kColorPrimary);
        mask->opacity = ps.opacity;
        EmitSpec spec;
        spec.kind = ComponentKind::Tour;
        spec.visual = mask;
        spec.draw = drawTourMask;
        spec.hitTestable = false;
        OverlaySpec os;
        os.z = (int32_t)Tok::number(Tk::kZOverlay);   // 低于气泡，高于主树内容
        os.placement = Placement::Center;
        os.margin = 0.f;
        os.dismissOnOutsideClick = false;
        EmitOverlay(os, spec, Modifier{}.fixedWidth(win.w).fixedHeight(win.h), {});
    }

    const TourNav nav{ cur, count, props.onChange, props.onClose, props.onFinish };
    const std::function<void()> close = props.onClose;

    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = detail::elevatedSurfaceColor();
    surf->border = Tok::color(Tk::kColorBorderBase);
    surf->arrow.visible = hasHole;   // 有目标时画指向气泡的小三角
    surf->arrow.toward = hole.center();

    Semantics sem;
    sem.role = Role::Dialog;
    sem.label = std::wstring(step.title);
    sem.mergeDescendants = false;

    EmitSpec bubble;
    bubble.kind = ComponentKind::Tour;
    bubble.layout = LayoutKind::Column;
    bubble.visual = surf;
    bubble.draw = detail::drawSurface;
    bubble.modal = true;   // 焦点与键盘都收在气泡内（Tab 不逃逸到被引导的界面）
    bubble.onEvent = makeTourKeyHandler(nav, props.closeOnEsc);
    bubble.semantics = &sem;

    const float width = Tok::number(Tk::kPopoverMaxWidth);
    const float pad = Tok::number(Tk::kDialogPadding);
    const float innerW = std::max(0.f, width - pad * 2.f);

    FontSpec titleFont = Tok::font(Tk::kFontBase);
    titleFont.size = Tok::number(Tk::kFontSizeLg);
    titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
    titleFont.lineHeight = 0.f;
    FontSpec hintFont = Tok::font(Tk::kFontBase);
    hintFont.size = Tok::number(Tk::kFontSizeXs);
    hintFont.lineHeight = 0.f;

    const bool last = cur + 1 >= count;
    const std::wstring indicator = std::to_wstring(cur + 1) + L"/" + std::to_wstring(count);

    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZDialog);
    os.placement = step.target.valid() ? step.placement : Placement::Center;
    os.anchor = step.target.p;
    os.margin = Tok::number(Tk::kSpaceSm);
    os.modal = !ps.exiting;
    os.dismissOnOutsideClick = false;

    Modifier bubbleMod;
    bubbleMod.fixedWidth(width).padding(pad).alignItems(Align::Start).gapSize(Tok::number(Tk::kSpaceSm));
    applyPresenceMotion(bubbleMod, ps, os.placement, 8.f, 0.96f);

    EmitOverlay(os, bubble, bubbleMod, [&] {
        // 标题行：标题 + 关闭
        Row(Modifier{}.fixedWidth(innerW).alignItems(Align::Center).gapSize(Tok::number(Tk::kSpaceSm)), [&] {
            Text(TextProps{ step.title, Tk::kFontBase, Tk::kColorTextPrimary, 1, true, false, Align::Start,
                            &titleFont },
                 Modifier{}.growWeight(1.f));
            if (props.showClose && close) detail::closeIcon(close, props.closeIcon);
        });
        if (!step.description.empty()) {
            Text(TextProps{ step.description, Tk::kFontBase, Tk::kColorTextSecondary, 0, false, true, Align::Start,
                            nullptr },
                 Modifier{}.fixedWidth(innerW));
        }
        // 底栏：步骤进度 + 跳过 + 上一步 + 下一步 / 完成
        Row(Modifier{}.fixedWidth(innerW).alignItems(Align::Center).gapSize(Tok::number(Tk::kSpaceSm)), [&] {
            Text(TextProps{ indicator, Tk::kFontBase, Tk::kColorTextPlaceholder, 1, false, false, Align::Start,
                            &hintFont },
                 Modifier{}.growWeight(1.f));
            if (!props.skipText.empty() && close) {
                ButtonProps skip;
                skip.label = props.skipText;
                skip.type = ButtonType::Text;
                skip.size = ControlSize::Sm;
                skip.onClick = close;
                Button(skip);
            }
            if (cur > 0 && props.onChange) {
                ButtonProps back;
                back.label = props.prevText;
                back.size = ControlSize::Sm;
                back.onClick = [nav] { tourPrev(nav); };
                Button(back);
            }
            ButtonProps forward;
            forward.label = last ? props.finishText : props.nextText;
            forward.type = ButtonType::Primary;
            forward.size = ControlSize::Sm;
            forward.onClick = [nav] { tourNext(nav); };
            Button(forward);
        });
    });
}

}  // namespace el::ui
