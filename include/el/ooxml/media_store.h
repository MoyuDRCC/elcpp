// OOXML 惰性媒体只读仓库公开接口（PIMPL 隐藏 ZIP 细节，支持文件按偏移懒读取与内存压缩切片两种模式）。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace el::ooxml {

enum class MediaKind : uint8_t {
    Unknown = 0,
    Png = 1,
    Jpeg = 2,
    Gif = 3,
    Bmp = 4,
    Svg = 5,
    Emf = 6,
    Wmf = 7,
};

struct MediaAssetInfo {
    uint32_t id = 0;           // 1-based 稳定媒体 ID（0 表示无效）
    MediaKind kind = MediaKind::Unknown;
    std::string partPath;      // 归档内规范化路径（如 "word/media/image1.png"）
    uint32_t uncompSize = 0;
};

// 线程安全只读惰性媒体仓库：仅在渲染需要显示某张图片时按需解压该单条资源
class MediaStore {
public:
    struct Impl;

    MediaStore();
    explicit MediaStore(std::unique_ptr<Impl> impl);
    ~MediaStore();
    MediaStore(MediaStore&&) noexcept;
    MediaStore& operator=(MediaStore&&) noexcept;
    MediaStore(const MediaStore&) = delete;
    MediaStore& operator=(const MediaStore&) = delete;

    size_t count() const noexcept;
    MediaAssetInfo info(uint32_t id) const;
    MediaKind kind(uint32_t id) const noexcept;

    // 按需解压并返回该媒体条目的原始文件字节（PNG/JPEG/GIF/BMP/SVG）；失败返回 false
    bool extract(uint32_t id, std::vector<uint8_t>* outBytes) const;

    static MediaKind detectKindFromPath(std::string_view partPath) noexcept;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace el::ooxml
