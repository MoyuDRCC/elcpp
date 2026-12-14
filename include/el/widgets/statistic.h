// Statistic / Countdown：仪表盘指标与倒计时（element-plus 对照 §5.1 Statistic）。
// 数值格式与倒计时文案都走同一条格式化路径；倒计时按目标时刻每秒重绘，不做累加。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>

namespace el::ui {

struct StatisticProps {
    double value = 0.0;
    int precision = 0;                          // 小数位数
    std::wstring_view decimalSeparator = L".";  // 小数点
    std::wstring_view groupSeparator = L",";    // 千分位，空串表示不分组
    std::wstring_view prefix;
    std::wstring_view suffix;
    std::wstring_view title;
    std::function<std::wstring(double)> formatter;  // 非空时整体替代默认数值格式
};

void Statistic(const StatisticProps& props, Modifier m = {});

struct CountdownProps {
    // 目标时刻，基准与 animationNowMs() 相同：传剩余时间就写 "animationNowMs() + 剩余毫秒"
    double deadline = 0.0;
    bool deadlineInSeconds = false;  // deadline 以秒为单位（便于直接用 time() 之类的秒级时间戳）
    // 文案模板，占位符 {d} 天 / {h} 时 / {m} 分 / {s} 秒；空则按剩余是否跨天自动选择
    std::wstring_view format;
    std::function<void()> onFinish;  // 归零时触发一次
};

void Countdown(const CountdownProps& props, Modifier m = {});

}  // namespace el::ui
