// 多帧 GIF 解码实现：复用仓内 stb_image.h 的 stbi_load_gif_from_memory，静态符号隔离避免冲突。
#include "el/gfx/gif_decoder.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_GIF
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4244 4456 4505)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace el {
namespace {

constexpr std::size_t kMaxGifFileBytes = 16u * 1024u * 1024u;
constexpr int kMaxGifDimension = 4096;
constexpr int kMaxGifFrames = 120;
constexpr int kMaxRawGifFrames = 1024;  // 防止数千帧超大画布触发 stb_image 内部 32 位有符号整数乘法溢出
constexpr std::size_t kMaxTotalRgbaBytes = 48u * 1024u * 1024u;
constexpr uint64_t kMaxStbAllocBytes = 256ull * 1024ull * 1024ull;

uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

bool skipGifSubBlocks(const uint8_t* bytes, std::size_t size, std::size_t& pos) {
    while (pos < size) {
        const uint8_t blkLen = bytes[pos++];
        if (blkLen == 0) return true;
        if (pos + blkLen > size) return false;
        pos += blkLen;
    }
    return false;
}

// 预扫描 GIF 头部尺寸与帧描述符数量，在进入 stb_image 之前拦截超大画布或 32 位溢出载荷
bool prescanGifSafety(const uint8_t* bytes, std::size_t size, int* outFrameCount = nullptr) {
    if (outFrameCount) *outFrameCount = 0;
    if (!bytes || size < 14) return false;
    if (std::memcmp(bytes, "GIF87a", 6) != 0 && std::memcmp(bytes, "GIF89a", 6) != 0) return false;

    const uint16_t lw = readLe16(bytes + 6);
    const uint16_t lh = readLe16(bytes + 8);
    if (lw == 0 || lh == 0 || lw > kMaxGifDimension || lh > kMaxGifDimension) return false;

    const uint8_t packed = bytes[10];
    std::size_t pos = 13;
    if (packed & 0x80u) {
        const std::size_t gctEntries = static_cast<std::size_t>(1u) << ((packed & 0x07u) + 1u);
        const std::size_t gctBytes = gctEntries * 3u;
        if (pos + gctBytes > size) return false;
        pos += gctBytes;
    }

    const uint64_t strideBytes = static_cast<uint64_t>(lw) * static_cast<uint64_t>(lh) * 4ull;
    if (strideBytes == 0 || strideBytes > kMaxTotalRgbaBytes) return false;
    int frameCount = 0;

    while (pos < size) {
        const uint8_t intro = bytes[pos++];
        if (intro == 0x3Bu) {
            break;  // Trailer
        } else if (intro == 0x21u) {
            if (pos >= size) return false;
            ++pos;  // Extension label
            if (!skipGifSubBlocks(bytes, size, pos)) return false;
        } else if (intro == 0x2Cu) {
            if (pos + 9 > size) return false;
            const uint16_t iw = readLe16(bytes + pos + 4);
            const uint16_t ih = readLe16(bytes + pos + 6);
            if (iw == 0 || ih == 0 || iw > kMaxGifDimension || ih > kMaxGifDimension) return false;
            const uint8_t imgPacked = bytes[pos + 8];
            pos += 9;
            if (imgPacked & 0x80u) {
                const std::size_t lctEntries = static_cast<std::size_t>(1u) << ((imgPacked & 0x07u) + 1u);
                const std::size_t lctBytes = lctEntries * 3u;
                if (pos + lctBytes > size) return false;
                pos += lctBytes;
            }
            if (pos >= size) return false;
            ++pos;  // LZW minimum code size
            if (!skipGifSubBlocks(bytes, size, pos)) return false;

            ++frameCount;
            if (frameCount > kMaxRawGifFrames) return false;
            if (static_cast<uint64_t>(frameCount) * strideBytes > kMaxStbAllocBytes) return false;
        } else if (intro == 0x00u) {
            continue;  // 兼容部分编码器尾部填充 0
        } else {
            return false;
        }
    }
    if (outFrameCount) *outFrameCount = frameCount;
    return frameCount > 0;
}

}  // namespace

bool decodeGifFromMemory(const void* data, std::size_t size, GifAnimation* out, bool animatedOnly) {
    if (!out || !data || size < 14 || size > kMaxGifFileBytes) return false;
    *out = GifAnimation{};
    const auto* bytes = static_cast<const uint8_t*>(data);
    int scannedFrames = 0;
    if (!prescanGifSafety(bytes, size, &scannedFrames)) return false;
    if (animatedOnly && scannedFrames < 2) return false;

    int* delays = nullptr;
    int w = 0, h = 0, frames = 0, comp = 0;
    stbi_uc* pixels =
        stbi_load_gif_from_memory(bytes, static_cast<int>(size), &delays, &w, &h, &frames, &comp, 4);
    if (!pixels || w <= 0 || h <= 0 || frames <= 0) {
        if (pixels) stbi_image_free(pixels);
        if (delays) STBI_FREE(delays);
        return false;
    }

    const std::size_t frameBytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
    const int cappedFrames = std::min(
        frames, std::min(kMaxGifFrames, frameBytes > 0 ? static_cast<int>(kMaxTotalRgbaBytes / frameBytes) : 0));
    out->width = w;
    out->height = h;
    out->frames.reserve(static_cast<std::size_t>(std::max(0, cappedFrames)));

    for (int i = 0; i < cappedFrames; ++i) {
        GifAnimation::Frame f;
        f.delayMs = std::max(20, (delays && delays[i] > 0) ? delays[i] : 100);
        f.rgba.resize(frameBytes);
        std::memcpy(f.rgba.data(), pixels + static_cast<std::size_t>(i) * frameBytes, frameBytes);
        out->frames.push_back(std::move(f));
    }

    stbi_image_free(pixels);
    if (delays) STBI_FREE(delays);
    return out->valid();
}

bool decodeGifFile(const std::wstring& path, GifAnimation* out, bool animatedOnly) {
    if (!out || path.empty()) return false;
    std::error_code ec;
    const std::filesystem::path fp(path);
    const auto sz = std::filesystem::file_size(fp, ec);
    if (ec || sz < 6 || sz > kMaxGifFileBytes) return false;
    std::ifstream in(fp, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const auto got = static_cast<std::size_t>(in.gcount());
    if (got < 6) return false;
    return decodeGifFromMemory(buf.data(), got, out, animatedOnly);
}

}  // namespace el
