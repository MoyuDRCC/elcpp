// Descriptions / DescriptionsItem：详情页信息栅格（element-plus 对照 §5.1 Descriptions）。
// 数据驱动：Descriptions 按 items 铺单元格（column / span / rowspan），也可单独组合 DescriptionsItem。
// rowspan 只做纵向占位（内容留在起始行，后续行留空位）：布局系统没有跨行单元格。
#pragma once

#include "el/core/composer.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

enum class DescriptionsAlign : uint8_t { Left, Center, Right };

struct DescriptionItem {
    std::wstring label;
    std::wstring value;
    int span = 1;              // 占几列
    int rowspan = 1;           // 纵向占几行
    float labelWidth = -1.f;   // <0 表示取 Props::labelWidth 或按最宽标签推导
    DescriptionsAlign align = DescriptionsAlign::Left;
};

struct DescriptionsProps {
    const std::vector<DescriptionItem>* items = nullptr;
    int column = 3;                                   // 每行几列（列 = 标签 + 值一组）
    bool border = false;                              // 画单元格线
    Orientation direction = Orientation::Horizontal;  // 水平：标签在值左侧；垂直：标签在值上方
    std::wstring_view title;
    Slot extra;                                       // 标题右侧操作区
    float labelWidth = -1.f;                          // 标签列宽，<0 按最宽标签推导
    std::function<void(size_t)> render;               // 非空时该项内容交给调用方（参数是 items 下标）
};

void Descriptions(const DescriptionsProps& props, Modifier m = {});

struct DescriptionsItemProps {
    std::wstring_view label;
    std::wstring_view value;
    int span = 1;
    bool border = false;
    Orientation direction = Orientation::Horizontal;
    float labelWidth = -1.f;   // <0 时按标签自身宽度推导
    DescriptionsAlign align = DescriptionsAlign::Left;
};

void DescriptionsItem(const DescriptionsItemProps& props, Modifier m = {}, Slot content = {});

}  // namespace el::ui
