// 渲染接缝：Surface 是"一个窗口的绘制目标"，Renderer 是进程共享的设备（06 §7）。
// 核心层只看到这两个接口，不出现 D3D/D2D 类型（03 §6）。
#pragma once

#include "el/base.h"
#include "el/gfx/canvas.h"
#include "el/gfx/image.h"
#include "el/gfx/text_shaper.h"

#include <string_view>
#include <vector>

namespace el {

struct PresentDesc {
    void* nativeWindow = nullptr;  // 平台窗口句柄（接口层不出现 HWND）
    int widthPx = 0;
    int heightPx = 0;
    float dpi = 96.f;
};

enum class PresentResult : uint8_t { Drawn, Occluded, DeviceLost };

// 一个窗口的绘制目标：交换链 + 目标位图 + 画布 + 文本整形 + 图片缓存。
// 这些都绑在"某一个目标位图"上，生命期与窗口一致（DPI 属于窗口，布局缓存键含 DPI）。
class Surface {
public:
    virtual ~Surface() = default;

    // 首次创建、尺寸变化、DPI 变化、设备重建都走这里；幂等，可重复调用
    virtual bool resize(const PresentDesc& desc) = 0;
    // 底层共享设备已被其他窗口重建时返回 true，通知当前窗口在 beginFrame 前同步重建自身目标
    virtual bool needsRebuild() const { return false; }
    virtual Canvas& beginFrame(Color clearColor) = 0;
    // 是否支持按脏矩形局部重绘与提交（避免单个小动画触发整窗光栅化与交换）
    virtual bool supportsPartialPresent() const { return false; }
    // 局部帧起始：根据请求脏矩形列表与缓冲历史计算实际需重绘的互不重叠局部区域（写入 outPaintDip）；
    // 若当前必须整窗重绘（如首次呈现、尺寸变更或脏区总面积超阈值），将 outPaintDip 置空并回退到整窗 beginFrame。
    virtual Canvas& beginPartialFrame(Color clearColor, const Rect* dirtyDip, size_t dirtyCount,
                                      std::vector<Rect>* outPaintDip) {
        (void)dirtyDip;
        (void)dirtyCount;
        if (outPaintDip) outPaintDip->clear();
        return beginFrame(clearColor);
    }
    // 局部多趟绘制：对 beginPartialFrame 返回的每个互不重叠矩形配对调用 beginPartialPass / endPartialPass
    virtual void beginPartialPass(size_t index) { (void)index; }
    virtual void endPartialPass() {}
    // 返回 false 表示设备丢失，调用方需重建后重绘整窗。
    // vsync=false 用于系统模态循环（拖拽缩放）与"同一帧里非首个窗口"：
    // 不阻塞等垂直同步，由合成器队列自然节流
    virtual bool endFrame(bool vsync = true) = 0;
    // 区分正常呈现、窗口被遮挡（DXGI_STATUS_OCCLUDED 退避）与设备丢失
    virtual PresentResult presentFrame(bool vsync = true) {
        return endFrame(vsync) ? PresentResult::Drawn : PresentResult::DeviceLost;
    }
    // 遮挡期间零绘制开销探测窗口是否已恢复可见（如 DXGI_PRESENT_TEST）
    virtual PresentResult checkOccluded() { return PresentResult::Drawn; }
    virtual TextShaper& shaper() = 0;
    // 图像解码与缓存：与设备同生命周期，设备重建后由实现方整体失效
    virtual ImageStore& images() = 0;
    virtual float dpi() const = 0;
    // 亮色 ClearType / 暗色灰度（03 §8，由主题 text.antialias 决定）
    virtual void setGrayscaleText(bool grayscale) = 0;
    // 释放可回收的临时渲染资源（窗口最小化或空闲稳定后触发，降低显存与内存常驻峰值）
    virtual void trim(bool aggressive = false) { (void)aggressive; }
    // 将当前离屏帧缓冲导出为 PNG（供自动化视觉回归截图使用，不支持的后端返回 false）
    virtual bool saveSnapshotPng(std::string_view utf8Path) { (void)utf8Path; return false; }
    // 底层合成槽：仅当窗口挂载无 Airspace 原生合成宿主（如 WebView2 Composition）时按需翻转 DComp 层级；
    // 未挂载时窗口保持零成本不透明常规路径（topmost=FALSE, ALPHA_IGNORE）。
    virtual bool supportsCompositionUnderlay() const { return false; }
    virtual void* acquireCompositionUnderlay(void** outDevice) {
        (void)outDevice;
        return nullptr;
    }
    virtual void releaseCompositionUnderlay(void* slotVisual) { (void)slotVisual; }
    virtual void commitCompositionUnderlay() {}
};

// 进程级设备：所有窗口共享一份 D3D11/D2D 设备，每窗口一个 Surface（06 §7）。
class Renderer {
public:
    virtual ~Renderer() = default;

    // 后端标识（"d2d" / "cairo" / "vulkan"）
    virtual const char* backendName() const { return "default"; }
    // 是否使用合成器视觉表面承载客户区（如 DirectComposition），供建窗时省略系统重定向位图
    virtual bool usesCompositionSurface() const { return false; }
    // 每窗口一个 Surface，所有权归调用方（必须在 Renderer 之前销毁）
    virtual Surface* createSurface(const PresentDesc& desc) = 0;
    // 主题切换：广播到所有 Surface
    virtual void setGrayscaleText(bool grayscale) = 0;
    virtual void clearTextCache() = 0;
    virtual bool deviceLost() const = 0;
    virtual void trim(bool aggressive = false) { (void)aggressive; }
};

}  // namespace el
