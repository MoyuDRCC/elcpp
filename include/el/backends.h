// 后端工厂：由当前平台的图形/平台后端提供实现，应用的装配层调用（core 不引用）。
#pragma once

namespace el {

class Renderer;
class Platform;
class Window;

// 平台无关默认工厂（Windows 转发 D2D/Win32，Linux 转发 Cairo/Linux）
Renderer* createDefaultRenderer();
Platform* createDefaultPlatform();

// 具体后端工厂（按需显式调用）
Renderer* createD2DRenderer();
Renderer* createD2DSoftwareRenderer();
Platform* createWin32Platform();
Renderer* createCairoRenderer();
Platform* createLinuxPlatform();
// 轻量 Vulkan 后端（动态加载驱动；allowSoftware=false 时跳过纯软件光栅器，不可用返回 nullptr）
Renderer* createVulkanRenderer(bool allowSoftware = false);

}  // namespace el
