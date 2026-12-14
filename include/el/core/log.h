// 日志与断言（18 §5/§6）：自带极简实现，不引第三方库。
#pragma once

#include <cstdarg>
#include <cstdint>

namespace el {

enum class LogLevel : uint8_t { Error = 0, Warn, Info, Trace };

// 模块名固定 5 字符对齐（如 "theme"、"gfx  "、"core "）
void logMessage(LogLevel level, const char* module, const char* fmt, ...);
void setLogLevel(LogLevel level);
void logSetFile(const wchar_t* path);

#if !defined(NDEBUG)
#define EL_ASSERT(cond)                                                                      \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            el::onAssertFailed(#cond, __FILE__, __LINE__);                                   \
        }                                                                                    \
    } while (0)
#else
#define EL_ASSERT(cond) ((void)0)
#endif

// 始终检查：失败记 warn 并继续
#define EL_ENSURE(cond, module)                                                              do {                                                                                         if (!(cond)) {                                                                               el::logMessage(el::LogLevel::Warn, module, "ensure failed: %s", #cond);               }                                                                                    } while (0)

void onAssertFailed(const char* expr, const char* file, int line);

}  // namespace el