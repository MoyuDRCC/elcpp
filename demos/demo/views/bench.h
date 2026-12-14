// 布局基准视图：L01–L17 的规则判定沙盒。
#pragma once

#include "app/shell.h"
#include "content/bench_pages.h"

namespace demo {

ShellContent BenchChrome(const AppState& st, const bench::PageInfo* pages, std::size_t count, int index);
void BenchCanvas(const AppState& st, const bench::PageInfo* pages, std::size_t count, int index);

}  // namespace demo
