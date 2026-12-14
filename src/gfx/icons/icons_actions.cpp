// 内置矢量图标：操作与编辑（31 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconCopy(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 8.8f, 8.8f, 11.4f, 11.4f }, Corners(2.2f));
    l.stroke.addRoundRect(Rect{ 8.8f, 8.8f, 11.4f, 11.4f }, Corners(2.2f));
    l.stroke.moveTo(6.2f, 15.2f)
        .lineTo(5.8f, 15.2f)
        .cubicTo(4.7f, 15.2f, 3.8f, 14.3f, 3.8f, 13.2f)
        .lineTo(3.8f, 5.8f)
        .cubicTo(3.8f, 4.7f, 4.7f, 3.8f, 5.8f, 3.8f)
        .lineTo(13.2f, 3.8f)
        .cubicTo(14.3f, 3.8f, 15.2f, 4.7f, 15.2f, 5.8f)
        .lineTo(15.2f, 6.2f);
}

void iconTrash(IconLayers& l) {
    l.subtleFill.moveTo(6.2f, 6.8f).lineTo(17.8f, 6.8f).lineTo(16.8f, 19.6f).lineTo(7.2f, 19.6f).close();
    l.stroke.moveTo(4.2f, 6.8f).lineTo(19.8f, 6.8f);
    l.stroke.moveTo(9.0f, 6.8f)
        .lineTo(9.0f, 4.8f)
        .cubicTo(9.0f, 4.2f, 9.5f, 3.8f, 10.1f, 3.8f)
        .lineTo(13.9f, 3.8f)
        .cubicTo(14.5f, 3.8f, 15.0f, 4.2f, 15.0f, 4.8f)
        .lineTo(15.0f, 6.8f);
    l.stroke.moveTo(6.2f, 6.8f)
        .lineTo(7.1f, 18.6f)
        .cubicTo(7.2f, 19.5f, 7.9f, 20.2f, 8.8f, 20.2f)
        .lineTo(15.2f, 20.2f)
        .cubicTo(16.1f, 20.2f, 16.8f, 19.5f, 16.9f, 18.6f)
        .lineTo(17.8f, 6.8f);
    l.stroke.moveTo(10.2f, 10.8f).lineTo(10.5f, 16.2f);
    l.stroke.moveTo(13.8f, 10.8f).lineTo(13.5f, 16.2f);
}

void iconEdit(IconLayers& l) {
    auto buildPen = [](Path& p) {
        p.moveTo(16.2f, 4.0f)
            .cubicTo(16.8f, 3.4f, 17.8f, 3.4f, 18.4f, 4.0f)
            .lineTo(20.0f, 5.6f)
            .cubicTo(20.6f, 6.2f, 20.6f, 7.2f, 20.0f, 7.8f)
            .lineTo(8.8f, 19.0f)
            .lineTo(4.0f, 20.0f)
            .lineTo(5.0f, 15.2f)
            .close();
    };
    buildPen(l.subtleFill);
    buildPen(l.stroke);
    l.stroke.moveTo(14.0f, 6.2f).lineTo(17.8f, 10.0f);
}

void iconDownload(IconLayers& l) {
    l.stroke.moveTo(4.2f, 15.2f)
        .lineTo(4.2f, 17.8f)
        .cubicTo(4.2f, 19.0f, 5.1f, 19.8f, 6.2f, 19.8f)
        .lineTo(17.8f, 19.8f)
        .cubicTo(18.9f, 19.8f, 19.8f, 19.0f, 19.8f, 17.8f)
        .lineTo(19.8f, 15.2f);
    l.stroke.moveTo(12.f, 4.2f).lineTo(12.f, 15.0f);
    l.stroke.moveTo(7.8f, 10.8f).lineTo(12.f, 15.0f).lineTo(16.2f, 10.8f);
}

void iconUpload(IconLayers& l) {
    l.stroke.moveTo(4.2f, 15.2f)
        .lineTo(4.2f, 17.8f)
        .cubicTo(4.2f, 19.0f, 5.1f, 19.8f, 6.2f, 19.8f)
        .lineTo(17.8f, 19.8f)
        .cubicTo(18.9f, 19.8f, 19.8f, 19.0f, 19.8f, 17.8f)
        .lineTo(19.8f, 15.2f);
    l.stroke.moveTo(12.f, 15.0f).lineTo(12.f, 4.2f);
    l.stroke.moveTo(7.8f, 8.4f).lineTo(12.f, 4.2f).lineTo(16.2f, 8.4f);
}

void iconFilter(IconLayers& l) {
    const Point funnel[6] = {
        { 3.5f, 4.5f }, { 20.5f, 4.5f }, { 14.0f, 12.2f }, { 14.0f, 18.6f }, { 10.0f, 20.2f }, { 10.0f, 12.2f },
    };
    addRoundedPolygon(l.subtleFill, funnel, 6, 1.2f);
    addRoundedPolygon(l.stroke, funnel, 6, 1.2f);
}

void iconLink(IconLayers& l) {
    l.stroke.moveTo(10.2f, 13.8f)
        .cubicTo(9.0f, 12.6f, 9.0f, 10.6f, 10.2f, 9.4f)
        .lineTo(14.0f, 5.6f)
        .cubicTo(15.4f, 4.2f, 17.8f, 4.2f, 19.2f, 5.6f)
        .cubicTo(20.6f, 7.0f, 20.6f, 9.4f, 19.2f, 10.8f)
        .lineTo(16.8f, 13.2f);
    l.stroke.moveTo(13.8f, 10.2f)
        .cubicTo(15.0f, 11.4f, 15.0f, 13.4f, 13.8f, 14.6f)
        .lineTo(10.0f, 18.4f)
        .cubicTo(8.6f, 19.8f, 6.2f, 19.8f, 4.8f, 18.4f)
        .cubicTo(3.4f, 17.0f, 3.4f, 14.6f, 4.8f, 13.2f)
        .lineTo(7.2f, 10.8f);
}

void iconSave(IconLayers& l) {
    auto buildDisk = [](Path& p) {
        p.moveTo(5.6f, 3.8f)
            .lineTo(15.6f, 3.8f)
            .lineTo(20.2f, 8.4f)
            .lineTo(20.2f, 18.4f)
            .cubicTo(20.2f, 19.4f, 19.4f, 20.2f, 18.4f, 20.2f)
            .lineTo(5.6f, 20.2f)
            .cubicTo(4.6f, 20.2f, 3.8f, 19.4f, 3.8f, 18.4f)
            .lineTo(3.8f, 5.6f)
            .cubicTo(3.8f, 4.6f, 4.6f, 3.8f, 5.6f, 3.8f)
            .close();
    };
    buildDisk(l.subtleFill);
    buildDisk(l.stroke);
    l.stroke.moveTo(7.6f, 20.2f).lineTo(7.6f, 13.4f).lineTo(16.4f, 13.4f).lineTo(16.4f, 20.2f);
    l.stroke.moveTo(8.0f, 3.8f).lineTo(8.0f, 8.0f).lineTo(14.4f, 8.0f);
}

void iconShare(IconLayers& l) {
    l.stroke.moveTo(4.5f, 12.5f)
        .lineTo(4.5f, 18.2f)
        .cubicTo(4.5f, 19.3f, 5.4f, 20.2f, 6.5f, 20.2f)
        .lineTo(17.5f, 20.2f)
        .cubicTo(18.6f, 20.2f, 19.5f, 19.3f, 19.5f, 18.2f)
        .lineTo(19.5f, 12.5f);
    l.stroke.moveTo(12.f, 15.0f).lineTo(12.f, 3.8f);
    l.stroke.moveTo(8.0f, 7.6f).lineTo(12.f, 3.8f).lineTo(16.0f, 7.6f);
}

void iconClipboard(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 5.0f, 4.8f, 14.0f, 16.0f }, Corners(2.2f));
    l.stroke.addRoundRect(Rect{ 8.4f, 2.8f, 7.2f, 3.4f }, Corners(1.4f));
    l.stroke.moveTo(8.4f, 4.8f)
        .lineTo(6.8f, 4.8f)
        .cubicTo(5.8f, 4.8f, 5.0f, 5.6f, 5.0f, 6.6f)
        .lineTo(5.0f, 19.0f)
        .cubicTo(5.0f, 20.0f, 5.8f, 20.8f, 6.8f, 20.8f)
        .lineTo(17.2f, 20.8f)
        .cubicTo(18.2f, 20.8f, 19.0f, 20.0f, 19.0f, 19.0f)
        .lineTo(19.0f, 6.6f)
        .cubicTo(19.0f, 5.6f, 18.2f, 4.8f, 17.2f, 4.8f)
        .lineTo(15.6f, 4.8f);
}

void iconClipboardCheck(IconLayers& l) {
    iconClipboard(l);
    l.stroke.moveTo(8.8f, 13.4f).lineTo(11.0f, 15.6f).lineTo(15.4f, 10.8f);
}

void iconZoomIn(IconLayers& l) {
    iconSearch(l);
    l.stroke.moveTo(10.6f, 8.0f).lineTo(10.6f, 13.2f);
    l.stroke.moveTo(8.0f, 10.6f).lineTo(13.2f, 10.6f);
}

void iconZoomOut(IconLayers& l) {
    iconSearch(l);
    l.stroke.moveTo(8.0f, 10.6f).lineTo(13.2f, 10.6f);
}

void iconPaperclip(IconLayers& l) {
    l.stroke.moveTo(19.2f, 11.6f)
        .lineTo(11.8f, 19.0f)
        .cubicTo(9.8f, 21.0f, 6.6f, 21.0f, 4.6f, 19.0f)
        .cubicTo(2.6f, 17.0f, 2.6f, 13.8f, 4.6f, 11.8f)
        .lineTo(12.8f, 3.6f)
        .cubicTo(14.1f, 2.3f, 16.3f, 2.3f, 17.6f, 3.6f)
        .cubicTo(18.9f, 4.9f, 18.9f, 7.1f, 17.6f, 8.4f)
        .lineTo(9.6f, 16.4f)
        .cubicTo(8.9f, 17.1f, 7.7f, 17.1f, 7.0f, 16.4f)
        .cubicTo(6.3f, 15.7f, 6.3f, 14.5f, 7.0f, 13.8f)
        .lineTo(14.0f, 6.8f);
}

void iconBookmark(IconLayers& l) {
    auto buildMark = [](Path& p) {
        p.moveTo(6.0f, 4.8f)
            .cubicTo(6.0f, 3.8f, 6.8f, 3.0f, 7.8f, 3.0f)
            .lineTo(16.2f, 3.0f)
            .cubicTo(17.2f, 3.0f, 18.0f, 3.8f, 18.0f, 4.8f)
            .lineTo(18.0f, 20.6f)
            .lineTo(12.0f, 16.4f)
            .lineTo(6.0f, 20.6f)
            .close();
    };
    buildMark(l.subtleFill);
    buildMark(l.stroke);
}

void iconTag(IconLayers& l) {
    const Point tag[5] = { { 3.5f, 3.5f }, { 11.6f, 3.5f }, { 20.5f, 12.4f }, { 12.4f, 20.5f }, { 3.5f, 11.6f } };
    addRoundedPolygon(l.subtleFill, tag, 5, 1.6f);
    addRoundedPolygon(l.stroke, tag, 5, 1.6f);
    l.fill.addCircle(8.0f, 8.0f, 1.4f);
}

void iconRotateCw(IconLayers& l) {
    addArc(l.stroke, 12.f, 12.f, 7.8f, -25.f, -300.f);
    l.stroke.moveTo(19.8f, 4.8f).lineTo(19.5f, 9.4f).lineTo(14.9f, 9.0f);
}

void iconUndo2(IconLayers& l) {
    l.stroke.moveTo(4.6f, 9.2f)
        .lineTo(14.6f, 9.2f);
    addArc(l.stroke, 14.6f, 13.6f, 4.4f, -90.f, 180.f, false);
    l.stroke.lineTo(9.0f, 18.0f);
    l.stroke.moveTo(8.6f, 5.2f).lineTo(4.6f, 9.2f).lineTo(8.6f, 13.2f);
}

void iconRedo2(IconLayers& l) {
    l.stroke.moveTo(19.4f, 9.2f)
        .lineTo(9.4f, 9.2f);
    addArc(l.stroke, 9.4f, 13.6f, 4.4f, -90.f, -180.f, false);
    l.stroke.lineTo(15.0f, 18.0f);
    l.stroke.moveTo(15.4f, 5.2f).lineTo(19.4f, 9.2f).lineTo(15.4f, 13.2f);
}

void iconScissors(IconLayers& l) {
    l.subtleFill.addCircle(6.4f, 6.4f, 2.7f);
    l.subtleFill.addCircle(6.4f, 17.6f, 2.7f);
    l.stroke.addCircle(6.4f, 6.4f, 2.7f);
    l.stroke.addCircle(6.4f, 17.6f, 2.7f);
    l.stroke.moveTo(8.3f, 8.3f).lineTo(19.6f, 19.6f);
    l.stroke.moveTo(14.0f, 10.0f).lineTo(19.6f, 4.4f);
    l.stroke.moveTo(8.3f, 15.7f).lineTo(11.6f, 12.4f);
}

void iconEraser(IconLayers& l) {
    const Point body[6] = {
        { 14.2f, 3.6f }, { 20.4f, 9.8f }, { 10.4f, 19.8f }, { 6.0f, 19.8f }, { 3.6f, 17.4f }, { 3.6f, 14.2f },
    };
    const Point topHalf[4] = { { 14.2f, 3.6f }, { 20.4f, 9.8f }, { 14.6f, 15.6f }, { 8.4f, 9.4f } };
    addRoundedPolygon(l.subtleFill, topHalf, 4, 0.8f);
    addRoundedPolygon(l.stroke, body, 6, 1.3f);
    l.stroke.moveTo(8.4f, 9.4f).lineTo(14.6f, 15.6f);
    l.stroke.moveTo(10.4f, 19.8f).lineTo(20.4f, 19.8f);
}

void iconPin(IconLayers& l) {
    auto buildHead = [](Path& p) {
        p.moveTo(8.2f, 4.0f)
            .lineTo(15.8f, 4.0f)
            .lineTo(14.8f, 10.6f)
            .lineTo(17.6f, 14.0f)
            .lineTo(6.4f, 14.0f)
            .lineTo(9.2f, 10.6f)
            .close();
    };
    buildHead(l.subtleFill);
    buildHead(l.stroke);
    l.stroke.moveTo(12.f, 14.0f).lineTo(12.f, 20.6f);
}

void iconArchive(IconLayers& l) {
    const Rect lid{ 3.2f, 4.0f, 17.6f, 4.4f };
    l.subtleFill.addRoundRect(lid, Corners(1.5f));
    l.stroke.addRoundRect(lid, Corners(1.5f));
    l.stroke.moveTo(4.6f, 8.4f)
        .lineTo(4.6f, 18.2f)
        .cubicTo(4.6f, 19.2f, 5.4f, 20.0f, 6.4f, 20.0f)
        .lineTo(17.6f, 20.0f)
        .cubicTo(18.6f, 20.0f, 19.4f, 19.2f, 19.4f, 18.2f)
        .lineTo(19.4f, 8.4f);
    l.stroke.moveTo(10.0f, 12.6f).lineTo(14.0f, 12.6f);
}

void iconArrowUpDown(IconLayers& l) {
    l.stroke.moveTo(7.5f, 19.0f).lineTo(7.5f, 5.0f);
    l.stroke.moveTo(4.2f, 8.3f).lineTo(7.5f, 5.0f).lineTo(10.8f, 8.3f);
    l.stroke.moveTo(16.5f, 5.0f).lineTo(16.5f, 19.0f);
    l.stroke.moveTo(13.2f, 15.7f).lineTo(16.5f, 19.0f).lineTo(19.8f, 15.7f);
}

void iconCheckSquare(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.8f, 3.8f, 16.4f, 16.4f }, Corners(2.6f));
    l.stroke.addRoundRect(Rect{ 3.8f, 3.8f, 16.4f, 16.4f }, Corners(2.6f));
    l.stroke.moveTo(8.0f, 12.4f).lineTo(10.8f, 15.2f).lineTo(16.2f, 9.4f);
}

void iconMousePointer(IconLayers& l) {
    const Point ptr[4] = { { 4.8f, 4.0f }, { 19.0f, 10.6f }, { 12.6f, 12.6f }, { 10.6f, 19.0f } };
    addRoundedPolygon(l.subtleFill, ptr, 4, 0.8f);
    addRoundedPolygon(l.stroke, ptr, 4, 0.8f);
    l.stroke.moveTo(13.2f, 13.2f).lineTo(19.2f, 19.2f);
}

void iconType(IconLayers& l) {
    l.stroke.moveTo(4.8f, 7.6f).lineTo(4.8f, 5.0f).lineTo(19.2f, 5.0f).lineTo(19.2f, 7.6f);
    l.stroke.moveTo(12.0f, 5.0f).lineTo(12.0f, 19.2f);
    l.stroke.moveTo(8.8f, 19.2f).lineTo(15.2f, 19.2f);
}

void iconTextCursorInput(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.0f, 6.8f, 18.0f, 10.4f }, Corners(2.4f));
    l.stroke.moveTo(5.6f, 6.8f)
        .lineTo(5.0f, 6.8f)
        .cubicTo(3.9f, 6.8f, 3.0f, 7.7f, 3.0f, 8.8f)
        .lineTo(3.0f, 15.2f)
        .cubicTo(3.0f, 16.3f, 3.9f, 17.2f, 5.0f, 17.2f)
        .lineTo(5.6f, 17.2f);
    l.stroke.moveTo(11.6f, 6.8f)
        .lineTo(19.0f, 6.8f)
        .cubicTo(20.1f, 6.8f, 21.0f, 7.7f, 21.0f, 8.8f)
        .lineTo(21.0f, 15.2f)
        .cubicTo(21.0f, 16.3f, 20.1f, 17.2f, 19.0f, 17.2f)
        .lineTo(11.6f, 17.2f);
    l.stroke.moveTo(8.6f, 4.0f).lineTo(8.6f, 20.0f);
    l.stroke.moveTo(6.6f, 4.0f).lineTo(10.6f, 4.0f);
    l.stroke.moveTo(6.6f, 20.0f).lineTo(10.6f, 20.0f);
}

void iconPaintbrush(IconLayers& l) {
    auto buildTip = [](Path& p) {
        p.moveTo(9.4f, 14.6f)
            .cubicTo(7.4f, 14.4f, 5.8f, 15.8f, 5.2f, 17.6f)
            .cubicTo(4.8f, 18.8f, 4.0f, 19.6f, 3.4f, 20.0f)
            .cubicTo(5.6f, 20.6f, 8.6f, 20.4f, 10.2f, 18.8f)
            .cubicTo(11.4f, 17.6f, 11.2f, 15.6f, 9.4f, 14.6f)
            .close();
    };
    buildTip(l.subtleFill);
    buildTip(l.stroke);
    l.stroke.moveTo(10.2f, 13.8f)
        .lineTo(18.0f, 4.6f)
        .cubicTo(18.7f, 3.8f, 19.9f, 3.8f, 20.5f, 4.4f)
        .cubicTo(21.1f, 5.0f, 21.1f, 6.2f, 20.3f, 6.9f)
        .lineTo(11.2f, 14.8f);
}

void iconStamp(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 4.0f, 13.6f, 16.0f, 3.8f }, Corners(1.6f));
    l.stroke.addRoundRect(Rect{ 4.0f, 13.6f, 16.0f, 3.8f }, Corners(1.6f));
    l.subtleFill.addCircle(12.0f, 6.6f, 2.8f);
    l.stroke.moveTo(10.2f, 13.6f)
        .lineTo(10.6f, 9.2f)
        .cubicTo(9.4f, 8.6f, 8.8f, 7.5f, 9.0f, 6.2f)
        .cubicTo(9.2f, 4.6f, 10.5f, 3.6f, 12.0f, 3.6f)
        .cubicTo(13.5f, 3.6f, 14.8f, 4.6f, 15.0f, 6.2f)
        .cubicTo(15.2f, 7.5f, 14.6f, 8.6f, 13.4f, 9.2f)
        .lineTo(13.8f, 13.6f);
    l.stroke.moveTo(5.0f, 20.4f).lineTo(19.0f, 20.4f);
}

void iconTags(IconLayers& l) {
    const Point front[5] = {
        { 3.0f, 4.6f }, { 9.8f, 4.6f }, { 17.2f, 12.0f }, { 10.4f, 18.8f }, { 3.0f, 11.4f },
    };
    addRoundedPolygon(l.subtleFill, front, 5, 1.4f);
    addRoundedPolygon(l.stroke, front, 5, 1.4f);
    l.fill.addCircle(6.8f, 8.4f, 1.25f);
    l.stroke.moveTo(13.4f, 4.6f).lineTo(20.6f, 11.8f).cubicTo(21.1f, 12.3f, 21.1f, 13.1f, 20.6f, 13.6f).lineTo(14.8f, 19.4f);
}

const IconDef kDefs[] = {
    { L"rotate-cw", iconRotateCw },
    { L"undo-2", iconUndo2 },
    { L"redo-2", iconRedo2 },
    { L"copy", iconCopy },
    { L"clipboard", iconClipboard },
    { L"clipboard-check", iconClipboardCheck },
    { L"edit", iconEdit },
    { L"scissors", iconScissors },
    { L"eraser", iconEraser },
    { L"save", iconSave },
    { L"trash", iconTrash },
    { L"download", iconDownload },
    { L"upload", iconUpload },
    { L"share", iconShare },
    { L"link", iconLink },
    { L"paperclip", iconPaperclip },
    { L"pin", iconPin },
    { L"bookmark", iconBookmark },
    { L"tag", iconTag },
    { L"tags", iconTags },
    { L"filter", iconFilter },
    { L"archive", iconArchive },
    { L"arrow-up-down", iconArrowUpDown },
    { L"check-square", iconCheckSquare },
    { L"zoom-in", iconZoomIn },
    { L"zoom-out", iconZoomOut },
    { L"mouse-pointer", iconMousePointer },
    { L"type", iconType },
    { L"text-cursor-input", iconTextCursorInput },
    { L"paintbrush", iconPaintbrush },
    { L"stamp", iconStamp },
};

}  // namespace

const IconTable kActionIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
