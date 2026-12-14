// 分栏：主从布局 / IDE 式可拖分栏（对应 element-plus 的 Splitter / SplitterPanel）。
// 尺寸以像素记，0 表示自动（参与剩余空间均分）；拖动改相邻两栏，双击分隔条折叠 / 恢复。
// 建议至少留一栏自动：全部写死像素时容器剩余空间不会被占用。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <vector>

namespace el::ui {

struct SplitterPanelProps {
    float size = 0.f;            // 初始像素尺寸；<=0 表示自动（参与剩余空间均分）
    float min = 0.f;             // 最小尺寸（像素），0 不限制
    float max = 0.f;             // 最大尺寸（像素），0 不限制
    bool collapsible = false;    // 双击相邻分隔条可折叠 / 恢复；折叠会卸载内容
    float fraction = 0.f;        // 比例模式下的初始权重（<=0 则自动均分）
};

struct SplitterProps {
    Orientation direction = Orientation::Horizontal;  // Horizontal：左右分栏；Vertical：上下分栏
    const std::vector<float>* sizes = nullptr;        // 非空即受控：每栏像素尺寸，<=0 表示自动
    std::function<void(const std::vector<float>&)> onResize;     // 拖动过程中
    std::function<void(const std::vector<float>&)> onResizeEnd;  // 松手（也含双击折叠后）
    float barSize = -1.f;                             // 分隔条粗细，<0 取 6
    bool proportional = false;                        // true 时按归一化比例分配主轴空间，容器缩放时保持比例
    const std::vector<float>* fractions = nullptr;    // 非空即受控比例（开启比例模式）
    std::function<void(const std::vector<float>&)> onFractionResize;     // 比例模式拖动过程中回调归一化权重
    std::function<void(const std::vector<float>&)> onFractionResizeEnd;  // 比例模式松手（或双击折叠后）回调归一化权重
};

// panels 里按顺序调用 SplitterPanel；分隔条由分栏自己发射在相邻两栏之间
void Splitter(const SplitterProps& props, Slot panels, Modifier m = {});
void SplitterPanel(const SplitterPanelProps& props, Slot content = {});

}  // namespace el::ui
