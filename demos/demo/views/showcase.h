// 组件规范视图：文档式布局（页头 / 使用说明 / 示例 / API / 右侧速览）。
#pragma once

#include "app/shell.h"
#include "content/catalog.h"

namespace demo {

ShellContent ShowcaseChrome(const AppState& st, const showcase::DocSection* docs, std::size_t count, int index);
void ShowcaseCanvas(const AppState& st, const showcase::DocSection* docs, std::size_t count, int index);

}  // namespace demo
