// Vulkan 704 枚矢量图标渲染器：202 Outline（5 层遮罩镂空）与 502 Duotone（双色间隙擦除与悬停动效）。
#include "duotone_icons.h"
#include "el/core/log.h"
#include "icon_layers.h"
#include "vk_internal.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::vk {
namespace {

constexpr size_t kIconCacheLimit = 1024;
constexpr float kIconSpace = 24.f;
constexpr float kDuotoneSpace = 16.f;
constexpr float kIconSubtleAlpha = 0.16f;

Color deriveDuotoneSecondary(Color primary, Color bg, float k) {
    return Color::rgb(bg.argb).mix(primary, k).withAlpha(static_cast<float>(primary.a()) / 255.f);
}

bool isSingularMat(const Mat3x2& m) {
    return std::fabs(m.m11 * m.m22 - m.m12 * m.m21) < 1e-5f;
}

void appendDuotoneCmds(Path& dst, uint32_t offset, uint16_t count) {
    for (uint16_t i = 0; i < count; ++i) {
        const detail::DuotoneCmd& c = detail::kDuotoneCmds[offset + i];
        switch (c.kind) {
            case Path::Kind::MoveTo: dst.moveTo(c.pts[0].x, c.pts[0].y); break;
            case Path::Kind::LineTo: dst.lineTo(c.pts[0].x, c.pts[0].y); break;
            case Path::Kind::CubicTo:
                dst.cubicTo(c.pts[0].x, c.pts[0].y, c.pts[1].x, c.pts[1].y, c.pts[2].x, c.pts[2].y);
                break;
            case Path::Kind::Close: dst.close(); break;
        }
    }
}

struct IconCacheKey {
    std::wstring name;
    int sizePx = 0;
    bool duotone = false;

    bool operator==(const IconCacheKey& o) const {
        return name == o.name && sizePx == o.sizePx && duotone == o.duotone;
    }
};

struct IconCacheKeyHash {
    size_t operator()(const IconCacheKey& k) const {
        size_t h = std::hash<std::wstring>{}(k.name);
        h ^= static_cast<size_t>(k.sizePx) * 2654435761u;
        return h ^ (static_cast<size_t>(k.duotone ? 1 : 0) << 31);
    }
};

struct BakedIconEntry {
    IconCacheKey key;
    VkTex2D tex{};
    VkFramebuffer fb = VK_NULL_U64;
    VkIconPassHost* ch = nullptr;

    ~BakedIconEntry() {
        if (ch) {
            if (fb != VK_NULL_U64) ch->retireFramebuffer(fb);
            if (tex.valid() && ch->host()) ch->host()->destroyTexture2D(tex);
        }
    }
    BakedIconEntry(const IconCacheKey& k, VkIconPassHost* canvasHost) : key(k), ch(canvasHost) {}
    BakedIconEntry(const BakedIconEntry&) = delete;
    BakedIconEntry& operator=(const BakedIconEntry&) = delete;
};

}  // namespace

class IconCacheImpl final : public IconCacheVk {
public:
    explicit IconCacheImpl(VkIconPassHost* canvasHost) : ch_(canvasHost) {}
    ~IconCacheImpl() override { clear(); }

    void clear() override {
        index_.clear();
        lru_.clear();
        retired_.clear();
    }

    void beginFrame() { retired_.clear(); }

    void drawSvg(const SvgRef& svg, const Rect& dst, Color color, bool snapOrigin) {
        if (dst.w <= 0.f || dst.h <= 0.f || color.a() == 0) return;
        if (!svg.name || !*svg.name) return;
        if (svg.style == IconStyle::Duotone) {
            drawDuotone(svg, dst, color, snapOrigin);
            return;
        }
        drawOutline(svg, dst, color, snapOrigin);
    }

private:
    bool createBakedTarget(BakedIconEntry& entry, int wPx, int hPx) {
        VkHost* h = ch_->host();
        if (!h->createTexture2D(entry.tex, wPx, hPx, h->colorFormat(),
                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false)) {
            return false;
        }
        VkFramebufferCreateInfo fbci{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0,
                                      h->compositeRenderPass(), 1, &entry.tex.view,
                                      static_cast<uint32_t>(wPx), static_cast<uint32_t>(hPx), 1u };
        if (h->vk().createFramebuffer(h->device(), &fbci, nullptr, &entry.fb) != VK_SUCCESS) {
            h->destroyTexture2D(entry.tex);
            return false;
        }
        return true;
    }

    void evictOneIfFull() {
        if (lru_.size() < kIconCacheLimit) return;
        index_.erase(lru_.back().key);
        // 延迟至下帧开头析构，确保本帧内所有合批引用与离屏合成指向仍有效
        retired_.splice(retired_.end(), lru_, std::prev(lru_.end()));
    }

    const BakedIconEntry* getOrBakeOutline(const wchar_t* name, float minSideDip, int sizePx) {
        IconCacheKey key{ std::wstring(name), sizePx, false };
        const auto hit = index_.find(key);
        if (hit != index_.end()) {
            lru_.splice(lru_.begin(), lru_, hit->second);
            return &(*hit->second);
        }

        detail::IconLayers layers;
        if (!detail::lookupIconLayers(name, &layers)) return nullptr;

        evictOneIfFull();
        lru_.emplace_front(std::move(key), ch_);
        BakedIconEntry& entry = lru_.front();
        if (!createBakedTarget(entry, sizePx, sizePx)) {
            lru_.pop_front();
            return nullptr;
        }
        index_[entry.key] = lru_.begin();

        const float dpi = ch_->dpiScale();
        const float dipSide = static_cast<float>(sizePx) / dpi;
        const float k = dipSide / kIconSpace;
        const Mat3x2 mat{ k, 0.f, 0.f, k, 0.f, 0.f };
        const float tol = 0.25f / std::max(k * dpi, 1.f);
        std::vector<TessPoly> polys;

        auto abortEntry = [&]() -> const BakedIconEntry* {
            index_.erase(entry.key);
            if (entry.fb != VK_NULL_U64) {
                ch_->retireFramebuffer(entry.fb);
                entry.fb = VK_NULL_U64;
            }
            ch_->host()->destroyTexture2D(entry.tex);
            lru_.pop_front();
            return nullptr;
        };

        const bool hasCutout = !layers.cutout.empty() || !layers.cutoutStroke.empty();
        if (!hasCutout) {
            const VkTex2D* rtTex = nullptr;
            const uint32_t p = ch_->beginRtPass(sizePx, sizePx, &rtTex);
            if (p == UINT32_MAX || !rtTex || rtTex->width <= 0 || rtTex->height <= 0) return abortEntry();
            if (!layers.subtleFill.empty()) {
                Rect b{};
                flattenPathPolys(layers.subtleFill, tol, polys, &b);
                ch_->emitPathFill(p, buildFillFan(polys, b), mat, Color::rgb(0xFFFFFFu).withAlpha(kIconSubtleAlpha), false);
            }
            if (!layers.fill.empty()) {
                Rect b{};
                flattenPathPolys(layers.fill, tol, polys, &b);
                ch_->emitPathFill(p, buildFillFan(polys, b), mat, Color(0xFFFFFFFFu), false);
            }
            if (!layers.stroke.empty()) {
                const float boost = minSideDip < 20.f ? std::clamp(1.f + (20.f - minSideDip) * 0.025f, 1.f, 1.32f) : 1.f;
                flattenPathPolys(layers.stroke, tol, polys);
                ch_->emitPathTriangles(p, widenStrokePolys(polys, layers.strokeWidth * boost, tol), mat,
                                       Color(0xFFFFFFFFu), false);
            }
            ch_->endRtPass(p);
            ch_->queueCompositeOnTex(&entry.tex, entry.fb, sizePx, sizePx, rtTex,
                                     Rect{ 0.f, 0.f, static_cast<float>(sizePx), static_cast<float>(sizePx) },
                                     Rect{ 0.f, 0.f, static_cast<float>(sizePx) / rtTex->width,
                                           static_cast<float>(sizePx) / rtTex->height });
            return &entry;
        }

        // 有 cutout/cutoutStroke：所有子 RT 先成功分配并录制，确认无失败后再入队合成，避免中途失败留下悬空指针
        const VkTex2D* subTex = nullptr;
        if (!layers.subtleFill.empty()) {
            const uint32_t ps = ch_->beginRtPass(sizePx, sizePx, &subTex);
            if (ps == UINT32_MAX || !subTex || subTex->width <= 0 || subTex->height <= 0) return abortEntry();
            Rect b{};
            flattenPathPolys(layers.subtleFill, tol, polys, &b);
            ch_->emitPathFill(ps, buildFillFan(polys, b), mat, Color::rgb(0xFFFFFFu).withAlpha(kIconSubtleAlpha), false);
            ch_->endRtPass(ps);
        }

        const VkTex2D* fillTex = nullptr;
        {
            const uint32_t pf = ch_->beginRtPass(sizePx, sizePx, &fillTex);
            if (pf == UINT32_MAX || !fillTex || fillTex->width <= 0 || fillTex->height <= 0) return abortEntry();
            Rect b{};
            flattenPathPolys(layers.fill, tol, polys, &b);
            ch_->emitPathFill(pf, buildFillFan(polys, b), mat, Color(0xFFFFFFFFu), false);
            if (!layers.cutout.empty()) {
                Rect cb{};
                flattenPathPolys(layers.cutout, tol, polys, &cb);
                ch_->emitPathFill(pf, buildFillFan(polys, cb), mat, Color(0xFFFFFFFFu), true);
            }
            if (!layers.cutoutStroke.empty()) {
                flattenPathPolys(layers.cutoutStroke, tol, polys);
                ch_->emitPathTriangles(pf, widenStrokePolys(polys, layers.cutoutStrokeWidth, tol), mat,
                                       Color(0xFFFFFFFFu), true);
            }
            ch_->endRtPass(pf);
        }

        const VkTex2D* stTex = nullptr;
        if (!layers.stroke.empty()) {
            const uint32_t pk = ch_->beginRtPass(sizePx, sizePx, &stTex);
            if (pk == UINT32_MAX || !stTex || stTex->width <= 0 || stTex->height <= 0) return abortEntry();
            const float boost = minSideDip < 20.f ? std::clamp(1.f + (20.f - minSideDip) * 0.025f, 1.f, 1.32f) : 1.f;
            flattenPathPolys(layers.stroke, tol, polys);
            ch_->emitPathTriangles(pk, widenStrokePolys(polys, layers.strokeWidth * boost, tol), mat,
                                   Color(0xFFFFFFFFu), false);
            ch_->endRtPass(pk);
        }

        auto queueLayer = [&](const VkTex2D* src) {
            if (!src) return;
            ch_->queueCompositeOnTex(&entry.tex, entry.fb, sizePx, sizePx, src,
                                     Rect{ 0.f, 0.f, static_cast<float>(sizePx), static_cast<float>(sizePx) },
                                     Rect{ 0.f, 0.f, static_cast<float>(sizePx) / src->width,
                                           static_cast<float>(sizePx) / src->height });
        };
        queueLayer(subTex);
        queueLayer(fillTex);
        queueLayer(stTex);
        return &entry;
    }

    static void emitDuotoneLayer(VkIconPassHost* host, uint32_t passIdx, const detail::DuotoneLayer& L,
                                 const Mat3x2& mat, float fitScale, float strokeProgress, float tol, Color tint,
                                 bool destOut) {
        std::vector<TessPoly> polys;
        Path basePath;
        appendDuotoneCmds(basePath, L.cmdOffset, L.cmdCount);
        if (L.strokeWidth > 0.f) {
            flattenPathPolys(basePath, tol, polys);
            const float sw = L.strokeWidth / fitScale;
            if (strokeProgress < 0.995f) {
                const float totalLen = measurePolyLength(polys);
                if (totalLen > 0.f && strokeProgress >= 0.01f) {
                    host->emitPathTriangles(passIdx, widenStrokePrefix(polys, sw, totalLen * strokeProgress, tol),
                                            mat, tint, destOut);
                }
            } else {
                host->emitPathTriangles(passIdx, widenStrokePolys(polys, sw, tol), mat, tint, destOut);
            }
        } else {
            Rect b{};
            flattenPathPolys(basePath, tol, polys, &b);
            host->emitPathFill(passIdx, buildFillFan(polys, b), mat, tint, destOut);
        }
    }

    static void emitDuotoneGap(VkIconPassHost* host, uint32_t passIdx, const detail::DuotoneLayer& U,
                               const Mat3x2& mat, float fitScale, float tol) {
        if (U.gap <= 0.f) return;
        std::vector<TessPoly> polys;
        Path basePath;
        appendDuotoneCmds(basePath, U.cmdOffset, U.cmdCount);
        if (U.strokeWidth > 0.f) {
            flattenPathPolys(basePath, tol, polys);
            host->emitPathTriangles(passIdx, widenStrokePolys(polys, (U.strokeWidth + U.gap * 2.f) / fitScale, tol),
                                    mat, Color(0xFFFFFFFFu), true);
        } else {
            Rect b{};
            flattenPathPolys(basePath, tol, polys, &b);
            host->emitPathFill(passIdx, buildFillFan(polys, b), mat, Color(0xFFFFFFFFu), true);
            host->emitPathTriangles(passIdx, widenStrokePolys(polys, (U.gap * 2.f) / fitScale, tol),
                                    mat, Color(0xFFFFFFFFu), true);
        }
    }

    static void emitLayerWithClipAndCuts(VkIconPassHost* ch, uint32_t targetPass, int sizePx,
                                          const detail::DuotoneLayer& L, const Mat3x2& baseMat,
                                          const Mat3x2& layerMat, float fitScale, float strokeProgress, float tol,
                                          const std::vector<std::pair<const detail::DuotoneLayer*, Mat3x2>>& upperGaps) {
        // 先单独在 RT 中完成 L（含 cut 镂空 + 上层 gap 镂空 + clipPath 遮罩），确保绝对精确且不污染下方其他层
        const bool needIsolation = L.clipCount > 0 || L.cutCount > 0 || !upperGaps.empty();
        if (!needIsolation) {
            emitDuotoneLayer(ch, targetPass, L, Mat3x2{
                layerMat.m11 * baseMat.m11 + layerMat.m12 * baseMat.m21,
                layerMat.m11 * baseMat.m12 + layerMat.m12 * baseMat.m22,
                layerMat.m21 * baseMat.m11 + layerMat.m22 * baseMat.m21,
                layerMat.m21 * baseMat.m12 + layerMat.m22 * baseMat.m22,
                layerMat.dx * baseMat.m11 + layerMat.dy * baseMat.m21 + baseMat.dx,
                layerMat.dx * baseMat.m12 + layerMat.dy * baseMat.m22 + baseMat.dy,
            }, fitScale, strokeProgress, tol, Color(0xFFFFFFFFu), false);
            return;
        }

        auto mul = [](const Mat3x2& a, const Mat3x2& b) {
            Mat3x2 m;
            m.m11 = a.m11 * b.m11 + a.m12 * b.m21;
            m.m12 = a.m11 * b.m12 + a.m12 * b.m22;
            m.m21 = a.m21 * b.m11 + a.m22 * b.m21;
            m.m22 = a.m21 * b.m12 + a.m22 * b.m22;
            m.dx = a.dx * b.m11 + a.dy * b.m21 + b.dx;
            m.dy = a.dx * b.m12 + a.dy * b.m22 + b.dy;
            return m;
        };

        const VkTex2D* layerTex = nullptr;
        const uint32_t pl = ch->beginRtPass(sizePx, sizePx, &layerTex);
        const Mat3x2 lWorld = mul(layerMat, baseMat);
        emitDuotoneLayer(ch, pl, L, lWorld, fitScale, strokeProgress, tol, Color(0xFFFFFFFFu), false);

        std::vector<TessPoly> polys;
        for (uint16_t ci = 0; ci < L.cutCount; ++ci) {
            const detail::DuotoneCut& cut = detail::kDuotoneCuts[L.cutOffset + ci];
            Path cutPath;
            appendDuotoneCmds(cutPath, cut.cmdOffset, cut.cmdCount);
            if (cut.strokeWidth > 0.f) {
                flattenPathPolys(cutPath, tol, polys);
                ch->emitPathTriangles(pl, widenStrokePolys(polys, cut.strokeWidth / fitScale, tol), lWorld,
                                      Color(0xFFFFFFFFu), true);
            } else {
                Rect cb{};
                flattenPathPolys(cutPath, tol, polys, &cb);
                ch->emitPathFill(pl, buildFillFan(polys, cb), lWorld, Color(0xFFFFFFFFu), true);
            }
        }

        if (L.clipCount > 0) {
            // 反向裁切：先建 clip 遮罩 RT，再作为 alpha 源或通过双 Pass？这里用 clipPath Stencil-then-Cover 或保留遮罩：
            // 极简写法：再借一块 clipMask RT，将 clipPath 填满白，然后在 pl 上用 DEST_OUT? 不，clip = 保留 clip 内部。
            // 实际上只要：用 clipRt 画白色 clip，然后 DEST_OUT 擦掉 pl？不，直接把 layerTex 以 Fill?
            // 用另一块 dstRt：先把 pl 结果画到 dstRt? 等下，如果是两步合成：
            // 仅少数层带 clipCount；给 clipRt 先写白 clip，再不用 DEST_OUT，直接保留本层在 clipRt 里！
            // 这里用 Stencil Test 会更直接，但简单用“先清空遮罩 -> 不支持”，其实可以用 4 顶点全屏减去 clip!
            // 实际上外框矩形减去 clipPath 正好就是补集（用 Winding 反向做补集）：
            // 外框 [0..16] 顺时针 + clipPath 正常缠绕？若方向不定用 Stencil，所以做一块全框白 RT 并用 DEST_OUT 擦掉 clipPath 就得到反向补集遮罩！
            const VkTex2D* invClipTex = nullptr;
            const uint32_t pc = ch->beginRtPass(sizePx, sizePx, &invClipTex);
            const float dipSide = static_cast<float>(sizePx) / ch->dpiScale();
            ch->emitQuadToPass(pc, &ch->host()->whiteTex(), Rect{ 0.f, 0.f, dipSide, dipSide },
                               Rect{ 0.f, 0.f, 1.f, 1.f }, Color(0xFFFFFFFFu), Mat3x2{}, false);
            Path clipPath;
            appendDuotoneCmds(clipPath, L.clipOffset, L.clipCount);
            Rect clb{};
            flattenPathPolys(clipPath, tol, polys, &clb);
            ch->emitPathFill(pc, buildFillFan(polys, clb), lWorld, Color(0xFFFFFFFFu), true);
            ch->endRtPass(pc);
            // 用补集遮罩以 DEST_OUT 擦掉 clipPath 外部像素
            ch->emitQuadToPass(pl, invClipTex, Rect{ 0.f, 0.f, dipSide, dipSide },
                               Rect{ 0.f, 0.f, static_cast<float>(sizePx) / invClipTex->width,
                                     static_cast<float>(sizePx) / invClipTex->height },
                               Color(0xFFFFFFFFu), Mat3x2{}, true);
        }

        for (const auto& ug : upperGaps) {
            emitDuotoneGap(ch, pl, *ug.first, mul(ug.second, baseMat), fitScale, tol);
        }
        ch->endRtPass(pl);

        const float dipSide = static_cast<float>(sizePx) / ch->dpiScale();
        ch->emitQuadToPass(targetPass, layerTex, Rect{ 0.f, 0.f, dipSide, dipSide },
                           Rect{ 0.f, 0.f, static_cast<float>(sizePx) / layerTex->width,
                                 static_cast<float>(sizePx) / layerTex->height },
                           Color(0xFFFFFFFFu), Mat3x2{}, false);
    }

    const BakedIconEntry* getOrBakeStaticDuotone(const detail::DuotoneIconDef& def, int sizePx) {
        IconCacheKey key{ std::wstring(def.name), sizePx, true };
        const auto hit = index_.find(key);
        if (hit != index_.end()) {
            lru_.splice(lru_.begin(), lru_, hit->second);
            return &(*hit->second);
        }
        evictOneIfFull();
        lru_.emplace_front(std::move(key), ch_);
        BakedIconEntry& entry = lru_.front();
        // 左半幅 [0, sizePx) 存 tone 0 主色遮罩，右半幅 [sizePx, 2*sizePx) 存 tone 1 辅色遮罩
        if (!createBakedTarget(entry, sizePx * 2, sizePx)) {
            lru_.pop_front();
            return nullptr;
        }
        index_[entry.key] = lru_.begin();

        const float dpi = ch_->dpiScale();
        const float dipSide = static_cast<float>(sizePx) / dpi;
        const float fitScale = def.scale > 0.f ? def.scale : 1.f;
        const float k = dipSide / kDuotoneSpace;
        const Mat3x2 fitMat = fitScale != 1.f ? Mat3x2::scaleAbout(fitScale, fitScale, { 8.f, 8.f }) : Mat3x2{};
        const Mat3x2 scaleMat{ k, 0.f, 0.f, k, 0.f, 0.f };
        Mat3x2 baseMat;
        baseMat.m11 = fitMat.m11 * scaleMat.m11;
        baseMat.m12 = fitMat.m12 * scaleMat.m22;
        baseMat.m21 = fitMat.m21 * scaleMat.m11;
        baseMat.m22 = fitMat.m22 * scaleMat.m22;
        baseMat.dx = fitMat.dx * scaleMat.m11;
        baseMat.dy = fitMat.dy * scaleMat.m22;
        const float tol = 0.25f / std::max(k * fitScale * dpi, 1.f);

        const VkTex2D* rtTone[2]{ nullptr, nullptr };
        uint32_t passTone[2]{ ch_->beginRtPass(sizePx, sizePx, &rtTone[0]),
                              ch_->beginRtPass(sizePx, sizePx, &rtTone[1]) };
        if (passTone[0] == UINT32_MAX || passTone[1] == UINT32_MAX || !rtTone[0] || !rtTone[1] ||
            rtTone[0]->width <= 0 || rtTone[0]->height <= 0 || rtTone[1]->width <= 0 || rtTone[1]->height <= 0) {
            if (passTone[0] != UINT32_MAX) ch_->endRtPass(passTone[0]);
            if (passTone[1] != UINT32_MAX) ch_->endRtPass(passTone[1]);
            index_.erase(entry.key);
            if (entry.fb != VK_NULL_U64) {
                ch_->retireFramebuffer(entry.fb);
                entry.fb = VK_NULL_U64;
            }
            ch_->host()->destroyTexture2D(entry.tex);
            lru_.pop_front();
            return nullptr;
        }

        for (uint16_t i = 0; i < def.layerCount; ++i) {
            const detail::DuotoneLayer& L = detail::kDuotoneLayers[def.layerOffset + i];
            if (L.motionOnly) continue;
            std::vector<std::pair<const detail::DuotoneLayer*, Mat3x2>> gaps;
            for (uint16_t j = i + 1; j < def.layerCount; ++j) {
                const detail::DuotoneLayer& U = detail::kDuotoneLayers[def.layerOffset + j];
                if (U.motionOnly || U.gap <= 0.f || U.partId == L.partId) continue;
                gaps.emplace_back(&U, Mat3x2{});
            }
            const int toneSlot = L.tone == 0 ? 0 : 1;
            emitLayerWithClipAndCuts(ch_, passTone[toneSlot], sizePx, L, baseMat, Mat3x2{}, fitScale, 1.f, tol, gaps);
        }

        ch_->endRtPass(passTone[0]);
        ch_->endRtPass(passTone[1]);
        ch_->queueCompositeOnTex(&entry.tex, entry.fb, sizePx * 2, sizePx, rtTone[0],
                                 Rect{ 0.f, 0.f, static_cast<float>(sizePx), static_cast<float>(sizePx) },
                                 Rect{ 0.f, 0.f, static_cast<float>(sizePx) / rtTone[0]->width,
                                       static_cast<float>(sizePx) / rtTone[0]->height });
        ch_->queueCompositeOnTex(&entry.tex, entry.fb, sizePx * 2, sizePx, rtTone[1],
                                 Rect{ static_cast<float>(sizePx), 0.f, static_cast<float>(sizePx), static_cast<float>(sizePx) },
                                 Rect{ 0.f, 0.f, static_cast<float>(sizePx) / rtTone[1]->width,
                                       static_cast<float>(sizePx) / rtTone[1]->height });
        return &entry;
    }

    void drawOutline(const SvgRef& svg, const Rect& dst, Color color, bool snapOrigin) {
        const float minSide = std::min(dst.w, dst.h);
        const float dpi = ch_->dpiScale();
        const int sizePx = std::max(1, static_cast<int>(std::lround(minSide * dpi)));
        const BakedIconEntry* baked = getOrBakeOutline(svg.name, minSide, sizePx);
        if (!baked) {
            el::logMessage(el::LogLevel::Warn, "gfx  ", "unknown icon | code=6002 name=%ls",
                           svg.name != nullptr ? svg.name : L"(null)");
            const float side = std::min(dst.w, dst.h);
            ch_->emitFallbackRect(Rect{ dst.x + (dst.w - side) * 0.5f, dst.y + (dst.h - side) * 0.5f, side, side }, color);
            return;
        }
        float tx = dst.x + (dst.w - minSide) * 0.5f;
        float ty = dst.y + (dst.h - minSide) * 0.5f;
        if (snapOrigin) {
            tx = std::round(tx * dpi) / dpi;
            ty = std::round(ty * dpi) / dpi;
        }
        ch_->emitTextured(&baked->tex, Rect{ tx, ty, minSide, minSide }, Rect{ 0.f, 0.f, 1.f, 1.f }, color, Mat3x2{});
    }

    void drawDuotone(const SvgRef& svg, const Rect& dst, Color color, bool snapOrigin) {
        const detail::DuotoneIconDef* def = detail::lookupDuotoneIcon(svg.name);
        if (!def) {
            el::logMessage(el::LogLevel::Warn, "gfx  ", "unknown duotone icon | code=6002 name=%ls",
                           svg.name != nullptr ? svg.name : L"(null)");
            const float side = std::min(dst.w, dst.h);
            ch_->emitFallbackRect(Rect{ dst.x + (dst.w - side) * 0.5f, dst.y + (dst.h - side) * 0.5f, side, side }, color);
            return;
        }
        const Color secondary = svg.secondaryColor.a() > 0
                                    ? svg.secondaryColor
                                    : deriveDuotoneSecondary(color, Color::rgb(0xFFFFFFu), 0.4f);
        const float minSide = std::min(dst.w, dst.h);
        const float dpi = ch_->dpiScale();
        float tx = dst.x + (dst.w - minSide) * 0.5f;
        float ty = dst.y + (dst.h - minSide) * 0.5f;
        if (snapOrigin) {
            tx = std::round(tx * dpi) / dpi;
            ty = std::round(ty * dpi) / dpi;
        }

        const float anim = std::clamp(svg.animProgress, 0.f, 1.f);
        if (anim <= 0.001f || def->moveCount == 0) {
            const int sizePx = std::max(1, static_cast<int>(std::lround(minSide * dpi)));
            const BakedIconEntry* baked = getOrBakeStaticDuotone(*def, sizePx);
            if (!baked) return;
            const Rect box{ tx, ty, minSide, minSide };
            ch_->emitTextured(&baked->tex, box, Rect{ 0.5f, 0.f, 1.f, 1.f }, secondary, Mat3x2{});
            ch_->emitTextured(&baked->tex, box, Rect{ 0.f, 0.f, 0.5f, 1.f }, color, Mat3x2{});
            return;
        }

        // 动态姿态帧：在 Stage-1 RT 内逐层求值并裁切白缝后直接在主树按颜色回贴
        const detail::DuotonePose allPose = detail::evalDuotonePose(*def, -1, anim, svg.animReturning);
        if (allPose.opacity <= 0.005f || isSingularMat(allPose.transform)) return;

        std::vector<detail::DuotonePose> poses(def->layerCount);
        for (uint16_t i = 0; i < def->layerCount; ++i) {
            poses[i] = detail::evalDuotonePose(*def, static_cast<int16_t>(i), anim, svg.animReturning);
        }

        auto mul = [](const Mat3x2& a, const Mat3x2& b) {
            Mat3x2 m;
            m.m11 = a.m11 * b.m11 + a.m12 * b.m21;
            m.m12 = a.m11 * b.m12 + a.m12 * b.m22;
            m.m21 = a.m21 * b.m11 + a.m22 * b.m21;
            m.m22 = a.m21 * b.m12 + a.m22 * b.m22;
            m.dx = a.dx * b.m11 + a.dy * b.m21 + b.dx;
            m.dy = a.dx * b.m12 + a.dy * b.m22 + b.dy;
            return m;
        };

        const int sizePx = std::max(1, static_cast<int>(std::lround(minSide * dpi)));
        const float fitScale = def->scale > 0.f ? def->scale : 1.f;
        const float k = minSide / kDuotoneSpace;
        const Mat3x2 fitMat = fitScale != 1.f ? Mat3x2::scaleAbout(fitScale, fitScale, { 8.f, 8.f }) : Mat3x2{};
        const Mat3x2 scaleMat{ k, 0.f, 0.f, k, 0.f, 0.f };
        const Mat3x2 allMat = mul(allPose.transform, mul(fitMat, scaleMat));
        const float tol = 0.25f / std::max(k * fitScale * dpi, 1.f);

        for (uint16_t i = 0; i < def->layerCount; ++i) {
            const detail::DuotoneLayer& L = detail::kDuotoneLayers[def->layerOffset + i];
            const detail::DuotonePose& lp = poses[i];
            const float opacity = lp.opacity * allPose.opacity;
            if (opacity <= 0.005f || isSingularMat(lp.transform)) continue;

            const Color baseColor = L.tone == 0 ? color : secondary;
            if (baseColor.a() == 0) continue;

            std::vector<std::pair<const detail::DuotoneLayer*, Mat3x2>> gaps;
            for (uint16_t j = i + 1; j < def->layerCount; ++j) {
                const detail::DuotoneLayer& U = detail::kDuotoneLayers[def->layerOffset + j];
                if (U.gap <= 0.f || U.partId == L.partId || poses[j].opacity <= 0.15f ||
                    isSingularMat(poses[j].transform)) {
                    continue;
                }
                gaps.emplace_back(&U, poses[j].transform);
            }

            const VkTex2D* rtTex = nullptr;
            const uint32_t pl = ch_->beginRtPass(sizePx, sizePx, &rtTex);
            if (pl == UINT32_MAX || !rtTex || rtTex->width <= 0 || rtTex->height <= 0) continue;
            emitLayerWithClipAndCuts(ch_, pl, sizePx, L, allMat, lp.transform, fitScale,
                                     lp.hasStrokeProgress ? lp.strokeProgress : 1.f, tol, gaps);
            ch_->endRtPass(pl);

            const Color tinted = baseColor.withAlpha((static_cast<float>(baseColor.a()) / 255.f) * opacity);
            const Rect uv{ 0.f, 0.f, static_cast<float>(sizePx) / rtTex->width,
                           static_cast<float>(sizePx) / rtTex->height };
            ch_->emitTextured(rtTex, Rect{ tx, ty, minSide, minSide }, uv, tinted, Mat3x2{});
        }
    }

    VkIconPassHost* ch_ = nullptr;
    std::list<BakedIconEntry> lru_;
    std::list<BakedIconEntry> retired_;
    std::unordered_map<IconCacheKey, std::list<BakedIconEntry>::iterator, IconCacheKeyHash> index_;
};

IconCacheVk* createIconCacheVk(VkIconPassHost* canvasHost) { return new IconCacheImpl(canvasHost); }
void destroyIconCacheVk(IconCacheVk* cache) { delete static_cast<IconCacheImpl*>(cache); }
void clearIconCacheVk(IconCacheVk* cache) {
    if (cache) static_cast<IconCacheImpl*>(cache)->clear();
}
void beginIconCacheFrameVk(IconCacheVk* cache) {
    if (cache) static_cast<IconCacheImpl*>(cache)->beginFrame();
}
void drawSvgVk(IconCacheVk* cache, const SvgRef& svg, const Rect& dst, Color color, bool snapOrigin) {
    if (cache) static_cast<IconCacheImpl*>(cache)->drawSvg(svg, dst, color, snapOrigin);
}

}  // namespace el::vk
