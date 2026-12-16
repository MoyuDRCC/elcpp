// DockSpace 声明式组件实现：递归分栏、横向滚动标签条、拖拽双卡预览、窗格闪光、浮窗阻力弹簧回弹与 keepMounted 保活。
#include "el/widgets/dock_space.h"

#include "dock_space_internal.h"
#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/dropdown.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>

namespace el::ui {
namespace {

using detail::AddTabBtnVisual;
using detail::clampFloatRectWithInset;
using detail::computeReleaseVelocity;
using detail::DockOverlayVisual;
using detail::DockUiState;
using detail::drawAddTabBtn;
using detail::drawDockOverlay;
using detail::drawFloatActionBtn;
using detail::drawHandle;
using detail::drawPaneChrome;
using detail::drawStripScrollOverlay;
using detail::drawTabChip;
using detail::drawTabSlot;
using detail::estimateFlatTabWidth;
using detail::FloatActionBtnVisual;
using detail::HandleVisual;
using detail::isCancelledPointerUp;
using detail::observeDockHostSize;
using detail::PaneChromeVisual;
using detail::recordFloatSample;
using detail::resistedFloatRect;
using detail::resolveHoverDropZone;
using detail::SizeObserverVisual;
using detail::startFloatSpring;
using detail::stepFloatSpring;
using detail::StripScrollOverlayVisual;
using detail::TabChipVisual;
using detail::tabCloseRect;
using detail::TabSlotVisual;

}  // namespace

void DockSpace(const DockSpaceProps& props, Modifier m) {
    auto modelHolder = UseMemo<std::shared_ptr<dock::DockModel>>(1, [] {
        return std::make_shared<dock::DockModel>();
    });
    std::shared_ptr<dock::DockModel> model = props.model ? props.model : modelHolder;
    const uint64_t modelSalt =
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(model.get())) * 11400714819323198485ull;

    auto revState = UseState<uint64_t>(model->version());
    auto uiPtr = UseMemo<std::shared_ptr<DockUiState>>(2, [] { return std::make_shared<DockUiState>(); });
    auto uiRevState = UseState<uint64_t>(0);
    auto measuredSizeState = UseState<Size>(Size{ 0.f, 0.f });
    auto hostRefHolder = UseMemo<std::shared_ptr<NodeRef>>(3, [] { return std::make_shared<NodeRef>(); });

    UseEffectCleanup(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(model.get())), [model, revState]() -> std::function<void()> {
        if (!model) return {};
        std::weak_ptr<dock::DockModel> weakModel = model;
        const uint64_t tok = model->addChangeListener([weakModel, revState] {
            if (auto mPtr = weakModel.lock()) {
                if (revState.valid()) revState.set(mPtr->version());
            }
        });
        return [model, tok] { model->removeChangeListener(tok); };
    });

    (void)revState.get();
    (void)uiRevState.get();
    DockUiState& ui = *uiPtr;

    // 同步宿主下发的 600ms 窗格内发光闪烁信号
    if (props.flashSerial != 0 && props.flashSerial != ui.seenFlashSerial) {
        ui.seenFlashSerial = props.flashSerial;
        ui.activeFlashPane = props.flashPaneId;
        ui.flashStartMs = animationNowMs();
    }

    const Size observedSize = measuredSizeState.get();
    bool hostMeasured = (observedSize.w > 10.f);
    Rect hostRect{ 0.f, 0.f, observedSize.w > 10.f ? observedSize.w : 800.f,
                   observedSize.h > 10.f ? observedSize.h : 480.f };
    if (hostRefHolder->valid()) {
        Rect measured{};
        if (nodeRect(*hostRefHolder, &measured) && measured.w > 10.f && measured.h > 10.f) {
            hostRect = measured;
            hostMeasured = true;
        }
    }
    const Rect localViewport{ 0.f, 0.f, hostRect.w, hostRect.h };
    const dock::LayoutGeometry geom = model->computeLayout(localViewport, props.handleThickness);
    const dock::DockState& ds = model->state();

    struct TabPlacement {
        Rect contentLocal{};
        bool visible = false;
        bool isFloat = false;
    };
    std::unordered_map<uint64_t, TabPlacement> tabPlacements;
    const float insetX = props.islandsMode ? 1.f : (props.flatChrome ? 0.f : 1.f);
    const float insetY = props.islandsMode ? 1.f : (props.flatChrome ? 0.f : 1.f);
    const float chipHGlobal = props.ideaTabs ? props.tabBarHeight : (props.flatChrome ? 28.f : props.tabBarHeight);
    const bool wrapFlow = props.wrapTabs && (props.flatChrome || props.ideaTabs);

    struct PaneTabLayout {
        float effectiveBarH = 34.f;
        float row0MaxW = 48.f;
        std::vector<float> tabWidths;
        std::vector<std::vector<size_t>> wrappedRows;
    };
    std::unordered_map<uint64_t, PaneTabLayout> paneTabLayouts;

    for (size_t pi = 0; pi < geom.dockedPanes.size(); ++pi) {
        const auto& pl = geom.dockedPanes[pi];
        const dock::DockPane* pane = model->findPane(pl.paneId);
        if (!pane) continue;
        const bool isTopRight = (pi + 1 == geom.dockedPanes.size());
        const bool showAdd = props.onAddTab && (!props.canAddTab || props.canAddTab(pl.paneId));
        const bool hasCustomActions =
            static_cast<bool>(props.renderPaneActionsWithWidth) || static_cast<bool>(props.renderPaneActions);
        const float reserveRight = hasCustomActions ? (isTopRight ? 98.f : 34.f) : 96.f;
        const float addReserve = showAdd ? 32.f : 0.f;
        const float overflowReserve = wrapFlow ? 0.f : 28.f;
        const float maxRow0W = std::max(48.f, pl.bounds.w - reserveRight - addReserve - overflowReserve - 16.f);

        PaneTabLayout ptl;
        ptl.row0MaxW = maxRow0W;
        ptl.tabWidths.reserve(pane->tabs.size());
        const bool isLoneQuiet =
            (props.flatChrome && !props.ideaTabs) && pane->tabs.size() == 1 &&
            model->findTab(pane->tabs.front()) && !model->findTab(pane->tabs.front())->closable;
        for (dock::TabId tid : pane->tabs) {
            const dock::DockTab* tab = model->findTab(tid);
            const float w = (props.flatChrome || props.ideaTabs)
                                ? (tab ? estimateFlatTabWidth(*tab, isLoneQuiet) : 80.f)
                                : (pane->tabs.empty() ? 140.f
                                                      : std::clamp((pl.bounds.w - 96.f) / pane->tabs.size(), 78.f, 168.f));
            ptl.tabWidths.push_back(w);
        }

        if (wrapFlow && !pane->tabs.empty()) {
            const float nextRowMaxW = std::max(48.f, pl.bounds.w - 16.f);
            float curW = 0.f;
            ptl.wrappedRows.emplace_back();
            for (size_t idx = 0; idx < pane->tabs.size(); ++idx) {
                const float w = ptl.tabWidths[idx];
                const float limit = (ptl.wrappedRows.size() == 1) ? maxRow0W : nextRowMaxW;
                const float addW = ptl.wrappedRows.back().empty() ? w : (2.f + w);
                if (!ptl.wrappedRows.back().empty() && curW + addW > limit) {
                    ptl.wrappedRows.emplace_back();
                    curW = 0.f;
                }
                ptl.wrappedRows.back().push_back(idx);
                curW += (ptl.wrappedRows.back().size() == 1 ? w : (2.f + w));
            }
            const size_t rc = std::max<size_t>(1, ptl.wrappedRows.size());
            ptl.effectiveBarH = (rc <= 1) ? props.tabBarHeight : (static_cast<float>(rc) * chipHGlobal + 4.f);
        } else {
            ptl.effectiveBarH = props.tabBarHeight;
        }
        paneTabLayouts[pl.paneId.v] = std::move(ptl);

        if (pane->activeTab.valid()) {
            const float contentTopOffset = paneTabLayouts[pl.paneId.v].effectiveBarH + (props.ideaTabs ? 1.f : 0.f);
            const Rect cRect{ pl.bounds.x + insetX, pl.bounds.y + contentTopOffset,
                              std::max(0.f, pl.bounds.w - insetX * 2.f),
                              std::max(0.f, pl.bounds.h - contentTopOffset - insetY) };
            tabPlacements[pane->activeTab.v] = TabPlacement{ cRect, true, false };
            if (cRect.w > 16.f && cRect.h > 16.f) {
                ui.lastKnownTabSizes[pane->activeTab.v] = Size{ cRect.w, cRect.h };
            }
        }
    }
    for (const auto& fid : ds.floats) {
        const dock::DockPane* fp = model->findPane(fid);
        if (!fp || !fp->activeTab.valid()) continue;
        tabPlacements[fp->activeTab.v] = TabPlacement{ fp->floatRect, true, true };
    }

    const float tabBarH = props.tabBarHeight;
    const float handleThick = props.handleThickness;
    auto closeTabs = [model, beforeClose = props.beforeClose, onTabClosed = props.onTabClosed](
                         dock::PaneId pane, std::span<const dock::TabId> candidates,
                         dock::TabId activateAfter = {}, bool includePinned = false) {
        std::vector<dock::TabId> approved;
        for (dock::TabId id : candidates) {
            const dock::DockTab* tab = model->findTab(id);
            if (!tab || !tab->closable || (!includePinned && tab->pinned) || model->ownerPaneOf(id) != pane) continue;
            const dock::DockTab snapshot = *tab;
            if (!beforeClose || beforeClose(snapshot)) approved.push_back(id);
        }
        for (const auto& tab : model->closeTabs(pane, approved, activateAfter, includePinned)) {
            if (onTabClosed) onTabClosed(tab);
        }
    };
    auto closeOneTab = [model, closeTabs](dock::TabId id) {
        closeTabs(model->ownerPaneOf(id), std::span{ &id, 1u }, {}, false);
    };

    auto attachTabChipEvents = [&](EmitSpec& tspec, std::shared_ptr<TabChipVisual> tvis,
                                   dock::TabId tid, const dock::DockTab& tab, bool enableContextMenu) {
        const bool flat = props.flatChrome;
        const bool renderFloatsLocal = props.renderFloats;
        const float floatTopInset = props.floatTopInset;
        tspec.onEvent = [model, uiPtr, uiRevState, tvis, tid, tabVal = tab, closeOneTab,
                         allowSplit = props.allowSplit, horizontalOnly = props.horizontalSplitOnly,
                         allowFloat = props.allowFloat, onDetach = props.onDetachTabToWindow,
                         onInteract = props.onPaneInteract, onLayoutChanged = props.onLayoutChanged,
                         tabBarH, handleThick, hostRefHolder, enableContextMenu, flat,
                         renderFloatsLocal, floatTopInset](Event& e) -> bool {
            // 直接使用事件本地坐标 e.pos 命中标签及关闭按钮，避免分栏偏移或横向滚动带来任何坐标漂移
            const Rect localBounds{ 0.f, 0.f, e.bounds.w, e.bounds.h };
            if (e.type == EventType::PointerDown) {
                if (onInteract) onInteract(model->ownerPaneOf(tid));
                if (e.button == 1 && enableContextMenu) {
                    uiPtr->ctxMenuTabId = tid;
                    uiRevState.set(uiRevState.peek() + 1);
                    e.stop();
                    return true;
                }
                if (e.button == 2) {
                    // 中键按下仅阻断默认行为，松手时再执行关闭（对齐原版 onAuxClick）
                    e.stop();
                    return true;
                }
                if (e.button == 0) {
                    if (uiPtr->ctxMenuTabId.valid()) {
                        uiPtr->ctxMenuTabId = {};
                        uiRevState.set(uiRevState.peek() + 1);
                    }
                    if (!tvis->quiet && tabCloseRect(localBounds, flat).contains(e.pos)) {
                        if (tabVal.pinned) {
                            model->setTabPinned(tid, false);
                            if (onLayoutChanged) onLayoutChanged();
                            e.stop();
                            return true;
                        }
                        if (tabVal.closable) {
                            closeOneTab(tid);
                            e.stop();
                            return true;
                        }
                    }
                    model->activateTab(tid);
                    DockUiState& s = *uiPtr;
                    s.draggingTab = true;
                    s.dragTabId = tid;
                    s.dragStartWin = e.windowPos;
                    s.dragCurWin = e.windowPos;
                    s.dragActive = false;
                    s.hoverTargetPane = {};
                    s.hoverZone = dock::DropZone::None;
                    s.hoverInsertIndex = -1;
                    s.hoverTargetRect = {};
                    s.detachToWindow = false;
                    if (hostRefHolder->valid()) nodeRect(*hostRefHolder, &s.rootAbs);
                    e.stop();
                    return true;
                }
            }
            if (e.type == EventType::PointerMove) {
                if ((tabVal.closable || tabVal.pinned) && !tvis->quiet) {
                    const bool hot = tabCloseRect(localBounds, flat).contains(e.pos);
                    if (tvis->closeHot != hot) {
                        tvis->closeHot = hot;
                        requestRedraw();
                    }
                }
                DockUiState& s = *uiPtr;
                if (s.draggingTab && s.dragTabId == tid) {
                    s.dragCurWin = e.windowPos;
                    const float dist = std::hypot(e.windowPos.x - s.dragStartWin.x,
                                                  e.windowPos.y - s.dragStartWin.y);
                    if (dist > 6.f) s.dragActive = true;
                    if (s.dragActive) {
                        const Point localPt{ e.windowPos.x - s.rootAbs.x, e.windowPos.y - s.rootAbs.y };
                        const Rect vp{ 0.f, 0.f, s.rootAbs.w, s.rootAbs.h };
                        const Size curWinSize = window().size();
                        const bool outsideWindow =
                            e.windowPos.x < 0.f || e.windowPos.y < 0.f ||
                            e.windowPos.x > curWinSize.w || e.windowPos.y > curWinSize.h;
                        s.detachToWindow = outsideWindow && tabVal.allowDetachWindow && static_cast<bool>(onDetach);
                        const int prevInsert = s.hoverInsertIndex;
                        const dock::PaneId prevPane = s.hoverTargetPane;
                        if (s.detachToWindow) {
                            s.hoverTargetPane = {};
                            s.hoverZone = dock::DropZone::None;
                            s.hoverInsertIndex = -1;
                            s.hoverTargetRect = {};
                        } else {
                            resolveHoverDropZone(*model, vp, localPt, tabBarH, handleThick,
                                                 allowSplit, horizontalOnly, allowFloat, tid, s);
                        }
                        if (prevInsert != s.hoverInsertIndex || prevPane != s.hoverTargetPane) {
                            uiRevState.set(uiRevState.peek() + 1);
                        }
                    }
                    requestRedraw();
                    e.stop();
                    return true;
                }
            }
            if (e.type == EventType::PointerLeave) {
                if (tvis->closeHot) {
                    tvis->closeHot = false;
                    requestRedraw();
                }
            }
            if (e.type == EventType::PointerUp && e.button == 2) {
                if (!isCancelledPointerUp(e) && tabVal.closable && !tabVal.pinned &&
                    localBounds.contains(e.pos)) {
                    closeOneTab(tid);
                }
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerUp && e.button == 0) {
                DockUiState& s = *uiPtr;
                if (s.draggingTab && s.dragTabId == tid) {
                    const bool cancelled = isCancelledPointerUp(e) || !model->findTab(tid);
                    const bool active = s.dragActive && !cancelled;
                    const dock::PaneId target = s.hoverTargetPane;
                    const dock::DropZone zone = s.hoverZone;
                    const int insIdx = s.hoverInsertIndex;
                    const Size curWinSize = window().size();
                    const Rect floatVp = renderFloatsLocal
                                             ? Rect{ 0.f, 0.f, s.rootAbs.w, s.rootAbs.h }
                                             : Rect{ 0.f, 0.f, curWinSize.w, curWinSize.h };
                    const Point floatPos = renderFloatsLocal
                                               ? Point{ e.windowPos.x - s.rootAbs.x - 190.f,
                                                        e.windowPos.y - s.rootAbs.y - 20.f }
                                               : Point{ e.windowPos.x - 190.f, e.windowPos.y - 20.f };
                    const Rect floatRect = clampFloatRectWithInset(
                        Rect{ floatPos.x, floatPos.y, 400.f, 320.f }, floatVp,
                        renderFloatsLocal ? 0.f : floatTopInset);
                    const bool detach = s.detachToWindow && active && onDetach;
                    s.draggingTab = false;
                    s.dragActive = false;
                    s.detachToWindow = false;
                    s.hoverTargetPane = {};
                    s.hoverZone = dock::DropZone::None;
                    s.hoverInsertIndex = -1;
                    s.hoverTargetRect = {};
                    s.lastOverlayPane = {};
                    uiRevState.set(uiRevState.peek() + 1);
                    if (detach) {
                        const dock::DockTab snapshot = tabVal;
                        const Rect fb = window().frameBounds();
                        const float borderX = std::max(0.f, (fb.w - curWinSize.w) * 0.5f);
                        const float topFrame = std::max(0.f, fb.h - curWinSize.h - borderX);
                        const Point screenDip{ fb.x + borderX + e.windowPos.x,
                                               fb.y + topFrame + e.windowPos.y };
                        model->closeTab(tid);
                        onDetach(snapshot, screenDip);
                    } else if (active && zone != dock::DropZone::None &&
                               (zone == dock::DropZone::Float || model->findPane(target))) {
                        if (zone == dock::DropZone::Center && insIdx >= 0) {
                            model->moveTab(tid, target, insIdx);
                        } else {
                            model->dropTabOnZone(tid, target, zone, floatRect);
                        }
                        if (onLayoutChanged) onLayoutChanged();
                    } else {
                        requestRedraw();
                    }
                    e.stop();
                    return true;
                }
            }
            return false;
        };
    };

    auto emitDockedPaneChrome = [&](const dock::PaneLayout& pl, bool isTopRight) {
        const dock::DockPane* pane = model->findPane(pl.paneId);
        if (!pane) return;
        const bool isFocused = (ds.focusedPane == pl.paneId);

        const PaneTabLayout* ptlPtr = nullptr;
        if (auto ptit = paneTabLayouts.find(pl.paneId.v); ptit != paneTabLayouts.end()) {
            ptlPtr = &ptit->second;
        }
        const float effectiveBarH = ptlPtr ? ptlPtr->effectiveBarH : props.tabBarHeight;

        auto chromeVis = std::make_shared<PaneChromeVisual>();
        chromeVis->paneBg = props.paneBg;
        chromeVis->focused = isFocused;
        chromeVis->isFloat = false;
        chromeVis->flatChrome = props.flatChrome;
        chromeVis->ideaTabs = props.ideaTabs;
        chromeVis->islandsMode = props.islandsMode;
        chromeVis->islandRadius = props.islandRadius;
        chromeVis->tabBarH = effectiveBarH;

        EmitSpec paneSpec;
        paneSpec.kind = ComponentKind::DockSpace;
        paneSpec.layout = LayoutKind::Column;
        paneSpec.visual = chromeVis;
        paneSpec.draw = drawPaneChrome;
        paneSpec.onEvent = [model, pid = pl.paneId, onInteract = props.onPaneInteract](Event& e) -> bool {
            if (e.type == EventType::PointerDown) {
                model->focusPane(pid);
                if (onInteract) onInteract(pid);
            }
            return false;
        };

        Modifier pm = Mod().fixedWidth(pl.bounds.w).fixedHeight(pl.bounds.h)
                           .translate(pl.bounds.x, pl.bounds.y).clipContent();
        Key((0xDA00000000000000ull ^ pl.paneId.v) + modelSalt, [&] {
            Emit(paneSpec, std::move(pm), [&] {
                const bool showAdd = props.onAddTab && (!props.canAddTab || props.canAddTab(pl.paneId));
                const float chipH = chipHGlobal;
                const Edges barPad = props.ideaTabs ? Edges{ 4.f, 0.f, 4.f, 0.f }
                                                    : (props.flatChrome ? Edges{ 10.f, 10.f, 6.f, 0.f } : Edges{ 4.f, 0.f, 4.f, 0.f });
                const float tabSlotGap = props.ideaTabs ? 0.f : 10.f;
                const bool isLoneQuiet =
                    (props.flatChrome && !props.ideaTabs) && pane->tabs.size() == 1 &&
                    model->findTab(pane->tabs.front()) && !model->findTab(pane->tabs.front())->closable;
                const int dragCaretIdx =
                    (ui.draggingTab && ui.dragActive && ui.hoverTargetPane == pl.paneId && ui.hoverInsertIndex >= 0)
                        ? ui.hoverInsertIndex
                        : -1;
                const auto& tabWidths = ptlPtr ? ptlPtr->tabWidths : std::vector<float>{};
                const float maxStripW = ptlPtr ? ptlPtr->row0MaxW : std::max(48.f, pl.bounds.w - 140.f);

                auto emitSlot = [&](int slotIdx, bool showDiv, bool showCaret) {
                    auto svis = std::make_shared<TabSlotVisual>();
                    svis->showDivider = showDiv;
                    svis->showCaret = showCaret;
                    EmitSpec sspec;
                    sspec.visual = svis;
                    sspec.draw = drawTabSlot;
                    sspec.hitTestable = false;
                    Key(0x5107000000000000ull ^ static_cast<uint64_t>(slotIdx), [&] {
                        Emit(sspec, Mod().fixedWidth(10.f).fixedHeight(chipH));
                    });
                };

                auto emitOneTab = [&](size_t idx) {
                    const dock::TabId tid = pane->tabs[idx];
                    const dock::DockTab* tab = model->findTab(tid);
                    if (!tab) return;
                    const bool isActive = (pane->activeTab == tid);
                    const bool prevActiveChip = (idx > 0 && pane->tabs[idx - 1] == pane->activeTab);
                    const bool caretHere = (dragCaretIdx == static_cast<int>(idx));

                    if ((props.flatChrome && !props.ideaTabs) && (idx > 0 || caretHere)) {
                        emitSlot(static_cast<int>(idx), !isActive && !prevActiveChip && idx > 0, caretHere);
                    }

                    auto tvis = std::make_shared<TabChipVisual>();
                    tvis->tab = *tab;
                    tvis->title = tab->title;
                    tvis->iconName = tab->iconName;
                    tvis->iconColor = tab->iconColor;
                    tvis->titleColor = tab->titleColor;
                    tvis->bgTint = tab->bgTint;
                    tvis->paneBg = props.paneBg;
                    tvis->renderTabIcon = props.renderTabIcon;
                    tvis->active = isActive;
                    tvis->closable = tab->closable;
                    tvis->pinned = tab->pinned;
                    tvis->dirty = tab->dirty;
                    tvis->flatChrome = props.flatChrome;
                    tvis->ideaTabs = props.ideaTabs;
                    tvis->quiet = isLoneQuiet;
                    tvis->dragging = (ui.draggingTab && ui.dragActive && ui.dragTabId == tid);

                    const bool hasOthers = pane->tabs.size() > 1;
                    const bool hasRight = (idx + 1 < pane->tabs.size());
                    const bool enableMenu =
                        static_cast<bool>(props.buildTabContextMenu) || tab->closable || hasOthers ||
                        (props.allowPinTab && tab->pinned);

                    EmitSpec tspec;
                    tspec.visual = tvis;
                    tspec.draw = drawTabChip;
                    tspec.interactionPaint = InteractionPaintPolicy::Animated;
                    attachTabChipEvents(tspec, tvis, tid, *tab, enableMenu);

                    const float tw = idx < tabWidths.size() ? tabWidths[idx] : 100.f;
                    const dock::DockTab tabSnapshot = *tab;
                    Key(tid.v, [&] {
                        auto menuItems = std::make_shared<std::vector<DropdownItem>>();
                        if (enableMenu) {
                            if (props.allowPinTab) {
                                menuItems->push_back(DropdownItem{
                                    .key = L"toggle_pin",
                                    .label = tabSnapshot.pinned
                                                 ? (props.englishLabels ? L"Unpin Tab" : L"取消固定")
                                                 : (props.englishLabels ? L"Pin Tab" : L"固定标签页"),
                                });
                            }
                            menuItems->push_back(DropdownItem{
                                .key = L"close",
                                .label = props.englishLabels ? L"Close" : L"关闭",
                                .disabled = !tabSnapshot.closable || tabSnapshot.pinned,
                            });
                            menuItems->push_back(DropdownItem{
                                .key = L"close_others",
                                .label = props.englishLabels ? L"Close Other Tabs" : L"关闭其他标签页",
                                .disabled = !hasOthers,
                            });
                            if (hasRight) {
                                menuItems->push_back(DropdownItem{
                                    .key = L"close_right",
                                    .label = props.englishLabels ? L"Close Tabs to the Right" : L"关闭右侧标签页",
                                });
                            }
                            if (props.buildTabContextMenu) {
                                props.buildTabContextMenu(tabSnapshot, *menuItems);
                            }
                        }
                        const bool isMenuOpen = enableMenu && (ui.ctxMenuTabId == tid);
                        DropdownProps mdp;
                        mdp.items = menuItems.get();
                        mdp.trigger = DropdownTrigger::Manual;
                        mdp.placement = Placement::BelowStart;
                        mdp.open = &isMenuOpen;
                        if (!props.closeShortcutHint.empty()) {
                            const std::wstring scHint = props.closeShortcutHint;
                            mdp.itemSlot = [scHint](const DropdownItem& item) {
                                Row(Mod().fillMaxWidth().fillMaxHeight().padding(8.f, 0.f)
                                         .gapSize(16.f).alignItems(Align::Center),
                                    [&] {
                                        FontSpec mf = Tok::font(Tk::kFontBase);
                                        mf.size = 12.5f;
                                        Text(TextProps{ .content = item.label,
                                                        .color = item.disabled ? Tk::kColorTextDisabled
                                                                               : Tk::kColorTextPrimary,
                                                        .wrap = false,
                                                        .fontSpec = &mf },
                                             Mod().growWeight(1.f));
                                        if (item.key == L"close" && !item.disabled) {
                                            FontSpec sf = Tok::font(Tk::kFontBase);
                                            sf.size = 11.f;
                                            Text(TextProps{ .content = scHint,
                                                            .color = Tk::kColorTextPlaceholder,
                                                            .wrap = false,
                                                            .fontSpec = &sf });
                                        }
                                    });
                            };
                        }
                        mdp.onVisibleChange = [uiPtr, uiRevState, tid](bool open) {
                            if (!open && uiPtr->ctxMenuTabId == tid) {
                                uiPtr->ctxMenuTabId = {};
                                uiRevState.set(uiRevState.peek() + 1);
                            }
                        };
                        mdp.onCommand = [model, uiPtr, uiRevState, tid, tabSnapshot, closeOneTab,
                                         closeTabs, onCustomCmd = props.onTabContextCommand,
                                         menuItems](std::wstring cmd) {
                            uiPtr->ctxMenuTabId = {};
                            uiRevState.set(uiRevState.peek() + 1);
                            if (cmd == L"toggle_pin") {
                                if (const dock::DockTab* cur = model->findTab(tid)) {
                                    model->setTabPinned(tid, !cur->pinned);
                                }
                            } else if (cmd == L"close") {
                                closeOneTab(tid);
                            } else if (cmd == L"close_others" || cmd == L"close_right") {
                                const dock::PaneId paneId = model->ownerPaneOf(tid);
                                std::vector<dock::TabId> candidates;
                                if (const dock::DockPane* p = model->findPane(paneId)) {
                                    bool pastPivot = false;
                                    for (dock::TabId ot : p->tabs) {
                                        if (ot == tid) {
                                            pastPivot = true;
                                            continue;
                                        }
                                        if (cmd == L"close_right" && !pastPivot) continue;
                                        candidates.push_back(ot);
                                    }
                                }
                                closeTabs(paneId, candidates, cmd == L"close_others" ? tid : dock::TabId{}, false);
                            } else if (onCustomCmd) {
                                onCustomCmd(tabSnapshot, cmd);
                            }
                        };
                        auto emitChipDrop = [&] {
                            Dropdown(mdp, [&] {
                                Emit(tspec, Mod().fixedWidth(tw).fixedHeight(chipH)
                                                .cursorShape(isLoneQuiet ? CursorShape::Arrow : CursorShape::Hand));
                            });
                        };
                        if (!tabSnapshot.tooltip.empty() && !ui.draggingTab && !isMenuOpen) {
                            TooltipProps tp;
                            tp.text = tabSnapshot.tooltip;
                            tp.placement = Placement::BelowCenter;
                            tp.showAfter = 600;
                            tp.showArrow = false;
                            tp.effect = TooltipEffect::Dark;
                            Tooltip(tp, emitChipDrop);
                        } else {
                            emitChipDrop();
                        }
                    });
                };

                auto emitTrailingActions = [&] {
                    if (showAdd) {
                        if (props.flatChrome) {
                            auto addVis = std::make_shared<AddTabBtnVisual>();
                            addVis->dark = Theme::current().dark();
                            EmitSpec addSpec;
                            addSpec.visual = addVis;
                            addSpec.draw = drawAddTabBtn;
                            addSpec.interactionPaint = InteractionPaintPolicy::Animated;
                            addSpec.onEvent = [cb = props.onAddTab, pid = pl.paneId,
                                               onInteract = props.onPaneInteract](Event& e) -> bool {
                                if (e.type == EventType::PointerDown && e.button == 0) {
                                    if (onInteract) onInteract(pid);
                                    cb(pid);
                                    e.stop();
                                    return true;
                                }
                                return false;
                            };
                            auto emitAdd = [&] {
                                Emit(addSpec, Mod().fixedWidth(28.f).fixedHeight(28.f).cursorShape(CursorShape::Hand));
                            };
                            if (!props.addTabTooltip.empty()) {
                                TooltipProps tp;
                                tp.text = props.addTabTooltip;
                                tp.placement = Placement::BelowEnd;
                                tp.showAfter = 500;
                                tp.showArrow = false;
                                tp.effect = TooltipEffect::Dark;
                                Tooltip(tp, emitAdd);
                            } else {
                                emitAdd();
                            }
                        } else {
                            Button(ButtonProps{
                                .label = L"+",
                                .type = ButtonType::Text,
                                .size = ControlSize::Sm,
                                .onClick = [cb = props.onAddTab, pid = pl.paneId] { cb(pid); },
                            });
                        }
                    }

                    Box(Mod().growWeight(1.f).fixedHeight(chipH));

                    if (props.renderPaneActionsWithWidth) {
                        props.renderPaneActionsWithWidth(pl.paneId, isTopRight, pl.bounds.w);
                    } else if (props.renderPaneActions) {
                        props.renderPaneActions(pl.paneId, isTopRight);
                    } else {
                        if (props.allowSplit && pane->tabs.size() >= 2 && model->canSplitMore() && pane->activeTab.valid()) {
                            Button(ButtonProps{
                                .label = L"分栏",
                                .type = ButtonType::Text,
                                .size = ControlSize::Sm,
                                .onClick = [model, pid = pl.paneId, tid = pane->activeTab] {
                                    model->splitPaneWithTab(pid, Orientation::Horizontal, tid, true);
                                },
                            });
                        }
                        if (props.allowFloat && pane->activeTab.valid()) {
                            Button(ButtonProps{
                                .label = L"浮出",
                                .type = ButtonType::Text,
                                .size = ControlSize::Sm,
                                .onClick = [model, tid = pane->activeTab, localViewport] {
                                    const Rect fr = dock::DockModel::clampFloatRect(
                                        Rect{ localViewport.w * 0.25f, localViewport.h * 0.16f, 400.f, 280.f },
                                        localViewport);
                                    model->floatTab(tid, fr);
                                },
                            });
                        }
                    }
                };

                if (wrapFlow) {
                    Column(Mod().fillMaxWidth().fixedHeight(effectiveBarH).padding(barPad).clipContent(),
                           props.onTabBarEvent, [&] {
                               const size_t rc = ptlPtr ? ptlPtr->wrappedRows.size() : 0;
                               if (rc == 0) {
                                   Row(Mod().fillMaxWidth().fixedHeight(chipH).alignItems(Align::Center)
                                           .gapSize(props.ideaTabs ? 2.f : 4.f),
                                       emitTrailingActions);
                               } else {
                                   for (size_t ri = 0; ri < rc; ++ri) {
                                       Key(0x2A900000ull ^ static_cast<uint64_t>(ri), [&] {
                                           Row(Mod().fillMaxWidth().fixedHeight(chipH).alignItems(Align::Center)
                                                   .gapSize(props.ideaTabs ? 2.f : 4.f),
                                               [&] {
                                                   for (size_t idx : ptlPtr->wrappedRows[ri]) {
                                                       emitOneTab(idx);
                                                   }
                                                   if (ri == 0) {
                                                       emitTrailingActions();
                                                   }
                                               });
                                       });
                                   }
                               }
                           });
                } else {
                    Row(Mod().fixedHeight(props.tabBarHeight).padding(barPad)
                             .alignItems(Align::Center).gapSize(props.ideaTabs ? 2.f : (props.flatChrome ? 4.f : 2.f)).clipContent(),
                        props.onTabBarEvent, [&] {
                            float contentW = 0.f;
                            if (props.flatChrome || props.ideaTabs) {
                                for (size_t i = 0; i < pane->tabs.size(); ++i) {
                                    if (tabSlotGap > 0.f && (i > 0 || dragCaretIdx == 0)) contentW += tabSlotGap;
                                    contentW += tabWidths[i];
                                }
                                if (tabSlotGap > 0.f && dragCaretIdx == static_cast<int>(pane->tabs.size())) contentW += tabSlotGap;
                            } else if (!tabWidths.empty()) {
                                contentW = tabWidths[0] * static_cast<float>(pane->tabs.size());
                            }

                            const float stripBoxW = std::min(contentW, maxStripW);
                            const float maxScroll = std::max(0.f, contentW - stripBoxW);
                            float& scrollX = ui.stripScrollX[pl.paneId.v];

                            uint64_t& prevActive = ui.lastActiveTabByPane[pl.paneId.v];
                            float& prevStripW = ui.lastStripBoxWByPane[pl.paneId.v];
                            const bool widthChanged = (prevStripW <= 0.5f || std::fabs(stripBoxW - prevStripW) > 1.f);
                            const bool needReveal =
                                (pane->activeTab.v != prevActive || widthChanged) &&
                                (props.flatChrome || props.ideaTabs) && maxScroll > 0.5f;
                            if (needReveal) {
                                if (hostMeasured) {
                                    prevActive = pane->activeTab.v;
                                    prevStripW = stripBoxW;
                                }
                                float cx = (tabSlotGap > 0.f && dragCaretIdx == 0) ? tabSlotGap : 0.f;
                                for (size_t i = 0; i < pane->tabs.size(); ++i) {
                                    if (i > 0) cx += tabSlotGap;
                                    const float cw = tabWidths[i];
                                    if (pane->tabs[i] == pane->activeTab) {
                                        constexpr float kFade = 24.f;
                                        if (cx < scrollX) scrollX = std::max(0.f, cx - kFade);
                                        else if (cx + cw > scrollX + stripBoxW) scrollX = std::min(maxScroll, cx + cw - stripBoxW + kFade);
                                        break;
                                    }
                                    cx += cw;
                                }
                            } else if (hostMeasured) {
                                prevActive = pane->activeTab.v;
                                prevStripW = stripBoxW;
                            }
                            scrollX = std::clamp(scrollX, 0.f, maxScroll);

                            auto fadeVis = std::make_shared<StripScrollOverlayVisual>();
                            fadeVis->fadeBg = props.paneBg.a() > 0 ? props.paneBg : Tok::color(Tk::kColorBgCard);
                            fadeVis->fadeLeft = props.flatChrome && (scrollX > 1.f);
                            fadeVis->fadeRight = props.flatChrome && (scrollX + stripBoxW < contentW - 1.f);

                            EmitSpec stripSpec;
                            stripSpec.kind = ComponentKind::Box;
                            stripSpec.layout = LayoutKind::Scroll;
                            stripSpec.scroll.axis = Orientation::Horizontal;
                            stripSpec.scroll.showBar = false;
                            stripSpec.scroll.offset = scrollX;
                            stripSpec.scroll.contentExtent = contentW;
                            stripSpec.visual = fadeVis;
                            stripSpec.drawOver = drawStripScrollOverlay;
                            stripSpec.onEvent = [uiPtr, uiRevState, pid = pl.paneId, maxScroll](Event& e) -> bool {
                                if (e.type == EventType::Wheel && maxScroll > 0.5f && e.wheel != 0.f) {
                                    float& sx = uiPtr->stripScrollX[pid.v];
                                    const float next = std::clamp(sx - e.wheel * 48.f, 0.f, maxScroll);
                                    if (std::fabs(next - sx) > 0.25f) {
                                        sx = next;
                                        uiRevState.set(uiRevState.peek() + 1);
                                    }
                                    e.stop();
                                    return true;
                                }
                                return false;
                            };

                            Emit(stripSpec, Mod().fixedWidth(stripBoxW).fixedHeight(chipH).clipContent(), [&] {
                                Row(Mod().fixedHeight(chipH).alignItems(Align::Center), [&] {
                                    for (size_t idx = 0; idx < pane->tabs.size(); ++idx) {
                                        emitOneTab(idx);
                                    }
                                    if ((props.flatChrome && !props.ideaTabs) && dragCaretIdx == static_cast<int>(pane->tabs.size())) {
                                        emitSlot(static_cast<int>(pane->tabs.size()), false, true);
                                    }
                                });
                            });

                            if (maxScroll > 0.5f && !pane->tabs.empty()) {
                                std::vector<DropdownItem> tabPickItems;
                                tabPickItems.reserve(pane->tabs.size());
                                for (dock::TabId otid : pane->tabs) {
                                    if (const dock::DockTab* ot = model->findTab(otid)) {
                                        tabPickItems.push_back(DropdownItem{
                                            .key = std::to_wstring(otid.v),
                                            .label = (otid == pane->activeTab ? L"✓ " : L"   ") + ot->title,
                                            .iconName = ot->iconName,
                                        });
                                    }
                                }
                                Dropdown(
                                    DropdownProps{
                                        .items = &tabPickItems,
                                        .placement = Placement::BelowEnd,
                                        .onCommand = [model](std::wstring cmd) {
                                            try {
                                                dock::TabId pick{ std::stoull(cmd) };
                                                model->activateTab(pick);
                                            } catch (...) {}
                                        },
                                        .maxHeight = 320.f,
                                        .minWidth = 180.f,
                                        .dense = true,
                                    },
                                    [&] {
                                        Button(ButtonProps{
                                                   .label = L"▾",
                                                   .type = ButtonType::Text,
                                                   .size = ControlSize::Sm },
                                               Mod().fixedWidth(22.f).fixedHeight(22.f));
                                    });
                            }
                            emitTrailingActions();
                        });
                }
                if (pane->tabs.empty() && props.emptySlot) {
                    Box(Mod().growWeight(1.f).alignItems(Align::Center).justifyContent(Justify::Center),
                        props.emptySlot);
                }
            });
        });
    };

    Modifier rootMod = std::move(m);
    rootMod.clipContent();

    auto obs = std::make_shared<SizeObserverVisual>();
    obs->measuredSize = measuredSizeState;
    EmitSpec hostSpec;
    hostSpec.kind = ComponentKind::DockSpace;
    hostSpec.layout = LayoutKind::Stack;
    hostSpec.visual = obs;
    hostSpec.draw = observeDockHostSize;
    if (props.onAcceptExternalDrop) {
        hostSpec.onEvent = [model, uiPtr, hostRefHolder, tabBarH, handleThick,
                            allowSplit = props.allowSplit, horizontalOnly = props.horizontalSplitOnly,
                            onAccept = props.onAcceptExternalDrop](Event& e) -> bool {
            DockUiState& s = *uiPtr;
            if (e.type == EventType::DragLeave) {
                if (s.externalDragActive) {
                    s.externalDragActive = false;
                    s.hoverTargetPane = {};
                    s.hoverZone = dock::DropZone::None;
                    s.hoverTargetRect = {};
                    requestRedraw();
                }
                return false;
            }
            if ((e.type == EventType::DragEnter || e.type == EventType::DragOver) && e.drag) {
                if (hostRefHolder->valid()) nodeRect(*hostRefHolder, &s.rootAbs);
                const Point localPt{ e.windowPos.x - s.rootAbs.x, e.windowPos.y - s.rootAbs.y };
                const Rect vp{ 0.f, 0.f, s.rootAbs.w, s.rootAbs.h };
                resolveHoverDropZone(*model, vp, localPt, tabBarH, handleThick,
                                     allowSplit, horizontalOnly, false, {}, s);
                s.externalDragActive = (s.hoverZone != dock::DropZone::None);
                e.dropEffect = s.externalDragActive ? DropEffect::Copy : DropEffect::None;
                requestRedraw();
                if (s.externalDragActive) e.stop();
                return s.externalDragActive;
            }
            if (e.type == EventType::Drop && e.drag) {
                const dock::PaneId targetPane = s.hoverTargetPane;
                const dock::DropZone zone = s.hoverZone;
                s.externalDragActive = false;
                s.hoverTargetPane = {};
                s.hoverZone = dock::DropZone::None;
                s.hoverTargetRect = {};
                requestRedraw();
                if (zone != dock::DropZone::None && onAccept(*e.drag, targetPane, zone)) {
                    e.dropEffect = DropEffect::Copy;
                    e.stop();
                    return true;
                }
            }
            return false;
        };
    }

    const NodeRef hostRef = Emit(hostSpec, std::move(rootMod), [&] {
        // 1. 停靠窗格骨架
        for (size_t i = 0; i < geom.dockedPanes.size(); ++i) {
            emitDockedPaneChrome(geom.dockedPanes[i], i + 1 == geom.dockedPanes.size());
        }

        // 2. 停靠态与隐藏 keepMounted 标签正文
        const auto allTabs = model->allTabsOrdered();
        for (dock::TabId tid : allTabs) {
            const dock::DockTab* tab = model->findTab(tid);
            if (!tab) continue;
            auto pit = tabPlacements.find(tid.v);
            const bool isVis = (pit != tabPlacements.end() && pit->second.visible);
            if (!isVis && !tab->keepMounted) continue;
            if (isVis && pit->second.isFloat) continue;

            Rect cr{};
            if (isVis) {
                cr = pit->second.contentLocal;
            } else {
                const auto sit = ui.lastKnownTabSizes.find(tid.v);
                const float kw = (sit != ui.lastKnownTabSizes.end()) ? sit->second.w : std::max(320.f, localViewport.w * 0.5f);
                const float kh = (sit != ui.lastKnownTabSizes.end()) ? sit->second.h : std::max(200.f, localViewport.h * 0.5f);
                cr = Rect{ -19999.f, -19999.f, kw, kh };
            }
            EmitSpec bodySpec;
            bodySpec.layout = LayoutKind::Column;
            bodySpec.inert = !isVis;
            bodySpec.hitTestable = isVis;
            bodySpec.onEvent = [model, tid, onInteract = props.onPaneInteract](Event& e) -> bool {
                if (e.type == EventType::PointerDown && onInteract) {
                    const auto owner = model->ownerPaneOf(tid);
                    if (owner.valid()) {
                        model->focusPane(owner);
                        onInteract(owner);
                    }
                }
                return false;
            };
            Key((0x7AB0000000000000ull ^ tab->id.v) + modelSalt, [&] {
                Emit(bodySpec,
                     Mod().fixedWidth(std::max(1.f, cr.w)).fixedHeight(std::max(1.f, cr.h))
                          .translate(cr.x, cr.y).clipContent().opacity(isVis ? 1.f : 0.f),
                     [&] {
                         if (props.renderTab) props.renderTab(*tab, isVis);
                     });
            });
        }

        // 3. 分隔条拖拽手柄（置于停靠窗格正文之后、浮窗之前，避免外扩 hitSlop 热区被两侧正文逆序吞掉）
        for (const auto& h : geom.handles) {
            auto Hvis = std::make_shared<HandleVisual>();
            Hvis->orientation = h.orientation;
            Hvis->active = (ui.draggingHandle && ui.handleSplitId == h.splitId && ui.handleChildIdx == h.childIndex);
            Hvis->flatChrome = props.flatChrome;
            Hvis->islandsMode = props.islandsMode;
            EmitSpec hspec;
            hspec.visual = Hvis;
            hspec.draw = drawHandle;
            hspec.interactionPaint = InteractionPaintPolicy::Animated;
            hspec.hitSlop = props.flatChrome ? 3.f : 2.f;
            hspec.onEvent = [model, uiPtr, uiRevState, h, onLayoutChanged = props.onLayoutChanged](Event& e) -> bool {
                if (e.type == EventType::PointerDown && e.button == 0) {
                    const dock::DockSplit* sp = model->findSplit(h.splitId);
                    if (!sp || h.childIndex >= sp->weights.size()) return false;
                    DockUiState& s = *uiPtr;
                    s.draggingHandle = true;
                    s.handleSplitId = h.splitId;
                    s.handleChildIdx = h.childIndex;
                    s.handleOrientation = h.orientation;
                    s.handleContainerSpan = std::max(1.f, h.containerSpan);
                    s.handleStartWin = e.windowPos;
                    s.handleStartWeight = sp->weights[h.childIndex];
                    uiRevState.set(uiRevState.peek() + 1);
                    e.stop();
                    return true;
                }
                if (e.type == EventType::PointerMove) {
                    DockUiState& s = *uiPtr;
                    if (s.draggingHandle && s.handleSplitId == h.splitId && s.handleChildIdx == h.childIndex) {
                        const float totalDeltaPx = (s.handleOrientation == Orientation::Horizontal)
                                                       ? (e.windowPos.x - s.handleStartWin.x)
                                                       : (e.windowPos.y - s.handleStartWin.y);
                        const float targetW = s.handleStartWeight + totalDeltaPx / s.handleContainerSpan;
                        model->setSplitChildWeight(s.handleSplitId, s.handleChildIdx, targetW, false);
                        e.stop();
                        return true;
                    }
                }
                if (e.type == EventType::PointerUp && e.button == 0) {
                    DockUiState& s = *uiPtr;
                    if (s.draggingHandle && s.handleSplitId == h.splitId) {
                        s.draggingHandle = false;
                        if (isCancelledPointerUp(e)) {
                            model->setSplitChildWeight(s.handleSplitId, s.handleChildIdx, s.handleStartWeight, false);
                        } else if (const dock::DockSplit* sp = model->findSplit(h.splitId);
                                   sp && h.childIndex < sp->weights.size() &&
                                   std::fabs(sp->weights[h.childIndex] - s.handleStartWeight) > 1e-4f) {
                            model->commitResizeSnapshot();
                            if (onLayoutChanged) onLayoutChanged();
                        }
                        uiRevState.set(uiRevState.peek() + 1);
                        e.stop();
                        return true;
                    }
                }
                return false;
            };
            const uint64_t hkey =
                ((h.splitId.v << 8) ^ static_cast<uint64_t>(h.childIndex) ^ 0x48444C00ull) + modelSalt;
            Key(hkey, [&] {
                Emit(hspec, Mod().fixedWidth(h.bounds.w).fixedHeight(h.bounds.h)
                                 .translate(h.bounds.x, h.bounds.y)
                                 .cursorShape(h.orientation == Orientation::Horizontal ? CursorShape::SizeWE
                                                                                       : CursorShape::SizeNS));
            });
        }

        // 4. 内嵌浮窗层（当 renderFloats=true 时由本组件直接渲染）
        if (props.renderFloats && !ds.floats.empty()) {
            detail::emitFloatLayerNodes(props, model, uiPtr, uiRevState, localViewport, modelSalt, closeOneTab);
        }

        // 5. 拖拽双卡预览 + 600ms 窗格内发光闪烁覆盖层
        auto ovis = std::make_shared<DockOverlayVisual>();
        ovis->ui = uiPtr;
        ovis->model = model;
        ovis->horizontalSplitOnly = props.horizontalSplitOnly;
        ovis->englishLabels = props.englishLabels;
        ovis->handleThickness = props.handleThickness;
        EmitSpec ospec;
        ospec.visual = ovis;
        ospec.draw = drawDockOverlay;
        ospec.hitTestable = false;
        Key(0xD0C40AE21A700000ull, [&] {
            Emit(ospec, Mod().fixedWidth(hostRect.w).fixedHeight(hostRect.h));
        });
    });
    *hostRefHolder = hostRef;
}

}  // namespace el::ui
