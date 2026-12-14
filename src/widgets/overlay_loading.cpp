// 加载遮罩：区域覆盖与全屏覆盖（17 §16）；支持自定义 spinner 图标与颜色、收起回调、惰性子树锁定与无障碍播报。
#include "el/widgets/overlay.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace el::ui {
namespace {

// 呼吸式有机转圈：变长弧线 + 柔和底环，避免呆板匀速 270°
constexpr float kSpinDegPerSec = 250.f;
constexpr float kPi = 3.14159265358979323846f;

struct LoadingVisual : VisualBase {
    bool loading = false;
    float opacity = 1.f;
    float radius = 0.f;
    bool spinner = true;
    float spinnerSize = 32.f;
    std::wstring spinnerName;   // 非空时画这个内置图标并整体旋转，替代转圈弧线
    float textHeight = 0.f;
    std::wstring text;
    FontSpec font;
    Color mask;
    Color accent;
    Color textColor;
};

// 绘制期续帧：贴合原生 VSync，离屏被视口裁剪后自动停止
void scheduleLoadingTick() { requestPaintFrame(); }

void drawLoading(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const LoadingVisual*>(raw);
    if (!v.loading || v.opacity <= 0.004f) return;
    const float op = std::clamp(v.opacity, 0.f, 1.f);
    const Color maskCol = v.mask.withAlpha((static_cast<float>(v.mask.a()) / 255.f) * op);
    if (v.radius > 0.f) c.fillRoundRect(v.bounds, v.radius, maskCol);
    else c.fillRect(v.bounds, maskCol);
    if (!v.spinner) return;

    // "转圈 + 8px 间距 + 文字"整体在遮罩里竖直居中
    const float gap = v.text.empty() ? 0.f : 8.f;
    const float top = v.bounds.y + (v.bounds.h - (v.spinnerSize + gap + v.textHeight)) * 0.5f;
    const Point centre{ v.bounds.x + v.bounds.w * 0.5f, top + v.spinnerSize * 0.5f };
    const float stroke = std::max(2.f, v.spinnerSize * 0.085f);
    const float radius = std::max(0.f, v.spinnerSize * 0.5f - stroke * 0.5f);
    const double sec = animationNowMs() / 1000.0;
    const float deg = static_cast<float>(std::fmod(sec * kSpinDegPerSec, 360.0));
    const Color accent = v.accent.withAlpha((static_cast<float>(v.accent.a()) / 255.f) * op);

    if (!v.spinnerName.empty()) {
        // 自定义图标：绕自身中心旋转，省掉弧线描边
        const Rect box{ centre.x - v.spinnerSize * 0.5f, centre.y - v.spinnerSize * 0.5f, v.spinnerSize,
                        v.spinnerSize };
        const float rad = deg * kPi / 180.f;
        const float cs = std::cos(rad);
        const float sn = std::sin(rad);
        const float dx = centre.x * (1.f - cs) + sn * centre.y;
        const float dy = centre.y * (1.f - cs) - sn * centre.x;
        c.pushTransform(Mat3x2{ cs, sn, -sn, cs, dx, dy });
        c.drawSvg(SvgRef{ v.spinnerName.c_str() }, box, accent);
        c.popTransform();
    } else {
        Path track;
        addArc(track, centre.x, centre.y, radius, 0.f, 359.5f);
        c.strokePath(track, accent.withAlpha(0.16f * op), stroke);
        // 呼吸式弧长与相位偏摆（Material / Linear 有机加载环）
        const float breath = static_cast<float>(0.5 - 0.5 * std::cos(sec * 3.4));
        const float sweep = 52.f + 216.f * breath;
        const float headShift = static_cast<float>(std::sin(sec * 3.4) * 32.0);
        Path arc;
        addArc(arc, centre.x, centre.y, radius, deg + headShift, sweep);
        c.strokePath(arc, accent, stroke);
    }

    if (!v.text.empty()) {
        const Rect textRect{ v.bounds.x, top + v.spinnerSize + gap, v.bounds.w, v.textHeight };
        paintText(c, v.text, v.font, textRect, v.textColor.withAlpha(op), Align::Center, false, false);
    }
    scheduleLoadingTick();
}

// 遮罩色：显式给出（alpha > 0）时用它，否则取卡片底色的 82%（亮暗主题都能压住底下的内容）
Color loadingMaskColor(Color mask) {
    if (mask.a() > 0) return mask;
    return Tok::color(Tk::kColorBgCard).withAlpha(0.82f);
}

void applyLoadingVisual(LoadingVisual& v, const LoadingProps& props, bool loading) {
    v.loading = loading;
    v.spinner = props.spinner;
    v.spinnerSize = props.spinnerSize > 0.f ? props.spinnerSize : (props.size > 0.f ? props.size : 32.f);
    v.spinnerName = std::wstring(props.spinnerName);
    v.text = std::wstring(props.text);
    v.font = Tok::font(Tk::kFontBase);
    v.font.size = Tok::number(Tk::kFontSizeSm);
    v.font.lineHeight = 0.f;
    v.textHeight = v.text.empty() ? 0.f : measureText(v.text, v.font, kInfinity, false).h;
    v.mask = loadingMaskColor(props.mask);
    v.radius = std::max(0.f, props.radius);
    // 自定义 spinner 颜色覆盖主色；遮罩内的文字仍取次要文字色
    v.accent = props.spinnerColor.a() > 0 ? props.spinnerColor : Tok::color(Tk::kColorPrimary);
    v.textColor = Tok::color(Tk::kColorTextSecondary);
}

// 收起回调：loading 退场彻底完成后通知一次；延时到帧首执行，不在组合期回调
void notifyLoadingClosed(const LoadingProps& props, bool mounted) {
    auto shown = UseState<bool>(false);
    if (mounted) {
        if (!shown.peek()) shown.mutate() = true;
        return;
    }
    if (!shown.peek()) return;
    shown.mutate() = false;
    if (props.onClosed) {
        const std::function<void()> onClosed = props.onClosed;
        postDelayed(0.0, [onClosed] { onClosed(); });
    }
}

// lock：遮罩吞掉按下、抬起、移动、滚轮与键盘事件
EventFn makeLoadingLockHandler() {
    return [](Event& e) -> bool {
        if (e.type == EventType::PointerDown || e.type == EventType::PointerUp || e.type == EventType::Wheel ||
            e.type == EventType::KeyDown || e.type == EventType::KeyUp || e.type == EventType::Char) {
            e.stop();
            return true;
        }
        return false;
    };
}

}  // namespace

void Loading(const LoadingProps& props, Slot content, bool loading) {
    PresenceSpec pspec;
    pspec.enterMs = 170;
    pspec.exitMs = 140;
    const PresenceState ps = UsePresence(loading, pspec);
    notifyLoadingClosed(props, ps.mounted);

    auto visual = std::make_shared<LoadingVisual>();
    applyLoadingVisual(*visual, props, ps.mounted);
    visual->opacity = ps.opacity;

    const bool locked = loading && props.lock;

    Semantics loadSem;
    loadSem.role = Role::Status;
    loadSem.label = props.text.empty() ? locale().loading : std::wstring(props.text);
    loadSem.live = true;

    // 内容始终发射（内部状态不能因遮罩开合丢失），遮罩在子节点之后覆盖上去；
    // lock 时置 inert=true：阻断子节点命中、悬停、滚动条与焦点，且严格服从父滚动容器裁剪，零首帧延迟
    EmitSpec wrap;
    wrap.kind = ComponentKind::Loading;
    wrap.layout = LayoutKind::Stack;
    wrap.visual = visual;
    wrap.drawOver = drawLoading;
    wrap.inert = locked;
    wrap.hitTestable = locked;
    if (ps.mounted) wrap.semantics = &loadSem;
    if (locked) wrap.onEvent = makeLoadingLockHandler();

    Emit(wrap, locked ? Modifier{}.cursorShape(CursorShape::Arrow) : Modifier{}, std::move(content));
}

void Loading(const LoadingProps& props, bool loading) {
    PresenceSpec pspec;
    pspec.enterMs = 170;
    pspec.exitMs = 140;
    const PresenceState ps = UsePresence(loading, pspec);
    notifyLoadingClosed(props, ps.mounted);
    if (!ps.mounted) return;
    const Size win = currentWindow()->size();
    auto visual = std::make_shared<LoadingVisual>();
    applyLoadingVisual(*visual, props, true);
    visual->opacity = ps.opacity;

    Semantics loadSem;
    loadSem.role = Role::Status;
    loadSem.label = props.text.empty() ? locale().loading : std::wstring(props.text);
    loadSem.live = true;

    EmitSpec spec;
    spec.kind = ComponentKind::Loading;
    spec.visual = visual;
    spec.draw = drawLoading;
    spec.hitTestable = props.lock && !ps.exiting;
    spec.semantics = &loadSem;
    if (props.lock && !ps.exiting) spec.onEvent = makeLoadingLockHandler();

    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZOverlay);  // 比 dialog 低一档
    os.placement = Placement::Center;
    os.modal = props.lock && !ps.exiting;
    os.margin = 0.f;
    os.dismissOnOutsideClick = false;
    EmitOverlay(os, spec, Modifier{}.fixedWidth(win.w).fixedHeight(win.h), {});
}

}  // namespace el::ui
