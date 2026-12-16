// 轻量 ZIP Central Directory / Zip64 索引与 raw deflate 解压（复用仓内 stb_image.h，零外部依赖）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>

namespace el::spreadsheet::detail {

struct ZipEntryMeta {
    uint16_t method = 0;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    uint64_t localHdrOffset = 0;
};

struct ZipQuota {
    size_t maxEntries = 10000;
    size_t maxSingleEntryBytes = 64u * 1024u * 1024u;
    size_t maxUncompressedTotal = 128u * 1024u * 1024u;
};

// 解析 ZIP Central Directory（含 Zip64 Extra Field），并校验条目数与解压配额
bool indexZipArchive(std::span<const uint8_t> archive,
                     const ZipQuota& quota,
                     std::unordered_map<std::string, ZipEntryMeta>* outEntries,
                     std::string* outError = nullptr);

// 按 Central Directory 元数据提取单个条目（支持 Stored=0 与 Deflate=8）
bool extractZipEntry(std::span<const uint8_t> archive,
                     const ZipEntryMeta& meta,
                     size_t maxSingleBytes,
                     std::string* outData,
                     std::string* outError = nullptr);

}  // namespace el::spreadsheet::detail
