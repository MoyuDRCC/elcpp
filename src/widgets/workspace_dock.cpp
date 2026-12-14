// WorkspaceDock 组件实现：左右/底部工具栏 Stripe 图标条（Tooltip + 跨边拖拽）、单行融合标题栏、
// Unpinned 点击编辑区自动收起、Float 拖拽平移与缩放，以及中心 DockSpace。
#include "el/widgets/workspace_dock.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/dropdown.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "shadow.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <vector>

namespace el::ui {
namespace {

struct WsDragState {
    bool draggingEdge = false;
    dock::ToolAnchor edge = dock::ToolAnchor::Left;
    Point startWin{};
    float startExtent = 240.f;

    bool draggingFloat = false;
    bool resizingFloat = false;
    int floatResizeMask = 0;  // bit 0 = 右边缘, bit 1 = 底边缘
    std::wstring floatId;
    Point floatStartWin{};
    Rect floatStartRect{};

    // 条带工具窗跨边拖拽状态
    bool stripePressed = false;
    bool draggingStripe = false;
    bool detachReady = false;
    std::wstring dragToolId;
    Point stripeStartWin{};
    bool hasDropTarget = false;
    dock::ToolAnchor dropAnchor = dock::ToolAnchor::Left;
    dock::ToolSlot dropSlot = dock::ToolSlot::Primary;
};

uint64_t toolKey(std::wstring_view id) {
    return id.size() ^ std::hash<std::wstring_view>{}(id);
}

// 窗口客户区逻辑坐标转全局屏幕逻辑坐标（DIP，含标准窗口外框与标题栏偏移）
Point clientToScreenDip(Point winPos) {
    if (Window* w = currentWindow()) {
        const Rect fb = w->frameBounds();
        const Size sz = w->size();
        const float borderX = std::max(0.f, (fb.w - sz.w) * 0.5f);
        const float topFrame = std::max(0.f, fb.h - sz.h - borderX);
        return Point{ fb.x + borderX + winPos.x, fb.y + topFrame + winPos.y };
    }
    return winPos;
}

Point defaultDetachScreenPos(const dock::ToolWindowItem& t) {
    if (t.windowRect.w > 80.f && t.windowRect.h > 80.f) {
        return Point{ t.windowRect.x, t.windowRect.y };
    }
    if (Window* w = currentWindow()) {
        const Rect fb = w->frameBounds();
        return Point{ fb.x + 80.f, fb.y + 80.f };
    }
    return Point{ 120.f, 120.f };
}

struct StripeBtnVisual : VisualBase {
    std::wstring iconName;
    std::wstring title;
    bool active = false;
    bool horizontal = false;
    bool onRightEdge = false;
    bool dragging = false;
    bool detachReady = false;
};

Size measureStripeBtn(const void* vp, const Constraints&) {
    const auto& v = *static_cast<const StripeBtnVisual*>(vp);
    if (!v.horizontal) return Size{ 36.f, 36.f };
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(Tk::kFontSizeXs);
    f.weight = 600;
    const float iconW = v.iconName.empty() ? 0.f : 18.f;
    const float textW = v.title.empty() ? 0.f : measureText(v.title, f, 140.f, false).w;
    return Size{ std::clamp(16.f + iconW + textW + 4.f, 68.f, 168.f), 26.f };
}

void drawStripeBtn(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const StripeBtnVisual*>(vp);
    const float hoverT = std::clamp(v.hoverT, 0.f, 1.f);
    const Color primary = Tok::color(Tk::kColorPrimary);
    if (v.dragging) {
        const Rect pill = v.bounds.inset(3.f);
        c.fillRoundRect(pill, 6.f, primary.withAlpha(v.detachReady ? 0.34f : 0.24f));
        if (v.detachReady) {
            c.strokeRoundRect(pill, 6.f, primary, 1.5f);
        }
    } else if (v.active) {
        c.fillRoundRect(v.bounds.inset(3.f), 6.f, primary.withAlpha(0.16f + 0.04f * hoverT));
    } else if (hoverT > 0.01f) {
        c.fillRoundRect(v.bounds.inset(3.f), 6.f, Tok::color(Tk::kColorBgHover).withAlpha(hoverT));
    }
    const Color idleFg = Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), hoverT);
    const Color fg = (v.active || v.dragging) ? primary : idleFg;
    if (!v.horizontal) {
        const Rect ir{ v.bounds.x + (v.bounds.w - 16.f) * 0.5f, v.bounds.y + (v.bounds.h - 16.f) * 0.5f, 16.f, 16.f };
        if (!v.iconName.empty()) {
            c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, fg);
        } else if (!v.title.empty()) {
            FontSpec f = Tok::font(Tk::kFontBase);
            f.size = 11.f;
            paintText(c, v.title.substr(0, 1), f, v.bounds, fg, Align::Center, false, false);
        }
        if (v.active) {
            const float barX = v.onRightEdge ? (v.bounds.right() - 3.5f) : (v.bounds.x + 1.f);
            c.fillRoundRect(Rect{ barX, v.bounds.y + 7.f, 2.5f, std::max(4.f, v.bounds.h - 14.f) },
                            1.2f, primary);
        }
    } else {
        float x = v.bounds.x + 8.f;
        if (!v.iconName.empty()) {
            c.drawSvg(SvgRef{ v.iconName.c_str() }, Rect{ x, v.bounds.y + (v.bounds.h - 14.f) * 0.5f, 14.f, 14.f }, fg);
            x += 18.f;
        }
        FontSpec f = Tok::font(Tk::kFontBase);
        f.size = Tok::number(Tk::kFontSizeXs);
        f.weight = v.active ? 600 : 400;
        paintText(c, v.title, f, Rect{ x, v.bounds.y, std::max(0.f, v.bounds.right() - 8.f - x), v.bounds.h },
                  fg, Align::Start, false, true);
    }
}

struct EdgeSplitterVisual : VisualBase {
    bool horiz = true;
    bool active = false;
    bool islandsMode = false;
};

void drawEdgeSplitter(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const EdgeSplitterVisual*>(vp);
    if (!v.islandsMode) {
        c.fillRect(v.bounds, Tok::color(Tk::kColorBorderBase));
    }
    const float t = v.active ? 1.f : std::clamp(v.hoverT, 0.f, 1.f);
    if (t > 0.01f) {
        const Color col = Tok::color(Tk::kColorPrimary).withAlpha(0.75f * t);
        if (v.horiz) {
            const float cx = v.bounds.x + v.bounds.w * 0.5f;
            c.fillRoundRect(Rect{ cx - 1.f, v.bounds.y + 8.f, 2.f, std::max(0.f, v.bounds.h - 16.f) }, 1.f, col);
        } else {
            const float cy = v.bounds.y + v.bounds.h * 0.5f;
            c.fillRoundRect(Rect{ v.bounds.x + 8.f, cy - 1.f, std::max(0.f, v.bounds.w - 16.f), 2.f }, 1.f, col);
        }
    }
}

using DetachToolFn = std::function<void(const dock::ToolWindowItem&, Point)>;
using ToolCallbackFn = std::function<void(const dock::ToolWindowItem&)>;

void emitToolHeader(const std::shared_ptr<dock::WorkspaceDockModel>& model,
                    const dock::ToolWindowItem& t,
                    const ToolCallbackFn& renderHeaderActions,
                    const DetachToolFn& onDetachToolWindow = {},
                    const ToolCallbackFn& onDockBack = {},
                    const ToolCallbackFn& onCloseOverride = {},
                    bool enableWindowDrag = false,
                    const std::shared_ptr<WsDragState>& drag = nullptr,
                    const std::shared_ptr<NodeRef>& hostRef = nullptr,
                    Modifier outerMod = {},
                    const std::shared_ptr<double>& titleClickSec = nullptr,
                    float headerHeight = 28.f,
                    Color headerBg = Color{ 0u }) {
    const auto& loc = locale();
    const bool isFloat = (t.mode == dock::ToolMode::Float);
    const bool isWindow = (t.mode == dock::ToolMode::Window);
    const bool showWindowMode = static_cast<bool>(onDetachToolWindow) || isWindow;

    Column(std::move(outerMod).fillMaxWidth(), [&] {
        Modifier headerMod = Mod().fixedHeight(headerHeight).padding(Edges{ 10.f, 0.f, 6.f, 0.f })
                                  .background(headerBg.a() > 0 ? headerBg : Tok::color(Tk::kColorBgCard))
                                  .alignItems(Align::Center).gapSize(4.f);
        if (isFloat && drag) headerMod.cursorShape(CursorShape::Move);

        auto drawHeaderRow = [&] {
            FontSpec f = Tok::font(Tk::kFontBase);
            f.size = Tok::number(Tk::kFontSizeXs);
            f.weight = 600;
            Text(TextProps{ .content = t.title, .color = Tk::kColorTextPrimary, .ellipsis = true, .wrap = false, .fontSpec = &f },
                 Mod().growWeight(1.f));

            if (renderHeaderActions) {
                Row(Mod().alignItems(Align::Center).gapSize(3.f), [&] { renderHeaderActions(t); });
            }

            // 视图模式与停靠边切换菜单（仅在宿主注册 onDetachToolWindow 或当前已是独立窗口时展示“独立窗口”项）
            auto modeLabel = [&](const std::wstring& base, bool active) -> std::wstring {
                return active ? (L"✓ " + base) : base;
            };
            std::vector<DropdownItem> menuItems;
            menuItems.reserve(8);
            if (isWindow) {
                menuItems.push_back(DropdownItem{ .key = L"mode:dockback", .label = loc.toolDockBack });
            }
            menuItems.push_back(DropdownItem{ .key = L"mode:pinned", .label = modeLabel(loc.toolModeDockPinned, t.mode == dock::ToolMode::DockedPinned), .divided = isWindow });
            menuItems.push_back(DropdownItem{ .key = L"mode:unpinned", .label = modeLabel(loc.toolModeDockUnpinned, t.mode == dock::ToolMode::DockedUnpinned) });
            menuItems.push_back(DropdownItem{ .key = L"mode:float", .label = modeLabel(loc.toolModeFloat, t.mode == dock::ToolMode::Float) });
            if (showWindowMode) {
                menuItems.push_back(DropdownItem{ .key = L"mode:window", .label = modeLabel(loc.toolModeWindow, isWindow) });
            }
            const bool docked = !isFloat && !isWindow;
            menuItems.push_back(DropdownItem{ .key = L"move:left", .label = modeLabel(loc.toolMoveToLeft, t.anchor == dock::ToolAnchor::Left && docked), .divided = true });
            menuItems.push_back(DropdownItem{ .key = L"move:right", .label = modeLabel(loc.toolMoveToRight, t.anchor == dock::ToolAnchor::Right && docked) });
            menuItems.push_back(DropdownItem{ .key = L"move:bottom", .label = modeLabel(loc.toolMoveToBottom, t.anchor == dock::ToolAnchor::Bottom && docked) });

            Dropdown(
                DropdownProps{
                    .items = &menuItems,
                    .placement = Placement::BelowEnd,
                    .onCommand = [model, id = t.id, isWindow, onDetachToolWindow, onDockBack](std::wstring cmd) {
                        auto fireDockBackIfNeeded = [&] {
                            if (isWindow && onDockBack) {
                                if (const auto* cur = model->findTool(id)) onDockBack(*cur);
                            }
                        };
                        if (cmd == L"mode:dockback" || cmd == L"mode:pinned") {
                            model->setToolMode(id, dock::ToolMode::DockedPinned);
                            fireDockBackIfNeeded();
                        } else if (cmd == L"mode:unpinned") {
                            model->setToolMode(id, dock::ToolMode::DockedUnpinned);
                            fireDockBackIfNeeded();
                        } else if (cmd == L"mode:float") {
                            model->setToolMode(id, dock::ToolMode::Float);
                            fireDockBackIfNeeded();
                        } else if (cmd == L"mode:window") {
                            if (const auto* cur = model->findTool(id)) {
                                if (cur->mode == dock::ToolMode::Window) return;
                                const Point pt = defaultDetachScreenPos(*cur);
                                Rect r = cur->windowRect;
                                if (r.w < 360.f) r.w = 640.f;
                                if (r.h < 240.f) r.h = 460.f;
                                if (cur->windowRect.w < 240.f || cur->windowRect.h < 180.f) {
                                    r.x = pt.x;
                                    r.y = pt.y;
                                    model->setToolWindowRect(id, r);
                                }
                                // 先写入初始矩形再切 Window 模式，避免同步监听器创建后再次跳位
                                model->setToolMode(id, dock::ToolMode::Window);
                                model->activateTool(id);
                                if (onDetachToolWindow) {
                                    if (const auto* updated = model->findTool(id)) {
                                        onDetachToolWindow(*updated, Point{ updated->windowRect.x, updated->windowRect.y });
                                    }
                                }
                            }
                        } else if (cmd == L"move:left") {
                            model->moveTool(id, dock::ToolAnchor::Left, dock::ToolSlot::Primary);
                            model->setToolMode(id, dock::ToolMode::DockedPinned);
                            fireDockBackIfNeeded();
                        } else if (cmd == L"move:right") {
                            model->moveTool(id, dock::ToolAnchor::Right, dock::ToolSlot::Primary);
                            model->setToolMode(id, dock::ToolMode::DockedPinned);
                            fireDockBackIfNeeded();
                        } else if (cmd == L"move:bottom") {
                            model->moveTool(id, dock::ToolAnchor::Bottom, dock::ToolSlot::Primary);
                            model->setToolMode(id, dock::ToolMode::DockedPinned);
                            fireDockBackIfNeeded();
                        }
                    },
                    .maxHeight = 260.f,
                    .minWidth = 152.f,
                    .dense = true,
                },
                [&] {
                    Box(Mod().size(22.f, 22.f).radius(4.f).alignItems(Align::Center).justifyContent(Justify::Center)
                            .cursorShape(CursorShape::Hand),
                        [&] {
                            Icon(IconProps{ .size = 13.f, .color = Tk::kColorTextSecondary, .name = L"settings" });
                        });
                });

            Tooltip(TooltipProps{ .text = loc.toolHide, .placement = Placement::BelowCenter }, [&] {
                Button(ButtonProps{
                    .type = ButtonType::Text,
                    .size = ControlSize::Sm,
                    .icon = Tk::kIconClose,
                    .onClick = [model, id = t.id, onCloseOverride] {
                        if (onCloseOverride) {
                            if (const auto* cur = model->findTool(id)) onCloseOverride(*cur);
                            return;
                        }
                        model->closeTool(id);
                    },
                });
            });
        };

        if (isFloat && drag) {
            Row(std::move(headerMod),
                [model, drag, hostRef, id = t.id, initRect = t.floatRect](Event& e) -> bool {
                    if (e.type == EventType::PointerDown && e.button == 0) {
                        drag->draggingFloat = true;
                        drag->resizingFloat = false;
                        drag->floatId = id;
                        drag->floatStartWin = e.windowPos;
                        const auto* cur = model->findTool(id);
                        drag->floatStartRect = cur ? cur->floatRect : initRect;
                        e.stop();
                        return true;
                    }
                    if (e.type == EventType::PointerMove && drag->draggingFloat && drag->floatId == id) {
                        Rect nr = drag->floatStartRect;
                        Rect hostBounds{ 0.f, 0.f, 1280.f, 800.f };
                        if (hostRef && hostRef->valid()) nodeRect(*hostRef, &hostBounds);
                        const float maxX = std::max(8.f, hostBounds.w - std::min(nr.w, 140.f));
                        const float maxY = std::max(8.f, hostBounds.h - 48.f);
                        nr.x = std::clamp(nr.x + (e.windowPos.x - drag->floatStartWin.x), 4.f, maxX);
                        nr.y = std::clamp(nr.y + (e.windowPos.y - drag->floatStartWin.y), 4.f, maxY);
                        model->setToolFloatRect(id, nr);
                        e.stop();
                        return true;
                    }
                    if (e.type == EventType::PointerUp && e.button == 0 && drag->draggingFloat && drag->floatId == id) {
                        drag->draggingFloat = false;
                        drag->floatId.clear();
                        e.stop();
                        return true;
                    }
                    return false;
                },
                drawHeaderRow);
        } else if (isWindow && enableWindowDrag) {
            Row(std::move(headerMod),
                [titleClickSec](Event& e) -> bool {
                    if (e.type == EventType::PointerDown && e.button == 0) {
                        const double now = std::chrono::duration<double>(
                                               std::chrono::steady_clock::now().time_since_epoch())
                                               .count();
                        if (titleClickSec && (now - *titleClickSec <= 0.38)) {
                            *titleClickSec = 0.0;
                            windowToggleMaximize();
                        } else {
                            if (titleClickSec) *titleClickSec = now;
                            windowBeginDrag();
                        }
                        e.stop();
                        return true;
                    }
                    return false;
                },
                drawHeaderRow);
        } else {
            Row(std::move(headerMod), drawHeaderRow);
        }
        Box(Mod().fixedHeight(1.f).fillMaxWidth().background(Tok::color(Tk::kColorBorderBase)));
    });
}

void emitEdgePanel(const std::shared_ptr<dock::WorkspaceDockModel>& model,
                   dock::ToolAnchor anchor,
                   dock::ToolMode filterMode,
                   const std::function<void(const dock::ToolWindowItem&)>& renderTool,
                   const std::function<void(const dock::ToolWindowItem&)>& renderHeaderActions,
                   const DetachToolFn& onDetachToolWindow,
                   Modifier mod,
                   bool islandsMode = false,
                   float islandRadius = 10.f,
                   float headerHeight = 28.f,
                   Color panelBg = Color{ 0u },
                   std::wstring_view fallbackOpenId = {}) {
    const auto primaryList = model->toolsAt(anchor, dock::ToolSlot::Primary);
    const auto secondaryList = model->toolsAt(anchor, dock::ToolSlot::Secondary);
    const dock::ToolWindowItem* pOpen = nullptr;
    const dock::ToolWindowItem* sOpen = nullptr;
    for (const auto* t : primaryList) {
        if (t->open && t->mode == filterMode) { pOpen = t; break; }
    }
    for (const auto* t : secondaryList) {
        if (t->open && t->mode == filterMode) { sOpen = t; break; }
    }
    if (!pOpen && !sOpen && !fallbackOpenId.empty()) {
        pOpen = model->findTool(fallbackOpenId);
    }
    if (!pOpen && !sOpen) return;

    const Color resolvedBg = panelBg.a() > 0 ? panelBg : Tok::color(Tk::kColorBgPage);
    const bool splitVert = (anchor == dock::ToolAnchor::Left || anchor == dock::ToolAnchor::Right);
    auto emitSlot = [&](const dock::ToolWindowItem* t, float weight) {
        if (!t) return;
        Key(toolKey(t->id), [&] {
            Modifier slotMod = Mod().growWeight(weight).minSize(0.f, 0.f).clipContent()
                                    .background(resolvedBg);
            if (islandsMode) {
                slotMod.radius(islandRadius).border(Tok::color(Tk::kColorBorderBase), 1.f);
            }
            if (splitVert) {
                slotMod.fillMaxWidth();
            } else {
                slotMod.fillMaxHeight();
            }
            Column(std::move(slotMod),
                   [&] {
                       emitToolHeader(model, *t, renderHeaderActions, onDetachToolWindow,
                                      {}, {}, false, nullptr, nullptr, {}, nullptr, headerHeight,
                                      islandsMode ? resolvedBg : Color{ 0u });
                       Box(Mod().growWeight(1.f).fillMaxWidth().minSize(0.f, 0.f).clipContent(), [&] {
                           if (renderTool) renderTool(*t);
                       });
                   });
        });
    };

    const float frac = model->edgeState(anchor).splitFraction;
    if (splitVert) {
        Column(std::move(mod), [&] {
            if (pOpen && sOpen) {
                emitSlot(pOpen, frac);
                Box(Mod().fixedHeight(islandsMode ? 4.f : 1.f).fillMaxWidth()
                        .background(islandsMode ? Color{ 0u } : Tok::color(Tk::kColorBorderBase)));
                emitSlot(sOpen, 1.f - frac);
            } else {
                emitSlot(pOpen ? pOpen : sOpen, 1.f);
            }
        });
    } else {
        Row(std::move(mod), [&] {
            if (pOpen && sOpen) {
                emitSlot(pOpen, frac);
                Box(Mod().fixedWidth(islandsMode ? 4.f : 1.f).fillMaxHeight()
                        .background(islandsMode ? Color{ 0u } : Tok::color(Tk::kColorBorderBase)));
                emitSlot(sOpen, 1.f - frac);
            } else {
                emitSlot(pOpen ? pOpen : sOpen, 1.f);
            }
        });
    }
}

void emitEdgeSplitter(const std::shared_ptr<dock::WorkspaceDockModel>& model,
                      const std::shared_ptr<WsDragState>& drag,
                      dock::ToolAnchor anchor, float thickness, bool islandsMode) {
    const bool horiz = (anchor != dock::ToolAnchor::Bottom);
    auto vis = std::make_shared<EdgeSplitterVisual>();
    vis->horiz = horiz;
    vis->active = (drag->draggingEdge && drag->edge == anchor);
    vis->islandsMode = islandsMode;
    EmitSpec sp;
    sp.visual = vis;
    sp.draw = drawEdgeSplitter;
    sp.interactionPaint = InteractionPaintPolicy::Animated;
    sp.hitSlop = 2.f;
    sp.onEvent = [model, drag, anchor](Event& e) -> bool {
        if (e.type == EventType::PointerDown && e.button == 0) {
            drag->draggingEdge = true;
            drag->edge = anchor;
            drag->startWin = e.windowPos;
            drag->startExtent = model->edgeState(anchor).extent;
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerMove && drag->draggingEdge && drag->edge == anchor) {
            float delta = 0.f;
            if (anchor == dock::ToolAnchor::Left) delta = e.windowPos.x - drag->startWin.x;
            else if (anchor == dock::ToolAnchor::Right) delta = drag->startWin.x - e.windowPos.x;
            else delta = drag->startWin.y - e.windowPos.y;
            model->setEdgeExtent(anchor, drag->startExtent + delta);
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp && e.button == 0 && drag->draggingEdge && drag->edge == anchor) {
            drag->draggingEdge = false;
            e.stop();
            return true;
        }
        return false;
    };
    Modifier m = horiz ? Mod().fixedWidth(thickness).fillMaxHeight().cursorShape(CursorShape::SizeWE)
                       : Mod().fixedHeight(thickness).fillMaxWidth().cursorShape(CursorShape::SizeNS);
    Emit(sp, std::move(m));
}

bool hasOpenInMode(const dock::WorkspaceDockModel& model, dock::ToolAnchor anchor, dock::ToolMode mode) {
    for (const auto& t : model.allTools()) {
        if (t.anchor == anchor && t.open && t.mode == mode) return true;
    }
    return false;
}

void collapseAllUnpinned(const std::shared_ptr<dock::WorkspaceDockModel>& model) {
    std::vector<std::wstring> ids;
    for (const auto& t : model->allTools()) {
        if (t.open && t.mode == dock::ToolMode::DockedUnpinned) ids.push_back(t.id);
    }
    for (const auto& id : ids) model->closeTool(id);
}

bool resolveStripeDropTarget(const Rect& rootBounds, Point winPos,
                             dock::ToolAnchor& outAnchor, dock::ToolSlot& outSlot) {
    if (rootBounds.w <= 40.f || rootBounds.h <= 40.f) return false;
    const float rx = winPos.x - rootBounds.x;
    const float ry = winPos.y - rootBounds.y;
    // 严格限定在工作区内部命中边缘落区，确保拖出工作区外围后与独立窗口分离阈值零冲突
    if (rx < 0.f || ry < 0.f || rx > rootBounds.w || ry > rootBounds.h) return false;
    const float leftZone = std::max(72.f, rootBounds.w * 0.22f);
    const float rightZone = rootBounds.w - std::max(72.f, rootBounds.w * 0.22f);
    const float bottomZone = rootBounds.h - std::max(64.f, rootBounds.h * 0.24f);
    if (ry >= bottomZone && rx > leftZone * 0.5f && rx < rootBounds.w - leftZone * 0.5f) {
        outAnchor = dock::ToolAnchor::Bottom;
        outSlot = (rx < rootBounds.w * 0.55f) ? dock::ToolSlot::Primary : dock::ToolSlot::Secondary;
        return true;
    }
    if (rx <= leftZone) {
        outAnchor = dock::ToolAnchor::Left;
        outSlot = (ry < rootBounds.h * 0.55f) ? dock::ToolSlot::Primary : dock::ToolSlot::Secondary;
        return true;
    }
    if (rx >= rightZone) {
        outAnchor = dock::ToolAnchor::Right;
        outSlot = (ry < rootBounds.h * 0.55f) ? dock::ToolSlot::Primary : dock::ToolSlot::Secondary;
        return true;
    }
    return false;
}

}  // namespace

void WorkspaceToolHeader(const WorkspaceToolHeaderProps& props, Modifier m) {
    if (!props.model) return;
    // 订阅模型变更并在顶层申请双击计时状态，保证独立 OS 窗口标题与 Hook 槽位稳定
    auto rev = UseState<uint64_t>(0);
    (void)rev.get();
    auto titleClickSec = UseMemo<std::shared_ptr<double>>(0x7711u, [] { return std::make_shared<double>(0.0); });
    UseEffectCleanup(reinterpret_cast<uint64_t>(props.model.get()),
                     [model = props.model, rev]() mutable -> std::function<void()> {
                         const uint64_t token = model->addChangeListener([rev]() mutable { rev.set(rev.peek() + 1); });
                         return [model, token] { model->removeChangeListener(token); };
                     });
    const auto* tool = props.model->findTool(props.toolId);
    if (!tool) return;
    emitToolHeader(props.model, *tool, props.renderActions, props.onDetachToolWindow,
                   props.onDockBack, props.onClose, props.enableWindowDrag, nullptr, nullptr, std::move(m),
                   titleClickSec, props.height);
}

void WorkspaceDock(const WorkspaceDockProps& props, Modifier m) {
    auto model = props.model;
    if (!model) return;
    auto rev = UseState<uint64_t>(0);
    (void)rev.get();
    // 使用多播监听而非独占 setOnChange，避免覆盖宿主监听
    UseEffectCleanup(reinterpret_cast<uint64_t>(model.get()), [model, rev]() mutable -> std::function<void()> {
        const uint64_t token = model->addChangeListener([rev]() mutable { rev.set(rev.peek() + 1); });
        return [model, token] { model->removeChangeListener(token); };
    });

    auto drag = UseMemo<std::shared_ptr<WsDragState>>(0, [] { return std::make_shared<WsDragState>(); });
    auto rootRef = UseMemo<std::shared_ptr<NodeRef>>(1, [] { return std::make_shared<NodeRef>(); });
    auto centerRef = UseMemo<std::shared_ptr<NodeRef>>(2, [] { return std::make_shared<NodeRef>(); });
    auto dragVisualRev = UseState<uint64_t>(0);
    (void)dragVisualRev.get();

    auto handleStripeClick = [model, onDetach = props.onDetachToolWindow,
                              onFocus = props.onFocusToolWindow](const std::wstring& id) {
        const auto* cur = model->findTool(id);
        if (!cur) return;
        if (cur->mode == dock::ToolMode::Window) {
            if (cur->open) {
                if (onFocus) onFocus(*cur);
                else model->closeTool(id);
            } else {
                const Point pt = defaultDetachScreenPos(*cur);
                model->activateTool(id);
                if (onDetach) {
                    if (const auto* updated = model->findTool(id)) onDetach(*updated, pt);
                }
            }
            return;
        }
        model->toggleTool(id);
    };

    auto emitStripeGroup = [&](dock::ToolAnchor queryAnchor, dock::ToolSlot slot, bool horiz,
                               dock::ToolAnchor visualAnchor) {
        for (const auto* t : model->toolsAt(queryAnchor, slot)) {
            auto vis = std::make_shared<StripeBtnVisual>();
            vis->iconName = t->iconName;
            vis->title = t->title;
            vis->active = t->open;
            vis->horizontal = horiz;
            vis->onRightEdge = (!horiz && visualAnchor == dock::ToolAnchor::Right);
            vis->dragging = drag->draggingStripe && drag->dragToolId == t->id;
            vis->detachReady = vis->dragging && drag->detachReady;

            EmitSpec sp;
            sp.visual = vis;
            sp.measure = measureStripeBtn;
            sp.draw = drawStripeBtn;
            sp.interactionPaint = InteractionPaintPolicy::Animated;
            sp.onEvent = [model, drag, rootRef, dragVisualRev, id = t->id,
                          allowDrag = props.allowDragToolBetweenEdges,
                          onDetach = props.onDetachToolWindow,
                          handleStripeClick](Event& e) mutable -> bool {
                if (e.type == EventType::PointerDown && e.button == 0) {
                    if (allowDrag || onDetach) {
                        drag->stripePressed = true;
                        drag->draggingStripe = false;
                        drag->detachReady = false;
                        drag->dragToolId = id;
                        drag->stripeStartWin = e.windowPos;
                        drag->hasDropTarget = false;
                    } else {
                        handleStripeClick(id);
                    }
                    e.stop();
                    return true;
                }
                if (e.type == EventType::PointerMove && drag->stripePressed && drag->dragToolId == id) {
                    const float dx = e.windowPos.x - drag->stripeStartWin.x;
                    const float dy = e.windowPos.y - drag->stripeStartWin.y;
                    bool dragVisualChanged = false;
                    if (!drag->draggingStripe && (dx * dx + dy * dy) >= 36.f) {
                        drag->draggingStripe = true;
                        dragVisualChanged = true;
                    }
                    if (drag->draggingStripe) {
                        Rect rb{};
                        const bool hasRb = rootRef->valid() && nodeRect(*rootRef, &rb);
                        dock::ToolAnchor ta = dock::ToolAnchor::Left;
                        dock::ToolSlot ts = dock::ToolSlot::Primary;
                        const bool hit = allowDrag && hasRb && resolveStripeDropTarget(rb, e.windowPos, ta, ts);
                        const bool outside = onDetach && hasRb && !hit &&
                                             (e.windowPos.x < rb.x - 12.f || e.windowPos.x > rb.right() + 12.f ||
                                              e.windowPos.y < rb.y - 12.f || e.windowPos.y > rb.bottom() + 12.f);
                        if (dragVisualChanged || hit != drag->hasDropTarget || outside != drag->detachReady ||
                            ta != drag->dropAnchor || ts != drag->dropSlot) {
                            drag->hasDropTarget = hit;
                            drag->detachReady = outside;
                            drag->dropAnchor = ta;
                            drag->dropSlot = ts;
                            dragVisualRev.set(dragVisualRev.peek() + 1);
                        }
                        e.stop();
                        return true;
                    }
                }
                if (e.type == EventType::PointerUp && e.button == 0 && drag->stripePressed && drag->dragToolId == id) {
                    const bool wasDragging = drag->draggingStripe;
                    const bool hadTarget = drag->hasDropTarget;
                    const dock::ToolAnchor ta = drag->dropAnchor;
                    const dock::ToolSlot ts = drag->dropSlot;
                    drag->stripePressed = false;
                    drag->draggingStripe = false;
                    drag->detachReady = false;
                    drag->dragToolId.clear();
                    drag->hasDropTarget = false;
                    if (wasDragging) {
                        if (hadTarget) {
                            model->moveTool(id, ta, ts);
                        } else if (onDetach) {
                            // 拖出主工作区外围阈值后分离为独立 OS 窗口
                            Rect rb{};
                            const bool hasRb = rootRef->valid() && nodeRect(*rootRef, &rb);
                            const bool outside = hasRb && (e.windowPos.x < rb.x - 12.f || e.windowPos.x > rb.right() + 12.f ||
                                                           e.windowPos.y < rb.y - 12.f || e.windowPos.y > rb.bottom() + 12.f);
                            if (outside) {
                                // 允许负坐标（主屏左侧或上方的多显示器桌面坐标）
                                Point screenPt = clientToScreenDip(e.windowPos);
                                screenPt.x -= 40.f;
                                screenPt.y -= 16.f;
                                // 先写入落点坐标再切模式，确保同步触发的变更监听器也能拿到准确多屏坐标
                                if (const auto* curTool = model->findTool(id)) {
                                    Rect r = curTool->windowRect;
                                    r.x = screenPt.x;
                                    r.y = screenPt.y;
                                    if (r.w < 240.f) r.w = 640.f;
                                    if (r.h < 180.f) r.h = 460.f;
                                    model->setToolWindowRect(id, r);
                                }
                                // 先切独立窗口再激活，防止拖出未打开的停靠工具窗时误关同槽已开面板
                                model->setToolMode(id, dock::ToolMode::Window);
                                model->activateTool(id);
                                if (const auto* updated = model->findTool(id)) onDetach(*updated, screenPt);
                            }
                        }
                        dragVisualRev.set(dragVisualRev.peek() + 1);
                    } else {
                        handleStripeClick(id);
                    }
                    e.stop();
                    return true;
                }
                return false;
            };

            Key(toolKey(t->id), [&] {
                auto emitBtn = [&] {
                    if (horiz) {
                        Emit(sp, Mod().fixedHeight(props.bottomStripeHeight - 4.f).minSize(68.f, 0.f).maxSize(150.f, kInfinity)
                                      .cursorShape(CursorShape::Hand));
                    } else {
                        Emit(sp, Mod().fixedWidth(props.stripeWidth).fixedHeight(props.stripeWidth)
                                      .cursorShape(CursorShape::Hand));
                    }
                };
                if (props.showStripeTooltips && !horiz && !t->title.empty()) {
                    const Placement place = (visualAnchor == dock::ToolAnchor::Left)
                                                ? Placement::RightCenter
                                                : Placement::LeftCenter;
                    const std::wstring tipText = t->shortcutHint.empty()
                                                     ? t->title
                                                     : (t->title + L" (" + t->shortcutHint + L")");
                    Tooltip(TooltipProps{ .text = tipText, .placement = place }, emitBtn);
                } else {
                    emitBtn();
                }
            });
        }
    };

    const Color resolvedStripeBg =
        props.islandsMode ? Color{ 0u }
                          : (props.canvasBg.a() > 0 ? props.canvasBg : Tok::color(Tk::kColorBgCard));
    const Color resolvedPanelBg = props.panelBg.a() > 0 ? props.panelBg : Tok::color(Tk::kColorBgPage);

    auto emitVerticalStripe = [&](dock::ToolAnchor anchor) {
        const auto primary = model->toolsAt(anchor, dock::ToolSlot::Primary);
        const auto secondary = model->toolsAt(anchor, dock::ToolSlot::Secondary);
        const auto botPrimary = props.verticalStripesOnly
                                    ? model->toolsAt(dock::ToolAnchor::Bottom, dock::ToolSlot::Primary)
                                    : std::vector<const dock::ToolWindowItem*>{};
        const auto botSecondary = props.verticalStripesOnly
                                      ? model->toolsAt(dock::ToolAnchor::Bottom, dock::ToolSlot::Secondary)
                                      : std::vector<const dock::ToolWindowItem*>{};
        const bool showBotPrimary = (anchor == dock::ToolAnchor::Left) && !botPrimary.empty();
        const bool showBotSecondary = (anchor == dock::ToolAnchor::Right) && !botSecondary.empty();
        const bool isDropEdge = drag->draggingStripe && drag->hasDropTarget && drag->dropAnchor == anchor;
        if (primary.empty() && secondary.empty() && !showBotPrimary && !showBotSecondary && !isDropEdge) return;
        const Color bg = isDropEdge ? Tok::color(Tk::kColorPrimary).withAlpha(0.14f) : resolvedStripeBg;
        auto stripeBody = [&] {
            Column(Mod().fixedWidth(props.stripeWidth).fillMaxHeight()
                       .background(bg)
                       .padding(Edges{ 0.f, 6.f, 0.f, 6.f }).alignItems(Align::Center).gapSize(2.f),
                   [&] {
                       emitStripeGroup(anchor, dock::ToolSlot::Primary, false, anchor);
                       if (showBotPrimary) {
                           if (!primary.empty()) {
                               Box(Mod().fixedWidth(std::max(12.f, props.stripeWidth - 16.f)).fixedHeight(1.f)
                                       .margin(Edges{ 0.f, 4.f, 0.f, 4.f }).background(Tok::color(Tk::kColorBorderBase)));
                           }
                           emitStripeGroup(dock::ToolAnchor::Bottom, dock::ToolSlot::Primary, false, anchor);
                       }
                       Box(Mod().growWeight(1.f));
                       if (showBotSecondary) {
                           emitStripeGroup(dock::ToolAnchor::Bottom, dock::ToolSlot::Secondary, false, anchor);
                           if (!secondary.empty()) {
                               Box(Mod().fixedWidth(std::max(12.f, props.stripeWidth - 16.f)).fixedHeight(1.f)
                                       .margin(Edges{ 0.f, 4.f, 0.f, 4.f }).background(Tok::color(Tk::kColorBorderBase)));
                           }
                       }
                       emitStripeGroup(anchor, dock::ToolSlot::Secondary, false, anchor);
                   });
        };
        Row(Mod().fillMaxHeight(), [&] {
            if (anchor == dock::ToolAnchor::Right && !props.islandsMode) {
                Box(Mod().fixedWidth(1.f).fillMaxHeight().background(Tok::color(Tk::kColorBorderBase)));
            }
            stripeBody();
            if (anchor == dock::ToolAnchor::Left && !props.islandsMode) {
                Box(Mod().fixedWidth(1.f).fillMaxHeight().background(Tok::color(Tk::kColorBorderBase)));
            }
        });
    };

    const bool hasBottomTools = !props.verticalStripesOnly &&
                                (!model->toolsAt(dock::ToolAnchor::Bottom, dock::ToolSlot::Primary).empty() ||
                                 !model->toolsAt(dock::ToolAnchor::Bottom, dock::ToolSlot::Secondary).empty() ||
                                 (drag->draggingStripe && drag->hasDropTarget && drag->dropAnchor == dock::ToolAnchor::Bottom));

    auto emitUnpinnedDrawer = [&](dock::ToolAnchor anchor) {
        Key(0xD2A70000ull + static_cast<uint64_t>(anchor), [&] {
            auto lastOpenId = UseState<std::wstring>(std::wstring{});
            const bool isOpen = hasOpenInMode(*model, anchor, dock::ToolMode::DockedUnpinned);
            if (isOpen) {
                for (const auto& t : model->allTools()) {
                    if (t.anchor == anchor && t.open && t.mode == dock::ToolMode::DockedUnpinned) {
                        if (lastOpenId.peek() != t.id) lastOpenId.mutate() = t.id;
                        break;
                    }
                }
            }
            PresenceSpec dps;
            dps.enterMs = 165;
            dps.exitMs = 120;
            dps.enterCurve = Easing::EmphasizedDecel;
            dps.exitCurve = Easing::EmphasizedAccel;
            dps.useSpringEnter = true;
            dps.enterSpring = SpringSpec::snappy();
            const PresenceState ps = UsePresence(isOpen, dps);
            if (!ps.mounted) return;
            const float ext = model->edgeState(anchor).extent;
            const float off = ext * (1.f - ps.progress);
            const float tx = (anchor == dock::ToolAnchor::Left) ? -off : ((anchor == dock::ToolAnchor::Right) ? off : 0.f);
            const float ty = (anchor == dock::ToolAnchor::Bottom) ? off : 0.f;
            const std::wstring fallbackId = lastOpenId.peek();
            if (anchor == dock::ToolAnchor::Left) {
                Row(Mod().fixedWidth(ext + 1.f).fillMaxHeight().opacity(ps.opacity).translate(tx, ty), [&] {
                    emitEdgePanel(model, dock::ToolAnchor::Left, dock::ToolMode::DockedUnpinned, props.renderTool,
                                  props.renderToolHeaderActions, props.onDetachToolWindow,
                                  Mod().growWeight(1.f).fillMaxHeight().clipContent(),
                                  props.islandsMode, props.islandRadius, props.toolHeaderHeight, resolvedPanelBg, fallbackId);
                    if (!props.islandsMode) {
                        Box(Mod().fixedWidth(1.f).fillMaxHeight().background(Tok::color(Tk::kColorBorderBase)));
                    }
                });
            } else if (anchor == dock::ToolAnchor::Right) {
                Box(Mod().fillMaxSize().alignItems(Align::End), [&] {
                    Row(Mod().fixedWidth(ext + 1.f).fillMaxHeight().opacity(ps.opacity).translate(tx, ty), [&] {
                        if (!props.islandsMode) {
                            Box(Mod().fixedWidth(1.f).fillMaxHeight().background(Tok::color(Tk::kColorBorderBase)));
                        }
                        emitEdgePanel(model, dock::ToolAnchor::Right, dock::ToolMode::DockedUnpinned, props.renderTool,
                                      props.renderToolHeaderActions, props.onDetachToolWindow,
                                      Mod().growWeight(1.f).fillMaxHeight().clipContent(),
                                      props.islandsMode, props.islandRadius, props.toolHeaderHeight, resolvedPanelBg, fallbackId);
                    });
                });
            } else {
                Box(Mod().fillMaxSize().justifyContent(Justify::End), [&] {
                    Column(Mod().fixedHeight(ext + 1.f).fillMaxWidth().opacity(ps.opacity).translate(tx, ty), [&] {
                        if (!props.islandsMode) {
                            Box(Mod().fixedHeight(1.f).fillMaxWidth().background(Tok::color(Tk::kColorBorderBase)));
                        }
                        emitEdgePanel(model, dock::ToolAnchor::Bottom, dock::ToolMode::DockedUnpinned, props.renderTool,
                                      props.renderToolHeaderActions, props.onDetachToolWindow,
                                      Mod().growWeight(1.f).fillMaxWidth().clipContent(),
                                      props.islandsMode, props.islandRadius, props.toolHeaderHeight, resolvedPanelBg, fallbackId);
                    });
                });
            }
        });
    };

    *rootRef = Column(std::move(m).clipContent(), [&] {
        Row(Mod().growWeight(1.f).fillMaxWidth().clipContent(), [&] {
            emitVerticalStripe(dock::ToolAnchor::Left);
            if (hasOpenInMode(*model, dock::ToolAnchor::Left, dock::ToolMode::DockedPinned)) {
                emitEdgePanel(model, dock::ToolAnchor::Left, dock::ToolMode::DockedPinned, props.renderTool,
                              props.renderToolHeaderActions, props.onDetachToolWindow,
                              Mod().fixedWidth(model->edgeState(dock::ToolAnchor::Left).extent).fillMaxHeight().clipContent(),
                              props.islandsMode, props.islandRadius, props.toolHeaderHeight, resolvedPanelBg);
                emitEdgeSplitter(model, drag, dock::ToolAnchor::Left, props.splitterThickness, props.islandsMode);
            }

            // 中心列（DockSpace + 底部 Pinned + 抽屉覆盖层 + Float 浮窗）
            *centerRef = Stack(Mod().growWeight(1.f).fillMaxHeight().clipContent(), [&] {
                Column(Mod().fillMaxSize().clipContent(), [&] {
                    // 捕获阶段观测中心编辑区 PointerDown（不吞事件），即使子级 CodeEditor/Tab 消费点击也能自动收起 Unpinned 抽屉
                    EmitSpec editorClickObserver;
                    editorClickObserver.layout = LayoutKind::Column;
                    editorClickObserver.capture = true;
                    editorClickObserver.onEvent = [model, autoCollapse = props.autoCollapseUnpinnedOnEditorClick](Event& e) -> bool {
                        if (autoCollapse && e.type == EventType::PointerDown) {
                            collapseAllUnpinned(model);
                        }
                        return false;
                    };
                    Emit(editorClickObserver, Mod().growWeight(1.f).fillMaxWidth().clipContent(), [&] {
                        DockSpaceProps ep = props.editorProps;
                        ep.model = model->editorAreaPtr();
                        ep.islandsMode = ep.islandsMode || props.islandsMode;
                        ep.islandRadius = props.islandRadius;
                        if (!ep.emptySlot && props.editorEmptySlot) ep.emptySlot = props.editorEmptySlot;
                        DockSpace(ep, Mod().fillMaxSize());
                    });

                    if (hasOpenInMode(*model, dock::ToolAnchor::Bottom, dock::ToolMode::DockedPinned)) {
                        emitEdgeSplitter(model, drag, dock::ToolAnchor::Bottom, props.splitterThickness, props.islandsMode);
                        emitEdgePanel(model, dock::ToolAnchor::Bottom, dock::ToolMode::DockedPinned, props.renderTool,
                                      props.renderToolHeaderActions, props.onDetachToolWindow,
                                      Mod().fixedHeight(model->edgeState(dock::ToolAnchor::Bottom).extent).fillMaxWidth().clipContent(),
                                      props.islandsMode, props.islandRadius, props.toolHeaderHeight, resolvedPanelBg);
                    }
                });

                // 抽屉覆盖层（DockedUnpinned 带平滑滑入/淡出）
                emitUnpinnedDrawer(dock::ToolAnchor::Left);
                emitUnpinnedDrawer(dock::ToolAnchor::Right);
                emitUnpinnedDrawer(dock::ToolAnchor::Bottom);

                // 浮动工具窗（ToolMode::Float）：支持标题栏拖拽平移 + 右/底/右下角拖拽缩放
                Rect centerBounds{};
                const bool hasCenterBounds = centerRef->valid() && nodeRect(*centerRef, &centerBounds) &&
                                             centerBounds.w > 120.f && centerBounds.h > 120.f;
                for (const auto& t : model->allTools()) {
                    if (!t.open || t.mode != dock::ToolMode::Float) continue;
                    float fw = std::max(240.f, t.floatRect.w);
                    float fh = std::max(160.f, t.floatRect.h);
                    float fx = std::max(8.f, t.floatRect.x);
                    float fy = std::max(8.f, t.floatRect.y);
                    if (hasCenterBounds) {
                        fw = std::min(fw, std::max(220.f, centerBounds.w - 16.f));
                        fh = std::min(fh, std::max(140.f, centerBounds.h - 16.f));
                        fx = std::clamp(fx, 8.f, std::max(8.f, centerBounds.w - fw - 8.f));
                        fy = std::clamp(fy, 8.f, std::max(8.f, centerBounds.h - fh - 8.f));
                    }
                    Key(toolKey(t.id) ^ 0xF10A7ull, [&] {
                        auto makeResizeHandler = [model, drag, centerRef, id = t.id, initRect = t.floatRect](int mask) {
                            return [model, drag, centerRef, id, initRect, mask](Event& e) -> bool {
                                if (e.type == EventType::PointerDown && e.button == 0) {
                                    drag->resizingFloat = true;
                                    drag->draggingFloat = false;
                                    drag->floatResizeMask = mask;
                                    drag->floatId = id;
                                    drag->floatStartWin = e.windowPos;
                                    const auto* cur = model->findTool(id);
                                    drag->floatStartRect = cur ? cur->floatRect : initRect;
                                    e.stop();
                                    return true;
                                }
                                if (e.type == EventType::PointerMove && drag->resizingFloat && drag->floatId == id) {
                                    Rect nr = drag->floatStartRect;
                                    Rect rb{ 0.f, 0.f, 1280.f, 800.f };
                                    if (centerRef->valid()) nodeRect(*centerRef, &rb);
                                    if (drag->floatResizeMask & 1) {
                                        const float maxW = std::max(260.f, rb.w - nr.x - 8.f);
                                        nr.w = std::clamp(nr.w + (e.windowPos.x - drag->floatStartWin.x), 260.f, maxW);
                                    }
                                    if (drag->floatResizeMask & 2) {
                                        const float maxH = std::max(180.f, rb.h - nr.y - 8.f);
                                        nr.h = std::clamp(nr.h + (e.windowPos.y - drag->floatStartWin.y), 180.f, maxH);
                                    }
                                    model->setToolFloatRect(id, nr);
                                    e.stop();
                                    return true;
                                }
                                if (e.type == EventType::PointerUp && e.button == 0 && drag->resizingFloat && drag->floatId == id) {
                                    drag->resizingFloat = false;
                                    drag->floatId.clear();
                                    e.stop();
                                    return true;
                                }
                                return false;
                            };
                        };

                        Stack(Mod().margin(Edges{ fx, fy, 0.f, 0.f })
                                  .fixedWidth(fw)
                                  .fixedHeight(fh)
                                  .background(Tok::color(Tk::kColorBgPage))
                                  .border(Tok::color(Tk::kColorBorderBase), 1.f)
                                  .radius(Tok::number(Tk::kRadiusMd))
                                  .clipContent(),
                              [&] {
                                  Column(Mod().fillMaxSize(), [&] {
                                      emitToolHeader(model, t, props.renderToolHeaderActions, props.onDetachToolWindow,
                                                     {}, {}, false, drag, centerRef);
                                      Box(Mod().growWeight(1.f).fillMaxWidth().clipContent(), [&] {
                                          if (props.renderTool) props.renderTool(t);
                                      });
                                  });
                                  // 右边缘 6px 缩放手柄
                                  Box(Mod().margin(Edges{ fw - 6.f, 28.f, 0.f, 6.f }).fixedWidth(6.f).fillMaxHeight()
                                          .cursorShape(CursorShape::SizeWE),
                                      makeResizeHandler(1));
                                  // 底边缘 6px 缩放手柄
                                  Box(Mod().margin(Edges{ 0.f, fh - 6.f, 6.f, 0.f }).fillMaxWidth().fixedHeight(6.f)
                                          .cursorShape(CursorShape::SizeNS),
                                      makeResizeHandler(2));
                                  // 右下角 10x10 双向缩放手柄
                                  Box(Mod().margin(Edges{ fw - 10.f, fh - 10.f, 0.f, 0.f }).size(10.f, 10.f)
                                          .cursorShape(CursorShape::Move),
                                      makeResizeHandler(3));
                              });
                    });
                }
            });

            if (hasOpenInMode(*model, dock::ToolAnchor::Right, dock::ToolMode::DockedPinned)) {
                emitEdgeSplitter(model, drag, dock::ToolAnchor::Right, props.splitterThickness, props.islandsMode);
                emitEdgePanel(model, dock::ToolAnchor::Right, dock::ToolMode::DockedPinned, props.renderTool,
                              props.renderToolHeaderActions, props.onDetachToolWindow,
                              Mod().fixedWidth(model->edgeState(dock::ToolAnchor::Right).extent).fillMaxHeight().clipContent(),
                              props.islandsMode, props.islandRadius, props.toolHeaderHeight, resolvedPanelBg);
            }
            emitVerticalStripe(dock::ToolAnchor::Right);
        });

        if (hasBottomTools) {
            const bool dropBottom = drag->draggingStripe && drag->hasDropTarget && drag->dropAnchor == dock::ToolAnchor::Bottom;
            const Color bBg = dropBottom ? Tok::color(Tk::kColorPrimary).withAlpha(0.14f) : resolvedStripeBg;
            if (!props.islandsMode) {
                Box(Mod().fixedHeight(1.f).fillMaxWidth().background(Tok::color(Tk::kColorBorderBase)));
            }
            Row(Mod().fixedHeight(props.bottomStripeHeight).fillMaxWidth()
                     .background(bBg)
                     .padding(Edges{ 8.f, 2.f, 8.f, 2.f }).alignItems(Align::Center).gapSize(4.f),
                [&] {
                    emitStripeGroup(dock::ToolAnchor::Bottom, dock::ToolSlot::Primary, true, dock::ToolAnchor::Bottom);
                    Box(Mod().growWeight(1.f));
                    emitStripeGroup(dock::ToolAnchor::Bottom, dock::ToolSlot::Secondary, true, dock::ToolAnchor::Bottom);
                });
        }
    });
}

}  // namespace el::ui
