// 组件规范 · 图表组：对标 ECharts 官方示例站（echarts.apache.org/examples）的双列画廊复刻。
// 覆盖 7 大图种共 45 张经典实时画廊卡片，每页支持一键刷新全部数据观察 ECharts 级形变动画。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <cmath>
#include <iterator>
#include <string>
#include <vector>

namespace showcase {
namespace {

double pseudoRand(uint32_t seed, double lo, double hi) {
    uint32_t x = seed * 747796405u + 2891336453u;
    x = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
    x = (x >> 22u) ^ x;
    const double u = static_cast<double>(x & 0xFFFFu) / 65535.0;
    return lo + (hi - lo) * u;
}

// 统一 ECharts 画廊卡片：圆角卡片画布 + 底部中英文图注（贴合官方示例画廊视觉）
template <typename ChartFn>
void GalleryCard(const wchar_t* title, const wchar_t* sub, ChartFn&& chartBody) {
    Column(Mod().radius(8.f).background(Tok::color(Tk::kColorBgCard))
               .border(Tok::color(Tk::kColorBorderLight), 1.f),
           [&] {
               Box(Mod().padding(4.f, 4.f, 4.f, 0.f), std::forward<ChartFn>(chartBody));
               Box(Mod().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));
               Column(Mod().padding(12.f, 8.f, 12.f, 10.f).gapSize(2.f), [&] {
                   StyledText(title, makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary, Mod(), Align::Start, 1);
                   StyledText(sub, makeMono(11.f), Tk::kColorTextPlaceholder, Mod(), Align::Start, 1);
               });
           });
}

static constexpr GridTrack kGalleryCols[2] = { { 1.f, true }, { 1.f, true } };

// ============================================================
// 1. 折线图 LineChart 画廊（9 个 ECharts 经典复刻）
// ============================================================

void demoLineGalleryMain() {
    auto seed = UseState<uint32_t>(1u);
    const uint32_t s = seed.get();

    std::vector<double> d1(7), d2(7), d3(7), d4(7);
    for (size_t i = 0; i < 7; ++i) {
        const uint32_t k = s * 31u + static_cast<uint32_t>(i) * 7u;
        d1[i] = std::round(pseudoRand(k + 1u, 110.0, 260.0));
        d2[i] = std::round(pseudoRand(k + 2u, 140.0, 320.0));
        d3[i] = std::round(pseudoRand(k + 3u, 80.0, 210.0));
        d4[i] = std::round(pseudoRand(k + 4u, 160.0, 390.0));
    }
    static const std::vector<std::wstring> kWeek = { L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun" };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新全部示例数据", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1u); }, .iconName = L"refresh" });
            StyledText(L"点击刷新观察 8 张画廊卡片同步形变，悬停可体验阻尼 Tooltip 与图例显隐",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            // 1. Basic Line
            GalleryCard(L"基础折线图", L"Basic Line Chart", [&] {
                LineChart({
                    .xCategories = kWeek,
                    .series = { { .name = L"访问量", .data = d1, .smooth = false } },
                    .legend = { .show = false },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 2. Smoothed Line
            GalleryCard(L"基础平滑折线图", L"Smoothed Line Chart", [&] {
                LineChart({
                    .xCategories = kWeek,
                    .series = { { .name = L"平滑趋势", .data = d2, .smooth = true } },
                    .legend = { .show = false },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 3. Basic Area
            GalleryCard(L"基础面积图", L"Basic Area Chart", [&] {
                LineChart({
                    .xCategories = kWeek,
                    .series = { { .name = L"日活", .data = d4, .smooth = true, .areaFill = true, .areaOpacity = 0.28f } },
                    .legend = { .show = false },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 4. Stacked Line + EndLabel
            GalleryCard(L"折线图堆叠（含线尾标签）", L"Stacked Line + EndLabel", [&] {
                LineChart({
                    .xCategories = kWeek,
                    .series = {
                        { .name = L"邮件", .data = d3, .stack = L"s", .endLabel = true },
                        { .name = L"联盟", .data = d1, .stack = L"s", .symbol = ChartSymbol::Diamond },
                        { .name = L"搜索", .data = d2, .stack = L"s", .symbol = ChartSymbol::Triangle, .endLabel = true },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 5. Stacked Area
            GalleryCard(L"堆叠面积图", L"Stacked Area Chart", [&] {
                LineChart({
                    .xCategories = kWeek,
                    .series = {
                        { .name = L"直达", .data = d3, .smooth = true, .areaFill = true, .stack = L"a" },
                        { .name = L"营销", .data = d1, .smooth = true, .areaFill = true, .stack = L"a" },
                        { .name = L"搜索", .data = d2, .smooth = true, .areaFill = true, .stack = L"a" },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 6. Step Line
            GalleryCard(L"阶梯折线图（Start / Middle / End）", L"Step Line + Multi-Symbol", [&] {
                LineChart({
                    .xCategories = kWeek,
                    .series = {
                        { .name = L"Start",  .data = d3, .stepMode = LineStepMode::Start,  .symbol = ChartSymbol::Rect },
                        { .name = L"Middle", .data = d1, .stepMode = LineStepMode::Middle, .symbol = ChartSymbol::Triangle },
                        { .name = L"End",    .data = d4, .stepMode = LineStepMode::End,    .symbol = ChartSymbol::Diamond },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 7. Temperature Change + Markers + VisualPieces
            GalleryCard(L"阈值分段着色与标注", L"MarkLine / MarkPoint / MarkArea / VisualMap", [&] {
                std::vector<double> temps(7);
                for (size_t i = 0; i < 7; ++i) temps[i] = std::round(pseudoRand(s * 19u + static_cast<uint32_t>(i) * 5u, 36.0, 94.0));
                LineChart({
                    .xCategories = kWeek,
                    .series = { { .name = L"温度", .data = temps, .smooth = true, .areaFill = true, .areaOpacity = 0.18f } },
                    .yAxis = { .name = L"°C", .min = 0.0, .max = 100.0 },
                    .legend = { .show = false },
                    .markLines = {
                        { .kind = ChartMarkKind::Average, .color = Color::rgb(0x567799u) },
                        { .kind = ChartMarkKind::Value, .value = 75.0, .label = L"75°C", .color = Color::rgb(0xE5484Du) },
                    },
                    .markPoints = {
                        { .kind = ChartMarkKind::Max, .seriesIndex = 0, .color = Color::rgb(0xE5484Du) },
                        { .kind = ChartMarkKind::Min, .seriesIndex = 0, .color = Color::rgb(0x3FBE95u) },
                    },
                    .markAreas = { { .from = 75.0, .to = 100.0, .label = L"高温区", .color = Color::argbV(0x20u, 0xE5484Du) } },
                    .visualPieces = {
                        { -1e9, 55.0, Color::rgb(0x3FBE95u) },
                        { 55.0, 75.0, Color::rgb(0xFF994Du) },
                        { 75.0, 1e9,  Color::rgb(0xE5484Du) },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 8. Log Axis
            GalleryCard(L"对数轴示例", L"Log Axis + Minor SplitLine", [&] {
                LineChart({
                    .xCategories = { L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8" },
                    .series = {
                        { .name = L"3ⁿ", .data = { 1, 3, 9, 27, 81, 247, 741, 2223 }, .symbol = ChartSymbol::Circle },
                        { .name = L"2ⁿ", .data = { 1, 2, 4, 8, 16, 32, 64, 128 }, .dashed = true, .symbol = ChartSymbol::Rect },
                    },
                    .yAxis = { .type = ChartAxisType::Log, .showMinorGrid = true },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });
        });
    });
}

void demoLineGalleryDataZoom() {
    static const std::vector<double> kTs = [] {
        std::vector<double> v;
        for (int i = 0; i < 60; ++i) v.push_back(1795478400.0 + i * 1800.0);
        return v;
    }();
    static const std::vector<double> kFlow = [] {
        std::vector<double> v;
        for (int i = 0; i < 60; ++i) {
            if (i == 27) { v.push_back(kChartAuto); continue; }
            v.push_back(std::round((52.0 + 28.0 * std::sin(i * 0.25) + 12.0 * std::cos(i * 0.6)) * 10.0) / 10.0);
        }
        return v;
    }();

    GalleryCard(L"大数据量时间轴面积图（滚轮缩放 / 拖拽平移 / 缩略滑块 / NaN 断线）",
                L"Large Scale Time-Axis Area Chart with DataZoom", [&] {
                    LineChart({
                        .series = { { .name = L"入站流量", .data = kFlow, .smooth = true, .areaFill = true, .showSymbol = false } },
                        .xAxis = { .type = ChartAxisType::Time },
                        .yAxis = { .name = L"MB/s" },
                        .xValues = kTs,
                        .dataZoom = { .enabled = true, .inside = true, .slider = true, .startPct = 12.f, .endPct = 76.f },
                    }, Mod().fixedHeight(265.f).growWeight(1.f));
                });
}

// ============================================================
// 2. 柱状图 BarChart 画廊（9 个 ECharts 经典复刻）
// ============================================================

void demoBarGalleryMain() {
    auto seed = UseState<uint32_t>(1u);
    auto raceRound = UseState<uint32_t>(1u);
    const uint32_t s = seed.get();
    const uint32_t rr = raceRound.get();

    static const std::vector<std::wstring> kWeek = { L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun" };
    std::vector<double> v1(7), v2(7), v3(7);
    for (size_t i = 0; i < 7; ++i) {
        const uint32_t k = s * 29u + static_cast<uint32_t>(i) * 11u;
        v1[i] = std::round(pseudoRand(k + 1u, 60.0, 210.0));
        v2[i] = std::round(pseudoRand(k + 2u, 45.0, 175.0));
        v3[i] = std::round(pseudoRand(k + 3u, 30.0, 140.0));
    }

    std::vector<double> raceVals(6);
    for (size_t i = 0; i < 6; ++i) {
        raceVals[i] = std::round(pseudoRand(rr * 47u + static_cast<uint32_t>(i) * 19u, 140.0, 960.0));
    }
    static const std::vector<Color> kSingleColors = {
        Color{ 0u }, Color{ 0u }, Color::rgb(0xA90000u), Color{ 0u }, Color{ 0u }, Color{ 0u }, Color{ 0u },
    };
    static const std::vector<Color> kRaceColors = {
        Color::rgb(0x567799u), Color::rgb(0xFF994Du), Color::rgb(0x0CA8DFu),
        Color::rgb(0x3FBE95u), Color::rgb(0xFFD10Au), Color::rgb(0xFB628Bu),
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新柱图数据", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1u); }, .iconName = L"refresh" });
            Button({ .label = L"推进动态排序下一轮", .size = ControlSize::Sm,
                     .onClick = [raceRound] { raceRound.set(raceRound.peek() + 1u); }, .iconName = L"play" });
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            // 1. Bar with Background
            GalleryCard(L"带背景色的柱状图", L"Bar with Background", [&] {
                BarChart({
                    .categories = kWeek,
                    .series = { { .name = L"销量", .data = v1, .showBackground = true, .borderRadius = 4.f } },
                    .legend = { .show = false },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 2. Set Style of Single Bar
            GalleryCard(L"自定义单个柱子颜色", L"Set Style of Single Bar", [&] {
                BarChart({
                    .categories = kWeek,
                    .series = { { .name = L"指标", .data = v1, .showValues = true, .itemColors = kSingleColors } },
                    .legend = { .show = false },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 3. Grouped Gradient Bar
            GalleryCard(L"分组渐变柱状图", L"Grouped Gradient Bar", [&] {
                BarChart({
                    .categories = { L"华东", L"华南", L"华北", L"西南", L"海外" },
                    .series = {
                        { .name = L"云服务", .data = { v1[0], v1[1], v1[2], v1[3], v1[4] }, .gradient = true },
                        { .name = L"授权",   .data = { v2[0], v2[1], v2[2], v2[3], v2[4] }, .gradient = true },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 4. Stacked Column + Inside Labels
            GalleryCard(L"堆叠柱状图（柱内标签）", L"Stacked Column Chart", [&] {
                BarChart({
                    .categories = { L"Q1", L"Q2", L"Q3", L"Q4" },
                    .series = {
                        { .name = L"直达", .data = { v1[0], v1[1], v1[2], v1[3] }, .stack = L"s", .showValues = true, .labelPos = BarLabelPos::Inside },
                        { .name = L"营销", .data = { v2[0], v2[1], v2[2], v2[3] }, .stack = L"s", .showValues = true, .labelPos = BarLabelPos::Inside },
                        { .name = L"搜索", .data = { v3[0], v3[1], v3[2], v3[3] }, .stack = L"s", .showValues = true, .labelPos = BarLabelPos::Inside },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 5. World Population Horizontal Bar
            GalleryCard(L"世界人口总量（横向条形图）", L"World Population Horizontal Bar", [&] {
                BarChart({
                    .categories = { L"巴西", L"印尼", L"美国", L"印度", L"中国" },
                    .series = {
                        { .name = L"2021", .data = { 214, 273, 331, 1393, 1412 } },
                        { .name = L"2025", .data = { 218, 281, 340, 1450, 1409 } },
                    },
                    .horizontal = true,
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 6. Stacked Horizontal Bar
            GalleryCard(L"堆叠条形图", L"Stacked Horizontal Bar", [&] {
                BarChart({
                    .categories = { L"Mon", L"Tue", L"Wed", L"Thu", L"Fri" },
                    .series = {
                        { .name = L"直达", .data = { 320, 302, 301, 334, 390 }, .stack = L"t", .showValues = true, .labelPos = BarLabelPos::Inside },
                        { .name = L"邮件", .data = { 120, 132, 101, 134, 90 },  .stack = L"t", .showValues = true, .labelPos = BarLabelPos::Inside },
                        { .name = L"广告", .data = { 220, 182, 191, 234, 290 }, .stack = L"t", .showValues = true, .labelPos = BarLabelPos::Inside },
                    },
                    .horizontal = true,
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 7. Signed Bar + Markers + VisualPieces
            GalleryCard(L"正负交错柱图 + 标注", L"Signed Bar + MarkLine / MarkPoint", [&] {
                BarChart({
                    .categories = kWeek,
                    .series = { { .name = L"净变化", .data = { 34, -18, 52, -12, 41, 66, -9 }, .showValues = true, .barMaxWidth = 26.f } },
                    .legend = { .show = false },
                    .markLines = { { .kind = ChartMarkKind::Average, .color = Color::rgb(0x567799u) } },
                    .markPoints = { { .kind = ChartMarkKind::Max, .color = Color::rgb(0x3FBE95u) },
                                    { .kind = ChartMarkKind::Min, .color = Color::rgb(0xE5484Du) } },
                    .visualPieces = { { -1e9, 0.0, Color::rgb(0xE5484Du) }, { 0.0, 1e9, Color::rgb(0x3FBE95u) } },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            // 8. Racing Bar
            GalleryCard(L"动态排序柱状图（Bar Race）", L"Realtime Sort Horizontal Bar", [&] {
                BarChart({
                    .categories = { L"C++", L"Rust", L"Go", L"TS", L"Python", L"Zig" },
                    .series = { { .name = L"热度", .data = raceVals, .gradient = true, .showValues = true,
                                  .itemColors = kRaceColors, .barMaxWidth = 18.f } },
                    .legend = { .show = false },
                    .horizontal = true,
                    .realtimeSort = true,
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });
        });
    });
}

void demoBarGalleryDataZoom() {
    static const std::vector<std::wstring> kDays = [] {
        std::vector<std::wstring> d;
        for (int i = 1; i <= 30; ++i) d.push_back(L"11/" + std::to_wstring(i));
        return d;
    }();
    static const std::vector<double> kOrders = [] {
        std::vector<double> v;
        for (int i = 0; i < 30; ++i) v.push_back(std::round(pseudoRand(77u + static_cast<uint32_t>(i) * 5u, 80.0, 420.0)));
        return v;
    }();

    GalleryCard(L"特性示例：渐变色 阴影 点击缩放（30 日 DataZoom）", L"Bar Chart with DataZoom Slider", [&] {
        BarChart({
            .categories = kDays,
            .series = { { .name = L"日订单", .data = kOrders, .gradient = true, .borderRadius = 3.f } },
            .yAxis = { .name = L"单" },
            .dataZoom = { .enabled = true, .inside = true, .slider = true, .startPct = 0.f, .endPct = 55.f },
        }, Mod().fixedHeight(260.f).growWeight(1.f));
    });
}

// ============================================================
// 3. 饼图 PieChart 画廊（10 张 ECharts 官方标杆全复刻！）
// ============================================================

void demoPieGalleryAll() {
    auto seed = UseState<uint32_t>(1u);
    const uint32_t s = seed.get();

    static const std::vector<std::wstring> kSrc = { L"Search Engine", L"Direct", L"Email", L"Union Ads", L"Video Ads" };
    std::vector<PieItem> mainItems;
    for (size_t i = 0; i < kSrc.size(); ++i) {
        mainItems.push_back(PieItem{
            .name = kSrc[i],
            .value = std::round(pseudoRand(s * 31u + static_cast<uint32_t>(i) * 13u, 260.0, 1080.0)),
            .selected = (i == 0),
        });
    }
    std::vector<PieItem> roseItems;
    for (int i = 0; i < 7; ++i) {
        roseItems.push_back(PieItem{
            .name = L"rose " + std::to_wstring(i + 1),
            .value = std::round(pseudoRand(s * 43u + static_cast<uint32_t>(i) * 11u, 16.0, 48.0)),
        });
    }
    static const std::vector<PieItem> kCustomRed = {
        { .name = L"Search", .value = 400, .color = Color::rgb(0xEC7D7Du) },
        { .name = L"Direct", .value = 335, .color = Color::rgb(0xDC5858u) },
        { .name = L"Email",  .value = 310, .color = Color::rgb(0xC23D3Du) },
        { .name = L"Union",  .value = 274, .color = Color::rgb(0xA32C2Cu) },
        { .name = L"Video",  .value = 235, .color = Color::rgb(0x821E1Eu) },
    };
    static const std::vector<PieItem> kTexBlue = {
        { .name = L"Search", .value = 1048, .color = Color::rgb(0x6D9CEBu) },
        { .name = L"Direct", .value = 735,  .color = Color::rgb(0x85B1F2u) },
        { .name = L"Email",  .value = 580,  .color = Color::rgb(0x5282D6u) },
        { .name = L"Union",  .value = 484,  .color = Color::rgb(0x9BC2F7u) },
    };
    static const std::vector<PieItem> kNestedIn = {
        { .name = L"直达", .value = 1548, .color = Color::rgb(0x567799u) },
        { .name = L"营销", .value = 775,  .color = Color::rgb(0x3FBE95u) },
        { .name = L"搜索", .value = 679,  .color = Color::rgb(0xFF994Du) },
    };
    static const std::vector<PieItem> kNestedOut = {
        { .name = L"官网", .value = 1048 }, { .name = L"移动", .value = 500 }, { .name = L"邮件", .value = 310 },
        { .name = L"活动", .value = 234 },  { .name = L"联盟", .value = 231 }, { .name = L"百度", .value = 320 },
        { .name = L"谷歌", .value = 220 },  { .name = L"必应", .value = 139 },
    };
    static const std::vector<PieItem> kMany12 = {
        { .name = L"华东一", .value = 120 }, { .name = L"华东二", .value = 95 },  { .name = L"华南一", .value = 110 },
        { .name = L"华北一", .value = 88 },  { .name = L"西南",   .value = 76 },  { .name = L"华中",   .value = 64 },
        { .name = L"东北",   .value = 52 },  { .name = L"西北",   .value = 48 },  { .name = L"香港",   .value = 92 },
        { .name = L"新加坡", .value = 84 },  { .name = L"法兰克福", .value = 70 }, { .name = L"美西", .value = 105 },
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新全部饼图占比", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1u); }, .iconName = L"refresh" });
            StyledText(L"完整复刻 ECharts 官方饼图画廊 10 大形态（点击图例或扇区体验实时形变与弹出动画）",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            // 1. Referer of a Website
            GalleryCard(L"某站点用户访问来源", L"Referer of a Website (Click to Pop)", [&] {
                PieChart({
                    .items = mainItems,
                    .legend = { .show = true, .position = ChartLegendPos::Left },
                    .innerRadiusRatio = 0.f,
                    .padAngleDeg = 0.f,
                    .showLabels = true,
                    .selectedMode = PieSelectedMode::Single,
                    .selectedOffset = 10.f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 2. Doughnut with Rounded Corner
            GalleryCard(L"圆角环形图", L"Doughnut Chart with Rounded Corner", [&] {
                PieChart({
                    .items = mainItems,
                    .legend = { .show = true, .position = ChartLegendPos::Top },
                    .innerRadiusRatio = 0.50f,
                    .padAngleDeg = 1.5f,
                    .showLabels = false,
                    .centerTitle = L"圆角环",
                    .centerValue = L"100%",
                    .borderRadius = 8.f,
                    .borderWidth = 2.f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 3. Doughnut Chart
            GalleryCard(L"环形图", L"Doughnut Chart", [&] {
                PieChart({
                    .items = mainItems,
                    .legend = { .show = true, .position = ChartLegendPos::Top },
                    .innerRadiusRatio = 0.52f,
                    .padAngleDeg = 0.f,
                    .showLabels = false,
                    .centerTitle = L"悬停查看",
                    .centerValue = L"5 渠道",
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 4. Half Doughnut Chart
            GalleryCard(L"半环形图", L"Half Doughnut Chart (-180° → 0°)", [&] {
                PieChart({
                    .items = mainItems,
                    .legend = { .show = true, .position = ChartLegendPos::Top },
                    .innerRadiusRatio = 0.46f,
                    .outerRadiusRatio = 0.86f,
                    .padAngleDeg = 1.5f,
                    .startAngleDeg = -180.f,
                    .showLabels = true,
                    .centerTitle = L"半圆占比",
                    .centerValue = L"100%",
                    .endAngleDeg = 0.f,
                    .borderRadius = 4.f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 5. Pie with padAngle
            GalleryCard(L"饼图扇区间隙", L"Pie with padAngle (5.5°)", [&] {
                PieChart({
                    .items = mainItems,
                    .legend = { .show = true, .position = ChartLegendPos::Top },
                    .innerRadiusRatio = 0.48f,
                    .padAngleDeg = 5.5f,
                    .showLabels = false,
                    .borderRadius = 6.f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 6. Customized Pie
            GalleryCard(L"饼图自定义样式", L"Customized Pie (Monochrome Rose)", [&] {
                PieChart({
                    .items = kCustomRed,
                    .legend = { .show = false },
                    .innerRadiusRatio = 0.f,
                    .padAngleDeg = 0.f,
                    .roseType = PieRoseType::Radius,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 7. Texture on Pie Chart
            GalleryCard(L"饼图纹理", L"Texture on Pie Chart (Vector Hatch)", [&] {
                PieChart({
                    .items = kTexBlue,
                    .legend = { .show = false },
                    .innerRadiusRatio = 0.f,
                    .padAngleDeg = 0.f,
                    .borderColor = Color::rgb(0x2B4C8Cu),
                    .borderWidth = 1.4f,
                    .hatchPattern = true,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 8. Nightingale Radius
            GalleryCard(L"南丁格尔玫瑰图 · 半径模式", L"Nightingale Chart (Radius)", [&] {
                PieChart({
                    .items = roseItems,
                    .legend = { .show = false },
                    .innerRadiusRatio = 0.16f,
                    .padAngleDeg = 1.5f,
                    .roseType = PieRoseType::Radius,
                    .borderRadius = 6.f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 9. Nested Pies
            GalleryCard(L"嵌套环形图", L"Nested Pies (Inner + Outer)", [&] {
                PieChart({
                    .items = kNestedOut,
                    .legend = { .show = false },
                    .innerRadiusRatio = 0.56f,
                    .padAngleDeg = 1.2f,
                    .borderRadius = 4.f,
                    .innerItems = kNestedIn,
                    .nestedRadiusRatio = 0.44f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            // 10. Scrollable Legend + Inside Label
            GalleryCard(L"可滚动图例与扇内标签", L"Pie with Scrollable Legend + Area Rose", [&] {
                PieChart({
                    .items = kMany12,
                    .legend = { .show = true, .position = ChartLegendPos::Top, .scrollable = true },
                    .innerRadiusRatio = 0.34f,
                    .padAngleDeg = 1.2f,
                    .borderRadius = 4.f,
                    .labelPos = PieLabelPos::Inside,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });
        });
    });
}

// ============================================================
// 4. 散点图 ScatterChart 画廊（7 个 ECharts 经典复刻）
// ============================================================

void demoScatterGalleryAll() {
    auto seed = UseState<uint32_t>(1u);
    const uint32_t s = seed.get();

    auto gen = [&](uint32_t base, double cx, double cy, int cnt, const wchar_t* tag) {
        std::vector<ScatterPoint> pts;
        pts.reserve(static_cast<size_t>(cnt));
        for (int i = 0; i < cnt; ++i) {
            const uint32_t k = s * 41u + base + static_cast<uint32_t>(i) * 9u;
            pts.push_back(ScatterPoint{
                .x = std::round((cx + pseudoRand(k + 1u, -24.0, 26.0)) * 10.0) / 10.0,
                .y = std::round((cy + pseudoRand(k + 2u, -22.0, 24.0)) * 10.0) / 10.0,
                .size = std::round(pseudoRand(k + 3u, 12.0, 95.0)),
                .label = std::wstring(tag) + L" #" + std::to_wstring(i + 1),
            });
        }
        return pts;
    };

    const auto ptsA = gen(100u, 38.0, 62.0, 14, L"A");
    const auto ptsB = gen(200u, 68.0, 44.0, 14, L"B");
    const auto ptsC = gen(300u, 52.0, 76.0, 10, L"C");

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新全部散点分布", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1u); }, .iconName = L"refresh" });
            StyledText(L"覆盖基础散点、多形状分组、气泡图、象限均值线、视觉分色、对数散点与 DataZoom",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"基础散点图", L"Basic Scatter Chart", [&] {
                ScatterChart({
                    .series = { { .name = L"样本", .points = ptsA, .minRadius = 5.5f } },
                    .legend = { .show = false },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            GalleryCard(L"多形状分组散点图", L"Multi-Symbol Scatter (Circle/Diamond/Triangle)", [&] {
                ScatterChart({
                    .series = {
                        { .name = L"集群 A", .points = ptsA, .minRadius = 5.f, .symbol = ChartSymbol::Circle },
                        { .name = L"集群 B", .points = ptsB, .minRadius = 5.f, .symbol = ChartSymbol::Diamond },
                        { .name = L"集群 C", .points = ptsC, .minRadius = 5.f, .symbol = ChartSymbol::Triangle },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            GalleryCard(L"气泡图（第三维半径映射）", L"Bubble Chart", [&] {
                ScatterChart({
                    .series = {
                        { .name = L"核心集群", .points = ptsA, .bubble = true, .minRadius = 4.5f, .maxRadius = 17.f },
                        { .name = L"边缘集群", .points = ptsB, .bubble = true, .minRadius = 4.5f, .maxRadius = 17.f },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            GalleryCard(L"象限均值分布图", L"Quadrant Scatter (MarkLine + MarkArea)", [&] {
                ScatterChart({
                    .series = {
                        { .name = L"组 A", .points = ptsA, .minRadius = 5.f },
                        { .name = L"组 B", .points = ptsB, .minRadius = 5.f },
                    },
                    .markLines = {
                        { .kind = ChartMarkKind::Average, .seriesIndex = -1, .isXAxis = false, .color = Color::rgb(0x567799u) },
                        { .kind = ChartMarkKind::Average, .seriesIndex = -1, .isXAxis = true,  .color = Color::rgb(0xFF994Du) },
                    },
                    .markAreas = { { .from = 60.0, .to = 100.0, .label = L"高吞吐区", .color = Color::argbV(0x18u, 0x3FBE95u) } },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            GalleryCard(L"视觉分段着色散点", L"VisualMap Piecewise Scatter", [&] {
                ScatterChart({
                    .series = { { .name = L"评分", .points = ptsA, .bubble = true, .minRadius = 5.f, .maxRadius = 14.f } },
                    .legend = { .show = false },
                    .visualPieces = {
                        { -1e9, 50.0, Color::rgb(0x0CA8DFu) },
                        { 50.0, 70.0, Color::rgb(0xFF994Du) },
                        { 70.0, 1e9,  Color::rgb(0xFB628Bu) },
                    },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });

            GalleryCard(L"对数坐标散点图", L"Log Scale Scatter", [&] {
                ScatterChart({
                    .series = { { .name = L"幂律分布", .points = {
                        { 2, 8 }, { 5, 22 }, { 12, 65 }, { 28, 180 }, { 65, 520 },
                        { 140, 1450 }, { 320, 4100 }, { 780, 11800 },
                    }, .minRadius = 5.5f, .symbol = ChartSymbol::Rect } },
                    .xAxis = { .type = ChartAxisType::Log },
                    .yAxis = { .type = ChartAxisType::Log, .showMinorGrid = true },
                    .legend = { .show = false },
                }, Mod().fixedHeight(225.f).growWeight(1.f));
            });
        });

        GalleryCard(L"交互缩放散点图（DataZoom 滚轮与滑块）", L"Scatter Chart with DataZoom", [&] {
            ScatterChart({
                .series = {
                    { .name = L"核心集群 A", .points = ptsA, .bubble = true },
                    { .name = L"边缘集群 B", .points = ptsB, .bubble = true, .symbol = ChartSymbol::Diamond },
                },
                .xAxis = { .name = L"延迟 (ms)" },
                .yAxis = { .name = L"QPS (k)" },
                .dataZoom = { .enabled = true, .inside = true, .slider = true },
            }, Mod().fixedHeight(255.f).growWeight(1.f));
        });
    });
}

// ============================================================
// 5. 雷达图 RadarChart 画廊（4 个 ECharts 经典复刻）
// ============================================================

void demoRadarGalleryAll() {
    auto seed = UseState<uint32_t>(1u);
    const uint32_t s = seed.get();

    std::vector<double> r1(6), r2(6), r3(6), r4(6), r5(6);
    for (size_t i = 0; i < 6; ++i) {
        const uint32_t k = s * 23u + static_cast<uint32_t>(i) * 7u;
        r1[i] = std::round(pseudoRand(k + 1u, 55.0, 96.0));
        r2[i] = std::round(pseudoRand(k + 2u, 42.0, 90.0));
        r3[i] = std::round(pseudoRand(k + 3u, 48.0, 88.0));
        r4[i] = std::round(pseudoRand(k + 4u, 38.0, 85.0));
        r5[i] = std::round(pseudoRand(k + 5u, 50.0, 92.0));
    }

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新全部雷达数据", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1u); }, .iconName = L"refresh" });
            StyledText(L"复刻 ECharts radar.html 预算开销对比、圆形蛛网、独立轴下限与可翻页多系列雷达",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            // 1. ECharts Classic Budget vs Spending (from test/radar.html)
            GalleryCard(L"基础雷达图（预算 vs 开销）", L"Basic Radar Chart (Budget vs Spending)", [&] {
                RadarChart({
                    .indicators = {
                        { L"销售", 6500 }, { L"管理", 16000 }, { L"信息技术", 30000 },
                        { L"客服", 38000 }, { L"研发", 52000 }, { L"市场", 25000 },
                    },
                    .series = {
                        { .name = L"预算分配", .values = { 4200, 3000, 20000, 35000, 50000, 18000 } },
                        { .name = L"实际开销", .values = { 5000, 14000, 28000, 26000, 42000, 21000 } },
                    },
                }, Mod().fixedHeight(255.f).growWeight(1.f));
            });

            // 2. Circular Radar + Axis Values
            GalleryCard(L"圆形雷达图 + 轴刻度值", L"Circular Radar + Axis Scale Values", [&] {
                RadarChart({
                    .indicators = {
                        { L"帧率", 100 }, { L"内存", 100 }, { L"启动", 100 },
                        { L"一致", 100 }, { L"响应", 100 }, { L"体积", 100 },
                    },
                    .series = {
                        { .name = L"当前版本", .values = r1 },
                        { .name = L"基线版本", .values = r2 },
                    },
                    .circular = true,
                    .showAxisValues = true,
                }, Mod().fixedHeight(255.f).growWeight(1.f));
            });

            // 3. Custom Min + Multi-Symbol
            GalleryCard(L"自定义下限与多形状顶点", L"Custom Indicator Min & Symbols", [&] {
                RadarChart({
                    .indicators = {
                        { L"攻击", 100, 30 }, { L"防御", 100, 30 }, { L"速度", 100, 30 },
                        { L"耐力", 100, 30 }, { L"技巧", 100, 30 }, { L"爆发", 100, 30 },
                    },
                    .series = {
                        { .name = L"方案 A", .values = r1, .areaOpacity = 0.28f, .symbol = ChartSymbol::Diamond },
                        { .name = L"方案 B", .values = r3, .areaOpacity = 0.20f, .symbol = ChartSymbol::Triangle },
                    },
                    .showAxisValues = true,
                }, Mod().fixedHeight(255.f).growWeight(1.f));
            });

            // 4. Multi-Series Scrollable Legend
            GalleryCard(L"多系列可翻页图例雷达", L"Multi-Series Scrollable Legend Radar", [&] {
                RadarChart({
                    .indicators = {
                        { L"可用性", 100 }, { L"吞吐", 100 }, { L"延迟", 100 },
                        { L"扩展", 100 }, { L"安全", 100 }, { L"成本", 100 },
                    },
                    .series = {
                        { .name = L"华东集群", .values = r1, .areaOpacity = 0.14f },
                        { .name = L"华南集群", .values = r2, .areaOpacity = 0.14f },
                        { .name = L"华北集群", .values = r3, .areaOpacity = 0.14f },
                        { .name = L"新加坡",   .values = r4, .areaOpacity = 0.14f },
                        { .name = L"法兰克福", .values = r5, .areaOpacity = 0.14f },
                    },
                    .legend = { .show = true, .position = ChartLegendPos::Top, .scrollable = true },
                }, Mod().fixedHeight(255.f).growWeight(1.f));
            });
        });
    });
}

// ============================================================
// 6. 仪表盘 GaugeChart 画廊（6 个 ECharts 经典复刻）
// ============================================================

void demoGaugeGalleryAll() {
    auto cpu = UseState<float>(68.f);
    auto mem = UseState<float>(44.f);
    auto io = UseState<float>(76.f);

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"低负载 24%", .size = ControlSize::Sm,
                     .onClick = [cpu, mem, io] { cpu.set(24.f); mem.set(32.f); io.set(18.f); } });
            Button({ .label = L"常规 62%", .size = ControlSize::Sm,
                     .onClick = [cpu, mem, io] { cpu.set(62.f); mem.set(58.f); io.set(49.f); } });
            Button({ .label = L"峰值告警 92%", .type = ButtonType::Danger, .size = ControlSize::Sm,
                     .onClick = [cpu, mem, io] { cpu.set(92.f); mem.set(84.f); io.set(88.f); } });
            Slider({ .value = cpu.get(), .min = 0.f, .max = 100.f, .step = 1.f,
                     .onChange = [cpu](float v, float) { cpu.set(v); } },
                   Mod().fixedWidth(130.f));
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            // 1. Gauge Basic
            GalleryCard(L"基础仪表盘", L"Gauge Basic Chart (SCORE)", [&] {
                GaugeChart({
                    .value = cpu.get(),
                    .label = L"SCORE",
                    .showProgress = false,
                    .showPointer = true,
                    .showTicks = true,
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 2. Gauge Progress
            GalleryCard(L"带进度的仪表盘", L"Gauge Progress Chart", [&] {
                GaugeChart({
                    .value = cpu.get(),
                    .unit = L"%",
                    .label = L"完成率",
                    .showProgress = true,
                    .showPointer = true,
                    .showTicks = true,
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 3. Stage Speed Gauge
            GalleryCard(L"阶段速度仪表盘", L"Stage Speed Gauge", [&] {
                GaugeChart({
                    .value = cpu.get(),
                    .unit = L" km/h",
                    .label = L"速度区间",
                    .showProgress = false,
                    .ranges = {
                        { 0.30f, Color::rgb(0x67E0E3u) },
                        { 0.70f, Color::rgb(0x37A2DAu) },
                        { 1.00f, Color::rgb(0xFD666Du) },
                    },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 4. 180° Semi-Circle Temperature Gauge
            GalleryCard(L"气温 / 半圆仪表盘", L"180° Temperature Semi-Gauge", [&] {
                GaugeChart({
                    .value = mem.get(),
                    .min = 0.0,
                    .max = 60.0,
                    .unit = L"°C",
                    .label = L"机柜气温",
                    .startAngleDeg = 180.f,
                    .endAngleDeg = 360.f,
                    .splitNumber = 6,
                    .color = Color::rgb(0xFF994Du),
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 5. Minimal Ring Gauge
            GalleryCard(L"得分环表", L"Ring Gauge (Progress Only)", [&] {
                GaugeChart({
                    .value = mem.get(),
                    .unit = L"%",
                    .label = L"内存水位",
                    .startAngleDeg = -90.f,
                    .endAngleDeg = 270.f,
                    .arcWidth = 15.f,
                    .showProgress = true,
                    .showPointer = false,
                    .showTicks = false,
                    .color = Color::rgb(0x3FBE95u),
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 6. Multi-Pointer Gauge
            GalleryCard(L"多指针协同仪表盘", L"Multi-Pointer Gauge (Spring)", [&] {
                GaugeChart({
                    .unit = L"%",
                    .arcWidth = 13.f,
                    .pointers = {
                        { cpu.get(), L"CPU", Color::rgb(0x567799u) },
                        { mem.get(), L"内存", Color::rgb(0x3FBE95u) },
                        { io.get(),  L"磁盘", Color::rgb(0xFF994Du) },
                    },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });
        });
    });
}

// ============================================================
// 7. 折柱混合图 ComboChart 画廊（5 个 ECharts 经典复刻）
// ============================================================

void demoComboGalleryAll() {
    auto seed = UseState<uint32_t>(1u);
    const uint32_t s = seed.get();

    static const std::vector<std::wstring> kM6 = { L"1月", L"2月", L"3月", L"4月", L"5月", L"6月" };
    static const std::vector<std::wstring> kM12 = {
        L"1月", L"2月", L"3月", L"4月", L"5月", L"6月", L"7月", L"8月", L"9月", L"10月", L"11月", L"12月"
    };

    std::vector<double> rain(12), evap(12), temp(12);
    for (size_t i = 0; i < 12; ++i) {
        const uint32_t k = s * 53u + static_cast<uint32_t>(i) * 13u;
        rain[i] = std::round(pseudoRand(k + 1u, 15.0, 210.0));
        evap[i] = std::round(pseudoRand(k + 2u, 10.0, 185.0));
        temp[i] = std::round(pseudoRand(k + 3u, 4.0, 28.0) * 10.0) / 10.0;
    }

    auto slice6 = [](const std::vector<double>& v) { return std::vector<double>(v.begin(), v.begin() + 6); };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新全部混合图数据", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1u); }, .iconName = L"refresh" });
            StyledText(L"复刻 ECharts 经典「折柱混合（降水与温度）」、堆叠柱+折线、双轴警戒区、对数轴混合与 12 月 DataZoom",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            // 1. ECharts Classic Mixed Line and Bar (Evaporation / Precipitation / Temperature)
            GalleryCard(L"折柱混合（降水量与温度）", L"Mixed Line and Bar (Dual Y-Axis)", [&] {
                ComboChart({
                    .categories = kM6,
                    .series = {
                        { .name = L"蒸发量", .kind = ComboSeriesKind::Bar,  .data = slice6(evap), .yAxisIndex = 0 },
                        { .name = L"降水量", .kind = ComboSeriesKind::Bar,  .data = slice6(rain), .yAxisIndex = 0 },
                        { .name = L"温度",   .kind = ComboSeriesKind::Line, .data = slice6(temp), .yAxisIndex = 1, .smooth = true },
                    },
                    .yAxisLeft = { .name = L"ml" },
                    .yAxisRight = { .name = L"°C" },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 2. Stacked Bar + Trend Line
            GalleryCard(L"堆叠柱 + 平滑趋势折线", L"Stacked Bar + Area Trend Line", [&] {
                ComboChart({
                    .categories = kM6,
                    .series = {
                        { .name = L"直营",   .kind = ComboSeriesKind::Bar,  .data = slice6(evap), .yAxisIndex = 0, .stack = L"s", .gradient = true },
                        { .name = L"渠道",   .kind = ComboSeriesKind::Bar,  .data = slice6(rain), .yAxisIndex = 0, .stack = L"s" },
                        { .name = L"利润率", .kind = ComboSeriesKind::Line, .data = slice6(temp), .yAxisIndex = 1, .smooth = true, .areaFill = true, .symbol = ChartSymbol::Diamond },
                    },
                    .yAxisLeft = { .name = L"万" },
                    .yAxisRight = { .name = L"%" },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 3. Dual Axis + MarkLine + MarkArea
            GalleryCard(L"双轴均值线与峰值警戒带", L"Combo + MarkLine / MarkArea", [&] {
                ComboChart({
                    .categories = kM6,
                    .series = {
                        { .name = L"营收",   .kind = ComboSeriesKind::Bar,  .data = slice6(rain), .yAxisIndex = 0, .gradient = true },
                        { .name = L"同比",   .kind = ComboSeriesKind::Line, .data = slice6(temp), .yAxisIndex = 1, .smooth = true, .symbol = ChartSymbol::Triangle },
                    },
                    .yAxisLeft = { .name = L"万" },
                    .yAxisRight = { .name = L"%" },
                    .markLines = { { .kind = ChartMarkKind::Average, .seriesIndex = 0, .label = L"均值", .color = Color::rgb(0x567799u) } },
                    .markAreas = { { .from = 150.0, .to = 240.0, .label = L"高负荷带", .color = Color::argbV(0x1Au, 0xFF994Du) } },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            // 4. Dashed Right Line + Gradient Bar
            GalleryCard(L"虚线目标率 + 渐变柱", L"Gradient Bar + Dashed Target Line", [&] {
                ComboChart({
                    .categories = kM6,
                    .series = {
                        { .name = L"完成额", .kind = ComboSeriesKind::Bar,  .data = slice6(evap), .yAxisIndex = 0, .gradient = true },
                        { .name = L"达成率", .kind = ComboSeriesKind::Line, .data = slice6(temp), .yAxisIndex = 1, .smooth = false, .dashed = true, .symbol = ChartSymbol::Rect },
                    },
                    .yAxisLeft = { .name = L"万" },
                    .yAxisRight = { .name = L"%" },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });
        });

        GalleryCard(L"年度 12 月双轴折柱混合（DataZoom 滚轮与滑块）", L"12-Month Combo Chart with DataZoom", [&] {
            ComboChart({
                .categories = kM12,
                .series = {
                    { .name = L"蒸发量", .kind = ComboSeriesKind::Bar,  .data = evap, .yAxisIndex = 0, .gradient = true },
                    { .name = L"降水量", .kind = ComboSeriesKind::Bar,  .data = rain, .yAxisIndex = 0 },
                    { .name = L"平均温度", .kind = ComboSeriesKind::Line, .data = temp, .yAxisIndex = 1, .smooth = true, .symbol = ChartSymbol::Diamond },
                },
                .yAxisLeft = { .name = L"ml" },
                .yAxisRight = { .name = L"°C" },
                .markLines = { { .kind = ChartMarkKind::Average, .seriesIndex = 0, .color = Color::rgb(0x567799u) } },
                .dataZoom = { .enabled = true, .inside = true, .slider = true, .startPct = 0.f, .endPct = 75.f },
            }, Mod().fixedHeight(275.f).growWeight(1.f));
        });
    });
}

// ============================================================
// 示例目录与 API 文档表
// ============================================================

const Example kLineExamples[] = {
    { "ECharts 折线图画廊（8 种经典形态）",
      "双列画廊并排呈现基础/平滑/面积/堆叠+线尾标签/堆叠面积/三态阶梯/阈值分段标注/对数轴。",
      demoLineGalleryMain,
      R"el(LineChart({
    .xCategories = { L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun" },
    .series = {
        { .name = L"核心温度", .data = temps, .smooth = true, .areaFill = true, .endLabel = true },
    },
    .markLines = { { .kind = ChartMarkKind::Average }, { .kind = ChartMarkKind::Value, .value = 75.0 } },
    .markPoints = { { .kind = ChartMarkKind::Max }, { .kind = ChartMarkKind::Min } },
    .visualPieces = { { -1e9, 55.0, green }, { 55.0, 75.0, orange }, { 75.0, 1e9, red } },
}, Mod().fixedHeight(225.f));)el" },
    { "时间轴 + DataZoom 缩放滑块",
      "支持 Unix 时间戳自动刻度、滚轮锚定缩放、画布拖拽平移、底部缩略滑块与 NaN 断点。",
      demoLineGalleryDataZoom,
      R"el(LineChart({
    .series = { { .name = L"入站流量", .data = kFlow, .smooth = true, .areaFill = true } },
    .xAxis = { .type = ChartAxisType::Time },
    .xValues = kTs,
    .dataZoom = { .enabled = true, .inside = true, .slider = true, .startPct = 12.f, .endPct = 76.f },
}, Mod().fixedHeight(265.f));)el" },
};

const ApiRow kLineProps[] = {
    { "series", "vector<LineSeries>", "{}", "smooth / areaFill / stack / stepMode / symbol / endLabel / dashed" },
    { "xAxis / yAxis", "ChartAxis", "Value", "支持 Value / Log / Time、inverse 反转、showMinorGrid 次网格" },
    { "markLines/Points/Areas", "vector<...>", "{}", "均值/极值/阈值参考线、极值气泡标记与区间底纹带" },
    { "visualPieces", "vector<ChartVisualPiece>", "{}", "按 Y 数值区间分段变色（折线/面积/数据点联动）" },
    { "dataZoom", "ChartDataZoom", "disabled", "鼠标滚轮缩放 + 画布拖拽平移 + 底部缩略滑块" },
    { "legend", "ChartLegend", "show=true", "四方向排布、点击显隐、scrollable 单行翻页" },
};

const ApiRow kChartEvents[] = {
    { "onItemClick", "ChartClickFn", "—", "点击数据点/柱体/扇区触发，返回 seriesIndex / dataIndex / value" },
};

const Example kBarExamples[] = {
    { "ECharts 柱状图画廊（8 种经典形态）",
      "双列画廊呈现背景槽/单柱高亮/渐变分组/柱内标签堆叠/世界人口条形/堆叠条形/正负标注/Bar Race 动态排序。",
      demoBarGalleryMain,
      R"el(BarChart({
    .categories = { L"C++", L"Rust", L"Go", L"TS", L"Python", L"Zig" },
    .series = { { .name = L"热度", .data = vals, .gradient = true, .showValues = true, .itemColors = colors } },
    .horizontal = true,
    .realtimeSort = true,
}, Mod().fixedHeight(225.f));)el" },
    { "长类目 DataZoom 缩放柱状图",
      "30 日高频柱图配合滚轮缩放、拖拽平移与底部缩略滑块流畅浏览。",
      demoBarGalleryDataZoom,
      R"el(BarChart({
    .categories = days30,
    .series = { { .name = L"日订单", .data = orders, .gradient = true } },
    .dataZoom = { .enabled = true, .inside = true, .slider = true, .startPct = 0.f, .endPct = 55.f },
}, Mod().fixedHeight(260.f));)el" },
};

const ApiRow kBarProps[] = {
    { "series", "vector<BarSeries>", "{}", "stack / itemColors 单柱色 / labelPos / barMaxWidth / barMinHeight" },
    { "horizontal / realtimeSort", "bool", "false", "横向条形图与实时动态排序换位动画" },
    { "markLines/Points/Areas", "vector<...>", "{}", "辅助线、极值气泡与区间底纹" },
    { "visualPieces / dataZoom", "struct", "—", "数值分段着色与滚轮/滑块缩放" },
};

const Example kPieExamples[] = {
    { "ECharts 官方饼图画廊（10 种经典形态）",
      "双列画廊完整复刻：访问来源点击弹出、圆角环、标准环、半环形、大间隙环、单色玫瑰、纹理饼、南丁格尔玫瑰、嵌套双环、可翻页长图例。",
      demoPieGalleryAll,
      R"el(PieChart({
    .items = { { .name = L"Search Engine", .value = 1048, .selected = true }, { .name = L"Direct", .value = 735 } },
    .innerRadiusRatio = 0.50f,
    .padAngleDeg = 5.5f,
    .borderRadius = 8.f,
    .selectedMode = PieSelectedMode::Single,
}, Mod().fixedHeight(240.f));)el" },
};

const ApiRow kPieProps[] = {
    { "items / innerItems", "vector<PieItem>", "{}", "主扇区项与可选内嵌饼图项（Nested Pies）" },
    { "innerRadiusRatio / outer", "float", "0 / 0.76", "内/外半径比例，0 为实心饼图，0.5 左右为环形图" },
    { "startAngleDeg / endAngle", "float", "-90 / auto", "起止角度；如 -180° → 0° 即半环形图" },
    { "borderRadius / padAngle", "float", "0 / 1.2", "扇区圆角半径（DIP）与扇区间隙角度" },
    { "borderColor / borderWidth", "Color / float", "0 / 0", "扇区描边颜色与宽度" },
    { "selectedMode / Offset", "enum / float", "None / 10", "None / Single / Multiple 点击扇区径向弹出" },
    { "labelPos / hatchPattern", "enum / bool", "Outside / false", "Outside / Inside / None 标签位置与矢量纹理填充" },
    { "roseType", "PieRoseType", "None", "None / Radius（半径玫瑰）/ Area（等角面积玫瑰）" },
};

const Example kScatterExamples[] = {
    { "ECharts 散点图画廊（7 种经典形态）",
      "双列画廊覆盖基础散点、多形状分组、气泡图、象限均值分布、视觉分段着色、对数散点及 DataZoom 缩放。",
      demoScatterGalleryAll,
      R"el(ScatterChart({
    .series = {
        { .name = L"核心集群", .points = ptsA, .bubble = true, .symbol = ChartSymbol::Circle },
        { .name = L"边缘集群", .points = ptsB, .bubble = true, .symbol = ChartSymbol::Diamond },
    },
    .markLines = { { .kind = ChartMarkKind::Average, .isXAxis = false }, { .kind = ChartMarkKind::Average, .isXAxis = true } },
    .dataZoom = { .enabled = true, .inside = true, .slider = true },
}, Mod().fixedHeight(225.f));)el" },
};

const ApiRow kScatterProps[] = {
    { "series", "vector<ScatterSeries>", "{}", "点集 (x, y, size, label)、bubble 与多形状 symbol" },
    { "xAxis / yAxis", "ChartAxis", "Value", "支持 Value / Log / Time 与 inverse 反转" },
    { "markLines / markAreas", "vector<...>", "{}", "均值/阈值参考线与象限背景区" },
    { "visualPieces / dataZoom", "struct", "—", "按 Y 数值分段着色与滚轮/滑块缩放" },
};

const Example kRadarExamples[] = {
    { "ECharts 雷达图画廊（4 种经典形态）",
      "双列画廊复刻官方预算开销雷达、圆形雷达 + 刻度值、自定义轴下限 + 多形状顶点、可翻页多系列雷达。",
      demoRadarGalleryAll,
      R"el(RadarChart({
    .indicators = { { L"销售", 6500 }, { L"管理", 16000 }, { L"信息技术", 30000 }, ... },
    .series = {
        { .name = L"预算分配", .values = { 4200, 3000, 20000, 35000, 50000, 18000 } },
        { .name = L"实际开销", .values = { 5000, 14000, 28000, 26000, 42000, 21000 } },
    },
    .circular = false,
    .showAxisValues = true,
}, Mod().fixedHeight(255.f));)el" },
};

const ApiRow kRadarProps[] = {
    { "indicators", "vector<RadarIndicator>", "{}", "维度名称、max 上限与 min 独立下限（至少 3 项）" },
    { "series", "vector<RadarSeries>", "{}", "系列数值、areaOpacity、lineWidth 与多形状 symbol" },
    { "circular / showAxisValues", "bool", "false / false", "圆形蛛网网格与主轴刻度数值" },
};

const Example kGaugeExamples[] = {
    { "ECharts 仪表盘画廊（6 种经典形态）",
      "双列画廊覆盖基础评分表、进度仪表盘、阶段速度色带表、180° 半圆气温表、极简环表与多指针协同弹簧表。",
      demoGaugeGalleryAll,
      R"el(GaugeChart({
    .unit = L"%",
    .pointers = {
        { cpu, L"CPU", Color::rgb(0x567799u) },
        { mem, L"内存", Color::rgb(0x3FBE95u) },
        { io,  L"磁盘", Color::rgb(0xFF994Du) },
    },
}, Mod().fixedHeight(235.f));)el" },
};

const ApiRow kGaugeProps[] = {
    { "value / min / max", "double", "0 / 0 / 100", "单指针当前值与表盘量程" },
    { "pointers", "vector<GaugePointerItem>", "{}", "非空时启用多指针模式，每根指针独立弹簧与分层弧" },
    { "startAngleDeg / endAngle", "float", "135 / 405", "起止角度（135→405 为 270°，180→360 为半圆）" },
    { "ranges", "vector<GaugeRange>", "{}", "分段阈值色带，进度与指针自动跟随区段变色" },
};

const Example kComboExamples[] = {
    { "ECharts 折柱混合画廊（5 种经典形态）",
      "双列画廊复刻降水与温度双轴、堆叠柱+面积趋势、双轴均值警戒区、虚线目标率与 12 月 DataZoom 混合图。",
      demoComboGalleryAll,
      R"el(ComboChart({
    .categories = { L"1月", L"2月", L"3月", L"4月", L"5月", L"6月" },
    .series = {
        { .name = L"蒸发量", .kind = ComboSeriesKind::Bar,  .data = evap, .yAxisIndex = 0 },
        { .name = L"降水量", .kind = ComboSeriesKind::Bar,  .data = rain, .yAxisIndex = 0 },
        { .name = L"温度",   .kind = ComboSeriesKind::Line, .data = temp, .yAxisIndex = 1, .smooth = true },
    },
    .yAxisLeft = { .name = L"ml" },
    .yAxisRight = { .name = L"°C" },
}, Mod().fixedHeight(235.f));)el" },
};

const ApiRow kComboProps[] = {
    { "categories / series", "vector<...>", "{}", "共享 X 轴类目与 Bar/Line 混合系列（含多形状 symbol）" },
    { "yAxisLeft / yAxisRight", "ChartAxis", "Value", "左右双 Y 轴独立刻度（支持 Log / Inverse / 格式化）" },
    { "markLines / markAreas", "vector<...>", "{}", "参考线与区间底纹带" },
    { "dataZoom", "ChartDataZoom", "disabled", "滚轮缩放、拖拽平移与底部缩略滑块" },
};

const char* const kChartTokens[] = {
    "color.primary", "color.bg.card", "color.text.primary", "color.text.secondary", "color.border.light",
};

// =========================================================================
// 8. 热力图 / 日历热力图画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoHeatmapGalleryAll() {
    auto seed = UseState<int>(0);
    const int s = seed.get();

    static const std::vector<std::wstring> kHours = {
        L"0h", L"2h", L"4h", L"6h", L"8h", L"10h", L"12h", L"14h", L"16h", L"18h", L"20h", L"22h",
    };
    static const std::vector<std::wstring> kDays = {
        L"周日", L"周六", L"周五", L"周四", L"周三", L"周二", L"周一",
    };

    std::vector<HeatmapCell> punchCells;
    punchCells.reserve(kHours.size() * kDays.size());
    for (int y = 0; y < static_cast<int>(kDays.size()); ++y) {
        for (int x = 0; x < static_cast<int>(kHours.size()); ++x) {
            const double workPeak = (y >= 2 && x >= 4 && x <= 9) ? 58.0 : 16.0;
            const double wave = std::sin(0.65 * x + 0.8 * y + s * 1.1) * 18.0 +
                                std::cos(0.4 * x - 0.5 * y + s * 0.7) * 12.0;
            const double val = std::clamp(std::round(workPeak + wave + 14.0), 0.0, 99.0);
            punchCells.push_back(HeatmapCell{ x, y, val });
        }
    }

    static const std::vector<std::wstring> kFeatures = { L"CPU", L"内存", L"磁盘", L"网络", L"延迟", L"QPS" };
    std::vector<HeatmapCell> corrCells;
    corrCells.reserve(36);
    for (int y = 0; y < 6; ++y) {
        for (int x = 0; x < 6; ++x) {
            double v = 1.0;
            if (x != y) {
                const int d = std::abs(x - y);
                v = std::clamp(std::sin((x + 1) * (y + 2) * 0.73 + s * 0.5) * (0.92 - d * 0.10), -0.95, 0.95);
                v = std::round(v * 100.0) / 100.0;
            }
            corrCells.push_back(HeatmapCell{ x, y, v });
        }
    }

    // 生成 2025 上半年 181 天 GitHub 风格日历数据
    static const int kMonthDays[6] = { 31, 28, 31, 30, 31, 30 };
    std::vector<CalendarDay> contribDays;
    std::vector<CalendarDay> loadDays;
    contribDays.reserve(181);
    loadDays.reserve(181);
    int daySeq = 0;
    for (int m = 1; m <= 6; ++m) {
        for (int d = 1; d <= kMonthDays[m - 1]; ++d, ++daySeq) {
            const int h = (daySeq * 37 + s * 19 + m * 11) % 23;
            const double commits = (h < 5) ? 0.0 : static_cast<double>((h * 3 + daySeq % 5) % 18 + 1);
            contribDays.push_back(CalendarDay{ 2025, m, d, commits });

            const double load = std::clamp(32.0 + std::sin(daySeq * 0.14 + s * 0.6) * 28.0 +
                                               std::cos(daySeq * 0.41) * 18.0 + ((daySeq % 7 == 2) ? 14.0 : 0.0),
                                           5.0, 98.0);
            loadDays.push_back(CalendarDay{ 2025, m, d, std::round(load) });
        }
    }

    static const std::vector<Color> kDiverging = {
        Color::rgb(0x2563EBu), Color::rgb(0x60A5FAu), Color::rgb(0xF1F5F9u),
        Color::rgb(0xFB923Cu), Color::rgb(0xDC2626u),
    };
    static const std::vector<Color> kGithubGreen = {
        Color::rgb(0xDCFCE7u), Color::rgb(0x86EFACu), Color::rgb(0x22C55Eu),
        Color::rgb(0x15803Du), Color::rgb(0x14532Du),
    };
    static const std::vector<Color> kWarmLoad = {
        Color::rgb(0xFEF9C3u), Color::rgb(0xFDE047u), Color::rgb(0xFB923Cu),
        Color::rgb(0xEA580Cu), Color::rgb(0x9A3412u),
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"随机采样刷新", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"底部连续色带支持拖拽左右滑块实时过滤数据区间，悬停单元格联动三角指示器",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"笛卡尔热力图（时段活跃度）", L"Heatmap on Cartesian", [&] {
                HeatmapChart({
                    .xCategories = kHours,
                    .yCategories = kDays,
                    .cells = punchCells,
                    .visualMap = { .show = true, .calculable = true, .min = 0.0, .max = 100.0 },
                    .showValues = true,
                    .cellGap = 2.5f,
                    .cellRadius = 3.f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            GalleryCard(L"特征相关性矩阵（发散色带）", L"Correlation Matrix Heatmap", [&] {
                HeatmapChart({
                    .xCategories = kFeatures,
                    .yCategories = kFeatures,
                    .cells = corrCells,
                    .visualMap = { .show = true, .calculable = true, .min = -1.0, .max = 1.0, .colors = kDiverging,
                                   .lowText = L"-1.0", .highText = L"+1.0" },
                    .showValues = true,
                    .cellGap = 3.f,
                    .cellRadius = 4.f,
                }, Mod().fixedHeight(240.f).growWeight(1.f));
            });

            GalleryCard(L"GitHub 贡献日历热力图", L"Calendar Heatmap (Contributions)", [&] {
                HeatmapChart({
                    .calendarMode = true,
                    .calendarDays = contribDays,
                    .visualMap = { .show = true, .calculable = true, .min = 0.0, .max = 18.0, .colors = kGithubGreen,
                                   .lowText = L"少", .highText = L"多" },
                    .cellGap = 2.f,
                    .cellRadius = 2.5f,
                }, Mod().fixedHeight(220.f).growWeight(1.f));
            });

            GalleryCard(L"集群负载日历热力图", L"Calendar Heatmap (Warm Palette)", [&] {
                HeatmapChart({
                    .calendarMode = true,
                    .calendarDays = loadDays,
                    .calendarMondayFirst = false,
                    .visualMap = { .show = true, .calculable = true, .min = 0.0, .max = 100.0, .colors = kWarmLoad,
                                   .lowText = L"空闲", .highText = L"高载" },
                    .cellGap = 2.f,
                    .cellRadius = 2.5f,
                }, Mod().fixedHeight(220.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 9. 漏斗图 / 金字塔画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoFunnelGalleryAll() {
    auto seed = UseState<int>(0);
    const int s = seed.get();

    const std::vector<FunnelItem> baseItems = {
        { .name = L"展现", .value = 100.0 },
        { .name = L"点击", .value = 76.0 + (s % 3) * 4.0 },
        { .name = L"访问", .value = 54.0 + ((s + 1) % 3) * 5.0 },
        { .name = L"咨询", .value = 34.0 + (s % 2) * 6.0 },
        { .name = L"订单", .value = 18.0 + ((s + 1) % 3) * 3.0 },
    };
    const std::vector<FunnelItem> expectedItems = {
        { .name = L"展现", .value = 100.0 },
        { .name = L"点击", .value = 85.0 },
        { .name = L"访问", .value = 68.0 },
        { .name = L"咨询", .value = 46.0 },
        { .name = L"订单", .value = 28.0 },
    };
    const std::vector<FunnelItem> pyramidItems = {
        { .name = L"核心付费", .value = 16.0 + (s % 3) * 2.0 },
        { .name = L"深度留存", .value = 34.0 },
        { .name = L"活跃注册", .value = 58.0 },
        { .name = L"自然触达", .value = 82.0 },
        { .name = L"全站曝光", .value = 100.0 },
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"切换转化数据", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"点击图例可隐藏任意环节并平滑重排漏斗梯形", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"基础转化漏斗图", L"Funnel Chart", [&] {
                FunnelChart({
                    .items = baseItems,
                    .sort = FunnelSort::Descending,
                    .align = FunnelAlign::Center,
                    .labelPos = FunnelLabelPos::Inside,
                    .showPercent = true,
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            GalleryCard(L"预期 vs 实际对比双漏斗", L"Customized Funnel (Expected vs Actual)", [&] {
                FunnelChart({
                    .items = baseItems,
                    .compareItems = expectedItems,
                    .primaryName = L"实际转化",
                    .compareName = L"预期目标",
                    .sort = FunnelSort::Descending,
                    .labelPos = FunnelLabelPos::Right,
                    .showPercent = true,
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            GalleryCard(L"金字塔图（升序 + 右侧引导线）", L"Pyramid Chart (Ascending)", [&] {
                FunnelChart({
                    .items = pyramidItems,
                    .sort = FunnelSort::Ascending,
                    .align = FunnelAlign::Center,
                    .labelPos = FunnelLabelPos::Right,
                    .minWidthRatio = 0.04f,
                    .showPercent = false,
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            GalleryCard(L"左对齐漏斗 + 步进转化率", L"Left-Aligned Funnel with Step Conversion", [&] {
                FunnelChart({
                    .items = baseItems,
                    .sort = FunnelSort::Descending,
                    .align = FunnelAlign::Left,
                    .labelPos = FunnelLabelPos::Inside,
                    .showPercent = true,
                    .showConversion = true,
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 10. K 线图 / 蜡烛图画廊（4 种 ECharts 经典示例）
// =========================================================================

std::vector<CandlestickItem> makeCandleSeries(int count, double startPrice, int seed) {
    std::vector<CandlestickItem> out;
    out.reserve(static_cast<size_t>(count));
    double price = startPrice;
    for (int i = 0; i < count; ++i) {
        const double drift = std::sin(i * 0.18 + seed * 0.9) * 18.0 + std::cos(i * 0.43 - seed * 0.5) * 12.0;
        const double open = price;
        const double close = std::max(100.0, open + drift);
        const double wickUp = 6.0 + std::fabs(std::sin(i * 1.17 + seed)) * 16.0;
        const double wickDn = 6.0 + std::fabs(std::cos(i * 0.89 + seed)) * 16.0;
        const double high = std::max(open, close) + wickUp;
        const double low = std::max(80.0, std::min(open, close) - wickDn);
        const double vol = 12000.0 + std::fabs(close - open) * 520.0 + ((i * 73 + seed * 19) % 8000);
        const int month = 1 + (i / 22) % 12;
        const int day = 1 + (i % 22);
        wchar_t buf[16];
        std::swprintf(buf, std::size(buf), L"%02d/%02d", month, day);
        out.push_back(CandlestickItem{ buf, std::round(open * 10.0) / 10.0, std::round(close * 10.0) / 10.0,
                                       std::round(low * 10.0) / 10.0, std::round(high * 10.0) / 10.0, std::round(vol) });
        price = close;
    }
    return out;
}

void demoCandlestickGalleryAll() {
    auto seed = UseState<int>(0);
    const int s = seed.get();

    const auto kShort = makeCandleSeries(24, 3120.0, s);
    const auto kFull = makeCandleSeries(64, 3080.0, s + 2);
    const auto kUs = makeCandleSeries(28, 182.0, s + 5);

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"模拟新行情", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"支持 2D 十字准星价格标尺、MA 均线图例显隐、成交量副图与 DataZoom 滚轮缩放",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"基础 K 线图（十字准星）", L"Basic Candlestick", [&] {
                CandlestickChart({
                    .items = kShort,
                    .legend = { .show = false },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            GalleryCard(L"MA 均线 + 成交量副图 + DataZoom", L"Shanghai Index (MA5/10/20 + Volume)", [&] {
                CandlestickChart({
                    .items = kFull,
                    .maPeriods = { 5, 10, 20 },
                    .showVolume = true,
                    .dataZoom = { .enabled = true, .inside = true, .slider = true, .startPct = 40.f, .endPct = 100.f },
                }, Mod().fixedHeight(255.f).growWeight(1.f));
            });

            GalleryCard(L"美股配色 + 空心阳线 + 极值标注", L"Hollow Up Candlestick + MarkPoint", [&] {
                CandlestickChart({
                    .items = kUs,
                    .upColor = Color::rgb(0x10B981u),
                    .downColor = Color::rgb(0xEF4444u),
                    .hollowUp = true,
                    .maPeriods = { 5, 10 },
                    .markLines = { { .kind = ChartMarkKind::Average, .label = L"均价", .color = Color::rgb(0x567799u) } },
                    .markPoints = { { .kind = ChartMarkKind::Max }, { .kind = ChartMarkKind::Min } },
                }, Mod().fixedHeight(255.f).growWeight(1.f));
            });

            GalleryCard(L"支撑 / 压力区间带 + 均线", L"Candlestick with MarkArea Zones", [&] {
                CandlestickChart({
                    .items = kShort,
                    .maPeriods = { 5, 12 },
                    .markAreas = {
                        { .from = 3145.0, .to = 3190.0, .label = L"压力区", .color = Color::rgb(0xEF4444u) },
                        { .from = 3040.0, .to = 3085.0, .label = L"支撑区", .color = Color::rgb(0x10B981u) },
                    },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 11. 盒须图 / 箱线图画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoBoxplotGalleryAll() {
    auto seed = UseState<int>(0);
    const double d = static_cast<double>(seed.get() % 3) * 14.0;

    // 经典 Michelson-Morley 光速实验 5 组原始样本（含异常离群点，自动按 Tukey 1.5*IQR 计算五数）
    const std::vector<std::vector<double>> michelson = {
        { 850 + d, 740, 900, 1070, 930, 850, 950, 980, 980, 880, 1000, 980, 930, 650, 760, 810, 1000, 1000, 960, 960 },
        { 960, 940 + d, 960, 940, 880, 800, 850, 880, 900, 840, 830, 790, 810, 880, 880, 830, 800, 790, 760, 800 },
        { 880, 880, 880, 860, 720, 720, 620, 860, 970, 950, 880 + d, 910, 850, 870, 840, 840, 850, 840, 840, 840 },
        { 890, 810, 810, 820, 800, 770, 760, 740, 750, 760, 910, 920 + d, 890, 860, 880, 720, 840, 850, 850, 780 },
        { 890, 840, 780, 810, 760, 810, 790, 810, 820, 850, 870, 870, 810, 740, 810, 940 + d, 950, 800, 810, 870 },
    };

    const std::vector<BoxplotItem> clusterA = {
        { 12, 22, 31 + d * 0.3, 44, 62, { 84, 91 } },
        { 15, 28, 39, 52, 71, { 96 } },
        { 10, 19, 27 + d * 0.2, 38, 55, {} },
        { 18, 30, 42, 58, 76, { 104 } },
    };
    const std::vector<BoxplotItem> clusterB = {
        { 16, 28, 38, 54, 72, { 98 } },
        { 11, 21, 30 + d * 0.3, 41, 59, {} },
        { 14, 26, 35, 49, 68, { 88 } },
        { 12, 24, 33 + d * 0.2, 46, 64, { 89, 95 } },
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"扰动采样分布", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"支持传入原始样本自动计算 Tukey 1.5*IQR 五数概括与离群点，悬停查看完整分位明细",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"光速实验盒须图（自动算五数+离群点）", L"Boxplot Light Velocity (Auto Tukey)", [&] {
                BoxplotChart({
                    .categories = { L"实验1", L"实验2", L"实验3", L"实验4", L"实验5" },
                    .series = { { .name = L"测量值", .rawSamples = michelson } },
                    .yAxis = { .name = L"km/s (-299000)" },
                    .legend = { .show = false },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            GalleryCard(L"多系列分组盒须图（集群延迟对比）", L"Multiple Categories Boxplot", [&] {
                BoxplotChart({
                    .categories = { L"登录", L"下单", L"搜索", L"支付" },
                    .series = {
                        { .name = L"华东集群", .items = clusterA },
                        { .name = L"华北集群", .items = clusterB },
                    },
                    .yAxis = { .name = L"ms" },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            GalleryCard(L"横向盒须图 + 中位均值线", L"Horizontal Boxplot + MarkLine", [&] {
                BoxplotChart({
                    .categories = { L"登录", L"下单", L"搜索", L"支付" },
                    .series = { { .name = L"响应耗时", .items = clusterA } },
                    .xAxis = { .name = L"ms" },
                    .legend = { .show = false },
                    .horizontal = true,
                    .markLines = { { .kind = ChartMarkKind::Average, .label = L"中位均值", .color = Color::rgb(0xF59E0Bu) } },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });

            GalleryCard(L"SLA 警戒带 + 异常离群点监控", L"Boxplot with SLA MarkArea", [&] {
                BoxplotChart({
                    .categories = { L"节点A", L"节点B", L"节点C", L"节点D" },
                    .series = { { .name = L"P99 分布", .items = clusterB, .color = Color::rgb(0x567799u) } },
                    .yAxis = { .name = L"ms" },
                    .legend = { .show = false },
                    .markLines = { { .kind = ChartMarkKind::Value, .value = 80.0, .label = L"SLA 80ms", .color = Color::rgb(0xEF4444u) } },
                    .markAreas = { { .from = 80.0, .to = 110.0, .label = L"超时告警区", .color = Color::rgb(0xEF4444u) } },
                }, Mod().fixedHeight(235.f).growWeight(1.f));
            });
        });
    });
}

const Example kHeatmapExamples[] = {
    { "ECharts 热力图与日历热力图画廊（4 种经典形态）",
      "双列画廊复刻笛卡尔时段矩阵、特征相关性发散矩阵、GitHub 贡献日历与集群负载日历，底部色带支持拖拽过滤区间。",
      demoHeatmapGalleryAll,
      R"el(HeatmapChart({
    .xCategories = hours,
    .yCategories = days,
    .cells = cells,
    .visualMap = { .show = true, .calculable = true, .min = 0, .max = 100 },
    .showValues = true,
}, Mod().fixedHeight(240.f));)el" },
};

const ApiRow kHeatmapProps[] = {
    { "xCategories / yCategories", "vector<wstring>", "{}", "矩阵模式的列与行类目名称（超宽自动抽稀）" },
    { "cells", "vector<HeatmapCell>", "{}", "矩阵模式单元格 (x, y, value, label)" },
    { "calendarMode / calendarDays", "bool / vector<CalendarDay>", "false / {}", "开启 GitHub 风格日历热力图并自动排周与标注月份" },
    { "visualMap", "ChartVisualMap", "show+calculable", "底部连续渐变色带，支持拖拽高低手柄过滤区间" },
    { "showValues / cellGap / cellRadius", "bool / float", "false / 2 / 3", "格内自动反色数值、间距与圆角" },
};

const Example kFunnelExamples[] = {
    { "ECharts 漏斗图与金字塔画廊（4 种经典形态）",
      "双列画廊复刻标准转化漏斗、预期 vs 实际双漏斗叠层、升序金字塔外置引导线与左对齐步进转化率漏斗。",
      demoFunnelGalleryAll,
      R"el(FunnelChart({
    .items = actualItems,
    .compareItems = expectedItems,
    .sort = FunnelSort::Descending,
    .labelPos = FunnelLabelPos::Right,
    .showPercent = true,
}, Mod().fixedHeight(235.f));)el" },
};

const ApiRow kFunnelProps[] = {
    { "items / compareItems", "vector<FunnelItem>", "{}", "主漏斗数据与可选外层预期对比漏斗" },
    { "sort / align", "FunnelSort / FunnelAlign", "Descending / Center", "降序漏斗 / 升序金字塔 / 原序，支持居中/左/右对齐" },
    { "labelPos", "FunnelLabelPos", "Inside", "Inside（居中反色）/ Right / Left（带引导线）" },
    { "showPercent / showConversion", "bool", "true / false", "相对首层转化率与相邻步进转化率标注" },
};

const Example kCandlestickExamples[] = {
    { "ECharts K 线图与行情画廊（4 种经典形态）",
      "双列画廊复刻基础 K 线、MA5/10/20+成交量副图+DataZoom、美股空心阳线+极值水滴标注与支撑压力区间带。",
      demoCandlestickGalleryAll,
      R"el(CandlestickChart({
    .items = ohlcItems,
    .maPeriods = { 5, 10, 20 },
    .showVolume = true,
    .dataZoom = { .enabled = true, .startPct = 40.f, .endPct = 100.f },
}, Mod().fixedHeight(255.f));)el" },
};

const ApiRow kCandlestickProps[] = {
    { "items", "vector<CandlestickItem>", "{}", "OHLC 行情序列（含日期与可选成交量 volume）" },
    { "upColor / downColor / hollowUp", "Color / bool", "红涨绿跌 / false", "阳线/阴线颜色与空心阳线描边风格" },
    { "maPeriods / maColors", "vector<int> / vector<Color>", "{}", "自动计算并叠加多周期移动平均线（支持图例开关）" },
    { "showVolume / dataZoom", "bool / ChartDataZoom", "false / off", "底部联动成交量柱副图与滚轮/滑块局部缩放" },
};

const Example kBoxplotExamples[] = {
    { "ECharts 盒须图 / 箱线图画廊（4 种经典形态）",
      "双列画廊复刻光速实验原始样本自动 Tukey 盒须图、多集群分组盒须图、横向盒须图与 SLA 警戒区间监控。",
      demoBoxplotGalleryAll,
      R"el(BoxplotChart({
    .categories = { L"实验1", L"实验2", L"实验3", L"实验4", L"实验5" },
    .series = { { .name = L"测量值", .rawSamples = samples } },
    .showOutliers = true,
}, Mod().fixedHeight(235.f));)el" },
};

const ApiRow kBoxplotProps[] = {
    { "series[].items / rawSamples", "vector<...>", "{}", "支持直接输入五数概括，或输入原始样本自动按 1.5*IQR 算五数与离群点" },
    { "horizontal / showOutliers", "bool", "false / true", "横向盒须图切换与异常离群散点开关" },
    { "markLines / markAreas", "vector<...>", "{}", "均值/SLA 参考线与告警区间带" },
};

// =========================================================================
// 12. 矩形树图 TreemapChart 画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoTreemapGalleryAll() {
    auto seed = UseState<int>(0);
    const double d = static_cast<double>(seed.get() % 3) * 18.0;

    const std::vector<TreemapNode> diskTree = {
        { .name = L"渲染引擎", .children = {
            { .name = L"D2D 后端", .value = 148 + d },
            { .name = L"Cairo 后端", .value = 112 },
            { .name = L"字形排版", .value = 86 + d * 0.5 },
            { .name = L"矢量图标", .value = 74 },
        } },
        { .name = L"组件库", .children = {
            { .name = L"图表组", .children = {
                { .name = L"直角系图表", .value = 126 + d },
                { .name = L"层级与流向", .value = 92 },
                { .name = L"饼图与仪表", .value = 68 },
            } },
            { .name = L"表单控件", .value = 118 },
            { .name = L"数据表格", .value = 96 },
            { .name = L"浮层反馈", .value = 64 },
        } },
        { .name = L"运行时核心", .children = {
            { .name = L"布局引擎", .value = 104 },
            { .name = L"动画时钟", .value = 58 + d * 0.6 },
            { .name = L"主题令牌", .value = 52 },
        } },
        { .name = L"示例与资源", .children = {
            { .name = L"组件画廊", .value = 88 },
            { .name = L"主题配置", .value = 34 },
        } },
    };

    const std::vector<TreemapNode> flatModules = {
        { .name = L"el_widgets", .value = 420 + d * 2.0 },
        { .name = L"el_core", .value = 265 },
        { .name = L"el_gfx_d2d", .value = 198 + d },
        { .name = L"el_gfx_icons", .value = 156 },
        { .name = L"el_plat_win", .value = 132 },
        { .name = L"el_support", .value = 84 },
        { .name = L"el_app", .value = 58 },
    };

    static const std::vector<Color> kWarmPalette = {
        Color::rgb(0xE76F51u), Color::rgb(0xF4A261u), Color::rgb(0x2A9D8Fu),
        Color::rgb(0x264653u), Color::rgb(0xE9C46Au), Color::rgb(0x8AB17Du),
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新权重占比", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"点击任意分支区块可平滑下钻（Drill-down），点击底部面包屑路径逐级返回",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"磁盘 / 源码体积占用（支持下钻）", L"Disk Usage Treemap (Drill-Down)", [&] {
                TreemapChart({
                    .rootName = L"elcpp",
                    .nodes = diskTree,
                    .drillDown = true,
                    .showBreadcrumb = true,
                    .showUpperLabel = true,
                    .visibleDepth = 2,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"静态库模块占比（单层扁平）", L"Basic Flat Treemap", [&] {
                TreemapChart({
                    .rootName = L"SDK",
                    .nodes = flatModules,
                    .drillDown = false,
                    .showBreadcrumb = false,
                    .visibleDepth = 1,
                    .gap = 3.f,
                    .borderRadius = 5.f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"暖色系三级目录树（连续下钻）", L"Multi-Level Custom Palette Treemap", [&] {
                TreemapChart({
                    .rootName = L"业务线",
                    .nodes = diskTree,
                    .palette = kWarmPalette,
                    .drillDown = true,
                    .showBreadcrumb = true,
                    .visibleDepth = 1,
                    .gap = 2.5f,
                    .borderRadius = 4.f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"紧凑双层色块（无分组顶栏）", L"Compact Borderless Treemap", [&] {
                TreemapChart({
                    .rootName = L"全部",
                    .nodes = diskTree,
                    .drillDown = true,
                    .showBreadcrumb = true,
                    .showUpperLabel = false,
                    .visibleDepth = 2,
                    .gap = 1.5f,
                    .borderRadius = 2.f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 13. 桑基图 SankeyChart 画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoSankeyGalleryAll() {
    auto seed = UseState<int>(0);
    const double d = static_cast<double>(seed.get() % 3) * 8.0;

    const std::vector<SankeyLink> energyLinks = {
        { L"光伏发电", L"电网调度", 42 + d },
        { L"风力发电", L"电网调度", 34 },
        { L"火力发电", L"电网调度", 56 - d * 0.5 },
        { L"火力发电", L"工业供热", 22 },
        { L"电网调度", L"数据中心", 44 + d * 0.5 },
        { L"电网调度", L"工业制造", 48 },
        { L"电网调度", L"居民用电", 30 },
        { L"电网调度", L"输电损耗", 10 },
        { L"工业供热", L"工业制造", 18 },
        { L"工业供热", L"热能损耗", 4 },
    };

    const std::vector<SankeyLink> funnelFlow = {
        { L"搜索引擎", L"落地页", 62 + d },
        { L"社交媒体", L"落地页", 38 },
        { L"直接访问", L"文档中心", 28 },
        { L"落地页", L"试用注册", 54 + d * 0.5 },
        { L"落地页", L"文档中心", 26 },
        { L"落地页", L"跳出流失", 20 },
        { L"文档中心", L"试用注册", 36 },
        { L"文档中心", L"跳出流失", 18 },
        { L"试用注册", L"付费转化", 46 + d * 0.5 },
        { L"试用注册", L"免费留存", 44 },
    };

    const std::vector<SankeyLink> vertLinks = {
        { L"总预算", L"研发", 48 + d },
        { L"总预算", L"市场", 30 },
        { L"总预算", L"运维", 22 },
        { L"研发", L"客户端", 26 + d * 0.5 },
        { L"研发", L"服务端", 22 + d * 0.5 },
        { L"市场", L"品牌", 14 },
        { L"市场", L"投放", 16 },
        { L"运维", L"云主机", 15 },
        { L"运维", L"安全", 7 },
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"调整流向权重", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"悬停任意节点或流带可自动高亮上下游路径并淡化无关支路",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"能源流向图（渐变贝塞尔流带）", L"Sankey with Gradient Links", [&] {
                SankeyChart({
                    .links = energyLinks,
                    .orient = SankeyOrient::Horizontal,
                    .linkColor = SankeyLinkColor::Gradient,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"用户转化路径（跟随源节点配色）", L"Sankey Traffic Flow (Source Color)", [&] {
                SankeyChart({
                    .links = funnelFlow,
                    .orient = SankeyOrient::Horizontal,
                    .linkColor = SankeyLinkColor::Source,
                    .linkOpacity = 0.34f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"纵向预算流向图", L"Sankey Orient Vertical", [&] {
                SankeyChart({
                    .links = vertLinks,
                    .orient = SankeyOrient::Vertical,
                    .linkColor = SankeyLinkColor::Gradient,
                    .nodeWidth = 14.f,
                    .nodeGap = 14.f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"极简中性灰流带（聚焦节点）", L"Sankey Neutral Links", [&] {
                SankeyChart({
                    .links = energyLinks,
                    .orient = SankeyOrient::Horizontal,
                    .linkColor = SankeyLinkColor::Neutral,
                    .nodeWidth = 12.f,
                    .linkOpacity = 0.32f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 14. 旭日图 SunburstChart 画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoSunburstGalleryAll() {
    auto seed = UseState<int>(0);
    const double d = static_cast<double>(seed.get() % 3) * 6.0;

    const std::vector<SunburstNode> flavorTree = {
        { .name = L"果香", .color = Color::rgb(0xDA1D23u), .children = {
            { .name = L"莓果", .children = { { .name = L"蓝莓", .value = 12 + d }, { .name = L"草莓", .value = 10 } } },
            { .name = L"柑橘", .children = { { .name = L"青柠", .value = 9 }, { .name = L"甜橙", .value = 14 } } },
        } },
        { .name = L"花香", .color = Color::rgb(0xE0719Cu), .children = {
            { .name = L"茉莉", .value = 15 + d * 0.5 },
            { .name = L"玫瑰", .value = 11 },
            { .name = L"洋甘菊", .value = 8 },
        } },
        { .name = L"坚果可可", .color = Color::rgb(0xA87B64u), .children = {
            { .name = L"可可", .children = { { .name = L"黑巧", .value = 16 }, { .name = L"牛奶巧", .value = 11 } } },
            { .name = L"烘焙", .children = { { .name = L"榛果", .value = 10 + d * 0.5 }, { .name = L"杏仁", .value = 9 } } },
        } },
        { .name = L"焦糖甜感", .color = Color::rgb(0xE65832u), .children = {
            { .name = L"蜂蜜", .value = 13 },
            { .name = L"红糖", .value = 11 },
            { .name = L"香草", .value = 10 },
        } },
    };

    const std::vector<SunburstNode> techTree = {
        { .name = L"前端", .children = {
            { .name = L"渲染", .value = 34 + d },
            { .name = L"布局", .value = 26 },
            { .name = L"动画", .value = 22 },
        } },
        { .name = L"图形", .children = {
            { .name = L"D2D", .value = 30 },
            { .name = L"Cairo", .value = 24 + d * 0.5 },
            { .name = L"SVG", .value = 18 },
        } },
        { .name = L"工程", .children = {
            { .name = L"SDK", .value = 20 },
            { .name = L"CI", .value = 16 },
        } },
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"切换分布占比", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"点击任意父级扇区可平滑下钻放大 360°，点击中心返回圆退回上一级，悬停高亮整条祖先/子孙链路",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"经典咖啡风味轮（三层下钻）", L"Drink Flavors Sunburst (Drill-Down)", [&] {
                SunburstChart({
                    .rootName = L"返回",
                    .nodes = flavorTree,
                    .drillDown = true,
                    .innerRadiusRatio = 0.16f,
                    .outerRadiusRatio = 0.92f,
                    .borderRadius = 2.f,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });

            GalleryCard(L"圆角间距旭日图", L"Sunburst with Rounded Corner", [&] {
                SunburstChart({
                    .rootName = L"返回",
                    .nodes = techTree,
                    .drillDown = true,
                    .innerRadiusRatio = 0.22f,
                    .outerRadiusRatio = 0.90f,
                    .padAngleDeg = 1.6f,
                    .borderRadius = 5.f,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });

            GalleryCard(L"技术栈双层占比（大中心环）", L"Basic Sunburst", [&] {
                SunburstChart({
                    .rootName = L"返回",
                    .nodes = techTree,
                    .drillDown = true,
                    .innerRadiusRatio = 0.30f,
                    .outerRadiusRatio = 0.90f,
                    .padAngleDeg = 1.0f,
                    .borderRadius = 3.f,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });

            GalleryCard(L"风味轮（紧凑无圆角全览）", L"Compact Sunburst Overview", [&] {
                SunburstChart({
                    .rootName = L"返回",
                    .nodes = flavorTree,
                    .drillDown = true,
                    .innerRadiusRatio = 0.14f,
                    .outerRadiusRatio = 0.92f,
                    .padAngleDeg = 0.4f,
                    .borderRadius = 0.f,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });
        });
    });
}

const Example kTreemapExamples[] = {
    { "ECharts 矩形树图画廊（4 种经典形态）",
      "双列画廊复刻磁盘/源码体积占比（支持点击下钻与面包屑返回）、单层扁平模块占比、暖色系三级树与紧凑色块。",
      demoTreemapGalleryAll,
      R"el(TreemapChart({
    .rootName = L"elcpp",
    .nodes = diskTree,
    .drillDown = true,
    .showBreadcrumb = true,
    .visibleDepth = 2,
}, Mod().fixedHeight(245.f));)el" },
};

const ApiRow kTreemapProps[] = {
    { "nodes / rootName", "vector<TreemapNode> / wstring", "{} / 全部", "嵌套层级树数据与根面包屑名称（分支节点自动汇总子节点）" },
    { "drillDown / showBreadcrumb", "bool", "true / true", "点击分支区块平滑下钻，点击底部面包屑逐级返回" },
    { "visibleDepth / showUpperLabel", "int / bool", "2 / true", "同时展开层数与父分组顶部标题条开关" },
    { "gap / borderRadius", "float", "2.0 / 4.0", "区块间距与圆角半径" },
};

const Example kSankeyExamples[] = {
    { "ECharts 桑基图画廊（4 种经典形态）",
      "双列画廊复刻能源渐变流带、用户路径源色流带、纵向预算桑基图与极简中性灰流带，支持悬停上下游高亮。",
      demoSankeyGalleryAll,
      R"el(SankeyChart({
    .links = energyLinks,
    .orient = SankeyOrient::Horizontal,
    .linkColor = SankeyLinkColor::Gradient,
}, Mod().fixedHeight(245.f));)el" },
};

const ApiRow kSankeyProps[] = {
    { "nodes / links", "vector<SankeyNode> / vector<SankeyLink>", "{}", "有向流向边与可选节点颜色/层级覆盖（未声明节点自动补齐）" },
    { "orient", "SankeyOrient", "Horizontal", "Horizontal（左右流向）或 Vertical（上下流向）" },
    { "linkColor / linkOpacity", "SankeyLinkColor / float", "Gradient / 0.38", "Gradient / Source / Target / Neutral 流带着色模式" },
    { "nodeWidth / nodeGap / layoutIterations", "float / float / int", "15 / 10 / 24", "节点厚度、间距与去交叉质心松弛迭代次数" },
};

const Example kSunburstExamples[] = {
    { "ECharts 旭日图画廊（4 种经典形态）",
      "双列画廊复刻咖啡风味轮三层下钻、圆角间距旭日图、大内环技术栈占比与紧凑全览旭日图，点击中心圆返回上一级。",
      demoSunburstGalleryAll,
      R"el(SunburstChart({
    .rootName = L"返回",
    .nodes = flavorTree,
    .drillDown = true,
    .innerRadiusRatio = 0.16f,
    .borderRadius = 3.f,
}, Mod().fixedHeight(250.f));)el" },
};

const ApiRow kSunburstProps[] = {
    { "nodes / rootName", "vector<SunburstNode> / wstring", "{} / 返回", "递归树状数据与中心返回按钮文字" },
    { "drillDown", "bool", "true", "点击任意父扇区平滑下钻放大 360°，点击中心圆逐级返回" },
    { "innerRadiusRatio / outerRadiusRatio", "float", "0.18 / 0.90", "中心内孔与最外环半径占比" },
    { "padAngleDeg / borderRadius / showLabels", "float / float / bool", "0.8 / 3.0 / true", "扇区间隙、圆角与自适应不倒置文字" },
};

// =========================================================================
// 15. 关系图 / 拓扑图 GraphChart 画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoGraphGalleryAll() {
    auto seed = UseState<int>(0);
    const double d = static_cast<double>(seed.get() % 3) * 10.0;

    static const std::vector<std::wstring> kCats = { L"接入层", L"核心服务", L"数据存储" };
    const std::vector<GraphNode> svcNodes = {
        { .id = L"gw",    .name = L"API 网关",  .value = 80 + d, .category = 0 },
        { .id = L"auth",  .name = L"认证中心",  .value = 55,     .category = 1 },
        { .id = L"order", .name = L"订单服务",  .value = 72 + d, .category = 1 },
        { .id = L"pay",   .name = L"支付服务",  .value = 64,     .category = 1 },
        { .id = L"user",  .name = L"用户服务",  .value = 58,     .category = 1 },
        { .id = L"inv",   .name = L"库存服务",  .value = 48,     .category = 1 },
        { .id = L"redis", .name = L"Redis",     .value = 62,     .category = 2 },
        { .id = L"pg",    .name = L"Postgres",  .value = 70,     .category = 2 },
        { .id = L"mq",    .name = L"消息队列",  .value = 54,     .category = 2 },
    };
    const std::vector<GraphEdge> svcEdges = {
        { L"gw", L"auth", 10 }, { L"gw", L"order", 25 }, { L"gw", L"user", 18 },
        { L"order", L"pay", 20 }, { L"order", L"inv", 16 }, { L"order", L"mq", 15 },
        { L"pay", L"pg", 14 }, { L"order", L"pg", 22 }, { L"user", L"redis", 20 },
        { L"auth", L"redis", 18 }, { L"inv", L"pg", 12 }, { L"mq", L"inv", 10 },
    };

    const std::vector<GraphNode> flowNodes = {
        { .id = L"n1", .name = L"需求评审", .value = 22, .category = 0, .symbolSize = 26.f, .x = 0.f,   .y = 50.f },
        { .id = L"n2", .name = L"架构设计", .value = 26, .category = 1, .symbolSize = 26.f, .x = 120.f, .y = 15.f },
        { .id = L"n3", .name = L"原型设计", .value = 24, .category = 1, .symbolSize = 26.f, .x = 120.f, .y = 85.f },
        { .id = L"n4", .name = L"编码实现", .value = 34, .category = 1, .symbolSize = 30.f, .x = 250.f, .y = 50.f },
        { .id = L"n5", .name = L"自动化测试", .value = 28, .category = 2, .symbolSize = 26.f, .x = 370.f, .y = 50.f },
        { .id = L"n6", .name = L"灰度发布", .value = 24, .category = 2, .symbolSize = 26.f, .x = 480.f, .y = 50.f },
    };
    const std::vector<GraphEdge> flowEdges = {
        { L"n1", L"n2", 1, L"方案" }, { L"n1", L"n3", 1, L"交互" },
        { L"n2", L"n4", 1 }, { L"n3", L"n4", 1 },
        { L"n4", L"n5", 1, L"PR" }, { L"n5", L"n6", 1, L"通过" },
        { L"n5", L"n4", 1, L"返工", 0.35f, true, Color::rgb(0xEF4444u) },
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"微调节点权重", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"支持鼠标拖拽单个节点实时弹性联动、滚轮缩放、空白处拖拽平移与悬停一跳邻接高亮",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"微服务依赖拓扑（力导向 + 拖拽）", L"Force-Directed Graph (Draggable + Roam)", [&] {
                GraphChart({
                    .categories = kCats,
                    .nodes = svcNodes,
                    .edges = svcEdges,
                    .layout = GraphLayout::Force,
                    .directed = true,
                    .draggable = true,
                    .roam = true,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });

            GalleryCard(L"环形弯弧关系图（类目图例开关）", L"Circular Layout Graph", [&] {
                GraphChart({
                    .categories = kCats,
                    .nodes = svcNodes,
                    .edges = svcEdges,
                    .layout = GraphLayout::Circular,
                    .directed = false,
                    .edgeCurveness = 0.28f,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });

            GalleryCard(L"研发流水线有向图（固定坐标 + 返工回弧）", L"Simple Directed Workflow Graph", [&] {
                GraphChart({
                    .nodes = flowNodes,
                    .edges = flowEdges,
                    .layout = GraphLayout::None,
                    .directed = true,
                    .draggable = true,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });

            GalleryCard(L"无向社区集群网络（强斥力分布）", L"Undirected Community Network", [&] {
                GraphChart({
                    .categories = kCats,
                    .nodes = svcNodes,
                    .edges = svcEdges,
                    .layout = GraphLayout::Force,
                    .directed = false,
                    .edgeCurveness = 0.14f,
                    .repulsion = 190.f,
                    .edgeLength = 82.f,
                }, Mod().fixedHeight(250.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 16. 树图 TreeChart 画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoTreeGalleryAll() {
    const TreeChartNode archRoot = {
        .name = L"elcpp", .value = 100, .children = {
            { .name = L"Core", .value = 32, .children = {
                { .name = L"Composer", .value = 12 },
                { .name = L"Layout",   .value = 11 },
                { .name = L"Anim",     .value = 9 },
            } },
            { .name = L"Gfx", .value = 28, .children = {
                { .name = L"D2D",      .value = 15 },
                { .name = L"Cairo",    .value = 13 },
            } },
            { .name = L"Widgets", .value = 40, .children = {
                { .name = L"Form",     .value = 14 },
                { .name = L"Charts",   .value = 18 },
                { .name = L"Overlay",  .value = 8 },
            } },
        },
    };

    TreeChartNode collapsedRoot = archRoot;
    collapsedRoot.children[0].collapsed = true;
    collapsedRoot.children[2].collapsed = true;

    Column(Mod().gapSize(12.f), [&] {
        StyledText(L"点击任意带子节点的分支圆点可平滑折叠/展开子树，悬停高亮根节点到当前节点的完整路径",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"从左到右曲线树图（点击折叠/展开）", L"From Left to Right Tree", [&] {
                TreeChart({
                    .root = archRoot,
                    .layout = TreeLayout::LeftToRight,
                    .edgeShape = TreeEdgeShape::Curve,
                    .collapsible = true,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"自顶向下直角折线组织树", L"Top-to-Bottom Polyline Org Tree", [&] {
                TreeChart({
                    .root = archRoot,
                    .layout = TreeLayout::TopToBottom,
                    .edgeShape = TreeEdgeShape::Polyline,
                    .collapsible = true,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"径向放射树图", L"Radial Tree", [&] {
                TreeChart({
                    .root = archRoot,
                    .layout = TreeLayout::Radial,
                    .edgeShape = TreeEdgeShape::Curve,
                    .collapsible = true,
                    .nodeRadius = 4.5f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"初始折叠子树（带计数角标点击展开）", L"Collapsible Tree with Badges", [&] {
                TreeChart({
                    .root = collapsedRoot,
                    .layout = TreeLayout::LeftToRight,
                    .edgeShape = TreeEdgeShape::Curve,
                    .collapsible = true,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 17. 平行坐标 ParallelChart 画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoParallelGalleryAll() {
    auto seed = UseState<int>(0);
    const double d = static_cast<double>(seed.get() % 3) * 8.0;

    const std::vector<ParallelAxis> aqiAxes = {
        { .name = L"AQI",   .min = 0, .max = 260 },
        { .name = L"PM2.5", .min = 0, .max = 200 },
        { .name = L"PM10",  .min = 0, .max = 260 },
        { .name = L"SO2",   .min = 0, .max = 60 },
        { .name = L"等级",  .categories = { L"优", L"良", L"轻度", L"中度", L"重度" } },
    };
    const std::vector<std::vector<double>> bjRows = {
        { 55 + d, 32, 56, 12, 1 }, { 82, 55, 92, 18, 1 }, { 126 + d, 92, 138, 28, 2 },
        { 175, 132, 188, 36, 3 }, { 218, 168, 224, 46, 4 }, { 96, 68, 108, 20, 1 },
    };
    const std::vector<std::vector<double>> shRows = {
        { 42, 24, 44, 8, 0 }, { 64 + d, 42, 68, 14, 1 }, { 78, 52, 84, 16, 1 },
        { 108, 76, 118, 22, 2 }, { 52, 31, 58, 10, 1 }, { 38, 20, 40, 7, 0 },
    };
    const std::vector<std::vector<double>> gzRows = {
        { 36, 18, 35, 6, 0 }, { 48, 26, 49, 9, 0 }, { 72 + d, 44, 76, 13, 1 },
        { 58, 34, 62, 11, 1 }, { 44, 22, 46, 8, 0 }, { 88, 58, 94, 17, 1 },
    };

    const std::vector<ParallelAxis> hwAxes = {
        { .name = L"单核分", .min = 1200, .max = 3200 },
        { .name = L"多核分", .min = 6000, .max = 24000 },
        { .name = L"功耗W",  .min = 15,   .max = 125, .inverse = true },
        { .name = L"内存GB", .min = 8,    .max = 64 },
        { .name = L"价格k",  .min = 3,    .max = 18,  .inverse = true },
    };
    const std::vector<std::vector<double>> hwA = {
        { 2850, 21200, 65, 32, 12.5 }, { 3050, 22800, 95, 64, 16.8 }, { 2620, 17400, 45, 32, 9.6 },
    };
    const std::vector<std::vector<double>> hwB = {
        { 2240, 14200, 28, 16, 6.2 }, { 2480, 16500, 35, 24, 7.8 }, { 1950, 11200, 20, 16, 4.9 },
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"扰动多维样本", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"在任意垂直坐标轴上按住左键上下拖拽即可创建刷选过滤区（支持多轴联合筛选，单击该轴清除）",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"空气质量多维平行坐标（支持刷选）", L"Parallel AQI (Multi-Axis Brush)", [&] {
                ParallelChart({
                    .axes = aqiAxes,
                    .series = {
                        { .name = L"北京", .rows = bjRows, .opacity = 0.62f },
                        { .name = L"上海", .rows = shRows, .opacity = 0.62f },
                        { .name = L"广州", .rows = gzRows, .opacity = 0.62f },
                    },
                    .brushable = true,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"硬件选型柔滑平行坐标（反转成本轴）", L"Smooth Parallel with Inverse Axes", [&] {
                ParallelChart({
                    .axes = hwAxes,
                    .series = {
                        { .name = L"工作站", .rows = hwA, .lineWidth = 2.f, .opacity = 0.72f, .smooth = true },
                        { .name = L"轻薄本", .rows = hwB, .lineWidth = 2.f, .opacity = 0.72f, .smooth = true },
                    },
                    .brushable = true,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"单系列高密度多维样本", L"Basic Parallel Coordinates", [&] {
                std::vector<std::vector<double>> dense;
                for (int i = 0; i < 16; ++i) {
                    const double f = static_cast<double>(i) / 15.0;
                    dense.push_back({ 40 + f * 180 + d * 0.5, 25 + std::sin(f * 3.1) * 90 + 60,
                                      50 + f * 160, 10 + std::cos(f * 2.5) * 18 + 20, static_cast<double>(i % 5) });
                }
                ParallelChart({
                    .axes = aqiAxes,
                    .series = { { .name = L"监测样本", .rows = dense, .color = Color::rgb(0x567799u), .opacity = 0.45f } },
                    .legend = { .show = false },
                    .brushable = true,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"柔和曲线对比（两地特征聚类）", L"Clustered Smooth Parallel", [&] {
                ParallelChart({
                    .axes = aqiAxes,
                    .series = {
                        { .name = L"北方样本", .rows = bjRows, .color = Color::rgb(0xF97316u), .opacity = 0.65f, .smooth = true },
                        { .name = L"南方样本", .rows = gzRows, .color = Color::rgb(0x10B981u), .opacity = 0.65f, .smooth = true },
                    },
                    .brushable = true,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });
        });
    });
}

// =========================================================================
// 18. 主题河流图 ThemeRiverChart 画廊（4 种 ECharts 经典示例）
// =========================================================================

void demoThemeRiverGalleryAll() {
    auto seed = UseState<int>(0);
    const double d = static_cast<double>(seed.get() % 3) * 6.0;

    static const std::vector<std::wstring> kMonths = {
        L"1月", L"2月", L"3月", L"4月", L"5月", L"6月", L"7月", L"8月", L"9月", L"10月",
    };

    const std::vector<ThemeRiverSeries> musicStreams = {
        { .name = L"流行", .values = { 18, 22, 28 + d, 35, 30, 26, 32, 38, 29, 24 } },
        { .name = L"电子", .values = { 12, 16, 20, 24, 34 + d, 40, 36, 28, 22, 18 } },
        { .name = L"摇滚", .values = { 24, 20, 18, 16, 18, 22, 25 + d, 20, 17, 15 } },
        { .name = L"民谣", .values = { 14, 18, 22, 19, 15, 14, 16, 22, 28 + d, 32 } },
        { .name = L"古典", .values = { 10, 12, 14, 12, 11, 13, 12, 14, 16, 18 } },
    };

    const std::vector<ThemeRiverSeries> cloudStreams = {
        { .name = L"AI 推理", .values = { 10, 14, 19, 26, 34 + d, 42, 48, 54, 60, 66 } },
        { .name = L"对象存储", .values = { 26, 28, 30, 31, 32, 34, 35, 36, 38, 39 } },
        { .name = L"容器计算", .values = { 22, 25, 29, 32, 30, 28, 31 + d, 35, 34, 36 } },
        { .name = L"数据库",   .values = { 18, 19, 21, 20, 22, 23, 24, 25, 26, 27 } },
    };

    static const std::vector<Color> kOceanPalette = {
        Color::rgb(0x0EA5E9u), Color::rgb(0x567799u), Color::rgb(0x14B8A6u),
        Color::rgb(0xF59E0Bu), Color::rgb(0xEC4899u),
    };

    Column(Mod().gapSize(12.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"切换周期声量", .type = ButtonType::Primary, .size = ControlSize::Sm,
                     .onClick = [seed] { seed.set(seed.peek() + 1); }, .iconName = L"refresh" });
            StyledText(L"点击图例开关任意主题，河流流带围绕中心轴自动对称重排并平滑过渡",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Grid({ .tracks = kGalleryCols, .count = 2, .gap = 14.f }, Mod(), [&] {
            GalleryCard(L"经典多主题河流图（内嵌主题名）", L"ThemeRiver (Symmetric Silhouette)", [&] {
                ThemeRiverChart({
                    .timeLabels = kMonths,
                    .series = musicStreams,
                    .showLabels = true,
                    .smoothness = 0.42f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"云服务负载潮汐（定制海蓝配色）", L"Cloud Traffic ThemeRiver", [&] {
                ThemeRiverChart({
                    .timeLabels = kMonths,
                    .series = cloudStreams,
                    .palette = kOceanPalette,
                    .showLabels = true,
                    .smoothness = 0.46f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"折面河流图（低平滑度对比）", L"Crisp Angular ThemeRiver", [&] {
                ThemeRiverChart({
                    .timeLabels = kMonths,
                    .series = cloudStreams,
                    .showLabels = true,
                    .smoothness = 0.08f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });

            GalleryCard(L"纯净流带模式（隐藏流内标签）", L"Clean ThemeRiver (Tooltip Focus)", [&] {
                ThemeRiverChart({
                    .timeLabels = kMonths,
                    .series = musicStreams,
                    .palette = kOceanPalette,
                    .showLabels = false,
                    .smoothness = 0.44f,
                }, Mod().fixedHeight(245.f).growWeight(1.f));
            });
        });
    });
}

const Example kGraphExamples[] = {
    { "ECharts 关系图 / 拓扑图画廊（4 种经典形态）",
      "双列画廊复刻力导向可拖拽拓扑、环形弯弧关系图、固定坐标有向流水线与社区网络，支持滚轮缩放平移与一跳邻接高亮。",
      demoGraphGalleryAll,
      R"el(GraphChart({
    .categories = { L"接入层", L"核心服务", L"数据存储" },
    .nodes = nodes,
    .edges = edges,
    .layout = GraphLayout::Force,
    .directed = true,
    .draggable = true,
    .roam = true,
}, Mod().fixedHeight(250.f));)el" },
};

const ApiRow kGraphProps[] = {
    { "nodes / edges / categories", "vector<...>", "{}", "节点、有向/无向边与可选分类（自动生成可交互图例）" },
    { "layout", "GraphLayout", "Force", "Force（力导向）/ Circular（环形）/ None（固定坐标）" },
    { "draggable / roam / focusAdjacency", "bool", "true / true / true", "节点弹性拖拽、滚轮缩放平移与一跳邻接高亮" },
    { "directed / edgeCurveness", "bool / float", "false / 0.0", "有向箭头与二次贝塞尔弯弧曲率" },
};

const Example kTreeExamples[] = {
    { "ECharts 树图画廊（4 种经典形态）",
      "双列画廊复刻左→右曲线树、自顶向下直角折线组织树、径向放射树与初始折叠带角标树，支持点击平滑折叠展开。",
      demoTreeGalleryAll,
      R"el(TreeChart({
    .root = archRoot,
    .layout = TreeLayout::LeftToRight,
    .edgeShape = TreeEdgeShape::Curve,
    .collapsible = true,
}, Mod().fixedHeight(245.f));)el" },
};

const ApiRow kTreeProps[] = {
    { "root", "TreeChartNode", "{}", "递归树结构（支持预设 collapsed 初始折叠）" },
    { "layout / edgeShape", "TreeLayout / TreeEdgeShape", "LeftToRight / Curve", "左→右 / 上→下 / 径向布局，曲线或直角折线连枝" },
    { "collapsible / nodeRadius", "bool / float", "true / 5.0", "点击分支节点平滑折叠/展开子树（带隐藏计数角标）" },
};

const Example kParallelExamples[] = {
    { "ECharts 平行坐标画廊（4 种经典形态）",
      "双列画廊复刻 AQI 多维平行坐标、反转成本轴硬件选型、单系列高密度样本与平滑曲线聚类，支持每轴拖拽刷选过滤。",
      demoParallelGalleryAll,
      R"el(ParallelChart({
    .axes = aqiAxes,
    .series = { { .name = L"北京", .rows = bjRows }, { .name = L"上海", .rows = shRows } },
    .brushable = true,
}, Mod().fixedHeight(245.f));)el" },
};

const ApiRow kParallelProps[] = {
    { "axes", "vector<ParallelAxis>", "{}", "多维平行轴定义（支持数值轴自动刻度、反转轴与离散类目轴）" },
    { "series[].rows / smooth", "vector<vector<double>> / bool", "{} / false", "多维折线样本集与柔滑贝塞尔连接开关" },
    { "brushable", "bool", "true", "在任意垂直轴按住左键拖拽刷选区间，支持多轴联合筛选与单击清除" },
};

const Example kThemeRiverExamples[] = {
    { "ECharts 主题河流图画廊（4 种经典形态）",
      "双列画廊复刻对称 Silhouette 流式堆叠、云服务流量潮汐、低平滑度折面河流与纯净流带，支持图例开关重排。",
      demoThemeRiverGalleryAll,
      R"el(ThemeRiverChart({
    .timeLabels = months,
    .series = streams,
    .showLabels = true,
    .smoothness = 0.42f,
}, Mod().fixedHeight(245.f));)el" },
};

const ApiRow kThemeRiverProps[] = {
    { "timeLabels / series", "vector<...>", "{}", "时间刻度标签与各主题时间序列流量值" },
    { "showLabels / smoothness", "bool / float", "true / 0.42", "河流最宽处自动反色标注主题名与流带单调平滑张力" },
};

}  // namespace

void RegisterCharts(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "chart-line",
        .group = "图表",
        .title = "折线图",
        .desc = "9 卡片 ECharts 画廊：基础/平滑/面积/堆叠/线尾标签/三态阶梯/阈值标注/对数轴/Time+DataZoom。",
        .examples = kLineExamples,
        .exampleCount = std::size(kLineExamples),
        .props = kLineProps,
        .propCount = std::size(kLineProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-bar",
        .group = "图表",
        .title = "柱状图",
        .desc = "9 卡片 ECharts 画廊：背景槽/单柱色/渐变分组/柱内堆叠/横向条形/正负标注/Bar Race/DataZoom。",
        .examples = kBarExamples,
        .exampleCount = std::size(kBarExamples),
        .props = kBarProps,
        .propCount = std::size(kBarProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-pie",
        .group = "图表",
        .title = "饼图",
        .desc = "10 卡片 ECharts 画廊：访问来源/圆角环/标准环/半环形/大间隙/单色玫瑰/纹理/南丁格尔/嵌套双环/翻页图例。",
        .examples = kPieExamples,
        .exampleCount = std::size(kPieExamples),
        .props = kPieProps,
        .propCount = std::size(kPieProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-scatter",
        .group = "图表",
        .title = "散点图",
        .desc = "7 卡片 ECharts 画廊：基础散点/多形状分组/气泡图/象限均值/分段着色/对数散点/DataZoom。",
        .examples = kScatterExamples,
        .exampleCount = std::size(kScatterExamples),
        .props = kScatterProps,
        .propCount = std::size(kScatterProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-radar",
        .group = "图表",
        .title = "雷达图",
        .desc = "4 卡片 ECharts 画廊：预算开销基础雷达/圆形刻度雷达/自定义下限多顶点/可翻页多系列雷达。",
        .examples = kRadarExamples,
        .exampleCount = std::size(kRadarExamples),
        .props = kRadarProps,
        .propCount = std::size(kRadarProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-gauge",
        .group = "图表",
        .title = "仪表盘",
        .desc = "6 卡片 ECharts 画廊：基础评分表/进度表/阶段速度表/180°半圆气温表/极简环表/多指针弹簧表。",
        .examples = kGaugeExamples,
        .exampleCount = std::size(kGaugeExamples),
        .props = kGaugeProps,
        .propCount = std::size(kGaugeProps),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-combo",
        .group = "图表",
        .title = "折柱混合图",
        .desc = "5 卡片 ECharts 画廊：降水温度双轴/堆叠柱+趋势/双轴警戒带/虚线目标率/12月 DataZoom。",
        .examples = kComboExamples,
        .exampleCount = std::size(kComboExamples),
        .props = kComboProps,
        .propCount = std::size(kComboProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-heatmap",
        .group = "图表",
        .title = "热力图",
        .desc = "4 卡片 ECharts 画廊：笛卡尔时段矩阵/特征相关性矩阵/GitHub 贡献日历/负载日历，含可拖拽 VisualMap 色带。",
        .examples = kHeatmapExamples,
        .exampleCount = std::size(kHeatmapExamples),
        .props = kHeatmapProps,
        .propCount = std::size(kHeatmapProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-funnel",
        .group = "图表",
        .title = "漏斗图",
        .desc = "4 卡片 ECharts 画廊：转化漏斗/预期与实际对比双漏斗/升序金字塔/左对齐步进转化率漏斗。",
        .examples = kFunnelExamples,
        .exampleCount = std::size(kFunnelExamples),
        .props = kFunnelProps,
        .propCount = std::size(kFunnelProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-candlestick",
        .group = "图表",
        .title = "蜡烛图",
        .desc = "4 卡片 ECharts 画廊：基础 K 线/MA均线+成交量+DataZoom/空心阳线+极值标注/支撑压力区间带。",
        .examples = kCandlestickExamples,
        .exampleCount = std::size(kCandlestickExamples),
        .props = kCandlestickProps,
        .propCount = std::size(kCandlestickProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-boxplot",
        .group = "图表",
        .title = "盒须图",
        .desc = "4 卡片 ECharts 画廊：原始样本自动 Tukey 五数与离群点/多集群分组/横向盒须/SLA 警戒带。",
        .examples = kBoxplotExamples,
        .exampleCount = std::size(kBoxplotExamples),
        .props = kBoxplotProps,
        .propCount = std::size(kBoxplotProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-treemap",
        .group = "图表",
        .title = "矩形树图",
        .desc = "4 卡片 ECharts 画廊：Squarified 磁盘体积占比/扁平模块/暖色三级树/紧凑色块，支持点击下钻与面包屑返回。",
        .examples = kTreemapExamples,
        .exampleCount = std::size(kTreemapExamples),
        .props = kTreemapProps,
        .propCount = std::size(kTreemapProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-sankey",
        .group = "图表",
        .title = "桑基图",
        .desc = "4 卡片 ECharts 画廊：能源渐变流带/用户路径源色流带/纵向预算流向/中性灰流带，支持悬停上下游高亮。",
        .examples = kSankeyExamples,
        .exampleCount = std::size(kSankeyExamples),
        .props = kSankeyProps,
        .propCount = std::size(kSankeyProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-sunburst",
        .group = "图表",
        .title = "旭日图",
        .desc = "4 卡片 ECharts 画廊：咖啡风味轮三层下钻/圆角间距旭日图/大内环占比/紧凑全览，支持点击中心圆返回。",
        .examples = kSunburstExamples,
        .exampleCount = std::size(kSunburstExamples),
        .props = kSunburstProps,
        .propCount = std::size(kSunburstProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-graph",
        .group = "图表",
        .title = "关系图",
        .desc = "4 卡片 ECharts 画廊：力导向可拖拽拓扑/环形弯弧/固定坐标有向流水线/无向社区网络，支持缩放平移与邻接高亮。",
        .examples = kGraphExamples,
        .exampleCount = std::size(kGraphExamples),
        .props = kGraphProps,
        .propCount = std::size(kGraphProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-tree",
        .group = "图表",
        .title = "树图",
        .desc = "4 卡片 ECharts 画廊：左→右曲线树/自顶向下折线组织树/径向放射树/初始折叠带角标树，支持点击平滑折叠展开。",
        .examples = kTreeExamples,
        .exampleCount = std::size(kTreeExamples),
        .props = kTreeProps,
        .propCount = std::size(kTreeProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-parallel",
        .group = "图表",
        .title = "平行坐标图",
        .desc = "4 卡片 ECharts 画廊：AQI 多维对比/反转成本轴硬件选型/高密度样本/平滑曲线聚类，支持每轴拖拽刷选过滤。",
        .examples = kParallelExamples,
        .exampleCount = std::size(kParallelExamples),
        .props = kParallelProps,
        .propCount = std::size(kParallelProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "chart-themeriver",
        .group = "图表",
        .title = "主题河流图",
        .desc = "4 卡片 ECharts 画廊：对称 Silhouette 流式堆叠/云服务负载潮汐/折面河流/纯净流带，支持图例平滑重排。",
        .examples = kThemeRiverExamples,
        .exampleCount = std::size(kThemeRiverExamples),
        .props = kThemeRiverProps,
        .propCount = std::size(kThemeRiverProps),
        .events = kChartEvents,
        .eventCount = std::size(kChartEvents),
        .tokens = kChartTokens,
        .tokenCount = std::size(kChartTokens),
        .status = "稳定",
    });
}

}  // namespace showcase
