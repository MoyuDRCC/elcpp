// 日期选择与独立日期面板实现：PickerTrigger + 覆盖层与独立面板共享 DatePickerPanel / DatePicker。
#include "el/widgets/date_picker.h"

#include "date_model.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/widgets/button.h"
#include "el/widgets/calendar.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace el::ui {
namespace detail {
namespace {

struct TriggerVisual : VisualBase {
    std::wstring text;
    std::wstring icon;
    FontSpec font;
    bool placeholder = false;
    bool open = false;
    bool disabled = false;
    bool clearable = false;
    bool hasValue = false;
    bool invalid = false;
    float padX = 0.f;
    float iconSize = 0.f;
    float gap = 0.f;
    float radius = 0.f;
    float height = 0.f;
};

Rect triggerIconBox(const Rect& bounds, float padX, float iconSize) {
    return Rect{ bounds.right() - padX - iconSize, bounds.y + (bounds.h - iconSize) * 0.5f, iconSize, iconSize };
}

Size measureTrigger(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TriggerVisual*>(raw);
    const float textW = measureText(v.text, v.font, kInfinity, false).w;
    return { textW + v.padX * 2.f + v.gap + v.iconSize, v.height };
}

void drawTrigger(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TriggerVisual*>(raw);
    const bool disabled = v.disabled;
    const bool hovered = !disabled && (v.state & kHover) != 0;
    const bool accent = !disabled && (((v.state & kFocus) != 0) || v.open);
    const bool dark = Theme::current().dark();
    const float radius = v.radius;

    const Color bgPage = Tok::color(Tk::kColorBgPage);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    const Color bg = disabled ? bgPage : (dark && !accent ? bgPage.mix(bgCard, 0.35f) : bgCard);
    const Color danger = Tok::color(Tk::kColorDanger);
    const Color ringColor = v.invalid ? danger : Tok::color(Tk::kColorBorderFocus);
    if (accent) {
        c.strokeRoundRect(v.bounds.inset(-1.5f), radius + 1.5f,
                          ringColor.withAlpha(dark ? 0.24f : 0.14f), 2.5f);
    }
    c.fillRoundRect(v.bounds, radius, bg);

    const Color base = Tok::color(Tk::kColorBorderBase);
    const Color hoverBorder = dark ? base.mix(Color(0xFFFFFFFFu), 0.16f) : base.mix(Color(0xFF000000u), 0.16f);
    const Color border = disabled ? Tok::color(Tk::kColorBorderLight)
                                  : (v.invalid ? danger : (accent ? Tok::color(Tk::kColorBorderFocus) : (hovered ? hoverBorder : base)));
    c.strokeRoundRect(v.bounds, radius, border,
                      (accent || v.invalid) ? Tok::number(Tk::kInputBorderWidthFocus)
                                            : Tok::number(Tk::kInputBorderWidth));

    const Rect iconBox = triggerIconBox(v.bounds, v.padX, v.iconSize);
    const bool showClear = !disabled && hovered && v.clearable && v.hasValue;
    c.drawSvg(SvgRef{ showClear ? L"x-circle" : v.icon.c_str() }, iconBox,
              Tok::color(disabled ? Tk::kColorTextDisabled
                                  : (showClear ? Tk::kColorTextRegular : Tk::kColorTextSecondary)));

    const float textX = v.bounds.x + v.padX;
    const Rect textRect{ textX, v.bounds.y, std::max(0.f, iconBox.x - v.gap - textX), v.bounds.h };
    Color fg = Tok::color(Tk::kColorTextPrimary);
    if (disabled) fg = Tok::color(Tk::kColorTextDisabled);
    else if (v.placeholder) fg = Tok::color(Tk::kColorTextPlaceholder);
    paintText(c, v.text, v.font, textRect, fg, Align::Start, false, true);
}

}  // namespace

NodeRef PickerTrigger(const PickerTriggerProps& props, Modifier m) {
    auto v = std::make_shared<TriggerVisual>();
    v->text = props.text;
    v->icon = props.icon;
    v->placeholder = props.placeholder;
    v->open = props.open;
    v->disabled = props.disabled;
    v->clearable = props.clearable;
    v->hasValue = props.hasValue;
    v->invalid = UseContext<FormItemStatus>().invalid;
    v->font = Tok::font(Tk::kFontBase);
    v->radius = Tok::number(Tk::kInputRadius);
    v->gap = Tok::number(Tk::kSpaceXs);
    switch (props.size) {
        case ControlSize::Sm:
            v->height = Tok::number(Tk::kControlHeightSm);
            v->padX = Tok::number(Tk::kControlPaddingXSm);
            v->iconSize = 13.f;
            v->font.size = Tok::number(Tk::kFontSizeXs);
            break;
        case ControlSize::Lg:
            v->height = Tok::number(Tk::kControlHeightLg);
            v->padX = Tok::number(Tk::kControlPaddingXLg);
            v->iconSize = 15.f;
            v->font.size = Tok::number(Tk::kFontSizeBase) + 1.f;
            break;
        default:
            v->height = Tok::number(Tk::kInputHeight);
            v->padX = Tok::number(Tk::kInputPaddingX);
            v->iconSize = 14.f;
            break;
    }

    const float padX = v->padX;
    const float iconSize = v->iconSize;
    const bool clearHit = props.clearable && props.hasValue && !props.disabled;
    std::function<bool(Event&)> inner = props.onEvent;
    std::function<void()> onClear = props.onClear;
    std::function<void()> onFocus = props.onFocus;
    std::function<void()> onBlur = props.onBlur;
    EventFn handler = [inner, onClear, onFocus, onBlur, clearHit, padX, iconSize](Event& e) -> bool {
        if (e.type == EventType::FocusIn) {
            if (onFocus) onFocus();
            return false;
        }
        if (e.type == EventType::FocusOut) {
            if (onBlur) onBlur();
            return false;
        }
        if (clearHit && e.type == EventType::PointerDown && e.button == 0 &&
            triggerIconBox(e.bounds, padX, iconSize).inset(-4.f).contains(e.windowPos)) {
            if (onClear) onClear();
            e.stop();
            return true;
        }
        return inner ? inner(e) : false;
    };

    Semantics sem;
    sem.role = Role::ComboBox;
    sem.value = props.placeholder ? std::wstring() : v->text;
    sem.label = props.placeholder ? v->text : std::wstring();
    sem.expandable = true;
    sem.expanded = props.open;
    sem.disabled = props.disabled;
    sem.focusable = !props.disabled;
    sem.mergeDescendants = true;

    EmitSpec spec;
    spec.kind = props.kind;
    spec.visual = v;
    spec.measure = measureTrigger;
    spec.draw = drawTrigger;
    spec.interactionPaint = props.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
    spec.focusable = !props.disabled;
    spec.customFocusRing = true;
    spec.semantics = &sem;
    spec.onEvent = disabledGuard(props.disabled, std::move(handler));
    if (!(m.set & kModCursor)) {
        m.cursorShape(props.disabled ? CursorShape::NotAllowed : CursorShape::Hand);
    }
    return Emit(spec, m);
}

}  // namespace detail

namespace {

constexpr float kCalendarWidth = 248.f;
constexpr float kShortcutsWidth = 96.f;

bool isRangeType(DatePickerType t) {
    return t == DatePickerType::DateRange || t == DatePickerType::MonthRange ||
           t == DatePickerType::YearRange || t == DatePickerType::QuarterRange;
}

bool isMultiType(DatePickerType t) {
    return t == DatePickerType::Dates || t == DatePickerType::Months ||
           t == DatePickerType::Years || t == DatePickerType::Quarters;
}

int defaultViewForType(DatePickerType t) {
    if (t == DatePickerType::Month || t == DatePickerType::Months || t == DatePickerType::MonthRange) return 1;
    if (t == DatePickerType::Year || t == DatePickerType::Years || t == DatePickerType::YearRange) return 2;
    if (t == DatePickerType::Quarter || t == DatePickerType::Quarters || t == DatePickerType::QuarterRange) return 3;
    return 0;
}

std::wstring effectiveFormat(DatePickerType t, std::wstring_view fmt) {
    if (fmt != L"yyyy-MM-dd") return std::wstring(fmt);
    switch (t) {
        case DatePickerType::Week: return L"yyyy 第 WW 周";
        case DatePickerType::Month:
        case DatePickerType::Months:
        case DatePickerType::MonthRange: return L"yyyy-MM";
        case DatePickerType::Year:
        case DatePickerType::Years:
        case DatePickerType::YearRange: return L"yyyy";
        case DatePickerType::Quarter:
        case DatePickerType::Quarters:
        case DatePickerType::QuarterRange: return L"yyyy-QQ";
        default: return L"yyyy-MM-dd";
    }
}

int comparePeriod(DatePickerType t, const Date& a, const Date& b) {
    if (t == DatePickerType::Year || t == DatePickerType::Years || t == DatePickerType::YearRange) {
        return a.year == b.year ? 0 : (a.year < b.year ? -1 : 1);
    }
    if (t == DatePickerType::Month || t == DatePickerType::Months || t == DatePickerType::MonthRange) {
        if (a.year != b.year) return a.year < b.year ? -1 : 1;
        return a.month == b.month ? 0 : (a.month < b.month ? -1 : 1);
    }
    if (t == DatePickerType::Quarter || t == DatePickerType::Quarters || t == DatePickerType::QuarterRange) {
        const int qa = a.year * 4 + quarterOf(a.month);
        const int qb = b.year * 4 + quarterOf(b.month);
        return qa == qb ? 0 : (qa < qb ? -1 : 1);
    }
    return compareDate(a, b);
}

bool samePeriod(DatePickerType t, const Date& a, const Date& b) {
    return a.set && b.set && comparePeriod(t, a, b) == 0;
}

struct DatePickerState {
    bool open = false;
    bool initialized = false;
    int viewYear = 1970;
    int viewMonth = 1;
    int rightYear = 1970;
    int rightMonth = 2;
    int view = 0;       // 0 日 / 1 月 / 2 年 / 3 季度
    Date cursor{};
    Date hover{};
    Date pending{};
};

struct DateCtx {
    DatePickerType type = DatePickerType::Date;
    bool range = false;
    bool multi = false;
    bool disabled = false;
    bool readonly = false;
    bool hasValue = false;
    bool clearable = false;
    bool showToday = true;
    bool unlinkPanels = false;
    bool singlePanel = false;
    bool isInlinePanel = false;
    Date value{};
    Date endValue{};
    Date defaultValue{};
    std::vector<Date> values;
    std::wstring format;
    std::wstring separator;
    std::wstring placeholder;
    std::wstring startPlaceholder;
    std::wstring endPlaceholder;
    std::function<bool(const Date&)> disabledDate;
    const std::vector<DateShortcut>* shortcuts = nullptr;
    std::function<std::wstring(const Date&)> formatter;
    Slot dateCell;
    std::function<void(const Date&)> onChange;
    std::function<void(std::vector<Date>)> onChangeMulti;
    std::function<void(const Date&, const Date&)> onChangeRange;
    std::function<void(bool)> onVisibleChange;
    std::function<void()> onClear;
    std::function<void()> onBlur;
    std::function<void(const Date&, const Date&)> onCalendarChange;
    std::function<void(int year, int month, int view)> onPanelChange;
};

Date anchorDate(const DateCtx& ctx) {
    if (ctx.value.set) return ctx.value;
    if (ctx.multi && !ctx.values.empty() && ctx.values.front().set) return ctx.values.front();
    if (ctx.defaultValue.set) return ctx.defaultValue;
    if (ctx.value.year != 1970 || ctx.value.month != 1) {
        return makeDate(ctx.value.year, ctx.value.month, std::clamp(ctx.value.day, 1, 28));
    }
    return todayDate();
}

void syncRightPanel(const DateCtx& ctx, DatePickerState& s) {
    if (ctx.unlinkPanels) return;
    if (ctx.type == DatePickerType::YearRange) {
        s.rightYear = std::min(9999, s.viewYear + 10);
        s.rightMonth = 1;
    } else if (ctx.type == DatePickerType::MonthRange || ctx.type == DatePickerType::QuarterRange) {
        s.rightYear = std::min(9999, s.viewYear + 1);
        s.rightMonth = 1;
    } else {
        const Date next = addMonths(makeDate(s.viewYear, s.viewMonth, 1), 1);
        s.rightYear = next.year;
        s.rightMonth = next.month;
    }
}

void setOpen(const DateCtx& ctx, State<DatePickerState> st, bool open) {
    if (open && (ctx.disabled || ctx.readonly)) return;
    DatePickerState s = st.peek();
    if (s.open == open) return;
    s.open = open;
    s.view = defaultViewForType(ctx.type);
    s.hover = Date{};
    s.pending = Date{};
    if (open) {
        const Date anchor = anchorDate(ctx);
        s.viewYear = anchor.year;
        s.viewMonth = anchor.month;
        s.cursor = anchor;
        syncRightPanel(ctx, s);
    }
    st.set(s);
    if (ctx.onVisibleChange) ctx.onVisibleChange(open);
    if (!open && ctx.onBlur) ctx.onBlur();
}

void pickDate(const DateCtx& ctx, State<DatePickerState> st, const Date& rawDate) {
    if (ctx.disabled || ctx.readonly) return;
    const Date date = (ctx.type == DatePickerType::Week)
                          ? [&] {
                                Date mon{}, sun{};
                                weekBounds(rawDate, &mon, &sun);
                                return mon;
                            }()
                          : rawDate;
    if (ctx.disabledDate && ctx.disabledDate(date)) return;

    if (ctx.multi) {
        std::vector<Date> next = ctx.values;
        auto it = std::find_if(next.begin(), next.end(),
                               [&](const Date& x) { return samePeriod(ctx.type, x, date); });
        if (it != next.end()) next.erase(it);
        else next.push_back(date);
        if (ctx.onChangeMulti) ctx.onChangeMulti(std::move(next));
        return;
    }

    if (!ctx.range) {
        if (ctx.isInlinePanel) {
            DatePickerState s = st.peek();
            s.cursor = date;
            s.viewYear = date.year;
            s.viewMonth = date.month;
            st.set(s);
        }
        if (ctx.onChange) ctx.onChange(date);
        if (!ctx.isInlinePanel) setOpen(ctx, st, false);
        return;
    }

    DatePickerState s = st.peek();
    if (!s.pending.set) {
        s.pending = date;
        s.hover = Date{};
        s.cursor = date;
        st.set(s);
        if (ctx.onCalendarChange) ctx.onCalendarChange(date, Date{});
        return;
    }
    Date start = s.pending;
    Date end = date;
    if (comparePeriod(ctx.type, start, end) > 0) std::swap(start, end);
    if (ctx.isInlinePanel) {
        s.pending = Date{};
        s.hover = Date{};
        s.cursor = end;
        st.set(s);
    }
    if (ctx.onCalendarChange) ctx.onCalendarChange(start, end);
    if (ctx.onChangeRange) ctx.onChangeRange(start, end);
    if (!ctx.isInlinePanel) setOpen(ctx, st, false);
}

void pickShortcut(const DateCtx& ctx, State<DatePickerState> st, const Date& value, const Date& endValue) {
    if (ctx.disabled || ctx.readonly) return;
    if (!ctx.range) {
        if (ctx.disabledDate && ctx.disabledDate(value)) return;
        if (ctx.onChange) ctx.onChange(value);
        if (!ctx.isInlinePanel) setOpen(ctx, st, false);
        return;
    }
    Date start = value;
    Date end = endValue.set ? endValue : value;
    if (comparePeriod(ctx.type, start, end) > 0) std::swap(start, end);
    if (ctx.disabledDate && (ctx.disabledDate(start) || ctx.disabledDate(end))) return;
    if (ctx.onChangeRange) ctx.onChangeRange(start, end);
    if (!ctx.isInlinePanel) setOpen(ctx, st, false);
}

DatePanelProps buildPanelProps(const DateCtx& ctx, State<DatePickerState> st, bool isRightPane) {
    DatePanelProps p;
    p.range = ctx.range;
    p.mode = ctx.type;
    p.disabled = ctx.disabled;
    p.disabledDate = ctx.disabledDate;
    p.formatter = ctx.formatter;
    p.dateCell = ctx.dateCell;
    p.multiSelected = ctx.multi ? &ctx.values : nullptr;
    p.onPick = [ctx, st](const Date& date) { pickDate(ctx, st, date); };
    p.onHover = [st](const Date& date) {
        DatePickerState s = st.peek();
        if (s.hover.set == date.set && (!date.set || sameDate(s.hover, date))) return;
        s.hover = date;
        st.set(s);
    };
    p.onCursor = [ctx, st, isRightPane](const Date& date) {
        DatePickerState s = st.peek();
        s.cursor = date;
        if (!isRightPane || !ctx.unlinkPanels) {
            s.viewYear = date.year;
            s.viewMonth = date.month;
            syncRightPanel(ctx, s);
        } else {
            s.rightYear = date.year;
            s.rightMonth = date.month;
        }
        st.set(s);
    };
    p.onMonthDelta = [ctx, st, isRightPane](int delta) {
        DatePickerState s = st.peek();
        if (!isRightPane || !ctx.unlinkPanels) {
            const Date next = addMonths(makeDate(s.viewYear, s.viewMonth, 1), delta);
            s.viewYear = std::clamp(next.year, 1, 9999);
            s.viewMonth = next.month;
            syncRightPanel(ctx, s);
        } else {
            const Date next = addMonths(makeDate(s.rightYear, s.rightMonth, 1), delta);
            s.rightYear = std::clamp(next.year, 1, 9999);
            s.rightMonth = next.month;
        }
        st.set(s);
        if (ctx.onPanelChange) ctx.onPanelChange(s.viewYear, s.viewMonth, s.view);
    };
    p.onYearDelta = [ctx, st, isRightPane](int delta) {
        DatePickerState s = st.peek();
        if (!isRightPane || !ctx.unlinkPanels) {
            s.viewYear = std::clamp(s.viewYear + delta, 1, 9999);
            syncRightPanel(ctx, s);
        } else {
            s.rightYear = std::clamp(s.rightYear + delta, 1, 9999);
        }
        st.set(s);
        if (ctx.onPanelChange) ctx.onPanelChange(s.viewYear, s.viewMonth, s.view);
    };
    if (!isRightPane || ctx.unlinkPanels) {
        p.onJump = [ctx, st, isRightPane](int year, int month) {
            DatePickerState s = st.peek();
            if (!isRightPane) {
                s.viewYear = year;
                s.viewMonth = month;
                s.view = defaultViewForType(ctx.type);
                syncRightPanel(ctx, s);
            } else {
                s.rightYear = year;
                s.rightMonth = month;
            }
            st.set(s);
            if (ctx.onPanelChange) ctx.onPanelChange(s.viewYear, s.viewMonth, s.view);
        };
        if (!isRightPane) {
            p.onView = [ctx, st](int view) {
                DatePickerState s = st.peek();
                s.view = view;
                st.set(s);
                if (ctx.onPanelChange) ctx.onPanelChange(s.viewYear, s.viewMonth, s.view);
            };
        }
    }
    p.onToday = [ctx, st] {
        const Date t = todayDate();
        DatePickerState s = st.peek();
        s.viewYear = t.year;
        s.viewMonth = t.month;
        s.cursor = t;
        syncRightPanel(ctx, s);
        st.set(s);
        pickDate(ctx, st, t);
    };
    return p;
}

void emitShortcuts(const DateCtx& ctx, State<DatePickerState> st) {
    Column(Modifier{}.fixedWidth(kShortcutsWidth).gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        for (const DateShortcut& shortcut : *ctx.shortcuts) {
            Button(ButtonProps{ .label = shortcut.label,
                                .type = ButtonType::Text,
                                .size = ControlSize::Sm,
                                .disabled = ctx.disabled,
                                .onClick = [ctx, st, value = shortcut.value, end = shortcut.endValue] {
                                    pickShortcut(ctx, st, value, end);
                                } });
        }
    });
}

void emitDatePanelBody(const DateCtx& ctx, State<DatePickerState> st, const DatePickerState& state) {
    const auto& text = dateText();
    Date start = ctx.value;
    Date end = ctx.endValue;
    if (ctx.range && state.pending.set) {
        start = state.pending;
        end = state.hover.set ? state.hover : Date{};
    }
    if (start.set && end.set && comparePeriod(ctx.type, start, end) > 0) std::swap(start, end);

    const bool dual = ctx.range && !ctx.singlePanel;
    const float bodyGap = Tok::number(Tk::kSpaceLg);
    const bool hasShortcuts = ctx.shortcuts && !ctx.shortcuts->empty();
    const float contentW = (hasShortcuts ? (kShortcutsWidth + bodyGap) : 0.f) +
                           (dual ? (kCalendarWidth * 2.f + bodyGap) : kCalendarWidth);
    const int activeView = defaultViewForType(ctx.type);
    const bool showTodayBtn = ctx.showToday && activeView == 0;
    const bool showFooter = showTodayBtn || (ctx.clearable && !ctx.isInlinePanel);

    DatePanelProps left = buildPanelProps(ctx, st, false);
    left.year = state.viewYear;
    left.month = state.viewMonth;
    left.view = state.view;
    left.selected = start;
    left.endSelected = end;
    left.cursor = state.cursor;
    left.hover = state.hover;

    Row(Modifier{}.gapSize(bodyGap).alignItems(Align::Start), [&] {
        if (hasShortcuts) emitShortcuts(ctx, st);
        DatePanel(left);
        if (!dual) return;
        DatePanelProps right = buildPanelProps(ctx, st, true);
        right.year = state.rightYear;
        right.month = state.rightMonth;
        right.view = activeView;
        right.selected = start;
        right.endSelected = end;
        right.cursor = state.cursor;
        right.hover = state.hover;
        DatePanel(right);
    });
    if (showFooter) {
        Box(Modifier{}.fixedWidth(contentW).fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));
        Row(Modifier{}.fixedWidth(contentW).justifyContent(Justify::SpaceBetween).alignItems(Align::Center), [&] {
            if (showTodayBtn) {
                Button(ButtonProps{ .label = text.today,
                                    .type = ButtonType::Text,
                                    .size = ControlSize::Sm,
                                    .disabled = ctx.disabled,
                                    .onClick = left.onToday });
            } else {
                Box(Modifier{}.fixedWidth(1.f).fixedHeight(1.f));
            }
            if (ctx.clearable && !ctx.isInlinePanel) {
                Button(ButtonProps{ .label = text.clear,
                                    .type = ButtonType::Text,
                                    .size = ControlSize::Sm,
                                    .disabled = ctx.disabled,
                                    .onClick = [ctx, st] {
                                        setOpen(ctx, st, false);
                                        if (ctx.multi) {
                                            if (ctx.onChangeMulti) ctx.onChangeMulti({});
                                        } else if (ctx.range) {
                                            if (ctx.onChangeRange) ctx.onChangeRange(Date{}, Date{});
                                        } else if (ctx.onChange) {
                                            ctx.onChange(Date{});
                                        }
                                        if (ctx.onClear) ctx.onClear();
                                    } });
            }
        });
    }
}

}  // namespace

void DatePicker(const DatePickerProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);
    const DatePickerType effType =
        (props.range && props.type == DatePickerType::Date) ? DatePickerType::DateRange : props.type;

    State<DatePickerState> st = UseState<DatePickerState>(DatePickerState{});
    DatePickerState state = st.get();
    if ((disabled || props.readonly) && state.open) {
        state.open = false;
        state.hover = Date{};
        state.pending = Date{};
        st.mutate() = state;
    }

    const auto& text = dateText();

    DateCtx ctx;
    ctx.type = effType;
    ctx.range = props.range || isRangeType(effType);
    ctx.multi = isMultiType(effType);
    ctx.disabled = disabled;
    ctx.readonly = props.readonly;
    ctx.clearable = props.clearable && !disabled && !props.readonly;
    ctx.showToday = props.showToday;
    ctx.unlinkPanels = props.unlinkPanels;
    ctx.singlePanel = props.singlePanel;
    ctx.value = props.value;
    ctx.endValue = props.endValue;
    ctx.defaultValue = props.defaultValue;
    if (props.values) ctx.values = *props.values;
    ctx.hasValue = ctx.multi ? !ctx.values.empty()
                             : (ctx.range ? (props.value.set || props.endValue.set) : props.value.set);
    ctx.format = effectiveFormat(effType, props.format);
    ctx.separator = props.rangeSeparator.empty() ? text.rangeSeparator : std::wstring(props.rangeSeparator);
    ctx.placeholder = props.placeholder.empty() ? text.placeholder : std::wstring(props.placeholder);
    ctx.startPlaceholder =
        props.startPlaceholder.empty() ? text.startPlaceholder : std::wstring(props.startPlaceholder);
    ctx.endPlaceholder = props.endPlaceholder.empty() ? text.endPlaceholder : std::wstring(props.endPlaceholder);
    ctx.disabledDate = props.disabledDate;
    ctx.shortcuts = props.shortcuts;
    ctx.formatter = props.formatter;
    ctx.dateCell = props.dateCell;
    ctx.onChange = props.onChange;
    ctx.onChangeMulti = props.onChangeMulti;
    ctx.onChangeRange = props.onChangeRange;
    ctx.onVisibleChange = props.onVisibleChange;
    ctx.onClear = props.onClear;
    ctx.onBlur = [userBlur = props.onBlur, formBlur = formStatus.onBlur] {
        if (userBlur) userBlur();
        if (formBlur) formBlur();
    };
    ctx.onCalendarChange = props.onCalendarChange;
    ctx.onPanelChange = props.onPanelChange;

    std::wstring triggerText;
    bool placeholder = true;
    if (ctx.multi) {
        if (ctx.values.empty()) {
            triggerText = ctx.placeholder;
        } else {
            for (size_t i = 0; i < ctx.values.size(); ++i) {
                if (i > 0) triggerText += L", ";
                triggerText += formatDate(ctx.values[i], ctx.format);
            }
            placeholder = false;
        }
    } else if (ctx.range) {
        const std::wstring head = props.value.set ? formatDate(props.value, ctx.format) : ctx.startPlaceholder;
        const std::wstring tail = props.endValue.set ? formatDate(props.endValue, ctx.format) : ctx.endPlaceholder;
        triggerText = head + ctx.separator + tail;
        placeholder = !props.value.set && !props.endValue.set;
    } else {
        triggerText = props.value.set ? formatDate(props.value, ctx.format) : ctx.placeholder;
        placeholder = !props.value.set;
    }

    const std::function<void()> clear = [ctx, st] {
        if (ctx.multi) {
            if (ctx.onChangeMulti) ctx.onChangeMulti({});
        } else if (ctx.range) {
            if (ctx.onChangeRange) ctx.onChangeRange(Date{}, Date{});
        } else if (ctx.onChange) {
            ctx.onChange(Date{});
        }
        if (ctx.onClear) ctx.onClear();
        setOpen(ctx, st, false);
    };

    EventFn click = makeClickHandler([ctx, st] {
        if (ctx.readonly || ctx.disabled) return;
        setOpen(ctx, st, !st.peek().open);
    });

    detail::PickerTriggerProps trigger;
    trigger.kind = ComponentKind::DatePicker;
    trigger.text = triggerText;
    trigger.icon = L"calendar";
    trigger.placeholder = placeholder;
    trigger.open = state.open;
    trigger.disabled = disabled;
    trigger.clearable = ctx.clearable;
    trigger.hasValue = ctx.hasValue;
    trigger.size = effSize;
    trigger.onClear = clear;
    trigger.onFocus = props.onFocus;
    trigger.onBlur = [ctx, st] {
        if (!st.peek().open && ctx.onBlur) ctx.onBlur();
    };
    trigger.onEvent = [ctx, st, click](Event& e) -> bool {
        if (e.type != EventType::KeyDown) return click(e);
        if (!st.peek().open) {
            if (e.vk == Key::kEnter || e.vk == Key::kSpace || e.vk == Key::kDown) {
                if (ctx.readonly || ctx.disabled) return false;
                setOpen(ctx, st, true);
                e.stop();
                return true;
            }
            return false;
        }
        if (e.vk == Key::kEscape) {
            setOpen(ctx, st, false);
            e.stop();
            return true;
        }
        DatePickerState s = st.peek();
        DatePanelProps keys = buildPanelProps(ctx, st, false);
        keys.year = s.viewYear;
        keys.month = s.viewMonth;
        keys.view = s.view;
        keys.cursor = s.cursor;
        return DatePanelKey(keys, e);
    };

    NodeRef anchor;
    SemanticsOverride trigSem = SemanticsOf(Role::ComboBox)
                                    .label(ctx.range ? ctx.startPlaceholder : ctx.placeholder)
                                    .value(placeholder ? std::wstring{} : triggerText)
                                    .disabled(disabled)
                                    .focusable(!disabled)
                                    .expanded(state.open);
    if (!disabled && !ctx.readonly) {
        trigSem.toggleExpand([ctx, st] { setOpen(ctx, st, !st.peek().open); });
    }
    WithSemantics(trigSem, [&] { anchor = detail::PickerTrigger(trigger, std::move(m)); });

    PresenceSpec dropSpec;
    dropSpec.enterMs = 175;
    dropSpec.exitMs = 110;
    dropSpec.useSpringEnter = true;
    dropSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(state.open, dropSpec);
    if (!ps.mounted) return;

    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = detail::elevatedSurfaceColor();
    surf->border = Tok::color(Tk::kColorBorderBase);

    EmitSpec panel;
    panel.kind = ComponentKind::DatePicker;
    panel.layout = LayoutKind::Column;
    panel.visual = surf;
    panel.draw = detail::drawSurface;
    panel.inert = !state.open;
    panel.hitTestable = state.open;

    Modifier panelMod;
    panelMod.padding(Tok::number(Tk::kSpaceMd)).gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start);
    applyPresenceMotion(panelMod, ps, Placement::BelowStart, 6.f, 0.97f);

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.placement = Placement::BelowStart;
    os.anchor = anchor.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = state.open;
    os.onDismiss = state.open ? std::function<void()>([ctx, st] { setOpen(ctx, st, false); })
                              : std::function<void()>{};

    EmitOverlay(os, panel, panelMod, [&] { emitDatePanelBody(ctx, st, state); });
}

void DatePickerPanel(const DatePickerPanelProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const DatePickerType effType =
        (props.range && props.type == DatePickerType::Date) ? DatePickerType::DateRange : props.type;

    State<DatePickerState> st = UseState<DatePickerState>(DatePickerState{});
    DatePickerState state = st.get();

    DateCtx ctx;
    ctx.type = effType;
    ctx.range = props.range || isRangeType(effType);
    ctx.multi = isMultiType(effType);
    ctx.disabled = disabled;
    ctx.clearable = props.clearable && !disabled;
    ctx.showToday = props.showToday;
    ctx.unlinkPanels = props.unlinkPanels;
    ctx.isInlinePanel = true;
    ctx.value = props.value;
    ctx.endValue = props.endValue;
    ctx.defaultValue = props.defaultValue;
    if (props.values) ctx.values = *props.values;
    ctx.disabledDate = props.disabledDate;
    ctx.shortcuts = props.shortcuts;
    ctx.formatter = props.formatter;
    ctx.dateCell = props.dateCell;
    ctx.onChange = props.onChange;
    ctx.onChangeMulti = props.onChangeMulti;
    ctx.onChangeRange = props.onChangeRange;
    ctx.onPanelChange = props.onPanelChange;

    if (!state.initialized) {
        const Date anchor = anchorDate(ctx);
        state.initialized = true;
        state.open = true;
        state.viewYear = anchor.year;
        state.viewMonth = anchor.month;
        state.view = defaultViewForType(effType);
        state.cursor = anchor;
        syncRightPanel(ctx, state);
        st.mutate() = state;
    }

    if ((m.set & kModPadding) == 0) m.padding(Tok::number(Tk::kSpaceMd));
    if ((m.set & kModGap) == 0) m.gapSize(Tok::number(Tk::kSpaceSm));
    if ((m.set & kModAlign) == 0) m.alignItems(Align::Start);
    if ((m.set & kModRadius) == 0) m.radius(Tok::number(Tk::kRadiusLg));
    if ((m.set & kModBackground) == 0) m.background(Tok::color(Tk::kColorBgCard));
    if ((m.set & kModBorder) == 0 && props.border) {
        m.border(Tok::color(formStatus.invalid ? Tk::kColorDanger : Tk::kColorBorderBase));
    }

    Column(std::move(m), [&] { emitDatePanelBody(ctx, st, state); });
}

}  // namespace el::ui
