// 颜色选择与独立面板（element-plus ColorPicker / ColorPickerPanel 对照）：
// SV 色板 + 色相条 + alpha 条 + 格式输入（HEX / RGB / HSV / HSL）+ 预定义色 + 确认/清空。
#pragma once

#include "el/base.h"
#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// 输入框文本格式：十六进制 / rgb(...) / hsv(...) / hsl(...)
enum class ColorFormat : uint8_t { Hex, Rgb, Hsv, Hsl };

struct Hsv {
    float h = 0.f;   // 0..360
    float s = 0.f;   // 0..1
    float v = 0.f;   // 0..1
};

struct Hsl {
    float h = 0.f;   // 0..360
    float s = 0.f;   // 0..1
    float l = 0.f;   // 0..1
};

struct Rgb {
    int r = 0;
    int g = 0;
    int b = 0;
    float a = 1.f;   // 0..1
};

Hsv rgbToHsv(Color color);
Color hsvToColor(Hsv hsv, float alpha = 1.f);
Hsl rgbToHsl(Color color);
Color hslToColor(Hsl hsl, float alpha = 1.f);
Rgb colorToRgb(Color color);
Color rgbToColor(Rgb rgb);
std::wstring colorToHex(Color color, bool withAlpha = false);   // "#RRGGBB" / "#RRGGBBAA"
bool hexToColor(std::wstring_view text, Color* out);            // 接受 "#RGB" / "#RGBA" / "#RRGGBB" / "#RRGGBBAA"

struct ColorPickerProps {
    Color value{ 0xFF4A6682u };
    bool showAlpha = false;
    ColorFormat colorFormat = ColorFormat::Hex;
    const std::vector<Color>* predefine = nullptr;   // 预定义色块
    bool disabled = false;
    bool clearable = false;                          // 清空按钮（回传 0x00000000u）
    float panelWidth = 240.f;
    std::function<void(Color)> onChange;
    std::function<void(bool)> onActiveChange;        // 面板开合
    ControlSize size = ControlSize::Md;              // Sm / Md / Lg（遵循 FormItemStatus）
    bool confirm = false;                            // 确认模式：面板操作只预览，点确定才提交 onChange
    std::function<void(Color)> onActiveChangeColor;  // 面板内实时预览色变化回调
};

// 独立颜色选择面板（对应 Element Plus ColorPickerPanel）：可直接嵌入页面或自定义容器，无触发器与浮层
struct ColorPickerPanelProps {
    Color value{ 0xFF4A6682u };
    bool showAlpha = false;
    ColorFormat colorFormat = ColorFormat::Hex;
    const std::vector<Color>* predefine = nullptr;
    bool disabled = false;
    bool clearable = false;
    bool border = true;
    float panelWidth = 260.f;
    ControlSize size = ControlSize::Md;
    std::function<void(Color)> onChange;
    std::function<void(Color)> onActiveChange;
};

void ColorPicker(const ColorPickerProps& props, Modifier m = {});
void ColorPickerPanel(const ColorPickerPanelProps& props, Modifier m = {});

}  // namespace el::ui
