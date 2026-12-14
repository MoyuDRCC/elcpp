// Avatar / AvatarGroup 实现：图片、图标、文字三层兜底与重叠堆叠。
#include "el/widgets/avatar.h"

#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>

namespace el::ui {
namespace {

struct AvatarVisual : VisualBase {
    ImageHandle handle;
    std::wstring path;
    ImageInfo info;
    ImageFit fit = ImageFit::Cover;
    std::wstring text;
    std::wstring iconName;
    FontSpec font;
    float side = 32.f;
    float radius = 0.f;
    float ringWidth = 0.f;
    Color bg;
    Color fg;
    Color ring;
};

Size measureAvatar(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const AvatarVisual*>(raw);
    return { v.side, v.side };
}

Rect centeredSquare(const Rect& box, float side) {
    return { box.x + (box.w - side) * 0.5f, box.y + (box.h - side) * 0.5f, side, side };
}

// 摆放矩形：Fill 拉伸、Cover 铺满并裁掉溢出、其余按比例装进目标框
Rect fitRect(const Rect& box, float iw, float ih, ImageFit fit) {
    if (fit == ImageFit::Fill || iw <= 0.f || ih <= 0.f) return box;
    const float sx = box.w / iw;
    const float sy = box.h / ih;
    const float scale = fit == ImageFit::Cover ? std::max(sx, sy) : std::min(sx, sy);
    const float w = iw * scale;
    const float h = ih * scale;
    return { box.x + (box.w - w) * 0.5f, box.y + (box.h - h) * 0.5f, w, h };
}

void drawAvatar(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const AvatarVisual*>(raw);
    const Rect& box = v.bounds;
    c.fillRoundRect(box, v.radius, v.bg);

    const float iw = v.handle.valid() ? v.handle.width : v.info.width;
    const float ih = v.handle.valid() ? v.handle.height : v.info.height;
    bool painted = false;
    if (ImageStore* store = imagesOrNull(); store && iw > 0.f && ih > 0.f) {
        const ImageRef bitmap = v.handle.valid() ? store->acquireHandle(v.handle)
                                                 : store->acquire(v.path, ImageRequest{ box.w, box.h });
        if (bitmap.valid()) {
            // 原生圆角/正圆裁剪，告别内接正方形裁剪穿帮
            c.pushRoundRectClip(box, v.radius);
            c.drawImage(bitmap, fitRect(box, iw, ih, v.fit), Rect{}, 1.f);
            c.popClip();
            painted = true;
        }
    }
    if (!painted) {
        if (!v.iconName.empty()) {
            const float side = std::min(box.w, box.h) * 0.52f;
            c.drawSvg(SvgRef{ v.iconName.c_str() }, centeredSquare(box, side), v.fg);
        } else if (!v.text.empty()) {
            paintText(c, v.text, v.font, box, v.fg, Align::Center, false, true);
        }
    }
    if (v.ring.a() > 0) c.strokeRoundRect(box, v.radius, v.ring, v.ringWidth);
}

// 文字头像的底色：按内容取一个稳定的语义色（同一名字换帧不变色）
Color tintFor(std::wstring_view text) {
    static const TokenId kTones[] = { Tk::kColorPrimary, Tk::kColorSuccess, Tk::kColorWarning,
                                      Tk::kColorDanger, Tk::kColorInfo };
    size_t hash = 0;
    for (wchar_t ch : text) hash = hash * 131 + static_cast<size_t>(ch);
    return Tok::color(kTones[hash % 5]);
}

// 图片加载失败只回报一次：src 变化时重新计数
struct AvatarNotify {
    std::wstring src;
    bool failed = false;
};

void emitAvatar(const AvatarProps& props, const ImageInfo& info, Modifier m) {
    const float side = std::max(8.f, props.size);
    auto v = std::make_shared<AvatarVisual>();
    v->handle = props.handle;
    v->path = std::wstring(props.src);
    v->fit = props.fit;
    v->text = std::wstring(props.text);
    v->iconName = props.iconName.empty() && props.text.empty() ? L"user" : std::wstring(props.iconName);
    v->side = side;
    v->radius = props.shape == AvatarShape::Circle ? side * 0.5f : Tok::number(Tk::kRadiusMd);
    v->ringWidth = Tok::number(Tk::kBorderWidth) * 2.f;
    v->ring = props.ring;
    v->info = info;

    const bool hasImage = v->handle.valid() || v->info.ready;
    if (hasImage || v->text.empty()) {
        v->bg = Tok::color(Tk::kColorBgHover);
        v->fg = Tok::color(Tk::kColorTextSecondary);
    } else {
        const Color tone = tintFor(v->text);
        v->bg = tone.withAlpha(0.16f);
        v->fg = tone;
    }
    v->font = Tok::font(Tk::kFontBase);
    v->font.size = std::clamp(side * 0.4f, 10.f, 22.f);
    v->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    v->font.lineHeight = 0.f;

    Semantics sem;
    sem.role = Role::Group;
    sem.label = v->text;

    EmitSpec spec;
    spec.kind = ComponentKind::Avatar;
    spec.visual = v;
    spec.measure = measureAvatar;
    spec.draw = drawAvatar;
    spec.hitTestable = false;
    spec.semantics = &sem;
    m.fixedWidth(side).fixedHeight(side);
    Emit(spec, std::move(m));
}

}  // namespace

void Avatar(const AvatarProps& props, Modifier m) {
    const std::wstring path(props.src);
    auto notify = UseState<AvatarNotify>(AvatarNotify{});
    if (notify.peek().src != path) notify.set(AvatarNotify{ path, false });

    // 原始尺寸与失败态在组合期读一次：绘制期只拿位图，不碰文件
    ImageStore* store = imagesOrNull();
    const ImageInfo info = (store && !path.empty() && !props.handle.valid()) ? store->info(path) : ImageInfo{};
    if (info.failed && !notify.peek().failed) {
        notify.set(AvatarNotify{ path, true });
        if (props.onError) props.onError();
    }
    emitAvatar(props, info, std::move(m));
}

void AvatarGroup(const AvatarGroupProps& props, Modifier m) {
    static const std::vector<AvatarItem> kNoItems;
    const std::vector<AvatarItem>& items = props.items ? *props.items : kNoItems;
    if (items.empty()) return;

    const int total = static_cast<int>(items.size());
    const int shown = props.max > 0 && total > props.max ? props.max : total;
    const int hidden = total - shown;
    const float overlap = props.size * std::clamp(props.overlap, 0.f, 0.9f);
    const Color ring = Tok::color(Tk::kColorBgCard);

    Semantics sem;
    sem.role = Role::Group;

    Modifier root = std::move(m);
    root.alignItems(Align::Center);

    EmitSpec spec;
    spec.kind = ComponentKind::Avatar;
    spec.layout = LayoutKind::Row;
    spec.semantics = &sem;
    spec.hitTestable = false;

    Emit(spec, std::move(root), [&] {
        for (int i = 0; i < shown; ++i) {
            const AvatarItem& item = items[static_cast<size_t>(i)];
            AvatarProps ap;
            ap.src = item.src;
            ap.handle = item.handle;
            ap.iconName = item.iconName;
            ap.text = item.text;
            ap.size = props.size;
            ap.shape = props.shape;
            ap.ring = ring;
            Modifier am;
            if (i > 0) am.margin(Edges{ -overlap, 0.f, 0.f, 0.f });
            Key(static_cast<uint64_t>(i) + 1, [&] { Avatar(ap, am); });
        }
        if (hidden <= 0) return;

        const std::wstring restText = L"+" + std::to_wstring(hidden);
        AvatarProps rest;
        rest.text = restText;
        rest.size = props.size;
        rest.shape = props.shape;
        rest.ring = ring;
        Modifier rm;
        if (shown > 0) rm.margin(Edges{ -overlap, 0.f, 0.f, 0.f });
        if (props.onOverflow) {
            auto onOverflow = props.onOverflow;
            Box(rm.cursorShape(CursorShape::Hand), makeClickHandler(onOverflow), [&] { Avatar(rest); });
            return;
        }
        Avatar(rest, rm);
    });
}

}  // namespace el::ui
