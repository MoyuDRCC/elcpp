// 内置矢量图标：通讯、媒体与 AI（21 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconSparkles(IconLayers& l) {
    auto buildDiamond = [](Path& p, float cx, float cy, float r) {
        const float c = r * 0.22f;
        p.moveTo(cx, cy - r)
            .cubicTo(cx + c, cy - c, cx + c, cy - c, cx + r, cy)
            .cubicTo(cx + c, cy + c, cx + c, cy + c, cx, cy + r)
            .cubicTo(cx - c, cy + c, cx - c, cy + c, cx - r, cy)
            .cubicTo(cx - c, cy - c, cx - c, cy - c, cx, cy - r)
            .close();
    };
    buildDiamond(l.subtleFill, 10.6f, 12.6f, 7.4f);
    buildDiamond(l.stroke, 10.6f, 12.6f, 7.4f);
    buildDiamond(l.fill, 18.6f, 5.4f, 2.8f);
}

void iconMail(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.4f, 5.2f, 17.2f, 13.6f }, Corners(2.2f));
    l.stroke.addRoundRect(Rect{ 3.4f, 5.2f, 17.2f, 13.6f }, Corners(2.2f));
    l.stroke.moveTo(4.0f, 6.4f).lineTo(12.f, 12.8f).lineTo(20.0f, 6.4f);
}

void iconMessageSquare(IconLayers& l) {
    auto buildBubble = [](Path& p) {
        p.moveTo(5.4f, 4.0f)
            .lineTo(18.6f, 4.0f)
            .cubicTo(19.7f, 4.0f, 20.6f, 4.9f, 20.6f, 6.0f)
            .lineTo(20.6f, 14.8f)
            .cubicTo(20.6f, 15.9f, 19.7f, 16.8f, 18.6f, 16.8f)
            .lineTo(8.2f, 16.8f)
            .lineTo(3.8f, 20.6f)
            .lineTo(3.8f, 6.0f)
            .cubicTo(3.8f, 4.9f, 4.5f, 4.0f, 5.4f, 4.0f)
            .close();
    };
    buildBubble(l.subtleFill);
    buildBubble(l.stroke);
}

void iconSend(IconLayers& l) {
    const Point plane[4] = { { 20.6f, 3.4f }, { 14.0f, 20.6f }, { 10.6f, 13.4f }, { 3.4f, 10.0f } };
    addRoundedPolygon(l.subtleFill, plane, 4, 0.7f);
    addRoundedPolygon(l.stroke, plane, 4, 0.7f);
    l.stroke.moveTo(20.2f, 3.8f).lineTo(10.6f, 13.4f);
}

void iconPlay(IconLayers& l) {
    const Point tri[3] = { { 7.2f, 4.6f }, { 19.4f, 12.0f }, { 7.2f, 19.4f } };
    addRoundedPolygon(l.subtleFill, tri, 3, 1.4f);
    addRoundedPolygon(l.stroke, tri, 3, 1.4f);
}

void iconPause(IconLayers& l) {
    const Rect left{ 6.2f, 5.0f, 3.8f, 14.0f };
    const Rect right{ 14.0f, 5.0f, 3.8f, 14.0f };
    l.subtleFill.addRoundRect(left, Corners(1.3f));
    l.subtleFill.addRoundRect(right, Corners(1.3f));
    l.stroke.addRoundRect(left, Corners(1.3f));
    l.stroke.addRoundRect(right, Corners(1.3f));
}

void iconVolume2(IconLayers& l) {
    auto buildSpeaker = [](Path& p) {
        p.moveTo(4.0f, 9.4f)
            .lineTo(7.8f, 9.4f)
            .lineTo(12.2f, 5.2f)
            .lineTo(12.2f, 18.8f)
            .lineTo(7.8f, 14.6f)
            .lineTo(4.0f, 14.6f)
            .close();
    };
    buildSpeaker(l.subtleFill);
    buildSpeaker(l.stroke);
    addArc(l.stroke, 12.2f, 12.0f, 4.0f, -45.f, 90.f);
    addArc(l.stroke, 12.2f, 12.0f, 7.4f, -48.f, 96.f);
}

void iconImage(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.6f, 4.2f, 16.8f, 15.6f }, Corners(2.4f));
    l.stroke.addRoundRect(Rect{ 3.6f, 4.2f, 16.8f, 15.6f }, Corners(2.4f));
    l.fill.addCircle(8.6f, 9.2f, 1.5f);
    l.stroke.moveTo(20.4f, 15.6f).lineTo(15.4f, 10.6f).lineTo(6.2f, 19.8f);
}

void iconPalette(IconLayers& l) {
    auto buildPal = [](Path& p) {
        p.moveTo(12.f, 3.0f)
            .cubicTo(17.2f, 3.0f, 21.0f, 6.6f, 21.0f, 11.4f)
            .cubicTo(21.0f, 13.8f, 19.3f, 15.0f, 17.4f, 15.0f)
            .lineTo(15.6f, 15.0f)
            .cubicTo(14.5f, 15.0f, 13.8f, 15.8f, 14.1f, 16.9f)
            .cubicTo(14.6f, 18.5f, 13.8f, 21.0f, 11.8f, 21.0f)
            .cubicTo(6.6f, 21.0f, 3.0f, 17.0f, 3.0f, 11.8f)
            .cubicTo(3.0f, 6.8f, 7.0f, 3.0f, 12.f, 3.0f)
            .close();
    };
    buildPal(l.subtleFill);
    buildPal(l.stroke);
    l.fill.addCircle(8.0f, 10.2f, 1.35f);
    l.fill.addCircle(11.4f, 7.4f, 1.35f);
    l.fill.addCircle(15.6f, 9.2f, 1.35f);
}

void iconBot(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 4.4f, 7.0f, 15.2f, 12.4f }, Corners(3.2f));
    l.stroke.addRoundRect(Rect{ 4.4f, 7.0f, 15.2f, 12.4f }, Corners(3.2f));
    l.stroke.moveTo(12.f, 7.0f).lineTo(12.f, 3.8f);
    l.fill.addCircle(12.f, 3.4f, 1.15f);
    l.stroke.moveTo(2.8f, 13.2f).lineTo(4.4f, 13.2f);
    l.stroke.moveTo(19.6f, 13.2f).lineTo(21.2f, 13.2f);
    l.fill.addCircle(9.2f, 12.6f, 1.25f);
    l.fill.addCircle(14.8f, 12.6f, 1.25f);
    l.stroke.moveTo(9.4f, 16.2f).lineTo(14.6f, 16.2f);
}

void iconWand(IconLayers& l) {
    l.stroke.moveTo(4.4f, 19.6f).lineTo(14.6f, 9.4f);
    auto addStar4 = [](Path& p, float cx, float cy, float r) {
        const float c = r * 0.24f;
        p.moveTo(cx, cy - r)
            .cubicTo(cx + c, cy - c, cx + c, cy - c, cx + r, cy)
            .cubicTo(cx + c, cy + c, cx + c, cy + c, cx, cy + r)
            .cubicTo(cx - c, cy + c, cx - c, cy + c, cx - r, cy)
            .cubicTo(cx - c, cy - c, cx - c, cy - c, cx, cy - r)
            .close();
    };
    addStar4(l.subtleFill, 17.6f, 6.4f, 3.6f);
    addStar4(l.stroke, 17.6f, 6.4f, 3.6f);
}

void iconMic(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 9.0f, 3.2f, 6.0f, 10.6f }, Corners(3.0f));
    l.stroke.addRoundRect(Rect{ 9.0f, 3.2f, 6.0f, 10.6f }, Corners(3.0f));
    addArc(l.stroke, 12.f, 10.8f, 6.2f, 0.f, 180.f);
    l.stroke.moveTo(12.f, 17.0f).lineTo(12.f, 20.6f);
    l.stroke.moveTo(8.4f, 20.6f).lineTo(15.6f, 20.6f);
}

void iconVideo(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.2f, 6.2f, 12.4f, 11.6f }, Corners(2.4f));
    l.stroke.addRoundRect(Rect{ 3.2f, 6.2f, 12.4f, 11.6f }, Corners(2.4f));
    l.stroke.moveTo(15.6f, 10.2f).lineTo(20.6f, 7.2f).lineTo(20.6f, 16.8f).lineTo(15.6f, 13.8f);
}

void iconCamera(IconLayers& l) {
    auto buildCam = [](Path& p) {
        p.moveTo(4.8f, 7.6f)
            .lineTo(7.4f, 7.6f)
            .lineTo(9.0f, 5.0f)
            .lineTo(15.0f, 5.0f)
            .lineTo(16.6f, 7.6f)
            .lineTo(19.2f, 7.6f)
            .cubicTo(20.2f, 7.6f, 21.0f, 8.4f, 21.0f, 9.4f)
            .lineTo(21.0f, 17.6f)
            .cubicTo(21.0f, 18.6f, 20.2f, 19.4f, 19.2f, 19.4f)
            .lineTo(4.8f, 19.4f)
            .cubicTo(3.8f, 19.4f, 3.0f, 18.6f, 3.0f, 17.6f)
            .lineTo(3.0f, 9.4f)
            .cubicTo(3.0f, 8.4f, 3.8f, 7.6f, 4.8f, 7.6f)
            .close();
    };
    buildCam(l.subtleFill);
    buildCam(l.stroke);
    l.stroke.addCircle(12.f, 13.2f, 3.3f);
}

void iconMusic(IconLayers& l) {
    l.subtleFill.addCircle(7.2f, 17.6f, 2.6f);
    l.subtleFill.addCircle(17.2f, 15.6f, 2.6f);
    l.stroke.addCircle(7.2f, 17.6f, 2.6f);
    l.stroke.addCircle(17.2f, 15.6f, 2.6f);
    l.stroke.moveTo(9.8f, 17.6f).lineTo(9.8f, 5.8f).lineTo(19.8f, 4.0f).lineTo(19.8f, 15.6f);
}

void iconVolumeX(IconLayers& l) {
    auto buildSpeaker = [](Path& p) {
        p.moveTo(3.6f, 9.4f)
            .lineTo(7.4f, 9.4f)
            .lineTo(11.8f, 5.2f)
            .lineTo(11.8f, 18.8f)
            .lineTo(7.4f, 14.6f)
            .lineTo(3.6f, 14.6f)
            .close();
    };
    buildSpeaker(l.subtleFill);
    buildSpeaker(l.stroke);
    l.stroke.moveTo(15.6f, 9.4f).lineTo(20.4f, 14.2f);
    l.stroke.moveTo(20.4f, 9.4f).lineTo(15.6f, 14.2f);
}

void iconSkipBack(IconLayers& l) {
    const Point tri[3] = { { 18.6f, 5.4f }, { 8.6f, 12.0f }, { 18.6f, 18.6f } };
    addRoundedPolygon(l.subtleFill, tri, 3, 1.0f);
    addRoundedPolygon(l.stroke, tri, 3, 1.0f);
    l.stroke.moveTo(5.4f, 5.8f).lineTo(5.4f, 18.2f);
}

void iconSkipForward(IconLayers& l) {
    const Point tri[3] = { { 5.4f, 5.4f }, { 15.4f, 12.0f }, { 5.4f, 18.6f } };
    addRoundedPolygon(l.subtleFill, tri, 3, 1.0f);
    addRoundedPolygon(l.stroke, tri, 3, 1.0f);
    l.stroke.moveTo(18.6f, 5.8f).lineTo(18.6f, 18.2f);
}

void iconHeadphones(IconLayers& l) {
    addArc(l.stroke, 12.f, 12.6f, 8.2f, 180.f, 180.f);
    const Rect leftCup{ 3.6f, 12.8f, 3.8f, 6.8f };
    const Rect rightCup{ 16.6f, 12.8f, 3.8f, 6.8f };
    l.subtleFill.addRoundRect(leftCup, Corners(1.6f));
    l.subtleFill.addRoundRect(rightCup, Corners(1.6f));
    l.stroke.addRoundRect(leftCup, Corners(1.6f));
    l.stroke.addRoundRect(rightCup, Corners(1.6f));
}

void iconAtSign(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 3.8f);
    l.stroke.addCircle(12.f, 12.f, 3.8f);
    l.stroke.moveTo(15.8f, 8.4f)
        .lineTo(15.8f, 14.2f)
        .cubicTo(15.8f, 15.8f, 17.6f, 16.4f, 19.0f, 15.4f)
        .cubicTo(20.6f, 14.2f, 21.0f, 11.8f, 20.6f, 9.6f);
    addArc(l.stroke, 12.f, 12.f, 8.8f, -15.f, -290.f, false);
}

void iconMessageCircle(IconLayers& l) {
    auto build = [](Path& p) {
        addArc(p, 12.2f, 11.6f, 8.0f, 150.f, 295.f, true);
        p.lineTo(4.0f, 19.8f).close();
    };
    build(l.subtleFill);
    build(l.stroke);
}

const IconDef kDefs[] = {
    { L"bot", iconBot },
    { L"wand", iconWand },
    { L"sparkles", iconSparkles },
    { L"mail", iconMail },
    { L"at-sign", iconAtSign },
    { L"message-square", iconMessageSquare },
    { L"message-circle", iconMessageCircle },
    { L"send", iconSend },
    { L"mic", iconMic },
    { L"video", iconVideo },
    { L"camera", iconCamera },
    { L"image", iconImage },
    { L"music", iconMusic },
    { L"headphones", iconHeadphones },
    { L"play", iconPlay },
    { L"pause", iconPause },
    { L"skip-back", iconSkipBack },
    { L"skip-forward", iconSkipForward },
    { L"volume-2", iconVolume2 },
    { L"volume-x", iconVolumeX },
    { L"palette", iconPalette },
};

}  // namespace

const IconTable kMediaIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
