// 动画库与声明式动画钩子：三次贝塞尔求解、桌面缓动曲线、解析物理弹簧、关键帧与 UseTween/UseSpring/UsePresence。
#include "el/core/animation.h"

#include "composer_impl.h"
#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/plat/platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>

namespace el {

namespace {

const auto kStart = std::chrono::steady_clock::now();
constexpr float kPi = 3.14159265358979323846f;
std::atomic<detail::TestClockFn> gTestClock{ nullptr };

float evalCubicBezier(float t, float x1, float y1, float x2, float y2) {
    if (!std::isfinite(t)) return 0.f;
    if (t <= 0.f) return 0.f;
    if (t >= 1.f) return 1.f;
    if (std::fabs(x1 - y1) < 1e-6f && std::fabs(x2 - y2) < 1e-6f) return t;

    // 多项式系数（Horner 形式）：B(u) = ((a*u + b)*u + c)*u
    const float cx = 3.f * x1;
    const float bx = 3.f * (x2 - x1) - cx;
    const float ax = 1.f - cx - bx;

    const float cy = 3.f * y1;
    const float by = 3.f * (y2 - y1) - cy;
    const float ay = 1.f - cy - by;

    auto sampleX = [&](float u) { return ((ax * u + bx) * u + cx) * u; };
    auto sampleY = [&](float u) { return ((ay * u + by) * u + cy) * u; };
    auto derivX = [&](float u) { return (3.f * ax * u + 2.f * bx) * u + cx; };

    float u = t;
    for (int i = 0; i < 5; ++i) {
        const float err = sampleX(u) - t;
        if (std::fabs(err) < 1e-6f) return sampleY(u);
        const float d = derivX(u);
        if (std::fabs(d) < 1e-6f) break;
        u = std::clamp(u - err / d, 0.f, 1.f);
    }
    if (std::fabs(sampleX(u) - t) < 1e-5f) return sampleY(u);

    // 斜率极小时用二分求根保证单调收敛
    float lo = 0.f;
    float hi = 1.f;
    u = t;
    for (int i = 0; i < 16; ++i) {
        const float x = sampleX(u);
        if (std::fabs(x - t) < 1e-6f) break;
        if (x < t) lo = u;
        else hi = u;
        u = (lo + hi) * 0.5f;
    }
    return sampleY(u);
}

}  // namespace

float CubicBezier::eval(float t) const {
    return evalCubicBezier(t, x1, y1, x2, y2);
}

CubicBezier CubicBezier::parse(std::wstring_view csv, CubicBezier fallback) {
    float vals[4]{};
    int idx = 0;
    size_t pos = 0;
    while (pos < csv.size() && idx < 4) {
        size_t comma = csv.find(L',', pos);
        if (comma == std::wstring_view::npos) comma = csv.size();
        std::string part;
        part.reserve(comma - pos);
        for (size_t i = pos; i < comma; ++i) {
            const wchar_t ch = csv[i];
            if (ch == L' ' || ch == L'\t') continue;
            if (ch >= 0 && ch < 128) part.push_back(static_cast<char>(ch));
            else return fallback;
        }
        if (part.empty()) return fallback;
        char* end = nullptr;
        const float v = std::strtof(part.c_str(), &end);
        if (end == part.c_str() || *end != '\0' || !std::isfinite(v)) return fallback;
        vals[idx++] = v;
        pos = comma + 1;
    }
    if (idx != 4) return fallback;
    return CubicBezier{
        std::clamp(vals[0], 0.f, 1.f),
        vals[1],
        std::clamp(vals[2], 0.f, 1.f),
        vals[3],
    };
}

float ease(Easing easing, float t) {
    if (!std::isfinite(t)) return 0.f;
    t = std::clamp(t, 0.f, 1.f);
    switch (easing) {
        case Easing::Linear:
            return t;
        case Easing::EaseOut:
            return evalCubicBezier(t, 0.f, 0.f, 0.2f, 1.f);
        case Easing::EaseInOut:
            return evalCubicBezier(t, 0.4f, 0.f, 0.2f, 1.f);
        case Easing::EaseIn:
            return evalCubicBezier(t, 0.4f, 0.f, 1.f, 1.f);
        case Easing::Spring: {
            if (t <= 0.f) return 0.f;
            if (t >= 1.f) return 1.f;
            const float decay = std::exp(-6.5f * t);
            const float raw = 1.f - decay * std::cos(2.35f * kPi * t);
            const float endFix = std::exp(-6.5f) * std::cos(2.35f * kPi);
            return raw + t * endFix;
        }
        case Easing::EaseOutQuad:
            return 1.f - (1.f - t) * (1.f - t);
        case Easing::EaseInOutQuad:
            return t < 0.5f ? 2.f * t * t : 1.f - std::pow(-2.f * t + 2.f, 2.f) * 0.5f;
        case Easing::EaseOutCubic: {
            const float u = 1.f - t;
            return 1.f - u * u * u;
        }
        case Easing::EaseInCubic:
            return t * t * t;
        case Easing::EaseInOutCubic:
            return t < 0.5f ? 4.f * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f;
        case Easing::EaseOutQuart: {
            const float u = 1.f - t;
            return 1.f - u * u * u * u;
        }
        case Easing::EaseInOutQuart:
            return t < 0.5f ? 8.f * t * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 4.f) * 0.5f;
        case Easing::EaseOutExpo:
            return t >= 1.f ? 1.f : 1.f - std::pow(2.f, -10.f * t);
        case Easing::EaseInExpo:
            return t <= 0.f ? 0.f : std::pow(2.f, 10.f * t - 10.f);
        case Easing::EaseInOutExpo:
            if (t <= 0.f) return 0.f;
            if (t >= 1.f) return 1.f;
            return t < 0.5f ? std::pow(2.f, 20.f * t - 10.f) * 0.5f
                            : (2.f - std::pow(2.f, -20.f * t + 10.f)) * 0.5f;
        case Easing::EaseOutCirc:
            return std::sqrt(std::max(0.f, 1.f - (t - 1.f) * (t - 1.f)));
        case Easing::EaseInOutCirc:
            return t < 0.5f ? (1.f - std::sqrt(std::max(0.f, 1.f - 4.f * t * t))) * 0.5f
                            : (std::sqrt(std::max(0.f, 1.f - std::pow(-2.f * t + 2.f, 2.f))) + 1.f) * 0.5f;
        case Easing::EaseOutBack: {
            constexpr float c1 = 1.70158f;
            constexpr float c3 = c1 + 1.f;
            const float u = t - 1.f;
            return 1.f + c3 * u * u * u + c1 * u * u;
        }
        case Easing::EaseInBack: {
            constexpr float c1 = 1.70158f;
            constexpr float c3 = c1 + 1.f;
            return c3 * t * t * t - c1 * t * t;
        }
        case Easing::EaseInOutBack: {
            constexpr float c1 = 1.70158f;
            constexpr float c2 = c1 * 1.525f;
            if (t < 0.5f) {
                const float u = 2.f * t;
                return (u * u * ((c2 + 1.f) * u - c2)) * 0.5f;
            }
            const float u = 2.f * t - 2.f;
            return (u * u * ((c2 + 1.f) * u + c2) + 2.f) * 0.5f;
        }
        case Easing::Standard:
            return evalCubicBezier(t, 0.2f, 0.f, 0.f, 1.f);
        case Easing::EmphasizedDecel:
            return evalCubicBezier(t, 0.05f, 0.7f, 0.1f, 1.f);
        case Easing::EmphasizedAccel:
            return evalCubicBezier(t, 0.3f, 0.f, 0.8f, 0.15f);
        case Easing::Snappy:
            return evalCubicBezier(t, 0.16f, 1.f, 0.3f, 1.f);
        case Easing::Smooth:
            return evalCubicBezier(t, 0.25f, 0.1f, 0.25f, 1.f);
    }
    return t;
}

bool SpringState::step(float target, const SpringSpec& spec, float dtSec) {
    if (!std::isfinite(target)) return false;
    if (!std::isfinite(value) || !std::isfinite(velocity)) {
        snap(target);
        return false;
    }
    const float dt = std::clamp(dtSec, 0.f, 0.064f);
    const float x0 = value - target;
    const float v0 = velocity;
    if (std::fabs(x0) <= spec.restDelta && std::fabs(v0) <= spec.restVelocity) {
        snap(target);
        return false;
    }
    if (dt <= 0.f) return true;

    const float m = std::max(0.01f, spec.mass);
    const float k = std::max(1.f, spec.stiffness);
    const float c = std::max(0.1f, spec.damping);
    const float omega0 = std::sqrt(k / m);
    const float zeta = c / (2.f * std::sqrt(k * m));

    float x = 0.f;
    float v = 0.f;
    if (zeta < 1.f - 1e-4f) {
        // 欠阻尼：平滑回弹
        const float omegaD = omega0 * std::sqrt(1.f - zeta * zeta);
        const float decay = std::exp(-zeta * omega0 * dt);
        const float cosW = std::cos(omegaD * dt);
        const float sinW = std::sin(omegaD * dt);
        const float A = x0;
        const float B = (v0 + zeta * omega0 * x0) / omegaD;
        x = decay * (A * cosW + B * sinW);
        v = decay * ((omegaD * B - zeta * omega0 * A) * cosW - (omegaD * A + zeta * omega0 * B) * sinW);
    } else if (zeta > 1.f + 1e-4f) {
        // 过阻尼：无过冲收敛
        const float gamma = omega0 * std::sqrt(zeta * zeta - 1.f);
        const float r1 = -zeta * omega0 + gamma;
        const float r2 = -zeta * omega0 - gamma;
        const float c1 = (v0 - r2 * x0) / (r1 - r2);
        const float c2 = x0 - c1;
        const float e1 = std::exp(r1 * dt);
        const float e2 = std::exp(r2 * dt);
        x = c1 * e1 + c2 * e2;
        v = c1 * r1 * e1 + c2 * r2 * e2;
    } else {
        // 临界阻尼：最快无过冲收敛
        const float decay = std::exp(-omega0 * dt);
        const float A = x0;
        const float B = v0 + omega0 * x0;
        x = decay * (A + B * dt);
        v = decay * (B - omega0 * (A + B * dt));
    }

    if (std::fabs(x) <= spec.restDelta && std::fabs(v) <= spec.restVelocity) {
        snap(target);
        return false;
    }
    value = target + x;
    velocity = v;
    return true;
}

float KeyframeTrack::eval(float t) const {
    if (count <= 0) return 0.f;
    if (count == 1) return stops[0].value;
    const float u = std::clamp(t, 0.f, 1.f);
    if (u <= stops[0].at) return stops[0].value;
    if (u >= stops[count - 1].at) return stops[count - 1].value;
    for (int i = 0; i < count - 1; ++i) {
        const Keyframe& a = stops[i];
        const Keyframe& b = stops[i + 1];
        if (u <= b.at) {
            const float span = b.at - a.at;
            if (span <= 1e-6f) return b.value;
            const float local = (u - a.at) / span;
            return anim::lerp(a.value, b.value, b.curve.eval(local));
        }
    }
    return stops[count - 1].value;
}

float sampleLoop(double elapsedMs, double periodMs, RepeatMode mode, Curve curve) {
    if (periodMs <= 0.0 || !std::isfinite(elapsedMs)) return 0.f;
    const double raw = std::max(0.0, elapsedMs) / periodMs;
    float u = 0.f;
    switch (mode) {
        case RepeatMode::Once:
            u = static_cast<float>(std::clamp(raw, 0.0, 1.0));
            break;
        case RepeatMode::Loop:
            u = static_cast<float>(raw - std::floor(raw));
            break;
        case RepeatMode::PingPong: {
            const double cyc = std::fmod(raw, 2.0);
            u = static_cast<float>(cyc <= 1.0 ? cyc : (2.0 - cyc));
            break;
        }
    }
    return curve.eval(u);
}

double animationNowMs() {
    if (const auto fn = gTestClock.load(std::memory_order_relaxed)) return fn();
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(now - kStart).count();
}

namespace detail {
void setAnimationClockForTesting(TestClockFn fn) {
    gTestClock.store(fn, std::memory_order_relaxed);
}
}  // namespace detail

namespace {
// -1: 跟随系统；0: 强制开启完整动效；1: 强制减弱动效
std::atomic<int> gReducedMotionOverride{ -1 };
}  // namespace

// 通过 Platform 统一偏好接缝查询系统减弱动效设置，严守核心层 R2 零平台头规范
bool systemReducedMotion() {
    if (Platform* plat = platformOrNull()) {
        return plat->systemPreferences().reduceMotion;
    }
    return false;
}

bool isReducedMotion() {
    const int ov = gReducedMotionOverride.load(std::memory_order_relaxed);
    if (ov >= 0) return ov != 0;
    return systemReducedMotion();
}

void setReducedMotion(bool enabled) {
    gReducedMotionOverride.store(enabled ? 1 : 0, std::memory_order_relaxed);
    if (Window* w = currentWindow()) {
        detail::markComposeDirtyDeferred();
        w->requestFrame();
    }
}

void resetReducedMotionToSystem() {
    gReducedMotionOverride.store(-1, std::memory_order_relaxed);
    if (Window* w = currentWindow()) {
        detail::markComposeDirtyDeferred();
        w->requestFrame();
    }
}

// ---------------- 声明式动画钩子 ----------------
namespace ui {

namespace {

// 动画进行中保持外层 MemoScope 重跑以推进插值，动画收敛静止后自动恢复缓存跳过
void preventActiveMemoSkip() {
    if (detail::ComposerImpl* c = detail::composerOrNull()) {
        for (auto* ms : c->activeMemoScopes) ms->memoPreventSkip = true;
    }
}

void scheduleAnimFrame(bool affectsLayout) {
    preventActiveMemoSkip();
    if (affectsLayout) detail::markComposeDirtyDeferred();
    else detail::markComposePaintOnlyDeferred();
    if (Window* w = currentWindow()) w->requestFrame();
}

}  // namespace

float UseAnimatedFloat(float target, int durationMs) {
    return UseAnimatedFloat(target, durationMs, Easing::EaseOut);
}

float UseAnimatedFloat(float target, int durationMs, Easing easing) {
    TweenOptions opt;
    opt.durationMs = durationMs;
    opt.curve = Curve(easing);
    opt.affectsLayout = false;
    return UseTweenFloat(target, opt);
}

float UseTweenFloat(float target, const TweenOptions& opt) {
    struct TweenSlot {
        float value = 0.f;
        float from = 0.f;
        float target = 0.f;
        bool active = false;
        double startMs = 0.0;
        int delayMs = 0;
        bool inited = false;
    };
    auto lease = detail::useSlotConstruct<TweenSlot>([](void* ptr) { new (ptr) TweenSlot{}; });
    auto* s = static_cast<TweenSlot*>(lease.ptr);
    const double now = animationNowMs();
    const bool reduced = isReducedMotion();
    const int durationMs = reduced ? 0 : (opt.durationMs >= 0 ? opt.durationMs : static_cast<int>(Tok::number(Tk::kMotionBase)));

    if (!s->inited) {
        s->inited = true;
        if (!reduced && opt.animateOnMount && !opt.snap && durationMs > 0 && opt.initialValue != target) {
            s->value = opt.initialValue;
            s->from = opt.initialValue;
            s->target = target;
            s->startMs = now;
            s->delayMs = std::max(0, opt.delayMs);
            s->active = true;
            scheduleAnimFrame(opt.affectsLayout);
            return s->value;
        }
        s->value = target;
        s->from = target;
        s->target = target;
        s->active = false;
        return target;
    }
    if (opt.snap || reduced) {
        s->value = target;
        s->from = target;
        s->target = target;
        s->active = false;
        return target;
    }
    if (s->target != target) {
        s->from = s->value;
        s->target = target;
        s->startMs = now;
        s->delayMs = std::max(0, opt.delayMs);
        s->active = true;
    }
    if (s->active) {
        const double elapsed = now - s->startMs - static_cast<double>(s->delayMs);
        if (elapsed < 0.0) {
            preventActiveMemoSkip();
            if (Window* w = currentWindow()) {
                detail::markComposePaintOnlyDeferred();
                w->requestFrameAt(std::max(0.004, -elapsed / 1000.0));
            }
            return s->value;
        }
        if (durationMs <= 0) {
            s->value = target;
            s->active = false;
        } else {
            const double t = elapsed / static_cast<double>(durationMs);
            if (t >= 1.0) {
                s->value = target;
                s->active = false;
            } else {
                s->value = s->from + (target - s->from) * opt.curve.eval(static_cast<float>(t));
                scheduleAnimFrame(opt.affectsLayout);
            }
        }
    }
    return s->value;
}

float UseSpringFloat(float target, const SpringSpec& spec, const SpringOptions& opt) {
    struct SpringSlot {
        SpringState state{};
        float target = 0.f;
        double lastMs = 0.0;
        bool inited = false;
        bool active = false;
    };
    auto lease = detail::useSlotConstruct<SpringSlot>([](void* ptr) { new (ptr) SpringSlot{}; });
    auto* s = static_cast<SpringSlot*>(lease.ptr);
    const double now = animationNowMs();
    const bool reduced = isReducedMotion();

    if (!s->inited) {
        s->inited = true;
        s->lastMs = now;
        if (!reduced && opt.animateOnMount && !opt.snap && std::fabs(opt.initialValue - target) > spec.restDelta) {
            s->state.snap(opt.initialValue);
            s->target = target;
            s->active = true;
            scheduleAnimFrame(opt.affectsLayout);
            return s->state.value;
        }
        s->state.snap(target);
        s->target = target;
        s->active = false;
        return target;
    }
    if (opt.snap || reduced) {
        s->state.snap(target);
        s->target = target;
        s->lastMs = now;
        s->active = false;
        return target;
    }
    if (s->target != target) {
        s->target = target;
        if (!s->active) {
            s->lastMs = now;
            s->active = true;
        }
    }
    if (s->active) {
        const float dtSec = static_cast<float>(std::max(0.0, (now - s->lastMs) / 1000.0));
        s->lastMs = now;
        if (s->state.step(s->target, spec, dtSec)) {
            scheduleAnimFrame(opt.affectsLayout);
        } else {
            s->active = false;
        }
    }
    return s->state.value;
}

Point UseSpringPoint(Point target, const SpringSpec& spec, const SpringOptions& opt) {
    SpringOptions ox = opt;
    SpringOptions oy = opt;
    if (opt.animateOnMount) {
        ox.initialValue = opt.initialValue;
        oy.initialValue = opt.initialValue;
    }
    return { UseSpringFloat(target.x, spec, ox), UseSpringFloat(target.y, spec, oy) };
}

Rect UseSpringRect(const Rect& target, const SpringSpec& spec, const SpringOptions& opt) {
    SpringSpec pxSpec = spec;
    pxSpec.restDelta = std::max(spec.restDelta, 0.12f);
    pxSpec.restVelocity = std::max(spec.restVelocity, 0.6f);
    return {
        UseSpringFloat(target.x, pxSpec, opt),
        UseSpringFloat(target.y, pxSpec, opt),
        UseSpringFloat(target.w, pxSpec, opt),
        UseSpringFloat(target.h, pxSpec, opt),
    };
}

Color UseAnimatedColor(Color target, int durationMs, Curve curve) {
    struct ColorAnimSlot {
        Color current{};
        Color from{};
        Color target{};
        double startMs = 0.0;
        bool inited = false;
        bool active = false;
    };
    auto lease = detail::useSlotConstruct<ColorAnimSlot>([](void* ptr) { new (ptr) ColorAnimSlot{}; });
    auto* s = static_cast<ColorAnimSlot*>(lease.ptr);
    const double now = animationNowMs();

    if (!s->inited) {
        s->inited = true;
        s->current = target;
        s->from = target;
        s->target = target;
        return target;
    }
    if (!(s->target == target)) {
        s->from = s->current;
        s->target = target;
        s->startMs = now;
        s->active = true;
    }
    if (s->active) {
        if (durationMs <= 0 || isReducedMotion()) {
            s->current = target;
            s->active = false;
        } else {
            const double t = (now - s->startMs) / static_cast<double>(durationMs);
            if (t >= 1.0) {
                s->current = target;
                s->active = false;
            } else {
                s->current = anim::lerp(s->from, s->target, curve.eval(static_cast<float>(t)));
                scheduleAnimFrame(false);
            }
        }
    }
    return s->current;
}

float UseLoopFloat(int periodMs, RepeatMode mode, Curve curve, bool active) {
    struct LoopSlot {
        double startMs = 0.0;
        bool inited = false;
    };
    auto lease = detail::useSlotConstruct<LoopSlot>([](void* ptr) { new (ptr) LoopSlot{}; });
    auto* s = static_cast<LoopSlot*>(lease.ptr);
    const double now = animationNowMs();
    if (!s->inited) {
        s->inited = true;
        s->startMs = now;
    }
    if (!active || periodMs <= 0 || isReducedMotion()) return 0.f;
    const double elapsed = now - s->startMs;
    const float value = sampleLoop(elapsed, static_cast<double>(periodMs), mode, curve);
    if (mode != RepeatMode::Once || elapsed < static_cast<double>(periodMs)) {
        scheduleAnimFrame(false);
    }
    return value;
}

PresenceState UsePresence(bool open, const PresenceSpec& spec) {
    struct PresenceSlot {
        bool shown = false;
        bool closing = false;
        bool waiting = false;
        uint32_t token = 0;

        bool visibleTarget = false;
        bool usingSpring = false;
        bool animActive = false;
        float progress = 0.f;
        float from = 0.f;
        double startMs = 0.0;
        double lastMs = 0.0;
        SpringState spring{};
        bool inited = false;
    };

    auto st = UseState<PresenceSlot>(PresenceSlot{});
    (void)st.get();
    PresenceSlot& s = st.mutate();
    const double now = animationNowMs();

    if (!spec.animate || isReducedMotion()) {
        const float targetProgress = open ? 1.f : 0.f;
        if (!s.inited || s.shown != open || s.closing || s.animActive || s.progress != targetProgress) {
            s.inited = true;
            s.shown = open;
            s.closing = false;
            s.waiting = false;
            ++s.token;
            s.visibleTarget = open;
            s.progress = targetProgress;
            s.spring.snap(s.progress);
            s.animActive = false;
        }
        return PresenceState{ s.shown, false, false, s.progress, std::clamp(s.progress, 0.f, 1.f) };
    }

    if (!s.inited) {
        s.inited = true;
        s.lastMs = now;
        if (open) {
            if (spec.openDelaySec <= 0.0) {
                s.shown = true;
                s.visibleTarget = true;
                if (spec.animateOnMount) {
                    s.progress = 0.f;
                    s.from = 0.f;
                    s.spring.snap(0.f);
                    s.startMs = now;
                    s.usingSpring = spec.useSpringEnter;
                    s.animActive = true;
                } else {
                    s.progress = 1.f;
                    s.spring.snap(1.f);
                    s.animActive = false;
                }
            } else {
                s.waiting = true;
                const uint32_t token = ++s.token;
                postDelayed(spec.openDelaySec, [st, token] {
                    if (!st.valid()) return;
                    PresenceSlot cur = st.peek();
                    if (cur.token != token) return;
                    cur.waiting = false;
                    cur.shown = true;
                    st.set(cur);
                });
            }
        }
    } else if (open) {
        if (!s.shown) {
            if (!s.waiting) {
                if (spec.openDelaySec <= 0.0) {
                    s.shown = true;
                } else {
                    s.waiting = true;
                    const uint32_t token = ++s.token;
                    postDelayed(spec.openDelaySec, [st, token] {
                        if (!st.valid()) return;
                        PresenceSlot cur = st.peek();
                        if (cur.token != token) return;
                        cur.waiting = false;
                        cur.shown = true;
                        st.set(cur);
                    });
                }
            }
        } else if (s.waiting || s.closing) {
            s.waiting = false;
            s.closing = false;
            ++s.token;
        }
    } else if (s.shown) {
        if (!s.closing && !s.waiting) {
            if (spec.closeDelaySec <= 0.0) {
                s.closing = true;
            } else {
                s.waiting = true;
                const uint32_t token = ++s.token;
                postDelayed(spec.closeDelaySec, [st, token] {
                    if (!st.valid()) return;
                    PresenceSlot cur = st.peek();
                    if (cur.token != token) return;
                    cur.waiting = false;
                    cur.closing = true;
                    st.set(cur);
                });
            }
        }
    } else if (s.waiting) {
        s.waiting = false;
        ++s.token;
    }

    const bool wantVisible = s.shown && !s.closing;
    const int enterMs = spec.enterMs >= 0 ? spec.enterMs : static_cast<int>(Tok::number(Tk::kMotionBase));
    const int exitMs = spec.exitMs >= 0 ? spec.exitMs : std::max(70, static_cast<int>(enterMs * 0.65f));

    if (s.visibleTarget != wantVisible) {
        s.visibleTarget = wantVisible;
        s.from = s.progress;
        s.startMs = now;
        s.lastMs = now;
        s.usingSpring = wantVisible && spec.useSpringEnter;
        if (s.usingSpring) {
            s.spring.value = s.progress;
            if (s.spring.velocity < 0.f) s.spring.velocity *= 0.35f;
        }
        s.animActive = true;
    }

    if (s.animActive) {
        const float targetVal = wantVisible ? 1.f : 0.f;
        if (s.usingSpring) {
            const float dtSec = static_cast<float>(std::max(0.0, (now - s.lastMs) / 1000.0));
            s.lastMs = now;
            if (s.spring.step(targetVal, spec.enterSpring, dtSec)) {
                s.progress = s.spring.value;
                scheduleAnimFrame(false);
            } else {
                s.progress = targetVal;
                s.animActive = false;
            }
        } else {
            const int dur = wantVisible ? enterMs : exitMs;
            const Curve& curve = wantVisible ? spec.enterCurve : spec.exitCurve;
            if (dur <= 0) {
                s.progress = targetVal;
                s.animActive = false;
            } else {
                const double t = (now - s.startMs) / static_cast<double>(dur);
                if (t >= 1.0) {
                    s.progress = targetVal;
                    s.animActive = false;
                } else {
                    s.progress = anim::lerp(s.from, targetVal, curve.eval(static_cast<float>(t)));
                    scheduleAnimFrame(false);
                }
            }
        }
    }

    if (s.closing && !s.animActive && s.progress <= 0.002f) {
        s.shown = false;
        s.closing = false;
        s.progress = 0.f;
        s.spring.snap(0.f);
        ++s.token;
        return PresenceState{ false, false, false, 0.f, 0.f };
    }

    PresenceState out;
    out.mounted = s.shown;
    out.entering = s.shown && !s.closing && s.animActive;
    out.exiting = s.shown && s.closing;
    out.progress = s.progress;
    out.opacity = std::clamp(s.progress, 0.f, 1.f);
    return out;
}

void applyPresenceMotion(Modifier& m, const PresenceState& p, Placement placement,
                         float slideDist, float minScale) {
    if (!p.mounted) return;
    if (std::fabs(p.progress - 1.f) <= 0.001f && p.opacity >= 0.999f) return;

    float dx = 0.f;
    float dy = 0.f;
    float ox = 0.5f;
    float oy = 0.5f;
    switch (placement) {
        case Placement::BelowStart:  dy = -slideDist; ox = 0.15f; oy = 0.f; break;
        case Placement::BelowCenter: dy = -slideDist; ox = 0.5f;  oy = 0.f; break;
        case Placement::BelowEnd:    dy = -slideDist; ox = 0.85f; oy = 0.f; break;
        case Placement::AboveStart:  dy =  slideDist; ox = 0.15f; oy = 1.f; break;
        case Placement::AboveCenter: dy =  slideDist; ox = 0.5f;  oy = 1.f; break;
        case Placement::AboveEnd:    dy =  slideDist; ox = 0.85f; oy = 1.f; break;
        case Placement::RightStart:  dx = -slideDist; ox = 0.f;   oy = 0.15f; break;
        case Placement::RightCenter: dx = -slideDist; ox = 0.f;   oy = 0.5f; break;
        case Placement::RightEnd:    dx = -slideDist; ox = 0.f;   oy = 0.85f; break;
        case Placement::LeftStart:   dx =  slideDist; ox = 1.f;   oy = 0.15f; break;
        case Placement::LeftCenter:  dx =  slideDist; ox = 1.f;   oy = 0.5f; break;
        case Placement::LeftEnd:     dx =  slideDist; ox = 1.f;   oy = 0.85f; break;
        case Placement::TopCenter:   dy = -slideDist * 1.4f; ox = 0.5f; oy = 0.f; break;
        case Placement::AtPoint:     dy = -slideDist * 0.7f; ox = 0.f;  oy = 0.f; break;
        case Placement::Center:      dy = -slideDist * 1.4f; ox = 0.5f; oy = 0.5f; break;
    }

    const float inv = 1.f - p.progress;
    const float sc = minScale + (1.f - minScale) * p.progress;
    m.opacity(p.opacity);
    m.transformOrigin(ox, oy);
    m.translate(dx * inv, dy * inv);
    m.scale(sc);
}

}  // namespace ui
}  // namespace el
