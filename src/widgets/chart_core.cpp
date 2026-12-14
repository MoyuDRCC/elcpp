// 图表内部共享内核实现：主题色盘、Nice/Log/Time 刻度、可翻页图例、响应式排版、
// DataZoom 缩略滑块、MarkLine/MarkPoint/MarkArea、多形状 Symbol、单调贝塞尔与圆角扇区。
#include "chart_core.h"

#include <cmath>
#include <cstdio>
#include <ctime>
#include <cwchar>
#include <unordered_map>

namespace el::ui {

namespace {

constexpr uint32_t kDefaultPalette[] = {
    0x567799u,  // 蓝灰
    0x3FBE95u,  // 翠绿
    0xFF994Du,  // 琥珀橙
    0x0CA8DFu,  // 天青
    0xFB628Bu,  // 珊瑚粉
    0x785DB0u,  // 薰衣草紫
    0xB6D634u,  // 青柠绿
    0xFFD10Au,  // 明黄
    0x5B6B8Cu,  // 岩灰蓝
};

}  // namespace

Color chartPaletteColor(size_t index, bool darkMode) {
    const size_t n = sizeof(kDefaultPalette) / sizeof(kDefaultPalette[0]);
    Color c = Color::rgb(kDefaultPalette[index % n]);
    if (darkMode) c = c.adjustLightness(0.06f);
    return c;
}

namespace chart_detail {

namespace {

bool isColorDark(Color c) {
    const float luma = (0.299f * static_cast<float>(c.r()) +
                        0.587f * static_cast<float>(c.g()) +
                        0.114f * static_cast<float>(c.b())) / 255.f;
    return luma < 0.45f;
}

double quantityExponent(double val) {
    if (val == 0.0 || !std::isfinite(val)) return 0.0;
    double exp = std::floor(std::log10(std::fabs(val)));
    if (std::pow(10.0, exp + 1.0) <= std::fabs(val)) exp += 1.0;
    return exp;
}

double roundPrecision(double x, int precision) {
    if (!std::isfinite(x)) return 0.0;
    const int p = std::clamp(precision, 0, 10);
    const double mul = std::pow(10.0, static_cast<double>(p));
    const double r = std::round(x * mul) / mul;
    return std::fabs(r) < 1e-12 ? 0.0 : r;
}

double niceNumber(double val, bool roundMode) {
    if (!std::isfinite(val) || val == 0.0) return 1.0;
    const double sign = val < 0.0 ? -1.0 : 1.0;
    val = std::fabs(val);
    const double exp = quantityExponent(val);
    const double exp10 = std::pow(10.0, exp);
    const double f = val / exp10;
    double nf = 1.0;
    if (roundMode) {
        if (f < 1.5) nf = 1.0;
        else if (f < 2.5) nf = 2.0;
        else if (f < 4.0) nf = 3.0;
        else if (f < 7.0) nf = 5.0;
        else nf = 10.0;
    } else {
        if (f <= 1.0) nf = 1.0;
        else if (f <= 2.0) nf = 2.0;
        else if (f <= 3.0) nf = 3.0;
        else if (f <= 5.0) nf = 5.0;
        else nf = 10.0;
    }
    const double res = nf * exp10;
    const int prec = exp < 0.0 ? static_cast<int>(-exp) + 1 : 0;
    return sign * roundPrecision(res, prec);
}

int decimalPrecision(double step) {
    if (!std::isfinite(step) || step <= 0.0) return 0;
    const double exp = quantityExponent(step);
    return exp < 0.0 ? std::clamp(static_cast<int>(-exp) + 1, 0, 6) : 0;
}

FontSpec makeChartFont(float size, int weight, bool tabular = false) {
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = size;
    f.weight = weight;
    f.lineHeight = 0.f;
    f.tabularNums = tabular;
    return f;
}

void localTimeSafe(time_t t, std::tm& out) {
#if defined(_WIN32)
    localtime_s(&out, &t);
#else
    localtime_r(&t, &out);
#endif
}

}  // namespace

ChartTheme resolveChartTheme() {
    ChartTheme t;
    const Color bgPage = Tok::color(Tk::kColorBgPage);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    t.dark = isColorDark(bgPage);
    t.textPrimary = Tok::color(Tk::kColorTextPrimary);
    t.textSecondary = Tok::color(Tk::kColorTextSecondary);
    t.textMuted = Tok::color(Tk::kColorTextPlaceholder);
    t.cardBg = bgCard;
    t.axisLine = t.dark ? Color::rgb(0x364152u) : Color::rgb(0xCFD7E2u);
    t.gridLine = t.dark ? Color::argbV(0x36u, 0x94A3B8u) : Color::argbV(0x55u, 0xCBD5E1u);
    t.minorGridLine = t.dark ? Color::argbV(0x1Cu, 0x94A3B8u) : Color::argbV(0x2Eu, 0xCBD5E1u);
    t.barTrack = t.dark ? Color::argbV(0x22u, 0xFFFFFFu) : Color::argbV(0x12u, 0x0F172Au);
    t.pointerLine = t.dark ? Color::argbV(0x88u, 0x94A3B8u) : Color::argbV(0x88u, 0x64748Bu);
    t.pointerBand = t.dark ? Color::argbV(0x1Cu, 0x94A3B8u) : Color::argbV(0x14u, 0x4A6682u);
    t.tooltipBg = t.dark ? Color::argbV(0xF2u, 0x1E2530u) : Color::argbV(0xF6u, 0xFFFFFFu);
    t.tooltipBorder = t.dark ? Color::rgb(0x323D4Du) : Color::rgb(0xE2E8F0u);
    t.tooltipText = t.textPrimary;
    t.tooltipSubText = t.textSecondary;
    t.tooltipShadow = t.dark ? Color::argbV(0x66u, 0x000000u) : Color::argbV(0x28u, 0x0F172Au);

    t.fontTitle = makeChartFont(14.f, 600);
    t.fontSub = makeChartFont(11.5f, 400);
    t.fontAxis = makeChartFont(11.f, 400, true);
    t.fontLegend = makeChartFont(11.5f, 400);
    t.fontValue = makeChartFont(10.5f, 500, true);
    t.fontTooltipTitle = makeChartFont(12.f, 600);
    t.fontTooltipRow = makeChartFont(11.5f, 400, true);
    return t;
}

Color resolveSeriesColor(size_t index, Color explicitColor, const std::vector<Color>& palette, bool dark) {
    if (explicitColor.a() != 0) return explicitColor;
    if (!palette.empty()) return palette[index % palette.size()];
    return chartPaletteColor(index, dark);
}

Color resolveVisualColor(double val, const std::vector<ChartVisualPiece>& pieces, Color fallback) {
    if (pieces.empty() || !std::isfinite(val)) return fallback;
    for (const auto& p : pieces) {
        if (val >= p.min && val <= p.max) return p.color.a() != 0 ? p.color : fallback;
    }
    return fallback;
}

NiceScale computeNiceScale(double dataMin, double dataMax, int splitNumber,
                           double forcedMin, double forcedMax, bool includeZero) {
    NiceScale out;
    const int splits = std::clamp(splitNumber, 2, 12);

    const bool hasMin = std::isfinite(forcedMin);
    const bool hasMax = std::isfinite(forcedMax);

    double lo = hasMin ? forcedMin : (std::isfinite(dataMin) ? dataMin : 0.0);
    double hi = hasMax ? forcedMax : (std::isfinite(dataMax) ? dataMax : 100.0);

    if (includeZero) {
        if (!hasMin && lo > 0.0) lo = 0.0;
        if (!hasMax && hi < 0.0) hi = 0.0;
    }

    if (hi < lo) std::swap(lo, hi);
    if (std::fabs(hi - lo) < 1e-12) {
        if (std::fabs(hi) < 1e-12) {
            lo = 0.0;
            hi = static_cast<double>(splits);
        } else if (hi > 0.0) {
            lo = includeZero ? 0.0 : hi * 0.8;
            hi = hi * 1.2;
        } else {
            hi = includeZero ? 0.0 : lo * 0.8;
            lo = lo * 1.2;
        }
    }

    const double rawSpan = hi - lo;
    double step = niceNumber(rawSpan / static_cast<double>(splits), true);
    if (step <= 0.0 || !std::isfinite(step)) step = 1.0;

    double niceMin = hasMin ? forcedMin : std::floor(lo / step) * step;
    double niceMax = hasMax ? forcedMax : std::ceil(hi / step) * step;

    int guard = 0;
    while (!hasMin && !hasMax && (niceMax - niceMin) / step > splits + 2 && guard++ < 4) {
        step = niceNumber(step * 1.5, false);
        niceMin = std::floor(lo / step) * step;
        niceMax = std::ceil(hi / step) * step;
    }

    const int prec = decimalPrecision(step);
    out.min = roundPrecision(niceMin, prec + 1);
    out.max = roundPrecision(niceMax, prec + 1);
    out.step = step;
    out.precision = prec;

    if (out.max <= out.min) out.max = out.min + step;

    const int tickCount = std::clamp(static_cast<int>(std::round((out.max - out.min) / step)), 1, 16);
    out.ticks.reserve(static_cast<size_t>(tickCount) + 1);
    for (int i = 0; i <= tickCount; ++i) {
        const double tv = roundPrecision(out.min + step * static_cast<double>(i), prec + 1);
        if (tv > out.max + step * 0.05) break;
        out.ticks.push_back(tv);
    }
    if (out.ticks.size() < 2) out.ticks = { out.min, out.max };
    return out;
}

NiceScale computeAxisScale(double dataMin, double dataMax, const ChartAxis& axis, bool includeZero) {
    if (axis.type == ChartAxisType::Log) {
        NiceScale out;
        out.type = ChartAxisType::Log;
        out.logBase = std::max(2.0, axis.logBase);
        out.inverse = axis.inverse;

        const double base = out.logBase;
        const double logB = std::log(base);
        double lo = std::isfinite(axis.min) ? axis.min : dataMin;
        double hi = std::isfinite(axis.max) ? axis.max : dataMax;
        if (!std::isfinite(lo) || lo <= 0.0) lo = 1.0;
        if (!std::isfinite(hi) || hi <= lo) hi = lo * base * base;

        const int expLo = static_cast<int>(std::floor(std::log(lo) / logB));
        int expHi = static_cast<int>(std::ceil(std::log(hi) / logB));
        if (expHi <= expLo) expHi = expLo + 1;

        out.min = std::pow(base, static_cast<double>(expLo));
        out.max = std::pow(base, static_cast<double>(expHi));
        out.step = 1.0;
        out.precision = expLo < 0 ? std::min(6, -expLo) : 0;

        const int totalExp = expHi - expLo;
        const int stride = totalExp > 8 ? std::max(1, totalExp / 6) : 1;
        for (int e = expLo; e <= expHi; e += stride) {
            out.ticks.push_back(std::pow(base, static_cast<double>(e)));
        }
        if (out.ticks.size() < 2) out.ticks = { out.min, out.max };
        return out;
    }

    if (axis.type == ChartAxisType::Time) {
        NiceScale out;
        out.type = ChartAxisType::Time;
        out.inverse = axis.inverse;
        double lo = std::isfinite(axis.min) ? axis.min : dataMin;
        double hi = std::isfinite(axis.max) ? axis.max : dataMax;
        if (!std::isfinite(lo) || !std::isfinite(hi)) {
            lo = 0.0;
            hi = 3600.0;
        }
        if (hi <= lo) hi = lo + 3600.0;

        // 自动识别毫秒时间戳 (> 1e11) 与秒时间戳
        out.timeInMs = (std::fabs(hi) > 1e11);
        const double unit = out.timeInMs ? 1000.0 : 1.0;
        const double spanSec = (hi - lo) / unit;
        const int splits = std::clamp(axis.splitNumber, 2, 10);

        static constexpr double kTimeStepsSec[] = {
            60.0, 300.0, 600.0, 900.0, 1800.0, 3600.0, 7200.0, 10800.0,
            21600.0, 43200.0, 86400.0, 172800.0, 604800.0, 2592000.0, 7776000.0, 31536000.0
        };
        const double targetSec = spanSec / static_cast<double>(splits);
        double chosenSec = kTimeStepsSec[0];
        for (double cand : kTimeStepsSec) {
            chosenSec = cand;
            if (cand >= targetSec) break;
        }
        const double step = chosenSec * unit;
        out.min = lo;
        out.max = hi;
        out.step = step;

        const double firstTick = std::ceil(lo / step) * step;
        for (double tv = firstTick; tv <= hi + step * 0.01 && out.ticks.size() < 16; tv += step) {
            out.ticks.push_back(tv);
        }
        if (out.ticks.size() < 2) out.ticks = { lo, hi };
        return out;
    }

    NiceScale out = computeNiceScale(dataMin, dataMax, axis.splitNumber, axis.min, axis.max, includeZero);
    out.type = ChartAxisType::Value;
    out.inverse = axis.inverse;
    return out;
}

float scaleNormalize(double val, const NiceScale& sc, double animMin, double animMax) {
    float r = 0.f;
    if (sc.type == ChartAxisType::Log) {
        const double lo = std::max(1e-9, animMin);
        const double hi = std::max(lo * 1.0001, animMax);
        const double v = std::max(1e-9, val);
        const double logLo = std::log(lo);
        const double logHi = std::log(hi);
        r = static_cast<float>((std::log(v) - logLo) / std::max(1e-9, logHi - logLo));
    } else {
        const double span = std::max(1e-9, animMax - animMin);
        r = static_cast<float>((val - animMin) / span);
    }
    return sc.inverse ? (1.f - r) : r;
}

std::wstring formatNumber(double v, int maxDecimals, bool compact) {
    if (!std::isfinite(v)) return L"—";
    if (std::fabs(v) < 1e-11) v = 0.0;

    const double av = std::fabs(v);
    const wchar_t* suffix = L"";
    double scaled = v;
    if (compact) {
        if (av >= 1e9) {
            scaled = v / 1e9;
            suffix = L"B";
        } else if (av >= 1e6) {
            scaled = v / 1e6;
            suffix = L"M";
        } else if (av >= 1e4) {
            scaled = v / 1e3;
            suffix = L"k";
        }
    }

    const int dec = std::clamp(maxDecimals, 0, 6);
    wchar_t buf[64]{};
    if (dec == 0 || std::fabs(scaled - std::round(scaled)) < 1e-6) {
        std::swprintf(buf, 64, L"%.0f%ls", scaled, suffix);
        return buf;
    }
    std::swprintf(buf, 64, L"%.*f", dec, scaled);
    std::wstring s(buf);
    if (s.find(L'.') != std::wstring::npos) {
        while (!s.empty() && s.back() == L'0') s.pop_back();
        if (!s.empty() && s.back() == L'.') s.pop_back();
    }
    if (s == L"-0") s = L"0";
    s += suffix;
    return s;
}

std::wstring formatTimeValue(double ts, double spanSeconds, bool inMs) {
    if (!std::isfinite(ts)) return L"—";
    const double sec = inMs ? (ts / 1000.0) : ts;
    std::tm tmVal{};
    localTimeSafe(static_cast<time_t>(std::llround(sec)), tmVal);
    wchar_t buf[48]{};
    if (spanSeconds <= 86400.0 * 1.5) {
        std::swprintf(buf, 48, L"%02d:%02d", tmVal.tm_hour, tmVal.tm_min);
    } else if (spanSeconds <= 86400.0 * 60.0) {
        std::swprintf(buf, 48, L"%02d-%02d", tmVal.tm_mon + 1, tmVal.tm_mday);
    } else {
        std::swprintf(buf, 48, L"%04d-%02d", tmVal.tm_year + 1900, tmVal.tm_mon + 1);
    }
    return buf;
}

std::wstring formatAxisTick(double v, const ChartAxis& axis, const NiceScale& sc) {
    if (axis.formatter) return axis.formatter(v);
    if (sc.type == ChartAxisType::Time) {
        const double spanSec = (sc.max - sc.min) / (sc.timeInMs ? 1000.0 : 1.0);
        return formatTimeValue(v, spanSec, sc.timeInMs);
    }
    const bool compact = std::fabs(v) >= 100000.0;
    return formatNumber(v, std::max(sc.precision, compact ? 1 : 0), compact);
}

// ---- 多形状 Symbol 绘制 ----

void drawChartSymbol(Canvas& canvas, ChartSymbol sym, Point c, float r,
                     Color color, Color cardBg, bool hovered) {
    if (sym == ChartSymbol::None || r <= 0.4f || color.a() == 0) return;
    const float sw = hovered ? 2.f : 1.8f;

    switch (sym) {
        case ChartSymbol::EmptyCircle:
            drawHollowDot(canvas, c.x, c.y, r, sw, hovered ? cardBg : color, hovered ? color : cardBg);
            break;
        case ChartSymbol::Circle:
            if (hovered) {
                drawHollowDot(canvas, c.x, c.y, r, 2.f, cardBg, color);
            } else {
                canvas.fillEllipse(Rect{ c.x - r, c.y - r, r * 2.f, r * 2.f }, color);
            }
            break;
        case ChartSymbol::Rect: {
            const Rect rc{ c.x - r, c.y - r, r * 2.f, r * 2.f };
            canvas.fillRoundRect(rc, std::min(2.f, r * 0.35f), color);
            if (hovered) canvas.strokeRoundRect(rc, std::min(2.f, r * 0.35f), cardBg, 1.6f);
            break;
        }
        case ChartSymbol::Diamond: {
            const float d = r * 1.25f;
            Path p;
            p.moveTo(c.x, c.y - d).lineTo(c.x + d, c.y).lineTo(c.x, c.y + d).lineTo(c.x - d, c.y).close();
            canvas.fillPath(p, color);
            if (hovered) canvas.strokePath(p, cardBg, 1.5f);
            break;
        }
        case ChartSymbol::Triangle: {
            const float h = r * 1.25f;
            const float w = r * 1.15f;
            Path p;
            p.moveTo(c.x, c.y - h).lineTo(c.x + w, c.y + h * 0.78f).lineTo(c.x - w, c.y + h * 0.78f).close();
            canvas.fillPath(p, color);
            if (hovered) canvas.strokePath(p, cardBg, 1.5f);
            break;
        }
        case ChartSymbol::Pin: {
            const float pr = r * 1.15f;
            const float cy = c.y - pr * 1.45f;
            Path p;
            p.moveTo(c.x, c.y);
            p.cubicTo(c.x - pr * 0.85f, c.y - pr * 0.7f, c.x - pr, cy + pr * 0.2f, c.x - pr, cy);
            addArc(p, c.x, cy, pr, 180.f, 180.f, false);
            p.cubicTo(c.x + pr, cy + pr * 0.2f, c.x + pr * 0.85f, c.y - pr * 0.7f, c.x, c.y);
            p.close();
            canvas.fillPath(p, color);
            canvas.fillEllipse(Rect{ c.x - pr * 0.36f, cy - pr * 0.36f, pr * 0.72f, pr * 0.72f }, cardBg);
            break;
        }
        case ChartSymbol::None:
            break;
    }
}

// ---- 标题、可翻页图例与 DataZoom 槽位排版 ----

ChartChrome layoutChartChrome(const Rect& bounds, const ChartTitle& title, const ChartLegend& legend,
                              const std::vector<LegendItemDesc>& items, const ChartTheme& theme,
                              int legendPage, bool reserveDataZoomSlider) {
    ChartChrome c;
    c.compact = (bounds.w < 260.f || bounds.h < 175.f);
    const float padX = c.compact ? 8.f : 14.f;
    const float padY = c.compact ? 8.f : 12.f;

    float left = bounds.x + padX;
    float top = bounds.y + padY;
    float right = bounds.right() - padX;
    float bottom = bounds.bottom() - padY;

    // 1. 标题与副标题
    if (!title.text.empty()) {
        const Size ts = measureText(title.text, theme.fontTitle, std::max(40.f, right - left), false);
        c.titleRect = { left, top, std::max(0.f, right - left), ts.h };
        top += ts.h + 2.f;
        if (!title.subtext.empty() && !c.compact) {
            const Size ss = measureText(title.subtext, theme.fontSub, std::max(40.f, right - left), false);
            c.subtextRect = { left, top, std::max(0.f, right - left), ss.h };
            top += ss.h + 4.f;
        } else {
            top += 4.f;
        }
    }

    // 2. DataZoom 底部滑块预留区（放在最底部，避免与 X 轴标签或底部图例重叠）
    if (reserveDataZoomSlider && !c.compact && (bottom - top) > 120.f) {
        constexpr float kSliderH = 26.f;
        c.dataZoomRect = { left + 36.f, bottom - kSliderH, std::max(60.f, right - left - 48.f), kSliderH };
        bottom -= (kSliderH + 10.f);
    }

    // 3. 图例布局（支持普通折行，或 scrollable 单行翻页）
    if (legend.show && !items.empty() && !(c.compact && items.size() > 5)) {
        constexpr float kIconW = 14.f;
        constexpr float kGapText = 5.f;
        constexpr float kChipGapX = 14.f;
        constexpr float kChipGapY = 6.f;
        constexpr float kChipH = 18.f;

        std::vector<float> chipWidths;
        chipWidths.reserve(items.size());
        float maxChipW = 0.f;
        for (const auto& it : items) {
            const Size ms = measureText(it.name, theme.fontLegend, 160.f, false);
            const float w = kIconW + kGapText + std::min(ms.w, 160.f) + 4.f;
            chipWidths.push_back(w);
            maxChipW = std::max(maxChipW, w);
        }

        const bool vertical = (legend.position == ChartLegendPos::Left || legend.position == ChartLegendPos::Right) &&
                              (right - left) > maxChipW + 140.f;

        if (!vertical) {
            const float availW = std::max(40.f, right - left);
            struct RowRange { size_t from; size_t to; float width; };
            std::vector<RowRange> rows;

            // 先按普通行宽切页/切行
            const float pagerW = 64.f;
            float sumAllW = 0.f;
            for (size_t i = 0; i < items.size(); ++i) sumAllW += (i == 0 ? 0.f : kChipGapX) + chipWidths[i];

            const bool usePager = legend.scrollable && sumAllW > availW && availW > pagerW + 80.f;
            const float lineBudget = usePager ? (availW - pagerW - 8.f) : availW;

            size_t rowStart = 0;
            float rowW = 0.f;
            for (size_t i = 0; i < items.size(); ++i) {
                const float add = (i == rowStart ? 0.f : kChipGapX) + chipWidths[i];
                if (i > rowStart && rowW + add > lineBudget) {
                    rows.push_back({ rowStart, i, rowW });
                    rowStart = i;
                    rowW = chipWidths[i];
                } else {
                    rowW += add;
                }
            }
            if (rowStart < items.size()) rows.push_back({ rowStart, items.size(), rowW });

            const bool atBottom = (legend.position == ChartLegendPos::Bottom);
            if (usePager && rows.size() > 1) {
                c.legendPageCount = static_cast<int>(rows.size());
                c.legendPage = std::clamp(legendPage, 0, c.legendPageCount - 1);
                const RowRange& curRow = rows[static_cast<size_t>(c.legendPage)];
                const float y = atBottom ? (bottom - kChipH) : top;
                float x = left;
                for (size_t i = curRow.from; i < curRow.to; ++i) {
                    c.legendChips.push_back({ Rect{ x, y, chipWidths[i], kChipH }, static_cast<int>(i) });
                    x += chipWidths[i] + kChipGapX;
                }
                const float px = right - pagerW;
                c.legendPrevRect = { px, y, 18.f, kChipH };
                c.legendPageTextRect = { px + 18.f, y, 28.f, kChipH };
                c.legendNextRect = { px + 46.f, y, 18.f, kChipH };

                if (atBottom) bottom -= (kChipH + 8.f);
                else top += (kChipH + 8.f);
            } else {
                const float totalH = static_cast<float>(rows.size()) * kChipH +
                                     static_cast<float>(rows.size() > 1 ? rows.size() - 1 : 0) * kChipGapY;
                float y = atBottom ? (bottom - totalH) : top;
                c.legendChips.reserve(items.size());
                for (const auto& r : rows) {
                    float x = left + std::max(0.f, (availW - r.width) * 0.5f);
                    for (size_t i = r.from; i < r.to; ++i) {
                        c.legendChips.push_back({ Rect{ x, y, chipWidths[i], kChipH }, static_cast<int>(i) });
                        x += chipWidths[i] + kChipGapX;
                    }
                    y += kChipH + kChipGapY;
                }
                if (atBottom) bottom -= (totalH + 8.f);
                else top += (totalH + 8.f);
            }
        } else {
            const float colW = std::min(maxChipW + 6.f, (right - left) * 0.34f);
            const float totalH = static_cast<float>(items.size()) * kChipH +
                                 static_cast<float>(items.size() > 1 ? items.size() - 1 : 0) * kChipGapY;
            const float startY = top + std::max(0.f, (bottom - top - totalH) * 0.5f);
            const bool onLeft = (legend.position == ChartLegendPos::Left);
            const float x = onLeft ? left : (right - colW);

            c.legendChips.reserve(items.size());
            float y = startY;
            for (size_t i = 0; i < items.size(); ++i) {
                if (y + kChipH > bottom + 2.f) break;
                c.legendChips.push_back({ Rect{ x, y, colW, kChipH }, static_cast<int>(i) });
                y += kChipH + kChipGapY;
            }
            if (onLeft) left += colW + 10.f;
            else right -= colW + 10.f;
        }
    }

    c.contentRect = { left, top, std::max(0.f, right - left), std::max(0.f, bottom - top) };
    return c;
}

void drawChartChrome(Canvas& canvas, const ChartChrome& chrome, const ChartTitle& title,
                     const std::vector<LegendItemDesc>& items, int hoveredLegend, const ChartTheme& theme) {
    if (!title.text.empty() && chrome.titleRect.w > 0.f) {
        paintText(canvas, title.text, theme.fontTitle, chrome.titleRect, theme.textPrimary,
                  title.align, false, true);
        if (!title.subtext.empty() && chrome.subtextRect.h > 0.f) {
            paintText(canvas, title.subtext, theme.fontSub, chrome.subtextRect, theme.textSecondary,
                      title.align, false, true);
        }
    }

    for (const LegendChip& chip : chrome.legendChips) {
        if (chip.index < 0 || static_cast<size_t>(chip.index) >= items.size()) continue;
        const LegendItemDesc& it = items[static_cast<size_t>(chip.index)];
        const bool hov = (hoveredLegend == chip.index);
        if (hov) {
            canvas.fillRoundRect(chip.rect.inset(-2.f), 4.f,
                                 theme.dark ? Color::argbV(0x20u, 0xFFFFFFu) : Color::argbV(0x10u, 0x0F172Au));
        }

        const Color swatchColor = it.hidden ? theme.textMuted.withAlpha(0.45f) : it.color;
        const Color textColor = it.hidden ? theme.textMuted.withAlpha(0.55f)
                                          : (hov ? theme.textPrimary : theme.textSecondary);

        const float cy = chip.rect.y + chip.rect.h * 0.5f;
        if (it.isLine) {
            canvas.drawLine({ chip.rect.x + 1.f, cy }, { chip.rect.x + 13.f, cy }, swatchColor, 2.f);
            drawChartSymbol(canvas, it.symbol == ChartSymbol::None ? ChartSymbol::EmptyCircle : it.symbol,
                            { chip.rect.x + 7.f, cy }, 3.f, swatchColor, theme.cardBg, false);
        } else {
            canvas.fillRoundRect(Rect{ chip.rect.x + 1.f, cy - 4.5f, 12.f, 9.f }, 2.5f, swatchColor);
        }

        const Rect textRect{ chip.rect.x + 18.f, chip.rect.y, std::max(0.f, chip.rect.w - 18.f), chip.rect.h };
        paintText(canvas, it.name, theme.fontLegend, textRect, textColor, Align::Start, false, true);
        if (it.hidden) {
            const Size ms = measureText(it.name, theme.fontLegend, textRect.w, false);
            canvas.drawLine({ textRect.x, cy }, { textRect.x + std::min(ms.w, textRect.w), cy },
                            theme.textMuted.withAlpha(0.5f), 1.f);
        }
    }

    // 翻页控件（< 1/N >）
    if (chrome.legendPageCount > 1) {
        const Color prevCol = chrome.legendPage > 0 ? (hoveredLegend == -2 ? theme.textPrimary : theme.textSecondary)
                                                    : theme.textMuted.withAlpha(0.35f);
        const Color nextCol = chrome.legendPage + 1 < chrome.legendPageCount
                                  ? (hoveredLegend == -3 ? theme.textPrimary : theme.textSecondary)
                                  : theme.textMuted.withAlpha(0.35f);
        if (hoveredLegend == -2 && chrome.legendPage > 0) {
            canvas.fillRoundRect(chrome.legendPrevRect, 4.f, theme.barTrack);
        }
        if (hoveredLegend == -3 && chrome.legendPage + 1 < chrome.legendPageCount) {
            canvas.fillRoundRect(chrome.legendNextRect, 4.f, theme.barTrack);
        }
        drawAlignedText(canvas, L"‹", theme.fontLegend, chrome.legendPrevRect.center(), Align::Center, Align::Center, prevCol);
        const std::wstring pageStr = std::to_wstring(chrome.legendPage + 1) + L"/" + std::to_wstring(chrome.legendPageCount);
        drawAlignedText(canvas, pageStr, theme.fontAxis, chrome.legendPageTextRect.center(),
                        Align::Center, Align::Center, theme.textSecondary);
        drawAlignedText(canvas, L"›", theme.fontLegend, chrome.legendNextRect.center(), Align::Center, Align::Center, nextCol);
    }
}

int hitTestLegend(const ChartChrome& chrome, Point p) {
    if (chrome.legendPageCount > 1) {
        if (chrome.legendPrevRect.contains(p)) return -2;
        if (chrome.legendNextRect.contains(p)) return -3;
    }
    for (const LegendChip& chip : chrome.legendChips) {
        if (chip.rect.inset(-2.f).contains(p)) return chip.index;
    }
    return -1;
}

// ---- DataZoom 交互与缩略滑块绘制 ----

bool DataZoomState::handleEvent(const Event& e, const Rect& plotRect, const Rect& sliderRect,
                                const ChartDataZoom& cfg, bool* changed) {
    if (changed) *changed = false;
    if (!cfg.enabled) return false;
    syncInit(cfg);
    const float minSpan = std::clamp(cfg.minSpanPct, 3.f, 95.f);

    // 1. 鼠标滚轮缩放（锚定指针处不漂移）
    if (e.type == EventType::Wheel && cfg.inside && plotRect.contains(e.windowPos)) {
        const float span = endPct - startPct;
        const float factor = (e.wheel > 0.f) ? 0.84f : 1.18f;
        const float newSpan = std::clamp(span * factor, minSpan, 100.f);
        if (std::fabs(newSpan - span) > 0.05f) {
            const float anchorRatio = std::clamp((e.windowPos.x - plotRect.x) / std::max(1.f, plotRect.w), 0.f, 1.f);
            const float focusPct = startPct + span * anchorRatio;
            float ns = focusPct - newSpan * anchorRatio;
            float ne = ns + newSpan;
            if (ns < 0.f) { ne -= ns; ns = 0.f; }
            if (ne > 100.f) { ns -= (ne - 100.f); ne = 100.f; }
            startPct = std::clamp(ns, 0.f, 100.f - minSpan);
            endPct = std::clamp(ne, startPct + minSpan, 100.f);
            if (changed) *changed = true;
        }
        return true;
    }

    const bool hasSlider = cfg.slider && !sliderRect.empty();
    const float sx = hasSlider ? (sliderRect.x + sliderRect.w * (startPct / 100.f)) : 0.f;
    const float ex = hasSlider ? (sliderRect.x + sliderRect.w * (endPct / 100.f)) : 0.f;

    if (e.type == EventType::PointerDown && e.button == 0) {
        if (hasSlider && sliderRect.inset(-4.f).contains(e.windowPos)) {
            if (std::fabs(e.windowPos.x - sx) <= 8.f) {
                drag = Drag::Left;
            } else if (std::fabs(e.windowPos.x - ex) <= 8.f) {
                drag = Drag::Right;
            } else if (e.windowPos.x >= sx && e.windowPos.x <= ex) {
                drag = Drag::Window;
            } else {
                // 点击空白轨：将当前窗口平滑跳到点击中心
                const float span = endPct - startPct;
                const float clickPct = std::clamp((e.windowPos.x - sliderRect.x) / std::max(1.f, sliderRect.w) * 100.f, 0.f, 100.f);
                startPct = std::clamp(clickPct - span * 0.5f, 0.f, 100.f - span);
                endPct = startPct + span;
                drag = Drag::Window;
                if (changed) *changed = true;
            }
            dragAnchorX = e.windowPos.x;
            dragStart0 = startPct;
            dragEnd0 = endPct;
            return true;
        }
        if (cfg.inside && plotRect.contains(e.windowPos) && (endPct - startPct) < 99.5f) {
            drag = Drag::PlotPan;
            dragAnchorX = e.windowPos.x;
            dragStart0 = startPct;
            dragEnd0 = endPct;
            return false;  // 不吞普通点击，拖动产生位移时再消费
        }
    }

    if (e.type == EventType::PointerMove) {
        hovered = hasSlider && sliderRect.inset(-3.f).contains(e.windowPos);
        if (drag == Drag::None) return false;
        const float dx = e.windowPos.x - dragAnchorX;
        if (drag == Drag::PlotPan) {
            const float span = dragEnd0 - dragStart0;
            const float deltaPct = -(dx / std::max(1.f, plotRect.w)) * span;
            const float ns = std::clamp(dragStart0 + deltaPct, 0.f, 100.f - span);
            if (std::fabs(ns - startPct) > 0.05f) {
                startPct = ns;
                endPct = ns + span;
                if (changed) *changed = true;
            }
            return std::fabs(dx) > 3.f;
        }
        const float deltaPct = (dx / std::max(1.f, sliderRect.w)) * 100.f;
        if (drag == Drag::Window) {
            const float span = dragEnd0 - dragStart0;
            const float ns = std::clamp(dragStart0 + deltaPct, 0.f, 100.f - span);
            if (std::fabs(ns - startPct) > 0.05f) {
                startPct = ns;
                endPct = ns + span;
                if (changed) *changed = true;
            }
        } else if (drag == Drag::Left) {
            const float ns = std::clamp(dragStart0 + deltaPct, 0.f, endPct - minSpan);
            if (std::fabs(ns - startPct) > 0.05f) {
                startPct = ns;
                if (changed) *changed = true;
            }
        } else if (drag == Drag::Right) {
            const float ne = std::clamp(dragEnd0 + deltaPct, startPct + minSpan, 100.f);
            if (std::fabs(ne - endPct) > 0.05f) {
                endPct = ne;
                if (changed) *changed = true;
            }
        }
        return true;
    }

    if (e.type == EventType::PointerUp || e.type == EventType::PointerLeave) {
        const bool wasDragging = (drag != Drag::None);
        drag = Drag::None;
        if (e.type == EventType::PointerLeave) hovered = false;
        return wasDragging;
    }
    return false;
}

void DataZoomState::drawSlider(Canvas& canvas, const Rect& r, const std::vector<double>& previewVals,
                               const ChartTheme& theme) const {
    if (r.w < 40.f || r.h < 14.f) return;

    const Color primary = Tok::color(Tk::kColorPrimary);
    canvas.fillRoundRect(r, 4.f, theme.barTrack);
    canvas.strokeRoundRect(r, 4.f, theme.axisLine.withAlpha(0.75f), 1.f);

    // 缩略迷你折线轮廓
    if (previewVals.size() >= 2) {
        double lo = std::numeric_limits<double>::infinity();
        double hi = -std::numeric_limits<double>::infinity();
        for (double v : previewVals) {
            if (std::isfinite(v)) {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
        }
        if (std::isfinite(lo) && std::isfinite(hi)) {
            const double span = std::max(1e-9, hi - lo);
            Path spark;
            Path area;
            bool started = false;
            float firstX = r.x;
            float lastX = r.x;
            const size_t step = std::max<size_t>(1, previewVals.size() / 96);
            for (size_t i = 0; i < previewVals.size(); i += step) {
                const double v = previewVals[i];
                if (!std::isfinite(v)) continue;
                const float x = r.x + static_cast<float>(i) / static_cast<float>(previewVals.size() - 1) * r.w;
                const float y = r.bottom() - 3.f - static_cast<float>((v - lo) / span) * (r.h - 7.f);
                if (!started) {
                    spark.moveTo(x, y);
                    area.moveTo(x, y);
                    firstX = x;
                    started = true;
                } else {
                    spark.lineTo(x, y);
                    area.lineTo(x, y);
                }
                lastX = x;
            }
            if (started) {
                area.lineTo(lastX, r.bottom() - 1.f).lineTo(firstX, r.bottom() - 1.f).close();
                canvas.fillPath(area, primary.withAlpha(0.10f));
                canvas.strokePath(spark, primary.withAlpha(0.35f), 1.f);
            }
        }
    }

    // 选中视口高亮带
    const float x0 = r.x + r.w * (startPct / 100.f);
    const float x1 = r.x + r.w * (endPct / 100.f);
    const Rect sel{ x0, r.y, std::max(4.f, x1 - x0), r.h };
    canvas.fillRect(sel, primary.withAlpha(hovered || drag != Drag::None ? 0.22f : 0.15f));
    canvas.drawLine({ x0, r.y + 0.5f }, { x1, r.y + 0.5f }, primary.withAlpha(0.75f), 1.5f);

    // 左右手柄胶囊
    auto drawHandle = [&](float hx, bool active) {
        const Rect hr{ hx - 4.f, r.y + 2.f, 8.f, r.h - 4.f };
        canvas.fillRoundRect(hr, 3.f, active ? primary : theme.cardBg);
        canvas.strokeRoundRect(hr, 3.f, primary, 1.4f);
        canvas.drawLine({ hx, hr.y + 4.f }, { hx, hr.bottom() - 4.f },
                        active ? theme.cardBg : primary.withAlpha(0.8f), 1.f);
    };
    drawHandle(x0, drag == Drag::Left);
    drawHandle(x1, drag == Drag::Right);
}

// ---- 直角坐标系响应式布局与绘制 ----

CartesianFrame layoutCartesian(const Rect& area, const ChartAxis& xAxis, const ChartAxis& yAxis,
                               const ChartAxis* yAxisRight,
                               const std::vector<std::wstring>& xLabels,
                               const NiceScale* xNumScale,
                               const NiceScale& yScale, const NiceScale* yScaleRight,
                               bool horizontalBar, const ChartTheme& theme) {
    CartesianFrame f;
    f.compact = (area.w < 240.f || area.h < 140.f);

    const ChartAxis& numMainAxis = horizontalBar ? xAxis : yAxis;
    f.yTickLabels.reserve(yScale.ticks.size());
    for (double tv : yScale.ticks) {
        f.yTickLabels.push_back(formatAxisTick(tv, numMainAxis, yScale));
    }
    if (yAxisRight && yScaleRight) {
        f.yRightTickLabels.reserve(yScaleRight->ticks.size());
        for (double tv : yScaleRight->ticks) {
            f.yRightTickLabels.push_back(formatAxisTick(tv, *yAxisRight, *yScaleRight));
        }
    }
    if (xNumScale) {
        f.xNumTickLabels.reserve(xNumScale->ticks.size());
        for (double tv : xNumScale->ticks) {
            f.xNumTickLabels.push_back(formatAxisTick(tv, xAxis, *xNumScale));
        }
    }

    float padL = 8.f;
    float padR = 12.f;
    float padT = 10.f;
    float padB = 8.f;

    if (horizontalBar) {
        if (yAxis.show && yAxis.showLabels) {
            float maxW = 0.f;
            for (const auto& s : xLabels) {
                maxW = std::max(maxW, measureText(s, theme.fontAxis, 120.f, false).w);
            }
            padL = std::min(maxW, area.w * 0.32f) + 12.f;
        }
    } else {
        if (yAxis.show && yAxis.showLabels) {
            float maxW = 0.f;
            for (const auto& lbl : f.yTickLabels) {
                maxW = std::max(maxW, measureText(lbl, theme.fontAxis, 120.f, false).w);
            }
            padL = std::max(28.f, std::min(maxW, 88.f)) + 10.f;
        }
        if (yAxis.show && !yAxis.name.empty()) padT = std::max(padT, 22.f);
    }

    if (yAxisRight && yAxisRight->show && yAxisRight->showLabels && yScaleRight) {
        float maxW = 0.f;
        for (const auto& lbl : f.yRightTickLabels) {
            maxW = std::max(maxW, measureText(lbl, theme.fontAxis, 120.f, false).w);
        }
        padR = std::max(30.f, std::min(maxW, 88.f)) + 10.f;
        if (!yAxisRight->name.empty()) padT = std::max(padT, 22.f);
    }

    const float approxPlotW = std::max(40.f, area.w - padL - padR);
    if (xAxis.show && xAxis.showLabels) {
        const auto& bottomLabels = xNumScale ? f.xNumTickLabels : xLabels;
        if (horizontalBar) {
            padB = 24.f;
        } else {
            float maxLblW = 0.f;
            for (const auto& s : bottomLabels) {
                maxLblW = std::max(maxLblW, measureText(s, theme.fontAxis, 120.f, false).w);
            }
            const size_t n = bottomLabels.size();
            const float slotW = n > 0 ? approxPlotW / static_cast<float>(n) : approxPlotW;

            if (std::fabs(xAxis.rotateLabels) > 1.f) {
                f.xLabelAngle = xAxis.rotateLabels;
                const float rad = std::fabs(f.xLabelAngle) * kDegToRad;
                padB = std::clamp(maxLblW * std::sin(rad) + 18.f, 24.f, 64.f);
            } else if (!xNumScale && n > 1 && maxLblW + 8.f > slotW) {
                if (n <= 12 && maxLblW * 0.65f <= slotW * 1.35f && area.h > 180.f) {
                    f.xLabelAngle = -30.f;
                    padB = std::clamp(maxLblW * 0.5f + 16.f, 26.f, 52.f);
                } else {
                    const int step = std::max(1, static_cast<int>(std::ceil((maxLblW + 10.f) / std::max(12.f, slotW))));
                    f.xLabelStep = step;
                    padB = 24.f;
                }
            } else {
                padB = 24.f;
            }
        }
        if (!xAxis.name.empty()) padB += 14.f;
    }

    f.plotRect = {
        area.x + padL,
        area.y + padT,
        std::max(10.f, area.w - padL - padR),
        std::max(10.f, area.h - padT - padB)
    };
    return f;
}

void drawAlignedText(Canvas& canvas, const std::wstring& text, const FontSpec& font,
                     Point anchor, Align hAlign, Align vAlign, Color color, float angleDeg) {
    if (text.empty()) return;
    const TextLayout* tl = shaper().layout(text, font, kInfinity, false, false);
    if (!tl) return;
    const float w = tl->width();
    const float h = tl->height();

    float ox = 0.f;
    if (hAlign == Align::Center) ox = -w * 0.5f;
    else if (hAlign == Align::End) ox = -w;

    float oy = 0.f;
    if (vAlign == Align::Center) oy = -h * 0.5f;
    else if (vAlign == Align::End) oy = -h;

    if (std::fabs(angleDeg) > 0.5f) {
        canvas.pushTransform(Mat3x2::rotateAbout(angleDeg, anchor));
        canvas.drawText(*tl, { anchor.x + ox, anchor.y + oy }, color);
        canvas.popTransform();
    } else {
        canvas.drawText(*tl, { anchor.x + ox, anchor.y + oy }, color);
    }
}

void drawCartesianGrid(Canvas& canvas, const CartesianFrame& frame,
                       const ChartAxis& xAxis, const ChartAxis& yAxis, const ChartAxis* yAxisRight,
                       const std::vector<std::wstring>& xLabels,
                       const NiceScale* xNumScale,
                       const NiceScale& yScale, const NiceScale* yScaleRight,
                       double yMinAnim, double yMaxAnim,
                       double yRMinAnim, double yRMaxAnim,
                       bool horizontalBar, bool boundaryGap,
                       const ChartTheme& theme) {
    const Rect& pr = frame.plotRect;
    if (pr.w <= 4.f || pr.h <= 4.f) return;

    if (!horizontalBar) {
        // 1. 左 Y 轴网格（主网格 + 可选次网格）与刻度
        if (yAxis.show) {
            if (!yAxis.name.empty()) {
                drawAlignedText(canvas, yAxis.name, theme.fontAxis, { pr.x, pr.y - 12.f },
                                Align::Start, Align::Center, theme.textMuted);
            }
            // 可选次网格线
            if (yAxis.showMinorGrid && yAxis.showGrid && yScale.ticks.size() >= 2) {
                for (size_t ti = 0; ti + 1 < yScale.ticks.size(); ++ti) {
                    const double t0 = yScale.ticks[ti];
                    const double t1 = yScale.ticks[ti + 1];
                    const int subs = (yScale.type == ChartAxisType::Log) ? 4 : 3;
                    for (int k = 1; k <= subs; ++k) {
                        const double mv = (yScale.type == ChartAxisType::Log)
                                              ? (t0 + (t1 - t0) * static_cast<double>(k) / static_cast<double>(subs + 1))
                                              : (t0 + (t1 - t0) * static_cast<double>(k) / static_cast<double>(subs + 1));
                        const float ratio = scaleNormalize(mv, yScale, yMinAnim, yMaxAnim);
                        if (ratio <= 0.01f || ratio >= 0.99f) continue;
                        const float y = pr.bottom() - ratio * pr.h;
                        canvas.drawLine({ pr.x, y }, { pr.right(), y }, theme.minorGridLine, 0.8f);
                    }
                }
            }
            for (size_t ti = 0; ti < yScale.ticks.size(); ++ti) {
                const double tv = yScale.ticks[ti];
                const float ratio = scaleNormalize(tv, yScale, yMinAnim, yMaxAnim);
                if (ratio < -0.02f || ratio > 1.02f) continue;
                const float y = pr.bottom() - ratio * pr.h;

                if (yAxis.showGrid) {
                    if (yScale.type == ChartAxisType::Value && std::fabs(tv) < 1e-9 && yMinAnim < 0.0 && yMaxAnim > 0.0) {
                        canvas.drawLine({ pr.x, y }, { pr.right(), y }, theme.axisLine, 1.f);
                    } else if (yAxis.dashedGrid) {
                        canvas.drawLineDashed({ pr.x, y }, { pr.right(), y }, theme.gridLine, 1.f, 3.f, 3.f);
                    } else {
                        canvas.drawLine({ pr.x, y }, { pr.right(), y }, theme.gridLine, 1.f);
                    }
                }
                if (yAxis.showTicks) {
                    canvas.drawLine({ pr.x - 4.f, y }, { pr.x, y }, theme.axisLine, 1.f);
                }
                if (yAxis.showLabels && ti < frame.yTickLabels.size()) {
                    drawAlignedText(canvas, frame.yTickLabels[ti], theme.fontAxis, { pr.x - 8.f, y },
                                    Align::End, Align::Center, theme.textSecondary);
                }
            }
            if (yAxis.showAxisLine) {
                canvas.drawLine({ pr.x, pr.y }, { pr.x, pr.bottom() }, theme.axisLine, 1.f);
            }
        }

        // 2. 右 Y 轴（双轴混合图）
        if (yAxisRight && yAxisRight->show && yScaleRight) {
            if (!yAxisRight->name.empty()) {
                drawAlignedText(canvas, yAxisRight->name, theme.fontAxis, { pr.right(), pr.y - 12.f },
                                Align::End, Align::Center, theme.textMuted);
            }
            for (size_t ti = 0; ti < yScaleRight->ticks.size(); ++ti) {
                const double tv = yScaleRight->ticks[ti];
                const float ratio = scaleNormalize(tv, *yScaleRight, yRMinAnim, yRMaxAnim);
                if (ratio < -0.02f || ratio > 1.02f) continue;
                const float y = pr.bottom() - ratio * pr.h;
                if (yAxisRight->showLabels && ti < frame.yRightTickLabels.size()) {
                    drawAlignedText(canvas, frame.yRightTickLabels[ti], theme.fontAxis, { pr.right() + 8.f, y },
                                    Align::Start, Align::Center, theme.textSecondary);
                }
            }
            if (yAxisRight->showAxisLine) {
                canvas.drawLine({ pr.right(), pr.y }, { pr.right(), pr.bottom() }, theme.axisLine, 1.f);
            }
        }

        // 3. X 轴（数值/时间/对数轴，或类目轴）
        if (xAxis.show) {
            if (xAxis.showAxisLine) {
                canvas.drawLine({ pr.x, pr.bottom() }, { pr.right(), pr.bottom() }, theme.axisLine, 1.f);
            }
            if (xNumScale) {
                for (size_t ti = 0; ti < xNumScale->ticks.size(); ++ti) {
                    const double tv = xNumScale->ticks[ti];
                    const float ratio = scaleNormalize(tv, *xNumScale, xNumScale->min, xNumScale->max);
                    if (ratio < -0.02f || ratio > 1.02f) continue;
                    const float x = pr.x + ratio * pr.w;
                    if (xAxis.showGrid) {
                        if (xAxis.dashedGrid) {
                            canvas.drawLineDashed({ x, pr.y }, { x, pr.bottom() }, theme.gridLine, 1.f, 3.f, 3.f);
                        } else {
                            canvas.drawLine({ x, pr.y }, { x, pr.bottom() }, theme.gridLine, 1.f);
                        }
                    }
                    if (xAxis.showLabels && ti < frame.xNumTickLabels.size()) {
                        drawAlignedText(canvas, frame.xNumTickLabels[ti], theme.fontAxis, { x, pr.bottom() + 7.f },
                                        Align::Center, Align::Start, theme.textSecondary);
                    }
                }
            } else if (!xLabels.empty()) {
                const size_t n = xLabels.size();
                for (size_t i = 0; i < n; ++i) {
                    const float frac = boundaryGap
                                           ? (static_cast<float>(i) + 0.5f) / static_cast<float>(n)
                                           : (n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) : 0.5f);
                    const float cx = pr.x + (xAxis.inverse ? (1.f - frac) : frac) * pr.w;
                    if (xAxis.showTicks) {
                        canvas.drawLine({ cx, pr.bottom() }, { cx, pr.bottom() + 4.f }, theme.axisLine, 1.f);
                    }
                    if (xAxis.showLabels && (static_cast<int>(i) % frame.xLabelStep == 0 || i == n - 1)) {
                        if (frame.xLabelStep > 1 && i == n - 1 && n > 2) {
                            const size_t prevShown = ((n - 2) / static_cast<size_t>(frame.xLabelStep)) *
                                                     static_cast<size_t>(frame.xLabelStep);
                            if (n - 1 - prevShown < static_cast<size_t>(frame.xLabelStep) / 2 + 1) continue;
                        }
                        const Align ha = std::fabs(frame.xLabelAngle) > 1.f ? Align::End : Align::Center;
                        drawAlignedText(canvas, xLabels[i], theme.fontAxis, { cx, pr.bottom() + 7.f },
                                        ha, Align::Start, theme.textSecondary, frame.xLabelAngle);
                    }
                }
            }
            if (!xAxis.name.empty()) {
                drawAlignedText(canvas, xAxis.name, theme.fontAxis, { pr.right(), pr.bottom() + 24.f },
                                Align::End, Align::Start, theme.textMuted);
            }
        }
    } else {
        // 横向条形图
        if (xAxis.show) {
            for (size_t ti = 0; ti < yScale.ticks.size(); ++ti) {
                const double tv = yScale.ticks[ti];
                const float ratio = scaleNormalize(tv, yScale, yMinAnim, yMaxAnim);
                if (ratio < -0.02f || ratio > 1.02f) continue;
                const float x = pr.x + ratio * pr.w;
                if (xAxis.showGrid) {
                    if (yScale.type == ChartAxisType::Value && std::fabs(tv) < 1e-9 && yMinAnim < 0.0 && yMaxAnim > 0.0) {
                        canvas.drawLine({ x, pr.y }, { x, pr.bottom() }, theme.axisLine, 1.f);
                    } else if (xAxis.dashedGrid) {
                        canvas.drawLineDashed({ x, pr.y }, { x, pr.bottom() }, theme.gridLine, 1.f, 3.f, 3.f);
                    } else {
                        canvas.drawLine({ x, pr.y }, { x, pr.bottom() }, theme.gridLine, 1.f);
                    }
                }
                if (xAxis.showLabels && ti < frame.yTickLabels.size()) {
                    drawAlignedText(canvas, frame.yTickLabels[ti], theme.fontAxis, { x, pr.bottom() + 7.f },
                                    Align::Center, Align::Start, theme.textSecondary);
                }
            }
            if (xAxis.showAxisLine) {
                canvas.drawLine({ pr.x, pr.bottom() }, { pr.right(), pr.bottom() }, theme.axisLine, 1.f);
            }
        }
        if (yAxis.show) {
            if (yAxis.showAxisLine) {
                canvas.drawLine({ pr.x, pr.y }, { pr.x, pr.bottom() }, theme.axisLine, 1.f);
            }
            const size_t n = xLabels.size();
            if (yAxis.showLabels && n > 0) {
                const float slotH = pr.h / static_cast<float>(n);
                for (size_t i = 0; i < n; ++i) {
                    const size_t row = yAxis.inverse ? (n - 1 - i) : i;
                    const float cy = pr.y + (static_cast<float>(row) + 0.5f) * slotH;
                    const Rect r{ pr.x - 120.f, cy - 10.f, 112.f, 20.f };
                    paintText(canvas, xLabels[i], theme.fontAxis, r, theme.textSecondary, Align::End, false, true);
                }
            }
        }
    }
}

// ---- MarkArea / MarkLine / MarkPoint 渲染 ----

void drawMarkAreas(Canvas& canvas, const Rect& pr, const std::vector<ChartMarkArea>& areas,
                   const NiceScale& yScale, double yMinAnim, double yMaxAnim,
                   const std::function<float(double)>& mapX, bool horizontalBar,
                   const ChartTheme& theme) {
    if (areas.empty() || pr.empty()) return;
    canvas.pushClip(pr);
    for (const auto& ma : areas) {
        const Color col = ma.color.a() != 0 ? ma.color : Color::rgb(0xFF994Du).withAlpha(theme.dark ? 0.14f : 0.12f);
        Rect band{};
        if (ma.isXAxis) {
            const float x0 = mapX(ma.from);
            const float x1 = mapX(ma.to);
            band = { std::min(x0, x1), pr.y, std::fabs(x1 - x0), pr.h };
        } else if (!horizontalBar) {
            const float y0 = pr.bottom() - scaleNormalize(ma.from, yScale, yMinAnim, yMaxAnim) * pr.h;
            const float y1 = pr.bottom() - scaleNormalize(ma.to, yScale, yMinAnim, yMaxAnim) * pr.h;
            band = { pr.x, std::min(y0, y1), pr.w, std::fabs(y1 - y0) };
        } else {
            const float x0 = pr.x + scaleNormalize(ma.from, yScale, yMinAnim, yMaxAnim) * pr.w;
            const float x1 = pr.x + scaleNormalize(ma.to, yScale, yMinAnim, yMaxAnim) * pr.w;
            band = { std::min(x0, x1), pr.y, std::fabs(x1 - x0), pr.h };
        }
        if (band.w <= 0.5f || band.h <= 0.5f) continue;
        canvas.fillRect(band, col);
        if (!ma.label.empty()) {
            drawAlignedText(canvas, ma.label, theme.fontValue, { band.x + band.w * 0.5f, band.y + 6.f },
                            Align::Center, Align::Start,
                            ma.color.a() != 0 ? ma.color.withAlpha(0.88f) : theme.textSecondary);
        }
    }
    canvas.popClip();
}

void drawMarkLines(Canvas& canvas, const Rect& pr, const std::vector<ChartMarkLine>& lines,
                   const std::function<double(const ChartMarkLine&, bool* valid)>& resolveVal,
                   const NiceScale& yScale, double yMinAnim, double yMaxAnim,
                   const std::function<float(double)>& mapX, bool horizontalBar,
                   const ChartTheme& theme) {
    if (lines.empty() || pr.empty()) return;
    for (const auto& ml : lines) {
        bool ok = false;
        const double v = resolveVal(ml, &ok);
        if (!ok || !std::isfinite(v)) continue;

        const Color col = ml.color.a() != 0 ? ml.color : Color::rgb(0xFF994Du);
        std::wstring lbl = ml.label;
        if (lbl.empty()) {
            const wchar_t* prefix = ml.kind == ChartMarkKind::Average ? L"均值 "
                                  : (ml.kind == ChartMarkKind::Max ? L"最大 "
                                  : (ml.kind == ChartMarkKind::Min ? L"最小 " : L""));
            lbl = std::wstring(prefix) + formatNumber(v, 1);
        }

        if (ml.isXAxis || horizontalBar) {
            const float x = ml.isXAxis
                                ? mapX(v)
                                : (pr.x + scaleNormalize(v, yScale, yMinAnim, yMaxAnim) * pr.w);
            if (x < pr.x - 2.f || x > pr.right() + 2.f) continue;
            if (ml.dashed) canvas.drawLineDashed({ x, pr.y }, { x, pr.bottom() }, col, ml.lineWidth, 5.f, 3.f);
            else canvas.drawLine({ x, pr.y }, { x, pr.bottom() }, col, ml.lineWidth);
            canvas.fillEllipse(Rect{ x - 3.f, pr.bottom() - 3.f, 6.f, 6.f }, col);
            drawAlignedText(canvas, lbl, theme.fontValue, { x, pr.y - 4.f }, Align::Center, Align::End, col);
        } else {
            const float y = pr.bottom() - scaleNormalize(v, yScale, yMinAnim, yMaxAnim) * pr.h;
            if (y < pr.y - 2.f || y > pr.bottom() + 2.f) continue;
            if (ml.dashed) canvas.drawLineDashed({ pr.x, y }, { pr.right(), y }, col, ml.lineWidth, 5.f, 3.f);
            else canvas.drawLine({ pr.x, y }, { pr.right(), y }, col, ml.lineWidth);
            canvas.fillEllipse(Rect{ pr.x - 3.f, y - 3.f, 6.f, 6.f }, col);

            // 右端小胶囊标签（避免文字压在线上难辨认）
            const Size ts = measureText(lbl, theme.fontValue, 120.f, false);
            const Rect pill{ pr.right() - ts.w - 12.f, y - ts.h * 0.5f - 2.f, ts.w + 10.f, ts.h + 4.f };
            canvas.fillRoundRect(pill, 4.f, col.withAlpha(theme.dark ? 0.28f : 0.14f));
            drawAlignedText(canvas, lbl, theme.fontValue, pill.center(), Align::Center, Align::Center, col);
        }
    }
}

void drawMarkPoints(Canvas& canvas, const std::vector<ResolvedMarkPoint>& points, const ChartTheme& theme) {
    for (const auto& mp : points) {
        const Size ts = measureText(mp.label, theme.fontValue, 80.f, false);
        const float r = std::clamp(std::max(ts.w * 0.5f + 5.f, 12.f), 12.f, 22.f);
        const float tipX = mp.pos.x;
        const float tipY = mp.pos.y - 4.f;
        const float cy = tipY - r * 1.45f;

        Path pin;
        pin.moveTo(tipX, tipY);
        pin.cubicTo(tipX - r * 0.85f, tipY - r * 0.65f, tipX - r, cy + r * 0.25f, tipX - r, cy);
        addArc(pin, tipX, cy, r, 180.f, 180.f, false);
        pin.cubicTo(tipX + r, cy + r * 0.25f, tipX + r * 0.85f, tipY - r * 0.65f, tipX, tipY);
        pin.close();

        canvas.fillPath(pin, mp.color);
        canvas.strokePath(pin, theme.cardBg.withAlpha(0.85f), 1.2f);
        drawAlignedText(canvas, mp.label, theme.fontValue, { tipX, cy }, Align::Center, Align::Center, Color::rgb(0xFFFFFFu));
    }
}

// ---- 阻尼追随 Tooltip 渲染 ----

bool TooltipTracker::stepAndDraw(Canvas& canvas, const Rect& clipBounds, const TooltipContent& content,
                                 float dtSec, const ChartTheme& theme) {
    bool moving = false;
    const float targetAlpha = content.visible ? 1.f : 0.f;
    if (content.visible) lastContent = content;

    moving |= alpha.step(targetAlpha, 16.f, dtSec, 0.01f);
    if (alpha.value <= 0.01f || lastContent.rows.empty()) {
        wasVisible = false;
        return moving;
    }

    constexpr float kPadX = 11.f;
    constexpr float kPadY = 9.f;
    constexpr float kRowH = 19.f;
    constexpr float kDotW = 14.f;
    constexpr float kMidGap = 16.f;

    Hasher mh;
    mh.mixString(lastContent.title);
    mh.mixInt(static_cast<int64_t>(lastContent.rows.size()));
    for (const TooltipRow& row : lastContent.rows) {
        mh.mixString(row.name);
        mh.mixString(row.value);
    }
    if (mh.h != cachedMeasureHash || cachedValW.size() != lastContent.rows.size()) {
        cachedMeasureHash = mh.h;
        float maxW = 0.f;
        float totalH = kPadY * 2.f;
        if (!lastContent.title.empty()) {
            maxW = std::max(maxW, measureText(lastContent.title, theme.fontTooltipTitle, 220.f, false).w);
            totalH += 20.f;
        }
        cachedValW.resize(lastContent.rows.size());
        for (size_t i = 0; i < lastContent.rows.size(); ++i) {
            const TooltipRow& row = lastContent.rows[i];
            const float nw = measureText(row.name, theme.fontTooltipRow, 140.f, false).w;
            const float vw = measureText(row.value, theme.fontTooltipRow, 100.f, false).w;
            cachedValW[i] = vw + 4.f;
            maxW = std::max(maxW, kDotW + nw + kMidGap + vw);
            totalH += kRowH;
        }
        cachedBoxW = std::max(104.f, maxW + kPadX * 2.f);
        cachedBoxH = totalH;
    }

    const float boxW = std::min(cachedBoxW, std::max(104.f, clipBounds.w - 16.f));
    const float boxH = cachedBoxH;

    constexpr float kOffset = 14.f;
    float tx = lastContent.anchor.x + kOffset;
    if (tx + boxW > clipBounds.right() - 6.f) tx = lastContent.anchor.x - kOffset - boxW;
    tx = std::clamp(tx, clipBounds.x + 6.f, std::max(clipBounds.x + 6.f, clipBounds.right() - boxW - 6.f));

    float ty = lastContent.anchor.y - boxH * 0.5f;
    ty = std::clamp(ty, clipBounds.y + 6.f, std::max(clipBounds.y + 6.f, clipBounds.bottom() - boxH - 6.f));

    if (!wasVisible && content.visible) {
        x.snap(tx);
        y.snap(ty);
    } else {
        moving |= x.step(tx, 18.f, dtSec, 0.35f);
        moving |= y.step(ty, 18.f, dtSec, 0.35f);
    }
    wasVisible = content.visible;

    const Rect box{ x.value, y.value, boxW, boxH };
    canvas.pushOpacity(alpha.value, box.inset(-16.f));
    canvas.drawShadow(box, 8.f, 12.f, 0.f, 4.f, theme.tooltipShadow);
    canvas.fillRoundRect(box, 8.f, theme.tooltipBg);
    canvas.strokeRoundRect(box, 8.f, theme.tooltipBorder, 1.f);

    float cy = box.y + kPadY;
    if (!lastContent.title.empty()) {
        paintText(canvas, lastContent.title, theme.fontTooltipTitle,
                  Rect{ box.x + kPadX, cy, boxW - kPadX * 2.f, 18.f },
                  theme.tooltipText, Align::Start, false, true);
        cy += 20.f;
    }

    for (size_t i = 0; i < lastContent.rows.size(); ++i) {
        const TooltipRow& row = lastContent.rows[i];
        const float midY = cy + kRowH * 0.5f;
        canvas.fillEllipse(Rect{ box.x + kPadX, midY - 3.5f, 7.f, 7.f }, row.color);

        const float valW = i < cachedValW.size() ? cachedValW[i] : 40.f;
        const float nameW = std::max(20.f, boxW - kPadX * 2.f - kDotW - valW - 6.f);

        FontSpec rowFont = theme.fontTooltipRow;
        if (row.emphasized) rowFont.weight = 600;
        paintText(canvas, row.name, rowFont, Rect{ box.x + kPadX + kDotW, cy, nameW, kRowH },
                  row.emphasized ? theme.tooltipText : theme.tooltipSubText, Align::Start, false, true);

        FontSpec valFont = theme.fontTooltipRow;
        valFont.weight = 600;
        paintText(canvas, row.value, valFont, Rect{ box.right() - kPadX - valW, cy, valW, kRowH },
                  theme.tooltipText, Align::End, false, true);
        cy += kRowH;
    }

    canvas.popOpacity();
    return moving;
}

// ---- 单调三次贝塞尔与三态阶梯折线 ----

void appendSmoothPolyline(Path& path, const std::vector<Point>& pts, float tension, bool moveFirst) {
    const size_t n = pts.size();
    if (n == 0) return;
    if (moveFirst) path.moveTo(pts[0].x, pts[0].y);
    else path.lineTo(pts[0].x, pts[0].y);
    if (n == 1) return;

    const float smooth = std::clamp(tension, 0.f, 0.5f);
    if (smooth <= 0.001f || n == 2) {
        for (size_t i = 1; i < n; ++i) path.lineTo(pts[i].x, pts[i].y);
        return;
    }

    Point cp0 = pts[0];
    for (size_t i = 1; i < n; ++i) {
        const Point& prev = pts[i - 1];
        const Point& curr = pts[i];
        Point cp1 = curr;
        Point nextCp0 = curr;

        if (i + 1 < n) {
            const Point& next = pts[i + 1];
            const float dx0 = curr.x - prev.x;
            const float dx1 = next.x - curr.x;
            const float dy0 = curr.y - prev.y;
            const float dy1 = next.y - curr.y;

            float slope = 0.f;
            if ((dy0 > 0.f && dy1 > 0.f) || (dy0 < 0.f && dy1 < 0.f)) {
                const float vx = next.x - prev.x;
                const float vy = next.y - prev.y;
                if (std::fabs(vx) > 1e-4f) slope = vy / vx;
            }
            const float lenPrev = std::fabs(dx0) * smooth;
            const float lenNext = std::fabs(dx1) * smooth;
            const float dir = (next.x >= prev.x) ? 1.f : -1.f;
            cp1 = { curr.x - dir * lenPrev, curr.y - dir * lenPrev * slope };
            nextCp0 = { curr.x + dir * lenNext, curr.y + dir * lenNext * slope };

            cp1.y = std::clamp(cp1.y, std::min(prev.y, curr.y), std::max(prev.y, curr.y));
            nextCp0.y = std::clamp(nextCp0.y, std::min(curr.y, next.y), std::max(curr.y, next.y));
        }

        path.cubicTo(cp0.x, cp0.y, cp1.x, cp1.y, curr.x, curr.y);
        cp0 = nextCp0;
    }
}

void buildLineAndAreaPaths(const std::vector<Point>& pts, const std::vector<Point>* basePts,
                           float baselineY, bool smooth, float tension, LineStepMode stepMode,
                           Path& strokeOut, Path& areaOut) {
    const size_t n = pts.size();
    if (n == 0) return;

    auto emitStepped = [&](Path& p, const std::vector<Point>& seq, bool moveFirst) {
        if (moveFirst) p.moveTo(seq[0].x, seq[0].y);
        else p.lineTo(seq[0].x, seq[0].y);
        for (size_t i = 1; i < seq.size(); ++i) {
            if (stepMode == LineStepMode::Start) {
                p.lineTo(seq[i - 1].x, seq[i].y);
            } else if (stepMode == LineStepMode::Middle) {
                const float mx = (seq[i - 1].x + seq[i].x) * 0.5f;
                p.lineTo(mx, seq[i - 1].y);
                p.lineTo(mx, seq[i].y);
            } else {
                p.lineTo(seq[i].x, seq[i - 1].y);
            }
            p.lineTo(seq[i].x, seq[i].y);
        }
    };

    auto emitTop = [&](Path& p, bool moveFirst) {
        if (stepMode != LineStepMode::None) {
            emitStepped(p, pts, moveFirst);
        } else if (smooth) {
            appendSmoothPolyline(p, pts, tension, moveFirst);
        } else {
            if (moveFirst) p.moveTo(pts[0].x, pts[0].y);
            else p.lineTo(pts[0].x, pts[0].y);
            for (size_t i = 1; i < n; ++i) p.lineTo(pts[i].x, pts[i].y);
        }
    };

    emitTop(strokeOut, true);

    if (n >= 2) {
        emitTop(areaOut, true);
        if (basePts && basePts->size() == n) {
            std::vector<Point> rev(basePts->rbegin(), basePts->rend());
            if (stepMode != LineStepMode::None) {
                emitStepped(areaOut, rev, false);
            } else if (smooth) {
                appendSmoothPolyline(areaOut, rev, tension, false);
            } else {
                for (const Point& bp : rev) areaOut.lineTo(bp.x, bp.y);
            }
        } else {
            areaOut.lineTo(pts.back().x, baselineY);
            areaOut.lineTo(pts.front().x, baselineY);
        }
        areaOut.close();
    }
}

// ---- 支持圆角的扇区路径（对标 ECharts itemStyle.borderRadius） ----

void buildSectorPath(Path& out, float cx, float cy, float r0, float r1,
                     float startRad, float endRad, float cornerRadius) {
    const float sweepRad = endRad - startRad;
    if (std::fabs(sweepRad) < 1e-4f || r1 <= 0.5f) return;

    const float absSweep = std::fabs(sweepRad);
    const float radialThickness = std::max(0.f, r1 - r0);
    const float cr = std::min({ cornerRadius, radialThickness * 0.45f, r1 * absSweep * 0.35f });

    // 无圆角或近似整圆时走极速路径
    if (cr <= 0.5f || absSweep > kTwoPi - 0.05f) {
        const float startDeg = startRad / kDegToRad;
        const float sweepDeg = std::clamp(sweepRad / kDegToRad, -359.95f, 359.95f);
        addArc(out, cx, cy, r1, startDeg, sweepDeg, true);
        if (r0 > 0.5f) addArc(out, cx, cy, r0, startDeg + sweepDeg, -sweepDeg, false);
        else out.lineTo(cx, cy);
        out.close();
        return;
    }

    const float dir = sweepRad >= 0.f ? 1.f : -1.f;
    const float crOut = cr;
    const float dAngOut = std::min(absSweep * 0.42f, crOut / std::max(1.f, r1));
    const float aOut0 = startRad + dir * dAngOut;
    const float aOut1 = endRad - dir * dAngOut;

    const auto ptAt = [&](float r, float a) -> Point { return { cx + r * std::cos(a), cy + r * std::sin(a) }; };
    // 二次贝塞尔转三次贝塞尔（用于丝滑扇区圆角）
    const auto quadTo = [&](Point p0, Point ctrl, Point p1) {
        out.cubicTo(p0.x + (ctrl.x - p0.x) * (2.f / 3.f), p0.y + (ctrl.y - p0.y) * (2.f / 3.f),
                    p1.x + (ctrl.x - p1.x) * (2.f / 3.f), p1.y + (ctrl.y - p1.y) * (2.f / 3.f),
                    p1.x, p1.y);
    };

    const Point pOutStartEdge = ptAt(r1 - crOut, startRad);
    const Point pOutStartCorner = ptAt(r1, startRad);
    const Point pOutStartArc = ptAt(r1, aOut0);
    const Point pOutEndArc = ptAt(r1, aOut1);
    const Point pOutEndCorner = ptAt(r1, endRad);
    const Point pOutEndEdge = ptAt(r1 - crOut, endRad);

    out.moveTo(pOutStartEdge.x, pOutStartEdge.y);
    quadTo(pOutStartEdge, pOutStartCorner, pOutStartArc);
    addArc(out, cx, cy, r1, aOut0 / kDegToRad, (aOut1 - aOut0) / kDegToRad, false);
    quadTo(pOutEndArc, pOutEndCorner, pOutEndEdge);

    if (r0 > 1.f) {
        const float crIn = std::min(cr, r0 * absSweep * 0.35f);
        if (crIn > 0.5f) {
            const float dAngIn = std::min(absSweep * 0.42f, crIn / std::max(1.f, r0));
            const float aIn0 = startRad + dir * dAngIn;
            const float aIn1 = endRad - dir * dAngIn;
            const Point pInEndEdge = ptAt(r0 + crIn, endRad);
            const Point pInEndCorner = ptAt(r0, endRad);
            const Point pInEndArc = ptAt(r0, aIn1);
            const Point pInStartArc = ptAt(r0, aIn0);
            const Point pInStartCorner = ptAt(r0, startRad);
            const Point pInStartEdge = ptAt(r0 + crIn, startRad);

            out.lineTo(pInEndEdge.x, pInEndEdge.y);
            quadTo(pInEndEdge, pInEndCorner, pInEndArc);
            addArc(out, cx, cy, r0, aIn1 / kDegToRad, (aIn0 - aIn1) / kDegToRad, false);
            quadTo(pInStartArc, pInStartCorner, pInStartEdge);
        } else {
            addArc(out, cx, cy, r0, endRad / kDegToRad, -sweepRad / kDegToRad, false);
        }
    } else {
        out.lineTo(cx, cy);
    }
    out.close();
}

void drawChartEmpty(Canvas& canvas, const Rect& bounds, const std::wstring& text, const ChartTheme& theme) {
    const std::wstring msg = text.empty() ? L"暂无数据" : text;
    drawAlignedText(canvas, msg, theme.fontSub, bounds.center(), Align::Center, Align::Center, theme.textMuted);
}

Size measureChartDefault(const Constraints& c, float prefW, float prefH) {
    const float w = c.availableWidth(prefW);
    const float h = c.availableHeight(prefH);
    return { std::max(120.f, w), std::max(120.f, h) };
}

Color sampleColorRamp(float t, const std::vector<Color>& ramp, bool dark) {
    static const std::vector<Color> kDefaultLight = {
        Color::rgb(0x313695u), Color::rgb(0x4575B4u), Color::rgb(0x74ADD1u), Color::rgb(0xABD9E9u),
        Color::rgb(0xE0F3F8u), Color::rgb(0xFEE090u), Color::rgb(0xFDAE61u), Color::rgb(0xF46D43u),
        Color::rgb(0xD73027u), Color::rgb(0xA50026u),
    };
    static const std::vector<Color> kDefaultDark = {
        Color::rgb(0x1E2A4Au), Color::rgb(0x2D5488u), Color::rgb(0x3B82A6u), Color::rgb(0x5EB8B8u),
        Color::rgb(0xB8E0A0u), Color::rgb(0xF5D26Bu), Color::rgb(0xF79646u), Color::rgb(0xE04F33u),
        Color::rgb(0xB8202Cu),
    };
    const std::vector<Color>& cols = !ramp.empty() ? ramp : (dark ? kDefaultDark : kDefaultLight);
    if (cols.size() == 1) return cols[0];
    const float clamped = std::clamp(t, 0.f, 1.f);
    const float pos = clamped * static_cast<float>(cols.size() - 1);
    const size_t i0 = std::min(cols.size() - 2, static_cast<size_t>(std::floor(pos)));
    const float f = pos - static_cast<float>(i0);
    return cols[i0].mix(cols[i0 + 1], f);
}

bool isLightColor(Color c) {
    const float lum = 0.299f * static_cast<float>(c.r()) + 0.587f * static_cast<float>(c.g()) +
                      0.114f * static_cast<float>(c.b());
    return lum > 152.f;
}

bool VisualMapState::handleEvent(const Event& e, const Rect& barRect, const ChartVisualMap& cfg, bool* changed) {
    if (changed) *changed = false;
    if (!cfg.show || !cfg.calculable || barRect.w < 40.f || barRect.h < 8.f) return false;

    const float xLo = barRect.x + barRect.w * lowRatio;
    const float xHi = barRect.x + barRect.w * highRatio;
    const Rect hitZone{ barRect.x - 10.f, barRect.y - 8.f, barRect.w + 20.f, barRect.h + 16.f };

    if (e.type == EventType::PointerDown && e.button == 0) {
        if (!hitZone.contains(e.windowPos)) return false;
        const float dLo = std::fabs(e.windowPos.x - xLo);
        const float dHi = std::fabs(e.windowPos.x - xHi);
        if (dLo <= 10.f && dLo <= dHi) {
            drag = Drag::Low;
            return true;
        }
        if (dHi <= 10.f) {
            drag = Drag::High;
            return true;
        }
        const float r = std::clamp((e.windowPos.x - barRect.x) / std::max(1.f, barRect.w), 0.f, 1.f);
        if (std::fabs(r - lowRatio) <= std::fabs(r - highRatio)) {
            lowRatio = std::min(r, highRatio - 0.02f);
            drag = Drag::Low;
        } else {
            highRatio = std::max(r, lowRatio + 0.02f);
            drag = Drag::High;
        }
        if (changed) *changed = true;
        return true;
    }

    if (e.type == EventType::PointerMove) {
        hovered = hitZone.contains(e.windowPos);
        if (drag == Drag::None) return false;
        const float r = std::clamp((e.windowPos.x - barRect.x) / std::max(1.f, barRect.w), 0.f, 1.f);
        if (drag == Drag::Low) {
            const float nl = std::min(r, highRatio - 0.02f);
            if (std::fabs(nl - lowRatio) > 1e-4f) {
                lowRatio = nl;
                if (changed) *changed = true;
            }
        } else if (drag == Drag::High) {
            const float nh = std::max(r, lowRatio + 0.02f);
            if (std::fabs(nh - highRatio) > 1e-4f) {
                highRatio = nh;
                if (changed) *changed = true;
            }
        }
        return true;
    }

    if (e.type == EventType::PointerUp || e.type == EventType::PointerLeave) {
        const bool was = (drag != Drag::None);
        drag = Drag::None;
        if (e.type == EventType::PointerLeave) hovered = false;
        return was;
    }
    return false;
}

void VisualMapState::drawBar(Canvas& canvas, const Rect& barRect, double minVal, double maxVal,
                             double hoverVal, bool hasHover, const ChartVisualMap& cfg,
                             const ChartTheme& theme) const {
    if (!cfg.show || barRect.w < 40.f || barRect.h < 6.f) return;

    const std::wstring loLbl = cfg.lowText.empty() ? formatNumber(minVal, 1) : cfg.lowText;
    const std::wstring hiLbl = cfg.highText.empty() ? formatNumber(maxVal, 1) : cfg.highText;
    drawAlignedText(canvas, loLbl, theme.fontAxis, { barRect.x - 8.f, barRect.center().y },
                    Align::End, Align::Center, theme.textSecondary);
    drawAlignedText(canvas, hiLbl, theme.fontAxis, { barRect.right() + 8.f, barRect.center().y },
                    Align::Start, Align::Center, theme.textSecondary);

    // 渐变色带主体（按色带真实停靠点精确分段，与多停靠点线性插值数学等价且大幅减少渐变画刷开销）
    static const std::vector<Color> kDefaultLightRamp = {
        Color::rgb(0x313695u), Color::rgb(0x4575B4u), Color::rgb(0x74ADD1u), Color::rgb(0xABD9E9u),
        Color::rgb(0xE0F3F8u), Color::rgb(0xFEE090u), Color::rgb(0xFDAE61u), Color::rgb(0xF46D43u),
        Color::rgb(0xD73027u), Color::rgb(0xA50026u),
    };
    static const std::vector<Color> kDefaultDarkRamp = {
        Color::rgb(0x1E2A4Au), Color::rgb(0x2D5488u), Color::rgb(0x3B82A6u), Color::rgb(0x5EB8B8u),
        Color::rgb(0xB8E0A0u), Color::rgb(0xF5D26Bu), Color::rgb(0xF79646u), Color::rgb(0xE04F33u),
        Color::rgb(0xB8202Cu),
    };
    const std::vector<Color>& stops = !cfg.colors.empty() ? cfg.colors : (theme.dark ? kDefaultDarkRamp : kDefaultLightRamp);
    canvas.pushClip(barRect);
    if (stops.size() <= 1) {
        canvas.fillRect(barRect, stops.empty() ? Tok::color(Tk::kColorPrimary) : stops[0]);
    } else {
        const size_t segs = stops.size() - 1;
        const float segW = barRect.w / static_cast<float>(segs);
        for (size_t i = 0; i < segs; ++i) {
            const Rect sr{ barRect.x + static_cast<float>(i) * segW, barRect.y, segW + 0.6f, barRect.h };
            canvas.fillRectGradient(sr, LinearGradient::horizontal(sr, stops[i], stops[i + 1]));
        }
    }
    // 区间外遮罩（拖拽过滤时清晰显示禁用区间）
    const float xLo = barRect.x + barRect.w * lowRatio;
    const float xHi = barRect.x + barRect.w * highRatio;
    const Color dimCol = theme.cardBg.withAlpha(theme.dark ? 0.72f : 0.78f);
    if (lowRatio > 0.005f) {
        canvas.fillRect(Rect{ barRect.x, barRect.y, xLo - barRect.x, barRect.h }, dimCol);
    }
    if (highRatio < 0.995f) {
        canvas.fillRect(Rect{ xHi, barRect.y, barRect.right() - xHi, barRect.h }, dimCol);
    }
    canvas.popClip();

    canvas.strokeRoundRect(barRect, 3.f, theme.axisLine.withAlpha(0.75f), 1.f);

    // 悬停值三角指针
    if (hasHover && std::isfinite(hoverVal) && maxVal > minVal) {
        const float ht = std::clamp(static_cast<float>((hoverVal - minVal) / (maxVal - minVal)), 0.f, 1.f);
        const float hx = barRect.x + ht * barRect.w;
        Path tri;
        tri.moveTo(hx, barRect.y - 1.f)
            .lineTo(hx - 4.f, barRect.y - 6.f)
            .lineTo(hx + 4.f, barRect.y - 6.f)
            .close();
        canvas.fillPath(tri, theme.textPrimary);
    }

    // 可拖拽高低过滤手柄
    if (cfg.calculable) {
        const Color primary = Tok::color(Tk::kColorPrimary);
        auto drawThumb = [&](float hx, bool active) {
            const Rect hr{ hx - 3.5f, barRect.y - 2.f, 7.f, barRect.h + 4.f };
            canvas.fillRoundRect(hr, 2.5f, active ? primary : theme.cardBg);
            canvas.strokeRoundRect(hr, 2.5f, primary, 1.4f);
        };
        drawThumb(xLo, drag == Drag::Low);
        drawThumb(xHi, drag == Drag::High);
    }
}

ChartPointerAction handleCommonChartPointer(Event& e, ChartRuntimeBase& rt,
                                            const ChartChrome& chrome, const ChartLegend& legend) {
    if (e.type == EventType::PointerMove || e.type == EventType::PointerEnter) {
        rt.pointerInside = true;
        rt.pointerLocal = e.pos;
        rt.pointerWindow = e.windowPos;
        rt.hoveredLegend = legend.show ? hitTestLegend(chrome, e.windowPos) : -1;
        requestRedraw();
        return ChartPointerAction::HoverMoved;
    }
    if (e.type == EventType::PointerLeave) {
        rt.pointerInside = false;
        rt.hoveredLegend = -1;
        requestRedraw();
        return ChartPointerAction::HoverMoved;
    }
    if (e.type == EventType::PointerDown && e.button == 0 && legend.show) {
        const int leg = hitTestLegend(chrome, e.windowPos);
        if (leg == -2 && rt.legendPage > 0) {
            --rt.legendPage;
            requestRedraw();
            e.stop();
            return ChartPointerAction::LegendPaged;
        }
        if (leg == -3 && rt.legendPage + 1 < chrome.legendPageCount) {
            ++rt.legendPage;
            requestRedraw();
            e.stop();
            return ChartPointerAction::LegendPaged;
        }
        if (leg >= 0 && legend.toggleable) {
            rt.toggleHidden(static_cast<size_t>(leg));
            requestRedraw();
            e.stop();
            return ChartPointerAction::LegendToggled;
        }
    }
    return ChartPointerAction::Unhandled;
}

void buildMorphIndexMap(const std::vector<std::wstring>& fromKeys,
                        const std::vector<std::wstring>& toKeys,
                        std::vector<int>& outToFrom) {
    outToFrom.assign(toKeys.size(), -1);
    if (fromKeys.empty() || toKeys.empty()) return;
    std::unordered_map<std::wstring, int> map;
    map.reserve(fromKeys.size());
    for (size_t i = 0; i < fromKeys.size(); ++i) map[fromKeys[i]] = static_cast<int>(i);
    for (size_t i = 0; i < toKeys.size(); ++i) {
        auto it = map.find(toKeys[i]);
        if (it != map.end()) outToFrom[i] = it->second;
    }
}

}  // namespace chart_detail
}  // namespace el::ui
