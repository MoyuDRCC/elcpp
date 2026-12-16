// 内置矢量图标：文件与存储（26 枚）。
// 全部在 24x24 设计空间内描述，不依赖外部资源文件；查找表在文件末尾，注册表见 icon_registry.cpp。
#include "icon_layers.h"
#include "icon_shape.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

void iconFolder(IconLayers& l) {
    auto buildFolder = [](Path& p) {
        p.moveTo(3.5f, 6.8f)
            .cubicTo(3.5f, 5.7f, 4.4f, 4.8f, 5.5f, 4.8f)
            .lineTo(9.4f, 4.8f)
            .lineTo(11.6f, 7.4f)
            .lineTo(18.5f, 7.4f)
            .cubicTo(19.6f, 7.4f, 20.5f, 8.3f, 20.5f, 9.4f)
            .lineTo(20.5f, 17.4f)
            .cubicTo(20.5f, 18.5f, 19.6f, 19.4f, 18.5f, 19.4f)
            .lineTo(5.5f, 19.4f)
            .cubicTo(4.4f, 19.4f, 3.5f, 18.5f, 3.5f, 17.4f)
            .close();
    };
    buildFolder(l.subtleFill);
    buildFolder(l.stroke);
}

void iconFile(IconLayers& l) {
    auto buildPage = [](Path& p) {
        p.moveTo(7.2f, 3.2f)
            .lineTo(14.0f, 3.2f)
            .lineTo(18.8f, 8.0f)
            .lineTo(18.8f, 19.0f)
            .cubicTo(18.8f, 20.0f, 18.0f, 20.8f, 17.0f, 20.8f)
            .lineTo(7.2f, 20.8f)
            .cubicTo(6.2f, 20.8f, 5.4f, 20.0f, 5.4f, 19.0f)
            .lineTo(5.4f, 5.0f)
            .cubicTo(5.4f, 4.0f, 6.2f, 3.2f, 7.2f, 3.2f)
            .close();
    };
    buildPage(l.subtleFill);
    buildPage(l.stroke);
    l.stroke.moveTo(14.0f, 3.2f).lineTo(14.0f, 8.0f).lineTo(18.8f, 8.0f);
    l.stroke.moveTo(8.8f, 12.6f).lineTo(15.4f, 12.6f);
    l.stroke.moveTo(8.8f, 16.2f).lineTo(13.2f, 16.2f);
}

void iconFolderOpen(IconLayers& l) {
    l.subtleFill.moveTo(4.8f, 11.2f).lineTo(20.6f, 11.2f).lineTo(18.6f, 19.2f).lineTo(3.4f, 19.2f).close();
    l.stroke.moveTo(3.4f, 18.6f)
        .lineTo(3.4f, 6.2f)
        .cubicTo(3.4f, 5.2f, 4.2f, 4.4f, 5.2f, 4.4f)
        .lineTo(9.0f, 4.4f)
        .lineTo(11.0f, 7.0f)
        .lineTo(17.6f, 7.0f)
        .cubicTo(18.5f, 7.0f, 19.2f, 7.7f, 19.2f, 8.6f)
        .lineTo(19.2f, 11.2f);
    l.stroke.moveTo(3.4f, 18.6f)
        .lineTo(5.0f, 12.4f)
        .cubicTo(5.2f, 11.7f, 5.8f, 11.2f, 6.6f, 11.2f)
        .lineTo(19.6f, 11.2f)
        .cubicTo(20.5f, 11.2f, 21.1f, 12.1f, 20.8f, 13.0f)
        .lineTo(19.0f, 18.4f)
        .cubicTo(18.8f, 19.1f, 18.1f, 19.6f, 17.4f, 19.6f)
        .lineTo(4.4f, 19.6f)
        .cubicTo(3.8f, 19.6f, 3.3f, 19.1f, 3.4f, 18.6f)
        .close();
}

void iconFileCode(IconLayers& l) {
    auto buildPage = [](Path& p) {
        p.moveTo(7.0f, 3.2f)
            .lineTo(14.0f, 3.2f)
            .lineTo(18.8f, 8.0f)
            .lineTo(18.8f, 19.0f)
            .cubicTo(18.8f, 20.0f, 18.0f, 20.8f, 17.0f, 20.8f)
            .lineTo(7.0f, 20.8f)
            .cubicTo(6.0f, 20.8f, 5.2f, 20.0f, 5.2f, 19.0f)
            .lineTo(5.2f, 5.0f)
            .cubicTo(5.2f, 4.0f, 6.0f, 3.2f, 7.0f, 3.2f)
            .close();
    };
    buildPage(l.subtleFill);
    buildPage(l.stroke);
    l.stroke.moveTo(14.0f, 3.2f).lineTo(14.0f, 8.0f).lineTo(18.8f, 8.0f);
    l.stroke.moveTo(10.0f, 12.6f).lineTo(8.2f, 14.6f).lineTo(10.0f, 16.6f);
    l.stroke.moveTo(14.0f, 12.6f).lineTo(15.8f, 14.6f).lineTo(14.0f, 16.6f);
}

void iconFolderPlus(IconLayers& l) {
    addFolderBase(l);
    l.stroke.moveTo(12.f, 10.6f).lineTo(12.f, 16.2f);
    l.stroke.moveTo(9.2f, 13.4f).lineTo(14.8f, 13.4f);
}

void iconFolderCheck(IconLayers& l) {
    addFolderBase(l);
    l.stroke.moveTo(9.0f, 13.6f).lineTo(11.0f, 15.6f).lineTo(15.2f, 11.2f);
}

void iconFilePlus(IconLayers& l) {
    addPageBase(l);
    l.stroke.moveTo(12.f, 11.4f).lineTo(12.f, 17.0f);
    l.stroke.moveTo(9.2f, 14.2f).lineTo(14.8f, 14.2f);
}

void iconFileCheck(IconLayers& l) {
    addPageBase(l);
    l.stroke.moveTo(9.0f, 14.2f).lineTo(11.0f, 16.2f).lineTo(15.2f, 11.8f);
}

void iconFileSearch(IconLayers& l) {
    addPageBase(l);
    l.stroke.addCircle(11.2f, 13.8f, 2.5f);
    l.stroke.moveTo(13.0f, 15.6f).lineTo(15.0f, 17.6f);
}

void iconFileText(IconLayers& l) {
    addPageBase(l);
    l.stroke.moveTo(8.6f, 11.4f).lineTo(15.4f, 11.4f);
    l.stroke.moveTo(8.6f, 14.6f).lineTo(15.4f, 14.6f);
    l.stroke.moveTo(8.6f, 17.6f).lineTo(12.6f, 17.6f);
}

void iconFileImage(IconLayers& l) {
    addPageBase(l);
    l.fill.addCircle(9.4f, 11.6f, 1.15f);
    l.stroke.moveTo(7.4f, 17.8f)
        .lineTo(10.6f, 14.4f)
        .lineTo(12.6f, 16.4f)
        .lineTo(14.5f, 14.0f)
        .lineTo(16.6f, 17.8f);
}

void iconFileVideo(IconLayers& l) {
    addPageBase(l);
    const Point tri[3] = { { 10.2f, 11.4f }, { 15.6f, 14.5f }, { 10.2f, 17.6f } };
    addRoundedPolygon(l.stroke, tri, 3, 0.5f);
}

void iconFileAudio(IconLayers& l) {
    addPageBase(l);
    l.fill.addCircle(9.8f, 16.8f, 1.55f);
    l.stroke.moveTo(11.1f, 16.6f).lineTo(11.1f, 11.4f).lineTo(15.0f, 12.2f).lineTo(15.0f, 14.0f);
}

void iconFileArchive(IconLayers& l) {
    addPageBase(l);
    l.stroke.moveTo(9.8f, 9.8f).lineTo(11.6f, 9.8f);
    l.stroke.moveTo(11.4f, 12.2f).lineTo(13.2f, 12.2f);
    l.stroke.moveTo(9.8f, 14.6f).lineTo(11.6f, 14.6f);
    l.stroke.addRoundRect(Rect{ 9.8f, 16.6f, 3.6f, 2.2f }, Corners(0.8f));
}

void iconFolderSymlink(IconLayers& l) {
    addFolderBase(l);
    l.stroke.moveTo(8.8f, 16.4f)
        .cubicTo(8.8f, 13.8f, 10.4f, 12.4f, 13.2f, 12.4f)
        .lineTo(15.2f, 12.4f);
    l.stroke.moveTo(13.2f, 10.4f).lineTo(15.4f, 12.4f).lineTo(13.2f, 14.4f);
}

void iconFileSymlink(IconLayers& l) {
    addPageBase(l);
    l.stroke.moveTo(8.8f, 17.2f)
        .cubicTo(8.8f, 14.6f, 10.4f, 13.2f, 13.2f, 13.2f)
        .lineTo(15.0f, 13.2f);
    l.stroke.moveTo(13.0f, 11.2f).lineTo(15.2f, 13.2f).lineTo(13.0f, 15.2f);
}

void iconBookOpen(IconLayers& l) {
    auto buildPages = [](Path& p) {
        p.moveTo(12.f, 7.0f)
            .cubicTo(10.0f, 5.0f, 6.4f, 4.4f, 3.2f, 4.8f)
            .lineTo(3.2f, 18.4f)
            .cubicTo(6.4f, 18.0f, 10.0f, 18.6f, 12.f, 20.2f)
            .cubicTo(14.0f, 18.6f, 17.6f, 18.0f, 20.8f, 18.4f)
            .lineTo(20.8f, 4.8f)
            .cubicTo(17.6f, 4.4f, 14.0f, 5.0f, 12.f, 7.0f)
            .close();
    };
    buildPages(l.subtleFill);
    buildPages(l.stroke);
    l.stroke.moveTo(12.f, 7.0f).lineTo(12.f, 20.2f);
}

void iconNotebook(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 5.8f, 3.6f, 13.8f, 16.8f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 5.8f, 3.6f, 13.8f, 16.8f }, Corners(2.0f));
    for (float y : { 6.8f, 10.2f, 13.6f, 17.0f }) {
        l.stroke.moveTo(3.8f, y).lineTo(7.4f, y);
    }
    l.stroke.moveTo(10.0f, 8.6f).lineTo(16.0f, 8.6f);
    l.stroke.moveTo(10.0f, 12.2f).lineTo(16.0f, 12.2f);
}

void iconInbox(IconLayers& l) {
    l.subtleFill.moveTo(3.6f, 13.0f)
        .lineTo(8.4f, 13.0f)
        .lineTo(9.8f, 15.6f)
        .lineTo(14.2f, 15.6f)
        .lineTo(15.6f, 13.0f)
        .lineTo(20.4f, 13.0f)
        .lineTo(20.4f, 17.6f)
        .cubicTo(20.4f, 18.8f, 19.4f, 19.8f, 18.2f, 19.8f)
        .lineTo(5.8f, 19.8f)
        .cubicTo(4.6f, 19.8f, 3.6f, 18.8f, 3.6f, 17.6f)
        .close();
    l.stroke.addRoundRect(Rect{ 3.6f, 4.2f, 16.8f, 15.6f }, Corners(2.4f));
    l.stroke.moveTo(3.6f, 13.0f)
        .lineTo(8.4f, 13.0f)
        .lineTo(9.8f, 15.6f)
        .lineTo(14.2f, 15.6f)
        .lineTo(15.6f, 13.0f)
        .lineTo(20.4f, 13.0f);
}

void iconHardDrive(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 3.6f, 12.8f, 16.8f, 6.8f }, Corners(2.0f));
    l.stroke.addRoundRect(Rect{ 3.6f, 12.8f, 16.8f, 6.8f }, Corners(2.0f));
    l.stroke.moveTo(3.8f, 13.6f)
        .lineTo(6.0f, 5.8f)
        .cubicTo(6.3f, 4.8f, 7.1f, 4.2f, 8.1f, 4.2f)
        .lineTo(15.9f, 4.2f)
        .cubicTo(16.9f, 4.2f, 17.7f, 4.8f, 18.0f, 5.8f)
        .lineTo(20.2f, 13.6f);
    l.fill.addCircle(7.0f, 16.2f, 1.15f);
    l.fill.addCircle(10.4f, 16.2f, 1.15f);
}

void iconCloudUpload(IconLayers& l) {
    l.subtleFill.moveTo(6.4f, 17.8f)
        .cubicTo(4.0f, 17.4f, 2.8f, 15.6f, 2.8f, 13.4f)
        .cubicTo(2.8f, 11.2f, 4.2f, 9.6f, 6.4f, 9.3f)
        .cubicTo(7.1f, 6.2f, 9.8f, 4.4f, 12.8f, 4.4f)
        .cubicTo(16.4f, 4.4f, 19.0f, 7.0f, 18.9f, 10.6f)
        .cubicTo(20.6f, 11.1f, 21.4f, 12.6f, 21.4f, 14.3f)
        .cubicTo(21.4f, 16.2f, 20.0f, 17.5f, 18.0f, 17.8f);
    l.stroke.moveTo(6.0f, 17.8f)
        .cubicTo(4.0f, 17.3f, 2.8f, 15.6f, 2.8f, 13.4f)
        .cubicTo(2.8f, 11.2f, 4.2f, 9.6f, 6.4f, 9.3f)
        .cubicTo(7.1f, 6.2f, 9.8f, 4.4f, 12.8f, 4.4f)
        .cubicTo(16.4f, 4.4f, 19.0f, 7.0f, 18.9f, 10.6f)
        .cubicTo(20.6f, 11.1f, 21.4f, 12.6f, 21.4f, 14.3f)
        .cubicTo(21.4f, 16.2f, 20.0f, 17.5f, 18.0f, 17.8f);
    l.stroke.moveTo(12.f, 20.6f).lineTo(12.f, 12.2f);
    l.stroke.moveTo(8.8f, 15.2f).lineTo(12.f, 12.0f).lineTo(15.2f, 15.2f);
}

void iconCloudDownload(IconLayers& l) {
    l.subtleFill.moveTo(6.4f, 17.8f)
        .cubicTo(4.0f, 17.4f, 2.8f, 15.6f, 2.8f, 13.4f)
        .cubicTo(2.8f, 11.2f, 4.2f, 9.6f, 6.4f, 9.3f)
        .cubicTo(7.1f, 6.2f, 9.8f, 4.4f, 12.8f, 4.4f)
        .cubicTo(16.4f, 4.4f, 19.0f, 7.0f, 18.9f, 10.6f)
        .cubicTo(20.6f, 11.1f, 21.4f, 12.6f, 21.4f, 14.3f)
        .cubicTo(21.4f, 16.2f, 20.0f, 17.5f, 18.0f, 17.8f);
    l.stroke.moveTo(6.0f, 17.8f)
        .cubicTo(4.0f, 17.3f, 2.8f, 15.6f, 2.8f, 13.4f)
        .cubicTo(2.8f, 11.2f, 4.2f, 9.6f, 6.4f, 9.3f)
        .cubicTo(7.1f, 6.2f, 9.8f, 4.4f, 12.8f, 4.4f)
        .cubicTo(16.4f, 4.4f, 19.0f, 7.0f, 18.9f, 10.6f)
        .cubicTo(20.6f, 11.1f, 21.4f, 12.6f, 21.4f, 14.3f)
        .cubicTo(21.4f, 16.2f, 20.0f, 17.5f, 18.0f, 17.8f);
    l.stroke.moveTo(12.f, 12.0f).lineTo(12.f, 20.4f);
    l.stroke.moveTo(8.8f, 17.4f).lineTo(12.f, 20.6f).lineTo(15.2f, 17.4f);
}

void iconFolderTree(IconLayers& l) {
    l.subtleFill.addRoundRect(Rect{ 10.8f, 4.4f, 9.4f, 5.6f }, Corners(1.6f));
    l.subtleFill.addRoundRect(Rect{ 10.8f, 14.0f, 9.4f, 5.6f }, Corners(1.6f));
    l.stroke.addRoundRect(Rect{ 10.8f, 4.4f, 9.4f, 5.6f }, Corners(1.6f));
    l.stroke.addRoundRect(Rect{ 10.8f, 14.0f, 9.4f, 5.6f }, Corners(1.6f));
    l.stroke.moveTo(5.4f, 3.8f)
        .lineTo(5.4f, 15.0f)
        .cubicTo(5.4f, 16.0f, 6.2f, 16.8f, 7.2f, 16.8f)
        .lineTo(10.8f, 16.8f);
    l.stroke.moveTo(5.4f, 7.2f).lineTo(10.8f, 7.2f);
}

void iconMarkdown(IconLayers& l) {
    const Rect frame{ 2.6f, 4.8f, 18.8f, 14.4f };
    l.subtleFill.addRoundRect(frame, Corners(2.4f));
    l.stroke.addRoundRect(frame, Corners(2.4f));
    // 左侧 M
    l.stroke.moveTo(6.0f, 15.4f)
        .lineTo(6.0f, 8.8f)
        .lineTo(9.0f, 12.6f)
        .lineTo(12.0f, 8.8f)
        .lineTo(12.0f, 15.4f);
    // 右侧向下箭头 ↓
    l.stroke.moveTo(16.8f, 8.6f).lineTo(16.8f, 15.2f);
    l.stroke.moveTo(14.6f, 13.0f).lineTo(16.8f, 15.4f).lineTo(19.0f, 13.0f);
}

void iconFileWord(IconLayers& l) {
    addPageBase(l);
    // 折角文档正文区居中 W 标识
    l.stroke.moveTo(8.1f, 11.8f)
        .lineTo(9.4f, 17.2f)
        .lineTo(12.0f, 13.0f)
        .lineTo(14.6f, 17.2f)
        .lineTo(15.9f, 11.8f);
}

void iconPresentation(IconLayers& l) {
    const Rect screen{ 4.0f, 4.4f, 16.0f, 10.8f };
    l.subtleFill.addRoundRect(screen, Corners(1.8f));
    // 顶部横杆与投影幕布外框
    l.stroke.moveTo(2.6f, 4.4f).lineTo(21.4f, 4.4f);
    l.stroke.moveTo(4.0f, 4.4f)
        .lineTo(4.0f, 13.4f)
        .cubicTo(4.0f, 14.4f, 4.8f, 15.2f, 5.8f, 15.2f)
        .lineTo(18.2f, 15.2f)
        .cubicTo(19.2f, 15.2f, 20.0f, 14.4f, 20.0f, 13.4f)
        .lineTo(20.0f, 4.4f);
    // 幕布内演示趋势折线与底部支架
    l.stroke.moveTo(7.8f, 12.0f).lineTo(10.6f, 9.2f).lineTo(12.8f, 11.0f).lineTo(16.2f, 7.8f);
    l.stroke.moveTo(12.0f, 15.2f).lineTo(12.0f, 18.2f);
    l.stroke.moveTo(8.2f, 20.4f).lineTo(12.0f, 18.0f).lineTo(15.8f, 20.4f);
}

const IconDef kDefs[] = {
    { L"folder", iconFolder },
    { L"folder-open", iconFolderOpen },
    { L"folder-plus", iconFolderPlus },
    { L"folder-check", iconFolderCheck },
    { L"folder-symlink", iconFolderSymlink },
    { L"folder-tree", iconFolderTree },
    { L"file", iconFile },
    { L"file-text", iconFileText },
    { L"file-word", iconFileWord },
    { L"file-code", iconFileCode },
    { L"file-image", iconFileImage },
    { L"file-video", iconFileVideo },
    { L"file-audio", iconFileAudio },
    { L"file-archive", iconFileArchive },
    { L"file-symlink", iconFileSymlink },
    { L"file-plus", iconFilePlus },
    { L"file-check", iconFileCheck },
    { L"file-search", iconFileSearch },
    { L"markdown", iconMarkdown },
    { L"presentation", iconPresentation },
    { L"book-open", iconBookOpen },
    { L"notebook", iconNotebook },
    { L"inbox", iconInbox },
    { L"hard-drive", iconHardDrive },
    { L"cloud-upload", iconCloudUpload },
    { L"cloud-download", iconCloudDownload },
};

}  // namespace

const IconTable kFileIcons{ kDefs, std::size(kDefs) };

}  // namespace el::detail
