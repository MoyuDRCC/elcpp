// 月网格面板与月历：6×7 日格 / 周高亮 / 月 / 季度 / 年网格、快速切换、区间高亮与键盘导航。
#include "el/widgets/calendar.h"

#include "date_model.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

constexpr float kCellSize = 32.f;
constexpr float kCellGap = 4.f;
constexpr float kCellInset = 1.f;
constexpr float kPanelContentW = kCellSize * 7.f + kCellGap * 6.f;  // 248 DIP
constexpr float kHeaderHeight = 28.f;
constexpr float kWeekHeight = 24.f;
constexpr float kNavSize = 24.f;
constexpr float kQuickGapX = 7.f;
constexpr float kQuickGapY = 8.f;
constexpr float kMonthCellWidth = 78.f;
constexpr float kQuarterCellWidth = 120.f;

bool isPeriodType(DatePickerType m) {
    return m == DatePickerType::Month || m == DatePickerType::Months || m == DatePickerType::MonthRange ||
           m == DatePickerType::Year || m == DatePickerType::Years || m == DatePickerType::YearRange ||
           m == DatePickerType::Quarter || m == DatePickerType::Quarters || m == DatePickerType::QuarterRange;
}

int initialViewForMode(DatePickerType m) {
    if (m == DatePickerType::Month || m == DatePickerType::Months || m == DatePickerType::MonthRange) return 1;
    if (m == DatePickerType::Year || m == DatePickerType::Years || m == DatePickerType::YearRange) return 2;
    if (m == DatePickerType::Quarter || m == DatePickerType::Quarters || m == DatePickerType::QuarterRange) return 3;
    return 0;
}

// ---- 日 / 月 / 季 / 年格 ----
struct DayCellVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    bool selected = false;
    bool inRange = false;
    bool today = false;
    bool outside = false;
    bool disabled = false;
    bool cursor = false;
    float width = kCellSize;
    float height = kCellSize;
};

Size measureDayCell(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const DayCellVisual*>(raw);
    return { v.width, v.height };
}

void drawDayCell(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const DayCellVisual*>(raw);
    const bool hovered = !v.disabled && (v.state & kHover) != 0;
    const float radius = Tok::number(Tk::kRadiusMd);
    const Rect pill = v.bounds.inset(kCellInset);

    if (v.selected) c.fillRoundRect(pill, radius, Tok::color(Tk::kColorPrimary));
    else if (v.inRange) c.fillRoundRect(pill, radius, Tok::color(Tk::kColorPrimarySubtle));
    else if (hovered) c.fillRoundRect(pill, radius, Tok::color(Tk::kColorBgHover));

    if (v.cursor) {
        if (v.selected) {
            // 选中底色与主题主色重合：内缩 1.5px 绘高对比反色细环，保证键盘光标不隐身且不外扩
            const float inset = 1.5f;
            c.strokeRoundRect(pill.inset(inset), std::max(0.f, radius - inset),
                              Tok::color(Tk::kColorTextOnPrimary).withAlpha(0.9f), 1.f);
        } else {
            c.strokeRoundRect(pill, radius,
                              Tok::color(Tk::kColorBorderFocus).withAlpha(0.85f),
                              std::max(1.f, Tok::number(Tk::kInputBorderWidthFocus)));
        }
    } else if (v.today && !v.selected) {
        c.strokeRoundRect(pill, radius,
                          Tok::color(Tk::kColorPrimary).withAlpha(v.disabled ? 0.35f : 0.75f),
                          Tok::number(Tk::kBorderWidth));
    }

    Color fg = Tok::color(Tk::kColorTextRegular);
    if (v.disabled) fg = Tok::color(Tk::kColorTextDisabled);
    else if (v.selected) fg = Tok::color(Tk::kColorTextOnPrimary);
    else if (v.inRange) fg = Tok::color(Tk::kColorPrimary);
    else if (v.today) fg = Tok::color(Tk::kColorPrimary);
    else if (v.outside) fg = Tok::color(Tk::kColorTextPlaceholder);

    FontSpec font = v.font;
    if (v.selected || v.today) font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    paintText(c, v.label, font, pill, fg, Align::Center, false, true);
}

// ---- 头部按钮（支持双箭头 « / » 年跳转）----
struct PanelActionVisual : VisualBase {
    std::wstring label;
    std::wstring icon;
    bool doubleChevron = false;
    FontSpec font;
    float iconSize = 0.f;
    float radius = 0.f;
    float height = 0.f;
    float padX = 0.f;
};

Size measurePanelAction(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const PanelActionVisual*>(raw);
    if (!v.icon.empty()) return { kNavSize, kNavSize };
    return { measureText(v.label, v.font, kInfinity, false).w + v.padX * 2.f, v.height };
}

void drawPanelAction(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PanelActionVisual*>(raw);
    const bool hovered = (v.state & kHover) != 0;
    const bool pressed = (v.state & kActive) != 0;
    if (hovered || pressed) {
        c.fillRoundRect(v.bounds, v.radius,
                        Tok::color(pressed ? Tk::kColorBgActive : Tk::kColorBgHover));
    }
    const Color fg = Tok::color(hovered ? Tk::kColorTextPrimary : Tk::kColorTextRegular);
    if (v.icon.empty()) {
        paintText(c, v.label, v.font, v.bounds, fg, Align::Center, false, true);
        return;
    }
    const float sz = v.doubleChevron ? v.iconSize * 0.85f : v.iconSize;
    const float cx = v.bounds.x + (v.bounds.w - sz) * 0.5f;
    const float cy = v.bounds.y + (v.bounds.h - sz) * 0.5f;
    if (v.doubleChevron) {
        c.drawSvg(SvgRef{ v.icon.c_str() }, Rect{ cx - 2.8f, cy, sz, sz }, fg);
        c.drawSvg(SvgRef{ v.icon.c_str() }, Rect{ cx + 2.8f, cy, sz, sz }, fg);
    } else {
        c.drawSvg(SvgRef{ v.icon.c_str() }, Rect{ cx, cy, sz, sz }, fg);
    }
}

void emitPanelAction(std::wstring label, std::wstring icon, std::function<void()> onClick, bool doubleChevron = false) {
    auto v = std::make_shared<PanelActionVisual>();
    v->label = std::move(label);
    v->icon = std::move(icon);
    v->doubleChevron = doubleChevron;
    v->font = Tok::font(Tk::kFontBase);
    v->font.size = Tok::number(Tk::kFontSizeXs);
    v->font.lineHeight = 0.f;
    v->iconSize = Tok::number(Tk::kIconSm);
    v->radius = Tok::number(Tk::kRadiusSm);
    v->height = kHeaderHeight;
    v->padX = Tok::number(Tk::kSpaceSm);

    EmitSpec spec;
    spec.kind = ComponentKind::Calendar;
    spec.visual = v;
    spec.measure = measurePanelAction;
    spec.draw = drawPanelAction;
    Modifier m = Modifier{}.fixedHeight(kNavSize);
    if (onClick) {
        spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
        spec.onEvent = makeClickHandler(std::move(onClick));
        m.cursorShape(CursorShape::Hand);
    }
    Emit(spec, m);
}

// ---- 区间与多选判定 ----
bool insideSpan(const Date& a, const Date& b, const Date& d) {
    return compareDate(d, a) > 0 && compareDate(d, b) < 0;
}

bool isDateDisabled(const DatePanelProps& p, const Date& date) {
    return p.disabled || (p.disabledDate && p.disabledDate(date));
}

bool matchMultiDay(const std::vector<Date>* vec, const Date& d) {
    if (!vec) return false;
    for (const Date& x : *vec) {
        if (sameDate(x, d)) return true;
    }
    return false;
}

bool matchMultiMonth(const std::vector<Date>* vec, int year, int month) {
    if (!vec) return false;
    for (const Date& x : *vec) {
        if (x.set && x.year == year && x.month == month) return true;
    }
    return false;
}

bool matchMultiYear(const std::vector<Date>* vec, int year) {
    if (!vec) return false;
    for (const Date& x : *vec) {
        if (x.set && x.year == year) return true;
    }
    return false;
}

bool matchMultiQuarter(const std::vector<Date>* vec, int year, int q) {
    if (!vec) return false;
    for (const Date& x : *vec) {
        if (x.set && x.year == year && quarterOf(x.month) == q) return true;
    }
    return false;
}

// ---- 单日格 ----
void emitDayCell(const DatePanelProps& p, const Date& date, const Date& today) {
    const bool disabled = isDateDisabled(p, date);
    bool selected = sameDate(date, p.selected) || sameDate(date, p.endSelected);
    bool inRange = p.range && p.selected.set && p.endSelected.set && insideSpan(p.selected, p.endSelected, date);
    if (p.mode == DatePickerType::Dates && matchMultiDay(p.multiSelected, date)) {
        selected = true;
    } else if (p.mode == DatePickerType::Week) {
        if (p.selected.set) {
            Date mon{}, sun{};
            weekBounds(p.selected, &mon, &sun);
            if (sameDate(date, mon) || sameDate(date, sun)) selected = true;
            else if (compareDate(date, mon) > 0 && compareDate(date, sun) < 0) inRange = true;
        }
        if (!selected && !inRange && p.hover.set) {
            Date hMon{}, hSun{};
            weekBounds(p.hover, &hMon, &hSun);
            if (compareDate(date, hMon) >= 0 && compareDate(date, hSun) <= 0) inRange = true;
        }
    }
    const bool cursor = p.cursor.set && sameDate(date, p.cursor);

    auto v = std::make_shared<DayCellVisual>();
    v->label = p.formatter ? p.formatter(date) : std::to_wstring(date.day);
    v->font = Tok::font(Tk::kFontBase);
    v->selected = selected;
    v->inRange = inRange;
    v->today = sameDate(date, today);
    v->outside = date.month != p.month || date.year != p.year;
    v->disabled = disabled;
    v->cursor = cursor;

    EmitSpec spec;
    spec.kind = ComponentKind::Calendar;
    spec.visual = v;
    spec.measure = measureDayCell;
    spec.draw = drawDayCell;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
    Semantics sem;
    sem.role = Role::Button;
    sem.label = formatDate(date, L"yyyy-MM-dd");
    sem.selected = selected;
    sem.disabled = disabled;
    spec.semantics = &sem;

    Modifier cm = Modifier{}.fixedWidth(kCellSize).fixedHeight(kCellSize);
    if (!disabled) {
        spec.onEvent = [p, date](Event& e) -> bool {
            switch (e.type) {
                case EventType::PointerEnter:
                    if (p.onHover) p.onHover(date);
                    return false;
                case EventType::PointerDown:
                    if (e.button != 0) return false;
                    e.stop();
                    return true;
                case EventType::PointerUp:
                    if (e.button != 0 || !e.insideBounds()) return false;
                    if (p.onPick) p.onPick(date);
                    e.stop();
                    return true;
                default: return false;
            }
        };
        cm.cursorShape(CursorShape::Hand);
    } else {
        cm.cursorShape(CursorShape::NotAllowed);
    }

    if (!p.dateCell) {
        Emit(spec, cm);
        return;
    }
    spec.layout = LayoutKind::Stack;
    const CalendarCell cell{ date, sameDate(date, today), selected, inRange, disabled };
    Emit(spec, cm, [&] { Provide(cell, [&] { p.dateCell(); }); });
}

// ---- 年/月/季度选择格 ----
void emitPeriodCell(const DatePanelProps& p, std::wstring label, const Date& cellDate,
                    bool selected, bool inRange, bool today, bool cursor, bool outside,
                    float width, float height, std::function<void()> onClick) {
    const bool disabled = isDateDisabled(p, cellDate);
    auto v = std::make_shared<DayCellVisual>();
    v->label = std::move(label);
    v->font = Tok::font(Tk::kFontBase);
    v->selected = selected;
    v->inRange = inRange;
    v->today = today;
    v->outside = outside;
    v->disabled = disabled;
    v->cursor = cursor;
    v->width = width;
    v->height = height;

    EmitSpec spec;
    spec.kind = ComponentKind::Calendar;
    spec.visual = v;
    spec.measure = measureDayCell;
    spec.draw = drawDayCell;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
    Semantics sem;
    sem.role = Role::Button;
    sem.label = v->label;
    sem.selected = selected;
    sem.disabled = disabled;
    spec.semantics = &sem;

    Modifier cm = Modifier{}.fixedWidth(width).fixedHeight(height);
    if (!disabled) {
        spec.onEvent = [p, cellDate, onClick = std::move(onClick)](Event& e) -> bool {
            switch (e.type) {
                case EventType::PointerEnter:
                    if (p.onHover) p.onHover(cellDate);
                    return false;
                case EventType::PointerDown:
                    if (e.button != 0) return false;
                    e.stop();
                    return true;
                case EventType::PointerUp:
                    if (e.button != 0 || !e.insideBounds()) return false;
                    if (onClick) onClick();
                    e.stop();
                    return true;
                default: return false;
            }
        };
        cm.cursorShape(CursorShape::Hand);
    } else {
        cm.cursorShape(CursorShape::NotAllowed);
    }
    Emit(spec, std::move(cm));
}

// ---- 头部 ----
void emitHeader(const DatePanelProps& p) {
    const auto& text = dateText();
    const bool allowJumpView = p.onView != nullptr;
    Row(Modifier{}.fixedWidth(kPanelContentW).fixedHeight(kHeaderHeight)
            .justifyContent(Justify::SpaceBetween).alignItems(Align::Center),
        [&] {
            if (p.view == 0) {
                Row(Modifier{}.gapSize(2.f).alignItems(Align::Center), [&] {
                    if (p.onYearDelta) {
                        emitPanelAction({}, Tok::text(Tk::kIconChevronLeft), [p] { p.onYearDelta(-1); }, true);
                    }
                    if (p.onMonthDelta) {
                        emitPanelAction({}, Tok::text(Tk::kIconChevronLeft), [p] { p.onMonthDelta(-1); });
                    }
                });
                const std::wstring year = localeFormat(text.yearLabel, { std::to_wstring(p.year) });
                const std::wstring month = localeFormat(text.monthLabel, { std::to_wstring(p.month) });
                Row(Modifier{}.gapSize(2.f).alignItems(Align::Center), [&] {
                    if (allowJumpView) {
                        emitPanelAction(year, {}, [p] { p.onView(2); });
                        emitPanelAction(month, {}, [p] { p.onView(1); });
                    } else {
                        emitPanelAction(year, {}, {});
                        emitPanelAction(month, {}, {});
                    }
                    if (p.showToday && p.onToday) {
                        emitPanelAction(text.today, {}, [p] { p.onToday(); });
                    }
                });
                Row(Modifier{}.gapSize(2.f).alignItems(Align::Center), [&] {
                    if (p.onMonthDelta) {
                        emitPanelAction({}, Tok::text(Tk::kIconChevronRight), [p] { p.onMonthDelta(1); });
                    }
                    if (p.onYearDelta) {
                        emitPanelAction({}, Tok::text(Tk::kIconChevronRight), [p] { p.onYearDelta(1); }, true);
                    }
                });
                return;
            }
            if (p.view == 1 || p.view == 3) {   // 月选择 / 季度选择：按年翻页
                const std::wstring year = localeFormat(text.yearLabel, { std::to_wstring(p.year) });
                emitPanelAction({}, Tok::text(Tk::kIconChevronLeft),
                                p.onYearDelta ? std::function<void()>([p] { p.onYearDelta(-1); })
                                              : std::function<void()>{},
                                true);
                if (allowJumpView) {
                    emitPanelAction(year, {}, [p] { p.onView(2); });
                } else {
                    emitPanelAction(year, {}, {});
                }
                emitPanelAction({}, Tok::text(Tk::kIconChevronRight),
                                p.onYearDelta ? std::function<void()>([p] { p.onYearDelta(1); })
                                              : std::function<void()>{},
                                true);
                return;
            }
            // 年选择：10 年为一页（EP 对照 Decade 网格）
            const int start = (p.year / 10) * 10;
            const std::wstring range = localeFormat(text.yearRange, { std::to_wstring(start),
                                                                     std::to_wstring(start + 9) });
            emitPanelAction({}, Tok::text(Tk::kIconChevronLeft),
                            p.onYearDelta ? std::function<void()>([p] { p.onYearDelta(-10); })
                                          : std::function<void()>{},
                            true);
            emitPanelAction(range, {}, {});
            emitPanelAction({}, Tok::text(Tk::kIconChevronRight),
                            p.onYearDelta ? std::function<void()>([p] { p.onYearDelta(10); })
                                          : std::function<void()>{},
                            true);
        });
}

// ---- 日视图：星期行 + 6×7 网格 ----
void emitDayView(const DatePanelProps& p) {
    const auto& text = dateText();
    const Date today = todayDate();

    Column(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Row(Modifier{}.fixedWidth(kPanelContentW).fixedHeight(kWeekHeight).gapSize(kCellGap)
                .justifyContent(Justify::Center),
            [&] {
                FontSpec font = Tok::font(Tk::kFontBase);
                font.size = Tok::number(Tk::kFontSizeXs);
                font.lineHeight = 0.f;
                for (int i = 0; i < 7; ++i) {
                    Text(TextProps{ text.weekdays[i], Tk::kFontBase, Tk::kColorTextSecondary, 1, true, false,
                                    Align::Center, &font },
                         Modifier{}.fixedWidth(kCellSize).fixedHeight(kWeekHeight));
                }
            });

        Date cells[42];
        monthGrid(p.year, p.month, cells);
        EmitSpec grid;
        grid.kind = ComponentKind::Calendar;
        grid.layout = LayoutKind::Column;
        if (p.onHover) {
            grid.onEvent = [onHover = p.onHover](Event& e) -> bool {
                if (e.type == EventType::PointerLeave) onHover(Date{});
                return false;
            };
        }
        Emit(grid, Modifier{}.gapSize(kCellGap), [&] {
            for (int row = 0; row < 6; ++row) {
                Row(Modifier{}.gapSize(kCellGap).justifyContent(Justify::Center), [&] {
                    for (int col = 0; col < 7; ++col) emitDayCell(p, cells[row * 7 + col], today);
                });
            }
        });
    });
}

// ---- 月视图：3 列 × 4 行 ----
void emitMonthView(const DatePanelProps& p) {
    const auto& text = dateText();
    const Date today = todayDate();
    const bool directPickMonth = p.mode == DatePickerType::Month || p.mode == DatePickerType::Months ||
                                 p.mode == DatePickerType::MonthRange;

    EmitSpec grid;
    grid.kind = ComponentKind::Calendar;
    grid.layout = LayoutKind::Column;
    if (p.onHover) {
        grid.onEvent = [onHover = p.onHover](Event& e) -> bool {
            if (e.type == EventType::PointerLeave) onHover(Date{});
            return false;
        };
    }
    Emit(grid, Modifier{}.gapSize(kQuickGapY), [&] {
        for (int row = 0; row < 4; ++row) {
            Row(Modifier{}.gapSize(kQuickGapX).justifyContent(Justify::Center), [&] {
                for (int col = 0; col < 3; ++col) {
                    const int month = row * 3 + col + 1;
                    const Date cellDate = makeDate(p.year, month, 1);
                    const int ym = p.year * 12 + month;
                    bool selected = false;
                    bool inRange = false;
                    if (directPickMonth) {
                        const bool s1 = p.selected.set && p.selected.year == p.year && p.selected.month == month;
                        const bool s2 = p.endSelected.set && p.endSelected.year == p.year && p.endSelected.month == month;
                        selected = s1 || s2 || matchMultiMonth(p.multiSelected, p.year, month);
                        if (p.range && p.selected.set && p.endSelected.set) {
                            const int a = p.selected.year * 12 + p.selected.month;
                            const int b = p.endSelected.year * 12 + p.endSelected.month;
                            inRange = ym > std::min(a, b) && ym < std::max(a, b);
                        }
                    } else {
                        selected = month == p.month;
                    }
                    const bool isThisMonth = today.year == p.year && today.month == month;
                    const bool isCursor = directPickMonth && p.cursor.set &&
                                          p.cursor.year == p.year && p.cursor.month == month;
                    emitPeriodCell(p, text.months[month - 1], cellDate, selected, inRange, isThisMonth, isCursor,
                                   false, kMonthCellWidth, kCellSize, [p, directPickMonth, cellDate, month] {
                                       if (directPickMonth && p.onPick) p.onPick(cellDate);
                                       else if (p.onJump) p.onJump(p.year, month);
                                   });
                }
            });
        }
    });
}

// ---- 年视图：3 列 × 4 行（前 10 年为主，末两格延续下十年头两年并略浅提示）----
void emitYearView(const DatePanelProps& p) {
    const int start = (p.year / 10) * 10;
    const Date today = todayDate();
    const bool directPickYear = p.mode == DatePickerType::Year || p.mode == DatePickerType::Years ||
                                p.mode == DatePickerType::YearRange;

    EmitSpec grid;
    grid.kind = ComponentKind::Calendar;
    grid.layout = LayoutKind::Column;
    if (p.onHover) {
        grid.onEvent = [onHover = p.onHover](Event& e) -> bool {
            if (e.type == EventType::PointerLeave) onHover(Date{});
            return false;
        };
    }
    Emit(grid, Modifier{}.gapSize(kQuickGapY), [&] {
        for (int row = 0; row < 4; ++row) {
            Row(Modifier{}.gapSize(kQuickGapX).justifyContent(Justify::Center), [&] {
                for (int col = 0; col < 3; ++col) {
                    const int offset = row * 3 + col;
                    const int year = start + offset;
                    const bool outside = offset >= 10;
                    const Date cellDate = makeDate(std::clamp(year, 1, 9999), 1, 1);
                    bool selected = false;
                    bool inRange = false;
                    if (directPickYear) {
                        const bool s1 = p.selected.set && p.selected.year == year;
                        const bool s2 = p.endSelected.set && p.endSelected.year == year;
                        selected = s1 || s2 || matchMultiYear(p.multiSelected, year);
                        if (p.range && p.selected.set && p.endSelected.set) {
                            const int a = p.selected.year;
                            const int b = p.endSelected.year;
                            inRange = year > std::min(a, b) && year < std::max(a, b);
                        }
                    } else {
                        selected = year == p.year;
                    }
                    const bool isCurYear = today.year == year;
                    const bool isCursor = directPickYear && p.cursor.set && p.cursor.year == year;
                    const int targetView = initialViewForMode(p.mode);
                    emitPeriodCell(p, std::to_wstring(year), cellDate, selected, inRange, isCurYear, isCursor,
                                   outside, kMonthCellWidth, kCellSize,
                                   [p, directPickYear, cellDate, year, targetView] {
                                       if (directPickYear && p.onPick) {
                                           p.onPick(cellDate);
                                       } else if (targetView == 1 || targetView == 3) {
                                           // Month / Quarter 选择器从年视图挑好年份后退回月/季视图
                                           if (p.onYearDelta) p.onYearDelta(year - p.year);
                                           if (p.onView) p.onView(targetView);
                                       } else if (p.onJump) {
                                           p.onJump(year, p.month);
                                       }
                                   });
                }
            });
        }
    });
}

// ---- 季度视图：2 列 × 2 行 ----
void emitQuarterView(const DatePanelProps& p) {
    const auto& text = dateText();
    const Date today = todayDate();
    const int todayQ = quarterOf(today.month);

    EmitSpec grid;
    grid.kind = ComponentKind::Calendar;
    grid.layout = LayoutKind::Column;
    if (p.onHover) {
        grid.onEvent = [onHover = p.onHover](Event& e) -> bool {
            if (e.type == EventType::PointerLeave) onHover(Date{});
            return false;
        };
    }
    Emit(grid, Modifier{}.gapSize(kQuickGapY), [&] {
        for (int row = 0; row < 2; ++row) {
            Row(Modifier{}.gapSize(kQuickGapX + 1.f).justifyContent(Justify::Center), [&] {
                for (int col = 0; col < 2; ++col) {
                    const int q = row * 2 + col + 1;
                    const int firstMonth = (q - 1) * 3 + 1;
                    const Date cellDate = makeDate(p.year, firstMonth, 1);
                    const int yq = p.year * 4 + q;
                    const bool s1 = p.selected.set && p.selected.year == p.year && quarterOf(p.selected.month) == q;
                    const bool s2 = p.endSelected.set && p.endSelected.year == p.year && quarterOf(p.endSelected.month) == q;
                    const bool selected = s1 || s2 || matchMultiQuarter(p.multiSelected, p.year, q);
                    bool inRange = false;
                    if (p.range && p.selected.set && p.endSelected.set) {
                        const int a = p.selected.year * 4 + quarterOf(p.selected.month);
                        const int b = p.endSelected.year * 4 + quarterOf(p.endSelected.month);
                        inRange = yq > std::min(a, b) && yq < std::max(a, b);
                    }
                    const bool isCurQ = today.year == p.year && todayQ == q;
                    const bool isCursor = p.cursor.set && p.cursor.year == p.year && quarterOf(p.cursor.month) == q;
                    emitPeriodCell(p, text.quarters[q - 1], cellDate, selected, inRange, isCurQ, isCursor,
                                   false, kQuarterCellWidth, 40.f, [p, cellDate] {
                                       if (p.onPick) p.onPick(cellDate);
                                   });
                }
            });
        }
    });
}

struct CalendarState {
    int year = 0;
    int month = 0;
    int view = 0;
    Date cursor{};
    Date hover{};
};

}  // namespace

bool DatePanelKey(const DatePanelProps& p, Event& e) {
    if (e.type != EventType::KeyDown || p.disabled) return false;
    const Date base = p.cursor.set ? p.cursor : (p.selected.set ? p.selected : makeDate(p.year, p.month, 1));
    if (p.view == 0) {
        switch (e.vk) {
            case Key::kLeft:
                if (p.onCursor) p.onCursor(addDays(base, -1));
                break;
            case Key::kRight:
                if (p.onCursor) p.onCursor(addDays(base, 1));
                break;
            case Key::kUp:
                if (p.onCursor) p.onCursor(addDays(base, -7));
                break;
            case Key::kDown:
                if (p.onCursor) p.onCursor(addDays(base, 7));
                break;
            case Key::kPageUp:
                if (p.onCursor) p.onCursor(addMonths(base, -1));
                break;
            case Key::kPageDown:
                if (p.onCursor) p.onCursor(addMonths(base, 1));
                break;
            case Key::kEnter:
                if (isDateDisabled(p, base)) return false;
                if (p.onPick) p.onPick(base);
                break;
            default: return false;
        }
        e.stop();
        return true;
    }

    // 月 / 年 / 季视图键盘导航
    const int stepCol = p.view == 3 ? 2 : 3;
    const Date periodBase = p.cursor.set ? p.cursor : makeDate(p.year, p.month, 1);
    int stepMonths = 0;
    if (p.view == 1) {
        if (e.vk == Key::kLeft) stepMonths = -1;
        else if (e.vk == Key::kRight) stepMonths = 1;
        else if (e.vk == Key::kUp) stepMonths = -stepCol;
        else if (e.vk == Key::kDown) stepMonths = stepCol;
    } else if (p.view == 3) {
        if (e.vk == Key::kLeft) stepMonths = -3;
        else if (e.vk == Key::kRight) stepMonths = 3;
        else if (e.vk == Key::kUp) stepMonths = -6;
        else if (e.vk == Key::kDown) stepMonths = 6;
    } else if (p.view == 2) {
        if (e.vk == Key::kLeft) stepMonths = -12;
        else if (e.vk == Key::kRight) stepMonths = 12;
        else if (e.vk == Key::kUp) stepMonths = -36;
        else if (e.vk == Key::kDown) stepMonths = 36;
    }
    if (stepMonths != 0) {
        const Date next = addMonths(periodBase, stepMonths);
        if (p.onCursor) p.onCursor(makeDate(std::clamp(next.year, 1, 9999), next.month, 1));
        e.stop();
        return true;
    }
    if (e.vk == Key::kEnter) {
        const Date picked = makeDate(periodBase.year, periodBase.month, 1);
        if (isPeriodType(p.mode)) {
            if (isDateDisabled(p, picked)) return false;
            if (p.onPick) p.onPick(picked);
        } else {
            const int targetView = initialViewForMode(p.mode);
            if (p.view == 2 && (targetView == 1 || targetView == 3)) {
                if (p.onYearDelta) p.onYearDelta(periodBase.year - p.year);
                if (p.onView) p.onView(targetView);
            } else if (p.onJump) {
                p.onJump(periodBase.year, periodBase.month);
            }
        }
        e.stop();
        return true;
    }
    return false;
}

NodeRef DatePanel(const DatePanelProps& p) {
    EmitSpec spec;
    spec.kind = ComponentKind::Calendar;
    spec.layout = LayoutKind::Column;
    spec.focusable = !p.disabled;
    spec.customFocusRing = true;  // 日历内由活动日期格指示焦点，面板外沿不再叠加根焦环
    spec.onEvent = [p](Event& e) -> bool { return DatePanelKey(p, e); };
    return Emit(spec, Modifier{}.fixedWidth(kPanelContentW).gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        emitHeader(p);
        if (p.view == 0) emitDayView(p);
        else if (p.view == 1) emitMonthView(p);
        else if (p.view == 3) emitQuarterView(p);
        else emitYearView(p);
    });
}

void Calendar(const CalendarProps& props, Modifier m) {
    State<CalendarState> st = UseState<CalendarState>(CalendarState{});
    const CalendarState state = st.get();
    const auto& text = dateText();
    const Date today = todayDate();
    const Date anchor = props.value.set ? props.value : today;
    const int year = state.year > 0 ? state.year : anchor.year;
    const int month = state.month > 0 ? state.month : anchor.month;
    const Date cursor = state.cursor.set ? state.cursor : anchor;

    Date panelStart = props.value;
    Date panelEnd = props.endValue;
    if (props.range && state.hover.set && !props.endValue.set) panelEnd = state.hover;
    if (panelStart.set && panelEnd.set && compareDate(panelStart, panelEnd) > 0) {
        std::swap(panelStart, panelEnd);
    }

    DatePanelProps panel;
    panel.year = year;
    panel.month = month;
    panel.view = state.view;
    panel.selected = panelStart;
    panel.endSelected = panelEnd;
    panel.cursor = cursor;
    panel.range = props.range;
    panel.disabledDate = props.disabledDate;
    panel.formatter = props.formatter;
    panel.dateCell = props.dateCell;
    panel.onView = [st](int view) {
        CalendarState s = st.peek();
        s.view = view;
        st.set(s);
    };
    panel.onPick = [props, st](const Date& date) {
        if (props.disabledDate && props.disabledDate(date)) return;
        CalendarState s = st.peek();
        s.cursor = date;
        s.year = date.year;
        s.month = date.month;
        st.set(s);
        if (props.onChange) props.onChange(date);
    };
    panel.onHover = [st](const Date& date) {
        CalendarState s = st.peek();
        if (s.hover.set == date.set && (!date.set || sameDate(s.hover, date))) return;
        s.hover = date;
        st.set(s);
    };
    panel.onCursor = [st](const Date& date) {
        CalendarState s = st.peek();
        s.cursor = date;
        s.year = date.year;
        s.month = date.month;
        st.set(s);
    };
    const bool yearStep = props.controllerType == CalendarController::Year;
    const int baseYear = year;
    const int baseMonth = month;
    panel.onMonthDelta = [st, yearStep, baseYear, baseMonth](int delta) {
        CalendarState s = st.peek();
        const Date from = makeDate(s.year > 0 ? s.year : baseYear, s.month > 0 ? s.month : baseMonth, 1);
        const Date next = addMonths(from, yearStep ? delta * 12 : delta);
        s.year = std::clamp(next.year, 1, 9999);
        s.month = next.month;
        st.set(s);
    };
    panel.onYearDelta = [st, baseYear, baseMonth](int delta) {
        CalendarState s = st.peek();
        if (s.month <= 0) s.month = baseMonth;
        s.year = std::clamp((s.year > 0 ? s.year : baseYear) + delta, 1, 9999);
        st.set(s);
    };
    panel.onJump = [st](int jumpYear, int jumpMonth) {
        CalendarState s = st.peek();
        s.year = jumpYear;
        s.month = jumpMonth;
        s.view = 0;
        st.set(s);
    };
    panel.onToday = [st] {
        const Date date = todayDate();
        CalendarState s = st.peek();
        s.cursor = date;
        s.year = date.year;
        s.month = date.month;
        st.set(s);
    };

    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kCardRadius);
    surf->bg = Tok::color(Tk::kColorBgCard);
    surf->border = Tok::color(Tk::kColorBorderBase);
    surf->shadow = &detail::kCardShadow;

    if (!(m.set & kModPadding)) m.padding(Tok::number(Tk::kCardPadding));
    if (!(m.set & kModGap)) m.gapSize(Tok::number(Tk::kSpaceSm));
    if (!(m.set & kModAlign)) m.alignItems(Align::Center);

    EmitSpec spec;
    spec.kind = ComponentKind::Calendar;
    spec.layout = LayoutKind::Column;
    spec.visual = surf;
    spec.draw = detail::drawSurface;
    Emit(spec, std::move(m), [&] {
        DatePanel(panel);
        if (props.range && panelStart.set && panelEnd.set) {
            const std::wstring span = formatDate(panelStart, L"yyyy-MM-dd") + text.rangeSeparator +
                                      formatDate(panelEnd, L"yyyy-MM-dd");
            FontSpec font = Tok::font(Tk::kFontBase);
            font.size = Tok::number(Tk::kFontSizeXs);
            font.lineHeight = 0.f;
            Text(TextProps{ span, Tk::kFontBase, Tk::kColorTextSecondary, 1, true, false, Align::Center, &font });
        }
    });
}

}  // namespace el::ui
