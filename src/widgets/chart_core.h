// 图表内部共享内核：亮暗主题色、ECharts Nice/Log/Time 刻度与反转坐标、
// 响应式 Title/可翻页 Legend/Cartesian 排版、多形状 Symbol、MarkLine/MarkPoint/MarkArea、
// DataZoom 交互缩略滑块、单调三次贝塞尔与圆角扇区路径、零重组帧动画与阻尼 Tooltip。
#pragma once

#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/canvas.h"
#include "el/gfx/path.h"
#include "el/widgets/chart.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace el::ui::chart_detail {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;
inline constexpr float kDegToRad = kPi / 180.f;

// ---- 哈希工具（FNV-1a，用于零开销数据变化检测） ----
struct Hasher {
    uint64_t h = 14695981039346656037ull;

    void mixBytes(const void* data, size_t n) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < n; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    }
    void mixInt(int64_t v) { mixBytes(&v, sizeof(v)); }
    void mixBool(bool v) { uint8_t b = v ? 1 : 0; mixBytes(&b, 1); }
    void mixFloat(float v) {
        if (!std::isfinite(v)) {
            uint32_t sentinel = 0x7fc00000u;
            mixBytes(&sentinel, sizeof(sentinel));
            return;
        }
        mixBytes(&v, sizeof(v));
    }
    void mixDouble(double v) {
        if (!std::isfinite(v)) {
            uint64_t sentinel = 0x7ff8000000000000ull;
            mixBytes(&sentinel, sizeof(sentinel));
            return;
        }
        mixBytes(&v, sizeof(v));
    }
    void mixString(const std::wstring& s) {
        mixInt(static_cast<int64_t>(s.size()));
        if (!s.empty()) mixBytes(s.data(), s.size() * sizeof(wchar_t));
    }
    void mixColor(Color c) { mixInt(static_cast<int64_t>(c.argb)); }
    void mixPalette(const std::vector<Color>& palette) {
        mixInt(static_cast<int64_t>(palette.size()));
        for (Color c : palette) mixColor(c);
    }
    void mixVisualPieces(const std::vector<ChartVisualPiece>& pieces) {
        mixInt(static_cast<int64_t>(pieces.size()));
        for (const auto& p : pieces) {
            mixDouble(p.min);
            mixDouble(p.max);
            mixColor(p.color);
        }
    }
    void mixMarks(const std::vector<ChartMarkLine>& lines,
                  const std::vector<ChartMarkPoint>& points,
                  const std::vector<ChartMarkArea>& areas) {
        mixInt(static_cast<int64_t>(lines.size()));
        for (const auto& ml : lines) {
            mixInt(static_cast<int>(ml.kind));
            mixDouble(ml.value);
            mixInt(ml.seriesIndex);
            mixBool(ml.isXAxis);
            mixString(ml.label);
            mixColor(ml.color);
        }
        mixInt(static_cast<int64_t>(points.size()));
        for (const auto& mp : points) {
            mixInt(static_cast<int>(mp.kind));
            mixInt(mp.seriesIndex);
            mixInt(mp.dataIndex);
            mixDouble(mp.value);
            mixString(mp.label);
            mixColor(mp.color);
        }
        mixInt(static_cast<int64_t>(areas.size()));
        for (const auto& ma : areas) {
            mixDouble(ma.from);
            mixDouble(ma.to);
            mixBool(ma.isXAxis);
            mixString(ma.label);
            mixColor(ma.color);
        }
    }
};

// ---- 统一布局缓存键（防止各图表手写缓存判断时遗漏维度） ----
struct LayoutCacheKey {
    Rect bounds{};
    uint64_t dataHash = 0;
    bool dark = false;
    int legendPage = -1;
    float zoomS = -1.f;
    float zoomE = -1.f;
    bool valid = false;

    bool matchOrUpdate(const Rect& b, uint64_t h, bool isDark, int page = 0, float zs = 0.f, float ze = 100.f) {
        if (valid && bounds == b && dataHash == h && dark == isDark &&
            legendPage == page && zoomS == zs && zoomE == ze) {
            return true;
        }
        bounds = b;
        dataHash = h;
        dark = isDark;
        legendPage = page;
        zoomS = zs;
        zoomE = ze;
        valid = true;
        return false;
    }
};

// ---- 主题解析（自动感应 elcpp 亮/暗模式） ----
struct ChartTheme {
    bool dark = false;
    Color textPrimary;
    Color textSecondary;
    Color textMuted;
    Color axisLine;
    Color gridLine;
    Color minorGridLine;
    Color cardBg;
    Color barTrack;
    Color pointerLine;
    Color pointerBand;
    Color tooltipBg;
    Color tooltipBorder;
    Color tooltipText;
    Color tooltipSubText;
    Color tooltipShadow;
    FontSpec fontTitle;
    FontSpec fontSub;
    FontSpec fontAxis;
    FontSpec fontLegend;
    FontSpec fontValue;
    FontSpec fontTooltipTitle;
    FontSpec fontTooltipRow;
};

ChartTheme resolveChartTheme();
Color resolveSeriesColor(size_t index, Color explicitColor, const std::vector<Color>& palette, bool dark);
Color resolveVisualColor(double val, const std::vector<ChartVisualPiece>& pieces, Color fallback);
Color sampleColorRamp(float t, const std::vector<Color>& ramp, bool dark);
bool isLightColor(Color c);

// ---- 连续型 VisualMap 色带交互状态（底部横向渐变条 + 可拖拽过滤手柄） ----
struct VisualMapState {
    float lowRatio = 0.f;   // [0, 1]
    float highRatio = 1.f;  // [0, 1]
    enum class Drag : uint8_t { None, Low, High } drag = Drag::None;
    bool hovered = false;

    bool inRange(float normVal) const {
        return normVal >= lowRatio - 1e-4f && normVal <= highRatio + 1e-4f;
    }

    bool handleEvent(const Event& e, const Rect& barRect, const ChartVisualMap& cfg, bool* changed);
    void drawBar(Canvas& canvas, const Rect& barRect, double minVal, double maxVal,
                 double hoverVal, bool hasHover, const ChartVisualMap& cfg, const ChartTheme& theme) const;
};

// ---- ECharts Nice / Log / Time 数值比例尺 ----
struct NiceScale {
    double min = 0.0;
    double max = 100.0;
    double step = 20.0;
    int precision = 0;
    ChartAxisType type = ChartAxisType::Value;
    double logBase = 10.0;
    bool inverse = false;
    bool timeInMs = false;
    std::vector<double> ticks;
};

NiceScale computeNiceScale(double dataMin, double dataMax, int splitNumber,
                           double forcedMin, double forcedMax, bool includeZero = true);
NiceScale computeAxisScale(double dataMin, double dataMax, const ChartAxis& axis, bool includeZero = true);

// 将数据值归一化到 [0, 1]（统一支持 Value / Log / Time 与 inverse 反转轴）
float scaleNormalize(double val, const NiceScale& sc, double animMin, double animMax);

std::wstring formatNumber(double v, int maxDecimals = 2, bool compact = false);
std::wstring formatTimeValue(double ts, double spanSeconds, bool inMs);
std::wstring formatAxisTick(double v, const ChartAxis& axis, const NiceScale& sc);

// ---- 零重组平滑动画工具 ----
struct DampedValue {
    float value = 0.f;
    bool initialized = false;

    void snap(float v) {
        value = v;
        initialized = true;
    }
    bool step(float target, float speed, float dtSec, float eps = 0.002f) {
        if (!initialized) {
            snap(target);
            return false;
        }
        const float diff = target - value;
        if (std::fabs(diff) <= eps) {
            value = target;
            return false;
        }
        const float k = 1.f - std::exp(-speed * std::clamp(dtSec, 0.001f, 0.05f));
        value += diff * k;
        if (std::fabs(target - value) <= eps) {
            value = target;
            return false;
        }
        return true;
    }
};

struct TransitionClock {
    double startMs = 0.0;
    float durationMs = 0.f;
    Easing easing = Easing::EaseOutCubic;
    bool active = false;

    void start(double nowMs, int durMs, Easing e) {
        if (durMs <= 0) {
            active = false;
            durationMs = 0.f;
            return;
        }
        startMs = nowMs;
        durationMs = static_cast<float>(durMs);
        easing = e;
        active = true;
    }

    float progress(double nowMs, float delayMs = 0.f) const {
        if (!active || durationMs <= 0.f) return 1.f;
        const float elapsed = static_cast<float>(nowMs - startMs) - delayMs;
        if (elapsed <= 0.f) return 0.f;
        const float t = std::clamp(elapsed / durationMs, 0.f, 1.f);
        return ease(easing, t);
    }

    bool finished(double nowMs, float maxDelayMs = 0.f) const {
        if (!active) return true;
        return static_cast<float>(nowMs - startMs) >= durationMs + maxDelayMs;
    }
};

// ---- 标题 & 响应式折行/翻页图例 ----
struct LegendItemDesc {
    std::wstring name;
    Color color;
    bool hidden = false;
    bool isLine = false;
    ChartSymbol symbol = ChartSymbol::EmptyCircle;
};

struct LegendChip {
    Rect rect;
    int index = -1;
};

struct ChartChrome {
    Rect contentRect;       // 去掉外边距、标题、图例与 DataZoom 滑块后剩余的绘图区
    Rect titleRect;
    Rect subtextRect;
    Rect dataZoomRect;      // 底部 DataZoom 缩略滑块区（未启用时为空矩形）
    std::vector<LegendChip> legendChips;
    // 图例翻页控件（legend.scrollable 且超出行宽时有效）
    int legendPage = 0;
    int legendPageCount = 1;
    Rect legendPrevRect;
    Rect legendNextRect;
    Rect legendPageTextRect;
    bool compact = false;
};

ChartChrome layoutChartChrome(const Rect& bounds, const ChartTitle& title, const ChartLegend& legend,
                              const std::vector<LegendItemDesc>& items, const ChartTheme& theme,
                              int legendPage = 0, bool reserveDataZoomSlider = false);

void drawChartChrome(Canvas& canvas, const ChartChrome& chrome, const ChartTitle& title,
                     const std::vector<LegendItemDesc>& items, int hoveredLegend, const ChartTheme& theme);

// 返回命中的图例索引；若命中上一页/下一页按钮则分别返回 -2 / -3，未命中返回 -1
int hitTestLegend(const ChartChrome& chrome, Point p);

// ---- DataZoom 交互状态与底部缩略滑块 ----
struct DataZoomState {
    float startPct = 0.f;
    float endPct = 100.f;
    bool initialized = false;
    enum class Drag : uint8_t { None, Left, Right, Window, PlotPan } drag = Drag::None;
    float dragAnchorX = 0.f;
    float dragStart0 = 0.f;
    float dragEnd0 = 100.f;
    bool hovered = false;

    void syncInit(const ChartDataZoom& cfg) {
        if (!initialized) {
            initialized = true;
            startPct = std::clamp(cfg.startPct, 0.f, 95.f);
            endPct = std::clamp(cfg.endPct, startPct + std::max(2.f, cfg.minSpanPct), 100.f);
        }
    }

    // 针对离散类目索引 [0, total) 返回当前可见起止区间 [visStart, visEnd)
    void visibleIndexRange(size_t total, size_t& outStart, size_t& outEnd) const {
        if (total == 0) {
            outStart = 0;
            outEnd = 0;
            return;
        }
        outStart = static_cast<size_t>(std::floor(static_cast<float>(total) * (startPct / 100.f)));
        outEnd = static_cast<size_t>(std::ceil(static_cast<float>(total) * (endPct / 100.f)));
        if (outStart >= total) outStart = total - 1;
        if (outEnd <= outStart) outEnd = std::min(total, outStart + 1);
        if (outEnd > total) outEnd = total;
    }

    bool handleEvent(const Event& e, const Rect& plotRect, const Rect& sliderRect,
                     const ChartDataZoom& cfg, bool* changed);
    void drawSlider(Canvas& canvas, const Rect& sliderRect, const std::vector<double>& previewVals,
                    const ChartTheme& theme) const;
};

// ---- 直角坐标系响应式排版与绘制 ----
struct CartesianFrame {
    Rect plotRect;
    int xLabelStep = 1;
    float xLabelAngle = 0.f;
    bool compact = false;
    std::vector<std::wstring> yTickLabels;
    std::vector<std::wstring> yRightTickLabels;
    std::vector<std::wstring> xNumTickLabels;
};

CartesianFrame layoutCartesian(const Rect& area, const ChartAxis& xAxis, const ChartAxis& yAxis,
                               const ChartAxis* yAxisRight,
                               const std::vector<std::wstring>& xLabels,
                               const NiceScale* xNumScale,
                               const NiceScale& yScale, const NiceScale* yScaleRight,
                               bool horizontalBar, const ChartTheme& theme);

void drawCartesianGrid(Canvas& canvas, const CartesianFrame& frame,
                       const ChartAxis& xAxis, const ChartAxis& yAxis, const ChartAxis* yAxisRight,
                       const std::vector<std::wstring>& xLabels,
                       const NiceScale* xNumScale,
                       const NiceScale& yScale, const NiceScale* yScaleRight,
                       double yMinAnim, double yMaxAnim,
                       double yRMinAnim, double yRMaxAnim,
                       bool horizontalBar, bool boundaryGap,
                       const ChartTheme& theme);

// ---- 辅助标注绘制（MarkArea / MarkLine / MarkPoint） ----
struct ResolvedMarkPoint {
    Point pos;
    std::wstring label;
    Color color;
};

void drawMarkAreas(Canvas& canvas, const Rect& plotRect, const std::vector<ChartMarkArea>& areas,
                   const NiceScale& yScale, double yMinAnim, double yMaxAnim,
                   const std::function<float(double)>& mapX, bool horizontalBar,
                   const ChartTheme& theme);

void drawMarkLines(Canvas& canvas, const Rect& plotRect, const std::vector<ChartMarkLine>& lines,
                   const std::function<double(const ChartMarkLine&, bool* valid)>& resolveVal,
                   const NiceScale& yScale, double yMinAnim, double yMaxAnim,
                   const std::function<float(double)>& mapX, bool horizontalBar,
                   const ChartTheme& theme);

void drawMarkPoints(Canvas& canvas, const std::vector<ResolvedMarkPoint>& points,
                    const ChartTheme& theme);

// ---- 阻尼追随 Tooltip ----
struct TooltipRow {
    Color color;
    std::wstring name;
    std::wstring value;
    bool emphasized = false;
};

struct TooltipContent {
    bool visible = false;
    Point anchor{};
    std::wstring title;
    std::vector<TooltipRow> rows;
};

struct TooltipTracker {
    DampedValue x;
    DampedValue y;
    DampedValue alpha;
    bool wasVisible = false;
    TooltipContent lastContent;
    uint64_t cachedMeasureHash = 0;
    float cachedBoxW = 104.f;
    float cachedBoxH = 36.f;
    std::vector<float> cachedValW;

    bool stepAndDraw(Canvas& canvas, const Rect& clipBounds, const TooltipContent& content,
                     float dtSec, const ChartTheme& theme);
};

// ---- 硬件图元空心圆点与多形状 Symbol ----
inline void drawHollowDot(Canvas& canvas, float cx, float cy, float r, float strokeW,
                          Color strokeColor, Color fillColor) {
    const float outerR = r + strokeW * 0.5f;
    const float innerR = std::max(0.5f, r - strokeW * 0.5f);
    canvas.fillEllipse(Rect{ cx - outerR, cy - outerR, outerR * 2.f, outerR * 2.f }, strokeColor);
    if (fillColor.a() != 0 && innerR > 0.5f) {
        canvas.fillEllipse(Rect{ cx - innerR, cy - innerR, innerR * 2.f, innerR * 2.f }, fillColor);
    }
}

void drawChartSymbol(Canvas& canvas, ChartSymbol sym, Point center, float radius,
                     Color color, Color cardBg, bool hovered = false);

// ---- 几何构建助手 ----
void appendSmoothPolyline(Path& path, const std::vector<Point>& pts, float tension, bool moveFirst);
void buildLineAndAreaPaths(const std::vector<Point>& pts, const std::vector<Point>* basePts,
                           float baselineY, bool smooth, float tension, LineStepMode stepMode,
                           Path& strokeOut, Path& areaOut);
void buildSectorPath(Path& out, float cx, float cy, float r0, float r1,
                     float startRad, float endRad, float cornerRadius = 0.f);

void drawChartEmpty(Canvas& canvas, const Rect& bounds, const std::wstring& text, const ChartTheme& theme);

void drawAlignedText(Canvas& canvas, const std::wstring& text, const FontSpec& font,
                     Point anchor, Align hAlign, Align vAlign, Color color, float angleDeg = 0.f);

Size measureChartDefault(const Constraints& c, float prefW = 480.f, float prefH = 300.f);

// 公共运行时基类
struct ChartRuntimeBase {
    bool pointerInside = false;
    Point pointerLocal{};
    Point pointerWindow{};
    int hoveredLegend = -1;
    int legendPage = 0;
    std::vector<uint8_t> hidden;
    DataZoomState zoom;
    TooltipTracker tooltip;
    double lastDrawMs = 0.0;
    Rect lastBounds{};
    bool mounted = false;
    uint64_t lastDataHash = 0;

    float computeDt(double nowMs) {
        if (lastDrawMs <= 0.0) {
            lastDrawMs = nowMs;
            return 0.016f;
        }
        const float dt = static_cast<float>((nowMs - lastDrawMs) * 0.001);
        lastDrawMs = nowMs;
        return std::clamp(dt, 0.001f, 0.05f);
    }

    bool isHidden(size_t i) const { return i < hidden.size() && hidden[i] != 0; }
    void ensureHiddenSize(size_t n) {
        if (hidden.size() < n) hidden.resize(n, 0);
    }
    void toggleHidden(size_t i) {
        ensureHiddenSize(i + 1);
        hidden[i] = hidden[i] ? 0 : 1;
    }
};

// ---- 统一 Tooltip 数值格式化助手（确保 18 类图表一致尊重 ChartTooltip::valueFormatter） ----
inline std::wstring formatTooltipVal(const ChartTooltip& tip, int seriesIdx, int dataIdx,
                                     double value, int maxDecimals = 2, bool compact = false) {
    if (tip.valueFormatter) return tip.valueFormatter(seriesIdx, dataIdx, value);
    return formatNumber(value, maxDecimals, compact);
}

// ---- 公共指针与图例事件处理助手（统一 PointerMove/Enter/Leave + 图例翻页与显隐切换） ----
enum class ChartPointerAction : uint8_t { Unhandled, HoverMoved, LegendPaged, LegendToggled };

ChartPointerAction handleCommonChartPointer(Event& e, ChartRuntimeBase& rt,
                                            const ChartChrome& chrome, const ChartLegend& legend);

// 路径索引映射预计算助手：将 fromKeys 映射到 toKeys，避免在动画每帧构造 unordered_map
void buildMorphIndexMap(const std::vector<std::wstring>& fromKeys,
                        const std::vector<std::wstring>& toKeys,
                        std::vector<int>& outToFrom);

}  // namespace el::ui::chart_detail
