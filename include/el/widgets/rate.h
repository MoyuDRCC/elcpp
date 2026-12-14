// 评分（element-plus Rate 对照）：整星/半星、悬停预览、阈值配色、自定义文案/图标与键盘调节。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct RateProps {
    float value = 0.f;
    int max = 5;
    bool disabled = false;
    bool allowHalf = false;      // 允许半星（0.5 粒度）
    bool clearable = false;      // 再点一次当前值清零
    bool showText = false;       // 星条右侧显示 texts 文案
    bool showScore = false;      // 星条右侧显示当前分数（与 showText 互斥，showScore 优先）
    const std::vector<std::wstring>* texts = nullptr;  // 按档位取文案，下标 = ceil(value) - 1
    const std::vector<Color>* colors = nullptr;        // 配色数组；thresholdColors=true 时按 lowThreshold/highThreshold 整体分档上色
    std::wstring_view iconName = L"star";              // 选中图标名
    std::wstring_view voidIconName = L"star";          // 未选中图标名
    ControlSize size = ControlSize::Md;
    std::function<void(float)> onChange;
    // ---- 扩展 ----
    int lowThreshold = 2;
    int highThreshold = 4;
    bool thresholdColors = true;                       // true: 沿用 Element Plus 按当前分值阈值整条统一上色；false: 按星下标分别上色
    std::wstring_view scoreTemplate{};                 // 分数模板（用 {value} 占位，如 L"{value} 分"）
    Color voidColor{ 0u };
    Color disabledVoidColor{ 0u };
    std::wstring_view disabledVoidIconName{};
    Color textColor{ 0u };
};

void Rate(const RateProps& props, Modifier m = {});

}  // namespace el::ui
