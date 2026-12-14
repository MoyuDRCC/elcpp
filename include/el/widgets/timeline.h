// Timeline：日志与审批流（element-plus 对照 §5.1 Timeline）。
// 数据驱动：items 按顺序铺条目，竖线与节点自绘，placement 决定内容在轴线哪一侧。
#pragma once

#include "el/core/composer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace el::ui {

// 内容相对轴线的位置
enum class TimelinePlacement : uint8_t { Left, Right };

struct TimelineItem {
    std::wstring timestamp;
    std::wstring content;
    int type = 0;                                   // 0 默认 / 1 primary / 2 success / 3 warning / 4 danger
    Color color{ 0u };                              // alpha > 0 时覆盖 type 推出的节点色
    std::wstring iconName;                          // 非空时节点里画图标
    bool hollow = false;                            // 空心节点
    TimelinePlacement placement = TimelinePlacement::Left;
};

struct TimelineProps {
    const std::vector<TimelineItem>* items = nullptr;
    bool reverse = false;   // 反向展示（最新在上）
};

void Timeline(const TimelineProps& props, Modifier m = {});

}  // namespace el::ui
