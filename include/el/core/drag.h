// 跨组件、跨窗口统一内部拖放会话（R2 零平台头，D8 零 RTTI）。
// 支持文件树拖入编辑器分栏、标签页跨 OS 独立窗口拖放回嵌等交互。
#pragma once

#include "el/core/composer.h"
#include "el/core/input.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace el {

struct DragPayload {
    std::string mimeType;                 // 如 "el/file-paths" / "el/dock-tab" / "el/tree-nodes"
    std::wstring summary;                 // 拖拽浮层提示文本
    std::shared_ptr<const void> data;     // 业务自定义结构（零 RTTI，由 mimeType 约定类型）
    std::vector<std::wstring> filePaths;  // 附带文件路径集合（方便拖入编辑器直接打开）
    Size ghostSize{ 0.f, 0.f };           // 幽灵浮层尺寸（为 0 时使用默认卡片尺寸）
    std::function<void(Canvas&, Size)> ghostPaint;  // 自定义幽灵绘制（为空时绘制内置样式卡片）
};

// 从指定源节点发起一次进程内拖放会话（必须在左键按下移动超过拖拽阈值后于 UI 线程调用）
bool beginDrag(DragPayload payload, NodeRef sourceNode = {});
bool isDragging();
const DragPayload* activeDragPayload();
void cancelDrag();

}  // namespace el
