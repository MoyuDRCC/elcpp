// 内部 MediaStore 构建器：支持文件按偏移惰性读取模式（常驻内存≈0）与内存压缩切片模式。
#pragma once

#include "el/ooxml/media_store.h"
#include "zip_archive.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace el::ooxml {

class MediaStoreBuilder {
public:
    // 文件模式：基于流式 ZipFileReader（免全包读盘），提取时按偏移 seekg 单条读取
    static MediaStoreBuilder createForFile(const ZipFileReader& reader,
                                           size_t maxSingleEntryBytes = 64u * 1024u * 1024u);

    // 内存模式：仅拷贝实际被引用的媒体条目的压缩字节到紧凑连续缓冲，解析完即可释放整份 ZIP
    static MediaStoreBuilder createForMemory(std::span<const uint8_t> archiveBytes,
                                             const ZipEntryMap& entries,
                                             size_t maxSingleEntryBytes = 64u * 1024u * 1024u);

    MediaStoreBuilder();
    ~MediaStoreBuilder();
    MediaStoreBuilder(MediaStoreBuilder&&) noexcept;
    MediaStoreBuilder& operator=(MediaStoreBuilder&&) noexcept;

    // 登记文档引用的媒体部件路径（如 "word/media/image1.png"），自动去重并返回 1-based mediaId（缺失返回 0）
    uint32_t registerPart(std::string_view normalizedPartPath);

    // 封存为只读线程安全 MediaStore
    std::shared_ptr<MediaStore> finish();

private:
    std::unique_ptr<MediaStore::Impl> impl_;
    const ZipFileReader* fileReader_ = nullptr;
    std::span<const uint8_t> archive_;
    const ZipEntryMap* entries_ = nullptr;
    std::unordered_map<std::string, uint32_t, TransparentStringHash, TransparentStringEq> pathToId_;
    bool fileMode_ = false;
};

}  // namespace el::ooxml
