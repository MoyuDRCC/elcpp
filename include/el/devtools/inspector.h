// 内嵌 DevTools Inspector：仅在 EL_ENABLE_INSPECTOR 开启时编译，Release 默认零字节剔除。
#pragma once

#include "el/core/composer.h"

namespace el::devtools {

#ifdef EL_ENABLE_INSPECTOR

// 在窗口根闭包末尾调用：挂载右侧停靠检查器与盒模型高亮覆盖层（所有节点标记 uncounted，不污染业务树与统计）
void InspectorOverlay();
// 供全局键盘处理器调用：处理 F12 / Ctrl+Shift+I 开关、Ctrl+Shift+C 拾取、Esc 取消拾取
bool handleInspectorShortcut(Event& e);

bool isInspectorOpen();
void setInspectorOpen(bool open);
void toggleInspector();
bool isPickerActive();
void setPickerActive(bool active);

#else

inline void InspectorOverlay() {}
inline bool handleInspectorShortcut(Event&) { return false; }
inline bool isInspectorOpen() { return false; }
inline void setInspectorOpen(bool) {}
inline void toggleInspector() {}
inline bool isPickerActive() { return false; }
inline void setPickerActive(bool) {}

#endif

}  // namespace el::devtools
