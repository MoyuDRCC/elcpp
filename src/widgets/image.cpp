// 图片：fit 适配、懒加载、失败兜底与预览入口（等价 el-image）。
// 组合期只读原始尺寸，位图在绘制期按显示尺寸获取，句柄始终来自当前帧；
// 查看器在 image_viewer.cpp，这里只借用它的状态类型与入口（image_viewer.h）。
#include "el/widgets/image.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/gif_decoder.h"
#include "el/gfx/image.h"
#include "el/gfx/svg_doc.h"
#include "el/widgets/interaction.h"
#include "image_viewer.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <memory>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

// 主题表没有对应条目的细节尺寸（17 §15），集中在这里避免散落裸数字
constexpr float kPlaceholderIconRatio = 0.38f;  // 占位图标边长 = 节点短边 × 该比例
constexpr float kPlaceholderIconMin = 12.f;
constexpr float kPlaceholderIconMax = 32.f;
constexpr float kOverlayIconRatio = 0.30f;      // 悬停遮罩上的眼睛图标
constexpr float kPreviewMaskAlpha = 0.34f;      // 可预览时的悬停遮罩

// ---------------- 图像摆放 ----------------

struct ImageFrame {
    Rect dst;  // 位图在窗口中的绘制矩形
    Rect src;  // 位图内的源像素矩形；空表示整图
};

Rect centeredRect(const Rect& box, float w, float h) {
    return { box.x + (box.w - w) * 0.5f, box.y + (box.h - h) * 0.5f, w, h };
}

// fit 只决定 dst 与 src：Cover 用源矩形裁掉溢出部分，其余等比缩放或按原尺寸居中
ImageFrame fitImage(const Rect& box, float pw, float ph, ImageFit fit) {
    switch (fit) {
        case ImageFit::None:
            return { centeredRect(box, pw, ph), {} };
        case ImageFit::ScaleDown:
            // 原图比内容区小时等同 None，否则退化为 Contain
            if (pw <= box.w && ph <= box.h) return { centeredRect(box, pw, ph), {} };
            [[fallthrough]];
        case ImageFit::Contain: {
            const float k = std::min(box.w / pw, box.h / ph);
            return { centeredRect(box, pw * k, ph * k), {} };
        }
        case ImageFit::Cover: {
            // 等比铺满后取居中的可见像素窗口，让源矩形与内容矩形比例一致
            const float k = std::max(box.w / pw, box.h / ph);
            const float w = box.w / k, h = box.h / k;
            return { box, { (pw - w) * 0.5f, (ph - h) * 0.5f, w, h } };
        }
        default:
            return { box, {} };  // Fill：拉伸到内容矩形
    }
}

// 源矩形：图像被内容框裁掉时（fit None 等）只画看得见的那一段，解码也只按它申请
Rect sourceRect(const ImageFrame& frame, const Rect& box, float pw, float ph) {
    const Rect src = frame.src.empty() ? Rect{ 0.f, 0.f, pw, ph } : frame.src;
    const Rect view = frame.dst.intersect(box);
    if (view.empty()) return src;
    // dst 与 src 一一对应：交集按比例换回原始像素坐标
    const float sx = src.w / frame.dst.w;
    const float sy = src.h / frame.dst.h;
    return { src.x + (view.x - frame.dst.x) * sx, src.y + (view.y - frame.dst.y) * sy, view.w * sx, view.h * sy };
}

// 源矩形正好覆盖整张位图：这种情形不给源矩形，免去浮点取整带来的边缘误差
bool coversBitmap(const Rect& src, const ImageInfo& info) {
    return src.x <= 1.f && src.y <= 1.f && src.w >= info.decodedWidth - 1.f && src.h >= info.decodedHeight - 1.f;
}

bool hasExtCi(const std::wstring& path, const wchar_t* ext) {
    const size_t elen = std::wcslen(ext);
    if (path.size() < elen) return false;
    const size_t start = path.size() - elen;
    for (size_t i = 0; i < elen; ++i) {
        if (std::towlower(path[start + i]) != std::towlower(ext[i])) return false;
    }
    return true;
}

// 内联缩放平移 & SVG / GIF 缓存态（零重组更新）
struct ImageMediaCache {
    // 静态 SVG 缓存（使用哈希 + 长度校验替代每帧整串拷贝，避免大内联 SVG 堆分配）
    std::wstring svgPathKey;
    uint64_t svgContentHash = 0;
    size_t svgContentLen = 0;
    std::shared_ptr<SvgDocument> svgDoc;
    bool svgAttempted = false;

    // 多帧 GIF 缓存
    std::wstring gifPathKey;
    GifAnimation gif;
    bool gifAttempted = false;
    size_t gifFrame = 0;
    double gifLastMs = 0.0;
    ImageHandle gifHandle{};
    size_t gifUploadedFrame = static_cast<size_t>(-1);

    // 内联缩放与平移（interactive=true 时生效）
    float zoom = 1.f;
    float panX = 0.f;
    float panY = 0.f;
    bool dragging = false;
    Point dragStart{};
    float panStartX = 0.f;
    float panStartY = 0.f;
    double lastClickMs = 0.0;

    void releaseGifHandle() {
        if (gifHandle.valid()) {
            if (ImageStore* s = imagesOrNull()) s->release(gifHandle);
            gifHandle = {};
        }
        gifUploadedFrame = static_cast<size_t>(-1);
    }

    ~ImageMediaCache() { releaseGifHandle(); }
};

uint64_t fnv64Bytes(std::string_view sv) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : sv) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

// ---------------- Image ----------------

// 一次性通知：记住已解析的 src 与是否已回调，src 变化时归零
struct ImageStatus {
    std::wstring src;
    int notified = 0;  // 0 未通知 / 1 已 onLoad / 2 已 onError
};

struct ImageVisual : VisualBase {
    std::wstring path;
    ImageHandle handle;  // 内存位图（EX-2）：有效时优先于 path
    ImageInfo info;      // 组合期只读到原始尺寸：位图在绘制期按显示尺寸取
    FontSpec font;
    ImageFit fit = ImageFit::Fill;
    bool lazy = false;
    bool previewable = false;
    bool interactive = false;
    bool animatedGif = true;
    Color svgCurrentColor{ 0u };
    std::shared_ptr<ImageMediaCache> media;
    std::wstring errorText;
    bool slotPlaceholder = false;  // 调用方给了占位插槽：不再画内置 image 图标
    bool slotError = false;        // 调用方给了失败插槽：不再画内置提示
    Color boxBg;
    Color placeholderFg;
    Color errorFg;
    Color maskColor;
    Color overlayFg;
    float radius = 0.f;
    State<bool> visible;  // 懒加载：绘制期首次进入窗口可视区时置位
};

Size measureImageNode(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const ImageVisual*>(raw);
    if (v.media && v.media->svgDoc && v.media->svgDoc->valid()) {
        return { v.media->svgDoc->width, v.media->svgDoc->height };
    }
    // 内存位图的尺寸随句柄给出，创建即已知
    if (v.handle.valid()) return { v.handle.width, v.handle.height };
    // 尺寸读到就有首选尺寸，不必等解码；懒加载还没进入视口时由调用方用 Modifier 定尺寸
    if (v.info.ready) return { v.info.width, v.info.height };
    return { 0.f, 0.f };
}

void drawImagePlaceholder(Canvas& c, const ImageVisual& v) {
    const float side = std::clamp(std::min(v.content.w, v.content.h) * kPlaceholderIconRatio, kPlaceholderIconMin,
                                  kPlaceholderIconMax);
    c.drawSvg(SvgRef{ L"image" }, centeredRect(v.content, side, side), v.placeholderFg);
}

void drawImageError(Canvas& c, const ImageVisual& v) {
    const float iconSide = std::clamp(std::min(v.content.w, v.content.h) * 0.28f, 14.f, 26.f);
    const float lineH = v.font.lineHeight > 0.f ? v.font.lineHeight : v.font.size;
    const wchar_t* warning = Tok::text(Tk::kIconWarning).c_str();
    if (v.content.h < iconSide + lineH + 12.f || v.content.w < 48.f) {
        c.drawSvg(SvgRef{ warning }, centeredRect(v.content, iconSide, iconSide), v.errorFg);
        return;
    }
    const float top = v.content.y + (v.content.h - iconSide - 4.f - lineH) * 0.5f;
    c.drawSvg(SvgRef{ warning }, centeredRect(Rect{ v.content.x, top, v.content.w, iconSide }, iconSide, iconSide),
              v.errorFg);
    paintText(c, v.errorText, v.font,
              Rect{ v.content.x + 4.f, top + iconSide + 4.f, std::max(0.f, v.content.w - 8.f), lineH }, v.errorFg,
              Align::Center, false, true);
}

void drawImageNode(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ImageVisual*>(raw);
    const Rect box = v.content;
    if (box.empty()) return;
    ImageStore* store = imagesOrNull();

    const bool hasTransform =
        v.interactive && v.media && (std::fabs(v.media->zoom - 1.f) > 0.001f ||
                                     std::fabs(v.media->panX) > 0.5f || std::fabs(v.media->panY) > 0.5f);
    auto pushViewXform = [&] {
        if (!hasTransform) return;
        const Point center{ box.x + box.w * 0.5f, box.y + box.h * 0.5f };
        const Mat3x2 mat = Mat3x2::scaleAbout(v.media->zoom, v.media->zoom, center) *
                           Mat3x2::translate(v.media->panX, v.media->panY);
        c.pushTransform(mat);
    };

    // 0. 静态 SVG 矢量文档（支持 inline svgContent 或 .svg 文件，高 DPI 下始终锐利无锯齿）
    if (v.media && v.media->svgDoc && v.media->svgDoc->valid()) {
        if (v.boxBg.a() > 0) c.fillRoundRect(box, v.radius, v.boxBg);
        if (v.radius > 0.f) c.pushRoundRectClip(box, v.radius);
        else c.pushClip(box);
        pushViewXform();
        const ImageFrame frame = fitImage(box, v.media->svgDoc->width, v.media->svgDoc->height, v.fit);
        v.media->svgDoc->paint(c, frame.dst, v.svgCurrentColor, v.fit != ImageFit::Fill);
        if (hasTransform) c.popTransform();
        c.popClip();
        return;
    }

    // 1. 多帧 GIF 动画（零重组定时推帧，仅在绘制可见时驱动）
    if (v.animatedGif && v.media && v.media->gif.animated() && store != nullptr) {
        auto& mc = *v.media;
        const double now = animationNowMs();
        if (mc.gifLastMs <= 0.0) mc.gifLastMs = now;
        const int curDelay = mc.gif.frames[mc.gifFrame].delayMs;
        if (now - mc.gifLastMs >= static_cast<double>(curDelay)) {
            mc.gifFrame = (mc.gifFrame + 1) % mc.gif.frames.size();
            mc.gifLastMs = now;
        }
        if (mc.gifUploadedFrame != mc.gifFrame || !mc.gifHandle.valid()) {
            mc.releaseGifHandle();
            const auto& f = mc.gif.frames[mc.gifFrame];
            mc.gifHandle = store->createRgba(mc.gif.width, mc.gif.height, mc.gif.width * 4, f.rgba.data());
            mc.gifUploadedFrame = mc.gifFrame;
        }
        if (v.boxBg.a() > 0) c.fillRoundRect(box, v.radius, v.boxBg);
        if (v.radius > 0.f) c.pushRoundRectClip(box, v.radius);
        else c.pushClip(box);
        pushViewXform();
        const ImageFrame frame = fitImage(box, static_cast<float>(mc.gif.width), static_cast<float>(mc.gif.height), v.fit);
        const ImageRef bmp = store->acquireHandle(mc.gifHandle);
        if (bmp.valid()) c.drawImage(bmp, frame.dst, frame.src, 1.f);
        if (hasTransform) c.popTransform();
        c.popClip();
        scheduleRedrawTick(static_cast<double>(std::max(16, mc.gif.frames[mc.gifFrame].delayMs)));
        return;
    }

    // 内存位图（EX-2）：尺寸随句柄给出，不走懒加载与路径解码；句柄失效（已释放）时留占位块
    if (v.handle.valid()) {
        if (v.boxBg.a() > 0) c.fillRoundRect(box, v.radius, v.boxBg);
        if (store == nullptr) return;
        const ImageFrame frame = fitImage(box, v.handle.width, v.handle.height, v.fit);
        const ImageRef bitmap = store->acquireHandle(v.handle);
        if (v.radius > 0.f) c.pushRoundRectClip(box, v.radius);
        else c.pushClip(box);
        pushViewXform();
        if (bitmap.valid()) c.drawImage(bitmap, frame.dst, frame.src, 1.f);
        if (hasTransform) c.popTransform();
        c.popClip();
        return;
    }

    // 懒加载：首次与窗口可视区相交才取尺寸与位图，之后按普通图片处理
    bool active = !v.lazy || v.visible.peek();
    if (!active) {
        const Size win = currentWindow()->size();
        if (!box.intersect(Rect{ 0.f, 0.f, win.w, win.h }).empty()) {
            v.visible.set(true);
            active = true;
            window().requestFrame();  // 与视口相交的那一帧要按就绪态重组一次
        }
    }

    if (v.boxBg.a() > 0) c.fillRoundRect(box, v.radius, v.boxBg);
    if (!active || store == nullptr) {
        if (!v.slotPlaceholder) drawImagePlaceholder(c, v);
        return;
    }

    // 尺寸在组合期已读；懒加载的第一帧就在这里补上
    const ImageInfo info = v.info.ready || v.info.failed ? v.info : store->info(v.path);
    if (info.failed) {
        if (!v.slotError) drawImageError(c, v);
        return;
    }
    if (!info.ready || info.width <= 0.f || info.height <= 0.f) {
        if (!v.slotPlaceholder) drawImagePlaceholder(c, v);
        return;
    }

    // fit 用原始尺寸算摆放与源矩形；位图按屏上可见尺寸申请（更大的位图缩小绘制同样清晰）
    const ImageFrame frame = fitImage(box, info.width, info.height, v.fit);
    const Rect src = sourceRect(frame, box, info.width, info.height);
    const Rect view = frame.dst.intersect(box);
    const float px = std::max(1.f, c.dpiScale());  // 位图像素与 DIP 1:1，高 DPI 按缩放比多解一点
    // 可见区与源区之比就是需要的 位图 / 原图 比例
    const float k = std::max(view.w * px / src.w, view.h * px / src.h);
    const ImageRef bitmap = store->acquire(v.path, ImageRequest{ info.width * k, info.height * k });

    if (v.radius > 0.f) c.pushRoundRectClip(box, v.radius);
    else c.pushClip(box);
    pushViewXform();
    if (bitmap.valid()) {
        // 位图可能比请求的更大（复用了更清晰的那张）或更小（单边封顶）：按实际比例换算源矩形
        const ImageInfo now = store->info(v.path);
        const float bx = now.width > 0.f ? now.decodedWidth / now.width : 1.f;
        const float by = now.height > 0.f ? now.decodedHeight / now.height : 1.f;
        const Rect srcPx{ src.x * bx, src.y * by, src.w * bx, src.h * by };
        c.drawImage(bitmap, frame.dst, coversBitmap(srcPx, now) ? Rect{} : srcPx, 1.f);
    }
    if (hasTransform) c.popTransform();
    c.popClip();

    // 可预览：悬停时按 hoverT 平滑淡入遮罩与居中眼睛图标
    if (v.previewable && v.hoverT > 0.01f) {
        const float maskAlpha = (static_cast<float>(v.maskColor.a()) / 255.f) * v.hoverT;
        c.fillRoundRect(box, v.radius, v.maskColor.withAlpha(maskAlpha));
        const float side = std::clamp(std::min(box.w, box.h) * kOverlayIconRatio, 14.f, 28.f);
        c.drawSvg(SvgRef{ L"eye" }, centeredRect(box, side, side), v.overlayFg.withAlpha(v.hoverT));
    }
}

}  // namespace

void Image(const ImageProps& props, Modifier m) {
    const std::wstring path(props.src);
    auto status = UseState(ImageStatus{});
    auto visible = UseState(false);
    auto open = UseState(false);
    auto view = UseState(detail::ViewerState{});
    auto media = UseMemo<std::shared_ptr<ImageMediaCache>>(1, [] {
        return std::make_shared<ImageMediaCache>();
    });

    // src 变化：懒加载与一次性通知都重新开始
    ImageStatus st = status.get();
    if (st.src != path) {
        st = ImageStatus{ path, 0 };
        status.set(st);
        visible.set(false);
        media->zoom = 1.f;
        media->panX = 0.f;
        media->panY = 0.f;
    }

    const bool shouldLoadPath = (!props.lazy || visible.get());

    // 静态 SVG 解析（优先 inline svgContent，其次已进入视口的本地 .svg 文件）
    bool isSvg = false;
    if (!props.svgContent.empty()) {
        isSvg = true;
        const uint64_t h = fnv64Bytes(props.svgContent);
        if (media->svgContentHash != h || media->svgContentLen != props.svgContent.size() || !media->svgAttempted ||
            !media->svgPathKey.empty()) {
            media->svgContentHash = h;
            media->svgContentLen = props.svgContent.size();
            media->svgPathKey.clear();
            media->svgAttempted = true;
            auto doc = std::make_shared<SvgDocument>();
            if (SvgDocument::parse(props.svgContent, doc.get())) media->svgDoc = std::move(doc);
            else media->svgDoc.reset();
        }
    } else if (!path.empty() && hasExtCi(path, L".svg")) {
        isSvg = true;
        if (shouldLoadPath && (media->svgPathKey != path || !media->svgAttempted)) {
            media->svgPathKey = path;
            media->svgContentHash = 0;
            media->svgContentLen = 0;
            media->svgAttempted = true;
            auto doc = std::make_shared<SvgDocument>();
            if (SvgDocument::loadFile(path, doc.get())) media->svgDoc = std::move(doc);
            else media->svgDoc.reset();
        }
    } else {
        media->svgDoc.reset();
        media->svgPathKey.clear();
        media->svgContentHash = 0;
        media->svgContentLen = 0;
        media->svgAttempted = false;
    }

    // 多帧 GIF 探测（遵循懒加载门控，单帧 GIF 预扫描即跳过 LZW 解码，交由常规 ImageStore 处理）
    if (!isSvg && props.animatedGif && !path.empty() && hasExtCi(path, L".gif")) {
        if (shouldLoadPath && (media->gifPathKey != path || !media->gifAttempted)) {
            media->gifPathKey = path;
            media->gifAttempted = true;
            media->releaseGifHandle();
            media->gif = GifAnimation{};
            media->gifFrame = 0;
            media->gifLastMs = 0.0;
            if (!decodeGifFile(path, &media->gif, true) || !media->gif.animated()) {
                media->gif = GifAnimation{};
            }
        }
    } else if (media->gifAttempted) {
        media->releaseGifHandle();
        media->gif = GifAnimation{};
        media->gifPathKey.clear();
        media->gifAttempted = false;
    }

    // 组合期只读原始尺寸（懒加载进入视口前连尺寸都不读）
    ImageInfo info;
    if (isSvg) {
        if (media->svgDoc && media->svgDoc->valid()) {
            info.width = media->svgDoc->width;
            info.height = media->svgDoc->height;
            info.ready = true;
        } else if (media->svgAttempted) {
            info.failed = true;
        }
    } else if (media->gif.valid()) {
        info.width = static_cast<float>(media->gif.width);
        info.height = static_cast<float>(media->gif.height);
        info.ready = true;
    } else {
        ImageStore* store = imagesOrNull();
        if (store && !path.empty() && shouldLoadPath) info = store->info(path);
    }
    // onLoad / onError 每次 src 变化后只触发一次
    const int notify = info.ready ? 1 : (info.failed ? 2 : 0);
    if (notify != 0 && st.notified == 0) {
        st.notified = notify;
        status.set(st);
        if (notify == 1) {
            if (props.onLoad) props.onLoad();
        } else if (props.onError) {
            props.onError();
        }
        window().requestFrame();
    }

    const bool previewable = props.previewList != nullptr && !props.previewList->empty();
    auto vis = std::make_shared<ImageVisual>();
    vis->path = path;
    vis->handle = props.handle;
    vis->info = info;
    vis->fit = props.fit;
    vis->lazy = props.lazy;
    vis->previewable = previewable;
    vis->interactive = props.interactive;
    vis->animatedGif = props.animatedGif;
    vis->svgCurrentColor =
        props.svgCurrentColor.a() > 0 ? props.svgCurrentColor : Tok::color(Tk::kColorTextPrimary);
    vis->media = media;
    vis->errorText = std::wstring(props.errorText);
    vis->slotPlaceholder = props.placeholder != nullptr;
    vis->slotError = props.errorSlot != nullptr;
    vis->font = Tok::font(Tk::kFontBase);
    vis->font.size = Tok::number(Tk::kFontSizeXs);
    vis->font.lineHeight = 0.f;
    vis->boxBg = (m.set & kModBackground) ? m.bg : Tok::color(Tk::kColorBgHover);
    vis->placeholderFg = Tok::color(Tk::kColorTextPlaceholder);
    vis->errorFg = Tok::color(Tk::kColorTextSecondary);
    vis->maskColor = Tok::color(Tk::kColorMask).withAlpha(kPreviewMaskAlpha);
    vis->overlayFg = Tok::color(Tk::kColorTextOnPrimary);
    vis->radius = (m.set & kModRadius) ? m.corner : 0.f;
    vis->visible = visible;

    // 占位 / 失败插槽：只在对应状态出现，句柄图片与已解码的图片不叠内容
    Slot overlay;
    if (!props.handle.valid()) {
        if (info.failed && props.errorSlot) overlay = props.errorSlot;
        else if (!info.ready && props.placeholder) overlay = props.placeholder;
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Image;
    spec.visual = vis;
    spec.measure = measureImageNode;
    spec.draw = drawImageNode;
    spec.interactionPaint = previewable ? InteractionPaintPolicy::Animated : InteractionPaintPolicy::None;
    spec.focusable = previewable;
    // 无障碍：图片是一段分组，用 alt 作名称（19 §2）；Emit 时才拷贝，语义对象要活到函数结束
    Semantics sem;
    if (!props.alt.empty()) {
        sem.role = Role::Group;
        sem.label = std::wstring(props.alt);
        spec.semantics = &sem;
    }
    if (overlay) {
        // 插槽内容居中叠放：仅在调用方未显式指定时补默认对齐
        spec.layout = LayoutKind::Stack;
        if (!(m.set & kModAlign)) m.alignItems(Align::Center);
        if (!(m.set & kModJustify)) m.justifyContent(Justify::Center);
    }
    if (previewable) {
        const std::vector<std::wstring>* urls = props.previewList;
        const std::size_t initialIndex = props.initialIndex;
        const float zoomRate = props.zoomRate;
        const float minScale = props.minScale;
        const float maxScale = props.maxScale;
        const bool infinite = props.infinite;
        EventFn keys = [open, view, urls, zoomRate, minScale, maxScale, infinite](Event& e) -> bool {
            // 点击图片时焦点落在图片节点上，打开后键盘操作从这里转给查看器
            if (e.type != EventType::KeyDown || !open.peek()) return false;
            detail::ViewerOps ops;
            ops.state = view;
            ops.urls = urls;
            ops.infinite = infinite;
            ops.zoomRate = zoomRate;
            ops.minScale = minScale;
            ops.maxScale = maxScale;
            return detail::viewerKey(ops, e);
        };
        EventFn openViewer = makeClickHandler([open, view, urls, initialIndex, zoomRate, minScale, maxScale,
                                               infinite, onShow = props.onPreviewShow] {
            if (urls == nullptr || urls->empty()) return;
            // 每次打开都从 initialIndex 与适配缩放开始
            detail::ViewerOps ops;
            ops.state = view;
            ops.urls = urls;
            ops.infinite = infinite;
            ops.zoomRate = zoomRate;
            ops.minScale = minScale;
            ops.maxScale = maxScale;
            detail::viewerGoTo(ops, std::min(initialIndex, urls->size() - 1));
            open.set(true);
            if (onShow) onShow();
        });
        spec.onEvent = [keys, openViewer](Event& e) -> bool {
            if (keys(e)) return true;
            return openViewer(e);
        };
        if (!(m.set & kModCursor)) m.cursorShape(CursorShape::Hand);
    }
    if (props.interactive) {
        EventFn prev = std::move(spec.onEvent);
        const float minS = props.minScale;
        const float maxS = props.maxScale;
        const float rate = props.zoomRate;
        spec.onEvent = [media, prev = std::move(prev), minS, maxS, rate](Event& e) -> bool {
            if (e.type == EventType::Wheel) {
                const float factor = e.wheel > 0.f ? rate : (1.f / std::max(1.01f, rate));
                media->zoom = std::clamp(media->zoom * factor, minS, maxS);
                if (std::fabs(media->zoom - 1.f) < 0.02f) {
                    media->zoom = 1.f;
                    media->panX = 0.f;
                    media->panY = 0.f;
                }
                requestRedraw();
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerDown && e.button == 0) {
                const double now = animationNowMs();
                if (now - media->lastClickMs < 320.0) {
                    media->zoom = 1.f;
                    media->panX = 0.f;
                    media->panY = 0.f;
                    media->dragging = false;
                    media->lastClickMs = 0.0;
                    requestRedraw();
                    e.stop();
                    return true;
                }
                media->lastClickMs = now;
                media->dragging = true;
                media->dragStart = e.windowPos;
                media->panStartX = media->panX;
                media->panStartY = media->panY;
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerMove && media->dragging) {
                // Mat3x2::scaleAbout(...) * Mat3x2::translate(panX, panY) 在行向量约定下平移项处于屏幕像素空间
                media->panX = media->panStartX + (e.windowPos.x - media->dragStart.x);
                media->panY = media->panStartY + (e.windowPos.y - media->dragStart.y);
                requestRedraw();
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerUp && e.button == 0 && media->dragging) {
                media->dragging = false;
                e.stop();
                return true;
            }
            return prev ? prev(e) : false;
        };
        if (!(m.set & kModCursor)) m.cursorShape(CursorShape::Move);
    }
    Emit(spec, std::move(m), std::move(overlay));

    ImageViewerProps viewer;
    viewer.urls = props.previewList;
    viewer.initialIndex = props.initialIndex;
    viewer.open = open.get();
    viewer.hideOnClickModal = props.hideOnClickModal;
    viewer.closeOnPressEscape = props.closeOnPressEscape;
    viewer.showProgress = props.showProgress;
    viewer.infinite = props.infinite;
    viewer.showZoomTools = props.showZoomTools;
    viewer.showRotateTools = props.showRotateTools;
    viewer.showSwitch = props.showSwitch;
    viewer.zoomRate = props.zoomRate;
    viewer.minScale = props.minScale;
    viewer.maxScale = props.maxScale;
    viewer.onClose = [open, onClose = props.onPreviewClose] {
        open.set(false);
        if (onClose) onClose();
    };
    detail::emitViewer(viewer, view);
}

}  // namespace el::ui
