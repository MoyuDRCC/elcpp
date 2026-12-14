// PDF 文档抽象与运行时动态 PDFium 加载器 + 内置回退/演示矢量文档后端（零编译期外部依赖）。
#pragma once

#include "el/base.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace el::pdf {

// 单个字符或文本行在页面坐标（pt，原点左上）中的边界框，用于拖选与 Ctrl+C 复制
struct TextSpan {
    Rect pageRect{};       // 页面坐标（72 DPI pt，左上为原点）
    std::wstring text;
    float fontSizePt = 11.f;
    bool bold = false;
    bool heading = false;
    uint32_t colorArgb = 0xFF1F2430u;
};

struct RasterPage {
    int pageIndex = 0;
    int pixelWidth = 0;
    int pixelHeight = 0;
    float scale = 1.f;
    std::vector<uint8_t> rgba;  // 未预乘 RGBA8888，单页强制受 16M 像素上限约束
    bool valid() const {
        return pixelWidth > 0 && pixelHeight > 0 &&
               rgba.size() == static_cast<size_t>(pixelWidth) * static_cast<size_t>(pixelHeight) * 4u;
    }
};

struct PageInfo {
    float widthPt = 595.f;   // A4 默认 595 × 842 pt
    float heightPt = 842.f;
};

class PdfDocument {
public:
    static constexpr size_t kMaxRasterPixels = 16u * 1024u * 1024u;  // 16M 像素单页光栅硬上限

    ~PdfDocument();
    PdfDocument(const PdfDocument&) = delete;
    PdfDocument& operator=(const PdfDocument&) = delete;

    // 探测运行目录 / 系统路径是否存在 pdfium.dll 或 libpdfium.so
    static bool isPdfiumAvailable();
    // 探测是否存在任意真实 PDF 渲染后端（PDFium 或 Windows 10/11 原生 Windows.Data.Pdf）
    static bool isNativeBackendAvailable();

    // 打开本地 PDF 文件：按 PDFium > Windows.Data.Pdf > 内置元数据提示页 依次选择后端
    static std::shared_ptr<PdfDocument> openFile(const std::wstring& path);
    // 从内存字节打开 PDF（逻辑同 openFile）
    static std::shared_ptr<PdfDocument> openMemory(const void* data, size_t size, std::wstring title = L"document.pdf");
    // 创建内置多页演示文档（含完整文本行边界框与图表背景，供无 PDFium 环境展示与自动化测试）
    static std::shared_ptr<PdfDocument> createDemoDocument(std::wstring title = L"elcpp Architecture Spec");

    int pageCount() const;
    PageInfo pageInfo(int pageIndex) const;
    const std::wstring& title() const { return title_; }
    const std::wstring& backendName() const { return backendName_; }
    bool usesPdfium() const { return usesPdfium_; }
    bool usesNativeRaster() const { return usesPdfium_ || usesWinRt_; }
    bool overlaysTextLines() const { return !usesNativeRaster(); }

    // 线程安全（内部加锁）：按目标缩放比将指定页光栅化为 RGBA8888（自动受 16M 像素封顶）
    RasterPage renderPage(int pageIndex, float scale) const;

    // 读取指定页的可选文本行/字符盒（页面坐标 pt，左上为原点）
    std::vector<TextSpan> extractText(int pageIndex) const;

private:
    struct Impl;
    PdfDocument();
    std::unique_ptr<Impl> impl_;
    std::wstring title_;
    std::wstring backendName_;
    bool usesPdfium_ = false;
    bool usesWinRt_ = false;
};

}  // namespace el::pdf
