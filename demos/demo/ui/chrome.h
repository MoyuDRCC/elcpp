// 无边框窗口自绘件：标题栏拖拽区与 Win11 窗体按钮。
#pragma once

#include "app/metrics.h"

#include "el/ui.h"

#include <functional>

namespace demo {

using namespace el;
using namespace el::ui;

// 顶栏拖拽区：按下交给系统移动循环，400ms 内再次按下视为双击最大化
void DragRegion(State<double> lastClick, Modifier m, Slot content = {});

// Win11 窗体按钮：kind 0 最小化 / 1 最大化还原 / 2 关闭
void WinCaptionButton(int kind, std::function<void()> onClick);

}  // namespace demo
