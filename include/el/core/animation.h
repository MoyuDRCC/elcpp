// 动画库：缓动与三次贝塞尔曲线、解析物理弹簧（保速中断）、关键帧轨道、循环采样与多类型插值。
// 保持零 RTTI、零堆分配、跨平台纯数值内核，同时完全兼容旧版 Easing / ease / animationNowMs 接口。
#pragma once

#include "el/base.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace el {

// ---- 缓动曲线枚举（前 4 项保持既有顺序与含义兼容） ----
enum class Easing : uint8_t {
    Linear,
    EaseOut,          // 标准快出慢停 (0, 0, 0.2, 1)
    EaseInOut,        // 标准对称缓动 (0.4, 0, 0.2, 1)
    Spring,           // 柔和欠阻尼弹簧曲线
    EaseIn,           // 标准退场加速 (0.4, 0, 1, 1)

    // 经典幂次与几何曲线
    EaseOutQuad,
    EaseInOutQuad,
    EaseOutCubic,
    EaseInCubic,
    EaseInOutCubic,
    EaseOutQuart,
    EaseInOutQuart,
    EaseOutExpo,
    EaseInExpo,
    EaseInOutExpo,
    EaseOutCirc,
    EaseInOutCirc,
    EaseOutBack,
    EaseInBack,
    EaseInOutBack,

    // 现代桌面动效语义曲线（Material 3 / Apple / Fluent）
    Standard,         // (0.20, 0.00, 0.00, 1.00) 极柔和减速
    EmphasizedDecel,  // (0.05, 0.70, 0.10, 1.00) 强调入场
    EmphasizedAccel,  // (0.30, 0.00, 0.80, 0.15) 强调退场
    Snappy,           // (0.16, 1.00, 0.30, 1.00) 利落干脆（菜单/指示条/切换）
    Smooth,           // (0.25, 0.10, 0.25, 1.00) 温润平滑
};

// 归一化时间 [0, 1] → 进度
float ease(Easing easing, float t);

// 进程启动以来的毫秒数（动画与光标闪烁的统一单调时钟基准）
double animationNowMs();

// 全局减弱动效（prefers-reduced-motion）：未显式设置时自动跟随系统设置（Windows SPI_GETCLIENTAREAANIMATION）
bool systemReducedMotion();
bool isReducedMotion();
void setReducedMotion(bool enabled);
void resetReducedMotionToSystem();

// ---- 三次贝塞尔曲线（牛顿迭代 + 二分兜底，支持直接解析 motion.easing.* token） ----
struct CubicBezier {
    float x1 = 0.2f;
    float y1 = 0.f;
    float x2 = 0.f;
    float y2 = 1.f;

    float eval(float t) const;
    static CubicBezier parse(std::wstring_view csv, CubicBezier fallback);
    static CubicBezier parse(std::wstring_view csv) { return parse(csv, CubicBezier{}); }
};

// 统一曲线值对象：可隐式由 Easing 或 CubicBezier 构造
struct Curve {
    Easing easing = Easing::EaseOut;
    CubicBezier bezier{};
    bool custom = false;

    constexpr Curve() = default;
    constexpr Curve(Easing e) : easing(e), custom(false) {}
    constexpr Curve(CubicBezier b) : bezier(b), custom(true) {}

    float eval(float t) const { return custom ? bezier.eval(t) : ease(easing, t); }
};

// ---- 物理弹簧参数与状态（解析解阻尼谐振子：任意帧率无失稳、打断目标天然保速） ----
struct SpringSpec {
    float stiffness = 420.f;     // 刚度 k
    float damping = 34.f;        // 阻尼 c
    float mass = 1.f;            // 质量 m
    float restDelta = 0.001f;    // 收敛位移阈值
    float restVelocity = 0.005f; // 收敛速度阈值

    // 感知参数构造：responseSec 为响应周期（秒），dampingRatio 为阻尼比（<1 欠阻尼、=1 临界、>1 过阻尼）
    static SpringSpec fromResponse(float responseSec, float dampingRatio,
                                   float restDelta = 0.001f, float restVelocity = 0.005f) {
        const float r = std::max(0.05f, responseSec);
        const float z = std::max(0.05f, dampingRatio);
        constexpr float kTwoPi = 6.283185307179586f;
        const float omega = kTwoPi / r;
        SpringSpec s;
        s.stiffness = omega * omega;
        s.damping = 2.f * z * omega;
        s.mass = 1.f;
        s.restDelta = restDelta;
        s.restVelocity = restVelocity;
        return s;
    }

    // 桌面级精选预设
    static SpringSpec snappy() { return fromResponse(0.24f, 0.86f); }          // 开关/标签条/分段器：利落几乎无抖动
    static SpringSpec stiff() { return fromResponse(0.18f, 0.92f); }           // 浮层/下拉/按压：紧致干脆
    static SpringSpec gentle() { return fromResponse(0.36f, 0.90f); }          // 弹窗/抽屉/轮播/聚光灯：从容优雅
    static SpringSpec bouncy() { return fromResponse(0.30f, 0.66f); }          // 勾选/星标/徽章：轻快微弹
    static SpringSpec smooth() { return fromResponse(0.32f, 1.0f); }           // 零过冲临界阻尼
    static SpringSpec scroll() { return fromResponse(0.23f, 1.0f, 0.35f, 12.f); }  // 桌面滚轮/锚点平滑滚动（DIP 量纲）
    static SpringSpec wobbly() { return fromResponse(0.42f, 0.52f); }          // 明显弹性（演示与强调）
};

struct SpringState {
    float value = 0.f;
    float velocity = 0.f;

    void snap(float v) {
        value = v;
        velocity = 0.f;
    }
    // 解析推进一步（dtSec 单位秒），返回是否仍在运动中
    bool step(float target, const SpringSpec& spec, float dtSec);
};

// 平滑滚动统一数值内核（临界阻尼弹簧，供核心 Scroll / VirtualList / CodeEditor 共享一致手感）：
// 叠加滚轮增量：同向连拨保速加速，反向立即清速折返防过冲；返回本次是否有效消费
inline bool pushSmoothScrollDelta(float current, float delta, float maxOffset,
                                  float& target, float& velocity, bool& active) {
    const bool sameDir = active && ((target - current) * delta >= 0.f);
    const float base = sameDir ? target : current;
    if (!sameDir) velocity = 0.f;
    const float next = std::clamp(base + delta, 0.f, maxOffset);
    if (std::fabs(next - current) <= 0.01f) {
        if (!active) return false;
        target = next;
        return std::fabs(velocity) > 0.f;
    }
    target = next;
    active = true;
    return true;
}

// 设定绝对平滑目标（锚点跳转/轨道翻屏等）：同向保速，反向清速；已在目标处返回 false
inline bool setSmoothScrollTarget(float current, float desiredTarget, float maxOffset,
                                  float& target, float& velocity, bool& active) {
    const float next = std::clamp(desiredTarget, 0.f, maxOffset);
    if (std::fabs(next - current) <= 0.35f) {
        target = next;
        velocity = 0.f;
        active = false;
        return false;
    }
    const bool sameDir = active && ((target - current) * (next - current) > 0.f);
    if (!sameDir) velocity = 0.f;
    target = next;
    active = true;
    return true;
}

// 推进一步临界阻尼滚动：自动处理边界钳制与触边清速停稳；返回是否仍需续帧
inline bool stepSmoothScroll(float& offset, float& velocity, float target, float maxOffset,
                             float dtSec, const SpringSpec& spec = SpringSpec::scroll()) {
    const float clampedTarget = std::clamp(target, 0.f, maxOffset);
    SpringState st{ offset, velocity };
    const bool moving = st.step(clampedTarget, spec, dtSec);
    if (st.value <= 0.f && clampedTarget <= 0.f) {
        offset = 0.f;
        velocity = 0.f;
        return false;
    }
    if (st.value >= maxOffset && clampedTarget >= maxOffset) {
        offset = maxOffset;
        velocity = 0.f;
        return false;
    }
    offset = std::clamp(st.value, 0.f, maxOffset);
    velocity = (offset != st.value) ? 0.f : (moving ? st.velocity : 0.f);
    return moving;
}

// ---- 动画循环与关键帧 ----
enum class RepeatMode : uint8_t { Once, Loop, PingPong };

struct Keyframe {
    float at = 0.f;     // 归一化时间 [0, 1]
    float value = 0.f;
    Curve curve = Easing::EaseInOut;
};

struct KeyframeTrack {
    static constexpr int kMaxStops = 8;
    Keyframe stops[kMaxStops]{};
    int count = 0;

    KeyframeTrack& add(float at, float value, Curve curve = Easing::EaseInOut) {
        if (count < kMaxStops) {
            stops[count++] = Keyframe{ std::clamp(at, 0.f, 1.f), value, curve };
        }
        return *this;
    }
    float eval(float t) const;
};

// 周期循环采样：返回经 RepeatMode 与 Curve 映射后的 [0, 1] 进度
float sampleLoop(double elapsedMs, double periodMs, RepeatMode mode = RepeatMode::Loop, Curve curve = Easing::Linear);

// 列表交错入场延迟（毫秒），带封顶避免长列表末尾久等
inline int staggerDelayMs(int index, int stepMs = 28, int maxDelayMs = 220) {
    if (index <= 0 || stepMs <= 0) return 0;
    return std::min(index * stepMs, maxDelayMs);
}

// ---- 组件动画钩子选项（供 composer.h 中 UseTweenFloat / UseSpringFloat / UsePresence 使用） ----
struct TweenOptions {
    int durationMs = -1;          // < 0 使用主题 motion.base
    int delayMs = 0;              // 启动延迟（毫秒）
    Curve curve = Easing::Snappy;
    bool animateOnMount = false;  // 首次挂载时是否从 initialValue 补间到 target
    float initialValue = 0.f;
    bool snap = false;            // true 时立即落位到 target（首帧无初值闪跳）
    bool affectsLayout = false;   // false 走仅重组+绘制快路径（结构/布局变化时自动升脏）
};

struct SpringOptions {
    bool animateOnMount = false;
    float initialValue = 0.f;
    bool snap = false;            // 首帧几何尚未稳定时置 true 防止从 0 飞入
    bool affectsLayout = false;
};

struct PresenceSpec {
    int enterMs = -1;             // < 0 默认取主题 motion.base (180ms)
    int exitMs = -1;              // < 0 默认取 enterMs * 0.65（退场更利落）
    Curve enterCurve = Easing::EmphasizedDecel;
    Curve exitCurve = Easing::EmphasizedAccel;
    bool useSpringEnter = false;
    SpringSpec enterSpring = SpringSpec::stiff();
    double openDelaySec = 0.0;
    double closeDelaySec = 0.0;
    bool animate = true;
    bool animateOnMount = true;   // 挂载时即 open=true 也能自然播入场动效
};

struct PresenceState {
    bool mounted = false;         // 本帧是否应当发射内容
    bool entering = false;
    bool exiting = false;         // 退场期间置 true，便于禁止交互防止重复点击
    float progress = 0.f;         // 过渡进度（弹簧入场可能微超 1.0）
    float opacity = 0.f;          // 钳制到 [0, 1] 的透明度
};

// ---- 通用值插值工具 ----
namespace anim {

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

inline Point lerp(Point a, Point b, float t) {
    return { lerp(a.x, b.x, t), lerp(a.y, b.y, t) };
}

inline Size lerp(Size a, Size b, float t) {
    return { lerp(a.w, b.w, t), lerp(a.h, b.h, t) };
}

inline Rect lerp(const Rect& a, const Rect& b, float t) {
    return { lerp(a.x, b.x, t), lerp(a.y, b.y, t), lerp(a.w, b.w, t), lerp(a.h, b.h, t) };
}

inline Corners lerp(const Corners& a, const Corners& b, float t) {
    return Corners(lerp(a.tl, b.tl, t), lerp(a.tr, b.tr, t), lerp(a.br, b.br, t), lerp(a.bl, b.bl, t));
}

inline Edges lerp(const Edges& a, const Edges& b, float t) {
    return Edges(lerp(a.l, b.l, t), lerp(a.t, b.t, t), lerp(a.r, b.r, t), lerp(a.b, b.b, t));
}

inline Color lerp(Color a, Color b, float t) {
    return a.mix(b, std::clamp(t, 0.f, 1.f));
}

}  // namespace anim

// ---- 节点级零重组隐式过渡通道（动效帧 compose=0、layout=0，与既有 UsePresence 互不冲突） ----
enum TransitionMask : uint8_t {
    kTransNone      = 0,
    kTransOpacity   = 1u << 0,  // Modifier::opacity 零重组过渡
    kTransTransform = 1u << 1,  // Modifier::translate / scale / rotate 零重组过渡
    kTransPosition  = 1u << 2,  // 同 key 节点布局绝对坐标变化时自动 FLIP 位移归零
    kTransAll       = kTransOpacity | kTransTransform | kTransPosition,
};

struct TransitionSpec {
    uint8_t mask = kTransNone;
    SpringSpec spring = SpringSpec::snappy();
    int durationMs = 0;         // <=0 走解析物理弹簧；>0 走定时缓动曲线
    Curve curve = Easing::Snappy;
};

// 单帧事务级抑制节点隐式过渡（切页/恢复布局时避免瞬移节点乱飞）
void disableAnimationsForNextFrame();

// ---- 确定性测试时钟钩子（正常运行仅 1 次全局函数指针判空，零系统调用开销） ----
namespace detail {
using TestClockFn = double (*)();
void setAnimationClockForTesting(TestClockFn fn);
}  // namespace detail

}  // namespace el
