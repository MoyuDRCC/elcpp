// Vulkan 双区字形图集（Lasting 顶部持久区 + Transient 底部临时区 + 溢出页帧首延迟紧缩）。
// 设计要点：
// 1) 单页双区：顶部自顶向下存放连续 >=2 帧命中的热字形（Lasting），底部自底向上存放首帧/缩放临时字形（Transient）；
// 2) 零帧内 UV 损坏：绘制中途绝不移动已分配字形，碰撞时落入轻型溢出页并置 repackOnNextFrame，
//    待下一帧 beginFrame()（任何 drawText 录制 UV 前）统一回收溢出页并按需重建紧凑主页；
// 3) 空闲裁剪 trim(false) 立即释放溢出页与超过 300 帧未用的冷格式页，彻底消除长运行显存泄漏。
#include "glyph_atlas_vk.h"

#include <algorithm>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace el::vk {
namespace {

constexpr int kInitialAtlasSize = 512;
constexpr int kMaxAtlasSize = 2048;
constexpr uint32_t kColdGlyphMaxAge = 60;   // 重排紧缩时淘汰 60 帧未命中的冷字形
constexpr uint32_t kColdPageTrimAge = 300;  // 温和裁剪释放 300 帧未访问的冷格式页

struct GlyphKeyHash {
    size_t operator()(const GlyphKey& k) const {
        size_t h = static_cast<size_t>(k.fontId);
        h ^= static_cast<size_t>(k.glyphId) * 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        h ^= static_cast<size_t>(k.sizeQ) * 2654435761u;
        h ^= static_cast<size_t>(k.rgba) * 0x517cc1b727220a95ull;
        return h ^ (static_cast<size_t>(k.format) << 28);
    }
};

enum class AtlasZone : uint8_t {
    Lasting = 0,
    Transient = 1,
    Overflow = 2,
};

struct GlyphRecord {
    GlyphEntry entry{};
    AtlasZone zone = AtlasZone::Transient;
};

int nextPow2Capped(int v, int minDim, int maxDim) {
    int d = minDim;
    while (d < v && d < maxDim) d <<= 1;
    return std::min(d, maxDim);
}

// 主页：顶部 Lasting 自顶向下 + 底部 Transient 自底向上，共享一张纹理零额外切换
struct DualZonePage {
    VkTex2D tex{};
    VkFormat vkFmt = VK_FORMAT_R8_UNORM;
    int bpp = 1;
    int size = kInitialAtlasSize;

    // 顶部 Lasting 货架（自顶向下）
    int lastX = 1;
    int lastY = 1;
    int lastRowH = 0;

    // 底部 Transient 货架（自底向上，每帧 beginFrame O(1) 重置）
    int transX = 1;
    int transBottom = kInitialAtlasSize - 1;
    int transRowH = 0;

    bool init(VkHost* host, int dim, VkFormat fmt, int bytesPerPx) {
        size = dim;
        vkFmt = fmt;
        bpp = bytesPerPx;
        lastX = 1;
        lastY = 1;
        lastRowH = 0;
        resetTransient();
        if (!host->createTexture2D(tex, dim, dim, fmt, VK_IMAGE_USAGE_TRANSFER_DST_BIT, true)) return false;
        const std::vector<uint8_t> zeros(
            static_cast<size_t>(dim) * static_cast<size_t>(dim) * static_cast<size_t>(bpp), 0);
        host->queueTextureUpload(&tex, 0, 0, dim, dim, zeros.data(), zeros.size(), false);
        return true;
    }

    void resetTransient() {
        transX = 1;
        transBottom = size - 1;
        transRowH = 0;
    }

    int lastingBottomLimit() const { return lastY + lastRowH; }
    int transientTopLimit() const { return transBottom - transRowH; }

    float lastingUsageRatio() const {
        return size > 0 ? static_cast<float>(lastingBottomLimit()) / static_cast<float>(size) : 0.f;
    }

    bool allocLasting(int w, int h, int& outX, int& outY) {
        const int padW = w + 1;
        const int padH = h + 1;
        if (padW >= size || padH >= size) return false;
        int nx = lastX;
        int ny = lastY;
        int nrow = lastRowH;
        if (nx + padW > size) {
            nx = 1;
            ny += nrow;
            nrow = 0;
        }
        const int nextBottom = ny + std::max(nrow, padH);
        if (nextBottom > transientTopLimit()) return false;
        outX = nx;
        outY = ny;
        lastX = nx + padW;
        lastY = ny;
        lastRowH = std::max(nrow, padH);
        return true;
    }

    bool allocTransient(int w, int h, int& outX, int& outY) {
        const int padW = w + 1;
        const int padH = h + 1;
        if (padW >= size || padH >= size) return false;
        int nx = transX;
        int nb = transBottom;
        int nrow = transRowH;
        if (nx + padW > size) {
            nx = 1;
            nb -= nrow;
            nrow = 0;
        }
        const int nextRowH = std::max(nrow, padH);
        const int topY = nb - nextRowH;
        if (topY < lastingBottomLimit()) return false;
        outX = nx;
        outY = nb - padH;
        transX = nx + padW;
        transBottom = nb;
        transRowH = nextRowH;
        return true;
    }
};

// 轻型溢出页：仅在单帧中途两区碰撞时临时承接，绝不破坏本帧已录制的 UV，次帧首统一回收
struct OverflowPage {
    VkTex2D tex{};
    int bpp = 1;
    int size = kInitialAtlasSize;
    int curX = 1;
    int curY = 1;
    int rowH = 0;

    bool init(VkHost* host, int dim, VkFormat fmt, int bytesPerPx) {
        size = dim;
        bpp = bytesPerPx;
        curX = 1;
        curY = 1;
        rowH = 0;
        if (!host->createTexture2D(tex, dim, dim, fmt, VK_IMAGE_USAGE_TRANSFER_DST_BIT, true)) return false;
        const std::vector<uint8_t> zeros(
            static_cast<size_t>(dim) * static_cast<size_t>(dim) * static_cast<size_t>(bpp), 0);
        host->queueTextureUpload(&tex, 0, 0, dim, dim, zeros.data(), zeros.size(), false);
        return true;
    }

    bool allocRect(int w, int h, int& outX, int& outY) {
        const int padW = w + 1;
        const int padH = h + 1;
        if (padW >= size || padH >= size) return false;
        if (curX + padW > size) {
            curX = 1;
            curY += rowH;
            rowH = 0;
        }
        if (curY + padH > size) return false;
        outX = curX;
        outY = curY;
        curX += padW;
        rowH = std::max(rowH, padH);
        return true;
    }
};

struct FormatBucket {
    std::unique_ptr<DualZonePage> primary;
    std::vector<std::unique_ptr<OverflowPage>> overflows;
    uint32_t lastUseFrame = 0;
    bool repackOnNextFrame = false;
    int desiredSize = kInitialAtlasSize;
};

class GlyphAtlasImpl final : public GlyphAtlasVk {
public:
    explicit GlyphAtlasImpl(VkHost* host) : host_(host) {}
    ~GlyphAtlasImpl() override { destroyAll(); }

    void beginFrame() override {
        ++frame_;
        prevFrameSeen_.swap(currFrameSeen_);
        currFrameSeen_.clear();

        // 1. 清除上一帧全部 Transient / Overflow 索引（在任何 drawText 录制 UV 前执行，绝无帧内悬空）
        bool needClearSlot[3] = { false, false, false };
        for (int slot = 0; slot < 3; ++slot) {
            FormatBucket& b = buckets_[slot];
            const bool hadOverflow = !b.overflows.empty();
            if (hadOverflow) {
                for (auto& ov : b.overflows) {
                    if (ov && ov->tex.valid()) host_->destroyTexture2D(ov->tex);
                }
                b.overflows.clear();
            }
            if (b.primary) {
                b.primary->resetTransient();
                if (b.primary->lastingUsageRatio() > 0.85f) {
                    if (b.primary->size < kMaxAtlasSize) {
                        b.repackOnNextFrame = true;
                    } else {
                        // 主页已达尺寸上限时仅在存在可回收冷字形时触发重排，避免高密度热字形每帧空转重建
                        for (const auto& kv : entries_) {
                            if (kv.first.format == static_cast<uint8_t>(slot) &&
                                kv.second.zone == AtlasZone::Lasting &&
                                (frame_ - kv.second.entry.lastUseFrame) > kColdGlyphMaxAge) {
                                b.repackOnNextFrame = true;
                                break;
                            }
                        }
                    }
                }
            }
            if (b.repackOnNextFrame) {
                b.repackOnNextFrame = false;
                needClearSlot[slot] = true;
                // 统计当前格式下仍活跃的 Lasting 热字形数，决定是否扩容至上限 2048
                size_t hotLasting = 0;
                for (const auto& kv : entries_) {
                    if (kv.first.format == static_cast<uint8_t>(slot) &&
                        kv.second.zone == AtlasZone::Lasting &&
                        (frame_ - kv.second.entry.lastUseFrame) <= kColdGlyphMaxAge) {
                        ++hotLasting;
                    }
                }
                if (b.primary) {
                    const int curSize = b.primary->size;
                    // 若曾发生溢出或活跃热字形依然密集则倍增页尺寸（上限 2048），否则保持当前尺寸紧缩回收空洞
                    if ((hadOverflow || (hotLasting > 0 && b.primary->lastingUsageRatio() > 0.72f)) &&
                        curSize < kMaxAtlasSize) {
                        b.desiredSize = std::min(kMaxAtlasSize, curSize * 2);
                    } else {
                        b.desiredSize = curSize;
                    }
                    if (b.primary->tex.valid()) host_->destroyTexture2D(b.primary->tex);
                    b.primary.reset();
                }
            }
        }

        for (auto it = entries_.begin(); it != entries_.end();) {
            const uint8_t slot = it->first.format;
            const bool drop = (slot < 3 && needClearSlot[slot]) ||
                              it->second.zone != AtlasZone::Lasting ||
                              (it->second.entry.tex == nullptr && (frame_ - it->second.entry.lastUseFrame) > kColdGlyphMaxAge);
            if (drop) it = entries_.erase(it);
            else ++it;
        }
    }

    void trim(bool aggressive) override {
        if (aggressive) {
            destroyAll();
            return;
        }
        // 温和裁剪：释放溢出页与超过 300 帧未访问的冷格式主页，保留活跃 Lasting 热字形零顿挫恢复
        bool droppedSlot[3] = { false, false, false };
        for (int slot = 0; slot < 3; ++slot) {
            FormatBucket& b = buckets_[slot];
            for (auto& ov : b.overflows) {
                if (ov && ov->tex.valid()) host_->destroyTexture2D(ov->tex);
            }
            b.overflows.clear();
            if (b.primary && (frame_ - b.lastUseFrame) > kColdPageTrimAge) {
                if (b.primary->tex.valid()) host_->destroyTexture2D(b.primary->tex);
                b.primary.reset();
                b.desiredSize = kInitialAtlasSize;
                b.repackOnNextFrame = false;
                droppedSlot[slot] = true;
            }
        }
        for (auto it = entries_.begin(); it != entries_.end();) {
            const uint8_t slot = it->first.format;
            if ((slot < 3 && droppedSlot[slot]) || it->second.zone == AtlasZone::Overflow) {
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
    }

    const GlyphEntry* find(const GlyphKey& key) override {
        auto it = entries_.find(key);
        if (it == entries_.end()) return nullptr;
        it->second.entry.lastUseFrame = frame_;
        currFrameSeen_.insert(key);
        if (key.format < 3) buckets_[key.format].lastUseFrame = frame_;
        return &it->second.entry;
    }

    const GlyphEntry* insert(const GlyphKey& key, int w, int h, float offX, float offY, const void* pixels) override {
        currFrameSeen_.insert(key);
        if (w <= 0 || h <= 0 || !pixels) {
            GlyphRecord& empty = entries_[key];
            empty = GlyphRecord{};
            empty.entry.format = key.format;
            empty.entry.lastUseFrame = frame_;
            empty.zone = AtlasZone::Lasting;
            return &empty.entry;
        }

        const int slot = static_cast<int>(key.format);
        if (slot < 0 || slot > 2) return nullptr;
        FormatBucket& bucket = buckets_[slot];
        bucket.lastUseFrame = frame_;

        const VkFormat fmt = (key.format == static_cast<uint8_t>(GlyphFormat::MaskR8))
                                 ? VK_FORMAT_R8_UNORM
                                 : VK_FORMAT_B8G8R8A8_UNORM;
        const int bpp = (key.format == static_cast<uint8_t>(GlyphFormat::MaskR8)) ? 1 : 4;

        // 惰性初始化主页：确保足以容纳当前字形（封顶 2048）
        if (!bucket.primary) {
            const int dim = nextPow2Capped(std::max(bucket.desiredSize, std::max(w, h) + 4),
                                           kInitialAtlasSize, kMaxAtlasSize);
            auto page = std::make_unique<DualZonePage>();
            if (!page->init(host_, dim, fmt, bpp)) {
                if (page->tex.valid()) host_->destroyTexture2D(page->tex);
                return nullptr;
            }
            bucket.primary = std::move(page);
        }

        // 连续两帧命中（prevFrameSeen_ 存在）晋升至顶部 Lasting 区，首帧/缩放字形落底部 Transient 区
        const bool promoteLasting = (prevFrameSeen_.find(key) != prevFrameSeen_.end());
        int gx = 0, gy = 0;
        VkTex2D* targetTex = nullptr;
        int targetSize = 0;
        AtlasZone zone = promoteLasting ? AtlasZone::Lasting : AtlasZone::Transient;

        if (promoteLasting && bucket.primary->allocLasting(w, h, gx, gy)) {
            targetTex = &bucket.primary->tex;
            targetSize = bucket.primary->size;
            zone = AtlasZone::Lasting;
        } else if (bucket.primary->allocTransient(w, h, gx, gy)) {
            targetTex = &bucket.primary->tex;
            targetSize = bucket.primary->size;
            zone = AtlasZone::Transient;
            if (promoteLasting) bucket.repackOnNextFrame = true;
        } else {
            // 两区碰撞或超大字形：临时落入溢出页，标记下帧 beginFrame 紧缩重建，保证本帧零 UV 失效
            bucket.repackOnNextFrame = true;
            zone = AtlasZone::Overflow;
            OverflowPage* ov = nullptr;
            for (auto& cand : bucket.overflows) {
                if (cand && cand->allocRect(w, h, gx, gy)) {
                    ov = cand.get();
                    break;
                }
            }
            if (!ov) {
                const int ovDim = nextPow2Capped(std::max(kInitialAtlasSize, std::max(w, h) + 4),
                                                 kInitialAtlasSize, kMaxAtlasSize);
                auto fresh = std::make_unique<OverflowPage>();
                if (!fresh->init(host_, ovDim, fmt, bpp) || !fresh->allocRect(w, h, gx, gy)) {
                    if (fresh->tex.valid()) host_->destroyTexture2D(fresh->tex);
                    return nullptr;
                }
                ov = fresh.get();
                bucket.overflows.push_back(std::move(fresh));
            }
            targetTex = &ov->tex;
            targetSize = ov->size;
        }

        const std::size_t bytes =
            static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * static_cast<std::size_t>(bpp);
        host_->queueTextureUpload(targetTex, gx, gy, w, h, pixels, bytes, true);

        const float inv = 1.f / static_cast<float>(targetSize);
        GlyphRecord& rec = entries_[key];
        rec.zone = zone;
        rec.entry.tex = targetTex;
        rec.entry.uv = Rect{ static_cast<float>(gx) * inv, static_cast<float>(gy) * inv,
                             static_cast<float>(gx + w) * inv, static_cast<float>(gy + h) * inv };
        rec.entry.offX = offX;
        rec.entry.offY = offY;
        rec.entry.widthPx = static_cast<float>(w);
        rec.entry.heightPx = static_cast<float>(h);
        rec.entry.format = key.format;
        rec.entry.lastUseFrame = frame_;
        return &rec.entry;
    }

private:
    void destroyAll() {
        entries_.clear();
        prevFrameSeen_.clear();
        currFrameSeen_.clear();
        for (int slot = 0; slot < 3; ++slot) {
            FormatBucket& b = buckets_[slot];
            if (b.primary) {
                if (b.primary->tex.valid()) host_->destroyTexture2D(b.primary->tex);
                b.primary.reset();
            }
            for (auto& ov : b.overflows) {
                if (ov && ov->tex.valid()) host_->destroyTexture2D(ov->tex);
            }
            b.overflows.clear();
            b.repackOnNextFrame = false;
            b.desiredSize = kInitialAtlasSize;
        }
    }

    VkHost* host_ = nullptr;
    FormatBucket buckets_[3];
    std::unordered_map<GlyphKey, GlyphRecord, GlyphKeyHash> entries_;
    std::unordered_set<GlyphKey, GlyphKeyHash> prevFrameSeen_;
    std::unordered_set<GlyphKey, GlyphKeyHash> currFrameSeen_;
    uint32_t frame_ = 1;
};

}  // namespace

GlyphAtlasVk* createGlyphAtlasVk(VkHost* host) { return new GlyphAtlasImpl(host); }
void destroyGlyphAtlasVk(GlyphAtlasVk* atlas) { delete atlas; }
void beginGlyphAtlasFrame(GlyphAtlasVk* atlas) {
    if (atlas) atlas->beginFrame();
}
void trimGlyphAtlasVk(GlyphAtlasVk* atlas, bool aggressive) {
    if (atlas) atlas->trim(aggressive);
}

}  // namespace el::vk
