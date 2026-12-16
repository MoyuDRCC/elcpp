// Dropdown 实现：柔和阴影浮层面板 + 分隔线 + 图标/危险项 + 点击或悬停触发。
// 增强：二级子菜单、splitButton、受控开合与开合事件、悬停延时、自定义项内容。
#include "el/widgets/dropdown.h"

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

constexpr float kMenuItemH = 34.f;
constexpr float kMenuItemDenseH = 30.f;
constexpr float kMenuHeaderH = 26.f;
constexpr float kMenuHeaderDenseH = 22.f;
constexpr float kMenuPadX = 8.f;
constexpr float kMenuIconSz = 14.f;
constexpr float kMenuGap = 6.f;
constexpr float kMenuGapY = 0.f;           // 项间紧贴，由行内垂直内边距提供舒适呼吸感
constexpr float kMenuDividerH = 1.f;
constexpr float kMenuDividerMarginY = 3.f;
constexpr float kMenuDividerSlotH = kMenuDividerH + kMenuDividerMarginY * 2.f;
constexpr float kMenuDividerInsetX = 8.f;  // 分隔线左右内缩与项内容对齐
constexpr float kMenuBarGutter = 10.f;     // 滚动条占位，避免压住菜单文字
constexpr float kChildArrowSz = 12.f;      // 子菜单展开箭头
constexpr int kShowAfterMs = 150;          // 悬停显示延时
constexpr int kHideAfterMs = 200;          // 移出隐藏延时

// 面板内部交互态（开合在 detail::PopupState 里，级联状态由 MenuCascadeState 承载）
struct DropdownState : detail::MenuCascadeState {};

struct MenuPanelVisual : VisualBase {
    float radius = 8.f;
};

void drawMenuPanel(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const MenuPanelVisual*>(raw);
    detail::drawMenuSurface(c, v.bounds, v.radius);
}

struct MenuItemVisual : VisualBase {
    std::wstring label;
    std::wstring shortcutHint;
    std::wstring iconName;
    FontSpec font;
    FontSpec shortcutFont;
    bool disabled = false;
    bool isHeader = false;      // 分组小标题：紧凑行高，不画悬停底
    bool danger = false;
    bool checkable = false;
    bool checked = false;
    bool highlighted = false;
    bool reserveIcon = false;
    bool hasChildren = false;   // 右侧画展开箭头
    bool custom = false;        // 内容由 itemSlot 提供：只画悬停底
    float rowH = kMenuItemH;
    float hoverRadius = 8.f;
    Color fgNormal;
    Color fgDanger;
    Color fgDisabled;
    Color fgArrow;
    Color fgShortcut;
    Color hoverBg;
    Color dangerHoverBg;
};

Size measureMenuItem(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const MenuItemVisual*>(raw);
    float w = kMenuPadX * 2.f + measureText(v.label, v.font, kInfinity, false).w;
    if (v.reserveIcon && !v.isHeader) w += kMenuIconSz + kMenuGap;
    if (!v.shortcutHint.empty() && !v.isHeader) {
        w += kMenuGap * 2.f + measureText(v.shortcutHint, v.shortcutFont, kInfinity, false).w;
    }
    if (v.hasChildren && !v.isHeader) w += kChildArrowSz + kMenuGap;
    return { std::max(116.f, w), v.rowH };
}

void drawMenuItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const MenuItemVisual*>(raw);
    if (!v.isHeader) {
        const float hotT = v.disabled ? 0.f : (v.highlighted ? 1.f : v.hoverT);
        if (hotT > 0.01f) {
            const Color bg = v.danger ? v.dangerHoverBg : v.hoverBg;
            c.fillRoundRect(v.bounds, v.hoverRadius,
                            bg.withAlpha(hotT * (static_cast<float>(bg.a()) / 255.f)));
        }
    }
    if (v.custom) return;   // 行内容由插槽绘制

    if (v.isHeader) {
        FontSpec hf = v.font;
        hf.size = std::max(10.f, v.font.size - 1.5f);
        hf.weight = 500;
        const Rect tr{ v.bounds.x + kMenuPadX, v.bounds.y, std::max(0.f, v.bounds.w - kMenuPadX * 2.f), v.bounds.h };
        paintText(c, v.label, hf, tr, v.fgArrow, Align::Start, false, true);
        return;
    }

    const Color fg = v.disabled ? v.fgDisabled : (v.danger ? v.fgDanger : v.fgNormal);
    float x = v.bounds.x + kMenuPadX;
    if (v.reserveIcon) {
        const Rect ir{ x, v.bounds.y + (v.bounds.h - kMenuIconSz) * 0.5f, kMenuIconSz, kMenuIconSz };
        if (v.checkable && v.checked) {
            c.drawSvg(SvgRef{ Tok::text(Tk::kIconCheck).c_str() }, ir, fg);
        } else if (!v.iconName.empty()) {
            c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, fg);
        }
        x += kMenuIconSz + kMenuGap;
    }
    const float tail = v.hasChildren ? kChildArrowSz + kMenuGap : 0.f;
    const float rightLimit = v.bounds.right() - kMenuPadX - tail;
    float textRight = rightLimit;
    if (!v.shortcutHint.empty()) {
        const float sw = measureText(v.shortcutHint, v.shortcutFont, kInfinity, false).w;
        paintText(c, v.shortcutHint, v.shortcutFont,
                  Rect{ rightLimit - sw, v.bounds.y, sw, v.bounds.h },
                  v.disabled ? v.fgDisabled : v.fgShortcut, Align::Start, false, false);
        textRight = rightLimit - sw - kMenuGap * 2.f;
    }
    const Rect tr{ x, v.bounds.y, std::max(0.f, textRight - x), v.bounds.h };
    paintText(c, v.label, v.font, tr, fg, Align::Start, false, true);
    if (v.hasChildren) {
        const Rect ar{ v.bounds.right() - kMenuPadX - kChildArrowSz,
                       v.bounds.y + (v.bounds.h - kChildArrowSz) * 0.5f, kChildArrowSz, kChildArrowSz };
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconChevronRight).c_str() }, ar, v.disabled ? v.fgDisabled : v.fgArrow);
    }
}

// splitButton 的箭头按钮：整块可点，悬停给一层柔和底色
struct SplitArrowVisual : VisualBase {
    Color fg;
    Color hoverBg;
};

Size measureSplitArrow(const void*, const Constraints&) {
    return { Tok::number(Tk::kIconSm) + Tok::number(Tk::kSpaceSm), 0.f };
}

void drawSplitArrow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SplitArrowVisual*>(raw);
    if (v.hoverT > 0.01f) {
        c.fillRoundRect(v.bounds.inset(2.f), Tok::number(Tk::kRadiusSm),
                        v.hoverBg.withAlpha(v.hoverT * (static_cast<float>(v.hoverBg.a()) / 255.f)));
    }
    const Rect ir{ v.bounds.x + (v.bounds.w - kChildArrowSz) * 0.5f,
                   v.bounds.y + (v.bounds.h - kChildArrowSz) * 0.5f, kChildArrowSz, kChildArrowSz };
    c.drawSvg(SvgRef{ Tok::text(Tk::kIconChevronDown).c_str() }, ir, v.fg);
}

inline bool isItemInteractive(const DropdownItem& it) {
    return !it.disabled && !it.isHeader;
}

inline float itemHeightOf(const DropdownItem& it, float rowH, float headerH) {
    return it.isHeader ? headerH : rowH;
}

// 面板内容总高（不含内边距）：项高 + 分隔线槽位 + 项间间隙
float menuContentHeight(const std::vector<DropdownItem>& items, float rowH, float headerH) {
    float h = 0.f;
    int children = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].divided && i > 0) {
            h += kMenuDividerSlotH;
            ++children;
        }
        h += itemHeightOf(items[i], rowH, headerH);
        ++children;
    }
    return children > 1 ? h + kMenuGapY * (float)(children - 1) : h;
}

// 第 index 项在内容坐标系里的顶部位置（含它前面的分隔线与间隙）
float menuItemTop(const std::vector<DropdownItem>& items, int index, float rowH, float headerH) {
    float top = 0.f;
    int children = 0;
    for (int i = 0; i < index; ++i) {
        if (items[(size_t)i].divided && i > 0) {
            top += kMenuDividerSlotH;
            ++children;
        }
        top += itemHeightOf(items[(size_t)i], rowH, headerH);
        ++children;
    }
    if (index >= 0 && index < (int)items.size() && items[(size_t)index].divided && index > 0) {
        top += kMenuDividerSlotH;
        ++children;
    }
    return top + kMenuGapY * (float)children;
}

// 键盘高亮项变化后把它带回可视区；viewH <= 0 表示面板不滚动
float followActive(float offset, const std::vector<DropdownItem>& items, int active, float viewH,
                   float rowH, float headerH) {
    if (viewH <= 0.f || active < 0 || active >= (int)items.size()) return 0.f;
    const float top = menuItemTop(items, active, rowH, headerH);
    const float curH = itemHeightOf(items[(size_t)active], rowH, headerH);
    if (top < offset) offset = top;
    else if (top + curH > offset + viewH) offset = top + curH - viewH;
    return std::clamp(offset, 0.f, std::max(0.f, menuContentHeight(items, rowH, headerH) - viewH));
}

// 悬停 / 移出延时（毫秒 props 换算成秒，<0 取默认）
double delaySeconds(int value, int fallback) {
    return (value >= 0 ? value : fallback) / 1000.0;
}

}  // namespace

void Dropdown(const DropdownProps& props, Slot trigger, Modifier m) {
    static const std::vector<DropdownItem> kNoItems;
    const std::vector<DropdownItem>& items = props.items ? *props.items : kNoItems;

    State<detail::PopupState> popup = UseState<detail::PopupState>(detail::PopupState{});
    State<DropdownState> st = UseState<DropdownState>(DropdownState{});

    detail::PopupHooks hooks = detail::bindPopupHooks(popup, props.open);   // 受控时按值同步 props.open，回调只通知 external
    hooks.onChange = props.onVisibleChange;

    const DropdownState state = st.get();
    const bool isHover = props.trigger == DropdownTrigger::Hover;
    const bool isManual = props.trigger == DropdownTrigger::Manual;
    const auto onCommand = props.onCommand;
    const bool hideOnClick = props.hideOnClick;
    const auto itemSlot = props.itemSlot;
    const double showSec = delaySeconds(props.showTimeout, kShowAfterMs);
    const double hideSec = delaySeconds(props.hideTimeout, kHideAfterMs);
    // 面板内边距、圆角、行高与内容可视高度：maxHeight > 0 且内容更高时，项列表在面板内部纵向滚动
    const float pad = Tok::number(Tk::kSpaceXs);
    const float panelRadius = Tok::number(Tk::kRadiusLg);
    const float itemRadius = std::max(4.f, panelRadius - pad);
    const float rowH = props.itemHeight > 0.f ? props.itemHeight : (props.dense ? kMenuItemDenseH : kMenuItemH);
    const float headerH = props.dense ? kMenuHeaderDenseH : kMenuHeaderH;
    const float viewH = props.maxHeight > 0.f ? std::max(0.f, props.maxHeight - pad * 2.f) : 0.f;
    const bool open = !props.disabled && detail::popupOpen(hooks);
    PresenceSpec menuSpec;
    menuSpec.enterMs = 165;
    menuSpec.exitMs = 105;
    menuSpec.useSpringEnter = true;
    menuSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(open && !items.empty(), menuSpec);
    const bool showMenu = ps.mounted;

    // 关闭菜单：高亮、级联子菜单链与内部偏移一并归零
    const auto closeAll = [hooks, st] {
        DropdownState s = st.peek();
        s.active = -1;
        s.offset = 0.f;
        detail::clearCascadeSubPath(s);
        st.set(std::move(s));
        detail::requestPopupHide(hooks, 0.0);
    };

    // 值快照进闭包：防止 Pagination 等调用方传入栈局部 vector 返回后悬垂
    auto itemsSnap = std::make_shared<std::vector<DropdownItem>>(items);

    // 键盘：↓↑ 在当前层级可用项间移动、→ / ← 级联展开与收起子菜单、Enter 触发、Esc 交给浮层
    EventFn panelKeys = [hooks, st, itemsSnap, onCommand, hideOnClick, viewH, rowH, headerH, closeAll](Event& e) -> bool {
        if (e.type != EventType::KeyDown) return false;
        const std::vector<DropdownItem>& items = *itemsSnap;
        if (!detail::popupOpenPeek(hooks)) {
            if (e.vk == Key::kDown || e.vk == Key::kEnter || e.vk == Key::kSpace) {
                DropdownState s = st.peek();
                s.active = detail::firstInteractiveMenuItem(items, isItemInteractive);
                detail::clearCascadeSubPath(s);
                s.offset = 0.f;
                st.set(std::move(s));
                detail::requestPopupShow(hooks, 0.0);
                e.stop();
                return true;
            }
            return false;
        }
        return detail::handleCascadeMenuKey(
            st, items, e, isItemInteractive,
            [viewH, rowH, headerH](float off, const std::vector<DropdownItem>& list, int idx) {
                return followActive(off, list, idx, viewH, rowH, headerH);
            },
            [onCommand, hideOnClick, closeAll](const std::wstring& key) {
                if (hideOnClick) closeAll();
                if (onCommand) onCommand(key);
            });
    };

    auto triggerSlot = [&] {
        if (trigger) trigger();
    };

    NodeRef anchor;
    if (props.splitButton) {
        // splitButton：主区点击走 onClick，右侧独立箭头才开合菜单
        if (!(m.set & kModAlign)) m.alignItems(Align::Stretch);
        EmitSpec wrap;
        wrap.kind = ComponentKind::Dropdown;
        wrap.layout = LayoutKind::Row;
        if (isHover) {
            wrap.onEvent =
                disabledGuard(props.disabled, detail::makePopupHandler(hooks, showSec, hideSec, true, false));
        }
        const auto onClick = props.onClick;
        Emit(wrap, std::move(m), [&] {
            EmitSpec main;
            main.kind = ComponentKind::Dropdown;
            main.layout = LayoutKind::Stack;
            main.capture = true;   // 触发器自己的点击会被吞掉，主区动作统一在这里回调
            main.onEvent = disabledGuard(props.disabled, [onClick](Event& e) -> bool {
                if (e.type == EventType::PointerDown) {
                    e.stop();
                    return true;
                }
                if (e.type == EventType::PointerUp && e.button == 0 && e.insideBounds()) {
                    if (onClick) onClick();
                    e.stop();
                    return true;
                }
                return false;
            });
            anchor = Emit(main, Modifier{}.growWeight(1.f), triggerSlot);

            // 分隔线随行高拉伸，与触发器的边框同色
            Box(Modifier{}.fixedWidth(Tok::number(Tk::kBorderWidth)).background(Tok::color(Tk::kColorBorderBase)));

            auto av = std::make_shared<SplitArrowVisual>();
            av->fg = Tok::color(Tk::kColorTextSecondary);
            av->hoverBg = Tok::color(Tk::kColorBgHover);
            EmitSpec arrow;
            arrow.kind = ComponentKind::Dropdown;
            arrow.visual = av;
            arrow.measure = measureSplitArrow;
            arrow.draw = drawSplitArrow;
            arrow.interactionPaint = props.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
            arrow.focusable = !props.disabled;
            arrow.onEvent = disabledGuard(props.disabled, [hooks, panelKeys](Event& e) -> bool {
                if (e.type == EventType::PointerDown) {
                    detail::switchPopup(hooks, !detail::popupOpen(hooks), 0.0);
                    e.stop();
                    return true;
                }
                if (e.type == EventType::PointerUp) {
                    e.stop();
                    return true;
                }
                return panelKeys(e);
            });
            Emit(arrow, Modifier{}.cursorShape(CursorShape::Hand));
        });
    } else {
        // 包裹触发器（所有事件闭包一律按值捕获，避免悬垂）
        EmitSpec wrap;
        wrap.kind = ComponentKind::Dropdown;
        wrap.layout = LayoutKind::Stack;
        wrap.focusable = !props.disabled && !isManual;
        wrap.capture = !isHover && !isManual;   // 点击触发走捕获阶段；Manual 完全让渡指针事件给子触发器
        if (isManual) {
            wrap.onEvent = disabledGuard(props.disabled, panelKeys);
        } else if (isHover) {
            wrap.onEvent =
                disabledGuard(props.disabled, detail::makePopupHandler(hooks, showSec, hideSec, true, false));
        } else {
            wrap.onEvent = disabledGuard(props.disabled, [hooks, panelKeys](Event& e) -> bool {
                // 仅捕获主键点击，右键保留给外层 ContextMenu 等菜单容器
                if ((e.type == EventType::PointerDown || e.type == EventType::PointerUp) && e.button == 0) {
                    // 捕获阶段先到这里：按下即切换，抬起一并吞掉，避免触发器再冒泡一次造成开合两下
                    if (e.type == EventType::PointerDown) {
                        detail::switchPopup(hooks, !detail::popupOpen(hooks), 0.0);
                    }
                    e.stop();
                    return true;
                }
                return panelKeys(e);
            });
        }
        anchor = Emit(wrap, std::move(m), triggerSlot);
    }

    if (!showMenu || items.empty()) {
        // Hover 超时或外部关闭完结后静默归零菜单残留状态，避免下次打开保留旧子菜单链
        if (!open && (state.active != -1 || !state.subPath.empty() || state.offset != 0.f)) {
            DropdownState& mut = st.mutate();
            mut.active = -1;
            mut.offset = 0.f;
            detail::clearCascadeSubPath(mut);
        }
        return;
    }

    // 同一面板内的项取同一宽度：图标/勾选列、快捷键列与子菜单箭头列各自预留
    const FontSpec font = Tok::font(Tk::kFontBase);
    FontSpec shortcutFont = font;
    shortcutFont.size = Tok::number(Tk::kFontSizeXs);
    auto measureList = [&font, &shortcutFont](const std::vector<DropdownItem>& list, bool& anyIcon,
                                              bool& anyChildren) {
        anyIcon = false;
        anyChildren = false;
        float maxTextW = 0.f;
        float maxShortcutW = 0.f;
        for (const DropdownItem& it : list) {
            if (!it.iconName.empty() || it.checkable) anyIcon = true;
            if (!it.children.empty()) anyChildren = true;
            maxTextW = std::max(maxTextW, measureText(it.label, font, kInfinity, false).w);
            if (!it.shortcutHint.empty()) {
                maxShortcutW = std::max(maxShortcutW, measureText(it.shortcutHint, shortcutFont, kInfinity, false).w);
            }
        }
        const float w = kMenuPadX * 2.f + maxTextW + (anyIcon ? kMenuIconSz + kMenuGap : 0.f) +
                        (maxShortcutW > 0.f ? kMenuGap * 2.f + maxShortcutW : 0.f) +
                        (anyChildren ? kChildArrowSz + kMenuGap : 0.f);
        return std::max(128.f, w);
    };

    bool anyIcon = false;
    bool anyChildren = false;
    float itemW = measureList(items, anyIcon, anyChildren);
    if (props.minWidth > 0.f) {
        itemW = std::max(itemW, props.minWidth);
    }
    if (props.matchAnchorWidth) {
        Rect anchorRect{};
        if (nodeRect(anchor, &anchorRect) && anchorRect.w > pad * 2.f) {
            itemW = std::max(itemW, anchorRect.w - pad * 2.f);
        }
    }
    const bool scrollable = viewH > 0.f && menuContentHeight(items, rowH, headerH) > viewH;

    // 一行的视觉：自定义插槽时只保留悬停底，其余走图标/勾选 + 文本 + 快捷键 + 子菜单箭头
    auto makeItemVisual = [&](const DropdownItem& it, bool reserveIcon, bool highlighted, int depth) {
        auto mv = std::make_shared<MenuItemVisual>();
        mv->label = it.label;
        mv->shortcutHint = it.shortcutHint;
        mv->iconName = it.iconName;
        mv->font = font;
        mv->shortcutFont = shortcutFont;
        mv->disabled = it.disabled;
        mv->isHeader = it.isHeader;
        mv->danger = it.danger;
        mv->checkable = it.checkable;
        mv->checked = it.checked;
        mv->highlighted = highlighted;
        mv->reserveIcon = reserveIcon;
        mv->hasChildren = depth < detail::kMenuMaxSubDepth && !it.children.empty();
        mv->custom = static_cast<bool>(itemSlot);
        mv->rowH = itemHeightOf(it, rowH, headerH);
        mv->hoverRadius = itemRadius;
        mv->fgNormal = Tok::color(Tk::kColorTextPrimary);
        mv->fgDanger = Tok::color(Tk::kColorDanger);
        mv->fgDisabled = Tok::color(Tk::kColorTextDisabled);
        mv->fgArrow = Tok::color(Tk::kColorTextPlaceholder);
        mv->fgShortcut = Tok::color(Tk::kColorTextPlaceholder);
        mv->hoverBg = Tok::color(Tk::kColorBgHover);
        mv->dangerHoverBg = Tok::color(Tk::kColorDangerSubtle);
        return mv;
    };

    // 一行菜单项：每层有子菜单的行都支持悬停/点击展开下一级子菜单
    auto emitRow = [&](const DropdownItem& it, size_t indexInList, float width, bool reserveIcon, bool highlighted,
                       int depth, std::vector<NodeRef>* nodes) {
        if (it.divided && indexInList > 0) {
            // 左右内缩 8px、上下各留 3px 呼吸空间，线宽跟随主题 border.width（DSH 下为 0.5px 发丝线）
            PaintBox(PaintBoxProps{ {}, [](Canvas& c, const Rect& r) {
                         const float bh = std::max(0.5f, Tok::number(Tk::kBorderWidth));
                         const float y = std::floor(r.y + r.h * 0.5f);
                         c.fillRect(Rect{ r.x + kMenuDividerInsetX, y,
                                          std::max(0.f, r.w - kMenuDividerInsetX * 2.f), bh },
                                    Tok::color(Tk::kColorBorderLight));
                     } },
                     Modifier{}.fixedWidth(width).fixedHeight(kMenuDividerSlotH));
        }
        const float h = itemHeightOf(it, rowH, headerH);
        Modifier rm = Modifier{}.fixedWidth(width).fixedHeight(h);
        if (!it.isHeader) applyCursor(rm, it.disabled);

        EmitSpec row;
        row.kind = ComponentKind::Dropdown;
        row.visual = makeItemVisual(it, reserveIcon, highlighted, depth);
        row.draw = drawMenuItem;
        row.interactionPaint = (it.isHeader || it.disabled) ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        Slot custom;
        if (itemSlot) {
            // 自定义项内容：采用 Row 容器平铺宽度，避免子节点自带 alignItems(Center) 触发 Stack 水平居中偏移
            row.layout = LayoutKind::Row;
            rm.alignItems(Align::Center);
            custom = [itemSlot, &it] { itemSlot(it); };
        } else {
            row.measure = measureMenuItem;
        }

        const std::wstring key = it.key;
        const int index = static_cast<int>(indexInList);
        const bool interactive = isItemInteractive(it);
        const bool hasChildren = interactive && depth < detail::kMenuMaxSubDepth && !it.children.empty();
        Semantics rowSem;
        rowSem.role = Role::MenuItem;
        rowSem.label = it.label;
        rowSem.disabled = !interactive;
        rowSem.expandable = hasChildren;
        rowSem.expanded = hasChildren && detail::cascadeSubOpenAt(state, depth) == index;
        if (interactive) {
            if (hasChildren) {
                rowSem.toggleExpand = [st, depth, index] {
                    const int cur = detail::cascadeSubOpenAt(st.peek(), depth);
                    detail::setCascadeSubAt(st, depth, cur == index ? -1 : index);
                };
                rowSem.invoke = rowSem.toggleExpand;
            } else {
                rowSem.invoke = [key, onCommand, hideOnClick, closeAll] {
                    if (hideOnClick) closeAll();
                    if (onCommand) onCommand(key);
                };
            }
        }
        row.semantics = &rowSem;
        if (interactive) {
            EventFn click = makeClickHandler([key, hasChildren, depth, index, onCommand, hideOnClick, closeAll, st] {
                if (hasChildren) {   // 有子菜单的行：点击只开合对应层子菜单，不触发命令
                    const int cur = detail::cascadeSubOpenAt(st.peek(), depth);
                    detail::setCascadeSubAt(st, depth, cur == index ? -1 : index);
                    return;
                }
                if (hideOnClick) closeAll();
                if (onCommand) onCommand(key);
            });
            row.onEvent = [click, st, depth, index, hasChildren, hideSec](Event& e) -> bool {
                if (e.type == EventType::PointerEnter) {
                    detail::setCascadeHoverAt(st, depth, index, hasChildren);
                    return false;
                }
                if (hasChildren && e.type == EventType::PointerLeave) {
                    detail::scheduleCascadeSubClose(st, hideSec);
                    return false;
                }
                return click(e);
            };
        } else {
            row.hitTestable = !it.isHeader;
        }
        // 菜单项身份：混合列表序号避免空 key（如多分组标题 isHeader）冲突（12 §2）
        NodeRef node;
        const uint64_t itemKey =
            static_cast<uint64_t>(std::hash<std::wstring>{}(it.key)) ^
            (static_cast<uint64_t>(index + 1) * 0x9E3779B97F4A7C15ull);
        Key(itemKey, [&] { node = Emit(row, std::move(rm), std::move(custom)); });
        if (nodes) nodes->push_back(node);
    };

    auto pv = std::make_shared<MenuPanelVisual>();
    pv->radius = panelRadius;

    Semantics menuSem;
    menuSem.role = Role::Menu;
    menuSem.focusable = true;

    EmitSpec panel;
    panel.kind = ComponentKind::Dropdown;
    panel.layout = LayoutKind::Column;
    panel.visual = pv;
    panel.draw = drawMenuPanel;
    panel.focusable = false;   // 由内部 focusHost 作为唯一焦点停靠点；退场期屏蔽指针
    panel.inert = ps.exiting;
    panel.semantics = &menuSem;
    if (isHover) {
        // 指针移入面板续期、移出按 hideTimeout 收起
        EventFn hover = detail::makePopupHandler(hooks, 0.0, hideSec, true, false);
        panel.onEvent = hover;
    }

    OverlaySpec os;
    os.z = (int32_t)Tok::number(Tk::kZDropdown);
    os.placement = props.placement;
    os.anchor = anchor.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = !ps.exiting && !isHover;
    os.hideWhenAnchorOffscreen = true;
    if (!ps.exiting) os.onDismiss = closeAll;

    auto focusHostRef = std::make_shared<NodeRef>();

    // 多级级联子菜单：锚在父级展开项右侧，层级随 depth 递增压在父面板之上
    auto emitSubmenu = [&](auto& self, const DropdownItem& parent, NodeRef anchorNode, int depth) -> void {
        if (depth > detail::kMenuMaxSubDepth || parent.children.empty()) return;
        const std::vector<DropdownItem>& kids = parent.children;
        bool kidIcon = false;
        bool kidChildren = false;
        const float kidW = measureList(kids, kidIcon, kidChildren);
        const bool kidScrollable = viewH > 0.f && menuContentHeight(kids, rowH, headerH) > viewH;

        auto kidPanel = std::make_shared<MenuPanelVisual>();
        kidPanel->radius = panelRadius;

        EmitSpec kidSpec;
        kidSpec.kind = ComponentKind::Dropdown;
        kidSpec.layout = LayoutKind::Column;
        kidSpec.visual = kidPanel;
        kidSpec.draw = drawMenuPanel;
        kidSpec.focusable = false;   // 子菜单不抢占根菜单 focusHost 焦点，防止 Tab 停靠漂移与关闭失焦
        kidSpec.inert = ps.exiting;
        kidSpec.onEvent = [st, hooks, isHover, hideSec, panelKeys, focusHostRef, exiting = ps.exiting](Event& e) -> bool {
            if (e.type == EventType::PointerEnter || e.type == EventType::PointerMove) {
                detail::cancelCascadeSubClose(st);
                if (isHover) detail::cancelPopup(hooks.st);
            } else if (e.type == EventType::PointerLeave) {
                detail::scheduleCascadeSubClose(st, hideSec);
                if (isHover) detail::requestPopupHide(hooks, hideSec);
            } else if (e.type == EventType::PointerDown && !exiting && focusHostRef && focusHostRef->valid()) {
                requestFocus(*focusHostRef, false);
            }
            return panelKeys(e);
        };

        OverlaySpec sos;
        sos.z = (int32_t)Tok::number(Tk::kZDropdown) + depth;
        sos.placement = Placement::RightStart;
        sos.anchor = anchorNode.p;
        sos.margin = Tok::number(Tk::kSpaceXs) / 2.f;   // 紧贴父面板右侧
        sos.dismissOnOutsideClick = !ps.exiting && !isHover;
        if (!ps.exiting) sos.onDismiss = closeAll;

        const size_t slotIdx = static_cast<size_t>(depth - 1);
        const int activeIdx = slotIdx < state.subActive.size() ? state.subActive[slotIdx] : -1;
        const float subOff = slotIdx < state.subOffsets.size() ? state.subOffsets[slotIdx] : 0.f;

        const uint64_t subKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(anchorNode.p)) + 1u;
        Key(subKey, [&] {
            EmitOverlay(sos, kidSpec, Modifier{}.padding(pad).gapSize(kMenuGapY).alignItems(Align::Start), [&] {
                std::vector<NodeRef> subNodes;
                subNodes.reserve(kids.size());
                auto emitKids = [&] {
                    for (size_t k = 0; k < kids.size(); ++k) {
                        emitRow(kids[k], k, kidW, kidIcon, static_cast<int>(k) == activeIdx, depth, &subNodes);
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
                           Modifier{}.fixedWidth(kidW + kMenuBarGutter).fixedHeight(viewH), [&] {
                               Column(Modifier{}.fixedWidth(kidW).gapSize(kMenuGapY).alignItems(Align::Start), emitKids);
                           });
                }
                const int nextIdx = detail::cascadeSubOpenAt(state, depth);
                if (nextIdx >= 0 && static_cast<size_t>(nextIdx) < subNodes.size()) {
                    self(self, kids[static_cast<size_t>(nextIdx)], subNodes[static_cast<size_t>(nextIdx)], depth + 1);
                }
            });
        });
    };

    // 项列表：不滚动时直接排在面板里，滚动时整块装进受控 Scroll；挂方向感知弹性进出场微动效与锚点稳定 key
    Modifier panelMod = Modifier{}.padding(pad).gapSize(kMenuGapY).alignItems(Align::Start);
    applyPresenceMotion(panelMod, ps, props.placement, 6.f, 0.965f);
    const uint64_t overlayKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(anchor.p)) + 1u;
    Key(overlayKey, [&] { EmitOverlay(os, panel, std::move(panelMod), [&] {
        std::vector<NodeRef> nodes;
        nodes.reserve(items.size());
        auto emitRows = [&] {
            for (size_t i = 0; i < items.size(); ++i) {
                emitRow(items[i], i, itemW, anyIcon, static_cast<int>(i) == state.active, 0, &nodes);
            }
        };

        EmitSpec focusSpec;
        focusSpec.kind = ComponentKind::Dropdown;
        focusSpec.layout = LayoutKind::Column;
        focusSpec.focusable = !ps.exiting;
        focusSpec.customFocusRing = true;  // 下拉菜单焦点宿主仅承载键盘导航，由菜单项高亮表达当前项
        focusSpec.onEvent = panelKeys;
        *focusHostRef = Emit(focusSpec, Modifier{}.gapSize(kMenuGapY).alignItems(Align::Start), [&] {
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
                       Modifier{}.fixedWidth(itemW + kMenuBarGutter).fixedHeight(viewH), [&] {
                           Column(Modifier{}.fixedWidth(itemW).gapSize(kMenuGapY).alignItems(Align::Start), emitRows);
                       });
            }
        });

        const int firstSub = detail::cascadeSubOpenAt(state, 0);
        if (firstSub >= 0 && static_cast<size_t>(firstSub) < nodes.size()) {
            emitSubmenu(emitSubmenu, items[static_cast<size_t>(firstSub)], nodes[static_cast<size_t>(firstSub)], 1);
        }
    }); });
}

}  // namespace el::ui
