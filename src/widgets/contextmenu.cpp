// ContextMenu 实现：包裹任意内容，在其上右键时于指针位置弹出命令面板（等价 el-dropdown trigger="contextmenu"）。
// 支持二级子菜单（ContextMenuItem::children）、快捷键列与面板内滚动。
#include "el/widgets/contextmenu.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "menu_cascade.h"
#include "overlay_common.h"
#include "shadow.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

constexpr float kItemH = 34.f;
constexpr float kPadX = 8.f;
constexpr float kIconSz = 14.f;
constexpr float kIconGap = 6.f;
constexpr float kMinMenuW = 160.f;
constexpr float kMaxMenuW = 320.f;
constexpr float kGapY = 0.f;         // 项间紧贴，悬停块无碎缝
constexpr float kDividerH = 1.f;
constexpr float kDividerMarginY = 3.f;
constexpr float kDividerSlotH = kDividerH + kDividerMarginY * 2.f;
constexpr float kDividerInsetX = 8.f;
constexpr float kBarGutter = 10.f;   // 滚动条占位，避免压住快捷键列
constexpr float kChildArrowSz = 12.f;
constexpr int kSubHideMs = 200;      // 移出子菜单后的收起延时

// 面板状态：打开与否、弹出坐标（窗口坐标）、聚焦请求（级联字段继承 MenuCascadeState）
struct MenuState : detail::MenuCascadeState {
    bool open = false;
    Point at;
    bool pendingFocus = false;      // 右键弹出后自动将焦点切入菜单面板以便键盘立即操作
};

struct PanelVisual : VisualBase {
    float radius = 8.f;
};

// 与 Dropdown 同一套浮层表面：统一复用 detail::drawMenuSurface
void drawPanel(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PanelVisual*>(raw);
    detail::drawMenuSurface(c, v.bounds, v.radius);
}

struct ItemVisual : VisualBase {
    std::wstring label;
    std::wstring shortcut;
    std::wstring iconName;
    FontSpec font;
    FontSpec shortcutFont;
    float hoverRadius = 8.f;
    bool disabled = false;
    bool danger = false;
    bool checkable = false;
    bool checked = false;
    bool highlighted = false;
    bool reserveIcon = false;
    bool hasChildren = false;   // 右侧画展开箭头
    bool custom = false;        // 内容由 itemSlot 绘制，视觉层仅画悬停底
};

void drawItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ItemVisual*>(raw);
    const float hotT = v.disabled ? 0.f : (v.highlighted ? 1.f : v.hoverT);
    if (hotT > 0.01f) {
        const Color bg = Tok::color(v.danger ? Tk::kColorDangerSubtle : Tk::kColorBgHover);
        c.fillRoundRect(v.bounds, v.hoverRadius,
                        bg.withAlpha(hotT * (static_cast<float>(bg.a()) / 255.f)));
    }
    if (v.custom) return;

    const Color fg = v.disabled ? Tok::color(Tk::kColorTextDisabled)
                                : Tok::color(v.danger ? Tk::kColorDanger : Tk::kColorTextPrimary);
    float x = v.bounds.x + kPadX;
    if (v.reserveIcon) {
        const Rect ir{ x, v.bounds.y + (v.bounds.h - kIconSz) * 0.5f, kIconSz, kIconSz };
        if (v.checkable && v.checked) {
            c.drawSvg(SvgRef{ Tok::text(Tk::kIconCheck).c_str() }, ir, fg);
        } else if (!v.iconName.empty()) {
            c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, fg);
        }
        x += kIconSz + kIconGap;
    }

    const float tail = v.hasChildren ? kChildArrowSz + kIconGap : 0.f;
    const float rightLimit = v.bounds.right() - kPadX - tail;
    float textRight = rightLimit;
    if (!v.shortcut.empty()) {
        const float sw = measureText(v.shortcut, v.shortcutFont, kInfinity, false).w;
        paintText(c, v.shortcut, v.shortcutFont,
                  Rect{ rightLimit - sw, v.bounds.y, sw, v.bounds.h },
                  Tok::color(Tk::kColorTextPlaceholder), Align::Start, false, false);
        textRight = rightLimit - sw - kIconGap * 2.f;
    }
    paintText(c, v.label, v.font, Rect{ x, v.bounds.y, std::max(0.f, textRight - x), v.bounds.h }, fg,
              Align::Start, false, true);
    if (v.hasChildren) {
        const Rect ar{ v.bounds.right() - kPadX - kChildArrowSz,
                       v.bounds.y + (v.bounds.h - kChildArrowSz) * 0.5f, kChildArrowSz, kChildArrowSz };
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconChevronRight).c_str() }, ar,
                  v.disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextPlaceholder));
    }
}

inline bool isItemInteractive(const ContextMenuItem& it) { return !it.disabled; }

float menuContentHeight(const std::vector<ContextMenuItem>& list) {
    float h = 0.f;
    int children = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].divided && i > 0) {
            h += kDividerSlotH;
            ++children;
        }
        h += kItemH;
        ++children;
    }
    return children > 1 ? h + kGapY * (float)(children - 1) : h;
}

float menuItemTop(const std::vector<ContextMenuItem>& list, int index) {
    float top = 0.f;
    int children = 0;
    for (int i = 0; i < index; ++i) {
        if (list[static_cast<size_t>(i)].divided && i > 0) {
            top += kDividerSlotH;
            ++children;
        }
        top += kItemH;
        ++children;
    }
    if (index >= 0 && index < (int)list.size() && list[static_cast<size_t>(index)].divided && index > 0) {
        top += kDividerSlotH;
        ++children;
    }
    return top + kGapY * (float)children;
}

// 键盘高亮项变化后把它带回可视区；viewH <= 0 表示面板不滚动
float followActive(float offset, const std::vector<ContextMenuItem>& list, int active, float viewH) {
    if (viewH <= 0.f || active < 0 || active >= (int)list.size()) return 0.f;
    const float total = menuContentHeight(list);
    const float top = menuItemTop(list, active);
    if (top < offset) offset = top;
    else if (top + kItemH > offset + viewH) offset = top + kItemH - viewH;
    return std::clamp(offset, 0.f, std::max(0.f, total - viewH));
}

}  // namespace

void ContextMenu(const ContextMenuProps& props, Slot child, Modifier m) {
    const std::vector<ContextMenuItem>* items = props.items;
    auto itemsSnap = items ? std::make_shared<std::vector<ContextMenuItem>>(*items)
                           : std::make_shared<std::vector<ContextMenuItem>>();
    const bool disabled = props.disabled;
    const auto beforeOpen = props.beforeOpen;
    const auto onCommand = props.onCommand;
    const auto onVisibleChange = props.onVisibleChange;

    State<MenuState> st = UseState<MenuState>(MenuState{});
    if (disabled && st.peek().open) {
        MenuState& cur = st.mutate();
        cur.open = false;
        cur.active = -1;
        detail::clearCascadeSubPath(cur);
        cur.offset = 0.f;
        if (onVisibleChange) {
            postDelayed(0.0, [onVisibleChange] { onVisibleChange(false); });
        }
    }
    const MenuState state = st.get();
    PresenceSpec menuSpec;
    menuSpec.enterMs = 155;
    menuSpec.exitMs = 100;
    menuSpec.useSpringEnter = true;
    menuSpec.enterSpring = SpringSpec::stiff();
    const bool openNow = state.open && !disabled && items && !items->empty();
    const PresenceState ps = UsePresence(openNow, menuSpec);
    // 面板内边距与内容可视高度：maxHeight > 0 且内容更高时，项列表在面板内部纵向滚动
    const float pad = Tok::number(Tk::kSpaceXs);
    const float viewH = props.maxHeight > 0.f ? std::max(0.f, props.maxHeight - pad * 2.f) : 0.f;

    auto close = [st, onVisibleChange] {
        MenuState s = st.peek();
        if (!s.open) return;
        s.open = false;
        s.active = -1;
        s.offset = 0.f;
        detail::clearCascadeSubPath(s);
        st.set(std::move(s));
        if (onVisibleChange) onVisibleChange(false);
    };

    // 键盘：↑↓ 在当前层级可用项间移动、→ / ← 级联展开与收起子菜单、Enter 触发；Esc 与 Tab 返回 false 交给引擎
    EventFn onKey = [st, itemsSnap, disabled, onCommand, close, viewH](Event& e) -> bool {
        if (e.type != EventType::KeyDown || disabled) return false;
        if (!st.peek().open || itemsSnap->empty()) return false;
        return detail::handleCascadeMenuKey(
            st, *itemsSnap, e, isItemInteractive,
            [viewH](float off, const std::vector<ContextMenuItem>& list, int idx) {
                return followActive(off, list, idx, viewH);
            },
            [close, onCommand](const std::wstring& key) {
                close();
                if (onCommand) onCommand(key);
            });
    };

    // 包裹容器：右键（button=1）记录指针坐标并弹菜单，其余事件原样放行（不抢内部控件焦点）
    EmitSpec wrap;
    wrap.kind = ComponentKind::ContextMenu;
    wrap.layout = LayoutKind::Stack;
    wrap.focusable = false;
    wrap.onEvent = [st, itemsSnap, disabled, onKey, beforeOpen, onVisibleChange](Event& e) -> bool {
        if (disabled) return false;  // 禁用只关闭右键触发，包裹内容照常工作
        if (e.type == EventType::PointerDown && e.button == 1) {
            if (itemsSnap->empty()) return false;
            if (beforeOpen && !beforeOpen()) return false;  // 业务拦截：本次不弹菜单
            MenuState s = st.peek();
            const bool wasOpen = s.open;
            s.open = true;
            s.at = e.windowPos;
            s.active = -1;
            s.offset = 0.f;
            s.pendingFocus = true;
            detail::clearCascadeSubPath(s);
            st.set(std::move(s));
            if (!wasOpen && onVisibleChange) onVisibleChange(true);
            e.stop();  // 截断右键，避免穿透到外层容器
            return true;
        }
        return onKey(e);
    };
    const NodeRef wrapRef = Emit(wrap, std::move(m), std::move(child));

    if (!ps.mounted || !items || items->empty()) return;

    FontSpec font = Tok::font(Tk::kFontBase);
    font.lineHeight = 0.f;
    FontSpec shortcutFont = font;
    shortcutFont.size = Tok::number(Tk::kFontSizeXs);

    // 宽度：一组内的项取同一宽度，图标 / 快捷键 / 子菜单箭头各列对齐
    auto measureList = [&font, &shortcutFont, pad](const std::vector<ContextMenuItem>& list, bool& anyIcon,
                                                   bool& anyChildren) {
        anyIcon = false;
        anyChildren = false;
        float labelW = 0.f;
        float shortcutW = 0.f;
        for (const ContextMenuItem& it : list) {
            if (!it.iconName.empty() || it.checkable) anyIcon = true;
            if (!it.children.empty()) anyChildren = true;
            labelW = std::max(labelW, measureText(it.label, font, kInfinity, false).w);
            if (!it.shortcut.empty()) {
                shortcutW = std::max(shortcutW, measureText(it.shortcut, shortcutFont, kInfinity, false).w);
            }
        }
        const float natural = kPadX * 2.f + labelW + (anyIcon ? kIconSz + kIconGap : 0.f) +
                              (shortcutW > 0.f ? kIconGap * 2.f + shortcutW : 0.f) +
                              (anyChildren ? kChildArrowSz + kIconGap : 0.f);
        return std::clamp(natural, kMinMenuW - pad * 2.f, kMaxMenuW - pad * 2.f);
    };

    bool anyIcon = false;
    bool anyChildren = false;
    float itemW = measureList(*items, anyIcon, anyChildren);
    if (props.minWidth > 0.f) {
        itemW = std::max(itemW, props.minWidth);
    }
    const auto itemSlot = props.itemSlot;
    const float panelRadius = Tok::number(Tk::kRadiusLg);
    const float itemRadius = std::max(4.f, panelRadius - pad);
    const bool scrollable = viewH > 0.f && menuContentHeight(*items) > viewH;

    // 发射一行：支持各层级的悬停/点击级联子菜单展开
    auto emitRow = [&](const std::vector<ContextMenuItem>& list, size_t index, float width, bool reserveIcon,
                       int depth, bool highlighted, std::vector<NodeRef>* nodes) {
        const ContextMenuItem& it = list[index];
        if (it.divided && index > 0) {
            PaintBox(PaintBoxProps{ {}, [](Canvas& c, const Rect& r) {
                         const float bh = std::max(0.5f, Tok::number(Tk::kBorderWidth));
                         const float y = std::floor(r.y + r.h * 0.5f);
                         c.fillRect(Rect{ r.x + kDividerInsetX, y,
                                          std::max(0.f, r.w - kDividerInsetX * 2.f), bh },
                                    Tok::color(Tk::kColorBorderLight));
                     } },
                     Modifier{}.fixedWidth(width).fixedHeight(kDividerSlotH));
        }
        auto iv = std::make_shared<ItemVisual>();
        iv->label = it.label;
        iv->shortcut = it.shortcut;
        iv->iconName = it.iconName;
        iv->font = font;
        iv->shortcutFont = shortcutFont;
        iv->hoverRadius = itemRadius;
        iv->disabled = it.disabled;
        iv->danger = it.danger;
        iv->checkable = it.checkable;
        iv->checked = it.checked;
        iv->highlighted = highlighted;
        iv->reserveIcon = reserveIcon;
        iv->hasChildren = depth < detail::kMenuMaxSubDepth && !it.children.empty();
        iv->custom = static_cast<bool>(itemSlot);

        Modifier rm = Modifier{}.fixedWidth(width).fixedHeight(kItemH);
        applyCursor(rm, it.disabled);

        EmitSpec row;
        row.kind = ComponentKind::ContextMenu;
        row.visual = iv;
        row.draw = drawItem;
        row.interactionPaint = it.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        Slot custom;
        if (itemSlot) {
            row.layout = LayoutKind::Row;
            rm.alignItems(Align::Center);
            custom = [itemSlot, &it] { itemSlot(it); };
        }

        const std::wstring key = it.key;
        const int idx = static_cast<int>(index);
        const bool branch = iv->hasChildren;
        Semantics rowSem;
        rowSem.role = Role::MenuItem;
        rowSem.label = it.label;
        rowSem.disabled = it.disabled;
        rowSem.expandable = branch;
        rowSem.expanded = branch && detail::cascadeSubOpenAt(state, depth) == idx;
        if (!it.disabled) {
            if (branch) {
                rowSem.toggleExpand = [st, depth, idx] {
                    const int cur = detail::cascadeSubOpenAt(st.peek(), depth);
                    detail::setCascadeSubAt(st, depth, cur == idx ? -1 : idx);
                };
                rowSem.invoke = rowSem.toggleExpand;
            } else {
                rowSem.invoke = [key, onCommand, close] {
                    close();
                    if (onCommand) onCommand(key);
                };
            }
        }
        row.semantics = &rowSem;
        EventFn click = makeClickHandler([key, branch, depth, idx, onCommand, close, st] {
            if (branch) {   // 有子菜单的行：点击只开合对应层子菜单，不触发命令
                const int cur = detail::cascadeSubOpenAt(st.peek(), depth);
                detail::setCascadeSubAt(st, depth, cur == idx ? -1 : idx);
                return;
            }
            close();
            if (onCommand) onCommand(key);
        });
        row.onEvent = disabledGuard(it.disabled, [click, st, depth, idx, branch](Event& e) -> bool {
            if (e.type == EventType::PointerEnter) {
                detail::setCascadeHoverAt(st, depth, idx, branch);
                return false;
            }
            if (branch && e.type == EventType::PointerLeave) {
                detail::scheduleCascadeSubClose(st, kSubHideMs / 1000.0);
                return false;
            }
            return click(e);
        });
        // 菜单项身份：混合序号避免空 key（如多分组标题）碰撞（12 §2）
        NodeRef node;
        const uint64_t itemKey =
            static_cast<uint64_t>(std::hash<std::wstring>{}(it.key)) ^
            (static_cast<uint64_t>(idx + 1) * 0x9E3779B97F4A7C15ull);
        Key(itemKey, [&] { node = Emit(row, std::move(rm), std::move(custom)); });
        if (nodes) nodes->push_back(node);
    };

    auto pv = std::make_shared<PanelVisual>();
    pv->radius = Tok::number(Tk::kRadiusLg);

    Semantics menuSem;
    menuSem.role = Role::Menu;
    menuSem.focusable = true;

    EmitSpec panel;
    panel.kind = ComponentKind::ContextMenu;
    panel.layout = LayoutKind::Column;
    panel.visual = pv;
    panel.draw = drawPanel;
    panel.focusable = false;   // 由内部 focusHost 作为唯一可聚焦宿主，避免 Tab 链重复停靠与按键双触发
    panel.inert = ps.exiting;
    panel.semantics = &menuSem;

    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZDropdown);
    os.placement = Placement::AtPoint;
    os.at = state.at;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = !ps.exiting;
    if (!ps.exiting) os.onDismiss = close;

    auto focusHostRef = std::make_shared<NodeRef>();

    // 多级级联子菜单：锚在父级展开项右侧，层级随 depth 递增压在父面板之上
    auto emitSubmenu = [&](auto& self, const ContextMenuItem& parent, NodeRef anchorNode, int depth) -> void {
        if (depth > detail::kMenuMaxSubDepth || parent.children.empty()) return;
        const std::vector<ContextMenuItem>& kids = parent.children;
        bool kidIcon = false;
        bool kidChildren = false;
        const float kidW = measureList(kids, kidIcon, kidChildren);
        const bool kidScrollable = viewH > 0.f && menuContentHeight(kids) > viewH;

        auto kidPanel = std::make_shared<PanelVisual>();
        kidPanel->radius = panelRadius;

        EmitSpec kidSpec;
        kidSpec.kind = ComponentKind::ContextMenu;
        kidSpec.layout = LayoutKind::Column;
        kidSpec.visual = kidPanel;
        kidSpec.draw = drawPanel;
        kidSpec.focusable = false;   // 维持唯一 focusHost 焦点，关闭子菜单不失焦
        kidSpec.inert = ps.exiting;
        kidSpec.onEvent = [st, onKey, focusHostRef, exiting = ps.exiting](Event& e) -> bool {
            if (e.type == EventType::PointerEnter || e.type == EventType::PointerMove) detail::cancelCascadeSubClose(st);
            else if (e.type == EventType::PointerLeave) detail::scheduleCascadeSubClose(st, kSubHideMs / 1000.0);
            else if (e.type == EventType::PointerDown && !exiting && focusHostRef && focusHostRef->valid()) {
                requestFocus(*focusHostRef, false);
            }
            return onKey(e);
        };

        OverlaySpec sos;
        sos.z = (int32_t)Tok::number(Tk::kZDropdown) + depth;
        sos.placement = Placement::RightStart;
        sos.anchor = anchorNode.p;
        sos.margin = Tok::number(Tk::kSpaceXs) / 2.f;   // 紧贴父面板右侧
        sos.dismissOnOutsideClick = !ps.exiting;
        if (!ps.exiting) sos.onDismiss = close;

        const size_t slotIdx = static_cast<size_t>(depth - 1);
        const int activeIdx = slotIdx < state.subActive.size() ? state.subActive[slotIdx] : -1;
        const float subOff = slotIdx < state.subOffsets.size() ? state.subOffsets[slotIdx] : 0.f;

        const uint64_t subKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(anchorNode.p)) + 1u;
        Key(subKey, [&] {
            EmitOverlay(sos, kidSpec, Modifier{}.padding(pad).gapSize(kGapY).alignItems(Align::Start), [&] {
                std::vector<NodeRef> subNodes;
                subNodes.reserve(kids.size());
                auto emitKids = [&] {
                    for (size_t k = 0; k < kids.size(); ++k) {
                        emitRow(kids, k, kidW, kidIcon, depth, static_cast<int>(k) == activeIdx, &subNodes);
                    }
                };
                if (!kidScrollable) {
                    emitKids();
                } else {
                    Scroll(ScrollProps{ .axis = Orientation::Vertical,
                                        .offset = subOff,
                                        .onScroll = [st, slotIdx](float value) {
                                            auto& s = st.mutate();
                                            if (slotIdx < s.subOffsets.size()) s.subOffsets[slotIdx] = value;
                                            st.touch();
                                        } },
                           Modifier{}.fixedWidth(kidW + kBarGutter).fixedHeight(viewH), [&] {
                               Column(Modifier{}.fixedWidth(kidW).gapSize(kGapY).alignItems(Align::Start), emitKids);
                           });
                }
                const int nextIdx = detail::cascadeSubOpenAt(state, depth);
                if (nextIdx >= 0 && static_cast<size_t>(nextIdx) < subNodes.size()) {
                    self(self, kids[static_cast<size_t>(nextIdx)], subNodes[static_cast<size_t>(nextIdx)], depth + 1);
                }
            });
        });
    };

    // Column 的交叉轴默认拉伸，浮层要按内容收窄宽度，并挂利落微缩淡入动效与包裹锚点稳定 key
    Modifier menuMod = Modifier{}.padding(pad).gapSize(kGapY).alignItems(Align::Start);
    applyPresenceMotion(menuMod, ps, Placement::BelowStart, 5.f, 0.96f);
    const uint64_t overlayKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(wrapRef.p)) + 1u;
    Key(overlayKey, [&] {
        EmitOverlay(os, panel, std::move(menuMod), [&] {
            std::vector<NodeRef> nodes;
            nodes.reserve(items->size());
            auto emitRows = [&] {
                for (size_t i = 0; i < items->size(); ++i) {
                    emitRow(*items, i, itemW, anyIcon, 0, static_cast<int>(i) == state.active, &nodes);
                }
            };
            EmitSpec focusSpec;
            focusSpec.kind = ComponentKind::ContextMenu;
            focusSpec.layout = LayoutKind::Column;
            focusSpec.focusable = !ps.exiting;
            focusSpec.customFocusRing = true;  // 右键菜单焦点宿主仅承载键盘导航，由菜单项高亮表达当前项
            focusSpec.onEvent = onKey;
            const NodeRef focusHost = Emit(focusSpec, Modifier{}.gapSize(kGapY).alignItems(Align::Start), [&] {
                if (!scrollable) {
                    emitRows();
                } else {
                    // 面板高度封顶 maxHeight，菜单项在内部纵向滚动；偏移由组件持有，键盘高亮变化时跟随
                    Scroll(ScrollProps{ .axis = Orientation::Vertical,
                                        .offset = state.offset,
                                        .onScroll = [st](float value) {
                                            st.mutate().offset = value;
                                            st.touch();
                                        } },
                           Modifier{}.fixedWidth(itemW + kBarGutter).fixedHeight(viewH), [&] {
                               Column(Modifier{}.fixedWidth(itemW).gapSize(kGapY).alignItems(Align::Start), emitRows);
                           });
                }
            });
            *focusHostRef = focusHost;
            if (state.pendingFocus && !ps.exiting && focusHost.valid()) {
                st.mutate().pendingFocus = false;
                postDelayed(0.0, [focusHost] { requestFocus(focusHost, false); });
            }

            const int firstSub = detail::cascadeSubOpenAt(state, 0);
            if (firstSub >= 0 && static_cast<size_t>(firstSub) < nodes.size()) {
                emitSubmenu(emitSubmenu, (*items)[static_cast<size_t>(firstSub)], nodes[static_cast<size_t>(firstSub)], 1);
            }
        });
    });
}

}  // namespace el::ui
