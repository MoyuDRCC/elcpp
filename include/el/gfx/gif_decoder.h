// 多帧 GIF 内存/文件解码器（零外部依赖，跨 Windows/Linux 一致，内置帧数与像素安全上限）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace el {

struct GifAnimation {
    struct Frame {
        std::vector<uint8_t> rgba;  // 未预乘 RGBA8888，长度 = width * height * 4
        int delayMs = 100;          // 帧停留时间（毫秒，下限 20ms）
    };

    int width = 0;
    int height = 0;
    std::vector<Frame> frames;

    bool valid() const { return width > 0 && height > 0 && !frames.empty(); }
    bool animated() const { return frames.size() > 1; }
};

bool decodeGifFromMemory(const void* data, std::size_t size, GifAnimation* out, bool animatedOnly = false);
bool decodeGifFile(const std::wstring& path, GifAnimation* out, bool animatedOnly = false);

}  // namespace el
