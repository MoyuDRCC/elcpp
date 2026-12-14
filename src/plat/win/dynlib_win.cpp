// Windows 动态库运行时加载实现。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "el/plat/dynlib.h"

#ifndef LOAD_LIBRARY_SEARCH_APPLICATION_DIR
#define LOAD_LIBRARY_SEARCH_APPLICATION_DIR 0x00000200
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

namespace el {

void* dynlibOpen(const wchar_t* nameOrPath) {
    if (!nameOrPath || !*nameOrPath) return nullptr;
    bool hasPathSep = false;
    for (const wchar_t* p = nameOrPath; *p; ++p) {
        if (*p == L'\\' || *p == L'/') {
            hasPathSep = true;
            break;
        }
    }
    if (!hasPathSep) {
        // 裸文件名仅从应用目录或 System32 加载，防御当前工作目录 / PATH DLL 劫持
        return static_cast<void*>(LoadLibraryExW(
            nameOrPath, nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32));
    }
    return static_cast<void*>(LoadLibraryW(nameOrPath));
}

void* dynlibSym(void* handle, const char* symbol) {
    if (!handle || !symbol || !*symbol) return nullptr;
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), symbol));
}

void dynlibClose(void* handle) {
    if (handle) FreeLibrary(static_cast<HMODULE>(handle));
}

}  // namespace el
