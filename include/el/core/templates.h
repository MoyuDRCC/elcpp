// 模板注册：只读绘制函数的替换表（14）。函数指针而非 std::function：零分配、可内联。
#pragma once

#include "el/core/composer.h"

namespace el {

struct Templates {
    static void override(ComponentKind kind, DrawFn fn);
    // 未注册返回 nullptr，调用方回退到组件自带的默认实现
    static DrawFn get(ComponentKind kind);
    static bool has(ComponentKind kind);
};

}  // namespace el
