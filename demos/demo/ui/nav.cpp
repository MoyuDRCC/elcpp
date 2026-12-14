// 导航类小部件实现：只做视觉与命中，状态由调用方持有。
#include "ui/nav.h"

#include "el/widgets/interaction.h"
#include "ui/primitives.h"

#include <memory>

namespace demo {

namespace {

// ---------------- 一级功能轨按钮 ----------------

struct ActivityBtnVisual : VisualBase {
    std::wstring icon;
    bool active = false;
};

Size measureActivityBtn(const void*, const Constraints&) { return { 36.f, 34.f }; }

void drawActivityBtn(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ActivityBtnVisual*>(raw);
    const float h = v.hoverT;
    const float a = v.activeT;
    const float r = Tok::number(Tk::kRadiusMd);
    if (a > 0.01f) c.pushTransform(Mat3x2::scaleAbout(1.f - 0.04f * a, 1.f - 0.04f * a, v.bounds.center()));
    if (v.active) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorPrimarySubtle));
        c.fillRoundRect(Rect{ v.bounds.x - 6.f, v.bounds.y + 7.f, 2.5f, v.bounds.h - 14.f }, 1.25f,
                        Tok::color(Tk::kColorPrimary));
    } else if (h > 0.01f) {
        const Color hoverBg = Tok::color(Tk::kColorBgHover);
        c.fillRoundRect(v.bounds, r, hoverBg.withAlpha(h * (static_cast<float>(hoverBg.a()) / 255.f)));
    }
    const float sz = 17.f;
    const Rect iconRect{ v.bounds.x + (v.bounds.w - sz) * 0.5f, v.bounds.y + (v.bounds.h - sz) * 0.5f, sz, sz };
    const Color fg = v.active
                         ? Tok::color(Tk::kColorPrimary)
                         : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), h);
    c.drawSvg(SvgRef{ v.icon.c_str() }, iconRect, fg);
    if (a > 0.01f) c.popTransform();
}

// ---------------- 二级侧栏条目 ----------------

struct DrawerItemVisual : VisualBase {
    bool selected = false;
};

void drawDrawerItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const DrawerItemVisual*>(raw);
    const float h = v.hoverT;
    const float r = Tok::number(Tk::kRadiusMd);
    if (v.selected) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover));
        c.fillRoundRect(Rect{ v.bounds.x, v.bounds.y + 7.f, 2.5f, v.bounds.h - 14.f }, 1.25f,
                        Tok::color(Tk::kColorPrimary));
    } else if (h > 0.01f) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover).withAlpha(0.65f * h));
    }
}

// 侧栏条目共用发射骨架：Row 布局 + 命中 + 自绘背景
EmitSpec drawerItemSpec(std::shared_ptr<DrawerItemVisual> visual, std::function<void()> onClick) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Row;
    spec.visual = std::move(visual);
    spec.draw = drawDrawerItem;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.onEvent = makeClickHandler(std::move(onClick));
    return spec;
}

struct SegTabVisual : VisualBase {
    bool active = false;
};

void drawSegTab(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SegTabVisual*>(raw);
    const float h = v.hoverT;
    const float r = Tok::number(Tk::kRadiusSm);
    if (v.active) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgCard));
        c.strokeRoundRect(v.bounds, r, Tok::color(Tk::kColorBorderLight), 1.f);
    } else if (h > 0.01f) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover).withAlpha(0.75f * h));
    }
}

}  // namespace

void ActivityIconButton(const wchar_t* iconName, const wchar_t* tip, bool active,
                        std::function<void()> onClick) {
    Tooltip({ .text = tip }, [&] {
        auto v = std::make_shared<ActivityBtnVisual>();
        v->icon = iconName;
        v->active = active;

        EmitSpec spec;
        spec.visual = v;
        spec.measure = measureActivityBtn;
        spec.draw = drawActivityBtn;
        spec.interactionPaint = InteractionPaintPolicy::Animated;
        spec.onEvent = makeClickHandler(std::move(onClick));
        Emit(spec, Mod().cursorShape(CursorShape::Hand));
    });
}

void DrawerNavItem(const wchar_t* iconName, const wchar_t* label, const wchar_t* rightMeta, bool selected,
                   std::function<void()> onClick) {
    auto v = std::make_shared<DrawerItemVisual>();
    v->selected = selected;

    Emit(drawerItemSpec(std::move(v), std::move(onClick)),
         Mod().fixedHeight(30.f).padding(12.f, 0.f, 10.f, 0.f).gapSize(8.f).alignItems(Align::Center)
              .cursorShape(CursorShape::Hand),
         [&] {
             if (iconName && *iconName) {
                 Icon({ .size = 14.f,
                        .color = selected ? Tk::kColorPrimary : Tk::kColorTextSecondary,
                        .name = iconName });
             }
             StyledText(label, makeFont(Tk::kFontSizeBase, selected ? 500 : 400),
                        selected ? Tk::kColorTextPrimary : Tk::kColorTextRegular, Mod().growWeight(1.f));
             if (rightMeta && *rightMeta) {
                 StyledText(rightMeta, makeMono(11.f),
                            selected ? Tk::kColorPrimary : Tk::kColorTextPlaceholder);
             }
         });
}

void DrawerFilterItem(TokenId dotColor, const wchar_t* label, const wchar_t* countText, bool active,
                      std::function<void()> onClick) {
    auto v = std::make_shared<DrawerItemVisual>();
    v->selected = active;

    Modifier m = Mod().fixedHeight(28.f).padding(12.f, 0.f, 10.f, 0.f).gapSize(9.f)
                      .alignItems(Align::Center).cursorShape(CursorShape::Hand);
    Emit(drawerItemSpec(std::move(v), std::move(onClick)), m, [&] {
        Box(Mod().size(6.f, 6.f).radius(3.f).background(Tok::color(dotColor)));
        StyledText(label, makeFont(Tk::kFontSizeSm, active ? 500 : 400),
                   active ? Tk::kColorTextPrimary : Tk::kColorTextSecondary, Mod().growWeight(1.f));
        if (countText && *countText) {
            StyledText(countText, makeMono(11.f), active ? Tk::kColorTextPrimary : Tk::kColorTextPlaceholder);
        }
    });
}

void DrawerBenchItem(const wchar_t* code, const wchar_t* title, bool selected, std::function<void()> onClick) {
    auto v = std::make_shared<DrawerItemVisual>();
    v->selected = selected;

    Emit(drawerItemSpec(std::move(v), std::move(onClick)),
         Mod().fixedHeight(29.f).padding(11.f, 0.f, 8.f, 0.f).gapSize(8.f).alignItems(Align::Center)
              .cursorShape(CursorShape::Hand),
         [&] {
             StyledText(code, makeMono(11.f), selected ? Tk::kColorPrimary : Tk::kColorTextPlaceholder,
                        Mod().fixedWidth(26.f));
             StyledText(title, makeFont(Tk::kFontSizeSm, selected ? 500 : 400),
                        selected ? Tk::kColorTextPrimary : Tk::kColorTextRegular, Mod().growWeight(1.f));
         });
}

void DrawerGroupTitle(const wchar_t* title) {
    StyledText(title, makeFont(Tk::kFontSizeXs, 500), Tk::kColorTextPlaceholder,
               Mod().padding(12.f, 12.f, 8.f, 4.f));
}

void SegmentedSwitch(int current, const wchar_t* const* labels, int count, std::function<void(int)> onPick) {
    Row(Mod().padding(2.f).gapSize(2.f).radius(Tok::number(Tk::kRadiusMd))
             .background(Tok::color(Tk::kColorBgPage))
             .border(Tok::color(Tk::kColorBorderLight), 1.f)
             .alignItems(Align::Center),
        [&] {
            for (int i = 0; i < count; ++i) {
                const bool active = i == current;
                auto vis = std::make_shared<SegTabVisual>();
                vis->active = active;
                EmitSpec spec;
                spec.kind = ComponentKind::Box;
                spec.layout = LayoutKind::Row;
                spec.visual = vis;
                spec.draw = drawSegTab;
                spec.interactionPaint = InteractionPaintPolicy::Animated;
                spec.onEvent = makeClickHandler([onPick, i] {
                    if (onPick) onPick(i);
                });
                Emit(spec,
                     Mod().fixedHeight(22.f).padding(10.f, 0.f).radius(Tok::number(Tk::kRadiusSm))
                          .alignItems(Align::Center).justifyContent(Justify::Center)
                          .cursorShape(CursorShape::Hand),
                     [labels, i, active] {
                         StyledText(labels[i], makeFont(Tk::kFontSizeXs, active ? 600 : 400),
                                    active ? Tk::kColorTextPrimary : Tk::kColorTextSecondary);
                     });
            }
        });
}

}  // namespace demo
