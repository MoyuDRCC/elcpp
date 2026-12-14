// 表格视觉层：单元格 / 数据行 / 浮层面板的 Visual 与绘制，以及视口回写探针。
// 这里只画：不做布局计算、不发射节点、不处理事件（布局在 table_layout，发射与交互在 table.cpp）。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/table.h"
#include "shadow.h"

namespace el::ui::table_visual {

// 树形展开箭头占位：绘制与命中判定共用同一尺寸
inline constexpr float kArrowBox = 20.f;
// 溢出提示最大宽
inline constexpr float kTipMaxWidth = 320.f;

// 视口回写探针：测量阶段拿不到可用宽高，列宽与虚拟窗口按"上一帧视口"计算，尺寸变化时补一次重组
struct ProbeVisual : VisualBase {
    State<float> width;   // 无效句柄表示该轴不回写
    State<float> height;
    Color borderColor{ 0u };
    bool borderTop = false;
    bool borderLeft = false;
    bool borderRight = false;
    bool borderBottom = false;
};

inline std::shared_ptr<ProbeVisual> makeProbe(State<float> width, State<float> height) {
    auto probe = std::make_shared<ProbeVisual>();
    probe->width = width;
    probe->height = height;
    return probe;
}

inline void drawProbe(const void* raw, Canvas&) {
    const auto& visual = *static_cast<const ProbeVisual*>(raw);
    bool changed = false;
    if (visual.width.valid() && std::fabs(visual.width.peek() - visual.bounds.w) > 0.5f) {
        visual.width.set(visual.bounds.w);
        changed = true;
    }
    if (visual.height.valid() && std::fabs(visual.height.peek() - visual.bounds.h) > 0.5f) {
        visual.height.set(visual.bounds.h);
        changed = true;
    }
    if (changed) window().requestFrame();
}

inline void drawProbeBorder(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const ProbeVisual*>(raw);
    if (v.borderColor.a() == 0) return;
    if (v.borderTop) canvas.fillRect(Rect{ v.bounds.x, v.bounds.y, v.bounds.w, 1.f }, v.borderColor);
    if (v.borderLeft) canvas.fillRect(Rect{ v.bounds.x, v.bounds.y, 1.f, v.bounds.h }, v.borderColor);
    if (v.borderRight) canvas.fillRect(Rect{ v.bounds.right() - 1.f, v.bounds.y, 1.f, v.bounds.h }, v.borderColor);
    if (v.borderBottom) canvas.fillRect(Rect{ v.bounds.x, v.bounds.bottom() - 1.f, v.bounds.w, 1.f }, v.borderColor);
}

// 网格线框覆盖层：画在单元格/容器最上层，确保背景与自定义子组件不盖住 1px 线框
struct GridBorderVisual : VisualBase {
    Color color{ 0u };
    Color bg{ 0u };
    bool top = false;
    bool left = false;
    bool right = false;
    bool bottom = false;
    float maxHeight = -1.f;  // >=0 时左右边线仅覆盖实际内容高度
};

inline void drawGridBg(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const GridBorderVisual*>(raw);
    if (v.bg.a() > 0) canvas.fillRect(v.bounds, v.bg);
}

inline void drawGridBorder(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const GridBorderVisual*>(raw);
    if (v.color.a() == 0) return;
    const float h = v.maxHeight >= 0.f ? std::min(v.bounds.h, v.maxHeight) : v.bounds.h;
    if (v.top) canvas.fillRect(Rect{ v.bounds.x, v.bounds.y, v.bounds.w, 1.f }, v.color);
    if (v.left && h > 0.f) canvas.fillRect(Rect{ v.bounds.x, v.bounds.y, 1.f, h }, v.color);
    if (v.right && h > 0.f) canvas.fillRect(Rect{ v.bounds.right() - 1.f, v.bounds.y, 1.f, h }, v.color);
    if (v.bottom) canvas.fillRect(Rect{ v.bounds.x, v.bounds.bottom() - 1.f, v.bounds.w, 1.f }, v.color);
}

// 单元格：宽度由列宽决定，支持对齐、排序三角、树形缩进箭头与网格线
struct CellVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    Color color;
    Color bg{ 0u };
    float padding = 0.f;
    Align align = Align::Start;
    bool header = false;
    bool sortable = false;
    SortOrder sortOrder = SortOrder::None;
    Color sortMuted;
    Color sortActive;
    Color hoverBg;
    bool border = false;      // 网格线模式开关
    bool borderTop = false;   // 外框顶边线
    bool borderLeft = false;  // 首列外框左边线
    bool borderRight = true;  // 合并格内部的列不画右边线
    bool borderBottom = true; // 合并格内部的行不画底边线
    bool separator = false;   // 非网格线模式下的层分隔线（多级表头）
    Color borderColor;
    float indent = 0.f;   // 树形缩进：文本与箭头整体右移
    bool arrow = false;
    bool arrowOpen = false;
    bool arrowSlot = false;  // 只占箭头位不画箭头：让叶子行与有箭头的兄弟行文字对齐
    Color arrowColor;
};

inline Size measureCell(const void* raw, const Constraints&) {
    const auto& visual = *static_cast<const CellVisual*>(raw);
    const float lineHeight = visual.font.lineHeight > 0.f ? visual.font.lineHeight : visual.font.size;
    return { 0.f, lineHeight };
}

inline void drawCell(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const CellVisual*>(raw);
    if (visual.bg.a() > 0) canvas.fillRect(visual.bounds, visual.bg);
    if (visual.header && visual.sortable && visual.hoverT > 0.01f) {
        canvas.fillRect(visual.content,
                        visual.hoverBg.withAlpha(visual.hoverT * (static_cast<float>(visual.hoverBg.a()) / 255.f)));
    }
    if (visual.border) {
        if (visual.borderTop) {
            canvas.fillRect(Rect{ visual.bounds.x, visual.bounds.y, visual.bounds.w, 1.f }, visual.borderColor);
        }
        if (visual.borderLeft) {
            canvas.fillRect(Rect{ visual.bounds.x, visual.bounds.y, 1.f, visual.bounds.h }, visual.borderColor);
        }
        if (visual.borderRight) {
            canvas.fillRect(Rect{ visual.bounds.right() - 1.f, visual.bounds.y, 1.f, visual.bounds.h }, visual.borderColor);
        }
    }
    if (visual.borderBottom && (visual.border || visual.separator)) {
        canvas.fillRect(Rect{ visual.bounds.x, visual.bounds.bottom() - 1.f, visual.bounds.w, 1.f }, visual.borderColor);
    }
    // 树形箭头画在缩进位置，文本起点顺延一个箭头框
    float lead = 0.f;
    if (visual.arrow) {
        const std::wstring& iconName = Tok::text(visual.arrowOpen ? Tk::kIconChevronDown : Tk::kIconChevronRight);
        const float iconSize = Tok::number(Tk::kIconSm);
        const Rect box{ visual.content.x + visual.indent,
                        visual.content.y + (visual.content.h - kArrowBox) * 0.5f, kArrowBox, kArrowBox };
        canvas.drawSvg(SvgRef{ iconName.c_str() }, box.inset((kArrowBox - iconSize) * 0.5f), visual.arrowColor);
    }
    if (visual.arrow || visual.arrowSlot) lead = kArrowBox;
    const float sortReserve = visual.sortable ? 14.f : 0.f;
    const Rect text{ visual.content.x + visual.padding + visual.indent + lead, visual.content.y,
                     std::max(0.f, visual.content.w - 2.f * visual.padding - sortReserve - visual.indent - lead),
                     visual.content.h };
    if (text.w <= 0.f || visual.text.empty()) return;
    canvas.pushClip(visual.content);
    // 单行省略：显式给出可用宽（paintText 在 wrap = false 时按无界宽排版，省略不生效）
    float titleRight = text.x;
    if (const TextLayout* layout = shaper().layout(visual.text, visual.font, text.w, false, true)) {
        const float lw = std::min(text.w, layout->width());
        float tx = text.x;
        if (visual.align == Align::Center) tx = text.x + (text.w - lw) * 0.5f;
        else if (visual.align == Align::End) tx = text.right() - lw;
        canvas.drawText(*layout, { tx, std::floor(text.y + (text.h - layout->height()) * 0.5f) }, visual.color);
        titleRight = tx + lw;
    }
    if (!visual.sortable) {
        canvas.popClip();
        return;
    }
    const float cx = std::min(visual.content.right() - visual.padding - 4.f, titleRight + 9.f);
    const float cy = visual.content.y + visual.content.h * 0.5f;
    // 圆润精致的排序上下指示（替代硬折线尖三角，与整套图标风格一致）
    Path up;
    up.moveTo(cx - 2.8f, cy - 1.4f).lineTo(cx, cy - 4.2f).lineTo(cx + 2.8f, cy - 1.4f);
    Path down;
    down.moveTo(cx - 2.8f, cy + 1.4f).lineTo(cx, cy + 4.2f).lineTo(cx + 2.8f, cy + 1.4f);
    canvas.strokePath(up, visual.sortOrder == SortOrder::Asc ? visual.sortActive : visual.sortMuted, 1.35f);
    canvas.strokePath(down, visual.sortOrder == SortOrder::Desc ? visual.sortActive : visual.sortMuted, 1.35f);
    canvas.popClip();
}

// 表头层：底色 + 顶部外框线 + 整列拖拽时的插入位置指示线（覆盖在单元格之上绘制）
struct HeaderVisual : VisualBase {
    Color bg;
    Color indicatorColor;
    Color borderColor{ 0u };
    bool borderTop = false;
    float indicatorX = -1.f;  // 内容坐标；<0 不画指示线
};

inline void drawHeader(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const HeaderVisual*>(raw);
    canvas.fillRect(visual.bounds, visual.bg);
}

inline void drawHeaderOver(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const HeaderVisual*>(raw);
    if (visual.borderTop && visual.borderColor.a() > 0) {
        canvas.fillRect(Rect{ visual.bounds.x, visual.bounds.y, visual.bounds.w, 1.f }, visual.borderColor);
    }
    if (visual.indicatorX >= 0.f) {
        const float width = Tok::number(Tk::kBorderWidth) * 2.f;
        canvas.fillRect(Rect{ visual.bounds.x + visual.indicatorX - width * 0.5f, visual.bounds.y, width,
                              visual.bounds.h },
                        visual.indicatorColor);
    }
}

// 行拖拽重排状态：源行下标、拖拽激活标志与插入前位置（[0, rowCount]）
struct TableRowDrag {
    int fromRow = -1;
    Point startWin{};
    bool active = false;
    int insertBefore = -1;
};

// 数据行背景：语义行底色 + 选中态左侧主色条 + 悬停柔和提亮 + 行拖拽重排落点线
struct RowVisual : VisualBase {
    bool striped = false;
    bool selected = false;
    bool dragging = false;
    bool dropBefore = false;
    bool dropAfter = false;
    Color tint = Color(0u);
    Color stripeColor;
    Color hoverColor;
    Color selectedColor;
    Color accentColor;
    Color hairlineColor;  // alpha 为 0 时不画行分隔线
};

// 行底色按行覆写：条纹 / 选中 / 语义底色由调用方给出，其余取样式基座
inline std::shared_ptr<RowVisual> makeRowVisual(const RowVisual& base, bool striped, bool selected, Color tint,
                                                Color hairline) {
    auto visual = std::make_shared<RowVisual>(base);
    visual->striped = striped;
    visual->selected = selected;
    visual->tint = tint;
    visual->hairlineColor = hairline;
    return visual;
}

inline void drawRow(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const RowVisual*>(raw);
    const float h = v.hoverT;
    const bool tinted = v.tint.a() > 0;
    if (tinted) canvas.fillRect(v.bounds, v.tint);
    if (v.selected) {
        canvas.fillRect(v.bounds, v.selectedColor.mix(v.hoverColor, 0.25f * h));
        canvas.fillRoundRect(Rect{ v.bounds.x, v.bounds.y + 4.f, 2.5f, std::max(0.f, v.bounds.h - 8.f) }, 1.25f,
                             v.accentColor);
    } else {
        if (v.striped && !tinted) canvas.fillRect(v.bounds, v.stripeColor);
        if (h > 0.01f) {
            const Color hoverFill =
                tinted ? v.tint.mix(v.hoverColor, 0.5f * h)
                       : v.hoverColor.withAlpha(h * (static_cast<float>(v.hoverColor.a()) / 255.f));
            canvas.fillRect(v.bounds, hoverFill);
        }
    }
    if (v.hairlineColor.a() > 0) {
        canvas.fillRect(Rect{ v.bounds.x, v.bounds.bottom() - 1.f, v.bounds.w, 1.f }, v.hairlineColor);
    }
    if (v.dragging) {
        canvas.fillRect(v.bounds, v.accentColor.withAlpha(0.10f));
    }
    if (v.dropBefore) {
        canvas.fillRect(Rect{ v.bounds.x, v.bounds.y, v.bounds.w, 2.f }, v.accentColor);
    }
    if (v.dropAfter) {
        canvas.fillRect(Rect{ v.bounds.x, v.bounds.bottom() - 2.f, v.bounds.w, 2.f }, v.accentColor);
    }
}

// 浮层面板：卡片底 + 柔和阴影 + 1px 描边（溢出提示与筛选面板共用）
struct PanelVisual : VisualBase {
    float radius = 0.f;
};

inline void drawPanel(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PanelVisual*>(raw);
    const bool dark = Theme::current().dark();
    detail::drawSoftShadow(c, v.bounds, v.radius, dark, detail::kTooltipShadow);
    const Color card = Tok::color(Tk::kColorBgCard);
    const Color surface = dark ? card.mix(Tok::color(Tk::kColorBgHover).compositeOver(card), 0.35f) : card;
    c.fillRoundRect(v.bounds, v.radius, surface);
    c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderBase), Tok::number(Tk::kBorderWidth));
    detail::drawTopHighlightRim(c, v.bounds, v.radius, dark, 0.08f);
}

inline EmitSpec specOf(LayoutKind layout) {
    EmitSpec spec;
    spec.kind = ComponentKind::Table;
    spec.layout = layout;
    return spec;
}

}  // namespace el::ui::table_visual
