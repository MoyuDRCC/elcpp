// Linux 动态库运行时加载实现（dlopen / dlsym / dlclose）。
#include "el/plat/dynlib.h"
#include "utf.h"

#include <dlfcn.h>

namespace el {

void* dynlibOpen(const wchar_t* nameOrPath) {
    if (!nameOrPath || !*nameOrPath) return nullptr;
    const std::string utf8 = detail::wideToUtf8(std::wstring(nameOrPath));
    if (utf8.empty()) return nullptr;
    return dlopen(utf8.c_str(), RTLD_LAZY | RTLD_LOCAL);
}

void* dynlibSym(void* handle, const char* symbol) {
    if (!handle || !symbol || !*symbol) return nullptr;
    return dlsym(handle, symbol);
}

void dynlibClose(void* handle) {
    if (handle) dlclose(handle);
}

}  // namespace el
