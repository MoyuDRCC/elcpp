// Canvas 的轻量 Vulkan 实现：Render Graph 两阶段渲染、Uber SDF 合批、阴影缓存、路径模版填充与状态栈。
#include "el/core/log.h"
#include "shadow_blur.h"
#include "vk_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <memory>
#include <unordered_map>
#include <vector>

namespace el::vk {
namespace {

constexpr size_t kShadowCacheLimit = 64;
constexpr size_t kPathCacheLimit = 128;
constexpr int kMaxRtDim = 4096;

Mat3x2 multiplyMat(const Mat3x2& a, const Mat3x2& b) {
    Mat3x2 m;
    m.m11 = a.m11 * b.m11 + a.m12 * b.m21;
    m.m12 = a.m11 * b.m12 + a.m12 * b.m22;
    m.m21 = a.m21 * b.m11 + a.m22 * b.m21;
    m.m22 = a.m21 * b.m12 + a.m22 * b.m22;
    m.dx = a.dx * b.m11 + a.dy * b.m21 + b.dx;
    m.dy = a.dx * b.m12 + a.dy * b.m22 + b.dy;
    return m;
}

bool isIdentityMat(const Mat3x2& m) {
    return m.m11 == 1.f && m.m12 == 0.f && m.m21 == 0.f && m.m22 == 1.f && m.dx == 0.f && m.dy == 0.f;
}

bool isAxisAlignedMat(const Mat3x2& m) {
    return std::fabs(m.m12) < 1e-4f && std::fabs(m.m21) < 1e-4f && m.m11 > 0.f && m.m22 > 0.f;
}

Rect transformAABB(const Rect& r, const Mat3x2& m) {
    const Point p0 = m.transformPoint({ r.x, r.y });
    const Point p1 = m.transformPoint({ r.right(), r.y });
    const Point p2 = m.transformPoint({ r.right(), r.bottom() });
    const Point p3 = m.transformPoint({ r.x, r.bottom() });
    const float x0 = std::min({ p0.x, p1.x, p2.x, p3.x });
    const float y0 = std::min({ p0.y, p1.y, p2.y, p3.y });
    const float x1 = std::max({ p0.x, p1.x, p2.x, p3.x });
    const float y1 = std::max({ p0.y, p1.y, p2.y, p3.y });
    return Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
}

uint64_t hashPath(const Path& path) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](const void* data, size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    };
    for (const Path::Cmd& cmd : path.cmds()) {
        mix(&cmd.kind, sizeof(cmd.kind));
        const size_t pts = cmd.kind == Path::Kind::CubicTo ? 3 : (cmd.kind == Path::Kind::Close ? 0 : 1);
        mix(cmd.pts, sizeof(Point) * pts);
    }
    return h;
}

int bucketDim(int px) {
    const int clamped = std::clamp(px, 64, kMaxRtDim);
    return (clamped + 63) & ~63;
}

struct ShadowKey {
    int radiusQ = 0;
    int blurQ = 0;
    uint32_t rgb = 0;
    bool operator==(const ShadowKey& o) const { return radiusQ == o.radiusQ && blurQ == o.blurQ && rgb == o.rgb; }
};

struct ShadowKeyHash {
    size_t operator()(const ShadowKey& k) const {
        return (static_cast<size_t>(k.rgb) * 2654435761u) ^
               (static_cast<size_t>(k.radiusQ) * 40503u) ^ static_cast<size_t>(k.blurQ);
    }
};

struct ShadowEntry {
    ShadowKey key{};
    VkTex2D tex{};
    int side = 0;
    int corner = 0;
    int pad = 0;
};

struct CachedPathEntry {
    uint64_t key = 0;
    std::vector<TessPoly> polys;
    FlattenedPath fillFan;
    bool hasFan = false;
};

struct RtEntry {
    VkTex2D resolved{};
    VkFramebuffer fb = VK_NULL_U64;
    int w = 0;
    int h = 0;
    int fbScratchW = 0;
    int fbScratchH = 0;
    uint64_t lastSubmitSeq = 0;
    bool inUse = false;
};

struct ScratchAttachment {
    VkImage image = VK_NULL_U64;
    VkImageView view = VK_NULL_U64;
    MemoryBlock mem{};
    uint32_t ttl = 0;
};

struct RoundClip {
    Rect rect{};       // 视口 DIP
    Corners radii{};   // 缩放后半径 DIP
};

struct DrawQuadBatch {
    std::vector<SdfInstance> instances;
    const VkTex2D* tex = nullptr;
    VkRect2D scissor{};
    bool clearType = false;
    bool destOut = false;
};

struct DrawPathCmd {
    enum class Mode : uint8_t { FillFan, SolidTris };
    Mode mode = Mode::FillFan;
    FillRule fillRule = FillRule::Winding;
    std::vector<Point> vertices;
    Mat3x2 model{};
    SdfInstance coverInst{};
    float solidColor[4]{};
    float clipRect[4]{};
    float clipRadii[4]{};
    VkRect2D scissor{};
    bool destOut = false;
};

struct DrawCmd {
    bool isPath = false;
    DrawQuadBatch quad;
    DrawPathCmd path;
};

struct PassRecord {
    bool isMain = false;
    bool isComposite = false;
    RtEntry* rt = nullptr;
    VkTex2D* compositeTex = nullptr;
    VkFramebuffer compositeFb = VK_NULL_U64;
    int widthPx = 0;
    int heightPx = 0;
    int activeW = 0;
    int activeH = 0;
    Point originDip{};
    std::vector<DrawCmd> cmds;
};

struct StateFrame {
    enum class Kind : uint8_t { Clip, RoundShader, RoundPass, OpacityPass };
    Kind kind = Kind::Clip;
    Rect prevScissor{};
    std::vector<RoundClip> savedRoundClips;
    uint32_t passIdx = 0;
    Rect regionDip{};
    Rect uv{};
    float alpha = 1.f;
    bool rotatedMask = false;
    Rect rotatedRect{};
    Corners rotatedRadii{};
    Mat3x2 rotatedXform{};
};

void fillSdfInstanceGradient(SdfInstance& inst, const LinearGradient& grad) {
    const uint8_t n = std::min<uint8_t>(grad.count, 4);
    inst.gradPts[0] = grad.start.x;
    inst.gradPts[1] = grad.start.y;
    inst.gradPts[2] = grad.end.x;
    inst.gradPts[3] = grad.end.y;
    inst.extra[2] = static_cast<float>(n);
    for (uint8_t i = 0; i < n; ++i) {
        inst.gradStops[i] = grad.stops[i].pos;
    }
    float* cols[4] = { inst.color0, inst.color1, inst.color2, inst.color3 };
    for (uint8_t i = 0; i < n; ++i) {
        premulRgba(grad.stops[i].color, cols[i]);
    }
}

}  // namespace

class CanvasVulkan final : public Canvas, public VkIconPassHost {
public:
    CanvasVulkan(VkHost* host, TextShaper* shaper, GlyphAtlasVk*, float dpi, bool grayscaleText)
        : host_(host),
          shaper_(shaper),
          scale_(dpi > 0.f ? dpi / 96.f : 1.f),
          grayscaleText_(grayscaleText) {
        transform_.push_back(Mat3x2{});
        icons_ = createIconCacheVk(this);
    }

    ~CanvasVulkan() override {
        destroyAllResources();
        destroyIconCacheVk(icons_);
    }

    void beginFrame(int widthPx, int heightPx, float dpi, Color clearColor);
    void recordFrame(VkCommandBuffer cmd, VkFramebuffer mainFb, uint32_t widthPx, uint32_t heightPx, Color clearColor);
    void resetState(float dpi, bool grayscaleText);
    void trim(bool aggressive);

    // ---- VkIconPassHost ----
    VkHost* host() override { return host_; }
    float dpiScale() const override { return scale_; }
    uint32_t beginRtPass(int wPx, int hPx, const VkTex2D** outTex) override;
    void endRtPass(uint32_t passIdx) override;
    void emitPathFill(uint32_t passIdx, const FlattenedPath& flat, const Mat3x2& xform, Color color, bool destOut) override;
    void emitPathTriangles(uint32_t passIdx, const std::vector<Point>& tris, const Mat3x2& xform, Color color, bool destOut) override;
    void emitQuadToPass(uint32_t passIdx, const VkTex2D* tex, const Rect& dstDip, const Rect& uv, Color tint,
                        const Mat3x2& xform, bool destOut) override;
    void emitTextured(const VkTex2D* tex, const Rect& dstDip, const Rect& uv, Color tint, const Mat3x2& localXform) override;
    void emitFallbackRect(const Rect& dstDip, Color color) override { fillRect(dstDip, color); }
    void queueCompositeOnTex(VkTex2D* dstTex, VkFramebuffer dstFb, int wPx, int hPx, const VkTex2D* srcTex,
                             const Rect& dstRectPx, const Rect& uv) override;
    void retireFramebuffer(VkFramebuffer fb) override;

    // ---- Canvas 接口 ----
    void pushClip(const Rect& r) override;
    void pushRoundRectClip(const Rect& r, const Corners& radii) override;
    void popClip() override;
    void pushOpacity(float opacity) override;
    void pushOpacity(float opacity, const Rect& bounds) override;
    void popOpacity() override;
    void pushTransform(const Mat3x2& m) override;
    void popTransform() override;

    void fillRect(const Rect& r, Color color) override;
    void fillRoundRect(const Rect& r, float radius, Color color) override;
    void fillRoundRect(const Rect& r, const Corners& radii, Color color) override;
    void strokeRoundRect(const Rect& r, float radius, Color color, float width) override;
    void strokeRoundRect(const Rect& r, const Corners& radii, Color color, float width) override;
    void fillPath(const Path& path, Color color) override;
    void strokePath(const Path& path, Color color, float width) override;
    void fillPathGradient(const Path& path, const LinearGradient& grad) override;
    void strokePathDashed(const Path& path, Color color, float width, float dashLen, float gapLen) override;
    void fillEllipse(const Rect& r, Color color) override;

    void fillRectGradient(const Rect& r, const LinearGradient& grad) override;
    void fillRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad) override;
    void strokeRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad, float width) override;
    void strokeRoundRectDashed(const Rect& r, const Corners& radii, Color color, float width,
                               float dashLen, float gapLen) override;
    void drawLineDashed(const Point& a, const Point& b, Color color, float width, float dashLen, float gapLen) override;
    void drawShadow(const Rect& r, float radius, float blur, float spread, float offsetY, Color color,
                    bool opaqueCaster = false) override;

    void drawImage(const ImageRef& img, const Rect& dst, const Rect& src, float opacity) override;
    void drawText(const TextLayout& layout, const Point& pos, Color color) override;
    void drawLine(const Point& a, const Point& b, Color color, float width) override;
    void drawSvg(const SvgRef& svg, const Rect& dst, Color color) override;

private:
    bool identityTransform() const { return isIdentityMat(transform_.back()); }
    Rect snapRect(const Rect& r) const;
    Rect strokeRect(const Rect& r, float width) const;
    PassRecord& currentPass() { return passes_[activePassStack_.back()]; }
    VkRect2D passScissorFor(const PassRecord& pass) const;
    void applyClipToInstance(const PassRecord& pass, SdfInstance& inst) const;
    void emitQuadTo(uint32_t passIdx, const VkTex2D* tex, VkRect2D scissor, const SdfInstance& inst,
                    bool clearType = false, bool destOut = false);
    void emitCurrentQuad(const VkTex2D* tex, SdfInstance inst, bool clearType = false, bool destOut = false);
    void submitPathCmd(const Rect& localBounds, DrawPathCmd&& cmd);
    void flushPendingMainPaths();
    void emitFillPathImpl(const Path& path, Color solidColor, const LinearGradient* grad);
    void emitStrokePathImpl(const Path& path, Color color, float width, bool dashed, float dashLen, float gapLen);

    RtEntry* borrowRt(int needW, int needH);
    bool ensureScratchMsaa(int needW, int needH);
    void destroyScratchAttachment(ScratchAttachment& att);
    void destroyRtEntry(RtEntry& rt);
    const ShadowEntry* getOrCreateShadowTile(float radius, float blur, uint32_t rgb);
    const CachedPathEntry& getOrFlattenPath(const Path& path, bool needFan);
    Path makeRoundRectPath(const Rect& r, const Corners& radii) const;
    void recordSinglePass(VkCommandBuffer cmd, PassRecord& pass, VkFramebuffer fb, Color clearCol);
    void drainRetiredFbs();
    void destroyAllResources();

    VkHost* host_ = nullptr;
    TextShaper* shaper_ = nullptr;
    IconCacheVk* icons_ = nullptr;
    float scale_ = 1.f;
    bool grayscaleText_ = false;
    int viewWidthPx_ = 1;
    int viewHeightPx_ = 1;

    std::vector<Mat3x2> transform_;
    std::vector<Rect> scissorStack_;
    std::vector<RoundClip> roundClipStack_;
    std::vector<StateFrame> stateStack_;
    int skipDepth_ = 0;

    std::vector<PassRecord> passes_;
    std::vector<uint32_t> activePassStack_;
    std::vector<uint32_t> stage1Order_;
    std::vector<std::unique_ptr<RtEntry>> rtPool_;
    uint64_t submitSeq_ = 1;
    ScratchAttachment scratchMsaaColor_{};
    ScratchAttachment scratchMsaaStencil_{};
    int scratchMsaaW_ = 0;
    int scratchMsaaH_ = 0;
    std::vector<ScratchAttachment> retiredScratch_;
    struct PendingMainPath {
        DrawPathCmd cmd;
    };
    std::vector<PendingMainPath> pendingMainPaths_;
    Rect pendingMainPathsBox_{};
    bool flushingMainPaths_ = false;

    struct RetiredFb {
        VkFramebuffer fb = VK_NULL_U64;
        uint32_t ttl = 3;
    };
    std::vector<RetiredFb> retiredFbs_;

    std::list<ShadowEntry> shadows_;
    std::list<ShadowEntry> evictedShadows_;
    std::unordered_map<ShadowKey, std::list<ShadowEntry>::iterator, ShadowKeyHash> shadowIndex_;
    std::list<CachedPathEntry> pathCache_;
    std::unordered_map<uint64_t, std::list<CachedPathEntry>::iterator> pathIndex_;
    std::vector<GlyphDrawCmd> glyphScratch_;
};

// 注：fillRoundRect(const Rect&, const Corners&, Color) 已直接声明于类体内，这里去掉额外重名行由上方实现
void CanvasVulkan::destroyScratchAttachment(ScratchAttachment& att) {
    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    if (dev) {
        if (att.view != VK_NULL_U64) vk.destroyImageView(dev, att.view, nullptr);
        if (att.image != VK_NULL_U64) vk.destroyImage(dev, att.image, nullptr);
    }
    host_->allocator().free(att.mem);
    att = ScratchAttachment{};
}

bool CanvasVulkan::ensureScratchMsaa(int needW, int needH) {
    const int targetW = std::max(scratchMsaaW_, bucketDim(needW));
    const int targetH = std::max(scratchMsaaH_, bucketDim(needH));
    const VkFlags samples = host_->msaaSamples();
    const bool needColor = (samples != VK_SAMPLE_COUNT_1_BIT);
    if (scratchMsaaStencil_.view != VK_NULL_U64 && (!needColor || scratchMsaaColor_.view != VK_NULL_U64) &&
        scratchMsaaW_ >= targetW && scratchMsaaH_ >= targetH) {
        return true;
    }

    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    auto allocAtt = [&](VkFormat fmt, VkFlags usage, VkFlags aspect, ScratchAttachment& out) -> bool {
        VkImageCreateInfo ici{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D, fmt,
                               { static_cast<uint32_t>(targetW), static_cast<uint32_t>(targetH), 1u }, 1u, 1u, samples,
                               VK_IMAGE_TILING_OPTIMAL, usage, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED };
        if (vk.createImage(dev, &ici, nullptr, &out.image) != VK_SUCCESS) return false;
        VkMemoryRequirements req{};
        vk.getImageMemoryRequirements(dev, out.image, &req);
        out.mem = host_->allocator().alloc(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (!out.mem.valid() || vk.bindImageMemory(dev, out.image, out.mem.memory, out.mem.offset) != VK_SUCCESS) {
            destroyScratchAttachment(out);
            return false;
        }
        VkImageViewCreateInfo vci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, out.image, VK_IMAGE_VIEW_TYPE_2D, fmt,
                                   { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                     VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY },
                                   { aspect, 0, 1, 0, 1 } };
        if (vk.createImageView(dev, &vci, nullptr, &out.view) != VK_SUCCESS) {
            destroyScratchAttachment(out);
            return false;
        }
        return true;
    };

    ScratchAttachment newColor{};
    if (needColor && !allocAtt(host_->colorFormat(),
                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT, newColor)) {
        return false;
    }
    ScratchAttachment newStencil{};
    const VkFlags stAsp = host_->stencilFormat() == VK_FORMAT_S8_UINT
                              ? VK_IMAGE_ASPECT_STENCIL_BIT
                              : (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    if (!allocAtt(host_->stencilFormat(),
                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                  stAsp, newStencil)) {
        destroyScratchAttachment(newColor);
        return false;
    }

    if (scratchMsaaColor_.image != VK_NULL_U64 || scratchMsaaColor_.view != VK_NULL_U64 || scratchMsaaColor_.mem.valid()) {
        scratchMsaaColor_.ttl = 3u;
        retiredScratch_.push_back(scratchMsaaColor_);
    }
    if (scratchMsaaStencil_.image != VK_NULL_U64 || scratchMsaaStencil_.view != VK_NULL_U64 ||
        scratchMsaaStencil_.mem.valid()) {
        scratchMsaaStencil_.ttl = 3u;
        retiredScratch_.push_back(scratchMsaaStencil_);
    }
    scratchMsaaColor_ = newColor;
    scratchMsaaStencil_ = newStencil;
    scratchMsaaW_ = targetW;
    scratchMsaaH_ = targetH;
    return true;
}

void CanvasVulkan::destroyRtEntry(RtEntry& rt) {
    if (rt.fb != VK_NULL_U64) retireFramebuffer(rt.fb);
    if (rt.resolved.valid()) host_->destroyTexture2D(rt.resolved);
    rt = RtEntry{};
}

RtEntry* CanvasVulkan::borrowRt(int needW, int needH) {
    const int bw = bucketDim(needW);
    const int bh = bucketDim(needH);
    if (!ensureScratchMsaa(bw, bh)) return nullptr;

    RtEntry* rt = nullptr;
    for (auto& up : rtPool_) {
        RtEntry& cand = *up;
        if (cand.inUse || cand.w < bw || cand.h < bh) continue;
        // 避免复用尚在 GPU 队列中的上一帧 RT（Frames-in-Flight 内仍在写入/采样）
        if (cand.lastSubmitSeq != 0 && submitSeq_ >= cand.lastSubmitSeq &&
            (submitSeq_ - cand.lastSubmitSeq) < kMaxFramesInFlight) {
            continue;
        }
        if (cand.w > bw * 2 || cand.h > bh * 2) continue;
        if (!rt || (cand.w * cand.h) < (rt->w * rt->h)) rt = &cand;
    }

    std::unique_ptr<RtEntry> created;
    if (!rt) {
        created = std::make_unique<RtEntry>();
        created->w = bw;
        created->h = bh;
        if (!host_->createTexture2D(created->resolved, bw, bh, host_->colorFormat(),
                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, false)) {
            return nullptr;
        }
        rt = created.get();
    }

    if (rt->fb != VK_NULL_U64 && (rt->fbScratchW != scratchMsaaW_ || rt->fbScratchH != scratchMsaaH_)) {
        retireFramebuffer(rt->fb);
        rt->fb = VK_NULL_U64;
    }
    if (rt->fb == VK_NULL_U64) {
        VkImageView atts[3]{};
        uint32_t attCount = 0;
        if (host_->msaaSamples() != VK_SAMPLE_COUNT_1_BIT) {
            atts[0] = scratchMsaaColor_.view;
            atts[1] = scratchMsaaStencil_.view;
            atts[2] = rt->resolved.view;
            attCount = 3u;
        } else {
            atts[0] = rt->resolved.view;
            atts[1] = scratchMsaaStencil_.view;
            attCount = 2u;
        }
        VkFramebufferCreateInfo fbci{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, host_->offscreenRenderPass(),
                                      attCount, atts, static_cast<uint32_t>(rt->w), static_cast<uint32_t>(rt->h), 1u };
        if (host_->vk().createFramebuffer(host_->device(), &fbci, nullptr, &rt->fb) != VK_SUCCESS) {
            if (created) destroyRtEntry(*created);
            return nullptr;
        }
        rt->fbScratchW = scratchMsaaW_;
        rt->fbScratchH = scratchMsaaH_;
    }

    rt->inUse = true;
    if (created) rtPool_.push_back(std::move(created));
    return rt;
}

void CanvasVulkan::retireFramebuffer(VkFramebuffer fb) {
    if (fb != VK_NULL_U64) retiredFbs_.push_back(RetiredFb{ fb, 3u });
}

void CanvasVulkan::drainRetiredFbs() {
    VkDevice dev = host_->device();
    for (size_t i = 0; i < retiredFbs_.size();) {
        if (retiredFbs_[i].ttl <= 1) {
            if (dev && retiredFbs_[i].fb != VK_NULL_U64) {
                host_->vk().destroyFramebuffer(dev, retiredFbs_[i].fb, nullptr);
            }
            retiredFbs_.erase(retiredFbs_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            --retiredFbs_[i].ttl;
            ++i;
        }
    }
    for (size_t i = 0; i < retiredScratch_.size();) {
        if (retiredScratch_[i].ttl <= 1) {
            destroyScratchAttachment(retiredScratch_[i]);
            retiredScratch_.erase(retiredScratch_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            --retiredScratch_[i].ttl;
            ++i;
        }
    }
}

void CanvasVulkan::destroyAllResources() {
    VkDevice dev = host_->device();
    if (dev) host_->vk().deviceWaitIdle(dev);
    clearIconCacheVk(icons_);
    for (ShadowEntry& se : shadows_) {
        if (se.tex.valid()) host_->destroyTexture2D(se.tex);
    }
    for (ShadowEntry& se : evictedShadows_) {
        if (se.tex.valid()) host_->destroyTexture2D(se.tex);
    }
    evictedShadows_.clear();
    shadows_.clear();
    shadowIndex_.clear();
    for (auto& up : rtPool_) destroyRtEntry(*up);
    rtPool_.clear();
    destroyScratchAttachment(scratchMsaaColor_);
    destroyScratchAttachment(scratchMsaaStencil_);
    scratchMsaaW_ = 0;
    scratchMsaaH_ = 0;
    for (ScratchAttachment& sa : retiredScratch_) destroyScratchAttachment(sa);
    retiredScratch_.clear();
    for (auto& rf : retiredFbs_) {
        if (dev && rf.fb != VK_NULL_U64) host_->vk().destroyFramebuffer(dev, rf.fb, nullptr);
    }
    retiredFbs_.clear();
}

void CanvasVulkan::beginFrame(int widthPx, int heightPx, float dpi, Color) {
    scale_ = dpi > 0.f ? dpi / 96.f : 1.f;
    viewWidthPx_ = std::max(1, widthPx);
    viewHeightPx_ = std::max(1, heightPx);
    drainRetiredFbs();
    beginIconCacheFrameVk(icons_);
    for (ShadowEntry& se : evictedShadows_) {
        if (se.tex.valid()) host_->destroyTexture2D(se.tex);
    }
    evictedShadows_.clear();
    for (auto& up : rtPool_) up->inUse = false;

    passes_.clear();
    activePassStack_.clear();
    stage1Order_.clear();
    pendingMainPaths_.clear();
    pendingMainPathsBox_ = Rect{};
    flushingMainPaths_ = false;
    stateStack_.clear();
    transform_.assign(1, Mat3x2{});
    scissorStack_.assign(1, Rect{ 0.f, 0.f, static_cast<float>(viewWidthPx_), static_cast<float>(viewHeightPx_) });
    roundClipStack_.clear();
    skipDepth_ = 0;

    PassRecord mainPass;
    mainPass.isMain = true;
    mainPass.widthPx = viewWidthPx_;
    mainPass.heightPx = viewHeightPx_;
    mainPass.activeW = viewWidthPx_;
    mainPass.activeH = viewHeightPx_;
    passes_.push_back(std::move(mainPass));
    activePassStack_.push_back(0u);
}

void CanvasVulkan::resetState(float dpi, bool grayscaleText) {
    scale_ = dpi > 0.f ? dpi / 96.f : 1.f;
    grayscaleText_ = grayscaleText;
    stateStack_.clear();
    transform_.assign(1, Mat3x2{});
    roundClipStack_.clear();
    pendingMainPaths_.clear();
    flushingMainPaths_ = false;
    skipDepth_ = 0;
}

void CanvasVulkan::trim(bool aggressive) {
    if (aggressive) {
        clearIconCacheVk(icons_);
        for (ShadowEntry& se : evictedShadows_) {
            if (se.tex.valid()) host_->destroyTexture2D(se.tex);
        }
        evictedShadows_.clear();
        for (ShadowEntry& se : shadows_) {
            if (se.tex.valid()) host_->destroyTexture2D(se.tex);
        }
        shadows_.clear();
        shadowIndex_.clear();
        pathCache_.clear();
        pathIndex_.clear();
    }
    for (size_t i = 0; i < rtPool_.size();) {
        if (!rtPool_[i]->inUse || aggressive) {
            destroyRtEntry(*rtPool_[i]);
            rtPool_.erase(rtPool_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    if (rtPool_.empty()) {
        VkDevice dev = host_->device();
        destroyScratchAttachment(scratchMsaaColor_);
        destroyScratchAttachment(scratchMsaaStencil_);
        scratchMsaaW_ = 0;
        scratchMsaaH_ = 0;
        for (ScratchAttachment& sa : retiredScratch_) destroyScratchAttachment(sa);
        retiredScratch_.clear();
        for (auto& rf : retiredFbs_) {
            if (dev && rf.fb != VK_NULL_U64) host_->vk().destroyFramebuffer(dev, rf.fb, nullptr);
        }
        retiredFbs_.clear();
    }
}

Rect CanvasVulkan::snapRect(const Rect& r) const {
    if (!identityTransform()) return r;
    const float s = scale_;
    const float x0 = std::round(r.x * s) / s;
    const float y0 = std::round(r.y * s) / s;
    const float x1 = std::round(r.right() * s) / s;
    const float y1 = std::round(r.bottom() * s) / s;
    return Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
}

Rect CanvasVulkan::strokeRect(const Rect& r, float width) const {
    Rect f = snapRect(r);
    if (width <= 0.f) return f;
    const float inset = width * 0.5f;
    f.x += inset;
    f.y += inset;
    f.w = std::max(0.f, f.w - width);
    f.h = std::max(0.f, f.h - width);
    return f;
}

VkRect2D CanvasVulkan::passScissorFor(const PassRecord& pass) const {
    const Rect& sc = scissorStack_.back();
    const float ox = pass.originDip.x * scale_;
    const float oy = pass.originDip.y * scale_;
    const int32_t x0 = std::clamp(static_cast<int32_t>(std::floor(sc.x - ox)), 0, pass.activeW);
    const int32_t y0 = std::clamp(static_cast<int32_t>(std::floor(sc.y - oy)), 0, pass.activeH);
    const int32_t x1 = std::clamp(static_cast<int32_t>(std::ceil(sc.right() - ox)), x0, pass.activeW);
    const int32_t y1 = std::clamp(static_cast<int32_t>(std::ceil(sc.bottom() - oy)), y0, pass.activeH);
    return VkRect2D{ { x0, y0 }, { static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0) } };
}

void CanvasVulkan::applyClipToInstance(const PassRecord& pass, SdfInstance& inst) const {
    if (roundClipStack_.empty()) return;
    const RoundClip& rc = roundClipStack_.back();
    inst.clipRect[0] = rc.rect.x - pass.originDip.x;
    inst.clipRect[1] = rc.rect.y - pass.originDip.y;
    inst.clipRect[2] = rc.rect.w;
    inst.clipRect[3] = rc.rect.h;
    inst.clipRadii[0] = rc.radii.tl;
    inst.clipRadii[1] = rc.radii.tr;
    inst.clipRadii[2] = rc.radii.br;
    inst.clipRadii[3] = rc.radii.bl;
}

void CanvasVulkan::emitQuadTo(uint32_t passIdx, const VkTex2D* tex, VkRect2D scissor, const SdfInstance& inst,
                              bool clearType, bool destOut) {
    if (passIdx == 0u && !flushingMainPaths_ && !pendingMainPaths_.empty()) {
        flushPendingMainPaths();
    }
    if (scissor.extent.width == 0 || scissor.extent.height == 0) return;
    PassRecord& pass = passes_[passIdx];
    const VkTex2D* boundTex = tex ? tex : &host_->whiteTex();
    if (!pass.cmds.empty() && !pass.cmds.back().isPath) {
        DrawQuadBatch& back = pass.cmds.back().quad;
        if (back.tex == boundTex && back.clearType == clearType && back.destOut == destOut &&
            back.scissor.offset.x == scissor.offset.x && back.scissor.offset.y == scissor.offset.y &&
            back.scissor.extent.width == scissor.extent.width && back.scissor.extent.height == scissor.extent.height) {
            back.instances.push_back(inst);
            return;
        }
    }
    DrawCmd cmd;
    cmd.isPath = false;
    cmd.quad.tex = boundTex;
    cmd.quad.scissor = scissor;
    cmd.quad.clearType = clearType;
    cmd.quad.destOut = destOut;
    cmd.quad.instances.push_back(inst);
    pass.cmds.push_back(std::move(cmd));
}

void CanvasVulkan::emitCurrentQuad(const VkTex2D* tex, SdfInstance inst, bool clearType, bool destOut) {
    if (skipDepth_ > 0) return;
    const uint32_t passIdx = activePassStack_.back();
    const PassRecord& pass = passes_[passIdx];
    const Mat3x2& xf = transform_.back();
    inst.xform0[0] = xf.m11;
    inst.xform0[1] = xf.m12;
    inst.xform0[2] = xf.m21;
    inst.xform0[3] = xf.m22;
    inst.xform1[0] = xf.dx - pass.originDip.x;
    inst.xform1[1] = xf.dy - pass.originDip.y;
    inst.extra[3] = scale_;
    applyClipToInstance(pass, inst);
    emitQuadTo(passIdx, tex, passScissorFor(pass), inst, clearType, destOut);
}

uint32_t CanvasVulkan::beginRtPass(int wPx, int hPx, const VkTex2D** outTex) {
    RtEntry* rt = borrowRt(wPx, hPx);
    if (!rt) {
        if (outTex) *outTex = &host_->whiteTex();
        return UINT32_MAX;
    }
    if (outTex) *outTex = &rt->resolved;
    PassRecord p;
    p.isMain = false;
    p.rt = rt;
    p.widthPx = rt->w;
    p.heightPx = rt->h;
    p.activeW = std::min(wPx, rt->w);
    p.activeH = std::min(hPx, rt->h);
    const uint32_t idx = static_cast<uint32_t>(passes_.size());
    passes_.push_back(std::move(p));
    return idx;
}

void CanvasVulkan::endRtPass(uint32_t passIdx) {
    if (passIdx < passes_.size()) stage1Order_.push_back(passIdx);
}

void CanvasVulkan::emitPathFill(uint32_t passIdx, const FlattenedPath& flat, const Mat3x2& xform, Color color, bool destOut) {
    if (passIdx >= passes_.size() || flat.fanVertices.empty() || flat.bounds.empty()) return;
    PassRecord& pass = passes_[passIdx];
    DrawCmd cmd;
    cmd.isPath = true;
    cmd.path.mode = DrawPathCmd::Mode::FillFan;
    cmd.path.vertices = flat.fanVertices;
    cmd.path.model = Mat3x2{ xform.m11, xform.m12, xform.m21, xform.m22,
                             xform.dx - pass.originDip.x, xform.dy - pass.originDip.y };
    const float covPad = 4.f / std::max(scale_, 1.f);
    SdfInstance& c = cmd.path.coverInst;
    c.bounds[0] = flat.bounds.x - covPad;
    c.bounds[1] = flat.bounds.y - covPad;
    c.bounds[2] = flat.bounds.w + covPad * 2.f;
    c.bounds[3] = flat.bounds.h + covPad * 2.f;
    c.xform0[0] = cmd.path.model.m11;
    c.xform0[1] = cmd.path.model.m12;
    c.xform0[2] = cmd.path.model.m21;
    c.xform0[3] = cmd.path.model.m22;
    c.xform1[0] = cmd.path.model.dx;
    c.xform1[1] = cmd.path.model.dy;
    c.xform1[2] = static_cast<float>(SdfKind::FillRect);
    c.extra[3] = scale_;
    premulRgba(color, c.color0);
    cmd.path.scissor = VkRect2D{ { 0, 0 }, { static_cast<uint32_t>(pass.activeW), static_cast<uint32_t>(pass.activeH) } };
    cmd.path.destOut = destOut;
    pass.cmds.push_back(std::move(cmd));
}

void CanvasVulkan::emitPathTriangles(uint32_t passIdx, const std::vector<Point>& tris, const Mat3x2& xform,
                                     Color color, bool destOut) {
    if (passIdx >= passes_.size() || tris.empty()) return;
    PassRecord& pass = passes_[passIdx];
    DrawCmd cmd;
    cmd.isPath = true;
    cmd.path.mode = DrawPathCmd::Mode::SolidTris;
    cmd.path.vertices = tris;
    cmd.path.model = Mat3x2{ xform.m11, xform.m12, xform.m21, xform.m22,
                             xform.dx - pass.originDip.x, xform.dy - pass.originDip.y };
    premulRgba(color, cmd.path.solidColor);
    cmd.path.scissor = VkRect2D{ { 0, 0 }, { static_cast<uint32_t>(pass.activeW), static_cast<uint32_t>(pass.activeH) } };
    cmd.path.destOut = destOut;
    pass.cmds.push_back(std::move(cmd));
}

void CanvasVulkan::emitQuadToPass(uint32_t passIdx, const VkTex2D* tex, const Rect& dstDip, const Rect& uv, Color tint,
                                  const Mat3x2& xform, bool destOut) {
    if (passIdx >= passes_.size() || dstDip.empty()) return;
    PassRecord& pass = passes_[passIdx];
    SdfInstance inst;
    inst.bounds[0] = dstDip.x;
    inst.bounds[1] = dstDip.y;
    inst.bounds[2] = dstDip.w;
    inst.bounds[3] = dstDip.h;
    inst.xform0[0] = xform.m11;
    inst.xform0[1] = xform.m12;
    inst.xform0[2] = xform.m21;
    inst.xform0[3] = xform.m22;
    inst.xform1[0] = xform.dx - pass.originDip.x;
    inst.xform1[1] = xform.dy - pass.originDip.y;
    inst.xform1[2] = static_cast<float>(SdfKind::Textured);
    inst.uvRect[0] = uv.x;
    inst.uvRect[1] = uv.y;
    inst.uvRect[2] = uv.w;
    inst.uvRect[3] = uv.h;
    inst.extra[3] = scale_;
    premulRgba(tint, inst.color0);
    VkRect2D sc{ { 0, 0 }, { static_cast<uint32_t>(pass.activeW), static_cast<uint32_t>(pass.activeH) } };
    emitQuadTo(passIdx, tex, sc, inst, false, destOut);
}

void CanvasVulkan::emitTextured(const VkTex2D* tex, const Rect& dstDip, const Rect& uv, Color tint,
                                const Mat3x2& /*localXform*/) {
    if (!tex || dstDip.empty() || tint.a() == 0) return;
    SdfInstance inst;
    inst.bounds[0] = dstDip.x;
    inst.bounds[1] = dstDip.y;
    inst.bounds[2] = dstDip.w;
    inst.bounds[3] = dstDip.h;
    inst.xform1[2] = static_cast<float>(SdfKind::Textured);
    inst.uvRect[0] = uv.x;
    inst.uvRect[1] = uv.y;
    inst.uvRect[2] = uv.w;
    inst.uvRect[3] = uv.h;
    premulRgba(tint, inst.color0);
    emitCurrentQuad(tex, inst);
}

void CanvasVulkan::queueCompositeOnTex(VkTex2D* dstTex, VkFramebuffer dstFb, int wPx, int hPx, const VkTex2D* srcTex,
                                       const Rect& dstRectPx, const Rect& uv) {
    if (!dstTex || !dstFb || !srcTex) return;
    PassRecord p;
    p.isComposite = true;
    p.compositeTex = dstTex;
    p.compositeFb = dstFb;
    p.widthPx = wPx;
    p.heightPx = hPx;
    p.activeW = wPx;
    p.activeH = hPx;
    SdfInstance inst;
    inst.bounds[0] = dstRectPx.x / scale_;
    inst.bounds[1] = dstRectPx.y / scale_;
    inst.bounds[2] = dstRectPx.w / scale_;
    inst.bounds[3] = dstRectPx.h / scale_;
    inst.xform1[2] = static_cast<float>(SdfKind::Textured);
    inst.uvRect[0] = uv.x;
    inst.uvRect[1] = uv.y;
    inst.uvRect[2] = uv.w;
    inst.uvRect[3] = uv.h;
    inst.extra[3] = scale_;
    premulRgba(Color(0xFFFFFFFFu), inst.color0);

    const uint32_t idx = static_cast<uint32_t>(passes_.size());
    passes_.push_back(std::move(p));
    emitQuadTo(idx, srcTex, VkRect2D{ { 0, 0 }, { static_cast<uint32_t>(wPx), static_cast<uint32_t>(hPx) } }, inst);
    stage1Order_.push_back(idx);
}

// ---- 状态栈 ----

void CanvasVulkan::pushClip(const Rect& r) {
    if (skipDepth_ > 0) {
        stateStack_.push_back(StateFrame{ StateFrame::Kind::Clip, scissorStack_.back() });
        scissorStack_.push_back(scissorStack_.back());
        return;
    }
    const Rect snapped = snapRect(r);
    const Rect worldBox = transformAABB(snapped, transform_.back());
    const Rect pxBox{ worldBox.x * scale_, worldBox.y * scale_, worldBox.w * scale_, worldBox.h * scale_ };
    stateStack_.push_back(StateFrame{ StateFrame::Kind::Clip, scissorStack_.back() });
    scissorStack_.push_back(scissorStack_.back().intersect(pxBox));
}

void CanvasVulkan::pushRoundRectClip(const Rect& r, const Corners& radii) {
    if (skipDepth_ > 0) {
        StateFrame sf;
        sf.kind = StateFrame::Kind::RoundShader;
        sf.savedRoundClips = roundClipStack_;
        stateStack_.push_back(std::move(sf));
        return;
    }
    if (radii.tl <= 0.01f && radii.tr <= 0.01f && radii.br <= 0.01f && radii.bl <= 0.01f &&
        isAxisAlignedMat(transform_.back())) {
        pushClip(r);
        return;
    }

    const Rect snapped = snapRect(r);
    const Mat3x2& xf = transform_.back();
    const bool axisAligned = isAxisAlignedMat(xf);

    // 单层无旋转圆角裁剪：直接下发到着色器 SDF，零离屏缓冲
    if (roundClipStack_.empty() && axisAligned) {
        StateFrame sf;
        sf.kind = StateFrame::Kind::RoundShader;
        sf.savedRoundClips = roundClipStack_;
        stateStack_.push_back(std::move(sf));
        const float sx = xf.m11;
        const float sy = xf.m22;
        const float sc = std::min(sx, sy);
        roundClipStack_.push_back(RoundClip{
            Rect{ snapped.x * sx + xf.dx, snapped.y * sy + xf.dy, snapped.w * sx, snapped.h * sy },
            Corners{ radii.tl * sc, radii.tr * sc, radii.br * sc, radii.bl * sc } });
        return;
    }

    // 多层嵌套或带旋转圆角裁剪：借用 Stage-1 离屏 RT 完成精确掩码后回贴父级
    const Rect worldBox = transformAABB(snapped, xf);
    const Rect pxBox{ std::floor(worldBox.x * scale_) - 2.f, std::floor(worldBox.y * scale_) - 2.f,
                      std::ceil(worldBox.w * scale_) + 4.f, std::ceil(worldBox.h * scale_) + 4.f };
    const Rect clamped = scissorStack_.back().intersect(pxBox);
    if (clamped.empty()) {
        ++skipDepth_;
        StateFrame sf;
        sf.kind = StateFrame::Kind::RoundPass;
        sf.prevScissor = scissorStack_.back();
        sf.savedRoundClips = roundClipStack_;
        stateStack_.push_back(std::move(sf));
        return;
    }

    const int rw = static_cast<int>(std::ceil(clamped.w));
    const int rh = static_cast<int>(std::ceil(clamped.h));
    RtEntry* rt = borrowRt(rw, rh);
    if (!rt) {
        pushClip(r);
        return;
    }

    const Point originDip{ clamped.x / scale_, clamped.y / scale_ };
    PassRecord off;
    off.isMain = false;
    off.rt = rt;
    off.widthPx = rt->w;
    off.heightPx = rt->h;
    off.activeW = std::min(rw, rt->w);
    off.activeH = std::min(rh, rt->h);
    off.originDip = originDip;
    const uint32_t newPass = static_cast<uint32_t>(passes_.size());
    passes_.push_back(std::move(off));

    StateFrame sf;
    sf.kind = StateFrame::Kind::RoundPass;
    sf.prevScissor = scissorStack_.back();
    sf.savedRoundClips = roundClipStack_;
    sf.passIdx = newPass;
    sf.regionDip = Rect{ originDip.x, originDip.y, static_cast<float>(rw) / scale_, static_cast<float>(rh) / scale_ };
    sf.uv = Rect{ 0.f, 0.f, static_cast<float>(rw) / rt->w, static_cast<float>(rh) / rt->h };
    sf.alpha = 1.f;
    sf.rotatedMask = !axisAligned;
    sf.rotatedRect = snapped;
    sf.rotatedRadii = radii;
    sf.rotatedXform = xf;
    stateStack_.push_back(std::move(sf));

    scissorStack_.push_back(clamped);
    roundClipStack_.clear();
    if (axisAligned) {
        const float sx = xf.m11;
        const float sy = xf.m22;
        const float sc = std::min(sx, sy);
        roundClipStack_.push_back(RoundClip{
            Rect{ snapped.x * sx + xf.dx, snapped.y * sy + xf.dy, snapped.w * sx, snapped.h * sy },
            Corners{ radii.tl * sc, radii.tr * sc, radii.br * sc, radii.bl * sc } });
    }
    activePassStack_.push_back(newPass);
}

void CanvasVulkan::popClip() {
    EL_ASSERT(!stateStack_.empty() &&
              (stateStack_.back().kind == StateFrame::Kind::Clip ||
               stateStack_.back().kind == StateFrame::Kind::RoundShader ||
               stateStack_.back().kind == StateFrame::Kind::RoundPass));
    if (stateStack_.empty()) return;
    StateFrame sf = std::move(stateStack_.back());
    stateStack_.pop_back();

    if (sf.kind == StateFrame::Kind::Clip) {
        scissorStack_.pop_back();
        return;
    }
    if (sf.kind == StateFrame::Kind::RoundShader) {
        roundClipStack_ = std::move(sf.savedRoundClips);
        return;
    }

    if (skipDepth_ > 0 && sf.passIdx == 0) {
        --skipDepth_;
        roundClipStack_ = std::move(sf.savedRoundClips);
        return;
    }

    // 完成子 Pass；若自身是旋转圆角，先用反选补集做 DEST_OUT 遮罩
    const PassRecord& childPass = passes_[sf.passIdx];
    const RtEntry* childRt = childPass.rt;
    if (sf.rotatedMask && childRt) {
        const int rw = childPass.activeW;
        const int rh = childPass.activeH;
        const VkTex2D* maskTex = nullptr;
        const uint32_t pm = beginRtPass(rw, rh, &maskTex);
        if (pm != UINT32_MAX) {
            const float dipW = static_cast<float>(rw) / scale_;
            const float dipH = static_cast<float>(rh) / scale_;
            emitQuadToPass(pm, &host_->whiteTex(), Rect{ 0.f, 0.f, dipW, dipH }, Rect{ 0.f, 0.f, 1.f, 1.f },
                           Color(0xFFFFFFFFu), Mat3x2{}, false);
            const Path rpath = makeRoundRectPath(sf.rotatedRect, sf.rotatedRadii);
            std::vector<TessPoly> polys;
            Rect bb{};
            flattenPathPolys(rpath, 0.25f / scale_, polys, &bb);
            const Mat3x2 relMat{ sf.rotatedXform.m11, sf.rotatedXform.m12, sf.rotatedXform.m21, sf.rotatedXform.m22,
                                 sf.rotatedXform.dx - childPass.originDip.x, sf.rotatedXform.dy - childPass.originDip.y };
            emitPathFill(pm, buildFillFan(polys, bb), relMat, Color(0xFFFFFFFFu), true);
            endRtPass(pm);

            emitQuadToPass(sf.passIdx, maskTex, sf.regionDip,
                           Rect{ 0.f, 0.f, static_cast<float>(rw) / maskTex->width,
                                 static_cast<float>(rh) / maskTex->height },
                           Color(0xFFFFFFFFu), Mat3x2{}, true);
        }
    }

    activePassStack_.pop_back();
    stage1Order_.push_back(sf.passIdx);
    scissorStack_.pop_back();
    roundClipStack_ = std::move(sf.savedRoundClips);

    // 用父 Pass 原生状态（含父级 roundClip）贴回离屏 RT
    if (childRt && skipDepth_ == 0) {
        const uint32_t parentIdx = activePassStack_.back();
        const PassRecord& parentPass = passes_[parentIdx];
        SdfInstance inst;
        inst.bounds[0] = sf.regionDip.x;
        inst.bounds[1] = sf.regionDip.y;
        inst.bounds[2] = sf.regionDip.w;
        inst.bounds[3] = sf.regionDip.h;
        inst.xform1[0] = -parentPass.originDip.x;
        inst.xform1[1] = -parentPass.originDip.y;
        inst.xform1[2] = static_cast<float>(SdfKind::Textured);
        inst.uvRect[0] = sf.uv.x;
        inst.uvRect[1] = sf.uv.y;
        inst.uvRect[2] = sf.uv.w;
        inst.uvRect[3] = sf.uv.h;
        inst.extra[3] = scale_;
        premulRgba(Color(0xFFFFFFFFu), inst.color0);
        applyClipToInstance(parentPass, inst);
        emitQuadTo(parentIdx, &childRt->resolved, passScissorFor(parentPass), inst);
    }
}

void CanvasVulkan::pushOpacity(float opacity) {
    pushOpacity(opacity, Rect{ 0.f, 0.f, static_cast<float>(viewWidthPx_) / scale_,
                               static_cast<float>(viewHeightPx_) / scale_ });
}

void CanvasVulkan::pushOpacity(float opacity, const Rect& bounds) {
    const float clamped = std::clamp(opacity, 0.f, 1.f);
    if (skipDepth_ > 0 || clamped <= 0.002f) {
        ++skipDepth_;
        StateFrame sf;
        sf.kind = StateFrame::Kind::OpacityPass;
        sf.prevScissor = scissorStack_.back();
        sf.savedRoundClips = roundClipStack_;
        stateStack_.push_back(std::move(sf));
        return;
    }

    const bool hasBounds = std::isfinite(bounds.x) && std::isfinite(bounds.y) &&
                           std::isfinite(bounds.w) && std::isfinite(bounds.h) &&
                           bounds.w > 0.f && bounds.h > 0.f;
    const Rect localBox = hasBounds ? bounds
                                    : Rect{ 0.f, 0.f, static_cast<float>(viewWidthPx_) / scale_,
                                            static_cast<float>(viewHeightPx_) / scale_ };
    const Rect worldBox = transformAABB(localBox, transform_.back());
    const Rect pxBox{ std::floor(worldBox.x * scale_), std::floor(worldBox.y * scale_),
                      std::ceil(worldBox.w * scale_), std::ceil(worldBox.h * scale_) };
    const Rect clampedPx = scissorStack_.back().intersect(pxBox);
    if (clampedPx.empty()) {
        ++skipDepth_;
        StateFrame sf;
        sf.kind = StateFrame::Kind::OpacityPass;
        sf.prevScissor = scissorStack_.back();
        sf.savedRoundClips = roundClipStack_;
        stateStack_.push_back(std::move(sf));
        return;
    }

    const int rw = static_cast<int>(std::ceil(clampedPx.w));
    const int rh = static_cast<int>(std::ceil(clampedPx.h));
    RtEntry* rt = borrowRt(rw, rh);
    if (!rt) {
        ++skipDepth_;
        StateFrame sf;
        sf.kind = StateFrame::Kind::OpacityPass;
        stateStack_.push_back(std::move(sf));
        return;
    }

    const Point originDip{ clampedPx.x / scale_, clampedPx.y / scale_ };
    PassRecord off;
    off.isMain = false;
    off.rt = rt;
    off.widthPx = rt->w;
    off.heightPx = rt->h;
    off.activeW = std::min(rw, rt->w);
    off.activeH = std::min(rh, rt->h);
    off.originDip = originDip;
    const uint32_t newPass = static_cast<uint32_t>(passes_.size());
    passes_.push_back(std::move(off));

    StateFrame sf;
    sf.kind = StateFrame::Kind::OpacityPass;
    sf.prevScissor = scissorStack_.back();
    sf.savedRoundClips = roundClipStack_;
    sf.passIdx = newPass;
    sf.regionDip = Rect{ originDip.x, originDip.y, static_cast<float>(rw) / scale_, static_cast<float>(rh) / scale_ };
    sf.uv = Rect{ 0.f, 0.f, static_cast<float>(rw) / rt->w, static_cast<float>(rh) / rt->h };
    sf.alpha = clamped;
    stateStack_.push_back(std::move(sf));

    scissorStack_.push_back(clampedPx);
    roundClipStack_.clear();
    activePassStack_.push_back(newPass);
}

void CanvasVulkan::popOpacity() {
    if (stateStack_.empty() || stateStack_.back().kind != StateFrame::Kind::OpacityPass) {
        EL_ASSERT(false);
        return;
    }
    StateFrame sf = std::move(stateStack_.back());
    stateStack_.pop_back();
    if (skipDepth_ > 0 && sf.passIdx == 0) {
        --skipDepth_;
        return;
    }

    const RtEntry* rt = passes_[sf.passIdx].rt;
    activePassStack_.pop_back();
    stage1Order_.push_back(sf.passIdx);
    scissorStack_.pop_back();
    roundClipStack_ = std::move(sf.savedRoundClips);

    if (rt && skipDepth_ == 0) {
        const uint32_t parentIdx = activePassStack_.back();
        const PassRecord& parentPass = passes_[parentIdx];
        SdfInstance inst;
        inst.bounds[0] = sf.regionDip.x;
        inst.bounds[1] = sf.regionDip.y;
        inst.bounds[2] = sf.regionDip.w;
        inst.bounds[3] = sf.regionDip.h;
        inst.xform1[0] = -parentPass.originDip.x;
        inst.xform1[1] = -parentPass.originDip.y;
        inst.xform1[2] = static_cast<float>(SdfKind::Textured);
        inst.uvRect[0] = sf.uv.x;
        inst.uvRect[1] = sf.uv.y;
        inst.uvRect[2] = sf.uv.w;
        inst.uvRect[3] = sf.uv.h;
        inst.extra[3] = scale_;
        inst.color0[0] = sf.alpha;
        inst.color0[1] = sf.alpha;
        inst.color0[2] = sf.alpha;
        inst.color0[3] = sf.alpha;
        applyClipToInstance(parentPass, inst);
        emitQuadTo(parentIdx, &rt->resolved, passScissorFor(parentPass), inst);
    }
}

void CanvasVulkan::pushTransform(const Mat3x2& m) { transform_.push_back(multiplyMat(m, transform_.back())); }

void CanvasVulkan::popTransform() {
    if (transform_.size() <= 1) {
        EL_ASSERT(false);
        return;
    }
    transform_.pop_back();
}

// ---- 基础几何图元 ----

void CanvasVulkan::fillRect(const Rect& r, Color color) {
    if (r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
    const Rect box = snapRect(r);
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::FillRect);
    premulRgba(color, inst.color0);
    emitCurrentQuad(nullptr, inst);
}

void CanvasVulkan::fillRoundRect(const Rect& r, float radius, Color color) {
    fillRoundRect(r, Corners(radius), color);
}

void CanvasVulkan::fillRoundRect(const Rect& r, const Corners& radii, Color color) {
    if (r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
    const Rect box = snapRect(r);
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::FillRect);
    inst.radii[0] = radii.tl;
    inst.radii[1] = radii.tr;
    inst.radii[2] = radii.br;
    inst.radii[3] = radii.bl;
    premulRgba(color, inst.color0);
    emitCurrentQuad(nullptr, inst);
}

void CanvasVulkan::strokeRoundRect(const Rect& r, float radius, Color color, float width) {
    strokeRoundRect(r, Corners(radius), color, width);
}

void CanvasVulkan::strokeRoundRect(const Rect& r, const Corners& radii, Color color, float width) {
    if (r.w <= 0.f || r.h <= 0.f || width <= 0.f || color.a() == 0) return;

    const float maxR = std::max({ radii.tl, radii.tr, radii.br, radii.bl });
    // 直角大边框（>48px）：拆成 4 个互不重叠的 FillRect 实例，保持同一 DrawQuadBatch（0 额外 DrawCall）且完全挖空中心片元
    if (maxR <= 0.01f && r.w > 48.f && r.h > 48.f) {
        const Rect f = snapRect(r);
        if (width * 2.f < std::min(f.w, f.h)) {
            auto emitStrip = [&](float x, float y, float w, float h) {
                if (w <= 0.f || h <= 0.f) return;
                SdfInstance strip;
                strip.bounds[0] = x;
                strip.bounds[1] = y;
                strip.bounds[2] = w;
                strip.bounds[3] = h;
                strip.xform1[2] = static_cast<float>(SdfKind::FillRect);
                premulRgba(color, strip.color0);
                emitCurrentQuad(nullptr, strip);
            };
            emitStrip(f.x, f.y, f.w, width);
            emitStrip(f.x, f.y + f.h - width, f.w, width);
            emitStrip(f.x, f.y + width, width, f.h - width * 2.f);
            emitStrip(f.x + f.w - width, f.y + width, width, f.h - width * 2.f);
            return;
        }
    }

    const Rect box = strokeRect(r, width);
    const float inset = width * 0.5f;
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::StrokeRect);
    inst.xform1[3] = width;
    inst.radii[0] = radii.tl > 0.f ? std::max(0.f, radii.tl - inset) : 0.f;
    inst.radii[1] = radii.tr > 0.f ? std::max(0.f, radii.tr - inset) : 0.f;
    inst.radii[2] = radii.br > 0.f ? std::max(0.f, radii.br - inset) : 0.f;
    inst.radii[3] = radii.bl > 0.f ? std::max(0.f, radii.bl - inset) : 0.f;
    premulRgba(color, inst.color0);

    // 超大圆角边框（>300x300 且无旋转倾斜）：拆为 4 条互不重叠的 scissor 裁剪带跳过大面积空心中心
    const Mat3x2& xf = transform_.back();
    const bool axisAligned = std::fabs(xf.m12) < 1e-4f && std::fabs(xf.m21) < 1e-4f;
    if (axisAligned && r.w > 300.f && r.h > 300.f) {
        const Rect f = snapRect(r);
        const float band = std::ceil(std::max(width, maxR)) + 2.f;
        if (band * 2.f < std::min(f.w, f.h) - 64.f) {
            const Rect bands[4] = {
                { f.x - 1.f, f.y - 1.f, f.w + 2.f, band + 1.f },
                { f.x - 1.f, f.y + f.h - band, f.w + 2.f, band + 1.f },
                { f.x - 1.f, f.y + band, band + 1.f, f.h - band * 2.f },
                { f.x + f.w - band, f.y + band, band + 1.f, f.h - band * 2.f },
            };
            for (const Rect& clipBand : bands) {
                pushClip(clipBand);
                emitCurrentQuad(nullptr, inst);
                popClip();
            }
            return;
        }
    }

    emitCurrentQuad(nullptr, inst);
}

void CanvasVulkan::fillEllipse(const Rect& r, Color color) {
    if (r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
    const Rect box = snapRect(r);
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::Ellipse);
    premulRgba(color, inst.color0);
    emitCurrentQuad(nullptr, inst);
}

void CanvasVulkan::fillRectGradient(const Rect& r, const LinearGradient& grad) {
    if (r.w <= 0.f || r.h <= 0.f || grad.count == 0) return;
    const Rect box = snapRect(r);
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::FillRect);
    fillSdfInstanceGradient(inst, grad);
    emitCurrentQuad(nullptr, inst);
}

void CanvasVulkan::fillRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad) {
    if (r.w <= 0.f || r.h <= 0.f || grad.count == 0) return;
    const Rect box = snapRect(r);
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::FillRect);
    inst.radii[0] = radii.tl;
    inst.radii[1] = radii.tr;
    inst.radii[2] = radii.br;
    inst.radii[3] = radii.bl;
    fillSdfInstanceGradient(inst, grad);
    emitCurrentQuad(nullptr, inst);
}

void CanvasVulkan::strokeRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad, float width) {
    if (r.w <= 0.f || r.h <= 0.f || width <= 0.f || grad.count == 0) return;
    const Rect box = strokeRect(r, width);
    const float inset = width * 0.5f;
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::StrokeRect);
    inst.xform1[3] = width;
    inst.radii[0] = radii.tl > 0.f ? std::max(0.f, radii.tl - inset) : 0.f;
    inst.radii[1] = radii.tr > 0.f ? std::max(0.f, radii.tr - inset) : 0.f;
    inst.radii[2] = radii.br > 0.f ? std::max(0.f, radii.br - inset) : 0.f;
    inst.radii[3] = radii.bl > 0.f ? std::max(0.f, radii.bl - inset) : 0.f;
    fillSdfInstanceGradient(inst, grad);
    emitCurrentQuad(nullptr, inst);
}

Path CanvasVulkan::makeRoundRectPath(const Rect& r, const Corners& radii) const {
    const float limit = std::min(r.w, r.h) * 0.5f;
    Corners c{ std::min(radii.tl, limit), std::min(radii.tr, limit),
               std::min(radii.br, limit), std::min(radii.bl, limit) };
    Path p;
    p.addRoundRect(r, c);
    return p;
}

void CanvasVulkan::strokeRoundRectDashed(const Rect& r, const Corners& radii, Color color, float width,
                                         float dashLen, float gapLen) {
    if (r.w <= 0.f || r.h <= 0.f || width <= 0.f || color.a() == 0) return;
    const Rect box = strokeRect(r, width);
    const float inset = width * 0.5f;
    const Corners inner{
        radii.tl > 0.f ? std::max(0.f, radii.tl - inset) : 0.f,
        radii.tr > 0.f ? std::max(0.f, radii.tr - inset) : 0.f,
        radii.br > 0.f ? std::max(0.f, radii.br - inset) : 0.f,
        radii.bl > 0.f ? std::max(0.f, radii.bl - inset) : 0.f,
    };
    strokePathDashed(makeRoundRectPath(box, inner), color, width, dashLen, gapLen);
}

void CanvasVulkan::drawLine(const Point& a, const Point& b, Color color, float width) {
    drawLineDashed(a, b, color, width, 0.f, 0.f);
}

void CanvasVulkan::drawLineDashed(const Point& a, const Point& b, Color color, float width,
                                  float dashLen, float gapLen) {
    if (width <= 0.f || color.a() == 0) return;
    Point p0 = a, p1 = b;
    if (identityTransform()) {
        const float s = scale_;
        const int physW = std::max(1, static_cast<int>(std::lround(width * s)));
        const float offset = (physW & 1) ? (0.5f / s) : 0.f;
        if (a.y == b.y) {
            const float y = std::round(a.y * s) / s + offset;
            p0 = { std::round(a.x * s) / s, y };
            p1 = { std::round(b.x * s) / s, y };
        } else if (a.x == b.x) {
            const float x = std::round(a.x * s) / s + offset;
            p0 = { x, std::round(a.y * s) / s };
            p1 = { x, std::round(b.y * s) / s };
        } else {
            p0 = { std::round(a.x * s) / s, std::round(a.y * s) / s };
            p1 = { std::round(b.x * s) / s, std::round(b.y * s) / s };
        }
    }
    SdfInstance inst;
    inst.bounds[0] = p0.x;
    inst.bounds[1] = p0.y;
    inst.bounds[2] = p1.x;
    inst.bounds[3] = p1.y;
    inst.xform1[2] = static_cast<float>(SdfKind::Line);
    inst.xform1[3] = width;
    inst.extra[0] = dashLen;
    inst.extra[1] = gapLen;
    premulRgba(color, inst.color0);
    emitCurrentQuad(nullptr, inst);
}

// ---- 9-slice 阴影 ----

const ShadowEntry* CanvasVulkan::getOrCreateShadowTile(float radius, float blur, uint32_t rgb) {
    const int radQ = static_cast<int>(std::lround(std::clamp(radius, 0.f, 48.f) * 2.f));
    const int blurQ = static_cast<int>(std::lround(std::clamp(blur, 1.f, 36.f) * 2.f));
    const ShadowKey key{ radQ, blurQ, rgb & 0x00FFFFFFu };
    const auto hit = shadowIndex_.find(key);
    if (hit != shadowIndex_.end()) {
        shadows_.splice(shadows_.begin(), shadows_, hit->second);
        return &(*hit->second);
    }

    const el::detail::ShadowPixels pix = el::detail::generateShadowPixels(
        static_cast<float>(radQ) * 0.5f, static_cast<float>(blurQ) * 0.5f, key.rgb);
    if (pix.bgraPremul.empty() || pix.side <= 0) return nullptr;

    VkTex2D tex{};
    if (!host_->createTexture2D(tex, pix.side, pix.side, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT, false)) {
        return nullptr;
    }

    if (shadows_.size() >= kShadowCacheLimit) {
        shadowIndex_.erase(shadows_.back().key);
        evictedShadows_.splice(evictedShadows_.end(), shadows_, std::prev(shadows_.end()));
    }
    shadows_.push_front(ShadowEntry{ key, tex, pix.side, pix.corner, pix.pad });
    shadowIndex_[key] = shadows_.begin();
    host_->queueTextureUpload(&shadows_.front().tex, 0, 0, pix.side, pix.side, pix.bgraPremul.data(),
                              pix.bgraPremul.size() * sizeof(uint32_t), false);
    return &shadows_.front();
}

void CanvasVulkan::drawShadow(const Rect& r, float radius, float blur, float spread, float offsetY, Color color,
                              bool opaqueCaster) {
    (void)opaqueCaster;
    if (r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
    const float alpha = static_cast<float>(color.a()) / 255.f;
    const Rect box = r.offset(0.f, offsetY).inset(-spread);
    if (box.w <= 0.f || box.h <= 0.f) return;
    const float rad = std::min(std::max(0.f, radius + spread), std::min(box.w, box.h) * 0.5f);
    const ShadowEntry* tile = getOrCreateShadowTile(rad, blur, color.argb);
    if (!tile || !tile->tex.valid()) return;

    const float pad = static_cast<float>(tile->pad);
    const float dstL = box.x - pad, dstT = box.y - pad;
    const float dstR = box.right() + pad, dstB = box.bottom() + pad;
    const float dstW = dstR - dstL, dstH = dstB - dstT;
    const float srcS = static_cast<float>(tile->side);
    const float srcC = static_cast<float>(tile->corner);
    const float dstCx = std::min(srcC, dstW * 0.5f);
    const float dstCy = std::min(srcC, dstH * 0.5f);
    const float invS = 1.f / srcS;

    const float sx[4] = { 0.f, srcC * invS, (srcS - srcC) * invS, 1.f };
    const float sy[4] = { 0.f, srcC * invS, (srcS - srcC) * invS, 1.f };
    const float dx[4] = { dstL, dstL + dstCx, dstR - dstCx, dstR };
    const float dy[4] = { dstT, dstT + dstCy, dstB - dstCy, dstB };

    for (int row = 0; row < 3; ++row) {
        if (dy[row + 1] <= dy[row] || sy[row + 1] <= sy[row]) continue;
        for (int col = 0; col < 3; ++col) {
            if (dx[col + 1] <= dx[col] || sx[col + 1] <= sx[col]) continue;
            SdfInstance inst;
            inst.bounds[0] = dx[col];
            inst.bounds[1] = dy[row];
            inst.bounds[2] = dx[col + 1] - dx[col];
            inst.bounds[3] = dy[row + 1] - dy[row];
            inst.xform1[2] = static_cast<float>(SdfKind::Textured);
            inst.uvRect[0] = sx[col];
            inst.uvRect[1] = sy[row];
            inst.uvRect[2] = sx[col + 1];
            inst.uvRect[3] = sy[row + 1];
            inst.color0[0] = alpha;
            inst.color0[1] = alpha;
            inst.color0[2] = alpha;
            inst.color0[3] = alpha;
            emitCurrentQuad(&tile->tex, inst);
        }
    }
}

// ---- 路径绘制（Stencil-then-Cover & 扩宽三角带） ----

const CachedPathEntry& CanvasVulkan::getOrFlattenPath(const Path& path, bool needFan) {
    const uint64_t key = hashPath(path);
    const auto hit = pathIndex_.find(key);
    if (hit != pathIndex_.end()) {
        pathCache_.splice(pathCache_.begin(), pathCache_, hit->second);
        CachedPathEntry& entry = *hit->second;
        if (needFan && !entry.hasFan) {
            entry.fillFan = buildFillFan(entry.polys, entry.fillFan.bounds);
            entry.hasFan = true;
        }
        return entry;
    }
    if (pathCache_.size() >= kPathCacheLimit) {
        pathIndex_.erase(pathCache_.back().key);
        pathCache_.pop_back();
    }
    CachedPathEntry entry;
    entry.key = key;
    Rect bounds{};
    flattenPathPolys(path, 0.25f / scale_, entry.polys, &bounds);
    if (needFan) {
        entry.fillFan = buildFillFan(entry.polys, bounds);
        entry.hasFan = true;
    } else {
        entry.fillFan.bounds = bounds;
    }
    pathCache_.push_front(std::move(entry));
    pathIndex_[key] = pathCache_.begin();
    return pathCache_.front();
}

void CanvasVulkan::submitPathCmd(const Rect& localBounds, DrawPathCmd&& cmd) {
    const uint32_t passIdx = activePassStack_.back();
    PassRecord& pass = passes_[passIdx];
    cmd.scissor = passScissorFor(pass);
    if (cmd.scissor.extent.width == 0 || cmd.scissor.extent.height == 0) return;
    if (!pass.isMain) {
        DrawCmd dc;
        dc.isPath = true;
        dc.path = std::move(cmd);
        pass.cmds.push_back(std::move(dc));
        return;
    }

    // 主 Pass 走 1x RenderPass（无 MSAA/Stencil 常驻），路径合批到按紧包围盒按需借用的 Stage-1 4x MSAA RT
    const Rect worldBox = transformAABB(localBounds, transform_.back());
    const Rect pxBox{ std::floor(worldBox.x * scale_) - 2.f, std::floor(worldBox.y * scale_) - 2.f,
                      std::ceil(worldBox.w * scale_) + 4.f, std::ceil(worldBox.h * scale_) + 4.f };
    const Rect clamped = scissorStack_.back().intersect(pxBox);
    if (clamped.empty()) return;

    if (!pendingMainPaths_.empty()) {
        const float x0 = std::min(pendingMainPathsBox_.x, clamped.x);
        const float y0 = std::min(pendingMainPathsBox_.y, clamped.y);
        const float x1 = std::max(pendingMainPathsBox_.right(), clamped.right());
        const float y1 = std::max(pendingMainPathsBox_.bottom(), clamped.bottom());
        const float mergedA = (x1 - x0) * (y1 - y0);
        const float oldA = pendingMainPathsBox_.w * pendingMainPathsBox_.h;
        const float newA = clamped.w * clamped.h;
        if (mergedA > 262144.f && mergedA > (oldA + newA) * 2.f) {
            flushPendingMainPaths();
        }
    }

    if (pendingMainPaths_.empty()) {
        pendingMainPathsBox_ = clamped;
    } else {
        const float x0 = std::min(pendingMainPathsBox_.x, clamped.x);
        const float y0 = std::min(pendingMainPathsBox_.y, clamped.y);
        const float x1 = std::max(pendingMainPathsBox_.right(), clamped.right());
        const float y1 = std::max(pendingMainPathsBox_.bottom(), clamped.bottom());
        pendingMainPathsBox_ = Rect{ x0, y0, x1 - x0, y1 - y0 };
    }
    pendingMainPaths_.push_back(PendingMainPath{ std::move(cmd) });
}

void CanvasVulkan::flushPendingMainPaths() {
    if (pendingMainPaths_.empty() || flushingMainPaths_) return;
    flushingMainPaths_ = true;

    const int32_t vx = std::clamp(static_cast<int32_t>(std::floor(pendingMainPathsBox_.x)), 0, viewWidthPx_);
    const int32_t vy = std::clamp(static_cast<int32_t>(std::floor(pendingMainPathsBox_.y)), 0, viewHeightPx_);
    const int32_t vr = std::clamp(static_cast<int32_t>(std::ceil(pendingMainPathsBox_.right())), vx, viewWidthPx_);
    const int32_t vb = std::clamp(static_cast<int32_t>(std::ceil(pendingMainPathsBox_.bottom())), vy, viewHeightPx_);
    const int rw = std::min(vr - vx, kMaxRtDim);
    const int rh = std::min(vb - vy, kMaxRtDim);

    if (rw > 0 && rh > 0) {
        if (RtEntry* rt = borrowRt(rw, rh)) {
            const Point originDip{ static_cast<float>(vx) / scale_, static_cast<float>(vy) / scale_ };
            PassRecord off;
            off.isMain = false;
            off.rt = rt;
            off.widthPx = rt->w;
            off.heightPx = rt->h;
            off.activeW = std::min(rw, rt->w);
            off.activeH = std::min(rh, rt->h);
            off.originDip = originDip;
            for (PendingMainPath& item : pendingMainPaths_) {
                DrawPathCmd& pc = item.cmd;
                pc.model.dx -= originDip.x;
                pc.model.dy -= originDip.y;
                pc.coverInst.xform1[0] -= originDip.x;
                pc.coverInst.xform1[1] -= originDip.y;
                if (pc.coverInst.clipRect[2] > 0.f) {
                    pc.coverInst.clipRect[0] -= originDip.x;
                    pc.coverInst.clipRect[1] -= originDip.y;
                }
                if (pc.clipRect[2] > 0.f) {
                    pc.clipRect[0] -= originDip.x;
                    pc.clipRect[1] -= originDip.y;
                }
                const int32_t sx0 = std::clamp(pc.scissor.offset.x - vx, 0, off.activeW);
                const int32_t sy0 = std::clamp(pc.scissor.offset.y - vy, 0, off.activeH);
                const int32_t sx1 = std::clamp(
                    pc.scissor.offset.x + static_cast<int32_t>(pc.scissor.extent.width) - vx, sx0, off.activeW);
                const int32_t sy1 = std::clamp(
                    pc.scissor.offset.y + static_cast<int32_t>(pc.scissor.extent.height) - vy, sy0, off.activeH);
                pc.scissor = VkRect2D{ { sx0, sy0 },
                                       { static_cast<uint32_t>(sx1 - sx0), static_cast<uint32_t>(sy1 - sy0) } };
                DrawCmd dc;
                dc.isPath = true;
                dc.path = std::move(pc);
                off.cmds.push_back(std::move(dc));
            }
            const uint32_t offIdx = static_cast<uint32_t>(passes_.size());
            passes_.push_back(std::move(off));
            stage1Order_.push_back(offIdx);

            SdfInstance inst;
            inst.bounds[0] = originDip.x;
            inst.bounds[1] = originDip.y;
            inst.bounds[2] = static_cast<float>(off.activeW) / scale_;
            inst.bounds[3] = static_cast<float>(off.activeH) / scale_;
            inst.xform1[2] = static_cast<float>(SdfKind::Textured);
            inst.uvRect[0] = 0.f;
            inst.uvRect[1] = 0.f;
            inst.uvRect[2] = static_cast<float>(off.activeW) / static_cast<float>(rt->w);
            inst.uvRect[3] = static_cast<float>(off.activeH) / static_cast<float>(rt->h);
            inst.extra[3] = scale_;
            premulRgba(Color(0xFFFFFFFFu), inst.color0);
            const VkRect2D mainScissor{ { vx, vy },
                                        { static_cast<uint32_t>(off.activeW), static_cast<uint32_t>(off.activeH) } };
            emitQuadTo(0u, &rt->resolved, mainScissor, inst);
        }
    }
    pendingMainPaths_.clear();
    pendingMainPathsBox_ = Rect{};
    flushingMainPaths_ = false;
}

void CanvasVulkan::emitFillPathImpl(const Path& path, Color solidColor, const LinearGradient* grad) {
    if (path.empty() || skipDepth_ > 0) return;
    if (!grad && solidColor.a() == 0) return;
    if (grad && grad->count == 0) return;
    const CachedPathEntry& entry = getOrFlattenPath(path, true);
    if (entry.fillFan.fanVertices.empty() || entry.fillFan.bounds.empty()) return;

    const PassRecord& pass = passes_[activePassStack_.back()];
    DrawPathCmd pcmd;
    pcmd.mode = DrawPathCmd::Mode::FillFan;
    pcmd.fillRule = path.fillRule();
    pcmd.vertices = entry.fillFan.fanVertices;
    const Mat3x2& xf = transform_.back();
    pcmd.model = Mat3x2{ xf.m11, xf.m12, xf.m21, xf.m22, xf.dx - pass.originDip.x, xf.dy - pass.originDip.y };
    const float covPad = 4.f / std::max(scale_, 1.f);
    const Rect localBox{ entry.fillFan.bounds.x - covPad, entry.fillFan.bounds.y - covPad,
                         entry.fillFan.bounds.w + covPad * 2.f, entry.fillFan.bounds.h + covPad * 2.f };
    SdfInstance& c = pcmd.coverInst;
    c.bounds[0] = localBox.x;
    c.bounds[1] = localBox.y;
    c.bounds[2] = localBox.w;
    c.bounds[3] = localBox.h;
    c.xform0[0] = pcmd.model.m11;
    c.xform0[1] = pcmd.model.m12;
    c.xform0[2] = pcmd.model.m21;
    c.xform0[3] = pcmd.model.m22;
    c.xform1[0] = pcmd.model.dx;
    c.xform1[1] = pcmd.model.dy;
    c.xform1[2] = static_cast<float>(SdfKind::FillRect);
    c.extra[3] = scale_;
    if (grad) fillSdfInstanceGradient(c, *grad);
    else premulRgba(solidColor, c.color0);
    applyClipToInstance(pass, c);
    submitPathCmd(localBox, std::move(pcmd));
}

void CanvasVulkan::emitStrokePathImpl(const Path& path, Color color, float width, bool dashed,
                                      float dashLen, float gapLen) {
    if (path.empty() || width <= 0.f || color.a() == 0 || skipDepth_ > 0) return;
    const CachedPathEntry& entry = getOrFlattenPath(path, false);
    const float tol = 0.25f / scale_;
    std::vector<Point> tris = dashed ? widenDashedPolys(entry.polys, width, dashLen, gapLen, tol)
                                     : widenStrokePolys(entry.polys, width, tol);
    if (tris.empty()) return;

    const PassRecord& pass = passes_[activePassStack_.back()];
    DrawPathCmd pcmd;
    pcmd.mode = DrawPathCmd::Mode::SolidTris;
    pcmd.vertices = std::move(tris);
    const Mat3x2& xf = transform_.back();
    pcmd.model = Mat3x2{ xf.m11, xf.m12, xf.m21, xf.m22, xf.dx - pass.originDip.x, xf.dy - pass.originDip.y };
    premulRgba(color, pcmd.solidColor);
    if (!roundClipStack_.empty()) {
        const RoundClip& rc = roundClipStack_.back();
        pcmd.clipRect[0] = rc.rect.x - pass.originDip.x;
        pcmd.clipRect[1] = rc.rect.y - pass.originDip.y;
        pcmd.clipRect[2] = rc.rect.w;
        pcmd.clipRect[3] = rc.rect.h;
        pcmd.clipRadii[0] = rc.radii.tl;
        pcmd.clipRadii[1] = rc.radii.tr;
        pcmd.clipRadii[2] = rc.radii.br;
        pcmd.clipRadii[3] = rc.radii.bl;
    }
    const float pad = width * 0.5f + 2.f / std::max(scale_, 1.f);
    const Rect localBox{ entry.fillFan.bounds.x - pad, entry.fillFan.bounds.y - pad,
                         entry.fillFan.bounds.w + pad * 2.f, entry.fillFan.bounds.h + pad * 2.f };
    submitPathCmd(localBox, std::move(pcmd));
}

void CanvasVulkan::fillPath(const Path& path, Color color) {
    emitFillPathImpl(path, color, nullptr);
}

void CanvasVulkan::fillPathGradient(const Path& path, const LinearGradient& grad) {
    emitFillPathImpl(path, Color(0u), &grad);
}

void CanvasVulkan::strokePath(const Path& path, Color color, float width) {
    emitStrokePathImpl(path, color, width, false, 0.f, 0.f);
}

void CanvasVulkan::strokePathDashed(const Path& path, Color color, float width, float dashLen, float gapLen) {
    emitStrokePathImpl(path, color, width, true, dashLen, gapLen);
}

// ---- 图像、文本与矢量图标 ----

void CanvasVulkan::drawImage(const ImageRef& img, const Rect& dst, const Rect& src, float opacity) {
    const VkTex2D* tex = resolveImageTexVk(img);
    if (!tex || !tex->valid() || dst.empty() || opacity <= 0.f) return;
    const Rect box = snapRect(dst);
    const float a = std::clamp(opacity, 0.f, 1.f);
    SdfInstance inst;
    inst.bounds[0] = box.x;
    inst.bounds[1] = box.y;
    inst.bounds[2] = box.w;
    inst.bounds[3] = box.h;
    inst.xform1[2] = static_cast<float>(SdfKind::Textured);
    if (src.empty()) {
        inst.uvRect[0] = 0.f;
        inst.uvRect[1] = 0.f;
        inst.uvRect[2] = 1.f;
        inst.uvRect[3] = 1.f;
    } else {
        const float invW = 1.f / static_cast<float>(std::max(1, tex->width));
        const float invH = 1.f / static_cast<float>(std::max(1, tex->height));
        inst.uvRect[0] = src.x * invW;
        inst.uvRect[1] = src.y * invH;
        inst.uvRect[2] = src.right() * invW;
        inst.uvRect[3] = src.bottom() * invH;
    }
    inst.color0[0] = a;
    inst.color0[1] = a;
    inst.color0[2] = a;
    inst.color0[3] = a;
    emitCurrentQuad(tex, inst);
}

void CanvasVulkan::drawText(const TextLayout& layout, const Point& pos, Color color) {
    if (color.a() == 0 || skipDepth_ > 0) return;
    const Point origin{ identityTransform() ? std::round(pos.x * scale_) / scale_ : pos.x,
                        identityTransform() ? std::round(pos.y * scale_) / scale_ : pos.y };
    // 离屏透明层或暗色/不支持双源混合时强制走灰度字形，主屏亮底不透明区可开 ClearType
    const bool allowClearType = !grayscaleText_ && host_->supportsDualSrcBlend() &&
                                activePassStack_.size() == 1u && identityTransform();
    collectTextDraws(shaper_, layout, origin, color, allowClearType, scale_, glyphScratch_);
    for (const GlyphDrawCmd& g : glyphScratch_) {
        if (!g.tex || !g.tex->valid()) continue;
        SdfInstance inst;
        inst.bounds[0] = g.dstDip.x;
        inst.bounds[1] = g.dstDip.y;
        inst.bounds[2] = g.dstDip.w;
        inst.bounds[3] = g.dstDip.h;
        inst.uvRect[0] = g.uv.x;
        inst.uvRect[1] = g.uv.y;
        inst.uvRect[2] = g.uv.w;
        inst.uvRect[3] = g.uv.h;
        premulRgba(g.color, inst.color0);
        if (g.isColor) {
            inst.xform1[2] = static_cast<float>(SdfKind::Textured);
            emitCurrentQuad(g.tex, inst, false, false);
        } else if (g.isClearType) {
            inst.xform1[2] = static_cast<float>(SdfKind::MaskClearType);
            emitCurrentQuad(g.tex, inst, true, false);
        } else {
            inst.xform1[2] = static_cast<float>(SdfKind::MaskR8);
            emitCurrentQuad(g.tex, inst, false, false);
        }
    }
}

void CanvasVulkan::drawSvg(const SvgRef& svg, const Rect& dst, Color color) {
    if (skipDepth_ > 0) return;
    drawSvgVk(icons_, svg, dst, color, identityTransform());
}

// ---- Render Graph 录制到 VkCommandBuffer ----

void CanvasVulkan::recordSinglePass(VkCommandBuffer cmd, PassRecord& pass, VkFramebuffer fb, Color clearCol) {
    const VkDispatch& vk = host_->vk();
    const VkPipelineLayout pl = host_->pipelineLayout();
    const PipelineSet& pipes = host_->pipelines();

    if (pass.isComposite && pass.compositeTex) {
        if (pass.compositeTex->layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            VkImageMemoryBarrier toClr{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0,
                                        VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                                        VK_QUEUE_FAMILY_IGNORED, pass.compositeTex->image,
                                        { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vk.cmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  0, 0, nullptr, 0, nullptr, 1, &toClr);
            VkClearColorValue zero{};
            VkImageSubresourceRange rng{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vk.cmdClearColorImage(cmd, pass.compositeTex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &rng);
            VkImageMemoryBarrier toRead{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                         VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, pass.compositeTex->image, rng };
            vk.cmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                  0, 0, nullptr, 0, nullptr, 1, &toRead);
            pass.compositeTex->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }

    VkRenderPass rp = pass.isComposite ? host_->compositeRenderPass()
                    : (pass.isMain     ? host_->mainRenderPass()
                                       : host_->offscreenRenderPass());
    VkClearValue clears[2]{};
    if (pass.isMain) {
        clears[0].color.float32[0] = static_cast<float>(clearCol.r()) / 255.f;
        clears[0].color.float32[1] = static_cast<float>(clearCol.g()) / 255.f;
        clears[0].color.float32[2] = static_cast<float>(clearCol.b()) / 255.f;
        clears[0].color.float32[3] = 1.f;
    }
    clears[1].depthStencil = { 1.f, 0u };

    const uint32_t clearCount = pass.isComposite ? 0u : (pass.isMain ? 1u : 2u);
    VkRenderPassBeginInfo rpbi{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, rp, fb,
                                { { 0, 0 }, { static_cast<uint32_t>(pass.widthPx), static_cast<uint32_t>(pass.heightPx) } },
                                clearCount, clearCount > 0u ? clears : nullptr };
    vk.cmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport vp{ 0.f, 0.f, static_cast<float>(pass.widthPx), static_cast<float>(pass.heightPx), 0.f, 1.f };
    vk.cmdSetViewport(cmd, 0, 1, &vp);

    const float dipW = static_cast<float>(pass.widthPx) / scale_;
    const float dipH = static_cast<float>(pass.heightPx) / scale_;
    const float invHalfW = 2.f / std::max(dipW, 1e-4f);
    const float invHalfH = 2.f / std::max(dipH, 1e-4f);

    DynamicRingBuffer& vring = host_->vertexRing();
    VkPipeline boundPipe = VK_NULL_U64;
    const VkTex2D* boundTex = nullptr;

    auto bindPipe = [&](VkPipeline p) {
        if (boundPipe != p) {
            vk.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
            boundPipe = p;
        }
    };
    auto bindTex = [&](const VkTex2D* tex) {
        const VkTex2D* t = tex ? tex : &host_->whiteTex();
        if (boundTex != t && t->descSet != VK_NULL_U64) {
            vk.cmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &t->descSet, 0, nullptr);
            boundTex = t;
        }
    };

    for (const DrawCmd& dc : pass.cmds) {
        if (!dc.isPath) {
            const DrawQuadBatch& qb = dc.quad;
            if (qb.instances.empty()) continue;
            const std::size_t bytes = qb.instances.size() * sizeof(SdfInstance);
            DynamicRingBuffer::Slice slice = vring.allocate(bytes, 16);
            if (!slice.valid()) continue;
            std::memcpy(slice.cpuPtr, qb.instances.data(), bytes);

            VkPipeline p = pass.isComposite ? pipes.uberPremul1x
                         : (pass.isMain     ? (qb.destOut ? pipes.uberDestOut
                                                          : (qb.clearType ? pipes.glyphClearType : pipes.uberPremul))
                                            : (qb.destOut ? pipes.uberDestOutOffscreen : pipes.uberPremulOffscreen));
            bindPipe(p);
            bindTex(qb.tex);
            QuadPush qp{ invHalfW, invHalfH, 0.f, 0.f };
            vk.cmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(qp), &qp);
            vk.cmdSetScissor(cmd, 0, 1, &qb.scissor);
            vk.cmdBindVertexBuffers(cmd, 0, 1, &slice.buffer, &slice.offset);
            vk.cmdDraw(cmd, 4u, static_cast<uint32_t>(qb.instances.size()), 0u, 0u);
            continue;
        }

        const DrawPathCmd& pc = dc.path;
        if (pc.vertices.empty()) continue;
        const std::size_t vbytes = pc.vertices.size() * sizeof(Point);
        DynamicRingBuffer::Slice vslice = vring.allocate(vbytes, 8);
        if (!vslice.valid()) continue;
        std::memcpy(vslice.cpuPtr, pc.vertices.data(), vbytes);
        vk.cmdSetScissor(cmd, 0, 1, &pc.scissor);

        if (pc.mode == DrawPathCmd::Mode::SolidTris) {
            bindPipe(pc.destOut ? pipes.pathSolidDestOut : pipes.pathSolid);
            SolidPush sp{ invHalfW, invHalfH, 0.f, 0.f,
                          pc.model.m11, pc.model.m12, pc.model.m21, pc.model.m22,
                          pc.model.dx, pc.model.dy, 0.f, 0.f,
                          { pc.solidColor[0], pc.solidColor[1], pc.solidColor[2], pc.solidColor[3] },
                          { pc.clipRect[0], pc.clipRect[1], pc.clipRect[2], pc.clipRect[3] },
                          { pc.clipRadii[0], pc.clipRadii[1], pc.clipRadii[2], pc.clipRadii[3] } };
            vk.cmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(sp), &sp);
            vk.cmdBindVertexBuffers(cmd, 0, 1, &vslice.buffer, &vslice.offset);
            vk.cmdDraw(cmd, static_cast<uint32_t>(pc.vertices.size()), 1u, 0u, 0u);
            continue;
        }

        // FillFan: 两步 Stencil-then-Cover（按填充规则选择缠绕数/奇偶翻转写 Stencil -> Cover 四边形填充并清零 Stencil）
        DynamicRingBuffer::Slice islice = vring.allocate(sizeof(SdfInstance), 16);
        if (!islice.valid()) continue;
        std::memcpy(islice.cpuPtr, &pc.coverInst, sizeof(SdfInstance));

        bindPipe(pc.fillRule == FillRule::EvenOdd ? pipes.pathStencilEvenOdd : pipes.pathStencil);
        StencilPush stp{ invHalfW, invHalfH, 0.f, 0.f,
                         pc.model.m11, pc.model.m12, pc.model.m21, pc.model.m22,
                         pc.model.dx, pc.model.dy, 0.f, 0.f };
        vk.cmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(stp), &stp);
        vk.cmdBindVertexBuffers(cmd, 0, 1, &vslice.buffer, &vslice.offset);
        vk.cmdDraw(cmd, static_cast<uint32_t>(pc.vertices.size()), 1u, 0u, 0u);

        bindPipe(pc.destOut ? pipes.pathCoverDestOut : pipes.pathCover);
        bindTex(nullptr);
        QuadPush qp{ invHalfW, invHalfH, 0.f, 0.f };
        vk.cmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(qp), &qp);
        vk.cmdBindVertexBuffers(cmd, 0, 1, &islice.buffer, &islice.offset);
        vk.cmdDraw(cmd, 4u, 1u, 0u, 0u);
    }

    vk.cmdEndRenderPass(cmd);
    if (!pass.isMain && !pass.isComposite && pass.rt) {
        pass.rt->resolved.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
}

void CanvasVulkan::recordFrame(VkCommandBuffer cmd, VkFramebuffer mainFb, uint32_t widthPx, uint32_t heightPx,
                               Color clearColor) {
    flushPendingMainPaths();
    if (passes_.empty()) return;
    passes_[0].widthPx = static_cast<int>(widthPx);
    passes_[0].heightPx = static_cast<int>(heightPx);
    passes_[0].activeW = static_cast<int>(widthPx);
    passes_[0].activeH = static_cast<int>(heightPx);

    // 阶段 1：严格按拓扑序完成所有离屏 RenderPass（pushOpacity、多层圆角、704 图标烘焙/白缝）
    for (uint32_t idx : stage1Order_) {
        if (idx == 0 || idx >= passes_.size()) continue;
        PassRecord& p = passes_[idx];
        VkFramebuffer fb = p.isComposite ? p.compositeFb : (p.rt ? p.rt->fb : VK_NULL_U64);
        if (fb != VK_NULL_U64) recordSinglePass(cmd, p, fb, Color(0u));
    }

    // 阶段 2：唯一的主窗口 4x MSAA RenderPass，零打断一次完成全部 UI 绘制并 Resolve 上屏
    recordSinglePass(cmd, passes_[0], mainFb, clearColor);

    for (const PassRecord& p : passes_) {
        if (p.rt) p.rt->lastSubmitSeq = submitSeq_;
    }
    ++submitSeq_;
}

// ---- 桥接入口（vk_internal.h） ----

Canvas* createCanvasVk(VkHost* host, TextShaper* shaper, GlyphAtlasVk* atlas, float dpi, bool grayscaleText) {
    return new CanvasVulkan(host, shaper, atlas, dpi, grayscaleText);
}
void destroyCanvasVk(Canvas* canvas) { delete static_cast<CanvasVulkan*>(canvas); }
void resetCanvasVk(Canvas* canvas, float dpi, bool grayscaleText) {
    if (canvas) static_cast<CanvasVulkan*>(canvas)->resetState(dpi, grayscaleText);
}
void beginCanvasVkFrame(Canvas* canvas, int widthPx, int heightPx, float dpi, Color clearColor) {
    if (canvas) static_cast<CanvasVulkan*>(canvas)->beginFrame(widthPx, heightPx, dpi, clearColor);
}
void recordCanvasVkFrame(Canvas* canvas, VkCommandBuffer cmd, VkFramebuffer mainFb, uint32_t widthPx, uint32_t heightPx,
                         Color clearColor) {
    if (canvas) static_cast<CanvasVulkan*>(canvas)->recordFrame(cmd, mainFb, widthPx, heightPx, clearColor);
}
void trimCanvasVk(Canvas* canvas, bool aggressive) {
    if (canvas) static_cast<CanvasVulkan*>(canvas)->trim(aggressive);
}

}  // namespace el::vk
