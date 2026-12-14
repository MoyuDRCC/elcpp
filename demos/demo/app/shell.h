// 三栏外壳：48px 功能轨 | 224px 上下文侧栏（可折叠）| 主画布。
#pragma once

#include "app/metrics.h"
#include "app/state.h"
#include "el/ui.h"

#include <string>

namespace demo {

using namespace el;
using namespace el::ui;

// 外壳里"随视图变化"的部分，全部由视图提供；其余（功能轨、窗体按钮、状态栏右侧）由外壳自己画
struct ShellContent {
    std::wstring drawerTitle;   // 二级侧栏标题
    std::wstring drawerBadge;   // 标题右侧等宽徽标（如 "29 节"）
    Slot drawerNav;             // 二级侧栏正文
    Slot breadcrumb;            // 标题栏左侧面包屑
    Slot titleActions;          // 标题栏右侧上下文工具条
    Slot statusLeft;            // 状态栏左侧文案
    Slot main;                  // 主画布
};

void Shell(const AppState& st, const ShellContent& content);

}  // namespace demo
