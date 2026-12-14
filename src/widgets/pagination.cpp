// 分页组件实现：按 pagerCount 折叠页码；layout 决定各段的先后与取舍；紧凑模式只保留翻页与当前页信息。
// 增强部分：每页条数下拉、跳页输入、整块禁用、单页隐藏、实心页码与小尺寸。
#include "el/widgets/pagination.h"

#include "el/core/theme.h"
#include "el/widgets/dropdown.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

// 折叠序列里的省略号占位：真实页码从 1 起，0 不会被当成页码
constexpr int kEllipsisMark = 0;
// 页码项左右内边距；主题表未覆盖该值，按设计稿固定（见任务报告的 token 建议）
constexpr float kItemPadX = 8.f;
constexpr float kItemPadXSmall = 6.f;

// 页码项的形态参数：尺寸档、内边距、字体与实心底开关
struct PageStyle {
    float itemSize = 32.f;
    float padX = kItemPadX;
    FontSpec font;
    bool small = false;
    bool background = false;
};

// 页码项视觉：数字页与翻页图标共用同一套尺寸、圆角与配色
struct PageItemVisual : VisualBase {
    std::wstring label;     // 数字文本；翻页项留空
    std::wstring icon;      // 图标名；数字页留空
    FontSpec font;
    float iconSize = 0.f;
    float radius = 0.f;
    bool current = false;   // 当前页：主色底 + onPrimary 文字
    bool disabled = false;  // 边界置灰：只用禁用色，无 hover
    bool filled = false;    // background 形态：浅底无描边
    Color fillBg;
    Color fillHover;
    Color fillPressed;
};

// 小字号文本：主题只有一套 font.base，这里换字号并把行高交回字体自身
FontSpec smallFont(bool small) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(small ? Tk::kFontSizeXs : Tk::kFontSizeSm);
    font.lineHeight = 0.f;
    return font;
}

// 只量内容宽度：左右内边距由 Modifier 提供、布局期加回，高度由 fixedHeight 锁定
Size measurePageItem(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const PageItemVisual*>(raw);
    const float inner = v.icon.empty() ? measureText(v.label, v.font, c.maxW, false).w : v.iconSize;
    return { inner, 0.f };
}

void drawPageItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PageItemVisual*>(raw);
    const float h = (v.disabled || v.current) ? 0.f : v.hoverT;
    const float a = (v.disabled || v.current) ? 0.f : v.activeT;
    const float bw = Tok::number(Tk::kBorderWidth);

    if (v.current) {
        // 扁平主色实心当前页（移除硬边偏移黑影）
        c.fillRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorPrimary));
    } else if (v.disabled) {
        c.fillRoundRect(v.bounds, v.radius, v.fillBg.withAlpha(0.55f));
        if (!v.filled) c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderLighter), bw);
    } else if (v.filled) {
        // 实心页码：平滑混色表示悬停 / 按下，无描边
        const Color bg = v.fillBg.mix(v.fillHover, h).mix(v.fillPressed, a);
        c.fillRoundRect(v.bounds, v.radius, bg);
    } else {
        const Color bg = Tok::color(Tk::kColorBgCard)
                             .mix(Tok::color(Tk::kColorBgHover), h)
                             .mix(Tok::color(Tk::kColorBgActive), a);
        const Color edge = Tok::color(Tk::kColorBorderLight).mix(Tok::color(Tk::kColorPrimary), 0.55f * h);
        c.fillRoundRect(v.bounds, v.radius, bg);
        c.strokeRoundRect(v.bounds, v.radius, edge, bw);
    }

    const Color fg = v.current    ? Tok::color(Tk::kColorTextOnPrimary)
                     : v.disabled ? Tok::color(Tk::kColorTextDisabled)
                                  : Tok::color(Tk::kColorTextRegular).mix(Tok::color(Tk::kColorPrimary), h);
    if (v.icon.empty()) {
        FontSpec font = v.font;
        if (v.current) font.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
        paintText(c, v.label, font, v.content, fg, Align::Center, false, true);
        return;
    }
    // 图标在内容区水平垂直居中，与数字页保持同一视觉重心
    const Rect box{ v.content.x + (v.content.w - v.iconSize) * 0.5f,
                    v.content.y + (v.content.h - v.iconSize) * 0.5f, v.iconSize, v.iconSize };
    c.drawSvg(SvgRef{ v.icon.c_str() }, box, fg);
}

// 发射一个页码项；当前页与边界禁用项不进焦点链、不挂事件、不参与命中
void emitPageItem(std::wstring label, std::wstring icon, bool current, bool disabled,
                  std::function<void()> onPick, const PageStyle& style) {
    auto visual = std::make_shared<PageItemVisual>();
    visual->label = std::move(label);
    visual->icon = std::move(icon);
    visual->font = style.font;
    visual->iconSize = Tok::number(Tk::kIconSm);
    visual->radius = Tok::number(Tk::kRadiusMd);
    visual->current = current;
    visual->disabled = disabled;
    visual->filled = style.background;
    visual->fillBg = Tok::color(Tk::kColorBgHover);
    visual->fillHover = Tok::color(Tk::kColorBgActive);
    visual->fillPressed = Tok::color(Tk::kColorPrimarySubtle);

    // 固定高 + 最小宽（纯图标项即正方形），左右各留内边距
    Modifier m = Modifier{}
                     .fixedHeight(style.itemSize)
                     .minSize(style.itemSize, style.itemSize)
                     .padding(Edges{ style.padX, 0.f, style.padX, 0.f });

    Semantics btnSem;
    btnSem.role = Role::Button;
    btnSem.label = !visual->label.empty() ? visual->label
                                          : (visual->icon == Tok::text(Tk::kIconChevronLeft) ? L"上一页" : L"下一页");
    btnSem.disabled = disabled;
    btnSem.selectable = current;
    btnSem.selected = current;
    btnSem.focusable = !current && !disabled;
    if (!current && !disabled && onPick) btnSem.invoke = onPick;

    EmitSpec spec;
    spec.kind = ComponentKind::Button;
    spec.visual = visual;
    spec.measure = measurePageItem;
    spec.draw = drawPageItem;
    spec.semantics = &btnSem;

    const bool interactive = !current && !disabled;
    spec.interactionPaint = interactive ? InteractionPaintPolicy::Animated : InteractionPaintPolicy::None;
    spec.focusable = interactive;
    if (disabled) {
        spec.hitTestable = true;
        spec.onEvent = disabledGuard(true, {});
        applyCursor(m, true);
        Emit(spec, m);
        return;
    }
    if (!interactive) {
        spec.hitTestable = false;
        Emit(spec, m);
        return;
    }
    // 指针走统一点击判定，键盘补 Enter / Space（与 Button / Checkbox 同一写法）
    EventFn pointer = makeClickHandler(onPick);
    spec.onEvent = [onPick = std::move(onPick), pointer = std::move(pointer)](Event& e) -> bool {
        if (e.type == EventType::KeyDown && (e.vk == Key::kEnter || e.vk == Key::kSpace)) {
            if (onPick) onPick();
            e.stop();
            return true;
        }
        return pointer(e);
    };
    m.cursorShape(CursorShape::Hand);
    Emit(spec, m);
}

// 折叠占位："…"只占位、不可点
void emitEllipsis(const PageStyle& style) {
    const FontSpec font = style.font;
    Text(TextProps{ L"…", Tk::kFontBase, Tk::kColorTextSecondary, 1, true, false, Align::Start, &font },
         Modifier{}.padding(Edges{ style.padX, 0.f, style.padX, 0.f }));
}

// 总数文本：与翻页区的间隔由外层 Row 的 gap（space.md）提供
void emitTotal(size_t total, const PageStyle& style) {
    const std::wstring label = L"共 " + std::to_wstring(total) + L" 条";
    const FontSpec font = style.font;
    Text(TextProps{ label, Tk::kFontBase, Tk::kColorTextSecondary, 1, true, false, Align::Start, &font });
}

// 紧凑模式的当前页信息：第 X / Y 页
void emitCompactInfo(int page, int pageCount, const PageStyle& style) {
    const std::wstring label =
        L"第 " + std::to_wstring(page) + L" / " + std::to_wstring(pageCount) + L" 页";
    const FontSpec font = style.font;
    Text(TextProps{ label, Tk::kFontBase, Tk::kColorTextRegular, 1, true, false, Align::Center, &font });
}

// 页码按钮个数：规整到 5..21 的奇数（偶数补 1），与 el-plus 的 pagerCount 一致
int normalizedPagerCount(int value) {
    int count = std::clamp(value, 5, 21);
    if (count % 2 == 0) ++count;
    return count;
}

// 页码序列：首尾恒显示；中段按当前页左右展开，其余折成省略号占位（kEllipsisMark）
std::vector<int> pageSequence(int page, int pageCount, int pagerCountRaw) {
    std::vector<int> pages;
    const int pagerCount = normalizedPagerCount(pagerCountRaw);
    if (pageCount <= pagerCount) {
        for (int i = 1; i <= pageCount; ++i) pages.push_back(i);
        return pages;
    }
    const int half = (pagerCount - 4) / 2;   // 中段当前页两侧各显示的页数
    if (page <= pagerCount - 3) {
        // 前段：1..pagerCount-2 + … + N
        for (int i = 1; i <= pagerCount - 2; ++i) pages.push_back(i);
        pages.push_back(kEllipsisMark);
        pages.push_back(pageCount);
        return pages;
    }
    if (page >= pageCount - (pagerCount - 4)) {
        // 后段：1 + … + N-(pagerCount-3)..N
        pages.push_back(1);
        pages.push_back(kEllipsisMark);
        for (int i = pageCount - (pagerCount - 3); i <= pageCount; ++i) pages.push_back(i);
        return pages;
    }
    // 中段：1 + … + page-half..page+half + … + N
    pages.push_back(1);
    pages.push_back(kEllipsisMark);
    for (int i = page - half; i <= page + half; ++i) pages.push_back(i);
    pages.push_back(kEllipsisMark);
    pages.push_back(pageCount);
    return pages;
}

// 数字解析：只取十进制数字并就地封顶，长串不会溢出（下拉 key 与跳页输入共用）
int parseDigits(const std::wstring& text) {
    int value = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') continue;
        value = std::min(value * 10 + static_cast<int>(ch - L'0'), 100000);
    }
    return value;
}

// 条数变化后的页数：total 已知时按新条数重算总页数再钳制，否则沿用当前页
int pageAfterResize(size_t total, int pageSize, int page) {
    if (total == 0 || pageSize <= 0) return page;
    const int count = std::max(1, static_cast<int>((total + static_cast<size_t>(pageSize) - 1) /
                                                   static_cast<size_t>(pageSize)));
    return std::clamp(page, 1, count);
}

// 每页条数下拉：触发器是"N 条/页"文字 + 箭头，浮层复用 Dropdown
void emitPageSizeSelect(const PaginationProps& props, int page, const PageStyle& style) {
    std::vector<DropdownItem> items;
    for (int size : *props.pageSizes) {
        if (size > 0) {
            items.push_back(DropdownItem{ .key = std::to_wstring(size),
                                          .label = std::to_wstring(size) + L" 条/页" });
        }
    }
    if (items.empty()) return;

    const FontSpec font = style.font;
    const std::wstring caption = std::to_wstring(props.pageSize) + L" 条/页";
    const TokenId fg = props.disabled ? Tk::kColorTextDisabled : Tk::kColorTextRegular;
    const std::function<void(int, int)> onPageSizeChange = props.onPageSizeChange;
    const size_t total = props.total;

    DropdownProps dp;
    dp.items = &items;
    dp.placement = Placement::BelowEnd;
    dp.disabled = props.disabled;
    dp.onCommand = [onPageSizeChange, page, total](std::wstring key) {
        const int size = parseDigits(key);
        if (size <= 0 || !onPageSizeChange) return;
        onPageSizeChange(size, pageAfterResize(total, size, page));
    };

    // 触发器：与页码高度对齐的扁平描边胶囊（条数文案 + 下箭头）
    Dropdown(dp, [&] {
        Row(Modifier{}
                .fixedHeight(style.itemSize)
                .padding(Edges{ 10.f, 0.f, 8.f, 0.f })
                .gapSize(6.f)
                .alignItems(Align::Center)
                .background(Tok::color(props.disabled ? Tk::kColorBgPage : Tk::kColorBgCard))
                .border(Tok::color(props.disabled ? Tk::kColorBorderLighter : Tk::kColorBorderBase),
                        Tok::number(Tk::kBorderWidth))
                .radius(Tok::number(Tk::kRadiusMd)),
            [&] {
                Text(TextProps{ caption, Tk::kFontBase, fg, 1, true, false, Align::Start, &font });
                Icon(IconProps{ .icon = Tk::kIconChevronDown, .size = 12.f,
                                .color = props.disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary });
            });
    });
}

// 跳页：Enter 提交，空输入不动作，越界钳制到 1..pageCount
void emitJumper(const PaginationProps& props, int pageCount, State<std::wstring> text, const PageStyle& style) {
    const FontSpec font = style.font;
    const std::function<void(int)> onChange = props.onChange;

    Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
        const TokenId fg = props.disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary;
        Text(TextProps{ L"前往", Tk::kFontBase, fg, 1, true, false, Align::Start, &font });
        Input(InputProps{ .value = text.get(),
                          .disabled = props.disabled,
                          .onChange = [text](std::wstring next) { text.set(std::move(next)); },
                          .onSubmit = [text, onChange, pageCount] {
                              const int value = parseDigits(text.peek());
                              text.set(std::wstring{});
                              if (value > 0 && onChange) onChange(std::clamp(value, 1, pageCount));
                          } },
              Modifier{}.fixedWidth(56.f));
        Text(TextProps{ L"页", Tk::kFontBase, fg, 1, true, false, Align::Start, &font });
    });
}

// 页码区的动作：回调为空时仍可聚焦可点，只是不产生后续变化
std::function<void()> pageAction(std::function<void(int)> onChange, int target) {
    return [onChange, target] {
        if (onChange) onChange(target);
    };
}

// 翻页区：上一页 / 页码（或紧凑信息）/ 下一页，组内顺序跟随 layout，项间距取 pagination.item.gap
void emitPagerGroup(const PaginationProps& props, const std::vector<PaginationPart>& parts, int page,
                    int pageCount, const PageStyle& style, std::function<void(int)> onChange) {
    Row(Modifier{}.gapSize(Tok::number(Tk::kPaginationItemGap)).alignItems(Align::Center), [&] {
        for (PaginationPart part : parts) {
            if (part == PaginationPart::Prev) {
                const bool atStart = props.disabled || page <= 1;
                const std::wstring text(props.prevText);
                emitPageItem(text, text.empty() ? Tok::text(Tk::kIconChevronLeft) : std::wstring{}, false, atStart,
                             atStart ? std::function<void()>{} : pageAction(onChange, page - 1), style);
            } else if (part == PaginationPart::Next) {
                const bool atEnd = props.disabled || page >= pageCount;
                const std::wstring text(props.nextText);
                emitPageItem(text, text.empty() ? Tok::text(Tk::kIconChevronRight) : std::wstring{}, false, atEnd,
                             atEnd ? std::function<void()>{} : pageAction(onChange, page + 1), style);
            } else if (part == PaginationPart::Pager) {
                if (props.compact) {
                    emitCompactInfo(page, pageCount, style);
                    continue;
                }
                for (int target : pageSequence(page, pageCount, props.pagerCount)) {
                    if (target == kEllipsisMark) {
                        emitEllipsis(style);
                        continue;
                    }
                    const bool current = target == page;
                    emitPageItem(std::to_wstring(target), std::wstring{}, current, props.disabled,
                                 current ? std::function<void()>{} : pageAction(onChange, target), style);
                }
            }
        }
    });
}

}  // namespace

void Pagination(const PaginationProps& props, Modifier m) {
    // 折叠规则只在 1..N 上成立，先把页码与总页数归一到合法区间
    const int pageCount = std::max(1, props.pageCount);
    const int page = std::clamp(props.page, 1, pageCount);
    const std::function<void(int)> onChange = props.onChange;

    // 跳页输入框的文本：无论是否启用都申请槽位，避免结构变化导致槽位错位
    auto jumperText = UseState<std::wstring>(std::wstring{});

    if (props.hideOnSinglePage && pageCount <= 1) return;

    const bool hasSizes = props.pageSize > 0 && props.pageSizes && !props.pageSizes->empty();

    // 形态：small 降一档尺寸与字号；background 走实心页码
    PageStyle style;
    style.small = props.small;
    style.background = props.background;
    style.itemSize = Tok::number(props.small ? Tk::kControlHeightSm : Tk::kPaginationItemSize);
    style.padX = props.small ? kItemPadXSmall : kItemPadX;
    style.font = smallFont(props.small);

    // 编排：layout 非空时按它排序与取舍；否则按各段可用条件拼默认顺序
    std::vector<PaginationPart> parts;
    if (props.layout) {
        parts = *props.layout;
    } else {
        if (props.showTotal) parts.push_back(PaginationPart::Total);
        if (hasSizes) parts.push_back(PaginationPart::Sizes);
        parts.push_back(PaginationPart::Prev);
        parts.push_back(PaginationPart::Pager);
        parts.push_back(PaginationPart::Next);
        if (props.jumper) parts.push_back(PaginationPart::Jumper);
    }

    // 外层 Row 只负责各段的排布，段间留 space.md；调用方显式给过对齐 / 间距就别覆盖
    if (!(m.set & kModAlign)) m.alignItems(Align::Center);
    if (!(m.set & kModGap)) m.gapSize(Tok::number(Tk::kSpaceMd));

    Semantics groupSem;
    groupSem.role = Role::Group;
    groupSem.label = L"分页";

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Row;
    spec.semantics = &groupSem;
    Emit(spec, std::move(m), [&] {
        bool pagerDone = false;
        for (PaginationPart part : parts) {
            switch (part) {
                case PaginationPart::Total:
                    if (props.total > 0) emitTotal(props.total, style);
                    break;
                case PaginationPart::Sizes:
                    if (hasSizes) emitPageSizeSelect(props, page, style);
                    break;
                case PaginationPart::Prev:
                case PaginationPart::Pager:
                case PaginationPart::Next:
                    // 三者同属翻页区：整组只发一次，组内顺序仍按 layout
                    if (pagerDone) break;
                    pagerDone = true;
                    emitPagerGroup(props, parts, page, pageCount, style, onChange);
                    break;
                case PaginationPart::Jumper:
                    emitJumper(props, pageCount, jumperText, style);
                    break;
            }
        }
    });
}

}  // namespace el::ui
