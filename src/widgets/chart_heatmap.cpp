// 热力图 / 日历热力图实现（ECharts 全能力对齐版）：
// 支持二维矩阵热力图（格内自动反色数值、行列标签自动抽稀）与 GitHub 风格日历热力图（跨年/任意区间自动排周），
// 配备底部连续色带 VisualMap 交互过滤手柄、悬停色带三角指示、波浪入场与零重组平滑形变动画。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

// 纯数学公历日期转儒略日序号（零本地化依赖，Windows / Linux 行为完全一致）
int64_t gregorianToJdn(int y, int m, int d) {
    const int a = (14 - m) / 12;
    const int yy = y + 4800 - a;
    const int mm = m + 12 * a - 3;
    return static_cast<int64_t>(d) + (153 * mm + 2) / 5 + 365LL * yy + yy / 4 - yy / 100 + yy / 400 - 32045;
}

// 返回星期：0=周日, 1=周一, ..., 6=周六
int weekdayFromJdn(int64_t jdn) {
    const int w = static_cast<int>((jdn + 1) % 7);
    return w < 0 ? w + 7 : w;
}

std::wstring formatDateYmd(int y, int m, int d) {
    wchar_t buf[24];
    std::swprintf(buf, std::size(buf), L"%04d-%02d-%02d", y, m, d);
    return buf;
}

struct CalCellGeo {
    int col = 0;
    int row = 0;
    int year = 2025;
    int month = 1;
    int day = 1;
    double value = 0.0;
    std::wstring label;
};

struct CalMonthHeader {
    int col = 0;
    int month = 1;
    std::wstring label;
    float labelWidth = 0.f;
};

struct HeatmapSnapshot {
    int cols = 0;
    int rows = 0;
    double minVal = 0.0;
    double maxVal = 100.0;
    // 矩阵模式：按 y * cols + x 存放数值（NaN 表示空缺）
    std::vector<double> grid;
    std::vector<std::wstring> gridLabels;
    // 日历模式
    std::vector<CalCellGeo> calCells;
    std::vector<CalMonthHeader> monthHeaders;
};

struct HeatmapRuntime : ChartRuntimeBase {
    HeatmapChartProps props;
    HeatmapSnapshot fromSnap;
    HeatmapSnapshot toSnap;
    HeatmapSnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;
    VisualMapState visualMap;

    int hoveredIdx = -1;     // 矩阵模式为 y*cols+x，日历模式为 calCells 索引
    int hoveredX = -1;
    int hoveredY = -1;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    ChartChrome cachedChrome;
    Rect plotRect{};
    Rect visualBarRect{};
    float calCellSize = 12.f;
    int xLabelStep = 1;

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixBool(props.calendarMode);
        h.mixBool(props.calendarMondayFirst);
        h.mixBool(props.showValues);
        h.mixFloat(props.cellGap);
        h.mixFloat(props.cellRadius);
        h.mixBool(props.visualMap.show);
        h.mixDouble(props.visualMap.min);
        h.mixDouble(props.visualMap.max);
        for (Color c : props.visualMap.colors) h.mixColor(c);
        if (!props.calendarMode) {
            h.mixInt(static_cast<int64_t>(props.xCategories.size()));
            for (const auto& s : props.xCategories) h.mixString(s);
            h.mixInt(static_cast<int64_t>(props.yCategories.size()));
            for (const auto& s : props.yCategories) h.mixString(s);
            h.mixInt(static_cast<int64_t>(props.cells.size()));
            for (const auto& c : props.cells) {
                h.mixInt(c.x);
                h.mixInt(c.y);
                h.mixDouble(c.value);
            }
        } else {
            h.mixInt(static_cast<int64_t>(props.calendarDays.size()));
            for (const auto& d : props.calendarDays) {
                h.mixInt(d.year);
                h.mixInt(d.month);
                h.mixInt(d.day);
                h.mixDouble(d.value);
            }
        }
        return h.h;
    }

    HeatmapSnapshot buildTargetSnapshot() const {
        HeatmapSnapshot snap;
        double dMin = std::numeric_limits<double>::infinity();
        double dMax = -std::numeric_limits<double>::infinity();

        if (!props.calendarMode) {
            int cols = static_cast<int>(props.xCategories.size());
            int rows = static_cast<int>(props.yCategories.size());
            for (const auto& c : props.cells) {
                if (c.x >= 0) cols = std::max(cols, c.x + 1);
                if (c.y >= 0) rows = std::max(rows, c.y + 1);
            }
            snap.cols = cols;
            snap.rows = rows;
            const size_t total = static_cast<size_t>(std::max(0, cols) * std::max(0, rows));
            snap.grid.assign(total, std::numeric_limits<double>::quiet_NaN());
            snap.gridLabels.resize(total);
            for (const auto& c : props.cells) {
                if (c.x < 0 || c.y < 0 || c.x >= cols || c.y >= rows) continue;
                const size_t idx = static_cast<size_t>(c.y * cols + c.x);
                snap.grid[idx] = c.value;
                if (!c.label.empty()) {
                    snap.gridLabels[idx] = c.label;
                } else if (std::isfinite(c.value)) {
                    snap.gridLabels[idx] = formatNumber(c.value, std::fabs(c.value - std::round(c.value)) < 1e-4 ? 0 : 1);
                }
                if (std::isfinite(c.value)) {
                    dMin = std::min(dMin, c.value);
                    dMax = std::max(dMax, c.value);
                }
            }
        } else if (!props.calendarDays.empty()) {
            int64_t minJdn = std::numeric_limits<int64_t>::max();
            int64_t maxJdn = std::numeric_limits<int64_t>::min();
            std::vector<int64_t> jdns;
            jdns.reserve(props.calendarDays.size());
            for (const auto& d : props.calendarDays) {
                const int64_t j = gregorianToJdn(d.year, std::clamp(d.month, 1, 12), std::clamp(d.day, 1, 31));
                jdns.push_back(j);
                minJdn = std::min(minJdn, j);
                maxJdn = std::max(maxJdn, j);
                if (std::isfinite(d.value)) {
                    dMin = std::min(dMin, d.value);
                    dMax = std::max(dMax, d.value);
                }
            }
            auto toRow = [&](int64_t j) -> int {
                const int sun0 = weekdayFromJdn(j);
                return props.calendarMondayFirst ? ((sun0 + 6) % 7) : sun0;
            };
            const int64_t baseJdn = minJdn - toRow(minJdn);
            const int totalCols = static_cast<int>((maxJdn - baseJdn) / 7) + 1;
            snap.cols = std::max(1, totalCols);
            snap.rows = 7;

            snap.calCells.reserve(props.calendarDays.size());
            std::unordered_map<int, int> seenMonthKey;
            for (size_t i = 0; i < props.calendarDays.size(); ++i) {
                const auto& d = props.calendarDays[i];
                const int64_t j = jdns[i];
                const int col = static_cast<int>((j - baseJdn) / 7);
                const int row = toRow(j);
                snap.calCells.push_back(CalCellGeo{ col, row, d.year, d.month, d.day, d.value, d.label });
                const int mkey = d.year * 100 + d.month;
                auto it = seenMonthKey.find(mkey);
                if (it == seenMonthKey.end() || col < it->second) seenMonthKey[mkey] = col;
            }
            for (const auto& kv : seenMonthKey) {
                const int m = kv.first % 100;
                snap.monthHeaders.push_back(CalMonthHeader{ kv.second, m, std::to_wstring(m) + L"月", 0.f });
            }
            std::sort(snap.monthHeaders.begin(), snap.monthHeaders.end(),
                      [](const CalMonthHeader& a, const CalMonthHeader& b) { return a.col < b.col; });
        }

        if (!std::isfinite(dMin) || !std::isfinite(dMax)) {
            dMin = 0.0;
            dMax = 100.0;
        }
        snap.minVal = std::isfinite(props.visualMap.min) ? props.visualMap.min : dMin;
        snap.maxVal = std::isfinite(props.visualMap.max) ? props.visualMap.max : dMax;
        if (snap.maxVal <= snap.minVal) snap.maxVal = snap.minVal + 1.0;
        return snap;
    }

    const HeatmapSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        HeatmapSnapshot& cur = curSnap;
        cur.cols = toSnap.cols;
        cur.rows = toSnap.rows;
        cur.minVal = fromSnap.minVal + (toSnap.minVal - fromSnap.minVal) * t;
        cur.maxVal = fromSnap.maxVal + (toSnap.maxVal - fromSnap.maxVal) * t;

        if (!props.calendarMode) {
            cur.grid.resize(toSnap.grid.size());
            cur.gridLabels = toSnap.gridLabels;
            const bool sameShape = (fromSnap.cols == toSnap.cols && fromSnap.rows == toSnap.rows &&
                                    fromSnap.grid.size() == toSnap.grid.size());
            for (size_t i = 0; i < toSnap.grid.size(); ++i) {
                const double v1 = toSnap.grid[i];
                if (!std::isfinite(v1)) {
                    cur.grid[i] = v1;
                    continue;
                }
                const double v0 = (sameShape && std::isfinite(fromSnap.grid[i])) ? fromSnap.grid[i] : cur.minVal;
                cur.grid[i] = v0 + (v1 - v0) * t;
            }
        } else {
            cur.calCells = toSnap.calCells;
            cur.monthHeaders = toSnap.monthHeaders;
            const bool sameLen = (fromSnap.calCells.size() == toSnap.calCells.size());
            for (size_t i = 0; i < cur.calCells.size(); ++i) {
                const double v1 = toSnap.calCells[i].value;
                if (!std::isfinite(v1)) continue;
                const double v0 = (sameLen && std::isfinite(fromSnap.calCells[i].value))
                                      ? fromSnap.calCells[i].value
                                      : cur.minVal;
                cur.calCells[i].value = v0 + (v1 - v0) * t;
            }
        }
        return cur;
    }

    void syncData(double nowMs) {
        const uint64_t h = computeHash();
        if (!mounted) {
            mounted = true;
            lastDataHash = h;
            toSnap = buildTargetSnapshot();
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
            return;
        }
        if (h != lastDataHash) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot();
            if (props.animation.enabled) {
                updateClock.start(nowMs, props.animation.updateDurationMs, props.animation.easing);
            } else {
                fromSnap = toSnap;
                updateClock.active = false;
            }
        }
    }

    void ensureLayout(const Rect& bounds, const ChartTheme& theme) {
        if (cachedBounds == bounds && cachedLayoutHash == lastDataHash && cachedDark == theme.dark) return;
        cachedBounds = bounds;
        cachedLayoutHash = lastDataHash;
        cachedDark = theme.dark;

        ChartLegend noLegend;
        noLegend.show = false;
        cachedChrome = layoutChartChrome(bounds, props.title, noLegend, {}, theme, 0, false);

        Rect area = cachedChrome.contentRect;
        const float vmH = props.visualMap.show ? 30.f : 0.f;
        if (props.visualMap.show && area.h > 70.f) {
            const float barW = std::clamp(area.w * 0.44f, 88.f, 220.f);
            const float barH = 10.f;
            visualBarRect = Rect{ area.x + (area.w - barW) * 0.5f, area.bottom() - barH - 6.f, barW, barH };
            area.h -= vmH;
        } else {
            visualBarRect = Rect{};
        }

        if (!props.calendarMode) {
            float padL = 10.f;
            if (props.yAxis.show && props.yAxis.showLabels && !props.yCategories.empty()) {
                float maxW = 0.f;
                for (const auto& s : props.yCategories) {
                    maxW = std::max(maxW, measureText(s, theme.fontAxis, 120.f, false).w);
                }
                padL = std::min(maxW, area.w * 0.28f) + 12.f;
            }
            const float padR = 10.f;
            const float padT = 8.f;
            const float padB = (props.xAxis.show && props.xAxis.showLabels && toSnap.cols > 0) ? 24.f : 8.f;
            plotRect = Rect{ area.x + padL, area.y + padT, std::max(24.f, area.w - padL - padR),
                             std::max(24.f, area.h - padT - padB) };

            xLabelStep = 1;
            if (toSnap.cols > 1 && !props.xCategories.empty()) {
                float maxXW = 18.f;
                for (const auto& s : props.xCategories) {
                    maxXW = std::max(maxXW, measureText(s, theme.fontAxis, 100.f, false).w);
                }
                const float cellW = plotRect.w / static_cast<float>(toSnap.cols);
                xLabelStep = std::max(1, static_cast<int>(std::ceil((maxXW + 6.f) / std::max(4.f, cellW))));
            }
        } else {
            const float padL = 28.f;
            const float padT = 20.f;
            const float padR = 8.f;
            const float padB = 6.f;
            const float availW = std::max(24.f, area.w - padL - padR);
            const float availH = std::max(24.f, area.h - padT - padB);
            const int cols = std::max(1, toSnap.cols);
            calCellSize = std::clamp(std::min(availW / static_cast<float>(cols), availH / 7.f), 4.f, 22.f);
            const float gridW = calCellSize * static_cast<float>(cols);
            const float gridH = calCellSize * 7.f;
            const float ox = area.x + padL + std::max(0.f, (availW - gridW) * 0.5f);
            const float oy = area.y + padT + std::max(0.f, (availH - gridH) * 0.5f);
            plotRect = Rect{ ox, oy, gridW, gridH };
            for (auto& mh : toSnap.monthHeaders) {
                mh.labelWidth = measureText(mh.label, theme.fontAxis, 60.f, false).w;
            }
        }
    }
};

struct HeatmapVisual : VisualBase {
    std::shared_ptr<HeatmapRuntime> rt;
};

Size measureHeatmapChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 260.f);
}

void drawHeatmapChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const HeatmapVisual*>(raw);
    HeatmapRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.ensureLayout(bounds, theme);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, {}, -1, theme);

    const HeatmapSnapshot& cur = rt.sampleSnapshot(nowMs);
    const bool isEmpty = rt.props.calendarMode ? cur.calCells.empty() : (cur.cols <= 0 || cur.rows <= 0);
    if (isEmpty) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    const float maxWaveDelay = 180.f;
    bool animating = false;
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs, maxWaveDelay)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const Rect& pr = rt.plotRect;
    const double span = std::max(1e-9, cur.maxVal - cur.minVal);
    double hoverVal = kChartAuto;
    bool hasHover = false;
    TooltipContent tip;

    rt.hoveredIdx = -1;
    rt.hoveredX = -1;
    rt.hoveredY = -1;

    if (!rt.props.calendarMode) {
        const float cellW = pr.w / static_cast<float>(cur.cols);
        const float cellH = pr.h / static_cast<float>(cur.rows);
        const float gap = std::min(rt.props.cellGap, std::min(cellW, cellH) * 0.25f);
        const float rad = std::min(rt.props.cellRadius, std::min(cellW - gap, cellH - gap) * 0.45f);

        // 坐标轴标签
        if (rt.props.yAxis.show && rt.props.yAxis.showLabels) {
            for (int y = 0; y < cur.rows; ++y) {
                const std::wstring lbl = static_cast<size_t>(y) < rt.props.yCategories.size()
                                             ? rt.props.yCategories[static_cast<size_t>(y)]
                                             : std::to_wstring(y);
                const float cy = pr.bottom() - (static_cast<float>(y) + 0.5f) * cellH;
                drawAlignedText(canvas, lbl, theme.fontAxis, { pr.x - 8.f, cy },
                                Align::End, Align::Center, theme.textSecondary);
            }
        }
        if (rt.props.xAxis.show && rt.props.xAxis.showLabels) {
            for (int x = 0; x < cur.cols; x += rt.xLabelStep) {
                const std::wstring lbl = static_cast<size_t>(x) < rt.props.xCategories.size()
                                             ? rt.props.xCategories[static_cast<size_t>(x)]
                                             : std::to_wstring(x);
                const float cx = pr.x + (static_cast<float>(x) + 0.5f) * cellW;
                drawAlignedText(canvas, lbl, theme.fontAxis, { cx, pr.bottom() + 6.f },
                                Align::Center, Align::Start, theme.textSecondary);
            }
        }

        // 命中测试
        if (rt.pointerInside && rt.visualMap.drag == VisualMapState::Drag::None && pr.contains(rt.pointerWindow)) {
            const int hx = std::clamp(static_cast<int>((rt.pointerWindow.x - pr.x) / std::max(1.f, cellW)), 0, cur.cols - 1);
            const int hy = std::clamp(static_cast<int>((pr.bottom() - rt.pointerWindow.y) / std::max(1.f, cellH)), 0, cur.rows - 1);
            const size_t idx = static_cast<size_t>(hy * cur.cols + hx);
            if (idx < cur.grid.size() && std::isfinite(cur.grid[idx])) {
                rt.hoveredX = hx;
                rt.hoveredY = hy;
                rt.hoveredIdx = static_cast<int>(idx);
            }
        }

        const float maxDiag = static_cast<float>(std::max(1, cur.cols + cur.rows - 2));
        for (int y = 0; y < cur.rows; ++y) {
            for (int x = 0; x < cur.cols; ++x) {
                const size_t idx = static_cast<size_t>(y * cur.cols + x);
                const double v = cur.grid[idx];
                const float rx = pr.x + static_cast<float>(x) * cellW + gap * 0.5f;
                const float ry = pr.bottom() - static_cast<float>(y + 1) * cellH + gap * 0.5f;
                const float rw = std::max(1.f, cellW - gap);
                const float rh = std::max(1.f, cellH - gap);

                if (!std::isfinite(v)) {
                    canvas.fillRoundRect(Rect{ rx, ry, rw, rh }, rad, theme.barTrack.withAlpha(0.35f));
                    continue;
                }

                const float delay = (static_cast<float>(x + (cur.rows - 1 - y)) / maxDiag) * maxWaveDelay;
                const float ep = rt.enterClock.progress(nowMs, delay);
                if (ep <= 0.01f) continue;

                const float norm = std::clamp(static_cast<float>((v - cur.minVal) / span), 0.f, 1.f);
                const bool active = rt.visualMap.inRange(norm);
                Color col = active ? sampleColorRamp(norm, rt.props.visualMap.colors, theme.dark)
                                   : theme.barTrack.withAlpha(0.55f);
                col = col.withAlpha((static_cast<float>(col.a()) / 255.f) * ep);

                const float scale = 0.84f + 0.16f * ep;
                const float dw = rw * scale;
                const float dh = rh * scale;
                const Rect cr{ rx + (rw - dw) * 0.5f, ry + (rh - dh) * 0.5f, dw, dh };
                if (rad <= 0.5f) canvas.fillRect(cr, col);
                else canvas.fillRoundRect(cr, rad, col);

                if (rt.props.showValues && active && rw >= 22.f && rh >= 15.f && ep > 0.6f) {
                    const Color txtCol = isLightColor(col) ? Color::rgb(0x1E293Bu).withAlpha(ep)
                                                           : Color::rgb(0xF8FAFCu).withAlpha(ep);
                    if (!rt.updateClock.active && idx < cur.gridLabels.size() && !cur.gridLabels[idx].empty()) {
                        drawAlignedText(canvas, cur.gridLabels[idx], theme.fontValue, cr.center(),
                                        Align::Center, Align::Center, txtCol);
                    } else {
                        const std::wstring lbl = formatNumber(v, std::fabs(v - std::round(v)) < 1e-4 ? 0 : 1);
                        drawAlignedText(canvas, lbl, theme.fontValue, cr.center(), Align::Center, Align::Center, txtCol);
                    }
                }
            }
        }

        // 悬停高亮外框
        if (rt.hoveredIdx >= 0 && rt.hoveredX >= 0 && rt.hoveredY >= 0) {
            const float rx = pr.x + static_cast<float>(rt.hoveredX) * cellW + gap * 0.5f;
            const float ry = pr.bottom() - static_cast<float>(rt.hoveredY + 1) * cellH + gap * 0.5f;
            const Rect hr{ rx, ry, std::max(1.f, cellW - gap), std::max(1.f, cellH - gap) };
            canvas.strokeRoundRect(hr.inset(-0.6f), rad + 0.5f, theme.textPrimary, 1.8f);

            const double v = cur.grid[static_cast<size_t>(rt.hoveredIdx)];
            hoverVal = v;
            hasHover = true;
            if (rt.props.tooltip.show) {
                const float norm = std::clamp(static_cast<float>((v - cur.minVal) / span), 0.f, 1.f);
                const std::wstring xName = static_cast<size_t>(rt.hoveredX) < rt.props.xCategories.size()
                                               ? rt.props.xCategories[static_cast<size_t>(rt.hoveredX)]
                                               : std::to_wstring(rt.hoveredX);
                const std::wstring yName = static_cast<size_t>(rt.hoveredY) < rt.props.yCategories.size()
                                               ? rt.props.yCategories[static_cast<size_t>(rt.hoveredY)]
                                               : std::to_wstring(rt.hoveredY);
                tip.visible = true;
                tip.anchor = rt.pointerWindow;
                tip.title = yName + L" · " + xName;
                tip.rows.push_back(TooltipRow{
                    sampleColorRamp(norm, rt.props.visualMap.colors, theme.dark),
                    L"数值",
                    rt.props.tooltip.valueFormatter
                        ? rt.props.tooltip.valueFormatter(rt.hoveredY, rt.hoveredX, v)
                        : formatNumber(v, 2),
                    true,
                });
            }
        }
    } else {
        // ---- GitHub 风格日历热力图 ----
        const float cs = rt.calCellSize;
        const float gap = std::clamp(rt.props.cellGap, 1.f, cs * 0.28f);
        const float tile = std::max(2.f, cs - gap);
        const float rad = std::min(rt.props.cellRadius, tile * 0.35f);

        // 左侧星期标签（隔行显示防拥挤）
        static const wchar_t* kMonFirst[7] = { L"一", L"二", L"三", L"四", L"五", L"六", L"日" };
        static const wchar_t* kSunFirst[7] = { L"日", L"一", L"二", L"三", L"四", L"五", L"六" };
        const wchar_t* const* wNames = rt.props.calendarMondayFirst ? kMonFirst : kSunFirst;
        for (int r : { 0, 2, 4, 6 }) {
            const float cy = pr.y + (static_cast<float>(r) + 0.5f) * cs;
            drawAlignedText(canvas, wNames[r], theme.fontAxis, { pr.x - 6.f, cy },
                            Align::End, Align::Center, theme.textMuted);
        }

        // 顶部月份标签（防重叠，使用布局期缓存的标签宽避免每帧重建 TextLayout）
        float lastMonthRight = -1e9f;
        for (const auto& mh : rt.toSnap.monthHeaders) {
            const float mx = pr.x + static_cast<float>(mh.col) * cs;
            if (mx < lastMonthRight + 4.f) continue;
            drawAlignedText(canvas, mh.label, theme.fontAxis, { mx, pr.y - 6.f },
                            Align::Start, Align::End, theme.textSecondary);
            lastMonthRight = mx + mh.labelWidth;
        }

        const float maxCols = static_cast<float>(std::max(1, cur.cols - 1));
        for (size_t i = 0; i < cur.calCells.size(); ++i) {
            const auto& c = cur.calCells[i];
            const float rx = pr.x + static_cast<float>(c.col) * cs + gap * 0.5f;
            const float ry = pr.y + static_cast<float>(c.row) * cs + gap * 0.5f;
            const Rect tileRect{ rx, ry, tile, tile };

            if (rt.pointerInside && rt.visualMap.drag == VisualMapState::Drag::None && tileRect.contains(rt.pointerWindow)) {
                rt.hoveredIdx = static_cast<int>(i);
                rt.hoveredX = c.col;
                rt.hoveredY = c.row;
            }

            const float delay = (static_cast<float>(c.col) / maxCols) * maxWaveDelay;
            const float ep = rt.enterClock.progress(nowMs, delay);
            if (ep <= 0.01f) continue;

            if (!std::isfinite(c.value) || c.value <= cur.minVal + 1e-9) {
                canvas.fillRoundRect(tileRect, rad, theme.barTrack.withAlpha(0.75f * ep));
                continue;
            }
            const float norm = std::clamp(static_cast<float>((c.value - cur.minVal) / span), 0.f, 1.f);
            const bool active = rt.visualMap.inRange(norm);
            Color col = active ? sampleColorRamp(norm, rt.props.visualMap.colors, theme.dark)
                               : theme.barTrack.withAlpha(0.45f);
            col = col.withAlpha((static_cast<float>(col.a()) / 255.f) * ep);
            canvas.fillRoundRect(tileRect, rad, col);
        }

        if (rt.hoveredIdx >= 0 && static_cast<size_t>(rt.hoveredIdx) < cur.calCells.size()) {
            const auto& c = cur.calCells[static_cast<size_t>(rt.hoveredIdx)];
            const Rect hr{ pr.x + static_cast<float>(c.col) * cs + gap * 0.5f,
                           pr.y + static_cast<float>(c.row) * cs + gap * 0.5f, tile, tile };
            canvas.strokeRoundRect(hr.inset(-0.8f), rad + 0.6f, theme.textPrimary, 1.6f);
            hoverVal = c.value;
            hasHover = std::isfinite(c.value);
            if (rt.props.tooltip.show && std::isfinite(c.value)) {
                const float norm = std::clamp(static_cast<float>((c.value - cur.minVal) / span), 0.f, 1.f);
                tip.visible = true;
                tip.anchor = rt.pointerWindow;
                tip.title = c.label.empty() ? formatDateYmd(c.year, c.month, c.day) : c.label;
                tip.rows.push_back(TooltipRow{
                    sampleColorRamp(norm, rt.props.visualMap.colors, theme.dark),
                    L"活跃度",
                    rt.props.tooltip.valueFormatter
                        ? rt.props.tooltip.valueFormatter(0, rt.hoveredIdx, c.value)
                        : formatNumber(c.value, 1),
                    true,
                });
            }
        }
    }

    // 底部连续色带 VisualMap
    rt.visualMap.drawBar(canvas, rt.visualBarRect, cur.minVal, cur.maxVal,
                         hoverVal, hasHover, rt.props.visualMap, theme);

    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);
    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void HeatmapChart(const HeatmapChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<HeatmapRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<HeatmapRuntime>();
    std::shared_ptr<HeatmapRuntime> rt = state.peek();
    rt->props = props;
    rt->syncData(animationNowMs());

    auto visual = std::make_shared<HeatmapVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureHeatmapChart;
    spec.draw = drawHeatmapChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        bool vmChanged = false;
        if (rt->visualMap.handleEvent(e, rt->visualBarRect, rt->props.visualMap, &vmChanged)) {
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerMove || e.type == EventType::PointerEnter) {
            rt->pointerInside = true;
            rt->pointerLocal = e.pos;
            rt->pointerWindow = e.windowPos;
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerLeave) {
            rt->pointerInside = false;
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerDown && e.button == 0 && rt->hoveredIdx >= 0 && rt->props.onItemClick) {
            ChartHit hit;
            if (!rt->props.calendarMode && static_cast<size_t>(rt->hoveredIdx) < rt->toSnap.grid.size()) {
                hit.seriesIndex = rt->hoveredY;
                hit.dataIndex = rt->hoveredX;
                hit.value = rt->toSnap.grid[static_cast<size_t>(rt->hoveredIdx)];
                if (rt->hoveredY >= 0 && static_cast<size_t>(rt->hoveredY) < rt->props.yCategories.size()) {
                    hit.seriesName = rt->props.yCategories[static_cast<size_t>(rt->hoveredY)];
                }
                if (rt->hoveredX >= 0 && static_cast<size_t>(rt->hoveredX) < rt->props.xCategories.size()) {
                    hit.itemName = rt->props.xCategories[static_cast<size_t>(rt->hoveredX)];
                }
            } else if (rt->props.calendarMode && static_cast<size_t>(rt->hoveredIdx) < rt->toSnap.calCells.size()) {
                const auto& c = rt->toSnap.calCells[static_cast<size_t>(rt->hoveredIdx)];
                hit.seriesIndex = 0;
                hit.dataIndex = rt->hoveredIdx;
                hit.itemName = formatDateYmd(c.year, c.month, c.day);
                hit.value = c.value;
            }
            rt->props.onItemClick(hit);
            e.stop();
            return true;
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
