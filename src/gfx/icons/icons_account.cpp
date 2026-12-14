// 内置矢量图标：账号、时间与徽章（20 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconUser(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 8.0f, 3.8f);
    l.stroke.addCircle(12.f, 8.0f, 3.8f);
    l.stroke.moveTo(4.8f, 20.0f)
        .cubicTo(4.8f, 16.4f, 7.9f, 14.3f, 12.f, 14.3f)
        .cubicTo(16.1f, 14.3f, 19.2f, 16.4f, 19.2f, 20.0f);
}

void iconBell(IconLayers& l) {
    auto buildDome = [](Path& p) {
        p.moveTo(6.2f, 10.2f);
        addArc(p, 12.f, 10.2f, 5.8f, 180.f, 180.f, false);
        p.cubicTo(17.8f, 13.8f, 19.1f, 15.6f, 20.0f, 16.8f)
            .lineTo(4.0f, 16.8f)
            .cubicTo(4.9f, 15.6f, 6.2f, 13.8f, 6.2f, 10.2f)
            .close();
    };
    buildDome(l.subtleFill);
    buildDome(l.stroke);
    l.stroke.moveTo(12.f, 4.4f).lineTo(12.f, 3.1f);
    addArc(l.stroke, 12.f, 17.6f, 2.2f, 25.f, 130.f, true);
}

void iconLock(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 4.8f, 10.8f, 14.4f, 9.6f }, Corners(2.4f));
    l.stroke.addRoundRect(Rect{ 4.8f, 10.8f, 14.4f, 9.6f }, Corners(2.4f));
    l.stroke.moveTo(7.8f, 10.8f).lineTo(7.8f, 7.6f);
    addArc(l.stroke, 12.f, 7.6f, 4.2f, 180.f, 180.f, false);
    l.stroke.lineTo(16.2f, 10.8f);
    l.fill.addCircle(12.f, 15.6f, 1.35f);
}

void iconEye(IconLayers& l) {
    auto buildLids = [](Path& p) {
        p.moveTo(2.4f, 12.f)
            .cubicTo(5.2f, 6.6f, 8.6f, 5.2f, 12.f, 5.2f)
            .cubicTo(15.4f, 5.2f, 18.8f, 6.6f, 21.6f, 12.f)
            .cubicTo(18.8f, 17.4f, 15.4f, 18.8f, 12.f, 18.8f)
            .cubicTo(8.6f, 18.8f, 5.2f, 17.4f, 2.4f, 12.f)
            .close();
    };
    buildLids(l.subtleFill);
    buildLids(l.stroke);
    l.stroke.addCircle(12.f, 12.f, 3.0f);
    l.fill.addCircle(12.f, 12.f, 1.0f);
}

void iconEyeOff(IconLayers& l) {
    l.stroke.moveTo(2.4f, 12.f)
        .cubicTo(5.2f, 6.6f, 8.6f, 5.2f, 12.f, 5.2f)
        .cubicTo(15.4f, 5.2f, 18.8f, 6.6f, 21.6f, 12.f)
        .cubicTo(18.8f, 17.4f, 15.4f, 18.8f, 12.f, 18.8f)
        .cubicTo(8.6f, 18.8f, 5.2f, 17.4f, 2.4f, 12.f)
        .close();
    l.stroke.addCircle(12.f, 12.f, 2.8f);
    l.stroke.moveTo(3.8f, 3.8f).lineTo(20.2f, 20.2f);
}

void iconCalendar(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.8f, 5.2f, 16.4f, 4.6f }, Corners(2.2f, 2.2f, 0.f, 0.f));
    l.stroke.addRoundRect(Rect{ 3.8f, 5.2f, 16.4f, 15.2f }, Corners(2.4f));
    l.stroke.moveTo(8.2f, 3.2f).lineTo(8.2f, 6.6f);
    l.stroke.moveTo(15.8f, 3.2f).lineTo(15.8f, 6.6f);
    l.stroke.moveTo(3.8f, 9.8f).lineTo(20.2f, 9.8f);
    l.fill.addCircle(8.4f, 13.6f, 1.05f);
    l.fill.addCircle(12.0f, 13.6f, 1.05f);
    l.fill.addCircle(15.6f, 13.6f, 1.05f);
    l.fill.addCircle(8.4f, 17.0f, 1.05f);
    l.fill.addCircle(12.0f, 17.0f, 1.05f);
}

void iconClock(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.0f);
    l.stroke.addCircle(12.f, 12.f, 9.0f);
    l.stroke.moveTo(12.f, 7.0f).lineTo(12.f, 12.f).lineTo(15.6f, 14.1f);
}

void iconStar(IconLayers& l) {
    Point pts[10];
    for (int i = 0; i < 5; ++i) {
        pts[i * 2 + 0] = polar(12.f, 12.4f, 9.4f, -90.f + static_cast<float>(i) * 72.f);
        pts[i * 2 + 1] = polar(12.f, 12.4f, 4.3f, -54.f + static_cast<float>(i) * 72.f);
    }
    addRoundedPolygon(l.subtleFill, pts, 10, 1.2f);
    addRoundedPolygon(l.stroke, pts, 10, 1.2f);
}

void iconHeart(IconLayers& l) {
    auto buildHeart = [](Path& p) {
        p.moveTo(12.f, 7.6f)
            .cubicTo(14.5f, 3.6f, 20.8f, 4.2f, 20.8f, 9.5f)
            .cubicTo(20.8f, 13.8f, 16.5f, 17.2f, 12.f, 20.3f)
            .cubicTo(7.5f, 17.2f, 3.2f, 13.8f, 3.2f, 9.5f)
            .cubicTo(3.2f, 4.2f, 9.5f, 3.6f, 12.f, 7.6f)
            .close();
    };
    buildHeart(l.subtleFill);
    buildHeart(l.stroke);
}

void iconSun(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 4.3f);
    l.stroke.addCircle(12.f, 12.f, 4.3f);
    for (int i = 0; i < 8; ++i) {
        const float deg = static_cast<float>(i) * 45.f;
        const Point a = polar(12.f, 12.f, 7.2f, deg);
        const Point b = polar(12.f, 12.f, 9.6f, deg);
        l.stroke.moveTo(a.x, a.y).lineTo(b.x, b.y);
    }
}

void iconMoon(IconLayers& l) {
    auto buildCrescent = [](Path& p) {
        // 外圆弧 (12,12) r=8.6 从 +10° 扫过 250° 至 -100°，再沿内圆弧平滑合拢
        addArc(p, 12.f, 12.f, 8.6f, 10.f, 250.f, true);
        addArc(p, 17.091f, 6.909f, 7.401f, 207.16f, -144.32f, false);
        p.close();
    };
    buildCrescent(l.subtleFill);
    buildCrescent(l.stroke);
}

void iconUsers(IconLayers& l) {
    l.subtleFill.addCircle(9.2f, 8.2f, 3.4f);
    l.stroke.addCircle(9.2f, 8.2f, 3.4f);
    l.stroke.moveTo(3.0f, 19.6f)
        .cubicTo(3.0f, 16.4f, 5.7f, 14.4f, 9.2f, 14.4f)
        .cubicTo(12.7f, 14.4f, 15.4f, 16.4f, 15.4f, 19.6f);
    l.stroke.addCircle(16.2f, 8.8f, 2.6f);
    l.stroke.moveTo(16.8f, 14.6f).cubicTo(19.2f, 15.2f, 21.0f, 16.9f, 21.0f, 19.6f);
}

void iconUnlock(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 4.8f, 10.8f, 14.4f, 9.6f }, Corners(2.4f));
    l.stroke.addRoundRect(Rect{ 4.8f, 10.8f, 14.4f, 9.6f }, Corners(2.4f));
    l.stroke.moveTo(7.8f, 10.8f).lineTo(7.8f, 7.6f);
    addArc(l.stroke, 12.f, 7.6f, 4.2f, 180.f, 140.f, false);
    l.fill.addCircle(12.f, 15.6f, 1.35f);
}

void iconKey(IconLayers& l) {
    l.subtleFill.addCircle(7.8f, 15.8f, 4.0f);
    l.stroke.addCircle(7.8f, 15.8f, 4.0f);
    l.fill.addCircle(7.8f, 15.8f, 1.2f);
    l.stroke.moveTo(10.6f, 13.0f).lineTo(19.6f, 4.0f);
    l.stroke.moveTo(17.2f, 6.4f).lineTo(19.8f, 9.0f);
    l.stroke.moveTo(14.6f, 9.0f).lineTo(16.8f, 11.2f);
}

void iconBellOff(IconLayers& l) {
    iconBell(l);
    l.stroke.moveTo(3.8f, 3.8f).lineTo(20.2f, 20.2f);
}

void iconAward(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 8.8f, 5.8f);
    l.stroke.addCircle(12.f, 8.8f, 5.8f);
    l.stroke.moveTo(8.6f, 13.6f).lineTo(7.4f, 20.8f).lineTo(12.f, 18.6f).lineTo(16.6f, 20.8f).lineTo(15.4f, 13.6f);
}

void iconFlag(IconLayers& l) {
    auto buildPennant = [](Path& p) {
        p.moveTo(5.2f, 14.6f)
            .cubicTo(8.2f, 12.8f, 11.4f, 15.8f, 14.6f, 14.6f)
            .lineTo(19.2f, 13.0f)
            .lineTo(19.2f, 4.8f)
            .lineTo(14.6f, 6.4f)
            .cubicTo(11.4f, 7.6f, 8.2f, 4.6f, 5.2f, 6.4f)
            .close();
    };
    buildPennant(l.subtleFill);
    buildPennant(l.stroke);
    l.stroke.moveTo(5.2f, 3.6f).lineTo(5.2f, 20.8f);
}

void iconCoffee(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 4.2f, 9.2f, 11.8f, 10.0f }, Corners(1.0f, 1.0f, 4.6f, 4.6f));
    l.stroke.addRoundRect(Rect{ 4.2f, 9.2f, 11.8f, 10.0f }, Corners(1.0f, 1.0f, 4.6f, 4.6f));
    l.stroke.moveTo(16.0f, 10.8f)
        .lineTo(17.8f, 10.8f)
        .cubicTo(19.4f, 10.8f, 20.4f, 12.0f, 20.4f, 13.4f)
        .cubicTo(20.4f, 14.8f, 19.4f, 16.0f, 17.8f, 16.0f)
        .lineTo(16.0f, 16.0f);
    l.stroke.moveTo(7.4f, 4.0f).lineTo(7.4f, 6.4f);
    l.stroke.moveTo(10.2f, 3.4f).lineTo(10.2f, 6.4f);
    l.stroke.moveTo(13.0f, 4.0f).lineTo(13.0f, 6.4f);
}

void iconLightbulb(IconLayers& l) {
    auto buildBulb = [](Path& p) {
        addArc(p, 12.f, 9.8f, 5.8f, 135.f, 270.f, true);
        p.cubicTo(15.2f, 14.6f, 14.8f, 15.4f, 14.6f, 16.8f)
            .lineTo(9.4f, 16.8f)
            .cubicTo(9.2f, 15.4f, 8.8f, 14.6f, 7.9f, 13.9f)
            .close();
    };
    buildBulb(l.subtleFill);
    buildBulb(l.stroke);
    l.stroke.moveTo(9.6f, 19.4f).lineTo(14.4f, 19.4f);
    l.stroke.moveTo(10.6f, 21.2f).lineTo(13.4f, 21.2f);
}

void iconTimer(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 13.2f, 7.4f);
    l.stroke.addCircle(12.f, 13.2f, 7.4f);
    l.stroke.moveTo(9.6f, 3.4f).lineTo(14.4f, 3.4f);
    l.stroke.moveTo(12.f, 3.4f).lineTo(12.f, 5.8f);
    l.stroke.moveTo(17.4f, 7.8f).lineTo(19.2f, 6.0f);
    l.stroke.moveTo(12.f, 13.2f).lineTo(15.2f, 10.0f);
}

void iconCalendarDays(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.8f, 5.2f, 16.4f, 4.6f }, Corners(2.2f, 2.2f, 0.f, 0.f));
    l.stroke.addRoundRect(Rect{ 3.8f, 5.2f, 16.4f, 15.2f }, Corners(2.4f));
    l.stroke.moveTo(8.2f, 3.2f).lineTo(8.2f, 6.6f);
    l.stroke.moveTo(15.8f, 3.2f).lineTo(15.8f, 6.6f);
    l.stroke.moveTo(3.8f, 9.8f).lineTo(20.2f, 9.8f);
    l.fill.addRoundRect(Rect{ 12.2f, 13.0f, 4.6f, 4.2f }, Corners(1.0f));
    l.fill.addCircle(8.2f, 13.6f, 1.0f);
    l.fill.addCircle(8.2f, 17.0f, 1.0f);
}

const IconDef kDefs[] = {
    { L"user", iconUser },
    { L"users", iconUsers },
    { L"bell", iconBell },
    { L"bell-off", iconBellOff },
    { L"lock", iconLock },
    { L"unlock", iconUnlock },
    { L"key", iconKey },
    { L"eye", iconEye },
    { L"eye-off", iconEyeOff },
    { L"calendar", iconCalendar },
    { L"calendar-days", iconCalendarDays },
    { L"clock", iconClock },
    { L"timer", iconTimer },
    { L"star", iconStar },
    { L"heart", iconHeart },
    { L"award", iconAward },
    { L"flag", iconFlag },
    { L"coffee", iconCoffee },
    { L"lightbulb", iconLightbulb },
    { L"sun", iconSun },
    { L"moon", iconMoon },
};

}  // namespace

const IconTable kAccountIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
