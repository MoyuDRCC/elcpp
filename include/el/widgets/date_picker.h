// 日期选择与独立面板（element-plus DatePicker / DatePickerPanel 对照）：
// 公历 Date 模型 + 输入框外观触发器 + 多种选择模式（日/多日/周/月/多月/年/多年/季度/各范围）+ DatePickerPanel。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// ---- 日期模型 ----
// 公历日期（年月日三元组），不含时区与夏令时。
// set 为假表示"未选中"：此时 year/month 只作为面板的初始显示月，不参与文本显示。
struct Date {
    int year = 1970;
    int month = 1;   // 1..12
    int day = 1;     // 1..31
    bool set = false;
};

// 选择粒度（覆盖 Element Plus DatePicker 全部 type）
enum class DatePickerType : uint8_t {
    Date,
    Dates,
    Week,
    Month,
    Months,
    Year,
    Years,
    Quarter,
    Quarters,
    DateRange,
    MonthRange,
    YearRange,
    QuarterRange,
};

// 日期文案：默认中文，调用方用 ui::Provide(DateText{ .today = L"Today" }, ...) 覆盖
struct DateText {
    std::wstring placeholder = L"请选择日期";
    std::wstring startPlaceholder = L"开始日期";
    std::wstring endPlaceholder = L"结束日期";
    std::wstring rangeSeparator = L" 至 ";
    std::wstring clear = L"清除";
    std::wstring today = L"今天";
    std::wstring yearLabel = L"{0} 年";
    std::wstring monthLabel = L"{0} 月";
    std::wstring yearRange = L"{0} - {1}";
    std::wstring weekdays[7] = { L"一", L"二", L"三", L"四", L"五", L"六", L"日" };  // 周起始周一
    std::wstring months[12] = { L"1 月", L"2 月", L"3 月",  L"4 月",  L"5 月",  L"6 月",
                                L"7 月", L"8 月", L"9 月", L"10 月", L"11 月", L"12 月" };
    std::wstring quarters[4] = { L"第一季度", L"第二季度", L"第三季度", L"第四季度" };
};

inline const DateText& dateText() { return UseContext<DateText>(); }

// 快捷选项：单日期用 value；范围模式用 value..endValue
struct DateShortcut {
    std::wstring label;
    Date value;
    Date endValue;
};

struct DatePickerProps {
    Date value{};
    bool range = false;                 // 范围模式（与 DateRange 等价；为兼容旧调用保留）
    Date endValue{};                    // 范围终点（仅范围模式生效）
    std::wstring_view placeholder;      // 留空时继承 DateText / Locale
    std::wstring_view startPlaceholder; // 留空时继承 DateText / Locale
    std::wstring_view endPlaceholder;   // 留空时继承 DateText / Locale
    std::wstring_view format = L"yyyy-MM-dd";  // 显示格式：yyyy / MM / dd / WW / Q
    bool disabled = false;
    bool readonly = false;              // 只读：可显示值，不可展开或清空
    bool clearable = true;
    ControlSize size = ControlSize::Md;
    std::function<bool(const Date&)> disabledDate;
    const std::vector<DateShortcut>* shortcuts = nullptr;
    std::function<void(const Date&)> onChange;
    std::function<void(const Date&, const Date&)> onChangeRange;
    std::function<void(bool)> onVisibleChange;
    bool showToday = true;              // 面板底部"今天"按钮
    // ---- Element Plus 对标拓展属性 ----
    DatePickerType type = DatePickerType::Date;
    const std::vector<Date>* values = nullptr;                 // Dates/Months/Years/Quarters 多选列表
    std::function<void(std::vector<Date>)> onChangeMulti;      // 多选回调
    std::wstring_view rangeSeparator;                          // 范围分隔符（留空继承 DateText）
    Date defaultValue{};                                       // 未选中时默认打开的年月
    bool unlinkPanels = false;                                 // 范围双面板独立翻页
    bool singlePanel = false;                                  // 范围模式只展示单面板
    std::function<std::wstring(const Date&)> formatter;        // 日格自定义文案
    Slot dateCell;                                             // 自定义日格插槽
    std::function<void()> onClear;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void(const Date&, const Date&)> onCalendarChange;
    std::function<void(int year, int month, int view)> onPanelChange;
};

void DatePicker(const DatePickerProps& props, Modifier m = {});

// 独立日期面板（对应 Element Plus DatePickerPanel）：无弹窗与触发器，可直接嵌入页面或自定义浮层
struct DatePickerPanelProps {
    Date value{};
    bool range = false;
    Date endValue{};
    DatePickerType type = DatePickerType::Date;
    const std::vector<Date>* values = nullptr;
    Date defaultValue{};
    bool disabled = false;
    bool unlinkPanels = false;
    bool showToday = true;
    bool clearable = false;
    bool border = true;
    std::function<bool(const Date&)> disabledDate;
    const std::vector<DateShortcut>* shortcuts = nullptr;
    std::function<std::wstring(const Date&)> formatter;
    Slot dateCell;
    std::function<void(const Date&)> onChange;
    std::function<void(std::vector<Date>)> onChangeMulti;
    std::function<void(const Date&, const Date&)> onChangeRange;
    std::function<void(int year, int month, int view)> onPanelChange;
};

void DatePickerPanel(const DatePickerPanelProps& props, Modifier m = {});

// ---- 触发器（内部共用：TimePicker / TimeSelect / DateTimePicker 复用同一外观）----
namespace detail {

struct PickerTriggerProps {
    ComponentKind kind = ComponentKind::DatePicker;
    std::wstring text;                  // 显示串（已格式化或占位符）
    std::wstring icon;                  // 右侧图标名：calendar / clock
    bool placeholder = false;
    bool open = false;
    bool disabled = false;
    bool clearable = false;
    bool hasValue = false;
    ControlSize size = ControlSize::Md;
    std::function<void()> onClear;
    std::function<bool(Event&)> onEvent;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
};

NodeRef PickerTrigger(const PickerTriggerProps& props, Modifier m = {});

}  // namespace detail

}  // namespace el::ui
