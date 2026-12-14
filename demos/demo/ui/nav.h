// 导航类小部件：一级功能轨按钮、二级侧栏条目、紧凑分段切换器。
#pragma once

#include "el/ui.h"

#include <functional>

namespace demo {

using namespace el;
using namespace el::ui;

// 48px 极窄功能轨图标按钮（36×34，选中态左侧 2.5px 主色条）
void ActivityIconButton(const wchar_t* iconName, const wchar_t* tip, bool active,
                        std::function<void()> onClick);

// 二级侧栏正文项：图标 + 标签 + 右侧元信息
void DrawerNavItem(const wchar_t* iconName, const wchar_t* label, const wchar_t* rightMeta, bool selected,
                   std::function<void()> onClick);

// 二级侧栏筛选项：语义色圆点 + 标签 + 计数
void DrawerFilterItem(TokenId dotColor, const wchar_t* label, const wchar_t* countText, bool active,
                      std::function<void()> onClick);

// 布局基准项：左侧 L 码 + 标题
void DrawerBenchItem(const wchar_t* code, const wchar_t* title, bool selected, std::function<void()> onClick);

void DrawerGroupTitle(const wchar_t* title);

// 紧凑分段切换器（组件规范：上下 / 对照 / 示例）
void SegmentedSwitch(int current, const wchar_t* const* labels, int count, std::function<void(int)> onPick);

}  // namespace demo
