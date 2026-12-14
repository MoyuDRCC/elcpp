// Steps / Step：向导与流程进度条（element-plus 对照 §5.1 Steps）。
// 数据驱动：Steps 按 items 顺序铺步骤，Step 可单独使用来自定义组合。
#pragma once

#include "el/core/composer.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// 步骤状态：未开始 / 进行中 / 已完成 / 出错
enum class StepStatus : uint8_t { Wait, Process, Finish, Error };

struct StepItem {
    std::wstring title;
    std::wstring description;
    std::wstring iconName;             // 非空时替代序号或状态图标
    std::optional<StepStatus> status;  // 未设置时按 active / processStatus / finishStatus 推导
};

struct StepsProps {
    const std::vector<StepItem>* items = nullptr;
    int active = 0;
    StepStatus processStatus = StepStatus::Process;  // active 那一步显示的状态
    StepStatus finishStatus = StepStatus::Finish;    // active 之前的步骤显示的状态
    Orientation direction = Orientation::Horizontal;
    bool simple = false;      // 一行模式：只留图标与标题
    bool alignCenter = false; // 水平模式下图标与文案居中
    std::function<void(int)> onChange;  // 非空时步骤可点，点击回报序号
};

void Steps(const StepsProps& props, Modifier m = {});

// 单个步骤：Steps 内部按项调用，也可单独组合（此时 index / count 描述它在整条里的位置）
struct StepProps {
    std::wstring_view title;
    std::wstring_view description;
    std::wstring_view iconName;
    StepStatus status = StepStatus::Wait;
    int index = 0;
    int count = 1;
    bool current = false;   // 当前步骤（语义树里的选中项）
    Orientation direction = Orientation::Horizontal;
    bool simple = false;
    bool alignCenter = false;
    std::function<void()> onClick;
};

void Step(const StepProps& props, Modifier m = {});

}  // namespace el::ui
