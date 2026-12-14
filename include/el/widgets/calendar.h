// 月历（element-plus 对照 Calendar）与共用的日期面板 DatePanel。
// Calendar / DatePicker / DatePickerPanel / DateTimePicker 共用同一份日/周/月/年/季度网格实现。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/date_picker.h"

#include <functional>
#include <string>
#include <vector>

namespace el::ui {

enum class CalendarController : uint8_t { Month, Year };

struct CalendarCell {
    Date date{};
    bool today = false;
    bool selected = false;
    bool inRange = false;
    bool disabled = false;
};

struct CalendarProps {
    Date value{};
    bool range = false;
    Date endValue{};
    CalendarController controllerType = CalendarController::Month;
    std::function<std::wstring(const Date&)> formatter;
    std::function<void(const Date&)> onChange;
    Slot dateCell;
    std::function<bool(const Date&)> disabledDate;
};

void Calendar(const CalendarProps& props, Modifier m = {});

// ---- 日期面板（内部共用部件）----
struct DatePanelProps {
    int year = 1970;
    int month = 1;
    int view = 0;                 // 0 日视图 / 1 月选择 / 2 年选择 / 3 季度选择
    Date selected{};
    Date endSelected{};
    Date cursor{};
    bool range = false;
    bool showToday = false;
    std::function<bool(const Date&)> disabledDate;
    std::function<std::wstring(const Date&)> formatter;
    Slot dateCell;
    std::function<void(int)> onView;
    std::function<void(const Date&)> onPick;
    std::function<void(const Date&)> onHover;
    std::function<void(const Date&)> onCursor;
    std::function<void(int)> onMonthDelta;
    std::function<void(int)> onYearDelta;
    std::function<void(int, int)> onJump;
    std::function<void()> onToday;
    // ---- 拓展：多选与周/月/年/季度选择模式 ----
    DatePickerType mode = DatePickerType::Date;
    const std::vector<Date>* multiSelected = nullptr;
    Date hover{};                 // 悬停预览日期（用于 Week 行高亮等）
    bool disabled = false;
};

NodeRef DatePanel(const DatePanelProps& props);
bool DatePanelKey(const DatePanelProps& props, Event& e);

}  // namespace el::ui
