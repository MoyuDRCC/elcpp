// 图表组件公共定义：标题、图例（支持翻页）、坐标轴（线性/对数/时间/反转）、
// 标注（MarkLine/MarkPoint/MarkArea）、视觉分段映射、DataZoom 交互缩放与多形状 Symbol。
#pragma once

#include "el/base.h"
#include "el/core/animation.h"
#include "el/core/modifier.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace el::ui {

inline constexpr double kChartAuto = std::numeric_limits<double>::quiet_NaN();

struct ChartTitle {
    std::wstring text;
    std::wstring subtext;
    Align align = Align::Start;
};

enum class ChartLegendPos : uint8_t { Top, Bottom, Left, Right };

struct ChartLegend {
    bool show = true;
    ChartLegendPos position = ChartLegendPos::Top;
    bool toggleable = true;   // 点击图例项切换对应系列/扇区显隐并平滑过渡
    bool scrollable = false;  // true 时超出单行自动提供 < 1/N > 翻页控件（对标 ECharts legend.type='scroll'）
};

enum class ChartAxisType : uint8_t { Value, Log, Time };

struct ChartAxis {
    bool show = true;
    std::wstring name;        // 轴单位或名称（如 L"万元" / L"%"）
    double min = kChartAuto;  // NaN = 自动计算好看的起点
    double max = kChartAuto;  // NaN = 自动计算好看的终点
    int splitNumber = 5;      // 目标分段数
    bool showGrid = true;
    bool dashedGrid = true;
    bool showAxisLine = true;
    bool showTicks = false;
    bool showLabels = true;
    float rotateLabels = 0.f; // 0 = 自动抽稀/防重叠，非 0 按角度倾斜（如 -30.f）
    std::function<std::wstring(double)> formatter;
    // ---- ECharts 进阶轴特性 ----
    ChartAxisType type = ChartAxisType::Value;
    bool inverse = false;     // 反转坐标轴方向
    bool showMinorGrid = false;
    double logBase = 10.0;
};

struct ChartTooltip {
    bool show = true;
    // 可选自定义数值格式化（空则使用默认数值格式）
    std::function<std::wstring(int seriesIdx, int dataIdx, double value)> valueFormatter;
};

struct ChartAnimation {
    bool enabled = true;
    int enterDurationMs = 560;   // 首次入场动画时长
    int updateDurationMs = 380;  // 数据变更 / 图例开关形变过渡时长
    int staggerMs = 24;          // 柱状图/散点交错延迟步长（带上限封顶）
    Easing easing = Easing::EaseOutCubic;
};

// ---- 数据点标记形状（对标 ECharts symbol） ----
enum class ChartSymbol : uint8_t { EmptyCircle, Circle, Rect, Triangle, Diamond, Pin, None };

// ---- 辅助标注（对标 ECharts markLine / markPoint / markArea） ----
enum class ChartMarkKind : uint8_t { Value, Average, Max, Min };

struct ChartMarkLine {
    ChartMarkKind kind = ChartMarkKind::Value;
    double value = 0.0;          // kind == Value 时生效；isXAxis == true 时为类目索引或 X 数值
    int seriesIndex = 0;         // Average/Max/Min 统计目标系列（-1 表示全部可见系列）
    bool isXAxis = false;        // false = 水平参考线（Y 轴），true = 竖直参考线（X 轴）
    std::wstring label;          // 空时自动生成（如 L"均值 142"）
    Color color{ 0u };           // alpha == 0 取默认强调色
    bool dashed = true;
    float lineWidth = 1.4f;
};

struct ChartMarkPoint {
    ChartMarkKind kind = ChartMarkKind::Max;
    int seriesIndex = 0;         // 统计目标系列
    int dataIndex = -1;          // kind == Value 时指定索引
    double value = kChartAuto;   // kind == Value 时可选覆盖值
    std::wstring label;          // 空时自动显示数值
    Color color{ 0u };           // alpha == 0 跟随系列色
};

struct ChartMarkArea {
    double from = 0.0;           // Y 轴区段起值，或 X 轴类目起索引/数值
    double to = 0.0;             // Y 轴区段终值，或 X 轴类目终索引/数值
    bool isXAxis = false;        // false = 横向区间色带，true = 纵向区间色带
    std::wstring label;
    Color color{ 0u };           // alpha == 0 取默认浅强调色
};

// ---- 视觉分段映射（对标 ECharts visualMap.pieces） ----
struct ChartVisualPiece {
    double min = -1e18;
    double max = 1e18;
    Color color{ 0u };
};

// ---- 连续型视觉映射色带（对标 ECharts visualMap type='continuous'） ----
struct ChartVisualMap {
    bool show = true;
    bool calculable = true;     // 支持拖拽高低端点实时过滤数据区间
    double min = kChartAuto;    // NaN = 自动取数据最小值
    double max = kChartAuto;    // NaN = 自动取数据最大值
    std::vector<Color> colors;  // 空则使用 ECharts 经典多段色带
    std::wstring lowText;       // 可选低端文字（空则显示数值）
    std::wstring highText;      // 可选高端文字（空则显示数值）
};

// ---- 交互缩放（对标 ECharts dataZoom inside + slider） ----
struct ChartDataZoom {
    bool enabled = false;        // 总开关
    bool inside = true;          // 鼠标滚轮缩放 + 画布左键拖拽平移
    bool slider = true;          // 底部交互式缩略滑块（带左右手柄与窗口拖拽）
    float startPct = 0.f;        // 初始视口起点 [0, 100]
    float endPct = 100.f;        // 初始视口终点 [0, 100]
    float minSpanPct = 10.f;     // 最小缩放窗口百分比
};

struct ChartHit {
    int seriesIndex = -1;
    int dataIndex = -1;
    std::wstring seriesName;
    std::wstring itemName;
    double value = 0.0;
};

using ChartClickFn = std::function<void(const ChartHit&)>;

// 获取内置 ECharts 6 风格调色板颜色（支持亮/暗模式自动提亮）
Color chartPaletteColor(size_t index, bool darkMode = false);

}  // namespace el::ui
