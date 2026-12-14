// 时间选择、固定时间下拉与日期时间选择（element-plus TimePicker / TimeSelect / DateTimePicker 对照）。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/date_picker.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// 一天内的时刻（无时区）；set 为假表示未选中
struct TimeOfDay {
    int hour = 0;     // 0..23
    int minute = 0;   // 0..59
    int second = 0;   // 0..59
    bool set = false;
};

// 日期 + 时间组合模型（用于 DateTimePicker）
struct DateTime {
    Date date{};
    TimeOfDay time{};
    bool set() const { return date.set; }
};

struct DateTimeShortcut {
    std::wstring label;
    DateTime value;
    DateTime endValue;
};

// 列头文案：默认中文，调用方用 ui::Provide(TimeText{ ... }, ...) 覆盖
struct TimeText {
    std::wstring hour = L"时";
    std::wstring minute = L"分";
    std::wstring second = L"秒";
    std::wstring rangeSeparator = L" 至 ";
    std::wstring am = L"AM";
    std::wstring pm = L"PM";
    std::wstring startTitle = L"开始时间";
    std::wstring endTitle = L"结束时间";
    std::wstring now = L"此刻";
};

inline const TimeText& timeText() { return UseContext<TimeText>(); }

// 格式化：HH/H/hh/h 时、mm/m 分、ss/s 秒、A/a 上下午
std::wstring formatTime(const TimeOfDay& time, std::wstring_view pattern);
std::wstring formatDateTime(const DateTime& dt, std::wstring_view pattern);

struct TimePickerProps {
    TimeOfDay value{};
    bool isRange = false;               // 范围模式：左右两组列，各自编辑一端
    TimeOfDay endValue{};
    std::wstring_view format = L"HH:mm:ss";
    std::wstring_view placeholder;      // 留空继承 Locale
    std::wstring_view startPlaceholder; // 留空继承 Locale
    std::wstring_view endPlaceholder;   // 留空继承 Locale
    std::function<bool(int)> disabledHours;
    std::function<bool(int)> disabledMinutes;
    std::function<bool(int)> disabledSeconds;
    bool clearable = true;
    bool disabled = false;
    bool readonly = false;
    ControlSize size = ControlSize::Md;
    std::function<void(const TimeOfDay&)> onChange;
    std::function<void(const TimeOfDay&, const TimeOfDay&)> onChangeRange;
    std::function<void(bool)> onVisibleChange;
    // ---- Element Plus 对标拓展属性 ----
    // role: 0 = 起始/单选, 1 = 结束
    std::function<bool(int role, int hour)> disabledHoursCtx;
    std::function<bool(int hour, int role, int minute)> disabledMinutesCtx;
    std::function<bool(int hour, int minute, int role, int second)> disabledSecondsCtx;
    std::wstring_view rangeSeparator;
    bool arrowControl = false;          // 使用上下箭头步进而非自由滚动列
    std::function<void()> onClear;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
};

void TimePicker(const TimePickerProps& props, Modifier m = {});

// 固定时间下拉（对应 Element Plus TimeSelect）：按 start/end/step 生成选项列表
struct TimeSelectProps {
    std::wstring value;                 // 如 L"09:30"（空串表示未选中）
    std::wstring_view start = L"09:00";
    std::wstring_view end = L"18:00";
    std::wstring_view step = L"00:30";
    std::wstring_view minTime;          // 早于该时刻的项禁用
    std::wstring_view maxTime;          // 晚于或等于/超出上限的项禁用
    bool includeEndTime = true;
    std::wstring_view format = L"HH:mm";
    std::wstring_view placeholder;
    bool clearable = true;
    bool disabled = false;
    bool readonly = false;
    ControlSize size = ControlSize::Md;
    std::function<void(std::wstring)> onChange;
    std::function<void(bool)> onVisibleChange;
    std::function<void()> onClear;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
};

void TimeSelect(const TimeSelectProps& props, Modifier m = {});

// 日期时间选择（对应 Element Plus DateTimePicker）：支持 datetime 与 datetimerange
struct DateTimePickerProps {
    DateTime value{};
    bool isRange = false;
    DateTime endValue{};
    std::wstring_view format = L"yyyy-MM-dd HH:mm:ss";
    std::wstring_view placeholder;      // 默认 L"请选择日期时间"
    std::wstring_view startPlaceholder; // 默认 L"开始时间"
    std::wstring_view endPlaceholder;   // 默认 L"结束时间"
    std::wstring_view rangeSeparator;
    bool disabled = false;
    bool readonly = false;
    bool clearable = true;
    bool showNow = true;                // 底部 "此刻" 按钮
    ControlSize size = ControlSize::Md;
    TimeOfDay defaultTime{};            // 仅选日期时附加的默认时刻
    TimeOfDay defaultEndTime{};         // 范围模式终点默认时刻
    std::function<bool(const Date&)> disabledDate;
    std::function<bool(int hour)> disabledHours;
    std::function<bool(int hour, int minute)> disabledMinutes;
    std::function<bool(int hour, int minute, int second)> disabledSeconds;
    const std::vector<DateTimeShortcut>* shortcuts = nullptr;
    std::function<void(const DateTime&)> onChange;
    std::function<void(const DateTime&, const DateTime&)> onChangeRange;
    std::function<void(bool)> onVisibleChange;
    std::function<void()> onClear;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
};

void DateTimePicker(const DateTimePickerProps& props, Modifier m = {});

// 内部复用：渲染纯时间选择列块（给 TimePicker 与 DateTimePicker 共用）
namespace detail {
bool timeHasSeconds(std::wstring_view format);
bool timeIs12Hour(std::wstring_view format);
std::function<bool(int)> resolveHourFilter(const TimePickerProps& p, int pane);
}  // namespace detail

}  // namespace el::ui
