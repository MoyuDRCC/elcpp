// 图像资源接缝：组件按路径或内存句柄取句柄，解码与缓存由后端实现，Canvas 只负责画（03 §2）。
// 解码按显示尺寸降采样、缓存按字节预算回收，位图常驻内存与图片原始分辨率无关。
#pragma once

#include "el/gfx/canvas.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace el {

// 解码尺寸请求（DIP）：组件按自身上屏尺寸索取，后端不会解出超过该尺寸的位图
struct ImageRequest {
    float maxWidth = 0.f;   // <= 0 表示不限制
    float maxHeight = 0.f;
};

// 原始尺寸用于布局与 fit 计算，decoded 尺寸用于源矩形换算（decoded <= 原始）
struct ImageInfo {
    float width = 0.f;
    float height = 0.f;
    float decodedWidth = 0.f;
    float decodedHeight = 0.f;
    bool ready = false;
    bool failed = false;
};

// 内存位图句柄（EX-2）：值语义，不拥有资源；尺寸随句柄返回，组件不必再查 store。
// 谁创建谁释放：release(handle) 立即回收；字节预算超限时后端按 LRU 回收，此后句柄失效。
struct ImageHandle {
    uint64_t id = 0;      // 0 表示无效句柄
    float width = 0.f;    // 位图尺寸（DIP；位图像素与 DIP 1:1，11 §7）
    float height = 0.f;
    bool valid() const { return id != 0; }
};

// 图像缓存统计快照
struct ImageStoreStats {
    std::size_t bytesInUse = 0;
    std::size_t budget = 0;
    std::size_t cachedPaths = 0;
    std::size_t activeHandles = 0;
};

class ImageStore {
public:
    virtual ~ImageStore() = default;

    // 取图像句柄：未缓存时按 req 解码并降采样；已缓存且尺寸够用时直接复用。
    // 失败返回无效句柄，随后 info().failed 为真（组件据此显示兜底文案）。
    virtual ImageRef acquire(const std::wstring& path, ImageRequest req = {}) = 0;
    // 只读原始尺寸：不解码位图，供 fit 计算与查看器适配使用
    virtual ImageInfo info(const std::wstring& path) = 0;
    // 帧边界：beginFrame 回收上一帧未被使用的位图，endFrame 结算本帧使用情况
    virtual void beginFrame() = 0;
    virtual void endFrame() = 0;
    virtual std::size_t bytesInUse() const = 0;
    virtual std::size_t budget() const { return 32u * 1024u * 1024u; }
    virtual ImageStoreStats stats() const { return { bytesInUse(), budget(), 0, 0 }; }

    // ---- 内存位图（EX-2）：相机预览、缩略图、预览大图 ----
    // 从编码字节创建（PNG / JPEG / BMP，多帧格式取首帧），按原像素尺寸解码（受后端最大边长封顶）；
    // 数据只在调用期间有效，store 不保留原始字节。失败返回无效句柄并记 6003。
    virtual ImageHandle create(const void* data, std::size_t size) = 0;
    // 按请求尺寸上限降采样解码内存字节（用于文档/演示文稿内嵌大图防爆显存与预算）
    virtual ImageHandle create(const void* data, std::size_t size, ImageRequest req) {
        (void)req;
        return create(data, size);
    }
    // 从 RGBA8888 像素创建：stride 为每行字节数，<= 0 表示 width * 4；alpha 未预乘
    virtual ImageHandle createRgba(int width, int height, int stride, const void* pixels) = 0;
    // 取位图并登记本帧使用；句柄无效或已被预算回收时返回空句柄
    virtual ImageRef acquireHandle(ImageHandle handle) = 0;
    // 释放内存位图：句柄立即失效，字节预算同时归还
    virtual void release(ImageHandle handle) = 0;
    // 位图常驻字节预算（路径缓存与内存句柄共用一份）：超预算按 LRU 回收，默认 32MB
    virtual void setBudget(std::size_t bytes) = 0;
    // 使指定路径的尺寸与位图缓存失效（磁盘图片被覆盖或用户手动重载时调用）
    virtual void invalidate(const std::wstring& /*path*/) {}
};

// 当前窗口的图片缓存（随窗口的 Surface）；没有当前视图时 images() 断言、imagesOrNull() 返回空
ImageStore& images();
ImageStore* imagesOrNull();

}  // namespace el
