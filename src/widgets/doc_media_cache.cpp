// Word / PPT 共享媒体惰性解码与 ImageStore 跨窗口安全桥接缓存实现。
#include "doc_media_cache.h"

#include "el/core/animation.h"
#include "el/gfx/svg_doc.h"

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

namespace el::ui::doc_detail {

DocMediaCache::~DocMediaCache() {
    releaseOnCurrentStore();
}

void DocMediaCache::bindMedia(const std::shared_ptr<ooxml::MediaStore>& media) {
    const auto prev = boundMedia_.lock();
    const bool changed = (prev.get() != media.get()) || (hasBoundMedia_ && !media);
    if (changed) {
        clear();
        boundMedia_ = media;
        hasBoundMedia_ = (media != nullptr);
    }
}

void DocMediaCache::clear() {
    releaseOnCurrentStore();
}

void DocMediaCache::releaseOnCurrentStore() {
    ImageStore* curStore = imagesOrNull();
    // 仅在仍处于同一窗口 ImageStore 时归还旧句柄，绝不向其他窗口的 Store 释放跨窗 ID
    if (curStore != nullptr && curStore == boundStore_) {
        for (auto& [id, entry] : entries_) {
            (void)id;
            if (entry.handle.valid()) {
                curStore->release(entry.handle);
            }
        }
    }
    entries_.clear();
    boundStore_ = nullptr;
}

ResolvedMedia DocMediaCache::acquire(uint32_t mediaId, float maxDecodeSide) {
    if (mediaId == 0u) return {};
    const auto media = boundMedia_.lock();
    if (!media) return {};

    ImageStore* curStore = imagesOrNull();
    if (curStore != boundStore_) {
        // 窗口或图形设备已切换：直接丢弃旧缓存表，严禁向新 store 释放旧句柄
        entries_.clear();
        boundStore_ = curStore;
    }

    const float reqSide = (maxDecodeSide > 0.f) ? maxDecodeSide : 2048.f;
    const auto it = entries_.find(mediaId);
    if (it != entries_.end()) {
        CachedEntry& cached = it->second;
        if (cached.failed) return {};
        if (cached.createFailCount > 0u && !cached.handle.valid() && !cached.svg) {
            // 指数退避（800ms -> 1600ms -> 3200ms -> 封顶 5000ms），设备恢复后可自动重建而不永久标坏
            const double backoffMs = std::min(5000.0, 800.0 * static_cast<double>(1u << std::min<uint8_t>(cached.createFailCount - 1u, 3u)));
            if (animationNowMs() - cached.lastFailMs < backoffMs) return {};
        }
        if (cached.svg) {
            return ResolvedMedia{ {}, 0.f, 0.f, cached.svg.get() };
        }
        if (cached.handle.valid() && curStore != nullptr) {
            // 若请求分辨率高于已缓存上限（如缩略图 512px -> 主画布 2048px），释放旧句柄按高分辨重建
            const bool needUpgrade = (cached.decodedMaxSide > 0.f && reqSide > cached.decodedMaxSide + 1.f &&
                                      std::max(cached.handle.width, cached.handle.height) >= cached.decodedMaxSide - 2.f);
            if (needUpgrade) {
                curStore->release(cached.handle);
                cached.handle = ImageHandle{};
                cached.decodedMaxSide = 0.f;
            } else {
                const ImageRef ref = curStore->acquireHandle(cached.handle);
                if (ref.valid()) {
                    return ResolvedMedia{ ref, cached.handle.width, cached.handle.height, nullptr };
                }
            }
            // 句柄已被后端 LRU 淘汰、设备丢失或触发分辨率升级，继续向下自动重建
        }
    }

    const ooxml::MediaKind kind = media->kind(mediaId);
    if (kind == ooxml::MediaKind::Emf ||
        kind == ooxml::MediaKind::Wmf ||
        kind == ooxml::MediaKind::Unknown) {
        entries_[mediaId].failed = true;
        return {};
    }

    if (kind == ooxml::MediaKind::Svg) {
        CachedEntry& entry = entries_[mediaId];
        std::vector<uint8_t> bytes;
        if (!media->extract(mediaId, &bytes) || bytes.empty()) {
            entry.failed = true;
            return {};
        }
        auto doc = std::make_shared<SvgDocument>();
        const std::string_view xml(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (!SvgDocument::parse(xml, doc.get()) || !doc->valid()) {
            entry.failed = true;
            return {};
        }
        entry.svg = std::move(doc);
        return ResolvedMedia{ {}, 0.f, 0.f, entry.svg.get() };
    }

    // 位图格式需要有效 ImageStore；尚未绑定窗口前暂不标失败，留待首次绘制时解码
    if (curStore == nullptr) return {};

    CachedEntry& entry = entries_[mediaId];
    entry.handle = ImageHandle{};
    std::vector<uint8_t> bytes;
    if (!media->extract(mediaId, &bytes) || bytes.empty()) {
        entry.failed = true;
        return {};
    }

    const ImageHandle handle = curStore->create(bytes.data(), bytes.size(), ImageRequest{ reqSide, reqSide });
    if (!handle.valid()) {
        // DeviceLost 重建期间 create 可能瞬态失败：封顶退避持续可重试，设备恢复后自动加载
        entry.lastFailMs = animationNowMs();
        if (entry.createFailCount < 8u) ++entry.createFailCount;
        return {};
    }

    entry.createFailCount = 0u;
    entry.handle = handle;
    entry.decodedMaxSide = reqSide;
    const ImageRef ref = curStore->acquireHandle(entry.handle);
    if (!ref.valid()) return {};
    return ResolvedMedia{ ref, entry.handle.width, entry.handle.height, nullptr };
}

void DocMediaCache::draw(Canvas& c,
                         const ResolvedMedia& media,
                         const Rect& dst,
                         float cropL,
                         float cropT,
                         float cropR,
                         float cropB,
                         float opacity) {
    if (!media.valid() || dst.empty() || opacity <= 0.f) return;
    const float alpha = std::clamp(opacity, 0.f, 1.f);

    // 统一处理 OOXML srcRect 归一化裁剪：正值裁剪源图，负值向内收缩目标框留白
    const float spanX = 1.f - cropL - cropR;
    const float spanY = 1.f - cropT - cropB;
    if (spanX <= 1e-5f || spanY <= 1e-5f) return;

    if (media.image.valid()) {
        if (media.pixelW <= 0.f || media.pixelH <= 0.f) return;

        const float normL = std::clamp(cropL, 0.f, 1.f);
        const float normT = std::clamp(cropT, 0.f, 1.f);
        const float normR = std::clamp(1.f - cropR, 0.f, 1.f);
        const float normB = std::clamp(1.f - cropB, 0.f, 1.f);
        const Rect src{
            normL * media.pixelW,
            normT * media.pixelH,
            (normR - normL) * media.pixelW,
            (normB - normT) * media.pixelH,
        };

        const float dstL = dst.x + ((normL - cropL) / spanX) * dst.w;
        const float dstT = dst.y + ((normT - cropT) / spanY) * dst.h;
        const float dstR = dst.x + ((normR - cropL) / spanX) * dst.w;
        const float dstB = dst.y + ((normB - cropT) / spanY) * dst.h;
        const Rect adjDst{ dstL, dstT, dstR - dstL, dstB - dstT };

        if (src.w > 0.f && src.h > 0.f && adjDst.w > 0.f && adjDst.h > 0.f) {
            c.drawImage(media.image, adjDst, src, alpha);
        }
        return;
    }

    if (media.svg != nullptr) {
        const bool hasCrop = (cropL != 0.f || cropT != 0.f || cropR != 0.f || cropB != 0.f);
        const Rect svgDst{
            dst.x - (cropL / spanX) * dst.w,
            dst.y - (cropT / spanY) * dst.h,
            dst.w / spanX,
            dst.h / spanY,
        };
        if (svgDst.empty()) return;

        if (hasCrop) c.pushRoundRectClip(dst, 0.f);
        if (alpha < 0.999f) c.pushOpacity(alpha, dst);
        media.svg->paint(c, svgDst, Color(0xFF000000u), !hasCrop);
        if (alpha < 0.999f) c.popOpacity();
        if (hasCrop) c.popClip();
    }
}

}  // namespace el::ui::doc_detail
