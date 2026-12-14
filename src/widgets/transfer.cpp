// 穿梭框实现：O(N+M) 哈希索引、无焦点抢占行复选框、局部勾选清理与全面定制能力。
#include "el/widgets/transfer.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/form.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "el/widgets/toggle.h"
#include "el/widgets/virtual_list.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kPanelMinWidth = 200.f;
constexpr float kHeaderHeight = 40.f;
constexpr float kButtonColumnText = 92.f;
constexpr float kButtonColumnIcon = 44.f;
constexpr int kLeft = 0;
constexpr int kRight = 1;

struct TransferState {
    std::wstring filter[2];
    std::vector<std::wstring> checked[2];
    int active[2] = { 0, 0 };
    float offset[2] = { 0.f, 0.f };
    size_t visible[2][2] = { { 0, 0 }, { 0, 0 } };
    bool defaultsApplied = false;
};

struct TransferFrame {
    std::shared_ptr<const std::vector<TransferItem>> data;
    std::unordered_map<std::wstring, size_t> indexByKey;
    std::vector<std::wstring> value;
    std::unordered_set<std::wstring> valueSet;
    std::vector<size_t> order[2];
    std::unordered_set<std::wstring> checkedSets[2];
    std::wstring title[2];
    std::wstring placeholder;
    std::wstring emptyText;
    std::wstring toRight;
    std::wstring toLeft;
    bool filterable = false;
    bool disabled = false;
    float height = 320.f;
    float rowHeight = 32.f;
    TransferTargetOrder targetOrder = TransferTargetOrder::Original;
    State<TransferState> st;
    std::function<void(std::vector<std::wstring>)> onChange;
    std::function<void(std::vector<std::wstring>, int, std::vector<std::wstring>)> onChangeDetail;
    std::function<void(std::vector<std::wstring>)> onCheck[2];
    std::function<void(const TransferItem&)> itemSlot;
    Slot footer[2];
    Slot emptySlot[2];
};

// 行内自绘复选框 + 文本，避免 Checkbox 抢走列表键盘焦点（保证 ↑↓ + Space 始终切换当前活动行）
struct RowVisual : VisualBase {
    std::wstring label;
    bool checked = false;
    bool active = false;
    bool disabled = false;
    bool customContent = false;
    Color checkedBg;
    Color hoverBg;
    Color activeBg;
};

void drawRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const RowVisual*>(raw);
    Color bg(0u);
    if (v.checked) bg = v.checkedBg;
    else if (!v.disabled && (v.state & kHover) != 0) bg = v.hoverBg;
    else if (v.active && !v.disabled) bg = v.activeBg;
    if (bg.a() > 0) c.fillRect(v.bounds, bg);

    const float boxSz = Tok::number(Tk::kCheckboxSize);
    const float boxR = Tok::number(Tk::kCheckboxRadius);
    const float bx = v.content.x;
    const float by = v.content.y + (v.content.h - boxSz) * 0.5f;
    const Rect box{ bx, by, boxSz, boxSz };
    const Color accent = Tok::color(v.disabled ? Tk::kColorTextDisabled : Tk::kColorPrimary);
    if (v.checked) {
        c.fillRoundRect(box, boxR, accent);
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconCheck).c_str() }, box.inset(2.f), Tok::color(Tk::kColorTextOnPrimary));
    } else {
        c.fillRoundRect(box, boxR, Tok::color(v.disabled ? Tk::kColorBgPage : Tk::kColorBgCard));
        c.strokeRoundRect(box, boxR, Tok::color(v.disabled ? Tk::kColorBorderLight : Tk::kColorBorderBase),
                          Tok::number(Tk::kBorderWidth));
    }
    if (!v.customContent && !v.label.empty()) {
        const float textX = box.right() + Tok::number(Tk::kCheckboxGap);
        const Rect tr{ textX, v.bounds.y, std::max(0.f, v.content.right() - textX), v.bounds.h };
        const Color fg = Tok::color(v.disabled ? Tk::kColorTextDisabled
                                               : (v.checked ? Tk::kColorPrimary : Tk::kColorTextRegular));
        paintText(c, v.label, Tok::font(Tk::kFontBase), tr, fg, Align::Start, false, true);
    }
}

bool containsFold(const std::wstring& hay, std::wstring_view query) {
    if (query.empty()) return true;
    const size_t n = query.size();
    if (n > hay.size()) return false;
    for (size_t i = 0; i + n <= hay.size(); ++i) {
        size_t j = 0;
        while (j < n && std::towlower(static_cast<wint_t>(hay[i + j])) == std::towlower(static_cast<wint_t>(query[j]))) {
            ++j;
        }
        if (j == n) return true;
    }
    return false;
}

bool matchesItem(const TransferItem& item, const std::wstring& query,
                 const std::function<bool(std::wstring_view, const TransferItem&)>& custom) {
    if (query.empty()) return true;
    if (custom) return custom(query, item);
    return containsFold(item.label, query) || containsFold(item.key, query);
}

std::vector<size_t> buildOrder(const TransferFrame& f, int side, const std::wstring& query,
                               const std::function<bool(std::wstring_view, const TransferItem&)>& filterMethod) {
    std::vector<size_t> out;
    out.reserve(f.data->size());
    if (side == kLeft) {
        for (size_t i = 0; i < f.data->size(); ++i) {
            const TransferItem& item = (*f.data)[i];
            if (f.valueSet.count(item.key) == 0 && matchesItem(item, query, filterMethod)) out.push_back(i);
        }
        return out;
    }
    if (f.targetOrder != TransferTargetOrder::Original) {
        for (const std::wstring& key : f.value) {
            auto it = f.indexByKey.find(key);
            if (it != f.indexByKey.end() && matchesItem((*f.data)[it->second], query, filterMethod)) {
                out.push_back(it->second);
            }
        }
        return out;
    }
    for (size_t i = 0; i < f.data->size(); ++i) {
        const TransferItem& item = (*f.data)[i];
        if (f.valueSet.count(item.key) != 0 && matchesItem(item, query, filterMethod)) out.push_back(i);
    }
    return out;
}

void writeChecked(const std::shared_ptr<TransferFrame>& f, int side, std::vector<std::wstring> next) {
    TransferState s = f->st.peek();
    s.checked[side] = std::move(next);
    f->st.set(s);
    if (f->onCheck[side]) f->onCheck[side](f->st.peek().checked[side]);
}

void toggleOne(const std::shared_ptr<TransferFrame>& f, int side, const std::wstring& key, bool on) {
    const TransferState s = f->st.peek();
    std::vector<std::wstring> next = s.checked[side];
    const auto it = std::find(next.begin(), next.end(), key);
    if (on && it == next.end()) next.push_back(key);
    if (!on && it != next.end()) next.erase(it);
    writeChecked(f, side, std::move(next));
}

void toggleAll(const std::shared_ptr<TransferFrame>& f, int side, bool on) {
    std::unordered_set<std::wstring> curSet(f->st.peek().checked[side].begin(), f->st.peek().checked[side].end());
    for (size_t index : f->order[side]) {
        const TransferItem& item = (*f->data)[index];
        if (item.disabled) continue;
        if (on) curSet.insert(item.key);
        else curSet.erase(item.key);
    }
    std::vector<std::wstring> next;
    next.reserve(curSet.size());
    for (const auto& k : curSet) next.push_back(k);
    writeChecked(f, side, std::move(next));
}

std::vector<std::wstring> checkedInOrder(const TransferFrame& f, int side) {
    std::vector<std::wstring> out;
    const auto& cset = f.checkedSets[side];
    if (cset.empty()) return out;
    out.reserve(std::min(f.order[side].size(), cset.size()));
    for (size_t index : f.order[side]) {
        const TransferItem& item = (*f.data)[index];
        if (!item.disabled && cset.count(item.key) != 0) out.push_back(item.key);
    }
    return out;
}

void eraseMovedFromChecked(const std::shared_ptr<TransferFrame>& f, int side, const std::vector<std::wstring>& moved) {
    std::unordered_set<std::wstring> movedSet(moved.begin(), moved.end());
    std::vector<std::wstring> keep;
    for (const auto& k : f->st.peek().checked[side]) {
        if (movedSet.count(k) == 0) keep.push_back(k);
    }
    writeChecked(f, side, std::move(keep));
}

void moveRight(const std::shared_ptr<TransferFrame>& f) {
    const std::vector<std::wstring> moved = checkedInOrder(*f, kLeft);
    if (moved.empty()) return;
    std::vector<std::wstring> next = f->value;
    next.insert(next.end(), moved.begin(), moved.end());
    if (f->targetOrder == TransferTargetOrder::Original) {
        const size_t fallback = f->data->size();
        auto idxOf = [&f, fallback](const std::wstring& k) {
            auto it = f->indexByKey.find(k);
            return it != f->indexByKey.end() ? it->second : fallback;
        };
        std::sort(next.begin(), next.end(), [&](const std::wstring& a, const std::wstring& b) {
            return idxOf(a) < idxOf(b);
        });
    } else if (f->targetOrder == TransferTargetOrder::Unshift) {
        std::rotate(next.begin(), next.end() - static_cast<std::ptrdiff_t>(moved.size()), next.end());
    }
    eraseMovedFromChecked(f, kLeft, moved);
    if (f->onChangeDetail) f->onChangeDetail(next, kRight, moved);
    if (f->onChange) f->onChange(std::move(next));
}

void moveLeft(const std::shared_ptr<TransferFrame>& f) {
    const std::vector<std::wstring> moved = checkedInOrder(*f, kRight);
    if (moved.empty()) return;
    std::unordered_set<std::wstring> movedSet(moved.begin(), moved.end());
    std::vector<std::wstring> next;
    next.reserve(f->value.size());
    for (const std::wstring& key : f->value) {
        if (movedSet.count(key) == 0) next.push_back(key);
    }
    eraseMovedFromChecked(f, kRight, moved);
    if (f->onChangeDetail) f->onChangeDetail(next, kLeft, moved);
    if (f->onChange) f->onChange(std::move(next));
}

void ensureVisible(const std::shared_ptr<TransferFrame>& f, int side) {
    TransferState s = f->st.peek();
    const int active = s.active[side];
    const float stride = f->rowHeight;
    const float filterH = f->filterable ? (Tok::number(Tk::kControlHeightSm) + Tok::number(Tk::kSpaceSm)) : 0.f;
    const float viewH = std::max(stride, f->height - kHeaderHeight - filterH - 2.f);
    const float top = static_cast<float>(active) * stride;
    const float bottom = top + stride;
    if (top < s.offset[side]) s.offset[side] = top;
    else if (bottom > s.offset[side] + viewH) s.offset[side] = bottom - viewH;
    const float maxOff = std::max(0.f, static_cast<float>(f->order[side].size()) * stride - viewH);
    s.offset[side] = std::clamp(s.offset[side], 0.f, maxOff);
    f->st.set(std::move(s));
}

void moveActive(const std::shared_ptr<TransferFrame>& f, int side, int active) {
    TransferState s = f->st.peek();
    s.active[side] = active;
    f->st.set(std::move(s));
    ensureVisible(f, side);
}

bool panelKey(const std::shared_ptr<TransferFrame>& f, int side, Event& e) {
    if (e.type != EventType::KeyDown) return false;
    const TransferState s = f->st.peek();
    const int count = static_cast<int>(f->order[side].size());
    if (count == 0) return false;
    int active = std::clamp(s.active[side], 0, count - 1);
    switch (e.vk) {
        case Key::kDown: active = std::min(active + 1, count - 1); break;
        case Key::kUp: active = std::max(active - 1, 0); break;
        case Key::kHome: active = 0; break;
        case Key::kEnd: active = count - 1; break;
        case Key::kSpace:
        case Key::kEnter: {
            const TransferItem& item = (*f->data)[f->order[side][static_cast<size_t>(active)]];
            if (!item.disabled && !e.repeat) {
                toggleOne(f, side, item.key, f->checkedSets[side].count(item.key) == 0);
            }
            e.stop();
            return true;
        }
        default: return false;
    }
    moveActive(f, side, active);
    e.stop();
    return true;
}

void emitRow(const std::shared_ptr<TransferFrame>& f, int side, size_t index, int active) {
    const TransferItem& item = (*f->data)[f->order[side][index]];
    const bool checked = f->checkedSets[side].count(item.key) != 0;
    const bool rowDisabled = f->disabled || item.disabled;

    auto vis = std::make_shared<RowVisual>();
    vis->label = item.label;
    vis->checked = checked;
    vis->active = static_cast<int>(index) == active;
    vis->disabled = rowDisabled;
    vis->customContent = static_cast<bool>(f->itemSlot);
    vis->checkedBg = Tok::color(Tk::kColorPrimarySubtle);
    vis->hoverBg = Tok::color(Tk::kColorBgHover);
    vis->activeBg = Tok::color(Tk::kColorBgActive);

    Semantics rowSem;
    rowSem.role = Role::ListItem;
    rowSem.label = item.label;
    rowSem.disabled = rowDisabled;
    rowSem.checked = checked;
    rowSem.setSize = static_cast<int32_t>(f->order[side].size());
    rowSem.posInSet = static_cast<int32_t>(index) + 1;
    if (!rowDisabled) {
        rowSem.invoke = [f, side, key = item.key, checked] { toggleOne(f, side, key, !checked); };
    }

    EmitSpec row;
    row.kind = ComponentKind::Transfer;
    row.layout = f->itemSlot ? LayoutKind::Row : LayoutKind::Leaf;
    row.visual = vis;
    row.draw = drawRow;
    row.interactionPaint = rowDisabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
    row.hitTestable = true;
    row.semantics = &rowSem;
    row.onEvent = [f, side, key = item.key, checked, rowDisabled, index](Event& e) -> bool {
        if (rowDisabled) return false;
        if (e.type == EventType::PointerDown) {
            if (e.button != 0) return false;
            moveActive(f, side, static_cast<int>(index));
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp) {
            if (e.button != 0) return false;
            if (e.insideBounds()) toggleOne(f, side, key, !checked);
            e.stop();
            return true;
        }
        return false;
    };

    Modifier rm = Modifier{}.fillMaxWidth().fixedHeight(f->rowHeight).padding(Edges{ 12.f, 0.f, 12.f, 0.f })
                        .gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center);
    applyCursor(rm, rowDisabled);
    Key(static_cast<uint64_t>(std::hash<std::wstring>{}(item.key)) + 1u, [&] {
        if (!f->itemSlot) {
            Emit(row, std::move(rm));
            return;
        }
        Emit(row, std::move(rm), [&] {
            Box(Modifier{}.fixedWidth(Tok::number(Tk::kCheckboxSize) + Tok::number(Tk::kCheckboxGap)).fixedHeight(1.f));
            f->itemSlot(item);
        });
    });
}

void emitPanel(const std::shared_ptr<TransferFrame>& f, int side) {
    const TransferState s = f->st.peek();
    const std::vector<size_t>& order = f->order[side];

    bool anyEnabled = false;
    bool allChecked = true;
    bool someChecked = false;
    size_t visibleCheckedCount = 0;
    for (size_t index : order) {
        const TransferItem& item = (*f->data)[index];
        const bool on = f->checkedSets[side].count(item.key) != 0;
        if (on) ++visibleCheckedCount;
        if (item.disabled) continue;
        anyEnabled = true;
        allChecked = allChecked && on;
        someChecked = someChecked || on;
    }

    Semantics panelSem;
    panelSem.role = Role::List;
    panelSem.label = f->title[side];
    panelSem.disabled = f->disabled;
    panelSem.focusable = !f->disabled;
    panelSem.setSize = static_cast<int32_t>(order.size());

    EmitSpec panel;
    panel.kind = ComponentKind::Transfer;
    panel.layout = LayoutKind::Column;
    panel.focusable = !f->disabled;
    panel.semantics = &panelSem;
    panel.onEvent = disabledGuard(f->disabled, [f, side](Event& e) { return panelKey(f, side, e); });
    Modifier pm = Modifier{}.fixedHeight(f->height).growWeight(1.f).minSize(kPanelMinWidth, 0.f)
                        .background(Tok::color(Tk::kColorBgCard))
                        .border(Tok::color(Tk::kColorBorderBase))
                        .radius(Tok::number(Tk::kRadiusMd))
                        .alignItems(Align::Stretch);
    applyCursor(pm, f->disabled, CursorShape::Arrow);

    Emit(panel, std::move(pm), [&] {
        Row(Modifier{}.fixedHeight(kHeaderHeight).padding(Edges{ 12.f, 0.f, 12.f, 0.f })
                .gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            CheckboxProps all;
            all.checked = anyEnabled && allChecked;
            all.indeterminate = anyEnabled && someChecked && !allChecked;
            all.disabled = f->disabled || !anyEnabled;
            all.onChange = [f, side](bool on) { toggleAll(f, side, on); };
            Checkbox(all);
            Text(TextProps{ .content = f->title[side], .color = Tk::kColorTextPrimary,
                            .maxLines = 1, .ellipsis = true },
                 Modifier{}.growWeight(1.f));
            const std::wstring count =
                std::to_wstring(visibleCheckedCount) + L" / " + std::to_wstring(order.size());
            FontSpec small = Tok::font(Tk::kFontBase);
            small.size = Tok::number(Tk::kFontSizeXs);
            small.lineHeight = 0.f;
            Text(TextProps{ .content = count, .color = Tk::kColorTextSecondary, .maxLines = 1,
                            .fontSpec = &small },
                 Modifier{});
        });

        if (f->filterable) {
            InputProps ip;
            ip.value = s.filter[side];
            ip.placeholder = f->placeholder;
            ip.size = ControlSize::Sm;
            ip.prefixIcon = L"search";
            ip.clearable = true;
            ip.disabled = f->disabled;
            ip.onChange = [f, side](std::wstring next) {
                TransferState cur = f->st.peek();
                cur.filter[side] = std::move(next);
                cur.offset[side] = 0.f;
                f->st.set(std::move(cur));
            };
            Row(Modifier{}.padding(Edges{ 12.f, 0.f, 12.f, Tok::number(Tk::kSpaceSm) }), [&] {
                Input(ip, Modifier{}.growWeight(1.f));
            });
        }

        Box(Modifier{}.fixedHeight(Tok::number(Tk::kBorderWidth)).background(Tok::color(Tk::kColorBorderLighter)));

        VirtualListProps lp;
        lp.itemCount = order.size();
        lp.itemSize = f->rowHeight;
        lp.offset = s.offset[side];
        lp.empty = f->emptySlot[side] ? f->emptySlot[side]
                                      : Slot([empty = f->emptyText] {
                                            Row(Mod().padding(16.f).justifyContent(Justify::Center), [&] {
                                                Text(TextProps{ empty, Tk::kFontBase, Tk::kColorTextPlaceholder });
                                            });
                                        });
        lp.onScroll = [f, side](float value) {
            TransferState cur = f->st.peek();
            cur.offset[side] = value;
            f->st.set(std::move(cur));
        };
        lp.onVisibleRange = [st = f->st, side](size_t first, size_t last) {
            // 仅静默记录可见范围，绝不在组合期调用 st.set 触发二次全量重组合
            TransferState& cur = st.mutate();
            cur.visible[side][0] = first;
            cur.visible[side][1] = last;
        };
        lp.item = [f, side, active = s.active[side]](size_t index) { emitRow(f, side, index, active); };
        VirtualList(lp, Modifier{}.growWeight(1.f));

        if (f->footer[side]) {
            Box(Modifier{}.fixedHeight(Tok::number(Tk::kBorderWidth)).background(Tok::color(Tk::kColorBorderLighter)));
            Row(Modifier{}.padding(Edges{ 12.f, 8.f, 12.f, 8.f }).alignItems(Align::Center), f->footer[side]);
        }
    });
}

}  // namespace

void Transfer(const TransferProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();
    const bool disabled = props.disabled || formStatus.disabled;

    auto st = UseState<TransferState>(TransferState{});
    if (!st.peek().defaultsApplied) {
        TransferState& init = st.mutate();
        init.defaultsApplied = true;
        init.checked[kLeft] = props.leftDefaultChecked;
        init.checked[kRight] = props.rightDefaultChecked;
    }
    const TransferState snapshot = st.get();

    auto frame = std::make_shared<TransferFrame>();
    frame->data = props.data ? std::make_shared<const std::vector<TransferItem>>(*props.data)
                             : std::make_shared<const std::vector<TransferItem>>();
    frame->indexByKey.reserve(frame->data->size());
    for (size_t i = 0; i < frame->data->size(); ++i) {
        frame->indexByKey.emplace((*frame->data)[i].key, i);
    }
    frame->value = props.value;
    frame->valueSet.insert(props.value.begin(), props.value.end());
    frame->title[0] = props.leftTitle.empty() ? loc.transferSourceTitle : std::wstring(props.leftTitle);
    frame->title[1] = props.rightTitle.empty() ? loc.transferTargetTitle : std::wstring(props.rightTitle);
    frame->placeholder = props.filterPlaceholder.empty() ? loc.search : std::wstring(props.filterPlaceholder);
    frame->emptyText = props.emptyText.empty() ? loc.noData : std::wstring(props.emptyText);
    frame->toRight = props.toRightText.data() != nullptr ? std::wstring(props.toRightText) : loc.transferToRight;
    frame->toLeft = props.toLeftText.data() != nullptr ? std::wstring(props.toLeftText) : loc.transferToLeft;
    frame->filterable = props.filterable;
    frame->disabled = disabled;
    frame->height = std::max(120.f, props.height);
    frame->rowHeight = props.itemSize > 0.f ? props.itemSize : Tok::number(Tk::kTableRowHeight);
    frame->targetOrder = props.targetOrder;
    frame->st = st;
    frame->onChange = props.onChange;
    frame->onChangeDetail = props.onChangeDetail;
    frame->onCheck[kLeft] = props.onLeftCheckChange;
    frame->onCheck[kRight] = props.onRightCheckChange;
    frame->itemSlot = props.itemSlot;
    frame->footer[kLeft] = props.leftFooter;
    frame->footer[kRight] = props.rightFooter;
    frame->emptySlot[kLeft] = props.leftEmpty;
    frame->emptySlot[kRight] = props.rightEmpty;

    frame->checkedSets[kLeft].insert(snapshot.checked[kLeft].begin(), snapshot.checked[kLeft].end());
    frame->checkedSets[kRight].insert(snapshot.checked[kRight].begin(), snapshot.checked[kRight].end());
    frame->order[kLeft] = buildOrder(*frame, kLeft, snapshot.filter[kLeft], props.filterMethod);
    frame->order[kRight] = buildOrder(*frame, kRight, snapshot.filter[kRight], props.filterMethod);

    const bool compactButtons = frame->toRight.empty() && frame->toLeft.empty();
    const float btnColW = compactButtons ? kButtonColumnIcon : kButtonColumnText;

    if ((m.set & kModGap) == 0) m.gapSize(Tok::number(Tk::kSpaceMd));
    if ((m.set & kModAlign) == 0) m.alignItems(Align::Stretch);

    EmitSpec root;
    root.kind = ComponentKind::Transfer;
    root.layout = LayoutKind::Row;
    Emit(root, std::move(m), [&] {
        emitPanel(frame, kLeft);
        Column(Modifier{}.fixedWidth(btnColW).gapSize(Tok::number(Tk::kSpaceSm))
                   .justifyContent(Justify::Center).alignItems(Align::Center), [&] {
            ButtonProps right;
            right.label = frame->toRight;
            right.type = ButtonType::Primary;
            right.size = ControlSize::Sm;
            right.iconName = L"chevron-right";
            right.iconRight = true;
            right.disabled = frame->disabled || checkedInOrder(*frame, kLeft).empty();
            right.onClick = [frame] { moveRight(frame); };
            Button(right, Modifier{}.fixedWidth(btnColW));

            ButtonProps left;
            left.label = frame->toLeft;
            left.type = ButtonType::Default;
            left.size = ControlSize::Sm;
            left.iconName = L"chevron-left";
            left.disabled = frame->disabled || checkedInOrder(*frame, kRight).empty();
            left.onClick = [frame] { moveLeft(frame); };
            Button(left, Modifier{}.fixedWidth(btnColW));
        });
        emitPanel(frame, kRight);
    });
}

}  // namespace el::ui
