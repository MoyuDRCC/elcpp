// 时间选择、固定时间下拉与日期时间选择实现：TimePicker + TimeSelect + DateTimePicker。
#include "el/widgets/time_picker.h"

#include "date_model.h"
#include "os_compat.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/widgets/button.h"
#include "el/widgets/calendar.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <memory>
#include <utility>
#include <vector>

namespace el::ui {

namespace detail {

bool timeHasSeconds(std::wstring_view format) {
    return format.find(L's') != std::wstring_view::npos || format.find(L'S') != std::wstring_view::npos;
}

bool timeIs12Hour(std::wstring_view format) {
    return format.find(L'h') != std::wstring_view::npos ||
           format.find(L'a') != std::wstring_view::npos ||
           format.find(L'A') != std::wstring_view::npos;
}

std::function<bool(int)> resolveHourFilter(const TimePickerProps& p, int pane) {
    if (p.disabledHoursCtx) {
        return [fn = p.disabledHoursCtx, pane](int h) { return fn(pane, h); };
    }
    return p.disabledHours;
}

}  // namespace detail

namespace {

constexpr float kColumnWidth = 60.f;
constexpr float kVisibleRows = 5.f;
constexpr float kCalendarWidth = 248.f;

std::wstring pad2(int value) {
    std::wstring out = std::to_wstring(value);
    if (out.size() < 2) out.insert(out.begin(), L'0');
    return out;
}

int compareTime(const TimeOfDay& a, const TimeOfDay& b) {
    if (a.hour != b.hour) return a.hour < b.hour ? -1 : 1;
    if (a.minute != b.minute) return a.minute < b.minute ? -1 : 1;
    if (a.second != b.second) return a.second < b.second ? -1 : 1;
    return 0;
}

int compareDateTime(const DateTime& a, const DateTime& b) {
    const int d = compareDate(a.date, b.date);
    if (d != 0) return d;
    return compareTime(a.time, b.time);
}

DateTime nowDateTime() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    el::detail::localTime(now, &local);
    DateTime out;
    out.date = makeDate(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
    out.time = TimeOfDay{ local.tm_hour, local.tm_min, local.tm_sec, true };
    return out;
}

int partOf(const TimeOfDay& time, int kind) {
    if (kind == 0) return time.hour;
    if (kind == 1) return time.minute;
    if (kind == 2) return time.second;
    return time.hour >= 12 ? 1 : 0;   // kind == 3: AM/PM 列
}

void setPart(TimeOfDay& time, int kind, int value) {
    if (kind == 0) time.hour = std::clamp(value, 0, 23);
    else if (kind == 1) time.minute = std::clamp(value, 0, 59);
    else if (kind == 2) time.second = std::clamp(value, 0, 59);
    else if (kind == 3) {
        const int h12 = time.hour % 12;
        time.hour = value == 1 ? (h12 + 12) : h12;
    }
}

int countOf(int kind, bool is12h) {
    if (kind == 0) return is12h ? 12 : 24;
    if (kind == 3) return 2;
    return 60;
}

float rowHeight() { return Tok::number(Tk::kSelectOptionHeight); }
float viewHeight() { return rowHeight() * kVisibleRows; }

float centeredOffset(int index, int count) {
    const float rowH = rowHeight();
    const float extent = rowH * static_cast<float>(count);
    return std::clamp(rowH * static_cast<float>(index) - (viewHeight() - rowH) * 0.5f, 0.f,
                      std::max(0.f, extent - viewHeight()));
}

float followOffset(int index, int count, float offset) {
    const float rowH = rowHeight();
    const float extent = rowH * static_cast<float>(count);
    const float top = rowH * static_cast<float>(index);
    if (top < offset) offset = top;
    else if (top + rowH > offset + viewHeight()) offset = top + rowH - viewHeight();
    return std::clamp(offset, 0.f, std::max(0.f, extent - viewHeight()));
}

// ---- 时间列单元视觉 ----
struct TimeCellVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    bool selected = false;
    bool disabled = false;
};

Size measureTimeCell(const void*, const Constraints&) {
    return { kColumnWidth, rowHeight() };
}

void drawTimeCell(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TimeCellVisual*>(raw);
    const bool hovered = !v.disabled && (v.state & kHover) != 0;
    const float radius = Tok::number(Tk::kRadiusSm);
    if (v.selected) c.fillRoundRect(v.bounds, radius, Tok::color(Tk::kColorPrimarySubtle));
    else if (hovered) c.fillRoundRect(v.bounds, radius, Tok::color(Tk::kColorBgHover));

    Color fg = Tok::color(Tk::kColorTextRegular);
    if (v.disabled) fg = Tok::color(Tk::kColorTextDisabled);
    else if (v.selected) fg = Tok::color(Tk::kColorPrimary);
    FontSpec font = v.font;
    if (v.selected) font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    paintText(c, v.label, font, v.bounds, fg, Align::Center, false, true);
}

// ---- 下拉列表条目（供 TimeSelect 使用）----
struct TimeOptionVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    bool selected = false;
    bool highlighted = false;
    bool disabled = false;
    float height = 32.f;
    float padX = 12.f;
};

Size measureTimeOption(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TimeOptionVisual*>(raw);
    return { 160.f, v.height };
}

void drawTimeOption(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TimeOptionVisual*>(raw);
    const bool hovered = !v.disabled && ((v.state & kHover) != 0 || v.highlighted);
    if (v.selected) c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusSm), Tok::color(Tk::kColorPrimarySubtle));
    else if (hovered) c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusSm), Tok::color(Tk::kColorBgHover));
    Color fg = v.disabled ? Tok::color(Tk::kColorTextDisabled)
                          : (v.selected ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorTextRegular));
    FontSpec font = v.font;
    if (v.selected) font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    const Rect r{ v.bounds.x + v.padX, v.bounds.y, std::max(0.f, v.bounds.w - v.padX * 2.f), v.bounds.h };
    paintText(c, v.label, font, r, fg, Align::Start, false, true);
}

// ---------------- TimePicker 内部 ----------------
struct TimePickerState {
    bool open = false;
    int activePane = 0;     // 范围模式：0 起始 / 1 结束
    int activeColumn = 0;   // 键盘列：0..numCols-1
    float offsets[8] = {};  // 最多 2 panes × 4 cols (H, M, S, AMPM)
};

struct TimeCtx {
    bool isRange = false;
    bool disabled = false;
    bool readonly = false;
    bool clearable = false;
    bool hasValue = false;
    bool hasSeconds = true;
    bool is12h = false;
    bool arrowControl = false;
    int numCols = 3;        // active columns per pane: H, M, [S], [AMPM]
    int kinds[4] = { 0, 1, 2, 3 };
    TimeOfDay value{};
    TimeOfDay endValue{};
    std::wstring format;
    std::wstring separator;
    std::wstring placeholder;
    std::wstring startPlaceholder;
    std::wstring endPlaceholder;
    std::function<bool(int role, int hour)> disabledHours;
    std::function<bool(int hour, int role, int minute)> disabledMinutes;
    std::function<bool(int hour, int minute, int role, int second)> disabledSeconds;
    std::function<void(const TimeOfDay&)> onChange;
    std::function<void(const TimeOfDay&, const TimeOfDay&)> onChangeRange;
    std::function<void(bool)> onVisibleChange;
    std::function<void()> onClear;
    std::function<void()> onBlur;
};

bool isSlotDisabled(const TimeCtx& ctx, int pane, int kind, int rawIndex, const TimeOfDay& base) {
    if (kind == 0) {
        const int h = ctx.is12h ? ((base.hour >= 12 ? 12 : 0) + (rawIndex % 12)) : rawIndex;
        return ctx.disabledHours && ctx.disabledHours(pane, h);
    }
    if (kind == 1) {
        return ctx.disabledMinutes && ctx.disabledMinutes(base.hour, pane, rawIndex);
    }
    if (kind == 2) {
        return ctx.disabledSeconds && ctx.disabledSeconds(base.hour, base.minute, pane, rawIndex);
    }
    return false;
}

TimeOfDay firstValidTime(const TimeCtx& ctx, int pane, TimeOfDay seed) {
    if (!seed.set) seed = TimeOfDay{ 0, 0, 0, true };
    if (ctx.disabledHours && ctx.disabledHours(pane, seed.hour)) {
        for (int h = 0; h < 24; ++h) {
            if (!ctx.disabledHours(pane, h)) {
                seed.hour = h;
                break;
            }
        }
    }
    if (ctx.disabledMinutes && ctx.disabledMinutes(seed.hour, pane, seed.minute)) {
        for (int m = 0; m < 60; ++m) {
            if (!ctx.disabledMinutes(seed.hour, pane, m)) {
                seed.minute = m;
                break;
            }
        }
    }
    if (ctx.disabledSeconds && ctx.disabledSeconds(seed.hour, seed.minute, pane, seed.second)) {
        for (int sec = 0; sec < 60; ++sec) {
            if (!ctx.disabledSeconds(seed.hour, seed.minute, pane, sec)) {
                seed.second = sec;
                break;
            }
        }
    }
    return seed;
}

void setOpen(const TimeCtx& ctx, State<TimePickerState> st, bool open) {
    if (open && (ctx.disabled || ctx.readonly)) return;
    TimePickerState s = st.peek();
    if (s.open == open) return;
    s.open = open;
    s.activePane = 0;
    s.activeColumn = 0;
    if (open) {
        for (int pane = 0; pane < 2; ++pane) {
            const TimeOfDay raw = pane == 0 ? ctx.value : ctx.endValue;
            const TimeOfDay time = raw.set ? raw : firstValidTime(ctx, pane, TimeOfDay{ 0, 0, 0, true });
            for (int col = 0; col < ctx.numCols; ++col) {
                const int kind = ctx.kinds[col];
                int index = partOf(time, kind);
                if (kind == 0 && ctx.is12h) index %= 12;
                s.offsets[pane * 4 + kind] = centeredOffset(index, countOf(kind, ctx.is12h));
            }
        }
    }
    st.set(s);
    if (ctx.onVisibleChange) ctx.onVisibleChange(open);
    if (!open && ctx.onBlur) ctx.onBlur();
}

void setTimePart(const TimeCtx& ctx, State<TimePickerState> st, int pane, int kind, int rawIndex) {
    if (ctx.disabled || ctx.readonly) return;
    TimePickerState s = st.peek();
    s.activePane = pane;
    for (int c = 0; c < ctx.numCols; ++c) {
        if (ctx.kinds[c] == kind) s.activeColumn = c;
    }
    s.offsets[pane * 4 + kind] = followOffset(rawIndex, countOf(kind, ctx.is12h), s.offsets[pane * 4 + kind]);
    st.set(s);

    TimeOfDay start = ctx.value;
    TimeOfDay end = ctx.endValue;
    TimeOfDay& target = pane == 0 ? start : end;
    if (!target.set) target = firstValidTime(ctx, pane, TimeOfDay{ 0, 0, 0, true });

    if (kind == 0 && ctx.is12h) {
        const int pmBase = target.hour >= 12 ? 12 : 0;
        target.hour = pmBase + (rawIndex % 12);
    } else {
        setPart(target, kind, rawIndex);
    }
    target = firstValidTime(ctx, pane, target);

    if (!ctx.isRange) {
        start.set = true;
        if (ctx.onChange) ctx.onChange(start);
        return;
    }
    // 范围模式：确保 end >= start
    if (start.set && end.set && compareTime(start, end) > 0) {
        if (pane == 0) end = start;
        else start = end;
    }
    if (ctx.onChange) ctx.onChange(pane == 0 ? start : end);
    if (ctx.onChangeRange) ctx.onChangeRange(start, end);
}

bool handleTimeKey(const TimeCtx& ctx, State<TimePickerState> st, Event& e) {
    TimePickerState s = st.peek();
    const int colsPerPane = ctx.numCols;
    const int totalCols = ctx.isRange ? colsPerPane * 2 : colsPerPane;
    switch (e.vk) {
        case Key::kLeft: {
            const int idx = (s.activePane * colsPerPane + s.activeColumn + totalCols - 1) % totalCols;
            s.activePane = idx / colsPerPane;
            s.activeColumn = idx % colsPerPane;
            st.set(s);
            e.stop();
            return true;
        }
        case Key::kRight: {
            const int idx = (s.activePane * colsPerPane + s.activeColumn + 1) % totalCols;
            s.activePane = idx / colsPerPane;
            s.activeColumn = idx % colsPerPane;
            st.set(s);
            e.stop();
            return true;
        }
        case Key::kUp:
        case Key::kDown: {
            const int kind = ctx.kinds[std::clamp(s.activeColumn, 0, ctx.numCols - 1)];
            const int count = countOf(kind, ctx.is12h);
            const int step = e.vk == Key::kDown ? 1 : -1;
            const TimeOfDay curRaw = s.activePane == 0 ? ctx.value : ctx.endValue;
            const TimeOfDay cur = curRaw.set ? curRaw : firstValidTime(ctx, s.activePane, TimeOfDay{ 0, 0, 0, true });
            int next = partOf(cur, kind);
            if (kind == 0 && ctx.is12h) next %= 12;
            bool found = false;
            for (int tries = 0; tries < count; ++tries) {
                next = (next + step + count) % count;
                if (!isSlotDisabled(ctx, s.activePane, kind, next, cur)) {
                    found = true;
                    break;
                }
            }
            if (found) setTimePart(ctx, st, s.activePane, kind, next);
            e.stop();
            return true;
        }
        case Key::kEnter:
        case Key::kEscape:
            setOpen(ctx, st, false);
            e.stop();
            return true;
        default:
            return false;
    }
}

void emitColumn(const TimeCtx& ctx, State<TimePickerState> st, int pane, int kind, const TimePickerState& state) {
    const auto& text = timeText();
    const int count = countOf(kind, ctx.is12h);
    const float rowH = rowHeight();
    const int index = pane * 4 + kind;
    const TimeOfDay current = pane == 0 ? ctx.value : ctx.endValue;
    int selected = current.set ? partOf(current, kind) : -1;
    if (selected >= 0 && kind == 0 && ctx.is12h) selected %= 12;

    if (ctx.arrowControl) {
        const int curVal = selected >= 0 ? selected : 0;
        const std::wstring disp = kind == 3 ? (curVal == 1 ? text.pm : text.am)
                                            : ((kind == 0 && ctx.is12h) ? pad2(curVal == 0 ? 12 : curVal) : pad2(curVal));
        Column(Modifier{}.fixedWidth(kColumnWidth).alignItems(Align::Center).gapSize(4.f), [&] {
            Button(ButtonProps{ .type = ButtonType::Text,
                                .size = ControlSize::Sm,
                                .disabled = ctx.disabled,
                                .onClick = [ctx, st, pane, kind, curVal, count, current] {
                                    for (int t = 1; t <= count; ++t) {
                                        const int cand = (curVal - t + count) % count;
                                        if (!isSlotDisabled(ctx, pane, kind, cand, current)) {
                                            setTimePart(ctx, st, pane, kind, cand);
                                            return;
                                        }
                                    }
                                },
                                .iconName = Tok::text(Tk::kIconChevronUp) });
            Text(TextProps{ .content = disp, .color = Tk::kColorPrimary, .maxLines = 1, .align = Align::Center },
                 Modifier{}.fixedWidth(kColumnWidth).fixedHeight(rowH));
            Button(ButtonProps{ .type = ButtonType::Text,
                                .size = ControlSize::Sm,
                                .disabled = ctx.disabled,
                                .onClick = [ctx, st, pane, kind, curVal, count, current] {
                                    for (int t = 1; t <= count; ++t) {
                                        const int cand = (curVal + t) % count;
                                        if (!isSlotDisabled(ctx, pane, kind, cand, current)) {
                                            setTimePart(ctx, st, pane, kind, cand);
                                            return;
                                        }
                                    }
                                },
                                .iconName = Tok::text(Tk::kIconChevronDown) });
        });
        return;
    }

    Scroll(ScrollProps{ .axis = Orientation::Vertical,
                        .offset = state.offsets[index],
                        .contentExtent = rowH * static_cast<float>(count),
                        .onScroll = [st, index](float value) {
                            st.mutate().offsets[index] = value;
                            st.touch();
                        },
                        .showBar = false },
           Modifier{}.fixedWidth(kColumnWidth).fixedHeight(viewHeight()), [&] {
               Column(Modifier{}.fixedWidth(kColumnWidth), [&] {
                   for (int value = 0; value < count; ++value) {
                       auto v = std::make_shared<TimeCellVisual>();
                       if (kind == 3) {
                           v->label = value == 1 ? text.pm : text.am;
                       } else if (kind == 0 && ctx.is12h) {
                           v->label = pad2(value == 0 ? 12 : value);
                       } else {
                           v->label = pad2(value);
                       }
                       v->font = Tok::font(Tk::kFontBase);
                       v->selected = value == selected;
                       v->disabled = isSlotDisabled(ctx, pane, kind, value, current);
                       const bool locked = v->disabled;

                       Semantics cellSem;
                       cellSem.role = Role::Option;
                       cellSem.label = v->label;
                       cellSem.selected = v->selected;
                       cellSem.disabled = locked;

                       EmitSpec spec;
                       spec.kind = ComponentKind::TimePicker;
                       spec.visual = v;
                       spec.measure = measureTimeCell;
                       spec.draw = drawTimeCell;
                       spec.interactionPaint = locked ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
                       spec.semantics = &cellSem;
                       Modifier cm = Modifier{}.fixedWidth(kColumnWidth).fixedHeight(rowH);
                       if (!locked) {
                           spec.onEvent = makeClickHandler([ctx, st, pane, kind, value] {
                               setTimePart(ctx, st, pane, kind, value);
                           });
                           cm.cursorShape(CursorShape::Hand);
                       } else {
                           cm.cursorShape(CursorShape::NotAllowed);
                       }
                       Emit(spec, cm);
                   }
               });
           });
}

void emitPane(const TimeCtx& ctx, State<TimePickerState> st, int pane, const TimePickerState& state) {
    const auto& text = timeText();
    auto colLabel = [&](int kind) -> std::wstring {
        if (kind == 0) return text.hour;
        if (kind == 1) return text.minute;
        if (kind == 2) return text.second;
        return L"";
    };
    Column(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        if (ctx.isRange) {
            FontSpec titleFont = Tok::font(Tk::kFontBase);
            titleFont.size = Tok::number(Tk::kFontSizeXs);
            titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
            titleFont.lineHeight = 0.f;
            Text(TextProps{ .content = pane == 0 ? text.startTitle : text.endTitle,
                            .color = Tk::kColorTextPrimary, .maxLines = 1, .align = Align::Center,
                            .fontSpec = &titleFont },
                 Modifier{}.fixedWidth(kColumnWidth * static_cast<float>(ctx.numCols) +
                                        Tok::number(Tk::kSpaceXs) * static_cast<float>(std::max(0, ctx.numCols - 1))));
        }
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            FontSpec font = Tok::font(Tk::kFontBase);
            font.size = Tok::number(Tk::kFontSizeXs);
            font.lineHeight = 0.f;
            for (int c = 0; c < ctx.numCols; ++c) {
                const bool activeCol = state.activePane == pane && state.activeColumn == c;
                Column(Modifier{}.fixedWidth(kColumnWidth).alignItems(Align::Center).gapSize(2.f), [&] {
                    Text(TextProps{ colLabel(ctx.kinds[c]), Tk::kFontBase,
                                    activeCol ? Tk::kColorPrimary : Tk::kColorTextSecondary,
                                    1, true, false, Align::Center, &font },
                         Modifier{}.fixedWidth(kColumnWidth));
                    Box(Modifier{}.fixedWidth(20.f).fixedHeight(2.f).radius(1.f)
                            .background(activeCol ? Tok::color(Tk::kColorPrimary) : Color(0x00000000u)));
                });
            }
        });
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            for (int c = 0; c < ctx.numCols; ++c) emitColumn(ctx, st, pane, ctx.kinds[c], state);
        });
    });
}

// ---------------- TimeSelect 解析与生成 ----------------
int parseClockMinutes(std::wstring_view s) {
    size_t colon = s.find(L':');
    if (colon == std::wstring_view::npos) return -1;
    int h = 0, m = 0;
    try {
        h = std::stoi(std::wstring(s.substr(0, colon)));
        m = std::stoi(std::wstring(s.substr(colon + 1)));
    } catch (...) {
        return -1;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
    return h * 60 + m;
}

std::wstring formatClockMinutes(int totalMin, std::wstring_view fmt) {
    const int h = (totalMin / 60) % 24;
    const int m = totalMin % 60;
    if (fmt == L"HH:mm" || fmt.empty()) {
        return pad2(h) + L":" + pad2(m);
    }
    return formatTime(TimeOfDay{ h, m, 0, true }, fmt);
}

struct TimeSelectSlot {
    std::wstring value;   // canonical "HH:mm"
    std::wstring label;   // formatted
    bool disabled = false;
};

struct TimeSelectState {
    bool open = false;
    int activeIndex = 0;
    float scrollOffset = 0.f;
};

// ---------------- DateTimePicker 状态 ----------------
struct DateTimeState {
    bool open = false;
    int viewYear = 1970;
    int viewMonth = 1;
    int view = 0;
    int rightYear = 1970;
    int rightMonth = 2;
    Date hover{};
    DateTime draftStart{};
    DateTime draftEnd{};
    bool pickingEnd = false;
    int activeTimePane = 0;   // datetimerange 里正在调整哪一端时间（0 起始 / 1 结束）
    float timeOffsets[8] = {};
};

}  // namespace

std::wstring formatTime(const TimeOfDay& time, std::wstring_view pattern) {
    const auto& tt = timeText();
    std::wstring out;
    out.reserve(pattern.size() + 6);
    for (size_t i = 0; i < pattern.size();) {
        const wchar_t ch = pattern[i];
        size_t run = 1;
        while (i + run < pattern.size() && pattern[i + run] == ch) ++run;
        const bool wide = run >= 2;
        if (ch == L'H') {
            out += wide ? pad2(time.hour) : std::to_wstring(time.hour);
        } else if (ch == L'h') {
            int h12 = time.hour % 12;
            if (h12 == 0) h12 = 12;
            out += wide ? pad2(h12) : std::to_wstring(h12);
        } else if (ch == L'm') {
            out += wide ? pad2(time.minute) : std::to_wstring(time.minute);
        } else if (ch == L's') {
            out += wide ? pad2(time.second) : std::to_wstring(time.second);
        } else if (ch == L'A') {
            out += time.hour >= 12 ? tt.pm : tt.am;
        } else if (ch == L'a') {
            out += time.hour >= 12 ? L"pm" : L"am";
        } else {
            out.append(pattern.substr(i, run));
        }
        i += run;
    }
    return out;
}

std::wstring formatDateTime(const DateTime& dt, std::wstring_view pattern) {
    const Date d = dt.date.set ? dt.date : todayDate();
    const TimeOfDay t = dt.time.set ? dt.time : TimeOfDay{ 0, 0, 0, true };
    // 先替换为时间字段外不冲突的 date/time tokens：逐段扫描区分年月日与时分秒
    std::wstring out;
    out.reserve(pattern.size() + 8);
    const auto& tt = timeText();
    for (size_t i = 0; i < pattern.size();) {
        const wchar_t ch = pattern[i];
        size_t run = 1;
        while (i + run < pattern.size() && pattern[i + run] == ch) ++run;
        const bool wide = run >= 2;
        if ((ch == L'y' || ch == L'Y') && run >= 2) {
            std::wstring yr = std::to_wstring(d.year);
            while (yr.size() < 4) yr.insert(yr.begin(), L'0');
            out += run >= 4 ? yr : yr.substr(yr.size() - 2);
        } else if (ch == L'M') {
            out += wide ? pad2(d.month) : std::to_wstring(d.month);
        } else if (ch == L'd' || ch == L'D') {
            out += wide ? pad2(d.day) : std::to_wstring(d.day);
        } else if (ch == L'H') {
            out += wide ? pad2(t.hour) : std::to_wstring(t.hour);
        } else if (ch == L'h') {
            int h12 = t.hour % 12;
            if (h12 == 0) h12 = 12;
            out += wide ? pad2(h12) : std::to_wstring(h12);
        } else if (ch == L'm') {
            out += wide ? pad2(t.minute) : std::to_wstring(t.minute);
        } else if (ch == L's') {
            out += wide ? pad2(t.second) : std::to_wstring(t.second);
        } else if (ch == L'A') {
            out += t.hour >= 12 ? tt.pm : tt.am;
        } else if (ch == L'a') {
            out += t.hour >= 12 ? L"pm" : L"am";
        } else {
            out.append(pattern.substr(i, run));
        }
        i += run;
    }
    return out;
}

void TimePicker(const TimePickerProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<TimePickerState> st = UseState<TimePickerState>(TimePickerState{});
    TimePickerState state = st.get();
    if ((disabled || props.readonly) && state.open) {
        state.open = false;
        st.mutate() = state;
    }

    const auto& text = timeText();
    const auto& loc = locale();

    TimeCtx ctx;
    ctx.isRange = props.isRange;
    ctx.disabled = disabled;
    ctx.readonly = props.readonly;
    ctx.hasValue = props.isRange ? (props.value.set || props.endValue.set) : props.value.set;
    ctx.clearable = props.clearable && !disabled && !props.readonly;
    ctx.format = std::wstring(props.format);
    ctx.hasSeconds = detail::timeHasSeconds(ctx.format);
    ctx.is12h = detail::timeIs12Hour(ctx.format);
    ctx.arrowControl = props.arrowControl;
    ctx.numCols = 2 + (ctx.hasSeconds ? 1 : 0) + (ctx.is12h ? 1 : 0);
    int colIdx = 0;
    ctx.kinds[colIdx++] = 0;
    ctx.kinds[colIdx++] = 1;
    if (ctx.hasSeconds) ctx.kinds[colIdx++] = 2;
    if (ctx.is12h) ctx.kinds[colIdx++] = 3;

    ctx.value = props.value;
    ctx.endValue = props.endValue;
    ctx.separator = props.rangeSeparator.empty() ? text.rangeSeparator : std::wstring(props.rangeSeparator);
    ctx.placeholder = props.placeholder.empty() ? loc.timePlaceholder : std::wstring(props.placeholder);
    ctx.startPlaceholder =
        props.startPlaceholder.empty() ? loc.startTimePlaceholder : std::wstring(props.startPlaceholder);
    ctx.endPlaceholder = props.endPlaceholder.empty() ? loc.endTimePlaceholder : std::wstring(props.endPlaceholder);

    ctx.disabledHours = [fnCtx = props.disabledHoursCtx, fnOld = props.disabledHours](int role, int h) {
        if (fnCtx && fnCtx(role, h)) return true;
        return fnOld && fnOld(h);
    };
    ctx.disabledMinutes = [fnCtx = props.disabledMinutesCtx, fnOld = props.disabledMinutes](int h, int role, int min) {
        if (fnCtx && fnCtx(h, role, min)) return true;
        return fnOld && fnOld(min);
    };
    ctx.disabledSeconds = [fnCtx = props.disabledSecondsCtx, fnOld = props.disabledSeconds](int h, int min, int role, int sec) {
        if (fnCtx && fnCtx(h, min, role, sec)) return true;
        return fnOld && fnOld(sec);
    };
    ctx.onChange = props.onChange;
    ctx.onChangeRange = props.onChangeRange;
    ctx.onVisibleChange = props.onVisibleChange;
    ctx.onClear = props.onClear;
    ctx.onBlur = [userBlur = props.onBlur, formBlur = formStatus.onBlur] {
        if (userBlur) userBlur();
        if (formBlur) formBlur();
    };

    std::wstring triggerText;
    bool placeholder = true;
    if (props.isRange) {
        const std::wstring head = props.value.set ? formatTime(props.value, ctx.format) : ctx.startPlaceholder;
        const std::wstring tail = props.endValue.set ? formatTime(props.endValue, ctx.format) : ctx.endPlaceholder;
        triggerText = head + ctx.separator + tail;
        placeholder = !props.value.set && !props.endValue.set;
    } else {
        triggerText = props.value.set ? formatTime(props.value, ctx.format) : ctx.placeholder;
        placeholder = !props.value.set;
    }

    const std::function<void()> clear = [ctx, st] {
        if (ctx.isRange) {
            if (ctx.onChangeRange) ctx.onChangeRange(TimeOfDay{}, TimeOfDay{});
        } else if (ctx.onChange) {
            ctx.onChange(TimeOfDay{});
        }
        if (ctx.onClear) ctx.onClear();
        setOpen(ctx, st, false);
    };

    EventFn click = makeClickHandler([ctx, st] {
        if (ctx.readonly || ctx.disabled) return;
        setOpen(ctx, st, !st.peek().open);
    });
    EventFn keys = [ctx, st, click](Event& e) -> bool {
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
        return handleTimeKey(ctx, st, e);
    };

    detail::PickerTriggerProps trigger;
    trigger.kind = ComponentKind::TimePicker;
    trigger.text = triggerText;
    trigger.icon = L"clock";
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
    trigger.onEvent = std::move(keys);

    NodeRef anchor;
    SemanticsOverride trigSem = SemanticsOf(Role::ComboBox)
                                    .label(props.isRange ? ctx.startPlaceholder : ctx.placeholder)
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
    panel.kind = ComponentKind::TimePicker;
    panel.layout = LayoutKind::Column;
    panel.visual = surf;
    panel.draw = detail::drawSurface;
    panel.focusable = true;
    panel.customFocusRing = true;  // 时间选择浮层自带边框与列项高亮，外沿不再叠加根焦环
    panel.inert = !state.open;
    panel.hitTestable = state.open;
    panel.onEvent = [ctx, st](Event& e) -> bool {
        if (e.type != EventType::KeyDown) return false;
        return handleTimeKey(ctx, st, e);
    };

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

    const float paneW = kColumnWidth * static_cast<float>(ctx.numCols) +
                        Tok::number(Tk::kSpaceXs) * static_cast<float>(std::max(0, ctx.numCols - 1));
    const float totalW = ctx.isRange ? (paneW * 2.f + Tok::number(Tk::kSpaceXl)) : paneW;

    EmitOverlay(os, panel, panelMod, [&] {
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXl)).alignItems(Align::Start), [&] {
            emitPane(ctx, st, 0, state);
            if (!ctx.isRange) return;
            emitPane(ctx, st, 1, state);
        });
        if (ctx.isRange) {
            Box(Modifier{}.fixedWidth(totalW).fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));
            Row(Modifier{}.fixedWidth(totalW).justifyContent(Justify::End).gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                if (ctx.clearable) {
                    Button(ButtonProps{ .label = loc.clear, .type = ButtonType::Text, .size = ControlSize::Sm,
                                        .onClick = clear });
                }
                Button(ButtonProps{ .label = loc.confirm, .type = ButtonType::Primary, .size = ControlSize::Sm,
                                    .onClick = [ctx, st] { setOpen(ctx, st, false); }, .plain = true });
            });
        }
    });
}

// ---------------- TimeSelect 实现 ----------------
void TimeSelect(const TimeSelectProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);
    const auto& loc = locale();

    State<TimeSelectState> st = UseState<TimeSelectState>(TimeSelectState{});
    TimeSelectState state = st.get();
    if ((disabled || props.readonly) && state.open) {
        state.open = false;
        st.mutate() = state;
    }

    int startMin = parseClockMinutes(props.start);
    int endMin = parseClockMinutes(props.end);
    int stepMin = parseClockMinutes(props.step);
    if (startMin < 0) startMin = 9 * 60;
    if (endMin < 0) endMin = 18 * 60;
    if (stepMin <= 0) stepMin = 30;
    const int minLimit = props.minTime.empty() ? -1 : parseClockMinutes(props.minTime);
    const int maxLimit = props.maxTime.empty() ? -1 : parseClockMinutes(props.maxTime);

    std::vector<TimeSelectSlot> slots;
    for (int t = startMin; props.includeEndTime ? (t <= endMin) : (t < endMin); t += stepMin) {
        TimeSelectSlot item;
        item.value = pad2((t / 60) % 24) + L":" + pad2(t % 60);
        item.label = formatClockMinutes(t, props.format);
        item.disabled = (minLimit >= 0 && t <= minLimit) || (maxLimit >= 0 && t >= maxLimit);
        slots.push_back(std::move(item));
    }

    int selectedIdx = -1;
    std::wstring displayValue;
    if (!props.value.empty()) {
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].value == props.value || slots[i].label == props.value) {
                selectedIdx = static_cast<int>(i);
                displayValue = slots[i].label;
                break;
            }
        }
        if (displayValue.empty()) {
            const int parsed = parseClockMinutes(props.value);
            displayValue = parsed >= 0 ? formatClockMinutes(parsed, props.format) : props.value;
        }
    }

    const std::wstring ph = props.placeholder.empty() ? loc.timePlaceholder : std::wstring(props.placeholder);
    const std::wstring triggerText = displayValue.empty() ? ph : displayValue;
    const bool showPlaceholder = displayValue.empty();
    const bool clearable = props.clearable && !disabled && !props.readonly;

    auto setOpenFn = [st, disabled, readonly = props.readonly, onVis = props.onVisibleChange,
                      onBlur = formStatus.onBlur, userBlur = props.onBlur, selectedIdx](bool next) {
        if (next && (disabled || readonly)) return;
        TimeSelectState cur = st.peek();
        if (cur.open == next) return;
        cur.open = next;
        if (next) {
            cur.activeIndex = std::max(0, selectedIdx);
            const float rowH = rowHeight();
            cur.scrollOffset = std::max(0.f, static_cast<float>(cur.activeIndex) * rowH - rowH * 2.f);
        }
        st.set(cur);
        if (onVis) onVis(next);
        if (!next) {
            if (userBlur) userBlur();
            if (onBlur) onBlur();
        }
    };

    auto pickSlot = [setOpenFn, onChange = props.onChange](const TimeSelectSlot& s) {
        if (s.disabled) return;
        if (onChange) onChange(s.value);
        setOpenFn(false);
    };

    auto clearFn = [setOpenFn, onChange = props.onChange, onClear = props.onClear] {
        if (onChange) onChange(std::wstring{});
        if (onClear) onClear();
        setOpenFn(false);
    };

    EventFn click = makeClickHandler([st, setOpenFn] { setOpenFn(!st.peek().open); });

    detail::PickerTriggerProps trig;
    trig.kind = ComponentKind::TimePicker;
    trig.text = triggerText;
    trig.icon = L"clock";
    trig.placeholder = showPlaceholder;
    trig.open = state.open;
    trig.disabled = disabled;
    trig.clearable = clearable;
    trig.hasValue = !showPlaceholder;
    trig.size = effSize;
    trig.onClear = clearFn;
    trig.onFocus = props.onFocus;
    trig.onBlur = [st, userBlur = props.onBlur, formBlur = formStatus.onBlur] {
        if (!st.peek().open) {
            if (userBlur) userBlur();
            if (formBlur) formBlur();
        }
    };
    trig.onEvent = [st, setOpenFn, click, slots, pickSlot](Event& e) -> bool {
        if (e.type != EventType::KeyDown) return click(e);
        if (!st.peek().open) {
            if (e.vk == Key::kEnter || e.vk == Key::kSpace || e.vk == Key::kDown) {
                setOpenFn(true);
                e.stop();
                return true;
            }
            return false;
        }
        if (e.vk == Key::kEscape) {
            setOpenFn(false);
            e.stop();
            return true;
        }
        if (e.vk == Key::kDown || e.vk == Key::kUp) {
            if (slots.empty()) return false;
            TimeSelectState cur = st.peek();
            const int dir = e.vk == Key::kDown ? 1 : -1;
            const int n = static_cast<int>(slots.size());
            for (int t = 1; t <= n; ++t) {
                const int idx = (cur.activeIndex + dir * t + n) % n;
                if (!slots[static_cast<size_t>(idx)].disabled) {
                    cur.activeIndex = idx;
                    st.set(cur);
                    break;
                }
            }
            e.stop();
            return true;
        }
        if (e.vk == Key::kEnter) {
            const int idx = st.peek().activeIndex;
            if (idx >= 0 && idx < static_cast<int>(slots.size())) {
                pickSlot(slots[static_cast<size_t>(idx)]);
            }
            e.stop();
            return true;
        }
        return false;
    };

    NodeRef anchor;
    SemanticsOverride trigSem = SemanticsOf(Role::ComboBox)
                                    .label(ph)
                                    .value(displayValue)
                                    .disabled(disabled)
                                    .focusable(!disabled)
                                    .expanded(state.open);
    if (!disabled && !props.readonly) {
        trigSem.toggleExpand([st, setOpenFn] { setOpenFn(!st.peek().open); });
    }
    WithSemantics(trigSem, [&] { anchor = detail::PickerTrigger(trig, std::move(m)); });

    PresenceSpec dropSpec;
    dropSpec.enterMs = 160;
    dropSpec.exitMs = 110;
    dropSpec.useSpringEnter = true;
    dropSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(state.open, dropSpec);
    if (!ps.mounted) return;

    const float rowH = rowHeight();
    const float listH = std::min(rowH * 7.f, std::max(rowH, rowH * static_cast<float>(slots.size())));
    Rect anchorRect;
    const float dropW = std::max(148.f, nodeRect(anchor, &anchorRect) ? anchorRect.w : 168.f);

    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = detail::elevatedSurfaceColor();
    surf->border = Tok::color(Tk::kColorBorderBase);

    EmitSpec panel;
    panel.kind = ComponentKind::TimePicker;
    panel.layout = LayoutKind::Column;
    panel.visual = surf;
    panel.draw = detail::drawSurface;
    panel.inert = !state.open;
    panel.hitTestable = state.open;

    Modifier panelMod;
    panelMod.fixedWidth(dropW).padding(Tok::number(Tk::kSpaceXs)).alignItems(Align::Stretch);
    applyPresenceMotion(panelMod, ps, Placement::BelowStart, 6.f, 0.97f);

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.placement = Placement::BelowStart;
    os.anchor = anchor.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = state.open;
    os.onDismiss = state.open ? std::function<void()>([setOpenFn] { setOpenFn(false); })
                              : std::function<void()>{};

    EmitOverlay(os, panel, panelMod, [&] {
        if (slots.empty()) {
            Text(TextProps{ .content = loc.noData, .color = Tk::kColorTextPlaceholder, .align = Align::Center },
                 Modifier{}.padding(Tok::number(Tk::kSpaceMd)));
            return;
        }
        const float itemW = std::max(80.f, dropW - Tok::number(Tk::kSpaceXs) * 2.f);
        Scroll(ScrollProps{ .axis = Orientation::Vertical,
                            .offset = state.scrollOffset,
                            .contentExtent = rowH * static_cast<float>(slots.size()),
                            .onScroll = [st](float v) {
                                st.mutate().scrollOffset = v;
                                st.touch();
                            },
                            .showBar = true },
               Modifier{}.fixedWidth(itemW).fixedHeight(listH), [&] {
                   Column(Modifier{}.fixedWidth(itemW), [&] {
                       for (size_t i = 0; i < slots.size(); ++i) {
                           const auto& s = slots[i];
                           auto v = std::make_shared<TimeOptionVisual>();
                           v->label = s.label;
                           v->font = Tok::font(Tk::kFontBase);
                           v->selected = static_cast<int>(i) == selectedIdx;
                           v->highlighted = static_cast<int>(i) == state.activeIndex;
                           v->disabled = s.disabled;
                           v->height = rowH;
                           v->padX = Tok::number(Tk::kSpaceSm);

                           Semantics optSem;
                           optSem.role = Role::Option;
                           optSem.label = s.label;
                           optSem.selected = v->selected;
                           optSem.disabled = s.disabled;

                           EmitSpec opt;
                           opt.kind = ComponentKind::TimePicker;
                           opt.visual = v;
                           opt.measure = measureTimeOption;
                           opt.draw = drawTimeOption;
                           opt.interactionPaint = s.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
                           opt.semantics = &optSem;
                           Modifier om = Modifier{}.fixedWidth(itemW).fixedHeight(rowH);
                           if (!s.disabled) {
                               opt.onEvent = makeClickHandler([pickSlot, s] { pickSlot(s); });
                               om.cursorShape(CursorShape::Hand);
                           } else {
                               om.cursorShape(CursorShape::NotAllowed);
                           }
                           Emit(opt, om);
                       }
                   });
               });
    });
}

// ---------------- DateTimePicker 实现 ----------------
namespace {

void initDateTimePaneOffsets(float outOffsets[8], int pane, const TimeOfDay& tRef, bool is12h) {
    const int base = (pane & 1) * 4;
    outOffsets[base + 0] = centeredOffset(is12h ? (tRef.hour % 12) : tRef.hour, countOf(0, is12h));
    outOffsets[base + 1] = centeredOffset(tRef.minute, 60);
    outOffsets[base + 2] = centeredOffset(tRef.second, 60);
    outOffsets[base + 3] = centeredOffset(tRef.hour >= 12 ? 1 : 0, 2);
}

void emitInlineTimeColumns(const DateTimePickerProps& props, State<DateTimeState> st,
                           const DateTimeState& state, int pane, bool hasSeconds, bool is12h) {
    const auto& tt = timeText();
    const TimeOfDay cur = (pane == 0 ? state.draftStart : state.draftEnd).time;
    const TimeOfDay shown = cur.set ? cur : TimeOfDay{ 0, 0, 0, true };
    int numCols = hasSeconds ? 3 : 2;
    int kinds[4] = { 0, 1, 2, 3 };
    if (is12h) {
        if (!hasSeconds) kinds[2] = 3;
        ++numCols;
    }
    auto colLabel = [&](int kind) -> std::wstring {
        if (kind == 0) return tt.hour;
        if (kind == 1) return tt.minute;
        if (kind == 2) return tt.second;
        return L"";
    };
    const float rowH = rowHeight();
    const int offBase = (pane & 1) * 4;

    Column(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            FontSpec font = Tok::font(Tk::kFontBase);
            font.size = Tok::number(Tk::kFontSizeXs);
            font.lineHeight = 0.f;
            for (int c = 0; c < numCols; ++c) {
                Text(TextProps{ colLabel(kinds[c]), Tk::kFontBase, Tk::kColorTextSecondary, 1, true, false,
                                Align::Center, &font },
                     Modifier{}.fixedWidth(kColumnWidth));
            }
        });
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            for (int c = 0; c < numCols; ++c) {
                const int kind = kinds[c];
                const int count = countOf(kind, is12h);
                int selected = partOf(shown, kind);
                if (kind == 0 && is12h) selected %= 12;
                const int offIdx = offBase + kind;
                Scroll(ScrollProps{ .axis = Orientation::Vertical,
                                    .offset = state.timeOffsets[offIdx],
                                    .contentExtent = rowH * static_cast<float>(count),
                                    .onScroll = [st, offIdx](float off) {
                                        st.mutate().timeOffsets[offIdx] = off;
                                        st.touch();
                                    },
                                    .showBar = false },
                       Modifier{}.fixedWidth(kColumnWidth).fixedHeight(viewHeight()), [&] {
                           Column(Modifier{}.fixedWidth(kColumnWidth), [&] {
                               for (int val = 0; val < count; ++val) {
                                   bool dis = false;
                                   if (kind == 0 && props.disabledHours) {
                                       const int h24 = is12h ? ((shown.hour >= 12 ? 12 : 0) + val) : val;
                                       dis = props.disabledHours(h24);
                                   } else if (kind == 1 && props.disabledMinutes) {
                                       dis = props.disabledMinutes(shown.hour, val);
                                   } else if (kind == 2 && props.disabledSeconds) {
                                       dis = props.disabledSeconds(shown.hour, shown.minute, val);
                                   }

                                   auto v = std::make_shared<TimeCellVisual>();
                                   if (kind == 3) v->label = val == 1 ? tt.pm : tt.am;
                                   else if (kind == 0 && is12h) v->label = pad2(val == 0 ? 12 : val);
                                   else v->label = pad2(val);
                                   v->font = Tok::font(Tk::kFontBase);
                                   v->selected = cur.set && val == selected;
                                   v->disabled = dis;

                                   EmitSpec spec;
                                   spec.kind = ComponentKind::TimePicker;
                                   spec.visual = v;
                                   spec.measure = measureTimeCell;
                                   spec.draw = drawTimeCell;
                                   spec.interactionPaint = dis ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
                                   Modifier cm = Modifier{}.fixedWidth(kColumnWidth).fixedHeight(rowH);
                                   if (!dis) {
                                       spec.onEvent = makeClickHandler([st, pane, kind, val, count, is12h, offIdx] {
                                           DateTimeState s = st.peek();
                                           DateTime& dt = pane == 0 ? s.draftStart : s.draftEnd;
                                           if (!dt.date.set) dt.date = todayDate();
                                           if (!dt.time.set) dt.time = TimeOfDay{ 0, 0, 0, true };
                                           if (kind == 0 && is12h) {
                                               const int pmBase = dt.time.hour >= 12 ? 12 : 0;
                                               dt.time.hour = pmBase + (val % 12);
                                           } else {
                                               setPart(dt.time, kind, val);
                                           }
                                           dt.time.set = true;
                                           s.timeOffsets[offIdx] = followOffset(val, count, s.timeOffsets[offIdx]);
                                           st.set(s);
                                       });
                                       cm.cursorShape(CursorShape::Hand);
                                   } else {
                                       cm.cursorShape(CursorShape::NotAllowed);
                                   }
                                   Emit(spec, cm);
                               }
                           });
                       });
            }
        });
    });
}

}  // namespace

void DateTimePicker(const DateTimePickerProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);
    const auto& tt = timeText();
    const auto& dtText = dateText();
    const auto& loc = locale();

    State<DateTimeState> st = UseState<DateTimeState>(DateTimeState{});
    DateTimeState state = st.get();
    if ((disabled || props.readonly) && state.open) {
        state.open = false;
        st.mutate() = state;
    }

    const std::wstring fmt = std::wstring(props.format);
    const bool hasSeconds = detail::timeHasSeconds(fmt);
    const bool is12h = detail::timeIs12Hour(fmt);
    const std::wstring sep = props.rangeSeparator.empty() ? dtText.rangeSeparator : std::wstring(props.rangeSeparator);
    const std::wstring ph = props.placeholder.empty() ? L"请选择日期时间" : std::wstring(props.placeholder);
    const std::wstring startPh = props.startPlaceholder.empty() ? loc.startTimePlaceholder : std::wstring(props.startPlaceholder);
    const std::wstring endPh = props.endPlaceholder.empty() ? loc.endTimePlaceholder : std::wstring(props.endPlaceholder);

    std::wstring triggerText;
    bool showPlaceholder = true;
    if (props.isRange) {
        const std::wstring h = props.value.set() ? formatDateTime(props.value, fmt) : startPh;
        const std::wstring t = props.endValue.set() ? formatDateTime(props.endValue, fmt) : endPh;
        triggerText = h + sep + t;
        showPlaceholder = !props.value.set() && !props.endValue.set();
    } else {
        triggerText = props.value.set() ? formatDateTime(props.value, fmt) : ph;
        showPlaceholder = !props.value.set();
    }

    auto setOpenFn = [st, disabled, props, is12h, onBlur = formStatus.onBlur](bool next) {
        if (next && (disabled || props.readonly)) return;
        DateTimeState s = st.peek();
        if (s.open == next) return;
        s.open = next;
        s.view = 0;
        s.hover = Date{};
        s.pickingEnd = false;
        s.activeTimePane = 0;
        if (next) {
            s.draftStart = props.value;
            if (s.draftStart.date.set && !s.draftStart.time.set) {
                s.draftStart.time = props.defaultTime.set ? props.defaultTime : TimeOfDay{ 0, 0, 0, true };
            }
            s.draftEnd = props.endValue;
            if (s.draftEnd.date.set && !s.draftEnd.time.set) {
                s.draftEnd.time = props.defaultEndTime.set ? props.defaultEndTime : TimeOfDay{ 23, 59, 59, true };
            }
            const Date anchor = props.value.date.set ? props.value.date : todayDate();
            s.viewYear = anchor.year;
            s.viewMonth = anchor.month;
            const Date r = addMonths(makeDate(anchor.year, anchor.month, 1), 1);
            s.rightYear = r.year;
            s.rightMonth = r.month;
            initDateTimePaneOffsets(s.timeOffsets, 0, s.draftStart.time.set ? s.draftStart.time : TimeOfDay{ 0, 0, 0, true }, is12h);
            initDateTimePaneOffsets(s.timeOffsets, 1, s.draftEnd.time.set ? s.draftEnd.time : TimeOfDay{ 23, 59, 59, true }, is12h);
        }
        st.set(s);
        if (props.onVisibleChange) props.onVisibleChange(next);
        if (!next) {
            if (props.onBlur) props.onBlur();
            if (onBlur) onBlur();
        }
    };

    auto clearFn = [setOpenFn, props] {
        if (props.isRange) {
            if (props.onChangeRange) props.onChangeRange(DateTime{}, DateTime{});
        } else if (props.onChange) {
            props.onChange(DateTime{});
        }
        if (props.onClear) props.onClear();
        setOpenFn(false);
    };

    auto commitFn = [st, setOpenFn, props] {
        const DateTimeState s = st.peek();
        DateTime a = s.draftStart;
        DateTime b = s.draftEnd;
        if (a.date.set && !a.time.set) {
            a.time = props.defaultTime.set ? props.defaultTime : TimeOfDay{ 0, 0, 0, true };
        }
        if (b.date.set && !b.time.set) {
            b.time = props.defaultEndTime.set ? props.defaultEndTime : TimeOfDay{ 23, 59, 59, true };
        }
        if (!props.isRange) {
            if (props.onChange) props.onChange(a);
        } else {
            if (a.date.set && b.date.set && compareDateTime(a, b) > 0) std::swap(a, b);
            if (props.onChangeRange) props.onChangeRange(a, b);
        }
        setOpenFn(false);
    };

    EventFn click = makeClickHandler([st, setOpenFn] { setOpenFn(!st.peek().open); });

    detail::PickerTriggerProps trigger;
    trigger.kind = ComponentKind::DatePicker;
    trigger.text = triggerText;
    trigger.icon = L"calendar";
    trigger.placeholder = showPlaceholder;
    trigger.open = state.open;
    trigger.disabled = disabled;
    trigger.clearable = props.clearable && !disabled && !props.readonly;
    trigger.hasValue = props.isRange ? (props.value.set() || props.endValue.set()) : props.value.set();
    trigger.size = effSize;
    trigger.onClear = clearFn;
    trigger.onFocus = props.onFocus;
    trigger.onBlur = [st, userBlur = props.onBlur, formBlur = formStatus.onBlur] {
        if (!st.peek().open) {
            if (userBlur) userBlur();
            if (formBlur) formBlur();
        }
    };
    trigger.onEvent = [st, setOpenFn, click](Event& e) -> bool {
        if (e.type != EventType::KeyDown) return click(e);
        if (!st.peek().open) {
            if (e.vk == Key::kEnter || e.vk == Key::kSpace || e.vk == Key::kDown) {
                setOpenFn(true);
                e.stop();
                return true;
            }
            return false;
        }
        if (e.vk == Key::kEscape) {
            setOpenFn(false);
            e.stop();
            return true;
        }
        return false;
    };

    NodeRef anchor;
    SemanticsOverride trigSem = SemanticsOf(Role::ComboBox)
                                    .label(props.isRange ? startPh : ph)
                                    .value(showPlaceholder ? std::wstring{} : triggerText)
                                    .disabled(disabled)
                                    .focusable(!disabled)
                                    .expanded(state.open);
    if (!disabled && !props.readonly) {
        trigSem.toggleExpand([st, setOpenFn] { setOpenFn(!st.peek().open); });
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
    os.onDismiss = state.open ? std::function<void()>([setOpenFn] { setOpenFn(false); })
                              : std::function<void()>{};

    const int timeColCount = (hasSeconds ? 3 : 2) + (is12h ? 1 : 0);
    const float timePaneW = kColumnWidth * static_cast<float>(timeColCount) +
                            Tok::number(Tk::kSpaceXs) * static_cast<float>(timeColCount - 1);
    const float bodyGap = Tok::number(Tk::kSpaceLg);
    const bool hasShortcuts = props.shortcuts && !props.shortcuts->empty();
    const float scW = hasShortcuts ? (96.f + bodyGap) : 0.f;
    const float calTotalW = props.isRange ? (kCalendarWidth * 2.f + bodyGap) : kCalendarWidth;
    const float contentW = scW + calTotalW + bodyGap + timePaneW;

    Date selStart = state.draftStart.date;
    Date selEnd = state.draftEnd.date;
    if (props.isRange && state.pickingEnd) {
        selStart = state.draftStart.date;
        selEnd = state.hover.set ? state.hover : Date{};
    }
    if (selStart.set && selEnd.set && compareDate(selStart, selEnd) > 0) std::swap(selStart, selEnd);

    auto makePanelProps = [&](int year, int month, bool isRight) {
        DatePanelProps dp;
        dp.year = year;
        dp.month = month;
        dp.view = isRight ? 0 : state.view;
        dp.selected = selStart;
        dp.endSelected = selEnd;
        dp.range = props.isRange;
        dp.disabledDate = props.disabledDate;
        dp.onHover = [st](const Date& d) {
            DateTimeState s = st.peek();
            if (s.hover.set == d.set && (!d.set || sameDate(s.hover, d))) return;
            s.hover = d;
            st.set(s);
        };
        dp.onPick = [st, props](const Date& d) {
            if (props.disabledDate && props.disabledDate(d)) return;
            DateTimeState s = st.peek();
            if (!props.isRange) {
                s.draftStart.date = d;
                if (!s.draftStart.time.set) {
                    s.draftStart.time = props.defaultTime.set ? props.defaultTime : TimeOfDay{ 0, 0, 0, true };
                }
                s.viewYear = d.year;
                s.viewMonth = d.month;
                st.set(s);
                return;
            }
            if (!s.pickingEnd) {
                s.draftStart.date = d;
                if (!s.draftStart.time.set) {
                    s.draftStart.time = props.defaultTime.set ? props.defaultTime : TimeOfDay{ 0, 0, 0, true };
                }
                s.draftEnd.date = Date{};
                s.pickingEnd = true;
                s.activeTimePane = 0;
            } else {
                s.draftEnd.date = d;
                if (!s.draftEnd.time.set) {
                    s.draftEnd.time = props.defaultEndTime.set ? props.defaultEndTime : TimeOfDay{ 23, 59, 59, true };
                }
                if (compareDate(s.draftStart.date, s.draftEnd.date) > 0) {
                    std::swap(s.draftStart.date, s.draftEnd.date);
                }
                s.pickingEnd = false;
            }
            st.set(s);
        };
        dp.onMonthDelta = [st](int delta) {
            DateTimeState s = st.peek();
            const Date n = addMonths(makeDate(s.viewYear, s.viewMonth, 1), delta);
            s.viewYear = std::clamp(n.year, 1, 9999);
            s.viewMonth = n.month;
            const Date r = addMonths(makeDate(s.viewYear, s.viewMonth, 1), 1);
            s.rightYear = r.year;
            s.rightMonth = r.month;
            st.set(s);
        };
        dp.onYearDelta = [st](int delta) {
            DateTimeState s = st.peek();
            s.viewYear = std::clamp(s.viewYear + delta, 1, 9999);
            const Date r = addMonths(makeDate(s.viewYear, s.viewMonth, 1), 1);
            s.rightYear = r.year;
            s.rightMonth = r.month;
            st.set(s);
        };
        if (!isRight) {
            dp.onJump = [st](int y, int mo) {
                DateTimeState s = st.peek();
                s.viewYear = y;
                s.viewMonth = mo;
                s.view = 0;
                const Date r = addMonths(makeDate(s.viewYear, s.viewMonth, 1), 1);
                s.rightYear = r.year;
                s.rightMonth = r.month;
                st.set(s);
            };
            dp.onView = [st](int v) {
                st.mutate().view = v;
                st.touch();
            };
        }
        return dp;
    };

    EmitOverlay(os, panel, panelMod, [&] {
        // 顶部草稿预览栏（range 模式可切换编辑 开始时间 / 结束时间 滚轮）
        Row(Modifier{}.fixedWidth(contentW).justifyContent(Justify::SpaceBetween).alignItems(Align::Center), [&] {
            FontSpec infoFont = Tok::font(Tk::kFontBase);
            infoFont.size = Tok::number(Tk::kFontSizeXs);
            infoFont.lineHeight = 0.f;
            if (!props.isRange) {
                const std::wstring preview = state.draftStart.set() ? formatDateTime(state.draftStart, fmt) : ph;
                Text(TextProps{ .content = preview,
                                .color = state.draftStart.set() ? Tk::kColorTextPrimary : Tk::kColorTextPlaceholder,
                                .fontSpec = &infoFont });
            } else {
                Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                    Button(ButtonProps{ .label = tt.startTitle + L": " +
                                                 (state.draftStart.set() ? formatDateTime(state.draftStart, fmt) : L"--"),
                                        .type = state.activeTimePane == 0 ? ButtonType::Primary : ButtonType::Default,
                                        .size = ControlSize::Sm,
                                        .onClick = [st, is12h] {
                                            DateTimeState s = st.peek();
                                            s.activeTimePane = 0;
                                            const TimeOfDay& tRef = s.draftStart.time.set ? s.draftStart.time : TimeOfDay{ 0, 0, 0, true };
                                            initDateTimePaneOffsets(s.timeOffsets, 0, tRef, is12h);
                                            st.set(s);
                                        },
                                        .plain = true });
                    Button(ButtonProps{ .label = tt.endTitle + L": " +
                                                 (state.draftEnd.set() ? formatDateTime(state.draftEnd, fmt) : L"--"),
                                        .type = state.activeTimePane == 1 ? ButtonType::Primary : ButtonType::Default,
                                        .size = ControlSize::Sm,
                                        .onClick = [st, is12h] {
                                            DateTimeState s = st.peek();
                                            s.activeTimePane = 1;
                                            const TimeOfDay& tRef = s.draftEnd.time.set ? s.draftEnd.time : TimeOfDay{ 23, 59, 59, true };
                                            initDateTimePaneOffsets(s.timeOffsets, 1, tRef, is12h);
                                            st.set(s);
                                        },
                                        .plain = true });
                });
            }
        });

        Box(Modifier{}.fixedWidth(contentW).fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));

        Row(Modifier{}.gapSize(bodyGap).alignItems(Align::Start), [&] {
            if (hasShortcuts) {
                Column(Modifier{}.fixedWidth(96.f).gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                    for (const DateTimeShortcut& sc : *props.shortcuts) {
                        Button(ButtonProps{ .label = sc.label, .type = ButtonType::Text, .size = ControlSize::Sm,
                                            .onClick = [setOpenFn, props, sc] {
                                                if (!props.isRange) {
                                                    if (props.onChange) props.onChange(sc.value);
                                                } else if (props.onChangeRange) {
                                                    DateTime a = sc.value, b = sc.endValue.set() ? sc.endValue : sc.value;
                                                    if (compareDateTime(a, b) > 0) std::swap(a, b);
                                                    props.onChangeRange(a, b);
                                                }
                                                setOpenFn(false);
                                            } });
                    }
                });
            }
            DatePanel(makePanelProps(state.viewYear, state.viewMonth, false));
            if (props.isRange) {
                DatePanel(makePanelProps(state.rightYear, state.rightMonth, true));
            }
            emitInlineTimeColumns(props, st, state, props.isRange ? state.activeTimePane : 0, hasSeconds, is12h);
        });

        Box(Modifier{}.fixedWidth(contentW).fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));

        Row(Modifier{}.fixedWidth(contentW).justifyContent(Justify::SpaceBetween).alignItems(Align::Center), [&] {
            if (props.showNow && !props.isRange) {
                Button(ButtonProps{ .label = tt.now, .type = ButtonType::Text, .size = ControlSize::Sm,
                                    .onClick = [setOpenFn, props] {
                                        const DateTime now = nowDateTime();
                                        if (props.disabledDate && props.disabledDate(now.date)) return;
                                        if (props.onChange) props.onChange(now);
                                        setOpenFn(false);
                                    } });
            } else {
                Box(Modifier{}.fixedWidth(1.f).fixedHeight(1.f));
            }
            Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                if (props.clearable && !props.readonly) {
                    Button(ButtonProps{ .label = loc.clear, .type = ButtonType::Text, .size = ControlSize::Sm,
                                        .onClick = clearFn });
                }
                Button(ButtonProps{ .label = loc.confirm, .type = ButtonType::Primary, .size = ControlSize::Sm,
                                    .disabled = props.isRange ? (!state.draftStart.date.set || !state.draftEnd.date.set)
                                                              : !state.draftStart.date.set,
                                    .onClick = commitFn,
                                    .plain = true });
            });
        });
    });
}

}  // namespace el::ui
