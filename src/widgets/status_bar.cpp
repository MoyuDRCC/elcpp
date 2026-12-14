// StatusBar 实现：左/右分组状态项、可点击分段、图标与紧凑后台进度条。
#include "el/widgets/status_bar.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace el::ui {
namespace {

struct StatusItemVisual : VisualBase {
    StatusItem item;
    FontSpec font;
    float height = 24.f;
};

Size measureStatusItem(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const StatusItemVisual*>(raw);
    float w = 12.f;
    if (!v.item.iconName.empty()) w += 13.f + (v.item.text.empty() ? 0.f : 4.f);
    if (!v.item.text.empty()) w += measureText(v.item.text, v.font, kInfinity, false).w;
    if (v.item.progress) w += 56.f;
    return { w, v.height };
}

void drawStatusItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const StatusItemVisual*>(raw);
    const bool clickable = !v.item.disabled;
    const float hoverT = clickable ? std::clamp(v.hoverT, 0.f, 1.f) : 0.f;
    if (v.item.bgColor.a() > 0) {
        c.fillRect(v.bounds, v.item.bgColor);
    } else if (hoverT > 0.01f) {
        c.fillRect(v.bounds, Tok::color(Tk::kColorBgHover).withAlpha(hoverT));
    }

    const Color fg = v.item.disabled
                         ? Tok::color(Tk::kColorTextDisabled)
                         : (v.item.fgColor.a() > 0 ? v.item.fgColor : Tok::color(Tk::kColorTextSecondary));
    float x = v.bounds.x + 6.f;
    if (!v.item.iconName.empty()) {
        c.drawSvg(SvgRef{ v.item.iconName.c_str() },
                  Rect{ x, v.bounds.y + (v.bounds.h - 12.f) * 0.5f, 12.f, 12.f }, fg);
        x += 16.f;
    }
    if (!v.item.text.empty()) {
        const float tw = measureText(v.item.text, v.font, kInfinity, false).w;
        paintText(c, v.item.text, v.font, Rect{ x, v.bounds.y, tw + 2.f, v.bounds.h },
                  fg, Align::Start, false, false);
        x += tw + 6.f;
    }
    if (v.item.progress) {
        const float barW = std::max(16.f, v.bounds.right() - 6.f - x);
        const Rect track{ x, v.bounds.y + (v.bounds.h - 5.f) * 0.5f, barW, 5.f };
        c.fillRoundRect(track, 2.5f, Tok::color(Tk::kColorBorderBase));
        if (v.item.progressValue >= 0.f) {
            const float frac = std::clamp(v.item.progressValue, 0.f, 1.f);
            c.fillRoundRect(Rect{ track.x, track.y, track.w * frac, track.h }, 2.5f, Tok::color(Tk::kColorPrimary));
        } else {
            // 双阶段缓动流光动画（进宽展、出收窄，比线性折返更柔和自然）
            const float phase = static_cast<float>(std::fmod(animationNowMs() / 1450.0, 1.0));
            const float head = ease(Easing::EaseInOut, std::min(1.f, phase * 1.45f));
            const float tail = ease(Easing::EaseInOut, std::clamp((phase - 0.25f) * 1.33f, 0.f, 1.f));
            const float x0 = track.x + tail * track.w;
            const float x1 = track.x + head * track.w;
            if (x1 > x0 + 2.f) {
                c.fillRoundRect(Rect{ x0, track.y, x1 - x0, track.h }, 2.5f, Tok::color(Tk::kColorPrimary));
            }
            requestPaintFrame();
        }
    }
}

}  // namespace

void StatusBar(const StatusBarProps& props, Modifier m) {
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(Tk::kFontSizeXs);

    Column(std::move(m).fillMaxWidth(), [&] {
        if (props.showTopBorder) {
            Box(Mod().fixedHeight(1.f).fillMaxWidth().background(Tok::color(Tk::kColorBorderBase)));
        }
        EventFn rowEvent;
        if (props.onContextMenu) {
            rowEvent = [cb = props.onContextMenu](Event& e) -> bool {
                if (e.type == EventType::PointerDown && e.button == 1) {
                    cb(e.windowPos);
                    e.stop();
                    return true;
                }
                return false;
            };
        }
        Row(Mod().fixedHeight(props.height).fillMaxWidth()
                 .background(Tok::color(Tk::kColorBgCard))
                 .padding(6.f, 0.f).alignItems(Align::Center).gapSize(2.f),
            std::move(rowEvent),
            [&] {
                if (!props.items) return;
                auto emitGroup = [&](StatusItemAlign side) {
                    for (const auto& item : *props.items) {
                        if (item.align != side) continue;
                        auto vis = std::make_shared<StatusItemVisual>();
                        vis->item = item;
                        vis->font = f;
                        vis->height = props.height;

                        EmitSpec sp;
                        sp.visual = vis;
                        sp.measure = measureStatusItem;
                        sp.draw = drawStatusItem;
                        const bool clickable = !item.disabled && (item.onClick || props.onItemClick);
                        sp.interactionPaint = clickable ? InteractionPaintPolicy::Animated : InteractionPaintPolicy::None;
                        sp.focusable = clickable;
                        if (!item.disabled && (item.onClick || props.onItemClick)) {
                            sp.onEvent = makeActivatableHandler([onSelf = item.onClick, onGlobal = props.onItemClick,
                                                                 key = item.key]() {
                                if (onSelf) onSelf();
                                if (onGlobal) onGlobal(key);
                            });
                        }
                        auto emitNode = [&] {
                            Emit(sp, Mod().fixedHeight(props.height)
                                          .cursorShape(item.disabled ? CursorShape::Arrow : CursorShape::Hand));
                        };
                        if (!item.tooltip.empty()) {
                            Tooltip(TooltipProps{ .text = item.tooltip, .placement = Placement::AboveCenter }, emitNode);
                        } else {
                            emitNode();
                        }
                    }
                };
                emitGroup(StatusItemAlign::Left);
                Box(Mod().growWeight(1.f));
                emitGroup(StatusItemAlign::Right);
            });
    });
}

}  // namespace el::ui
