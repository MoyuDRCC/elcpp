// 极简系统/编译器原语隔离：由 CMake 按平台选编 os_compat_win / os_compat_posix，内核与组件不出现 #ifdef。
#pragma once

#include <ctime>

namespace el::detail {

void debugBreak();
bool localTime(std::time_t now, std::tm* out);

}  // namespace el::detail
