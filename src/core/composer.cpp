// 发射器：槽表、状态、钩子、覆盖层收集与服务注入。
#include "el/core/composer.h"

#include "composer_impl.h"
#include "el/core/animation.h"
#include "el/core/modal_window.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/image.h"
#include "runtime.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

namespace el {

namespace {

void freeSlotStorage(detail::ComposerImpl::Slot& s) {
    if (!s.ptr) return;
    if (s.destroy) s.destroy(s.ptr);
    ::operator delete(s.ptr, std::align_val_t(s.align));
    s.ptr = nullptr;
    s.type = nullptr;
    s.destroy = nullptr;
}

}  // namespace

namespace detail {

namespace {
uint32_t nextComposerViewId() {
    static uint32_t gNextViewId = 1;
    return gNextViewId++;
}
}  // namespace

ComposerImpl::ComposerImpl() : viewId(nextComposerViewId()) {}
ComposerImpl::~ComposerImpl() { reset(); }

namespace {

void pruneDeadGroups(ComposerImpl::SlotGroup& g, uint64_t liveEpoch) {
    if (g.slotIds.size() > g.cursor) g.slotIds.resize(g.cursor);
    bool erasedAny = false;
    for (auto it = g.children.begin(); it != g.children.end();) {
        if ((*it)->aliveEpoch != liveEpoch) {
            it = g.children.erase(it);
            erasedAny = true;
        } else {
            pruneDeadGroups(**it, liveEpoch);
            ++it;
        }
    }
    if (erasedAny) {
        g.childIndex.clear();
        g.childIndexBuilt = false;
    }
}

uint64_t mixHash64(uint64_t h, uint64_t v) {
    return h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
}

uint64_t computeContainerPath(uint64_t parentPath, ComponentKind kind, uint64_t tag, bool keyed) {
    uint64_t h = parentPath ? parentPath : 0x517CC1B727220A95ull;
    h = mixHash64(h, static_cast<uint64_t>(kind));
    h = mixHash64(h, keyed ? 0xA5A5A5A5A5A5A5A5ull : 0x3C3C3C3C3C3C3C3Cull);
    return mixHash64(h, tag);
}

uint64_t overlayGroupId(uint32_t parentCursor, ComponentKind kind, uint64_t pendingKey, bool hasAnchor) {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    h = mixHash64(h, static_cast<uint64_t>(parentCursor));
    h = mixHash64(h, static_cast<uint64_t>(kind));
    h = mixHash64(h, pendingKey);
    h = mixHash64(h, hasAnchor ? 1ull : 0ull);
    return h;
}

uint64_t scopeGroupId(uint32_t parentScopeCursor, ui::MemoCallSite site) {
    uint64_t h = 0x517CC1B727220A95ull;
    h = mixHash64(h, static_cast<uint64_t>(parentScopeCursor + 1u));
    return mixHash64(h, site.id);
}

// 在父保留节点的子列表中认领匹配的元素节点，保证同帧 nodeRect 等几何查询与协调结果一致
Node* claimPreviewChild(Element& parentElem, ComponentKind kind, uint64_t key, uint64_t memoScopeId,
                        uint64_t composeEpoch) {
    Node* parentNode = parentElem.previewNode;
    if (!parentNode) return nullptr;
    auto& list = parentNode->children;
    while (parentElem.previewCursor < list.size() &&
           (!list[parentElem.previewCursor] || list[parentElem.previewCursor]->claimedEpoch == composeEpoch)) {
        ++parentElem.previewCursor;
    }
    if (key != 0) {
        if (parentElem.previewCursor < list.size()) {
            Node* cand = list[parentElem.previewCursor].get();
            if (cand && cand->kind == kind && cand->key == key) {
                cand->claimedEpoch = composeEpoch;
                ++parentElem.previewCursor;
                return cand;
            }
        }
        for (size_t i = 0; i < list.size(); ++i) {
            Node* cand = list[i].get();
            if (cand && cand->claimedEpoch != composeEpoch && cand->kind == kind && cand->key == key) {
                cand->claimedEpoch = composeEpoch;
                return cand;
            }
        }
        return nullptr;
    }
    if (parentElem.previewCursor < list.size()) {
        Node* cand = list[parentElem.previewCursor].get();
        if (cand && cand->key == 0 && cand->memoScopeId == memoScopeId) {
            ++parentElem.previewCursor;
            if (cand->kind == kind) {
                cand->claimedEpoch = composeEpoch;
                return cand;
            }
        }
    }
    return nullptr;
}

Node* claimPreviewOverlay(ComposerImpl& c, ComponentKind kind, uint64_t key) {
    if (!c.previewOverlays) return nullptr;
    auto& list = *c.previewOverlays;
    while (c.previewOverlayCursor < list.size() &&
           (!list[c.previewOverlayCursor] || list[c.previewOverlayCursor]->claimedEpoch == c.composeEpoch)) {
        ++c.previewOverlayCursor;
    }
    if (key != 0) {
        if (c.previewOverlayCursor < list.size()) {
            Node* cand = list[c.previewOverlayCursor].get();
            if (cand && cand->kind == kind && cand->key == key) {
                cand->claimedEpoch = c.composeEpoch;
                ++c.previewOverlayCursor;
                return cand;
            }
        }
        for (size_t i = 0; i < list.size(); ++i) {
            Node* cand = list[i].get();
            if (cand && cand->claimedEpoch != c.composeEpoch && cand->kind == kind && cand->key == key) {
                cand->claimedEpoch = c.composeEpoch;
                return cand;
            }
        }
        return nullptr;
    }
    if (c.previewOverlayCursor < list.size()) {
        Node* cand = list[c.previewOverlayCursor].get();
        if (cand && cand->key == 0 && cand->memoScopeId == 0) {
            ++c.previewOverlayCursor;
            if (cand->kind == kind) {
                cand->claimedEpoch = c.composeEpoch;
                return cand;
            }
        }
    }
    return nullptr;
}

uint64_t resolveDirectMemoScopeId(const ComposerImpl& c, const Element* parentElem) {
    for (size_t i = c.activeMemoScopes.size(); i > 0; --i) {
        const ComposerImpl::SlotGroup* ms = c.activeMemoScopes[i - 1];
        if (ms->scopeContainer == parentElem) return ms->memoScopeId;
    }
    return 0;
}

}  // namespace

void ComposerImpl::reviveSubtreeSlots(SlotGroup& g) {
    g.aliveEpoch = composeEpoch;
    g.cursor = static_cast<uint32_t>(g.slotIds.size());
    for (uint32_t sid : g.slotIds) {
        if (sid < slots.size()) slots[sid].aliveEpoch = composeEpoch;
    }
    for (auto& child : g.children) reviveSubtreeSlots(*child);
}

bool ComposerImpl::isSlotDirtyThisFrame(uint32_t slot) const {
    for (uint32_t s : frameDirtySlots) {
        if (s == slot) return true;
    }
    return false;
}

ComposerImpl::SlotGroup* ComposerImpl::enterChildGroup(const GroupKey& key) {
    SlotGroup* parent = currentGroup ? currentGroup : &rootGroup;
    auto activate = [this, parent](SlotGroup& child) -> SlotGroup* {
        child.aliveEpoch = composeEpoch;
        child.cursor = 0;
        child.scopeCursor = 0;
        child.childCursor = 0;
        child.scopeContainer = nullptr;
        currentGroup = &child;
        return parent;
    };

    // 快路径 1：同序 O(1) 认领（稳定结构与顺序列表零哈希开销）
    if (parent->childCursor < parent->children.size()) {
        SlotGroup& cand = *parent->children[parent->childCursor];
        if (cand.groupKey == key && cand.aliveEpoch != composeEpoch) {
            ++parent->childCursor;
            return activate(cand);
        }
    }

    // 快路径 2：大组（>=16）惰性哈希索引 O(1) 均摊查找；小组直接短线性扫描零堆分配
    if (parent->children.size() >= 16) {
        if (!parent->childIndexBuilt) {
            parent->childIndex.clear();
            parent->childIndex.reserve(parent->children.size());
            for (size_t i = 0; i < parent->children.size(); ++i) {
                parent->childIndex[parent->children[i]->groupKey].indices.push_back(i);
            }
            parent->childIndexBuilt = true;
        }
        auto it = parent->childIndex.find(key);
        if (it != parent->childIndex.end()) {
            ChildBucket& bucket = it->second;
            if (bucket.epoch != composeEpoch) {
                bucket.cursor = 0;
                bucket.epoch = composeEpoch;
            }
            while (bucket.cursor < bucket.indices.size()) {
                const size_t idx = bucket.indices[bucket.cursor++];
                if (idx < parent->children.size() && parent->children[idx]->aliveEpoch != composeEpoch) {
                    return activate(*parent->children[idx]);
                }
            }
        }
    } else {
        for (size_t i = 0; i < parent->children.size(); ++i) {
            SlotGroup& cand = *parent->children[i];
            if (cand.groupKey == key && cand.aliveEpoch != composeEpoch) {
                return activate(cand);
            }
        }
    }

    auto created = std::make_unique<SlotGroup>();
    created->groupKey = key;
    SlotGroup* raw = created.get();
    const size_t newIdx = parent->children.size();
    parent->children.push_back(std::move(created));
    if (parent->childIndexBuilt) {
        ChildBucket& bucket = parent->childIndex[key];
        if (bucket.epoch != composeEpoch) {
            bucket.cursor = bucket.indices.size();
            bucket.epoch = composeEpoch;
        }
        bucket.indices.push_back(newIdx);
        bucket.cursor = bucket.indices.size();
    }
    if (parent->childCursor == newIdx) ++parent->childCursor;
    return activate(*raw);
}

uint32_t ComposerImpl::allocSlotIndex() {
    if (!freeSlots.empty()) {
        const uint32_t idx = freeSlots.back();
        freeSlots.pop_back();
        return idx;
    }
    const uint32_t idx = static_cast<uint32_t>(slots.size());
    slots.emplace_back();
    return idx;
}

void ComposerImpl::beginCompose(Node* retainedRoot, std::vector<std::unique_ptr<Node>>* retainedOverlays) {
    composing = true;
    ++composeEpoch;
    bool wrapped = false;
    if (nextElementId > 0xF0000000u) {
        nextElementId = 1;
        ++memoEpoch;
        wrapped = true;
    }
    frameDirtySlots = std::move(pendingDirtySlots);
    pendingDirtySlots.clear();
    frameFullCompose = fullComposeDirty || frameDirtySlots.empty();
    fullComposeDirty = false;
    ancestorDirty = false;

    pendingKey = 0;
    activeOverlayZ = 0;
    activeOverlayId = 0;
#ifdef EL_ENABLE_INSPECTOR
    currentDebugFile = nullptr;
    currentDebugLine = 0;
    currentDebugTag = nullptr;
    uncountedDepth = 0;
#endif
    memoSkipCount = 0;
    memoRunCount = 0;
    activeMemoScopes.clear();
    poolCursor = 0;
    overlays.clear();

    rootGroup.aliveEpoch = composeEpoch;
    rootGroup.cursor = 0;
    rootGroup.scopeCursor = 0;
    rootGroup.childCursor = 0;
    rootGroup.scopeContainer = nullptr;
    rootGroup.directReadDeps.clear();
    currentGroup = &rootGroup;
    rootElement = allocElement();
    rootElement->kind = ComponentKind::None;
    rootElement->previewNode = wrapped ? nullptr : retainedRoot;
    rootElement->previewCursor = 0;
    rootElement->containerPath = 0;
    rootElement->unkeyedOrdinal = 0;
    previewOverlays = wrapped ? nullptr : retainedOverlays;
    previewOverlayCursor = 0;
    current = rootElement;
}

void ComposerImpl::endCompose() {
    pruneDeadGroups(rootGroup, composeEpoch);
    for (uint32_t i = 0; i < static_cast<uint32_t>(slots.size()); ++i) {
        Slot& s = slots[i];
        if (s.aliveEpoch != composeEpoch && s.ptr) {
            freeSlotStorage(s);
            s.generation++;
            s.version++;
            s.deps.clear();
            freeSlots.push_back(i);
        }
    }
    composing = false;
    current = nullptr;
    currentGroup = nullptr;
    previewOverlays = nullptr;
    previewOverlayCursor = 0;
    activeMemoScopes.clear();
    frameDirtySlots.clear();
    frameFullCompose = true;
    ancestorDirty = false;
    pendingKey = 0;
    activeOverlayZ = 0;
    activeOverlayId = 0;
#ifdef EL_ENABLE_INSPECTOR
    currentDebugFile = nullptr;
    currentDebugLine = 0;
    currentDebugTag = nullptr;
    uncountedDepth = 0;
#endif
    hasPendingSemantics = false;
    pendingSemantics = {};
    for (size_t i = 0; i < poolCursor; ++i) pool[i]->resetForReuse();
    if (pool.size() > 512 && poolCursor * 4 < pool.size()) {
        pool.resize(std::max<size_t>(256, poolCursor * 2));
    }
    poolCursor = 0;
    overlays.clear();
    rootElement = nullptr;
}

void ComposerImpl::abortCompose() {
    composing = false;
    current = nullptr;
    currentGroup = nullptr;
    previewOverlays = nullptr;
    previewOverlayCursor = 0;
    activeMemoScopes.clear();
    frameDirtySlots.clear();
    frameFullCompose = true;
    ancestorDirty = false;
    pendingKey = 0;
    activeOverlayZ = 0;
    activeOverlayId = 0;
#ifdef EL_ENABLE_INSPECTOR
    currentDebugFile = nullptr;
    currentDebugLine = 0;
    currentDebugTag = nullptr;
    uncountedDepth = 0;
#endif
    hasPendingSemantics = false;
    pendingSemantics = {};
    for (size_t i = 0; i < poolCursor; ++i) pool[i]->resetForReuse();
    if (pool.size() > 512 && poolCursor * 4 < pool.size()) {
        pool.resize(std::max<size_t>(256, poolCursor * 2));
    }
    poolCursor = 0;
    overlays.clear();
    rootElement = nullptr;
}

void ComposerImpl::trimElementPool(bool aggressive) {
    if (composing) return;
    if (aggressive) {
        pool.clear();
        pool.shrink_to_fit();
        poolCursor = 0;
    } else if (pool.size() > 256) {
        pool.resize(256);
        pool.shrink_to_fit();
    }
}

void ComposerImpl::reset() {
    for (auto& s : slots) {
        freeSlotStorage(s);
        s.generation++;
        s.version++;
        s.aliveEpoch = 0;
        s.deps.clear();
    }
    slots.clear();
    freeSlots.clear();
    rootGroup = SlotGroup{};
    currentGroup = nullptr;
    previewOverlays = nullptr;
    previewOverlayCursor = 0;
    activeMemoScopes.clear();
    scopeParent.assign(1, 0);
    nextMemoScopeId = 1;
    ++memoEpoch;
    contexts.clear();
    pool.clear();
    pool.shrink_to_fit();
    poolCursor = 0;
    overlays.clear();
    rootElement = nullptr;
    current = nullptr;
    pendingKey = 0;
    activeOverlayZ = 0;
    activeOverlayId = 0;
    hasPendingSemantics = false;
    pendingSemantics = {};
    composing = false;
    fullComposeDirty = true;
    frameFullCompose = true;
    ancestorDirty = false;
    pendingDirtySlots.clear();
    frameDirtySlots.clear();
}

Element* ComposerImpl::allocElement(uint32_t existingId) {
    Element* e = nullptr;
    if (poolCursor < pool.size()) {
        e = pool[poolCursor++].get();
    } else {
        pool.push_back(std::make_unique<Element>());
        e = pool.back().get();
        ++poolCursor;
    }
    e->id = existingId != 0 ? existingId : nextElementId++;
    return e;
}

void ComposerImpl::attach(Element* e) {
    e->parent = current;
    current->children.push_back(e);
}

ComposerImpl* composerOrNull() {
    View* view = currentViewOrNull();
    return view != nullptr ? &view->composer() : nullptr;
}

bool isComposing() {
    ComposerImpl* c = composerOrNull();
    return c != nullptr && c->composing;
}

void markComposeDirty() {
    ComposerImpl* c = composerOrNull();
    if (c == nullptr) return;
    c->dirtyCompose = true;
    c->dirtyLayout = true;
    c->dirtyPaint = true;
    c->paintDirtyFull = true;
    c->paintDirtyRects.clear();
    c->frameRequested = true;
    c->fullComposeDirty = true;
}

void markComposeDirtyDeferred() {
    ComposerImpl* c = composerOrNull();
    if (c == nullptr) return;
    c->dirtyCompose = true;
    c->dirtyLayout = true;
    c->dirtyPaint = true;
    c->paintDirtyFull = true;
    c->paintDirtyRects.clear();
    c->fullComposeDirty = true;
}

void markComposePaintOnlyDeferred() {
    ComposerImpl* c = composerOrNull();
    if (c == nullptr) return;
    c->dirtyCompose = true;
    c->dirtyPaint = true;
    c->paintDirtyFull = true;
    c->paintDirtyRects.clear();
    c->fullComposeDirty = true;
}

void markLayoutDirty() {
    ComposerImpl* c = composerOrNull();
    if (c == nullptr) return;
    c->dirtyLayout = true;
    c->dirtyPaint = true;
    c->paintDirtyFull = true;
    c->paintDirtyRects.clear();
    c->frameRequested = true;
}

void markPaintDirty() {
    ComposerImpl* c = composerOrNull();
    if (c == nullptr) return;
    c->dirtyPaint = true;
    c->paintDirtyFull = true;
    c->paintDirtyRects.clear();
    c->frameRequested = true;
}

void addDirtyRect(std::vector<Rect>& rects, const Rect& windowDipRect) {
    if (windowDipRect.w <= 0.f || windowDipRect.h <= 0.f) return;
    // 合并相交、邻近或合并浪费面积极小的脏区，同时保持远端对角局部动画互相独立
    constexpr size_t kMaxDirtyRects = 8;
    constexpr float kTouchMargin = 2.f;
    constexpr float kMergeWasteMax = 1024.f;
    auto rectArea = [](const Rect& r) -> float { return r.w * r.h; };
    auto rectUnion = [](const Rect& a, const Rect& b) -> Rect {
        const float x0 = std::min(a.x, b.x);
        const float y0 = std::min(a.y, b.y);
        const float x1 = std::max(a.right(), b.right());
        const float y1 = std::max(a.bottom(), b.bottom());
        return Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
    };
    auto nearOrOverlap = [](const Rect& a, const Rect& b) -> bool {
        return a.x <= b.right() + kTouchMargin && b.x <= a.right() + kTouchMargin &&
               a.y <= b.bottom() + kTouchMargin && b.y <= a.bottom() + kTouchMargin;
    };

    Rect cur = windowDipRect;
    bool merged = true;
    while (merged) {
        merged = false;
        for (size_t i = 0; i < rects.size(); ++i) {
            const Rect u = rectUnion(rects[i], cur);
            const float waste = rectArea(u) - rectArea(rects[i]) - rectArea(cur);
            if (nearOrOverlap(rects[i], cur) || waste <= kMergeWasteMax) {
                cur = u;
                rects.erase(rects.begin() + static_cast<std::ptrdiff_t>(i));
                merged = true;
                break;
            }
        }
    }
    rects.push_back(cur);

    // 超出脏矩形上限时贪心合并浪费面积最小的一对，并执行固定点消交确保输出严格互不相交
    while (rects.size() > kMaxDirtyRects) {
        size_t bestI = 0;
        size_t bestJ = 1;
        float bestWaste = kInfinity;
        for (size_t i = 0; i < rects.size(); ++i) {
            for (size_t j = i + 1; j < rects.size(); ++j) {
                const Rect u = rectUnion(rects[i], rects[j]);
                const float waste = rectArea(u) - rectArea(rects[i]) - rectArea(rects[j]);
                if (waste < bestWaste) {
                    bestWaste = waste;
                    bestI = i;
                    bestJ = j;
                }
            }
        }
        Rect mergedRect = rectUnion(rects[bestI], rects[bestJ]);
        rects.erase(rects.begin() + static_cast<std::ptrdiff_t>(bestJ));
        rects.erase(rects.begin() + static_cast<std::ptrdiff_t>(bestI));
        bool recheck = true;
        while (recheck) {
            recheck = false;
            for (size_t i = 0; i < rects.size(); ++i) {
                if (nearOrOverlap(rects[i], mergedRect)) {
                    mergedRect = rectUnion(rects[i], mergedRect);
                    rects.erase(rects.begin() + static_cast<std::ptrdiff_t>(i));
                    recheck = true;
                    break;
                }
            }
        }
        rects.push_back(mergedRect);
    }
}

void markPaintDirtyRect(const Rect& windowDipRect) {
    ComposerImpl* c = composerOrNull();
    if (c == nullptr || windowDipRect.w <= 0.f || windowDipRect.h <= 0.f) return;
    c->dirtyPaint = true;
    c->frameRequested = true;
    if (c->paintDirtyFull) return;
    addDirtyRect(c->paintDirtyRects, windowDipRect);
}

bool takeComposeDirty() {
    ComposerImpl* c = composerOrNull();
    return c != nullptr && std::exchange(c->dirtyCompose, false);
}
bool takeLayoutDirty() {
    ComposerImpl* c = composerOrNull();
    return c != nullptr && std::exchange(c->dirtyLayout, false);
}
bool takePaintDirty() {
    bool full = false;
    std::vector<Rect> rects;
    return takePaintDirtyRegion(&full, &rects);
}
bool takePaintDirtyRegion(bool* outFull, std::vector<Rect>* outRects) {
    ComposerImpl* c = composerOrNull();
    if (c == nullptr || !std::exchange(c->dirtyPaint, false)) {
        if (outFull) *outFull = false;
        if (outRects) outRects->clear();
        return false;
    }
    const bool full = c->paintDirtyFull || c->paintDirtyRects.empty();
    if (outFull) *outFull = full;
    if (outRects) {
        if (full) outRects->clear();
        else *outRects = std::move(c->paintDirtyRects);
    }
    c->paintDirtyFull = false;
    c->paintDirtyRects.clear();
    return true;
}
void requestNextFrame() {
    if (ComposerImpl* c = composerOrNull()) c->frameRequested = true;
}
bool takeFrameRequest() {
    ComposerImpl* c = composerOrNull();
    return c != nullptr && std::exchange(c->frameRequested, false);
}

}  // namespace detail

// ---------------- 服务与帧请求（公开） ----------------
void requestRedraw() { detail::markPaintDirty(); }
void requestPaintFrame() {
    // 节点绘制或事件回调内调用时仅标脏该节点经变换与滚动裁剪后的局部矩形，避免整窗重绘
    if (detail::View* view = detail::currentViewOrNull()) {
        if (view->hasCurrentPaintNodeBounds()) {
            detail::markPaintDirtyRect(view->currentPaintNodeBounds());
            return;
        }
        if (const detail::Node* evNode = view->currentEventNode()) {
            view->markNodePaintDirty(*evNode, evNode->abs, 8.f);
            return;
        }
    }
    detail::markPaintDirty();
}
void requestPaintRect(const Rect& windowDipRect) { detail::markPaintDirtyRect(windowDipRect); }
void requestLayout() { detail::markLayoutDirty(); }
void requestCompose() { detail::markComposeDirty(); }

WindowPostToken currentWindowPostToken() {
    detail::View* view = detail::currentViewOrNull();
    return view ? WindowPostToken{ view->postChannel() } : WindowPostToken{};
}

bool postToWindow(const WindowPostToken& token, Slot fn, PostScope scope) {
    if (!fn) return false;
    auto ch = token.channel.lock();
    return ch ? ch->enqueue(std::move(fn), scope) : false;
}

void scheduleRedrawTick(double minIntervalMs) {
    detail::View* view = detail::currentViewOrNull();
    if (!view) return;
    if (!view->takeTickSlot(animationNowMs(), minIntervalMs)) return;
    postDelayed(minIntervalMs / 1000.0, [] { requestRedraw(); });
}

void postDelayed(double seconds, std::function<void()> fn) {
    detail::currentView().postTimer(animationNowMs() + seconds * 1000.0, std::move(fn));
    if (Window* w = currentWindow()) w->requestFrameAt(seconds);
}

void detail::postAfterLayout(std::function<void()> fn) {
    currentView().postAfterLayout(std::move(fn));
}

void detail::requestSameFrameSettle() {
    if (View* v = currentViewOrNull()) v->requestSameFrameSettle();
}

TextShaper& shaper() {
    EL_ASSERT(detail::currentViewOrNull() != nullptr);
    return detail::currentView().surface().shaper();
}
Platform& platform() {
    EL_ASSERT(detail::currentViewOrNull() != nullptr);
    return detail::currentView().platform();
}
ImageStore& images() {
    EL_ASSERT(detail::currentViewOrNull() != nullptr);
    return detail::currentView().surface().images();
}
ImageStore* imagesOrNull() {
    detail::View* view = detail::currentViewOrNull();
    return view ? &view->surface().images() : nullptr;
}
TextShaper* shaperOrNull() {
    detail::View* view = detail::currentViewOrNull();
    return view ? &view->surface().shaper() : nullptr;
}
Platform* platformOrNull() {
    detail::View* view = detail::currentViewOrNull();
    return view ? &view->platform() : nullptr;
}
Window& window() {
    EL_ASSERT(detail::currentViewOrNull() != nullptr);
    return detail::currentView().window();
}
Window* currentWindow() {
    detail::View* view = detail::currentViewOrNull();
    return view ? view->windowOrNull() : nullptr;
}

Surface* currentSurfaceOrNull() {
    detail::View* view = detail::currentViewOrNull();
    return view ? &view->surface() : nullptr;
}

void moveFocusInCurrentView(int direction) {
    if (detail::View* view = detail::currentViewOrNull()) {
        view->moveFocus(direction >= 0 ? 1 : -1);
    }
}

void dispatchKeyInCurrentView(int vk, bool ctrl, bool shift, bool alt) {
    if (detail::View* view = detail::currentViewOrNull()) {
        InputEvent kd{};
        kd.type = InputType::KeyDown;
        kd.vk = vk;
        kd.ctrl = ctrl;
        kd.shift = shift;
        kd.alt = alt;
        view->onInput(kd);
        InputEvent ku = kd;
        ku.type = InputType::KeyUp;
        view->onInput(ku);
    }
}

// ---------------- 文本工具 ----------------
Size measureText(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) {
    if (text.empty()) return { 0.f, font.size };
    const TextMetrics m = shaper().measure(text, font, wrap ? maxWidth : kInfinity, wrap);
    return { m.width, m.height };
}

void paintText(Canvas& c, const std::wstring& text, const FontSpec& font, const Rect& rect, Color color,
               Align align, bool wrap, bool ellipsis) {
    if (text.empty() || rect.w <= 0.f) return;
    const float layoutWidth = (wrap || ellipsis) ? (rect.w + 0.5f) : kInfinity;
    const TextLayout* layout = shaper().layout(text, font, layoutWidth, wrap, ellipsis);
    if (!layout) return;
    float x = rect.x;
    if (align == Align::Center) x = rect.x + (rect.w - layout->width()) * 0.5f;
    else if (align == Align::End) x = rect.right() - layout->width();
    // 单行文本在紧凑容器内即使行高略大于 rect.h 也保持垂直居中；多行文本溢出时保持顶对齐
    const bool centerV = (layout->height() < rect.h) || (rect.h > 0.f && layout->lineCount() <= 1);
    const float y = rect.y + (centerV ? (rect.h - layout->height()) * 0.5f : 0.f);
    c.drawText(*layout, { x, y }, color);
}

// ---------------- 发射 ----------------
static int gTraceDepth = 0;

NodeRef Emit(const EmitSpec& spec, Modifier m, Slot content) {
    detail::ComposerImpl& c = detail::currentComposer();
    EL_ASSERT(c.composing && c.current != nullptr);
    if (!c.composing || !c.current) return NodeRef{};

    const uint64_t key = c.pendingKey;
    c.pendingKey = 0;
    const uint64_t memoScopeId = detail::resolveDirectMemoScopeId(c, c.current);
    detail::Node* matched = detail::claimPreviewChild(*c.current, spec.kind, key, memoScopeId, c.composeEpoch);
    detail::Element* e = c.allocElement(matched ? matched->elementId : 0);
    e->previewNode = matched;
    e->previewCursor = 0;
    e->memoScopeId = memoScopeId;
#ifdef EL_ENABLE_INSPECTOR
    e->debugFile = c.currentDebugFile;
    e->debugLine = c.currentDebugLine;
    e->debugTag = c.currentDebugTag;
    e->uncounted = (c.uncountedDepth > 0);
#endif
    // 带显式 key 的子元素不推进父节点的 unkeyedOrdinal，避免动态列表增删项污染列表下方固定容器路径
    if (key != 0) {
        e->containerPath = detail::computeContainerPath(c.current->containerPath, spec.kind, key, true);
    } else {
        const uint32_t ord = c.current->unkeyedOrdinal++;
        e->containerPath = detail::computeContainerPath(c.current->containerPath, spec.kind, ord, false);
    }
    e->unkeyedOrdinal = 0;

    static const bool kTrace = std::getenv("EL_TRACE_COMPOSE") != nullptr;
    struct CurrentGuard {
        detail::ComposerImpl& c;
        detail::Element* saved;
        bool trace;
        ~CurrentGuard() {
            c.current = saved;
            if (trace) --gTraceDepth;
        }
    };
    if (kTrace) {
        fprintf(stderr, "[c] %*skind=%d layout=%d\n", gTraceDepth * 2, "", (int)spec.kind, (int)spec.layout);
        ++gTraceDepth;
    }
    e->kind = spec.kind;
    e->key = key;
    e->mod = m;
    e->spec = spec;
    if (spec.semantics) {
        e->hasSemantics = true;
        e->semantics = *spec.semantics;
        e->spec.semantics = nullptr;
    }
    if (c.hasPendingSemantics) {
        e->hasSemantics = true;
        c.pendingSemantics.applyTo(e->semantics);
        c.hasPendingSemantics = false;
        c.pendingSemantics = {};
    }
    if ((e->mod.set & (kModA11yRole | kModA11yName)) != 0) {
        e->hasSemantics = true;
        if (e->mod.set & kModA11yRole) e->semantics.role = e->mod.a11yRole;
        if (e->mod.set & kModA11yName) e->semantics.label.assign(e->mod.a11yName);
    }
    if (spec.grid.tracks && spec.grid.count > 0) {
        e->gridTracks.assign(spec.grid.tracks, spec.grid.tracks + spec.grid.count);
        e->spec.grid.tracks = nullptr;
    }
    c.attach(e);
    CurrentGuard guard{ c, c.current, kTrace };
    c.current = e;
    if (content) content();
    NodeRef ref;
    ref.p = reinterpret_cast<void*>(static_cast<uintptr_t>(e->id));
    return ref;
}

void EmitOverlay(const OverlaySpec& spec, const EmitSpec& node, Modifier m, Slot content) {
    detail::ComposerImpl& c = detail::currentComposer();
    EL_ASSERT(c.composing);
    if (!c.composing) return;

    const uint64_t key = c.pendingKey;
    c.pendingKey = 0;
    detail::Node* matched = detail::claimPreviewOverlay(c, node.kind, key);
    detail::Element* e = c.allocElement(matched ? matched->elementId : 0);
    e->previewNode = matched;
    e->previewCursor = 0;
    e->kind = node.kind;
    e->key = key;
    e->mod = m;
    e->spec = node;
    if (node.semantics) {
        e->hasSemantics = true;
        e->semantics = *node.semantics;
        e->spec.semantics = nullptr;
    }
    if (c.hasPendingSemantics) {
        e->hasSemantics = true;
        c.pendingSemantics.applyTo(e->semantics);
        c.hasPendingSemantics = false;
        c.pendingSemantics = {};
    }
    if ((e->mod.set & (kModA11yRole | kModA11yName)) != 0) {
        e->hasSemantics = true;
        if (e->mod.set & kModA11yRole) e->semantics.role = e->mod.a11yRole;
        if (e->mod.set & kModA11yName) e->semantics.label.assign(e->mod.a11yName);
    }
    if (node.grid.tracks && node.grid.count > 0) {
        e->gridTracks.assign(node.grid.tracks, node.grid.tracks + node.grid.count);
        e->spec.grid.tracks = nullptr;
    }
    e->isOverlay = true;
    e->overlay = spec;
    e->parentOverlayId = c.activeOverlayId;
#ifdef EL_ENABLE_INSPECTOR
    e->debugFile = c.currentDebugFile;
    e->debugLine = c.currentDebugLine;
    e->debugTag = c.currentDebugTag;
    e->uncounted = (c.uncountedDepth > 0);
#endif
    if (c.activeOverlayZ > 0) {
        const int32_t baseDropdownZ = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
        const int32_t zBias = std::max<int32_t>(0, c.activeOverlayZ - baseDropdownZ + 20);
        e->overlay.z = spec.z + zBias;
    }
    c.overlays.push_back(e);
    // 含活跃覆盖层发射的作用域保持执行，确保弹层进入 overlays 列表
    for (auto* ms : c.activeMemoScopes) ms->memoPreventSkip = true;
    const uint32_t parentCursor = c.currentGroup ? c.currentGroup->cursor : 0u;
    const uint64_t containerPath = c.current ? c.current->containerPath : 0ull;
    const uint64_t groupId = detail::overlayGroupId(parentCursor, node.kind, e->key, spec.anchor != nullptr);
    e->containerPath = detail::computeContainerPath(containerPath, node.kind, groupId, true);
    e->unkeyedOrdinal = 0;
    detail::ComposerImpl::SlotGroup* savedGroup =
        c.enterChildGroup(detail::ComposerImpl::GroupKey{ detail::ComposerImpl::GroupKind::Overlay, groupId, containerPath });
    struct CurrentGuard {
        detail::ComposerImpl& c;
        detail::Element* saved;
        detail::ComposerImpl::SlotGroup* savedGroup;
        int32_t savedZ;
        uint32_t savedOverlayId;
        ~CurrentGuard() {
            c.current = saved;
            c.currentGroup = savedGroup;
            c.activeOverlayZ = savedZ;
            c.activeOverlayId = savedOverlayId;
        }
    };
    CurrentGuard guard{ c, c.current, savedGroup, c.activeOverlayZ, c.activeOverlayId };
    c.current = e;
    c.activeOverlayZ = e->overlay.z;
    c.activeOverlayId = e->id;
    if (content) content();
}

// ---------------- 槽位与状态（state.h 的实现） ----------------
namespace detail {

SlotLease useSlot(const void* typeId, uint32_t size, uint32_t align) {
    ComposerImpl& c = detail::currentComposer();
    EL_ASSERT(c.composing && c.currentGroup != nullptr);
    ComposerImpl::SlotGroup& g = *c.currentGroup;
    SlotLease lease;
    uint32_t slotIndex = kInvalidSlot;
    if (g.cursor < g.slotIds.size()) {
        slotIndex = g.slotIds[g.cursor];
    } else {
        slotIndex = c.allocSlotIndex();
        lease.appended = true;
    }
    ComposerImpl::Slot& s = c.slots[slotIndex];
    const uint32_t effectiveAlign = align < alignof(std::max_align_t) ? (uint32_t)alignof(std::max_align_t) : align;
    if (s.type != typeId || s.ptr == nullptr) {
        if (s.ptr) {
            logMessage(LogLevel::Trace, "core ", "slot %u type mismatch, rebuilding", slotIndex);
            freeSlotStorage(s);
        }
        // 两阶段提交：此时暂不登记 type / destroy，也不推进 cursor；构造成功再由 commitSlot 正式生效
        s.type = nullptr;
        s.destroy = nullptr;
        s.align = effectiveAlign;
        s.ptr = ::operator new(size, std::align_val_t(effectiveAlign));
        std::memset(s.ptr, 0, size);
        lease.created = true;
        lease.ptr = s.ptr;
        lease.index = slotIndex;
        lease.generation = s.generation + 1;
        lease.viewId = c.viewId;
        return lease;
    }
    s.aliveEpoch = c.composeEpoch;
    lease.ptr = s.ptr;
    lease.index = slotIndex;
    lease.generation = s.generation;
    lease.viewId = c.viewId;
    ++g.cursor;
    return lease;
}

void commitSlot(const SlotLease& lease, const void* typeId, void (*destroy)(void*)) {
    ComposerImpl& c = detail::currentComposer();
    ComposerImpl::SlotGroup& g = *c.currentGroup;
    ComposerImpl::Slot& s = c.slots[lease.index];
    s.type = typeId;
    s.destroy = destroy;
    s.generation++;
    s.version++;
    s.deps.clear();
    s.aliveEpoch = c.composeEpoch;
    if (lease.appended) g.slotIds.push_back(lease.index);
    ++g.cursor;
}

void abortSlot(const SlotLease& lease) noexcept {
    ComposerImpl* c = composerOrNull();
    if (!c || lease.index >= c->slots.size()) return;
    ComposerImpl::Slot& s = c->slots[lease.index];
    if (s.ptr) {
        ::operator delete(s.ptr, std::align_val_t(s.align));
        s.ptr = nullptr;
    }
    s.type = nullptr;
    s.destroy = nullptr;
    s.aliveEpoch = 0;
    if (lease.appended) {
        c->freeSlots.push_back(lease.index);
    }
}

bool isRecomposeOnlyFromSlots(const uint32_t* slots, size_t count) {
    ComposerImpl* c = composerOrNull();
    if (!c || !c->composing || c->frameFullCompose || c->frameDirtySlots.empty() || !slots || count == 0) {
        return false;
    }
    for (uint32_t dirty : c->frameDirtySlots) {
        bool found = false;
        for (size_t i = 0; i < count; ++i) {
            if (slots[i] == dirty) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

void reportStaleState(const char* op) {
    logMessage(LogLevel::Warn, "core ", "stale State::%s ignored", op ? op : "?");
    EL_ASSERT(false);
}

uint32_t currentSlotIndex() {
    ComposerImpl& c = detail::currentComposer();
    if (!c.currentGroup || c.currentGroup->cursor >= c.currentGroup->slotIds.size()) return kInvalidSlot;
    return c.currentGroup->slotIds[c.currentGroup->cursor];
}

uint32_t currentSlotGeneration() {
    ComposerImpl& c = detail::currentComposer();
    const uint32_t idx = currentSlotIndex();
    return idx < c.slots.size() ? c.slots[idx].generation : 0;
}

namespace {

View* resolveViewForSlot(uint32_t viewId, bool allowCrossView) {
    View* cur = currentViewOrNull();
    if (viewId == 0) return cur;
    if (cur && cur->composer().viewId == viewId) return cur;
    if (!allowCrossView) return nullptr;
    return View::findByViewId(viewId);
}

}  // namespace

void* slotData(uint32_t slot, uint32_t gen, const void* typeId, uint32_t viewId, bool allowCrossView) {
    View* v = resolveViewForSlot(viewId, allowCrossView);
    if (!v) return nullptr;
    ComposerImpl& c = v->composer();
    if (slot >= c.slots.size()) return nullptr;
    ComposerImpl::Slot& s = c.slots[slot];
    if (s.type != typeId || s.generation != gen) return nullptr;
    return s.ptr;
}

namespace {

void addScopeReadDep(ComposerImpl::SlotGroup& scope, uint32_t slot, uint32_t gen, uint64_t ver) {
    if (!scope.readDeps.empty() && scope.readDeps.back().slot == slot) {
        scope.readDeps.back().generation = gen;
        scope.readDeps.back().version = ver;
        return;
    }
    for (auto& d : scope.readDeps) {
        if (d.slot == slot) {
            d.generation = gen;
            d.version = ver;
            return;
        }
    }
    scope.readDeps.push_back(ComposerImpl::ReadDep{ slot, gen, ver });
}

void addScopeContextDep(ComposerImpl::SlotGroup& scope, const void* type, bool hadExternal,
                        bool untrackedExternal, uint32_t providerSlot) {
    for (auto& cd : scope.readContexts) {
        if (cd.type == type) {
            cd.hadExternalProvider = cd.hadExternalProvider || hadExternal;
            cd.untrackedExternal = cd.untrackedExternal || untrackedExternal;
            if (providerSlot != kInvalidSlot) cd.providerSlot = providerSlot;
            return;
        }
    }
    scope.readContexts.push_back(ComposerImpl::ContextDep{ type, hadExternal, untrackedExternal, providerSlot });
}

}  // namespace

void registerDependency(uint32_t slot) {
    if (slot == kInvalidSlot) return;
    ComposerImpl& c = detail::currentComposer();
    if (slot >= c.slots.size()) return;
    auto& deps = c.slots[slot].deps;
    if (deps.empty()) deps.push_back(0);
    const uint32_t gen = c.slots[slot].generation;
    const uint64_t ver = c.slots[slot].version;
    if (c.isSlotDirtyThisFrame(slot)) {
        // 当前执行作用域直接读取了本帧脏槽位：通知其内部子 Scope 不可跳过
        c.ancestorDirty = true;
    }
    if (!c.activeMemoScopes.empty()) {
        for (ComposerImpl::SlotGroup* scope : c.activeMemoScopes) {
            addScopeReadDep(*scope, slot, gen, ver);
        }
        c.activeMemoScopes.back()->directReadDeps.push_back(ComposerImpl::ReadDep{ slot, gen, ver });
    } else {
        c.rootGroup.directReadDeps.push_back(ComposerImpl::ReadDep{ slot, gen, ver });
    }
}

void bumpSlotVersion(uint32_t slot, uint32_t viewId) {
    View* v = resolveViewForSlot(viewId, true);
    if (!v) return;
    ComposerImpl* c = &v->composer();
    if (slot >= c->slots.size()) return;
    ComposerImpl::Slot& s = c->slots[slot];
    ++s.version;
    // compose 期组件对自身状态执行 get() + mutate() 同步初始化/钳制时，同步更新当前正在执行的作用域读版本；
    // 未在当前执行栈上的其他 Scope / MemoScope 仍会观测到版本号推进并按需重跑
    if (c->composing && !c->activeMemoScopes.empty()) {
        for (ComposerImpl::SlotGroup* scope : c->activeMemoScopes) {
            for (auto& dep : scope->readDeps) {
                if (dep.slot == slot && dep.generation == s.generation) {
                    dep.version = s.version;
                    break;
                }
            }
        }
    }
}

void bumpProviderSlotVersion(uint32_t slot) {
    if (ComposerImpl* c = composerOrNull()) {
        if (slot < c->slots.size()) c->slots[slot].version++;
    }
}

void markSlotDirty(uint32_t slot, uint32_t viewId) {
    View* v = resolveViewForSlot(viewId, true);
    if (!v) return;
    ComposerImpl* c = &v->composer();
    if (slot < c->slots.size()) c->slots[slot].version++;
    if (std::find(c->pendingDirtySlots.begin(), c->pendingDirtySlots.end(), slot) == c->pendingDirtySlots.end()) {
        c->pendingDirtySlots.push_back(slot);
    }
    // 普通 State 变更仅标脏重组与绘制，不再一刀切强置全窗重绘：
    // 若协调阶段确认布局与结构未变，则由 Scope / MemoScope 边界驱动精确局部重绘
    c->dirtyCompose = true;
    c->dirtyPaint = true;
    c->frameRequested = true;
    // 跨窗口（或当前无活跃视图，例如子窗销毁清理期）标脏所属视图时，立即唤醒目标窗口出帧
    if (v != currentViewOrNull()) {
        if (Window* w = v->windowOrNull()) w->requestFrame();
    }
}

void pushContext(const void* type, const void* value, uint32_t providerSlot) {
    detail::currentComposer().contexts.push_back(ComposerImpl::CtxEntry{ type, value, providerSlot });
}
void popContext() {
    auto& ctx = detail::currentComposer().contexts;
    if (!ctx.empty()) ctx.pop_back();
}
const void* findContext(const void* type) {
    ComposerImpl& c = detail::currentComposer();
    auto& ctx = c.contexts;
    size_t foundIdx = static_cast<size_t>(-1);
    const void* foundVal = nullptr;
    uint32_t foundSlot = kInvalidSlot;
    for (size_t i = ctx.size(); i > 0; --i) {
        if (ctx[i - 1].type == type) {
            foundIdx = i - 1;
            foundVal = ctx[i - 1].value;
            foundSlot = ctx[i - 1].providerSlot;
            break;
        }
    }
    if (!c.activeMemoScopes.empty()) {
        for (ComposerImpl::SlotGroup* scope : c.activeMemoScopes) {
            if (!foundVal) {
                addScopeContextDep(*scope, type, false, false, kInvalidSlot);
            } else if (foundIdx < scope->contextBaseDepth) {
                if (foundSlot != kInvalidSlot && foundSlot < c.slots.size()) {
                    addScopeReadDep(*scope, foundSlot, c.slots[foundSlot].generation, c.slots[foundSlot].version);
                    addScopeContextDep(*scope, type, true, false, foundSlot);
                } else {
                    addScopeContextDep(*scope, type, true, true, kInvalidSlot);
                }
            }
        }
    }
    return foundVal;
}

}  // namespace detail

// ---------------- 窗口操作（无边框自绘标题栏） ----------------
void windowBeginDrag() {
    if (Window* w = currentWindow()) w->beginWindowDrag();
}
void windowMinimize() {
    if (Window* w = currentWindow()) w->minimize();
}
void windowToggleMaximize() {
    if (Window* w = currentWindow()) w->toggleMaximize();
}
void windowClose() {
    if (Window* w = currentWindow()) w->close();
}
bool windowIsMaximized() {
    Window* w = currentWindow();
    return w && w->isMaximized();
}

// ---------------- 生命周期与作用域钩子 ----------------
namespace ui {

void UseEffect(uint64_t key, std::function<void()> effect) {
    struct EffectSlot {
        uint64_t key = ~0ull;
        std::function<void()> cleanup;
        bool started = false;
        ~EffectSlot() {
            if (cleanup) cleanup();
        }
    };
    auto lease = detail::useSlotConstruct<EffectSlot>([](void* ptr) { new (ptr) EffectSlot{}; });
    auto* slot = static_cast<EffectSlot*>(lease.ptr);
    if (!slot->started || slot->key != key) {
        if (slot->cleanup) slot->cleanup();
        slot->cleanup = nullptr;
        if (effect) effect();
        slot->key = key;
        slot->started = true;
    }
}

void UseEffectCleanup(uint64_t key, std::function<std::function<void()>()> effect) {
    struct CleanupEffectSlot {
        uint64_t key = ~0ull;
        std::function<void()> cleanup;
        bool started = false;
        ~CleanupEffectSlot() {
            if (cleanup) cleanup();
        }
    };
    auto lease = detail::useSlotConstruct<CleanupEffectSlot>([](void* ptr) { new (ptr) CleanupEffectSlot{}; });
    auto* slot = static_cast<CleanupEffectSlot*>(lease.ptr);
    if (!slot->started || slot->key != key) {
        if (slot->cleanup) slot->cleanup();
        slot->cleanup = nullptr;
        std::function<void()> nextCleanup;
        if (effect) nextCleanup = effect();
        slot->cleanup = std::move(nextCleanup);
        slot->key = key;
        slot->started = true;
    }
}

namespace {

void runBoundaryScope(detail::ComposerImpl::GroupKind kind, uint64_t depsHash, bool useExplicitHash,
                      Slot& content, MemoCallSite site) {
    if (!content) return;
    auto& c = detail::currentComposer();
    if (!c.composing || !c.current || !c.currentGroup) {
        content();
        return;
    }
    // 无论本作用域跳过还是执行，父容器的 unkeyedOrdinal 始终前进固定 1 步，保证后续兄弟容器路径稳定
    const uint32_t savedOrdAfter = ++c.current->unkeyedOrdinal;
    const uint64_t containerPath = c.current->containerPath;
    const uint32_t cursor = c.currentGroup->scopeCursor++;
    const uint64_t groupId = detail::scopeGroupId(cursor, site);
    detail::ComposerImpl::SlotGroup* prevGroup = c.currentGroup;
    c.enterChildGroup(detail::ComposerImpl::GroupKey{ kind, groupId, containerPath });
    detail::ComposerImpl::SlotGroup* group = c.currentGroup;
    if (group->memoScopeId == 0) {
        group->memoScopeId = c.nextMemoScopeId++;
        if (c.scopeParent.size() <= static_cast<size_t>(group->memoScopeId)) {
            c.scopeParent.resize(static_cast<size_t>(group->memoScopeId) + 1u, 0ull);
        }
    }
    const uint64_t parentScopeId = c.activeMemoScopes.empty() ? 0ull : c.activeMemoScopes.back()->memoScopeId;
    c.scopeParent[static_cast<size_t>(group->memoScopeId)] = parentScopeId;

    const uint64_t curThemeEpoch = detail::themeEpoch();
    bool canSkip = group->memoValid && !group->memoPreventSkip && !c.hasPendingSemantics &&
                   group->memoThemeEpoch == curThemeEpoch && group->memoEnvEpoch == c.memoEpoch;
    if (canSkip) {
        if (useExplicitHash) {
            canSkip = (group->memoHash == depsHash);
        } else {
            // Scope 仅在纯 State 驱动重组且祖先链无直接脏读时允许跳过，确保父级局部变量更新绝不遗漏
            canSkip = !c.frameFullCompose && !c.ancestorDirty;
        }
    }
    if (canSkip) {
        for (const auto& dep : group->readDeps) {
            if (dep.slot >= c.slots.size() || c.slots[dep.slot].ptr == nullptr ||
                c.slots[dep.slot].generation != dep.generation ||
                c.slots[dep.slot].version != dep.version) {
                canSkip = false;
                break;
            }
        }
    }
    if (canSkip && !group->readContexts.empty()) {
        for (const auto& cd : group->readContexts) {
            if (cd.untrackedExternal) {
                canSkip = false;
                break;
            }
            bool curHas = false;
            uint32_t curSlot = kInvalidSlot;
            for (size_t i = c.contexts.size(); i > 0; --i) {
                if (c.contexts[i - 1].type == cd.type) {
                    curHas = true;
                    curSlot = c.contexts[i - 1].providerSlot;
                    break;
                }
            }
            if (curHas != cd.hadExternalProvider || (curHas && curSlot != cd.providerSlot)) {
                canSkip = false;
                break;
            }
        }
    }
    // 单趟可搬迁性校验：确认当前父保留节点中仍存在归属本作用域且未被认领的保留子树
    if (canSkip) {
        detail::Node* previewParent = c.current->previewNode;
        bool hasUnclaimedSubtree = false;
        if (previewParent) {
            for (const auto& ch : previewParent->children) {
                if (!ch) continue;
                if (detail::belongsToScope(ch->memoScopeId, group->memoScopeId, &c.scopeParent)) {
                    if (ch->claimedEpoch == c.composeEpoch) {
                        hasUnclaimedSubtree = false;
                        break;
                    }
                    hasUnclaimedSubtree = true;
                }
            }
        }
        if (!hasUnclaimedSubtree) canSkip = false;
    }

    if (canSkip) {
        detail::Node* previewParent = c.current->previewNode;
        for (auto& ch : previewParent->children) {
            if (ch && detail::belongsToScope(ch->memoScopeId, group->memoScopeId, &c.scopeParent)) {
                ch->claimedEpoch = c.composeEpoch;
            }
        }
        while (c.current->previewCursor < previewParent->children.size() &&
               (!previewParent->children[c.current->previewCursor] ||
                previewParent->children[c.current->previewCursor]->claimedEpoch == c.composeEpoch)) {
            ++c.current->previewCursor;
        }
        c.pendingKey = 0;

        // 内层跳过时将其对更外层仍为外部的读依赖冒泡给正在重跑的外层作用域
        if (!c.activeMemoScopes.empty()) {
            for (detail::ComposerImpl::SlotGroup* outer : c.activeMemoScopes) {
                for (const auto& dep : group->readDeps) {
                    bool internalProviderSlot = false;
                    for (const auto& cd : group->readContexts) {
                        if (cd.providerSlot == dep.slot) {
                            for (size_t i = c.contexts.size(); i > 0; --i) {
                                if (c.contexts[i - 1].type == cd.type) {
                                    if (i - 1 >= outer->contextBaseDepth) internalProviderSlot = true;
                                    break;
                                }
                            }
                            break;
                        }
                    }
                    if (!internalProviderSlot) {
                        detail::addScopeReadDep(*outer, dep.slot, dep.generation, dep.version);
                    }
                }
                for (const auto& cd : group->readContexts) {
                    size_t activeIdx = static_cast<size_t>(-1);
                    for (size_t i = c.contexts.size(); i > 0; --i) {
                        if (c.contexts[i - 1].type == cd.type) {
                            activeIdx = i - 1;
                            break;
                        }
                    }
                    if (activeIdx == static_cast<size_t>(-1)) {
                        detail::addScopeContextDep(*outer, cd.type, false, false, kInvalidSlot);
                    } else if (activeIdx < outer->contextBaseDepth) {
                        detail::addScopeContextDep(*outer, cd.type, cd.hadExternalProvider,
                                                   cd.untrackedExternal, cd.providerSlot);
                    }
                }
            }
        }
        c.reviveSubtreeSlots(*group);
        detail::Element* placeholder = c.allocElement();
        placeholder->reuseScopeId = group->memoScopeId;
        c.attach(placeholder);
        c.currentGroup = prevGroup;
        ++c.memoSkipCount;
#ifdef EL_ENABLE_INSPECTOR
        group->consecutiveRuns = 0;
#endif
        return;
    }

    const bool explicitInputChanged =
        useExplicitHash && (!group->memoValid || group->memoHash != depsHash ||
                            group->memoThemeEpoch != curThemeEpoch || group->memoEnvEpoch != c.memoEpoch);

    group->memoHash = depsHash;
    group->memoThemeEpoch = curThemeEpoch;
    group->memoEnvEpoch = c.memoEpoch;
    group->contextBaseDepth = c.contexts.size();
    group->scopeContainer = c.current;
    group->memoValid = false;
    group->memoPreventSkip = false;
    group->readDeps.clear();
    group->directReadDeps.clear();
    group->readContexts.clear();
#ifdef EL_ENABLE_INSPECTOR
    if (site.file) {
        group->siteFile = site.file;
        group->siteLine = site.line;
    }
    ++group->consecutiveRuns;
#endif

    const size_t beforeChildren = c.current->children.size();
    const bool savedAncestorDirty = c.ancestorDirty;
    // 普通 Scope 继承外层 ancestorDirty（确保多层嵌套 Scope 不漏更祖先脏读）；
    // MemoScope 以显式依赖哈希为外部输入边界：仅在自身输入/环境变更时标脏子 Scope，内部纯子状态重入时隔断外层脏态
    if (useExplicitHash) {
        c.ancestorDirty = explicitInputChanged;
    }
    detail::Element* hostElem = c.current;
    c.activeMemoScopes.push_back(group);
#ifdef EL_ENABLE_INSPECTOR
    const char* savedDbgFile = c.currentDebugFile;
    const uint32_t savedDbgLine = c.currentDebugLine;
    if (site.file) {
        c.currentDebugFile = site.file;
        c.currentDebugLine = site.line;
    }
#endif
    struct MemoGuard {
        detail::ComposerImpl& c;
        detail::ComposerImpl::SlotGroup* prevGroup;
        detail::Element* hostElem;
        uint32_t savedOrdAfter;
        bool savedAncestorDirty;
#ifdef EL_ENABLE_INSPECTOR
        const char* savedDbgFile;
        uint32_t savedDbgLine;
#endif
        ~MemoGuard() {
            if (!c.activeMemoScopes.empty()) c.activeMemoScopes.pop_back();
            c.currentGroup = prevGroup;
            c.ancestorDirty = savedAncestorDirty;
            if (hostElem) hostElem->unkeyedOrdinal = savedOrdAfter;
#ifdef EL_ENABLE_INSPECTOR
            c.currentDebugFile = savedDbgFile;
            c.currentDebugLine = savedDbgLine;
#endif
        }
    } guard{ c, prevGroup, hostElem, savedOrdAfter, savedAncestorDirty
#ifdef EL_ENABLE_INSPECTOR
             , savedDbgFile, savedDbgLine
#endif
    };

    content();

    const size_t afterChildren = c.current->children.size();
    group->memoValid = (afterChildren > beforeChildren) && !group->memoPreventSkip;
    ++c.memoRunCount;
}

}  // namespace

void Scope(Slot content, MemoCallSite site) {
    runBoundaryScope(detail::ComposerImpl::GroupKind::Scope, 0ull, false, content, site);
}

void MemoScope(uint64_t depsHash, Slot content, MemoCallSite site) {
    runBoundaryScope(detail::ComposerImpl::GroupKind::MemoScope, depsHash, true, content, site);
}

void Key(uint64_t key, Slot content) {
    auto& c = detail::currentComposer();
    const uint64_t prev = c.pendingKey;
    const uint64_t containerPath = c.current ? c.current->containerPath : 0ull;
    detail::ComposerImpl::SlotGroup* savedGroup =
        c.enterChildGroup(detail::ComposerImpl::GroupKey{ detail::ComposerImpl::GroupKind::UserKey, key, containerPath });
    // 直接嵌套 Key 时混合外层与内层键，避免封装组件内部 Key 覆盖调用方指定的外层节点键
    uint64_t nextKey = key;
    if (prev != 0 && key != 0) {
        nextKey = prev ^ (key + 0x9E3779B97F4A7C15ULL + (prev << 6) + (prev >> 2));
        if (nextKey == 0) nextKey = key;
    } else if (prev != 0) {
        nextKey = prev;
    }
    c.pendingKey = nextKey;
    struct KeyGuard {
        detail::ComposerImpl& c;
        uint64_t prevKey;
        detail::ComposerImpl::SlotGroup* prevGroup;
        ~KeyGuard() {
            c.pendingKey = prevKey;
            c.currentGroup = prevGroup;
        }
    } guard{ c, prev, savedGroup };
    if (content) content();
}

void WithSemantics(const SemanticsOverride& patch, Slot content) {
    auto& c = detail::currentComposer();
    const bool prevHas = c.hasPendingSemantics;
    SemanticsOverride prevPatch = std::move(c.pendingSemantics);
    c.hasPendingSemantics = true;
    c.pendingSemantics = patch;
    struct Guard {
        detail::ComposerImpl& c;
        bool had;
        SemanticsOverride saved;
        ~Guard() {
            c.hasPendingSemantics = had;
            c.pendingSemantics = std::move(saved);
        }
    } guard{ c, prevHas, std::move(prevPatch) };
    if (content) content();
}

#ifdef EL_ENABLE_INSPECTOR
void DebugTag(const char* name, Slot content, MemoCallSite site) {
    auto& c = detail::currentComposer();
    const char* savedTag = c.currentDebugTag;
    const char* savedFile = c.currentDebugFile;
    const uint32_t savedLine = c.currentDebugLine;
    c.currentDebugTag = name;
    if (site.file) {
        c.currentDebugFile = site.file;
        c.currentDebugLine = site.line;
    }
    struct Guard {
        detail::ComposerImpl& c;
        const char* tag;
        const char* file;
        uint32_t line;
        ~Guard() {
            c.currentDebugTag = tag;
            c.currentDebugFile = file;
            c.currentDebugLine = line;
        }
    } guard{ c, savedTag, savedFile, savedLine };
    if (content) content();
}
#endif

}  // namespace ui
}  // namespace el
