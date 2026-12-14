// 三栏外壳实现：功能轨与窗体装饰固定，侧栏正文与主画布由视图注入。
#include "app/shell.h"

#include "ui/chrome.h"
#include "ui/nav.h"
#include "ui/primitives.h"
#ifdef EL_ENABLE_INSPECTOR
#include "el/devtools/inspector.h"
#endif

namespace demo {
namespace {

// 功能轨背景比页面再沉一层，做出空间景深（暗色压黑，亮色偏灰）
Color railBackground(bool dark) {
    return dark ? Tok::color(Tk::kColorBgPage).mix(Color(0xFF000000u), 0.28f)
                : Tok::color(Tk::kColorBgPage).mix(Tok::color(Tk::kColorBgHover), 0.55f);
}

void renderBackendSwitchLinks(const AppState& st) {
    if (!st.onSwitchBackend) return;
    const el::GraphicsBackend cur = RuntimeBackend();
#ifdef _WIN32
    struct TargetItem {
        el::GraphicsBackend backend;
        const wchar_t* label;
    };
    constexpr TargetItem kTargets[] = {
        { el::GraphicsBackend::D2D, L"D2D" },
        { el::GraphicsBackend::D2DSoftware, L"WIC软件" },
        { el::GraphicsBackend::Vulkan, L"Vulkan" },
    };
    for (const auto& t : kTargets) {
        if (t.backend == cur) continue;
        Link({ .text = t.label, .type = 1, .onClick = [cb = st.onSwitchBackend, b = t.backend] { cb(b); } });
    }
#else
    const el::GraphicsBackend next =
        (cur == el::GraphicsBackend::Vulkan) ? el::GraphicsBackend::Cairo : el::GraphicsBackend::Vulkan;
    Link({ .text = (next == el::GraphicsBackend::Vulkan) ? L"Vulkan" : L"Cairo",
           .type = 1,
           .onClick = [cb = st.onSwitchBackend, next] { cb(next); } });
#endif
}

}  // namespace

void Shell(const AppState& st, const ShellContent& content) {
    const int curMode = st.mode.get();
    const bool drawerOpen = st.drawerOpen.get();
    const bool isDark = st.dark.get();

    Row(Mod().alignItems(Align::Stretch).background(Tok::color(Tk::kColorBgPage)), [&] {
        // ---------- 1. 功能轨：品牌位 / 三个一级视图 / 侧栏与主题开关 ----------
        Column(Mod().fixedWidth(kActivityRailWidth).background(railBackground(isDark)).alignItems(Align::Center), [&] {
            DragRegion(st.lastTitleClick,
                       Mod().fixedWidth(kActivityRailWidth).fixedHeight(kTitleBarHeight)
                            .alignItems(Align::Center).justifyContent(Justify::Center),
                       [] {
                           Box(Mod().size(24.f, 24.f).radius(6.f).background(Tok::color(Tk::kColorPrimary))
                                   .alignItems(Align::Center).justifyContent(Justify::Center),
                               [] { Icon({ .size = 14.f, .color = Tk::kColorTextOnPrimary, .name = L"layers" }); });
                       });
            HairlineH();

            Column(Mod().padding(0.f, 10.f).gapSize(6.f).alignItems(Align::Center).growWeight(1.f), [&] {
                // 组件规范是演示台的门面，排在最前
                ActivityIconButton(L"sparkles", L"组件规范 · 示例与 API", curMode == 1, [st] { st.mode.set(1); });
                ActivityIconButton(L"layers", L"工作台 · 万行表格与配置", curMode == 0, [st] { st.mode.set(0); });
                ActivityIconButton(L"sliders", L"布局基准 · L01–L18 规则验证", curMode == 2, [st] { st.mode.set(2); });
            });

            Column(Mod().padding(0.f, 10.f).gapSize(4.f).alignItems(Align::Center), [&] {
                ActivityIconButton(drawerOpen ? L"chevron-left" : L"chevron-right",
                                   drawerOpen ? L"收起导航栏" : L"展开导航栏", false,
                                   [st] { st.drawerOpen.set(!st.drawerOpen.peek()); });
                ActivityIconButton(isDark ? L"sun" : L"moon",
                                   isDark ? L"切换亮色主题" : L"切换暗色主题", false,
                                   [st] {
                                       const bool next = !st.dark.peek();
                                       st.dark.set(next);
                                       applyThemeMode(next);
                                   });
            });
        });

        HairlineV();

        // ---------- 2. 上下文侧栏：标题 + 视图注入的导航 + 运行环境标记 ----------
        if (drawerOpen) {
            Column(Mod().fixedWidth(kDrawerWidth).background(Tok::color(Tk::kColorBgPage)), [&] {
                DragRegion(st.lastTitleClick,
                           Mod().fixedHeight(kTitleBarHeight).padding(14.f, 0.f, 12.f, 0.f).gapSize(8.f)
                                .alignItems(Align::Center),
                           [&] {
                               StyledText(content.drawerTitle, makeFont(Tk::kFontSizeBase, 600),
                                          Tk::kColorTextPrimary, Mod().growWeight(1.f));
                               StyledText(content.drawerBadge, makeMono(11.f), Tk::kColorTextPlaceholder);
                           });
                HairlineH();
                if (content.drawerNav) content.drawerNav();
                HairlineH();
                Column(Mod().padding(12.f, 6.f).gapSize(4.f), [&] {
                    Row(Mod().gapSize(6.f).alignItems(Align::Center), [] {
                        Box(Mod().size(6.f, 6.f).radius(3.f).background(Tok::color(Tk::kColorSuccess)));
                        StyledText(RuntimeBackendLabel(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary,
                                   Mod().growWeight(1.f));
                    });
                    if (st.onSwitchBackend) {
                        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
                            StyledText(L"切至:", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
                            renderBackendSwitchLinks(st);
                        });
                    }
                });
            });
            HairlineV();
        }

        // ---------- 3. 主画布：融合标题栏 + 视图内容 + 状态栏 ----------
        Column(Mod().growWeight(1.f).background(Tok::color(Tk::kColorBgCard)), [&] {
            Row(Mod().fixedHeight(kTitleBarHeight).alignItems(Align::Center), [&] {
                DragRegion(st.lastTitleClick,
                           Mod().growWeight(1.f).fixedHeight(kTitleBarHeight).padding(16.f, 0.f, 8.f, 0.f)
                                .gapSize(8.f).alignItems(Align::Center),
                           [&] {
                               StyledText(L"elcpp Studio", makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary);
                               StyledText(L"/", makeFont(Tk::kFontSizeSm), Tk::kColorTextPlaceholder);
                               if (content.breadcrumb) content.breadcrumb();
                           });
                Row(Mod().gapSize(8.f).alignItems(Align::Center).padding(0.f, 0.f, 8.f, 0.f), [&] {
                    if (content.titleActions) content.titleActions();
#ifdef EL_ENABLE_INSPECTOR
                    ButtonProps pickBtn;
                    pickBtn.label = el::devtools::isPickerActive() ? L"拾取中" : L"拾取";
                    pickBtn.size = ControlSize::Sm;
                    pickBtn.type = el::devtools::isPickerActive() ? ButtonType::Primary : ButtonType::Default;
                    pickBtn.onClick = [] { el::devtools::setPickerActive(!el::devtools::isPickerActive()); };
                    Button(pickBtn);

                    ButtonProps inspBtn;
                    inspBtn.label = L"DevTools (F12)";
                    inspBtn.size = ControlSize::Sm;
                    inspBtn.type = el::devtools::isInspectorOpen() ? ButtonType::Primary : ButtonType::Default;
                    inspBtn.onClick = [] { el::devtools::toggleInspector(); };
                    Button(inspBtn);
#endif
                });
                HairlineV(Tk::kColorBorderLight, 16.f);
                Row(Mod().alignItems(Align::Center), [] {
                    WinCaptionButton(0, [] { windowMinimize(); });
                    WinCaptionButton(1, [] { windowToggleMaximize(); });
                    WinCaptionButton(2, [] { windowClose(); });
                });
            });
            HairlineH();

            if (content.main) content.main();

            HairlineH();
            Row(Mod().fixedHeight(kStatusBarHeight).padding(16.f, 0.f).gapSize(8.f).alignItems(Align::Center), [&] {
                if (content.statusLeft) content.statusLeft();
                Box(Mod().growWeight(1.f));
                if (curMode != 1) Link({ .text = L"组件规范", .type = 1, .onClick = [st] { st.mode.set(1); } });
                if (curMode != 0) Link({ .text = L"工作台", .type = 1, .onClick = [st] { st.mode.set(0); } });
                if (curMode != 2) Link({ .text = L"布局基准", .type = 1, .onClick = [st] { st.mode.set(2); } });
                HairlineV(Tk::kColorBorderLight, 12.f);
                if (!drawerOpen) {
                    Box(Mod().size(6.f, 6.f).radius(3.f).background(Tok::color(Tk::kColorSuccess)));
                    StyledText(RuntimeBackendLabel(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                    if (st.onSwitchBackend) {
                        renderBackendSwitchLinks(st);
                    }
                    HairlineV(Tk::kColorBorderLight, 12.f);
                }
                StyledText(isDark ? L"暗色模式" : L"亮色模式", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                HairlineV(Tk::kColorBorderLight, 12.f);
                StyledText(curMode == 2 ? L"← / → 或 1-9 / 0 翻页 · Esc 清焦点" : L"Esc 关闭弹层 · Tab 切换焦点",
                           makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
            });
        });
    });
}

}  // namespace demo
