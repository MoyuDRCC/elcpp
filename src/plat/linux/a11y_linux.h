// Linux 无障碍后端：AT-SPI2 over D-Bus（复用平台 libdbus-1 与主循环 poll，零额外线程与依赖）。
#pragma once

#include "plat_linux_internal.h"

#include <memory>

namespace elx {

class LinuxA11y {
public:
    virtual ~LinuxA11y() = default;

    virtual void setHost(const el::A11yHost& host) = 0;
    virtual void onWindowCreated(WindowContext& ctx) = 0;
    virtual void onWindowDestroyed(WindowContext& ctx) = 0;
    virtual void refreshWindow(WindowContext& ctx) = 0;
    virtual void notify(WindowContext& ctx, el::A11yEvent ev, uint32_t nodeId) = 0;
    virtual bool active() const = 0;
};

// 创建 AT-SPI2 服务：未启用 AT-SPI 总线或无会话总线时静默降级为空操作，不影响应用运行
std::unique_ptr<LinuxA11y> createLinuxA11y(DbusLoopHost* dbus);

}  // namespace elx
