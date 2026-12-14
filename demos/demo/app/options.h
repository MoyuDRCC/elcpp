// 命令行选项：启动模式、主题、诊断开关。
#pragma once

#include "el/ui.h"
#include <string>
#include <vector>

namespace demo {

struct Options {
    int startMode = 1;          // 1 组件规范（默认首页）, 0 工作台, 2 布局基准
    bool light = false;         // --light：亮色启动（运行期仍可一键切换）
    bool stats = true;          // 帧统计浮层（默认开，--no-stats 关闭）
    bool budget = false;        // --budget：采样稳态内存后自动退出
    int targetFps = 0;          // --fps <n>：帧率上限；默认 0（跟随当前屏幕刷新率，正值最高亦不超过当前屏幕刷新率）
    std::string themePath;      // --theme <file>：外部主题文件（热重载）
    std::string startSection;   // --section <id>：组件规范初始跳转节 id
    int startBench = 0;         // --bench <idx>：布局基准初始页下标
    el::GraphicsBackend backend = el::GraphicsBackend::Default;  // --backend d2d|d2d-soft|cairo|vulkan|auto
    // --tray-backend sni|xembed：Linux 上强制托盘后端（开发自绘 XEmbed 托盘时用；默认按宿主自动选）
    std::string trayBackend;
    // --screenshot <path.png>：渲染稳定后通过离屏表面导出 PNG 并退出（配合 --scroll <px> 可截长页下半区）
    std::string screenshotPath;
    float initialScroll = 0.f;
};

Options ParseOptions(int argc, char** argv);
std::vector<std::string> BuildRelaunchArgs(const Options& opt);

// 把工作目录固定到 exe 所在目录：images/ 等随产物复制的资源与启动位置无关
void AnchorWorkingDirectory();

// 稳态内存采样：输出 key=value，供 tools/budget/run.ps1 解析
void PrintBudget();

// 运行环境标记（如 "Direct2D · 硬件加速" / "D2D · WIC 软件" / "Vulkan · 硬件加速"）：外壳状态栏与工作台示例文案共用
void SetRuntimeBackendName(const char* name);
el::GraphicsBackend RuntimeBackend();
std::wstring RuntimeBackendLabel();
bool RelaunchWithOptions(const Options& opt);

}  // namespace demo
