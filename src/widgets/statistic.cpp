// Statistic / Countdown 实现：整数千分位、定点小数与倒计时文案。
#include "el/widgets/statistic.h"

#include "el/core/animation.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace el::ui {
namespace {

// 倒计时按秒推进：重绘节流取 1 秒，对齐到帧时钟
constexpr double kSecondMs = 1000.0;

std::wstring zeroPadded(long long value) {
    wchar_t buf[8];
    std::swprintf(buf, 8, L"%02lld", value);
    return std::wstring(buf);
}

// 整数部分每三位插入分组符（符号位不参与分组）
std::wstring groupDigits(const std::wstring& digits, std::wstring_view separator) {
    if (separator.empty()) return digits;
    const size_t start = (!digits.empty() && digits[0] == L'-') ? 1 : 0;
    std::wstring out = digits.substr(0, start);
    for (size_t i = start; i < digits.size(); ++i) {
        if (i > start && (digits.size() - i) % 3 == 0) out.append(separator);
        out.push_back(digits[i]);
    }
    return out;
}

// 数值 → 定点文本：先按 precision 定小数，再补千分位与自定义小数点
std::wstring formatNumber(double value, const StatisticProps& props) {
    const int precision = std::clamp(props.precision, 0, 10);
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.*f", precision, value);
    const std::wstring raw(buf);
    const size_t dot = raw.find(L'.');
    const std::wstring integer = dot == std::wstring::npos ? raw : raw.substr(0, dot);
    std::wstring out = groupDigits(integer, props.groupSeparator);
    if (dot != std::wstring::npos) {
        out.append(props.decimalSeparator);
        out.append(raw.substr(dot + 1));
    }
    return out;
}

// 倒计时文案：剩余毫秒 → D/H/M/S，模板里只认 {d} {h} {m} {s}
std::wstring countdownText(double remainingMs, std::wstring_view format) {
    const long long total = static_cast<long long>(std::max(0.0, remainingMs) / kSecondMs);
    const long long days = total / 86400;
    const long long hours = (total % 86400) / 3600;
    const long long minutes = (total % 3600) / 60;
    const long long seconds = total % 60;
    const std::wstring_view pattern =
        format.empty() ? (days > 0 ? std::wstring_view(L"{d} 天 {h}:{m}:{s}") : std::wstring_view(L"{h}:{m}:{s}"))
                       : format;

    std::wstring out;
    for (size_t i = 0; i < pattern.size();) {
        if (pattern[i] == L'{' && i + 2 < pattern.size() && pattern[i + 2] == L'}') {
            switch (pattern[i + 1]) {
                case L'd': out.append(std::to_wstring(days)); i += 3; continue;
                case L'h': out.append(zeroPadded(hours)); i += 3; continue;
                case L'm': out.append(zeroPadded(minutes)); i += 3; continue;
                case L's': out.append(zeroPadded(seconds)); i += 3; continue;
                default: break;
            }
        }
        out.push_back(pattern[i]);
        ++i;
    }
    return out;
}

// ---------------- 自绘数值文本 ----------------
struct StatisticVisual : VisualBase {
    std::wstring label;   // title
    std::wstring prefix;
    std::wstring value;
    std::wstring suffix;
    FontSpec labelFont;
    FontSpec valueFont;
    FontSpec affixFont;
    Color labelColor;
    Color valueColor;
};

Size measureStatistic(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const StatisticVisual*>(raw);
    const Size valSize = measureText(v.value, v.valueFont, kInfinity, false);
    const float gap = Tok::number(Tk::kSpaceXs);
    float width = valSize.w;
    if (!v.prefix.empty()) width += measureText(v.prefix, v.affixFont, kInfinity, false).w + gap;
    if (!v.suffix.empty()) width += measureText(v.suffix, v.affixFont, kInfinity, false).w + gap;
    float height = valSize.h;
    if (!v.label.empty()) {
        const Size labelSize = measureText(v.label, v.labelFont, c.maxW, false);
        width = std::max(width, labelSize.w);
        height += labelSize.h + gap;
    }
    return { width, height };
}

void drawStatistic(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const StatisticVisual*>(raw);
    const Size valSize = measureText(v.value, v.valueFont, kInfinity, false);
    const float valueH = valSize.h;
    float y = v.content.y;
    const float gap = Tok::number(Tk::kSpaceXs);
    if (!v.label.empty()) {
        const Size labelSize = measureText(v.label, v.labelFont, v.content.w, false);
        paintText(canvas, v.label, v.labelFont, Rect{ v.content.x, y, v.content.w, labelSize.h }, v.labelColor,
                  Align::Start, false, true);
        y += labelSize.h + gap;
    }
    // 前后缀紧贴数值基线，不再把 suffix 推到容器最右侧
    const Size preSize = v.prefix.empty() ? Size{} : measureText(v.prefix, v.affixFont, kInfinity, false);
    const Size sufSize = v.suffix.empty() ? Size{} : measureText(v.suffix, v.affixFont, kInfinity, false);
    const float affixH = std::max({ preSize.h, sufSize.h, v.affixFont.size });
    const float affixY = y + std::max(0.f, valueH - affixH);
    float x = v.content.x;
    if (!v.prefix.empty()) {
        paintText(canvas, v.prefix, v.affixFont, Rect{ x, affixY, preSize.w, affixH }, v.valueColor,
                  Align::Start, false, false);
        x += preSize.w + gap;
    }
    const float maxValW = std::max(0.f, v.content.right() - x - (v.suffix.empty() ? 0.f : sufSize.w + gap));
    const float drawnValW = std::min(valSize.w, maxValW);
    paintText(canvas, v.value, v.valueFont, Rect{ x, y, maxValW, valueH }, v.valueColor, Align::Start, false, true);
    if (!v.suffix.empty()) {
        paintText(canvas, v.suffix, v.affixFont, Rect{ x + drawnValW + gap, affixY, sufSize.w, affixH },
                  v.valueColor, Align::Start, false, false);
    }
}

// ---------------- 倒计时 ----------------
double countdownNowMs(bool unixEpoch) {
    if (!unixEpoch) return animationNowMs();
    using namespace std::chrono;
    return duration<double, std::milli>(system_clock::now().time_since_epoch()).count();
}

struct CountdownVisual : VisualBase {
    double deadline = 0.0;
    bool unixEpoch = false;
    std::wstring format;
    FontSpec font;
    Color color;
};

Size measureCountdown(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CountdownVisual*>(raw);
    return measureText(countdownText(v.deadline - countdownNowMs(v.unixEpoch), v.format), v.font, kInfinity, false);
}

void drawCountdown(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const CountdownVisual*>(raw);
    const double remaining = v.deadline - countdownNowMs(v.unixEpoch);
    paintText(canvas, countdownText(remaining, v.format), v.font, v.content, v.color, Align::Start, false, false);
    // 每秒重绘一次；文案由目标时刻现算，不累加，所以不会漂移
    if (remaining > 0.0) scheduleRedrawTick(kSecondMs);
}

}  // namespace

void Statistic(const StatisticProps& props, Modifier m) {
    auto v = std::make_shared<StatisticVisual>();
    v->label = std::wstring(props.title);
    v->prefix = std::wstring(props.prefix);
    v->suffix = std::wstring(props.suffix);
    v->value = props.formatter ? props.formatter(props.value) : formatNumber(props.value, props);
    v->labelFont = Tok::font(Tk::kFontBase);
    v->labelFont.size = Tok::number(Tk::kFontSizeXs);
    v->labelFont.lineHeight = 0.f;
    v->valueFont = Tok::font(Tk::kFontBase);
    v->valueFont.size = Tok::number(Tk::kFontSizeXl);
    v->valueFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
    v->valueFont.lineHeight = 0.f;
    v->valueFont.tabularNums = true;
    v->affixFont = v->valueFont;
    v->affixFont.size = Tok::number(Tk::kFontSizeSm);
    v->affixFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightNormal));
    v->labelColor = Tok::color(Tk::kColorTextSecondary);
    v->valueColor = Tok::color(Tk::kColorTextPrimary);

    Semantics sem;
    sem.role = Role::Text;
    sem.label = v->label;
    sem.value = v->value;

    EmitSpec spec;
    spec.kind = ComponentKind::Statistic;
    spec.visual = v;
    spec.measure = measureStatistic;
    spec.draw = drawStatistic;
    spec.hitTestable = false;
    spec.semantics = &sem;
    Emit(spec, std::move(m));
}

void Countdown(const CountdownProps& props, Modifier m) {
    const double deadline = props.deadlineInSeconds ? props.deadline * kSecondMs : props.deadline;
    // Unix 时间戳（毫秒级 > 1e11）按系统墙钟比对，进程内相对截止点按 animationNowMs() 比对
    const bool unixEpoch = deadline > 1e11;
    auto v = std::make_shared<CountdownVisual>();
    v->deadline = deadline;
    v->unixEpoch = unixEpoch;
    v->format = std::wstring(props.format);
    v->font = Tok::font(Tk::kFontBase);
    v->font.size = Tok::number(Tk::kFontSizeXl);
    v->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
    v->font.lineHeight = 0.f;
    v->font.tabularNums = true;   // 等宽数字杜绝每秒宽度微颤
    v->color = Tok::color(Tk::kColorTextPrimary);

    auto finished = UseState<bool>(false);
    const double remaining = deadline - countdownNowMs(unixEpoch);
    if (remaining > 0.0) {
        finished.mutate() = false;
    } else if (!finished.peek()) {
        finished.mutate() = true;
        if (props.onFinish) {
            // 归零回调放到帧首执行，避免在组合期触碰业务状态
            postDelayed(0.0, props.onFinish);
        }
    }

    // 目标时刻变化只看一次：到点补一次重组，让显示归零与 onFinish 落地
    uint64_t key = 0;
    std::memcpy(&key, &deadline, sizeof(double));
    UseEffect(key, [deadline, unixEpoch] {
        const double left = deadline - countdownNowMs(unixEpoch);
        if (left > 0.0) postDelayed(left / kSecondMs, [] { requestCompose(); });
    });

    Semantics sem;
    sem.role = Role::Text;
    sem.value = countdownText(std::max(0.0, remaining), props.format);

    EmitSpec spec;
    spec.kind = ComponentKind::Countdown;
    spec.visual = v;
    spec.measure = measureCountdown;
    spec.draw = drawCountdown;
    spec.hitTestable = false;
    spec.semantics = &sem;
    Emit(spec, std::move(m));
}

}  // namespace el::ui
