// DockSpace 内部视觉结构、拖拽落区解析、弹性回弹与尺寸观测声明（仅 widgets 模块内部使用）。
#pragma once

#include "el/widgets/dock_space.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::ui::detail {

// 浮窗越界释放后的物理弹簧单轴状态（对齐 DSH spring.ts）
struct FloatSpringAxis {
    float position = 0.f;
    float velocity = 0.f;
};

struct FloatDrawnSample {
    double tMs = 0.0;
    float x = 0.f;
    float y = 0.f;
};

struct FloatSettlingState {
    bool active = false;
    dock::PaneId paneId{};
    Rect target{};
    Rect current{};
    double startedMs = 0.0;
    double lastMs = 0.0;
    FloatSpringAxis x{};
    FloatSpringAxis y{};
};

struct DockUiState {
    // 正在拖动的标签
    bool draggingTab = false;
    dock::TabId dragTabId{};
    Point dragStartWin{};
    Point dragCurWin{};
    bool dragActive = false;  // 移动超过 6 DIP 后激活预览
    dock::PaneId hoverTargetPane{};
    dock::DropZone hoverZone = dock::DropZone::None;
    int hoverInsertIndex = -1;
    Rect hoverTargetRect{};   // 目标面板内容/浮窗局部矩形（供覆盖层直接绘制预览，零重组）
    double overlayStartMs = 0.0;
    dock::PaneId lastOverlayPane{};
    dock::DropZone lastOverlayZone = dock::DropZone::None;
    Rect animHintBox{};
    double animHintLastMs = 0.0;

    // 外部 DragSession 拖入与拖出独立 OS 窗口态
    bool externalDragActive = false;
    bool detachToWindow = false;

    // 正在拖动的分栏手柄
    bool draggingHandle = false;
    dock::SplitId handleSplitId{};
    size_t handleChildIdx = 0;
    Orientation handleOrientation = Orientation::Horizontal;
    float handleContainerSpan = 1.f;
    Point handleStartWin{};
    float handleStartWeight = 0.5f;

    // 正在拖动或缩放的浮窗（支持越界橡皮筋阻力 + 物理弹簧回弹）
    bool draggingFloat = false;
    bool resizingFloat = false;
    dock::PaneId activeFloatId{};
    Point floatDragAnchor{};
    Rect floatStartRect{};
    Rect floatLiveRect{};
    std::vector<FloatDrawnSample> floatSamples;
    FloatSettlingState floatSettling{};

    // 主容器最近一次布局矩形（窗口坐标）
    Rect rootAbs{};
    // keepMounted 标签最近一次可见时的真实尺寸（隐藏移出屏幕时保持尺寸稳定）
    std::unordered_map<uint64_t, Size> lastKnownTabSizes;

    // 按窗格记录的标签条横向滚动位置、最近激活标签与上次测得可见条宽（用于溢出滚动、24px 边缘淡出与自动滚入视口）
    std::unordered_map<uint64_t, float> stripScrollX;
    std::unordered_map<uint64_t, uint64_t> lastActiveTabByPane;
    std::unordered_map<uint64_t, float> lastStripBoxWByPane;

    // 重复揭示已显示标签时的 600ms 窗格内/外发光闪烁态
    uint64_t seenFlashSerial = 0;
    dock::PaneId activeFlashPane{};
    double flashStartMs = 0.0;
    bool floatSettlingTickArmed = false;

    // 标签右键菜单状态
    dock::TabId ctxMenuTabId{};
};

struct DockOverlayVisual : VisualBase {
    std::shared_ptr<DockUiState> ui;
    std::shared_ptr<dock::DockModel> model;
    bool horizontalSplitOnly = false;
    bool englishLabels = false;
    float handleThickness = 5.f;
};

struct HandleVisual : VisualBase {
    Orientation orientation = Orientation::Horizontal;
    bool active = false;
    bool flatChrome = false;
    bool islandsMode = false;
};

struct TabChipVisual : VisualBase {
    dock::DockTab tab;
    std::wstring title;
    std::wstring iconName;
    Color iconColor{ 0u };
    Color titleColor{ 0u };
    Color bgTint{ 0u };
    Color paneBg{ 0u };
    std::function<bool(const dock::DockTab&, Canvas&, const Rect&, Color)> renderTabIcon;
    bool active = false;
    bool closable = true;
    bool pinned = false;
    bool dirty = false;
    bool closeHot = false;
    bool flatChrome = false;
    bool ideaTabs = false;
    bool quiet = false;
    bool dragging = false;
};

struct TabSlotVisual : VisualBase {
    bool showDivider = false;
    bool showCaret = false;
};

struct StripScrollOverlayVisual : VisualBase {
    Color fadeBg;
    bool fadeLeft = false;
    bool fadeRight = false;
};

struct AddTabBtnVisual : VisualBase {
    bool dark = false;
};

struct FloatActionBtnVisual : VisualBase {
    bool isClose = false;
    bool dark = false;
};

struct PaneChromeVisual : VisualBase {
    Color paneBg{ 0u };
    bool focused = false;
    bool isFloat = false;
    bool flatChrome = false;
    bool ideaTabs = false;
    bool islandsMode = false;
    float islandRadius = 10.f;
    float tabBarH = 34.f;
    double flashStartMs = 0.0;  // 浮窗 600ms 外发光起始时间戳（>0 时在绘制期实时求值，避免停留在首帧）
};

struct SizeObserverVisual : VisualBase {
    State<Size> measuredSize;
};

void drawDockOverlay(const void* vp, Canvas& c);
void resolveHoverDropZone(const dock::DockModel& model, const Rect& vp, Point localPt,
                          float tabBarH, float handleThick, bool allowSplit, bool horizontalOnly,
                          bool allowFloat, dock::TabId selfTabId, DockUiState& s);
void drawHandle(const void* vp, Canvas& c);
Rect tabCloseRect(const Rect& bounds, bool flatChrome = false);
float estimateFlatTabWidth(const dock::DockTab& tab, bool quiet);
void drawTabChip(const void* vp, Canvas& c);
void drawTabSlot(const void* vp, Canvas& c);
void drawStripScrollOverlay(const void* vp, Canvas& c);
void drawAddTabBtn(const void* vp, Canvas& c);
void drawFloatActionBtn(const void* vp, Canvas& c);
void drawPaneChrome(const void* vp, Canvas& c);
void observeDockHostSize(const void* vp, Canvas&);

// 浮窗边界阻力与物理弹簧求解
Rect clampFloatRectWithInset(const Rect& rect, const Rect& viewport, float topInset, float minW = 220.f,
                             float minH = 140.f);
Rect resistedFloatRect(const Rect& desired, const Rect& legal);
void recordFloatSample(std::vector<FloatDrawnSample>& samples, double nowMs, const Rect& drawn);
Point computeReleaseVelocity(const std::vector<FloatDrawnSample>& samples);
void startFloatSpring(FloatSettlingState& st, dock::PaneId paneId, const Rect& from, const Rect& target,
                      Point releaseVel);
bool stepFloatSpring(FloatSettlingState& st, double nowMs);

inline bool isCancelledPointerUp(const Event& e) {
    return e.windowPos.x < -1e5f || e.windowPos.y < -1e5f;
}

void emitFloatLayerNodes(const DockSpaceProps& props,
                         const std::shared_ptr<dock::DockModel>& model,
                         const std::shared_ptr<DockUiState>& uiPtr,
                         State<uint64_t> uiRevState,
                         const Rect& floatViewport,
                         uint64_t modelSalt,
                         std::function<void(dock::TabId)> closeOneTab);

}  // namespace el::ui::detail
