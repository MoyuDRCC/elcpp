// DockSpace 浮窗层实现：全窗口顶层浮窗渲染、边界阻力拖拽、物理弹簧回弹与右下角缩放。
#include "el/widgets/dock_space.h"

#include "dock_space_internal.h"
#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace el::ui {

namespace detail {

void emitFloatLayerNodes(const DockSpaceProps& props,
                         const std::shared_ptr<dock::DockModel>& model,
                         const std::shared_ptr<DockUiState>& uiPtr,
                         State<uint64_t> uiRevState,
                         const Rect& floatViewport,
                         uint64_t modelSalt,
                         std::function<void(dock::TabId)> closeOneTab) {
    DockUiState& ui = *uiPtr;
    const dock::DockState& ds = model->state();
    const double now = animationNowMs();

    // 同步 600ms 闪烁信号（用于浮窗内重复揭示已有标签时外发光）
    if (props.flashSerial != 0 && props.flashSerial != ui.seenFlashSerial) {
        ui.seenFlashSerial = props.flashSerial;
        ui.activeFlashPane = props.flashPaneId;
        ui.flashStartMs = now;
    }

    // 推进正在进行的物理弹簧回弹动画（单票据节流触发下一帧重组，避免并发定时链放大）
    if (ui.floatSettling.active) {
        if (!model->findPane(ui.floatSettling.paneId)) {
            ui.floatSettling.active = false;
        } else if (stepFloatSpring(ui.floatSettling, now) && !ui.floatSettlingTickArmed) {
            ui.floatSettlingTickArmed = true;
            std::weak_ptr<DockUiState> weakUi = uiPtr;
            postDelayed(0.0, [weakUi, uiRevState]() mutable {
                if (auto s = weakUi.lock()) {
                    s->floatSettlingTickArmed = false;
                }
                if (uiRevState.valid()) uiRevState.set(uiRevState.peek() + 1);
            });
        }
    }

    const bool dark = Theme::current().dark();
    const float topInset = props.floatTopInset;
    const float pad = props.flatChrome ? 0.f : 1.f;

    for (dock::PaneId fid : ds.floats) {
        const dock::DockPane* fp = model->findPane(fid);
        if (!fp || fp->tabs.empty()) continue;
        const dock::TabId tid = fp->activeTab.valid() ? fp->activeTab : fp->tabs.front();
        const dock::DockTab* tab = model->findTab(tid);
        if (!tab) continue;

        const bool liveMove = (ui.draggingFloat || ui.resizingFloat) && ui.activeFloatId == fid;
        const bool settlingThis = ui.floatSettling.active && ui.floatSettling.paneId == fid;
        const Rect targetFr = clampFloatRectWithInset(fp->floatRect, floatViewport, topInset);
        const Rect fr = liveMove ? ui.floatLiveRect : (settlingThis ? ui.floatSettling.current : targetFr);

        double flashStart = 0.0;
        if (ui.activeFlashPane == fid && ui.flashStartMs > 0.0 && (now - ui.flashStartMs) < 600.0) {
            flashStart = ui.flashStartMs;
        }

        auto fvis = std::make_shared<PaneChromeVisual>();
        fvis->focused = (ds.focusedPane == fid);
        fvis->isFloat = true;
        fvis->flatChrome = props.flatChrome;
        fvis->tabBarH = props.tabBarHeight;
        fvis->flashStartMs = flashStart;

        EmitSpec fspec;
        fspec.layout = LayoutKind::Column;
        fspec.visual = fvis;
        fspec.draw = drawPaneChrome;
        fspec.onEvent = [model, fid, onInteract = props.onPaneInteract](Event& e) -> bool {
            if (e.type == EventType::PointerDown) {
                model->bringFloatToFront(fid);
                if (onInteract) onInteract(fid);
            }
            return false;
        };

        Key((0xF10A700000000000ull ^ fid.v) + modelSalt, [&] {
            Emit(fspec,
                 Mod().fixedWidth(fr.w).fixedHeight(fr.h).translate(fr.x, fr.y).clipContent(),
                 [&] {
                     const Edges hdrPad = props.flatChrome ? Edges{ 12.f, 8.f, 8.f, 0.f } : Edges{ 6.f, 0.f, 6.f, 0.f };
                     Row(Mod().fixedHeight(props.tabBarHeight).padding(hdrPad)
                              .alignItems(Align::Center).gapSize(4.f),
                         [&] {
                             EmitSpec dragBar;
                             dragBar.layout = LayoutKind::Row;
                             dragBar.onEvent = [model, uiPtr, uiRevState, fid, fr, floatViewport, topInset,
                                                onInteract = props.onPaneInteract,
                                                onLayoutChanged = props.onLayoutChanged](Event& e) -> bool {
                                 if (e.type == EventType::PointerDown && e.button == 0) {
                                     model->bringFloatToFront(fid);
                                     if (onInteract) onInteract(fid);
                                     DockUiState& s = *uiPtr;
                                     s.floatSettling.active = false;
                                     s.draggingFloat = true;
                                     s.resizingFloat = false;
                                     s.activeFloatId = fid;
                                     s.floatDragAnchor = e.windowPos;
                                     s.floatStartRect = fr;
                                     s.floatLiveRect = fr;
                                     s.floatSamples.clear();
                                     recordFloatSample(s.floatSamples, animationNowMs(), fr);
                                     uiRevState.set(uiRevState.peek() + 1);
                                     e.stop();
                                     return true;
                                 }
                                 if (e.type == EventType::PointerMove) {
                                     DockUiState& s = *uiPtr;
                                     if (s.draggingFloat && s.activeFloatId == fid) {
                                         Rect desired = s.floatStartRect;
                                         desired.x += (e.windowPos.x - s.floatDragAnchor.x);
                                         desired.y += (e.windowPos.y - s.floatDragAnchor.y);
                                         const Rect legal = clampFloatRectWithInset(desired, floatViewport, topInset);
                                         // 减弱动态效果模式下直接吸附合法边界，不做越界阻力与释放回弹
                                         s.floatLiveRect = isReducedMotion() ? legal : resistedFloatRect(desired, legal);
                                         recordFloatSample(s.floatSamples, animationNowMs(), s.floatLiveRect);
                                         uiRevState.set(uiRevState.peek() + 1);
                                         e.stop();
                                         return true;
                                     }
                                 }
                                 if (e.type == EventType::PointerUp && e.button == 0) {
                                     DockUiState& s = *uiPtr;
                                     if (s.draggingFloat && s.activeFloatId == fid) {
                                         const Rect drawn = s.floatLiveRect;
                                         const Rect legal = clampFloatRectWithInset(drawn, floatViewport, topInset);
                                         const Point vel = computeReleaseVelocity(s.floatSamples);
                                         s.draggingFloat = false;
                                         s.floatSamples.clear();
                                         if (!isCancelledPointerUp(e) && model->findPane(fid)) {
                                             model->moveFloatPane(fid, legal, true);
                                             if (!isReducedMotion() &&
                                                 (std::fabs(drawn.x - legal.x) > 0.5f ||
                                                  std::fabs(drawn.y - legal.y) > 0.5f)) {
                                                 startFloatSpring(s.floatSettling, fid, drawn, legal, vel);
                                             }
                                             if (onLayoutChanged) onLayoutChanged();
                                         }
                                         uiRevState.set(uiRevState.peek() + 1);
                                         e.stop();
                                         return true;
                                     }
                                 }
                                 return false;
                             };
                             Emit(dragBar,
                                  Mod().growWeight(1.f).fixedHeight(props.flatChrome ? 28.f : props.tabBarHeight)
                                       .gapSize(6.f).alignItems(Align::Center).cursorShape(CursorShape::Move),
                                  [&] {
                                      const Color ic = tab->iconColor.a() > 0 ? tab->iconColor
                                                                              : Tok::color(Tk::kColorTextSecondary);
                                      if (props.renderTabIcon) {
                                          const dock::DockTab tabCopy = *tab;
                                          PaintBoxProps pb;
                                          pb.paint = [fn = props.renderTabIcon, tabCopy, ic](Canvas& cv, const Rect& r) {
                                              if (!fn(tabCopy, cv, r, ic) && !tabCopy.iconName.empty()) {
                                                  cv.drawSvg(SvgRef{ tabCopy.iconName.c_str() }, r, ic);
                                              }
                                          };
                                          PaintBox(pb, Mod().fixedWidth(15.f).fixedHeight(15.f));
                                      } else if (!tab->iconName.empty()) {
                                          IconProps ip;
                                          ip.name = tab->iconName;
                                          ip.size = 15.f;
                                          ip.customColor = ic;
                                          Icon(ip);
                                      }
                                      FontSpec tf = Tok::font(Tk::kFontBase);
                                      tf.size = 13.f;
                                      tf.weight = 500;
                                      Text(TextProps{ .content = tab->title,
                                                      .color = Tk::kColorTextPrimary,
                                                      .ellipsis = true,
                                                      .wrap = false,
                                                      .fontSpec = &tf });
                                  });

                             if (props.flatChrome) {
                                 auto renderFloatIconBtn = [&](bool isClose, std::wstring_view tip,
                                                               std::function<void()> onClick) {
                                     auto bv = std::make_shared<FloatActionBtnVisual>();
                                     bv->isClose = isClose;
                                     bv->dark = dark;
                                     EmitSpec bs;
                                     bs.visual = bv;
                                     bs.draw = drawFloatActionBtn;
                                     bs.interactionPaint = InteractionPaintPolicy::Animated;
                                     bs.onEvent = [cb = std::move(onClick)](Event& e) -> bool {
                                         if (e.type == EventType::PointerDown && e.button == 0) {
                                             cb();
                                             e.stop();
                                             return true;
                                         }
                                         return false;
                                     };
                                     TooltipProps tp;
                                     tp.text = tip;
                                     tp.placement = Placement::BelowEnd;
                                     tp.showAfter = 500;
                                     tp.showArrow = false;
                                     tp.effect = TooltipEffect::Dark;
                                     Tooltip(tp, [&] {
                                         Emit(bs, Mod().fixedWidth(28.f).fixedHeight(28.f)
                                                      .cursorShape(CursorShape::Hand));
                                     });
                                 };
                                 renderFloatIconBtn(false, props.englishLabels ? L"Dock to sidebar" : L"停靠回右侧栏",
                                                    [model, fid, onDocked = props.onFloatDocked] {
                                                        model->dockFloatPane(fid, {}, dock::DropZone::Center);
                                                        if (onDocked) onDocked(fid);
                                                    });
                                 if (tab->closable) {
                                     renderFloatIconBtn(true, props.englishLabels ? L"Close" : L"关闭",
                                                        [closeOneTab, tid] { closeOneTab(tid); });
                                 }
                             } else {
                                 Button(ButtonProps{
                                     .label = L"停靠",
                                     .type = ButtonType::Text,
                                     .size = ControlSize::Sm,
                                     .onClick = [model, fid, onDocked = props.onFloatDocked] {
                                         model->dockFloatPane(fid, {}, dock::DropZone::Center);
                                         if (onDocked) onDocked(fid);
                                     },
                                 });
                                 if (fp->tabs.size() == 1 && tab->closable) {
                                     Button(ButtonProps{
                                         .label = L"✕",
                                         .type = ButtonType::Text,
                                         .size = ControlSize::Sm,
                                         .onClick = [closeOneTab, tid] { closeOneTab(tid); },
                                     });
                                 }
                             }
                         });

                     Box(Mod().fillMaxWidth().growWeight(1.f).padding(pad).clipContent(), [&] {
                         if (props.renderTab) props.renderTab(*tab, true);
                     });
                 });
        });

        // 右下角缩放柄
        EmitSpec grip;
        grip.onEvent = [model, uiPtr, uiRevState, fid, fr, floatViewport, topInset,
                        onLayoutChanged = props.onLayoutChanged](Event& e) -> bool {
            if (e.type == EventType::PointerDown && e.button == 0) {
                model->bringFloatToFront(fid);
                DockUiState& s = *uiPtr;
                s.floatSettling.active = false;
                s.resizingFloat = true;
                s.draggingFloat = false;
                s.activeFloatId = fid;
                s.floatDragAnchor = e.windowPos;
                s.floatStartRect = fr;
                s.floatLiveRect = fr;
                uiRevState.set(uiRevState.peek() + 1);
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerMove) {
                DockUiState& s = *uiPtr;
                if (s.resizingFloat && s.activeFloatId == fid) {
                    s.floatLiveRect.w = std::max(220.f, s.floatStartRect.w + (e.windowPos.x - s.floatDragAnchor.x));
                    s.floatLiveRect.h = std::max(140.f, s.floatStartRect.h + (e.windowPos.y - s.floatDragAnchor.y));
                    uiRevState.set(uiRevState.peek() + 1);
                    e.stop();
                    return true;
                }
            }
            if (e.type == EventType::PointerUp && e.button == 0) {
                DockUiState& s = *uiPtr;
                if (s.resizingFloat && s.activeFloatId == fid) {
                    const Rect clamped = clampFloatRectWithInset(s.floatLiveRect, floatViewport, topInset);
                    s.resizingFloat = false;
                    uiRevState.set(uiRevState.peek() + 1);
                    if (!isCancelledPointerUp(e) && model->findPane(fid)) {
                        model->moveFloatPane(fid, clamped, true);
                        if (onLayoutChanged) onLayoutChanged();
                    }
                    e.stop();
                    return true;
                }
            }
            return false;
        };
        // 悬停渐显右下角弧形缩放柄（与浮窗圆角同心，内缩 5px 贴合内弧不越界）
        struct ResizeGripVisual : VisualBase {
            float cornerRadius = 10.f;
        };
        auto gripVis = std::make_shared<ResizeGripVisual>();
        gripVis->cornerRadius = props.flatChrome ? 28.f : 10.f;
        grip.visual = gripVis;
        grip.interactionPaint = InteractionPaintPolicy::Animated;
        grip.draw = [](const void* vp, Canvas& cv) {
            const auto& v = *static_cast<const ResizeGripVisual*>(vp);
            const float t = std::max(v.hoverT, v.activeT);
            if (t <= 0.01f) return;
            const Color col = Tok::color(Tk::kColorTextPlaceholder).withAlpha(0.75f * t);
            const float cr = v.cornerRadius;
            const float arcR = std::max(5.f, cr - 5.f);
            const float cx = v.bounds.right() - cr;
            const float cy = v.bounds.bottom() - cr;
            const float a0 = 0.24f;
            const float a1 = 1.5707963f - 0.24f;
            Path arc;
            for (int i = 0; i <= 12; ++i) {
                const float ang = a0 + (a1 - a0) * (static_cast<float>(i) / 12.f);
                const float px = cx + std::cos(ang) * arcR;
                const float py = cy + std::sin(ang) * arcR;
                if (i == 0) arc.moveTo(px, py);
                else arc.lineTo(px, py);
            }
            cv.strokePath(arc, col, 2.f);
        };
        Key((0x621B000000000000ull ^ fid.v) + modelSalt, [&] {
            const float gripSz = props.flatChrome ? 26.f : 20.f;
            Emit(grip, Mod().fixedWidth(gripSz).fixedHeight(gripSz)
                            .translate(std::max(0.f, fr.x + fr.w - gripSz),
                                       std::max(0.f, fr.y + fr.h - gripSz))
                            .cursorShape(CursorShape::SizeNWSE));
        });
    }
}

}  // namespace detail

void DockFloatOverlay(const DockSpaceProps& props, Modifier m) {
    if (!props.model || props.model->state().floats.empty()) return;
    const auto& model = props.model;
    const uint64_t modelSalt =
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(model.get())) * 11400714819323198485ull;

    auto revState = UseState<uint64_t>(model->version());
    auto uiPtr = UseMemo<std::shared_ptr<detail::DockUiState>>(1, [] { return std::make_shared<detail::DockUiState>(); });
    auto uiRevState = UseState<uint64_t>(0);

    UseEffectCleanup(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(model.get())) ^ 0xF10A7u,
                     [model, revState]() -> std::function<void()> {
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

    const Size winSz = currentWindow() ? currentWindow()->size() : Size{ 1440.f, 900.f };
    const Rect floatVp{ 0.f, 0.f, std::max(320.f, winSz.w), std::max(240.f, winSz.h) };

    auto closeOneTab = [model, beforeClose = props.beforeClose, onTabClosed = props.onTabClosed](dock::TabId id) {
        const dock::PaneId owner = model->ownerPaneOf(id);
        const dock::DockTab* tab = model->findTab(id);
        if (!tab || !tab->closable || !owner.valid()) return;
        const dock::DockTab snap = *tab;
        if (beforeClose && !beforeClose(snap)) return;
        for (const auto& closed : model->closeTabs(owner, std::span{ &id, 1u }, {}, false)) {
            if (onTabClosed) onTabClosed(closed);
        }
    };

    // 根容器 hitTestable = false，保证空白处事件完全穿透到底层聊天区/侧栏
    EmitSpec rootSpec;
    rootSpec.kind = ComponentKind::Box;
    rootSpec.layout = LayoutKind::Stack;
    rootSpec.hitTestable = false;
    Emit(rootSpec, std::move(m).fillMaxSize(), [&] {
        detail::emitFloatLayerNodes(props, model, uiPtr, uiRevState, floatVp, modelSalt, closeOneTab);
    });
}

}  // namespace el::ui
