// Linux 渲染与窗口解耦契约：仅 el_gfx_cairo / el_gfx_vulkan 与 el_plat_linux 内部共享，不进入公开头。
#pragma once

#include <cstdint>

namespace el::detail {

struct LinuxPixelBuffer {
    uint8_t* data = nullptr;
    int widthPx = 0;
    int heightPx = 0;
    int stride = 0;       // BGRA32 预乘，4 字节对齐
    int bufferIndex = 0;  // 双缓冲槽位编号（0 或 1）
};

// Window::nativeHandle() 在 Linux 下返回 LinuxPresentTarget*
class LinuxPresentTarget {
public:
    virtual ~LinuxPresentTarget() = default;

    // 调整双缓冲尺寸（幂等）；返回 false 表示分配失败
    virtual bool resizeBuffers(int widthPx, int heightPx) = 0;
    // 获取本帧可写后缓冲（避开仍在异步提交中的前缓冲）
    virtual bool acquireBackBuffer(LinuxPixelBuffer* out) = 0;
    // 提交后缓冲到窗口；返回 false 表示目标失效需重建
    virtual bool present(const LinuxPixelBuffer& buf, bool vsync) = 0;
    // 原生 X11 连接与窗口 XID（Vulkan XlibSurfaceKHR 使用，不污染头依赖）
    virtual void* nativeDisplay() const { return nullptr; }
    virtual unsigned long nativeX11Window() const { return 0; }
};

}  // namespace el::detail
