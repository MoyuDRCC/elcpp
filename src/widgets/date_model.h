// 公历日期运算：闰年、月天数、星期、ISO 周、加减、比较、格式化与月网格。
#pragma once

#include "el/widgets/date_picker.h"

#include <string>
#include <string_view>

namespace el::ui {

bool isLeapYear(int year);
int daysInMonth(int year, int month);   // month 越界按 1..12 钳制

Date makeDate(int year, int month, int day);
Date todayDate();

int weekdayOf(const Date& date);        // 0 = 周一 … 6 = 周日（面板周起始周一）
Date addDays(const Date& date, int days);
Date addMonths(const Date& date, int months);   // 日超出目标月天数时取月末
int isoWeekOfYear(const Date& date);            // ISO-8601 周序数（1..53）
void weekBounds(const Date& date, Date* monday, Date* sunday);
int quarterOf(int month);                       // 1..4

int compareDate(const Date& a, const Date& b);  // <0 / 0 / >0，只比年月日
bool sameDate(const Date& a, const Date& b);    // 两端都 set 且年月日相等
bool sameMonth(const Date& a, const Date& b);   // 两端都 set 且年月相等

// 6×7 月网格：前后用相邻月日期补齐，周起始周一
void monthGrid(int year, int month, Date out[42]);

// 格式化：yyyy/YYYY 四位年、yy/YY 两位年、MM/M 月、dd/DD/d/D 日、WW/W ISO 周、Q 季度
std::wstring formatDate(const Date& date, std::wstring_view pattern);

}  // namespace el::ui
