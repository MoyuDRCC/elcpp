// 内置矢量图标：开发与数据（21 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconCode(IconLayers& l) {
    l.stroke.moveTo(8.2f, 7.4f).lineTo(3.6f, 12.f).lineTo(8.2f, 16.6f);
    l.stroke.moveTo(15.8f, 7.4f).lineTo(20.4f, 12.f).lineTo(15.8f, 16.6f);
    l.stroke.moveTo(13.8f, 5.2f).lineTo(10.2f, 18.8f);
}

void iconTerminal(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.2f, 4.6f, 17.6f, 14.8f }, Corners(2.4f));
    l.stroke.addRoundRect(Rect{ 3.2f, 4.6f, 17.6f, 14.8f }, Corners(2.4f));
    l.stroke.moveTo(7.0f, 9.2f).lineTo(10.6f, 12.2f).lineTo(7.0f, 15.2f);
    l.stroke.moveTo(12.6f, 15.2f).lineTo(16.8f, 15.2f);
}

void iconDatabase(IconLayers& l) {
    auto addEllipse = [](Path& p, float cx, float cy, float rx, float ry) {
        constexpr float k = 0.55228475f;
        p.moveTo(cx, cy - ry)
            .cubicTo(cx + rx * k, cy - ry, cx + rx, cy - ry * k, cx + rx, cy)
            .cubicTo(cx + rx, cy + ry * k, cx + rx * k, cy + ry, cx, cy + ry)
            .cubicTo(cx - rx * k, cy + ry, cx - rx, cy + ry * k, cx - rx, cy)
            .cubicTo(cx - rx, cy - ry * k, cx - rx * k, cy - ry, cx, cy - ry)
            .close();
    };
    addEllipse(l.subtleFill, 12.f, 6.2f, 7.4f, 2.8f);
    addEllipse(l.stroke, 12.f, 6.2f, 7.4f, 2.8f);
    l.stroke.moveTo(4.6f, 6.2f).lineTo(4.6f, 17.8f)
        .cubicTo(4.6f, 19.3f, 7.9f, 20.6f, 12.f, 20.6f)
        .cubicTo(16.1f, 20.6f, 19.4f, 19.3f, 19.4f, 17.8f)
        .lineTo(19.4f, 6.2f);
    l.stroke.moveTo(4.6f, 12.0f)
        .cubicTo(4.6f, 13.5f, 7.9f, 14.8f, 12.f, 14.8f)
        .cubicTo(16.1f, 14.8f, 19.4f, 13.5f, 19.4f, 12.0f);
}

void iconServer(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.6f, 3.8f, 16.8f, 6.8f }, Corners(2.0f));
    l.subtleFill.addRoundRect(Rect{ 3.6f, 13.4f, 16.8f, 6.8f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 3.6f, 3.8f, 16.8f, 6.8f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 3.6f, 13.4f, 16.8f, 6.8f }, Corners(2.0f));
    l.fill.addCircle(7.0f, 7.2f, 1.15f);
    l.fill.addCircle(7.0f, 16.8f, 1.15f);
    l.stroke.moveTo(11.0f, 7.2f).lineTo(17.2f, 7.2f);
    l.stroke.moveTo(11.0f, 16.8f).lineTo(17.2f, 16.8f);
}

void iconCpu(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 6.0f, 6.0f, 12.0f, 12.0f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 6.0f, 6.0f, 12.0f, 12.0f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 9.6f, 9.6f, 4.8f, 4.8f }, Corners(0.8f));
    for (float t : { 9.0f, 12.0f, 15.0f }) {
        l.stroke.moveTo(t, 3.2f).lineTo(t, 6.0f);
        l.stroke.moveTo(t, 18.0f).lineTo(t, 20.8f);
        l.stroke.moveTo(3.2f, t).lineTo(6.0f, t);
        l.stroke.moveTo(18.0f, t).lineTo(20.8f, t);
    }
}

void iconGitBranch(IconLayers& l) {
    l.subtleFill.addCircle(6.4f, 6.2f, 2.6f);
    l.subtleFill.addCircle(17.6f, 7.6f, 2.6f);
    l.subtleFill.addCircle(6.4f, 17.8f, 2.6f);
    l.stroke.addCircle(6.4f, 6.2f, 2.6f);
    l.stroke.addCircle(17.6f, 7.6f, 2.6f);
    l.stroke.addCircle(6.4f, 17.8f, 2.6f);
    l.stroke.moveTo(6.4f, 8.8f).lineTo(6.4f, 15.2f);
    l.stroke.moveTo(17.6f, 10.2f).cubicTo(17.6f, 15.0f, 12.2f, 15.6f, 8.6f, 16.6f);
}

void iconPackage(IconLayers& l) {
    const Point hex[6] = {
        { 12.f, 2.8f }, { 20.0f, 7.4f }, { 20.0f, 16.6f }, { 12.f, 21.2f }, { 4.0f, 16.6f }, { 4.0f, 7.4f },
    };
    addRoundedPolygon(l.subtleFill, hex, 6, 1.0f);
    addRoundedPolygon(l.stroke, hex, 6, 1.0f);
    l.stroke.moveTo(4.4f, 7.6f).lineTo(12.f, 12.0f).lineTo(19.6f, 7.6f);
    l.stroke.moveTo(12.f, 12.0f).lineTo(12.f, 20.8f);
    l.stroke.moveTo(8.0f, 5.1f).lineTo(16.0f, 9.7f);
}

void iconGlobe(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 9.2f);
    l.stroke.addCircle(12.f, 12.f, 9.2f);
    l.stroke.moveTo(2.8f, 12.f).lineTo(21.2f, 12.f);
    l.stroke.moveTo(12.f, 2.8f)
        .cubicTo(15.2f, 6.2f, 15.2f, 17.8f, 12.f, 21.2f)
        .cubicTo(8.8f, 17.8f, 8.8f, 6.2f, 12.f, 2.8f)
        .close();
}

void iconCloud(IconLayers& l) {
    auto buildCloud = [](Path& p) {
        p.moveTo(7.0f, 18.6f)
            .cubicTo(4.4f, 18.6f, 2.8f, 16.8f, 2.8f, 14.3f)
            .cubicTo(2.8f, 12.1f, 4.2f, 10.4f, 6.4f, 10.1f)
            .cubicTo(7.1f, 6.8f, 9.9f, 4.8f, 13.0f, 4.8f)
            .cubicTo(16.6f, 4.8f, 19.2f, 7.6f, 19.0f, 11.2f)
            .cubicTo(20.6f, 11.7f, 21.4f, 13.1f, 21.4f, 14.8f)
            .cubicTo(21.4f, 17.0f, 19.8f, 18.6f, 17.4f, 18.6f)
            .close();
    };
    buildCloud(l.subtleFill);
    buildCloud(l.stroke);
}

void iconGitCommit(IconLayers& l) {
    l.subtleFill.addCircle(12.f, 12.f, 3.2f);
    l.stroke.addCircle(12.f, 12.f, 3.2f);
    l.stroke.moveTo(3.4f, 12.f).lineTo(8.8f, 12.f);
    l.stroke.moveTo(15.2f, 12.f).lineTo(20.6f, 12.f);
}

void iconGitMerge(IconLayers& l) {
    l.subtleFill.addCircle(6.4f, 6.2f, 2.6f);
    l.subtleFill.addCircle(17.6f, 17.8f, 2.6f);
    l.stroke.addCircle(6.4f, 6.2f, 2.6f);
    l.stroke.addCircle(17.6f, 17.8f, 2.6f);
    l.stroke.moveTo(6.4f, 8.8f).lineTo(6.4f, 19.6f);
    l.stroke.moveTo(6.4f, 9.4f).cubicTo(7.4f, 14.2f, 11.2f, 17.6f, 15.0f, 17.8f);
}

void iconGitPullRequest(IconLayers& l) {
    l.subtleFill.addCircle(6.4f, 6.2f, 2.5f);
    l.subtleFill.addCircle(6.4f, 17.8f, 2.5f);
    l.subtleFill.addCircle(17.6f, 17.8f, 2.5f);
    l.stroke.addCircle(6.4f, 6.2f, 2.5f);
    l.stroke.addCircle(6.4f, 17.8f, 2.5f);
    l.stroke.addCircle(17.6f, 17.8f, 2.5f);
    l.stroke.moveTo(6.4f, 8.7f).lineTo(6.4f, 15.3f);
    l.stroke.moveTo(17.6f, 15.3f)
        .lineTo(17.6f, 8.8f)
        .cubicTo(17.6f, 7.2f, 16.4f, 6.2f, 14.8f, 6.2f)
        .lineTo(12.6f, 6.2f);
    l.stroke.moveTo(14.8f, 4.0f).lineTo(12.6f, 6.2f).lineTo(14.8f, 8.4f);
}

void iconBraces(IconLayers& l) {
    l.stroke.moveTo(8.8f, 4.0f)
        .cubicTo(7.2f, 4.0f, 6.6f, 4.8f, 6.6f, 6.2f)
        .lineTo(6.6f, 9.6f)
        .cubicTo(6.6f, 10.8f, 5.8f, 11.6f, 4.4f, 12.0f)
        .cubicTo(5.8f, 12.4f, 6.6f, 13.2f, 6.6f, 14.4f)
        .lineTo(6.6f, 17.8f)
        .cubicTo(6.6f, 19.2f, 7.2f, 20.0f, 8.8f, 20.0f);
    l.stroke.moveTo(15.2f, 4.0f)
        .cubicTo(16.8f, 4.0f, 17.4f, 4.8f, 17.4f, 6.2f)
        .lineTo(17.4f, 9.6f)
        .cubicTo(17.4f, 10.8f, 18.2f, 11.6f, 19.6f, 12.0f)
        .cubicTo(18.2f, 12.4f, 17.4f, 13.2f, 17.4f, 14.4f)
        .lineTo(17.4f, 17.8f)
        .cubicTo(17.4f, 19.2f, 16.8f, 20.0f, 15.2f, 20.0f);
}

void iconBrackets(IconLayers& l) {
    l.stroke.moveTo(8.8f, 4.2f).lineTo(5.8f, 4.2f).lineTo(5.8f, 19.8f).lineTo(8.8f, 19.8f);
    l.stroke.moveTo(15.2f, 4.2f).lineTo(18.2f, 4.2f).lineTo(18.2f, 19.8f).lineTo(15.2f, 19.8f);
}

void iconHash(IconLayers& l) {
    l.stroke.moveTo(4.6f, 9.2f).lineTo(19.4f, 9.2f);
    l.stroke.moveTo(4.6f, 14.8f).lineTo(19.4f, 14.8f);
    l.stroke.moveTo(10.2f, 4.2f).lineTo(7.8f, 19.8f);
    l.stroke.moveTo(16.2f, 4.2f).lineTo(13.8f, 19.8f);
}

void iconWorkflow(IconLayers& l) {
    const Rect r0{ 3.6f, 3.6f, 7.2f, 7.2f };
    const Rect r1{ 13.2f, 13.2f, 7.2f, 7.2f };
    l.subtleFill.addRoundRect(r0, Corners(1.8f));
    l.subtleFill.addRoundRect(r1, Corners(1.8f));
    l.stroke.addRoundRect(r0, Corners(1.8f));
    l.stroke.addRoundRect(r1, Corners(1.8f));
    l.stroke.moveTo(7.2f, 10.8f)
        .lineTo(7.2f, 14.8f)
        .cubicTo(7.2f, 16.0f, 8.1f, 16.8f, 9.2f, 16.8f)
        .lineTo(13.2f, 16.8f);
}

void iconBarChart2(IconLayers& l) {
    l.strokeWidth = 2.15f;
    l.stroke.moveTo(6.4f, 19.2f).lineTo(6.4f, 12.6f);
    l.stroke.moveTo(12.0f, 19.2f).lineTo(12.0f, 4.8f);
    l.stroke.moveTo(17.6f, 19.2f).lineTo(17.6f, 9.2f);
}

void iconLineChart(IconLayers& l) {
    l.stroke.moveTo(3.8f, 4.2f).lineTo(3.8f, 19.4f).lineTo(20.2f, 19.4f);
    l.stroke.moveTo(7.0f, 14.2f).lineTo(11.0f, 10.0f).lineTo(14.4f, 13.2f).lineTo(19.4f, 7.2f);
}

void iconPieChart(IconLayers& l) {
    l.subtleFill.moveTo(12.8f, 11.2f).lineTo(12.8f, 3.2f);
    addArc(l.subtleFill, 12.8f, 11.2f, 8.0f, -90.f, 90.f, false);
    l.subtleFill.close();
    l.stroke.moveTo(13.4f, 10.6f).lineTo(13.4f, 3.2f);
    addArc(l.stroke, 13.4f, 10.6f, 7.4f, -90.f, 90.f, false);
    l.stroke.close();
    l.stroke.moveTo(10.8f, 5.2f);
    addArc(l.stroke, 10.8f, 13.2f, 8.0f, -90.f, -270.f, false);
    l.stroke.lineTo(10.8f, 13.2f).close();
}

void iconRocket(IconLayers& l) {
    auto buildHull = [](Path& p) {
        p.moveTo(19.8f, 4.2f)
            .cubicTo(15.2f, 4.4f, 11.2f, 6.8f, 8.6f, 10.6f)
            .lineTo(5.2f, 10.8f)
            .lineTo(3.8f, 14.0f)
            .lineTo(7.6f, 15.2f)
            .lineTo(8.8f, 16.4f)
            .lineTo(10.0f, 20.2f)
            .lineTo(13.2f, 18.8f)
            .lineTo(13.4f, 15.4f)
            .cubicTo(17.2f, 12.8f, 19.6f, 8.8f, 19.8f, 4.2f)
            .close();
    };
    buildHull(l.subtleFill);
    buildHull(l.stroke);
    l.stroke.addCircle(14.4f, 9.6f, 1.7f);
}

void iconSigma(IconLayers& l) {
    l.stroke.moveTo(18.2f, 6.8f)
        .lineTo(18.2f, 4.6f)
        .lineTo(5.6f, 4.6f)
        .lineTo(12.8f, 12.0f)
        .lineTo(5.6f, 19.4f)
        .lineTo(18.2f, 19.4f)
        .lineTo(18.2f, 17.2f);
}

const IconDef kDefs[] = {
    { L"code", iconCode },
    { L"terminal", iconTerminal },
    { L"braces", iconBraces },
    { L"brackets", iconBrackets },
    { L"hash", iconHash },
    { L"sigma", iconSigma },
    { L"database", iconDatabase },
    { L"server", iconServer },
    { L"cpu", iconCpu },
    { L"git-branch", iconGitBranch },
    { L"git-commit", iconGitCommit },
    { L"git-merge", iconGitMerge },
    { L"git-pull-request", iconGitPullRequest },
    { L"workflow", iconWorkflow },
    { L"package", iconPackage },
    { L"globe", iconGlobe },
    { L"cloud", iconCloud },
    { L"bar-chart-2", iconBarChart2 },
    { L"line-chart", iconLineChart },
    { L"pie-chart", iconPieChart },
    { L"rocket", iconRocket },
};

}  // namespace

const IconTable kDevIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
