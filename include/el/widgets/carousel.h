// 轮播（element-plus Carousel 对照）：内容切换、指示器、箭头、自动播放与悬停暂停。
// 内容按 index 由回调发射（等价 items 的 Slot 列表）；切换用 AnimatedFloat 驱动受控滚动偏移。
#pragma once

#include "el/core/composer.h"

#include <cstddef>
#include <functional>

namespace el::ui {

// 指示器：浮在内容里 / 排在内容下方 / 不显示
enum class CarouselIndicator : uint8_t { Inside, Outside, None };
// 箭头：悬停时出现 / 常显 / 不显示
enum class CarouselArrow : uint8_t { Hover, Always, None };
enum class CarouselDirection : uint8_t { Horizontal, Vertical };

struct CarouselProps {
    std::size_t count = 0;                     // 项目数
    std::function<void(std::size_t)> item;     // 第 index 项的内容（与 items 的 Slot 列表等价）
    std::size_t initialIndex = 0;              // 初始项：只在首次挂载生效
    bool autoplay = true;
    int interval = 3000;                       // 自动播放间隔（毫秒）
    CarouselIndicator indicatorPosition = CarouselIndicator::Inside;
    CarouselArrow arrow = CarouselArrow::Hover;
    bool loop = true;                          // 末项之后回到首项
    CarouselDirection direction = CarouselDirection::Horizontal;
    bool pauseOnHover = true;
    float height = 240.f;                      // 内容区高度
    bool disabled = false;
    std::function<void(std::size_t)> onChange;
};

void Carousel(const CarouselProps& props, Modifier m = {});

}  // namespace el::ui
