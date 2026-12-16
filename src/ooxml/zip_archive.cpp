// ZIP Central Directory / Zip64 索引、文件流式按需读取与 RFC 1951 raw deflate 解压实现。
#include "zip_archive.h"
#include "utf.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_JPEG
#define STBI_NO_PNG
#define STBI_NO_BMP
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_SUPPORT_ZLIB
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

namespace el::ooxml {
namespace {

uint16_t readLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readLe32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t readLe64(const uint8_t* p) noexcept {
    return static_cast<uint64_t>(readLe32(p)) | (static_cast<uint64_t>(readLe32(p + 4)) << 32);
}

bool setErr(std::string* out, const char* msg) {
    if (out) *out = msg;
    return false;
}

std::string normalizeZipEntryName(std::string_view raw) {
    std::string name;
    name.reserve(raw.size());
    for (char ch : raw) {
        if (ch == '\\') name.push_back('/');
        else if (ch >= 'A' && ch <= 'Z') name.push_back(static_cast<char>(ch - 'A' + 'a'));
        else name.push_back(ch);
    }
    size_t start = 0;
    while (start < name.size()) {
        if (name[start] == '/') { ++start; continue; }
        if (start + 1 < name.size() && name[start] == '.' && name[start + 1] == '/') { start += 2; continue; }
        break;
    }
    if (start > 0) name.erase(0, start);
    return name;
}

void parseZip64Extra(const uint8_t* extra, size_t len, ZipEntryMeta& meta) noexcept {
    size_t off = 0;
    while (off + 4 <= len) {
        const uint16_t id = readLe16(extra + off);
        const uint16_t sz = readLe16(extra + off + 2);
        off += 4;
        if (off + sz > len) break;
        if (id == 0x0001u) {
            size_t p = off;
            const size_t end = off + sz;
            if (meta.uncompSize == 0xFFFFFFFFull && p + 8 <= end) { meta.uncompSize = readLe64(extra + p); p += 8; }
            if (meta.compSize == 0xFFFFFFFFull && p + 8 <= end) { meta.compSize = readLe64(extra + p); p += 8; }
            if (meta.localHdrOffset == 0xFFFFFFFFull && p + 8 <= end) { meta.localHdrOffset = readLe64(extra + p); }
            return;
        }
        off += sz;
    }
}

struct ParsedEocd {
    uint64_t totalEntries = 0;
    uint64_t cdSize = 0;
    uint64_t cdOffset = 0;
    bool needZip64 = false;
    uint64_t z64LocatorOff = 0;
};

// 在归档尾部缓冲 tail（起始于归档偏移 tailBase）中反向定位 EOCD 记录
bool locateEocdInTail(std::span<const uint8_t> tail,
                      uint64_t tailBase,
                      uint64_t totalSize,
                      ParsedEocd* out,
                      std::string* outError) {
    if (tail.size() < 22u) return setErr(outError, "Archive too small to be a valid ZIP");
    size_t eocdRel = SIZE_MAX;
    for (size_t pos = tail.size() - 22u;; --pos) {
        if (readLe32(tail.data() + pos) == 0x06054B50u) {
            const uint16_t commentLen = readLe16(tail.data() + pos + 20);
            if (tailBase + pos + 22u + commentLen == totalSize) {
                eocdRel = pos;
                break;
            }
        }
        if (pos == 0u) break;
    }
    if (eocdRel == SIZE_MAX) return setErr(outError, "ZIP End of Central Directory not found");

    out->totalEntries = readLe16(tail.data() + eocdRel + 10);
    out->cdSize = readLe32(tail.data() + eocdRel + 12);
    out->cdOffset = readLe32(tail.data() + eocdRel + 16);
    const uint64_t absEocd = tailBase + eocdRel;
    if ((out->totalEntries == 0xFFFFu || out->cdSize == 0xFFFFFFFFu || out->cdOffset == 0xFFFFFFFFu) &&
        absEocd >= 20u) {
        out->needZip64 = true;
        out->z64LocatorOff = absEocd - 20u;
    }
    return true;
}

bool parseCentralDirectory(std::span<const uint8_t> cdBuf,
                           uint64_t totalEntries,
                           const ZipQuota& quota,
                           ZipEntryMap* outEntries,
                           std::string* outError) {
    if (totalEntries > quota.maxEntries) return setErr(outError, "ZIP exceeds entry count quota");
    outEntries->clear();
    outEntries->reserve(static_cast<size_t>(std::min<uint64_t>(totalEntries, 2048u)));

    uint64_t cur = 0;
    const uint64_t cdEnd = cdBuf.size();
    uint64_t totalDeclared = 0;

    for (uint64_t i = 0; i < totalEntries; ++i) {
        if (cur + 46u > cdEnd) {
            return setErr(outError, "Truncated ZIP central directory");
        }
        const uint8_t* rec = cdBuf.data() + cur;
        if (readLe32(rec) != 0x02014B50u) {
            return setErr(outError, "Invalid ZIP central directory entry signature");
        }
        ZipEntryMeta meta;
        meta.method = readLe16(rec + 10);
        meta.compSize = readLe32(rec + 20);
        meta.uncompSize = readLe32(rec + 24);
        const uint16_t nameLen = readLe16(rec + 28);
        const uint16_t extraLen = readLe16(rec + 30);
        const uint16_t commentLen = readLe16(rec + 32);
        meta.localHdrOffset = readLe32(rec + 42);

        const uint64_t entryBytes = 46u + static_cast<uint64_t>(nameLen) + extraLen + commentLen;
        if (entryBytes > cdEnd - cur) {
            return setErr(outError, "Truncated ZIP central directory entry");
        }
        if (extraLen > 0) parseZip64Extra(rec + 46u + nameLen, extraLen, meta);
        if (meta.uncompSize > quota.maxSingleEntryBytes) {
            return setErr(outError, "ZIP entry exceeds uncompressed single-entry quota");
        }
        if (meta.uncompSize > quota.maxUncompressedTotal - totalDeclared) {
            return setErr(outError, "ZIP archive exceeds total uncompressed quota");
        }
        totalDeclared += meta.uncompSize;

        std::string name = normalizeZipEntryName(std::string_view(reinterpret_cast<const char*>(rec + 46u), nameLen));
        // 规范约定：重复条目以 Central Directory 后出现者为准
        outEntries->insert_or_assign(std::move(name), meta);
        cur += entryBytes;
    }
    return true;
}

// 统一解压实现（兼容 std::vector<uint8_t> 与 std::string 输出，消除重复逻辑）
template <typename OutBuf>
bool decompressZipPayload(std::span<const uint8_t> compressed,
                          uint16_t method,
                          uint64_t expectedUncompSize,
                          size_t maxSingleBytes,
                          OutBuf* out,
                          std::string* outError) {
    if (!out) return setErr(outError, "Null output buffer");
    out->clear();

    if (method == 0) {
        if (compressed.size() > maxSingleBytes) return setErr(outError, "Stored ZIP entry exceeds quota");
        out->resize(compressed.size());
        if (!compressed.empty()) std::memcpy(out->data(), compressed.data(), compressed.size());
        return true;
    }
    if (method != 8) return setErr(outError, "Unsupported ZIP compression method");
    if (expectedUncompSize > maxSingleBytes || compressed.size() > static_cast<size_t>(INT32_MAX) ||
        expectedUncompSize > static_cast<uint64_t>(INT32_MAX)) {
        return setErr(outError, "Deflated ZIP entry exceeds quota");
    }
    if (expectedUncompSize == 0) {
        if (compressed.size() > 16u) return setErr(outError, "Deflated entry has zero uncompressed size with payload");
        return true;
    }

    out->resize(static_cast<size_t>(expectedUncompSize));
    const int produced = stbi_zlib_decode_noheader_buffer(
        reinterpret_cast<char*>(out->data()), static_cast<int>(out->size()),
        reinterpret_cast<const char*>(compressed.data()), static_cast<int>(compressed.size()));
    if (produced < 0) {
        out->clear();
        return setErr(outError, "Raw deflate decompression failed");
    }
    out->resize(static_cast<size_t>(produced));
    return true;
}

bool readFileAt(std::ifstream& ifs, uint64_t offset, uint8_t* dst, size_t len) {
    if (len == 0) return true;
    ifs.clear();
    ifs.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!ifs) return false;
    ifs.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(len));
    return static_cast<size_t>(ifs.gcount()) == len;
}

}  // namespace

bool indexZipArchive(std::span<const uint8_t> archive,
                     const ZipQuota& quota,
                     ZipEntryMap* outEntries,
                     std::string* outError) {
    if (!outEntries) return setErr(outError, "Null output map");
    outEntries->clear();
    if (archive.size() < 22u) return setErr(outError, "Archive too small to be a valid ZIP");

    const size_t tailBase = archive.size() > (65535u + 22u) ? (archive.size() - 65535u - 22u) : 0u;
    ParsedEocd eocd;
    if (!locateEocdInTail(archive.subspan(tailBase), tailBase, archive.size(), &eocd, outError)) return false;

    if (eocd.needZip64 && eocd.z64LocatorOff + 20u <= archive.size()) {
        const uint8_t* loc = archive.data() + eocd.z64LocatorOff;
        if (readLe32(loc) == 0x07064B50u) {
            const uint64_t z64Off = readLe64(loc + 8);
            if (z64Off <= archive.size() && archive.size() - z64Off >= 56u &&
                readLe32(archive.data() + z64Off) == 0x06064B50u) {
                eocd.totalEntries = readLe64(archive.data() + z64Off + 32);
                eocd.cdSize = readLe64(archive.data() + z64Off + 40);
                eocd.cdOffset = readLe64(archive.data() + z64Off + 48);
            }
        }
    }

    if (eocd.cdOffset > archive.size() || eocd.cdSize > archive.size() - eocd.cdOffset) {
        return setErr(outError, "ZIP central directory out of bounds");
    }
    return parseCentralDirectory(archive.subspan(static_cast<size_t>(eocd.cdOffset), static_cast<size_t>(eocd.cdSize)),
                                 eocd.totalEntries, quota, outEntries, outError);
}

bool resolveZipDataOffset(std::span<const uint8_t> archive,
                          const ZipEntryMeta& meta,
                          uint64_t* outDataOffset,
                          std::string* outError) {
    if (!outDataOffset) return setErr(outError, "Null offset output");
    if (meta.localHdrOffset > archive.size() || archive.size() - meta.localHdrOffset < 30u) {
        return setErr(outError, "ZIP local header out of bounds");
    }
    const uint8_t* lh = archive.data() + meta.localHdrOffset;
    if (readLe32(lh) != 0x04034B50u) return setErr(outError, "Invalid ZIP local header signature");
    const uint16_t nameLen = readLe16(lh + 26);
    const uint16_t extraLen = readLe16(lh + 28);
    const uint64_t dataOff = meta.localHdrOffset + 30u + nameLen + extraLen;
    if (dataOff > archive.size() || meta.compSize > archive.size() - dataOff) {
        return setErr(outError, "ZIP entry payload out of bounds");
    }
    *outDataOffset = dataOff;
    return true;
}

bool decompressZipSlice(std::span<const uint8_t> compressed,
                        uint16_t method,
                        uint64_t expectedUncompSize,
                        size_t maxSingleBytes,
                        std::vector<uint8_t>* outBytes,
                        std::string* outError) {
    return decompressZipPayload(compressed, method, expectedUncompSize, maxSingleBytes, outBytes, outError);
}

bool extractZipEntry(std::span<const uint8_t> archive,
                     const ZipEntryMeta& meta,
                     size_t maxSingleBytes,
                     std::string* outData,
                     std::string* outError) {
    uint64_t dataOff = 0;
    if (!resolveZipDataOffset(archive, meta, &dataOff, outError)) return false;
    return decompressZipPayload(archive.subspan(static_cast<size_t>(dataOff), static_cast<size_t>(meta.compSize)),
                                meta.method, meta.uncompSize, maxSingleBytes, outData, outError);
}

bool ZipFileReader::open(const std::wstring& path,
                         size_t maxArchiveBytes,
                         const ZipQuota& quota,
                         std::string* outError) {
    path_.clear();
    fileSize_ = 0;
    entries_.clear();
    ifs_.close();
    if (path.empty()) return setErr(outError, "Empty archive file path");

    std::error_code ec;
    const std::filesystem::path nativePath = el::detail::pathFromWide(path);
    const uint64_t sz = std::filesystem::file_size(nativePath, ec);
    if (ec || sz < 22u) return setErr(outError, "Cannot stat or invalid ZIP file");
    if (sz > maxArchiveBytes) return setErr(outError, "Archive file exceeds maxArchiveBytes");

    ifs_.open(nativePath, std::ios::binary);
    if (!ifs_) return setErr(outError, "Cannot open archive file");

    // 仅读尾部 <= 65557 字节定位 EOCD，再按需读 Central Directory，避免整包读入高清媒体
    const size_t tailLen = static_cast<size_t>(std::min<uint64_t>(sz, 65535u + 22u));
    const uint64_t tailBase = sz - tailLen;
    std::vector<uint8_t> tail(tailLen);
    if (!readFileAt(ifs_, tailBase, tail.data(), tailLen)) {
        return setErr(outError, "Failed reading ZIP tail");
    }

    ParsedEocd eocd;
    if (!locateEocdInTail(tail, tailBase, sz, &eocd, outError)) return false;

    if (eocd.needZip64 && eocd.z64LocatorOff + 20u <= sz) {
        uint8_t loc[20]{};
        if (readFileAt(ifs_, eocd.z64LocatorOff, loc, 20u) && readLe32(loc) == 0x07064B50u) {
            const uint64_t z64Off = readLe64(loc + 8);
            uint8_t z64[56]{};
            if (z64Off <= sz && sz - z64Off >= 56u && readFileAt(ifs_, z64Off, z64, 56u) &&
                readLe32(z64) == 0x06064B50u) {
                eocd.totalEntries = readLe64(z64 + 32);
                eocd.cdSize = readLe64(z64 + 40);
                eocd.cdOffset = readLe64(z64 + 48);
            }
        }
    }

    if (eocd.cdOffset > sz || eocd.cdSize > sz - eocd.cdOffset || eocd.cdSize > 64u * 1024u * 1024u) {
        return setErr(outError, "ZIP central directory out of bounds");
    }
    std::vector<uint8_t> cdBuf(static_cast<size_t>(eocd.cdSize));
    if (!readFileAt(ifs_, eocd.cdOffset, cdBuf.data(), cdBuf.size())) {
        return setErr(outError, "Failed reading ZIP central directory");
    }
    if (!parseCentralDirectory(cdBuf, eocd.totalEntries, quota, &entries_, outError)) return false;

    path_ = path;
    fileSize_ = sz;
    return true;
}

bool ZipFileReader::resolveDataOffset(const ZipEntryMeta& meta, uint64_t* outDataOffset, std::string* outError) const {
    if (!outDataOffset) return setErr(outError, "Null offset output");
    if (fileSize_ == 0 || meta.localHdrOffset > fileSize_ || fileSize_ - meta.localHdrOffset < 30u) {
        return setErr(outError, "ZIP local header out of bounds");
    }
    uint8_t lh[30]{};
    if (!readFileAt(ifs_, meta.localHdrOffset, lh, 30u)) return setErr(outError, "Failed reading ZIP local header");
    if (readLe32(lh) != 0x04034B50u) return setErr(outError, "Invalid ZIP local header signature");
    const uint16_t nameLen = readLe16(lh + 26);
    const uint16_t extraLen = readLe16(lh + 28);
    const uint64_t dataOff = meta.localHdrOffset + 30u + nameLen + extraLen;
    if (dataOff > fileSize_ || meta.compSize > fileSize_ - dataOff) {
        return setErr(outError, "ZIP entry payload out of bounds");
    }
    *outDataOffset = dataOff;
    return true;
}

bool ZipFileReader::readEntryText(std::string_view partPath,
                                  size_t maxSingleBytes,
                                  std::string* outData,
                                  std::string* outError) const {
    if (!outData) return setErr(outError, "Null output buffer");
    outData->clear();
    const std::string key = normalizeZipEntryName(partPath);
    const auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    const ZipEntryMeta& meta = it->second;
    if (meta.compSize > maxSingleBytes || meta.uncompSize > maxSingleBytes) {
        return setErr(outError, "ZIP entry exceeds single-entry quota");
    }
    uint64_t dataOff = 0;
    if (!resolveDataOffset(meta, &dataOff, outError)) return false;
    std::vector<uint8_t> comp(static_cast<size_t>(meta.compSize));
    if (!readFileAt(ifs_, dataOff, comp.data(), comp.size())) {
        return setErr(outError, "Failed reading ZIP entry bytes");
    }
    return decompressZipPayload(comp, meta.method, meta.uncompSize, maxSingleBytes, outData, outError);
}

}  // namespace el::ooxml
