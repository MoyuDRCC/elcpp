// ZIP Central Directory / Zip64 索引与 RFC 1951 raw deflate 解压实现。
#include "zip_inflate.h"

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

namespace el::spreadsheet::detail {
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

// 解析 Central Directory 条目的 Zip64 Extra Field (Header ID = 0x0001)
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
            if (meta.uncompSize == 0xFFFFFFFFull && p + 8 <= end) {
                meta.uncompSize = readLe64(extra + p);
                p += 8;
            }
            if (meta.compSize == 0xFFFFFFFFull && p + 8 <= end) {
                meta.compSize = readLe64(extra + p);
                p += 8;
            }
            if (meta.localHdrOffset == 0xFFFFFFFFull && p + 8 <= end) {
                meta.localHdrOffset = readLe64(extra + p);
            }
            return;
        }
        off += sz;
    }
}

}  // namespace

bool indexZipArchive(std::span<const uint8_t> archive,
                     const ZipQuota& quota,
                     std::unordered_map<std::string, ZipEntryMeta>* outEntries,
                     std::string* outError) {
    if (!outEntries) return setErr(outError, "Null output map");
    outEntries->clear();
    if (archive.size() < 22) return setErr(outError, "Archive too small to be a valid ZIP");

    // 逆向查找 EOCD 签名 (0x06054B50) 并校验 commentLen 精确覆盖到文件尾
    const size_t minOff = archive.size() > (65535u + 22u) ? (archive.size() - 65535u - 22u) : 0u;
    size_t eocd = SIZE_MAX;
    for (size_t pos = archive.size() - 22u;; --pos) {
        if (readLe32(archive.data() + pos) == 0x06054B50u) {
            const uint16_t commentLen = readLe16(archive.data() + pos + 20);
            if (pos + 22u + commentLen == archive.size()) {
                eocd = pos;
                break;
            }
        }
        if (pos == minOff) break;
    }
    if (eocd == SIZE_MAX) return setErr(outError, "ZIP End of Central Directory not found");

    uint64_t totalEntries = readLe16(archive.data() + eocd + 10);
    uint64_t cdSize = readLe32(archive.data() + eocd + 12);
    uint64_t cdOffset = readLe32(archive.data() + eocd + 16);

    // 检测 Zip64 EOCD Locator (0x07064B50) 与 Zip64 EOCD (0x06064B50)
    if ((totalEntries == 0xFFFFu || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) && eocd >= 20u) {
        const uint8_t* loc = archive.data() + eocd - 20u;
        if (readLe32(loc) == 0x07064B50u) {
            const uint64_t z64Off = readLe64(loc + 8);
            if (z64Off <= archive.size() && archive.size() - z64Off >= 56u &&
                readLe32(archive.data() + z64Off) == 0x06064B50u) {
                totalEntries = readLe64(archive.data() + z64Off + 32);
                cdSize = readLe64(archive.data() + z64Off + 40);
                cdOffset = readLe64(archive.data() + z64Off + 48);
            }
        }
    }

    if (totalEntries > quota.maxEntries) return setErr(outError, "ZIP exceeds entry count quota");
    if (cdOffset > archive.size() || cdSize > archive.size() - cdOffset) {
        return setErr(outError, "ZIP central directory out of bounds");
    }

    uint64_t cur = cdOffset;
    const uint64_t cdEnd = cdOffset + cdSize;
    uint64_t totalDeclared = 0;

    for (uint64_t i = 0; i < totalEntries && cur + 46u <= cdEnd; ++i) {
        const uint8_t* rec = archive.data() + cur;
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
        if (cur + entryBytes > cdEnd) {
            return setErr(outError, "Truncated ZIP central directory entry");
        }
        if (extraLen > 0) {
            parseZip64Extra(rec + 46u + nameLen, extraLen, meta);
        }
        if (meta.uncompSize > quota.maxSingleEntryBytes) {
            return setErr(outError, "ZIP entry exceeds uncompressed single-entry quota");
        }
        totalDeclared += meta.uncompSize;
        if (totalDeclared > quota.maxUncompressedTotal) {
            return setErr(outError, "ZIP archive exceeds total uncompressed quota");
        }

        std::string name(reinterpret_cast<const char*>(rec + 46u), nameLen);
        for (char& ch : name) {
            if (ch == '\\') ch = '/';
            else if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        while (!name.empty() && name.front() == '/') name.erase(name.begin());
        outEntries->emplace(std::move(name), meta);
        cur += entryBytes;
    }
    return true;
}

bool extractZipEntry(std::span<const uint8_t> archive,
                     const ZipEntryMeta& meta,
                     size_t maxSingleBytes,
                     std::string* outData,
                     std::string* outError) {
    if (!outData) return setErr(outError, "Null output buffer");
    outData->clear();

    if (meta.localHdrOffset > archive.size() || archive.size() - meta.localHdrOffset < 30u) {
        return setErr(outError, "ZIP local header out of bounds");
    }
    const uint8_t* lh = archive.data() + meta.localHdrOffset;
    if (readLe32(lh) != 0x04034B50u) {
        return setErr(outError, "Invalid ZIP local header signature");
    }
    const uint16_t nameLen = readLe16(lh + 26);
    const uint16_t extraLen = readLe16(lh + 28);
    const uint64_t dataOff = meta.localHdrOffset + 30u + nameLen + extraLen;
    if (dataOff > archive.size() || meta.compSize > archive.size() - dataOff) {
        return setErr(outError, "ZIP entry payload out of bounds");
    }

    if (meta.method == 0) {
        if (meta.compSize > maxSingleBytes) return setErr(outError, "Stored ZIP entry exceeds quota");
        outData->assign(reinterpret_cast<const char*>(archive.data() + dataOff), static_cast<size_t>(meta.compSize));
        return true;
    }
    if (meta.method != 8) {
        return setErr(outError, "Unsupported ZIP compression method");
    }
    if (meta.uncompSize > maxSingleBytes || meta.compSize > static_cast<uint64_t>(INT32_MAX) ||
        meta.uncompSize > static_cast<uint64_t>(INT32_MAX)) {
        return setErr(outError, "Deflated ZIP entry exceeds quota");
    }
    if (meta.uncompSize == 0) {
        if (meta.compSize > 16u) return setErr(outError, "Deflated entry has zero uncompressed size with payload");
        return true;
    }

    outData->resize(static_cast<size_t>(meta.uncompSize));
    const int produced = stbi_zlib_decode_noheader_buffer(
        outData->data(), static_cast<int>(outData->size()),
        reinterpret_cast<const char*>(archive.data() + dataOff), static_cast<int>(meta.compSize));
    if (produced < 0) {
        outData->clear();
        return setErr(outError, "Raw deflate decompression failed");
    }
    outData->resize(static_cast<size_t>(produced));
    return true;
}

}  // namespace el::spreadsheet::detail
