// 布局基准视图实现：页面只是"期望规则 + 实时沙盒"两段，其余交给布局内核。
#include "views/bench.h"

#include "ui/nav.h"
#include "ui/primitives.h"

#include <cstddef>
#include <cwchar>

namespace demo {

ShellContent BenchChrome(const AppState& st, const bench::PageInfo* pages, std::size_t count, int index) {
    ShellContent content;
    content.drawerTitle = L"布局基准";
    content.drawerBadge = L"L01–" + std::to_wstring(count);
    content.drawerNav = [st, pages, count, index] {
        Scroll(ScrollProps{}, Mod().growWeight(1.f).padding(8.f, 6.f), [&] {
            Column(Mod().gapSize(2.f), [&] {
                const wchar_t* lastGroup = L"";
                for (std::size_t i = 0; i < count; ++i) {
                    if (std::wcscmp(pages[i].group, lastGroup) != 0) {
                        DrawerGroupTitle(pages[i].group);
                        lastGroup = pages[i].group;
                    }
                    DrawerBenchItem(pages[i].id, pages[i].title, (int)i == index, [st, i] {
                        st.benchIdx.set((int)i);
                    });
                }
            });
        });
    };
    content.breadcrumb = [pages, index] {
        StyledText(L"布局基准", makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary);
        StyledText(L"/", makeFont(Tk::kFontSizeSm), Tk::kColorTextPlaceholder);
        StyledText(pages[index].id, makeMono(12.5f), Tk::kColorPrimary);
        StyledText(pages[index].title, makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary);
    };
    content.titleActions = [st, count, index] {
        const int total = static_cast<int>(count);
        Button({ .label = L"上一项",
                 .type = ButtonType::Text,
                 .size = ControlSize::Sm,
                 .onClick = [b = st.benchIdx, total] { b.set((b.peek() + total - 1) % total); },
                 .iconName = L"chevron-left" });
        StyledText(std::to_wstring(index + 1) + L" / " + std::to_wstring(count), makeMono(11.5f),
                   Tk::kColorTextSecondary);
        Button({ .label = L"下一项",
                 .type = ButtonType::Text,
                 .size = ControlSize::Sm,
                 .onClick = [b = st.benchIdx, total] { b.set((b.peek() + 1) % total); },
                 .iconName = L"chevron-right" });
    };
    content.statusLeft = [pages, count, index] {
        StyledText(std::wstring(pages[index].id) + L" · " + pages[index].title + L"  (" +
                       std::to_wstring(index + 1) + L" / " + std::to_wstring(count) + L")",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    };
    return content;
}

void BenchCanvas(const AppState& st, const bench::PageInfo* pages, std::size_t count, int index) {
    (void)st;
    (void)count;
    const bench::PageInfo& page = pages[index];
    Scroll(ScrollProps{}, Mod().growWeight(1.f), [&] {
        Column(Mod().padding(30.f, 24.f, 30.f, 36.f).gapSize(18.f), [&] {
            // 标题带：L 码 + 名称 + 分组
            Column(Mod().gapSize(10.f), [&] {
                Row(Mod().gapSize(10.f).alignItems(Align::Center), [&] {
                    Box(Mod().padding(8.f, 3.f).radius(5.f)
                            .background(Tok::color(Tk::kColorPrimarySubtle))
                            .border(Tok::color(Tk::kColorPrimary).withAlpha(0.32f), 1.f),
                        [&] { StyledText(page.id, makeMono(12.f), Tk::kColorPrimary); });
                    StyledText(page.title,
                               makeFont(Tk::kFontSizeXl, static_cast<int>(Tok::number(Tk::kFontWeightSemibold))),
                               Tk::kColorTextPrimary);
                    Tag({ .text = page.group, .type = 0 });
                });
                // 期望判定：左侧 2.5px 主色竖条，和卡片化说再见
                Row(Mod().gapSize(10.f).alignItems(Align::Stretch), [&] {
                    Box(Mod().fixedWidth(2.5f).radius(1.25f).background(Tok::color(Tk::kColorPrimary)));
                    Column(Mod().gapSize(2.f).growWeight(1.f), [&] {
                        StyledText(L"期望判定", makeFont(Tk::kFontSizeXs, 600), Tk::kColorPrimary);
                        StyledText(page.expect, makeFont(Tk::kFontSizeBase), Tk::kColorTextRegular, Mod(),
                                   Align::Start, 0);
                    });
                });
            });
            HairlineH();

            Column(Mod().gapSize(10.f), [&] {
                StyledText(L"实时渲染沙盒（DIP 几何）", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary);
                Box(Mod().padding(24.f)
                        .background(Tok::color(Tk::kColorBgPage))
                        .border(Tok::color(Tk::kColorBorderLight), 1.f)
                        .radius(Tok::number(Tk::kRadiusLg)),
                    [&] {
                        if (page.build) page.build();
                    });
            });
        });
    });
}

}  // namespace demo
