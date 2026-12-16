// 帧流水线与绘制：消息泵 → 重组 → 布局 → 绘制 → 呈现（01 §10）。
#include "runtime.h"

#include <utility>

#include "composer_impl.h"
#include "el/core/animation.h"
#include "el/core/templates.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "layout.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <exception>

namespace el::detail {

// 滚动条几何常量：轨道两端呼吸距、贴边留白与最短滑块长度
constexpr float kScrollBarTrackInset = 4.f;
constexpr float kScrollBarEdgeInset = 2.f;
constexpr float kScrollBarThumbBase = 4.5f;
constexpr float kScrollBarThumbMin = 28.f;

float scrollBarThumbWidth() {
    float w = kScrollBarThumbBase;
    if (const TokenId widthTok = Theme::current().find("scrollbar.width"); widthTok != kInvalidToken) {
        w = std::clamp(Tok::number(widthTok), 2.f, 10.f);
    }
    return w;
}

float scrollBarGutterSize() {
    return scrollBarThumbWidth() + kScrollBarEdgeInset * 2.f;
}

float scrollBarHotSize() {
    return std::max(10.f, scrollBarGutterSize() + 1.f);
}

namespace {

std::vector<View*>& allViews() {
    static std::vector<View*> list;
    return list;
}

// 计算滚动条几何：锚定容器外盒（扣 border 不扣 pad），绘制（tree.cpp）与命中（input.cpp）共用
void computeScrollBar(Node& n) {
    ScrollExt* sc = (n.layout == LayoutKind::Scroll) ? n.scrollExt() : nullptr;
    if (!sc) return;
    sc->track = Rect{};
    sc->thumb = Rect{};
    sc->trackX = Rect{};
    sc->thumbX = Rect{};
    if (!sc->spec.showBar || sc->spec.barOpacity <= 0.01f) return;

    const float border = (n.mod.set & kModBorder) ? std::max(0.f, n.mod.borderWidth) : 0.f;
    const Rect barBox{ n.abs.x + border, n.abs.y + border,
                       std::max(0.f, n.abs.w - border * 2.f),
                       std::max(0.f, n.abs.h - border * 2.f) };
    if (barBox.w <= 0.f || barBox.h <= 0.f) return;

    const float visibleH = std::max(0.f, n.abs.h - n.mod.pad.vertical() - sc->reservedGutterH);
    const float visibleW = std::max(0.f, n.abs.w - n.mod.pad.horizontal() - sc->reservedGutterV);
    const float thumbBase = scrollBarThumbWidth();
    const float hot = scrollBarHotSize();

    auto calcBar = [&](bool vertical, float visible, float content, float offset, float endReserve,
                       Rect& outTrack, Rect& outThumb) {
        if (visible <= 0.f || content <= visible + 0.5f) return;
        const float trackSpan = (vertical ? barBox.h : barBox.w) - kScrollBarTrackInset * 2.f - endReserve;
        if (trackSpan <= 0.f) return;
        const float thumbLen = std::clamp(trackSpan * (visible / content), kScrollBarThumbMin, trackSpan);
        const float ratio = std::clamp(offset / (content - visible), 0.f, 1.f);
        const float pos = kScrollBarTrackInset + ratio * (trackSpan - thumbLen);
        outTrack = vertical ? Rect{ barBox.right() - hot, barBox.y + kScrollBarTrackInset, hot, trackSpan }
                            : Rect{ barBox.x + kScrollBarTrackInset, barBox.bottom() - hot, trackSpan, hot };
        outThumb = vertical ? Rect{ barBox.right() - thumbBase - kScrollBarEdgeInset, barBox.y + pos,
                                    thumbBase, thumbLen }
                            : Rect{ barBox.x + pos, barBox.bottom() - thumbBase - kScrollBarEdgeInset,
                                    thumbLen, thumbBase };
    };

    if (sc->spec.bothAxes) {
        const bool needV = sc->spec.contentExtent > visibleH + 0.5f;
        const bool needH = sc->spec.contentExtentX > visibleW + 0.5f;
        const float cornerGap = (needV && needH) ? scrollBarGutterSize() : 0.f;
        if (needV) calcBar(true, visibleH, sc->spec.contentExtent, sc->offset, cornerGap, sc->track, sc->thumb);
        if (needH) calcBar(false, visibleW, sc->spec.contentExtentX, sc->offsetX, cornerGap, sc->trackX, sc->thumbX);
        return;
    }

    const bool vertical = sc->spec.axis == Orientation::Vertical;
    const float visible = vertical ? visibleH : visibleW;
    calcBar(vertical, visible, sc->spec.contentExtent, sc->offset, 0.f, sc->track, sc->thumb);
}

enum class FlipMode : uint8_t {
    Animate,   // 正常布局变化：注入 FLIP 位移偏置
    Preserve,  // 滚动偏移更新：同步 prevLayoutAbs 但不触发新 FLIP，也不破坏进行中的 FLIP
    Suppress,  // 单帧禁用动画或窗口缩放：同步 prevLayoutAbs 并清零全部 FLIP 偏置
};

void computeAbsRec(Node& n, Point origin, FlipMode flipMode = FlipMode::Preserve) {
    n.abs = Rect{ origin.x + n.frame.x, origin.y + n.frame.y, n.frame.w, n.frame.h };
    if (NodeMotionExt* m = n.motionExt(); m && (m->spec.mask & kTransPosition)) {
        if (flipMode == FlipMode::Animate && m->hasPrevLayoutAbs && !isReducedMotion()) {
            const float dx = m->prevLayoutAbs.x - n.abs.x;
            const float dy = m->prevLayoutAbs.y - n.abs.y;
            if (std::fabs(dx) > 0.5f || std::fabs(dy) > 0.5f) {
                m->flipOffset.x += dx;
                m->flipOffset.y += dy;
                if (m->spec.durationMs > 0) {
                    m->flipStart = m->flipOffset;
                    m->flipStartMs = animationNowMs();
                    m->flipTweenRunning = true;
                }
                m->active = true;
            }
        } else if (flipMode == FlipMode::Suppress) {
            m->flipOffset = {};
            m->flipVel = {};
            m->flipTweenRunning = false;
        }
        m->prevLayoutAbs = n.abs;
        m->hasPrevLayoutAbs = true;
    }
    computeScrollBar(n);
    Point inner{ n.abs.x + n.mod.pad.l, n.abs.y + n.mod.pad.t };
    FlipMode childFlipMode = flipMode;
    if (n.layout == LayoutKind::Scroll) {
        if (ScrollExt* sc = n.scrollExt()) {
            if (sc->hasPrevAbsOffset &&
                (std::fabs(sc->offset - sc->prevAbsOffset) > 0.25f ||
                 std::fabs(sc->offsetX - sc->prevAbsOffsetX) > 0.25f) &&
                childFlipMode == FlipMode::Animate) {
                // 受控或滚轮滚动导致的整体平移不触发子节点 FLIP 弹跳
                childFlipMode = FlipMode::Preserve;
            }
            sc->prevAbsOffset = sc->offset;
            sc->prevAbsOffsetX = sc->offsetX;
            sc->hasPrevAbsOffset = true;
            if (sc->spec.bothAxes) {
                inner.x -= sc->offsetX;
                inner.y -= sc->offset;
            } else if (sc->spec.axis == Orientation::Vertical) {
                inner.y -= sc->offset;
            } else {
                inner.x -= sc->offset;
            }
        }
    }
    for (auto& c : n.children) computeAbsRec(*c, inner, childFlipMode);
}

// 布局诊断：设 EL_DUMP_TREE=1 时把节点树打到 stderr（10 §4 的布局检查器雏形）
void dumpTree(const Node& n, int depth, FILE* out) {
    char indent[64];
    const int count = std::min(depth * 2, 60);
    for (int i = 0; i < count; ++i) indent[i] = ' ';
    indent[count] = 0;
    char scroll[48] = "";
    if (n.layout == LayoutKind::Scroll) {
        if (const ScrollExt* sc = n.scrollExt()) {
            // 滚动容器额外打视口/内容高度，便于核对"能不能滚、滚到哪"
            snprintf(scroll, sizeof(scroll), " scroll=(%.1f/%.1f)", sc->offset, sc->spec.contentExtent);
        }
    }
    fprintf(out, "%s#%d k=%d (%.1f,%.1f %.1fx%.1f) pad=(%.0f,%.0f,%.0f,%.0f)%s\n", indent,
            (int)n.elementId, (int)n.kind, n.frame.x, n.frame.y, n.frame.w, n.frame.h, n.mod.pad.l,
            n.mod.pad.t, n.mod.pad.r, n.mod.pad.b, scroll);
    for (const auto& c : n.children) dumpTree(*c, depth + 1, out);
}

void paintOverlaySort(std::vector<std::unique_ptr<Node>>& overlays) {
    std::stable_sort(overlays.begin(), overlays.end(), [](const auto& a, const auto& b) {
        const int32_t za = a->overlayExt() ? a->overlayExt()->spec.z : 0;
        const int32_t zb = b->overlayExt() ? b->overlayExt()->spec.z : 0;
        return za < zb;
    });
}

// 布局递归结束后按值副本安全派发因视口/内容变化触发偏移钳制的滚动观察回调
void dispatchLayoutScrollObserves(std::vector<LayoutScrollObserve> pending) {
    for (auto& item : pending) {
        if (!item.callback) continue;
        try {
            item.callback(item.offset);
        } catch (const std::exception& ex) {
            logMessage(LogLevel::Error, "core ", "layout scroll observe callback threw: %s", ex.what());
        } catch (...) {
            logMessage(LogLevel::Error, "core ", "layout scroll observe callback threw unknown exception");
        }
    }
}

}  // namespace

// 交互重绘策略由发射端 EmitSpec::interactionPaint 显式声明，默认 None，核心不按具体组件类型猜测
InteractionPaintPolicy nodeInteractionPaintPolicy(const Node& n) {
    if (n.interactionPaint == InteractionPaintPolicy::None) {
        return InteractionPaintPolicy::None;
    }
    if (!n.visual || (!n.draw && !n.drawOver && !Templates::get(n.kind))) {
        return InteractionPaintPolicy::None;
    }
    return n.interactionPaint;
}

// 按节点局部标脏：先应用外扩与 2px 抗锯齿余量，再逐祖先应用完整仿射变换与裁剪交集，避免脏区溢出滚动/裁剪容器
void View::markNodePaintDirty(const Node& n, const Rect& baseRect, float outset) {
    if (baseRect.w <= 0.f || baseRect.h <= 0.f) return;
    const float pad = outset + 2.f;
    Rect r{ baseRect.x - pad, baseRect.y - pad, baseRect.w + pad * 2.f, baseRect.h + pad * 2.f };
    for (const Node* p = &n; p != nullptr; p = p->parent) {
        Mat3x2 t{};
        if (computeNodeTransform(*p, p->abs, &t)) {
            r = transformRectBounds(r, t);
        }
        if (const Node* parent = p->parent) {
            if (parent->layout == LayoutKind::Scroll) {
                const Rect inner{ parent->abs.x + parent->mod.pad.l, parent->abs.y + parent->mod.pad.t,
                                  std::max(0.f, parent->abs.w - parent->mod.pad.horizontal()),
                                  std::max(0.f, parent->abs.h - parent->mod.pad.vertical()) };
                r = r.intersect(inner);
                if (r.empty()) return;
            } else if ((parent->mod.set & kModClip) != 0 && parent->mod.clipToBounds) {
                r = r.intersect(parent->abs);
                if (r.empty()) return;
            }
        }
    }
    markPaintDirtyRect(r);
}

// ---- 当前视图：UI 线程唯一真值 ----

namespace {
thread_local View* gCurrentView = nullptr;
uint64_t gThemeEpoch = 1;   // 主题代际：Theme 进程一份，变了让每个视图各自失效缓存
constexpr size_t kThemeHistorySize = 32;
struct ThemeEpochEntry {
    uint64_t epoch = 0;
    Theme::Change change{};
};
ThemeEpochEntry gThemeHistory[kThemeHistorySize]{};
}  // namespace

ViewScope::ViewScope(View& view) : previous_(gCurrentView) { gCurrentView = &view; }
ViewScope::ViewScope(View* view) : previous_(gCurrentView) { gCurrentView = view; }
ViewScope::~ViewScope() { gCurrentView = previous_; }

View* currentViewOrNull() { return gCurrentView; }

View& currentView() {
    EL_ASSERT(gCurrentView != nullptr);
    return *gCurrentView;
}

ComposerImpl& currentComposer() { return currentView().composer(); }

uint64_t themeEpoch() { return gThemeEpoch; }
void bumpThemeEpoch(Theme::Change change) {
    ++gThemeEpoch;
    gThemeHistory[gThemeEpoch % kThemeHistorySize] = ThemeEpochEntry{ gThemeEpoch, change };
}
Theme::Change themeChangesSince(uint64_t epoch) {
    if (epoch >= gThemeEpoch) return {};
    if (gThemeEpoch - epoch > kThemeHistorySize) return Theme::Change{ true, true, true };
    Theme::Change acc{};
    for (uint64_t e = epoch + 1; e <= gThemeEpoch; ++e) {
        const ThemeEpochEntry& entry = gThemeHistory[e % kThemeHistorySize];
        if (entry.epoch != e) return Theme::Change{ true, true, true };
        acc.paint = acc.paint || entry.change.paint;
        acc.layout = acc.layout || entry.change.layout;
        acc.text = acc.text || entry.change.text;
    }
    return acc;
}

// ---- 视图生命周期 ----

View* View::findByWindow(Window* w) {
    if (!w) return nullptr;
    for (View* v : allViews()) {
        if (v->window_ == w) return v;
    }
    return nullptr;
}

View* View::findByViewId(uint32_t viewId) {
    if (viewId == 0) return nullptr;
    if (gCurrentView && gCurrentView->composer_.viewId == viewId) return gCurrentView;
    for (View* v : allViews()) {
        if (v->composer_.viewId == viewId) return v;
    }
    return nullptr;
}

const std::vector<View*>& View::allRegisteredViews() {
    return allViews();
}

void View::invalidateLayoutAll() {
    invalidateLayoutSubtree(root_);
    for (auto& ov : overlays_) invalidateLayoutSubtree(*ov);
    composer_.dirtyLayout = true;
    composer_.dirtyPaint = true;
    composer_.paintDirtyFull = true;
    composer_.paintDirtyRects.clear();
    if (window_) window_->requestFrame();
}

void View::forceComposeAndLayoutIfHidden() {
    ViewScope scope(*this);
    if (composer_.dirtyCompose) {
        composer_.dirtyCompose = false;
        compose();
    }
    if (composer_.dirtyLayout) {
        composer_.dirtyLayout = false;
        layoutAll();
    }
}

bool View::hasPendingWork() const {
    if (composer_.dirtyCompose || composer_.dirtyLayout || composer_.dirtyPaint ||
        composer_.frameRequested || !afterLayoutTasks_.empty()) {
        return true;
    }
    auto hasActiveMotion = [](auto& self, const Node& n) -> bool {
        if (const NodeMotionExt* mot = n.motionExt(); mot && mot->active) return true;
        if (const ScrollExt* sc = n.scrollExt(); sc && (sc->animating || sc->animatingX)) return true;
        for (const auto& c : n.children) {
            if (self(self, *c)) return true;
        }
        return false;
    };
    if (hasActiveMotion(hasActiveMotion, root_)) return true;
    for (const auto& ov : overlays_) {
        if (hasActiveMotion(hasActiveMotion, *ov)) return true;
    }
    return false;
}

void View::releasePointerCaptureForDrag() {
    if (captured_) {
        captured_->setFlag(kNodePressed, false);
        captured_->state &= ~kActive;
        captured_ = nullptr;
        captureButton_ = -1;
    }
}

View::View(Platform& platform, Window& window, Surface& surface, Slot root, bool stats)
    : platform_(&platform), window_(&window), surface_(&surface), rootFn_(std::move(root)), stats_(stats) {
    allViews().push_back(this);
    root_.layout = LayoutKind::Stack;
    root_.setFlag(kNodeHitTestable, true);
    windowSize_ = window.size();
    if (windowSize_.w > 0.f && windowSize_.h > 0.f) {
        lastNonMinWindowSize_ = windowSize_;
    }
    lastWindowMaximized_ = window.isMaximized();
    dpi_ = window.dpi();
    surfaceSize_ = windowSize_;   // 交换链已由装配层按初始尺寸建好
    surfaceDpi_ = dpi_;
    themeEpoch_ = themeEpoch();
    // 构造期还没有"当前视图"（TLS 由帧入口设置）：脏标记直接落在自己的槽表上
    composer_.dirtyCompose = true;
    composer_.dirtyLayout = true;
    composer_.dirtyPaint = true;
    composer_.frameRequested = true;
}

View::~View() {
    dragOnViewDestroyed(*this);
    auto& vs = allViews();
    vs.erase(std::remove(vs.begin(), vs.end(), this), vs.end());
    timers_.clear();
    afterLayoutTasks_.clear();
    overlays_.clear();
    root_.children.clear();
    focusables_.clear();
    rootFn_ = nullptr;
    focused_ = nullptr;
    hovered_ = nullptr;
    captured_ = nullptr;
    captureButton_ = -1;
    composer_.reset();
}

namespace {
std::vector<void (*)(bool)>& memoryTrimHooks() {
    static std::vector<void (*)(bool)> hooks;
    return hooks;
}
}  // namespace

void registerMemoryTrimHook(void (*fn)(bool aggressive)) {
    if (!fn) return;
    auto& hooks = memoryTrimHooks();
    if (std::find(hooks.begin(), hooks.end(), fn) == hooks.end()) {
        hooks.push_back(fn);
    }
}

void View::invalidateTextCaches() {
    ++composer_.memoEpoch;
    surface_->shaper().clearCache();
    surface_->setGrayscaleText(Theme::current().grayscaleText());
}

void View::trimCaches(bool aggressive) {
    trimPending_ = false;
    composer_.trimElementPool(aggressive);
    if (surface_) surface_->trim(aggressive);
    for (void (*hook)(bool) : memoryTrimHooks()) {
        if (hook) hook(aggressive);
    }
}

// ---- 定时任务：每视图一份，随窗口关闭一起取消（06 §6） ----

void View::postTimer(double dueMs, std::function<void()> fn) {
    timers_.push_back(Timer{ dueMs, std::move(fn) });
}

void View::postAfterLayout(std::function<void()> fn) {
    afterLayoutTasks_.push_back(std::move(fn));
}

void View::runDueTimers() {
    const double now = animationNowMs();
    for (size_t i = 0; i < timers_.size();) {
        if (timers_[i].dueMs <= now) {
            auto fn = std::move(timers_[i].fn);
            timers_.erase(timers_.begin() + static_cast<ptrdiff_t>(i));
            if (fn) {
                try {
                    fn();
                } catch (const std::exception& e) {
                    logMessage(LogLevel::Error, "core ", "timer callback threw: %s", e.what());
                } catch (...) {
                    logMessage(LogLevel::Error, "core ", "timer callback threw unknown exception");
                }
            }
        } else {
            ++i;
        }
    }
}

bool View::takeTickSlot(double nowMs, double minIntervalMs) {
    if (lastTickSlotMs_ >= 0.0 && nowMs - lastTickSlotMs_ < minIntervalMs) return false;
    lastTickSlotMs_ = nowMs;
    return true;
}

double View::nextTimerDueMs() const {
    double best = -1.0;
    for (const auto& t : timers_) {
        if (best < 0.0 || t.dueMs < best) best = t.dueMs;
    }
    return best;
}

// 主题切换：进程一份 Theme + 一个代际号，每个窗口按分级失效只清理必要阶段（07 §8）
void View::applyPendingTheme() {
    const uint64_t epoch = themeEpoch();
    if (themeEpoch_ == epoch) return;
    const Theme::Change change = themeChangesSince(themeEpoch_);
    themeEpoch_ = epoch;
    if (change.text) {
        invalidateTextCaches();
    } else {
        surface_->setGrayscaleText(Theme::current().grayscaleText());
    }
    const Color chromeBorder = Tok::color(Tk::kColorBorderBase).compositeOver(Tok::color(Tk::kColorBgPage));
    window_->setChromeAppearance(resolveChromeDark(window_->chromeThemeMode(), Theme::current().dark()), chromeBorder);
    composer_.dirtyCompose = true;
    composer_.fullComposeDirty = true;
    if (change.layout || change.text) {
        composer_.dirtyLayout = true;
        invalidateLayoutSubtree(root_);
        for (auto& ov : overlays_) invalidateLayoutSubtree(*ov);
    }
    composer_.dirtyPaint = true;
    composer_.paintDirtyFull = true;
    composer_.paintDirtyRects.clear();
    composer_.frameRequested = true;
}

void View::onNodeDestroyed(Node* node) {
    ++nodeDestroyEpoch_;
    if (node && !node->uncounted()) ++workStats_.nodesDestroyed;
    dragOnNodeDestroyed(node);
    if (hovered_ == node) {
        // 悬停子节点卸载时沿父链回退至最近存活的交互祖先，防止移出时漏派发 PointerLeave
        Node* p = node->parent;
        while (p && !p->hasEvent() && !p->focusable()) p = p->parent;
        hovered_ = p;
    }
    if (captured_ == node) {
        captured_ = nullptr;
        captureButton_ = -1;
    }
    if (focused_ == node) {
        focused_ = nullptr;
        imeComposing_ = false;
    }
    if (focusRingNode_ == node) focusRingNode_ = nullptr;
    if (barHovered_ == node) {
        barHovered_ = nullptr;
        barHoveredHorizontal_ = false;
    }
    if (scrollBar_ == node) {
        scrollBar_ = nullptr;
        scrollBarHorizontal_ = false;
        scrollBarDragging_ = false;
    }
    for (const Node*& evNode : eventNodeStack_) {
        if (evNode == node) evNode = nullptr;
    }
}

void View::resetCaretBlink() {
    caretVisible_ = true;
    caretAlpha_ = 1.f;
    caretResetMs_ = animationNowMs();
    caretNextToggle_ = caretResetMs_ + 530.0;
    if (focused_) markNodePaintDirty(*focused_, focused_->abs, 6.f);
    else markPaintDirty();
}

void View::computeAbs(Node& n, Point origin) {
    computeAbsRec(n, origin);
}

// ---------------- 重组 ----------------
void View::compose() {
    const double t0 = animationNowMs();
    composer_.beginCompose(&root_, &overlays_);
    bool ok = true;
    if (rootFn_) {
        try {
            rootFn_();
        } catch (const std::exception& e) {
            ok = false;
            logMessage(LogLevel::Error, "core ", "compose threw: %s", e.what());
        } catch (...) {
            ok = false;
            logMessage(LogLevel::Error, "core ", "compose threw unknown exception");
        }
    }
    if (!ok) {
        composer_.abortCompose();
        composeMs_ = animationNowMs() - t0;
        return;
    }
    ComposerImpl& c = composer_;
    ReconcileReport report;
    const bool treeLayout = reconcileTree(root_, c.rootElement->children, &c.scopeParent, &report,
                                          suppressTransitionsThisFrame_);
    const bool overlayLayout = reconcileOverlays(overlays_, c.overlays, &c.scopeParent, &report,
                                                 suppressTransitionsThisFrame_);
    if (treeLayout || overlayLayout || report.structuralChanged) {
        if (treeLayout || overlayLayout) composer_.dirtyLayout = true;
        composer_.dirtyPaint = true;
        composer_.paintDirtyFull = true;
        composer_.paintDirtyRects.clear();
    } else {
        // 仅受控滚动偏移变化且结构与内容尺寸未变：原地更新滚动子树绝对坐标、滚动条与悬停，跳过整树 layoutAll
        if (!report.scrolledNodes.empty()) {
            for (Node* sn : report.scrolledNodes) {
                if (sn && !sn->abs.empty()) {
                    computeAbs(*sn, Point{ sn->abs.x - sn->frame.x, sn->abs.y - sn->frame.y });
                }
            }
            if (!overlays_.empty()) layoutOverlays();
            if (mouse_.x >= 0.f && mouse_.y >= 0.f) updateHover(mouse_);
            if (!overlays_.empty() || !nativeSurfaces_.empty() || hasVisibleRootFocusRing()) {
                composer_.dirtyPaint = true;
                composer_.paintDirtyFull = true;
                composer_.paintDirtyRects.clear();
            }
        }
        if (!composer_.paintDirtyFull) {
            // 布局与结构均未变更，依托 Scope/MemoScope 跳过边界仅对实际重跑且变更绘制的节点标局部脏区
            for (Node* touched : report.touchedNodes) {
                if (touched && !touched->abs.empty()) {
                    const float outset = (touched->visual || !touched->children.empty()) ? 28.f : 12.f;
                    markNodePaintDirty(*touched, touched->abs, outset);
                }
            }
            // 没有任何可见节点产生脏区（变更全部在视口外或纯状态空转）时跳过无意义整窗重绘
            if (composer_.paintDirtyRects.empty()) {
                composer_.dirtyPaint = false;
            }
        }
    }
    ++workStats_.composeRuns;
    workStats_.memoSkips += composer_.memoSkipCount;
    workStats_.memoRuns += composer_.memoRunCount;
    composer_.endCompose();
    composeMs_ = animationNowMs() - t0;
}

Node* View::findNodeByElement(uint32_t elementId) {
    if (elementId == 0) return nullptr;
    if (Node* node = findNodeByElementId(root_, elementId)) return node;
    for (auto& overlay : overlays_) {
        if (Node* node = findNodeByElementId(*overlay, elementId)) return node;
    }
    return nullptr;
}

// ---------------- 布局 ----------------
void View::layoutOverlaysInPass() {
    // 覆盖层：主树 place 之后布局，锚点用最终位置（02 §6.1）
    paintOverlaySort(overlays_);
    for (auto& ov : overlays_) {
        OverlayExt* ovExt = ov->overlayExt();
        if (!ovExt) continue;
        const OverlaySpec& spec = ovExt->spec;
        Constraints oc;
        oc.maxW = std::max(0.f, windowSize_.w - spec.margin * 2.f);
        oc.maxH = std::max(0.f, windowSize_.h - spec.margin * 2.f);
        const Size s = measureNode(*ov, oc);

        float x = 0.f, y = 0.f;
        Rect anchorRect{ 0.f, 0.f, 0.f, 0.f };
        Node* anchorNode = nullptr;
        if (spec.hasAnchorRect) {
            anchorRect = spec.anchorRect;
        } else if (spec.anchor) {
            const uint32_t anchorId = (uint32_t)(uintptr_t)spec.anchor;
            anchorNode = findNodeByElement(anchorId);
            if (anchorNode) anchorRect = nodeLocalToWindowRect(*anchorNode, { 0.f, 0.f, anchorNode->abs.w, anchorNode->abs.h });
        }
        // 可选：锚点完全滚出所属滚动/裁剪视口或窗口外时自动隐藏浮层
        ovExt->anchorHidden = false;
        if (spec.hideWhenAnchorOffscreen && !spec.hasAnchorRect && spec.anchor) {
            if (!anchorNode) {
                ovExt->anchorHidden = true;
            } else {
                Rect visibleClip{ 0.f, 0.f, windowSize_.w, windowSize_.h };
                for (Node* p = anchorNode->parent; p; p = p->parent) {
                    if (p->layout == LayoutKind::Scroll) {
                        const Rect innerLocal{ p->mod.pad.l, p->mod.pad.t,
                                               std::max(0.f, p->abs.w - p->mod.pad.horizontal()),
                                               std::max(0.f, p->abs.h - p->mod.pad.vertical()) };
                        visibleClip = visibleClip.intersect(nodeLocalToWindowRect(*p, innerLocal));
                    } else if ((p->mod.set & kModClip) != 0 && p->mod.clipToBounds) {
                        visibleClip = visibleClip.intersect(nodeLocalToWindowRect(*p, { 0.f, 0.f, p->abs.w, p->abs.h }));
                    }
                }
                if (anchorRect.intersect(visibleClip).empty()) ovExt->anchorHidden = true;
            }
        }

        const float m = spec.margin;
        switch (spec.placement) {
            case Placement::Center:
                x = (windowSize_.w - s.w) * 0.5f;
                y = (windowSize_.h - s.h) * 0.5f;
                break;
            case Placement::TopCenter:
                x = (windowSize_.w - s.w) * 0.5f;
                y = m;
                break;
            case Placement::BelowStart:
                x = anchorRect.x;
                y = anchorRect.bottom() + m;
                if (y + s.h > windowSize_.h - m) y = anchorRect.y - s.h - m;
                break;
            case Placement::BelowCenter:
                x = anchorRect.x + (anchorRect.w - s.w) * 0.5f;
                y = anchorRect.bottom() + m;
                if (y + s.h > windowSize_.h - m) y = anchorRect.y - s.h - m;
                break;
            case Placement::BelowEnd:
                x = anchorRect.right() - s.w;
                y = anchorRect.bottom() + m;
                if (y + s.h > windowSize_.h - m) y = anchorRect.y - s.h - m;
                break;
            case Placement::AboveStart:
                x = anchorRect.x;
                y = anchorRect.y - s.h - m;
                if (y < m) y = anchorRect.bottom() + m;
                break;
            case Placement::AboveCenter:
                x = anchorRect.x + (anchorRect.w - s.w) * 0.5f;
                y = anchorRect.y - s.h - m;
                if (y < m) y = anchorRect.bottom() + m;
                break;
            case Placement::AboveEnd:
                x = anchorRect.right() - s.w;
                y = anchorRect.y - s.h - m;
                if (y < m) y = anchorRect.bottom() + m;
                break;
            case Placement::LeftStart:
                x = anchorRect.x - s.w - m;
                y = anchorRect.y;
                if (x < m) x = anchorRect.right() + m;
                break;
            case Placement::LeftCenter:
                x = anchorRect.x - s.w - m;
                y = anchorRect.y + (anchorRect.h - s.h) * 0.5f;
                if (x < m) x = anchorRect.right() + m;
                break;
            case Placement::LeftEnd:
                x = anchorRect.x - s.w - m;
                y = anchorRect.bottom() - s.h;
                if (x < m) x = anchorRect.right() + m;
                break;
            case Placement::RightStart:
                x = anchorRect.right() + m;
                y = anchorRect.y;
                if (x + s.w > windowSize_.w - m) x = anchorRect.x - s.w - m;
                break;
            case Placement::RightCenter:
                x = anchorRect.right() + m;
                y = anchorRect.y + (anchorRect.h - s.h) * 0.5f;
                if (x + s.w > windowSize_.w - m) x = anchorRect.x - s.w - m;
                break;
            case Placement::RightEnd:
                x = anchorRect.right() + m;
                y = anchorRect.bottom() - s.h;
                if (x + s.w > windowSize_.w - m) x = anchorRect.x - s.w - m;
                break;
            case Placement::AtPoint:
                // 指针定位：越界时向左 / 向上翻到指针另一侧，避免菜单被窗口边缘截断
                x = spec.at.x;
                y = spec.at.y;
                if (x + s.w > windowSize_.w - m) x = spec.at.x - s.w;
                if (y + s.h > windowSize_.h - m) y = spec.at.y - s.h;
                break;
        }
        x += spec.offset.x;
        y += spec.offset.y;
        x = std::clamp(x, m, std::max(m, windowSize_.w - s.w - m));
        y = std::clamp(y, m, std::max(m, windowSize_.h - s.h - m));
        placeNode(*ov, x, y);
        computeAbsRec(*ov, { 0.f, 0.f });
        if (ov->visual) ov->visual->anchor = anchorRect;
    }
}

void View::layoutOverlays() {
    if (overlays_.empty()) return;
    std::vector<LayoutScrollObserve> pendingObserves;
    {
        // 独立覆盖层布局推进自身 epoch 并绑定本视图统计槽，防止复用过期 epoch 误判多趟测量破坏缓存
        LayoutPassScope pass(++layoutEpoch_, &workStats_);
        layoutOverlaysInPass();
        pendingObserves = pass.takeObserves();
    }
    dispatchLayoutScrollObserves(std::move(pendingObserves));
}

void View::layoutAll() {
    const double t0 = animationNowMs();
    ++layoutEpoch_;
    ++layoutCount_;
    ++workStats_.layoutRuns;
    std::vector<LayoutScrollObserve> pendingObserves;
    {
        LayoutPassScope pass(layoutEpoch_, &workStats_);
        root_.mod.set |= kModWidth | kModHeight;
        root_.mod.width = windowSize_.w;
        root_.mod.height = windowSize_.h;

        Constraints c;
        c.maxW = windowSize_.w;
        c.maxH = windowSize_.h;
        measureNode(root_, c);
        placeNode(root_, 0.f, 0.f);
        const FlipMode flipMode =
            (suppressTransitionsThisFrame_ || windowResizedThisFrame_) ? FlipMode::Suppress : FlipMode::Animate;
        computeAbsRec(root_, { 0.f, 0.f }, flipMode);

        layoutOverlaysInPass();

        // 焦点顺序 = 文档顺序（19 §3）
        focusables_.clear();
        collectFocusables(root_, focusables_);
        for (auto& ov : overlays_) collectFocusables(*ov, focusables_);
        if (focused_ && std::find(focusables_.begin(), focusables_.end(), focused_) == focusables_.end()) {
            focused_ = nullptr;
        }
        for (Node* n : focusables_) n->setFlag(kNodeFocused, n == focused_);
        syncImeEnabled(focused_ != nullptr && focused_->textInput());

        pendingObserves = pass.takeObserves();
    }

    layoutMs_ = animationNowMs() - t0;
    dispatchLayoutScrollObserves(std::move(pendingObserves));
}

void View::syncImeEnabled(bool enabled) {
    if (!window_) return;
    if (imeStateSynced_ && imeEnabled_ == enabled) return;
    imeStateSynced_ = true;
    imeEnabled_ = enabled;
    window_->setImeEnabled(enabled);
}

// ---------------- 绘制 ----------------
void View::paintAll(Canvas& c, const Rect* partialDip) {
    const double t0 = animationNowMs();
    const bool isPartial = (partialDip != nullptr && !partialDip->empty());
    if (!isPartial) applyTextSelection();   // Alt+拖选：全窗帧在此同步选区；局部多趟帧由 paintPartialPasses 帧首同步一次
    const Rect viewport{ 0.f, 0.f, windowSize_.w, windowSize_.h };
    const Rect paintCull = isPartial ? partialDip->intersect(viewport) : viewport;
    clearCurrentPaintNodeBounds();
    if (!isPartial) {
        ++paintEpoch_;
        paintOccluders_.clear();
    }
    paintWorldTransform_ = Mat3x2{};
    paintWorldClip_ = viewport;
    paintingOverlayIndex_ = -1;
    paintNode(root_, c, { 0.f, 0.f }, paintCull, viewport);
    for (size_t i = 0; i < overlays_.size(); ++i) {
        paintingOverlayIndex_ = static_cast<int>(i);
        paintWorldTransform_ = Mat3x2{};
        paintWorldClip_ = viewport;
        paintNode(*overlays_[i], c, { 0.f, 0.f }, paintCull, viewport);
    }
    paintingOverlayIndex_ = -1;
    clearCurrentPaintNodeBounds();

    // 帧末统一同步所有原生宿主子窗口（局部脏区重绘时不触发整树可见性裁剪判定）
    if (!isPartial && !nativeSurfaces_.empty()) {
        auto snapshot = nativeSurfaces_;
        for (auto& entry : snapshot) {
            if (entry.sync) entry.sync(paintEpoch_);
        }
    }

    // 键盘焦点环由根覆盖层统一绘制，避免被父节点裁剪（已自绘聚焦态或线宽为 0 时不绘制）
    // 描边为内描边：外扩 pad = w 使内缘紧贴控件外沿无缝隙，外圆角取 effRadius + pad 保证四角严格同心
    if (hasVisibleRootFocusRing() && focusRingT_ > 0.01f) {
        const float w = Tok::number(Tk::kFocusRingWidth);
        const Color ring = Tok::color(Tk::kColorPrimary).withAlpha(0.36f * focusRingT_);
        const Rect r = nodeLocalToWindowRect(*focused_, { 0.f, 0.f, focused_->abs.w, focused_->abs.h });
        const float pad = w;
        const Rect ringRect{ r.x - pad, r.y - pad, r.w + 2.f * pad, r.h + 2.f * pad };
        if (!isPartial || !ringRect.inset(-2.f).intersect(paintCull).empty()) {
            float radius = Tok::number(Tk::kRadiusMd);
            switch (focused_->kind) {
                case ComponentKind::Button:   radius = Tok::number(Tk::kButtonRadius); break;
                case ComponentKind::Input:
                case ComponentKind::Select:   radius = Tok::number(Tk::kInputRadius); break;
                case ComponentKind::Checkbox: radius = Tok::number(Tk::kCheckboxRadius); break;
                case ComponentKind::Switch:   radius = r.h * 0.5f; break;
                case ComponentKind::Radio:    radius = std::min(r.w, r.h) * 0.5f; break;
                default: break;
            }
            if (focused_->mod.set & kModRadius) radius = focused_->mod.corner;
            const float effRadius = std::min(std::max(0.f, radius), std::min(r.w, r.h) * 0.5f);
            const float ringRadius = effRadius > 0.f ? (effRadius + pad) : 0.f;
            c.strokeRoundRect(ringRect, ringRadius, ring, w);
        }
    }

    paintDragGhost(*this, c);

    if (stats_) {
        const float mw = std::min(windowSize_.w - 24.f, 420.f);
        // 底部居中：浮在状态栏上方，既不挡状态栏文字也不挡工具栏
        const Rect pill{ (windowSize_.w - mw) * 0.5f, windowSize_.h - 60.f, mw, 24.f };
        if (!isPartial || !pill.inset(-4.f).intersect(paintCull).empty()) {
            wchar_t line[256];
            std::swprintf(line, 256, L"FPS %.0f  ·  compose %.2fms  ·  layout %.2fms  ·  paint %.2fms",
                          fps_, composeMs_, layoutMs_, paintMs_);
            FontSpec mono = Tok::font(Tk::kFontBase);
            mono.family = Theme::current().internFamily(Tok::text(Tk::kFontFamilyMono));
            mono.size = 11.f;
            mono.lineHeight = 0.f;
            c.fillRoundRect(pill, 6.f, Color(0xD90F1014));
            c.strokeRoundRect(pill, 6.f, Color(0x40FFFFFF), 1.f);
            paintText(c, line, mono, Rect{ pill.x + 10.f, pill.y, pill.w - 20.f, pill.h },
                      Color(0xFFE5E7EB), Align::Center, false, true);
        }
    }
    paintMs_ = animationNowMs() - t0;
}

void View::paintPartialPasses(Canvas& c, const std::vector<Rect>& passes) {
    const double t0 = animationNowMs();
    applyTextSelection();
    for (size_t i = 0; i < passes.size(); ++i) {
        surface_->beginPartialPass(i);
        paintAll(c, &passes[i]);
        surface_->endPartialPass();
    }
    paintMs_ = animationNowMs() - t0;
}

// ---------------- 帧 ----------------
// 交换链跟上窗口尺寸：只在真正要绘制的那一帧做，缩放手势里连续多次 WM_SIZE 自然合并成一次
bool View::applySurfaceSize() {
    if (!surface_ || !window_) return false;
    if (!surface_->needsRebuild() && surfaceDpi_ == dpi_ && surfaceSize_.w == windowSize_.w &&
        surfaceSize_.h == windowSize_.h) {
        return true;
    }
    PresentDesc desc;
    desc.nativeWindow = window_->nativeHandle();
    desc.widthPx = (int)std::lround(windowSize_.w * dpi_ / 96.f);
    desc.heightPx = (int)std::lround(windowSize_.h * dpi_ / 96.f);
    desc.dpi = dpi_;
    const bool ok = surface_->resize(desc);
    if (ok) {
        surfaceSize_ = windowSize_;
        surfaceDpi_ = dpi_;
    }
    return ok;
}

void View::syncWindowMetrics(Size sz, bool fromResizeEvent) {
    const bool minimized = (sz.w <= 0.f || sz.h <= 0.f) ||
                           (window_ && window_->windowState() == WindowState::Minimized);
    if (minimized) {
        // 最小化时跳过标脏并保留先前有效视口尺寸，防止自定义无边框窗口的 160×28 图标栏尺寸污染行高缓存
        return;
    }
    windowSize_ = sz;
    const bool sizeChanged = std::fabs(sz.w - lastNonMinWindowSize_.w) > 0.5f ||
                             std::fabs(sz.h - lastNonMinWindowSize_.h) > 0.5f;
    const bool maxNow = window_ && window_->isMaximized();
    const bool maxChanged = maxNow != lastWindowMaximized_;
    if (sizeChanged || maxChanged) {
        lastNonMinWindowSize_ = sz;
        lastWindowMaximized_ = maxNow;
        if (sizeChanged) windowResizedThisFrame_ = true;
        // 最大化/还原属于低频窗口环境切换，递增 memoEpoch 确保被 MemoScope 包裹的标题栏也能同步刷新
        if (maxChanged) ++composer_.memoEpoch;
        composer_.dirtyCompose = true;
        composer_.fullComposeDirty = true;
        composer_.dirtyLayout = true;
        composer_.dirtyPaint = true;
        composer_.paintDirtyFull = true;
        composer_.paintDirtyRects.clear();
        if (fromResizeEvent) composer_.frameRequested = true;
    } else if (fromResizeEvent) {
        // 从最小化恢复回原尺寸：保留完整布局与行高缓存，仅整窗重绘即可零抖动复原
        composer_.dirtyPaint = true;
        composer_.paintDirtyFull = true;
        composer_.paintDirtyRects.clear();
        composer_.frameRequested = true;
    }
}

void View::markPaintDirtyRect(const Rect& windowDipRect) {
    if (windowDipRect.w <= 0.f || windowDipRect.h <= 0.f) return;
    composer_.dirtyPaint = true;
    composer_.frameRequested = true;
    if (!composer_.paintDirtyFull) {
        addDirtyRect(composer_.paintDirtyRects, windowDipRect);
    }
    // 帧内（如 compose 协调 / advanceTransitions 收敛尾帧）的局部标脏由本帧直接绘制，不向平台多要一拍空帧
    if (!inTick_ && window_) window_->requestFrame();
}

void View::markAllDirty() {
    composer_.dirtyCompose = true;
    composer_.dirtyLayout = true;
    composer_.dirtyPaint = true;
    composer_.paintDirtyFull = true;
    composer_.paintDirtyRects.clear();
    composer_.frameRequested = true;
    composer_.fullComposeDirty = true;
    invalidateLayoutSubtree(root_);
    for (auto& ov : overlays_) invalidateLayoutSubtree(*ov);
    if (window_) window_->requestFrame();
}

void View::tick() {
    static const bool kTraceFrames = std::getenv("EL_TRACE_FRAMES") != nullptr;
    static const bool kDumpTree = std::getenv("EL_DUMP_TREE") != nullptr;

    if (kTraceFrames) {
        static double start = -1.0;
        const double now = animationNowMs();
        if (start < 0.0) start = now;
        fprintf(stderr, "[frame] t=%.1f paints=%d\n", now - start, (int)frameCount_);
        std::fflush(stderr);   // 重定向到文件时逐帧落盘，便于外部按时间窗统计
    }
    if (inTick_) return;  // 模态循环里重入直接返回（06 §4.1）
    struct TickGuard {
        bool& flag;
        ~TickGuard() { flag = false; }
    };
    inTick_ = true;
    TickGuard guard{ inTick_ };

    ++scrollInputEpoch_;
    applyPendingTheme();
    runDueTimers();
    const Size polledSize = window_->size();
    dpi_ = window_->dpi();
    const bool minimized = (polledSize.w <= 0.f || polledSize.h <= 0.f) ||
                           window_->windowState() == WindowState::Minimized;
    if (minimized) {
        if (!wasMinimized_) {
            wasMinimized_ = true;
            trimCaches(true);
        }
        // 最小化时跳过 compose/layout/paint，保留最小化前的完整布局与行高缓存，但继续按期调度定时器
        composer_.frameRequested = false;
        windowResizedThisFrame_ = false;
        sameFrameSettleRequested_ = false;
        const double due = nextTimerDueMs();
        if (due >= 0.0) window_->requestFrameAt(std::max(0.0, (due - animationNowMs()) / 1000.0));
        return;
    }
    windowSize_ = polledSize;
    if (wasMinimized_) {
        wasMinimized_ = false;
        // 从最小化恢复：抑制首帧隐式过渡并强制整窗重绘（最小化期已主动裁剪显存与缓存）
        suppressTransitionsThisFrame_ = true;
        composer_.dirtyPaint = true;
        composer_.paintDirtyFull = true;
        composer_.paintDirtyRects.clear();
    }
    syncWindowMetrics(windowSize_, false);
    // DPI 变化先更新文本度量与绘制目标，再按同一个窗口尺寸布局。
    if (surfaceDpi_ != dpi_) {
        if (!applySurfaceSize()) {
            if (window_) window_->requestFrameAt(0.1);
            return;
        }
        invalidateLayoutSubtree(root_);
        for (auto& ov : overlays_) invalidateLayoutSubtree(*ov);
        composer_.dirtyLayout = true;
    }
    const bool stageCompose = takeComposeDirty();
    if (stageCompose) compose();
    // 在 compose 之后消费 dirtyLayout：协调若发现结构/布局变动会即时升脏，同一帧完成布局
    const bool stageLayout = takeLayoutDirty();
    if (stageLayout) {
        layoutAll();
        // 布局回调（如 VirtualList 尺寸变化贴底重测）请求同帧收敛时，在绘制前最多补跑有限趟局部重组与布局
        constexpr int kMaxSameFrameSettlePasses = 4;
        for (int settlePass = 0; settlePass < kMaxSameFrameSettlePasses && std::exchange(sameFrameSettleRequested_, false);
             ++settlePass) {
            if (!composer_.dirtyCompose && !composer_.dirtyLayout) break;
            if (takeComposeDirty()) compose();
            if (takeLayoutDirty()) layoutAll();
        }
        if (mouse_.x >= 0.f && mouse_.y >= 0.f) updateHover(mouse_);
    }
    sameFrameSettleRequested_ = false;
    suppressTransitionsThisFrame_ = false;
    windowResizedThisFrame_ = false;
    // 先协调树并完成卸载，再把布局阶段产生的通知交给应用。
    for (const auto& fn : std::exchange(afterLayoutTasks_, {})) {
        try {
            fn();
        } catch (const std::exception& e) {
            logMessage(LogLevel::Error, "core ", "after-layout callback threw: %s", e.what());
        } catch (...) {
            logMessage(LogLevel::Error, "core ", "after-layout callback threw unknown exception");
        }
    }
    if (!afterLayoutTasks_.empty()) requestNextFrame();
    const double nowTickMs = animationNowMs();
    advanceTransitions(nowTickMs);
    if (advanceDragAutoScroll(*this, nowTickMs)) {
        requestNextFrame();
    }
    // 光标呼吸状态在绘制前推进，到期唤醒同帧完成绘制，不浪费额外空 tick
    updateCaretBlink();
    bool paintFull = false;
    std::vector<Rect> paintDirtyRects;
    const bool stagePaint = takePaintDirtyRegion(&paintFull, &paintDirtyRects);
    // 本帧绘制前产生的续帧请求已被本帧消费；清空后仅保留绘制期自续帧或未消费的延迟任务/脏标记
    const bool hadDeferredWork = composer_.dirtyCompose || composer_.dirtyLayout || !afterLayoutTasks_.empty();
    composer_.frameRequested = hadDeferredWork;
    bool presentOccluded = false;
    bool usedPartialPaint = false;
    std::vector<Rect> partialPaintRects;
    if (stagePaint || presentOccluded_) {
        bool needDraw = true;
        if (presentOccluded_) {
            // 遮挡态下先零开销探测是否仍被遮挡，避免每 100ms 空跑 paintAll
            const PresentResult probe = surface_->checkOccluded();
            if (probe == PresentResult::Occluded) {
                presentOccluded = true;
                composer_.dirtyPaint = true;
                composer_.paintDirtyFull = true;
                if (window_) window_->requestFrameAt(0.1);
                needDraw = false;
            } else if (probe == PresentResult::DeviceLost) {
                presentOccluded_ = false;
                surfaceDpi_ = 0.f;
                if (applySurfaceSize()) {
                    markLayoutDirty();
                    markPaintDirty();
                } else {
                    composer_.dirtyPaint = true;
                    composer_.paintDirtyFull = true;
                    if (window_) window_->requestFrameAt(0.1);
                }
                needDraw = false;
            } else {
                presentOccluded_ = false;
            }
        }
        if (needDraw) {
            if (!applySurfaceSize()) {
                // 目标重建失败：本帧不画，退避重试，避免 100% CPU 死循环（03 §6）
                composer_.dirtyPaint = true;
                composer_.paintDirtyFull = true;
                if (window_) window_->requestFrameAt(0.1);
                return;
            }
            // 布局未变且本帧由 Scope 边界精确标脏（含纯重绘帧与无布局变更的 Compose 帧）时走 D2D Present1 局部提交
            if (stats_ && !paintFull && !paintDirtyRects.empty()) {
                const float mw = std::min(windowSize_.w - 24.f, 420.f);
                addDirtyRect(paintDirtyRects, Rect{ (windowSize_.w - mw) * 0.5f - 4.f, windowSize_.h - 64.f, mw + 8.f, 32.f });
            }
            double dirtyArea = 0.0;
            const Rect winBounds{ 0.f, 0.f, windowSize_.w, windowSize_.h };
            for (const Rect& dr : paintDirtyRects) {
                const Rect clipped = dr.intersect(winBounds);
                dirtyArea += static_cast<double>(clipped.w) * clipped.h;
            }
            const double winArea = std::max(1.0, static_cast<double>(windowSize_.w) * windowSize_.h);
            const bool smallDirtyArea = (paintDirtyRects.size() <= 8) && (dirtyArea < winArea * 0.5);
            const bool canPartial = !stageLayout && !paintFull && !paintDirtyRects.empty() && smallDirtyArea &&
                                    !presentOccluded_ && surface_->supportsPartialPresent();
            if (canPartial) {
                Canvas& c = surface_->beginPartialFrame(Tok::color(Tk::kColorBgPage), paintDirtyRects.data(),
                                                        paintDirtyRects.size(), &partialPaintRects);
                usedPartialPaint = !partialPaintRects.empty();
                if (usedPartialPaint) paintPartialPasses(c, partialPaintRects);
                else paintAll(c, nullptr);
            } else {
                Canvas& c = surface_->beginFrame(Tok::color(Tk::kColorBgPage));
                paintAll(c, nullptr);
            }
            ++workStats_.framesRendered;
            if (usedPartialPaint) {
                ++workStats_.partialPaintFrames;
                workStats_.partialPassCount += static_cast<uint64_t>(partialPaintRects.size());
            } else {
                ++workStats_.fullPaintFrames;
            }
            // 等不等 vsync 由节流方式决定：系统模态循环（拖拽缩放）与开帧率上限时都不能等，
            // 否则"帧间隔 + 垂直同步"叠加会把实际帧率压到上限以下
            // 一个 tick 里只有第一个提交的窗口等垂直同步：否则 N 个窗口叠加 N 次等待（06 §5）
            const bool waitVsync = !window_->inModalLoop() && platform_->targetFps() <= 0 &&
                                   platform_->claimVsyncBarrier();
            const PresentResult presented = surface_->presentFrame(waitVsync);
            if (presented != PresentResult::Occluded && presented != PresentResult::DeviceLost &&
                !firstFrameNotified_) {
                firstFrameNotified_ = true;
                if (window_) window_->notifyFirstFramePresented();
            }
            if (presented == PresentResult::Occluded) {
                // 锁屏/全屏遮挡：保留 dirtyPaint 并退避 100ms 探测，解除遮挡后立即重绘呈现
                presentOccluded = true;
                presentOccluded_ = true;
                composer_.dirtyPaint = true;
                composer_.paintDirtyFull = true;
                if (window_) window_->requestFrameAt(0.1);
            } else if (presented == PresentResult::DeviceLost) {
                // 设备丢失：重建后全窗重绘；若重建失败则退避重试，避免 100% CPU 死循环（03 §6）
                presentOccluded_ = false;
                surfaceDpi_ = 0.f;   // 让 applySurfaceSize 真正重建而不是被缓存挡回
                if (applySurfaceSize()) {
                    markLayoutDirty();
                    markPaintDirty();
                } else {
                    composer_.dirtyPaint = true;
                    composer_.paintDirtyFull = true;
                    if (window_) window_->requestFrameAt(0.1);
                }
            } else {
                presentOccluded_ = false;
            }
            ++frameCount_;
            lastPaintMs_ = animationNowMs();
            trimPending_ = true;
        }
    }

    // 布局检查器：EL_DUMP_TREE=1 时把每个窗口的首帧节点树各写一份（10 §4）
    if (kDumpTree && !treeDumped_ && frameCount_ >= 1) {
        treeDumped_ = true;
        char name[64];
        snprintf(name, sizeof(name), "el_tree_%d.txt", window_->id());
        if (FILE* out = fopen(name, "w")) {
            dumpTree(root_, 0, out);
            fclose(out);
        }
    }

    // 帧诊断（EL_TRACE_FRAMES=1）：这一帧跑了哪几个阶段。投递数与帧时由 App 侧补齐
    static const bool kTraceFrame = std::getenv("EL_TRACE_FRAMES") != nullptr;
    if (kTraceFrame) {
        if (usedPartialPaint) {
            if (partialPaintRects.size() == 1) {
                std::fprintf(stderr, "[f] win=%d compose=%d layout=%d paint=%d partial=%.0fx%.0f size=%.0fx%.0f\n",
                             window_->id(), (int)stageCompose, (int)stageLayout, (int)stagePaint,
                             partialPaintRects[0].w, partialPaintRects[0].h, windowSize_.w, windowSize_.h);
            } else {
                double area = 0.0;
                for (const Rect& pr : partialPaintRects) area += static_cast<double>(pr.w) * pr.h;
                const double winArea = std::max(1.0, static_cast<double>(windowSize_.w) * windowSize_.h);
                std::fprintf(stderr, "[f] win=%d compose=%d layout=%d paint=%d partial=%zu(%.1f%%) size=%.0fx%.0f\n",
                             window_->id(), (int)stageCompose, (int)stageLayout, (int)stagePaint,
                             partialPaintRects.size(), area * 100.0 / winArea, windowSize_.w, windowSize_.h);
            }
        } else {
            std::fprintf(stderr, "[f] win=%d compose=%d layout=%d paint=%d size=%.0fx%.0f\n", window_->id(),
                         (int)stageCompose, (int)stageLayout, (int)stagePaint, windowSize_.w,
                         windowSize_.h);
        }
        std::fflush(stderr);
    }

    const double due = nextTimerDueMs();
    if (due >= 0.0) window_->requestFrameAt(std::max(0.0, (due - animationNowMs()) / 1000.0));

    // 帧率统计（1 秒窗口）
    const double now = animationNowMs();
    if (fpsWindow_ == 0.0) fpsWindow_ = now;
    if (now - fpsWindow_ >= 1000.0) {
        fps_ = (float)(frameCount_ * 1000.0 / (now - fpsWindow_));
        frameCount_ = 0;
        fpsWindow_ = now;
    }

    // 无障碍：焦点与结构变化只在帧末上报一次（19 §5）
    emitA11yChanges();

    // 本轮结束后若仍有脏标记（绘制期自续帧、输入导致的标脏），向平台再要一帧；
    // 否则若此前有绘制发生，在静止 3.5 秒后单次触发可回收图形缓存裁剪（不唤醒重绘、零轮询）
    if (takeFrameRequest()) {
        if (!presentOccluded) {
            ++workStats_.frameRequests;
            window_->requestFrame();
        }
    } else if (!presentOccluded && trimPending_ && surface_) {
        constexpr double kIdleTrimDelayMs = 3500.0;
        const double elapsed = animationNowMs() - lastPaintMs_;
        if (elapsed >= kIdleTrimDelayMs) {
            trimCaches(false);
        } else {
            window_->requestFrameAt((kIdleTrimDelayMs - elapsed) / 1000.0);
        }
    }
}

void View::advanceTransitions(double nowMs) {
    // 帧率无关过渡时钟：空闲结束后归零 lastTransitionMs_，避免静置唤醒首帧吃到 48ms 上限跳变
    const float dt = lastTransitionMs_ > 0.0
                         ? static_cast<float>(std::clamp(nowMs - lastTransitionMs_, 1.0, 48.0))
                         : 16.f;

    bool running = false;
    bool anyScrolled = false;
    double soonestWakeMs = -1.0;
    std::vector<std::pair<std::function<void(float)>, float>> observedScrolls;

    auto stepScalar = [&](float& val, float target, float tauMs, const Node* dirtyNode, const Rect& dirtyRect,
                          float outset) {
        const float diff = target - val;
        if (std::fabs(diff) <= 0.004f) {
            if (val != target) {
                val = target;
                if (dirtyNode) markNodePaintDirty(*dirtyNode, dirtyRect, outset);
                else markPaintDirty();
            }
            return;
        }
        const float factor = 1.f - std::exp(-dt / tauMs);
        val += diff * factor;
        if (dirtyNode) markNodePaintDirty(*dirtyNode, dirtyRect, outset);
        else markPaintDirty();
        running = true;
    };

    auto walk = [&](auto& self, Node& n) -> void {
#ifdef EL_ENABLE_INSPECTOR
        const uint8_t forcedPseudo = n.debugExt() ? n.debugExt()->forcedPseudoMask : 0;
        const bool disabled = ((n.state | forcedPseudo) & kDisabled) != 0;
        const float wantHover = (!disabled && (n.hovered() || ((n.state | forcedPseudo) & kHover) != 0)) ? 1.f : 0.f;
        const float wantActive = (!disabled && (n.pressed() || ((n.state | forcedPseudo) & kActive) != 0)) ? 1.f : 0.f;
        const float wantFocus = (!disabled && (n.focused() || ((n.state | forcedPseudo) & kFocus) != 0)) ? 1.f : 0.f;
#else
        const bool disabled = (n.state & kDisabled) != 0;
        const float wantHover = (!disabled && (n.hovered() || (n.state & kHover) != 0)) ? 1.f : 0.f;
        const float wantActive = (!disabled && (n.pressed() || (n.state & kActive) != 0)) ? 1.f : 0.f;
        const float wantFocus = (!disabled && (n.focused() || (n.state & kFocus) != 0)) ? 1.f : 0.f;
#endif
        if (nodeInteractionPaintPolicy(n) == InteractionPaintPolicy::Animated) {
            stepScalar(n.hoverT, wantHover, wantHover > n.hoverT ? 34.f : 52.f, &n, n.abs, 16.f);
            stepScalar(n.activeT, wantActive, 24.f, &n, n.abs, 16.f);
            stepScalar(n.focusT, wantFocus, 42.f, &n, n.abs, 16.f);
        } else {
            n.hoverT = wantHover;
            n.activeT = wantActive;
            n.focusT = wantFocus;
        }

        // 步进节点级零重组位姿/透明度/FLIP 轨道（帧间 compose=0、layout=0，仅标脏新旧包围盒）
        if (NodeMotionExt* mot = n.motionExt(); mot && mot->active) {
            markNodePaintDirty(n, n.abs, 24.f);
            bool stillActive = false;
            const float dtSec = dt / 1000.f;
            if (isReducedMotion()) {
                mot->presentedOpacity = mot->targetOpacity;
                mot->presentedTranslate = mot->targetTranslate;
                mot->presentedScaleX = mot->targetScaleX;
                mot->presentedScaleY = mot->targetScaleY;
                mot->presentedRotate = mot->targetRotate;
                mot->velOpacity = mot->velTx = mot->velTy = mot->velSx = mot->velSy = mot->velRot = 0.f;
                mot->flipOffset = {};
                mot->flipVel = {};
                mot->tweenRunning = false;
                mot->flipTweenRunning = false;
            } else if (mot->spec.durationMs > 0) {
                if (mot->tweenRunning) {
                    const float u = std::clamp(
                        static_cast<float>((nowMs - mot->tweenStartMs) / static_cast<double>(mot->spec.durationMs)),
                        0.f, 1.f);
                    const float k = mot->spec.curve.eval(u);
                    mot->presentedOpacity = anim::lerp(mot->startOpacity, mot->targetOpacity, k);
                    mot->presentedTranslate = anim::lerp(mot->startTranslate, mot->targetTranslate, k);
                    mot->presentedScaleX = anim::lerp(mot->startScaleX, mot->targetScaleX, k);
                    mot->presentedScaleY = anim::lerp(mot->startScaleY, mot->targetScaleY, k);
                    mot->presentedRotate = anim::lerp(mot->startRotate, mot->targetRotate, k);
                    if (u >= 1.f) mot->tweenRunning = false;
                    else stillActive = true;
                }
                if (mot->flipTweenRunning) {
                    const float u = std::clamp(
                        static_cast<float>((nowMs - mot->flipStartMs) / static_cast<double>(mot->spec.durationMs)),
                        0.f, 1.f);
                    const float k = mot->spec.curve.eval(u);
                    mot->flipOffset = anim::lerp(mot->flipStart, Point{ 0.f, 0.f }, k);
                    if (u >= 1.f) {
                        mot->flipOffset = {};
                        mot->flipTweenRunning = false;
                    } else {
                        stillActive = true;
                    }
                }
            } else {
                auto stepSpring = [&](float& val, float& vel, float target, float restScale) {
                    SpringSpec sp = mot->spec.spring;
                    sp.restDelta *= restScale;
                    sp.restVelocity *= restScale;
                    SpringState st{ val, vel };
                    const bool moving = st.step(target, sp, dtSec);
                    val = st.value;
                    vel = st.velocity;
                    if (moving) stillActive = true;
                };
                if (mot->spec.mask & kTransOpacity) {
                    stepSpring(mot->presentedOpacity, mot->velOpacity, mot->targetOpacity, 1.f);
                }
                if (mot->spec.mask & kTransTransform) {
                    stepSpring(mot->presentedTranslate.x, mot->velTx, mot->targetTranslate.x, 120.f);
                    stepSpring(mot->presentedTranslate.y, mot->velTy, mot->targetTranslate.y, 120.f);
                    stepSpring(mot->presentedScaleX, mot->velSx, mot->targetScaleX, 1.f);
                    stepSpring(mot->presentedScaleY, mot->velSy, mot->targetScaleY, 1.f);
                    stepSpring(mot->presentedRotate, mot->velRot, mot->targetRotate, 60.f);
                }
                if (mot->spec.mask & kTransPosition) {
                    stepSpring(mot->flipOffset.x, mot->flipVel.x, 0.f, 120.f);
                    stepSpring(mot->flipOffset.y, mot->flipVel.y, 0.f, 120.f);
                }
            }
            mot->active = stillActive;
            markNodePaintDirty(n, n.abs, 24.f);
            if (stillActive) running = true;
        }

        if (n.layout == LayoutKind::Scroll) {
            if (ScrollExt* sc = n.scrollExt()) {
                bool nodeScrolled = false;
                const float dtSec = dt / 1000.f;
                // 非受控容器平滑滚动：临界阻尼弹簧按真实 dt 追随目标偏移（纵轴/主轴）
                if (sc->animating && sc->spec.offset < 0.f) {
                    const float prevOffset = sc->offset;
                    const bool vertical = sc->spec.bothAxes || sc->spec.axis == Orientation::Vertical;
                    const float vp = vertical ? std::max(0.f, n.abs.h - n.mod.pad.vertical() - sc->reservedGutterH)
                                              : std::max(0.f, n.abs.w - n.mod.pad.horizontal() - sc->reservedGutterV);
                    const float maxOffset = std::max(0.f, sc->spec.contentExtent - vp);
                    sc->animating = stepSmoothScroll(sc->offset, sc->velocity, sc->target, maxOffset, dtSec);
                    if (sc->animating) running = true;
                    nodeScrolled = true;
                    if (sc->offset != prevOffset && sc->spec.onOffsetObserved) {
                        observedScrolls.emplace_back(sc->spec.onOffsetObserved, sc->offset);
                    }
                }
                // 双轴横向平滑滚动
                if (sc->spec.bothAxes && sc->animatingX && sc->spec.offsetX < 0.f) {
                    const float vpX = std::max(0.f, n.abs.w - n.mod.pad.horizontal() - sc->reservedGutterV);
                    const float maxOffsetX = std::max(0.f, sc->spec.contentExtentX - vpX);
                    sc->animatingX = stepSmoothScroll(sc->offsetX, sc->velocityX, sc->targetX, maxOffsetX, dtSec);
                    if (sc->animatingX) running = true;
                    nodeScrolled = true;
                }
                if (nodeScrolled) {
                    computeAbs(n, Point{ n.abs.x - n.frame.x, n.abs.y - n.frame.y });
                    anyScrolled = true;
                    markNodePaintDirty(n, n.abs, 8.f);
                }
                // 滚动条自动淡入淡出与悬停/拖拽宽窄过渡
                auto stepBarFade = [&](const Rect& track, const Rect& thumb, bool hovered, bool dragging, bool anim,
                                       double lastActiveMs, float& hoverT, float& visibleT) {
                    if (thumb.w <= 0.f) return;
                    const Rect barRect = (track.w > 0.f && track.h > 0.f) ? track : thumb;
                    const bool active = hovered || dragging;
                    stepScalar(hoverT, active ? 1.f : 0.f, active ? 32.f : 55.f, &n, barRect, 6.f);
                    const double elapsed = nowMs - lastActiveMs;
                    const bool keepVisible = active || anim || (elapsed >= 0.0 && elapsed < 900.0);
                    stepScalar(visibleT, keepVisible ? 1.f : 0.f, keepVisible ? 36.f : 180.f, &n, barRect, 6.f);
                    if (keepVisible && !active && !anim) {
                        const double remain = 900.0 - elapsed;
                        if (remain > 0.0 && (soonestWakeMs < 0.0 || remain < soonestWakeMs)) soonestWakeMs = remain;
                    }
                };
                stepBarFade(sc->track, sc->thumb, sc->barHovered, sc->barDragging, sc->animating, sc->barLastActiveMs,
                            sc->barHoverT, sc->barVisibleT);
                if (sc->spec.bothAxes) {
                    stepBarFade(sc->trackX, sc->thumbX, sc->barHoveredX, sc->barDraggingX, sc->animatingX,
                                sc->barLastActiveMsX, sc->barHoverTX, sc->barVisibleTX);
                }
            }
        }
        for (auto& c : n.children) self(self, *c);
    };

    walk(walk, root_);
    for (auto& ov : overlays_) walk(walk, *ov);
    if (anyScrolled) {
        if (!overlays_.empty()) layoutOverlays();
        // 平滑滚动改变子节点视口位置后同步刷新悬停目标，避免已滚走的列表行继续持有 hover 或延时弹框
        if (mouse_.x >= 0.f && mouse_.y >= 0.f) updateHover(mouse_);
        if (!overlays_.empty() || !nativeSurfaces_.empty() || hasVisibleRootFocusRing()) {
            // 含浮层、原生子窗口或根绘制键盘焦点环时滚动需整窗同步遮挡与几何
            markPaintDirty();
        }
    }
    // 遍历与布局同步完成后再按值副本安全回调滚动观察者，防重入且绝不自动强制重组
    for (auto& [cb, offset] : observedScrolls) {
        if (!cb) continue;
        try {
            cb(offset);
        } catch (const std::exception& ex) {
            logMessage(LogLevel::Error, "core ", "scroll observe callback threw: %s", ex.what());
        } catch (...) {
            logMessage(LogLevel::Error, "core ", "scroll observe callback threw unknown exception");
        }
    }

    // 统一焦点环淡入动画（切到新节点时从 0 重起）
    if (focused_ != focusRingNode_) {
        focusRingNode_ = focused_;
        focusRingT_ = 0.f;
    }
    const bool showRing = hasVisibleRootFocusRing();
    const float ringOutset = std::max(12.f, Tok::number(Tk::kFocusRingWidth) + 4.f);
    if (!showRing) {
        // 焦环不可见时直接归零，避免触发约 250ms 的无效隐形衰减帧
        if (focusRingT_ > 0.f) {
            focusRingT_ = 0.f;
            if (focused_) markNodePaintDirty(*focused_, focused_->abs, ringOutset);
            else markPaintDirty();
        }
    } else {
        stepScalar(focusRingT_, 1.f, 45.f, focused_, focused_->abs, ringOutset);
    }

    if (running) {
        lastTransitionMs_ = nowMs;
        if (window_) window_->requestFrame();
    } else {
        lastTransitionMs_ = 0.0;
        if (soonestWakeMs > 0.0 && window_) window_->requestFrameAt(soonestWakeMs / 1000.0);
    }
}

bool View::hasVisibleRootFocusRing() const {
    return focused_ && focused_->focusVisible() && !focused_->customFocusRing() &&
           Tok::number(Tk::kFocusRingWidth) > 0.f;
}

void View::updateCaretBlink() {
    if (focused_ && focused_->textInput() && focused_->autoCaretBlink() && windowActive_) {
        const double now = animationNowMs();
        if (caretResetMs_ == 0.0) caretResetMs_ = now;
        // 梯形柔和呼吸：亮 460ms → 柔淡出 140ms → 暗 280ms → 柔淡入 140ms（稳态平台期休眠不唤醒）
        constexpr double kHoldOn = 460.0;
        constexpr double kFadeOut = 140.0;
        constexpr double kHoldOff = 280.0;
        constexpr double kFadeIn = 140.0;
        constexpr double kPeriod = kHoldOn + kFadeOut + kHoldOff + kFadeIn;
        const double phase = std::fmod(std::max(0.0, now - caretResetMs_), kPeriod);

        float nextAlpha = 1.f;
        double wakeSec = 0.0;
        if (phase < kHoldOn) {
            nextAlpha = 1.f;
            wakeSec = std::max(0.01, (kHoldOn - phase) / 1000.0);
        } else if (phase < kHoldOn + kFadeOut) {
            const float u = static_cast<float>((phase - kHoldOn) / kFadeOut);
            nextAlpha = 1.f - ease(Easing::EaseInOut, u);
            wakeSec = 1.0 / 45.0;
        } else if (phase < kHoldOn + kFadeOut + kHoldOff) {
            nextAlpha = 0.f;
            wakeSec = std::max(0.01, (kHoldOn + kFadeOut + kHoldOff - phase) / 1000.0);
        } else {
            const float u = static_cast<float>((phase - (kHoldOn + kFadeOut + kHoldOff)) / kFadeIn);
            nextAlpha = ease(Easing::EaseInOut, u);
            wakeSec = 1.0 / 45.0;
        }
        if (std::fabs(nextAlpha - caretAlpha_) > 0.01f) {
            caretAlpha_ = nextAlpha;
            caretVisible_ = caretAlpha_ > 0.05f;
            // 光标呼吸仅标脏当前输入框可见局部区域（滚出视口时自动跳过）
            markNodePaintDirty(*focused_, focused_->abs, 6.f);
        }
        if (window_) window_->requestFrameAt(wakeSec);
    } else {
        caretVisible_ = true;
        caretAlpha_ = 1.f;
        caretResetMs_ = 0.0;
        caretNextToggle_ = 0.0;
    }
}

bool View::hasActiveOverlayIntersecting(const Rect& dipRect, int afterOverlayIndex) const {
    if (dipRect.w <= 0.f || dipRect.h <= 0.f) return false;
    const float r1 = dipRect.x + dipRect.w;
    const float b1 = dipRect.y + dipRect.h;
    const int baseIdx = (afterOverlayIndex == -2) ? paintingOverlayIndex_ : afterOverlayIndex;
    const size_t startIdx = baseIdx >= 0 ? static_cast<size_t>(baseIdx + 1) : 0;
    for (size_t i = startIdx; i < overlays_.size(); ++i) {
        const auto& ov = overlays_[i];
        if (!ov || !ov->visible() || ov->overlayAnchorHidden()) continue;
        if ((ov->mod.set & kModOpacity) != 0 && ov->mod.opacityValue <= 0.002f) continue;
        // 模态遮罩覆盖整个视口，必然阻挡位于其下的原生子窗口
        const OverlayExt* ovExt = ov->overlayExt();
        if (ov->modal() || (ovExt && ovExt->spec.modal)) return true;
        const Rect& ob = ov->abs;
        if (ob.w <= 0.f || ob.h <= 0.f) continue;
        if (ob.x < r1 && (ob.x + ob.w) > dipRect.x && ob.y < b1 && (ob.y + ob.h) > dipRect.y) {
            return true;
        }
    }
    return false;
}

Rect View::mapPaintRectToWindow(const Rect& localDipRect) const {
    const Point p0 = paintWorldTransform_.transformPoint({ localDipRect.x, localDipRect.y });
    const Point p1 = paintWorldTransform_.transformPoint({ localDipRect.right(), localDipRect.y });
    const Point p2 = paintWorldTransform_.transformPoint({ localDipRect.right(), localDipRect.bottom() });
    const Point p3 = paintWorldTransform_.transformPoint({ localDipRect.x, localDipRect.bottom() });
    const float x0 = std::min({ p0.x, p1.x, p2.x, p3.x });
    const float y0 = std::min({ p0.y, p1.y, p2.y, p3.y });
    const float x1 = std::max({ p0.x, p1.x, p2.x, p3.x });
    const float y1 = std::max({ p0.y, p1.y, p2.y, p3.y });
    return Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
}

void View::registerPaintOccluder(const Rect& windowDipRect) {
    if (windowDipRect.w > 0.f && windowDipRect.h > 0.f) {
        paintOccluders_.push_back(windowDipRect);
    }
}

bool View::hasPaintOccluderIntersecting(const Rect& windowDipRect, size_t sinceIndex, int afterOverlayIndex) const {
    if (windowDipRect.w <= 0.f || windowDipRect.h <= 0.f) return false;
    if (hasActiveOverlayIntersecting(windowDipRect, afterOverlayIndex)) return true;
    const float r1 = windowDipRect.x + windowDipRect.w;
    const float b1 = windowDipRect.y + windowDipRect.h;
    for (size_t i = sinceIndex; i < paintOccluders_.size(); ++i) {
        const Rect& ob = paintOccluders_[i];
        if (ob.x < r1 && (ob.x + ob.w) > windowDipRect.x && ob.y < b1 && (ob.y + ob.h) > windowDipRect.y) {
            return true;
        }
    }
    return false;
}

uint64_t View::registerNativeSurfaceSync(std::function<void(uint64_t)> fn) {
    const uint64_t id = nextNativeSurfaceId_++;
    nativeSurfaces_.push_back(NativeSurfaceEntry{ id, std::move(fn) });
    return id;
}

void View::unregisterNativeSurfaceSync(uint64_t id) {
    if (id == 0) return;
    for (auto it = nativeSurfaces_.begin(); it != nativeSurfaces_.end(); ++it) {
        if (it->id == id) {
            nativeSurfaces_.erase(it);
            return;
        }
    }
}

void View::applyNodeTransform(Node& node, Point translate, float scaleX, float scaleY,
                              float originX, float originY, float rotationDeg) {
    auto markAreaDirty = [&]() -> bool {
        if (!node.abs.empty()) {
            markNodePaintDirty(node, node.abs, 4.f);
            return true;
        }
        if (node.parent && !node.parent->abs.empty()) {
            markNodePaintDirty(*node.parent, node.parent->abs, 4.f);
            return true;
        }
        return false;
    };
    const bool hadBefore = markAreaDirty();
    node.mod.translateOffset = translate;
    node.mod.scaleFactor = scaleX;
    node.mod.scaleFactorY = scaleY;
    node.mod.originX = originX;
    node.mod.originY = originY;
    node.mod.rotationDeg = rotationDeg;
    node.mod.set |= kModTransform;
    const bool hadAfter = markAreaDirty();
    if (!hadBefore && !hadAfter) markPaintDirty();
    if (!overlays_.empty()) layoutOverlays();
}

}  // namespace el::detail

namespace el {
namespace {

// NodeRef 里存的是单调元素 id：跨帧与跳过 MemoScope 均不碰撞，节点销毁后返回空
detail::Node* nodeById(NodeRef ref) {
    if (!ref.valid()) return nullptr;
    detail::View* view = detail::currentViewOrNull();
    if (!view) return nullptr;   // 不在任何窗口的帧/事件里：NodeRef 没有意义
    const auto id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ref.p));
    return view->findNodeByElement(id);
}

}  // namespace

bool nodeRect(NodeRef ref, Rect* out) {
    const detail::Node* node = nodeById(ref);
    if (!node) return false;
    if (out) *out = node->abs;
    return true;
}

bool nodeWindowRect(NodeRef ref, Rect* out) {
    const detail::Node* node = nodeById(ref);
    if (!node) return false;
    if (out) *out = detail::nodeLocalToWindowRect(*node, { 0.f, 0.f, node->abs.w, node->abs.h });
    return true;
}

bool setNodeTransform(NodeRef ref, Point translate, float scaleX, float scaleY,
                      float originX, float originY, float rotationDeg) {
    detail::View* view = detail::currentViewOrNull();
    detail::Node* node = nodeById(ref);
    if (!view || !node) return false;
    view->applyNodeTransform(*node, translate, scaleX, scaleY, originX, originY, rotationDeg);
    return true;
}

Rect setFocusedImeRect(const Rect& rectInNodeAbs) {
    detail::View* view = detail::currentViewOrNull();
    if (!view || !view->windowOrNull()) return rectInNodeAbs;
    Rect winRect = rectInNodeAbs;
    if (const detail::Node* f = view->focused()) {
        const Rect local{ rectInNodeAbs.x - f->abs.x, rectInNodeAbs.y - f->abs.y,
                          rectInNodeAbs.w, rectInNodeAbs.h };
        winRect = detail::nodeLocalToWindowRect(*f, local);
    }
    view->window().setImeCompositionRect(winRect);
    return winRect;
}

void requestFocus(NodeRef ref, bool keyboard) {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return;
    if (detail::Node* node = nodeById(ref)) view->setFocus(node, keyboard);
}

bool focusFirstIn(NodeRef container, bool keyboard) {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return false;
    detail::Node* node = nodeById(container);
    if (!node) return false;
    detail::Node* target = detail::firstFocusableDescendant(*node);
    if (!target) return false;
    view->setFocus(target, keyboard);
    return true;
}

bool scrollNodeIntoView(NodeRef ref, float margin) {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return false;
    detail::Node* node = nodeById(ref);
    if (!node) return false;
    bool moved = false;
    for (detail::Node* p = node->parent; p != nullptr; p = p->parent) {
        if (p->layout != LayoutKind::Scroll) continue;
        const detail::ScrollExt* sc = p->scrollExt();
        if (!sc) continue;
        auto scrollAxis = [&](bool vertical, bool isX) {
            const float padStart = vertical ? p->mod.pad.t : p->mod.pad.l;
            const float padEnd = vertical ? p->mod.pad.b : p->mod.pad.r;
            const float viewStart = (vertical ? p->abs.y : p->abs.x) + padStart;
            const float viewEnd = (vertical ? p->abs.bottom() : p->abs.right()) - padEnd;
            const float itemStart = vertical ? node->abs.y : node->abs.x;
            const float itemEnd = vertical ? node->abs.bottom() : node->abs.right();
            const float cur = isX ? (sc->spec.offsetX >= 0.f ? sc->spec.offsetX : sc->offsetX)
                                  : (sc->spec.offset >= 0.f ? sc->spec.offset : sc->offset);
            float next = cur;
            if (itemStart < viewStart + margin) next += itemStart - viewStart - margin;
            else if (itemEnd > viewEnd - margin) next += itemEnd - viewEnd + margin;
            else return;
            if (isX) view->applyScrollOffsetX(*p, next);
            else view->applyScrollOffset(*p, next);
            moved = true;
        };
        if (sc->spec.bothAxes) {
            scrollAxis(true, false);
            scrollAxis(false, true);
        } else {
            scrollAxis(sc->spec.axis == Orientation::Vertical, false);
        }
    }
    return moved;
}

NodeRef focusedNode() {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return {};
    detail::Node* node = view->focused();
    return node ? NodeRef{ reinterpret_cast<void*>(static_cast<uintptr_t>(node->elementId)) } : NodeRef{};
}

bool isFocusVisible() {
    detail::View* view = detail::currentViewOrNull();
    detail::Node* node = view ? view->focused() : nullptr;
    return node != nullptr && node->focusVisible();
}

uint32_t focusedNodeId() {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return 0;
    detail::Node* node = view->focused();
    return node ? node->a11yId : 0;
}

void requestFocusById(uint32_t id, bool keyboard) {
    if (id == 0) return;
    detail::View* view = detail::currentViewOrNull();
    if (!view) return;
    detail::Node* node = view->findStableNode(id);
    if (!node || !node->focusable() || node->inert()) return;
    for (detail::Node* p = node->parent; p; p = p->parent) {
        if (p->inert()) return;
    }
    view->setFocus(node, keyboard);
}

float nodeScrollOffset(NodeRef ref) {
    const detail::Node* node = nodeById(ref);
    const detail::ScrollExt* sc = node ? node->scrollExt() : nullptr;
    if (!sc) return 0.f;
    return sc->spec.offset >= 0.f ? sc->spec.offset : sc->offset;
}

float nodeScrollMaxOffset(NodeRef ref) {
    const detail::Node* node = nodeById(ref);
    if (!node || node->layout != LayoutKind::Scroll) return 0.f;
    const detail::ScrollExt* sc = node->scrollExt();
    if (!sc) return 0.f;
    const bool vertical = sc->spec.bothAxes || sc->spec.axis == Orientation::Vertical;
    const float vp = vertical ? std::max(0.f, node->abs.h - node->mod.pad.vertical())
                              : std::max(0.f, node->abs.w - node->mod.pad.horizontal());
    return std::max(0.f, sc->spec.contentExtent - vp);
}

void setScrollOffset(NodeRef ref, float offset, bool smooth) {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return;   // NodeRef 只在所属窗口的帧/事件里有效
    if (detail::Node* node = nodeById(ref)) view->applyScrollOffset(*node, offset, smooth);
}

float nodeScrollOffsetX(NodeRef ref) {
    const detail::Node* node = nodeById(ref);
    const detail::ScrollExt* sc = node ? node->scrollExt() : nullptr;
    if (!sc) return 0.f;
    if (sc->spec.bothAxes) return sc->spec.offsetX >= 0.f ? sc->spec.offsetX : sc->offsetX;
    if (sc->spec.axis == Orientation::Horizontal) {
        return sc->spec.offset >= 0.f ? sc->spec.offset : sc->offset;
    }
    return 0.f;
}

void setScrollOffsetX(NodeRef ref, float offset, bool smooth) {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return;
    if (detail::Node* node = nodeById(ref)) {
        if (const detail::ScrollExt* sc = node->scrollExt()) {
            if (sc->spec.bothAxes) view->applyScrollOffsetX(*node, offset, smooth);
            else if (sc->spec.axis == Orientation::Horizontal) view->applyScrollOffset(*node, offset, smooth);
        }
    }
}

void applyThemeMode(bool dark) {
    // 主题是进程级一份：换主题 + 强制抬高代际号（兼容同极性多套暗/亮主题覆写切换），各窗口按分级变化应用
    Theme::Change change = Theme::current().switchMode(dark);
    change.paint = true;
    detail::bumpThemeEpoch(change);
    if (detail::View* view = detail::currentViewOrNull()) view->platform().requestFrame();
}

void trimWindowCaches(bool aggressive) {
    if (detail::View* view = detail::currentViewOrNull()) {
        view->trimCaches(aggressive);
    }
}

bool hasOpenOverlay() {
    detail::View* view = detail::currentViewOrNull();
    return view ? !view->overlays().empty() : false;
}
bool isTextInputFocused() {
    detail::View* view = detail::currentViewOrNull();
    return view && view->focused() && view->focused()->textInput();
}

bool caretVisibleNow() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->caretVisible() : true;
}
float caretAlphaNow() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->caretAlpha() : 1.f;
}
void resetCaretBlink() {
    if (detail::View* view = detail::currentViewOrNull()) view->resetCaretBlink();
}
bool windowIsActive() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->windowActive() : true;
}
bool hasActiveOverlayIntersecting(const Rect& dipRect) {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->hasActiveOverlayIntersecting(dipRect) : false;
}
Rect mapPaintRectToWindow(const Rect& localDipRect) {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->mapPaintRectToWindow(localDipRect) : localDipRect;
}
Rect currentPaintClipRect() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->currentPaintClipRect() : Rect{};
}
int currentPaintOverlayIndex() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->currentPaintOverlayIndex() : -1;
}
size_t currentPaintOccluderCount() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->currentPaintOccluderCount() : 0;
}
void registerPaintOccluder(const Rect& windowDipRect) {
    if (detail::View* view = detail::currentViewOrNull()) view->registerPaintOccluder(windowDipRect);
}
bool hasPaintOccluderIntersecting(const Rect& windowDipRect, size_t sinceIndex, int afterOverlayIndex) {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->hasPaintOccluderIntersecting(windowDipRect, sinceIndex, afterOverlayIndex) : false;
}
uint64_t registerNativeSurfaceSync(std::function<void(uint64_t)> fn) {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->registerNativeSurfaceSync(std::move(fn)) : 0;
}
void unregisterNativeSurfaceSync(uint64_t id) {
    if (detail::View* view = detail::currentViewOrNull()) view->unregisterNativeSurfaceSync(id);
}
uint64_t currentPaintEpoch() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->currentPaintEpoch() : 0;
}
FrameWorkStats currentFrameWorkStats() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->workStats() : FrameWorkStats{};
}
void disableAnimationsForNextFrame() {
    if (detail::View* view = detail::currentViewOrNull()) {
        view->suppressTransitionsForNextFrame();
    }
}
}  // namespace el
