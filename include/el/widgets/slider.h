// 滑块（17 §10）：拖动/点击跳转、双端范围、键盘步进、可选数值输入、刻度标注与浮层值提示。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <vector>

namespace el::ui {

// 值提示形态：None 不显示；Hover 悬停 / 拖动 / 聚焦时浮层显示；Always 常显
enum class SliderTooltip : uint8_t { None, Hover, Always };

// 刻度：value 处画刻度点，label 非空时在轨道外侧标注（可点击快速跳值）
struct SliderMark {
    float value = 0.f;
    std::wstring label;
};

struct SliderProps {
    float value = 0.f;
    float min = 0.f;
    float max = 100.f;
    float step = 1.f;      // <= 0 表示连续取值
    bool range = false;
    float valueEnd = 0.f;  // range 模式的第二个值
    bool disabled = false;
    std::function<void(float, float)> onChange;
    bool showInput = false;  // 非垂直且非范围模式时右侧显示数值输入框

    // ---- 扩展增强 ----
    const std::vector<SliderMark>* marks = nullptr;    // 刻度点与标注（非空即绘制）
    bool vertical = false;                             // 垂直滑条：高度由父容器 / height 决定
    bool showStops = false;                            // 在每个 step 处画步进点
    SliderTooltip tooltip = SliderTooltip::None;       // 值提示形态，默认不显示（保持既有视觉）
    std::function<std::wstring(float)> formatTooltip;  // 提示文本，缺省按数值格式化
    bool showInputControls = false;                    // 数值输入框两侧的 -/+ 步进按钮（需 showInput）
    ControlSize size = ControlSize::Md;                // 尺寸档（关联轨道/滑块与配套输入框）
    bool restrictToMarks = false;                      // 仅允许落在已定义的 marks 刻度上（等价 step="mark"）
    std::function<void(float, float)> onChangeEnd;     // 松手 / 按键 / 输入提交后的最终确认回调
};

void Slider(const SliderProps& props, Modifier m = {});

}  // namespace el::ui
