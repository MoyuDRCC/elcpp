// 内置矢量图标：基础 token 图标（13 枚）。chevron / close / check 等由主题字符串 token 直接引用，改名会打断主题表。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconCheck(IconLayers& l) {
    l.strokeWidth = 2.05f;
    l.stroke.moveTo(5.3f, 12.6f).lineTo(9.8f, 17.0f).lineTo(18.8f, 7.4f);
}

void iconMinus(IconLayers& l) {
    l.strokeWidth = 2.0f;
    l.stroke.moveTo(5.2f, 12.f).lineTo(18.8f, 12.f);
}

void iconClose(IconLayers& l) {
    l.strokeWidth = 1.95f;
    l.stroke.moveTo(6.4f, 6.4f).lineTo(17.6f, 17.6f);
    l.stroke.moveTo(17.6f, 6.4f).lineTo(6.4f, 17.6f);
}

void iconPlus(IconLayers& l) {
    l.strokeWidth = 1.95f;
    l.stroke.moveTo(12.f, 5.2f).lineTo(12.f, 18.8f);
    l.stroke.moveTo(5.2f, 12.f).lineTo(18.8f, 12.f);
}

void iconChevronDown(IconLayers& l) { l.stroke.moveTo(6.4f, 9.2f).lineTo(12.f, 14.8f).lineTo(17.6f, 9.2f); }

void iconChevronRight(IconLayers& l) { l.stroke.moveTo(9.2f, 6.4f).lineTo(14.8f, 12.f).lineTo(9.2f, 17.6f); }

void iconChevronUp(IconLayers& l) { l.stroke.moveTo(6.4f, 14.8f).lineTo(12.f, 9.2f).lineTo(17.6f, 14.8f); }

void iconCheckCircle(IconLayers& l) {
    l.fill.addCircle(12.f, 12.f, 9.6f);
    l.cutoutStrokeWidth = 2.15f;
    l.cutoutStroke.moveTo(8.3f, 12.3f).lineTo(10.9f, 14.9f).lineTo(16.0f, 9.4f);
}

void iconWarning(IconLayers& l) {
    const Point tri[3] = { { 12.f, 3.0f }, { 21.3f, 19.3f }, { 2.7f, 19.3f } };
    addRoundedPolygon(l.fill, tri, 3, 2.5f);
    l.cutoutStrokeWidth = 2.0f;
    l.cutoutStroke.moveTo(12.f, 9.1f).lineTo(12.f, 13.1f);
    l.cutout.addCircle(12.f, 16.3f, 1.12f);
}

void iconError(IconLayers& l) {
    l.fill.addCircle(12.f, 12.f, 9.6f);
    l.cutoutStrokeWidth = 2.05f;
    l.cutoutStroke.moveTo(9.1f, 9.1f).lineTo(14.9f, 14.9f);
    l.cutoutStroke.moveTo(14.9f, 9.1f).lineTo(9.1f, 14.9f);
}

void iconInfo(IconLayers& l) {
    l.fill.addCircle(12.f, 12.f, 9.6f);
    l.cutout.addCircle(12.f, 8.0f, 1.15f);
    l.cutoutStrokeWidth = 2.05f;
    l.cutoutStroke.moveTo(12.f, 11.4f).lineTo(12.f, 16.2f);
}

void iconLoading(IconLayers& l) {
    l.strokeWidth = 2.0f;
    addArc(l.stroke, 12.f, 12.f, 8.1f, -90.f, 270.f);
}

const IconDef kDefs[] = {
    { L"check", iconCheck },
    { L"minus", iconMinus },
    { L"close", iconClose },
    { L"search", iconSearch },
    { L"chevron-down", iconChevronDown },
    { L"chevron-right", iconChevronRight },
    { L"chevron-up", iconChevronUp },
    { L"plus", iconPlus },
    { L"check-circle", iconCheckCircle },
    { L"warning", iconWarning },
    { L"error", iconError },
    { L"info", iconInfo },
    { L"loading", iconLoading },
};

}  // namespace

const IconTable kBasicIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
