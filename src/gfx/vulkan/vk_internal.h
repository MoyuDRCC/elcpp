// Vulkan 后端内部共享契约：管线、纹理包装、路径折线化、字形图集与图片存储入口。
#pragma once

#include "el/gfx/canvas.h"
#include "el/gfx/image.h"
#include "el/gfx/path.h"
#include "el/gfx/renderer.h"
#include "el/gfx/text_shaper.h"
#include "vk_memory.h"

#include <cstdint>
#include <vector>

namespace el::vk {

constexpr uint32_t kMaxFramesInFlight = 2u;

// ---- GPU 实例结构（严格对应 sdf_quad.vert location 0..13，共 224 字节） ----
struct SdfInstance {
    float bounds[4]{};      // x, y, w, h（直线时为 x0, y0, x1, y1）
    float xform0[4]{ 1.f, 0.f, 0.f, 1.f };  // m11, m12, m21, m22
    float xform1[4]{};      // dx, dy, kind, strokeWidth
    float radii[4]{};       // tl, tr, br, bl
    float color0[4]{};      // premul RGBA
    float color1[4]{};
    float color2[4]{};
    float color3[4]{};
    float gradPts[4]{};     // startX, startY, endX, endY
    float gradStops[4]{};   // p0, p1, p2, p3
    float uvRect[4]{};      // u0, v0, u1, v1
    float clipRect[4]{};    // 视口坐标系下圆角裁剪框（w <= 0 表示未启用）
    float clipRadii[4]{};   // tl, tr, br, bl
    float extra[4]{};       // dashLen, gapLen, stopCount, dpiScale
};
static_assert(sizeof(SdfInstance) == 14 * 16, "SdfInstance size mismatch with SPIR-V");

enum class SdfKind : int {
    FillRect = 0,
    StrokeRect = 1,
    Ellipse = 2,
    Textured = 3,
    MaskR8 = 4,
    MaskClearType = 5,
    Line = 6,
};

struct QuadPush {
    float invHalfW = 0.f;
    float invHalfH = 0.f;
    float _pad0 = 0.f;
    float _pad1 = 0.f;
};

struct StencilPush {
    float invHalfW = 0.f;
    float invHalfH = 0.f;
    float _pad0 = 0.f;
    float _pad1 = 0.f;
    float m11 = 1.f, m12 = 0.f, m21 = 0.f, m22 = 1.f;
    float dx = 0.f, dy = 0.f, _pad2 = 0.f, _pad3 = 0.f;
};

struct SolidPush {
    float invHalfW = 0.f;
    float invHalfH = 0.f;
    float _pad0 = 0.f;
    float _pad1 = 0.f;
    float m11 = 1.f, m12 = 0.f, m21 = 0.f, m22 = 1.f;
    float dx = 0.f, dy = 0.f, _pad2 = 0.f, _pad3 = 0.f;
    float color[4]{};
    float clipRect[4]{};
    float clipRadii[4]{};
};

// ---- 不可变纹理封装（Image / GlyphAtlas / Shadow / OpacityRT 共用） ----
struct VkTex2D {
    VkImage image = VK_NULL_U64;
    VkImageView view = VK_NULL_U64;
    MemoryBlock mem{};
    VkDescriptorSet descSet = VK_NULL_U64;
    VkDescriptorPool descPool = VK_NULL_U64;
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    int width = 0;
    int height = 0;
    uint32_t generation = 0;

    bool valid() const { return image != VK_NULL_U64 && view != VK_NULL_U64; }
};

struct PipelineSet {
    VkPipeline uberPremul = VK_NULL_U64;             // mainRenderPass_ (1x)
    VkPipeline uberDestOut = VK_NULL_U64;            // mainRenderPass_ (1x)
    VkPipeline glyphClearType = VK_NULL_U64;         // mainRenderPass_ (1x)
    VkPipeline uberPremul1x = VK_NULL_U64;           // compositeRenderPass_ (1x)
    VkPipeline uberPremulOffscreen = VK_NULL_U64;    // offscreenRenderPass_ (msaaSamples_)
    VkPipeline uberDestOutOffscreen = VK_NULL_U64;   // offscreenRenderPass_ (msaaSamples_)
    VkPipeline pathStencil = VK_NULL_U64;            // offscreenRenderPass_ (msaaSamples_)
    VkPipeline pathStencilEvenOdd = VK_NULL_U64;     // offscreenRenderPass_ (msaaSamples_, EvenOdd INVERT)
    VkPipeline pathCover = VK_NULL_U64;              // offscreenRenderPass_ (msaaSamples_)
    VkPipeline pathCoverDestOut = VK_NULL_U64;       // offscreenRenderPass_ (msaaSamples_)
    VkPipeline pathSolid = VK_NULL_U64;              // offscreenRenderPass_ (msaaSamples_)
    VkPipeline pathSolidDestOut = VK_NULL_U64;       // offscreenRenderPass_ (msaaSamples_)
};

// 阶段 1 上传请求（帧首统一录制 CopyBufferToImage + Barrier，避免打断 RenderPass）
struct UploadRegion {
    VkTex2D* tex = nullptr;
    int dstX = 0, dstY = 0;
    int width = 0, height = 0;
    VkDeviceSize stagingOffset = 0;
    bool subRegion = false;  // false = 整图转成 TRANSFER_DST 再转 SHADER_READ_ONLY
};

// 设备持有与公共工具（由 RendererVulkan 实现）
class VkHost {
public:
    virtual ~VkHost() = default;
    virtual const VkDispatch& vk() const = 0;
    virtual VkInstance instance() const = 0;
    virtual VkDevice device() const = 0;
    virtual VkPhysicalDevice physicalDevice() const = 0;
    virtual VkQueue queue() const = 0;
    virtual uint32_t queueFamily() const = 0;
    virtual VkAllocator& allocator() = 0;
    virtual VkDescriptorSetLayout texLayout() const = 0;
    virtual VkPipelineLayout pipelineLayout() const = 0;
    virtual VkSampler linearSampler() const = 0;
    virtual VkSampler nearestSampler() const = 0;
    virtual const PipelineSet& pipelines() const = 0;
    virtual VkRenderPass offscreenRenderPass() const = 0;
    virtual VkRenderPass compositeRenderPass() const = 0;
    virtual VkRenderPass mainRenderPass() const = 0;
    virtual VkFormat colorFormat() const = 0;
    virtual VkFormat stencilFormat() const = 0;
    virtual VkFlags msaaSamples() const = 0;
    virtual bool supportsDualSrcBlend() const = 0;
    virtual const VkTex2D& whiteTex() const = 0;

    virtual bool createTexture2D(VkTex2D& out, int w, int h, VkFormat fmt, VkFlags extraUsage, bool nearest = false) = 0;
    virtual void destroyTexture2D(VkTex2D& tex) = 0;
    virtual void queueTextureUpload(VkTex2D* tex, int x, int y, int w, int h, const void* data, std::size_t bytes,
                                    bool subRegion) = 0;
    virtual void flushImmediateUploads() = 0;  // 仅当跨阶段即时采样或资源初始化时调用
    virtual void setActiveFrameRings(DynamicRingBuffer* upload, DynamicRingBuffer* vertex) = 0;
    virtual DynamicRingBuffer& uploadRing() = 0;
    virtual DynamicRingBuffer& vertexRing() = 0;
};

// ---- 路径折线化（path_tess_vk.cpp） ----
struct TessPoly {
    std::vector<Point> pts;
    bool closed = false;
};

struct FlattenedPath {
    std::vector<Point> fanVertices;  // Stencil-then-Cover 三角扇顶点
    Rect bounds{};                   // 局部坐标系包围盒
};

void flattenPathPolys(const Path& path, float tolDip, std::vector<TessPoly>& outPolys, Rect* outBounds = nullptr);
FlattenedPath buildFillFan(const std::vector<TessPoly>& polys, Rect bounds);
std::vector<Point> widenStrokePolys(const std::vector<TessPoly>& polys, float strokeWidth, float tolDip);
std::vector<Point> widenDashedPolys(const std::vector<TessPoly>& polys, float strokeWidth, float dashLen, float gapLen,
                                    float tolDip);
float measurePolyLength(const std::vector<TessPoly>& polys);
std::vector<Point> widenStrokePrefix(const std::vector<TessPoly>& polys, float strokeWidth, float maxLen, float tolDip);

// ---- 字形图集与文本整形（glyph_atlas_vk.cpp / text_shaper_vk_*.cpp） ----
class GlyphAtlasVk;
GlyphAtlasVk* createGlyphAtlasVk(VkHost* host);
void destroyGlyphAtlasVk(GlyphAtlasVk* atlas);
void beginGlyphAtlasFrame(GlyphAtlasVk* atlas);
void trimGlyphAtlasVk(GlyphAtlasVk* atlas, bool aggressive);

TextShaper* createTextShaperVk(float dpi, GlyphAtlasVk* atlas);
void setShaperVkDpi(TextShaper* shaper, float dpi);
void setShaperVkGrayscale(TextShaper* shaper, bool grayscale);

struct GlyphDrawCmd {
    const VkTex2D* tex = nullptr;
    Rect dstDip{};
    Rect uv{};
    Color color{};
    bool isColor = false;
    bool isClearType = false;
};

void collectTextDraws(TextShaper* shaper, const TextLayout& layout, Point originDip, Color color,
                      bool allowClearType, float dpiScale, std::vector<GlyphDrawCmd>& outDraws);

// ---- 图片存储（image_store_vk.cpp） ----
ImageStore* createImageStoreVk(VkHost* host);
void destroyImageStoreVk(ImageStore* store);
const VkTex2D* resolveImageTexVk(const ImageRef& ref);

// ---- 画布（canvas_vk.cpp） ----
Canvas* createCanvasVk(VkHost* host, TextShaper* shaper, GlyphAtlasVk* atlas, float dpi, bool grayscaleText);
void destroyCanvasVk(Canvas* canvas);
void resetCanvasVk(Canvas* canvas, float dpi, bool grayscaleText);
void beginCanvasVkFrame(Canvas* canvas, int widthPx, int heightPx, float dpi, Color clearColor);
void recordCanvasVkFrame(Canvas* canvas, VkCommandBuffer cmd, VkFramebuffer mainFb, uint32_t widthPx, uint32_t heightPx,
                         Color clearColor);
void trimCanvasVk(Canvas* canvas, bool aggressive);

// ---- Canvas 内部 Pass 发射桥（供 icons_vk.cpp 使用） ----
struct VkIconPassHost {
    virtual ~VkIconPassHost() = default;
    virtual VkHost* host() = 0;
    virtual float dpiScale() const = 0;
    virtual uint32_t beginRtPass(int wPx, int hPx, const VkTex2D** outTex) = 0;
    virtual void endRtPass(uint32_t passIdx) = 0;
    virtual void emitPathFill(uint32_t passIdx, const FlattenedPath& flat, const Mat3x2& xform, Color color, bool destOut) = 0;
    virtual void emitPathTriangles(uint32_t passIdx, const std::vector<Point>& tris, const Mat3x2& xform, Color color, bool destOut) = 0;
    virtual void emitQuadToPass(uint32_t passIdx, const VkTex2D* tex, const Rect& dstDip, const Rect& uv, Color tint,
                                const Mat3x2& xform, bool destOut) = 0;
    virtual void emitTextured(const VkTex2D* tex, const Rect& dstDip, const Rect& uv, Color tint, const Mat3x2& localXform) = 0;
    virtual void emitFallbackRect(const Rect& dstDip, Color color) = 0;
    virtual void queueCompositeOnTex(VkTex2D* dstTex, VkFramebuffer dstFb, int wPx, int hPx,
                                     const VkTex2D* srcTex, const Rect& dstRectPx, const Rect& uv) = 0;
    virtual void retireFramebuffer(VkFramebuffer fb) = 0;
};

class IconCacheVk {
public:
    virtual ~IconCacheVk() = default;
    virtual void clear() = 0;
};
IconCacheVk* createIconCacheVk(VkIconPassHost* canvasHost);
void destroyIconCacheVk(IconCacheVk* cache);
void clearIconCacheVk(IconCacheVk* cache);
void beginIconCacheFrameVk(IconCacheVk* cache);
void drawSvgVk(IconCacheVk* cache, const SvgRef& svg, const Rect& dst, Color color, bool snapOrigin);

// ---- 颜色工具 ----
inline void premulRgba(Color c, float out[4]) {
    const float a = static_cast<float>(c.a()) / 255.f;
    out[0] = (static_cast<float>(c.r()) / 255.f) * a;
    out[1] = (static_cast<float>(c.g()) / 255.f) * a;
    out[2] = (static_cast<float>(c.b()) / 255.f) * a;
    out[3] = a;
}

}  // namespace el::vk
