// 交互事件：命中后以节点本地坐标派发（05 §2）。
#pragma once

#include "el/base.h"

#include <string_view>

namespace el {

struct DragPayload;

enum class DropEffect : uint8_t { None = 0, Copy, Move, Link };

enum class EventType : uint8_t {
    PointerDown, PointerUp, PointerMove, PointerEnter, PointerLeave,
    Wheel, KeyDown, KeyUp, Char, CompositionUpdate, CompositionCommit,
    FocusIn, FocusOut,
    DropFiles,   // 窗口外拖入的文件：files / fileCount 指向本帧有效的路径数组（05 §7）
    FileDragEnter, FileDragOver, FileDragLeave,  // 窗口外文件拖入悬停生命周期（用于全视口 DropOverlay）
    DragEnter, DragOver, DragLeave, Drop, DragEnd  // 进程内跨组件/跨窗拖放生命周期
};

struct Event {
    EventType type = EventType::PointerMove;
    Point pos;         // 相对节点左上角
    Point windowPos;   // 窗口坐标（DIP）
    Rect  bounds;      // 目标节点的绝对矩形（IME 候选窗定位用）
    int button = 0;     // 0 左 1 右 2 中 3 后退(X1) 4 前进(X2)
    float wheel = 0.f;  // 纵向滚轮增量（行，上正下负）
    float wheelX = 0.f; // 横向滚轮增量（行，右正左负；含 WM_MOUSEHWHEEL）
    int vk = 0;
    wchar_t ch = 0;
    bool shift = false, ctrl = false, alt = false, repeat = false;
    const wchar_t* text = nullptr;  // IME 组合串 / 提交串
    int textLength = 0;
    const wchar_t* const* files = nullptr;  // DropFiles：绝对路径数组，只在本次派发期间有效
    int fileCount = 0;
    const DragPayload* drag = nullptr;           // Drag* 事件携带的共享载荷
    DropEffect dropEffect = DropEffect::None;    // DragEnter/DragOver 由接收方写入，DragEnd 回传最终结果
    bool handled = false;

    void stop() { handled = true; }
    // 判定事件点是否落在当前节点局部矩形内（兼容缩放/平移/旋转变换）
    bool insideBounds() const {
        return pos.x >= 0.f && pos.y >= 0.f && pos.x < bounds.w && pos.y < bounds.h;
    }
    // 将已逆变换的局部坐标还原为与 bounds / VisualBase::bounds 同坐标系的布局坐标（兼容 DockSpace 等 translate/scale 祖先）
    Point layoutPos() const noexcept {
        return Point{ bounds.x + pos.x, bounds.y + pos.y };
    }
    // 统一读取 Char 事件的完整字符文本（支持单码元 ch 与 Windows 合并后的 UTF-16 代理对 text）
    std::wstring_view charText(wchar_t& scratch) const {
        if (text != nullptr && textLength > 0) {
            return std::wstring_view(text, static_cast<size_t>(textLength));
        }
        if (ch != 0) {
            scratch = ch;
            return std::wstring_view(&scratch, 1);
        }
        return {};
    }
};

namespace Key {
inline constexpr int kTab = 9;
inline constexpr int kEnter = 13;
inline constexpr int kShift = 0x10, kCtrl = 0x11, kAlt = 0x12;
inline constexpr int kEscape = 27;
inline constexpr int kSpace = 32;
inline constexpr int kBack = 8;
inline constexpr int kDelete = 46;
inline constexpr int kLeft = 37, kUp = 38, kRight = 39, kDown = 40;
inline constexpr int kHome = 36, kEnd = 35;
inline constexpr int kPageUp = 33, kPageDown = 34;
inline constexpr int kInsert = 45;
inline constexpr int k0 = '0', k1 = '1', k2 = '2', k3 = '3', k4 = '4';
inline constexpr int k5 = '5', k6 = '6', k7 = '7', k8 = '8', k9 = '9';
inline constexpr int kA = 65, kB = 66, kC = 67, kD = 68, kE = 69, kF = 70, kG = 71;
inline constexpr int kH = 72, kI = 73, kJ = 74, kK = 75, kL = 76, kM = 77, kN = 78;
inline constexpr int kO = 79, kP = 80, kQ = 81, kR = 82, kS = 83, kT = 84, kU = 85;
inline constexpr int kV = 86, kW = 87, kX = 88, kY = 89, kZ = 90;
inline constexpr int kLSuper = 0x5B, kRSuper = 0x5C;
inline constexpr int kF1 = 0x70, kF2 = 0x71, kF3 = 0x72, kF4 = 0x73, kF5 = 0x74, kF6 = 0x75;
inline constexpr int kF7 = 0x76, kF8 = 0x77, kF9 = 0x78, kF10 = 0x79, kF11 = 0x7A, kF12 = 0x7B;
inline constexpr int kLShift = 0xA0, kRShift = 0xA1, kLCtrl = 0xA2, kRCtrl = 0xA3, kLAlt = 0xA4, kRAlt = 0xA5;
inline constexpr int kOemSemicolon = 0xBA, kPlus = 0xBB, kOemComma = 0xBC, kMinus = 0xBD;
inline constexpr int kOemPeriod = 0xBE, kOemSlash = 0xBF, kOemBacktick = 0xC0;
inline constexpr int kOemLBracket = 0xDB, kOemBackslash = 0xDC, kOemRBracket = 0xDD, kOemQuote = 0xDE;
}  // namespace Key

}  // namespace el