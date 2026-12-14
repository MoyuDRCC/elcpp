// PDF 文档引擎实现：运行时动态加载 PDFium C-ABI + Windows 原生 Windows.Data.Pdf + 内置矢量回退光栅器。
#include "el/pdf/document.h"

#include "el/plat/dynlib.h"
#ifdef _WIN32
#include "winrt_pdf.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>

#if defined(_WIN32) && !defined(_WIN64)
#define EL_FPDF_CALL __stdcall
#else
#define EL_FPDF_CALL
#endif

namespace el::pdf {
namespace {

// ---- PDFium 运行时动态绑定表（零编译期头文件依赖） ----
struct PdfiumApi {
    void* lib = nullptr;
    bool loaded = false;
    bool attempted = false;

    using FnInit = void(EL_FPDF_CALL*)();
    using FnDestroy = void(EL_FPDF_CALL*)();
    using FnLoadMem = void*(EL_FPDF_CALL*)(const void*, int, const char*);
    using FnCloseDoc = void(EL_FPDF_CALL*)(void*);
    using FnGetPageCount = int(EL_FPDF_CALL*)(void*);
    using FnGetPageSizeByIndex = int(EL_FPDF_CALL*)(void*, int, double*, double*);
    using FnLoadPage = void*(EL_FPDF_CALL*)(void*, int);
    using FnClosePage = void(EL_FPDF_CALL*)(void*);
    using FnGetPageWidthF = float(EL_FPDF_CALL*)(void*);
    using FnGetPageHeightF = float(EL_FPDF_CALL*)(void*);
    using FnBitmapCreateEx = void*(EL_FPDF_CALL*)(int, int, int, void*, int);
    using FnBitmapFillRect = void(EL_FPDF_CALL*)(void*, int, int, int, int, unsigned long);
    using FnBitmapDestroy = void(EL_FPDF_CALL*)(void*);
    using FnRenderPageBitmap = void(EL_FPDF_CALL*)(void*, void*, int, int, int, int, int, int);
    using FnTextLoadPage = void*(EL_FPDF_CALL*)(void*);
    using FnTextClosePage = void(EL_FPDF_CALL*)(void*);
    using FnTextCountChars = int(EL_FPDF_CALL*)(void*);
    using FnTextGetUnicode = unsigned int(EL_FPDF_CALL*)(void*, int);
    using FnTextGetCharBox = int(EL_FPDF_CALL*)(void*, int, double*, double*, double*, double*);

    FnInit init = nullptr;
    FnDestroy destroy = nullptr;
    FnLoadMem loadMem = nullptr;
    FnCloseDoc closeDoc = nullptr;
    FnGetPageCount getPageCount = nullptr;
    FnGetPageSizeByIndex getPageSizeByIndex = nullptr;
    FnLoadPage loadPage = nullptr;
    FnClosePage closePage = nullptr;
    FnGetPageWidthF getPageWidthF = nullptr;
    FnGetPageHeightF getPageHeightF = nullptr;
    FnBitmapCreateEx bitmapCreateEx = nullptr;
    FnBitmapFillRect bitmapFillRect = nullptr;
    FnBitmapDestroy bitmapDestroy = nullptr;
    FnRenderPageBitmap renderPageBitmap = nullptr;
    FnTextLoadPage textLoadPage = nullptr;
    FnTextClosePage textClosePage = nullptr;
    FnTextCountChars textCountChars = nullptr;
    FnTextGetUnicode textGetUnicode = nullptr;
    FnTextGetCharBox textGetCharBox = nullptr;
};

std::mutex& pdfiumMutex() {
    static std::mutex m;
    return m;
}

PdfiumApi& pdfiumApi() {
    static PdfiumApi api;
    if (!api.attempted) {
        api.attempted = true;
#if defined(_WIN32)
        const wchar_t* candidates[] = { L"pdfium.dll" };
#elif defined(__APPLE__)
        const wchar_t* candidates[] = { L"libpdfium.dylib" };
#else
        const wchar_t* candidates[] = { L"libpdfium.so", L"libpdfium.so.1" };
#endif
        for (const wchar_t* name : candidates) {
            api.lib = dynlibOpen(name);
            if (api.lib) break;
        }
        if (api.lib) {
            auto loadSym = [&](auto& fn, const char* sym) -> bool {
                fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dynlibSym(api.lib, sym));
                return fn != nullptr;
            };
            const bool ok = loadSym(api.init, "FPDF_InitLibrary") &&
                            loadSym(api.destroy, "FPDF_DestroyLibrary") &&
                            loadSym(api.loadMem, "FPDF_LoadMemDocument") &&
                            loadSym(api.closeDoc, "FPDF_CloseDocument") &&
                            loadSym(api.getPageCount, "FPDF_GetPageCount") &&
                            loadSym(api.loadPage, "FPDF_LoadPage") &&
                            loadSym(api.closePage, "FPDF_ClosePage") &&
                            loadSym(api.getPageWidthF, "FPDF_GetPageWidthF") &&
                            loadSym(api.getPageHeightF, "FPDF_GetPageHeightF") &&
                            loadSym(api.bitmapCreateEx, "FPDFBitmap_CreateEx") &&
                            loadSym(api.bitmapFillRect, "FPDFBitmap_FillRect") &&
                            loadSym(api.bitmapDestroy, "FPDFBitmap_Destroy") &&
                            loadSym(api.renderPageBitmap, "FPDF_RenderPageBitmap");
            if (ok) {
                loadSym(api.getPageSizeByIndex, "FPDF_GetPageSizeByIndex");
                loadSym(api.textLoadPage, "FPDFText_LoadPage");
                loadSym(api.textClosePage, "FPDFText_ClosePage");
                loadSym(api.textCountChars, "FPDFText_CountChars");
                loadSym(api.textGetUnicode, "FPDFText_GetUnicode");
                loadSym(api.textGetCharBox, "FPDFText_GetCharBox");
                api.init();
                api.loaded = true;
            } else {
                dynlibClose(api.lib);
                api.lib = nullptr;
            }
        }
    }
    return api;
}

// ---- 内置矢量演示/回退页描述 ----
struct SyntheticRect {
    Rect ptRect{};
    uint32_t argb = 0xFFEAF0FCu;
};

struct SyntheticPage {
    PageInfo info{};
    std::vector<SyntheticRect> fills;
    std::vector<TextSpan> spans;
};

void fillRectRgba(std::vector<uint8_t>& buf, int W, int H, int x0, int y0, int x1, int y1, uint32_t argb) {
    x0 = std::clamp(x0, 0, W);
    x1 = std::clamp(x1, 0, W);
    y0 = std::clamp(y0, 0, H);
    y1 = std::clamp(y1, 0, H);
    if (x0 >= x1 || y0 >= y1) return;
    const uint8_t a = static_cast<uint8_t>((argb >> 24) & 0xFFu);
    const uint8_t r = static_cast<uint8_t>((argb >> 16) & 0xFFu);
    const uint8_t g = static_cast<uint8_t>((argb >> 8) & 0xFFu);
    const uint8_t b = static_cast<uint8_t>(argb & 0xFFu);
    for (int y = y0; y < y1; ++y) {
        uint8_t* row = buf.data() + (static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x0)) * 4u;
        for (int x = x0; x < x1; ++x) {
            if (a == 255) {
                row[0] = r;
                row[1] = g;
                row[2] = b;
                row[3] = 255;
            } else {
                const uint32_t inv = 255u - a;
                row[0] = static_cast<uint8_t>((r * a + row[0] * inv + 127u) / 255u);
                row[1] = static_cast<uint8_t>((g * a + row[1] * inv + 127u) / 255u);
                row[2] = static_cast<uint8_t>((b * a + row[2] * inv + 127u) / 255u);
                row[3] = 255;
            }
            row += 4;
        }
    }
}

void capRasterDims(float ptW, float ptH, float scale, int* outW, int* outH, float* outScale) {
    float s = std::clamp(scale, 0.25f, 4.0f);
    double w = std::max(1.0, std::floor(static_cast<double>(ptW) * s));
    double h = std::max(1.0, std::floor(static_cast<double>(ptH) * s));
    const double px = w * h;
    if (px > static_cast<double>(PdfDocument::kMaxRasterPixels)) {
        const double shrink = std::sqrt(static_cast<double>(PdfDocument::kMaxRasterPixels) / px);
        s = static_cast<float>(s * shrink);
        w = std::max(1.0, std::floor(w * shrink));
        h = std::max(1.0, std::floor(h * shrink));
    }
    *outW = static_cast<int>(w);
    *outH = static_cast<int>(h);
    *outScale = s;
}

int roughCountPdfPages(const uint8_t* data, size_t size) {
    if (!data || size < 16) return 1;
    std::string_view sv(reinterpret_cast<const char*>(data), std::min<size_t>(size, 2u * 1024u * 1024u));
    int count = 0;
    size_t pos = 0;
    while ((pos = sv.find("/Type", pos)) != std::string_view::npos) {
        pos += 5;
        while (pos < sv.size() && (sv[pos] == ' ' || sv[pos] == '\r' || sv[pos] == '\n' || sv[pos] == '\t')) ++pos;
        if (pos + 5 <= sv.size() && sv.substr(pos, 5) == "/Page") {
            const bool isPages = (pos + 6 <= sv.size() && sv[pos + 5] == 's');
            if (!isPages) ++count;
        }
    }
    return std::clamp(count > 0 ? count : 1, 1, 200);
}

}  // namespace

struct PdfDocument::Impl {
    // PDFium 句柄与内存缓冲区
    std::vector<uint8_t> rawBytes;
    void* fpdfDoc = nullptr;
    std::vector<PageInfo> pdfiumPages;

#ifdef _WIN32
    // Windows 10/11 原生 Windows.Data.Pdf 后端（零外部 DLL 依赖）
    std::unique_ptr<detail::WinRtPdfDoc> winRtDoc;
#endif

    // 内置矢量页（演示文档或无原生 PDF 后端时的回退页）
    std::vector<SyntheticPage> syntheticPages;

    ~Impl() {
        if (fpdfDoc) {
            std::lock_guard<std::mutex> lk(pdfiumMutex());
            auto& api = pdfiumApi();
            if (api.loaded && api.closeDoc) api.closeDoc(fpdfDoc);
            fpdfDoc = nullptr;
        }
    }
};

PdfDocument::PdfDocument() : impl_(std::make_unique<Impl>()) {}
PdfDocument::~PdfDocument() = default;

bool PdfDocument::isPdfiumAvailable() {
    std::lock_guard<std::mutex> lk(pdfiumMutex());
    return pdfiumApi().loaded;
}

bool PdfDocument::isNativeBackendAvailable() {
    if (isPdfiumAvailable()) return true;
#ifdef _WIN32
    return detail::WinRtPdfDoc::isAvailable();
#else
    return false;
#endif
}

std::shared_ptr<PdfDocument> PdfDocument::openFile(const std::wstring& path) {
    if (path.empty()) return nullptr;
    std::error_code ec;
    const std::filesystem::path fp(path);
    const auto sz = std::filesystem::file_size(fp, ec);
    if (ec || sz == 0 || sz > 128u * 1024u * 1024u) return nullptr;
    std::ifstream in(fp, std::ios::binary);
    if (!in) return nullptr;
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<size_t>(in.gcount()));
    return openMemory(bytes.data(), bytes.size(), fp.filename().wstring());
}

std::shared_ptr<PdfDocument> PdfDocument::openMemory(const void* data, size_t size, std::wstring title) {
    if (!data || size < 8 || size > 128u * 1024u * 1024u ||
        size > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return nullptr;
    }
    const auto* rawIn = static_cast<const uint8_t*>(data);
    // 按 PDF 1.7 §3.4.1 校验前 1024 字节内必须出现 "%PDF-" 魔数头，拒绝非 PDF 垃圾字节流
    const std::string_view headView(reinterpret_cast<const char*>(rawIn), std::min<size_t>(size, 1024u));
    const size_t magicPos = headView.find("%PDF-");
    if (magicPos == std::string_view::npos) return nullptr;

    auto doc = std::shared_ptr<PdfDocument>(new PdfDocument());
    doc->title_ = std::move(title);

    // 运行时已加载 PDFium：成功则解析真实页，损坏或受密码保护则直接返回失败（不伪装为缺失动态库）
    {
        std::lock_guard<std::mutex> lk(pdfiumMutex());
        auto& api = pdfiumApi();
        if (api.loaded) {
            doc->impl_->rawBytes.assign(rawIn, rawIn + size);
            void* handle =
                api.loadMem(doc->impl_->rawBytes.data(), static_cast<int>(doc->impl_->rawBytes.size()), nullptr);
            if (!handle) {
                return nullptr;
            }
            const int n = std::max(0, api.getPageCount(handle));
            doc->impl_->fpdfDoc = handle;
            doc->impl_->pdfiumPages.reserve(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) {
                PageInfo pi;
                double wPt = 0.0;
                double hPt = 0.0;
                if (api.getPageSizeByIndex && api.getPageSizeByIndex(handle, i, &wPt, &hPt) != 0) {
                    pi.widthPt = std::max(72.f, static_cast<float>(wPt));
                    pi.heightPt = std::max(72.f, static_cast<float>(hPt));
                } else if (void* pg = api.loadPage(handle, i)) {
                    pi.widthPt = std::max(72.f, api.getPageWidthF(pg));
                    pi.heightPt = std::max(72.f, api.getPageHeightF(pg));
                    api.closePage(pg);
                }
                doc->impl_->pdfiumPages.push_back(pi);
            }
            doc->usesPdfium_ = true;
            doc->backendName_ = L"PDFium (Dynamic)";
            return doc;
        }
    }

#ifdef _WIN32
    // 未部署 pdfium.dll 时，无缝切换 Windows 10/11 原生 Windows.Data.Pdf 光栅化后端（零外部 DLL 依赖）
    {
        bool invalidDoc = false;
        if (auto winRt = detail::WinRtPdfDoc::open(rawIn, size, &invalidDoc)) {
            doc->impl_->winRtDoc = std::move(winRt);
            doc->usesWinRt_ = true;
            doc->backendName_ = L"Windows.Data.Pdf (Native)";
            return doc;
        }
        if (invalidDoc) {
            return nullptr;
        }
    }
#endif

    // PDFium 与系统原生后端均不可用时，安全降级为内置元数据回退预览页（不常驻持有原始字节缓冲区）
    std::wstring pdfVer = L"PDF ";
    for (size_t i = magicPos + 5; i < std::min<size_t>(size, magicPos + 10) && rawIn[i] >= ' ' && rawIn[i] <= '~';
         ++i) {
        pdfVer.push_back(static_cast<wchar_t>(rawIn[i]));
    }
    const int estPages = roughCountPdfPages(rawIn, size);
    doc->usesPdfium_ = false;
    doc->backendName_ = L"Built-in Fallback";

    for (int i = 0; i < estPages; ++i) {
        SyntheticPage sp;
        sp.fills.push_back({ Rect{ 0.f, 0.f, 595.f, 64.f }, 0xFF1F2A44u });
        sp.fills.push_back({ Rect{ 44.f, 96.f, 507.f, 118.f }, 0xFFF3F6FCu });
        sp.fills.push_back({ Rect{ 44.f, 96.f, 4.f, 118.f }, 0xFF3B82F6u });
        sp.spans.push_back({ Rect{ 44.f, 18.f, 460.f, 28.f }, doc->title_, 16.f, true, true, 0xFFFFFFFFu });
        sp.spans.push_back({ Rect{ 480.f, 22.f, 80.f, 20.f },
                             L"P" + std::to_wstring(i + 1) + L"/" + std::to_wstring(estPages), 11.f, false, false,
                             0xFFBFD4FFu });
        sp.spans.push_back({ Rect{ 62.f, 112.f, 470.f, 24.f },
                             L"检测到 " + pdfVer + L" 文档（估算 " + std::to_wstring(estPages) + L" 页，大小 " +
                                 std::to_wstring(size / 1024u) + L" KB）",
                             13.f, true, false, 0xFF1E293Bu });
        sp.spans.push_back({ Rect{ 62.f, 144.f, 470.f, 22.f },
                             L"当前运行目录未找到 pdfium.dll / libpdfium.so，已自动切换至内置安全降级后端。", 11.f,
                             false, false, 0xFF475569u });
        sp.spans.push_back({ Rect{ 62.f, 172.f, 470.f, 22.f },
                             L"将 PDFium 动态库放置于可执行文件同目录后无需重新编译即可启用完整 PDF 光栅化。", 11.f,
                             false, false, 0xFF475569u });
        doc->impl_->syntheticPages.push_back(std::move(sp));
    }
    return doc;
}

std::shared_ptr<PdfDocument> PdfDocument::createDemoDocument(std::wstring title) {
    auto doc = std::shared_ptr<PdfDocument>(new PdfDocument());
    doc->title_ = std::move(title);
    doc->usesPdfium_ = false;
    doc->backendName_ = L"Built-in Vector Raster";

    // 第 1 页：架构概览 + 性能柱状图
    {
        SyntheticPage p;
        p.fills.push_back({ Rect{ 0.f, 0.f, 595.f, 92.f }, 0xFF141B2Du });
        p.fills.push_back({ Rect{ 42.f, 118.f, 511.f, 1.5f }, 0xFFE2E8F0u });
        p.fills.push_back({ Rect{ 42.f, 136.f, 511.f, 96.f }, 0xFFF4F7FCu });
        p.fills.push_back({ Rect{ 42.f, 136.f, 4.f, 96.f }, 0xFF2563EBu });
        // 简易数据柱状图
        p.fills.push_back({ Rect{ 42.f, 360.f, 511.f, 210.f }, 0xFFFAFBFD });
        p.fills.push_back({ Rect{ 72.f, 520.f, 450.f, 1.5f }, 0xFFCBD5E1u });
        p.fills.push_back({ Rect{ 102.f, 420.f, 58.f, 100.f }, 0xFF3B82F6u });
        p.fills.push_back({ Rect{ 196.f, 392.f, 58.f, 128.f }, 0xFF10B981u });
        p.fills.push_back({ Rect{ 290.f, 444.f, 58.f, 76.f }, 0xFF6366F1u });
        p.fills.push_back({ Rect{ 384.f, 405.f, 58.f, 115.f }, 0xFFF59E0Bu });
        // 页脚线
        p.fills.push_back({ Rect{ 42.f, 790.f, 511.f, 1.f }, 0xFFE2E8F0u });

        p.spans.push_back({ Rect{ 42.f, 24.f, 500.f, 28.f }, doc->title_, 19.f, true, true, 0xFFFFFFFFu });
        p.spans.push_back({ Rect{ 42.f, 56.f, 500.f, 20.f },
                            L"Native C++20 UI Framework · Async PDF Worker · 16M Pixel Budget · Text Selection",
                            10.5f, false, false, 0xFFA5B4FCu });
        p.spans.push_back({ Rect{ 58.f, 150.f, 480.f, 22.f },
                            L"1. 异步单工作线程光栅化与 WindowPostToken(RedrawOnly) 零重组投递", 13.f, true, false,
                            0xFF0F172Au });
        p.spans.push_back({ Rect{ 58.f, 178.f, 480.f, 20.f },
                            L"所有页面解码均在独立后台线程完成，缩放与快速滚页自动取消过时任务，杜绝 UI 线程阻塞。",
                            10.5f, false, false, 0xFF334155u });
        p.spans.push_back({ Rect{ 58.f, 202.f, 480.f, 20.f },
                            L"支持直接拖选下方任意文本并按 Ctrl+C 复制到系统剪贴板，支持 Ctrl+滚轮自由缩放。", 10.5f,
                            false, false, 0xFF334155u });
        p.spans.push_back({ Rect{ 42.f, 258.f, 510.f, 24.f }, L"2. 渲染管线与内存硬预算指标", 14.f, true, true,
                            0xFF0F172Au });
        p.spans.push_back({ Rect{ 42.f, 290.f, 510.f, 20.f },
                            L"• 单页光栅像素上限：16,777,216 px（自动按比例收敛高倍缩放，防止恶意超大图 OOM）", 10.5f,
                            false, false, 0xFF334155u });
        p.spans.push_back({ Rect{ 42.f, 314.f, 510.f, 20.f },
                            L"• 图像句柄 LRU 缓存：复用 ImageStore::createRgba，离屏页自动归还显存/内存预算", 10.5f,
                            false, false, 0xFF334155u });
        p.spans.push_back({ Rect{ 100.f, 530.f, 70.f, 18.f }, L"D2D 120fps", 9.5f, true, false, 0xFF475569u });
        p.spans.push_back({ Rect{ 192.f, 530.f, 74.f, 18.f }, L"Vulkan 144", 9.5f, true, false, 0xFF475569u });
        p.spans.push_back({ Rect{ 290.f, 530.f, 70.f, 18.f }, L"Cairo 60", 9.5f, true, false, 0xFF475569u });
        p.spans.push_back({ Rect{ 382.f, 530.f, 74.f, 18.f }, L"Idle 0% CPU", 9.5f, true, false, 0xFF475569u });
        p.spans.push_back({ Rect{ 42.f, 606.f, 510.f, 22.f },
                            L"提示：将 pdfium.dll（Windows）或 libpdfium.so（Linux）放置到程序同目录即可无缝渲染真实 PDF。",
                            10.f, false, false, 0xFF64748Bu });
        p.spans.push_back({ Rect{ 42.f, 800.f, 240.f, 18.f }, L"elcpp Native PDF Viewer", 9.f, false, false, 0xFF94A3B8u });
        p.spans.push_back({ Rect{ 480.f, 800.f, 72.f, 18.f }, L"Page 1 / 3", 9.f, true, false, 0xFF64748Bu });
        doc->impl_->syntheticPages.push_back(std::move(p));
    }

    // 第 2 页：DockSpace & AI Agent 工作台能力矩阵
    {
        SyntheticPage p;
        p.fills.push_back({ Rect{ 0.f, 0.f, 595.f, 56.f }, 0xFFF1F5F9u });
        p.fills.push_back({ Rect{ 42.f, 126.f, 511.f, 32.f }, 0xFF1E293Bu });
        p.fills.push_back({ Rect{ 42.f, 158.f, 511.f, 32.f }, 0xFFF8FAFCu });
        p.fills.push_back({ Rect{ 42.f, 190.f, 511.f, 32.f }, 0xFFFFFFFFu });
        p.fills.push_back({ Rect{ 42.f, 222.f, 511.f, 32.f }, 0xFFF8FAFCu });
        p.fills.push_back({ Rect{ 42.f, 254.f, 511.f, 32.f }, 0xFFFFFFFFu });
        p.fills.push_back({ Rect{ 42.f, 790.f, 511.f, 1.f }, 0xFFE2E8F0u });

        p.spans.push_back({ Rect{ 42.f, 18.f, 400.f, 22.f }, L"Chapter 2 — AI Agent Workbench Core Modules", 13.f,
                            true, true, 0xFF0F172Au });
        p.spans.push_back({ Rect{ 42.f, 82.f, 510.f, 24.f }, L"模块化扩展清单与零外部编译依赖设计", 14.f, true, true,
                            0xFF0F172Au });
        p.spans.push_back({ Rect{ 54.f, 134.f, 150.f, 20.f }, L"模块", 10.5f, true, false, 0xFFFFFFFFu });
        p.spans.push_back({ Rect{ 210.f, 134.f, 180.f, 20.f }, L"核心能力", 10.5f, true, false, 0xFFFFFFFFu });
        p.spans.push_back({ Rect{ 410.f, 134.f, 130.f, 20.f }, L"渲染一致性", 10.5f, true, false, 0xFFFFFFFFu });

        const wchar_t* rows[4][3] = {
            { L"el_dock / DockSpace", L"递归分栏 / 浮窗 / keepMounted", L"D2D + Cairo + Vulkan" },
            { L"ShortcutManager", L"捕获-冒泡 / 双键和弦 / 录制器", L"跨平台 Core 层" },
            { L"el_spreadsheet", L"虚拟二维表 / 冻结 / CSV / TSV", L"十万行 60 FPS" },
            { L"el_webview", L"WebView2 / Airspace 自动避让", L"动态加载零硬依赖" },
        };
        for (int r = 0; r < 4; ++r) {
            const float y = 166.f + r * 32.f;
            p.spans.push_back({ Rect{ 54.f, y, 150.f, 20.f }, rows[r][0], 10.f, true, false, 0xFF1E293Bu });
            p.spans.push_back({ Rect{ 210.f, y, 195.f, 20.f }, rows[r][1], 10.f, false, false, 0xFF334155u });
            p.spans.push_back({ Rect{ 410.f, y, 135.f, 20.f }, rows[r][2], 10.f, false, false, 0xFF2563EBu });
        }
        p.spans.push_back({ Rect{ 42.f, 324.f, 510.f, 22.f },
                            L"所有通用层严格遵循 R1–R5 架构约束：零平台头泄漏、零 RTTI、零空闲 CPU 唤醒。", 10.5f,
                            false, false, 0xFF334155u });
        p.spans.push_back({ Rect{ 42.f, 800.f, 240.f, 18.f }, L"elcpp Native PDF Viewer", 9.f, false, false, 0xFF94A3B8u });
        p.spans.push_back({ Rect{ 480.f, 800.f, 72.f, 18.f }, L"Page 2 / 3", 9.f, true, false, 0xFF64748Bu });
        doc->impl_->syntheticPages.push_back(std::move(p));
    }

    // 第 3 页：文本拖选与快捷键参考
    {
        SyntheticPage p;
        p.fills.push_back({ Rect{ 0.f, 0.f, 595.f, 56.f }, 0xFFF1F5F9u });
        p.fills.push_back({ Rect{ 42.f, 110.f, 511.f, 128.f }, 0xFFECFDF5u });
        p.fills.push_back({ Rect{ 42.f, 110.f, 4.f, 128.f }, 0xFF10B981u });
        p.fills.push_back({ Rect{ 42.f, 790.f, 511.f, 1.f }, 0xFFE2E8F0u });

        p.spans.push_back({ Rect{ 42.f, 18.f, 400.f, 22.f }, L"Chapter 3 — Interactive Inspection & Shortcuts", 13.f,
                            true, true, 0xFF0F172Au });
        p.spans.push_back({ Rect{ 58.f, 126.f, 480.f, 22.f }, L"交互操作说明", 13.f, true, false, 0xFF065F46u });
        p.spans.push_back({ Rect{ 58.f, 154.f, 480.f, 20.f }, L"1. 滚轮上下滚动多页文档，按住 Ctrl + 滚轮缩放页面倍率 (25% – 400%)。",
                            10.5f, false, false, 0xFF064E3Bu });
        p.spans.push_back({ Rect{ 58.f, 180.f, 480.f, 20.f }, L"2. 鼠标左键拖拽可选中文档文本段落，按 Ctrl+C 复制选中内容。",
                            10.5f, false, false, 0xFF064E3Bu });
        p.spans.push_back({ Rect{ 58.f, 206.f, 480.f, 20.f }, L"3. 工具栏支持翻页、适配宽度以及实时查看后端类型与缓存状态。",
                            10.5f, false, false, 0xFF064E3Bu });
        p.spans.push_back({ Rect{ 42.f, 800.f, 240.f, 18.f }, L"elcpp Native PDF Viewer", 9.f, false, false, 0xFF94A3B8u });
        p.spans.push_back({ Rect{ 480.f, 800.f, 72.f, 18.f }, L"Page 3 / 3", 9.f, true, false, 0xFF64748Bu });
        doc->impl_->syntheticPages.push_back(std::move(p));
    }
    return doc;
}

int PdfDocument::pageCount() const {
    if (!impl_) return 0;
    if (usesPdfium_) return static_cast<int>(impl_->pdfiumPages.size());
#ifdef _WIN32
    if (usesWinRt_ && impl_->winRtDoc) return impl_->winRtDoc->pageCount();
#endif
    return static_cast<int>(impl_->syntheticPages.size());
}

PageInfo PdfDocument::pageInfo(int pageIndex) const {
    if (!impl_ || pageIndex < 0) return {};
    if (usesPdfium_) {
        if (static_cast<size_t>(pageIndex) < impl_->pdfiumPages.size()) {
            return impl_->pdfiumPages[static_cast<size_t>(pageIndex)];
        }
        return {};
    }
#ifdef _WIN32
    if (usesWinRt_ && impl_->winRtDoc) {
        return impl_->winRtDoc->pageInfo(pageIndex);
    }
#endif
    if (static_cast<size_t>(pageIndex) < impl_->syntheticPages.size()) {
        return impl_->syntheticPages[static_cast<size_t>(pageIndex)].info;
    }
    return {};
}

RasterPage PdfDocument::renderPage(int pageIndex, float scale) const {
    RasterPage out;
    out.pageIndex = pageIndex;
    if (!impl_ || pageIndex < 0 || pageIndex >= pageCount()) return out;

    const PageInfo pi = pageInfo(pageIndex);
    int w = 0, h = 0;
    float effScale = 1.f;
    capRasterDims(pi.widthPt, pi.heightPt, scale, &w, &h, &effScale);
    out.pixelWidth = w;
    out.pixelHeight = h;
    out.scale = effScale;

    if (usesPdfium_) {
        std::lock_guard<std::mutex> lk(pdfiumMutex());
        auto& api = pdfiumApi();
        if (!api.loaded || !impl_->fpdfDoc) return {};
        void* page = api.loadPage(impl_->fpdfDoc, pageIndex);
        if (!page) return {};
        std::vector<uint8_t> bgra(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 255u);
        // FPDFBitmap_BGRA = 4
        void* bmp = api.bitmapCreateEx(w, h, 4, bgra.data(), w * 4);
        if (bmp) {
            api.bitmapFillRect(bmp, 0, 0, w, h, 0xFFFFFFFFul);
            api.renderPageBitmap(bmp, page, 0, 0, w, h, 0, 0x01 /* FPDF_ANNOT */);
            api.bitmapDestroy(bmp);
        }
        api.closePage(page);
        out.rgba.resize(bgra.size());
        for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
            out.rgba[i + 0] = bgra[i + 2];
            out.rgba[i + 1] = bgra[i + 1];
            out.rgba[i + 2] = bgra[i + 0];
            out.rgba[i + 3] = 255u;
        }
        return out;
    }

#ifdef _WIN32
    if (usesWinRt_ && impl_->winRtDoc) {
        int actualW = 0;
        int actualH = 0;
        if (!impl_->winRtDoc->renderPage(pageIndex, w, h, &actualW, &actualH, out.rgba)) {
            return {};
        }
        out.pixelWidth = actualW;
        out.pixelHeight = actualH;
        return out;
    }
#endif

    // 内置矢量页软件光栅化（白色纸张 + 几何底块与图表）
    out.rgba.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 255u);
    const SyntheticPage& sp = impl_->syntheticPages[static_cast<size_t>(pageIndex)];
    const float sx = static_cast<float>(w) / std::max(1.f, sp.info.widthPt);
    const float sy = static_cast<float>(h) / std::max(1.f, sp.info.heightPt);
    for (const auto& f : sp.fills) {
        const int x0 = static_cast<int>(std::floor(f.ptRect.x * sx));
        const int y0 = static_cast<int>(std::floor(f.ptRect.y * sy));
        const int x1 = static_cast<int>(std::ceil((f.ptRect.x + f.ptRect.w) * sx));
        const int y1 = static_cast<int>(std::ceil((f.ptRect.y + f.ptRect.h) * sy));
        fillRectRgba(out.rgba, w, h, x0, y0, x1, y1, f.argb);
    }
    return out;
}

std::vector<TextSpan> PdfDocument::extractText(int pageIndex) const {
    if (!impl_ || pageIndex < 0 || pageIndex >= pageCount()) return {};
    if (!usesPdfium_) {
        if (usesWinRt_) return {};
        return impl_->syntheticPages[static_cast<size_t>(pageIndex)].spans;
    }

    std::vector<TextSpan> out;
    std::lock_guard<std::mutex> lk(pdfiumMutex());
    auto& api = pdfiumApi();
    if (!api.loaded || !impl_->fpdfDoc || !api.textLoadPage || !api.textCountChars || !api.textGetUnicode ||
        !api.textGetCharBox) {
        return out;
    }
    void* page = api.loadPage(impl_->fpdfDoc, pageIndex);
    if (!page) return out;
    const float pageH = api.getPageHeightF(page);
    if (void* tp = api.textLoadPage(page)) {
        const int n = std::min(api.textCountChars(tp), 16384);
        TextSpan curLine;
        bool hasLine = false;
        double curTop = 0.0, curBot = 0.0, curLeft = 0.0, curRight = 0.0;
        for (int i = 0; i < n; ++i) {
            const unsigned int uc = api.textGetUnicode(tp, i);
            if (uc == 0 || uc == '\r') continue;
            if (uc == '\n') {
                if (hasLine && !curLine.text.empty()) {
                    curLine.pageRect = Rect{ static_cast<float>(curLeft), static_cast<float>(curTop),
                                             static_cast<float>(std::max(1.0, curRight - curLeft)),
                                             static_cast<float>(std::max(1.0, curBot - curTop)) };
                    out.push_back(std::move(curLine));
                    curLine = TextSpan{};
                    hasLine = false;
                }
                continue;
            }
            double l = 0, r = 0, b = 0, t = 0;
            if (api.textGetCharBox(tp, i, &l, &r, &b, &t)) {
                const double topY = static_cast<double>(pageH) - t;
                const double botY = static_cast<double>(pageH) - b;
                const double lineH = std::max(8.0, curBot - curTop);
                // 换行、跨列大空隙（如表格单元格）或横向回折时切分独立 TextSpan，提升表格选区精度
                const bool breakSpan =
                    hasLine && (std::fabs(topY - curTop) > std::max(6.0, lineH * 0.65) ||
                                (l - curRight) > std::max(14.0, lineH * 1.45) ||
                                l < (curLeft - 2.0));
                if (breakSpan) {
                    curLine.pageRect = Rect{ static_cast<float>(curLeft), static_cast<float>(curTop),
                                             static_cast<float>(std::max(1.0, curRight - curLeft)),
                                             static_cast<float>(std::max(1.0, curBot - curTop)) };
                    out.push_back(std::move(curLine));
                    curLine = TextSpan{};
                    hasLine = false;
                }
                if (!hasLine) {
                    curLeft = l;
                    curRight = r;
                    curTop = topY;
                    curBot = botY;
                    hasLine = true;
                } else {
                    curLeft = std::min(curLeft, l);
                    curRight = std::max(curRight, r);
                    curTop = std::min(curTop, topY);
                    curBot = std::max(curBot, botY);
                }
                if constexpr (sizeof(wchar_t) == 2) {
                    if (uc > 0xFFFFu && uc <= 0x10FFFFu) {
                        const uint32_t u = uc - 0x10000u;
                        curLine.text.push_back(static_cast<wchar_t>(0xD800u + (u >> 10)));
                        curLine.text.push_back(static_cast<wchar_t>(0xDC00u + (u & 0x3FFu)));
                    } else {
                        curLine.text.push_back(static_cast<wchar_t>(uc));
                    }
                } else {
                    curLine.text.push_back(static_cast<wchar_t>(uc));
                }
            }
        }
        if (hasLine && !curLine.text.empty()) {
            curLine.pageRect = Rect{ static_cast<float>(curLeft), static_cast<float>(curTop),
                                     static_cast<float>(std::max(1.0, curRight - curLeft)),
                                     static_cast<float>(std::max(1.0, curBot - curTop)) };
            out.push_back(std::move(curLine));
        }
        api.textClosePage(tp);
    }
    api.closePage(page);
    return out;
}

}  // namespace el::pdf
