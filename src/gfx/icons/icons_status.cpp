// 内置矢量图标：状态、安全与诊断（16 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconAlertCircle(IconLayers& l) {
    l.fill.addCircle(12.f, 12.f, 9.6f);
    l.cutoutStrokeWidth = 2.05f;
    l.cutoutStroke.moveTo(12.f, 7.6f).lineTo(12.f, 12.6f);
    l.cutout.addCircle(12.f, 16.0f, 1.15f);
}

void iconHelpCircle(IconLayers& l) {
    l.fill.addCircle(12.f, 12.f, 9.6f);
    l.cutoutStrokeWidth = 1.9f;
    l.cutoutStroke.moveTo(9.7f, 9.4f)
        .cubicTo(10.1f, 7.9f, 11.2f, 7.4f, 12.1f, 7.4f)
        .cubicTo(13.5f, 7.4f, 14.4f, 8.3f, 14.4f, 9.4f)
        .cubicTo(14.4f, 10.6f, 13.0f, 11.1f, 12.1f, 11.8f)
        .cubicTo(12.0f, 12.1f, 12.0f, 12.4f, 12.0f, 12.9f);
    l.cutout.addCircle(12.f, 16.1f, 1.1f);
}

void iconCheckCircleOutline(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.2f);
    l.stroke.addCircle(12.f, 12.f, 9.2f);
    l.stroke.moveTo(8.4f, 12.3f).lineTo(10.9f, 14.8f).lineTo(15.8f, 9.5f);
}

void iconShieldCheck(IconLayers& l) {
    auto buildShield = [](Path& p) {
        p.moveTo(12.f, 2.8f)
            .lineTo(19.2f, 5.5f)
            .cubicTo(19.6f, 5.65f, 19.8f, 6.0f, 19.8f, 6.4f)
            .lineTo(19.8f, 11.6f)
            .cubicTo(19.8f, 16.2f, 16.5f, 19.5f, 12.f, 21.2f)
            .cubicTo(7.5f, 19.5f, 4.2f, 16.2f, 4.2f, 11.6f)
            .lineTo(4.2f, 6.4f)
            .cubicTo(4.2f, 6.0f, 4.4f, 5.65f, 4.8f, 5.5f)
            .close();
    };
    buildShield(l.subtleFill);
    buildShield(l.stroke);
    l.stroke.moveTo(8.8f, 12.2f).lineTo(11.1f, 14.5f).lineTo(15.5f, 9.6f);
}

void iconBan(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.2f);
    l.stroke.addCircle(12.f, 12.f, 9.2f);
    l.stroke.moveTo(5.6f, 5.6f).lineTo(18.4f, 18.4f);
}

void iconZap(IconLayers& l) {
    const Point bolt[6] = {
        { 13.2f, 2.8f }, { 4.4f, 13.6f }, { 11.4f, 13.6f }, { 10.6f, 21.2f }, { 19.6f, 10.4f }, { 12.4f, 10.4f },
    };
    addRoundedPolygon(l.subtleFill, bolt, 6, 0.8f);
    addRoundedPolygon(l.stroke, bolt, 6, 0.8f);
}

void iconBug(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 6.8f, 7.6f, 10.4f, 12.6f }, Corners(5.2f));
    l.stroke.addRoundRect(Rect{ 6.8f, 7.6f, 10.4f, 12.6f }, Corners(5.2f));
    l.stroke.moveTo(9.2f, 4.0f).lineTo(10.8f, 7.6f);
    l.stroke.moveTo(14.8f, 4.0f).lineTo(13.2f, 7.6f);
    l.stroke.moveTo(12.0f, 10.6f).lineTo(12.0f, 20.0f);
    l.stroke.moveTo(3.6f, 11.0f).lineTo(6.8f, 11.8f);
    l.stroke.moveTo(20.4f, 11.0f).lineTo(17.2f, 11.8f);
    l.stroke.moveTo(3.2f, 14.8f).lineTo(6.8f, 14.8f);
    l.stroke.moveTo(20.8f, 14.8f).lineTo(17.2f, 14.8f);
    l.stroke.moveTo(4.2f, 18.6f).lineTo(7.2f, 17.6f);
    l.stroke.moveTo(19.8f, 18.6f).lineTo(16.8f, 17.6f);
}

void iconActivity(IconLayers& l) {
    l.stroke.moveTo(2.8f, 12.f)
        .lineTo(6.6f, 12.f)
        .lineTo(9.2f, 4.6f)
        .lineTo(14.8f, 19.4f)
        .lineTo(17.4f, 12.f)
        .lineTo(21.2f, 12.f);
}

void iconPlusCircle(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.2f);
    l.stroke.addCircle(12.f, 12.f, 9.2f);
    l.stroke.moveTo(12.f, 8.2f).lineTo(12.f, 15.8f);
    l.stroke.moveTo(8.2f, 12.f).lineTo(15.8f, 12.f);
}

void iconMinusCircle(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.2f);
    l.stroke.addCircle(12.f, 12.f, 9.2f);
    l.stroke.moveTo(8.2f, 12.f).lineTo(15.8f, 12.f);
}

void iconXCircle(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.2f);
    l.stroke.addCircle(12.f, 12.f, 9.2f);
    l.stroke.moveTo(9.0f, 9.0f).lineTo(15.0f, 15.0f);
    l.stroke.moveTo(15.0f, 9.0f).lineTo(9.0f, 15.0f);
}

void iconShield(IconLayers& l) {
    addShieldContour(l.subtleFill);
    addShieldContour(l.stroke);
}

void iconShieldAlert(IconLayers& l) {
    addShieldContour(l.subtleFill);
    addShieldContour(l.stroke);
    l.stroke.moveTo(12.f, 8.0f).lineTo(12.f, 12.4f);
    l.fill.addCircle(12.f, 15.6f, 1.1f);
}

void iconFlame(IconLayers& l) {
    auto buildFlame = [](Path& p) {
        p.moveTo(12.2f, 2.8f)
            .cubicTo(15.8f, 6.2f, 19.2f, 9.8f, 19.2f, 14.0f)
            .cubicTo(19.2f, 18.0f, 16.0f, 21.0f, 12.f, 21.0f)
            .cubicTo(8.0f, 21.0f, 4.8f, 18.0f, 4.8f, 14.0f)
            .cubicTo(4.8f, 11.4f, 6.0f, 9.2f, 7.8f, 7.4f)
            .cubicTo(7.8f, 9.4f, 8.8f, 10.6f, 9.8f, 10.8f)
            .cubicTo(9.6f, 7.8f, 10.6f, 4.8f, 12.2f, 2.8f)
            .close();
    };
    buildFlame(l.subtleFill);
    buildFlame(l.stroke);
}

void iconGauge(IconLayers& l) {
    addArc(l.subtleFill, 12.f, 13.8f, 8.6f, 150.f, 240.f);
    l.subtleFill.close();
    addArc(l.stroke, 12.f, 13.8f, 8.6f, 150.f, 240.f);
    l.stroke.moveTo(12.f, 13.8f).lineTo(16.2f, 9.6f);
    l.fill.addCircle(12.f, 13.8f, 1.55f);
}

void iconWifi(IconLayers& l) {
    addArc(l.stroke, 12.f, 18.6f, 4.4f, -132.f, 84.f);
    addArc(l.stroke, 12.f, 18.6f, 8.2f, -135.f, 90.f);
    addArc(l.stroke, 12.f, 18.6f, 12.0f, -136.f, 92.f);
    l.fill.addCircle(12.f, 18.6f, 1.4f);
}

const IconDef kDefs[] = {
    { L"alert-circle", iconAlertCircle },
    { L"help-circle", iconHelpCircle },
    { L"check-circle-outline", iconCheckCircleOutline },
    { L"plus-circle", iconPlusCircle },
    { L"minus-circle", iconMinusCircle },
    { L"x-circle", iconXCircle },
    { L"shield", iconShield },
    { L"shield-check", iconShieldCheck },
    { L"shield-alert", iconShieldAlert },
    { L"ban", iconBan },
    { L"zap", iconZap },
    { L"flame", iconFlame },
    { L"bug", iconBug },
    { L"activity", iconActivity },
    { L"gauge", iconGauge },
    { L"wifi", iconWifi },
};

}  // namespace

const IconTable kStatusIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
