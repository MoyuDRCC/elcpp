// Modifier：扁平 POD + 位掩码（D15）。零分配、可 O(1) 比较脏阶段。
// 生效顺序固定：margin → size → padding → background/border/radius → 交互 → 语义（01 §7）。
// 注意：字段用短名（pad/mar/corner/bg），避免与链式方法同名。
#pragma once

#include "el/base.h"
#include "el/core/semantics.h"

#include <string_view>

namespace el {

// 哪些字段有效
enum ModBit : uint32_t {
    kModMargin = 1u << 0,
    kModPadding = 1u << 1,
    kModWidth = 1u << 2,
    kModHeight = 1u << 3,
    kModMinWidth = 1u << 4,
    kModMinHeight = 1u << 5,
    kModMaxWidth = 1u << 6,
    kModMaxHeight = 1u << 7,
    kModGrow = 1u << 8,
    kModShrink = 1u << 9,
    kModBackground = 1u << 10,
    kModBorder = 1u << 11,
    kModRadius = 1u << 12,
    kModAlign = 1u << 13,
    kModJustify = 1u << 14,
    kModGap = 1u << 15,
    kModWrap = 1u << 16,
    kModCursor = 1u << 17,
    kModHitSlop = 1u << 18,
    kModOpacity = 1u << 19,
    kModTransform = 1u << 20,
    kModClip = 1u << 21,
    kModFillWidth = 1u << 22,
    kModFillHeight = 1u << 23,
    kModA11yRole = 1u << 24,
    kModA11yName = 1u << 25,
};

// 影响布局的位：尺寸类差异才标脏布局，颜色/绘制变换类只标脏绘制
inline constexpr uint32_t kLayoutBits = kModMargin | kModPadding | kModWidth | kModHeight |
                                        kModMinWidth | kModMinHeight | kModMaxWidth | kModMaxHeight |
                                        kModGrow | kModShrink | kModAlign | kModJustify | kModGap | kModWrap |
                                        kModFillWidth | kModFillHeight;
inline constexpr uint32_t kPaintBits =
    kModBackground | kModBorder | kModRadius | kModOpacity | kModTransform | kModClip;

struct Modifier {
    uint32_t set = 0;

    Edges mar{};        // margin
    Edges pad{};        // padding
    float width = -1.f;
    float height = -1.f;
    float minWidth = -1.f;
    float minHeight = -1.f;
    float maxWidth = -1.f;
    float maxHeight = -1.f;
    float grow = 0.f;
    float shrink = 1.f;
    float gap = 0.f;
    float corner = 0.f;  // radius
    float borderWidth = 1.f;
    float hitSlop = 0.f;
    float opacityValue = 1.f;   // 整棵子树合成透明度（0..1），只标脏 Paint
    Point translateOffset{};    // 绘制期平移（DIP），不触发布局
    float scaleFactor = 1.f;    // 绘制期水平缩放（默认与 scaleFactorY 一致），不触发布局
    float scaleFactorY = 1.f;   // 绘制期垂直缩放，不触发布局
    float rotationDeg = 0.f;    // 绘制期旋转角度（顺时针，度），不触发布局
    float originX = 0.5f;       // 变换原点归一化 X（0..1，默认中心 0.5）
    float originY = 0.5f;       // 变换原点归一化 Y（0..1，默认中心 0.5）
    Color bg{};
    Color borderColor{};
    Align align = Align::Start;
    Justify justify = Justify::Start;
    bool wrap = false;
    bool clipToBounds = false;  // 开启后按圆角/矩形裁剪子树
    CursorShape cursor = CursorShape::Arrow;
    // 语义补齐（19 §2）：自绘节点（PaintBox、列表行）没有自己的语义，靠这两个字段进无障碍树
    Role a11yRole = Role::Group;
    std::wstring_view a11yName{};

    // ---- 链式 API（编译器内联成同一次写入，不产生对象链） ----
    Modifier& padding(float all) { set |= kModPadding; pad = Edges(all); return *this; }
    Modifier& padding(float h, float v) { set |= kModPadding; pad = Edges(h, v); return *this; }
    Modifier& padding(float l, float t, float r, float b) { set |= kModPadding; pad = Edges(l, t, r, b); return *this; }
    Modifier& padding(const Edges& e) { set |= kModPadding; pad = e; return *this; }
    Modifier& margin(float all) { set |= kModMargin; mar = Edges(all); return *this; }
    Modifier& margin(const Edges& e) { set |= kModMargin; mar = e; return *this; }
    Modifier& size(float w, float h) { set |= kModWidth | kModHeight; width = w; height = h; return *this; }
    Modifier& fixedWidth(float w) { set |= kModWidth; width = w; return *this; }
    Modifier& fixedHeight(float h) { set |= kModHeight; height = h; return *this; }
    Modifier& minSize(float w, float h) { set |= kModMinWidth | kModMinHeight; minWidth = w; minHeight = h; return *this; }
    Modifier& maxSize(float w, float h) { set |= kModMaxWidth | kModMaxHeight; maxWidth = w; maxHeight = h; return *this; }
    Modifier& growWeight(float g) { set |= kModGrow; grow = g; return *this; }
    Modifier& background(Color c) { set |= kModBackground; bg = c; return *this; }
    Modifier& border(Color c, float w = 1.f) { set |= kModBorder; borderColor = c; borderWidth = w; return *this; }
    Modifier& radius(float r) { set |= kModRadius; corner = r; return *this; }
    Modifier& gapSize(float g) { set |= kModGap; gap = g; return *this; }
    Modifier& alignItems(Align a) { set |= kModAlign; align = a; return *this; }
    Modifier& justifyContent(Justify j) { set |= kModJustify; justify = j; return *this; }
    Modifier& wrapItems(bool w) { set |= kModWrap; wrap = w; return *this; }
    Modifier& cursorShape(CursorShape c) { set |= kModCursor; cursor = c; return *this; }
    Modifier& hitSlopSize(float s) { set |= kModHitSlop; hitSlop = s; return *this; }
    Modifier& opacity(float a) { set |= kModOpacity; opacityValue = std::clamp(a, 0.f, 1.f); return *this; }
    Modifier& translate(float dx, float dy) { set |= kModTransform; translateOffset = { dx, dy }; return *this; }
    Modifier& scale(float s) { set |= kModTransform; scaleFactor = s; scaleFactorY = s; return *this; }
    Modifier& scale(float sx, float sy) { set |= kModTransform; scaleFactor = sx; scaleFactorY = sy; return *this; }
    Modifier& rotate(float degrees) { set |= kModTransform; rotationDeg = degrees; return *this; }
    Modifier& transformOrigin(float ox, float oy) {
        set |= kModTransform;
        originX = std::clamp(ox, 0.f, 1.f);
        originY = std::clamp(oy, 0.f, 1.f);
        return *this;
    }
    Modifier& clipContent(bool on = true) { set |= kModClip; clipToBounds = on; return *this; }
    // 撑满父容器：Row 的交叉轴是高度、Column 的交叉轴是宽度；主轴方向等价增长权重 1（02 §3）
    Modifier& fillMaxWidth() { set |= kModFillWidth; return *this; }
    Modifier& fillMaxHeight() { set |= kModFillHeight; return *this; }
    Modifier& fillMaxSize() { set |= kModFillWidth | kModFillHeight; return *this; }
    // 无障碍：给自绘/容器节点补名称与角色，只影响语义树，不影响布局与绘制
    Modifier& accessibleName(std::wstring_view name) { set |= kModA11yName; a11yName = name; return *this; }
    Modifier& accessibleRole(Role role) { set |= kModA11yRole; a11yRole = role; return *this; }

    bool sameLayout(const Modifier& o) const;
    bool samePaint(const Modifier& o) const;
};

// 取有效值（未设置时用默认）
inline float modWidthOr(const Modifier& m, float fallback) { return (m.set & kModWidth) ? m.width : fallback; }
inline float modHeightOr(const Modifier& m, float fallback) { return (m.set & kModHeight) ? m.height : fallback; }

}  // namespace el
