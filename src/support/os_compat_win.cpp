// Windows 下的编译器断点与本地时间原语。
#include "os_compat.h"

#include <intrin.h>

namespace el::detail {

void debugBreak() { __debugbreak(); }

bool localTime(std::time_t now, std::tm* out) {
    if (!out) return false;
    return localtime_s(out, &now) == 0;
}

}  // namespace el::detail
