// Linux 平台层图标解码与进程标识辅助：窗口图标与托盘图标共用，避免在平台库里重复编译 stb_image。
#include "plat_linux_internal.h"
#include "utf.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include <stb_image.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace elx {
namespace {

// 内置 24x24 默认应用图标（带边缘抗锯齿的圆角蓝色徽章）
TrayIconImage makeDefaultIcon() {
    constexpr int kS = 24;
    TrayIconImage out;
    out.width = kS;
    out.height = kS;
    out.rgba.assign(static_cast<size_t>(kS) * static_cast<size_t>(kS) * 4u, 0);
    for (int y = 0; y < kS; ++y) {
        for (int x = 0; x < kS; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - 12.f;
            const float dy = static_cast<float>(y) + 0.5f - 12.f;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float outerAlpha = std::clamp(11.0f - dist, 0.0f, 1.0f);
            if (outerAlpha <= 0.0f) continue;
            const float dotBlend = std::clamp(4.5f - dist, 0.0f, 1.0f);
            const size_t idx = static_cast<size_t>(y * kS + x) * 4u;
            out.rgba[idx + 0] = static_cast<uint8_t>(std::lround(0x50 + (255.0f - 0x50) * dotBlend));
            out.rgba[idx + 1] = static_cast<uint8_t>(std::lround(0x5C + (255.0f - 0x5C) * dotBlend));
            out.rgba[idx + 2] = static_cast<uint8_t>(std::lround(0xE0 + (255.0f - 0xE0) * dotBlend));
            out.rgba[idx + 3] = static_cast<uint8_t>(std::lround(255.0f * outerAlpha));
        }
    }
    return out;
}

// 极简 .ico 解析器：支持内嵌 PNG 或 32-bit BI_RGB BGRA DIB。
// preferredSize > 0 时选最接近目标尺寸的帧（优先略大以便下采样），否则选最大帧。
bool decodeIcoBytes(const std::vector<uint8_t>& data, TrayIconImage* out, int preferredSize) {
    if (!out || data.size() < 22) return false;
    auto u16 = [&](size_t o) -> uint16_t { return static_cast<uint16_t>(data[o] | (data[o + 1] << 8)); };
    auto u32 = [&](size_t o) -> uint32_t {
        return static_cast<uint32_t>(data[o]) | (static_cast<uint32_t>(data[o + 1]) << 8) |
               (static_cast<uint32_t>(data[o + 2]) << 16) | (static_cast<uint32_t>(data[o + 3]) << 24);
    };
    if (u16(0) != 0 || u16(2) != 1) return false;  // ICONDIR: reserved=0, type=1
    const uint16_t count = u16(4);
    if (count == 0 || data.size() < 6u + static_cast<size_t>(count) * 16u) return false;

    int bestIdx = -1;
    int bestDim = -1;
    int bestScore = 0x7FFFFFFF;
    for (uint16_t i = 0; i < count; ++i) {
        const size_t off = 6u + static_cast<size_t>(i) * 16u;
        const int w = data[off] == 0 ? 256 : data[off];
        const int h = data[off + 1] == 0 ? 256 : data[off + 1];
        const uint32_t sz = u32(off + 8);
        const uint32_t imgOff = u32(off + 12);
        if (imgOff > data.size() || sz > data.size() - imgOff) continue;
        const int dim = std::max(w, h);
        if (preferredSize > 0) {
            // 优先选 >= preferredSize 中最接近的帧；若都更小则选最大者
            const int diff = std::abs(dim - preferredSize);
            const int penalty = (dim < preferredSize) ? 1000 : 0;
            const int score = diff + penalty;
            if (score < bestScore || (score == bestScore && dim > bestDim)) {
                bestScore = score;
                bestDim = dim;
                bestIdx = static_cast<int>(i);
            }
        } else if (dim > bestDim) {
            bestDim = dim;
            bestIdx = static_cast<int>(i);
        }
    }
    if (bestIdx < 0) return false;
    const size_t off = 6u + static_cast<size_t>(bestIdx) * 16u;
    const uint32_t sz = u32(off + 8);
    const uint32_t imgOff = u32(off + 12);
    const uint8_t* entry = data.data() + imgOff;

    // 情况 1：内嵌 PNG（魔数 89 50 4E 47）
    if (sz >= 8 && entry[0] == 0x89 && entry[1] == 'P' && entry[2] == 'N' && entry[3] == 'G') {
        int w = 0, h = 0, comp = 0;
        stbi_uc* rgba = stbi_load_from_memory(entry, static_cast<int>(sz), &w, &h, &comp, 4);
        if (!rgba || w <= 0 || h <= 0) {
            if (rgba) stbi_image_free(rgba);
            return false;
        }
        out->width = w;
        out->height = h;
        out->rgba.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        stbi_image_free(rgba);
        return true;
    }

    // 情况 2：32-bit BI_RGB BGRA BITMAPINFOHEADER（biHeight 绝对值为实际高度 2 倍）
    if (sz >= 40) {
        const uint32_t hdrSize = u32(imgOff);
        const int32_t w = static_cast<int32_t>(u32(imgOff + 4));
        const int32_t rawH = static_cast<int32_t>(u32(imgOff + 8));
        const bool topDown = rawH < 0;
        const int32_t h = std::abs(rawH) / 2;
        const uint16_t bpp = u16(imgOff + 14);
        const uint32_t compression = u32(imgOff + 16);
        const uint64_t pixelBytes =
            (w > 0 && h > 0) ? (static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4ull) : 0ull;
        if (hdrSize >= 40 && w > 0 && w <= 1024 && h > 0 && h <= 1024 && bpp == 32 && compression == 0 &&
            static_cast<uint64_t>(imgOff) + hdrSize + pixelBytes <= static_cast<uint64_t>(data.size())) {
            out->width = w;
            out->height = h;
            out->rgba.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0);
            const uint8_t* pixels = entry + hdrSize;
            for (int y = 0; y < h; ++y) {
                const int srcY = topDown ? y : (h - 1 - y);
                const uint8_t* srcRow = pixels + static_cast<size_t>(srcY) * static_cast<size_t>(w) * 4u;
                uint8_t* dstRow = out->rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
                for (int x = 0; x < w; ++x) {
                    dstRow[x * 4 + 0] = srcRow[x * 4 + 2];
                    dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                    dstRow[x * 4 + 2] = srcRow[x * 4 + 0];
                    dstRow[x * 4 + 3] = srcRow[x * 4 + 3];
                }
            }
            return true;
        }
    }
    return false;
}

}  // namespace

bool decodeImageMemoryRgba(const uint8_t* data, size_t size, int maxDim, uint64_t maxPixels, int* outW, int* outH,
                           std::vector<uint8_t>& outRgba) {
    outRgba.clear();
    if (outW) *outW = 0;
    if (outH) *outH = 0;
    if (!data || size == 0 || size > 64u * 1024u * 1024u) return false;
    int infoW = 0, infoH = 0, infoComp = 0;
    if (!stbi_info_from_memory(data, static_cast<int>(size), &infoW, &infoH, &infoComp)) {
        return false;
    }
    if (infoW <= 0 || infoH <= 0 || infoW > maxDim || infoH > maxDim) return false;
    if (static_cast<uint64_t>(infoW) * static_cast<uint64_t>(infoH) > maxPixels) return false;

    int w = 0, h = 0, comp = 0;
    stbi_uc* rgba = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4);
    if (!rgba || w <= 0 || h <= 0 || w > maxDim || h > maxDim ||
        static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > maxPixels) {
        if (rgba) stbi_image_free(rgba);
        return false;
    }
    if (outW) *outW = w;
    if (outH) *outH = h;
    outRgba.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    stbi_image_free(rgba);
    return true;
}

bool decodeIconFileRgba(const std::string& utf8Path, TrayIconImage* out, int preferredSize) {
    if (utf8Path.empty() || !out) return false;
    std::ifstream in(utf8Path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty() || bytes.size() > 16u * 1024u * 1024u) return false;
    if (decodeIcoBytes(bytes, out, preferredSize)) return true;
    return decodeImageMemoryRgba(bytes.data(), bytes.size(), 4096, 16ull * 1024ull * 1024ull, &out->width, &out->height,
                                 out->rgba);
}

TrayIconImage loadTrayIconRgba(std::wstring_view iconFile, int preferredSize) {
    if (!iconFile.empty()) {
        const std::string path = el::detail::pathFromWide(iconFile).string();
        TrayIconImage img;
        if (decodeIconFileRgba(path, &img, preferredSize)) return img;
        std::fprintf(stderr, "[plat] tray icon load failed: %s\n", path.c_str());
    }
    return makeDefaultIcon();
}

std::string processExecutableName() {
    static const std::string cached = [] {
        char path[4096];
        const ssize_t n = ::readlink("/proc/self/exe", path, sizeof(path) - 1);
        if (n <= 0) return std::string("elcpp");
        path[n] = '\0';
        const char* base = std::strrchr(path, '/');
        const char* name = (base && base[1] != '\0') ? (base + 1) : path;
        return (*name != '\0') ? std::string(name) : std::string("elcpp");
    }();
    return cached;
}

}  // namespace elx
