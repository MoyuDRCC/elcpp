// 菜单实现：竖向递归展开 / 折叠态图标导航 / 横排下拉子菜单 / 方向键导航（08 §5、17 §3）。
#include "el/widgets/menu.h"

#include "el/core/focus_group.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kMenuWidth = 200.f;        // 竖向展开宽度
constexpr float kCollapsedWidth = 64.f;    // 竖向折叠宽度
constexpr int kLabelShowAfter = 120;       // 折叠态悬停多久出名称

// 每层缩进取间距 token
float indentPerLevel() { return Tok::number(Tk::kSpaceLg); }

// ---- 菜单项视觉 ----
struct MenuItemVisual : VisualBase {
    std::wstring label;
    std::wstring initial;    // 折叠态无图标时显示的首字
    std::wstring iconName;
    FontSpec font;
    bool active = false;
    bool disabled = false;
    bool branch = false;      // 有子菜单
    bool open = false;        // 子菜单已展开
    float openT = 0.f;        // 展开箭头旋转进度（0..1）
    bool collapsed = false;   // 折叠态：只显图标
    bool horizontal = false;  // 横排一级项：激活态用底部指示线
    float levelPad = 0.f;
    float padX = 0.f;
    float iconSize = 0.f;
    float gap = 0.f;
    float arrowSize = 0.f;
    float radius = 0.f;
    float height = 0.f;
    Color accent;
    Color fgNormal;
    Color fgActive;
    Color fgDisabled;
    Color hoverBg;
    Color activeBg;
    Color focusRing;
};

Size measureMenuItem(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const MenuItemVisual*>(raw);
    if (v.collapsed) return { v.height, v.height };
    float natural = v.padX * 2.f + v.levelPad + measureText(v.label, v.font, kInfinity, false).w;
    if (!v.iconName.empty()) natural += v.iconSize + v.gap;
    if (v.branch) natural += v.gap + v.arrowSize;
    // 交叉轴拉伸时内核给 min==max 的精确约束：那一刻铺满，其余情况保持自然宽
    // （弹层因此按最宽项收缩，而不是被撑到 maxWidth）
    const bool exact = isFinite(c.maxW) && c.minW > 0.f && c.minW >= c.maxW;
    return { exact ? c.maxW : natural, v.height };
}

void drawMenuItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const MenuItemVisual*>(raw);
    const Rect& b = v.bounds;
    const float h = v.disabled ? 0.f : v.hoverT;
    if (!v.disabled) {
        if (v.active) {
            c.fillRoundRect(b, v.radius, v.activeBg.mix(v.hoverBg, 0.25f * h));
        } else if (h > 0.01f) {
            c.fillRoundRect(b, v.radius,
                            v.hoverBg.withAlpha(h * (static_cast<float>(v.hoverBg.a()) / 255.f)));
        }
    }
    if (!v.disabled && v.focusT > 0.01f) {
        c.strokeRoundRect(b.inset(0.5f), v.radius, v.focusRing.withAlpha(0.35f * v.focusT),
                          Tok::number(Tk::kBorderWidth));
    }
    const Color fg = v.disabled ? v.fgDisabled : (v.active ? v.fgActive : v.fgNormal.mix(v.fgActive, 0.25f * h));

    if (v.collapsed) {
        const Rect icon{ b.x + (b.w - v.iconSize) * 0.5f, b.y + (b.h - v.iconSize) * 0.5f, v.iconSize, v.iconSize };
        if (!v.iconName.empty()) c.drawSvg(SvgRef{ v.iconName.c_str() }, icon, fg);
        else if (!v.initial.empty()) paintText(c, v.initial, v.font, b, fg, Align::Center, false, false);
        return;
    }

    float x = b.x + v.levelPad + v.padX;
    if (!v.iconName.empty()) {
        c.drawSvg(SvgRef{ v.iconName.c_str() },
                  Rect{ x, b.y + (b.h - v.iconSize) * 0.5f, v.iconSize, v.iconSize }, fg);
        x += v.iconSize + v.gap;
    }
    const float tail = v.branch ? (v.gap + v.arrowSize) : 0.f;
    paintText(c, v.label, v.font, Rect{ x, b.y, std::max(0.f, b.right() - v.padX - tail - x), b.h }, fg,
              Align::Start, false, true);
    if (v.branch) {
        const Rect arrow{ b.right() - v.padX - v.arrowSize, b.y + (b.h - v.arrowSize) * 0.5f, v.arrowSize,
                          v.arrowSize };
        const std::wstring& name = Tok::text(v.horizontal ? Tk::kIconChevronDown : Tk::kIconChevronRight);
        const float deg = v.horizontal ? (180.f * v.openT) : (90.f * v.openT);
        if (deg > 0.2f) c.pushTransform(Mat3x2::rotateAbout(deg, arrow.center()));
        c.drawSvg(SvgRef{ name.c_str() }, arrow,
                  v.disabled ? v.fgDisabled : Tok::color(Tk::kColorTextPlaceholder));
        if (deg > 0.2f) c.popTransform();
    }
    if (v.active && !v.disabled && v.horizontal) {
        const float len = std::max(0.f, b.w - v.padX * 2.f);
        c.fillRoundRect(Rect{ b.x + v.padX, b.bottom() - 2.f, len, 2.f }, 1.f, v.accent);
    }
}

// ---- 状态 ----
struct MenuState {
    std::set<std::wstring> opened;   // 已展开的子菜单键
    std::wstring lastActiveKey;      // 上次同步过的受控 activeKey（外部切换时自动展开祖先子菜单）
    bool inited = false;
};

// 查找 activeKey 的全部祖先子菜单键（不包含 group 分组节点与叶子自身）
bool collectActiveAncestors(const std::vector<MenuItem>& items, const std::wstring& activeKey,
                            std::vector<std::wstring>& out) {
    if (activeKey.empty()) return false;
    for (const MenuItem& item : items) {
        if (item.group) {
            if (collectActiveAncestors(item.children, activeKey, out)) return true;
            continue;
        }
        if (item.key == activeKey) return true;
        if (!item.children.empty() && collectActiveAncestors(item.children, activeKey, out)) {
            out.push_back(item.key);
            return true;
        }
    }
    return false;
}

bool hasActiveDescendant(const MenuItem& item, const std::wstring& activeKey) {
    if (activeKey.empty()) return false;
    for (const MenuItem& child : item.children) {
        if (!child.group && child.key == activeKey) return true;
        if (!child.children.empty() && hasActiveDescendant(child, activeKey)) return true;
    }
    return false;
}

// 横排子菜单的受控开合需要一个跨越帧存活的布尔槽：std::map 的节点地址稳定
struct OpenFlags {
    std::map<std::wstring, bool> slots;
    const bool* ref(const std::wstring& key, bool value) {
        bool& slot = slots[key];
        slot = value;
        return &slot;
    }
};

struct MenuCtx {
    MenuMode mode = MenuMode::Vertical;
    bool collapse = false;
    bool uniqueOpened = false;
    float collapsedWidth = kCollapsedWidth;
    float itemWidth = 0.f;   // 竖向一级项的固定宽（菜单宽减内边距），Tooltip 包裹后仍能铺满
    std::wstring activeKey;
    std::function<void(std::wstring)> onSelect;
    std::function<void(std::wstring, bool)> onOpenChange;
    State<MenuState> st;
    std::shared_ptr<OpenFlags> flags;
};

// 一层里参与方向键导航的项（禁用项不入列，方向键自然跳过）
struct LevelItem {
    NodeRef node;
    std::wstring key;
    bool branch = false;
};

struct Level {
    std::vector<LevelItem> items;
    NodeRef self;
    std::wstring parentKey;    // 本层所属子菜单（根层为空）
    NodeRef parentNode;        // 子菜单标题节点（根层为空）
};

bool isOpened(const MenuState& s, const std::wstring& key) { return s.opened.count(key) != 0; }

void setOpen(const MenuCtx& ctx, const std::wstring& key, bool open) {
    MenuState s = ctx.st.peek();
    if (open) {
        if (ctx.uniqueOpened) s.opened.clear();
        s.opened.insert(key);
    } else {
        s.opened.erase(key);
    }
    ctx.st.set(std::move(s));
    if (ctx.onOpenChange) ctx.onOpenChange(key, open);
}

// ---- 事件 ----
EventFn levelKeyHandler(const MenuCtx& ctx, std::shared_ptr<Level> lvl, FocusAxis axis) {
    return [ctx, lvl, axis](Event& e) -> bool {
        if (e.type == EventType::FocusIn) {
            // Tab 落到本层容器时把焦点交给首项，方向键随即可用
            if (lvl->self.p == focusedNode().p && !lvl->items.empty()) requestFocus(lvl->items.front().node);
            return false;
        }
        if (e.type != EventType::KeyDown) return false;

        int cur = -1;
        const NodeRef focused = focusedNode();
        for (size_t i = 0; i < lvl->items.size(); ++i) {
            if (lvl->items[i].node.p == focused.p) {
                cur = static_cast<int>(i);
                break;
            }
        }
        const LevelItem* item = cur >= 0 ? &lvl->items[static_cast<size_t>(cur)] : nullptr;
        if (e.vk == Key::kEnter || e.vk == Key::kSpace) {
            if (!item) return false;
            if (item->branch) setOpen(ctx, item->key, !isOpened(ctx.st.peek(), item->key));
            else if (ctx.onSelect) ctx.onSelect(item->key);
            e.stop();
            return true;
        }
        // 竖向层：右展开子菜单，左收起父级并回到父项
        if (axis == FocusAxis::Vertical && item) {
            if (e.vk == Key::kRight && item->branch) {
                setOpen(ctx, item->key, true);
                e.stop();
                return true;
            }
            if (e.vk == Key::kLeft && !lvl->parentKey.empty()) {
                setOpen(ctx, lvl->parentKey, false);
                requestFocus(lvl->parentNode);
                e.stop();
                return true;
            }
        }
        if (axis == FocusAxis::Horizontal && item && e.vk == Key::kDown && item->branch) {
            setOpen(ctx, item->key, true);
            e.stop();
            return true;
        }
        int active = cur;
        return focusGroupHandleKey(e, active, static_cast<int>(lvl->items.size()), axis,
                                   [lvl](int i) { return lvl->items[static_cast<size_t>(i)].node; });
    };
}

// ---- 发射 ----
// 一级项的形态：折叠（只显图标）、横排（行内自然宽）、竖向（铺满菜单宽）
struct ItemStyle {
    bool collapsed = false;
    bool barItem = false;
    float width = 0.f;
};

NodeRef emitItemNode(const MenuCtx& ctx, const MenuItem& item, int depth, bool open, bool branch,
                     const ItemStyle& style) {
    const bool childActive = branch && hasActiveDescendant(item, ctx.activeKey);
    auto v = std::make_shared<MenuItemVisual>();
    v->label = item.label;
    v->initial = item.label.empty() ? std::wstring() : item.label.substr(0, 1);
    v->iconName = item.iconName;
    v->font = Tok::font(Tk::kFontBase);
    v->font.weight = static_cast<int>(
        Tok::number((item.key == ctx.activeKey || childActive) ? Tk::kFontWeightMedium : Tk::kFontWeightNormal));
    v->font.lineHeight = 0.f;
    v->active = item.key == ctx.activeKey;
    v->disabled = item.disabled;
    v->branch = branch;
    v->open = open;
    v->openT = UseAnimatedFloat(open ? 1.f : 0.f, static_cast<int>(Tok::number(Tk::kMotionFast)), Easing::EaseOut);
    v->collapsed = style.collapsed;
    v->horizontal = style.barItem;
    v->levelPad = style.collapsed ? 0.f : static_cast<float>(depth) * indentPerLevel();
    v->padX = Tok::number(Tk::kControlPaddingXMd);
    v->iconSize = Tok::number(Tk::kIconMd);
    v->gap = Tok::number(Tk::kSpaceSm);
    v->arrowSize = Tok::number(Tk::kIconSm);
    v->radius = Tok::number(Tk::kRadiusSm);
    v->height = Tok::number(style.collapsed ? Tk::kControlHeightLg : Tk::kControlHeightMd);
    v->accent = Tok::color(Tk::kColorPrimary);
    v->fgNormal = Tok::color(childActive ? Tk::kColorPrimary
                                         : (item.key == ctx.activeKey ? Tk::kColorTextPrimary : Tk::kColorTextRegular));
    v->fgActive = Tok::color(Tk::kColorPrimary);
    v->fgDisabled = Tok::color(Tk::kColorTextDisabled);
    v->hoverBg = Tok::color(Tk::kColorBgHover);
    v->activeBg = Tok::color(Tk::kColorPrimarySubtle);
    v->focusRing = Tok::color(Tk::kColorPrimary).withAlpha(0.35f);

    Modifier im;
    im.fixedHeight(v->height);
    if (style.width > 0.f) im.fixedWidth(style.width);
    im.cursorShape(item.disabled ? CursorShape::NotAllowed : CursorShape::Hand);

    EmitSpec spec;
    spec.kind = ComponentKind::Menu;
    spec.visual = v;
    spec.measure = measureMenuItem;
    spec.draw = drawMenuItem;
    spec.interactionPaint = item.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = !item.disabled;

    Semantics sem;
    sem.role = Role::MenuItem;
    sem.label = item.label;
    sem.selected = v->active;
    sem.disabled = item.disabled;
    sem.expanded = open;
    sem.focusable = !item.disabled;
    spec.semantics = &sem;

    if (!item.disabled) {
        const std::wstring key = item.key;
        const bool hasChildren = branch;
        spec.onEvent = [ctx, key, hasChildren](Event& e) -> bool {
            if (e.type != EventType::PointerUp || e.button != 0) return false;
            if (!e.insideBounds()) return false;
            if (hasChildren) setOpen(ctx, key, !isOpened(ctx.st.peek(), key));
            else if (ctx.onSelect) ctx.onSelect(key);
            e.stop();
            return true;
        };
    }
    return Emit(spec, std::move(im));
}

void emitGroupHeader(const MenuCtx& ctx, const MenuItem& item, int depth, bool inPopup) {
    const float padX = Tok::number(Tk::kControlPaddingXMd);
    if (ctx.collapse && depth == 0 && !inPopup) {
        // 折叠态没有文字位置：留一条细缝表示分组
        Box(Modifier{}.fixedHeight(Tok::number(Tk::kSpaceXs) + 2.f));
        return;
    }
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    font.lineHeight = 0.f;
    Modifier m;
    m.padding(Edges{ padX + static_cast<float>(depth) * indentPerLevel(), Tok::number(Tk::kSpaceXs), padX,
                     Tok::number(Tk::kSpaceXs) });
    Text(TextProps{ item.label, Tk::kFontBase, Tk::kColorTextSecondary, 1, true, false, Align::Start, &font }, m);
}

NodeRef emitLevel(const MenuCtx& ctx, const std::vector<MenuItem>& items, int depth, bool bar, bool inPopup,
                  const std::wstring& parentKey, NodeRef parentNode, Modifier m);
void emitItem(const MenuCtx& ctx, const std::shared_ptr<Level>& lvl, const MenuItem& item, int depth, bool inPopup,
              bool inGroup = false);

NodeRef emitLevel(const MenuCtx& ctx, const std::vector<MenuItem>& items, int depth, bool bar, bool inPopup,
                  const std::wstring& parentKey, NodeRef parentNode, Modifier m) {
    auto lvl = std::make_shared<Level>();
    lvl->parentKey = parentKey;
    lvl->parentNode = parentNode;
    if (bar && (m.set & kModAlign) == 0) m.alignItems(Align::Center);

    Semantics sem;
    sem.role = bar ? Role::MenuBar : Role::Menu;
    EmitSpec spec;
    spec.kind = ComponentKind::Menu;
    spec.layout = bar ? LayoutKind::Row : LayoutKind::Column;
    spec.focusable = true;
    spec.onEvent = levelKeyHandler(ctx, lvl, bar ? FocusAxis::Horizontal : FocusAxis::Vertical);
    spec.semantics = &sem;
    lvl->self = Emit(spec, std::move(m), [&] {
        for (const MenuItem& item : items) emitItem(ctx, lvl, item, depth, inPopup);
    });
    return lvl->self;
}

void emitItem(const MenuCtx& ctx, const std::shared_ptr<Level>& lvl, const MenuItem& item, int depth, bool inPopup,
              bool inGroup) {
    if (item.group) {
        emitGroupHeader(ctx, item, depth, inPopup);
        for (const MenuItem& child : item.children) emitItem(ctx, lvl, child, depth + 1, inPopup, true);
        return;
    }
    const bool branch = !item.children.empty();
    // 分组标题只是一行小标题，组内第一层在折叠态也要按一级项处理（只显图标 + 浮层子菜单）
    const bool barItem = !inPopup && ctx.mode == MenuMode::Horizontal && depth == 0;
    const bool collapsed = !inPopup && ctx.collapse && (depth == 0 || inGroup);
    const bool rootItem = !inPopup && (depth == 0 || inGroup);
    const bool open = branch && isOpened(ctx.st.peek(), item.key);
    // 子菜单呈现：横排一级与折叠态一级走浮层，其余层在行内缩进展开
    const bool popup = branch && (barItem || collapsed);
    ItemStyle style;
    style.collapsed = collapsed;
    style.barItem = barItem;
    if (rootItem && !barItem) style.width = ctx.itemWidth;

    if (!popup) {
        NodeRef node;
        if (rootItem) {
            // 折叠态用悬停提示补名称；展开态禁用提示，钩子顺序因此不随 collapse 变化
            TooltipProps tp;
            tp.text = item.label;
            tp.placement = Placement::RightStart;
            tp.disabled = !collapsed;
            tp.showAfter = kLabelShowAfter;
            Tooltip(tp, [&] {
                node = emitItemNode(ctx, item, depth, open, branch, style);
                lvl->items.push_back(LevelItem{ node, item.key, branch });
            });
        } else {
            node = emitItemNode(ctx, item, depth, open, branch, style);
            lvl->items.push_back(LevelItem{ node, item.key, branch });
        }
        if (branch && open) {
            emitLevel(ctx, item.children, depth + 1, false, inPopup, item.key, node, Modifier{}.gapSize(2.f));
        }
        return;
    }

    NodeRef node;
    PopoverProps pp;
    pp.placement = barItem ? Placement::BelowStart : Placement::RightStart;
    pp.trigger = PopoverTrigger::Hover;
    pp.showArrow = false;
    if (collapsed) pp.title = item.label;   // 折叠态浮层以子菜单名作标题
    pp.open = ctx.flags->ref(item.key, open);
    pp.onOpenChange = [ctx, key = item.key](bool next) { setOpen(ctx, key, next); };
    pp.offset = barItem ? Point{ 0.f, Tok::number(Tk::kSpaceXs) } : Point{ Tok::number(Tk::kSpaceXs), 0.f };
    Popover(pp, [&] { node = emitItemNode(ctx, item, depth, open, branch, style); },
            [&] { emitLevel(ctx, item.children, 0, false, true, item.key, node, Modifier{}); });
    lvl->items.push_back(LevelItem{ node, item.key, branch });
}

}  // namespace

void Menu(const MenuProps& props, Modifier m) {
    static const std::vector<MenuItem> kNoItems;
    const std::vector<MenuItem>& items = props.items ? *props.items : kNoItems;

    auto st = UseState<MenuState>(MenuState{});
    auto& flags = UseMemo<std::shared_ptr<OpenFlags>>(1u, [] { return std::make_shared<OpenFlags>(); });

    if (!st.peek().inited) {
        MenuState s = st.peek();
        s.inited = true;
        s.lastActiveKey = props.activeKey;
        if (props.defaultOpeneds) s.opened.insert(props.defaultOpeneds->begin(), props.defaultOpeneds->end());
        std::vector<std::wstring> ancestors;
        if (collectActiveAncestors(items, props.activeKey, ancestors) && !ancestors.empty()) {
            if (props.uniqueOpened) s.opened.clear();
            s.opened.insert(ancestors.begin(), ancestors.end());
        }
        st.mutate() = std::move(s);
    } else if (props.activeKey != st.peek().lastActiveKey) {
        MenuState& s = st.mutate();
        s.lastActiveKey = props.activeKey;
        std::vector<std::wstring> ancestors;
        if (collectActiveAncestors(items, props.activeKey, ancestors) && !ancestors.empty()) {
            if (props.uniqueOpened) s.opened.clear();
            s.opened.insert(ancestors.begin(), ancestors.end());
        }
    }

    MenuCtx ctx;
    ctx.mode = props.mode;
    ctx.collapse = props.collapse;
    ctx.uniqueOpened = props.uniqueOpened;
    ctx.collapsedWidth = props.collapsedWidth > 0.f ? props.collapsedWidth : kCollapsedWidth;
    ctx.activeKey = props.activeKey;
    ctx.onSelect = props.onSelect;
    ctx.onOpenChange = props.onOpenChange;
    ctx.st = st;
    ctx.flags = flags;

    if (props.mode == MenuMode::Horizontal) {
        // 横排：一级项铺开，超出宽度时沿主轴滚动（不画滚动条，滚轮可移）
        EmitSpec root;
        root.kind = ComponentKind::Menu;
        root.layout = LayoutKind::Scroll;
        root.scroll.axis = Orientation::Horizontal;
        root.scroll.showBar = false;
        Emit(root, std::move(m),
             [&] { emitLevel(ctx, items, 0, true, false, std::wstring(), NodeRef{}, Modifier{}); });
        return;
    }

    Modifier rm = std::move(m);
    const float width = props.collapse ? ctx.collapsedWidth : (props.width > 0.f ? props.width : kMenuWidth);
    ctx.itemWidth = std::max(0.f, width - Tok::number(Tk::kSpaceXs) * 2.f);
    if ((rm.set & kModWidth) == 0) rm.fixedWidth(width);
    if ((rm.set & kModPadding) == 0) rm.padding(Tok::number(Tk::kSpaceXs));
    if ((rm.set & kModGap) == 0) rm.gapSize(2.f);
    if (props.collapse) rm.alignItems(Align::Center);
    emitLevel(ctx, items, 0, false, false, std::wstring(), NodeRef{}, std::move(rm));
}

}  // namespace el::ui
