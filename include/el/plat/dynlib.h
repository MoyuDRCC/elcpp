// 动态库运行时加载接缝（隔离平台头，供 PDFium / WebView 等可选运行时扩展使用）。
#pragma once

namespace el {

void* dynlibOpen(const wchar_t* nameOrPath);
void* dynlibSym(void* handle, const char* symbol);
void dynlibClose(void* handle);

}  // namespace el
