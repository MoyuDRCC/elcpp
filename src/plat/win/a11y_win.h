// 无障碍：语义快照 → UIA Provider（19 §5）。平台层内部接口，core 侧不出现 UIA 类型。
#pragma once

#include "el/plat/platform.h"

#include <windows.h>

#include <memory>
#include <vector>

struct IUnknown;

namespace elc {

struct WindowContext;
struct A11yWindow;

// 语义快照的来源：App 通过 Platform::setA11yHost 注册，这里只做转发
void a11yBindHost(WindowContext& ctx, const el::A11yHost& host);
// 平台消息入口：WM_GETOBJECT 与内部动作消息；返回 true 表示已处理
bool a11yTryHandleMessage(WindowContext& ctx, UINT msg, WPARAM wp, LPARAM lp, LRESULT* result);
// 快照刷新：拉一次语义树，换算成屏幕像素后交给 UIA 线程读
void a11yRefresh(WindowContext& ctx);
// 状态变化事件（焦点/结构）
void a11yNotify(WindowContext& ctx, el::A11yEvent ev, uint32_t nodeId);
// 客户端是否来过：来过就每帧刷新快照，保证属性读到的不是旧值
bool a11yAttached(const WindowContext& ctx);
// 窗口销毁：断开 Provider，客户端持有的旧引用立刻失效
void a11yRelease(WindowContext& ctx);
// 登记/更新/反注册合成态原生宿主（如 WebView2 Composition）的 UIA Provider，用于树桥接与命中穿透
void a11yRegisterEmbeddedProvider(HWND hostHwnd, void* tag, IUnknown* uiaProvider, const RECT& screenPx, bool visible);
void a11yUnregisterEmbeddedProvider(HWND hostHwnd, void* tag);

}  // namespace elc
