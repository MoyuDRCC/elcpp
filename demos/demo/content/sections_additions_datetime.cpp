// 组件规范 · 日期/时间/颜色/传输/上传/月历/轮播展示：
// 覆盖 DatePicker / DatePickerPanel / DateTimePicker / TimePicker / TimeSelect / Transfer / Upload / ColorPicker / ColorPickerPanel。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <cstdio>
#include <cwchar>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace showcase {
namespace {

void note(const std::wstring& text) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.lineHeight = 0.f;
    Text(TextProps{ .content = text, .color = Tk::kColorTextSecondary, .wrap = true, .fontSpec = &font });
}

std::wstring dateLabel(const Date& date) {
    if (!date.set) return L"未选择";
    wchar_t buf[24];
    std::swprintf(buf, std::size(buf), L"%04d-%02d-%02d", date.year, date.month, date.day);
    return buf;
}

std::wstring timeLabel(const TimeOfDay& time) {
    if (!time.set) return L"未选择";
    wchar_t buf[16];
    std::swprintf(buf, std::size(buf), L"%02d:%02d:%02d", time.hour, time.minute, time.second);
    return buf;
}

std::wstring dateTimeLabel(const DateTime& dt) {
    if (!dt.set()) return L"未选择";
    return dateLabel(dt.date) + L" " + timeLabel(dt.time);
}

// ---------------- 日期选择 ----------------

static const std::vector<DateShortcut> kSingleDateShortcuts = {
    { L"今天", { .year = 2026, .month = 11, .day = 27, .set = true }, {} },
    { L"昨天", { .year = 2026, .month = 11, .day = 26, .set = true }, {} },
    { L"一周前", { .year = 2026, .month = 11, .day = 20, .set = true }, {} },
};

static const std::vector<DateShortcut> kRangeDateShortcuts = {
    { L"本周窗口",
      { .year = 2026, .month = 11, .day = 23, .set = true },
      { .year = 2026, .month = 11, .day = 29, .set = true } },
    { L"月末十天",
      { .year = 2026, .month = 11, .day = 21, .set = true },
      { .year = 2026, .month = 11, .day = 30, .set = true } },
};

void demoDatePickerSingleRange() {
    auto release = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 24, .set = true });
    auto start = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 18, .set = true });
    auto end = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 21, .set = true });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
            DatePicker({ .value = release.get(),
                         .shortcuts = &kSingleDateShortcuts,
                         .onChange = [release](const Date& next) { release.set(next); } },
                       Mod().fixedWidth(175.f));
            DatePicker({ .value = start.get(),
                         .range = true,
                         .endValue = end.get(),
                         .shortcuts = &kRangeDateShortcuts,
                         .onChangeRange = [start, end](const Date& head, const Date& tail) {
                             start.set(head);
                             end.set(tail);
                         } },
                       Mod().fixedWidth(290.f));
        });
        note(L"发布日 " + dateLabel(release.get()) + L" · 冻结窗口 " + dateLabel(start.get()) +
             L" 至 " + dateLabel(end.get()) + L"（支持快捷选项、键盘分页与清除）");
    });
}

void demoDatePickerTypes() {
    auto weekVal = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 23, .set = true });
    auto monthVal = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 1, .set = true });
    auto yearVal = UseState<Date>(Date{ .year = 2026, .month = 1, .day = 1, .set = true });
    auto quarterVal = UseState<Date>(Date{ .year = 2026, .month = 10, .day = 1, .set = true });
    auto multiDays = UseState<std::vector<Date>>(std::vector<Date>{
        { .year = 2026, .month = 11, .day = 6, .set = true },
        { .year = 2026, .month = 11, .day = 13, .set = true },
    });
    auto mStart = UseState<Date>(Date{ .year = 2026, .month = 3, .day = 1, .set = true });
    auto mEnd = UseState<Date>(Date{ .year = 2026, .month = 8, .day = 1, .set = true });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            DatePicker({ .value = weekVal.get(), .placeholder = L"选周",
                         .onChange = [weekVal](const Date& d) { weekVal.set(d); },
                         .type = DatePickerType::Week },
                       Mod().fixedWidth(160.f));
            DatePicker({ .value = monthVal.get(), .placeholder = L"选月",
                         .onChange = [monthVal](const Date& d) { monthVal.set(d); },
                         .type = DatePickerType::Month },
                       Mod().fixedWidth(145.f));
            DatePicker({ .value = yearVal.get(), .placeholder = L"选年",
                         .onChange = [yearVal](const Date& d) { yearVal.set(d); },
                         .type = DatePickerType::Year },
                       Mod().fixedWidth(120.f));
            DatePicker({ .value = quarterVal.get(), .placeholder = L"选季度",
                         .onChange = [quarterVal](const Date& d) { quarterVal.set(d); },
                         .type = DatePickerType::Quarter },
                       Mod().fixedWidth(145.f));
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            DatePicker({ .placeholder = L"多选日期（Dates）",
                         .type = DatePickerType::Dates,
                         .values = &multiDays.get(),
                         .onChangeMulti = [multiDays](std::vector<Date> next) { multiDays.set(std::move(next)); } },
                       Mod().fixedWidth(240.f));
            DatePicker({ .value = mStart.get(), .endValue = mEnd.get(),
                         .onChangeRange = [mStart, mEnd](const Date& a, const Date& b) {
                             mStart.set(a);
                             mEnd.set(b);
                         },
                         .type = DatePickerType::MonthRange, .unlinkPanels = true },
                       Mod().fixedWidth(230.f));
        });
        note(L"涵盖 Week / Month / Year / Quarter / Dates 多选及 MonthRange（支持双面板独立翻页）");
    });
}

const Example kDatePickerExamples[] = {
    { "单日期、区间与快捷项",
      "支持 shortcuts 快捷预设、区间悬停防抖预览、双头箭头跨年切换及一键清空。", demoDatePickerSingleRange,
      R"cpp(DatePicker({ .value = release.get(), .shortcuts = &kSingleDateShortcuts,
             .onChange = [release](const Date& next) { release.set(next); } });
DatePicker({ .value = start.get(), .range = true, .endValue = end.get(),
             .shortcuts = &kRangeDateShortcuts,
             .onChangeRange = [start, end](const Date& head, const Date& tail) { ... } });
)cpp" },
    { "周 / 月 / 年 / 季度 / 多选与月范围",
      "DatePickerType 一键切换 Week、Month、Year、Quarter、Dates 多选及 MonthRange/YearRange/QuarterRange。",
      demoDatePickerTypes,
      R"cpp(DatePicker({ .value = weekVal.get(), .type = DatePickerType::Week, .onChange = ... });
DatePicker({ .values = &multiDays.get(), .type = DatePickerType::Dates, .onChangeMulti = ... });
DatePicker({ .value = mStart.get(), .endValue = mEnd.get(), .type = DatePickerType::MonthRange, .unlinkPanels = true });
)cpp" },
};

const ApiRow kDatePickerProps[] = {
    { "value / endValue / values", "Date / vector<Date>", "{}", "单选、范围终点及多选日期集合" },
    { "type", "DatePickerType", "Date", "Date / Dates / Week / Month / Months / Year / Years / Quarter / Quarters / *Range" },
    { "range / unlinkPanels / singlePanel", "bool", "false", "范围开关、双面板独立翻页或紧凑单面板" },
    { "format / rangeSeparator", "wstring_view", "yyyy-MM-dd / 至", "yyyy/MM/dd/WW/Q 格式化与范围连接符" },
    { "disabledDate / shortcuts / showToday / defaultValue", "props", "", "禁用校验、快捷侧栏、今天按钮与默认打开年月" },
    { "clearable / disabled / readonly / size", "bool / ControlSize", "true / false / Md", "自动继承 FormItemStatus" },
};

const ApiRow kDatePickerEvents[] = {
    { "onChange / onChangeRange / onChangeMulti", "callback", "", "单值、范围双端及多选集合变化回调" },
    { "onCalendarChange / onPanelChange / onVisibleChange", "callback", "", "范围首点、面板翻页与开合通知" },
    { "onClear / onFocus / onBlur", "void()", "", "清空与焦点进出事件" },
};

const char* const kDatePickerTokens[] = {
    "color.text.primary", "color.text.placeholder", "color.text.secondary", "color.text.disabled",
    "color.bg.card", "color.bg.page", "color.border.base", "color.border.focus", "color.primary",
    "color.primary.subtle", "color.bg.hover", "color.bg.active", "color.text.onPrimary",
    "input.height", "input.padding.x", "input.radius", "input.border.width", "input.border.width.focus",
    "control.height.sm", "control.height.lg", "control.padding.x.sm", "control.padding.x.lg",
    "icon.sm", "space.xs", "space.sm", "space.md", "space.lg", "radius.sm", "radius.md", "radius.lg",
    "border.width", "focus.ring.width", "font.base", "font.size.xs", "font.weight.medium", "z.dropdown",
};

// ---------------- 独立日期面板 ----------------

void demoDatePickerPanel() {
    auto picked = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 27, .set = true });
    auto monthPicked = UseState<Date>(Date{ .year = 2026, .month = 6, .day = 1, .set = true });

    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            DatePickerPanel({ .value = picked.get(),
                              .onChange = [picked](const Date& next) { picked.set(next); } });
            note(L"单日独立面板：" + dateLabel(picked.get()));
        });
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            DatePickerPanel({ .value = monthPicked.get(),
                              .type = DatePickerType::Month,
                              .onChange = [monthPicked](const Date& next) { monthPicked.set(next); } });
            note(L"月份独立面板：" + std::to_wstring(monthPicked.get().year) + L"-" +
                 std::to_wstring(monthPicked.get().month));
        });
    });
}

const Example kDatePickerPanelExamples[] = {
    { "内联日期面板（日 / 月视图）",
      "DatePickerPanel 可直接嵌入卡片、仪表盘筛选条或自定义浮层中，复用全部日/周/月/年/季度/范围能力。",
      demoDatePickerPanel,
      R"cpp(DatePickerPanel({ .value = picked.get(),
                  .onChange = [picked](const Date& next) { picked.set(next); } });
DatePickerPanel({ .value = monthPicked.get(), .type = DatePickerType::Month, .onChange = ... });
)cpp" },
};

const ApiRow kDatePickerPanelProps[] = {
    { "value / endValue / values / type", "props", "", "同 DatePicker（无触发器与弹出层外框）" },
    { "border / showToday / unlinkPanels / shortcuts", "bool / vector*", "true / true / false", "面板外观与快捷键支持" },
};

const ApiRow kDatePickerPanelEvents[] = {
    { "onChange / onChangeMulti / onChangeRange / onPanelChange", "callback", "", "点选或切换视图回调" },
};

const char* const kDatePickerPanelTokens[] = { "color.bg.card", "color.border.base", "color.primary",
                                               "color.primary.subtle", "radius.lg", "space.md" };

// ---------------- 日期时间选择 ----------------

static const std::vector<DateTimeShortcut> kDateTimeShortcuts = {
    { L"此刻",
      { { .year = 2026, .month = 11, .day = 27, .set = true }, { 9, 30, 0, true } },
      {} },
    { L"明早九点",
      { { .year = 2026, .month = 11, .day = 28, .set = true }, { 9, 0, 0, true } },
      {} },
};

void demoDateTimePicker() {
    auto single = UseState<DateTime>(DateTime{
        .date = { .year = 2026, .month = 11, .day = 27, .set = true },
        .time = { .hour = 14, .minute = 30, .second = 0, .set = true },
    });
    auto rStart = UseState<DateTime>(DateTime{
        .date = { .year = 2026, .month = 11, .day = 24, .set = true },
        .time = { .hour = 9, .minute = 0, .second = 0, .set = true },
    });
    auto rEnd = UseState<DateTime>(DateTime{
        .date = { .year = 2026, .month = 11, .day = 27, .set = true },
        .time = { .hour = 18, .minute = 0, .second = 0, .set = true },
    });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
            DateTimePicker({ .value = single.get(),
                             .shortcuts = &kDateTimeShortcuts,
                             .onChange = [single](const DateTime& dt) { single.set(dt); } },
                           Mod().fixedWidth(210.f));
            DateTimePicker({ .value = rStart.get(),
                             .isRange = true,
                             .endValue = rEnd.get(),
                             .defaultTime = { 9, 0, 0, true },
                             .defaultEndTime = { 18, 0, 0, true },
                             .onChangeRange = [rStart, rEnd](const DateTime& a, const DateTime& b) {
                                 rStart.set(a);
                                 rEnd.set(b);
                             } },
                           Mod().fixedWidth(350.f));
        });
        note(L"单点 " + dateTimeLabel(single.get()) + L" · 区间 " + dateTimeLabel(rStart.get()) +
             L" 至 " + dateTimeLabel(rEnd.get()) + L"（草稿编辑点确定生效）");
    });
}

const Example kDateTimePickerExamples[] = {
    { "单日期时间与日期时间范围",
      "左：日历与时分秒滚轮同框编辑，支持此刻与 shortcuts；右：范围模式顶部切换调整起始/结束时间，未选中带入 defaultTime。",
      demoDateTimePicker,
      R"cpp(DateTimePicker({ .value = single.get(), .shortcuts = &kDateTimeShortcuts,
                 .onChange = [single](const DateTime& dt) { single.set(dt); } },
               Mod().fixedWidth(210.f));
DateTimePicker({ .value = rStart.get(), .isRange = true, .endValue = rEnd.get(),
                 .defaultTime = { 9, 0, 0, true }, .defaultEndTime = { 18, 0, 0, true },
                 .onChangeRange = [rStart, rEnd](const DateTime& a, const DateTime& b) { ... } });
)cpp" },
};

const ApiRow kDateTimePickerProps[] = {
    { "value / endValue / isRange", "DateTime / bool", "{}", "日期时间组合对象与范围模式开关" },
    { "format / defaultTime / defaultEndTime / showNow", "props", "yyyy-MM-dd HH:mm:ss", "显示格式、默认时刻与此刻按钮" },
    { "disabledDate / disabledHours / Minutes / Seconds / shortcuts", "fn / vector*", "", "全套禁选校验与快捷选项" },
    { "clearable / disabled / readonly / size", "bool / ControlSize", "true / false / Md", "自动继承 FormItemStatus" },
};

const ApiRow kDateTimePickerEvents[] = {
    { "onChange / onChangeRange / onVisibleChange / onClear / onFocus / onBlur", "callback", "", "确认、清空与焦点事件" },
};

const char* const kDateTimePickerTokens[] = { "color.primary", "color.primary.subtle", "color.bg.card",
                                              "color.border.base", "input.height", "select.option.height" };

// ---------------- 时间选择 ----------------

void demoTimePickerParts() {
    auto meeting = UseState<TimeOfDay>(TimeOfDay{ .hour = 9, .minute = 30, .second = 0, .set = true });
    auto deadline = UseState<TimeOfDay>(TimeOfDay{ .hour = 18, .minute = 0, .second = 0, .set = true });
    auto clock12 = UseState<TimeOfDay>(TimeOfDay{ .hour = 14, .minute = 15, .second = 0, .set = true });
    auto rStart = UseState<TimeOfDay>(TimeOfDay{ .hour = 9, .minute = 0, .second = 0, .set = true });
    auto rEnd = UseState<TimeOfDay>(TimeOfDay{ .hour = 17, .minute = 30, .second = 0, .set = true });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            TimePicker({ .value = meeting.get(),
                         .onChange = [meeting](const TimeOfDay& next) { meeting.set(next); } },
                       Mod().fixedWidth(145.f));
            TimePicker({ .value = deadline.get(),
                         .format = L"HH:mm",
                         .disabledHours = [](int hour) { return hour < 9 || hour > 18; },
                         .onChange = [deadline](const TimeOfDay& next) { deadline.set(next); },
                         .arrowControl = true },
                       Mod().fixedWidth(130.f));
            TimePicker({ .value = clock12.get(),
                         .format = L"hh:mm A",
                         .onChange = [clock12](const TimeOfDay& next) { clock12.set(next); } },
                       Mod().fixedWidth(140.f));
            TimePicker({ .value = rStart.get(),
                         .isRange = true,
                         .endValue = rEnd.get(),
                         .onChangeRange = [rStart, rEnd](const TimeOfDay& a, const TimeOfDay& b) {
                             rStart.set(a);
                             rEnd.set(b);
                         } },
                       Mod().fixedWidth(235.f));
        });
        note(L"会议 " + timeLabel(meeting.get()) + L" · 箭控无秒 " + timeLabel(deadline.get()) +
             L" · 范围 " + timeLabel(rStart.get()) + L" 至 " + timeLabel(rEnd.get()) +
             L"（不含 s 自动隐藏秒列，12h 带 AM/PM 列，range 强校验 end >= start）");
    });
}

const Example kTimePickerExamples[] = {
    { "任意时间、箭控、12小时制与时间范围",
      "支持 HH:mm（隐藏秒列）、hh:mm A（AM/PM 列）、arrowControl 上下箭控步进、范围左右协同校验及上下文禁用回调。",
      demoTimePickerParts,
      R"cpp(TimePicker({ .value = deadline.get(), .format = L"HH:mm",
             .disabledHours = [](int h) { return h < 9 || h > 18; },
             .onChange = ..., .arrowControl = true });
TimePicker({ .value = clock12.get(), .format = L"hh:mm A", .onChange = ... });
TimePicker({ .value = rStart.get(), .isRange = true, .endValue = rEnd.get(),
             .onChangeRange = [rStart, rEnd](const TimeOfDay& a, const TimeOfDay& b) { ... } });
)cpp" },
};

const ApiRow kTimePickerProps[] = {
    { "value / endValue / isRange", "TimeOfDay / bool", "{}", "当前时刻、终点与范围模式开关" },
    { "format / arrowControl", "wstring_view / bool", "HH:mm:ss / false", "支持 HH/hh/mm/ss/A/a；不含 s 时自动隐秒列；箭控步进" },
    { "disabledHours / Minutes / Seconds (Ctx)", "fn", "nullptr", "支持单列及按 role/当前时分动态联动禁用" },
    { "clearable / disabled / readonly / size", "bool / ControlSize", "true / false / Md", "自动继承 FormItemStatus" },
};

const ApiRow kTimePickerEvents[] = {
    { "onChange / onChangeRange / onVisibleChange / onClear / onFocus / onBlur", "callback", "", "选中、范围协同、开合与焦点通知" },
};

const char* const kTimePickerTokens[] = {
    "select.option.height", "color.primary", "color.primary.subtle", "color.bg.hover",
    "color.bg.card", "color.bg.page", "color.border.base", "color.border.focus",
    "color.text.primary", "color.text.regular", "color.text.secondary", "color.text.disabled",
    "color.text.placeholder",
    "input.height", "input.padding.x", "input.radius", "input.border.width", "input.border.width.focus",
    "control.height.sm", "control.height.lg", "control.padding.x.sm", "control.padding.x.lg",
    "radius.sm", "radius.lg", "space.xs", "space.sm", "space.md", "space.lg", "space.xl",
    "icon.sm", "font.base", "font.size.xs", "font.weight.medium", "z.dropdown",
};

// ---------------- 固定时间选择 ----------------

void demoTimeSelectRange() {
    auto startTime = UseState<std::wstring>(L"09:00");
    auto endTime = UseState<std::wstring>(L"12:30");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            TimeSelect({ .value = startTime.get(),
                         .start = L"08:30", .end = L"18:30", .step = L"00:30",
                         .maxTime = endTime.get(),
                         .placeholder = L"开始时间",
                         .onChange = [startTime, endTime](std::wstring v) {
                             startTime.set(v);
                             if (!endTime.peek().empty() && !v.empty() && endTime.peek() <= v) {
                                 endTime.set(L"");
                             }
                         } },
                       Mod().fixedWidth(150.f));
            StyledText(L"至", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            TimeSelect({ .value = endTime.get(),
                         .start = L"08:30", .end = L"18:30", .step = L"00:30",
                         .minTime = startTime.get(),
                         .placeholder = L"结束时间",
                         .onChange = [endTime](std::wstring v) { endTime.set(std::move(v)); } },
                       Mod().fixedWidth(150.f));
        });
        note(L"已选固定时段：" + (startTime.get().empty() ? L"--" : startTime.get()) + L" ~ " +
             (endTime.get().empty() ? L"--" : endTime.get()) + L"（按 minTime/maxTime 自动禁选冲突槽）");
    });
}

const Example kTimeSelectExamples[] = {
    { "固定时间范围关联",
      "按 start / end / step 生成候选槽位列表，两侧互相绑定 minTime / maxTime 防止结束早于开始。",
      demoTimeSelectRange,
      R"cpp(TimeSelect({ .value = startTime.get(), .start = L"08:30", .end = L"18:30", .step = L"00:30",
             .maxTime = endTime.get(), .onChange = ... });
TimeSelect({ .value = endTime.get(), .start = L"08:30", .end = L"18:30", .step = L"00:30",
             .minTime = startTime.get(), .onChange = ... });
)cpp" },
};

const ApiRow kTimeSelectProps[] = {
    { "value", "std::wstring", "", "选中时间字符串（如 \"09:30\"）" },
    { "start / end / step / includeEndTime", "wstring_view / bool", "09:00 / 18:00 / 00:30 / true", "步进序列生成参数" },
    { "minTime / maxTime", "wstring_view", "空", "禁用界外时间项（常用于双框时间范围联动）" },
    { "format / placeholder / clearable / disabled / size", "props", "HH:mm", "格式化、清空、禁用与尺寸（继承 FormItemStatus）" },
};

const ApiRow kTimeSelectEvents[] = {
    { "onChange / onVisibleChange / onClear / onFocus / onBlur", "callback", "", "选中槽位、面板开合、清空与焦点通知" },
};

const char* const kTimeSelectTokens[] = { "select.option.height", "color.primary", "color.primary.subtle",
                                          "color.bg.hover", "input.height", "radius.lg", "z.dropdown" };

// ---------------- 月历 ----------------

static const Date kShiftDays[] = {
    { .year = 2026, .month = 11, .day = 3, .set = true },
    { .year = 2026, .month = 11, .day = 9, .set = true },
    { .year = 2026, .month = 11, .day = 12, .set = true },
    { .year = 2026, .month = 11, .day = 20, .set = true },
    { .year = 2026, .month = 11, .day = 26, .set = true },
};

bool hasShift(const Date& date) {
    for (const Date& shift : kShiftDays) {
        if (date.year == shift.year && date.month == shift.month && date.day == shift.day) return true;
    }
    return false;
}

void demoCalendarShifts() {
    auto day = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 12, .set = true });
    auto begin = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 9, .set = true });
    auto end = UseState<Date>(Date{ .year = 2026, .month = 11, .day = 14, .set = true });

    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Calendar({ .value = day.get(),
                       .onChange = [day](const Date& next) { day.set(next); },
                       .dateCell = [] {
                           const CalendarCell& cell = UseContext<CalendarCell>();
                           if (!hasShift(cell.date)) return;
                           Column(Mod().fixedWidth(32.f).fixedHeight(32.f).alignItems(Align::Center).justifyContent(Justify::End),
                                  [&] {
                                      Box(Mod().fixedWidth(12.f).fixedHeight(2.f).radius(1.f).margin(Edges{ 0.f, 0.f, 0.f, 3.f })
                                              .background(Tok::color(cell.selected ? Tk::kColorTextOnPrimary : Tk::kColorPrimary)));
                                  });
                       } });
            note(L"单选值班日 " + dateLabel(day.get()));
        });
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Calendar({ .value = begin.get(),
                       .range = true,
                       .endValue = end.get(),
                       .controllerType = CalendarController::Year,
                       .onChange = [begin, end](const Date& picked) {
                           const Date cur = begin.peek();
                           const Date tail = end.peek();
                           if (!cur.set || tail.set) { begin.set(picked); end.set(Date{}); return; }
                           if (picked.year * 10000 + picked.month * 100 + picked.day <
                               cur.year * 10000 + cur.month * 100 + cur.day) {
                               begin.set(picked); end.set(cur);
                           } else { end.set(picked); }
                       } });
            note(L"年翻页粒度 + 区间");
        });
    });
}

const Example kCalendarExamples[] = {
    { "自定义排班日格与区间", "左侧 dateCell 在排班日下方画高亮短条，右侧 range + 年翻页。", demoCalendarShifts,
      R"cpp(Calendar({ .value = day.get(), .onChange = [day](const Date& next) { day.set(next); } });
)cpp" },
};

const ApiRow kCalendarProps[] = {
    { "value / endValue / range / controllerType", "props", "", "选中日、区间终点及 Month/Year 翻页粒度" },
    { "formatter / disabledDate", "fn", "", "定制文本与禁用日期" },
};
const ApiRow kCalendarEvents[] = {
    { "onChange", "void(const Date&)", "", "点选有效日期或 Enter 落格回调" },
};
const ApiRow kCalendarSlots[] = {
    { "dateCell", "Slot", "", "读 UseContext<CalendarCell>() 自绘日格叠加层" },
};
const char* const kCalendarTokens[] = { "color.bg.card", "color.border.base", "color.primary", "card.radius", "card.padding" };

// ---------------- 穿梭框 ----------------

static const std::vector<TransferItem> kPermissionItems = {
    { .key = L"dashboard", .label = L"看板与指标" },
    { .key = L"incident", .label = L"告警与值班" },
    { .key = L"deploy", .label = L"发布与回滚" },
    { .key = L"logs", .label = L"日志检索" },
    { .key = L"members", .label = L"成员管理" },
    { .key = L"billing", .label = L"账单与发票（仅管理员）", .disabled = true },
    { .key = L"audit", .label = L"审计日志" },
};

void demoTransferPanels() {
    auto granted = UseState<std::vector<std::wstring>>(
        std::vector<std::wstring>{ L"dashboard", L"incident" });
    auto customKeys = UseState<std::vector<std::wstring>>(
        std::vector<std::wstring>{ L"deploy" });
    const std::vector<std::wstring>& keys = granted.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Transfer({ .data = &kPermissionItems,
                       .value = keys,
                       .leftTitle = L"可授权限",
                       .rightTitle = L"已授权限",
                       .filterable = true,
                       .filterPlaceholder = L"搜索权限",
                       .targetOrder = TransferTargetOrder::Push,
                       .height = 240.f,
                       .onChange = [granted](std::vector<std::wstring> next) {
                           granted.set(std::move(next));
                       },
                       .leftDefaultChecked = { L"deploy" } },
                     Mod().fixedWidth(520.f));
            note(L"已授权 " + std::to_wstring(keys.size()) + L" 项 · 默认预选 deploy · 禁用项不可全选");
        });

        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Transfer({ .data = &kPermissionItems,
                       .value = customKeys.get(),
                       .leftTitle = L"全部模块",
                       .rightTitle = L"上线清单",
                       .height = 210.f,
                       .onChange = [customKeys](std::vector<std::wstring> next) {
                           customKeys.set(std::move(next));
                       },
                       .leftFooter = [customKeys] {
                           Button({ .label = L"重置", .type = ButtonType::Text, .size = ControlSize::Sm,
                                    .onClick = [customKeys] { customKeys.set({}); } });
                       },
                       .rightFooter = [customKeys] {
                           note(L"共 " + std::to_wstring(customKeys.get().size()) + L" 项");
                       },
                       .itemSlot = [](const TransferItem& item) {
                           Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
                               StyledText(item.label, makeFont(Tk::kFontSizeXs), Tk::kColorTextPrimary);
                               StyledText(L"(" + item.key + L")", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
                           });
                       } },
                     Mod().fixedWidth(520.f));
            note(L"custom itemSlot + leftFooter / rightFooter 底部操作区");
        });
    });
}

const Example kTransferExamples[] = {
    { "可搜索、默认勾选、自定义行与底部插槽",
      "基于 VirtualList + O(N+M) 索引查询；支持 leftDefaultChecked、itemSlot 自定义项以及左右面板底栏插槽。",
      demoTransferPanels,
      R"cpp(Transfer({ .data = &kPermissionItems, .value = keys,
           .filterable = true, .leftDefaultChecked = { L"deploy" },
           .onChange = [granted](auto next) { granted.set(std::move(next)); } });
Transfer({ .data = &kPermissionItems, .value = customKeys.get(),
           .leftFooter = [] { Button({ ... }); },
           .itemSlot = [](const TransferItem& item) { /* 自定义行 */ } });
)cpp" },
};

const ApiRow kTransferProps[] = {
    { "data / value", "vector<TransferItem>* / vector<wstring>", "{}", "全集数据与右侧已选 key 集合" },
    { "leftTitle / rightTitle / toLeftText / toRightText", "wstring_view", "locale()", "两栏标题与穿梭按钮文案" },
    { "filterable / filterPlaceholder / filterMethod", "bool / wstring_view / fn", "false", "搜索过滤框与自定义匹配" },
    { "leftDefaultChecked / rightDefaultChecked", "vector<wstring>", "{}", "挂载时默认勾选的 key 列表" },
    { "targetOrder / height / itemSize / disabled", "props", "Original / 320 / 0 / false", "插入顺序、高度及禁用（继承 FormItemStatus）" },
};

const ApiRow kTransferEvents[] = {
    { "onChange / onChangeDetail", "callback", "", "右栏集合变动（Detail 额外附带方向和本次移动 keys）" },
    { "onLeftCheckChange / onRightCheckChange", "void(vector<wstring>)", "", "勾选集合变动回调" },
};

const ApiRow kTransferSlots[] = {
    { "itemSlot", "void(const TransferItem&)", "", "自定义单行数据项内容" },
    { "leftFooter / rightFooter / leftEmpty / rightEmpty", "Slot", "", "左右两栏底部动作区与自定义空态" },
};

const char* const kTransferTokens[] = {
    "color.primary.subtle", "color.bg.hover", "color.bg.active", "color.bg.card", "color.border.base",
    "color.border.lighter", "color.text.primary", "color.text.regular", "color.text.secondary",
    "color.text.disabled", "table.row.height", "radius.md", "space.sm", "space.md", "border.width",
    "font.base", "font.size.xs", "icon.chevron-left", "icon.chevron-right", "button.height.sm",
};

// ---------------- 上传 ----------------

static void simulateUploadRequest(const UploadRequestContext& req, bool failOnTxt = false) {
    static constexpr float kSteps[] = { 24.f, 56.f, 84.f, 100.f };
    for (int i = 0; i < 4; ++i) {
        const float pct = kSteps[i];
        postDelayed(0.22 * (i + 1), [req, pct, failOnTxt, last = (i == 3)] {
            if (req.isAborted && req.isAborted()) return;
            if (last) {
                if (failOnTxt && req.file.name.size() >= 4 &&
                    req.file.name.compare(req.file.name.size() - 4, 4, L".txt") == 0) {
                    req.onError(L"模拟校验失败：不允许 .txt 后缀");
                } else {
                    req.onSuccess();
                }
                return;
            }
            req.onProgress(pct);
        });
    }
}

static const std::vector<UploadFile> kInitialUploadFiles = {
    { .id = L"spec-1", .name = L"发布变更单.pdf", .size = 248320.0, .status = UploadStatus::Success },
    { .id = L"spec-2", .name = L"配置基线.yaml", .size = 64000.0, .status = UploadStatus::Uploading, .progress = 62.f },
    { .id = L"spec-3", .name = L"错误日志.txt", .size = 18432.0, .status = UploadStatus::Fail, .error = L"上传超时" },
};

void demoUploadControlled() {
    auto files = UseState<std::vector<UploadFile>>(kInitialUploadFiles);
    auto lastAction = UseState<std::wstring>(L"点击上方拖放区选择文件、外部拖入或对下方行点重试/删除");
    const std::vector<UploadFile>& list = files.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Upload({ .files = &list,
                 .multiple = true,
                 .accept = L".pdf,.png,.jpg,.txt",
                 .limit = 6,
                 .onRemove = [lastAction](const std::wstring& id) { lastAction.set(L"已删除：" + id); },
                 .onChange = [files](std::vector<UploadFile> next) { files.set(std::move(next)); },
                 .maxFileSize = 10.0 * 1024.0 * 1024.0,
                 .tip = L"支持 .pdf / .png / .jpg / .txt（最多 6 个，单文件不超过 10 MB）",
                 .uploadHandler = [](const UploadRequestContext& req) { simulateUploadRequest(req); },
                 .onPreview = [lastAction](const UploadFile& f) { lastAction.set(L"自定义预览：" + f.name); },
                 .onExceed = [lastAction](const std::vector<UploadFile>& incoming, const std::vector<UploadFile>&) {
                     lastAction.set(L"超出上限 6 个，本次尝试选择 " + std::to_wstring(incoming.size()) + L" 个");
                 },
                 .onReject = [lastAction](const UploadFile& f, const std::wstring& reason) {
                     lastAction.set(L"已拦截 " + f.name + L"：" + reason);
                 } },
               Mod().fixedWidth(460.f));
        note(lastAction.get());
    });
}

void demoUploadPictureCard() {
    static const std::vector<UploadFile> kInitialPhotos = {
        { .id = L"photo-1", .name = L"首页视觉.png", .size = 420000.0, .status = UploadStatus::Success },
        { .id = L"photo-2", .name = L"架构图.jpg", .size = 680000.0, .status = UploadStatus::Uploading, .progress = 68.f },
        { .id = L"photo-3", .name = L"坏图重试.webp", .size = 180000.0, .status = UploadStatus::Fail, .error = L"超时" },
    };
    auto photos = UseState<std::vector<UploadFile>>(kInitialPhotos);
    auto tipMsg = UseState<std::wstring>(L"悬停卡片可预览/重试/删除；选择本地图片点放大镜调起内置 ImageViewer");
    const std::vector<UploadFile>& list = photos.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Upload({ .files = &list, .multiple = true, .accept = L"image/*", .limit = 6,
                 .listType = UploadListType::PictureCard, .pickText = L"上传图片",
                 .onChange = [photos](std::vector<UploadFile> next) { photos.set(std::move(next)); },
                 .cardSize = 104.f, .tip = L"支持本地图片（最多 6 张），内置 ImageViewer 缩放旋转预览",
                 .uploadHandler = [](const UploadRequestContext& req) { simulateUploadRequest(req); },
                 .onReject = [tipMsg](const UploadFile& f, const std::wstring& reason) {
                     tipMsg.set(L"已拒绝 " + f.name + L"：" + reason);
                 } },
               Mod().fixedWidth(480.f));
        note(tipMsg.get());
    });
}

void demoUploadManualPicture() {
    static const std::vector<UploadFile> kInitialManual = {
        { .id = L"m-1", .name = L"产品海报.png", .size = 920000.0, .status = UploadStatus::Ready },
        { .id = L"m-2", .name = L"发布说明.pdf", .size = 184000.0, .status = UploadStatus::Success },
        { .id = L"m-3", .name = L"旧日志.txt", .size = 45000.0, .status = UploadStatus::Ready },
    };
    auto files = UseState<std::vector<UploadFile>>(kInitialManual);
    auto ctrl = UseMemo<std::shared_ptr<UploadController>>(0u, [] { return std::make_shared<UploadController>(); });
    auto statusNote = UseState<std::wstring>(L"autoUpload = false：选入后保持待上传，点「上传到服务器」触发 beforeUpload 与上传");
    const std::vector<UploadFile>& list = files.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Upload({ .files = &list, .multiple = true, .drag = false, .listType = UploadListType::Picture,
                 .pickText = L"选取文件",
                 .onChange = [files](std::vector<UploadFile> next) { files.set(std::move(next)); },
                 .autoUpload = false,
                 .tip = L"手动上传模式，支持 submit() 与 abort() 中止钩子",
                 .extraSlot = [ctrl] {
                     Button({ .label = L"上传到服务器", .type = ButtonType::Success,
                              .onClick = [ctrl] { if (ctrl->submit) ctrl->submit(); },
                              .iconName = L"cloud-upload" });
                     Button({ .label = L"中止", .onClick = [ctrl] { if (ctrl->abort) ctrl->abort(L""); } });
                     Button({ .label = L"清已完成", .type = ButtonType::Text, .size = ControlSize::Sm,
                              .onClick = [ctrl] { if (ctrl->clearByStatus) ctrl->clearByStatus(UploadStatus::Success); } });
                 },
                 .uploadHandler = [](const UploadRequestContext& req) { simulateUploadRequest(req, true); },
                 .onSuccess = [statusNote](const UploadFile& f) { statusNote.set(L"上传成功：" + f.name); },
                 .onError = [statusNote](const UploadFile& f, const std::wstring& err) {
                     statusNote.set(L"上传失败：" + f.name + L"（" + err + L"）");
                 },
                 .onReady = [ctrl](UploadController c) { *ctrl = std::move(c); } },
               Mod().fixedWidth(460.f));
        note(statusNote.get());
    });
}

void demoUploadAvatar() {
    auto avatarPath = UseState<std::wstring>(L"");
    auto statusMsg = UseState<std::wstring>(L"点击左侧头像框选择本地图片（限制 image/* 且 <= 2 MB）");
    const std::wstring currentPath = avatarPath.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Upload({ .accept = L"image/*", .limit = 1, .drag = false,
                 .onChange = [avatarPath, statusMsg](std::vector<UploadFile> next) {
                     if (next.empty()) return;
                     avatarPath.set(next.back().path);
                     statusMsg.set(L"已选择头像：" + next.back().name);
                 },
                 .showFileList = false, .maxFileSize = 2.0 * 1024.0 * 1024.0,
                 .tip = L"仅支持图片，大小不超过 2 MB",
                 .triggerSlot = [currentPath] {
                     Modifier box = Mod().fixedWidth(96.f).fixedHeight(96.f).radius(Tok::number(Tk::kRadiusLg))
                                        .background(Tok::color(Tk::kColorBgPage))
                                        .border(Tok::color(Tk::kColorBorderBase))
                                        .alignItems(Align::Center).justifyContent(Justify::Center);
                     if (!currentPath.empty()) {
                         Image(ImageProps{ .src = currentPath, .fit = ImageFit::Cover, .alt = L"用户头像" }, std::move(box));
                     } else {
                         Column(std::move(box).gapSize(4.f), [] {
                             Icon(IconProps{ .icon = Tk::kIconInfo, .size = 22.f, .color = Tk::kColorTextSecondary, .name = L"plus" });
                             FontSpec xs = Tok::font(Tk::kFontBase); xs.size = Tok::number(Tk::kFontSizeXs); xs.lineHeight = 0.f;
                             Text(TextProps{ .content = L"上传头像", .color = Tk::kColorTextSecondary, .fontSpec = &xs });
                         });
                     }
                 },
                 .onExceed = [avatarPath, statusMsg](const std::vector<UploadFile>& incoming, const std::vector<UploadFile>&) {
                     if (incoming.empty()) return;
                     avatarPath.set(incoming[0].path);
                     statusMsg.set(L"已更新头像：" + incoming[0].name);
                 },
                 .onReject = [statusMsg](const UploadFile& f, const std::wstring& reason) {
                     statusMsg.set(L"校验拦截 " + f.name + L"：" + reason);
                 } });
        note(statusMsg.get());
    });
}

void demoUploadDirectoryAndCover() {
    auto singleFiles = UseState<std::vector<UploadFile>>(std::vector<UploadFile>{
        { .id = L"init-cfg", .name = L"gateway-v1.yaml", .size = 14200.0, .status = UploadStatus::Success },
    });
    auto singleCtrl = UseMemo<std::shared_ptr<UploadController>>(0u, [] { return std::make_shared<UploadController>(); });
    auto singleTip = UseState<std::wstring>(L"limit = 1 + onExceed：再选新文件自动替换旧文件");
    auto dirFiles = UseState<std::vector<UploadFile>>(std::vector<UploadFile>{});
    auto dirTip = UseState<std::wstring>(L"directory = true：递归展开（maxDirectoryFiles = 500 保护）");

    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(300.f), [&] {
            StyledText(L"limit = 1 · onExceed 覆盖前值", makeMono(11.f), Tk::kColorTextPlaceholder);
            const std::vector<UploadFile>& sList = singleFiles.get();
            Upload({ .files = &sList, .limit = 1, .drag = false, .pickText = L"选择并覆盖",
                     .onChange = [singleFiles](std::vector<UploadFile> next) { singleFiles.set(std::move(next)); },
                     .onExceed = [singleCtrl, singleTip](const std::vector<UploadFile>& incoming, const std::vector<UploadFile>&) {
                         if (incoming.empty() || !singleCtrl->clearFiles || !singleCtrl->addPaths) return;
                         singleCtrl->clearFiles();
                         singleCtrl->addPaths({ incoming[0].path });
                         singleTip.set(L"已自动覆盖为：" + incoming[0].name);
                     },
                     .onReady = [singleCtrl](UploadController c) { *singleCtrl = std::move(c); } });
            note(singleTip.get());
        });
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(320.f), [&] {
            StyledText(L"directory = true · 文件夹递归上传", makeMono(11.f), Tk::kColorTextPlaceholder);
            const std::vector<UploadFile>& dList = dirFiles.get();
            Upload({ .files = &dList, .multiple = true, .limit = 30,
                     .pickText = L"选择文件夹", .dragText = L"将文件夹拖到此处，或", .dragHeight = 104.f,
                     .onChange = [dirFiles, dirTip](std::vector<UploadFile> next) {
                         const size_t cnt = next.size();
                         dirFiles.set(std::move(next));
                         dirTip.set(L"已扫描 " + std::to_wstring(cnt) + L" 个文件（上限 30）");
                     },
                     .directory = true });
            note(dirTip.get());
        });
    });
}

const Example kUploadExamples[] = {
    { "基础拖拽与 MIME 过滤", "支持后缀及 MIME 类型、单文件大小上限校验、重试与预览。", demoUploadControlled,
      R"cpp(Upload({ .files = &list, .multiple = true, .accept = L".pdf,.png,.jpg,.txt", .limit = 6,
         .maxFileSize = 10.0 * 1024.0 * 1024.0, .uploadHandler = uploadFn });
)cpp" },
    { "照片墙与内置 ImageViewer", "PictureCard 呈现方形网格、进度环、遮罩操作与内联 + 卡。", demoUploadPictureCard,
      R"cpp(Upload({ .files = &list, .listType = UploadListType::PictureCard, .uploadHandler = uploadFn });
)cpp" },
    { "缩略图与手动提交/中止", "autoUpload = false 搭配 UploadController::submit() 与 onAbort。", demoUploadManualPicture,
      R"cpp(Upload({ .files = &list, .drag = false, .listType = UploadListType::Picture,
         .autoUpload = false, .onReady = [ctrl](UploadController c) { *ctrl = std::move(c); } });
)cpp" },
    { "头像单图与前置拦截", "showFileList = false + triggerSlot 制作头像框。", demoUploadAvatar,
      R"cpp(Upload({ .accept = L"image/*", .limit = 1, .showFileList = false, .triggerSlot = ... });
)cpp" },
    { "超限覆盖与目录上传", "directory = true 递归扫描（maxDirectoryFiles 防卡顿）；onExceed 自动替换旧文件。",
      demoUploadDirectoryAndCover,
      R"cpp(Upload({ .files = &dList, .multiple = true, .directory = true, .maxDirectoryFiles = 500 });
)cpp" },
};

const ApiRow kUploadProps[] = {
    { "files / multiple / accept / limit / maxFileSize", "props", "", "受控文件列表、多选、扩展名/MIME 过滤、总数与大小限制" },
    { "listType / drag / showFileList / autoUpload / directory", "props", "", "列表样式、拖放、展示列表、自动上传及目录递归" },
    { "builtinPreview / cardSize / maxDirectoryFiles / size", "props", "true / 104 / 500 / Md", "内置预览、卡片尺寸、安全目录扫描上限与按钮尺寸" },
    { "UploadRequestContext::onAbort", "fn registrar", "", "由 uploadHandler 注册，文件取消或删除时触发中止" },
};
const ApiRow kUploadSlots[] = {
    { "triggerSlot / extraSlot / tipSlot / fileSlot", "Slot / fn", "", "自定义触发框、同行追加按钮、提示栏与列表行" },
};
const ApiRow kUploadEvents[] = {
    { "uploadHandler / beforeUpload / beforeRemove / onExceed / onReject", "callback", "", "上传执行、校验与拦截钩子" },
    { "onChange / onProgress / onSuccess / onError / onPreview / onRemove / onRetry / onReady", "callback", "", "全生命周期与 UploadController 交付" },
};
const char* const kUploadTokens[] = { "color.primary", "color.success", "color.danger", "color.bg.page", "color.bg.card",
                                      "color.border.base", "radius.md", "icon.md", "font.base" };

// ---------------- 轮播 ----------------

struct Slide { const wchar_t* title; const wchar_t* desc; TokenId bg; };
static const Slide kSlides[] = {
    { L"边缘网关", L"华东 12 个节点已升到 v2.4", Tk::kColorPrimarySubtle },
    { L"灰度实验", L"新调度策略接管 10% 流量", Tk::kColorSuccessSubtle },
    { L"容量告警", L"存储水位连续三天上升", Tk::kColorWarningSubtle },
};

void demoCarouselSlides() {
    auto autoplay = UseState(true);
    auto current = UseState<size_t>(0);
    const bool playing = autoplay.get();
    const size_t index = current.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Carousel({ .count = std::size(kSlides),
                   .item = [](std::size_t at) {
                       const Slide& slide = kSlides[at];
                       Column(Modifier{}.padding(Tok::number(Tk::kSpaceLg)).gapSize(Tok::number(Tk::kSpaceXs))
                                  .background(Tok::color(slide.bg)).justifyContent(Justify::Center), [&] {
                           StyledText(slide.title, makeFont(Tk::kFontSizeLg, 600), Tk::kColorTextPrimary);
                           StyledText(slide.desc, makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary);
                       });
                   },
                   .autoplay = playing, .interval = 3000,
                   .indicatorPosition = CarouselIndicator::Outside,
                   .arrow = CarouselArrow::Always, .height = 132.f,
                   .onChange = [current](std::size_t next) { current.set(next); } },
                 Mod().fixedWidth(440.f));
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Switch({ .checked = playing, .onChange = [autoplay](bool on) { autoplay.set(on); } });
            StyledText(L"第 " + std::to_wstring(index + 1) + L" / " + std::to_wstring(std::size(kSlides)) + L" 张",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

const Example kCarouselExamples[] = {
    { "三卡轮播", "箭头常显、指示器外置，悬停自动暂停。", demoCarouselSlides,
      R"cpp(Carousel({ .count = 3, .item = ..., .autoplay = true, .indicatorPosition = CarouselIndicator::Outside });
)cpp" },
};
const ApiRow kCarouselProps[] = {
    { "count / item / initialIndex / autoplay / interval / indicatorPosition / arrow / loop / direction / pauseOnHover / height / disabled", "props", "", "轮播控制参数" },
};
const ApiRow kCarouselEvents[] = { { "onChange", "void(std::size_t)", "", "切换页码回调" } };
const char* const kCarouselTokens[] = { "color.primary", "color.bg.card", "color.text.primary", "motion.base" };

// ---------------- 颜色选择 & 颜色面板 ----------------

static const std::vector<Color> kBrandColors = {
    Color(0xFF4A6682u), Color(0xFF22C55Eu), Color(0xFFF59E0Bu), Color(0xFFEF4444u), Color(0xFF0EA5E9u),
};

void demoColorPickerSwatches() {
    auto accent = UseState<Color>(kBrandColors.front());
    auto confirmed = UseState<Color>(Color(0xFF22C55Eu));
    auto preview = UseState<Color>(Color(0xFF22C55Eu));
    const Color value = accent.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
            ColorPicker({ .value = value,
                          .showAlpha = true,
                          .colorFormat = ColorFormat::Hex,
                          .predefine = &kBrandColors,
                          .clearable = true,
                          .panelWidth = 260.f,
                          .onChange = [accent](Color next) { accent.set(next); },
                          .size = ControlSize::Sm });
            ColorPicker({ .value = confirmed.get(),
                          .showAlpha = true,
                          .colorFormat = ColorFormat::Rgb,
                          .predefine = &kBrandColors,
                          .clearable = true,
                          .panelWidth = 260.f,
                          .onChange = [confirmed](Color next) { confirmed.set(next); },
                          .size = ControlSize::Md,
                          .confirm = true,
                          .onActiveChangeColor = [preview](Color c) { preview.set(c); } });
            ColorPicker({ .value = Color(0xFF0EA5E9u), .disabled = true, .size = ControlSize::Lg });
            Box(Modifier{}.fixedWidth(64.f).fixedHeight(28.f).radius(Tok::number(Tk::kRadiusSm))
                    .background(value).border(Tok::color(Tk::kColorBorderBase)));
            StyledText(value.argb == 0u ? std::wstring(L"（已清空）") : colorToHex(value, true),
                       makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary);
        });
        note(L"左(Sm 即时 #RRGGBBAA) · 中(Md 确认模式：预览 " + colorToHex(preview.get(), true) +
             L"，确定值 " + colorToHex(confirmed.get(), true) + L") · 右(Lg 禁用态)");
    });
}

void demoColorPickerPanelInline() {
    auto hslColor = UseState<Color>(Color(0xFF0EA5E9u));
    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
        ColorPickerPanel({ .value = hslColor.get(),
                           .showAlpha = true,
                           .colorFormat = ColorFormat::Hsl,
                           .predefine = &kBrandColors,
                           .clearable = true,
                           .panelWidth = 264.f,
                           .onChange = [hslColor](Color c) { hslColor.set(c); } });
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Box(Modifier{}.fixedWidth(110.f).fixedHeight(44.f).radius(Tok::number(Tk::kRadiusMd))
                    .background(hslColor.get()).border(Tok::color(Tk::kColorBorderBase)));
            StyledText(hslColor.get().argb == 0u ? std::wstring(L"（已清空）") : colorToHex(hslColor.get(), true),
                       makeMono(12.f), Tk::kColorTextPrimary);
            note(L"内嵌 ColorPickerPanel：支持 Hex / Rgb / Hsv / Hsl 文本解析");
        });
    });
}

const Example kColorPickerExamples[] = {
    { "即时取色、确认模式、尺寸档与 HEX8（#RRGGBBAA）",
      "支持 Sm/Md/Lg 尺寸、showAlpha 开启透明通道及 CSS 标准 #RRGGBBAA；confirm = true 先预览、点确定才回传 onChange，点清空触发清空角标。",
      demoColorPickerSwatches,
      R"cpp(ColorPicker({ .value = value, .showAlpha = true, .predefine = &kBrandColors,
              .clearable = true, .onChange = [accent](Color next) { accent.set(next); },
              .size = ControlSize::Sm });
ColorPicker({ .value = confirmed.get(), .colorFormat = ColorFormat::Rgb,
              .clearable = true, .onChange = [confirmed](Color next) { confirmed.set(next); },
              .confirm = true, .onActiveChangeColor = ... });
)cpp" },
};

const ApiRow kColorPickerProps[] = {
    { "value / showAlpha / colorFormat / predefine", "props", "", "Color 值、透明度通道、Hex/Rgb/Hsv/Hsl 与预定义色块" },
    { "clearable / confirm / disabled / size / panelWidth", "props", "false / Md / 240", "清空、确认后提交、禁用、三档尺寸与面板宽" },
};
const ApiRow kColorPickerEvents[] = {
    { "onChange / onActiveChangeColor / onActiveChange", "callback", "", "提交颜色、拖拽预览颜色与面板开合事件" },
};
const char* const kColorPickerTokens[] = {
    "color.bg.card", "color.bg.page", "color.border.base", "color.border.light",
    "color.text.primary", "color.text.secondary", "radius.sm", "radius.md", "space.xs", "space.sm",
    "space.md", "border.width", "icon.chevron-down",
};

const Example kColorPickerPanelExamples[] = {
    { "独立内嵌取色面板（HSL 与 Alpha）",
      "ColorPickerPanel 不带弹出触发器，直接内联排入布局并可自定义 border / size / clearable。",
      demoColorPickerPanelInline,
      R"cpp(ColorPickerPanel({ .value = hslColor.get(), .showAlpha = true,
                   .colorFormat = ColorFormat::Hsl, .predefine = &kBrandColors,
                   .clearable = true, .onChange = [hslColor](Color c) { hslColor.set(c); } });
)cpp" },
};
const ApiRow kColorPickerPanelProps[] = {
    { "value / showAlpha / colorFormat / predefine / border / clearable / disabled / panelWidth / size", "ColorPickerPanelProps", "", "与 ColorPicker 一致（去掉弹出控制）" },
};
const ApiRow kColorPickerPanelEvents[] = {
    { "onChange / onActiveChange", "void(Color)", "", "选色确认与实时色彩变化回调" },
};
const char* const kColorPickerPanelTokens[] = { "color.bg.card", "color.border.base", "color.primary", "radius.lg" };

}  // namespace

void RegisterAdditionsDateTime(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "date-picker", .group = "表单", .title = "日期选择",
        .desc = "涵盖单日/周/月/年/季度/多选及各类范围的选择器，支持快捷栏、独立双面板与防抖悬停。",
        .intro = "DatePicker 基于 Date 模型与公历算法，支持 13 种 DatePickerType 模式；遵循 FormItemStatus 尺寸/禁用/错误框/失焦。",
        .points = "模式全覆盖：Date / Dates / Week / Month / Months / Year / Years / Quarter / Quarters 与各 Range\n"
                  "区间体验：网格外统一接管 PointerLeave 彻底消除单元格间距悬停闪烁",
        .examples = kDatePickerExamples, .exampleCount = std::size(kDatePickerExamples),
        .props = kDatePickerProps, .propCount = std::size(kDatePickerProps),
        .events = kDatePickerEvents, .eventCount = std::size(kDatePickerEvents),
        .tokens = kDatePickerTokens, .tokenCount = std::size(kDatePickerTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "date-picker-panel", .group = "表单", .title = "日期面板",
        .desc = "独立内联日期选择面板（对应 Element Plus DatePickerPanel），支持日/月/年/季度/多选/范围。",
        .intro = "脱离 PickerTrigger 与浮层封装，直接嵌入页面、抽屉或自定义筛选器中，交互体验与弹出面板完全一致。",
        .points = "自由布局：支持控制 border 开关与自定义 Modifier\n"
                  "共享内核：直接复用 DatePanel 的日/周/月/年/季度视图及键盘导航",
        .examples = kDatePickerPanelExamples, .exampleCount = std::size(kDatePickerPanelExamples),
        .props = kDatePickerPanelProps, .propCount = std::size(kDatePickerPanelProps),
        .events = kDatePickerPanelEvents, .eventCount = std::size(kDatePickerPanelEvents),
        .tokens = kDatePickerPanelTokens, .tokenCount = std::size(kDatePickerPanelTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "date-time-picker", .group = "表单", .title = "日期时间选择",
        .desc = "组合日历与时间列，支持单点 datetime、范围 datetimerange、此刻、默认时刻及快捷栏。",
        .intro = "通过 DateTime 模型组合 Date 与 TimeOfDay；面板内操作在点击确定前处于草稿态，点确定才提交，Esc/外部点击自动回滚。",
        .points = "同框协同：单点与范围模式均可同面板编辑日期与时分秒，支持 defaultTime 默认初始时刻\n"
                  "安全提交：draft 机制避免误触未提交改动污染业务状态",
        .examples = kDateTimePickerExamples, .exampleCount = std::size(kDateTimePickerExamples),
        .props = kDateTimePickerProps, .propCount = std::size(kDateTimePickerProps),
        .events = kDateTimePickerEvents, .eventCount = std::size(kDateTimePickerEvents),
        .tokens = kDateTimePickerTokens, .tokenCount = std::size(kDateTimePickerTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "time-picker", .group = "表单", .title = "时间选择",
        .desc = "任意时间选择器：时/分/秒滚轮或上下箭头控制、12小时制 AM/PM 与协同范围约束。",
        .intro = "根据 format 自动增减秒列和 AM/PM 列，支持箭头步进模式（arrowControl）、上下文粒度禁用回调及范围防反转校验。",
        .points = "智能列显隐：format 不含 s/S 自动隐秒列；含 h/A/a 自动增加 AM/PM 列\n"
                  "范围强约束：时间范围模式自带起止标题与确定栏，并强保结束时间不早于开始时间",
        .examples = kTimePickerExamples, .exampleCount = std::size(kTimePickerExamples),
        .props = kTimePickerProps, .propCount = std::size(kTimePickerProps),
        .events = kTimePickerEvents, .eventCount = std::size(kTimePickerEvents),
        .tokens = kTimePickerTokens, .tokenCount = std::size(kTimePickerTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "time-select", .group = "表单", .title = "固定时间选择",
        .desc = "固定间隔时间下拉选择器：按 start/end/step 生成槽位，配合 minTime/maxTime 做起止关联。",
        .intro = "适合预约挂号、营业时段等按固定步长选时间的场景，面板带方向键选择与弹簧动画，无需三列滚动挑选。",
        .points = "固定步长：按 start/end/step/includeEndTime 自动构建可滚动列表\n"
                  "双向防越界：两框可互绑 minTime 与 maxTime 禁用冲突时刻",
        .examples = kTimeSelectExamples, .exampleCount = std::size(kTimeSelectExamples),
        .props = kTimeSelectProps, .propCount = std::size(kTimeSelectProps),
        .events = kTimeSelectEvents, .eventCount = std::size(kTimeSelectEvents),
        .tokens = kTimeSelectTokens, .tokenCount = std::size(kTimeSelectTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "calendar", .group = "数据", .title = "月历",
        .desc = "整月网格日历视图，支持自定义日格、区间底色与键盘导航。",
        .intro = "Calendar 是整页卡片形态，复用 DatePanel 内核并补充了 dateCell 叠加层与区间起止说明。",
        .points = "自定义日格：dateCell 内读 UseContext<CalendarCell>() 获取选中、今日、区间与禁用信息",
        .examples = kCalendarExamples, .exampleCount = std::size(kCalendarExamples),
        .props = kCalendarProps, .propCount = std::size(kCalendarProps),
        .events = kCalendarEvents, .eventCount = std::size(kCalendarEvents),
        .slots = kCalendarSlots, .slotCount = std::size(kCalendarSlots),
        .tokens = kCalendarTokens, .tokenCount = std::size(kCalendarTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "transfer", .group = "表单", .title = "穿梭框",
        .desc = "双栏穿梭选择器：O(N+M) 索引查询、筛选、默认预选、自定义项与底部插槽。",
        .intro = "Transfer 基于 VirtualList 并保持内部状态零线性扫描；支持默认预选、自定义行内容、两栏独立底栏和空态。",
        .points = "高性能索引：大数据量左右迁移与计数交集均在 O(N+M) 帧内完成\n"
                  "可定制：itemSlot、leftFooter/rightFooter 与 filterMethod 一应俱全",
        .examples = kTransferExamples, .exampleCount = std::size(kTransferExamples),
        .props = kTransferProps, .propCount = std::size(kTransferProps),
        .events = kTransferEvents, .eventCount = std::size(kTransferEvents),
        .slots = kTransferSlots, .slotCount = std::size(kTransferSlots),
        .tokens = kTransferTokens, .tokenCount = std::size(kTransferTokens), .status = "增强" });

    out->push_back(DocSection{ .id = "upload", .group = "表单", .title = "上传",
        .desc = "完整对标 Element Plus Upload：三种列表形态、MIME/大小/目录校验、内置预览与中止钩子。",
        .intro = "支持受控/非受控与可插拔 uploadHandler；内置 ImageViewer 始终无条件挂接以维持 Hook 槽位顺序稳定。",
        .points = "全模式：Text 行、Picture 缩略图行、PictureCard 照片墙、triggerSlot 头像框与 directory 目录递归（默认 500 封顶）\n"
                  "完善钩子：beforeUpload（手传在 submit 执行）、beforeRemove、onExceed、onReject 与 onAbort 中止注册",
        .examples = kUploadExamples, .exampleCount = std::size(kUploadExamples),
        .props = kUploadProps, .propCount = std::size(kUploadProps),
        .events = kUploadEvents, .eventCount = std::size(kUploadEvents),
        .slots = kUploadSlots, .slotCount = std::size(kUploadSlots),
        .tokens = kUploadTokens, .tokenCount = std::size(kUploadTokens), .status = "增强" });

    out->push_back(DocSection{ .id = "carousel", .group = "数据", .title = "轮播",
        .desc = "定时切换的内容区，箭头、指示器与自动播放都可配。",
        .intro = "Carousel 只负责切换，箭头与指示器自绘。",
        .points = "支持 Inside / Outside / None 指示器，Hover / Always / None 箭头与键盘导航",
        .examples = kCarouselExamples, .exampleCount = std::size(kCarouselExamples),
        .props = kCarouselProps, .propCount = std::size(kCarouselProps),
        .events = kCarouselEvents, .eventCount = std::size(kCarouselEvents),
        .tokens = kCarouselTokens, .tokenCount = std::size(kCarouselTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "color-picker", .group = "表单", .title = "颜色选择",
        .desc = "取色弹出控件：GPU 渐变 SV/Hue/Alpha 条、Hex8(#RRGGBBAA)/Rgb/Hsv/Hsl 解析、预定义色与确认/清空。",
        .intro = "遵循 FormItemStatus（尺寸、禁用、错误框、失焦），支持即时提交与 confirm = true 先预览后确认模式。",
        .points = "CSS 标准：#RRGGBBAA 透明 HEX8 格式，区分真清空（×角标）与透明色\n"
                  "丰富模式：onActiveChangeColor 实时汇报预览，点确定正式回调 onChange",
        .examples = kColorPickerExamples, .exampleCount = std::size(kColorPickerExamples),
        .props = kColorPickerProps, .propCount = std::size(kColorPickerProps),
        .events = kColorPickerEvents, .eventCount = std::size(kColorPickerEvents),
        .tokens = kColorPickerTokens, .tokenCount = std::size(kColorPickerTokens), .status = "增强" });

    out->push_back(DocSection{ .id = "color-picker-panel", .group = "表单", .title = "颜色面板",
        .desc = "独立内联取色面板（对应 Element Plus ColorPickerPanel），无触发器与弹出浮层。",
        .intro = "与 ColorPicker 共享同一取色内核，直接嵌入侧栏、设置页或自定义卡片，可配边框、格式与预定义色板。",
        .points = "零浮层开销：完整 SV / Hue / Alpha 与格式输入解析，可直接内嵌排版",
        .examples = kColorPickerPanelExamples, .exampleCount = std::size(kColorPickerPanelExamples),
        .props = kColorPickerPanelProps, .propCount = std::size(kColorPickerPanelProps),
        .events = kColorPickerPanelEvents, .eventCount = std::size(kColorPickerPanelEvents),
        .tokens = kColorPickerPanelTokens, .tokenCount = std::size(kColorPickerPanelTokens), .status = "新增" });
}

}  // namespace showcase
