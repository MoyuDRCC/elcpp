// 无边框窗口自绘件实现：与系统命中语义保持一致（拖拽=移动，双击=最大化）。
#include "ui/chrome.h"

#include "el/widgets/interaction.h"

#include "app/metrics.h"

#include <memory>

namespace demo {

void DragRegion(State<double> lastClick, Modifier m, Slot content) {
    Box(std::move(m),
        [lastClick](Event& e) -> bool {
            if (e.type != EventType::PointerDown || e.button != 0) return false;
            const double now = animationNowMs();
            if (now - lastClick.peek() < 400.0) {
                windowToggleMaximize();
                lastClick.set(0.0);
            } else {
                lastClick.set(now);
                windowBeginDrag();
            }
            e.stop();
            return true;
        },
        std::move(content));
}

namespace {

struct WinCaptionVisual : VisualBase {
    int kind = 0;  // 0 最小化, 1 最大化/还原, 2 关闭
    bool maximized = false;
};

Size measureWinCaption(const void*, const Constraints&) { return { 46.f, kTitleBarHeight }; }

void drawWinCaption(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const WinCaptionVisual*>(raw);
    const float h = v.hoverT;
    const float a = v.activeT;
    const bool winActive = windowIsActive();
    const Point mid = v.bounds.center();

    const float bgT = std::max(h, a);
    if (bgT > 0.01f) {
        Color bg = Tok::color(Tk::kColorBgHover).mix(Tok::color(Tk::kColorBgActive), a);
        if (v.kind == 2) bg = Color(0xFFC42B1Cu).mix(Color(0xFFB32518u), a);
        c.fillRect(v.bounds, bg.withAlpha(bgT * (static_cast<float>(bg.a()) / 255.f)));
    }

    const Color baseGlyph =
        winActive ? Tok::color(Tk::kColorTextSecondary) : Tok::color(Tk::kColorTextPlaceholder);
    const Color hotGlyph =
        v.kind == 2 ? Tok::color(Tk::kColorTextOnPrimary) : Tok::color(Tk::kColorTextPrimary);
    const Color glyph = baseGlyph.mix(hotGlyph, bgT);
    if (v.kind == 0) {
        c.drawLine({ mid.x - 5.f, mid.y }, { mid.x + 5.f, mid.y }, glyph, 1.f);
        return;
    }
    if (v.kind == 1) {
        if (v.maximized) {
            c.strokeRoundRect(Rect{ mid.x - 5.f, mid.y - 3.f, 8.f, 8.f }, 1.f, glyph, 1.f);
            Path back;
            back.moveTo(mid.x - 3.f, mid.y - 5.f)
                .lineTo(mid.x + 4.5f, mid.y - 5.f)
                .lineTo(mid.x + 4.5f, mid.y + 2.5f);
            c.strokePath(back, glyph, 1.f);
        } else {
            c.strokeRoundRect(Rect{ mid.x - 4.5f, mid.y - 4.5f, 9.f, 9.f }, 1.f, glyph, 1.f);
        }
        return;
    }
    Path x;
    x.moveTo(mid.x - 4.5f, mid.y - 4.5f).lineTo(mid.x + 4.5f, mid.y + 4.5f);
    x.moveTo(mid.x + 4.5f, mid.y - 4.5f).lineTo(mid.x - 4.5f, mid.y + 4.5f);
    c.strokePath(x, glyph, 1.1f);
}

}  // namespace

void WinCaptionButton(int kind, std::function<void()> onClick) {
    auto v = std::make_shared<WinCaptionVisual>();
    v->kind = kind;
    v->maximized = windowIsMaximized();

    EmitSpec spec;
    spec.visual = v;
    spec.measure = measureWinCaption;
    spec.draw = drawWinCaption;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.onEvent = makeClickHandler(std::move(onClick));
    Emit(spec, Mod().cursorShape(CursorShape::Hand));
}

}  // namespace demo
