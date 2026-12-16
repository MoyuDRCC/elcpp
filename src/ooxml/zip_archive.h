// 共享轻量 ZIP Central Directory / Zip64 索引与 raw deflate 解压（零外部依赖，支持内存切片与文件流式按需读取）。
#pragma once

#include "ooxml_text_util.h"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::ooxml {

struct ZipEntryMeta {
    uint16_t method = 0;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    uint64_t localHdrOffset = 0;
};

using ZipEntryMap = std::unordered_map<std::string, ZipEntryMeta, TransparentStringHash, TransparentStringEq>;

struct ZipQuota {
    size_t maxEntries = 10000;
    size_t maxSingleEntryBytes = 64u * 1024u * 1024u;
    size_t maxUncompressedTotal = 256u * 1024u * 1024u;
};

// 解析内存切片中的 ZIP Central Directory（含 Zip64 Extra Field），并校验条目数与解压配额
bool indexZipArchive(std::span<const uint8_t> archive,
                     const ZipQuota& quota,
                     ZipEntryMap* outEntries,
                     std::string* outError = nullptr);

// 解析本地文件头并计算压缩数据在归档中的精确字节偏移（供内存模式 MediaStore 惰性读取）
bool resolveZipDataOffset(std::span<const uint8_t> archive,
                          const ZipEntryMeta& meta,
                          uint64_t* outDataOffset,
                          std::string* outError = nullptr);

// 按 Central Directory 元数据提取单个条目到 std::string（支持 Stored=0 与 Deflate=8）
bool extractZipEntry(std::span<const uint8_t> archive,
                     const ZipEntryMeta& meta,
                     size_t maxSingleBytes,
                     std::string* outData,
                     std::string* outError = nullptr);

// 解压单个已知压缩切片（直接供 MediaStore 文件/内存惰性解压复用）
bool decompressZipSlice(std::span<const uint8_t> compressed,
                        uint16_t method,
                        uint64_t expectedUncompSize,
                        size_t maxSingleBytes,
                        std::vector<uint8_t>* outBytes,
                        std::string* outError = nullptr);

// 文件流式按需 ZIP 读取器：打开时仅读取尾部 EOCD 与 Central Directory，不把数十 MB 媒体全量读入内存
class ZipFileReader {
public:
    bool open(const std::wstring& path,
              size_t maxArchiveBytes,
              const ZipQuota& quota,
              std::string* outError = nullptr);

    bool isOpen() const noexcept { return fileSize_ > 0; }
    uint64_t fileSize() const noexcept { return fileSize_; }
    const std::wstring& path() const noexcept { return path_; }
    const ZipEntryMap& entries() const noexcept { return entries_; }

    bool resolveDataOffset(const ZipEntryMeta& meta, uint64_t* outDataOffset, std::string* outError = nullptr) const;
    bool readEntryText(std::string_view partPath,
                       size_t maxSingleBytes,
                       std::string* outData,
                       std::string* outError = nullptr) const;

private:
    std::wstring path_;
    uint64_t fileSize_ = 0;
    ZipEntryMap entries_;
    mutable std::ifstream ifs_;
};

}  // namespace el::ooxml
