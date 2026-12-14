// 分栏实现：面板经 Provide 注册，分隔条拖动改相邻两栏像素尺寸，双击折叠（element-plus Splitter）。
#include "el/widgets/splitter.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kDefaultBar = 6.f;        // 分隔条粗细（命中区与视觉同宽，另有 hitSlop）
constexpr double kDoubleClickGap = 0.4;   // 双击判定窗口（秒）

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- 分隔条视觉 ----
struct BarVisual : VisualBase {
    bool horizontal = true;   // 左右分栏：竖条
    Color idle;
    Color hot;
};

void drawBar(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const BarVisual*>(raw);
    const Rect& b = v.bounds;
    const float t = std::max(v.hoverT, v.activeT);
    const float thick = 1.f + 1.f * v.hoverT + 1.f * v.activeT;
    const Color col = v.idle.mix(v.hot, t);
    if (t <= 0.01f) {
        if (v.horizontal) c.fillRect(Rect{ b.x + b.w * 0.5f - 0.5f, b.y, 1.f, b.h }, col);
        else c.fillRect(Rect{ b.x, b.y + b.h * 0.5f - 0.5f, b.w, 1.f }, col);
        return;
    }
    if (v.horizontal) c.fillRoundRect(Rect{ b.x + (b.w - thick) * 0.5f, b.y, thick, b.h }, thick * 0.5f, col);
    else c.fillRoundRect(Rect{ b.x, b.y + (b.h - thick) * 0.5f, b.w, thick }, thick * 0.5f, col);
}

// ---- 状态 ----
struct SplitterState {
    std::vector<float> sizes;      // 非受控尺寸（像素；0 表示自动）
    std::vector<float> restore;    // 折叠前的尺寸
    std::vector<float> dragSnap;   // 拖动期间快照（确保受控模式 PointerUp 能拿到终值）
    std::vector<bool> collapsed;
    int drag = -1;                 // 正在拖动的边界序号（= 右侧面板下标）
    float anchor = 0.f;            // 按下时的指针主轴坐标
    float startA = 0.f;            // 拖动开始时左栏像素
    float startB = 0.f;            // 拖动开始时右栏像素
    double lastTime = 0.0;
    int lastBar = -1;
    bool moved = false;
};

// 一次组合内的面板登记表：事件回调按值持有它，拖动期读到的是当帧结构与快照
struct SplitterFrame {
    bool horizontal = true;
    bool proportional = false;
    bool hasControlled = false;
    bool hasControlledFractions = false;
    float barSize = kDefaultBar;
    std::vector<float> controlledSnap;  // 按值快照受控尺寸/比例，防止组合返回后读到悬空栈指针
    std::function<void(const std::vector<float>&)> onResize;
    std::function<void(const std::vector<float>&)> onResizeEnd;
    std::function<void(const std::vector<float>&)> onFractionResize;
    std::function<void(const std::vector<float>&)> onFractionResizeEnd;
    State<SplitterState> st;
    std::vector<NodeRef> panels;
    std::vector<float> declared;          // 面板声明的初始像素尺寸
    std::vector<float> declaredFractions; // 面板声明的比例权重
    std::vector<float> effective;         // 面板当帧实际采用的像素尺寸（0 = 自动）
    std::vector<float> mins;
    std::vector<float> maxs;
    std::vector<bool> collapsible;
    int cursor = 0;

    size_t count() const { return effective.size(); }
};

struct SplitterCtx {
    std::shared_ptr<SplitterFrame> frame;
};

float panelExtent(const std::shared_ptr<SplitterFrame>& f, size_t index) {
    Rect r;
    if (index < f->panels.size() && nodeRect(f->panels[index], &r)) return f->horizontal ? r.w : r.h;
    return index < f->effective.size() ? f->effective[index] : 0.f;
}

// 生效快照：像素模式返回每栏像素，比例模式返回总和为 1.0 的归一化权重
std::vector<float> normalizeFractions(std::vector<float> raw) {
    if (raw.empty()) return raw;
    float posSum = 0.f;
    size_t posCount = 0;
    size_t autoCount = 0;
    for (float v : raw) {
        if (v > 0.f) {
            posSum += v;
            ++posCount;
        } else {
            ++autoCount;
        }
    }
    if (autoCount > 0) {
        const float autoVal = posCount == 0 ? 1.f
                                            : (posSum < 1.f ? (1.f - posSum) / static_cast<float>(autoCount)
                                                            : posSum / static_cast<float>(posCount));
        for (float& v : raw) {
            if (v <= 0.f) v = std::max(0.01f, autoVal);
        }
    }
    float total = 0.f;
    for (float v : raw) total += v;
    if (total > 0.f) {
        for (float& v : raw) v /= total;
    }
    return raw;
}

std::vector<float> sizeSnapshot(const std::shared_ptr<SplitterFrame>& f, const SplitterState& s) {
    std::vector<float> out(f->count(), 0.f);
    if (f->proportional) {
        for (size_t i = 0; i < out.size(); ++i) {
            float v = 0.f;
            if (f->hasControlledFractions && i < f->controlledSnap.size()) v = f->controlledSnap[i];
            else if (i < s.sizes.size()) v = s.sizes[i];
            if (v <= 0.f && i < f->declaredFractions.size()) v = f->declaredFractions[i];
            out[i] = std::max(0.f, v);
        }
        return normalizeFractions(std::move(out));
    }
    for (size_t i = 0; i < out.size(); ++i) {
        float v = 0.f;
        if (f->hasControlled && i < f->controlledSnap.size()) v = f->controlledSnap[i];
        else if (i < s.sizes.size()) v = s.sizes[i];
        if (v <= 0.f && i < f->declared.size()) v = f->declared[i];
        out[i] = std::max(0.f, v);
    }
    return out;
}

void writeSizes(const std::shared_ptr<SplitterFrame>& f, const std::vector<float>& next) {
    if (f->proportional) {
        if (f->hasControlledFractions) {
            // 受控模式下用 mutate 记录最新拖动快照，避免额外触发重组
            f->st.mutate().dragSnap = next;
            if (f->onFractionResize) f->onFractionResize(next);
            return;
        }
        SplitterState s = f->st.peek();
        s.dragSnap = next;
        s.sizes = next;
        f->st.set(std::move(s));
        if (f->onFractionResize) f->onFractionResize(next);
        return;
    }
    if (f->hasControlled) {
        f->st.mutate().dragSnap = next;
        if (f->onResize) f->onResize(next);
        return;
    }
    SplitterState s = f->st.peek();
    s.dragSnap = next;
    s.sizes = next;
    f->st.set(std::move(s));
    if (f->onResize) f->onResize(next);
}

float limit(const std::vector<float>& v, size_t i, float fallback) {
    return i < v.size() && v[i] > 0.f ? v[i] : fallback;
}

// 拖动：左栏跟随指针位移，右栏反向；min / max 双向钳制
void dragTo(const std::shared_ptr<SplitterFrame>& f, float pos) {
    SplitterState s = f->st.peek();
    if (s.drag < 1) return;
    const size_t a = static_cast<size_t>(s.drag - 1);
    const size_t b = static_cast<size_t>(s.drag);
    const float minA = limit(f->mins, a, 0.f);
    const float minB = limit(f->mins, b, 0.f);
    const float maxA = limit(f->maxs, a, kInfinity);
    const float maxB = limit(f->maxs, b, kInfinity);
    std::vector<float> next = !s.dragSnap.empty() ? s.dragSnap : sizeSnapshot(f, s);
    const float delta = pos - s.anchor;
    if (f->proportional) {
        if (a >= next.size() || b >= next.size()) return;
        const float lo = std::max(minA - s.startA, s.startB - maxB);
        const float hi = std::min(maxA - s.startA, s.startB - minB);
        const float d = std::clamp(delta, lo, std::max(lo, hi));
        const float newA = std::max(1.f, s.startA + d);
        const float newB = std::max(1.f, s.startB - d);
        const float pairWeight = next[a] + next[b];
        const float pairPx = newA + newB;
        if (pairWeight > 0.f && pairPx > 0.f) {
            next[a] = pairWeight * (newA / pairPx);
            next[b] = pairWeight * (newB / pairPx);
            next = normalizeFractions(std::move(next));
        }
        writeSizes(f, next);
        return;
    }
    // 某侧面板为自动伸缩（<=0）时由它吸收剩余空间，仅更新固定侧面板像素宽度（窄窗时防 hi < lo 触发 clamp UB）
    if (b < f->effective.size() && f->effective[b] <= 0.f) {
        const float hiA = std::max(minA, std::min(maxA, s.startA + s.startB - minB));
        const float na = std::clamp(s.startA + delta, minA, hiA);
        next[a] = std::max(1.f, na);
    } else if (a < f->effective.size() && f->effective[a] <= 0.f) {
        const float hiB = std::max(minB, std::min(maxB, s.startA + s.startB - minA));
        const float nb = std::clamp(s.startB - delta, minB, hiB);
        next[b] = std::max(1.f, nb);
    } else {
        const float lo = std::max(minA - s.startA, s.startB - maxB);
        const float hi = std::min(maxA - s.startA, s.startB - minB);
        const float d = std::clamp(delta, lo, std::max(lo, hi));
        next[a] = std::max(1.f, s.startA + d);
        next[b] = std::max(1.f, s.startB - d);
    }
    writeSizes(f, next);
}

// 双击：优先折叠左边可折叠栏，否则右边；恢复时写回折叠前的尺寸或比例
void toggleCollapse(const std::shared_ptr<SplitterFrame>& f, int bar) {
    int target = -1;
    if (bar >= 1 && static_cast<size_t>(bar - 1) < f->collapsible.size() && f->collapsible[static_cast<size_t>(bar - 1)])
        target = bar - 1;
    else if (static_cast<size_t>(bar) < f->collapsible.size() && f->collapsible[static_cast<size_t>(bar)])
        target = bar;
    if (target < 0) return;

    const size_t t = static_cast<size_t>(target);
    SplitterState s = f->st.peek();
    if (s.collapsed.size() <= t) s.collapsed.resize(t + 1, false);
    if (s.restore.size() <= t) s.restore.resize(t + 1, 0.f);
    std::vector<float> snap = sizeSnapshot(f, s);
    const bool collapse = !s.collapsed[t];
    if (collapse) s.restore[t] = f->proportional ? (t < snap.size() ? snap[t] : 0.f) : panelExtent(f, t);
    s.collapsed[t] = collapse;
    const float restore = s.restore[t];
    f->st.set(std::move(s));
    if (!collapse && restore > 0.f && t < snap.size()) {
        snap[t] = restore;
        if (f->proportional) snap = normalizeFractions(std::move(snap));
        writeSizes(f, snap);
    }
    if (f->proportional) {
        if (f->onFractionResizeEnd) f->onFractionResizeEnd(snap);
    } else if (f->onResizeEnd) {
        f->onResizeEnd(snap);
    }
}

bool barEvent(const std::shared_ptr<SplitterFrame>& f, int index, Event& e) {
    const float pos = f->horizontal ? e.windowPos.x : e.windowPos.y;
    SplitterState s = f->st.peek();
    if (e.type == EventType::PointerDown) {
        if (e.button != 0) return false;
        const double now = nowSeconds();
        const bool twice = s.lastBar == index && now - s.lastTime <= kDoubleClickGap;
        s.lastTime = now;
        s.lastBar = twice ? -1 : index;
        if (twice) {
            f->st.set(std::move(s));
            toggleCollapse(f, index);
            e.stop();
            return true;
        }
        // 相邻任意面板处于折叠态时禁止拖拽（仅保留双击恢复）
        const size_t a = static_cast<size_t>(index - 1);
        const size_t b = static_cast<size_t>(index);
        if ((a < s.collapsed.size() && s.collapsed[a]) ||
            (b < s.collapsed.size() && s.collapsed[b])) {
            f->st.set(std::move(s));
            e.stop();
            return true;
        }
        s.dragSnap.clear();
        s.moved = false;
        s.drag = index;
        s.anchor = pos;
        s.startA = panelExtent(f, a);
        s.startB = panelExtent(f, b);
        f->st.set(std::move(s));
        e.stop();
        return true;
    }
    if (e.type == EventType::PointerMove) {
        if (s.drag != index) return false;
        f->st.mutate().moved = true;
        dragTo(f, pos);
        e.stop();
        return true;
    }
    if (e.type == EventType::PointerUp) {
        if (s.drag != index) return false;
        const bool didMove = s.moved;
        s.drag = -1;
        s.moved = false;
        const std::vector<float> finalSnap =
            !s.dragSnap.empty() ? s.dragSnap : sizeSnapshot(f, s);
        s.dragSnap.clear();
        f->st.set(std::move(s));
        if (didMove) {
            if (f->proportional) {
                if (f->onFractionResizeEnd) f->onFractionResizeEnd(finalSnap);
            } else if (f->onResizeEnd) {
                f->onResizeEnd(finalSnap);
            }
        }
        e.stop();
        return true;
    }
    return false;
}

void emitBar(const std::shared_ptr<SplitterFrame>& f, int index) {
    auto v = std::make_shared<BarVisual>();
    v->horizontal = f->horizontal;
    v->idle = Tok::color(Tk::kColorBorderLight);
    v->hot = Tok::color(Tk::kColorPrimary).withAlpha(0.55f);

    Semantics barSem;
    barSem.role = Role::Separator;
    barSem.label = L"分隔条";

    EmitSpec spec;
    spec.kind = ComponentKind::Splitter;
    spec.visual = v;
    spec.draw = drawBar;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.hitSlop = 2.f;   // 命中区略宽于 6px 视觉条，面板内容仍可正常点击
    spec.semantics = &barSem;
    spec.onEvent = [f, index](Event& e) -> bool { return barEvent(f, index, e); };
    Modifier bm = f->horizontal ? Modifier{}.fixedWidth(f->barSize) : Modifier{}.fixedHeight(f->barSize);
    bm.cursorShape(f->horizontal ? CursorShape::SizeWE : CursorShape::SizeNS);
    Emit(spec, std::move(bm));
}

}  // namespace

void SplitterPanel(const SplitterPanelProps& props, Slot content) {
    const SplitterCtx& ctx = UseContext<SplitterCtx>();
    if (!ctx.frame) {   // 不在 Splitter 内：退化为普通容器，便于单独预览
        Stack(Modifier{}, std::move(content));
        return;
    }
    const std::shared_ptr<SplitterFrame> f = ctx.frame;
    const size_t i = static_cast<size_t>(f->cursor++);
    if (f->effective.size() <= i) {
        f->panels.resize(i + 1);
        f->declared.resize(i + 1, 0.f);
        f->declaredFractions.resize(i + 1, 0.f);
        f->effective.resize(i + 1, 0.f);
        f->mins.resize(i + 1, 0.f);
        f->maxs.resize(i + 1, 0.f);
        f->collapsible.resize(i + 1, false);
    }
    f->declared[i] = std::max(0.f, props.size);
    f->declaredFractions[i] = std::max(0.f, props.fraction);
    f->mins[i] = std::max(0.f, props.min);
    f->maxs[i] = std::max(0.f, props.max);
    f->collapsible[i] = props.collapsible;

    // 分隔条由右侧栏发射：首栏前面没有条，折叠的栏仍有条可双击恢复
    if (i > 0) emitBar(f, static_cast<int>(i));

    const SplitterState s = f->st.peek();
    if (i < s.collapsed.size() && s.collapsed[i]) return;   // 折叠：卸载内容

    Modifier cm;
    if (f->proportional) {
        float frac = 0.f;
        if (f->hasControlledFractions && i < f->controlledSnap.size()) frac = f->controlledSnap[i];
        else if (i < s.sizes.size()) frac = s.sizes[i];
        if (frac <= 0.f) frac = f->declaredFractions[i];
        // 组合期后续兄弟面板尚未登记，直接传入各自权重，由弹性布局按 totalGrow 统一分配比例
        cm.growWeight(frac > 0.f ? frac : 1.f);
    } else {
        const std::vector<float> snapshot = sizeSnapshot(f, s);
        const float size = i < snapshot.size() ? snapshot[i] : 0.f;
        f->effective[i] = size;
        // 自动伸缩面板（size <= 0）不得写入 fixedWidth(0)/fixedHeight(0)，否则布局器将其视作固定 0px 而忽略 growWeight
        if (size > 0.f) {
            if (f->horizontal) cm.fixedWidth(size);
            else cm.fixedHeight(size);
        } else {
            cm.growWeight(1.f);
        }
    }
    if (props.min > 0.f) cm.minSize(f->horizontal ? props.min : 0.f, f->horizontal ? 0.f : props.min);
    if (props.max > 0.f) cm.maxSize(f->horizontal ? props.max : kInfinity, f->horizontal ? kInfinity : props.max);

    EmitSpec spec;
    spec.kind = ComponentKind::Splitter;
    spec.layout = LayoutKind::Column;
    f->panels[i] = Emit(spec, std::move(cm), std::move(content));
}

void Splitter(const SplitterProps& props, Slot panels, Modifier m) {
    auto st = UseState<SplitterState>(SplitterState{});
    auto frame = std::make_shared<SplitterFrame>();
    frame->horizontal = props.direction == Orientation::Horizontal;
    frame->proportional = props.proportional || props.fractions != nullptr ||
                          static_cast<bool>(props.onFractionResize) ||
                          static_cast<bool>(props.onFractionResizeEnd);
    frame->barSize = props.barSize > 0.f ? props.barSize : kDefaultBar;
    frame->hasControlled = (props.sizes != nullptr);
    frame->hasControlledFractions = (props.fractions != nullptr);
    if (props.fractions) frame->controlledSnap = *props.fractions;
    else if (props.sizes) frame->controlledSnap = *props.sizes;
    frame->onResize = props.onResize;
    frame->onResizeEnd = props.onResizeEnd;
    frame->onFractionResize = props.onFractionResize;
    frame->onFractionResizeEnd = props.onFractionResizeEnd;
    frame->st = st;

    if ((m.set & kModAlign) == 0) m.alignItems(Align::Stretch);   // 分隔条与面板铺满交叉轴
    EmitSpec root;
    root.kind = ComponentKind::Splitter;
    root.layout = frame->horizontal ? LayoutKind::Row : LayoutKind::Column;

    SplitterCtx ctx{ frame };
    Provide<SplitterCtx>(ctx, [&] { Emit(root, std::move(m), std::move(panels)); });
}

}  // namespace el::ui
