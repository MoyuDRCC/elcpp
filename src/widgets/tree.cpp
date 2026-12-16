// 树形控件：任意层级的展开 / 勾选 / 过滤 / 懒加载 / 拖拽 / 节点右键与键盘导航（对齐 el-tree，17 §14）。
// 可见行、勾选三态与结构变更在 tree_model；这里只负责组装、绘制与事件分派。
#include "el/widgets/tree.h"

#include "el/core/drag.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "tree_model.h"
#include "tree_ops.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {

using detail::ChildCache;
using detail::FilterCmd;
using detail::TreeCheckAnalysis;
using detail::TreeCtx;
using detail::TreeDragState;
using detail::TreeFilterFn;
using detail::TreeFlattenCache;
using detail::TreeModel;
using detail::TreeRow;
using detail::TreeStates;
using detail::TreeStore;

namespace {

constexpr float kArrowSize = detail::kTreeArrowSize;
constexpr float kItemGap = detail::kTreeItemGap;
constexpr float kRowPadX = detail::kTreeRowPadX;
constexpr float kNodeIconSize = 16.f;
constexpr float kDragGhostAlpha = 0.45f;  // 被拖节点行的透明度
constexpr float kFocusRingAlpha = 0.35f;

// ---- 视觉 ----

// 行背景：当前节点浅主色底、悬停浅底、拖拽落点指示与活动行焦点环
struct TreeRowVisual : VisualBase {
    Color hoverBg;
    Color currentBg;
    Color accent;
    Color focusRing;
    float radius = 0.f;
    float focusRingWidth = 1.f;
    bool current = false;
    bool dropBefore = false;
    bool dropAfter = false;
    bool dropInner = false;
    bool dragging = false;
    bool focused = false;
};

void drawTreeRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TreeRowVisual*>(raw);
    const float hoverT = std::clamp(v.hoverT, 0.f, 1.f);
    if (v.dragging) c.pushOpacity(kDragGhostAlpha, v.bounds.inset(-4.f));
    if (v.current) c.fillRoundRect(v.bounds, v.radius, v.currentBg);
    else if (hoverT > 0.01f && !v.dropInner) c.fillRoundRect(v.bounds, v.radius, v.hoverBg.withAlpha(hoverT));
    if (v.dropInner) {
        c.fillRoundRect(v.bounds, v.radius, v.accent.withAlpha(0.12f));
        c.strokeRoundRect(v.bounds.inset(0.5f), v.radius, v.accent, 1.5f);
    }
    if (v.dropBefore) c.fillRect(Rect{ v.bounds.x, v.bounds.y - 1.f, v.bounds.w, 2.f }, v.accent);
    if (v.dropAfter) c.fillRect(Rect{ v.bounds.x, v.bounds.bottom() - 1.f, v.bounds.w, 2.f }, v.accent);
    if (v.focused && isFocusVisible()) {
        c.strokeRoundRect(v.bounds.inset(1.f), std::max(0.f, v.radius - 1.f), v.focusRing, v.focusRingWidth);
    }
    if (v.dragging) c.popOpacity();
}

// 勾选框：15×15，圆角 checkbox.radius；全选实心 check、半选实心 minus、未选描边
struct TreeCheckVisual : VisualBase {
    float radius = 0.f;
    float borderWidth = 1.f;
    int mark = 0;
    bool disabled = false;
};

Size measureTreeCheck(const void*, const Constraints&) {
    const float size = Tok::number(Tk::kCheckboxSize);
    return { size, size };
}

void drawTreeCheck(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TreeCheckVisual*>(raw);
    if (v.mark != 0) {
        const Color accent = Tok::color(v.disabled ? Tk::kColorTextDisabled : Tk::kColorPrimary);
        c.fillRoundRect(v.bounds, v.radius, accent);
        const std::wstring& icon = Tok::text(v.mark == 2 ? Tk::kIconCheck : Tk::kIconMinus);
        c.drawSvg(SvgRef{ icon.c_str() }, v.bounds.inset(2.2f), Tok::color(Tk::kColorTextOnPrimary));
        return;
    }
    const Color bg = Tok::color(v.disabled ? Tk::kColorBgPage : Tk::kColorBgCard);
    const Color border = Tok::color(v.disabled ? Tk::kColorBorderLight : Tk::kColorBorderBase);
    c.fillRoundRect(v.bounds, v.radius, bg);
    c.strokeRoundRect(v.bounds, v.radius, border, v.borderWidth);
}

// 空态：居中圆徽图标 + 提示文案
struct TreeEmptyVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    Color textColor;
    Color iconBg;
    Color iconFg;
};

Size measureTreeEmpty(const void*, const Constraints& c) {
    return { isFinite(c.maxW) ? c.maxW : 0.f, 140.f };
}

void drawTreeEmpty(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TreeEmptyVisual*>(raw);
    const float iconBox = 38.f;
    const float gap = 8.f;
    const float textH = 20.f;
    const float top = v.bounds.y + std::max(0.f, (v.bounds.h - (iconBox + gap + textH)) * 0.5f);
    const Rect circle{ v.bounds.x + (v.bounds.w - iconBox) * 0.5f, top, iconBox, iconBox };
    c.fillEllipse(circle, v.iconBg);
    c.drawSvg(SvgRef{ L"inbox" }, circle.inset(9.f), v.iconFg);
    paintText(c, v.text, v.font, Rect{ v.bounds.x, top + iconBox + gap, v.bounds.w, textH }, v.textColor, Align::Center,
              false, false);
}

// 行尾状态徽标：独立颜色绘制 Git 标记 / 诊断数等轻量标签
struct TreeSuffixVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    Color color;
};

Size measureTreeSuffix(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TreeSuffixVisual*>(raw);
    const Size s = measureText(v.text, v.font, 10000.f, false);
    return { std::ceil(s.w) + 4.f, std::ceil(s.h) };
}

void drawTreeSuffix(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TreeSuffixVisual*>(raw);
    paintText(c, v.text, v.font, v.bounds, v.color, Align::End, false, false);
}

// 节点标签（支持自定义前景色与过滤子串高亮胶囊）：单次排版 + selectionRects 精确高亮，兼容省略号
struct TreeLabelVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    Color color;
    Color highlightBg;
    int matchStart = -1;
    int matchLen = 0;
};

Size measureTreeLabel(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TreeLabelVisual*>(raw);
    const Size s = measureText(v.text, v.font, kInfinity, false);
    return { std::ceil(s.w), std::ceil(s.h) };
}

void drawTreeLabel(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TreeLabelVisual*>(raw);
    const float maxW = std::max(1.f, v.content.w);
    const TextLayout* lay = shaper().layout(v.text, v.font, maxW + 0.5f, false, true);
    if (!lay) return;
    const float x = std::floor(v.content.x);
    const float y = std::floor(v.content.y + (v.content.h - lay->height()) * 0.5f);
    c.pushClip(v.content);
    if (v.matchStart >= 0 && v.matchLen > 0) {
        const int from = std::clamp(v.matchStart, 0, static_cast<int>(v.text.size()));
        const int to = std::clamp(v.matchStart + v.matchLen, from, static_cast<int>(v.text.size()));
        if (to > from) {
            // 若文本过宽被省略号截断，限幅高亮底色右边界，避免覆盖省略号或溢出内容区
            const TextMetrics fullM = shaper().measure(v.text, v.font, kInfinity, false);
            const float ellReserve = (fullM.width > maxW + 0.5f)
                                         ? shaper().measure(L"…", v.font, kInfinity, false).width
                                         : 0.f;
            const float maxHighlightRight = std::max(x, v.content.right() - ellReserve);
            for (const Rect& r : shaper().selectionRects(*lay, from, to)) {
                const float rx0 = std::max(v.content.x, x + r.x - 1.f);
                const float rx1 = std::min(maxHighlightRight, x + r.right() + 1.f);
                if (rx1 > rx0 + 0.5f) {
                    c.fillRoundRect(Rect{ rx0, y + r.y + 1.f, rx1 - rx0, std::max(1.f, r.h - 2.f) },
                                    3.f, v.highlightBg);
                }
            }
        }
    }
    c.drawText(*lay, Point{ x, y }, v.color);
    c.popClip();
}

int findMatchInsensitive(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty() || haystack.size() < needle.size()) return -1;
    const size_t limit = haystack.size() - needle.size();
    for (size_t i = 0; i <= limit; ++i) {
        bool ok = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (std::towlower(haystack[i + j]) != std::towlower(needle[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return static_cast<int>(i);
    }
    return -1;
}

// 组装期共用的样式与高亮信息：整棵树只取一次 token
struct RowPaint {
    Color hoverBg;
    Color currentBg;
    Color accent;
    Color focusRing;
    Color filterHighlightBg;
    Color suffixDefaultColor;
    FontSpec labelFont;
    FontSpec suffixFont;
    float rowHeight = 0.f;
    float checkboxRadius = 0.f;
    float borderWidth = 1.f;
    float radius = 0.f;
    float focusRingWidth = 1.f;
    const std::map<std::wstring, int>* marks = nullptr;
    const std::set<std::wstring>* selectedKeys = nullptr;
    std::wstring currentKey;
    std::wstring activeKey;
    std::wstring renamingKey;
    std::wstring renameDraft;
    std::wstring filterText;
    bool highlightFilterMatch = true;
    bool focused = false;
    TreeDragState drag;
};

struct TreeViewportVisual : VisualBase {
    State<float> viewportHeight;
};

void layoutTreeViewport(const VisualBase& raw, Size size) {
    const auto& v = static_cast<const TreeViewportVisual&>(raw);
    if (v.viewportHeight.valid() && std::fabs(v.viewportHeight.peek() - size.h) > 0.5f) {
        v.viewportHeight.set(size.h);
    }
}

// 勾选框节点：纯视觉，命中交给行，整行悬停才一致
void emitCheck(const RowPaint& p, float size, int mark, bool disabled) {
    auto vis = std::make_shared<TreeCheckVisual>();
    vis->radius = p.checkboxRadius;
    vis->borderWidth = p.borderWidth;
    vis->mark = mark;
    vis->disabled = disabled;

    EmitSpec spec;
    spec.kind = ComponentKind::Tree;
    spec.visual = vis;
    spec.measure = measureTreeCheck;
    spec.draw = drawTreeCheck;
    spec.hitTestable = false;
    Emit(spec, Modifier{}.fixedWidth(size).fixedHeight(size));
}

// 行尾状态：加载中显示加载图标，失败显示可点的重试图标（不改变当前节点与勾选）
// 节点与上下文都按引用/指针捕获：行每次重组都会重建，指针在事件到达前始终有效
void emitStatus(const std::shared_ptr<const TreeCtx>& shared, TreeStates st, const TreeNode& node,
                const std::wstring& key) {
    if (node.loading) {
        Icon(IconProps{ .icon = Tk::kIconLoading, .size = kNodeIconSize, .color = Tk::kColorTextPlaceholder },
             Modifier{}.fixedWidth(kArrowSize).fixedHeight(kArrowSize).padding(2.f));
        return;
    }
    if (!node.error) return;
    const TreeNode* target = &node;
    auto onEvent = [shared, st, target, key](Event& e) -> bool {
        if (e.button != 0) return false;
        if (e.type == EventType::PointerDown) detail::treeRetryLazy(*shared, st, *target, key);
        else if (e.type != EventType::PointerUp) return false;
        e.stop();
        return true;  // 抬起也拦住：点重试不改当前节点
    };
    Box(Modifier{}.fixedWidth(kArrowSize).fixedHeight(kArrowSize).padding(2.f).cursorShape(CursorShape::Hand),
        std::move(onEvent), [&] {
            Icon(IconProps{ .icon = Tk::kIconError, .size = kNodeIconSize, .color = Tk::kColorDanger },
                 Modifier{}.fixedWidth(kNodeIconSize).fixedHeight(kNodeIconSize));
        });
}

// 一行：行背景视觉 + 箭头 / 勾选框 / 节点图标 / 标签（或 nodeSlot 自定义内容）/ 行尾状态
NodeRef emitRow(const std::shared_ptr<const TreeCtx>& shared, const TreeStates& st,
                const std::shared_ptr<TreeModel>& model, const RowPaint& p, size_t index) {
    const TreeCtx& ctx = *shared;
    const TreeRow& row = model->rows[index];
    const TreeNode& node = *row.node;
    const bool isCurrent = (!p.currentKey.empty() && row.key == p.currentKey) ||
                           (p.selectedKeys && p.selectedKeys->count(row.key) != 0);
    const bool isDragging = p.drag.active && p.drag.dragKey == row.key;
    const bool isActive = p.focused && !p.activeKey.empty() && row.key == p.activeKey;
    const bool isRenaming = !p.renamingKey.empty() && p.renamingKey == row.key;
    const TreeDropType drop = (p.drag.active && p.drag.dropKey == row.key) ? p.drag.dropType : TreeDropType::None;
    const int mark = (p.marks && p.marks->count(row.key) != 0) ? p.marks->at(row.key) : 0;

    auto vis = std::make_shared<TreeRowVisual>();
    vis->hoverBg = p.hoverBg;
    vis->currentBg = p.currentBg;
    vis->accent = p.accent;
    vis->focusRing = p.focusRing;
    vis->radius = p.radius;
    vis->focusRingWidth = p.focusRingWidth;
    vis->current = isCurrent;
    vis->dropBefore = drop == TreeDropType::Before;
    vis->dropAfter = drop == TreeDropType::After;
    vis->dropInner = drop == TreeDropType::Inner;
    vis->dragging = isDragging;
    vis->focused = isActive;

    Semantics rowSem;
    rowSem.role = Role::TreeItem;
    rowSem.label = node.label;
    rowSem.disabled = node.disabled;
    rowSem.selectable = true;
    rowSem.selected = isCurrent;
    rowSem.expandable = row.hasChildren;
    rowSem.expanded = row.expanded;
    rowSem.checked = (mark == 2);
    rowSem.setSize = static_cast<int32_t>(model->rows.size());
    rowSem.posInSet = static_cast<int32_t>(index) + 1;
    if (!node.disabled) {
        if (row.hasChildren) {
            rowSem.toggleExpand = [shared, st, model, index, nextOpen = !row.expanded] {
                detail::treeSetExpanded(*shared, st, model, index, nextOpen);
            };
        }
        rowSem.select = [shared, st, model, index] {
            const TreeRow& r = model->rows[index];
            st.current.set(r.key);
            st.active.set(r.key);
            if (shared->onNodeClick) invokeCopy(shared->onNodeClick, *r.node);
        };
        rowSem.invoke = rowSem.select;
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Tree;
    spec.layout = LayoutKind::Row;
    spec.visual = vis;
    spec.draw = drawTreeRow;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.semantics = &rowSem;
    spec.onEvent = detail::makeTreeRowHandler(shared, st, model, index);

    // 缩进落在行内边距上：背景仍铺满整行，内容逐层右移
    const float padLeft = ctx.indent * static_cast<float>(row.depth);
    Modifier rm = Modifier{}
                      .fixedHeight(p.rowHeight)
                      .padding(Edges{ padLeft + kRowPadX, 0.f, kRowPadX, 0.f })
                      .gapSize(kItemGap)
                      .alignItems(Align::Center);
    if (ctx.draggable) rm.cursorShape(CursorShape::Hand);

    // 文本 / 图标只能用字符串色 token：拖拽中的行退到占位色，形成"半透明"观感
    const TokenId labelColor = node.disabled  ? Tk::kColorTextDisabled
                               : isCurrent    ? Tk::kColorPrimary
                               : isDragging   ? Tk::kColorTextPlaceholder
                                              : Tk::kColorTextRegular;
    const TokenId iconColor = node.disabled ? Tk::kColorTextDisabled
                              : isDragging  ? Tk::kColorTextPlaceholder
                                            : Tk::kColorTextSecondary;

    NodeRef ref;
    Key(detail::treeKeySeed(row.key), [&] {
        ref = Emit(spec, rm, [&] {
            if (row.hasChildren) {
                Key(0xA440C8E7ull, [&] {
                    const float deg = UseSpringFloat(row.expanded ? 90.f : 0.f, SpringSpec::snappy());
                    const std::wstring& arrow = Tok::text(Tk::kIconChevronRight);
                    Icon(IconProps{ .size = kArrowSize,
                                    .color = node.disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary,
                                    .name = arrow },
                         Modifier{}.fixedWidth(kArrowSize).fixedHeight(kArrowSize).padding(2.f).rotate(deg));
                });
            } else {
                Box(Modifier{}.fixedWidth(kArrowSize).fixedHeight(kArrowSize));
            }
            if (ctx.showCheckbox) emitCheck(p, ctx.checkboxSize, mark, node.disabled);
            if (ctx.nodeSlot) {
                Row(Modifier{}.growWeight(1.f).alignItems(Align::Center), [&] { ctx.nodeSlot(node); });
            } else {
                if (!node.iconName.empty()) {
                    Icon(IconProps{ .size = kNodeIconSize, .color = iconColor, .name = node.iconName.c_str() },
                         Modifier{}.fixedWidth(kNodeIconSize).fixedHeight(kNodeIconSize));
                }
                if (isRenaming) {
                    const std::wstring keyCopy = row.key;
                    const std::wstring oldLabel = node.label;
                    Input(InputProps{ .value = p.renameDraft,
                                      .onChange = [st](std::wstring v) { st.renameDraft.set(std::move(v)); },
                                      .onSubmit = [shared, st, keyCopy, oldLabel] {
                                          detail::treeCommitRename(*shared, st, keyCopy, oldLabel);
                                      },
                                      .size = ControlSize::Sm,
                                      .onBlur = [shared, st, keyCopy, oldLabel] {
                                          detail::treeCommitRename(*shared, st, keyCopy, oldLabel);
                                      },
                                      .onKeyDown = [st](Event& ev) -> bool {
                                          if (ev.vk == Key::kEscape) {
                                              st.renamingKey.set(std::wstring{});
                                              ev.stop();
                                              return true;
                                          }
                                          return false;
                                      },
                                      .selectAllOnFocus = true,
                                      .borderless = true,
                                      .autoFocus = true },
                          Modifier{}.growWeight(1.f));
                } else {
                    const int matchPos = (p.highlightFilterMatch && !p.filterText.empty())
                                             ? findMatchInsensitive(node.label, p.filterText)
                                             : -1;
                    const bool customColor = !node.disabled && !isDragging && node.labelColor.a() > 0;
                    if (matchPos >= 0 || customColor) {
                        auto lv = std::make_shared<TreeLabelVisual>();
                        lv->text = node.label;
                        lv->font = p.labelFont;
                        lv->color = customColor ? node.labelColor : Tok::color(labelColor);
                        lv->highlightBg = p.filterHighlightBg;
                        lv->matchStart = matchPos;
                        lv->matchLen = matchPos >= 0 ? static_cast<int>(p.filterText.size()) : 0;
                        EmitSpec ls;
                        ls.kind = ComponentKind::Tree;
                        ls.visual = lv;
                        ls.measure = measureTreeLabel;
                        ls.draw = drawTreeLabel;
                        ls.hitTestable = false;
                        Emit(ls, Modifier{}.growWeight(1.f).fillMaxHeight());
                    } else {
                        Text(TextProps{ .content = node.label, .color = labelColor, .maxLines = 1, .ellipsis = true },
                             Modifier{}.growWeight(1.f));
                    }
                    if (!node.suffixText.empty()) {
                        auto sv = std::make_shared<TreeSuffixVisual>();
                        sv->text = node.suffixText;
                        sv->font = p.suffixFont;
                        sv->color = node.suffixColor.a() > 0 ? node.suffixColor : p.suffixDefaultColor;
                        EmitSpec ss;
                        ss.kind = ComponentKind::Tree;
                        ss.visual = sv;
                        ss.measure = measureTreeSuffix;
                        ss.draw = drawTreeSuffix;
                        ss.hitTestable = false;
                        Emit(ss);
                    }
                }
            }
            emitStatus(shared, st, node, row.key);
        });
    });
    return ref;
}

}  // namespace

void Tree(const TreeProps& props, Modifier m) {
    const std::vector<TreeNode>& data = detail::dataOrEmpty(props.data);

    // 状态按固定顺序申请；初始展开 / 勾选通过惰性初始化只在槽位首次创建时求值一次
    auto expanded = UseStateInit<std::set<std::wstring>>([&] { return detail::treeInitialExpanded(props, data); });
    auto checked = UseStateInit<std::set<std::wstring>>([&] { return detail::treeInitialChecked(props, data); });
    auto selected = UseStateInit<std::set<std::wstring>>([&] { return detail::treeInitialSelected(props); });
    auto selectionAnchor = UseState<std::wstring>(std::wstring(props.currentKey));
    auto children = UseState<ChildCache>(ChildCache{});
    auto store = UseState<TreeStore>(TreeStore{});
    auto filterCmd = UseState<FilterCmd>(FilterCmd{});
    auto filterSeen = UseState<std::wstring>(std::wstring{});
    auto current = UseState<std::wstring>(std::wstring(props.currentKey));
    auto active = UseState<std::wstring>(std::wstring(props.currentKey));
    auto focused = UseState<bool>(false);
    auto drag = UseState<TreeDragState>(TreeDragState{});
    auto renamingKey = UseState<std::wstring>(std::wstring{});
    auto renameDraft = UseState<std::wstring>(std::wstring{});
    auto expandAllSeen = UseState<bool>(false);   // expandAllOnce 的边沿记忆：同一次置位只展开一次
    auto scrollY = UseState<float>(0.f);
    auto viewportH = UseState<float>(0.f);
    auto lastActiveForScroll = UseState<std::wstring>(std::wstring{});

    auto flattenCache = UseMemo<std::shared_ptr<TreeFlattenCache>>(0, [] { return std::make_shared<TreeFlattenCache>(); });

    // 结构变更后再换 data：按新 data 重建内部模型，上次的变更作废（与 data 是初始模型的约定一致）
    if (store.peek().active && store.peek().source != props.data) {
        store.mutate().roots = data;
        store.mutate().source = props.data;
        ++flattenCache->storeRev;
    }
    const std::vector<TreeNode>& roots = detail::currentRoots(store.get(), props.data);

    // 上下文每帧原地覆写：事件回调与命令句柄读到的都是当帧数据与生效集合
    std::shared_ptr<TreeCtx> live = UseMemo<std::shared_ptr<TreeCtx>>(0, [] { return std::make_shared<TreeCtx>(); });
    TreeCtx& ctx = *live;
    ctx.data = props.data;
    ctx.roots = &roots;
    ctx.showCheckbox = props.showCheckbox;
    ctx.checkStrictly = props.checkStrictly;
    ctx.checkOnClickNode = props.checkOnClickNode;
    ctx.checkOnClickLeaf = props.checkOnClickLeaf;
    ctx.autoExpandParent = props.autoExpandParent;
    ctx.expandOnClickNode = props.expandOnClickNode;
    ctx.accordion = props.accordion;
    ctx.lazy = props.lazy;
    ctx.draggable = props.draggable;
    ctx.keyboardNavigation = props.keyboardNavigation;
    ctx.indent = props.indent;
    ctx.checkboxSize = Tok::number(Tk::kCheckboxSize);
    ctx.nodeSlot = props.nodeSlot;
    // 过滤规则：props 优先，其次取命令式过滤登记的方法
    ctx.filterMethod = props.filterMethod ? props.filterMethod : filterCmd.peek().method;
    ctx.onNodeClick = props.onNodeClick;
    ctx.onNodeActivate = props.onNodeActivate;
    ctx.onExpand = props.onExpand;
    ctx.onCheckChange = props.onCheckChange;
    ctx.onCurrentChange = props.onCurrentChange;
    ctx.onNodeContextMenu = props.onNodeContextMenu;
    ctx.onDrop = props.onDrop;
    ctx.onDragStart = props.onDragStart;
    ctx.onDragEnter = props.onDragEnter;
    ctx.onDragLeave = props.onDragLeave;
    ctx.onDragOver = props.onDragOver;
    ctx.onDragEnd = props.onDragEnd;
    ctx.onRetry = props.onRetry;
    ctx.allowDrag = props.allowDrag;
    ctx.allowDrop = props.allowDrop;
    ctx.loadChildren = props.loadChildren;
    ctx.selectionMode = props.selectionMode;
    ctx.externalDragMime = props.externalDragMime;
    ctx.onMakeDragPayload = props.onMakeDragPayload;
    ctx.onSelectionChange = props.onSelectionChange;
    ctx.allowRename = props.allowRename;
    ctx.onRename = props.onRename;
    ctx.cache = flattenCache;
    ctx.controlledExpand = props.expandedKeys != nullptr;
    ctx.controlledCheck = props.checkedKeys != nullptr;
    ctx.controlledSelect = props.selectedKeys != nullptr;
    const std::shared_ptr<const TreeCtx> shared = live;

    // 读状态即登记依赖：任一状态变化整段重组
    const ChildCache& cache = children.get();
    const TreeDragState dragState = drag.get();
    const bool treeFocused = focused.get();
    const std::wstring activeState = active.get();
    const std::wstring renamingState = renamingKey.get();
    const std::wstring renameDraftState = renameDraft.get();

    // expandAllOnce：只在置 true 的那次组合展开全部节点，之后交回内部状态
    const bool expandAllNow = props.expandAllOnce && !expandAllSeen.peek();
    if (expandAllNow && !ctx.controlledExpand) detail::collectAllKeys(roots, L"", expanded.mutate());
    if (props.expandAllOnce != expandAllSeen.peek()) expandAllSeen.mutate() = props.expandAllOnce;

    // 过滤词：props 优先，否则取命令式过滤词；匹配扫描延迟到扁平缓存未命中或 autoExpandParent 首次生效时执行
    const FilterCmd curFilterCmd = filterCmd.get();
    const std::wstring filter(props.filterText.empty() ? curFilterCmd.text : std::wstring(props.filterText));
    const bool needAutoExpandForFilter =
        !filter.empty() && props.autoExpandParent && !ctx.controlledExpand && filterSeen.peek() != filter;
    std::set<std::wstring> keep;
    bool keepComputed = false;
    if (needAutoExpandForFilter) {
        detail::collectMatches(roots, L"", filter, ctx.filterMethod, cache, keep);
        keepComputed = true;
        std::set<std::wstring>& open = expanded.mutate();
        open.insert(keep.begin(), keep.end());
        filterSeen.mutate() = filter;
    }

    // 生效集合：受控取 props 快照，非受控取内部状态
    ctx.expandedKeys = ctx.controlledExpand ? detail::treeToSet(*props.expandedKeys) : expanded.get();
    ctx.checkedKeys = ctx.controlledCheck
                          ? detail::normalizedChecked(*props.checkedKeys, cache, roots, props.checkStrictly)
                          : checked.get();
    ctx.selectedKeys = ctx.controlledSelect ? detail::treeToSet(*props.selectedKeys) : selected.get();

    // 命令句柄只构建一次：通过 weak_ptr + mounted 绑定组件挂载生命周期，卸载后自动失效不访问旧数据
    const TreeProps::TreeApi& api = UseMemo<TreeProps::TreeApi>(0, [&] {
        TreeProps::TreeApi handle;
        std::weak_ptr<TreeCtx> weak(live);
        auto lockMounted = [weak]() -> std::shared_ptr<TreeCtx> {
            auto ctxPtr = weak.lock();
            if (!ctxPtr || !ctxPtr->mounted) return nullptr;
            return ctxPtr;
        };
        auto effectiveChecked = [checked](const TreeCtx& c) {
            return c.controlledCheck ? c.checkedKeys : checked.peek();
        };
        auto effectiveExpanded = [expanded](const TreeCtx& c) {
            return c.controlledExpand ? c.expandedKeys : expanded.peek();
        };
        handle.setExpandedKeys = [lockMounted, expanded](const std::vector<std::wstring>& keys) {
            if (!lockMounted() || !expanded.valid()) return;
            expanded.set(detail::treeToSet(keys));
        };
        handle.setCheckedKeys = [lockMounted, store, children, checked](const std::vector<std::wstring>& keys) {
            auto c = lockMounted();
            if (!c || !checked.valid() || !store.valid() || !children.valid()) return;
            checked.set(detail::normalizedChecked(keys, children.peek(),
                                                  detail::currentRoots(store.peek(), c->data), c->checkStrictly));
        };
        handle.setCurrentKey = [lockMounted, current, active](const std::wstring& key) {
            if (!lockMounted() || !current.valid() || !active.valid()) return;
            current.set(key);
            active.set(key);
        };
        handle.getExpandedKeys = [lockMounted, expanded, effectiveExpanded]() -> std::vector<std::wstring> {
            auto c = lockMounted();
            if (!c || (!c->controlledExpand && !expanded.valid())) return {};
            const std::set<std::wstring> keys = effectiveExpanded(*c);
            return std::vector<std::wstring>(keys.begin(), keys.end());
        };
        handle.getCheckedKeys = [lockMounted, store, children, checked, effectiveChecked]() -> std::vector<std::wstring> {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid() || (!c->controlledCheck && !checked.valid())) return {};
            const std::vector<TreeNode>& tree = detail::currentRoots(store.peek(), c->data);
            return detail::analyzeChecked(tree, children.peek(), effectiveChecked(*c), c->checkStrictly, false).full;
        };
        handle.expandAll = [lockMounted, expanded, store, children] {
            auto c = lockMounted();
            if (!c || !expanded.valid() || !store.valid() || !children.valid()) return;
            std::set<std::wstring> all;
            detail::collectAllKeys(detail::currentRoots(store.peek(), c->data), L"", all);
            for (const auto& entry : children.peek()) all.insert(entry.first);  // 已加载的懒节点同样计入
            expanded.set(std::move(all));
        };
        handle.collapseAll = [lockMounted, expanded] {
            if (!lockMounted() || !expanded.valid()) return;
            expanded.set(std::set<std::wstring>{});
        };

        // ---- 结构变更：写内部模型，data 只是初始值 ----
        handle.append = [lockMounted, store, children](const std::wstring& parentKey, const TreeNode& node) {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid()) return;
            std::vector<TreeNode>& tree = detail::mutableRoots(store.mutate(), c->data);
            if (!detail::appendChild(tree, children.peek(), parentKey, node)) return;
            if (c->cache) ++c->cache->storeRev;
            store.touch();
        };
        handle.insertBefore = [lockMounted, store, children](const std::wstring& targetKey, const TreeNode& node) {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid()) return;
            std::vector<TreeNode>& tree = detail::mutableRoots(store.mutate(), c->data);
            if (detail::insertSibling(tree, children.peek(), targetKey, node, true)) {
                if (c->cache) ++c->cache->storeRev;
                store.touch();
            }
        };
        handle.insertAfter = [lockMounted, store, children](const std::wstring& targetKey, const TreeNode& node) {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid()) return;
            std::vector<TreeNode>& tree = detail::mutableRoots(store.mutate(), c->data);
            if (detail::insertSibling(tree, children.peek(), targetKey, node, false)) {
                if (c->cache) ++c->cache->storeRev;
                store.touch();
            }
        };
        handle.remove = [lockMounted, store, children](const std::wstring& key) {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid()) return;
            std::vector<TreeNode>& tree = detail::mutableRoots(store.mutate(), c->data);
            if (!detail::removeNode(tree, children.peek(), key)) return;
            children.mutate().erase(key);  // 子树连同懒加载缓存一起作废
            if (c->cache) {
                ++c->cache->storeRev;
                ++c->cache->childrenRev;
            }
            store.touch();
        };
        handle.updateKeyChildren = [lockMounted, store, children](const std::wstring& key,
                                                                  const std::vector<TreeNode>& kids) {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid()) return;
            std::vector<TreeNode>& tree = detail::mutableRoots(store.mutate(), c->data);
            if (!detail::replaceChildren(tree, children.peek(), key, kids)) return;
            // 同步写缓存：空子节点列表也要记成"已加载"，否则会再触发一次 loadChildren
            children.mutate()[key] = kids;
            if (c->cache) {
                ++c->cache->storeRev;
                ++c->cache->childrenRev;
            }
            store.touch();
        };
        handle.getNode = [lockMounted, store, children](const std::wstring& key) -> const TreeNode* {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid()) return nullptr;
            return detail::findNode(detail::currentRoots(store.peek(), c->data), children.peek(), key);
        };

        // ---- 勾选：单键设置，deep 决定是否连同子树 ----
        handle.setChecked = [lockMounted, store, children, checked, expanded,
                             effectiveChecked](const std::wstring& key, bool on, bool deep) {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid() || !checked.valid() || !expanded.valid()) return;
            const std::vector<TreeNode>& tree = detail::currentRoots(store.peek(), c->data);
            const ChildCache& cache = children.peek();
            const TreeNode* node = detail::findNode(tree, cache, key);
            if (!node) return;
            const bool strict = c->checkStrictly;
            std::set<std::wstring> next = effectiveChecked(*c);  // 以当前生效集合为基线
            if (deep && !strict) detail::applySubtree(*node, key, on, cache, next);
            else if (on) next.insert(key);
            else next.erase(key);
            if (!strict) detail::syncAll(tree, cache, next);
            checked.set(next);
            if (c->onCheckChange) {
                const TreeCheckAnalysis analysis = detail::analyzeChecked(tree, cache, next, strict, false);
                invokeCopy(c->onCheckChange, analysis.full, analysis.half);
            }
            if (on) detail::treeExpandAncestors(*c, expanded, tree, cache, key);
        };
        handle.getHalfCheckedKeys = [lockMounted, store, children, checked, effectiveChecked]() -> std::vector<std::wstring> {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid() || (!c->controlledCheck && !checked.valid())) return {};
            const std::vector<TreeNode>& tree = detail::currentRoots(store.peek(), c->data);
            return detail::analyzeChecked(tree, children.peek(), effectiveChecked(*c), c->checkStrictly, false).half;
        };
        handle.getHalfCheckedNodes = [lockMounted, store, children, checked, effectiveChecked]() -> std::vector<TreeNode> {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid() || (!c->controlledCheck && !checked.valid())) return {};
            const std::vector<TreeNode>& tree = detail::currentRoots(store.peek(), c->data);
            return detail::analyzeChecked(tree, children.peek(), effectiveChecked(*c), c->checkStrictly, true)
                .halfNodes;
        };

        // ---- 过滤：命令式过滤词，props.filterText 非空时以 props 为准 ----
        handle.filter = [lockMounted, filterCmd, filterSeen](const std::wstring& text, const TreeFilterFn& method) {
            if (!lockMounted() || !filterCmd.valid() || !filterSeen.valid()) return;
            const uint64_t nextRev = filterCmd.peek().rev + 1;
            filterCmd.set(FilterCmd{ text, method, nextRev });
            filterSeen.set(std::wstring{});  // 让 autoExpandParent 对新过滤词重新生效
        };

        // ---- 多选与行内重命名 ----
        handle.setSelectedKeys = [lockMounted, selected](const std::vector<std::wstring>& keys) {
            if (!lockMounted() || !selected.valid()) return;
            selected.set(detail::treeToSet(keys));
        };
        handle.getSelectedKeys = [lockMounted, selected]() -> std::vector<std::wstring> {
            auto c = lockMounted();
            if (!c) return {};
            const std::set<std::wstring>& keys = c->controlledSelect ? c->selectedKeys : selected.peek();
            return std::vector<std::wstring>(keys.begin(), keys.end());
        };
        handle.beginRename = [lockMounted, store, children, renamingKey, renameDraft](const std::wstring& key) {
            auto c = lockMounted();
            if (!c || !store.valid() || !children.valid() || !renamingKey.valid() || !renameDraft.valid()) return;
            const TreeNode* node =
                detail::findNode(detail::currentRoots(store.peek(), c->data), children.peek(), key);
            if (!node || node->disabled) return;
            if (c->allowRename && !invokeCopy(c->allowRename, *node)) return;
            renamingKey.set(key);
            renameDraft.set(node->label);
        };
        handle.cancelRename = [lockMounted, renamingKey] {
            if (!lockMounted() || !renamingKey.valid()) return;
            renamingKey.set(std::wstring{});
        };
        return handle;
    });
    UseEffectCleanup(0, [api, weak = std::weak_ptr<TreeCtx>(live), onReady = props.onReady] {
        if (onReady) onReady(api);
        return [weak] {
            if (auto c = weak.lock()) {
                c->mounted = false;
                c->data = nullptr;
                c->roots = nullptr;
                c->filterMethod = {};
                c->nodeSlot = {};
                c->onNodeClick = {};
                c->onNodeActivate = {};
                c->onExpand = {};
                c->onCheckChange = {};
                c->onCurrentChange = {};
                c->onNodeContextMenu = {};
                c->onDrop = {};
                c->onDragStart = {};
                c->onDragEnter = {};
                c->onDragLeave = {};
                c->onDragOver = {};
                c->onDragEnd = {};
                c->onRetry = {};
                c->allowDrag = {};
                c->allowDrop = {};
                c->loadChildren = {};
                c->onMakeDragPayload = {};
                c->onSelectionChange = {};
                c->allowRename = {};
                c->onRename = {};
            }
        };
    });

    // 高亮只在 highlightCurrent 打开时生效；currentKey 非空时以外层为准
    const std::wstring trackedKey = props.currentKey.empty() ? current.get() : std::wstring(props.currentKey);
    const std::wstring currentKey = props.highlightCurrent ? trackedKey : std::wstring{};

    // 可见行扁平结果缓存：指定 dataVersion 或内部变更驱动时跳过全树重扫
    const bool storeActive = store.peek().active;
    const bool hasPropFilterMethod = static_cast<bool>(props.filterMethod);
    const bool canReuseModel =
        flattenCache->model && (props.dataVersion > 0 || storeActive) &&
        flattenCache->dataPtr == props.data && flattenCache->dataVersion == props.dataVersion &&
        flattenCache->storeActive == storeActive &&
        flattenCache->cachedStoreRev == flattenCache->storeRev &&
        flattenCache->cachedChildrenRev == flattenCache->childrenRev &&
        flattenCache->lazy == props.lazy && flattenCache->filter == filter &&
        flattenCache->filterCmdRev == curFilterCmd.rev &&
        flattenCache->hasPropFilterMethod == hasPropFilterMethod && !hasPropFilterMethod &&
        flattenCache->expanded == ctx.expandedKeys;

    std::shared_ptr<TreeModel> model;
    if (canReuseModel) {
        model = flattenCache->model;
    } else {
        if (!filter.empty() && !keepComputed) {
            detail::collectMatches(roots, L"", filter, ctx.filterMethod, cache, keep);
        }
        model = std::make_shared<TreeModel>();
        detail::flattenRows(roots, L"", 0, cache, ctx.expandedKeys, filter.empty() ? nullptr : &keep, props.lazy,
                            model->rows);
        flattenCache->dataPtr = props.data;
        flattenCache->dataVersion = props.dataVersion;
        flattenCache->storeActive = storeActive;
        flattenCache->cachedStoreRev = flattenCache->storeRev;
        flattenCache->cachedChildrenRev = flattenCache->childrenRev;
        flattenCache->lazy = props.lazy;
        flattenCache->hasPropFilterMethod = hasPropFilterMethod;
        flattenCache->filterCmdRev = curFilterCmd.rev;
        flattenCache->filter = filter;
        flattenCache->expanded = ctx.expandedKeys;
        flattenCache->model = model;
    }

    // 勾选三态整棵树一次算好，行发射时按 key 取
    TreeCheckAnalysis analysis;
    if (props.showCheckbox) {
        analysis = detail::analyzeChecked(roots, cache, ctx.checkedKeys, props.checkStrictly, false);
    }

    RowPaint paint;
    paint.hoverBg = Tok::color(Tk::kColorBgHover);
    paint.currentBg = Tok::color(Tk::kColorPrimarySubtle);
    paint.accent = Tok::color(Tk::kColorPrimary);
    paint.focusRing = Tok::color(Tk::kColorPrimary).withAlpha(kFocusRingAlpha);
    paint.filterHighlightBg = Tok::color(Tk::kColorPrimary).withAlpha(0.24f);
    paint.suffixDefaultColor = Tok::color(Tk::kColorTextSecondary);
    paint.labelFont = Tok::font(Tk::kFontBase);
    paint.suffixFont = Tok::font(Tk::kFontBase);
    paint.suffixFont.size = Tok::number(Tk::kFontSizeSm);
    paint.rowHeight = Tok::number(Tk::kControlHeightSm);
    paint.checkboxRadius = Tok::number(Tk::kCheckboxRadius);
    paint.borderWidth = Tok::number(Tk::kBorderWidth);
    paint.radius = Tok::number(Tk::kRadiusSm);
    paint.focusRingWidth = Tok::number(Tk::kFocusRingWidth);
    paint.marks = &analysis.marks;
    // 单选模式仅在显式受控/提供多选初始集合时启用 selectedKeys 高亮，严格遵守 highlightCurrent 默认关闭契约
    const bool useSelectionHighlight = props.selectionMode == TreeSelectionMode::Multiple ||
                                       props.selectedKeys != nullptr || props.defaultSelectedKeys != nullptr;
    paint.selectedKeys = useSelectionHighlight ? &ctx.selectedKeys : nullptr;
    paint.currentKey = currentKey;
    paint.renamingKey = renamingState;
    paint.renameDraft = renameDraftState;
    paint.filterText = filter;
    paint.highlightFilterMatch = props.highlightFilterMatch;
    paint.focused = treeFocused;
    paint.drag = dragState;
    // 活动行：状态里的键不在可见行上时退回首行，键盘进入即有迹可循
    paint.activeKey = model->indexOf(activeState) >= 0 ? activeState
                                                       : (model->rows.empty() ? std::wstring{}
                                                                              : model->rows.front().key);

    TreeStates states{ expanded, checked, selected, selectionAnchor, children, current,
                       active, focused, drag, renamingKey, renameDraft };

    Semantics treeSem;
    treeSem.role = Role::Tree;
    treeSem.focusable = props.keyboardNavigation;
    treeSem.setSize = static_cast<int32_t>(model->rows.size());

    EmitSpec root;
    root.kind = ComponentKind::Tree;
    root.layout = LayoutKind::Column;
    root.focusable = props.keyboardNavigation;
    root.customFocusRing = true;  // 树内由活动行指示焦点，根节点外沿不再叠加焦环
    root.semantics = &treeSem;
    root.onEvent = detail::makeTreeRootHandler(shared, states, model);

    const bool hasBoundedH = (m.set & (kModHeight | kModMaxHeight | kModFillHeight | kModGrow)) != 0;
    const bool virtualized = !model->rows.empty() && props.virtualThreshold > 0 &&
                             model->rows.size() > static_cast<size_t>(props.virtualThreshold) && hasBoundedH;

    // 有界高度的非空树一律开启垂直滚动（超阈值再走虚拟化裁剪），避免 20~100 行场景内容被裁切且无法滚轮滚动
    if (hasBoundedH && !model->rows.empty()) {
        const float rowH = std::max(1.f, paint.rowHeight);
        const float totalH = static_cast<float>(model->rows.size()) * rowH;
        const float measuredViewH = std::max(0.f, viewportH.get());
        const float estOuterH = measuredViewH > 0.f
                                    ? measuredViewH
                                    : ((m.set & kModHeight) ? m.height : ((m.set & kModMaxHeight) ? m.maxHeight : 480.f));
        const float estViewH = std::max(0.f, estOuterH - m.pad.vertical());
        const float maxScroll = std::max(0.f, totalH - estViewH);
        float curScroll = std::clamp(scrollY.get(), 0.f, maxScroll);

        // 键盘导航或当前键切换时，自动将目标行滚入可视区域
        const std::wstring focusKey = !paint.activeKey.empty() ? paint.activeKey : paint.currentKey;
        if (lastActiveForScroll.peek() != focusKey) {
            lastActiveForScroll.mutate() = focusKey;
            const int actIdx = model->indexOf(focusKey);
            if (actIdx >= 0 && estViewH > 0.f) {
                const float rowTop = static_cast<float>(actIdx) * rowH;
                const float rowBot = rowTop + rowH;
                if (rowTop < curScroll) curScroll = rowTop;
                else if (rowBot > curScroll + estViewH) curScroll = std::max(0.f, rowBot - estViewH);
                curScroll = std::clamp(curScroll, 0.f, maxScroll);
            }
        }
        if (std::fabs(scrollY.peek() - curScroll) > 0.25f) scrollY.mutate() = curScroll;

        auto vpVis = std::make_shared<TreeViewportVisual>();
        vpVis->viewportHeight = viewportH;
        root.layout = LayoutKind::Scroll;
        root.visual = vpVis;
        root.onLayout = layoutTreeViewport;
        root.scroll.axis = Orientation::Vertical;
        root.scroll.offset = curScroll;
        root.scroll.contentExtent = totalH;
        root.scroll.onScroll = [scrollY](float v) { scrollY.set(v); };

        if (virtualized) {
            constexpr size_t kOverscan = 2;
            const size_t top = std::min(model->rows.size() - 1, static_cast<size_t>(std::max(0.f, curScroll) / rowH));
            const size_t first = top > kOverscan ? top - kOverscan : 0;
            const size_t visibleCount = static_cast<size_t>(std::ceil(std::max(rowH, estViewH) / rowH)) + 1;
            const size_t last = std::min(model->rows.size(), top + visibleCount + kOverscan);

            Emit(root, std::move(m), [&] {
                Column(Modifier{}.fillMaxWidth(), [&] {
                    if (first > 0) Box(Modifier{}.fixedHeight(static_cast<float>(first) * rowH));
                    for (size_t i = first; i < last; ++i) {
                        model->rows[i].ref = emitRow(shared, states, model, paint, i);
                    }
                    if (last < model->rows.size()) {
                        Box(Modifier{}.fixedHeight(static_cast<float>(model->rows.size() - last) * rowH));
                    }
                });
            });
            return;
        }

        Emit(root, std::move(m), [&] {
            Column(Modifier{}.fillMaxWidth(), [&] {
                for (size_t i = 0; i < model->rows.size(); ++i) {
                    model->rows[i].ref = emitRow(shared, states, model, paint, i);
                }
            });
        });
        return;
    }

    Emit(root, std::move(m), [&] {
        if (model->rows.empty()) {
            auto empty = std::make_shared<TreeEmptyVisual>();
            empty->text = props.emptyText.empty() ? L"暂无数据" : std::wstring(props.emptyText);
            empty->font = Tok::font(Tk::kFontBase);
            empty->textColor = Tok::color(Tk::kColorTextSecondary);
            empty->iconBg = Tok::color(Tk::kColorBgHover);
            empty->iconFg = Tok::color(Tk::kColorTextPlaceholder);
            EmitSpec spec;
            spec.kind = ComponentKind::Tree;
            spec.visual = empty;
            spec.measure = measureTreeEmpty;
            spec.draw = drawTreeEmpty;
            spec.hitTestable = false;
            Emit(spec, Modifier{}.growWeight(1.f));
            return;
        }
        for (size_t i = 0; i < model->rows.size(); ++i) {
            model->rows[i].ref = emitRow(shared, states, model, paint, i);
        }
    });
}

}  // namespace el::ui
