// 协调、绘制、命中、焦点顺序：树的三件套。
#include "composer_impl.h"

#include "el/core/templates.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "layout.h"
#include "runtime.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace el::detail {

Node::~Node() {
    // 先自底向上销毁子节点，确保 onNodeDestroyed 沿 parent 链回退 hovered_ 时父节点仍存活，绝不悬空
    children.clear();
    currentViewOrNull() ? currentView().onNodeDestroyed(this) : void();
}

size_t nodeByteSize() { return sizeof(Node); }

namespace {

// 语义节点 id：单调递增、回收后不复用，UIA 客户端持有的旧 id 自然失效（19 §5.2）
uint32_t nextA11yId() {
    static uint32_t counter = 0;
    return ++counter;
}

// 元素 → 节点：同位置同类型同 key 复用（12 §4 类型不匹配则重建），按移动语义接管临时 Element 的冷数据，返回是否需要重新布局
#ifdef EL_ENABLE_INSPECTOR
void applyModifierOverridePatch(Modifier& dst, const Modifier& patch) {
    const uint32_t m = patch.set;
    if (m & kModPadding) { dst.set |= kModPadding; dst.pad = patch.pad; }
    if (m & kModWidth) { dst.set |= kModWidth; dst.width = patch.width; }
    if (m & kModHeight) { dst.set |= kModHeight; dst.height = patch.height; }
    if (m & kModGap) { dst.set |= kModGap; dst.gap = patch.gap; }
    if (m & kModRadius) { dst.set |= kModRadius; dst.corner = patch.corner; }
    if (m & kModOpacity) { dst.set |= kModOpacity; dst.opacityValue = patch.opacityValue; }
    if (m & kModBackground) { dst.set |= kModBackground; dst.bg = patch.bg; }
    if (m & kModBorder) { dst.set |= kModBorder; dst.borderColor = patch.borderColor; dst.borderWidth = patch.borderWidth; }
}
#endif

bool applyElement(Node& n, Element& e, bool created, bool suppressTransitions, bool* outPaintTouched,
                  bool* outScrollOffsetOnly = nullptr) {
    if (outScrollOffsetOnly) *outScrollOffsetOnly = false;
#ifdef EL_ENABLE_INSPECTOR
    if (const NodeDebugExt* dbg = n.debugExt(); dbg && dbg->hasModOverride) {
        applyModifierOverridePatch(e.mod, dbg->modOverride);
    }
#endif
    bool layoutChanged = created;
    const bool paintModChanged = !created && !n.mod.samePaint(e.mod);
    const bool hasOwnVisual =
        e.spec.visual != nullptr && (e.spec.draw != nullptr || e.spec.drawOver != nullptr || Templates::get(e.kind) != nullptr);
    const bool paintTouched = created || paintModChanged || n.draw != e.spec.draw || n.drawOver != e.spec.drawOver ||
                              n.visual != e.spec.visual || hasOwnVisual;
    if (outPaintTouched) *outPaintTouched = paintTouched;

    // 仿射变换或装饰属性变更时，先按旧变换标脏旧包围盒，防止移动/缩小后残留阴影或残影
    if (paintModChanged && !n.abs.empty()) {
        const float outset = (n.visual || !n.children.empty()) ? 28.f : 12.f;
        if (View* view = currentViewOrNull()) view->markNodePaintDirty(n, n.abs, outset);
    }

    if (!layoutChanged) {
        const GridExt* oldGrid = n.gridExt();
        const ScrollExt* oldScroll = n.scrollExt();
        const OverlayExt* oldOv = n.overlayExt();
        const float oldGridGap = oldGrid ? oldGrid->spec.gap : 0.f;
        const size_t oldGridCount = oldGrid ? oldGrid->tracks.size() : 0;
        const Orientation oldScrollAxis = oldScroll ? oldScroll->spec.axis : Orientation::Vertical;
        const bool oldScrollBoth = oldScroll ? oldScroll->spec.bothAxes : false;
        const bool oldScrollShowBar = oldScroll ? oldScroll->spec.showBar : true;
        const ScrollbarGutter oldScrollGutter = oldScroll ? oldScroll->spec.gutter : ScrollbarGutter::Auto;

        if (n.kind != e.kind || n.layout != e.spec.layout || n.focusable() != e.spec.focusable ||
            n.measureFn != e.spec.measure || !n.mod.sameLayout(e.mod) || oldGridGap != e.spec.grid.gap ||
            oldGridCount != e.gridTracks.size() || oldScrollAxis != e.spec.scroll.axis ||
            oldScrollBoth != e.spec.scroll.bothAxes || oldScrollShowBar != e.spec.scroll.showBar ||
            oldScrollGutter != e.spec.scroll.gutter || n.isOverlay() != e.isOverlay) {
            layoutChanged = true;
        }
        if (!layoutChanged && !e.gridTracks.empty()) {
            for (size_t i = 0; i < e.gridTracks.size(); ++i) {
                if (oldGrid->tracks[i].value != e.gridTracks[i].value ||
                    oldGrid->tracks[i].star != e.gridTracks[i].star) {
                    layoutChanged = true;
                    break;
                }
            }
        }
        if (!layoutChanged && e.spec.scroll.contentExtent > 0.f &&
            (!oldScroll || oldScroll->spec.contentExtent != e.spec.scroll.contentExtent)) {
            layoutChanged = true;
        }
        if (!layoutChanged && e.spec.scroll.bothAxes && e.spec.scroll.contentExtentX > 0.f &&
            (!oldScroll || oldScroll->spec.contentExtentX != e.spec.scroll.contentExtentX)) {
            layoutChanged = true;
        }
        if (!layoutChanged && e.spec.layout == LayoutKind::Scroll) {
            const ScrollSpec& scroll = e.spec.scroll;
            const float curOff = oldScroll ? oldScroll->offset : 0.f;
            const float curOffX = oldScroll ? oldScroll->offsetX : 0.f;
            const bool offsetChanged = (scroll.offset >= 0.f && curOff != scroll.offset) ||
                                       (scroll.bothAxes && scroll.offsetX >= 0.f && curOffX != scroll.offsetX);
            if (offsetChanged) {
                if (!n.abs.empty()) {
                    // 仅受控滚动偏移变化且容器已布局：走零 layoutAll 快路径（后续直接 computeAbs + 局部重绘）
                    if (outScrollOffsetOnly) *outScrollOffsetOnly = true;
                    if (outPaintTouched) *outPaintTouched = true;
                } else {
                    layoutChanged = true;
                }
            }
        }
        if (!layoutChanged && e.isOverlay) {
            if (!oldOv) {
                layoutChanged = true;
            } else {
                const OverlaySpec& a = oldOv->spec;
                const OverlaySpec& b = e.overlay;
                if (a.z != b.z || a.placement != b.placement || a.anchor != b.anchor || a.margin != b.margin ||
                    a.at.x != b.at.x || a.at.y != b.at.y || a.offset.x != b.offset.x || a.offset.y != b.offset.y) {
                    layoutChanged = true;
                }
            }
        }
        // 自定义测量叶子节点（如自适应 Text/Button）在 visual 变更时验证实际测量尺寸是否改变；
        // 多阶段测量节点同时校验首次自然测量与末次最终测量，保证不漏检兄弟排版变化
        if (!layoutChanged && e.spec.layout == LayoutKind::Leaf && e.spec.measure != nullptr &&
            n.visual != e.spec.visual) {
            const bool fixedBoth = (e.mod.set & (kModWidth | kModHeight)) == (kModWidth | kModHeight);
            if (!fixedBoth) {
                if (!n.layoutCacheValid()) {
                    layoutChanged = true;
                } else {
                    const Size nextLast = measureLeafPure(e.mod, e.spec.measure, e.spec.visual.get(),
                                                          n.lastMeasureConstraints);
                    if (std::fabs(nextLast.w - n.lastMeasuredSize.w) > 0.25f ||
                        std::fabs(nextLast.h - n.lastMeasuredSize.h) > 0.25f) {
                        layoutChanged = true;
                    } else if (n.measureMultiPass()) {
                        const Size nextFirst = measureLeafPure(e.mod, e.spec.measure, e.spec.visual.get(),
                                                               n.firstMeasureConstraints);
                        if (std::fabs(nextFirst.w - n.firstMeasuredSize.w) > 0.25f ||
                            std::fabs(nextFirst.h - n.firstMeasuredSize.h) > 0.25f) {
                            layoutChanged = true;
                        }
                    }
                }
            }
        }
    }
    if (layoutChanged) {
        n.setFlag(kNodeLayoutDirty, true);
        n.setFlag(kNodeLayoutCacheValid, false);
    }

    n.key = e.key;
    if (n.draw != e.spec.draw || n.kind != e.kind) {
        n.setFlag(kNodeUsesBackdrop, false);
        n.setFlag(kNodeBackdropProbed, false);
    }
    n.kind = e.kind;
    n.mod = e.mod;
    n.visual = std::move(e.spec.visual);
    n.draw = e.spec.draw;
    n.drawOver = e.spec.drawOver;
    n.measureFn = e.spec.measure;
    n.onLayout = e.spec.onLayout;
    n.layout = e.spec.layout;
    n.interactionPaint = e.spec.interactionPaint;

    // 稀疏冷数据按需挂载并采用移动语义接管，避免每帧深拷贝 std::function / std::wstring / vector
    if (e.spec.layout == LayoutKind::Grid || !e.gridTracks.empty()) {
        NodeExt& ext = n.ensureExt();
        if (!ext.grid) ext.grid = std::make_unique<GridExt>();
        ext.grid->spec = e.spec.grid;
        ext.grid->tracks = std::move(e.gridTracks);
        ext.grid->spec.tracks = ext.grid->tracks.empty() ? nullptr : ext.grid->tracks.data();
        ext.grid->spec.count = static_cast<uint16_t>(ext.grid->tracks.size());
    } else if (n.ext && n.ext->grid) {
        n.ext->grid.reset();
    }

    if (e.spec.layout == LayoutKind::Scroll) {
        NodeExt& ext = n.ensureExt();
        if (!ext.scroll) ext.scroll = std::make_unique<ScrollExt>();
        ScrollExt& sc = *ext.scroll;
        // 非受控滚动的内容长度由布局量出：spec 没给（<= 0）时保留已量到的值，
        // 否则每次重组都会清 0，滚轮永远算出"没有可滚距离"
        const float measuredExtent = sc.spec.contentExtent;
        const float measuredExtentX = sc.spec.contentExtentX;
        sc.spec = std::move(e.spec.scroll);
        if (sc.spec.contentExtent <= 0.f) sc.spec.contentExtent = measuredExtent;
        if (sc.spec.contentExtentX <= 0.f) sc.spec.contentExtentX = measuredExtentX;
        sc.requestEpoch = 0;
        if (sc.spec.offset >= 0.f) {
            sc.offset = sc.spec.offset;
            sc.velocity = 0.f;
            sc.animating = false;
        }
        if (sc.spec.bothAxes && sc.spec.offsetX >= 0.f) {
            sc.offsetX = sc.spec.offsetX;
            sc.velocityX = 0.f;
            sc.animatingX = false;
        }
    } else if (n.ext && n.ext->scroll) {
        n.ext->scroll.reset();
    }

    if (e.spec.onEvent) {
        n.ensureExt().onEvent = std::move(e.spec.onEvent);
    } else if (n.ext) {
        n.ext->onEvent = nullptr;
    }

    n.setFlag(kNodeFocusable, e.spec.focusable);
    n.setFlag(kNodeHitTestable, e.spec.hitTestable);
    n.setFlag(kNodeModal, e.spec.modal || (e.isOverlay && e.overlay.modal));
    n.setFlag(kNodeCapture, e.spec.capture);
    n.setFlag(kNodeInert, e.spec.inert);
    n.setFlag(kNodeCaptureKeys, e.spec.captureKeys);
#ifdef EL_ENABLE_INSPECTOR
    n.setFlag(kNodeUncounted, e.uncounted);
    if (e.debugFile || e.debugTag) {
        NodeExt& ext = n.ensureExt();
        if (!ext.debug) ext.debug = std::make_unique<NodeDebugExt>();
        ext.debug->file = e.debugFile;
        ext.debug->line = e.debugLine;
        ext.debug->tag = e.debugTag;
    } else if (NodeDebugExt* dbg = n.debugExt()) {
        dbg->file = nullptr;
        dbg->line = 0;
        dbg->tag = nullptr;
        if (dbg->forcedPseudoMask == 0 && !dbg->hasModOverride) {
            n.ext->debug.reset();
        }
    }
#endif
    n.setFlag(kNodeTextInput, e.spec.textInput);
    n.setFlag(kNodeAutoCaretBlink, e.spec.autoCaretBlink);
    n.setFlag(kNodeCustomFocusRing, e.spec.customFocusRing);
    n.hitSlop = e.spec.hitSlop > 0.f
                    ? e.spec.hitSlop
                    : ((e.mod.set & kModHitSlop) ? e.mod.hitSlop : 0.f);

    n.setFlag(kNodeHasSemantics, e.hasSemantics);
    if (e.hasSemantics) {
        NodeExt& ext = n.ensureExt();
        if (!ext.semantics) ext.semantics = std::make_unique<Semantics>();
        *ext.semantics = std::move(e.semantics);
    } else if (n.ext && n.ext->semantics) {
        n.ext->semantics.reset();
    }

    n.elementId = e.id;
    n.memoScopeId = e.memoScopeId;
    n.setFlag(kNodeIsOverlay, e.isOverlay);
    if (e.isOverlay) {
        NodeExt& ext = n.ensureExt();
        if (!ext.overlay) ext.overlay = std::make_unique<OverlayExt>();
        ext.overlay->spec = std::move(e.overlay);
        ext.overlay->parentOverlayId = e.parentOverlayId;
    } else if (n.ext && n.ext->overlay) {
        n.ext->overlay.reset();
    }

    // 节点级零重组过渡通道（仅开启 EmitSpec::transition 时按需分配 NodeMotionExt）
    if (e.spec.transition.mask != kTransNone) {
        NodeExt& ext = n.ensureExt();
        if (!ext.motion) ext.motion = std::make_unique<NodeMotionExt>();
        NodeMotionExt& m = *ext.motion;
        m.spec = e.spec.transition;

        const float wantOp = (n.mod.set & kModOpacity) ? n.mod.opacityValue : 1.f;
        const bool hasXf = (n.mod.set & kModTransform) != 0;
        const Point wantTr = hasXf ? n.mod.translateOffset : Point{};
        const float wantSx = hasXf ? n.mod.scaleFactor : 1.f;
        const float wantSy = hasXf ? n.mod.scaleFactorY : 1.f;
        const float wantRot = hasXf ? n.mod.rotationDeg : 0.f;

        if (created || !m.initialized || suppressTransitions || isReducedMotion()) {
            m.targetOpacity = m.presentedOpacity = m.startOpacity = wantOp;
            m.targetTranslate = m.presentedTranslate = m.startTranslate = wantTr;
            m.targetScaleX = m.presentedScaleX = m.startScaleX = wantSx;
            m.targetScaleY = m.presentedScaleY = m.startScaleY = wantSy;
            m.targetRotate = m.presentedRotate = m.startRotate = wantRot;
            m.velOpacity = m.velTx = m.velTy = m.velSx = m.velSy = m.velRot = 0.f;
            m.tweenRunning = false;
            if (suppressTransitions || isReducedMotion()) {
                m.flipOffset = {};
                m.flipVel = {};
                m.flipTweenRunning = false;
            }
            m.initialized = true;
            m.active = (std::fabs(m.flipOffset.x) > 0.1f || std::fabs(m.flipOffset.y) > 0.1f);
        } else {
            bool changed = false;
            if (m.spec.mask & kTransOpacity) {
                if (std::fabs(wantOp - m.targetOpacity) > 1e-4f) {
                    m.targetOpacity = wantOp;
                    changed = true;
                }
            } else {
                m.targetOpacity = m.presentedOpacity = m.startOpacity = wantOp;
                m.velOpacity = 0.f;
            }
            if (m.spec.mask & kTransTransform) {
                if (std::fabs(wantTr.x - m.targetTranslate.x) > 1e-4f ||
                    std::fabs(wantTr.y - m.targetTranslate.y) > 1e-4f ||
                    std::fabs(wantSx - m.targetScaleX) > 1e-4f ||
                    std::fabs(wantSy - m.targetScaleY) > 1e-4f ||
                    std::fabs(wantRot - m.targetRotate) > 1e-4f) {
                    m.targetTranslate = wantTr;
                    m.targetScaleX = wantSx;
                    m.targetScaleY = wantSy;
                    m.targetRotate = wantRot;
                    changed = true;
                }
            } else {
                m.targetTranslate = m.presentedTranslate = m.startTranslate = wantTr;
                m.targetScaleX = m.presentedScaleX = m.startScaleX = wantSx;
                m.targetScaleY = m.presentedScaleY = m.startScaleY = wantSy;
                m.targetRotate = m.presentedRotate = m.startRotate = wantRot;
                m.velTx = m.velTy = m.velSx = m.velSy = m.velRot = 0.f;
            }
            if (changed) {
                if (m.spec.durationMs > 0) {
                    m.startOpacity = m.presentedOpacity;
                    m.startTranslate = m.presentedTranslate;
                    m.startScaleX = m.presentedScaleX;
                    m.startScaleY = m.presentedScaleY;
                    m.startRotate = m.presentedRotate;
                    m.tweenStartMs = animationNowMs();
                    m.tweenRunning = true;
                }
                m.active = true;
            }
        }
    } else if (n.ext && n.ext->motion) {
        n.ext->motion.reset();
    }
    n.compactExt();

    // 交互状态位：disabled 由组件自己置位，其余由引擎维护
    n.state &= ~(kHover | kActive | kFocus);
    if (n.hovered()) n.state |= kHover;
    if (n.pressed()) n.state |= kActive;
    if (n.focused()) n.state |= kFocus;
#ifdef EL_ENABLE_INSPECTOR
    if (const NodeDebugExt* dbg = n.debugExt(); dbg && dbg->forcedPseudoMask != 0) {
        n.state |= dbg->forcedPseudoMask;
    }
#endif
    return layoutChanged;
}

}  // namespace

bool belongsToScope(uint64_t nodeScopeId, uint64_t targetScopeId, const std::vector<uint64_t>* scopeParents) {
    if (nodeScopeId == 0 || targetScopeId == 0) return false;
    if (nodeScopeId == targetScopeId) return true;
    if (!scopeParents) return false;
    uint64_t cur = nodeScopeId;
    while (cur != 0 && cur < scopeParents->size()) {
        cur = (*scopeParents)[static_cast<size_t>(cur)];
        if (cur == targetScopeId) return true;
    }
    return false;
}

namespace {

void refreshSubtreeIdBounds(Node& n) {
    uint32_t minId = n.elementId != 0 ? n.elementId : ~0u;
    uint32_t maxId = n.elementId;
    for (const auto& ch : n.children) {
        if (ch->minElementId < minId) minId = ch->minElementId;
        if (ch->maxElementId > maxId) maxId = ch->maxElementId;
    }
    n.minElementId = minId;
    n.maxElementId = maxId;
}

bool reconcileChildren(Node* parent, const std::vector<Element*>& source,
                       std::vector<std::unique_ptr<Node>>& target,
                       const std::vector<uint64_t>* scopeParents,
                       ReconcileReport* report,
                       bool suppressTransitions) {
    bool layoutChanged = false;
    std::vector<std::unique_ptr<Node>> next;
    next.reserve(std::max(source.size(), target.size()));
    size_t targetCursor = 0;

    std::vector<uint64_t> skippedScopes;
    for (const Element* e : source) {
        if (e->reuseScopeId != 0) skippedScopes.push_back(e->reuseScopeId);
    }
    auto reservedBySkippedScope = [&](const Node& cand) {
        if (cand.memoScopeId == 0 || skippedScopes.empty()) return false;
        for (uint64_t sid : skippedScopes) {
            if (belongsToScope(cand.memoScopeId, sid, scopeParents)) return true;
        }
        return false;
    };

    bool memoIndexBuilt = false;
    std::unordered_map<uint64_t, std::vector<size_t>> memoIndex;
    bool keyIndexBuilt = false;
    std::unordered_map<uint64_t, std::vector<size_t>> keyIndex;

    for (size_t i = 0; i < source.size(); ++i) {
        while (targetCursor < target.size() && !target[targetCursor]) ++targetCursor;
        Element* e = source[i];
        // MemoScope 命中跳过：直接搬走整段既有子树（支持嵌套作用域祖先链匹配 + O(1) 同位快路径 + 惰性哈希索引）
        if (e->reuseScopeId != 0) {
            bool movedAny = false;
            if (targetCursor < target.size() && target[targetCursor] &&
                belongsToScope(target[targetCursor]->memoScopeId, e->reuseScopeId, scopeParents)) {
                while (targetCursor < target.size() && target[targetCursor] &&
                       belongsToScope(target[targetCursor]->memoScopeId, e->reuseScopeId, scopeParents)) {
                    if (targetCursor != next.size()) {
                        layoutChanged = true;
                        if (report) report->structuralChanged = true;
                    }
                    target[targetCursor]->parent = parent;
                    next.push_back(std::move(target[targetCursor]));
                    ++targetCursor;
                    movedAny = true;
                }
            } else {
                if (!memoIndexBuilt) {
                    memoIndexBuilt = true;
                    memoIndex.reserve(target.size());
                    for (size_t j = 0; j < target.size(); ++j) {
                        if (!target[j] || target[j]->memoScopeId == 0) continue;
                        uint64_t sid = target[j]->memoScopeId;
                        while (sid != 0) {
                            memoIndex[sid].push_back(j);
                            if (!scopeParents || sid >= scopeParents->size()) break;
                            sid = (*scopeParents)[static_cast<size_t>(sid)];
                        }
                    }
                }
                auto it = memoIndex.find(e->reuseScopeId);
                if (it != memoIndex.end()) {
                    for (size_t j : it->second) {
                        auto& cand = target[j];
                        if (cand && belongsToScope(cand->memoScopeId, e->reuseScopeId, scopeParents)) {
                            if (j != next.size()) {
                                layoutChanged = true;
                                if (report) report->structuralChanged = true;
                            }
                            cand->parent = parent;
                            next.push_back(std::move(cand));
                            movedAny = true;
                        }
                    }
                }
            }
            if (!movedAny) {
                layoutChanged = true;
                if (report) report->structuralChanged = true;
            }
            continue;
        }
        std::unique_ptr<Node> node;
        bool created = false;
        // 显式 key 优先按 (kind, key) 查找复用；同位 O(1) 快路径 + 大列表惰性哈希索引
        if (e->key != 0) {
            if (targetCursor < target.size() && target[targetCursor] &&
                target[targetCursor]->kind == e->kind && target[targetCursor]->key == e->key &&
                !reservedBySkippedScope(*target[targetCursor])) {
                if (targetCursor != next.size()) {
                    layoutChanged = true;
                    if (report) report->structuralChanged = true;
                }
                node = std::move(target[targetCursor]);
                ++targetCursor;
            } else if (target.size() >= 32) {
                if (!keyIndexBuilt) {
                    keyIndexBuilt = true;
                    keyIndex.reserve(target.size());
                    for (size_t j = 0; j < target.size(); ++j) {
                        if (target[j] && target[j]->key != 0) keyIndex[target[j]->key].push_back(j);
                    }
                }
                auto it = keyIndex.find(e->key);
                if (it != keyIndex.end()) {
                    for (size_t j : it->second) {
                        auto& cand = target[j];
                        if (cand && cand->kind == e->kind && cand->key == e->key &&
                            !reservedBySkippedScope(*cand)) {
                            if (j != next.size()) {
                                layoutChanged = true;
                                if (report) report->structuralChanged = true;
                            }
                            node = std::move(cand);
                            break;
                        }
                    }
                }
            } else {
                for (size_t j = 0; j < target.size(); ++j) {
                    auto& cand = target[j];
                    if (cand && cand->kind == e->kind && cand->key == e->key &&
                        !reservedBySkippedScope(*cand)) {
                        if (j != next.size()) {
                            layoutChanged = true;
                            if (report) report->structuralChanged = true;
                        }
                        node = std::move(cand);
                        break;
                    }
                }
            }
        } else if (targetCursor < target.size() && target[targetCursor] &&
                   target[targetCursor]->key == 0 && target[targetCursor]->memoScopeId == e->memoScopeId) {
            if (target[targetCursor]->kind == e->kind) {
                if (targetCursor != next.size()) {
                    layoutChanged = true;
                    if (report) report->structuralChanged = true;
                }
                node = std::move(target[targetCursor]);
            }
            ++targetCursor;
        }
        if (!node) {
            node = std::make_unique<Node>();
            node->a11yId = nextA11yId();
            created = true;
            if (report) report->structuralChanged = true;
        }
        const bool hadUnclippedContainerXfChange =
            !created && !node->children.empty() && node->layout != LayoutKind::Scroll &&
            !((node->mod.set & kModClip) && node->mod.clipToBounds) &&
            (((node->mod.set & kModTransform) != (e->mod.set & kModTransform)) ||
             ((node->mod.set & kModTransform) &&
              (node->mod.translateOffset.x != e->mod.translateOffset.x ||
               node->mod.translateOffset.y != e->mod.translateOffset.y ||
               node->mod.scaleFactor != e->mod.scaleFactor ||
               node->mod.scaleFactorY != e->mod.scaleFactorY ||
               node->mod.rotationDeg != e->mod.rotationDeg)));
        bool paintTouched = false;
        bool scrollOffsetOnly = false;
        if (applyElement(*node, *e, created, suppressTransitions, &paintTouched, &scrollOffsetOnly)) {
            layoutChanged = true;
        }
        // 必须在 applyElement 复制 uncounted 标记后再计入创建统计，避免检查器覆盖层污染业务节点数
        if (created) {
            if (View* view = currentViewOrNull()) view->recordNodeCreated(*node);
        }
        if (report && hadUnclippedContainerXfChange) report->structuralChanged = true;
        if (report && paintTouched && !created) report->touchedNodes.push_back(node.get());
        if (report && scrollOffsetOnly && !created) report->scrolledNodes.push_back(node.get());
        node->parent = parent;
        if (reconcileChildren(node.get(), e->children, node->children, scopeParents, report, suppressTransitions)) {
            layoutChanged = true;
        }
        refreshSubtreeIdBounds(*node);
        next.push_back(std::move(node));
    }
    if (next.size() != target.size()) {
        layoutChanged = true;
        if (report) report->structuralChanged = true;
    }
    target = std::move(next);
    if (layoutChanged && parent) {
        parent->setFlag(kNodeLayoutDirty, true);
        parent->setFlag(kNodeSubtreeLayoutDirty, true);
        parent->setFlag(kNodeLayoutCacheValid, false);
    }
    return layoutChanged;
}

}  // namespace

bool reconcileTree(Node& root, const std::vector<Element*>& elements,
                   const std::vector<uint64_t>* scopeParents,
                   ReconcileReport* report,
                   bool suppressTransitions) {
    const bool changed = reconcileChildren(&root, elements, root.children, scopeParents, report, suppressTransitions);
    refreshSubtreeIdBounds(root);
    return changed;
}

bool reconcileOverlays(std::vector<std::unique_ptr<Node>>& target,
                       const std::vector<Element*>& elements,
                       const std::vector<uint64_t>* scopeParents,
                       ReconcileReport* report,
                       bool suppressTransitions) {
    return reconcileChildren(nullptr, elements, target, scopeParents, report, suppressTransitions);
}

Node* findNodeByElementId(Node& n, uint32_t id) {
    if (id == 0) return nullptr;
    if (n.elementId == id) return &n;
    if (id < n.minElementId || id > n.maxElementId) return nullptr;
    for (auto& c : n.children) {
        if (Node* found = findNodeByElementId(*c, id)) return found;
    }
    return nullptr;
}

// ---------------- 绘制 ----------------
namespace {

void paintBackground(Canvas& c, const Node& n, const Rect& r, float alphaScale = 1.f) {
    const Modifier& m = n.mod;
    if ((m.set & kModBackground) && m.bg.a() > 0) {
        const Color bg = alphaScale < 0.999f ? m.bg.scaleAlpha(alphaScale) : m.bg;
        if (bg.a() > 0) {
            if (m.set & kModRadius) c.fillRoundRect(r, m.corner, bg);
            else c.fillRect(r, bg);
        }
    }
    if ((m.set & kModBorder) && m.borderColor.a() > 0) {
        const Color bc = alphaScale < 0.999f ? m.borderColor.scaleAlpha(alphaScale) : m.borderColor;
        if (bc.a() > 0) {
            const float w = (m.set & kModBorder) ? m.borderWidth : 1.f;
            if (m.set & kModRadius) c.strokeRoundRect(r, m.corner, bc, w);
            else c.strokeRoundRect(r, 0.f, bc, w);
        }
    }
}

float effectiveNodeOpacity(const Node& n) {
    if (const NodeMotionExt* m = n.motionExt(); m && m->initialized && (m->spec.mask & kTransOpacity)) {
        return std::clamp(m->presentedOpacity, 0.f, 1.f);
    }
    return (n.mod.set & kModOpacity) ? n.mod.opacityValue : 1.f;
}

}  // namespace

bool computeNodeTransform(const Node& n, const Rect& r, Mat3x2* out) {
    const NodeMotionExt* mot = n.motionExt();
    float sx = 1.f, sy = 1.f, rot = 0.f;
    Point tr{};
    if (mot && mot->initialized) {
        sx = mot->presentedScaleX;
        sy = mot->presentedScaleY;
        rot = mot->presentedRotate;
        tr = Point{ mot->presentedTranslate.x + mot->flipOffset.x,
                    mot->presentedTranslate.y + mot->flipOffset.y };
    } else if ((n.mod.set & kModTransform) != 0) {
        sx = n.mod.scaleFactor;
        sy = n.mod.scaleFactorY;
        rot = n.mod.rotationDeg;
        tr = n.mod.translateOffset;
    } else {
        return false;
    }
    const bool hasScale = std::fabs(sx - 1.f) > 1e-4f || std::fabs(sy - 1.f) > 1e-4f;
    const bool hasRotate = std::fabs(rot) > 1e-4f;
    const bool hasTranslate = std::fabs(tr.x) > 1e-4f || std::fabs(tr.y) > 1e-4f;
    if (!hasScale && !hasRotate && !hasTranslate) return false;

    const Point pivot{ r.x + r.w * n.mod.originX, r.y + r.h * n.mod.originY };
    Mat3x2 m{};
    if (hasScale) m = Mat3x2::scaleAbout(sx, sy, pivot);
    if (hasRotate) m = m * Mat3x2::rotateAbout(rot, pivot);
    if (hasTranslate) {
        m.dx += tr.x;
        m.dy += tr.y;
    }
    if (out) *out = m;
    return true;
}

Rect transformRectBounds(const Rect& r, const Mat3x2& m) {
    const Point p0 = m.transformPoint({ r.x, r.y });
    const Point p1 = m.transformPoint({ r.right(), r.y });
    const Point p2 = m.transformPoint({ r.right(), r.bottom() });
    const Point p3 = m.transformPoint({ r.x, r.bottom() });
    const float x0 = std::min({ p0.x, p1.x, p2.x, p3.x });
    const float y0 = std::min({ p0.y, p1.y, p2.y, p3.y });
    const float x1 = std::max({ p0.x, p1.x, p2.x, p3.x });
    const float y1 = std::max({ p0.y, p1.y, p2.y, p3.y });
    return Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
}

namespace {

bool nodeHasOwnPaint(const Node& n) {
    if ((n.mod.set & kModBackground) && n.mod.bg.a() > 0) return true;
    if ((n.mod.set & kModBorder) && n.mod.borderColor.a() > 0) return true;
    if (n.textSelFrom >= 0 && n.textSelTo > n.textSelFrom && n.visual) return true;
    if (n.visual && (n.draw || n.drawOver || Templates::get(n.kind))) return true;
    return false;
}

void unionRect(Rect& acc, bool& has, const Rect& r) {
    if (r.w <= 0.f || r.h <= 0.f) return;
    if (!has) {
        acc = r;
        has = true;
        return;
    }
    const float x0 = std::min(acc.x, r.x);
    const float y0 = std::min(acc.y, r.y);
    const float x1 = std::max(acc.right(), r.right());
    const float y1 = std::max(acc.bottom(), r.bottom());
    acc = Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
}

void gatherVisualBounds(const Node& n, Point origin, bool applySelfTransform, Rect& acc, bool& has) {
    const Rect r{ origin.x + n.frame.x, origin.y + n.frame.y, n.frame.w, n.frame.h };
    const bool isWorld = (n.layout == LayoutKind::World);
    if (!isWorld && (r.w <= 0.f || r.h <= 0.f)) return;
    if (effectiveNodeOpacity(n) <= 0.002f) return;

    Rect localAcc{};
    bool localHas = false;
    if (!isWorld && nodeHasOwnPaint(n)) unionRect(localAcc, localHas, r);

    const bool clips = ((n.mod.set & kModClip) != 0 && n.mod.clipToBounds) || n.layout == LayoutKind::Scroll;
    if (clips) {
        if (!n.children.empty()) unionRect(localAcc, localHas, r);
    } else {
        const Point childOrigin{ r.x + n.mod.pad.l, r.y + n.mod.pad.t };
        for (const auto& child : n.children) {
            gatherVisualBounds(*child, childOrigin, true, localAcc, localHas);
        }
    }
    if (!localHas) return;
    if (applySelfTransform) {
        Mat3x2 t{};
        if (computeNodeTransform(n, r, &t)) localAcc = transformRectBounds(localAcc, t);
    }
    unionRect(acc, has, localAcc);
}

// 覆盖最大高斯阴影外扩（blur<=36 -> pad<=46 DIP）、箭头深度与焦点光环，底边额外覆盖 offsetY
constexpr float kVisualOutsetXY = 52.f;
constexpr float kVisualOutsetBottom = 60.f;

Rect expandVisualOutset(const Rect& r) {
    return Rect{ r.x - kVisualOutsetXY, r.y - kVisualOutsetXY,
                 r.w + kVisualOutsetXY * 2.f, r.h + kVisualOutsetXY + kVisualOutsetBottom };
}

Rect computeOpacityLayerBounds(const Node& n, const Rect& r) {
    Rect bbox{};
    bool has = false;
    gatherVisualBounds(n, Point{ r.x - n.frame.x, r.y - n.frame.y }, false, bbox, has);
    if (!has) bbox = r;
    return expandVisualOutset(bbox);
}

// 绘制回调期间用 RAII 维护当前节点在窗口空间的局部脏区包围盒（供 requestPaintFrame 自动局部标脏）
struct ScopedPaintNodeBounds {
    View* view = nullptr;
    bool prevHas = false;
    Rect prevBounds{};

    ScopedPaintNodeBounds(const Mat3x2& worldTransform, const Rect& worldClip, const Rect& localRect)
        : view(currentViewOrNull()) {
        if (!view) return;
        prevHas = view->hasCurrentPaintNodeBounds();
        prevBounds = view->currentPaintNodeBounds();
        view->setCurrentPaintState(worldTransform, worldClip);
        const Rect expanded{ localRect.x - 8.f, localRect.y - 8.f, localRect.w + 16.f, localRect.h + 16.f };
        view->setCurrentPaintNodeBounds(view->mapPaintRectToWindow(expanded).intersect(worldClip));
    }
    ~ScopedPaintNodeBounds() {
        if (!view) return;
        if (prevHas) view->setCurrentPaintNodeBounds(prevBounds);
        else view->clearCurrentPaintNodeBounds();
    }
};

}  // namespace

void paintNodeRec(Node& n, Canvas& c, Point origin, const Rect& cullRect,
                  const Mat3x2& worldTransform, const Rect& worldClip) {
    if (cullRect.empty() || n.overlayAnchorHidden()) return;
    const Rect r{ origin.x + n.frame.x, origin.y + n.frame.y, n.frame.w, n.frame.h };
    const bool isWorld = (n.layout == LayoutKind::World);
    if (!isWorld && (r.w <= 0.f || r.h <= 0.f)) return;

    const float opacity = effectiveNodeOpacity(n);
    const bool hasOpacity = opacity < 0.999f;
    if (hasOpacity && opacity <= 0.002f) return;

    Mat3x2 transform{};
    const bool hasTransform = computeNodeTransform(n, r, &transform);
    Rect localCull = cullRect;
    if (hasTransform) {
        Mat3x2 inv{};
        if (!transform.invert(&inv)) return;  // 退化矩阵（如 scale(0)）无可见像素
        localCull = transformRectBounds(cullRect, inv);
        if (localCull.empty()) return;
    }

    const bool clipChildren = (n.mod.set & kModClip) != 0 && n.mod.clipToBounds;
    const ScrollExt* sc = (n.layout == LayoutKind::Scroll) ? n.scrollExt() : nullptr;
    const bool scroll = (sc != nullptr);
    const bool selfVisible = !isWorld && !expandVisualOutset(r).intersect(localCull).empty();

    // 叶子节点与裁剪容器（Scroll / kModClip）的所有可见像素均受限于自身外扩包围盒
    if (!selfVisible && (n.children.empty() || clipChildren || scroll)) return;

    // 纯背景/纯描边叶子（无子节点、无 visual/draw、无背景与描边重叠）：直接缩放颜色 alpha，免开离屏 RT
    const bool hasBg = (n.mod.set & kModBackground) != 0 && n.mod.bg.a() > 0;
    const bool hasBorder = (n.mod.set & kModBorder) != 0 && n.mod.borderColor.a() > 0;
    const bool flatOpacityLeaf = hasOpacity && n.children.empty() && !n.visual && !n.draw && !n.drawOver &&
                                 !scroll && !(hasBg && hasBorder);
    const bool useOpacityLayer = hasOpacity && !flatOpacityLeaf;

    Rect opacityLayerBounds{};
    if (useOpacityLayer) {
        opacityLayerBounds = computeOpacityLayerBounds(n, r);
        if (opacityLayerBounds.intersect(localCull).empty()) return;
    }

    const Point childOrigin{ r.x + n.mod.pad.l, r.y + n.mod.pad.t };
    const float gutterV = sc ? sc->reservedGutterV : 0.f;
    const float gutterH = sc ? sc->reservedGutterH : 0.f;
    const Rect scrollClip{ childOrigin.x, childOrigin.y, std::max(0.f, r.w - n.mod.pad.horizontal() - gutterV),
                           std::max(0.f, r.h - n.mod.pad.vertical() - gutterH) };
    Rect childCull = localCull;
    if (clipChildren) childCull = childCull.intersect(r);
    if (scroll) childCull = childCull.intersect(scrollClip);
    const bool drawChildren = !n.children.empty() && !childCull.empty();
    const bool drawScrollBar = scroll && selfVisible && (sc->thumb.w > 0.f || sc->thumbX.w > 0.f);

    if (!selfVisible && !drawChildren && !drawScrollBar) return;

    const Mat3x2 nextWorldTransform = hasTransform ? (transform * worldTransform) : worldTransform;
    Rect nextWorldClip = worldClip;
    if (clipChildren) nextWorldClip = nextWorldClip.intersect(transformRectBounds(r, nextWorldTransform));
    if (scroll) nextWorldClip = nextWorldClip.intersect(transformRectBounds(scrollClip, nextWorldTransform));

    // 仅在即将压入离屏透明度层（layerDepth_ > 0 无法实时采样主背板）时预捕获主背板：
    // 浮层淡入/淡出无闪变，同时避免非离屏节点（如 PaintBox / DockSpace）在自身绘制前错采旧背板
    bool openedBackdropScope = false;
    if (useOpacityLayer && (n.usesBackdrop() || (n.isOverlay() && !n.backdropProbed()))) {
        const Rect worldR = transformRectBounds(r, nextWorldTransform);
        openedBackdropScope = c.beginBackdropScope(worldR);
    }

    // 先压变换再压透明度层：layerBounds 落在节点局部坐标，由后端按当前变换精确映射到设备像素
    if (hasTransform) c.pushTransform(transform);
    if (useOpacityLayer) c.pushOpacity(opacity, opacityLayerBounds);

    if (selfVisible) {
        paintBackground(c, n, r, flatOpacityLeaf ? opacity : 1.f);

        if (n.visual) {
            n.visual->bounds = r;
            n.visual->content = Rect{ r.x + n.mod.pad.l, r.y + n.mod.pad.t,
                                      std::max(0.f, r.w - n.mod.pad.horizontal()),
                                      std::max(0.f, r.h - n.mod.pad.vertical()) };
            n.visual->hoverT = n.hoverT;
            n.visual->activeT = n.activeT;
            n.visual->focusT = n.focusT;
        }
        // 选区底色铺在文字之下：同一节点先铺后画，文字不会被盖住
        if (n.textSelFrom >= 0 && n.textSelTo > n.textSelFrom && n.visual) {
            const TextSpanHost& span = detail::textSpanHost();
            if (span.highlight) span.highlight(span.user, n.visual.get(), n.textSelFrom, n.textSelTo, c);
        }
        if (n.visual && (n.draw || Templates::get(n.kind))) {
            ScopedPaintNodeBounds boundsScope(nextWorldTransform, worldClip, r);
            DrawFn fn = Templates::get(n.kind);
            if (!fn) fn = n.draw;
            // 只覆盖交互位；disabled/checked/selected/loading 由组件自己写（08 §3）
            n.visual->state = (n.visual->state & ~(kHover | kActive | kFocus)) |
                              (n.state & (kHover | kActive | kFocus));
            if (!openedBackdropScope) (void)c.takeBackdropBlurUsed();
            fn(n.visual.get(), c);
            if (!openedBackdropScope && c.takeBackdropBlurUsed()) {
                n.setFlag(kNodeUsesBackdrop, true);
            }
        }
    }

    const bool pushChildClip = clipChildren && (drawChildren || drawScrollBar);
    if (pushChildClip) {
        if ((n.mod.set & kModRadius) != 0 && n.mod.corner > 0.f) c.pushRoundRectClip(r, n.mod.corner);
        else c.pushClip(r);
    }

    if (drawChildren) {
        if (scroll) c.pushClip(scrollClip);
        Point inner = childOrigin;
        if (scroll) {
            if (sc->spec.bothAxes) {
                inner.x -= sc->offsetX;
                inner.y -= sc->offset;
            } else if (sc->spec.axis == Orientation::Horizontal) {
                inner.x -= sc->offset;
            } else {
                inner.y -= sc->offset;
            }
        }
        for (auto& child : n.children) paintNodeRec(*child, c, inner, childCull, nextWorldTransform, nextWorldClip);
        if (scroll) c.popClip();
    }

    // 滚动条自绘：支持主题令牌 scrollbar.width / scrollbar.thumb / scrollbar.thumb.hover 覆写
    if (drawScrollBar) {
        const TokenId thumbTok = Theme::current().find("scrollbar.thumb");
        const TokenId thumbHoverTok = Theme::current().find("scrollbar.thumb.hover");
        const bool customPalette = (thumbTok != kInvalidToken);
        auto paintOneBar = [&](const Rect& trackRect, const Rect& baseThumb, bool vertical,
                               float hoverT, float visibleT, bool dragging) {
            if (baseThumb.w <= 0.f || baseThumb.h <= 0.f) return;
            const float barOp = std::clamp(sc->spec.barOpacity, 0.f, 1.f);
            if (barOp <= 0.01f) return;

            // 未激活时更纤细轻盈，悬停/拖拽时平滑舒展为完整胶囊，始终稳居中于独立槽内不越界
            const float activeT = dragging ? 1.f : hoverT;
            const float restSlim = (vertical ? baseThumb.w : baseThumb.h) >= 4.5f ? 1.f : 0.5f;
            const float delta = -restSlim * (1.f - activeT) * (1.f - 0.6f * visibleT) + 1.f * activeT;
            Rect thumb = baseThumb;
            if (vertical) {
                thumb.x -= delta * 0.5f;
                thumb.w = std::max(2.5f, thumb.w + delta);
                const float maxRight = baseThumb.right() + 0.5f;
                if (thumb.right() > maxRight) thumb.x = maxRight - thumb.w;
            } else {
                thumb.y -= delta * 0.5f;
                thumb.h = std::max(2.5f, thumb.h + delta);
                const float maxBottom = baseThumb.bottom() + 0.5f;
                if (thumb.bottom() > maxBottom) thumb.y = maxBottom - thumb.h;
            }

            // 悬停/拖拽时淡入极淡圆角轨道底色，提供清晰可拖拽边界感，静默期完全隐形
            if (activeT > 0.02f && trackRect.w > 0.f && trackRect.h > 0.f) {
                const float railW = (vertical ? baseThumb.w : baseThumb.h) + 2.f;
                const Rect rail = vertical
                                      ? Rect{ baseThumb.x + (baseThumb.w - railW) * 0.5f, trackRect.y, railW, trackRect.h }
                                      : Rect{ trackRect.x, baseThumb.y + (baseThumb.h - railW) * 0.5f, trackRect.w, railW };
                const Color railCol = Tok::color(Tk::kColorTextSecondary).withAlpha(0.06f * activeT * barOp);
                c.fillRoundRect(rail, railW * 0.5f, railCol);
            }

            if (customPalette) {
                const Color idleCol = Tok::color(thumbTok);
                const Color hoverCol = (thumbHoverTok != kInvalidToken) ? Tok::color(thumbHoverTok) : idleCol;
                const Color blended = idleCol.mix(hoverCol, activeT);
                // 未激活静默态更透明（22% 基底），滚动中平滑提亮至 78%，悬停/拖拽平滑满幅 100%
                const float vis = (0.22f + 0.56f * visibleT + 0.22f * activeT) * barOp;
                if (vis > 0.01f) {
                    c.fillRoundRect(thumb, std::min(thumb.w, thumb.h) * 0.5f,
                                    blended.withAlpha((blended.a() / 255.f) * vis));
                }
                return;
            }
            // 默认主题色板：静默期极轻（~7%），滚动中柔和清晰（~28%），悬停/拖拽（~48%）
            const float alpha = (0.07f + 0.21f * visibleT + 0.20f * activeT) * barOp;
            if (alpha > 0.01f) {
                const Color bar = Tok::color(Tk::kColorTextSecondary).withAlpha(alpha);
                c.fillRoundRect(thumb, std::min(thumb.w, thumb.h) * 0.5f, bar);
            }
        };
        const bool primaryVertical = sc->spec.bothAxes || sc->spec.axis == Orientation::Vertical;
        paintOneBar(sc->track, sc->thumb, primaryVertical, sc->barHoverT, sc->barVisibleT, sc->barDragging);
        if (sc->spec.bothAxes) {
            paintOneBar(sc->trackX, sc->thumbX, false, sc->barHoverTX, sc->barVisibleTX, sc->barDraggingX);
        }
    }

    if (pushChildClip) c.popClip();

    if (selfVisible && n.visual && n.drawOver) {
        ScopedPaintNodeBounds boundsScope(nextWorldTransform, worldClip, r);
        n.visual->state = (n.visual->state & ~(kHover | kActive | kFocus)) |
                          (n.state & (kHover | kActive | kFocus));
        n.visual->hoverT = n.hoverT;
        n.visual->activeT = n.activeT;
        n.visual->focusT = n.focusT;
        n.drawOver(n.visual.get(), c);
    }

    if (useOpacityLayer) c.popOpacity();
    if (hasTransform) c.popTransform();
    if (openedBackdropScope) {
        n.setFlag(kNodeUsesBackdrop, c.endBackdropScope());
        n.setFlag(kNodeBackdropProbed, true);
    }
}

void paintNode(Node& n, Canvas& c, Point origin, const Rect& cullRect, const Rect& viewport) {
    // cullRect 负责裁剪本趟绘制；worldClip 维持完整窗口裁剪，避免局部绘制时 requestPaintFrame 截断节点脏区
    paintNodeRec(n, c, origin, cullRect, Mat3x2{}, viewport);
}

// ---------------- 命中测试 ----------------
namespace {

Node* hitNode(Node& n, Point pt, Point origin, bool respectClip) {
    if (n.overlayAnchorHidden()) return nullptr;
    if (effectiveNodeOpacity(n) <= 0.002f) return nullptr;
    const Rect r{ origin.x + n.frame.x, origin.y + n.frame.y, n.frame.w, n.frame.h };
    Point localPt = pt;
    Mat3x2 transform{};
    if (computeNodeTransform(n, r, &transform)) {
        Mat3x2 inv{};
        if (!transform.invert(&inv)) return nullptr;
        localPt = inv.transformPoint(pt);
    }

    Rect hitRect = r;
    if (n.hitSlop > 0.f) hitRect = Rect{ r.x - n.hitSlop, r.y - n.hitSlop, r.w + 2 * n.hitSlop, r.h + 2 * n.hitSlop };
    const bool clipBounds = respectClip && (n.mod.set & kModClip) != 0 && n.mod.clipToBounds;
    const ScrollExt* sc = (n.layout == LayoutKind::Scroll) ? n.scrollExt() : nullptr;
    const bool clipScroll = respectClip && sc != nullptr;
    bool allowChildren = !n.inert();
    if (clipBounds && !r.contains(localPt)) allowChildren = false;
    if (allowChildren && clipScroll) {
        const float hitGutterV = sc ? sc->reservedGutterV : 0.f;
        const float hitGutterH = sc ? sc->reservedGutterH : 0.f;
        const Rect innerClip{ r.x + n.mod.pad.l, r.y + n.mod.pad.t,
                              std::max(0.f, r.w - n.mod.pad.horizontal() - hitGutterV),
                              std::max(0.f, r.h - n.mod.pad.vertical() - hitGutterH) };
        if (!innerClip.contains(localPt)) allowChildren = false;
    }
    if (allowChildren) {
        const Point childOrigin{ r.x + n.mod.pad.l, r.y + n.mod.pad.t };
        Point inner = childOrigin;
        if (sc) {
            if (sc->spec.bothAxes) {
                inner.x -= sc->offsetX;
                inner.y -= sc->offset;
            } else if (sc->spec.axis == Orientation::Horizontal) {
                inner.x -= sc->offset;
            } else {
                inner.y -= sc->offset;
            }
        }
        // 后绘制的先测（逆序）；先测子节点以便子节点的 hitSlop / 溢出不被未设裁剪的父容器截断
        for (auto it = n.children.rbegin(); it != n.children.rend(); ++it) {
            if (Node* hit = hitNode(**it, localPt, inner, respectClip)) return hit;
        }
    }
    if (!hitRect.contains(localPt) || !n.hitTestable()) return nullptr;
    return &n;
}

}  // namespace

Node* hitTest(Node& root, Point pt) { return hitNode(root, pt, { 0.f, 0.f }, true); }

Node* hitTestNode(Node& node, Point pt) {
    if (node.inert() || node.overlayAnchorHidden()) return nullptr;
    Point parentSpacePt = pt;
    if (node.parent != nullptr) {
        Mat3x2 inv{};
        if (!nodeWorldTransform(*node.parent).invert(&inv)) return nullptr;
        parentSpacePt = inv.transformPoint(pt);
    }
    const Point origin{ node.abs.x - node.frame.x, node.abs.y - node.frame.y };
    return hitNode(node, parentSpacePt, origin, true);
}

// 滚动条命中：进入节点时同步应用自身仿射逆变换，确保缩放容器内的滚动条精确可点
Node* scrollBarHit(Node& n, Point pt, bool* outHorizontal) {
    if (!n.visible() || n.inert() || n.overlayAnchorHidden()) return nullptr;
    Point localPt = pt;
    Mat3x2 transform{};
    if (computeNodeTransform(n, n.abs, &transform)) {
        Mat3x2 inv{};
        if (!transform.invert(&inv)) return nullptr;
        localPt = inv.transformPoint(pt);
    }
    if (n.hitTestable() && n.layout == LayoutKind::Scroll) {
        if (const ScrollExt* sc = n.scrollExt()) {
            if (sc->track.contains(localPt)) {
                if (outHorizontal) *outHorizontal = (!sc->spec.bothAxes && sc->spec.axis == Orientation::Horizontal);
                return &n;
            }
            if (sc->spec.bothAxes && sc->trackX.contains(localPt)) {
                if (outHorizontal) *outHorizontal = true;
                return &n;
            }
        }
    }
    const bool clipped = ((n.mod.set & kModClip) != 0 && n.mod.clipToBounds) || n.layout == LayoutKind::Scroll;
    if (clipped && !n.abs.contains(localPt)) return nullptr;
    for (auto it = n.children.rbegin(); it != n.children.rend(); ++it) {
        if (Node* hit = scrollBarHit(**it, localPt, outHorizontal)) return hit;
    }
    return nullptr;
}

Mat3x2 nodeWorldTransform(const Node& n) {
    Mat3x2 m{};
    bool hasAny = false;
    for (const Node* p = &n; p != nullptr; p = p->parent) {
        Mat3x2 t{};
        if (computeNodeTransform(*p, p->abs, &t)) {
            m = hasAny ? (m * t) : t;
            hasAny = true;
        }
    }
    return m;
}

Point windowToNodeLocal(const Node& n, Point winPt) {
    const Mat3x2 world = nodeWorldTransform(n);
    Mat3x2 inv{};
    Point absPt = winPt;
    if (world.invert(&inv)) absPt = inv.transformPoint(winPt);
    return Point{ absPt.x - n.abs.x, absPt.y - n.abs.y };
}

Rect nodeLocalToWindowRect(const Node& n, Rect localRect) {
    const Rect absRect{ n.abs.x + localRect.x, n.abs.y + localRect.y, localRect.w, localRect.h };
    return transformRectBounds(absRect, nodeWorldTransform(n));
}

// ---------------- 焦点顺序 ----------------
void collectFocusables(Node& n, std::vector<Node*>& out) {
    if (n.inert() || n.overlayAnchorHidden() || !n.visible()) return;
    if (n.focusable()) out.push_back(&n);
    for (auto& c : n.children) collectFocusables(*c, out);
}

void collectAll(Node& n, std::vector<Node*>& out) {
    out.push_back(&n);
    for (auto& c : n.children) collectAll(*c, out);
}

}  // namespace el::detail
