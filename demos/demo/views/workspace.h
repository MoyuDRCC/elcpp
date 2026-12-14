// 工作台视图：服务总览（KPI / 工具条 / 分页表格 / 检查器）与配置中心。
#pragma once

#include "app/shell.h"
#include "data/services.h"

namespace demo {

// 外壳插槽：侧栏导航、面包屑、标题栏工具、状态栏文案
ShellContent WorkspaceChrome(const AppState& st, const ServiceFilter& data);

// 主画布：按 wsTab 切换服务总览与配置中心
void WorkspaceCanvas(const AppState& st, const ServiceFilter& data);

}  // namespace demo
