// Descriptions / DescriptionsItem 实现：行优先铺格，边框模式用底色缝隙当单元格线。
#include "el/widgets/descriptions.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <string>
#include <utility>

namespace el::ui {
namespace {

// 主题表还没有描述列表条目，几何细节集中在这里
constexpr float kCellPadX = 12.f;   // 单元格左右内边距
constexpr float kCellPadY = 8.f;    // 单元格上下内边距
constexpr size_t kPlaceholder = static_cast<size_t>(-1);

Align toAlign(DescriptionsAlign align) {
    switch (align) {
        case DescriptionsAlign::Center: return Align::Center;
        case DescriptionsAlign::Right: return Align::End;
        default: return Align::Start;
    }
}

// 单元格外框：边框模式铺底（标签列给柔和浅底、值列铺卡片底），缝隙由父容器的线色背景透出
Modifier cellModifier(bool border, bool isLabel) {
    Modifier cell = Modifier{}.padding(Edges{ kCellPadX, kCellPadY, kCellPadX, kCellPadY });
    if (border) {
        const bool dark = Theme::current().dark();
        const Color card = Tok::color(Tk::kColorBgCard);
        const Color bg = isLabel
                             ? (dark ? Tok::color(Tk::kColorBgHover).compositeOver(card).mix(card, 0.45f)
                                     : Tok::color(Tk::kColorBgPage))
                             : card;
        cell.background(bg);
    }
    return cell;
}

}  // namespace

void DescriptionsItem(const DescriptionsItemProps& props, Modifier m, Slot content) {
    const FontSpec font = Tok::font(Tk::kFontBase);
    const bool vertical = props.direction == Orientation::Vertical;
    const float labelW = props.labelWidth >= 0.f
                             ? props.labelWidth
                             : measureText(std::wstring(props.label), font, kInfinity, false).w + kCellPadX * 2.f;

    Semantics sem;
    sem.role = Role::Text;
    sem.label = std::wstring(props.label);
    sem.value = std::wstring(props.value);
    const Align align = toAlign(props.align);

    // 水平：标签列定宽、值列吃满剩余；垂直：标签与值各占一行，两者都随列宽拉伸
    const auto emitLabel = [&] {
        if (props.label.empty()) return;
        Modifier labelMod = cellModifier(props.border, true);
        if (!vertical) labelMod.fixedWidth(labelW);
        Text(TextProps{ props.label, Tk::kFontBase, Tk::kColorTextSecondary, 0, false, true, Align::Start },
             labelMod);
    };
    const auto emitValue = [&] {
        Modifier valueMod = cellModifier(props.border, false);
        if (!vertical) valueMod.growWeight(1.f);
        if (content) {
            Column(valueMod, content);
            return;
        }
        // 值是只读展示：默认可拖选复制（05 §6），自定义内容列交给调用方决定
        TextProps valueProps;
        valueProps.content = props.value;
        valueProps.color = Tk::kColorTextRegular;
        valueProps.align = align;
        valueProps.selectable = true;
        Text(valueProps, valueMod);
    };

    EmitSpec spec;
    spec.kind = ComponentKind::Descriptions;
    spec.layout = vertical ? LayoutKind::Column : LayoutKind::Row;
    spec.semantics = &sem;
    spec.hitTestable = false;
    m.growWeight(static_cast<float>(std::max(1, props.span)));
    if (!vertical) {
        // 水平：标签列定宽、值列吃满剩余；边框模式下两格之间留一条缝当竖线
        m.alignItems(Align::Stretch);
        if (props.border) m.gapSize(Tok::number(Tk::kBorderWidth));
        else m.gapSize(Tok::number(Tk::kSpaceSm));
    }
    Emit(spec, std::move(m), [&] {
        emitLabel();
        emitValue();
    });
}

void Descriptions(const DescriptionsProps& props, Modifier m) {
    static const std::vector<DescriptionItem> kNoItems;
    const std::vector<DescriptionItem>& items = props.items ? *props.items : kNoItems;

    const int column = std::max(1, props.column);
    const bool border = props.border;
    const bool vertical = props.direction == Orientation::Vertical;
    const float line = Tok::number(Tk::kBorderWidth);
    const FontSpec font = Tok::font(Tk::kFontBase);

    // 标签列宽：Props 优先，否则按最宽标签推导，保证标签不换行
    float labelW = props.labelWidth;
    if (labelW < 0.f) {
        float widest = 0.f;
        for (const DescriptionItem& item : items) {
            widest = std::max(widest, measureText(item.label, font, kInfinity, false).w);
        }
        labelW = widest + kCellPadX * 2.f;
    }

    // 行优先铺格：跨列直接加宽本格，跨行在后续行留空位
    struct CellPlan {
        size_t index = kPlaceholder;
        int span = 1;
    };
    std::vector<std::vector<CellPlan>> rows;
    std::vector<int> pending(static_cast<size_t>(column), 0);
    size_t next = 0;
    for (;;) {
        bool holds = false;
        for (int left : pending) holds = holds || left > 0;
        if (next >= items.size() && !holds) break;

        std::vector<CellPlan> row;
        int col = 0;
        while (col < column) {
            if (pending[static_cast<size_t>(col)] > 0) {
                --pending[static_cast<size_t>(col)];
                row.push_back({ kPlaceholder, 1 });
                ++col;
                continue;
            }
            if (next >= items.size()) {
                row.push_back({ kPlaceholder, 1 });
                ++col;
                continue;
            }
            const DescriptionItem& item = items[next];
            const int span = std::clamp(item.span, 1, column - col);
            row.push_back({ next, span });
            if (item.rowspan > 1) {
                for (int c = col; c < col + span; ++c) pending[static_cast<size_t>(c)] = item.rowspan - 1;
            }
            col += span;
            ++next;
        }
        rows.push_back(std::move(row));
    }

    Semantics sem;
    sem.role = Role::Group;
    sem.label = std::wstring(props.title);

    Modifier root = std::move(m);
    root.alignItems(Align::Stretch);
    root.gapSize(Tok::number(Tk::kSpaceSm));

    EmitSpec spec;
    spec.kind = ComponentKind::Descriptions;
    spec.layout = LayoutKind::Column;
    spec.semantics = &sem;
    spec.hitTestable = false;

    Emit(spec, std::move(root), [&] {
        if (!props.title.empty() || props.extra) {
            Column(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                Row(Modifier{}.alignItems(Align::Center).gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                    FontSpec titleFont = font;
                    titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
                    Text(TextProps{ props.title, Tk::kFontBase, Tk::kColorTextPrimary, 1, true, false, Align::Start,
                                    &titleFont },
                         Modifier{}.growWeight(1.f));
                    if (props.extra) props.extra();
                });
                Box(Modifier{}.fixedHeight(line).background(Tok::color(Tk::kColorBorderLight)));
            });
        }

        if (items.empty()) {
            Text(TextProps{ locale().noData, Tk::kFontBase, Tk::kColorTextPlaceholder },
                 Modifier{}.padding(Edges{ 0.f, kCellPadY, 0.f, kCellPadY }));
            return;
        }

        // 边框模式：圆角外框裁剪 + 线色底 + 1px 缝隙自然形成单元格线
        Modifier grid;
        grid.alignItems(Align::Stretch);
        if (border) {
            grid.padding(Edges{ line, line, line, line })
                .gapSize(line)
                .background(Tok::color(Tk::kColorBorderLight))
                .radius(Tok::number(Tk::kRadiusMd))
                .clipContent(true);
        }
        Column(grid, [&] {
            const float rowGap = border ? line : 0.f;
            for (size_t r = 0; r < rows.size(); ++r) {
                Row(Modifier{}.alignItems(Align::Stretch).gapSize(rowGap), [&] {
                    const std::vector<CellPlan>& row = rows[r];
                    size_t slotIndex = 0;
                    for (const CellPlan& cell : row) {
                        if (cell.index == kPlaceholder) {
                            Modifier empty = Modifier{}.growWeight(static_cast<float>(cell.span));
                            const uint64_t key =
                                (static_cast<uint64_t>(r) << 32) | static_cast<uint64_t>(slotIndex++);
                            Key(key + 1, [&] {
                                if (border) Box(empty.background(Tok::color(Tk::kColorBgCard)));
                                else Box(empty);
                            });
                            continue;
                        }
                        const DescriptionItem& item = items[cell.index];
                        DescriptionsItemProps ip;
                        ip.label = item.label;
                        ip.value = item.value;
                        ip.span = cell.span;
                        ip.border = border;
                        ip.direction = props.direction;
                        ip.labelWidth = vertical ? -1.f : (item.labelWidth >= 0.f ? item.labelWidth : labelW);
                        ip.align = item.align;
                        const size_t index = cell.index;
                        const uint64_t key = (static_cast<uint64_t>(r) << 32) | static_cast<uint64_t>(slotIndex++);
                        Key(key + 1, [&] {
                            if (props.render) {
                                auto render = props.render;
                                DescriptionsItem(ip, Modifier{}, [&, index] { render(index); });
                            } else {
                                DescriptionsItem(ip, Modifier{});
                            }
                        });
                    }
                });
            }
        });
    });
}

}  // namespace el::ui
