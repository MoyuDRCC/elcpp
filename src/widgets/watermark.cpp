// Watermark 实现：一个 Stack 包装层，水印由同一份绘制函数平铺，命中测试整体关闭。
#include "el/widgets/watermark.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

constexpr float kPi = 3.14159265358979323846f;

struct WatermarkVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    Color color;
    float rotate = 0.f;   // 度
    float gapX = 0.f;
    float gapY = 0.f;
    bool repeat = true;
};

// 绕格中心旋转后画一格文本：平移量把"先转后移"折算成"绕中心转"
void paintTile(Canvas& c, const WatermarkVisual& v, const Size& tile, Point centre) {
    const float rad = v.rotate * kPi / 180.f;
    const float cs = std::cos(rad);
    const float sn = std::sin(rad);
    const float dx = centre.x * (1.f - cs) + sn * centre.y;
    const float dy = centre.y * (1.f - cs) - sn * centre.x;
    c.pushTransform(Mat3x2{ cs, sn, -sn, cs, dx, dy });
    paintText(c, v.text, v.font,
              Rect{ centre.x - tile.w * 0.5f, centre.y - tile.h * 0.5f, tile.w, tile.h }, v.color, Align::Center,
              false, false);
    c.popTransform();
}

void drawWatermark(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const WatermarkVisual*>(raw);
    if (v.text.empty() || v.bounds.empty()) return;
    const Size tile = measureText(v.text, v.font, kInfinity, false);
    if (tile.w <= 0.f || tile.h <= 0.f) return;
    const float stepX = tile.w + v.gapX;
    const float stepY = tile.h + v.gapY;
    if (stepX <= 0.f || stepY <= 0.f) return;   // 网格步长必须为正，否则循环不收敛

    c.pushClip(v.bounds);
    if (!v.repeat) {
        paintTile(c, v, tile, v.bounds.center());
        c.popClip();
        return;
    }
    // 从左上角外半格起铺到右下角外半格：旋转后四角也不留空
    for (float y = v.bounds.y; y < v.bounds.bottom() + stepY; y += stepY) {
        for (float x = v.bounds.x; x < v.bounds.right() + stepX; x += stepX) {
            paintTile(c, v, tile, Point{ x + stepX * 0.5f, y + stepY * 0.5f });
        }
    }
    c.popClip();
}

}  // namespace

void Watermark(const WatermarkProps& props, Slot content, Modifier m) {
    auto visual = std::make_shared<WatermarkVisual>();
    visual->text = std::wstring(props.text);
    visual->font = Tok::font(Tk::kFontBase);
    visual->font.size = props.fontSize > 0.f ? props.fontSize : Tok::number(Tk::kFontSizeSm);
    visual->font.lineHeight = 0.f;
    visual->color = props.color.a() > 0 ? props.color : Tok::color(Tk::kColorTextPlaceholder);
    if (props.opacity > 0.f) visual->color = visual->color.withAlpha(props.opacity);
    visual->rotate = props.rotate;
    const float gap = Tok::number(Tk::kSpaceXl);
    visual->gapX = props.gapX > 0.f ? props.gapX : gap;
    visual->gapY = props.gapY > 0.f ? props.gapY : gap;
    visual->repeat = props.repeat;

    // 水印为纯装饰层，显式标记 Presentation 不进入无障碍树（19 §3）
    Semantics wmSem;
    wmSem.role = Role::Presentation;

    EmitSpec spec;
    spec.kind = ComponentKind::Watermark;
    spec.layout = content ? LayoutKind::Stack : LayoutKind::Leaf;
    spec.visual = visual;
    // 背后层用 draw（先于子节点），压层用 drawOver（后于子节点）
    if (props.layer == WatermarkLayer::Background) spec.draw = drawWatermark;
    else spec.drawOver = drawWatermark;
    spec.hitTestable = false;   // 水印不吞指针：点击穿透到内容（与 PaintBox / Icon 同一约定）
    spec.semantics = &wmSem;
    Emit(spec, std::move(m), std::move(content));
}

}  // namespace el::ui
