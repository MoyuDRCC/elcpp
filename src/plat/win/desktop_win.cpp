// Win32 桌面原生集成实现：
// 1) 图片剪贴板（支持 PNG 注册格式 + CF_DIBV5 / CF_DIB，含 Alpha 通道无损读写）；
// 2) 原生 OLE 文件拖出（纯 COM IDataObject + IDropSource + CF_HDROP + DoDragDrop）；
// 3) 系统通知气泡（Shell_NotifyIconW NIF_INFO，零 MSIX/WinRT 打包依赖）；
// 4) 单实例互斥与二次启动载荷转发（命名 Mutex + 隐藏消息窗 WM_COPYDATA）。
#include "desktop_win.h"
#include "el/plat/single_instance.h"

#include <objbase.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace elc {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint64_t kMaxClipboardPixels = 64ull * 1024ull * 1024ull;  // 64 MP 安全上限（防止恶意剪贴板图像 OOM）

UINT pngClipboardFormat() {
    static const UINT fmt = RegisterClipboardFormatW(L"PNG");
    return fmt;
}

const std::vector<UINT>& encodedImageClipboardFormats() {
    static const std::vector<UINT> fmts = [] {
        std::vector<UINT> out;
        if (const UINT png = pngClipboardFormat(); png != 0) out.push_back(png);
        for (const wchar_t* name : { L"image/png", L"JFIF", L"image/jpeg", L"GIF", L"image/webp" }) {
            if (const UINT id = RegisterClipboardFormatW(name); id != 0) out.push_back(id);
        }
        return out;
    }();
    return fmts;
}

bool hasExplicitPngClipboardFormat() {
    static const UINT kMimePng = RegisterClipboardFormatW(L"image/png");
    const UINT kPng = pngClipboardFormat();
    return (kPng != 0 && IsClipboardFormatAvailable(kPng) != FALSE) ||
           (kMimePng != 0 && IsClipboardFormatAvailable(kMimePng) != FALSE);
}

bool decodeHBitmapToRgba(HBITMAP hbm, el::ClipboardImage& out) {
    if (!hbm) return false;
    BITMAP bm{};
    if (GetObjectW(hbm, sizeof(bm), &bm) != sizeof(bm)) return false;
    const int64_t rawW = bm.bmWidth;
    const int64_t rawH = bm.bmHeight < 0 ? -bm.bmHeight : bm.bmHeight;
    if (rawW <= 0 || rawH <= 0 || rawW > 16384 || rawH > 16384) return false;
    if (static_cast<uint64_t>(rawW) * static_cast<uint64_t>(rawH) > kMaxClipboardPixels) return false;
    const int w = static_cast<int>(rawW);
    const int h = static_cast<int>(rawH);

    HDC hdc = GetDC(nullptr);
    if (!hdc) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> bgra(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    const int rows = GetDIBits(hdc, hbm, 0, static_cast<UINT>(h), bgra.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (rows != h) return false;

    out.width = w;
    out.height = h;
    out.rgba.resize(bgra.size());
    bool anyNonZeroAlpha = false;
    for (size_t i = 0; i < bgra.size(); i += 4) {
        out.rgba[i + 0] = bgra[i + 2];
        out.rgba[i + 1] = bgra[i + 1];
        out.rgba[i + 2] = bgra[i + 0];
        out.rgba[i + 3] = bgra[i + 3];
        if (bgra[i + 3] != 0) anyNonZeroAlpha = true;
    }
    if (!anyNonZeroAlpha) {
        for (size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255u;
    }
    return true;
}

HWND gFallbackClipOwner = nullptr;

HWND resolveClipboardOwner(HWND owner) {
    if (owner && IsWindow(owner)) return owner;
    // 无可见窗口时（如无头工具），创建常驻消息窗作为剪贴板属主，随平台退出统一销毁
    if (!gFallbackClipOwner || !IsWindow(gFallbackClipOwner)) {
        gFallbackClipOwner = CreateWindowExW(0, L"STATIC", L"elcpp_clip_owner", 0,
                                             0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
    return gFallbackClipOwner;
}

bool openClipboardWithRetry(HWND owner) {
    HWND target = resolveClipboardOwner(owner);
    for (int attempt = 0; attempt < 24; ++attempt) {
        if (OpenClipboard(target)) return true;
        Sleep(attempt < 4 ? 2 : 8);
    }
    return false;
}

struct ScopedOleInit {
    bool initialized = false;
    ScopedOleInit() {
        const HRESULT hr = OleInitialize(nullptr);
        initialized = (hr == S_OK || hr == S_FALSE);
    }
    ~ScopedOleInit() {
        if (initialized) OleUninitialize();
    }
};

bool decodeWicMemoryToRgba(const void* data, size_t size, el::ClipboardImage& out) {
    if (!data || size == 0 || size > 128u * 1024u * 1024u) return false;
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool ownsCom = (coHr == S_OK || coHr == S_FALSE);
    struct ComGuard {
        bool own;
        ~ComGuard() { if (own) CoUninitialize(); }
    } guard{ ownsCom };

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) {
        return false;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(static_cast<const BYTE*>(data)),
                                            static_cast<DWORD>(size)))) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return false;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 16384 || h > 16384) return false;
    if (static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > kMaxClipboardPixels) return false;

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))) return false;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    if (FAILED(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(out.rgba.size()), out.rgba.data()))) {
        out = {};
        return false;
    }
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
        std::swap(out.rgba[i + 0], out.rgba[i + 2]);
    }
    return true;
}

bool encodeRgbaToPngMemory(const el::ClipboardImage& image, std::vector<uint8_t>& outPng) {
    if (image.empty()) return false;
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool ownsCom = (coHr == S_OK || coHr == S_FALSE);
    struct ComGuard {
        bool own;
        ~ComGuard() { if (own) CoUninitialize(); }
    } guard{ ownsCom };

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) {
        return false;
    }
    ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memStream))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return false;
    if (FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    const UINT w = static_cast<UINT>(image.width);
    const UINT h = static_cast<UINT>(image.height);
    if (FAILED(frame->SetSize(w, h))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;

    std::vector<uint8_t> bgra(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    for (size_t i = 0; i < bgra.size(); i += 4) {
        bgra[i + 0] = image.rgba[i + 2];
        bgra[i + 1] = image.rgba[i + 1];
        bgra[i + 2] = image.rgba[i + 0];
        bgra[i + 3] = image.rgba[i + 3];
    }
    if (FAILED(frame->WritePixels(h, w * 4u, static_cast<UINT>(bgra.size()), bgra.data()))) return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;

    STATSTG stg{};
    const bool hasStat = SUCCEEDED(memStream->Stat(&stg, STATFLAG_NONAME));
    HGLOBAL hGlobal = nullptr;
    if (FAILED(GetHGlobalFromStream(memStream.Get(), &hGlobal)) || !hGlobal) return false;
    SIZE_T bytes = GlobalSize(hGlobal);
    if (hasStat && stg.cbSize.QuadPart > 0 && stg.cbSize.QuadPart < bytes) {
        bytes = static_cast<SIZE_T>(stg.cbSize.QuadPart);
    }
    const void* raw = GlobalLock(hGlobal);
    if (!raw || bytes == 0) return false;
    outPng.assign(static_cast<const uint8_t*>(raw), static_cast<const uint8_t*>(raw) + bytes);
    GlobalUnlock(hGlobal);
    return !outPng.empty();
}

uint8_t extractMaskedChannel(uint32_t pixel, uint32_t mask, uint8_t emptyDefault) {
    if (mask == 0) return emptyDefault;
    const int shift = std::countr_zero(mask);
    const uint32_t shiftedMask = mask >> shift;
    const int bits = std::countr_one(shiftedMask);
    const uint32_t maxV = (bits >= 32) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
    if (maxV == 0) return emptyDefault;
    const uint32_t v = (pixel >> shift) & maxV;
    if (maxV == 0xFFu) return static_cast<uint8_t>(v);
    return static_cast<uint8_t>((static_cast<uint64_t>(v) * 255ull + maxV / 2ull) / maxV);
}

bool decodeDibToRgba(const uint8_t* bytes, size_t totalSize, el::ClipboardImage& out) {
    if (!bytes || totalSize < sizeof(BITMAPINFOHEADER)) return false;
    BITMAPINFOHEADER hdr{};
    std::memcpy(&hdr, bytes, sizeof(hdr));
    if (hdr.biSize < sizeof(BITMAPINFOHEADER) || hdr.biSize > totalSize) return false;
    // BI_PNG / BI_JPEG 内嵌压缩流直接转交 WIC 解码
    if (hdr.biCompression == BI_PNG || hdr.biCompression == BI_JPEG) {
        return decodeWicMemoryToRgba(bytes + hdr.biSize, totalSize - hdr.biSize, out);
    }
    const int64_t rawW = hdr.biWidth;
    const int64_t rawH = hdr.biHeight;
    const int64_t absH = rawH < 0 ? -rawH : rawH;
    const bool topDown = rawH < 0;
    if (rawW <= 0 || absH <= 0 || rawW > 16384 || absH > 16384) return false;
    if (static_cast<uint64_t>(rawW) * static_cast<uint64_t>(absH) > kMaxClipboardPixels) return false;
    const int w = static_cast<int>(rawW);
    const int h = static_cast<int>(absH);
    if (hdr.biBitCount != 32 && hdr.biBitCount != 24) return false;
    if (hdr.biCompression != BI_RGB && hdr.biCompression != BI_BITFIELDS) return false;

    const size_t srcStride = ((static_cast<size_t>(w) * hdr.biBitCount + 31u) / 32u) * 4u;
    uint32_t rMask = 0x00FF0000u;
    uint32_t gMask = 0x0000FF00u;
    uint32_t bMask = 0x000000FFu;
    uint32_t aMask = 0xFF000000u;
    bool hasCustomMasks = false;

    size_t pixelOffset = hdr.biSize;
    if (hdr.biCompression == BI_BITFIELDS) {
        if (hdr.biSize >= sizeof(BITMAPV4HEADER)) {
            BITMAPV4HEADER v4{};
            std::memcpy(&v4, bytes, sizeof(v4));
            rMask = v4.bV4RedMask;
            gMask = v4.bV4GreenMask;
            bMask = v4.bV4BlueMask;
            aMask = v4.bV4AlphaMask;
            hasCustomMasks = true;
            // Win32 user32 由 CF_DIB 合成 CF_DIBV5 时会在 124 字节头后附加 12 字节重复掩码表
            const DWORD masks3[3] = { rMask, gMask, bMask };
            if (pixelOffset + sizeof(masks3) <= totalSize &&
                srcStride * static_cast<size_t>(h) <= totalSize - (pixelOffset + sizeof(masks3)) &&
                std::memcmp(bytes + pixelOffset, masks3, sizeof(masks3)) == 0) {
                pixelOffset += sizeof(masks3);
            }
        } else if (hdr.biSize == 52u || hdr.biSize == 56u) {
            DWORD masks[4]{};
            const size_t maskCount = (hdr.biSize == 56u) ? 4u : 3u;
            std::memcpy(masks, bytes + sizeof(BITMAPINFOHEADER), maskCount * sizeof(DWORD));
            rMask = masks[0];
            gMask = masks[1];
            bMask = masks[2];
            aMask = (maskCount == 4u) ? masks[3] : 0u;
            hasCustomMasks = true;
        } else if (hdr.biSize == sizeof(BITMAPINFOHEADER)) {
            if (pixelOffset + 3u * sizeof(DWORD) > totalSize) return false;
            DWORD masks[3]{};
            std::memcpy(masks, bytes + pixelOffset, sizeof(masks));
            rMask = masks[0];
            gMask = masks[1];
            bMask = masks[2];
            aMask = 0u;
            hasCustomMasks = true;
            pixelOffset += 3u * sizeof(DWORD);
        } else {
            return false;
        }
    } else if (hdr.biClrUsed > 0) {
        if (hdr.biClrUsed > 256u) return false;
        pixelOffset += static_cast<size_t>(hdr.biClrUsed) * sizeof(RGBQUAD);
    }
    // BITMAPV5HEADER 内嵌 ICC Profile 位于头后像素前时跳过该段，避免色彩配置文件污染像素偏移
    if (hdr.biSize >= sizeof(BITMAPV5HEADER) && totalSize >= sizeof(BITMAPV5HEADER)) {
        BITMAPV5HEADER v5{};
        std::memcpy(&v5, bytes, sizeof(v5));
        if (v5.bV5CSType == PROFILE_EMBEDDED && v5.bV5ProfileSize > 0 &&
            v5.bV5ProfileData == pixelOffset &&
            pixelOffset + v5.bV5ProfileSize <= totalSize &&
            srcStride * static_cast<size_t>(h) <= totalSize - (pixelOffset + v5.bV5ProfileSize)) {
            pixelOffset += v5.bV5ProfileSize;
        }
    }
    if (pixelOffset > totalSize || srcStride * static_cast<size_t>(h) > totalSize - pixelOffset) return false;

    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    bool anyNonZeroAlpha = false;

    for (int y = 0; y < h; ++y) {
        const int srcY = topDown ? y : (h - 1 - y);
        const uint8_t* srcRow = bytes + pixelOffset + static_cast<size_t>(srcY) * srcStride;
        uint8_t* dstRow = out.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
        for (int x = 0; x < w; ++x) {
            if (hdr.biBitCount == 32) {
                if (hasCustomMasks) {
                    uint32_t px = 0;
                    std::memcpy(&px, srcRow + x * 4, sizeof(px));
                    const uint8_t r = extractMaskedChannel(px, rMask, 0u);
                    const uint8_t g = extractMaskedChannel(px, gMask, 0u);
                    const uint8_t b = extractMaskedChannel(px, bMask, 0u);
                    const uint8_t a = extractMaskedChannel(px, aMask, 255u);
                    if (aMask != 0 && a != 0) anyNonZeroAlpha = true;
                    dstRow[x * 4 + 0] = r;
                    dstRow[x * 4 + 1] = g;
                    dstRow[x * 4 + 2] = b;
                    dstRow[x * 4 + 3] = a;
                } else {
                    const uint8_t b = srcRow[x * 4 + 0];
                    const uint8_t g = srcRow[x * 4 + 1];
                    const uint8_t r = srcRow[x * 4 + 2];
                    const uint8_t a = srcRow[x * 4 + 3];
                    if (a != 0) anyNonZeroAlpha = true;
                    dstRow[x * 4 + 0] = r;
                    dstRow[x * 4 + 1] = g;
                    dstRow[x * 4 + 2] = b;
                    dstRow[x * 4 + 3] = a;
                }
            } else {
                dstRow[x * 4 + 0] = srcRow[x * 3 + 2];
                dstRow[x * 4 + 1] = srcRow[x * 3 + 1];
                dstRow[x * 4 + 2] = srcRow[x * 3 + 0];
                dstRow[x * 4 + 3] = 255u;
            }
        }
    }
    // 许多传统 Windows 应用写入 32bpp CF_DIB 时将 alpha 全部置 0，此时应视为不透明图像
    if (hdr.biBitCount == 32 && !anyNonZeroAlpha && (!hasCustomMasks || aMask != 0)) {
        for (size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255u;
    }
    return true;
}

// ---- 纯 COM OLE 文件拖出（CF_HDROP） ----

class FileDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escapePressed, DWORD keyState) override {
        if (escapePressed) return DRAGDROP_S_CANCEL;
        if ((keyState & (MK_LBUTTON | MK_RBUTTON)) == 0) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    std::atomic<ULONG> ref_{ 1 };
};

class SingleFormatEnum final : public IEnumFORMATETC {
public:
    explicit SingleFormatEnum(const FORMATETC& fmt, size_t idx = 0) : fmt_(fmt), index_(idx) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
            *ppv = static_cast<IEnumFORMATETC*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Next(ULONG celt, FORMATETC* rgelt, ULONG* fetched) override {
        if (!rgelt) return E_POINTER;
        ULONG count = 0;
        if (celt > 0 && index_ == 0) {
            rgelt[0] = fmt_;
            index_ = 1;
            count = 1;
        }
        if (fetched) *fetched = count;
        return count == celt ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG celt) override {
        index_ = std::min<size_t>(1, index_ + celt);
        return index_ == 1 && celt > 0 ? S_FALSE : S_OK;
    }
    HRESULT STDMETHODCALLTYPE Reset() override { index_ = 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        *out = new SingleFormatEnum(fmt_, index_);
        return S_OK;
    }

private:
    FORMATETC fmt_{};
    size_t index_ = 0;
    std::atomic<ULONG> ref_{ 1 };
};

class FileDropDataObject final : public IDataObject {
public:
    explicit FileDropDataObject(std::vector<std::wstring> paths) : paths_(std::move(paths)) {
        fmt_.cfFormat = CF_HDROP;
        fmt_.ptd = nullptr;
        fmt_.dwAspect = DVASPECT_CONTENT;
        fmt_.lindex = -1;
        fmt_.tymed = TYMED_HGLOBAL;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *ppv = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* pfmt, STGMEDIUM* pmed) override {
        if (!pfmt || !pmed) return E_POINTER;
        if (QueryGetData(pfmt) != S_OK) return DV_E_FORMATETC;
        size_t chars = 1;  // 末尾双 '\0'
        for (const auto& p : paths_) chars += p.size() + 1;
        const size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (!hMem) return E_OUTOFMEMORY;
        auto* df = static_cast<DROPFILES*>(GlobalLock(hMem));
        if (!df) {
            GlobalFree(hMem);
            return E_OUTOFMEMORY;
        }
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        wchar_t* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<uint8_t*>(df) + sizeof(DROPFILES));
        for (const auto& p : paths_) {
            std::memcpy(dst, p.data(), p.size() * sizeof(wchar_t));
            dst += p.size();
            *dst++ = L'\0';
        }
        *dst = L'\0';
        GlobalUnlock(hMem);
        pmed->tymed = TYMED_HGLOBAL;
        pmed->hGlobal = hMem;
        pmed->pUnkForRelease = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* pfmt) override {
        if (!pfmt) return E_POINTER;
        if (pfmt->cfFormat == CF_HDROP && (pfmt->tymed & TYMED_HGLOBAL) != 0 && pfmt->dwAspect == DVASPECT_CONTENT) {
            return S_OK;
        }
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dir, IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        if (dir != DATADIR_GET) {
            *out = nullptr;
            return E_NOTIMPL;
        }
        *out = new SingleFormatEnum(fmt_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    std::vector<std::wstring> paths_;
    FORMATETC fmt_{};
    std::atomic<ULONG> ref_{ 1 };
};

}  // namespace

bool winHasClipboardImage() {
    for (UINT fmt : encodedImageClipboardFormats()) {
        if (IsClipboardFormatAvailable(fmt) != FALSE) return true;
    }
    return IsClipboardFormatAvailable(CF_DIBV5) != FALSE ||
           IsClipboardFormatAvailable(CF_DIB) != FALSE ||
           IsClipboardFormatAvailable(CF_BITMAP) != FALSE;
}

el::ClipboardImage winReadClipboardImage(HWND owner) {
    el::ClipboardImage result;
    if (!openClipboardWithRetry(owner)) return result;

    // 优先读取压缩图像注册格式（PNG / image/png / JFIF / GIF / WebP），保留完整 Alpha 与原始编码质量
    for (UINT fmt : encodedImageClipboardFormats()) {
        if (HANDLE hEnc = GetClipboardData(fmt)) {
            const SIZE_T bytes = GlobalSize(hEnc);
            if (const void* ptr = GlobalLock(hEnc)) {
                const bool ok = decodeWicMemoryToRgba(ptr, static_cast<size_t>(bytes), result);
                GlobalUnlock(hEnc);
                if (ok) {
                    CloseClipboard();
                    return result;
                }
            }
        }
    }

    for (UINT fmt : { static_cast<UINT>(CF_DIBV5), static_cast<UINT>(CF_DIB) }) {
        if (HANDLE hDib = GetClipboardData(fmt)) {
            const SIZE_T bytes = GlobalSize(hDib);
            if (const void* ptr = GlobalLock(hDib)) {
                const bool ok = decodeDibToRgba(static_cast<const uint8_t*>(ptr), static_cast<size_t>(bytes), result);
                GlobalUnlock(hDib);
                if (ok) {
                    CloseClipboard();
                    return result;
                }
            }
        }
    }

    if (auto hbm = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP))) {
        (void)decodeHBitmapToRgba(hbm, result);
    }
    CloseClipboard();
    return result;
}

bool winHasClipboardFiles() {
    return IsClipboardFormatAvailable(CF_HDROP) != FALSE;
}

std::vector<std::wstring> winReadClipboardFiles(HWND owner) {
    std::vector<std::wstring> out;
    if (!IsClipboardFormatAvailable(CF_HDROP)) return out;
    if (!openClipboardWithRetry(owner)) return out;
    if (auto hDrop = static_cast<HDROP>(GetClipboardData(CF_HDROP))) {
        const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
        out.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0) continue;
            std::wstring path(static_cast<size_t>(len) + 1u, L'\0');
            if (DragQueryFileW(hDrop, i, path.data(), len + 1u) > 0) {
                path.resize(len);
                out.push_back(std::move(path));
            }
        }
        // 注意：剪贴板 HDROP 归系统所有，禁止调用 DragFinish
    }
    CloseClipboard();
    return out;
}

bool winHasClipboardText() {
    return IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE ||
           IsClipboardFormatAvailable(CF_TEXT) != FALSE;
}

bool winClipboardHasOfficeRichFormat() {
    // 浏览器/现代截图工具显式写入 PNG 时，不视为 Office 纯文本快照
    if (hasExplicitPngClipboardFormat()) return false;
    static const UINT kRtf = RegisterClipboardFormatW(L"Rich Text Format");
    static const UINT kBiff12 = RegisterClipboardFormatW(L"Biff12");
    static const UINT kBiff8 = RegisterClipboardFormatW(L"Biff8");
    static const UINT kXmlSheet = RegisterClipboardFormatW(L"XML Spreadsheet");
    return (kRtf != 0 && IsClipboardFormatAvailable(kRtf) != FALSE) ||
           (kBiff12 != 0 && IsClipboardFormatAvailable(kBiff12) != FALSE) ||
           (kBiff8 != 0 && IsClipboardFormatAvailable(kBiff8) != FALSE) ||
           (kXmlSheet != 0 && IsClipboardFormatAvailable(kXmlSheet) != FALSE);
}

bool winWriteClipboardImage(HWND owner, const el::ClipboardImage& image) {
    if (image.empty() || image.width > 16384 || image.height > 16384) return false;
    if (static_cast<uint64_t>(image.width) * static_cast<uint64_t>(image.height) > kMaxClipboardPixels) return false;

    // 在 OpenClipboard 之前完成全部像素重排与 WIC PNG 压缩，最小化全局剪贴板锁持有时间
    const size_t pixelBytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4u;
    const size_t dibSize = sizeof(BITMAPINFOHEADER) + pixelBytes;
    HGLOBAL hDib = GlobalAlloc(GMEM_MOVEABLE, dibSize);
    if (hDib) {
        if (auto* raw = static_cast<uint8_t*>(GlobalLock(hDib))) {
            BITMAPINFOHEADER hdr{};
            hdr.biSize = sizeof(BITMAPINFOHEADER);
            hdr.biWidth = image.width;
            hdr.biHeight = -image.height;  // top-down
            hdr.biPlanes = 1;
            hdr.biBitCount = 32;
            hdr.biCompression = BI_RGB;
            hdr.biSizeImage = static_cast<DWORD>(pixelBytes);
            std::memcpy(raw, &hdr, sizeof(hdr));
            uint8_t* dst = raw + sizeof(hdr);
            for (size_t i = 0; i < pixelBytes; i += 4) {
                dst[i + 0] = image.rgba[i + 2];
                dst[i + 1] = image.rgba[i + 1];
                dst[i + 2] = image.rgba[i + 0];
                dst[i + 3] = image.rgba[i + 3];
            }
            GlobalUnlock(hDib);
        } else {
            GlobalFree(hDib);
            hDib = nullptr;
        }
    }

    HGLOBAL hPng = nullptr;
    const UINT pngFmt = pngClipboardFormat();
    std::vector<uint8_t> png;
    if (pngFmt != 0 && encodeRgbaToPngMemory(image, png)) {
        hPng = GlobalAlloc(GMEM_MOVEABLE, png.size());
        if (hPng) {
            if (void* dst = GlobalLock(hPng)) {
                std::memcpy(dst, png.data(), png.size());
                GlobalUnlock(hPng);
            } else {
                GlobalFree(hPng);
                hPng = nullptr;
            }
        }
    }

    if (!hDib && !hPng) return false;
    if (!openClipboardWithRetry(owner)) {
        if (hDib) GlobalFree(hDib);
        if (hPng) GlobalFree(hPng);
        return false;
    }
    EmptyClipboard();

    bool wroteAny = false;
    if (hDib) {
        if (SetClipboardData(CF_DIB, hDib)) wroteAny = true;
        else GlobalFree(hDib);
    }
    if (hPng) {
        if (SetClipboardData(pngFmt, hPng)) wroteAny = true;
        else GlobalFree(hPng);
    }

    CloseClipboard();
    return wroteAny;
}

namespace {

struct NotificationHost {
    static constexpr UINT kNotifySlotId = 0x454Cu;
    static constexpr UINT_PTR kCleanupTimerId = 1u;
    HWND hwnd = nullptr;
    bool iconAdded = false;

    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<NotificationHost*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_TIMER && wp == kCleanupTimerId && self) {
            KillTimer(h, kCleanupTimerId);
            self->removeIcon();
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    void removeIcon() {
        if (!iconAdded || !hwnd) return;
        NOTIFYICONDATAW del{};
        del.cbSize = sizeof(del);
        del.hWnd = hwnd;
        del.uID = kNotifySlotId;
        Shell_NotifyIconW(NIM_DELETE, &del);
        iconAdded = false;
    }

    NotificationHost() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &NotificationHost::wndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"ElcppSystemNoticeHost";
        RegisterClassExW(&wc);
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"elcpp_notice", WS_POPUP,
                               0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
        if (hwnd) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        }
    }

    ~NotificationHost() {
        removeIcon();
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }
};

std::unique_ptr<NotificationHost> gNotifyHost;

}  // namespace

bool winShowSystemNotification(HWND owner, const el::SystemNotification& notice) {
    // 使用专用常驻通知宿主窗承载 Shell_NotifyIconW，与单窗口生命周期解耦并在气泡期满后自动回收托盘图标
    if (!gNotifyHost) gNotifyHost = std::make_unique<NotificationHost>();
    NotificationHost& host = *gNotifyHost;
    HWND targetHwnd = host.hwnd ? host.hwnd : ((owner && IsWindow(owner)) ? owner : nullptr);
    if (!targetHwnd) return false;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = targetHwnd;
    nid.uID = NotificationHost::kNotifySlotId;
    nid.uFlags = NIF_ICON | NIF_INFO | NIF_TIP;
    HICON exeIcon = loadExecutableIcon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
    nid.hIcon = exeIcon ? exeIcon : LoadIconW(nullptr, IDI_INFORMATION);

    auto copyTrunc = [](wchar_t* dst, size_t cap, const std::wstring& src) {
        if (cap == 0) return;
        const size_t n = std::min(src.size(), cap - 1);
        if (n > 0) std::memcpy(dst, src.data(), n * sizeof(wchar_t));
        dst[n] = L'\0';
    };
    copyTrunc(nid.szInfoTitle, sizeof(nid.szInfoTitle) / sizeof(wchar_t), notice.title);
    copyTrunc(nid.szInfo, sizeof(nid.szInfo) / sizeof(wchar_t), notice.body);
    copyTrunc(nid.szTip, sizeof(nid.szTip) / sizeof(wchar_t), notice.title.empty() ? L"elcpp" : notice.title);
    nid.dwInfoFlags = (notice.level == 1) ? NIIF_WARNING : (notice.level == 2 ? NIIF_ERROR : NIIF_INFO);

    // 已挂载则直接刷新气泡；未挂载则单次 NIM_ADD（已含 NIF_INFO，避免双弹气泡）
    bool ok = false;
    if (host.iconAdded && targetHwnd == host.hwnd) {
        ok = Shell_NotifyIconW(NIM_MODIFY, &nid) != FALSE;
        if (!ok) host.iconAdded = false;
    }
    if (!ok) {
        ok = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
        if (ok && targetHwnd == host.hwnd) host.iconAdded = true;
    }
    if (ok && targetHwnd == host.hwnd) {
        SetTimer(host.hwnd, NotificationHost::kCleanupTimerId, 9000, nullptr);
    }
    if (exeIcon) DestroyIcon(exeIcon);
    return ok;
}

bool winStartFileDrag(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;
    ScopedOleInit ole;
    if (!ole.initialized) return false;

    auto* dataObj = new FileDropDataObject(paths);
    auto* dropSrc = new FileDropSource();
    DWORD effect = DROPEFFECT_NONE;
    const HRESULT hr = DoDragDrop(dataObj, dropSrc, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
    dropSrc->Release();
    dataObj->Release();
    return hr == DRAGDROP_S_DROP;
}

void winShutdownDesktop() {
    gNotifyHost.reset();
    if (gFallbackClipOwner) {
        if (IsWindow(gFallbackClipOwner)) DestroyWindow(gFallbackClipOwner);
        gFallbackClipOwner = nullptr;
    }
}

std::wstring winReadClipboardText(HWND owner) {
    if (!openClipboardWithRetry(owner)) return {};
    std::wstring text;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* chars = static_cast<const wchar_t*>(GlobalLock(data))) {
            text = chars;
            GlobalUnlock(data);
        }
    } else if (HANDLE ansi = GetClipboardData(CF_TEXT)) {
        if (const auto* chars = static_cast<const char*>(GlobalLock(ansi))) {
            const int len = MultiByteToWideChar(CP_ACP, 0, chars, -1, nullptr, 0);
            if (len > 1) {
                std::wstring buffer(static_cast<size_t>(len), L'\0');
                MultiByteToWideChar(CP_ACP, 0, chars, -1, buffer.data(), len);
                buffer.resize(static_cast<size_t>(len) - 1);
                text.swap(buffer);
            }
            GlobalUnlock(ansi);
        }
    }
    CloseClipboard();
    return text;
}

void winWriteClipboardText(HWND owner, std::wstring_view text) {
    if (!openClipboardWithRetry(owner)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HANDLE mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        bool locked = false;
        if (auto* dst = static_cast<wchar_t*>(GlobalLock(mem))) {
            std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
            dst[text.size()] = L'\0';
            GlobalUnlock(mem);
            locked = true;
        }
        if (!locked || !SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
}

void winWriteClipboardTextConcealed(HWND owner, std::wstring_view text) {
    if (!openClipboardWithRetry(owner)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HANDLE mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        bool locked = false;
        if (auto* dst = static_cast<wchar_t*>(GlobalLock(mem))) {
            std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
            dst[text.size()] = L'\0';
            GlobalUnlock(mem);
            locked = true;
        }
        if (!locked || !SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    // 写入 Windows 剪贴板隐私标记：禁止 Win+V 历史记录、云剪贴板同步与剪贴板监视器采集
    auto setDwordFormat = [](const wchar_t* name, DWORD value) {
        const UINT fmt = RegisterClipboardFormatW(name);
        if (fmt == 0) return;
        if (HANDLE mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD))) {
            bool ok = false;
            if (auto* p = static_cast<DWORD*>(GlobalLock(mem))) {
                *p = value;
                GlobalUnlock(mem);
                ok = true;
            }
            if (!ok || !SetClipboardData(fmt, mem)) GlobalFree(mem);
        }
    };
    setDwordFormat(L"ExcludeClipboardContentFromMonitorProcessing", 1u);
    setDwordFormat(L"CanIncludeInClipboardHistory", 0u);
    setDwordFormat(L"CanUploadToCloudClipboard", 0u);
    CloseClipboard();
}

}  // namespace elc

// ---- 单实例互斥与二次启动载荷转发（el::SingleInstance） ----

namespace el {

struct SingleInstance::Impl {
    static constexpr ULONG_PTR kCopyDataTag = 0x454C5349u;  // "ELSI"
    static constexpr DWORD kMaxCopyDataBytes = 64u * 1024u;
    std::wstring appId;
    std::wstring mutexName;
    std::wstring windowTitle;
    HANDLE mutex = nullptr;
    HWND msgHwnd = nullptr;
    bool primary = false;
    ActivateHandler onActivate;

    static LRESULT CALLBACK msgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_COPYDATA && self) {
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (cds && cds->dwData == kCopyDataTag && cds->cbData <= kMaxCopyDataBytes && self->onActivate) {
                std::wstring payload;
                if (cds->lpData && cds->cbData >= sizeof(wchar_t)) {
                    const size_t chars = cds->cbData / sizeof(wchar_t);
                    payload.assign(static_cast<const wchar_t*>(cds->lpData), chars);
                    while (!payload.empty() && payload.back() == L'\0') payload.pop_back();
                }
                self->onActivate(payload);
                return TRUE;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static const wchar_t* className() {
        static const wchar_t kCls[] = L"ElcppSingleInstanceMsgWin";
        static const bool registered = [] {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &Impl::msgProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kCls;
            return RegisterClassExW(&wc) != 0;
        }();
        (void)registered;
        return kCls;
    }

    ~Impl() { release(); }

    void release() {
        if (msgHwnd) {
            DestroyWindow(msgHwnd);
            msgHwnd = nullptr;
        }
        if (mutex) {
            if (primary) ReleaseMutex(mutex);
            CloseHandle(mutex);
            mutex = nullptr;
        }
        primary = false;
    }
};

SingleInstance::SingleInstance(std::wstring_view appId) : impl_(std::make_unique<Impl>()) {
    uint64_t hash = 14695981039346656037ull;
    impl_->appId.reserve(std::min<size_t>(appId.size(), 48) + 17);
    for (wchar_t ch : appId) {
        hash ^= static_cast<uint32_t>(ch);
        hash *= 1099511628211ull;
        if (impl_->appId.size() < 40) {
            const bool ok = (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') ||
                            (ch >= L'a' && ch <= L'z') || ch == L'.' || ch == L'_' || ch == L'-';
            impl_->appId.push_back(ok ? ch : L'_');
        }
    }
    if (impl_->appId.empty()) impl_->appId = L"default";
    wchar_t hex[18]{};
    std::swprintf(hex, sizeof(hex) / sizeof(wchar_t), L"_%016llx", static_cast<unsigned long long>(hash));
    impl_->appId += hex;
    impl_->mutexName = L"Local\\elcpp_si_" + impl_->appId;
    impl_->windowTitle = L"elcpp_si_win_" + impl_->appId;
}

SingleInstance::~SingleInstance() = default;

bool SingleInstance::acquire(ActivateHandler onActivate) {
    impl_->release();
    impl_->onActivate = std::move(onActivate);
    SetLastError(0);
    impl_->mutex = CreateMutexW(nullptr, TRUE, impl_->mutexName.c_str());
    if (!impl_->mutex) return false;
    const DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS || err == ERROR_ACCESS_DENIED) {
        CloseHandle(impl_->mutex);
        impl_->mutex = nullptr;
        impl_->primary = false;
        return false;
    }
    impl_->primary = true;
    impl_->msgHwnd = CreateWindowExW(0, Impl::className(), impl_->windowTitle.c_str(), 0,
                                     0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (impl_->msgHwnd) {
        SetWindowLongPtrW(impl_->msgHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl_.get()));
        ChangeWindowMessageFilterEx(impl_->msgHwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    }
    return true;
}

bool SingleInstance::sendToPrimary(std::wstring_view payload) const {
    HWND target = nullptr;
    for (int attempt = 0; attempt < 12; ++attempt) {
        target = FindWindowExW(HWND_MESSAGE, nullptr, Impl::className(), impl_->windowTitle.c_str());
        if (target) break;
        Sleep(5);
    }
    if (!target) return false;
    DWORD primaryPid = 0;
    GetWindowThreadProcessId(target, &primaryPid);
    if (primaryPid != 0) AllowSetForegroundWindow(primaryPid);

    constexpr size_t kMaxChars = (Impl::kMaxCopyDataBytes / sizeof(wchar_t)) - 1u;
    std::wstring buf(payload.substr(0, std::min(payload.size(), kMaxChars)));
    COPYDATASTRUCT cds{};
    cds.dwData = Impl::kCopyDataTag;
    cds.cbData = static_cast<DWORD>((buf.size() + 1) * sizeof(wchar_t));
    cds.lpData = buf.data();
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                               SMTO_ABORTIFHUNG, 1500, &result) != 0;
}

bool SingleInstance::isPrimary() const { return impl_->primary; }
void SingleInstance::release() { impl_->release(); }

}  // namespace el
