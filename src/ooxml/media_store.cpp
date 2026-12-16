// OOXML 惰性媒体仓库实现：文件偏移按需 seekg 读取 + 内存压缩切片双模式。
#include "el/ooxml/media_store.h"
#include "media_store_builder.h"
#include "utf.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

namespace el::ooxml {

struct MediaRecord {
    MediaAssetInfo info;
    uint16_t method = 0;
    uint64_t compSize = 0;
    uint64_t offset = 0;  // 文件模式下为归档文件内偏移；内存模式下为 packedBlob 内偏移
};

struct MediaStore::Impl {
    bool fileMode = false;
    std::wstring filePath;
    uint64_t expectedArchiveSize = 0;  // 文件模式防外部篡改/长度漂移校验
    size_t maxSingleEntryBytes = 64u * 1024u * 1024u;
    std::vector<uint8_t> packedBlob;  // 仅内存模式使用，只存被引用媒体的压缩字节
    std::vector<MediaRecord> records; // 下标 = id - 1
};

MediaStore::MediaStore() : impl_(std::make_unique<Impl>()) {}
MediaStore::MediaStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
MediaStore::~MediaStore() = default;
MediaStore::MediaStore(MediaStore&&) noexcept = default;
MediaStore& MediaStore::operator=(MediaStore&&) noexcept = default;

size_t MediaStore::count() const noexcept {
    return impl_ ? impl_->records.size() : 0u;
}

MediaAssetInfo MediaStore::info(uint32_t id) const {
    if (!impl_ || id == 0 || id > impl_->records.size()) return {};
    return impl_->records[id - 1u].info;
}

MediaKind MediaStore::kind(uint32_t id) const noexcept {
    if (!impl_ || id == 0 || id > impl_->records.size()) return MediaKind::Unknown;
    return impl_->records[id - 1u].info.kind;
}

bool MediaStore::extract(uint32_t id, std::vector<uint8_t>* outBytes) const {
    if (!impl_ || !outBytes || id == 0 || id > impl_->records.size()) return false;
    outBytes->clear();
    const MediaRecord& rec = impl_->records[id - 1u];

    if (impl_->fileMode) {
        std::error_code ec;
        const std::filesystem::path nativePath = el::detail::pathFromWide(impl_->filePath);
        if (impl_->expectedArchiveSize > 0) {
            const uint64_t curSize = std::filesystem::file_size(nativePath, ec);
            if (ec || curSize != impl_->expectedArchiveSize) return false;
        }
        std::ifstream ifs(nativePath, std::ios::binary);
        if (!ifs) return false;
        ifs.seekg(static_cast<std::streamoff>(rec.offset), std::ios::beg);
        if (!ifs) return false;
        if (rec.compSize > impl_->maxSingleEntryBytes) return false;
        std::vector<uint8_t> comp(static_cast<size_t>(rec.compSize));
        if (!comp.empty()) {
            ifs.read(reinterpret_cast<char*>(comp.data()), static_cast<std::streamsize>(comp.size()));
            if (static_cast<size_t>(ifs.gcount()) != comp.size()) return false;
        }
        return decompressZipSlice(comp, rec.method, rec.info.uncompSize, impl_->maxSingleEntryBytes, outBytes);
    }

    if (rec.offset > impl_->packedBlob.size() || rec.compSize > impl_->packedBlob.size() - rec.offset) {
        return false;
    }
    const std::span<const uint8_t> slice(impl_->packedBlob.data() + rec.offset, static_cast<size_t>(rec.compSize));
    return decompressZipSlice(slice, rec.method, rec.info.uncompSize, impl_->maxSingleEntryBytes, outBytes);
}

MediaKind MediaStore::detectKindFromPath(std::string_view partPath) noexcept {
    const size_t dot = partPath.rfind('.');
    if (dot == std::string_view::npos) return MediaKind::Unknown;
    const std::string_view ext = partPath.substr(dot + 1);
    if (equalsIgnoreCaseAscii(ext, "png")) return MediaKind::Png;
    if (equalsIgnoreCaseAscii(ext, "jpg") || equalsIgnoreCaseAscii(ext, "jpeg")) return MediaKind::Jpeg;
    if (equalsIgnoreCaseAscii(ext, "gif")) return MediaKind::Gif;
    if (equalsIgnoreCaseAscii(ext, "bmp")) return MediaKind::Bmp;
    if (equalsIgnoreCaseAscii(ext, "svg")) return MediaKind::Svg;
    if (equalsIgnoreCaseAscii(ext, "emf")) return MediaKind::Emf;
    if (equalsIgnoreCaseAscii(ext, "wmf")) return MediaKind::Wmf;
    return MediaKind::Unknown;
}

MediaStoreBuilder::MediaStoreBuilder() : impl_(std::make_unique<MediaStore::Impl>()) {}
MediaStoreBuilder::~MediaStoreBuilder() = default;
MediaStoreBuilder::MediaStoreBuilder(MediaStoreBuilder&&) noexcept = default;
MediaStoreBuilder& MediaStoreBuilder::operator=(MediaStoreBuilder&&) noexcept = default;

MediaStoreBuilder MediaStoreBuilder::createForFile(const ZipFileReader& reader,
                                                   size_t maxSingleEntryBytes) {
    MediaStoreBuilder b;
    b.impl_->fileMode = true;
    b.impl_->filePath = reader.path();
    b.impl_->expectedArchiveSize = reader.fileSize();
    b.impl_->maxSingleEntryBytes = maxSingleEntryBytes;
    b.fileReader_ = &reader;
    b.entries_ = &reader.entries();
    b.fileMode_ = true;
    return b;
}

MediaStoreBuilder MediaStoreBuilder::createForMemory(std::span<const uint8_t> archiveBytes,
                                                     const ZipEntryMap& entries,
                                                     size_t maxSingleEntryBytes) {
    MediaStoreBuilder b;
    b.impl_->fileMode = false;
    b.impl_->maxSingleEntryBytes = maxSingleEntryBytes;
    b.archive_ = archiveBytes;
    b.entries_ = &entries;
    b.fileMode_ = false;
    return b;
}

uint32_t MediaStoreBuilder::registerPart(std::string_view normalizedPartPath) {
    if (!impl_ || !entries_ || normalizedPartPath.empty()) return 0u;
    std::string key(normalizedPartPath);
    for (char& ch : key) {
        if (ch == '\\') ch = '/';
        else if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (auto it = pathToId_.find(key); it != pathToId_.end()) return it->second;

    const auto eit = entries_->find(key);
    if (eit == entries_->end()) return 0u;
    const ZipEntryMeta& meta = eit->second;
    if (meta.uncompSize > impl_->maxSingleEntryBytes || meta.compSize > impl_->maxSingleEntryBytes) return 0u;

    uint64_t dataOff = 0;
    if (fileMode_) {
        if (!fileReader_ || !fileReader_->resolveDataOffset(meta, &dataOff)) return 0u;
    } else {
        if (!resolveZipDataOffset(archive_, meta, &dataOff)) return 0u;
    }

    MediaRecord rec;
    rec.info.id = static_cast<uint32_t>(impl_->records.size() + 1u);
    rec.info.kind = MediaStore::detectKindFromPath(key);
    rec.info.partPath = key;
    rec.info.uncompSize = static_cast<uint32_t>(std::min<uint64_t>(meta.uncompSize, UINT32_MAX));
    rec.method = meta.method;
    rec.compSize = meta.compSize;

    if (fileMode_) {
        rec.offset = dataOff;
    } else {
        rec.offset = impl_->packedBlob.size();
        const uint8_t* ptr = archive_.data() + dataOff;
        impl_->packedBlob.insert(impl_->packedBlob.end(), ptr, ptr + meta.compSize);
    }

    const uint32_t id = rec.info.id;
    impl_->records.push_back(std::move(rec));
    pathToId_.emplace(std::move(key), id);
    return id;
}

std::shared_ptr<MediaStore> MediaStoreBuilder::finish() {
    fileReader_ = nullptr;
    archive_ = {};
    entries_ = nullptr;
    pathToId_.clear();
    return std::make_shared<MediaStore>(std::move(impl_));
}

}  // namespace el::ooxml
