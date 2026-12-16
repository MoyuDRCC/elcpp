// Word / PPT 共享媒体惰性解码与 ImageStore 跨窗口安全桥接缓存（组件实例级持有，绝不挂于共享文档对象）。
#pragma once

#include "el/gfx/canvas.h"
#include "el/gfx/image.h"
#include "el/ooxml/media_store.h"

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace el {
struct SvgDocument;
}

namespace el::ui::doc_detail {

struct ResolvedMedia {
    ImageRef image{};           // 位图句柄（PNG/JPEG/BMP/GIF）
    float pixelW = 0.f;         // 解码后位图宽（用于 srcRect 像素坐标换算）
    float pixelH = 0.f;
    const SvgDocument* svg = nullptr;  // 纯矢量 SVG 文档（仅缺失主位图时回退）
    bool valid() const noexcept { return image.valid() || svg != nullptr; }
};

class DocMediaCache {
public:
    DocMediaCache() = default;
    ~DocMediaCache();
    DocMediaCache(const DocMediaCache&) = delete;
    DocMediaCache& operator=(const DocMediaCache&) = delete;

    // 绑定目标文档的 MediaStore；若文档切换则安全回收旧句柄
    void bindMedia(const std::shared_ptr<ooxml::MediaStore>& media);

    // 按 mediaId 获取可绘制媒体（内部自动校验当前窗口 ImageStore* 与 LRU 淘汰重建）
    ResolvedMedia acquire(uint32_t mediaId, float maxDecodeSide = 2048.f);

    // 显式释放当前窗口下的全部 ImageHandle（安全检查 boundStore_ == imagesOrNull()）
    void clear();

    // 在 Canvas 上按目标矩形绘制已解析媒体（支持 srcRect 归一化裁剪、负值留白外扩与透明度）
    static void draw(Canvas& c,
                     const ResolvedMedia& media,
                     const Rect& dst,
                     float cropL = 0.f,
                     float cropT = 0.f,
                     float cropR = 0.f,
                     float cropB = 0.f,
                     float opacity = 1.f);

private:
    struct CachedEntry {
        ImageHandle handle{};
        std::shared_ptr<SvgDocument> svg;
        float decodedMaxSide = 0.f;  // 已解码分辨率上限（主画布高倍请求可触发按需升级）
        uint8_t createFailCount = 0; // DeviceLost 瞬态失败重试计数（满额前不永久标坏）
        double lastFailMs = 0.0;
        bool failed = false;
    };

    void releaseOnCurrentStore();

    std::weak_ptr<ooxml::MediaStore> boundMedia_;
    bool hasBoundMedia_ = false;
    ImageStore* boundStore_ = nullptr;
    std::unordered_map<uint32_t, CachedEntry> entries_;
};

}  // namespace el::ui::doc_detail
