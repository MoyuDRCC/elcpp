// Avatar / AvatarGroup：用户头像与成员堆叠（element-plus 对照 §5.1 Avatar）。
// 图片优先取 handle，其次 src；两者都不可用时回退图标或文字。
// 画布只有轴对齐裁剪：圆形头像的图片画在内接正方形里，圆外区域是头像底色。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/image.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

enum class AvatarShape : uint8_t { Circle, Square };

struct AvatarProps {
    std::wstring_view src;      // 本地图片路径
    ImageHandle handle{};       // 内存位图，优先于 src
    std::wstring_view iconName; // 兜底图标，空则用内置 user
    std::wstring_view text;     // 兜底文字（姓名首字等）
    float size = 32.f;
    AvatarShape shape = AvatarShape::Circle;
    ImageFit fit = ImageFit::Cover;
    Color ring{ 0u };           // alpha > 0 时在边缘画一圈描边（AvatarGroup 用它隔开重叠头像）
    std::function<void()> onError;
};

void Avatar(const AvatarProps& props, Modifier m = {});

struct AvatarItem {
    std::wstring src;
    ImageHandle handle{};
    std::wstring iconName;
    std::wstring text;
};

struct AvatarGroupProps {
    const std::vector<AvatarItem>* items = nullptr;
    int max = 0;                                   // >0 且成员超出时折叠成 +N
    float size = 32.f;
    AvatarShape shape = AvatarShape::Circle;
    float overlap = 0.3f;                          // 相邻头像的重叠比例（相对 size）
    std::function<void()> onOverflow;              // 点 +N 时触发
};

void AvatarGroup(const AvatarGroupProps& props, Modifier m = {});

}  // namespace el::ui
