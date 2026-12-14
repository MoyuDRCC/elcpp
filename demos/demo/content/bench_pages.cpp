// 布局基准页实现：11 §3 的 L01–L17，用于布局规则与 DPI/滚动/折行边界的逐项对照。
#include "bench_pages.h"

#include "el/ui.h"

#include <cwchar>
#include <string>

using namespace el;
using namespace el::ui;

namespace {

void L01() {
    Row(Mod().fixedHeight(64.f).gapSize(8.f).background(Tok::color(Tk::kColorBgCard))
             .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).padding(8.f),
        [] {
            Button({ .label = L"固定 100×32", .onClick = [] {} }, Mod().fixedWidth(100.f).fixedHeight(32.f));
            Text(L"行高应为 64（受行高限制），按钮垂直居中");
        });
}

void L02() {
    Column(Mod().gapSize(8.f), [] {
        Row(Mod().fixedWidth(500.f).fixedHeight(48.f).gapSize(8.f)
                 .background(Tok::color(Tk::kColorBgCard))
                 .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).alignItems(Align::Center),
            [] {
                Box(Mod().growWeight(1.f).fixedHeight(28.f).radius(4.f)
                        .background(Tok::color(Tk::kColorPrimarySubtle)),
                    [] { Text(L"grow 1 → 128", Mod().padding(6.f, 4.f)); });
                Box(Mod().growWeight(2.f).fixedHeight(28.f).radius(4.f)
                        .background(Tok::color(Tk::kColorPrimarySubtle)),
                    [] { Text(L"grow 2 → 256", Mod().padding(6.f, 4.f)); });
                Box(Mod().fixedWidth(100.f).fixedHeight(28.f).radius(4.f)
                        .background(Tok::color(Tk::kColorBgHover)),
                    [] { Text(L"fixed 100", Mod().padding(6.f, 4.f)); });
            });
        Text(TextProps{ L"可用 = 500 - 100 - 8×2 = 384，按 1:2 分配 → 128 / 256 / 100",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L03() {
    Column(Mod().gapSize(8.f), [] {
        Row(Mod().fixedWidth(200.f).fixedHeight(48.f).gapSize(8.f)
                 .background(Tok::color(Tk::kColorBgCard))
                 .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).padding(4.f)
                 .alignItems(Align::Center),
            [] {
                Box(Mod().growWeight(1.f).fixedHeight(26.f).radius(4.f)
                        .background(Tok::color(Tk::kColorDangerSubtle)),
                    [] { Text(L"1", Mod().padding(4.f)); });
                Box(Mod().growWeight(2.f).fixedHeight(26.f).radius(4.f)
                        .background(Tok::color(Tk::kColorDangerSubtle)),
                    [] { Text(L"2", Mod().padding(4.f)); });
                Box(Mod().fixedWidth(100.f).fixedHeight(26.f).radius(4.f)
                        .background(Tok::color(Tk::kColorBgHover)),
                    [] { Text(L"100", Mod().padding(4.f)); });
            });
        Text(TextProps{ L"父宽不足：可增长项收缩，不出现负宽，固定项 100 不变",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L04() {
    Column(Mod().gapSize(8.f), [] {
        Column(Mod().padding(16.f).gapSize(8.f).background(Tok::color(Tk::kColorBgCard))
                    .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).fixedWidth(280.f),
               [] {
                   Box(Mod().fixedHeight(22.f).radius(4.f).background(Tok::color(Tk::kColorPrimarySubtle)));
                   Box(Mod().fixedHeight(22.f).radius(4.f).background(Tok::color(Tk::kColorPrimarySubtle)));
               });
        Text(TextProps{ L"内容区宽 = 280 - 32 = 248；首元素上边距 = 16，元素间距 = 8",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L05() {
    Box(Mod().fixedWidth(200.f).background(Tok::color(Tk::kColorBgCard))
            .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).padding(8.f),
        [] {
            Text(L"这是一段用于验证自动换行的中文长文本，宽度被限制在 200 以内，"
                 L"高度应当等于行数乘以行高，绝不能只测宽度不测高度。");
        });
}

void L06() {
    Box(Mod().fixedWidth(140.f).background(Tok::color(Tk::kColorBgCard))
            .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
        [] {
            Text(TextProps{ L"省略号测试：这段文字应当被截断并以省略号结束", Tk::kFontBase,
                            Tk::kColorTextRegular, 1, true, false },
                 Mod().padding(8.f, 6.f));
        });
}

void L07() {
    Column(Mod().fixedWidth(340.f).background(Tok::color(Tk::kColorBgCard))
                .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).padding(10.f),
           [] {
               Row(Mod().fixedHeight(64.f).gapSize(8.f), [] {
                   Text(TextProps{ L"标签", Tk::kFontBase, Tk::kColorTextSecondary }, Mod().fixedWidth(48.f));
                   Text(L"Row 内的文本拿到剩余宽度后换行显示，不应撑破父宽。这一段足够长以触发换行。",
                        Mod().growWeight(1.f));
               });
           });
}

void L08() {
    Column(Mod().gapSize(8.f), [] {
        Stack(Mod().fixedWidth(140.f).fixedHeight(140.f).background(Tok::color(Tk::kColorBgCard))
                  .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
              [] {
                  Box(Mod().fixedWidth(100.f).fixedHeight(100.f).radius(4.f)
                          .background(Tok::color(Tk::kColorPrimarySubtle)));
                  Box(Mod().fixedWidth(32.f).fixedHeight(32.f).radius(4.f)
                          .background(Tok::color(Tk::kColorPrimary)));
              });
        Text(TextProps{ L"Stack 尺寸应保持在 140×140，子项叠放不撑大容器",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L09() {
    Column(Mod().gapSize(8.f), [] {
        static const GridTrack tracks[3] = { { 80.f, false }, { 1.f, true }, { 2.f, true } };
        Grid({ .tracks = tracks, .count = 3, .gap = 8.f },
             Mod().fixedWidth(480.f).background(Tok::color(Tk::kColorBgCard))
                  .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).padding(8.f),
             [] {
                 Box(Mod().fixedHeight(28.f).radius(4.f).background(Tok::color(Tk::kColorBgHover)),
                     [] { Text(L"80", Mod().padding(6.f, 4.f)); });
                 Box(Mod().fixedHeight(28.f).radius(4.f).background(Tok::color(Tk::kColorPrimarySubtle)),
                     [] { Text(L"1* → 123", Mod().padding(6.f, 4.f)); });
                 Box(Mod().fixedHeight(28.f).radius(4.f).background(Tok::color(Tk::kColorPrimarySubtle)),
                     [] { Text(L"2* → 245", Mod().padding(6.f, 4.f)); });
             });
        Text(TextProps{ L"轨道 = 80 + 剩余宽度按 1:2 比例分配", Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L10() {
    auto scrollY = UseState<float>(0.f);
    const float rowH = 32.f;
    const int count = 1000;
    Column(Mod().gapSize(8.f), [&] {
        Scroll(ScrollProps{ .axis = Orientation::Vertical, .offset = scrollY.get(),
                            .onScroll = [scrollY](float v) { scrollY.set(v); } },
               Mod().fixedHeight(280.f).fixedWidth(320.f).background(Tok::color(Tk::kColorBgCard))
                    .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
               [&] {
                   Column(Mod(), [&] {
                       const int first = (int)(scrollY.get() / rowH);
                       const int visible = 12;
                       if (first > 0) Box(Mod().fixedHeight(static_cast<float>(first) * rowH));
                       for (int i = first; i < first + visible && i < count; ++i) {
                           Row(Mod().fixedHeight(rowH).padding(12.f, 0.f).alignItems(Align::Center), [i] {
                               Text(L"虚拟行 #" + std::to_wstring(i + 1));
                           });
                       }
                       const int remain = count - (first + visible);
                       if (remain > 0) Box(Mod().fixedHeight(static_cast<float>(remain) * rowH));
                   });
               });
        Text(TextProps{ L"仅发射可视区 + 缓冲行：滚动 1000 行时活跃节点数保持恒定",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L11() {
    Column(Mod().gapSize(8.f), [] {
        Row(Mod().fixedWidth(360.f).fixedHeight(130.f).gapSize(8.f), [] {
            Scroll(ScrollProps{}, Mod().growWeight(1.f).fixedHeight(130.f)
                                       .background(Tok::color(Tk::kColorBgCard))
                                       .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
                   [] {
                       Column(Mod(), [] {
                           for (int i = 0; i < 10; ++i)
                               Text(L"纵向内容 " + std::to_wstring(i + 1), Mod().padding(10.f, 4.f));
                       });
                   });
            Scroll(ScrollProps{ .axis = Orientation::Horizontal },
                   Mod().fixedWidth(150.f).fixedHeight(130.f).background(Tok::color(Tk::kColorBgCard))
                        .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
                   [] {
                       Row(Mod().alignItems(Align::Center), [] {
                           for (int i = 0; i < 8; ++i)
                               Text(L"横向 " + std::to_wstring(i + 1), Mod().padding(8.f, 4.f));
                       });
                   });
        });
        Text(TextProps{ L"内层滚动到达边界后，滚轮事件自动冒泡给外层容器",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L12() {
    Column(Mod().gapSize(8.f), [] {
        Scroll(ScrollProps{}, Mod().fixedWidth(340.f).fixedHeight(120.f)
                                   .background(Tok::color(Tk::kColorBgCard))
                                   .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
               [] {
                   Column(Mod(), [] {
                       for (int i = 0; i < 12; ++i)
                           Text(L"overlay 极细滚动条不占内容宽 · #" + std::to_wstring(i + 1), Mod().padding(10.f, 4.f));
                   });
               });
        Text(TextProps{ L"默认 overlay 模式：滚动条悬浮在内容之上，内容宽度恒定",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L13() {
    Column(Mod().gapSize(8.f), [] {
        Column(Mod().padding(12.f).radius(4.f).background(Tok::color(Tk::kColorPrimarySubtle))
                    .border(Tok::color(Tk::kColorPrimary), 1.f),
               [] {});
        Text(TextProps{ L"空 Column + padding 12 应为 24×24（上方靛蓝方块可见即正确）",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L14() {
    Column(Mod().gapSize(8.f), [] {
        Row(Mod().fixedWidth(200.f).background(Tok::color(Tk::kColorBgCard))
                 .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).padding(4.f),
            [] {
                Box(Mod().minSize(300.f, 28.f).radius(4.f).background(Tok::color(Tk::kColorDangerSubtle))
                        .border(Tok::color(Tk::kColorDanger), 1.f),
                    [] { Text(L"minWidth 300 溢出父宽 200", Mod().padding(8.f, 4.f)); });
            });
        Text(TextProps{ L"子节点声明 minWidth 300 时突破 200 父宽约束且不触发负尺寸",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L15() {
    Column(Mod().gapSize(8.f), [] {
        Row(Mod().gapSize(12.f).padding(12.f).background(Tok::color(Tk::kColorBgCard))
                 .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
            [] {
                Box(Mod().size(120.f, 42.f).border(Tok::color(Tk::kColorBorderBase), 1.f));
                Box(Mod().size(120.f, 42.f).border(Tok::color(Tk::kColorPrimary), 1.f).radius(6.f));
                Box(Mod().size(120.f, 42.f).radius(6.f).background(Tok::color(Tk::kColorPrimarySubtle))
                        .border(Tok::color(Tk::kColorBorderLight), 1.f));
            });
        Text(TextProps{ L"100% / 150% / 200% DPI 下 1px 描边按物理像素半偏移对齐，四边深浅一致",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L16() {
    Column(Mod().gapSize(8.f), [] {
        Row(Mod().fixedWidth(500.f).gapSize(8.f).wrapItems(true)
                 .background(Tok::color(Tk::kColorBgCard))
                 .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f).padding(8.f),
            [] {
                for (int i = 0; i < 5; ++i) {
                    Box(Mod().fixedWidth(120.f).fixedHeight(28.f).radius(4.f)
                            .background(Tok::color(Tk::kColorPrimarySubtle)),
                        [i] { Text(L"折行项 " + std::to_wstring(i + 1), Mod().padding(8.f, 4.f)); });
                }
            });
        Text(TextProps{ L"5 × 120 + gap 8 在 500 内自动折行：行内不再拉伸，行距 8",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L17() {
    Column(Mod().gapSize(8.f), [] {
        Scroll(ScrollProps{ .axis = Orientation::Horizontal },
               Mod().fixedWidth(360.f).fixedHeight(56.f).background(Tok::color(Tk::kColorBgCard))
                    .border(Tok::color(Tk::kColorBorderLight), 1.f).radius(6.f),
               [] {
                   Row(Mod().gapSize(8.f).padding(8.f).alignItems(Align::Center), [] {
                       for (int i = 0; i < 10; ++i) {
                           Box(Mod().growWeight(1.f).fixedHeight(28.f).radius(4.f)
                                   .background(Tok::color(Tk::kColorPrimarySubtle)),
                               [i] { Text(L"item-" + std::to_wstring(i + 1), Mod().padding(10.f, 4.f)); });
                       }
                   });
               });
        Text(TextProps{ L"无界主轴下 grow 自动失效：子项按自然宽度排列，不出现无穷大",
                        Tk::kFontBase, Tk::kColorTextSecondary });
    });
}

void L18() {
    auto zoomActive = UseState<bool>(false);
    auto fontPx = UseState<float>(16.f);

    Column(Mod().gapSize(12.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(10.f).alignItems(Align::Center), [&] {
            Button({ .label = zoomActive.get() ? L"停止字号连续缩放" : L"启动字号连续缩放 (11→38px)",
                     .type = zoomActive.get() ? ButtonType::Danger : ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [zoomActive]() mutable { zoomActive.set(!zoomActive.get()); } });
            Button({ .label = L"步进字号 +3px",
                     .size = ControlSize::Sm,
                     .onClick = [fontPx]() mutable {
                         const float next = fontPx.get() >= 36.f ? 11.f : fontPx.get() + 3.f;
                         fontPx.set(next);
                     } });
            wchar_t szBuf[48];
            std::swprintf(szBuf, 48, L"当前字号 %.1fpx · 节点体积 %zu B",
                          fontPx.get(), el::detail::nodeByteSize());
            Text(TextProps{ szBuf, Tk::kFontBase, Tk::kColorTextSecondary });
        });

        // 1. 动态字号文本压测区（驱动 Vulkan 双区图集 Transient 区与帧首紧缩）
        PaintBox(
            { .measure = [](Constraints c) { return Size{ std::min(c.availableWidth(680.f), 680.f), 84.f }; },
              .paint = [zoom = zoomActive.get(), curPx = fontPx.get()](Canvas& c, Rect r) {
                  float px = curPx;
                  if (zoom) {
                      const float u = sampleLoop(animationNowMs(), 2600.0, RepeatMode::PingPong, Easing::EaseInOut);
                      px = 11.f + u * 27.f;
                      requestPaintFrame();
                  }
                  c.fillRoundRect(r, 6.f, Tok::color(Tk::kColorBgCard));
                  c.strokeRoundRect(r, 6.f, Tok::color(Tk::kColorBorderLight), 1.f);
                  FontSpec font = Tok::font(Tk::kFontBase);
                  font.size = px;
                  paintText(c, L"Vulkan 双区字形图集压测 0123456789 ABCDEFG 汉字字号平滑缩放",
                            font, r.inset(12.f), Tok::color(Tk::kColorTextPrimary), Align::Start, false, true);
              } },
            Mod().fixedWidth(680.f).fixedHeight(84.f));

        // 2. 空心大边框（直角 4 条同批合批 + 超大圆角 4 带裁剪）与纯色叶子免离屏透明条
        Row(Mod().gapSize(12.f).alignItems(Align::Start), [] {
            Box(Mod().size(320.f, 200.f).border(Tok::color(Tk::kColorPrimary), 2.f).padding(12.f), [] {
                Column(Mod().gapSize(8.f), [] {
                    Text(L"直角大边框 (320×200, r=0)：拆为 4 条 FillRect 同批零额外 DrawCall");
                    Row(Mod().gapSize(6.f), [] {
                        for (int i = 1; i <= 6; ++i) {
                            Box(Mod().size(38.f, 22.f).radius(4.f)
                                    .background(Tok::color(Tk::kColorPrimary))
                                    .opacity(static_cast<float>(i) / 6.f));
                        }
                    });
                    Text(TextProps{ L"上方 6 枚纯色叶子透明度方块直接缩放 alpha，零离屏 RT",
                                    Tk::kFontBase, Tk::kColorTextSecondary });
                });
            });
            Box(Mod().size(340.f, 320.f).radius(14.f).border(Tok::color(Tk::kColorSuccess), 2.f).padding(14.f), [] {
                Column(Mod().gapSize(6.f), [] {
                    Text(L"超大圆角空心边框 (340×320, r=14)");
                    Text(TextProps{ L"Vulkan 下自动按 4 条互不重叠 scissor 带挖空大面积中心像素",
                                    Tk::kFontBase, Tk::kColorTextSecondary });
                });
            });
        });
    });
}

const bench::PageInfo kPages[] = {
    { L"L01", L"行与弹性", L"Row 交叉轴居中", L"按钮垂直居中，行高受 64 约束", &L01 },
    { L"L02", L"行与弹性", L"主轴 grow 分配", L"可用宽度扣除固定项与间距后按 1:2 分配", &L02 },
    { L"L03", L"行与弹性", L"父宽不足收缩", L"可增长项收缩且不为负，固定项保持 100", &L03 },
    { L"L04", L"行与弹性", L"padding 与 gap", L"内容区宽 248，首元素无前置 gap", &L04 },
    { L"L05", L"文本与叠放", L"长中文换行", L"高度 = 实际折行数 × 行高", &L05 },
    { L"L06", L"文本与叠放", L"单行省略", L"超出宽度截断并以省略号结尾，保持单行高", &L06 },
    { L"L07", L"文本与叠放", L"Row 内文本 grow", L"文本获得剩余宽度并正确自动换行", &L07 },
    { L"L08", L"文本与叠放", L"Stack 叠放", L"子节点叠放不撑大容器尺寸", &L08 },
    { L"L09", L"网格与滚动", L"Grid 轨道", L"固定轨道 80 与 1*:2* 权重轨道精确对齐", &L09 },
    { L"L10", L"网格与滚动", L"虚拟滚动", L"1000 行列表中仅发射可视窗口与缓冲行", &L10 },
    { L"L11", L"网格与滚动", L"嵌套滚动", L"内层滚动到边界后将滚轮交回外层", &L11 },
    { L"L12", L"网格与滚动", L"滚动条 overlay", L"极细悬浮滚动条不挤占内容宽度", &L12 },
    { L"L13", L"边界与折行", L"空容器尺寸", L"空 Column + padding 12 测量为 24×24", &L13 },
    { L"L14", L"边界与折行", L"minWidth 溢出", L"子节点 300 突破父宽 200 约束", &L14 },
    { L"L15", L"边界与折行", L"1px 边框 DPI", L"整数物理像素对齐，四边粗细深浅一致", &L15 },
    { L"L16", L"边界与折行", L"多行折行", L"超宽自动换行，行内不跨行借贷空间", &L16 },
    { L"L17", L"边界与折行", L"无界主轴 grow", L"横向滚动内 grow 退化为自然宽度，无 ∞", &L17 },
    { L"L18", L"渲染与显存", L"双区图集与大边框", L"动态字号缩放防图集泄漏 + 空心大边框挖空 + 纯色叶子免离屏", &L18 },
};

}  // namespace

namespace bench {

const PageInfo* pages(std::size_t* count) {
    if (count) *count = sizeof(kPages) / sizeof(kPages[0]);
    return kPages;
}

}  // namespace bench
