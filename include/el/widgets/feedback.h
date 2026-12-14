// 反馈展示组件：Alert（警告横幅）与 Progress（线形 / 环形 / 仪表盘进度条）。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string_view>

namespace el::ui {

// ---- Alert ----
enum class AlertType : uint8_t { Info, Success, Warning, Error, Primary };
enum class AlertEffect : uint8_t { Light, Dark };

struct AlertProps {
    std::wstring_view title;
    std::wstring_view description{};
    AlertType type = AlertType::Info;
    AlertEffect effect = AlertEffect::Light;
    bool showIcon = true;
    bool closable = false;
    std::wstring_view closeText{};     // 非空时以文本按钮替代叉号图标
    std::wstring_view closeIcon{};     // 非空时覆盖关闭图标的图标名
    bool center = false;
    Slot icon{};                       // 图标插槽：非空时替代类型图标
    Slot titleContent{};               // 标题插槽：非空时替代 title 文本
    Slot descriptionContent{};         // 描述插槽：非空时替代 description 文本
    std::function<void()> onClose;
    bool autoDismiss = false;          // 点关闭后内置淡出隐藏（未传 onClose 时 closable 默认自管理隐藏）
};

void Alert(const AlertProps& props, Modifier m = {});
// 受控版本：open 切为 false 时播放平滑淡出后再卸载
void Alert(const AlertProps& props, bool open, Modifier m = {});

// ---- Progress ----
enum class ProgressType : uint8_t { Line, Circle, Dashboard };
enum class ProgressStatus : uint8_t { Normal, Success, Warning, Exception };
// 线帽：Round 圆头（默认）/ Butt 平头；后端描边没有线帽参数，圆头由端点补圆补齐
enum class ProgressLinecap : uint8_t { Round, Butt };

// 分段着色表项：color 覆盖到 offset 为止（0..100），表按 offset 升序给出
struct ProgressColorStop {
    float offset = 100.f;
    Color color{};
};

struct ProgressProps {
    float percentage = 0.f;            // 0..100
    ProgressType type = ProgressType::Line;
    ProgressStatus status = ProgressStatus::Normal;
    float strokeWidth = -1.f;          // <0 自动取默认粗细（Line 默认 6 / textInside 默认 18，环默认 6）
    float width = 108.f;               // Circle / Dashboard 的直径
    bool showText = true;
    bool textInside = false;           // 仅 Line 有效：百分比嵌进进度条内部
    bool striped = false;              // 线形条纹
    bool stripedFlow = true;           // 条纹是否流动（需 striped）
    bool indeterminate = false;        // 不定进度动画（仅 Line）
    ProgressLinecap linecap = ProgressLinecap::Round;
    Color color{ 0u };                 // alpha > 0 时覆盖状态主色（0 表示未设置）
    Color color2{ 0u };                // alpha > 0 时与 color 组成双色渐变
    const ProgressColorStop* colorStops = nullptr;  // 分段着色：非空时覆盖 color / color2
    uint16_t colorStopCount = 0;
    float successPercentage = -1.f;    // >= 0 时 0..该值 的进度改用成功色（已确认完成的部分）
    std::wstring_view format{};        // 非空时自定义显示文案（替代百分比）
};

void Progress(const ProgressProps& props, Modifier m = {});

// ---- Result 结果页 ----
// 状态决定默认图标与语义色；title / subTitle / extra / content 对应 el-result 的四段
enum class ResultStatus : uint8_t { Info, Success, Warning, Error, Forbidden, NotFound, ServerError };

struct ResultProps {
    ResultStatus status = ResultStatus::Info;
    std::wstring_view title;
    std::wstring_view subTitle{};
    std::wstring_view iconName{};     // 非空时覆盖状态默认图标
    float iconSize = 56.f;
    bool compact = false;             // 紧凑：图标与间距收紧，用于卡片内嵌
    Slot icon{};                      // 自定义图标内容：非空时替代状态图标，仍保留圆形底与语义色
};

void Result(const ResultProps& props, Modifier m = {}, Slot extra = {}, Slot content = {});

}  // namespace el::ui
