// 同步模态子窗口（06 §10）：组件层要开一个独立窗口跑阻塞式对话框，但不能依赖装配层。
// App 启动时注册一次宿主实现；组件侧只调用 runModalWindow()，没有宿主（未走 App）时直接失败。
#pragma once

#include "el/core/composer.h"
#include "el/plat/platform.h"

#include <functional>

namespace el {

struct ModalWindowRequest {
    WindowConfig config;          // 标题、尺寸、无边框由调用方填；owner 由宿主填成当前窗口
    Slot root;                    // 窗口根闭包
    std::function<bool()> done;   // 返回 true：本次模态结束（确认 / 取消 / 窗口被销毁）
};

struct ModalWindowHost {
    void* user = nullptr;
    // 开窗 → 跑嵌套帧循环直到 done() → 关窗；返回 false 表示当前无法打开
    bool (*run)(void* user, ModalWindowRequest request) = nullptr;
};

void setModalWindowHost(const ModalWindowHost& host);
bool runModalWindow(ModalWindowRequest request);

}  // namespace el
