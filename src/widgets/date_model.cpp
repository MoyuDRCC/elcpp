#include "date_model.h"
#include "os_compat.h"

#include <algorithm>
#include <ctime>

namespace el::ui {
namespace {

int64_t daysFromCivil(int y, int m, int d) {
    y -= m <= 2 ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void civilFromDays(int64_t z, int& year, int& month, int& day) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp + (mp < 10 ? 3 : -9);
    year = static_cast<int>(yoe + era * 400 + (m <= 2 ? 1 : 0));
    month = static_cast<int>(m);
    day = static_cast<int>(d);
}

std::wstring pad(int value, size_t digits) {
    std::wstring out = std::to_wstring(value);
    while (out.size() < digits) out.insert(out.begin(), L'0');
    return out;
}

}  // namespace

bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int daysInMonth(int year, int month) {
    static const int kDays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    const int m = std::clamp(month, 1, 12);
    if (m == 2 && isLeapYear(year)) return 29;
    return kDays[m - 1];
}

Date makeDate(int year, int month, int day) {
    const int m = std::clamp(month, 1, 12);
    return Date{ year, m, std::clamp(day, 1, daysInMonth(year, m)), true };
}

Date todayDate() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    el::detail::localTime(now, &local);
    return makeDate(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
}

int weekdayOf(const Date& date) {
    const int64_t days = daysFromCivil(date.year, date.month, date.day);
    int index = static_cast<int>((days + 3) % 7);
    if (index < 0) index += 7;
    return index;
}

Date addDays(const Date& date, int days) {
    int y = 0, m = 0, d = 0;
    civilFromDays(daysFromCivil(date.year, date.month, date.day) + days, y, m, d);
    return makeDate(y, m, d);
}

Date addMonths(const Date& date, int months) {
    const int total = date.year * 12 + (date.month - 1) + months;
    const int year = total >= 0 ? total / 12 : (total - 11) / 12;
    const int month = total - year * 12 + 1;
    return makeDate(year, month, date.day);
}

int isoWeekOfYear(const Date& date) {
    // Thursday of the same ISO week defines the ISO week-year
    const Date thu = addDays(date, 3 - weekdayOf(date));
    const Date jan4 = makeDate(thu.year, 1, 4);
    const Date week1Mon = addDays(jan4, -weekdayOf(jan4));
    const int64_t diff = daysFromCivil(thu.year, thu.month, thu.day) -
                         daysFromCivil(week1Mon.year, week1Mon.month, week1Mon.day);
    return static_cast<int>(diff / 7) + 1;
}

void weekBounds(const Date& date, Date* monday, Date* sunday) {
    const int wd = weekdayOf(date);
    if (monday) *monday = addDays(date, -wd);
    if (sunday) *sunday = addDays(date, 6 - wd);
}

int quarterOf(int month) {
    return (std::clamp(month, 1, 12) - 1) / 3 + 1;
}

int compareDate(const Date& a, const Date& b) {
    if (a.year != b.year) return a.year < b.year ? -1 : 1;
    if (a.month != b.month) return a.month < b.month ? -1 : 1;
    if (a.day != b.day) return a.day < b.day ? -1 : 1;
    return 0;
}

bool sameDate(const Date& a, const Date& b) {
    return a.set && b.set && a.year == b.year && a.month == b.month && a.day == b.day;
}

bool sameMonth(const Date& a, const Date& b) {
    return a.set && b.set && a.year == b.year && a.month == b.month;
}

void monthGrid(int year, int month, Date out[42]) {
    const Date first = makeDate(year, month, 1);
    const Date start = addDays(first, -weekdayOf(first));
    for (int i = 0; i < 42; ++i) out[i] = addDays(start, i);
}

std::wstring formatDate(const Date& date, std::wstring_view pattern) {
    std::wstring out;
    out.reserve(pattern.size() + 8);
    for (size_t i = 0; i < pattern.size();) {
        const wchar_t ch = pattern[i];
        size_t run = 1;
        while (i + run < pattern.size() && pattern[i + run] == ch) ++run;
        if ((ch == L'y' || ch == L'Y') && run >= 2) {
            out += run >= 4 ? pad(date.year, 4) : pad(date.year % 100, 2);
        } else if (ch == L'M') {
            out += pad(date.month, run >= 2 ? 2 : 1);
        } else if (ch == L'd' || ch == L'D') {
            out += pad(date.day, run >= 2 ? 2 : 1);
        } else if (ch == L'w' || ch == L'W') {
            out += pad(isoWeekOfYear(date), run >= 2 ? 2 : 1);
        } else if (ch == L'Q' || ch == L'q') {
            out += std::to_wstring(quarterOf(date.month));
        } else {
            out.append(pattern.substr(i, run));
        }
        i += run;
    }
    return out;
}

}  // namespace el::ui
