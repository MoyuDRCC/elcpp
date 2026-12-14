// POSIX / Linux 下的编译器断点与本地时间原语。
#include "os_compat.h"

#include <cstdlib>

namespace el::detail {

void debugBreak() {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_trap();
#else
    std::abort();
#endif
}

bool localTime(std::time_t now, std::tm* out) {
    if (!out) return false;
    return localtime_r(&now, out) != nullptr;
}

}  // namespace el::detail
