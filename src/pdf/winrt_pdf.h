// Windows 10/11 原生 WinRT Windows.Data.Pdf 渲染后端（零外部 DLL 依赖，纯 COM/WinRT ABI）。
#pragma once

#include "el/pdf/document.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace el::pdf::detail {

#ifdef _WIN32

class WinRtPdfDoc {
public:
    ~WinRtPdfDoc();
    WinRtPdfDoc(const WinRtPdfDoc&) = delete;
    WinRtPdfDoc& operator=(const WinRtPdfDoc&) = delete;

    // 探测当前系统是否可用 Windows.Data.Pdf（Windows 10/11 原生内置）
    static bool isAvailable();

    // 从内存字节打开真实 PDF（若密码保护或文档损坏，outInvalidDoc 置 true，返回空指针）
    static std::unique_ptr<WinRtPdfDoc> open(const uint8_t* data, size_t size, bool* outInvalidDoc);

    int pageCount() const;
    PageInfo pageInfo(int pageIndex) const;

    // 线程安全（内部加锁）：按目标像素尺寸光栅化为未预乘 RGBA8888（输出实际解码宽高）
    bool renderPage(int pageIndex, int pixelWidth, int pixelHeight, int* outWidth, int* outHeight,
                    std::vector<uint8_t>& outRgba) const;

private:
    struct State;
    WinRtPdfDoc();
    std::unique_ptr<State> state_;
};

#endif

}  // namespace el::pdf::detail
