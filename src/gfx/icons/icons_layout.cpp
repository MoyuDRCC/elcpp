// 内置矢量图标：界面、窗口与排版（35 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconHome(IconLayers& l) {
    l.subtleFill.moveTo(4.8f, 9.8f)
        .lineTo(12.f, 3.6f)
        .lineTo(19.2f, 9.8f)
        .lineTo(19.2f, 19.5f)
        .lineTo(4.8f, 19.5f)
        .close();
    l.stroke.moveTo(3.2f, 10.6f).lineTo(12.f, 3.3f).lineTo(20.8f, 10.6f);
    l.stroke.moveTo(5.2f, 9.2f)
        .lineTo(5.2f, 18.6f)
        .cubicTo(5.2f, 19.5f, 5.9f, 20.2f, 6.8f, 20.2f)
        .lineTo(17.2f, 20.2f)
        .cubicTo(18.1f, 20.2f, 18.8f, 19.5f, 18.8f, 18.6f)
        .lineTo(18.8f, 9.2f);
    l.stroke.moveTo(9.8f, 20.2f).lineTo(9.8f, 13.8f).lineTo(14.2f, 13.8f).lineTo(14.2f, 20.2f);
}

void iconSettings(IconLayers& l) {
    Point pts[32];
    for (int k = 0; k < 8; ++k) {
        const float a = static_cast<float>(k) * 45.f;
        pts[k * 4 + 0] = polar(12.f, 12.f, 7.0f, a - 14.f);
        pts[k * 4 + 1] = polar(12.f, 12.f, 9.6f, a - 8.f);
        pts[k * 4 + 2] = polar(12.f, 12.f, 9.6f, a + 8.f);
        pts[k * 4 + 3] = polar(12.f, 12.f, 7.0f, a + 14.f);
    }
    addRoundedPolygon(l.stroke, pts, 32, 0.7f);
    l.subtleFill.addCircle(12.f, 12.f, 7.0f);
    l.stroke.addCircle(12.f, 12.f, 2.9f);
}

void iconSliders(IconLayers& l) {
    l.stroke.moveTo(4.f, 6.5f).lineTo(7.2f, 6.5f);
    l.stroke.moveTo(11.6f, 6.5f).lineTo(20.f, 6.5f);
    l.subtleFill.addCircle(9.4f, 6.5f, 2.2f);
    l.stroke.addCircle(9.4f, 6.5f, 2.2f);

    l.stroke.moveTo(4.f, 12.f).lineTo(13.2f, 12.f);
    l.stroke.moveTo(17.6f, 12.f).lineTo(20.f, 12.f);
    l.subtleFill.addCircle(15.4f, 12.f, 2.2f);
    l.stroke.addCircle(15.4f, 12.f, 2.2f);

    l.stroke.moveTo(4.f, 17.5f).lineTo(7.8f, 17.5f);
    l.stroke.moveTo(12.2f, 17.5f).lineTo(20.f, 17.5f);
    l.subtleFill.addCircle(10.0f, 17.5f, 2.2f);
    l.stroke.addCircle(10.0f, 17.5f, 2.2f);
}

void iconLayers(IconLayers& l) {
    const Point top[4] = { { 12.f, 3.6f }, { 20.6f, 8.0f }, { 12.f, 12.4f }, { 3.4f, 8.0f } };
    addRoundedPolygon(l.subtleFill, top, 4, 0.9f);
    addRoundedPolygon(l.stroke, top, 4, 0.9f);
    l.stroke.moveTo(3.4f, 12.2f).lineTo(12.f, 16.6f).lineTo(20.6f, 12.2f);
    l.stroke.moveTo(3.4f, 16.2f).lineTo(12.f, 20.6f).lineTo(20.6f, 16.2f);
}

void iconMenu(IconLayers& l) {
    l.stroke.moveTo(4.2f, 6.5f).lineTo(19.8f, 6.5f);
    l.stroke.moveTo(4.2f, 12.0f).lineTo(19.8f, 12.0f);
    l.stroke.moveTo(4.2f, 17.5f).lineTo(19.8f, 17.5f);
}

void iconMoreHorizontal(IconLayers& l) {
    l.fill.addCircle(5.6f, 12.f, 1.6f);
    l.fill.addCircle(12.0f, 12.f, 1.6f);
    l.fill.addCircle(18.4f, 12.f, 1.6f);
}

void iconMoreVertical(IconLayers& l) {
    l.fill.addCircle(12.f, 5.6f, 1.6f);
    l.fill.addCircle(12.f, 12.0f, 1.6f);
    l.fill.addCircle(12.f, 18.4f, 1.6f);
}

void iconMaximize(IconLayers& l) {
    l.stroke.moveTo(4.f, 8.8f).lineTo(4.f, 5.2f).cubicTo(4.f, 4.5f, 4.5f, 4.f, 5.2f, 4.f).lineTo(8.8f, 4.f);
    l.stroke.moveTo(15.2f, 4.f).lineTo(18.8f, 4.f).cubicTo(19.5f, 4.f, 20.f, 4.5f, 20.f, 5.2f).lineTo(20.f, 8.8f);
    l.stroke.moveTo(20.f, 15.2f).lineTo(20.f, 18.8f).cubicTo(20.f, 19.5f, 19.5f, 20.f, 18.8f, 20.f).lineTo(15.2f, 20.f);
    l.stroke.moveTo(8.8f, 20.f).lineTo(5.2f, 20.f).cubicTo(4.5f, 20.f, 4.f, 19.5f, 4.f, 18.8f).lineTo(4.f, 15.2f);
}

void iconMinimize(IconLayers& l) {
    l.stroke.moveTo(8.8f, 4.f).lineTo(8.8f, 7.6f).cubicTo(8.8f, 8.3f, 8.3f, 8.8f, 7.6f, 8.8f).lineTo(4.f, 8.8f);
    l.stroke.moveTo(15.2f, 4.f).lineTo(15.2f, 7.6f).cubicTo(15.2f, 8.3f, 15.7f, 8.8f, 16.4f, 8.8f).lineTo(20.f, 8.8f);
    l.stroke.moveTo(15.2f, 20.f).lineTo(15.2f, 16.4f).cubicTo(15.2f, 15.7f, 15.7f, 15.2f, 16.4f, 15.2f).lineTo(20.f, 15.2f);
    l.stroke.moveTo(8.8f, 20.f).lineTo(8.8f, 16.4f).cubicTo(8.8f, 15.7f, 8.3f, 15.2f, 7.6f, 15.2f).lineTo(4.f, 15.2f);
}

void iconLayoutGrid(IconLayers& l) {
    const Rect r0{ 3.6f, 3.6f, 7.0f, 7.0f };
    const Rect r1{ 13.4f, 3.6f, 7.0f, 7.0f };
    const Rect r2{ 3.6f, 13.4f, 7.0f, 7.0f };
    const Rect r3{ 13.4f, 13.4f, 7.0f, 7.0f };
    l.subtleFill.addRoundRect(r0, Corners(1.8f));
    l.subtleFill.addRoundRect(r3, Corners(1.8f));
    l.stroke.addRoundRect(r0, Corners(1.8f));
    l.stroke.addRoundRect(r1, Corners(1.8f));
    l.stroke.addRoundRect(r2, Corners(1.8f));
    l.stroke.addRoundRect(r3, Corners(1.8f));
}

void iconList(IconLayers& l) {
    for (float y : { 6.5f, 12.0f, 17.5f }) {
        l.fill.addCircle(4.4f, y, 1.35f);
        l.stroke.moveTo(8.4f, y).lineTo(20.2f, y);
    }
}

void iconColumns(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 4.2f, 8.6f, 15.6f }, Corners(2.2f, 0.f, 0.f, 2.2f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 15.6f }, Corners(2.2f));
    l.stroke.moveTo(12.0f, 4.2f).lineTo(12.0f, 19.8f);
}

void iconPanelLeft(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 4.2f, 5.8f, 15.6f }, Corners(2.2f, 0.f, 0.f, 2.2f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 15.6f }, Corners(2.2f));
    l.stroke.moveTo(9.2f, 4.2f).lineTo(9.2f, 19.8f);
}

void iconTable(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 4.8f }, Corners(2.2f, 2.2f, 0.f, 0.f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 15.6f }, Corners(2.2f));
    l.stroke.moveTo(3.4f, 9.0f).lineTo(20.6f, 9.0f);
    l.stroke.moveTo(3.4f, 14.4f).lineTo(20.6f, 14.4f);
    l.stroke.moveTo(9.4f, 9.0f).lineTo(9.4f, 19.8f);
}

void iconCommand(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 8.8f, 8.8f, 6.4f, 6.4f }, Corners(0.f));
    l.stroke.moveTo(15.2f, 8.8f)
        .lineTo(15.2f, 6.3f)
        .cubicTo(15.2f, 4.9f, 16.3f, 3.8f, 17.7f, 3.8f)
        .cubicTo(19.1f, 3.8f, 20.2f, 4.9f, 20.2f, 6.3f)
        .cubicTo(20.2f, 7.7f, 19.1f, 8.8f, 17.7f, 8.8f)
        .lineTo(6.3f, 8.8f)
        .cubicTo(4.9f, 8.8f, 3.8f, 7.7f, 3.8f, 6.3f)
        .cubicTo(3.8f, 4.9f, 4.9f, 3.8f, 6.3f, 3.8f)
        .cubicTo(7.7f, 3.8f, 8.8f, 4.9f, 8.8f, 6.3f)
        .lineTo(8.8f, 17.7f)
        .cubicTo(8.8f, 19.1f, 7.7f, 20.2f, 6.3f, 20.2f)
        .cubicTo(4.9f, 20.2f, 3.8f, 19.1f, 3.8f, 17.7f)
        .cubicTo(3.8f, 16.3f, 4.9f, 15.2f, 6.3f, 15.2f)
        .lineTo(17.7f, 15.2f)
        .cubicTo(19.1f, 15.2f, 20.2f, 16.3f, 20.2f, 17.7f)
        .cubicTo(20.2f, 19.1f, 19.1f, 20.2f, 17.7f, 20.2f)
        .cubicTo(16.3f, 20.2f, 15.2f, 19.1f, 15.2f, 17.7f)
        .close();
}

void iconPanelRight(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 14.8f, 4.2f, 5.8f, 15.6f }, Corners(0.f, 2.2f, 2.2f, 0.f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 15.6f }, Corners(2.2f));
    l.stroke.moveTo(14.8f, 4.2f).lineTo(14.8f, 19.8f);
}

void iconPanelBottom(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 14.4f, 17.2f, 5.4f }, Corners(0.f, 0.f, 2.2f, 2.2f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 15.6f }, Corners(2.2f));
    l.stroke.moveTo(3.4f, 14.4f).lineTo(20.6f, 14.4f);
}

void iconLayoutDashboard(IconLayers& l) {
    const Rect r0{ 3.6f, 3.6f, 7.2f, 9.2f };
    const Rect r1{ 13.2f, 3.6f, 7.2f, 5.6f };
    const Rect r2{ 13.2f, 11.2f, 7.2f, 9.2f };
    const Rect r3{ 3.6f, 14.8f, 7.2f, 5.6f };
    l.subtleFill.addRoundRect(r0, Corners(1.8f));
    l.subtleFill.addRoundRect(r2, Corners(1.8f));
    l.stroke.addRoundRect(r0, Corners(1.8f));
    l.stroke.addRoundRect(r1, Corners(1.8f));
    l.stroke.addRoundRect(r2, Corners(1.8f));
    l.stroke.addRoundRect(r3, Corners(1.8f));
}

void iconAppWindow(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 4.6f }, Corners(2.2f, 2.2f, 0.f, 0.f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 15.6f }, Corners(2.2f));
    l.stroke.moveTo(3.4f, 8.8f).lineTo(20.6f, 8.8f);
    l.fill.addCircle(6.4f, 6.5f, 1.0f);
    l.fill.addCircle(9.2f, 6.5f, 1.0f);
}

void iconGrid(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.6f, 3.6f, 16.8f, 16.8f }, Corners(2.2f));
    l.stroke.addRoundRect(Rect{ 3.6f, 3.6f, 16.8f, 16.8f }, Corners(2.2f));
    l.stroke.moveTo(9.2f, 3.6f).lineTo(9.2f, 20.4f);
    l.stroke.moveTo(14.8f, 3.6f).lineTo(14.8f, 20.4f);
    l.stroke.moveTo(3.6f, 9.2f).lineTo(20.4f, 9.2f);
    l.stroke.moveTo(3.6f, 14.8f).lineTo(20.4f, 14.8f);
}

void iconSlidersVertical(IconLayers& l) {
    l.stroke.moveTo(6.5f, 4.0f).lineTo(6.5f, 12.4f);
    l.stroke.moveTo(6.5f, 16.8f).lineTo(6.5f, 20.0f);
    l.subtleFill.addCircle(6.5f, 14.6f, 2.2f);
    l.stroke.addCircle(6.5f, 14.6f, 2.2f);

    l.stroke.moveTo(12.f, 4.0f).lineTo(12.f, 6.4f);
    l.stroke.moveTo(12.f, 10.8f).lineTo(12.f, 20.0f);
    l.subtleFill.addCircle(12.f, 8.6f, 2.2f);
    l.stroke.addCircle(12.f, 8.6f, 2.2f);

    l.stroke.moveTo(17.5f, 4.0f).lineTo(17.5f, 12.8f);
    l.stroke.moveTo(17.5f, 17.2f).lineTo(17.5f, 20.0f);
    l.subtleFill.addCircle(17.5f, 15.0f, 2.2f);
    l.stroke.addCircle(17.5f, 15.0f, 2.2f);
}

void iconAlignLeft(IconLayers& l) {
    l.stroke.moveTo(4.0f, 6.0f).lineTo(20.0f, 6.0f);
    l.stroke.moveTo(4.0f, 10.0f).lineTo(14.8f, 10.0f);
    l.stroke.moveTo(4.0f, 14.0f).lineTo(18.6f, 14.0f);
    l.stroke.moveTo(4.0f, 18.0f).lineTo(12.4f, 18.0f);
}

void iconAlignCenter(IconLayers& l) {
    l.stroke.moveTo(4.0f, 6.0f).lineTo(20.0f, 6.0f);
    l.stroke.moveTo(6.6f, 10.0f).lineTo(17.4f, 10.0f);
    l.stroke.moveTo(4.8f, 14.0f).lineTo(19.2f, 14.0f);
    l.stroke.moveTo(7.8f, 18.0f).lineTo(16.2f, 18.0f);
}

void iconAlignRight(IconLayers& l) {
    l.stroke.moveTo(4.0f, 6.0f).lineTo(20.0f, 6.0f);
    l.stroke.moveTo(9.2f, 10.0f).lineTo(20.0f, 10.0f);
    l.stroke.moveTo(5.4f, 14.0f).lineTo(20.0f, 14.0f);
    l.stroke.moveTo(11.6f, 18.0f).lineTo(20.0f, 18.0f);
}

void iconMonitor(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.0f, 4.2f, 18.0f, 12.2f }, Corners(2.2f));
    l.stroke.addRoundRect(Rect{ 3.0f, 4.2f, 18.0f, 12.2f }, Corners(2.2f));
    l.stroke.moveTo(12.f, 16.4f).lineTo(12.f, 20.0f);
    l.stroke.moveTo(8.2f, 20.0f).lineTo(15.8f, 20.0f);
}

void iconCircleDot(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 8.8f);
    l.stroke.addCircle(12.f, 12.f, 8.8f);
    l.fill.addCircle(12.f, 12.f, 3.6f);
}

void iconToggleRight(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 2.8f, 6.4f, 18.4f, 11.2f }, Corners(5.6f));
    l.stroke.addRoundRect(Rect{ 2.8f, 6.4f, 18.4f, 11.2f }, Corners(5.6f));
    l.fill.addCircle(15.4f, 12.0f, 3.2f);
}

void iconColumns3(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.2f, 6.2f, 5.9f, 11.6f }, Corners(2.4f, 0.f, 0.f, 2.4f));
    l.stroke.addRoundRect(Rect{ 3.2f, 6.2f, 17.6f, 11.6f }, Corners(2.4f));
    l.stroke.moveTo(9.1f, 6.2f).lineTo(9.1f, 17.8f);
    l.stroke.moveTo(14.9f, 6.2f).lineTo(14.9f, 17.8f);
}

void iconPanelTop(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 5.4f }, Corners(2.2f, 2.2f, 0.f, 0.f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.2f, 17.2f, 15.6f }, Corners(2.2f));
    l.stroke.moveTo(3.4f, 9.6f).lineTo(20.6f, 9.6f);
}

void iconTabs(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 4.4f, 7.0f, 5.0f }, Corners(2.2f, 0.f, 0.f, 0.f));
    l.stroke.addRoundRect(Rect{ 3.4f, 4.4f, 17.2f, 15.2f }, Corners(2.2f));
    l.stroke.moveTo(3.4f, 9.4f).lineTo(20.6f, 9.4f);
    l.stroke.moveTo(10.4f, 4.4f).lineTo(10.4f, 9.4f);
    l.stroke.moveTo(15.6f, 4.4f).lineTo(15.6f, 9.4f);
}

void iconListCollapse(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.6f, 4.0f, 16.8f, 6.2f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 3.6f, 4.0f, 16.8f, 6.2f }, Corners(2.0f));
    l.stroke.moveTo(7.2f, 7.1f).lineTo(13.6f, 7.1f);
    l.stroke.addRoundRect(Rect{ 3.6f, 13.8f, 16.8f, 6.2f }, Corners(2.0f));
    l.stroke.moveTo(7.2f, 16.9f).lineTo(13.6f, 16.9f);
    l.stroke.moveTo(16.2f, 6.2f).lineTo(17.6f, 7.6f).lineTo(19.0f, 6.2f);
    l.stroke.moveTo(16.8f, 15.5f).lineTo(18.2f, 16.9f).lineTo(16.8f, 18.3f);
}

void iconListOrdered(IconLayers& l) {
    l.fill.addCircle(5.6f, 6.0f, 2.0f);
    l.subtleFill.addCircle(5.6f, 12.0f, 2.0f);
    l.stroke.addCircle(5.6f, 12.0f, 2.0f);
    l.stroke.addCircle(5.6f, 18.0f, 2.0f);
    l.stroke.moveTo(5.6f, 8.0f).lineTo(5.6f, 10.0f);
    l.stroke.moveTo(5.6f, 14.0f).lineTo(5.6f, 16.0f);
    l.stroke.moveTo(10.4f, 6.0f).lineTo(20.0f, 6.0f);
    l.stroke.moveTo(10.4f, 12.0f).lineTo(20.0f, 12.0f);
    l.stroke.moveTo(10.4f, 18.0f).lineTo(17.2f, 18.0f);
}

void iconGalleryHorizontal(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 6.8f, 4.6f, 10.4f, 14.8f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 6.8f, 4.6f, 10.4f, 14.8f }, Corners(2.0f));
    l.stroke.moveTo(3.4f, 7.2f).lineTo(3.4f, 16.8f);
    l.stroke.moveTo(20.6f, 7.2f).lineTo(20.6f, 16.8f);
}

void iconLayoutList(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.6f, 4.4f, 6.2f, 6.2f }, Corners(1.8f));
    l.stroke.addRoundRect(Rect{ 3.6f, 4.4f, 6.2f, 6.2f }, Corners(1.8f));
    l.stroke.moveTo(12.6f, 6.0f).lineTo(20.4f, 6.0f);
    l.stroke.moveTo(12.6f, 9.2f).lineTo(18.2f, 9.2f);
    l.subtleFill.addRoundRect(Rect{ 3.6f, 13.8f, 16.8f, 5.6f }, Corners(1.8f));
    l.stroke.addRoundRect(Rect{ 3.6f, 13.8f, 16.8f, 5.6f }, Corners(1.8f));
}

void iconSeparatorHorizontal(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 5.4f, 4.2f, 13.2f, 4.4f }, Corners(1.4f));
    l.stroke.addRoundRect(Rect{ 5.4f, 4.2f, 13.2f, 4.4f }, Corners(1.4f));
    l.stroke.moveTo(3.2f, 12.0f).lineTo(20.8f, 12.0f);
    l.subtleFill.addRoundRect(Rect{ 5.4f, 15.4f, 13.2f, 4.4f }, Corners(1.4f));
    l.stroke.addRoundRect(Rect{ 5.4f, 15.4f, 13.2f, 4.4f }, Corners(1.4f));
}

const IconDef kDefs[] = {
    { L"home", iconHome },
    { L"monitor", iconMonitor },
    { L"menu", iconMenu },
    { L"more-horizontal", iconMoreHorizontal },
    { L"more-vertical", iconMoreVertical },
    { L"settings", iconSettings },
    { L"sliders", iconSliders },
    { L"sliders-vertical", iconSlidersVertical },
    { L"maximize", iconMaximize },
    { L"minimize", iconMinimize },
    { L"layout-grid", iconLayoutGrid },
    { L"layout-dashboard", iconLayoutDashboard },
    { L"grid", iconGrid },
    { L"list", iconList },
    { L"list-collapse", iconListCollapse },
    { L"list-ordered", iconListOrdered },
    { L"layout-list", iconLayoutList },
    { L"columns", iconColumns },
    { L"columns-3", iconColumns3 },
    { L"panel-left", iconPanelLeft },
    { L"panel-right", iconPanelRight },
    { L"panel-top", iconPanelTop },
    { L"panel-bottom", iconPanelBottom },
    { L"tabs", iconTabs },
    { L"app-window", iconAppWindow },
    { L"table", iconTable },
    { L"gallery-horizontal", iconGalleryHorizontal },
    { L"separator-horizontal", iconSeparatorHorizontal },
    { L"circle-dot", iconCircleDot },
    { L"toggle-right", iconToggleRight },
    { L"command", iconCommand },
    { L"layers", iconLayers },
    { L"align-left", iconAlignLeft },
    { L"align-center", iconAlignCenter },
    { L"align-right", iconAlignRight },
};

}  // namespace

const IconTable kLayoutIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
