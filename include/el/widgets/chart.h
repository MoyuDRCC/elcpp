// 图表组件声明：折线图 / 柱状图 / 饼图 / 散点图 / 雷达图 / 仪表盘 / 折柱混合图（双 Y 轴）。
// 全面对齐 ECharts 核心能力：DataZoom 缩放滑块、MarkLine/MarkPoint/MarkArea 标注、
// VisualMap 分段着色、对数/时间/反转轴、多形状 Symbol、饼图圆角/半圆/选中弹出、动态排序柱图与多指针仪表盘。
#pragma once

#include "el/widgets/chart_common.h"

namespace el::ui {

// ---------------- 1. 折线图 / 面积图 ----------------

enum class LineStepMode : uint8_t { None, Start, Middle, End };

struct LineSeries {
    std::wstring name;
    std::vector<double> data;      // 支持 NaN 表示缺失点
    Color color{ 0u };             // alpha == 0 时自动取调色板
    bool smooth = false;           // 单调三次贝塞尔平滑曲线（无过冲）
    float smoothTension = 0.42f;   // 平滑张力 [0, 0.5]
    bool areaFill = false;         // 垂直渐变面积填充
    float areaOpacity = 0.24f;
    bool dashed = false;
    bool step = false;             // 兼容简写：true 等价于 LineStepMode::End
    float lineWidth = 2.2f;
    bool showSymbol = true;
    float symbolSize = 6.f;
    bool showValues = false;
    std::wstring stack;            // 非空时同组名系列堆叠累加
    bool connectNulls = false;     // true 时跨过 NaN 点连线
    // ---- ECharts 对齐扩展 ----
    LineStepMode stepMode = LineStepMode::None;
    ChartSymbol symbol = ChartSymbol::EmptyCircle;
    bool endLabel = false;         // 线尾标签（显示系列名与末点值）
};

struct LineChartProps {
    ChartTitle title;
    std::vector<std::wstring> xCategories;
    std::vector<LineSeries> series;
    ChartAxis xAxis;
    ChartAxis yAxis;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
    // ---- ECharts 对齐扩展 ----
    std::vector<double> xValues;   // 可选数值/时间戳 X 坐标（用于时间轴/对数 X 轴）
    std::vector<ChartMarkLine> markLines;
    std::vector<ChartMarkPoint> markPoints;
    std::vector<ChartMarkArea> markAreas;
    std::vector<ChartVisualPiece> visualPieces;
    ChartDataZoom dataZoom;
};

void LineChart(const LineChartProps& props, Modifier m = {});

// ---------------- 2. 柱状图 / 条形图 ----------------

enum class BarLabelPos : uint8_t { Outside, Inside, InsideTop };

struct BarSeries {
    std::wstring name;
    std::vector<double> data;
    Color color{ 0u };
    std::wstring stack;            // 非空时同组名系列堆叠
    bool showBackground = false;   // 柱体背景槽
    bool gradient = false;         // 顶部受光渐变
    bool showValues = false;       // 柱顶/柱内显示数值（带滚数插值）
    float borderRadius = 4.f;
    // ---- ECharts 对齐扩展 ----
    std::vector<Color> itemColors; // 可选单柱独立配色（非空且 alpha!=0 时覆盖系列色）
    BarLabelPos labelPos = BarLabelPos::Outside;
    float barMaxWidth = 0.f;       // >0 时限制最大柱宽（DIP）
    float barMinHeight = 0.f;      // >0 时非零极小值保底高度（DIP）
};

struct BarChartProps {
    ChartTitle title;
    std::vector<std::wstring> categories;
    std::vector<BarSeries> series;
    ChartAxis xAxis;
    ChartAxis yAxis;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    bool horizontal = false;       // true = 横向条形图
    float barGapRatio = 0.18f;     // 同类目柱间距比例
    float categoryGapRatio = 0.34f;// 类目间留白比例
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
    // ---- ECharts 对齐扩展 ----
    bool realtimeSort = false;     // true 时按首系列降序动态重排并平滑位移（Racing Bar）
    std::vector<ChartMarkLine> markLines;
    std::vector<ChartMarkPoint> markPoints;
    std::vector<ChartMarkArea> markAreas;
    std::vector<ChartVisualPiece> visualPieces;
    ChartDataZoom dataZoom;
};

void BarChart(const BarChartProps& props, Modifier m = {});

// ---------------- 3. 饼图 / 环形图 / 南丁格尔玫瑰图 ----------------

enum class PieRoseType : uint8_t { None, Radius, Area };
enum class PieSelectedMode : uint8_t { None, Single, Multiple };
enum class PieLabelPos : uint8_t { Outside, Inside, None };

struct PieItem {
    std::wstring name;
    double value = 0.0;
    Color color{ 0u };
    bool selected = false;         // 初始选中状态
};

struct PieChartProps {
    ChartTitle title;
    std::vector<PieItem> items;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    float innerRadiusRatio = 0.f;  // 0 = 实心饼图；如 0.56f = 环形图
    float outerRadiusRatio = 0.76f;
    float padAngleDeg = 1.2f;      // 扇区间隙角度
    float startAngleDeg = -90.f;   // 起始角度（-90° = 12 点方向）
    PieRoseType roseType = PieRoseType::None;
    bool showLabels = true;        // 外部标签与防重叠引导线
    bool showPercent = true;
    std::wstring centerTitle;      // 环形图中心副标题
    std::wstring centerValue;      // 环形图中心主指标
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
    // ---- ECharts 对齐扩展 ----
    float endAngleDeg = static_cast<float>(kChartAuto); // NaN = 整圆 360°；如 -180°→0° 为半圆饼图
    float borderRadius = 0.f;      // 扇区外/内角圆角半径（DIP，对标 ECharts itemStyle.borderRadius）
    Color borderColor{ 0u };       // 扇区描边色（alpha != 0 时生效）
    float borderWidth = 0.f;       // 扇区描边宽（DIP）
    PieSelectedMode selectedMode = PieSelectedMode::None;
    float selectedOffset = 10.f;   // 点击选中时径向弹出距离（DIP）
    PieLabelPos labelPos = PieLabelPos::Outside;
    bool hatchPattern = false;     // 矢量纹理斜线填充（对标 ECharts 纹理/贴花饼图）
    std::vector<PieItem> innerItems; // 非空时绘制内嵌双环饼图（对标 ECharts Nested Pies）
    float nestedRadiusRatio = 0.44f; // 内嵌饼图外半径占主外半径比例
};

void PieChart(const PieChartProps& props, Modifier m = {});

// ---------------- 4. 散点图 / 气泡图 ----------------

struct ScatterPoint {
    double x = 0.0;
    double y = 0.0;
    double size = 1.0;             // bubble = true 时映射气泡半径
    std::wstring label;
};

struct ScatterSeries {
    std::wstring name;
    std::vector<ScatterPoint> points;
    Color color{ 0u };
    bool bubble = false;
    float minRadius = 4.5f;
    float maxRadius = 18.f;
    float opacity = 0.78f;
    // ---- ECharts 对齐扩展 ----
    ChartSymbol symbol = ChartSymbol::Circle;
};

struct ScatterChartProps {
    ChartTitle title;
    std::vector<ScatterSeries> series;
    ChartAxis xAxis;
    ChartAxis yAxis;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
    // ---- ECharts 对齐扩展 ----
    std::vector<ChartMarkLine> markLines;
    std::vector<ChartMarkPoint> markPoints;
    std::vector<ChartMarkArea> markAreas;
    std::vector<ChartVisualPiece> visualPieces;
    ChartDataZoom dataZoom;
};

void ScatterChart(const ScatterChartProps& props, Modifier m = {});

// ---------------- 5. 雷达图 ----------------

struct RadarIndicator {
    std::wstring name;
    double max = 100.0;
    double min = 0.0;              // 独立轴下限（对标 ECharts indicator.min）
};

struct RadarSeries {
    std::wstring name;
    std::vector<double> values;
    Color color{ 0u };
    float areaOpacity = 0.22f;
    float lineWidth = 2.0f;
    bool showSymbol = true;
    ChartSymbol symbol = ChartSymbol::EmptyCircle;
};

struct RadarChartProps {
    ChartTitle title;
    std::vector<RadarIndicator> indicators;
    std::vector<RadarSeries> series;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    bool circular = false;         // false = 多边形蛛网，true = 同心圆网格
    int splitNumber = 4;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
    bool showAxisValues = false;   // 在主放射轴显示刻度数值
};

void RadarChart(const RadarChartProps& props, Modifier m = {});

// ---------------- 6. 仪表盘 ----------------

struct GaugeRange {
    float upToRatio = 1.f;         // 分段终点比例 (0, 1]，按升序配置
    Color color{ 0u };
};

struct GaugePointerItem {
    double value = 0.0;
    std::wstring name;
    Color color{ 0u };             // alpha == 0 自动取调色板
};

struct GaugeChartProps {
    ChartTitle title;
    double value = 0.0;
    double min = 0.0;
    double max = 100.0;
    std::wstring unit;
    std::wstring label;            // 中心下方指标名（如 L"CPU 负载"）
    float startAngleDeg = 135.f;   // 起点角（度，屏幕坐标系 0° 为 3 点方向，顺时针增大）
    float endAngleDeg = 405.f;     // 终点角（135° → 405° 为经典 270° 表盘；180° → 360° 为半圆表盘）
    int splitNumber = 5;
    int minorTicks = 4;
    float arcWidth = 14.f;
    bool showProgress = true;
    bool showPointer = true;
    bool showTicks = true;
    std::vector<GaugeRange> ranges; // 非空时底轨分段着色
    Color color{ 0u };              // 进度弧与指针主色（alpha == 0 取主题主色）
    ChartAnimation animation;
    std::function<std::wstring(double)> valueFormatter;
    // ---- ECharts 对齐扩展 ----
    std::vector<GaugePointerItem> pointers; // 非空时启用多指针模式（每根指针独立弹簧驱动）
};

void GaugeChart(const GaugeChartProps& props, Modifier m = {});

// ---------------- 7. 折柱混合图（支持左右双 Y 轴） ----------------

enum class ComboSeriesKind : uint8_t { Bar, Line };

struct ComboSeries {
    std::wstring name;
    ComboSeriesKind kind = ComboSeriesKind::Bar;
    std::vector<double> data;
    int yAxisIndex = 0;            // 0 = 左 Y 轴，1 = 右 Y 轴
    Color color{ 0u };
    std::wstring stack;            // Bar 堆叠分组名
    bool smooth = true;            // Line 平滑曲线
    bool areaFill = false;         // Line 面积填充
    bool dashed = false;           // Line 虚线
    bool gradient = false;         // Bar 渐变
    bool showSymbol = true;
    float borderRadius = 4.f;
    ChartSymbol symbol = ChartSymbol::EmptyCircle;
};

struct ComboChartProps {
    ChartTitle title;
    std::vector<std::wstring> categories;
    std::vector<ComboSeries> series;
    ChartAxis xAxis;
    ChartAxis yAxisLeft;
    ChartAxis yAxisRight;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
    // ---- ECharts 对齐扩展 ----
    std::vector<ChartMarkLine> markLines;
    std::vector<ChartMarkPoint> markPoints;
    std::vector<ChartMarkArea> markAreas;
    ChartDataZoom dataZoom;
};

void ComboChart(const ComboChartProps& props, Modifier m = {});

// ---------------- 8. 热力图 / 日历热力图 ----------------

struct HeatmapCell {
    int x = 0;                     // 列索引（对应 xCategories）
    int y = 0;                     // 行索引（对应 yCategories）
    double value = 0.0;            // 数值（NaN 表示空缺）
    std::wstring label;            // 可选自定义单元格/提示文字
};

struct CalendarDay {
    int year = 2025;
    int month = 1;                 // 1..12
    int day = 1;                   // 1..31
    double value = 0.0;
    std::wstring label;
};

struct HeatmapChartProps {
    ChartTitle title;
    // 矩阵模式（calendarMode == false）
    std::vector<std::wstring> xCategories;
    std::vector<std::wstring> yCategories;
    std::vector<HeatmapCell> cells;
    // 日历模式（calendarMode == true，GitHub 贡献热力图风格）
    bool calendarMode = false;
    std::vector<CalendarDay> calendarDays;
    bool calendarMondayFirst = true;  // true = 周一为首行，false = 周日为首行
    // 公共配置
    ChartAxis xAxis;
    ChartAxis yAxis;
    ChartVisualMap visualMap;
    ChartTooltip tooltip;
    ChartAnimation animation;
    bool showValues = false;       // 矩阵格内显示数值（按背景亮度自动选黑白字）
    float cellGap = 2.f;           // 单元格间距（DIP）
    float cellRadius = 3.f;        // 单元格圆角（DIP）
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void HeatmapChart(const HeatmapChartProps& props, Modifier m = {});

// ---------------- 9. 漏斗图 / 金字塔图 ----------------

enum class FunnelSort : uint8_t { Descending, Ascending, None };
enum class FunnelAlign : uint8_t { Center, Left, Right };
enum class FunnelLabelPos : uint8_t { Inside, Right, Left };

struct FunnelItem {
    std::wstring name;
    double value = 0.0;
    Color color{ 0u };
};

struct FunnelChartProps {
    ChartTitle title;
    std::vector<FunnelItem> items;
    std::vector<FunnelItem> compareItems; // 非空时绘制外层预期 vs 内层实际对比双漏斗
    std::wstring primaryName = L"实际";
    std::wstring compareName = L"预期";
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    FunnelSort sort = FunnelSort::Descending; // Descending=标准漏斗，Ascending=金字塔
    FunnelAlign align = FunnelAlign::Center;
    FunnelLabelPos labelPos = FunnelLabelPos::Inside;
    float gap = 2.5f;              // 层间垂直缝隙（DIP）
    float minWidthRatio = 0.08f;   // 尖端最小宽度比例（0 = 尖底三角形）
    float maxWidthRatio = 0.82f;   // 最宽处占绘图区宽度比例
    bool showPercent = true;       // 显示相对首项的转化率百分比
    bool showConversion = false;   // 右侧标注相邻层转化率
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void FunnelChart(const FunnelChartProps& props, Modifier m = {});

// ---------------- 10. K 线图 / 蜡烛图 ----------------

struct CandlestickItem {
    std::wstring date;
    double open = 0.0;
    double close = 0.0;
    double low = 0.0;
    double high = 0.0;
    double volume = kChartAuto;    // >= 0 且 showVolume=true 时绘制下方成交量柱
};

struct CandlestickChartProps {
    ChartTitle title;
    std::vector<CandlestickItem> items;
    ChartAxis xAxis;
    ChartAxis yAxis;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    Color upColor = Color::rgb(0xEB5454u);    // 阳线（收盘 >= 开盘，默认红涨；可改为绿涨）
    Color downColor = Color::rgb(0x47B262u);  // 阴线（收盘 < 开盘）
    bool hollowUp = false;                    // true = 阳线空心描边样式
    std::vector<int> maPeriods;               // 自动叠加均线周期，如 { 5, 10, 20 }
    std::vector<Color> maColors;              // 均线颜色（不足则自动取调色板）
    bool showVolume = false;                  // 下方显示成交量联动柱副图
    std::vector<ChartMarkLine> markLines;
    std::vector<ChartMarkPoint> markPoints;
    std::vector<ChartMarkArea> markAreas;
    ChartDataZoom dataZoom;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void CandlestickChart(const CandlestickChartProps& props, Modifier m = {});

// ---------------- 11. 盒须图 / 箱线图 ----------------

struct BoxplotItem {
    double min = 0.0;
    double q1 = 0.0;
    double median = 0.0;
    double q3 = 0.0;
    double max = 0.0;
    std::vector<double> outliers;  // 异常离群点
};

struct BoxplotSeries {
    std::wstring name;
    std::vector<BoxplotItem> items;               // 直接给出五数概括
    std::vector<std::vector<double>> rawSamples;  // 或给出原始样本自动按 Tukey 1.5*IQR 计算五数与离群点
    Color color{ 0u };
    float boxFillOpacity = 0.22f;
    float lineWidth = 1.8f;
    float maxBoxWidth = 34.f;
};

struct BoxplotChartProps {
    ChartTitle title;
    std::vector<std::wstring> categories;
    std::vector<BoxplotSeries> series;
    ChartAxis xAxis;
    ChartAxis yAxis;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    bool horizontal = false;       // true = 横向盒须图
    bool showOutliers = true;      // 是否显示离群散点
    std::vector<ChartMarkLine> markLines;
    std::vector<ChartMarkArea> markAreas;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void BoxplotChart(const BoxplotChartProps& props, Modifier m = {});

// ---------------- 12. 矩形树图（支持 Squarified 切分与点击下钻） ----------------

struct TreemapNode {
    std::wstring name;
    double value = 0.0;                 // 叶子节点填数值；分支节点可留 0 自动汇总子节点
    Color color{ 0u };                  // alpha == 0 按顶层分支自动着色并微调明度
    std::vector<TreemapNode> children;
};

struct TreemapChartProps {
    ChartTitle title;
    std::wstring rootName = L"全部";
    std::vector<TreemapNode> nodes;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    bool drillDown = true;              // 点击分支节点下钻，点击底部面包屑逐级返回
    bool showBreadcrumb = true;         // 显示底部交互式面包屑路径
    bool showValues = true;             // 区块面积足够时显示数值
    bool showUpperLabel = true;         // 展示多层级时为父分支绘制顶部标题栏
    int visibleDepth = 2;               // 当前层级起同时可见层数（1=仅子层，2=父分组+子叶）
    float gap = 2.f;                    // 同级区块间隙（DIP）
    float borderRadius = 4.f;           // 区块圆角（DIP）
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void TreemapChart(const TreemapChartProps& props, Modifier m = {});

// ---------------- 13. 桑基图（自动分层 + 去交叉松弛 + 贝塞尔渐变流带） ----------------

enum class SankeyOrient : uint8_t { Horizontal, Vertical };
enum class SankeyLinkColor : uint8_t { Gradient, Source, Target, Neutral };

struct SankeyNode {
    std::wstring name;
    Color color{ 0u };                  // alpha == 0 自动取调色板
    int depth = -1;                     // >= 0 时手动指定所在列/层，-1 自动按拓扑深度分配
};

struct SankeyLink {
    std::wstring source;                // 源节点名
    std::wstring target;                // 目标节点名
    double value = 0.0;
};

struct SankeyChartProps {
    ChartTitle title;
    std::vector<SankeyNode> nodes;      // 可仅声明需定制颜色/深度的节点，链路中出现的节点名会自动补齐
    std::vector<SankeyLink> links;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    SankeyOrient orient = SankeyOrient::Horizontal;
    SankeyLinkColor linkColor = SankeyLinkColor::Gradient;
    float nodeWidth = 15.f;             // 节点矩形厚度（DIP）
    float nodeGap = 10.f;               // 同层节点间距（DIP）
    float linkOpacity = 0.38f;          // 常态流带透明度（悬停自动高亮上下游）
    int layoutIterations = 24;          // 节点松弛去交叉迭代次数
    bool showLabels = true;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void SankeyChart(const SankeyChartProps& props, Modifier m = {});

// ---------------- 14. 旭日图（多层级环形占比 + 点击下钻放大） ----------------

struct SunburstNode {
    std::wstring name;
    double value = 0.0;                 // 叶子节点填数值；分支节点留 0 自动汇总子节点
    Color color{ 0u };                  // alpha == 0 继承顶层分支色并随层级递变明度
    std::vector<SunburstNode> children;
};

struct SunburstChartProps {
    ChartTitle title;
    std::wstring rootName = L"返回";
    std::vector<SunburstNode> nodes;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    bool drillDown = true;              // 点击父扇区下钻放大，点击中心圆返回上一级
    float innerRadiusRatio = 0.18f;     // 内圆中心半径占比（用于下钻返回交互）
    float outerRadiusRatio = 0.90f;     // 最外环半径占比
    float padAngleDeg = 0.8f;           // 同级扇区间隙角度
    float borderRadius = 3.f;           // 扇区圆角（DIP）
    bool showLabels = true;             // 按弧长自动裁剪并自适应旋转文字
    bool sortDescending = true;         // 同级按数值降序排列
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void SunburstChart(const SunburstChartProps& props, Modifier m = {});

// ---------------- 15. 关系图 / 拓扑图（力导向 + 环形 + 节点拖拽 + 缩放平移） ----------------

enum class GraphLayout : uint8_t { Force, Circular, None };

struct GraphNode {
    std::wstring id;
    std::wstring name;
    double value = 1.0;
    int category = 0;
    float symbolSize = 0.f;        // >0 显式直径，否则按 value 自动缩放
    float x = static_cast<float>(kChartAuto);
    float y = static_cast<float>(kChartAuto);
    Color color{ 0u };
};

struct GraphEdge {
    std::wstring source;
    std::wstring target;
    double value = 1.0;
    std::wstring label;
    float curveness = 0.f;         // 0 = 直线，非 0 = 二次贝塞尔曲率
    bool dashed = false;
    Color color{ 0u };
};

struct GraphChartProps {
    ChartTitle title;
    std::vector<std::wstring> categories;
    std::vector<GraphNode> nodes;
    std::vector<GraphEdge> edges;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    GraphLayout layout = GraphLayout::Force;
    bool directed = false;         // 边终点绘制有向箭头
    bool draggable = true;         // 支持鼠标左键拖拽单个节点（力导向实时联动）
    bool roam = true;              // 支持滚轮缩放与空白区域拖拽平移
    bool focusAdjacency = true;    // 悬停节点高亮一跳邻接关系
    bool showLabels = true;
    float edgeCurveness = 0.f;     // 全局默认弯弧曲率
    float repulsion = 140.f;       // 力导向排斥力系数
    float edgeLength = 72.f;       // 力导向理想边长
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void GraphChart(const GraphChartProps& props, Modifier m = {});

// ---------------- 16. 树图（正交左→右 / 上→下 / 径向 + 点击折叠展开子树） ----------------

enum class TreeLayout : uint8_t { LeftToRight, TopToBottom, Radial };
enum class TreeEdgeShape : uint8_t { Curve, Polyline };

struct TreeChartNode {
    std::wstring name;
    double value = kChartAuto;
    Color color{ 0u };
    bool collapsed = false;
    std::vector<TreeChartNode> children;
};

struct TreeChartProps {
    ChartTitle title;
    TreeChartNode root;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    TreeLayout layout = TreeLayout::LeftToRight;
    TreeEdgeShape edgeShape = TreeEdgeShape::Curve;
    bool collapsible = true;       // 点击分支节点平滑折叠/展开子树
    float nodeRadius = 5.f;
    bool showLabels = true;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void TreeChart(const TreeChartProps& props, Modifier m = {});

// ---------------- 17. 平行坐标（多维指标对比 + 每轴独立拖拽刷选 Brush） ----------------

struct ParallelAxis {
    std::wstring name;
    double min = kChartAuto;
    double max = kChartAuto;
    bool inverse = false;
    std::vector<std::wstring> categories; // 非空时按离散类目轴映射
};

struct ParallelSeries {
    std::wstring name;
    std::vector<std::vector<double>> rows;
    Color color{ 0u };
    float lineWidth = 1.6f;
    float opacity = 0.48f;
    bool smooth = false;
};

struct ParallelChartProps {
    ChartTitle title;
    std::vector<ParallelAxis> axes;
    std::vector<ParallelSeries> series;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    bool brushable = true;         // 在任意坐标轴按住左键拖拽刷选区间，多轴联合过滤
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void ParallelChart(const ParallelChartProps& props, Modifier m = {});

// ---------------- 18. 主题河流图（对称流式堆叠 + 时间轴联动） ----------------

struct ThemeRiverSeries {
    std::wstring name;
    std::vector<double> values;
    Color color{ 0u };
};

struct ThemeRiverChartProps {
    ChartTitle title;
    std::vector<std::wstring> timeLabels;
    std::vector<ThemeRiverSeries> series;
    ChartLegend legend;
    ChartTooltip tooltip;
    ChartAnimation animation;
    std::vector<Color> palette;
    bool showLabels = true;        // 河流主体较宽处自动标注主题名
    float smoothness = 0.42f;
    std::wstring emptyText = L"暂无数据";
    ChartClickFn onItemClick;
};

void ThemeRiverChart(const ThemeRiverChartProps& props, Modifier m = {});

}  // namespace el::ui
