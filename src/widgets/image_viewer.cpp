// 图片查看器：全窗遮罩 + 缩放 / 旋转 / 多图切换 / 拖动平移（等价 el-image-viewer）。
// 与 Image 组件分开：查看器是覆盖层，有自己的几何与事件；私有契约见 image_viewer.h。
#include "image_viewer.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/image.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

// 查看器细节尺寸（17 §15）：集中在这里，避免散落裸数字
constexpr float kViewerMaskAlpha = 0.88f;   // 全窗遮罩
constexpr float kViewerBarHeight = 44.f;    // 底部工具栏高度
constexpr float kViewerButtonSize = 32.f;   // 工具栏图标按钮边长
constexpr float kViewerButtonGap = 4.f;
constexpr float kViewerDividerGap = 12.f;   // 分组分隔线占的额外间距
constexpr float kViewerBarPadding = 8.f;
constexpr float kViewerIconSize = 18.f;
constexpr float kViewerNavSize = 40.f;      // 左右切换按钮边长
constexpr float kViewerCloseSize = 34.f;
constexpr float kViewerEdge = 20.f;         // 工具条与按钮到窗口边缘的留白
constexpr float kProgressHeight = 22.f;     // 进度文字独占的一条高度
constexpr float kMinScaleGuard = 0.01f;
constexpr float kPi = 3.14159265f;
constexpr int kVkPlus = Key::kPlus;
constexpr int kVkMinus = Key::kMinus;
constexpr int kVkR = Key::kR;

// 热区编号：工具栏按钮按顺序递增，命中与绘制共用一套编号
enum ViewerHot : int {
    kHotNone = -1,
    kHotClose = 0,
    kHotPrev,
    kHotNext,
    kHotZoomOut,
    kHotZoomIn,
    kHotReset,
    kHotRotateLeft,
    kHotRotateRight,
};

constexpr int kViewerMaxButtons = 5;  // 缩放组 3 + 旋转组 2

// 工具栏按钮表：缩放组（缩小 / 放大 / 1:1）在前，旋转组（左转 / 右转）在后
struct ViewerButtonRow {
    int hot[kViewerMaxButtons] = {};
    const wchar_t* icon[kViewerMaxButtons] = {};
    bool divider[kViewerMaxButtons] = {};  // 该按钮前画一道分组分隔线
    int count = 0;
};

ViewerButtonRow viewerButtons(bool zoom, bool rotate) {
    ViewerButtonRow row;
    const auto push = [&row](int hot, const wchar_t* icon, bool divider) {
        row.hot[row.count] = hot;
        row.icon[row.count] = icon;
        row.divider[row.count] = divider;
        ++row.count;
    };
    if (zoom) {
        push(kHotZoomOut, L"zoom-out", false);
        push(kHotZoomIn, L"zoom-in", false);
        push(kHotReset, L"maximize", true);
    }
    if (rotate) {
        push(kHotRotateLeft, L"rotate-ccw", zoom);
        push(kHotRotateRight, L"rotate-cw", false);
    }
    return row;
}

// 查看器几何：图像区在进度条之上，工具栏贴着窗口底边，切换与关闭贴左右上边
struct ViewerLayout {
    Rect area;
    Rect bar;
    Rect progress;
    Rect close;
    Rect prev;
    Rect next;
    Rect buttons[kViewerMaxButtons];
    int hot[kViewerMaxButtons] = {};
    const wchar_t* icon[kViewerMaxButtons] = {};
    bool divider[kViewerMaxButtons] = {};
    int count = 0;
};

// 图像区：只随窗口变化，与工具栏按钮数量无关（适配缩放可以先于布局算它）
Rect viewerArea(const Rect& box) {
    const float top = box.y + kViewerEdge;
    const float progressY = box.bottom() - kViewerEdge - kViewerBarHeight - kProgressHeight;
    return Rect{ box.x + kViewerEdge, top, std::max(0.f, box.w - kViewerEdge * 2.f),
                 std::max(0.f, progressY - top) };
}

ViewerLayout viewerLayout(const Rect& box, bool zoom, bool rotate) {
    ViewerLayout l;
    const ViewerButtonRow row = viewerButtons(zoom, rotate);
    l.count = row.count;
    int dividers = 0;
    for (int i = 0; i < row.count; ++i) {
        l.hot[i] = row.hot[i];
        l.icon[i] = row.icon[i];
        l.divider[i] = row.divider[i];
        if (row.divider[i]) ++dividers;
    }
    const int gapCount = std::max(0, row.count - 1);
    const float barW = kViewerBarPadding * 2.f + kViewerButtonSize * static_cast<float>(row.count) +
                       kViewerButtonGap * static_cast<float>(gapCount) + kViewerDividerGap * static_cast<float>(dividers);
    l.bar = Rect{ box.x + (box.w - barW) * 0.5f, box.bottom() - kViewerEdge - kViewerBarHeight, barW,
                  kViewerBarHeight };
    l.progress = Rect{ box.x, l.bar.y - kProgressHeight, box.w, kProgressHeight };
    l.area = viewerArea(box);
    float x = l.bar.x + kViewerBarPadding;
    const float y = l.bar.y + (kViewerBarHeight - kViewerButtonSize) * 0.5f;
    for (int i = 0; i < row.count; ++i) {
        if (i > 0) x += kViewerButtonGap + (row.divider[i] ? kViewerDividerGap : 0.f);
        l.buttons[i] = Rect{ x, y, kViewerButtonSize, kViewerButtonSize };
        x += kViewerButtonSize;
    }
    const float navY = box.y + (box.h - kViewerNavSize) * 0.5f;
    l.prev = Rect{ box.x + kViewerEdge, navY, kViewerNavSize, kViewerNavSize };
    l.next = Rect{ box.right() - kViewerEdge - kViewerNavSize, navY, kViewerNavSize, kViewerNavSize };
    l.close = Rect{ box.right() - kViewerEdge - kViewerCloseSize, box.y + kViewerEdge, kViewerCloseSize,
                    kViewerCloseSize };
    return l;
}

int viewerHotAt(const ViewerLayout& l, Point p, std::size_t count, bool showSwitch) {
    if (l.close.contains(p)) return kHotClose;
    if (showSwitch && count > 1) {
        if (l.prev.contains(p)) return kHotPrev;
        if (l.next.contains(p)) return kHotNext;
    }
    for (int i = 0; i < l.count; ++i) {
        if (l.buttons[i].contains(p)) return l.hot[i];
    }
    return kHotNone;
}

// 适配缩放：整图放进图像区（不超过 1:1），1:1 由工具栏的 maximize 给出
float fitScale(const std::wstring& path) {
    ImageStore* store = imagesOrNull();
    if (store == nullptr) return 1.f;
    const ImageInfo info = store->info(path);
    if (!info.ready || info.width <= 0.f || info.height <= 0.f) return 1.f;
    const Size win = currentWindow()->size();
    const Rect area = viewerArea(Rect{ 0.f, 0.f, win.w, win.h });
    if (area.empty()) return 1.f;
    return std::min(1.f, std::min(area.w / info.width, area.h / info.height));
}

void viewerZoom(const detail::ViewerOps& ops, float factor) {
    detail::ViewerState s = ops.state.peek();
    s.scale = std::clamp(s.scale * factor, ops.minScale, ops.maxScale);
    ops.state.set(std::move(s));
}

void viewerRotate(const detail::ViewerOps& ops, int delta) {
    detail::ViewerState s = ops.state.peek();
    s.rotation = (s.rotation + delta * 90 + 360) % 360;
    ops.state.set(std::move(s));
}

void viewerSwitch(const detail::ViewerOps& ops, int delta) {
    if (ops.urls == nullptr || ops.urls->size() < 2) return;
    const int count = static_cast<int>(ops.urls->size());
    const int current = static_cast<int>(ops.state.peek().index);
    // infinite 打开时首尾相接；关掉后到边界停住，边界外的请求直接丢弃
    const int raw = current + delta;
    const int next = ops.infinite ? ((raw % count) + count) % count : std::clamp(raw, 0, count - 1);
    if (next == current) return;
    detail::viewerGoTo(ops, static_cast<std::size_t>(next));
    if (ops.onSwitch) ops.onSwitch(static_cast<std::size_t>(next));
}

void viewerAction(const detail::ViewerOps& ops, int hot) {
    switch (hot) {
        case kHotClose: if (ops.onClose) ops.onClose(); break;
        case kHotPrev: viewerSwitch(ops, -1); break;
        case kHotNext: viewerSwitch(ops, 1); break;
        case kHotZoomIn: viewerZoom(ops, ops.zoomRate); break;
        case kHotZoomOut: viewerZoom(ops, 1.f / ops.zoomRate); break;
        case kHotReset: {
            // maximize 表示 1:1：回到原始像素比例并居中
            detail::ViewerState s = ops.state.peek();
            s.scale = 1.f;
            s.panX = 0.f;
            s.panY = 0.f;
            ops.state.set(std::move(s));
            break;
        }
        case kHotRotateLeft: viewerRotate(ops, -1); break;
        case kHotRotateRight: viewerRotate(ops, 1); break;
        default: break;
    }
}

struct ViewerVisual : VisualBase {
    detail::ViewerOps ops;
    std::vector<std::wstring> urls;
    std::size_t index = 0;  // 当前图下标（已按图数钳制）
    ImageInfo info;         // 原始尺寸：旋转、平移与适配缩放都按它算
    FontSpec font;
    bool showProgress = true;
    bool hideOnClickModal = false;
    bool showZoom = true;    // 工具栏缩放组
    bool showRotate = true;  // 工具栏旋转组
    bool showSwitch = true;  // 左右切换按钮
    std::wstring errorText;
    Color mask;
    Color barBg;
    Color hoverBg;
    Color divider;
    Color iconFg;
};

// 图像当前占据的窗口矩形：旋转后取外接矩形，用于判定点击是否落在图上
Rect viewerImageBounds(const ViewerVisual& v, const ViewerLayout& l) {
    const detail::ViewerState s = v.ops.state.peek();
    if (!v.info.ready) return Rect{};
    const float scale = std::max(s.scale, kMinScaleGuard);
    const float rad = static_cast<float>(s.rotation) * kPi / 180.f;
    const float cs = std::fabs(std::cos(rad)) * scale;
    const float sn = std::fabs(std::sin(rad)) * scale;
    const float w = v.info.width * cs + v.info.height * sn;
    const float h = v.info.width * sn + v.info.height * cs;
    const Point c = l.area.center();
    return Rect{ c.x + s.panX - w * 0.5f, c.y + s.panY - h * 0.5f, w, h };
}

void drawViewerHot(Canvas& c, const Rect& rect, const wchar_t* icon, const ViewerVisual& v,
                   const detail::ViewerState& s, int hot, bool round, bool enabled = true) {
    const bool lit = enabled && (s.hover == hot || s.pressed == hot);
    if (round) {
        // 独立圆形按钮始终自带高对比深色底与极细边框，覆盖纯白照片仍清晰可辨
        c.fillEllipse(rect, lit ? v.hoverBg : v.barBg);
        c.strokeRoundRect(rect, rect.w * 0.5f, v.iconFg.withAlpha(0.16f), 1.f);
    } else if (lit) {
        c.fillRoundRect(rect, Tok::number(Tk::kRadiusSm) + 2.f, v.hoverBg);
    }
    // 边界上的切换按钮（infinite 关闭时）画淡，表示到头了
    c.drawSvg(SvgRef{ icon }, rect.inset((rect.w - kViewerIconSize) * 0.5f),
              enabled ? v.iconFg : v.iconFg.withAlpha(0.32f));
}

void drawViewer(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ViewerVisual*>(raw);
    const Rect box = v.bounds;
    const detail::ViewerState s = v.ops.state.peek();
    const std::size_t count = v.urls.size();
    const ViewerLayout l = viewerLayout(box, v.showZoom, v.showRotate);

    c.fillRect(box, v.mask);

    // 图像：以画布中心为基准，平移 → 旋转 → 缩放；超出图像区的部分裁掉
    const float scale = std::max(s.scale, kMinScaleGuard);
    ImageRef bitmap;
    ImageStore* store = imagesOrNull();
    if (store != nullptr && v.info.ready && v.index < v.urls.size()) {
        // 解码尺寸跟着缩放走：1:1 与放大时取更多像素，缩小时按屏上尺寸省内存
        const float px = std::max(1.f, c.dpiScale());
        bitmap = store->acquire(v.urls[v.index],
                                ImageRequest{ v.info.width * scale * px, v.info.height * scale * px });
    }
    if (bitmap.valid()) {
        const float rad = static_cast<float>(s.rotation) * kPi / 180.f;
        const float cs = std::cos(rad) * scale;
        const float sn = std::sin(rad) * scale;
        const Point center = l.area.center();
        const float hw = v.info.width * 0.5f;
        const float hh = v.info.height * 0.5f;
        const Mat3x2 m{ cs, sn, -sn, cs, center.x + s.panX - (cs * hw - sn * hh),
                        center.y + s.panY - (sn * hw + cs * hh) };
        c.pushClip(l.area);
        c.pushTransform(m);
        // 位图可能小于原始尺寸：交给 DrawBitmap 拉伸，几何仍按原始尺寸算
        c.drawImage(bitmap, Rect{ 0.f, 0.f, v.info.width, v.info.height }, {}, 1.f);
        c.popTransform();
        c.popClip();
    } else {
        paintText(c, v.errorText, v.font, l.area, v.iconFg.withAlpha(0.78f), Align::Center, false, false);
    }

    // 底部工具栏：高对比深色胶囊 + 极细亮环，确保在浅色照片上清晰可见
    if (l.count > 0) {
        c.fillRoundRect(l.bar, l.bar.h * 0.5f, v.barBg);
        c.strokeRoundRect(l.bar, l.bar.h * 0.5f, v.iconFg.withAlpha(0.14f), 1.f);
        for (int i = 0; i < l.count; ++i) {
            if (l.divider[i]) {
                const float x = l.buttons[i].x - (kViewerButtonGap + kViewerDividerGap) * 0.5f;
                c.drawLine({ x, l.bar.y + 13.f }, { x, l.bar.bottom() - 13.f }, v.divider, 1.f);
            }
            drawViewerHot(c, l.buttons[i], l.icon[i], v, s, l.hot[i], false);
        }
    }
    if (v.showProgress && count > 1) {
        const std::wstring label = std::to_wstring(v.index + 1) + L" / " + std::to_wstring(count);
        paintText(c, label, v.font, l.progress, v.iconFg.withAlpha(0.78f), Align::Center, false, false);
    }

    // 多图切换与右上角关闭；infinite 关闭时到达首尾的那一侧画淡
    if (v.showSwitch && count > 1) {
        drawViewerHot(c, l.prev, L"chevron-left", v, s, kHotPrev, true, v.ops.infinite || v.index > 0);
        drawViewerHot(c, l.next, L"chevron-right", v, s, kHotNext, true, v.ops.infinite || v.index + 1 < count);
    }
    drawViewerHot(c, l.close, L"close", v, s, kHotClose, true);
}

EventFn makeViewerHandler(std::shared_ptr<ViewerVisual> vis) {
    return [vis](Event& e) -> bool {
        const ViewerLayout layout = viewerLayout(vis->bounds, vis->showZoom, vis->showRotate);
        const int hot = viewerHotAt(layout, e.windowPos, vis->urls.size(), vis->showSwitch);
        detail::ViewerState s = vis->ops.state.peek();
        switch (e.type) {
            case EventType::PointerDown: {
                if (e.button != 0) return false;
                s.pressed = hot;
                s.hover = hot;
                // 压在图像上的按下进入拖动：引擎按下时已捕获指针，移动与抬起都回到本节点
                s.dragging = hot == kHotNone && viewerImageBounds(*vis, layout).contains(e.windowPos);
                s.last = e.windowPos;
                vis->ops.state.set(std::move(s));
                e.stop();
                return true;
            }
            case EventType::PointerMove: {
                bool changed = false;
                if (s.hover != hot) {
                    s.hover = hot;
                    changed = true;
                }
                if (s.dragging) {
                    s.panX += e.windowPos.x - s.last.x;
                    s.panY += e.windowPos.y - s.last.y;
                    s.last = e.windowPos;
                    changed = true;
                }
                window().setCursor(hot != kHotNone || s.dragging ? CursorShape::Hand : CursorShape::Arrow);
                if (changed) vis->ops.state.set(std::move(s));
                return changed;
            }
            case EventType::PointerUp: {
                const int pressed = s.pressed;
                const bool dragged = s.dragging;
                const bool onImage = dragged || viewerImageBounds(*vis, layout).contains(e.windowPos);
                s.pressed = kHotNone;
                s.dragging = false;
                vis->ops.state.set(std::move(s));
                if (pressed != kHotNone && pressed == hot) {
                    viewerAction(vis->ops, pressed);  // 同一按钮上按下并抬起才算点击
                } else if (pressed == kHotNone && !onImage && vis->hideOnClickModal) {
                    viewerAction(vis->ops, kHotClose);
                }
                return true;
            }
            case EventType::Wheel: {
                if (e.wheel == 0.f) return false;
                viewerZoom(vis->ops, e.wheel > 0.f ? vis->ops.zoomRate : 1.f / vis->ops.zoomRate);
                e.stop();
                return true;
            }
            case EventType::KeyDown:
                return detail::viewerKey(vis->ops, e);
            case EventType::PointerLeave: {
                if (s.hover == kHotNone && !s.dragging) return false;
                s.hover = kHotNone;
                s.dragging = false;
                vis->ops.state.set(std::move(s));
                return false;
            }
            default:
                return false;
        }
    };
}

}  // namespace

namespace detail {

void viewerGoTo(const ViewerOps& ops, std::size_t index) {
    const std::vector<std::wstring>& urls = *ops.urls;
    ViewerState s = ops.state.peek();
    s.index = index;
    s.scale = std::clamp(fitScale(urls[index]), ops.minScale, ops.maxScale);
    s.rotation = 0;
    s.panX = 0.f;
    s.panY = 0.f;
    s.dragging = false;
    ops.state.set(std::move(s));
}

bool viewerKey(const ViewerOps& ops, Event& e) {
    switch (e.vk) {
        case Key::kLeft: viewerSwitch(ops, -1); break;
        case Key::kRight: viewerSwitch(ops, 1); break;
        case kVkPlus: viewerZoom(ops, ops.zoomRate); break;
        case kVkMinus: viewerZoom(ops, 1.f / ops.zoomRate); break;
        case kVkR: viewerRotate(ops, 1); break;
        default: return false;
    }
    e.stop();
    return true;
}

void emitViewer(const ImageViewerProps& props, State<ViewerState> view) {
    if (!props.open || props.urls == nullptr || props.urls->empty()) return;
    const std::vector<std::wstring>& urls = *props.urls;
    const ViewerState s = view.get();
    const std::size_t index = std::min(s.index, urls.size() - 1);
    ImageStore* store = imagesOrNull();
    // 组合期只读尺寸：位图由绘制期按当前缩放取，切换图片无需额外处理
    const ImageInfo info = store ? store->info(urls[index]) : ImageInfo{};

    auto vis = std::make_shared<ViewerVisual>();
    vis->ops.state = view;
    vis->ops.zoomRate = props.zoomRate;
    vis->ops.minScale = props.minScale;
    vis->ops.maxScale = props.maxScale;
    vis->ops.onSwitch = props.onSwitch;
    vis->ops.onClose = props.onClose;
    // 拷贝一份路径：事件回调可能比 props 活得久，切换动作只认这份
    vis->urls = urls;
    vis->ops.urls = &vis->urls;
    vis->index = index;
    vis->info = info;
    vis->showProgress = props.showProgress;
    vis->hideOnClickModal = props.hideOnClickModal;
    vis->showZoom = props.showZoomTools;
    vis->showRotate = props.showRotateTools;
    vis->showSwitch = props.showSwitch;
    vis->ops.infinite = props.infinite;
    vis->errorText = L"图片加载失败";
    vis->font = Tok::font(Tk::kFontBase);
    vis->font.size = Tok::number(Tk::kFontSizeSm);
    vis->font.lineHeight = 0.f;
    vis->mask = Tok::color(Tk::kColorMask).withAlpha(kViewerMaskAlpha);
    // 高对比暗底胶囊（覆盖纯白大图时按钮与工具条仍然醒目）
    vis->iconFg = Tok::color(Tk::kColorTextOnPrimary);
    vis->barBg = Color(0xFF14161Cu).withAlpha(0.80f);
    vis->hoverBg = Color(0xFF282C38u).withAlpha(0.92f);
    vis->divider = vis->iconFg.withAlpha(0.18f);

    const Size win = currentWindow()->size();
    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDialog));
    os.placement = Placement::Center;
    os.modal = true;
    os.margin = 0.f;
    if (props.closeOnPressEscape && props.onClose) os.onDismiss = props.onClose;

    Semantics viewerSem;
    viewerSem.role = Role::Dialog;
    viewerSem.label = L"图片预览";
    viewerSem.focusable = true;

    EmitSpec root;
    root.kind = ComponentKind::Image;
    root.visual = vis;
    root.draw = drawViewer;
    root.focusable = true;
    root.customFocusRing = true;  // 全窗图片预览层不绘外沿根焦环
    root.modal = true;
    root.semantics = &viewerSem;
    root.onEvent = makeViewerHandler(vis);
    EmitOverlay(os, root, Modifier{}.fixedWidth(win.w).fixedHeight(win.h), {});
}

}  // namespace detail

void ImageViewer(const ImageViewerProps& props) {
    // 状态在早退之前分配：打开与关闭之间槽位顺序必须稳定（01 §5）
    auto wasOpen = UseState(false);
    auto view = UseState(detail::ViewerState{});
    if (wasOpen.peek() != props.open) {
        wasOpen.mutate() = props.open;
        if (props.open && props.urls != nullptr && !props.urls->empty()) {
            detail::ViewerOps ops;
            ops.state = view;
            ops.urls = props.urls;
            ops.zoomRate = props.zoomRate;
            ops.minScale = props.minScale;
            ops.maxScale = props.maxScale;
            detail::viewerGoTo(ops, std::min(props.initialIndex, props.urls->size() - 1));
        }
    }
    detail::emitViewer(props, view);
}

}  // namespace el::ui
