// 外壳几何常量：三栏宽度与两条状态栏高度，一律以 DIP 计。
#pragma once

namespace demo {

inline constexpr float kActivityRailWidth = 48.f;   // 一级功能轨
inline constexpr float kDrawerWidth = 224.f;        // 二级上下文侧栏
inline constexpr float kTitleBarHeight = 44.f;      // 融合标题栏
inline constexpr float kStatusBarHeight = 28.f;     // 底部状态栏
inline constexpr float kInspectorWidth = 292.f;     // 服务总览右侧检查器

}  // namespace demo
