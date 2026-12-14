// 图片：等比适应、懒加载占位、失败兜底与大图预览（等价 el-image / el-image-viewer）。
#pragma once

#include "el/core/composer.h"
#include "el/gfx/image.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

enum class ImageFit : uint8_t { Fill, Contain, Cover, None, ScaleDown };

struct ImageProps {
    std::wstring_view src;                 // 本地路径（PNG / JPEG / BMP / GIF 首帧）
    // 内存位图句柄（EX-2）：非空时优先于 src，尺寸取句柄，不走路径解码与懒加载。
    // 句柄由调用方创建与释放（ImageStore::create / createRgba / release）
    ImageHandle handle;
    ImageFit fit = ImageFit::Fill;
    bool lazy = false;                     // 进入可视区域后才解码
    std::wstring_view errorText = L"加载失败";
    std::wstring_view alt{};               // 无障碍替代文本：作为语义树名称
    Slot placeholder{};                    // 未就绪占位：非空时替代内置的 image 图标
    Slot errorSlot{};                      // 加载失败兜底：非空时替代内置图标与 errorText

    // 预览：previewList 非空时点击图片打开查看器
    const std::vector<std::wstring>* previewList = nullptr;
    size_t initialIndex = 0;
    bool hideOnClickModal = false;         // 点击遮罩关闭
    bool closeOnPressEscape = true;
    bool showProgress = true;              // 多图时显示 "当前 / 总数"
    bool infinite = true;                  // 首尾循环切换；false 时到边界停住
    bool showZoomTools = true;             // 查看器工具栏：缩放组（缩小 / 放大 / 1:1）
    bool showRotateTools = true;           // 查看器工具栏：旋转组（左转 / 右转）
    bool showSwitch = true;                // 查看器左右切换按钮
    float zoomRate = 1.2f;                 // 每档缩放倍率
    float minScale = 0.2f;
    float maxScale = 7.f;

    std::function<void()> onLoad;
    std::function<void()> onError;
    std::function<void()> onPreviewShow;
    std::function<void()> onPreviewClose;

    // 静态 SVG 矢量渲染 / 多帧 GIF / 内联交互缩放平移（M7）
    std::string_view svgContent{};         // 内联 UTF-8 静态 SVG XML（非空时直接矢量绘制，零光栅化失真）
    Color svgCurrentColor{ 0u };           // alpha>0 时作为 SVG currentColor；否则跟随主题主文本色
    bool animatedGif = true;               // 本地 .gif 为多帧时自动按帧延迟播放（单帧零 CPU 开销）
    bool interactive = false;              // 允许在容器内直接滚轮缩放、左键拖拽平移、双击复位 100%
};

void Image(const ImageProps& props, Modifier m = {});

// 独立图片查看器：遮罩 + 缩放 / 旋转 / 切换 / 进度
struct ImageViewerProps {
    const std::vector<std::wstring>* urls = nullptr;
    size_t initialIndex = 0;
    bool open = false;
    bool hideOnClickModal = false;
    bool closeOnPressEscape = true;
    bool showProgress = true;
    bool infinite = true;                  // 首尾循环切换
    bool showZoomTools = true;             // 工具栏缩放组
    bool showRotateTools = true;           // 工具栏旋转组
    bool showSwitch = true;                // 左右切换按钮
    float zoomRate = 1.2f;
    float minScale = 0.2f;
    float maxScale = 7.f;
    std::function<void(size_t)> onSwitch;
    std::function<void()> onClose;
};

void ImageViewer(const ImageViewerProps& props);

}  // namespace el::ui
