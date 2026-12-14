// 内置矢量图标：导航与方向（17 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconChevronLeft(IconLayers& l) { l.stroke.moveTo(14.8f, 6.4f).lineTo(9.2f, 12.f).lineTo(14.8f, 17.6f); }

void iconArrowLeft(IconLayers& l) {
    l.stroke.moveTo(19.f, 12.f).lineTo(5.f, 12.f);
    l.stroke.moveTo(11.2f, 5.8f).lineTo(5.f, 12.f).lineTo(11.2f, 18.2f);
}

void iconArrowRight(IconLayers& l) {
    l.stroke.moveTo(5.f, 12.f).lineTo(19.f, 12.f);
    l.stroke.moveTo(12.8f, 5.8f).lineTo(19.f, 12.f).lineTo(12.8f, 18.2f);
}

void iconArrowUp(IconLayers& l) {
    l.stroke.moveTo(12.f, 19.f).lineTo(12.f, 5.f);
    l.stroke.moveTo(5.8f, 11.2f).lineTo(12.f, 5.f).lineTo(18.2f, 11.2f);
}

void iconArrowDown(IconLayers& l) {
    l.stroke.moveTo(12.f, 5.f).lineTo(12.f, 19.f);
    l.stroke.moveTo(5.8f, 12.8f).lineTo(12.f, 19.f).lineTo(18.2f, 12.8f);
}

void iconRefresh(IconLayers& l) {
    addArc(l.stroke, 12.f, 12.f, 7.6f, -155.f, 130.f);
    const Point topTip = polar(12.f, 12.f, 7.6f, -25.f);
    l.stroke.moveTo(topTip.x - 3.6f, topTip.y + 0.5f).lineTo(topTip.x, topTip.y).lineTo(topTip.x + 0.3f, topTip.y - 3.6f);
    addArc(l.stroke, 12.f, 12.f, 7.6f, 25.f, 130.f);
    const Point botTip = polar(12.f, 12.f, 7.6f, 155.f);
    l.stroke.moveTo(botTip.x + 3.6f, botTip.y - 0.5f).lineTo(botTip.x, botTip.y).lineTo(botTip.x - 0.3f, botTip.y + 3.6f);
}

void iconExternalLink(IconLayers& l) {
    l.stroke.moveTo(18.f, 13.5f)
        .lineTo(18.f, 18.f)
        .cubicTo(18.f, 19.1f, 17.1f, 20.f, 16.f, 20.f)
        .lineTo(6.f, 20.f)
        .cubicTo(4.9f, 20.f, 4.f, 19.1f, 4.f, 18.f)
        .lineTo(4.f, 8.f)
        .cubicTo(4.f, 6.9f, 4.9f, 6.f, 6.f, 6.f)
        .lineTo(10.5f, 6.f);
    l.stroke.moveTo(14.5f, 4.f).lineTo(20.f, 4.f).lineTo(20.f, 9.5f);
    l.stroke.moveTo(11.f, 13.f).lineTo(20.f, 4.f);
}

void iconChevronsLeft(IconLayers& l) {
    l.stroke.moveTo(11.4f, 7.2f).lineTo(6.6f, 12.f).lineTo(11.4f, 16.8f);
    l.stroke.moveTo(17.4f, 7.2f).lineTo(12.6f, 12.f).lineTo(17.4f, 16.8f);
}

void iconChevronsRight(IconLayers& l) {
    l.stroke.moveTo(6.6f, 7.2f).lineTo(11.4f, 12.f).lineTo(6.6f, 16.8f);
    l.stroke.moveTo(12.6f, 7.2f).lineTo(17.4f, 12.f).lineTo(12.6f, 16.8f);
}

void iconRotateCcw(IconLayers& l) {
    addArc(l.stroke, 12.f, 12.f, 7.8f, -155.f, 300.f);
    l.stroke.moveTo(4.2f, 4.8f).lineTo(4.5f, 9.4f).lineTo(9.1f, 9.0f);
}

void iconCompass(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.2f);
    l.stroke.addCircle(12.f, 12.f, 9.2f);
    const Point needle[4] = { { 15.8f, 8.2f }, { 13.6f, 13.6f }, { 8.2f, 15.8f }, { 10.4f, 10.4f } };
    addRoundedPolygon(l.stroke, needle, 4, 0.5f);
    l.fill.addCircle(12.f, 12.f, 1.0f);
}

void iconMapPin(IconLayers& l) {
    auto buildPin = [](Path& p) {
        p.moveTo(12.f, 21.2f)
            .cubicTo(7.2f, 17.2f, 4.8f, 13.5f, 4.8f, 9.8f);
        addArc(p, 12.f, 9.8f, 7.2f, 180.f, 180.f, false);
        p.cubicTo(19.2f, 13.5f, 16.8f, 17.2f, 12.f, 21.2f).close();
    };
    buildPin(l.subtleFill);
    buildPin(l.stroke);
    l.stroke.addCircle(12.f, 9.8f, 2.5f);
}

void iconCornerDownLeft(IconLayers& l) {
    l.stroke.moveTo(18.6f, 5.0f)
        .lineTo(18.6f, 12.2f)
        .cubicTo(18.6f, 13.6f, 17.5f, 14.8f, 16.0f, 14.8f)
        .lineTo(5.4f, 14.8f);
    l.stroke.moveTo(9.4f, 10.8f).lineTo(5.4f, 14.8f).lineTo(9.4f, 18.8f);
}

void iconCornerUpRight(IconLayers& l) {
    l.stroke.moveTo(5.4f, 19.0f)
        .lineTo(5.4f, 11.8f)
        .cubicTo(5.4f, 10.4f, 6.5f, 9.2f, 8.0f, 9.2f)
        .lineTo(18.6f, 9.2f);
    l.stroke.moveTo(14.6f, 5.2f).lineTo(18.6f, 9.2f).lineTo(14.6f, 13.2f);
}

void iconMove(IconLayers& l) {
    l.stroke.moveTo(3.6f, 12.f).lineTo(20.4f, 12.f);
    l.stroke.moveTo(12.f, 3.6f).lineTo(12.f, 20.4f);
    l.stroke.moveTo(6.4f, 9.2f).lineTo(3.6f, 12.f).lineTo(6.4f, 14.8f);
    l.stroke.moveTo(17.6f, 9.2f).lineTo(20.4f, 12.f).lineTo(17.6f, 14.8f);
    l.stroke.moveTo(9.2f, 6.4f).lineTo(12.f, 3.6f).lineTo(14.8f, 6.4f);
    l.stroke.moveTo(9.2f, 17.6f).lineTo(12.f, 20.4f).lineTo(14.8f, 17.6f);
}

void iconNavigation(IconLayers& l) {
    const Point ptr[4] = { { 3.6f, 11.2f }, { 20.4f, 3.6f }, { 12.8f, 20.4f }, { 11.0f, 13.0f } };
    addRoundedPolygon(l.subtleFill, ptr, 4, 0.9f);
    addRoundedPolygon(l.stroke, ptr, 4, 0.9f);
}

void iconRoute(IconLayers& l) {
    l.subtleFill.addCircle(5.8f, 18.2f, 2.5f);
    l.subtleFill.addCircle(18.2f, 5.8f, 2.5f);
    l.stroke.addCircle(5.8f, 18.2f, 2.5f);
    l.stroke.addCircle(18.2f, 5.8f, 2.5f);
    l.stroke.moveTo(8.3f, 18.2f)
        .lineTo(13.2f, 18.2f)
        .cubicTo(15.0f, 18.2f, 16.0f, 17.0f, 16.0f, 15.2f)
        .cubicTo(16.0f, 13.4f, 15.0f, 12.0f, 13.2f, 12.0f)
        .lineTo(10.8f, 12.0f)
        .cubicTo(9.0f, 12.0f, 8.0f, 10.6f, 8.0f, 8.8f)
        .cubicTo(8.0f, 7.0f, 9.0f, 5.8f, 10.8f, 5.8f)
        .lineTo(15.7f, 5.8f);
}

void iconChevronsUpDown(IconLayers& l) {
    l.stroke.moveTo(7.4f, 9.2f).lineTo(12.0f, 4.6f).lineTo(16.6f, 9.2f);
    l.stroke.moveTo(7.4f, 14.8f).lineTo(12.0f, 19.4f).lineTo(16.6f, 14.8f);
}

void iconArrowLeftRight(IconLayers& l) {
    l.stroke.moveTo(4.6f, 8.2f).lineTo(19.4f, 8.2f);
    l.stroke.moveTo(16.0f, 4.8f).lineTo(19.4f, 8.2f).lineTo(16.0f, 11.6f);
    l.stroke.moveTo(19.4f, 15.8f).lineTo(4.6f, 15.8f);
    l.stroke.moveTo(8.0f, 12.4f).lineTo(4.6f, 15.8f).lineTo(8.0f, 19.2f);
}

void iconMoveHorizontal(IconLayers& l) {
    l.stroke.moveTo(3.6f, 6.2f).lineTo(3.6f, 17.8f);
    l.stroke.moveTo(20.4f, 6.2f).lineTo(20.4f, 17.8f);
    l.stroke.moveTo(7.2f, 12.0f).lineTo(16.8f, 12.0f);
    l.stroke.moveTo(9.8f, 9.4f).lineTo(7.2f, 12.0f).lineTo(9.8f, 14.6f);
    l.stroke.moveTo(14.2f, 9.4f).lineTo(16.8f, 12.0f).lineTo(14.2f, 14.6f);
}

void iconAnchor(IconLayers& l) {
    l.subtleFill.addCircle(12.0f, 5.4f, 2.3f);
    l.stroke.addCircle(12.0f, 5.4f, 2.3f);
    l.stroke.moveTo(12.0f, 7.7f).lineTo(12.0f, 20.2f);
    l.stroke.moveTo(8.4f, 10.6f).lineTo(15.6f, 10.6f);
    addArc(l.stroke, 12.0f, 12.6f, 7.6f, 10.f, 160.f);
    l.stroke.moveTo(3.8f, 14.2f).lineTo(6.2f, 13.4f);
    l.stroke.moveTo(20.2f, 14.2f).lineTo(17.8f, 13.4f);
}

void iconSquareChevronDown(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.6f, 3.6f, 16.8f, 16.8f }, Corners(2.8f));
    l.stroke.addRoundRect(Rect{ 3.6f, 3.6f, 16.8f, 16.8f }, Corners(2.8f));
    l.stroke.moveTo(8.4f, 10.4f).lineTo(12.0f, 14.0f).lineTo(15.6f, 10.4f);
}

const IconDef kDefs[] = {
    { L"chevron-left", iconChevronLeft },
    { L"chevrons-left", iconChevronsLeft },
    { L"chevrons-right", iconChevronsRight },
    { L"chevrons-up-down", iconChevronsUpDown },
    { L"arrow-left", iconArrowLeft },
    { L"arrow-right", iconArrowRight },
    { L"arrow-up", iconArrowUp },
    { L"arrow-down", iconArrowDown },
    { L"arrow-left-right", iconArrowLeftRight },
    { L"corner-down-left", iconCornerDownLeft },
    { L"corner-up-right", iconCornerUpRight },
    { L"refresh", iconRefresh },
    { L"rotate-ccw", iconRotateCcw },
    { L"external-link", iconExternalLink },
    { L"move", iconMove },
    { L"move-horizontal", iconMoveHorizontal },
    { L"navigation", iconNavigation },
    { L"compass", iconCompass },
    { L"map-pin", iconMapPin },
    { L"route", iconRoute },
    { L"anchor", iconAnchor },
    { L"square-chevron-down", iconSquareChevronDown },
};

}  // namespace

const IconTable kNavIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
