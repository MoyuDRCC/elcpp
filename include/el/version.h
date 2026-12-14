// 框架版本信息：采用 yy.mmdd.hhmm 格式，每次构建自动刷新。
// 本头本身保持稳定，不含变化时间戳宏，避免每次构建触发业务全量重编；
// 若消费预编译 SDK 且需要编译期宏，可额外包含 "el/build_version.h"。
#pragma once

namespace el {

struct Version {
    int major = 0;               // 年份后两位（yy，如 26）
    int minor = 0;               // 月日（mmdd，如 1123）
    int patch = 0;               // 时分（hhmm，如 1015）
    const char* text = "";       // 固定零填充格式 "yy.mmdd.hhmm"（如 "26.1123.1015"）
    const wchar_t* wtext = L"";  // 宽字符格式 L"yy.mmdd.hhmm"
};

// 返回当前构建的框架版本号（运行期读取，不随头文件变动触发级联重编）
Version version() noexcept;
const char* versionString() noexcept;
const wchar_t* versionWString() noexcept;

}  // namespace el
