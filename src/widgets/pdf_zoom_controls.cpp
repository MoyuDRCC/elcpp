// PdfViewer 底部悬浮缩放胶囊实现：圆角悬浮底板 + 缩小/百分比下拉菜单/放大控件。
#include "pdf_zoom_controls.h"

#include "el/core/tokens.h"
#include "el/widgets/dropdown.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace el::ui::detail {
namespace {

struct ZoomPillVisual : VisualBase {
    bool dark = false;
};

void drawZoomPillSurface(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ZoomPillVisual*>(raw);
    const Rect r = v.bounds;
    if (r.empty()) return;
    // 对齐文档预览底部胶囊：圆角白/暗底 + 双层柔和投影 + 0.5px 细边
    c.drawShadow(r, 10.f, 20.f, 0.f, 6.f, v.dark ? Color(0x66000000u) : Color(0x1F000000u));
    c.drawShadow(r, 10.f, 5.f, 0.f, 2.f, v.dark ? Color(0x38000000u) : Color(0x0D000000u));
    c.fillRoundRect(r, 10.f, v.dark ? Color(0xFF232325u) : Color(0xFFFFFFFFu));
    c.strokeRoundRect(r, 10.f, v.dark ? Color(0x28FFFFFFu) : Color(0x1A000000u), 0.5f);
}

struct ZoomStepBtnVisual : VisualBase {
    bool isPlus = false;
    bool disabled = false;
    bool dark = false;
};

void drawZoomStepBtn(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ZoomStepBtnVisual*>(raw);
    const Rect r = v.bounds;
    const bool hover = !v.disabled && ((v.state & kHover) != 0);
    if (hover) {
        c.fillRoundRect(r, 6.f, v.dark ? Color(0x18FFFFFFu) : Color(0x0F000000u));
    }
    const Color fg = v.disabled
                         ? Tok::color(Tk::kColorTextPlaceholder).withAlpha(0.45f)
                         : (hover ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextSecondary));
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    c.drawLine(Point{ cx - 5.f, cy }, Point{ cx + 5.f, cy }, fg, 1.4f);
    if (v.isPlus) {
        c.drawLine(Point{ cx, cy - 5.f }, Point{ cx, cy + 5.f }, fg, 1.4f);
    }
}

struct ZoomPctTriggerVisual : VisualBase {
    std::wstring label;
    bool dark = false;
    bool open = false;
};

void drawZoomPctTrigger(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ZoomPctTriggerVisual*>(raw);
    const Rect r = v.bounds;
    const bool hover = ((v.state & kHover) != 0) || v.open;
    if (hover) {
        c.fillRoundRect(r, 6.f, v.dark ? Color(0x18FFFFFFu) : Color(0x0F000000u));
    }
    FontSpec fs = Tok::font(Tk::kFontBase);
    fs.size = 12.f;
    fs.weight = 500;
    fs.tabularNums = true;
    paintText(c, v.label, fs, Rect{ r.x + 6.f, r.y, std::max(0.f, r.w - 20.f), r.h },
              Tok::color(Tk::kColorTextPrimary), Align::Center, false, false);
    const float cx = r.right() - 10.f;
    const float cy = r.y + r.h * 0.5f;
    Path p;
    p.moveTo(cx - 3.2f, cy - 1.5f);
    p.lineTo(cx, cy + 1.8f);
    p.lineTo(cx + 3.2f, cy - 1.5f);
    c.strokePath(p, Tok::color(Tk::kColorTextSecondary), 1.25f);
}

}  // namespace

float steppedPdfZoom(float zoom, int dir) {
    const float raw = (dir < 0) ? (std::ceil(zoom / kPdfZoomStep - 1e-4f) - 1.f) * kPdfZoomStep
                                : (std::floor(zoom / kPdfZoomStep + 1e-4f) + 1.f) * kPdfZoomStep;
    return std::clamp(raw, kPdfMinZoom, kPdfMaxZoom);
}

void emitPdfFloatingZoomPill(const PdfZoomPillProps& p) {
    if (!p.presence.mounted) return;
    const float prog = std::clamp(p.presence.progress, 0.f, 1.f);
    const float slideY = (1.f - prog) * 16.f;
    const float sc = 0.98f + 0.02f * prog;
    const int zoomPct = static_cast<int>(std::round(p.zoom * 100.f));

    // 外层透明定位容器不拦截命中，仅胶囊自身响应指针交互
    EmitSpec overlaySpec;
    overlaySpec.kind = ComponentKind::Box;
    overlaySpec.layout = LayoutKind::Column;
    overlaySpec.hitTestable = false;
    Emit(overlaySpec,
         Mod().fillMaxSize().padding(Edges{ 0.f, 0.f, 0.f, 14.f }).alignItems(Align::Center).justifyContent(Justify::End),
         [&] {
             auto pillVis = std::make_shared<ZoomPillVisual>();
             pillVis->dark = p.dark;
             EmitSpec pillSpec;
             pillSpec.kind = ComponentKind::Box;
             pillSpec.layout = LayoutKind::Row;
             pillSpec.visual = pillVis;
             pillSpec.draw = drawZoomPillSurface;
             pillSpec.onEvent = [onHover = p.onHoverChange](Event& e) -> bool {
                 if (!onHover) return false;
                 if (e.type == EventType::PointerEnter || e.type == EventType::PointerMove) {
                     onHover(true);
                 } else if (e.type == EventType::PointerLeave) {
                     onHover(false);
                 }
                 return false;
             };

             Modifier pillMod = Mod()
                                    .padding(Edges{ 6.f, 4.f, 6.f, 4.f })
                                    .gapSize(2.f)
                                    .alignItems(Align::Center)
                                    .opacity(p.presence.opacity)
                                    .translate(0.f, slideY)
                                    .scale(sc);

             Emit(pillSpec, std::move(pillMod), [&] {
                 // 缩小按钮（−）
                 const bool atMin = p.zoom <= kPdfMinZoom + 1e-4f;
                 auto minusVis = std::make_shared<ZoomStepBtnVisual>();
                 minusVis->isPlus = false;
                 minusVis->disabled = atMin;
                 minusVis->dark = p.dark;
                 EmitSpec minusSpec;
                 minusSpec.kind = ComponentKind::Button;
                 minusSpec.visual = minusVis;
                 minusSpec.draw = drawZoomStepBtn;
                 minusSpec.interactionPaint = atMin ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
                 minusSpec.onEvent = [z = p.zoom, atMin, onFixed = p.onFixedZoom](Event& e) -> bool {
                     if (e.type == EventType::PointerDown && e.button == 0) {
                         if (!atMin && onFixed) onFixed(steppedPdfZoom(z, -1));
                         e.stop();
                         return true;
                     }
                     return false;
                 };
                 Emit(minusSpec, Mod().size(28.f, 24.f).cursorShape(atMin ? CursorShape::Arrow : CursorShape::Hand));

                 // 百分比下拉菜单（适合宽度 + 分隔线 + 25%/50%/100%/150%/200%）
                 auto items = std::make_shared<std::vector<DropdownItem>>();
                 items->push_back(DropdownItem{
                     .key = L"fit",
                     .label = p.englishLabels ? L"Fit width" : L"适合宽度",
                     .checkable = true,
                     .checked = p.fitWidthMode,
                 });
                 constexpr float kPresets[] = { 0.25f, 0.5f, 1.0f, 1.5f, 2.0f };
                 for (size_t idx = 0; idx < std::size(kPresets); ++idx) {
                     const float pv = kPresets[idx];
                     const int pct = static_cast<int>(std::round(pv * 100.f));
                     items->push_back(DropdownItem{
                         .key = std::to_wstring(pct),
                         .label = std::to_wstring(pct) + L"%",
                         .divided = (idx == 0),
                         .checkable = true,
                         .checked = (!p.fitWidthMode && std::fabs(p.zoom - pv) < 0.01f),
                     });
                 }

                 DropdownProps dp;
                 dp.items = items.get();
                 dp.placement = Placement::AboveCenter;
                 dp.dense = true;
                 dp.minWidth = 112.f;
                 dp.open = p.menuOpen;
                 dp.onVisibleChange = p.onMenuOpenChange;
                 dp.onCommand = [onFit = p.onFitWidth, onFixed = p.onFixedZoom, onOpen = p.onMenuOpenChange,
                                 items](std::wstring cmd) {
                     if (onOpen) onOpen(false);
                     if (cmd == L"fit") {
                         if (onFit) onFit();
                     } else if (onFixed) {
                         wchar_t* endPtr = nullptr;
                         const long pct = std::wcstol(cmd.c_str(), &endPtr, 10);
                         if (endPtr != cmd.c_str() && pct > 0) {
                             onFixed(static_cast<float>(pct) / 100.f);
                         }
                     }
                 };
                 Dropdown(dp, [&] {
                     auto pctVis = std::make_shared<ZoomPctTriggerVisual>();
                     pctVis->label = std::to_wstring(zoomPct) + L"%";
                     pctVis->dark = p.dark;
                     pctVis->open = (p.menuOpen != nullptr && *p.menuOpen);
                     EmitSpec pctSpec;
                     pctSpec.kind = ComponentKind::Button;
                     pctSpec.visual = pctVis;
                     pctSpec.draw = drawZoomPctTrigger;
                     pctSpec.interactionPaint = InteractionPaintPolicy::InstantOnly;
                     Emit(pctSpec, Mod().minSize(62.f, 24.f).fixedHeight(24.f).cursorShape(CursorShape::Hand));
                 });

                 // 放大按钮（+）
                 const bool atMax = p.zoom >= kPdfMaxZoom - 1e-4f;
                 auto plusVis = std::make_shared<ZoomStepBtnVisual>();
                 plusVis->isPlus = true;
                 plusVis->disabled = atMax;
                 plusVis->dark = p.dark;
                 EmitSpec plusSpec;
                 plusSpec.kind = ComponentKind::Button;
                 plusSpec.visual = plusVis;
                 plusSpec.draw = drawZoomStepBtn;
                 plusSpec.interactionPaint = atMax ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
                 plusSpec.onEvent = [z = p.zoom, atMax, onFixed = p.onFixedZoom](Event& e) -> bool {
                     if (e.type == EventType::PointerDown && e.button == 0) {
                         if (!atMax && onFixed) onFixed(steppedPdfZoom(z, +1));
                         e.stop();
                         return true;
                     }
                     return false;
                 };
                 Emit(plusSpec, Mod().size(28.f, 24.f).cursorShape(atMax ? CursorShape::Arrow : CursorShape::Hand));
             });
         });
}

}  // namespace el::ui::detail
