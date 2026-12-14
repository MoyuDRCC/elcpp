// 上传实现：Text / Picture / PictureCard，受控/非受控，目录递归限制，MIME/扩展名过滤，
// beforeUpload/beforeRemove/onExceed/onAbort，固定 Hook Slot 顺序的 ImageViewer 与 Locale 支持。
#include "el/widgets/upload.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/ui/file_dialog.h"
#include "el/widgets/button.h"
#include "el/widgets/feedback.h"
#include "el/widgets/form.h"
#include "el/widgets/image.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kRowHeight = 48.f;
constexpr float kRowTallHeight = 56.f;
constexpr float kPictureRowHeight = 68.f;
constexpr float kPictureThumbSize = 48.f;
constexpr float kCardActionSize = 28.f;
constexpr float kCardActionGap = 8.f;

struct UploadRuntime {
    State<std::vector<UploadFile>> internalFiles;
    State<int> previewIndex;
    bool controlled = false;
    bool readySent = false;
    std::vector<UploadFile> files;
    std::unordered_map<std::wstring, uint64_t> activeTokens;
    std::unordered_map<std::wstring, std::function<void()>> abortCallbacks;
    uint64_t nextToken = 1;

    bool disabled = false;
    bool invalid = false;
    ControlSize size = ControlSize::Md;
    int limit = 0;
    int maxDirectoryFiles = 500;
    UploadListType listType = UploadListType::Text;
    bool multiple = false;
    bool useNativePicker = true;
    bool drag = true;
    bool showFileList = true;
    bool autoUpload = true;
    bool directory = false;
    bool builtinPreview = true;
    double maxFileSize = 0.0;
    float dragHeight = 120.f;
    float cardSize = 104.f;
    bool full = false;

    std::wstring accept;
    std::wstring pickText;
    std::wstring dragText;
    std::wstring tipText;

    // 跨帧持久的本地化文案快照
    std::wstring strReady;
    std::wstring strDone;
    std::wstring strError;
    std::wstring strTypeError;
    std::wstring strSizeError;
    std::wstring strRejected;
    std::wstring strLimitHint;
    std::wstring strSelectFolder;
    std::wstring strFilterLabel;
    std::wstring strDropDirHint;
    std::wstring strRetry;
    std::wstring strClose;

    std::function<void()> onPick;
    std::function<void(const std::wstring&)> onRemove;
    std::function<void(const std::wstring&)> onRetry;
    std::function<void(std::vector<UploadFile>)> onChange;
    UploadRequestFn uploadHandler;
    std::function<bool(const UploadFile&)> beforeUpload;
    std::function<bool(const UploadFile&, const std::vector<UploadFile>&)> beforeRemove;
    std::function<void(const UploadFile&)> onPreview;
    std::function<void(const std::vector<UploadFile>&, const std::vector<UploadFile>&)> onExceed;
    std::function<void(const UploadFile&, const std::wstring&)> onReject;
    std::function<void(const UploadFile&, float)> onProgress;
    std::function<void(const UploadFile&)> onSuccess;
    std::function<void(const UploadFile&, const std::wstring&)> onError;

    bool alive() const { return internalFiles.valid(); }
};

std::wstring lowerCopy(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

std::wstring trimCopy(std::wstring_view text) {
    size_t a = 0;
    size_t b = text.size();
    while (a < b && std::iswspace(text[a])) ++a;
    while (b > a && std::iswspace(text[b - 1])) --b;
    return std::wstring(text.substr(a, b - a));
}

std::wstring formatSize(double bytes) {
    if (bytes <= 0.0) return L"0 B";
    static const wchar_t* kUnits[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    int unit = 0;
    double value = bytes;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    wchar_t buf[32];
    if (unit == 0) std::swprintf(buf, std::size(buf), L"%.0f %ls", value, kUnits[unit]);
    else std::swprintf(buf, std::size(buf), L"%.1f %ls", value, kUnits[unit]);
    return buf;
}

std::wstring extensionLower(const std::wstring& name) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot + 1 >= name.size()) return {};
    return lowerCopy(std::wstring_view(name).substr(dot));
}

bool isImageExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".gif" || ext == L".bmp" ||
           ext == L".webp" || ext == L".svg" || ext == L".ico" || ext == L".avif" || ext == L".heic";
}

bool isVideoExt(const std::wstring& ext) {
    return ext == L".mp4" || ext == L".mov" || ext == L".avi" || ext == L".mkv" || ext == L".webm";
}

bool isAudioExt(const std::wstring& ext) {
    return ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".aac" || ext == L".ogg" || ext == L".m4a";
}

bool isArchiveExt(const std::wstring& ext) {
    return ext == L".zip" || ext == L".rar" || ext == L".7z" || ext == L".tar" || ext == L".gz" || ext == L".tgz";
}

bool isCodeExt(const std::wstring& ext) {
    return ext == L".cpp" || ext == L".cc" || ext == L".cxx" || ext == L".c" || ext == L".h" || ext == L".hpp" ||
           ext == L".ts" || ext == L".tsx" || ext == L".js" || ext == L".jsx" || ext == L".py" || ext == L".rs" ||
           ext == L".go" || ext == L".java" || ext == L".json" || ext == L".yaml" || ext == L".yml" ||
           ext == L".xml" || ext == L".html" || ext == L".htm" || ext == L".css" || ext == L".cmake" ||
           ext == L".sh" || ext == L".ps1";
}

bool isTextExt(const std::wstring& ext) {
    return ext == L".txt" || ext == L".md" || ext == L".csv" || ext == L".log" || ext == L".pdf" || ext == L".doc" ||
           ext == L".docx" || ext == L".xls" || ext == L".xlsx" || ext == L".ppt" || ext == L".pptx";
}

bool isImageFile(const UploadFile& file) {
    return isImageExt(extensionLower(file.name)) || (!file.path.empty() && isImageExt(extensionLower(file.path)));
}

bool canDisplayImage(const UploadFile& file) {
    return !file.path.empty() && isImageFile(file);
}

std::wstring iconForName(const std::wstring& name) {
    const std::wstring ext = extensionLower(name);
    if (isImageExt(ext)) return L"file-image";
    if (isVideoExt(ext)) return L"file-video";
    if (isAudioExt(ext)) return L"file-audio";
    if (isArchiveExt(ext)) return L"file-archive";
    if (isCodeExt(ext)) return L"file-code";
    if (isTextExt(ext)) return L"file-text";
    return L"file";
}

TokenId fileIconColor(const std::wstring& name, UploadStatus status) {
    if (status == UploadStatus::Fail) return Tk::kColorDanger;
    const std::wstring ext = extensionLower(name);
    if (isImageExt(ext) || isCodeExt(ext)) return Tk::kColorPrimary;
    if (isVideoExt(ext) || isArchiveExt(ext)) return Tk::kColorWarning;
    if (isAudioExt(ext)) return Tk::kColorSuccess;
    return Tk::kColorTextSecondary;
}

// 具体 MIME 映射表（匹配与对话框过滤共用）
struct MimeExtMap {
    const wchar_t* mime;
    const wchar_t* exts;
};

constexpr MimeExtMap kMimeMaps[] = {
    { L"image/png", L".png" },
    { L"image/jpeg", L".jpg,.jpeg" },
    { L"image/jpg", L".jpg,.jpeg" },
    { L"image/gif", L".gif" },
    { L"image/webp", L".webp" },
    { L"image/bmp", L".bmp" },
    { L"image/svg+xml", L".svg" },
    { L"image/x-icon", L".ico" },
    { L"image/avif", L".avif" },
    { L"application/pdf", L".pdf" },
    { L"application/json", L".json" },
    { L"application/zip", L".zip" },
    { L"text/plain", L".txt,.log" },
    { L"text/csv", L".csv" },
    { L"text/markdown", L".md" },
    { L"text/html", L".html,.htm" },
    { L"text/xml", L".xml" },
    { L"video/mp4", L".mp4" },
    { L"video/webm", L".webm" },
    { L"audio/mpeg", L".mp3" },
    { L"audio/wav", L".wav" },
};

bool extInList(std::wstring_view ext, std::wstring_view list) {
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t sep = list.find(L',', pos);
        if (sep == std::wstring_view::npos) sep = list.size();
        if (list.substr(pos, sep - pos) == ext) return true;
        pos = sep + 1;
    }
    return false;
}

bool matchesAccept(const std::wstring& accept, const std::wstring& fileName) {
    const std::wstring trimmed = trimCopy(accept);
    if (trimmed.empty()) return true;
    const std::wstring ext = extensionLower(fileName);
    size_t start = 0;
    bool hasRule = false;
    while (start <= trimmed.size()) {
        size_t sep = trimmed.find_first_of(L",;", start);
        if (sep == std::wstring::npos) sep = trimmed.size();
        const std::wstring tok = lowerCopy(trimCopy(std::wstring_view(trimmed).substr(start, sep - start)));
        start = sep + 1;
        if (tok.empty()) continue;
        hasRule = true;
        if (tok == L"*" || tok == L"*.*" || tok == L"*/*") return true;
        if (tok == L"image/*") {
            if (isImageExt(ext)) return true;
            continue;
        }
        if (tok == L"video/*") {
            if (isVideoExt(ext)) return true;
            continue;
        }
        if (tok == L"audio/*") {
            if (isAudioExt(ext)) return true;
            continue;
        }
        if (tok == L"text/*") {
            if (isTextExt(ext) || isCodeExt(ext)) return true;
            continue;
        }
        bool matchedMime = false;
        for (const auto& entry : kMimeMaps) {
            if (tok == entry.mime) {
                matchedMime = true;
                if (!ext.empty() && extInList(ext, entry.exts)) return true;
                break;
            }
        }
        if (matchedMime) continue;
        if (tok.find(L'/') != std::wstring::npos) continue;  // 其他未收录的 MIME 不当扩展名处理
        std::wstring rule = tok;
        while (!rule.empty() && rule.front() == L'*') rule.erase(0, 1);
        if (!rule.empty() && rule.front() != L'.') rule.insert(rule.begin(), L'.');
        if (!ext.empty() && ext == rule) return true;
    }
    return !hasRule;
}

std::wstring dialogFilterExtensions(const std::wstring& accept) {
    const std::wstring trimmed = trimCopy(accept);
    if (trimmed.empty()) return {};
    std::wstring out;
    auto push = [&](std::wstring_view part) {
        if (part.empty()) return;
        if (!out.empty()) out += L",";
        out += part;
    };
    size_t start = 0;
    while (start <= trimmed.size()) {
        size_t sep = trimmed.find_first_of(L",;", start);
        if (sep == std::wstring::npos) sep = trimmed.size();
        const std::wstring tok = lowerCopy(trimCopy(std::wstring_view(trimmed).substr(start, sep - start)));
        start = sep + 1;
        if (tok.empty()) continue;
        if (tok == L"*" || tok == L"*.*" || tok == L"*/*") return {};
        if (tok == L"image/*") push(L".png,.jpg,.jpeg,.gif,.bmp,.webp,.svg,.ico,.avif");
        else if (tok == L"video/*") push(L".mp4,.mov,.avi,.mkv,.webm");
        else if (tok == L"audio/*") push(L".mp3,.wav,.flac,.aac,.ogg,.m4a");
        else if (tok == L"text/*") push(L".txt,.md,.csv,.json,.xml,.log,.html");
        else {
            bool foundMime = false;
            for (const auto& entry : kMimeMaps) {
                if (tok == entry.mime) {
                    push(entry.exts);
                    foundMime = true;
                    break;
                }
            }
            if (!foundMime && tok.find(L'/') == std::wstring::npos) push(tok);
        }
    }
    return out;
}

std::wstring statusText(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file) {
    switch (file.status) {
        case UploadStatus::Uploading: {
            wchar_t buf[16];
            std::swprintf(buf, std::size(buf), L"%d%%",
                          static_cast<int>(std::lround(std::clamp(file.progress, 0.f, 100.f))));
            return buf;
        }
        case UploadStatus::Success: return rt->strDone;
        case UploadStatus::Fail: return rt->strError;
        default: return rt->strReady;
    }
}

TokenId statusToken(UploadStatus status) {
    switch (status) {
        case UploadStatus::Success: return Tk::kColorSuccess;
        case UploadStatus::Fail: return Tk::kColorDanger;
        case UploadStatus::Uploading: return Tk::kColorPrimary;
        default: return Tk::kColorTextSecondary;
    }
}

std::wstring fileNameOf(const std::wstring& path) {
    const size_t sep = path.find_last_of(L"\\/");
    return sep == std::wstring::npos ? path : path.substr(sep + 1);
}

std::wstring displayNameOf(const UploadFile& file) {
    return file.relativePath.empty() ? file.name : file.relativePath;
}

void commitFiles(const std::shared_ptr<UploadRuntime>& rt, std::vector<UploadFile> next) {
    if (!rt || !rt->alive()) return;
    rt->files = next;
    if (!rt->controlled) rt->internalFiles.set(next);
    if (rt->onChange) invokeCopy(rt->onChange, std::move(next));
}

int findFileIndex(const std::vector<UploadFile>& files, std::wstring_view id) {
    for (size_t i = 0; i < files.size(); ++i) {
        if (files[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

void invokeAbortHook(const std::shared_ptr<UploadRuntime>& rt, const std::wstring& id) {
    auto it = rt->abortCallbacks.find(id);
    if (it != rt->abortCallbacks.end()) {
        auto fn = std::move(it->second);
        rt->abortCallbacks.erase(it);
        if (fn) fn();
    }
}

void startUploadById(const std::shared_ptr<UploadRuntime>& rt, const std::wstring& id) {
    if (!rt || !rt->alive() || !rt->uploadHandler) return;
    const int idx = findFileIndex(rt->files, id);
    if (idx < 0) return;

    // 手动上传时在真正开始上传前执行 beforeUpload；未通过则拒传并从队列移除
    if (!rt->autoUpload && rt->beforeUpload) {
        const UploadFile candidate = rt->files[static_cast<size_t>(idx)];
        if (!invokeCopy(rt->beforeUpload, candidate)) {
            if (rt->onReject) invokeCopy(rt->onReject, candidate, std::wstring(rt->strRejected));
            std::vector<UploadFile> filtered;
            if (!rt->files.empty()) filtered.reserve(rt->files.size() - 1);
            for (const UploadFile& f : rt->files) {
                if (f.id != id) filtered.push_back(f);
            }
            commitFiles(rt, std::move(filtered));
            return;
        }
    }

    if (!rt->alive()) return;
    const int liveIdx = findFileIndex(rt->files, id);
    if (liveIdx < 0) return;

    std::vector<UploadFile> next = rt->files;
    UploadFile& target = next[static_cast<size_t>(liveIdx)];
    target.status = UploadStatus::Uploading;
    target.progress = 0.f;
    target.error.clear();
    const UploadFile snapshot = target;

    const uint64_t token = rt->nextToken++;
    rt->activeTokens[id] = token;
    rt->abortCallbacks.erase(id);
    commitFiles(rt, std::move(next));

    std::weak_ptr<UploadRuntime> weak = rt;
    UploadRequestContext req;
    req.file = snapshot;
    req.isAborted = [weak, id, token]() -> bool {
        auto s = weak.lock();
        if (!s || !s->alive()) return true;
        const auto it = s->activeTokens.find(id);
        return it == s->activeTokens.end() || it->second != token;
    };
    req.onAbort = [weak, id, token](std::function<void()> cb) {
        auto s = weak.lock();
        if (!s || !s->alive()) return;
        const auto it = s->activeTokens.find(id);
        if (it == s->activeTokens.end() || it->second != token) return;
        s->abortCallbacks[id] = std::move(cb);
    };
    req.onProgress = [weak, id, token](float percent) {
        auto s = weak.lock();
        if (!s || !s->alive()) return;
        const auto it = s->activeTokens.find(id);
        if (it == s->activeTokens.end() || it->second != token) return;
        const int pos = findFileIndex(s->files, id);
        if (pos < 0) return;
        const float clamped = std::clamp(percent, 0.f, 100.f);
        std::vector<UploadFile> updated = s->files;
        updated[static_cast<size_t>(pos)].status = UploadStatus::Uploading;
        updated[static_cast<size_t>(pos)].progress = clamped;
        const UploadFile fileCopy = updated[static_cast<size_t>(pos)];
        commitFiles(s, std::move(updated));
        if (s->onProgress) invokeCopy(s->onProgress, fileCopy, clamped);
    };
    req.onSuccess = [weak, id, token]() {
        auto s = weak.lock();
        if (!s || !s->alive()) return;
        const auto it = s->activeTokens.find(id);
        if (it == s->activeTokens.end() || it->second != token) return;
        s->activeTokens.erase(it);
        s->abortCallbacks.erase(id);
        const int pos = findFileIndex(s->files, id);
        if (pos < 0) return;
        std::vector<UploadFile> updated = s->files;
        updated[static_cast<size_t>(pos)].status = UploadStatus::Success;
        updated[static_cast<size_t>(pos)].progress = 100.f;
        updated[static_cast<size_t>(pos)].error.clear();
        const UploadFile fileCopy = updated[static_cast<size_t>(pos)];
        commitFiles(s, std::move(updated));
        if (s->onSuccess) invokeCopy(s->onSuccess, fileCopy);
    };
    req.onError = [weak, id, token](std::wstring err) {
        auto s = weak.lock();
        if (!s || !s->alive()) return;
        const auto it = s->activeTokens.find(id);
        if (it == s->activeTokens.end() || it->second != token) return;
        s->activeTokens.erase(it);
        s->abortCallbacks.erase(id);
        const int pos = findFileIndex(s->files, id);
        if (pos < 0) return;
        std::vector<UploadFile> updated = s->files;
        updated[static_cast<size_t>(pos)].status = UploadStatus::Fail;
        updated[static_cast<size_t>(pos)].error = err.empty() ? s->strError : err;
        const UploadFile fileCopy = updated[static_cast<size_t>(pos)];
        commitFiles(s, std::move(updated));
        if (s->onError) invokeCopy(s->onError, fileCopy, fileCopy.error);
    };

    if (rt->uploadHandler) invokeCopy(rt->uploadHandler, req);
}

void abortUpload(const std::shared_ptr<UploadRuntime>& rt, std::wstring_view id) {
    if (!rt || !rt->alive()) return;
    bool changed = false;
    std::vector<UploadFile> next = rt->files;
    if (id.empty()) {
        std::vector<std::function<void()>> hooks;
        for (auto& kv : rt->abortCallbacks) hooks.push_back(std::move(kv.second));
        rt->abortCallbacks.clear();
        rt->activeTokens.clear();
        for (auto& fn : hooks) {
            if (fn) fn();
        }
        for (UploadFile& file : next) {
            if (file.status == UploadStatus::Uploading) {
                file.status = UploadStatus::Ready;
                file.progress = 0.f;
                changed = true;
            }
        }
    } else {
        const std::wstring key(id);
        rt->activeTokens.erase(key);
        invokeAbortHook(rt, key);
        const int pos = findFileIndex(next, id);
        if (pos >= 0 && next[static_cast<size_t>(pos)].status == UploadStatus::Uploading) {
            next[static_cast<size_t>(pos)].status = UploadStatus::Ready;
            next[static_cast<size_t>(pos)].progress = 0.f;
            changed = true;
        }
    }
    if (changed) commitFiles(rt, std::move(next));
}

void submitReady(const std::shared_ptr<UploadRuntime>& rt) {
    if (!rt || !rt->alive() || !rt->uploadHandler) return;
    std::vector<std::wstring> readyIds;
    for (const UploadFile& file : rt->files) {
        if (file.status == UploadStatus::Ready) readyIds.push_back(file.id);
    }
    for (const std::wstring& id : readyIds) startUploadById(rt, id);
}

void retryFile(const std::shared_ptr<UploadRuntime>& rt, const std::wstring& id) {
    if (!rt || !rt->alive() || rt->disabled) return;
    if (rt->onRetry) {
        invokeCopy(rt->onRetry, id);
        return;
    }
    if (rt->uploadHandler) startUploadById(rt, id);
}

void removeFile(const std::shared_ptr<UploadRuntime>& rt, const std::wstring& id) {
    if (!rt || !rt->alive()) return;
    const int pos = findFileIndex(rt->files, id);
    if (pos < 0) return;
    const UploadFile target = rt->files[static_cast<size_t>(pos)];
    if (rt->beforeRemove && !invokeCopy(rt->beforeRemove, target, std::vector<UploadFile>(rt->files))) return;
    if (!rt->alive()) return;
    rt->activeTokens.erase(id);
    invokeAbortHook(rt, id);
    std::vector<UploadFile> next;
    if (!rt->files.empty()) next.reserve(rt->files.size() - 1);
    for (const UploadFile& file : rt->files) {
        if (file.id != id) next.push_back(file);
    }
    commitFiles(rt, std::move(next));
    if (rt->onRemove) invokeCopy(rt->onRemove, id);
}

void clearFiles(const std::shared_ptr<UploadRuntime>& rt, bool filterStatus, UploadStatus status) {
    if (!rt || !rt->alive()) return;
    std::vector<UploadFile> next;
    for (const UploadFile& file : rt->files) {
        const bool drop = !filterStatus || file.status == status;
        if (drop) {
            rt->activeTokens.erase(file.id);
            invokeAbortHook(rt, file.id);
        } else {
            next.push_back(file);
        }
    }
    if (next.size() == rt->files.size()) return;
    commitFiles(rt, std::move(next));
}

bool canPreviewFile(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file) {
    if (rt->onPreview) return true;
    return rt->builtinPreview && canDisplayImage(file);
}

void previewFile(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file) {
    if (!rt || !rt->alive()) return;
    if (rt->onPreview) {
        invokeCopy(rt->onPreview, file);
        return;
    }
    if (!rt->builtinPreview || !canDisplayImage(file)) return;
    int idx = 0;
    for (const UploadFile& item : rt->files) {
        if (!canDisplayImage(item)) continue;
        if (item.id == file.id) {
            rt->previewIndex.set(idx);
            return;
        }
        ++idx;
    }
}

UploadFile buildUploadFile(const std::wstring& path, const std::wstring& relativePath) {
    UploadFile file;
    file.id = path;
    file.name = fileNameOf(path);
    file.path = path;
    file.relativePath = relativePath;
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(el::detail::pathFromWide(path), ec);
    file.size = ec ? 0.0 : static_cast<double>(bytes);
    return file;
}

std::wstring wideOfPath(const std::filesystem::path& p) {
#ifdef _WIN32
    return p.wstring();
#else
    return el::detail::utf8ToWide(p.string());
#endif
}

std::vector<UploadFile> expandIncomingPaths(const std::shared_ptr<UploadRuntime>& rt,
                                            const std::vector<std::wstring>& paths) {
    std::vector<UploadFile> out;
    const int cap = rt->maxDirectoryFiles;
    for (const std::wstring& raw : paths) {
        if (raw.empty()) continue;
        std::error_code ec;
        const auto fsPath = el::detail::pathFromWide(raw);
        const bool isDir = std::filesystem::is_directory(fsPath, ec);
        if (!ec && isDir) {
            if (!rt->directory) {
                if (rt->onReject) {
                    UploadFile dirFile;
                    dirFile.id = raw;
                    dirFile.name = fileNameOf(raw);
                    dirFile.path = raw;
                    invokeCopy(rt->onReject, dirFile, std::wstring(rt->strTypeError));
                }
                continue;
            }
            const auto baseParent = fsPath.parent_path();
            std::filesystem::recursive_directory_iterator it(
                fsPath, std::filesystem::directory_options::skip_permission_denied, ec);
            std::filesystem::recursive_directory_iterator end;
            for (; !ec && it != end; it.increment(ec)) {
                if (cap > 0 && static_cast<int>(out.size()) >= cap) {
                    if (rt->onReject) {
                        UploadFile capFile;
                        capFile.id = raw;
                        capFile.name = fileNameOf(raw);
                        capFile.path = raw;
                        invokeCopy(rt->onReject, capFile, std::wstring(rt->strLimitHint));
                    }
                    break;
                }
                std::error_code fileEc;
                if (!it->is_regular_file(fileEc) || fileEc) continue;
                const auto entryPath = it->path();
                const std::wstring widePath = wideOfPath(entryPath);
                std::error_code relEc;
                const auto rel = std::filesystem::relative(entryPath, baseParent.empty() ? fsPath : baseParent, relEc);
                std::wstring relWide = relEc ? fileNameOf(widePath) : wideOfPath(rel);
                std::replace(relWide.begin(), relWide.end(), L'\\', L'/');
                out.push_back(buildUploadFile(widePath, relWide));
            }
            continue;
        }
        out.push_back(buildUploadFile(raw, {}));
    }
    return out;
}

void appendPaths(const std::shared_ptr<UploadRuntime>& rt, const std::vector<std::wstring>& paths) {
    if (!rt || !rt->alive() || rt->disabled || paths.empty()) return;
    std::vector<UploadFile> incoming = expandIncomingPaths(rt, paths);
    if (incoming.empty()) return;

    if (!rt->multiple && !rt->directory && incoming.size() > 1) {
        incoming.resize(1);
    }

    // 先校验类型与大小，并过滤已有及同批重复项；随后统一判定 limit / onExceed，最后再调用 beforeUpload
    std::vector<UploadFile> accepted;
    accepted.reserve(incoming.size());
    for (UploadFile& file : incoming) {
        if (!matchesAccept(rt->accept, file.name)) {
            if (rt->onReject) invokeCopy(rt->onReject, file, std::wstring(rt->strTypeError));
            continue;
        }
        if (rt->maxFileSize > 0.0 && file.size > rt->maxFileSize) {
            if (rt->onReject) {
                invokeCopy(rt->onReject, file, rt->strSizeError + L" (" + formatSize(rt->maxFileSize) + L")");
            }
            continue;
        }
        const bool dupExisting = std::any_of(rt->files.begin(), rt->files.end(),
                                             [&](const UploadFile& existing) { return existing.id == file.id; });
        const bool dupBatch = std::any_of(accepted.begin(), accepted.end(),
                                          [&](const UploadFile& existing) { return existing.id == file.id; });
        if (dupExisting || dupBatch) continue;
        accepted.push_back(std::move(file));
    }
    if (accepted.empty()) return;

    if (rt->limit > 0 && rt->files.size() + accepted.size() > static_cast<size_t>(rt->limit)) {
        if (rt->onExceed) {
            invokeCopy(rt->onExceed, accepted, std::vector<UploadFile>(rt->files));
            return;
        }
        const size_t room = rt->files.size() < static_cast<size_t>(rt->limit)
                                ? (static_cast<size_t>(rt->limit) - rt->files.size())
                                : 0;
        accepted.resize(room);
    }

    std::vector<UploadFile> next = rt->files;
    std::vector<std::wstring> addedIds;
    for (UploadFile& file : accepted) {
        if (rt->autoUpload && rt->beforeUpload && !invokeCopy(rt->beforeUpload, file)) {
            if (rt->onReject) invokeCopy(rt->onReject, file, std::wstring(rt->strRejected));
            continue;
        }
        addedIds.push_back(file.id);
        next.push_back(std::move(file));
    }
    if (addedIds.empty()) return;
    commitFiles(rt, std::move(next));

    if (rt->autoUpload && rt->uploadHandler) {
        for (const std::wstring& id : addedIds) startUploadById(rt, id);
    }
}

bool isTriggerBlocked(const std::shared_ptr<UploadRuntime>& rt) {
    return rt->disabled || (rt->full && !rt->onExceed);
}

void requestPick(const std::shared_ptr<UploadRuntime>& rt) {
    if (!rt || !rt->alive() || isTriggerBlocked(rt)) return;
    if (rt->onPick) {
        invokeCopy(rt->onPick);
        return;
    }
    if (!rt->useNativePicker) return;
    FileDialogOptions options;
    options.mode = rt->directory ? FileDialogMode::OpenDirectory : FileDialogMode::OpenFile;
    options.multiple = rt->multiple;
    if (rt->directory) {
        options.title = rt->strSelectFolder;
    } else {
        const std::wstring exts = dialogFilterExtensions(rt->accept);
        if (!exts.empty()) options.filters.push_back(FileFilter{ rt->strFilterLabel, exts });
    }
    appendPaths(rt, showFileDialog(options));
}

void emitDelete(const std::shared_ptr<UploadRuntime>& rt, const std::wstring& id) {
    ButtonProps del;
    del.label = std::wstring_view{};
    del.type = ButtonType::Text;
    del.size = ControlSize::Sm;
    del.iconName = L"close";
    del.disabled = rt->disabled;
    del.onClick = [rt, id] { removeFile(rt, id); };
    SemanticsOverride sem = SemanticsOf(Role::Button).label(rt->strClose).disabled(rt->disabled);
    WithSemantics(sem, [&] { Button(del, Modifier{}); });
}

void emitProgress(const UploadFile& file) {
    ProgressProps pp;
    pp.percentage = std::clamp(file.progress, 0.f, 100.f);
    pp.strokeWidth = 4.f;
    pp.showText = false;
    Progress(pp, Modifier{}.fillMaxWidth());
}

struct UploadRowBgVisual : VisualBase {
    float radius = 6.f;
    bool fail = false;
    bool disabled = false;
};

void drawUploadRowBg(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const UploadRowBgVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    if (v.fail) {
        const Color base = Tok::color(Tk::kColorDangerSubtle);
        c.fillRoundRect(v.bounds, v.radius,
                        base.withAlpha((static_cast<float>(base.a()) / 255.f) * (0.65f + 0.35f * h)));
        c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorDanger).withAlpha(0.28f),
                          Tok::number(Tk::kBorderWidth));
    } else if (h > 0.01f) {
        const Color hover = Tok::color(Tk::kColorBgHover);
        c.fillRoundRect(v.bounds, v.radius, hover.withAlpha((static_cast<float>(hover.a()) / 255.f) * 0.72f * h));
        c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderBase), Tok::number(Tk::kBorderWidth));
    } else {
        c.fillRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBgCard));
        c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderLighter), Tok::number(Tk::kBorderWidth));
    }
}

void emitClickableFileName(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file, bool previewable) {
    FontSpec nameFont = Tok::font(Tk::kFontBase);
    nameFont.lineHeight = 0.f;
    const std::wstring label = displayNameOf(file);
    if (!previewable || rt->disabled) {
        Text(TextProps{ .content = label,
                        .color = rt->disabled ? Tk::kColorTextDisabled : Tk::kColorTextPrimary,
                        .maxLines = 1, .ellipsis = true, .wrap = false, .fontSpec = &nameFont },
             Modifier{}.growWeight(1.f));
        return;
    }
    EmitSpec hit;
    hit.kind = ComponentKind::Upload;
    hit.layout = LayoutKind::Row;
    hit.onEvent = makeClickHandler([rt, file] { previewFile(rt, file); });
    Emit(hit, Modifier{}.growWeight(1.f).alignItems(Align::Center).cursorShape(CursorShape::Hand), [&] {
        Text(TextProps{ .content = label,
                        .color = Tk::kColorTextPrimary,
                        .maxLines = 1, .ellipsis = true, .wrap = false, .fontSpec = &nameFont },
             Modifier{}.growWeight(1.f));
    });
}

EventFn makeRowKeyHandler(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file, bool previewable) {
    return disabledGuard(rt->disabled, [rt, file, previewable](Event& e) -> bool {
        if (e.type != EventType::KeyDown) return false;
        if (e.vk == Key::kDelete || e.vk == Key::kBack) {
            removeFile(rt, file.id);
            e.stop();
            return true;
        }
        if ((e.vk == Key::kEnter || e.vk == Key::kSpace) && previewable) {
            previewFile(rt, file);
            e.stop();
            return true;
        }
        return false;
    });
}

// ---- 1. Text 文本文件行 ----
void emitTextRow(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file) {
    const bool fail = file.status == UploadStatus::Fail;
    const bool uploading = file.status == UploadStatus::Uploading;
    const bool hasSubLine = uploading || (fail && !file.error.empty());
    const bool previewable = canPreviewFile(rt, file);

    auto rowBg = std::make_shared<UploadRowBgVisual>();
    rowBg->radius = Tok::number(Tk::kRadiusMd);
    rowBg->fail = fail;
    rowBg->disabled = rt->disabled;

    Semantics rowSem;
    rowSem.role = Role::ListItem;
    rowSem.label = displayNameOf(file);
    rowSem.disabled = rt->disabled;
    rowSem.focusable = !rt->disabled;
    if (!rt->disabled && previewable) rowSem.invoke = [rt, file] { previewFile(rt, file); };

    EmitSpec row;
    row.kind = ComponentKind::Upload;
    row.layout = LayoutKind::Row;
    row.visual = rowBg;
    row.draw = drawUploadRowBg;
    row.interactionPaint = rt->disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    row.focusable = !rt->disabled;
    row.hitTestable = !rt->disabled;
    row.semantics = &rowSem;
    row.onEvent = makeRowKeyHandler(rt, file, previewable);

    Modifier rm = Modifier{}.fixedHeight(hasSubLine ? kRowTallHeight : kRowHeight)
                      .padding(Edges{ 10.f, 0.f, 6.f, 0.f })
                      .gapSize(10.f).alignItems(Align::Center);
    Emit(row, std::move(rm), [&] {
        Column(Modifier{}.fixedWidth(30.f).fixedHeight(30.f).radius(Tok::number(Tk::kRadiusSm))
                   .background(Tok::color(fail ? Tk::kColorDangerSubtle : Tk::kColorBgPage))
                   .alignItems(Align::Center).justifyContent(Justify::Center),
               [&] {
                   Icon(IconProps{ .icon = Tk::kIconInfo, .size = 15.f,
                                   .color = fileIconColor(file.name, file.status),
                                   .name = iconForName(file.name) },
                        Modifier{});
               });

        Column(Modifier{}.growWeight(1.f).gapSize(4.f).justifyContent(Justify::Center), [&] {
            Row(Modifier{}.gapSize(8.f).alignItems(Align::Center), [&] {
                emitClickableFileName(rt, file, previewable);
                if (file.size > 0.0) {
                    FontSpec sizeFont = Tok::font(Tk::kFontBase);
                    sizeFont.size = Tok::number(Tk::kFontSizeXs);
                    sizeFont.lineHeight = 0.f;
                    sizeFont.tabularNums = true;
                    Text(TextProps{ .content = formatSize(file.size), .color = Tk::kColorTextPlaceholder,
                                    .maxLines = 1, .wrap = false, .fontSpec = &sizeFont },
                         Modifier{});
                }
            });
            if (uploading) emitProgress(file);
            if (fail && !file.error.empty()) {
                FontSpec errFont = Tok::font(Tk::kFontBase);
                errFont.size = Tok::number(Tk::kFontSizeXs);
                errFont.lineHeight = 0.f;
                Text(TextProps{ .content = file.error, .color = Tk::kColorDanger, .maxLines = 1,
                                .ellipsis = true, .wrap = false, .fontSpec = &errFont },
                     Modifier{});
            }
        });

        FontSpec stFont = Tok::font(Tk::kFontBase);
        stFont.size = Tok::number(Tk::kFontSizeXs);
        stFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
        stFont.lineHeight = 0.f;
        stFont.tabularNums = true;
        Text(TextProps{ .content = statusText(rt, file), .color = statusToken(file.status), .maxLines = 1,
                        .wrap = false, .fontSpec = &stFont },
             Modifier{});
        if (fail) {
            ButtonProps retry;
            retry.label = rt->strRetry;
            retry.type = ButtonType::Text;
            retry.size = ControlSize::Sm;
            retry.disabled = rt->disabled;
            retry.onClick = [rt, id = file.id] { retryFile(rt, id); };
            Button(retry, Modifier{});
        }
        emitDelete(rt, file.id);
    });
}

// ---- 2. Picture 带缩略图的文件列表行 ----
void emitPictureRow(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file) {
    const bool fail = file.status == UploadStatus::Fail;
    const bool uploading = file.status == UploadStatus::Uploading;
    const bool success = file.status == UploadStatus::Success;
    const bool previewable = canPreviewFile(rt, file);

    auto rowBg = std::make_shared<UploadRowBgVisual>();
    rowBg->radius = Tok::number(Tk::kRadiusMd);
    rowBg->fail = fail;
    rowBg->disabled = rt->disabled;

    Semantics rowSem;
    rowSem.role = Role::ListItem;
    rowSem.label = displayNameOf(file);
    rowSem.disabled = rt->disabled;
    rowSem.focusable = !rt->disabled;
    if (!rt->disabled && previewable) rowSem.invoke = [rt, file] { previewFile(rt, file); };

    EmitSpec row;
    row.kind = ComponentKind::Upload;
    row.layout = LayoutKind::Row;
    row.visual = rowBg;
    row.draw = drawUploadRowBg;
    row.interactionPaint = rt->disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    row.focusable = !rt->disabled;
    row.hitTestable = !rt->disabled;
    row.semantics = &rowSem;
    row.onEvent = makeRowKeyHandler(rt, file, previewable);

    Modifier rm = Modifier{}.fixedHeight(kPictureRowHeight)
                      .padding(Edges{ 10.f, 0.f, 8.f, 0.f })
                      .gapSize(12.f).alignItems(Align::Center);
    Emit(row, std::move(rm), [&] {
        EmitSpec thumbSpec;
        thumbSpec.kind = ComponentKind::Upload;
        thumbSpec.layout = LayoutKind::Stack;
        if (previewable && !rt->disabled) {
            thumbSpec.onEvent = makeClickHandler([rt, file] { previewFile(rt, file); });
        }
        Modifier tm = Modifier{}.fixedWidth(kPictureThumbSize).fixedHeight(kPictureThumbSize)
                          .radius(Tok::number(Tk::kRadiusSm))
                          .background(Tok::color(fail ? Tk::kColorDangerSubtle : Tk::kColorBgPage))
                          .border(Tok::color(Tk::kColorBorderLighter));
        if (previewable && !rt->disabled) tm.cursorShape(CursorShape::Hand);
        Emit(thumbSpec, std::move(tm), [&] {
            if (canDisplayImage(file)) {
                ImageProps ip;
                ip.src = file.path;
                ip.fit = ImageFit::Cover;
                ip.alt = file.name;
                Image(ip, Modifier{}.fixedWidth(kPictureThumbSize).fixedHeight(kPictureThumbSize)
                              .radius(Tok::number(Tk::kRadiusSm)));
            } else {
                Column(Modifier{}.fixedWidth(kPictureThumbSize).fixedHeight(kPictureThumbSize)
                           .alignItems(Align::Center).justifyContent(Justify::Center),
                       [&] {
                           Icon(IconProps{ .icon = Tk::kIconInfo, .size = 22.f,
                                           .color = fileIconColor(file.name, file.status),
                                           .name = iconForName(file.name) },
                                Modifier{});
                       });
            }
        });

        Column(Modifier{}.growWeight(1.f).gapSize(4.f).justifyContent(Justify::Center), [&] {
            Row(Modifier{}.gapSize(8.f).alignItems(Align::Center), [&] {
                emitClickableFileName(rt, file, previewable);
                if (file.size > 0.0) {
                    FontSpec sizeFont = Tok::font(Tk::kFontBase);
                    sizeFont.size = Tok::number(Tk::kFontSizeXs);
                    sizeFont.lineHeight = 0.f;
                    sizeFont.tabularNums = true;
                    Text(TextProps{ .content = formatSize(file.size), .color = Tk::kColorTextPlaceholder,
                                    .maxLines = 1, .wrap = false, .fontSpec = &sizeFont },
                         Modifier{});
                }
            });
            if (uploading) {
                emitProgress(file);
            } else if (fail && !file.error.empty()) {
                FontSpec errFont = Tok::font(Tk::kFontBase);
                errFont.size = Tok::number(Tk::kFontSizeXs);
                errFont.lineHeight = 0.f;
                Text(TextProps{ .content = file.error, .color = Tk::kColorDanger, .maxLines = 1,
                                .ellipsis = true, .wrap = false, .fontSpec = &errFont },
                     Modifier{});
            } else {
                FontSpec stFont = Tok::font(Tk::kFontBase);
                stFont.size = Tok::number(Tk::kFontSizeXs);
                stFont.lineHeight = 0.f;
                Text(TextProps{ .content = statusText(rt, file), .color = statusToken(file.status), .maxLines = 1,
                                .wrap = false, .fontSpec = &stFont },
                     Modifier{});
            }
        });

        if (uploading) {
            FontSpec pctFont = Tok::font(Tk::kFontBase);
            pctFont.size = Tok::number(Tk::kFontSizeXs);
            pctFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
            pctFont.lineHeight = 0.f;
            pctFont.tabularNums = true;
            Text(TextProps{ .content = statusText(rt, file), .color = Tk::kColorPrimary, .maxLines = 1,
                            .wrap = false, .fontSpec = &pctFont },
                 Modifier{});
        } else if (success) {
            Icon(IconProps{ .icon = Tk::kIconInfo, .size = 16.f, .color = Tk::kColorSuccess,
                            .name = L"check-circle" },
                 Modifier{});
        } else if (fail) {
            ButtonProps retry;
            retry.label = rt->strRetry;
            retry.type = ButtonType::Text;
            retry.size = ControlSize::Sm;
            retry.disabled = rt->disabled;
            retry.onClick = [rt, id = file.id] { retryFile(rt, id); };
            Button(retry, Modifier{});
        }
        emitDelete(rt, file.id);
    });
}

// ---- 3. PictureCard 照片墙卡片 ----
enum class CardActionKind : uint8_t { None, Preview, Retry, Delete };

struct PictureCardOverlayVisual : VisualBase {
    float radius = 6.f;
    bool success = false;
    bool fail = false;
    bool disabled = false;
    int actionCount = 0;
    CardActionKind actions[3] = {};
    int hotAction = -1;
};

Rect cardActionRect(const Rect& bounds, int index, int count) {
    const float totalW = static_cast<float>(count) * kCardActionSize +
                         static_cast<float>(std::max(0, count - 1)) * kCardActionGap;
    const float startX = bounds.x + (bounds.w - totalW) * 0.5f;
    const float y = bounds.y + (bounds.h - kCardActionSize) * 0.5f;
    return Rect{ startX + static_cast<float>(index) * (kCardActionSize + kCardActionGap), y,
                 kCardActionSize, kCardActionSize };
}

int hitCardAction(const Rect& bounds, int count, Point windowPos) {
    for (int i = 0; i < count; ++i) {
        if (cardActionRect(bounds, i, count).contains(windowPos)) return i;
    }
    return -1;
}

const wchar_t* cardActionIcon(CardActionKind kind) {
    switch (kind) {
        case CardActionKind::Preview: return L"zoom-in";
        case CardActionKind::Retry: return L"refresh";
        case CardActionKind::Delete: return L"trash";
        default: return L"";
    }
}

void drawPictureCardOverlay(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PictureCardOverlayVisual*>(raw);
    const float h = v.actionCount > 0 ? v.hoverT : 0.f;

    if (h > 0.01f && v.actionCount > 0) {
        c.fillRoundRect(v.bounds, v.radius, Color(0xFF0F172Au).withAlpha(0.56f * h));
        for (int i = 0; i < v.actionCount; ++i) {
            const Rect btn = cardActionRect(v.bounds, i, v.actionCount);
            const bool hot = v.hotAction == i;
            if (hot) {
                c.fillRoundRect(btn, btn.w * 0.5f, Color(0xFFFFFFFFu).withAlpha(0.24f * h));
            }
            const float iconSize = 16.f;
            const Rect iconRect{ btn.x + (btn.w - iconSize) * 0.5f, btn.y + (btn.h - iconSize) * 0.5f,
                                 iconSize, iconSize };
            c.drawSvg(SvgRef{ cardActionIcon(v.actions[i]) }, iconRect, Color(0xFFFFFFFFu).withAlpha(h));
        }
    }

    const float badgeAlpha = 1.f - h;
    if (badgeAlpha > 0.05f && (v.success || v.fail)) {
        const float badge = 18.f;
        const Rect badgeRect{ v.bounds.right() - badge - 5.f, v.bounds.y + 5.f, badge, badge };
        c.fillRoundRect(badgeRect, badge * 0.5f,
                        Tok::color(v.success ? Tk::kColorSuccess : Tk::kColorDanger).withAlpha(0.92f * badgeAlpha));
        const float iconSize = 11.f;
        const Rect iconRect{ badgeRect.x + (badge - iconSize) * 0.5f, badgeRect.y + (badge - iconSize) * 0.5f,
                             iconSize, iconSize };
        c.drawSvg(SvgRef{ v.success ? L"check" : L"close" }, iconRect, Color(0xFFFFFFFFu).withAlpha(badgeAlpha));
    }

    c.strokeRoundRect(v.bounds, v.radius,
                      Tok::color(v.fail ? Tk::kColorDanger : Tk::kColorBorderLight),
                      Tok::number(Tk::kBorderWidth));
}

void emitPictureCard(const std::shared_ptr<UploadRuntime>& rt, const UploadFile& file) {
    const float side = rt->cardSize;
    const float radius = Tok::number(Tk::kRadiusMd);
    const bool uploading = file.status == UploadStatus::Uploading;
    const bool fail = file.status == UploadStatus::Fail;
    const bool success = file.status == UploadStatus::Success;
    const bool previewable = canPreviewFile(rt, file);

    auto hotState = UseState<int>(-1);

    auto overlayVis = std::make_shared<PictureCardOverlayVisual>();
    overlayVis->radius = radius;
    overlayVis->success = success;
    overlayVis->fail = fail;
    overlayVis->disabled = rt->disabled;
    overlayVis->hotAction = hotState.get();
    if (!uploading) {
        if (previewable) overlayVis->actions[overlayVis->actionCount++] = CardActionKind::Preview;
        if (fail && !rt->disabled) overlayVis->actions[overlayVis->actionCount++] = CardActionKind::Retry;
        if (!rt->disabled) overlayVis->actions[overlayVis->actionCount++] = CardActionKind::Delete;
    } else if (!rt->disabled) {
        overlayVis->actions[overlayVis->actionCount++] = CardActionKind::Delete;
    }

    const int actionCount = overlayVis->actionCount;
    CardActionKind actions[3] = { overlayVis->actions[0], overlayVis->actions[1], overlayVis->actions[2] };

    EmitSpec card;
    card.kind = ComponentKind::Upload;
    card.layout = LayoutKind::Stack;
    Modifier cm = Modifier{}.fixedWidth(side).fixedHeight(side).radius(radius)
                      .background(Tok::color(Tk::kColorBgCard));
    Emit(card, std::move(cm), [&] {
        if (uploading) {
            Column(Modifier{}.fixedWidth(side).fixedHeight(side).radius(radius)
                       .background(Tok::color(Tk::kColorBgPage))
                       .alignItems(Align::Center).justifyContent(Justify::Center).gapSize(4.f),
                   [&] {
                       ProgressProps pp;
                       pp.percentage = std::clamp(file.progress, 0.f, 100.f);
                       pp.type = ProgressType::Circle;
                       pp.width = std::clamp(side * 0.56f, 44.f, 72.f);
                       pp.strokeWidth = 4.f;
                       pp.showText = true;
                       Progress(pp, Modifier{});
                   });
        } else if (canDisplayImage(file)) {
            ImageProps ip;
            ip.src = file.path;
            ip.fit = ImageFit::Cover;
            ip.alt = file.name;
            Image(ip, Modifier{}.fixedWidth(side).fixedHeight(side).radius(radius));
        } else {
            Column(Modifier{}.fixedWidth(side).fixedHeight(side).padding(8.f).radius(radius)
                       .background(Tok::color(fail ? Tk::kColorDangerSubtle : Tk::kColorBgPage))
                       .alignItems(Align::Center).justifyContent(Justify::Center).gapSize(6.f),
                   [&] {
                       Icon(IconProps{ .icon = Tk::kIconInfo, .size = 26.f,
                                       .color = fileIconColor(file.name, file.status),
                                       .name = iconForName(file.name) },
                            Modifier{});
                       FontSpec small = Tok::font(Tk::kFontBase);
                       small.size = Tok::number(Tk::kFontSizeXs);
                       small.lineHeight = 0.f;
                       Text(TextProps{ .content = file.name, .color = Tk::kColorTextSecondary, .maxLines = 1,
                                       .ellipsis = true, .wrap = false, .align = Align::Center, .fontSpec = &small },
                            Modifier{}.fixedWidth(std::max(24.f, side - 16.f)));
                   });
        }

        Semantics sem;
        sem.role = Role::ListItem;
        sem.label = displayNameOf(file);
        sem.disabled = rt->disabled;
        sem.focusable = !rt->disabled;
        if (!rt->disabled && previewable) sem.invoke = [rt, file] { previewFile(rt, file); };

        EmitSpec mask;
        mask.kind = ComponentKind::Upload;
        mask.layout = LayoutKind::Leaf;
        mask.visual = overlayVis;
        mask.draw = drawPictureCardOverlay;
        mask.interactionPaint = (actionCount > 0) ? InteractionPaintPolicy::Animated : InteractionPaintPolicy::None;
        mask.focusable = !rt->disabled;
        mask.hitTestable = true;
        mask.semantics = &sem;
        mask.onEvent = [rt, file, hotState, actionCount, actions](Event& e) -> bool {
            if (e.type == EventType::PointerMove) {
                if (rt->disabled) return false;
                const int hit = hitCardAction(e.bounds, actionCount, e.windowPos);
                if (hotState.peek() != hit) hotState.set(hit);
                window().setCursor(hit >= 0 ? CursorShape::Hand : CursorShape::Arrow);
                return false;
            }
            if (e.type == EventType::PointerLeave) {
                if (hotState.peek() != -1) hotState.set(-1);
                return false;
            }
            if (e.type == EventType::KeyDown && !rt->disabled) {
                if (e.vk == Key::kDelete || e.vk == Key::kBack) {
                    removeFile(rt, file.id);
                    e.stop();
                    return true;
                }
                if ((e.vk == Key::kEnter || e.vk == Key::kSpace) && canPreviewFile(rt, file)) {
                    previewFile(rt, file);
                    e.stop();
                    return true;
                }
                return false;
            }
            if (e.type == EventType::PointerDown && e.button == 0) {
                if (hitCardAction(e.bounds, actionCount, e.windowPos) >= 0) {
                    e.stop();
                    return true;
                }
                return false;
            }
            if (e.type == EventType::PointerUp && e.button == 0) {
                const int hit = hitCardAction(e.bounds, actionCount, e.windowPos);
                if (hit < 0) return false;
                switch (actions[hit]) {
                    case CardActionKind::Preview: previewFile(rt, file); break;
                    case CardActionKind::Retry: retryFile(rt, file.id); break;
                    case CardActionKind::Delete: removeFile(rt, file.id); break;
                    default: break;
                }
                e.stop();
                return true;
            }
            return false;
        };
        Emit(mask, Modifier{}.fixedWidth(side).fixedHeight(side));
    });
}

struct DropZoneVisual : VisualBase {
    bool blocked = false;
    bool invalid = false;
    float radius = 6.f;
    Color bg;
    Color bgHover;
    Color border;
    Color borderHover;
};

void drawDropZone(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const DropZoneVisual*>(raw);
    const float h = v.blocked ? 0.f : v.hoverT;
    const float a = v.blocked ? 0.f : v.activeT;
    c.fillRoundRect(v.bounds, v.radius, v.bg.mix(v.bgHover, h * 0.85f + a * 0.15f));
    const float bw = Tok::number(Tk::kBorderWidth) + 0.35f * h;
    const Color edge = v.invalid ? Tok::color(Tk::kColorDanger)
                                 : v.border.mix(v.borderHover, std::max(h, a));
    c.strokeRoundRectDashed(v.bounds, Corners(v.radius), edge, bw, 5.f, 4.f);
}

EventFn makeTriggerEvents(const std::shared_ptr<UploadRuntime>& rt, bool blocked) {
    return disabledGuard(blocked, [rt](Event& e) -> bool {
        if (e.type == EventType::KeyDown) {
            if (e.vk != Key::kEnter && e.vk != Key::kSpace) return false;
            if (!e.repeat) requestPick(rt);
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerDown) {
            if (e.button != 0) return false;
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp) {
            if (e.button != 0) return false;
            if (e.insideBounds()) requestPick(rt);
            e.stop();
            return true;
        }
        return false;
    });
}

void emitPictureCardAddTile(const std::shared_ptr<UploadRuntime>& rt) {
    const bool blocked = isTriggerBlocked(rt);
    const float side = rt->cardSize;
    auto visual = std::make_shared<DropZoneVisual>();
    visual->blocked = blocked;
    visual->invalid = rt->invalid;
    visual->radius = Tok::number(Tk::kRadiusMd);
    visual->bg = Tok::color(Tk::kColorBgPage);
    visual->bgHover = Tok::color(Tk::kColorPrimarySubtle);
    visual->border = Tok::color(blocked ? Tk::kColorBorderLight : Tk::kColorBorderBase);
    visual->borderHover = Tok::color(Tk::kColorPrimary);

    const std::wstring fallbackLabel = rt->directory ? rt->strSelectFolder : rt->pickText;
    const std::wstring label = rt->pickText.empty() ? fallbackLabel : rt->pickText;

    Semantics sem;
    sem.role = Role::Button;
    sem.label = label;
    sem.disabled = blocked;
    sem.focusable = !blocked;
    sem.mergeDescendants = true;
    if (!blocked) sem.invoke = [rt] { requestPick(rt); };

    EmitSpec tile;
    tile.kind = ComponentKind::Upload;
    tile.layout = LayoutKind::Column;
    tile.visual = visual;
    tile.draw = drawDropZone;
    tile.interactionPaint = blocked ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    tile.focusable = !blocked;
    tile.semantics = &sem;
    tile.onEvent = makeTriggerEvents(rt, blocked);

    Modifier tm = Modifier{}.fixedWidth(side).fixedHeight(side).padding(8.f)
                      .alignItems(Align::Center).justifyContent(Justify::Center).gapSize(6.f)
                      .radius(Tok::number(Tk::kRadiusMd));
    applyCursor(tm, blocked);
    Emit(tile, std::move(tm), [&] {
        Icon(IconProps{ .icon = Tk::kIconInfo, .size = 22.f,
                        .color = blocked ? Tk::kColorTextDisabled : Tk::kColorTextSecondary,
                        .name = rt->directory ? L"folder-plus" : L"plus" },
             Modifier{});
        FontSpec small = Tok::font(Tk::kFontBase);
        small.size = Tok::number(Tk::kFontSizeXs);
        small.lineHeight = 0.f;
        Text(TextProps{ .content = label,
                        .color = blocked ? Tk::kColorTextDisabled : Tk::kColorTextSecondary,
                        .maxLines = 1, .ellipsis = true, .wrap = false, .fontSpec = &small },
             Modifier{});
    });
}

void emitDropZone(const std::shared_ptr<UploadRuntime>& rt) {
    const bool blocked = isTriggerBlocked(rt);
    auto visual = std::make_shared<DropZoneVisual>();
    visual->blocked = blocked;
    visual->invalid = rt->invalid;
    visual->radius = Tok::number(Tk::kRadiusLg);
    visual->bg = Tok::color(Tk::kColorBgPage);
    visual->bgHover = Tok::color(Tk::kColorPrimarySubtle);
    visual->border = Tok::color(blocked ? Tk::kColorBorderLight : Tk::kColorBorderBase);
    visual->borderHover = Tok::color(Tk::kColorPrimary);

    Semantics zoneSem;
    zoneSem.role = Role::Button;
    zoneSem.label = rt->pickText.empty() ? rt->dragText : rt->pickText;
    zoneSem.hint = rt->accept;
    zoneSem.disabled = blocked;
    zoneSem.focusable = !blocked;
    zoneSem.mergeDescendants = true;
    if (!blocked) zoneSem.invoke = [rt] { requestPick(rt); };

    EmitSpec zone;
    zone.kind = ComponentKind::Upload;
    zone.layout = LayoutKind::Column;
    zone.visual = visual;
    zone.draw = drawDropZone;
    zone.interactionPaint = blocked ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    zone.focusable = !blocked;
    zone.semantics = &zoneSem;
    zone.onEvent = makeTriggerEvents(rt, blocked);

    Modifier zm = Modifier{}.fixedHeight(rt->dragHeight).padding(16.f, 12.f).alignItems(Align::Center)
                      .justifyContent(Justify::Center).gapSize(6.f)
                      .radius(Tok::number(Tk::kRadiusLg));
    applyCursor(zm, blocked);
    Emit(zone, std::move(zm), [&] {
        Column(Modifier{}.fixedWidth(38.f).fixedHeight(38.f).radius(19.f)
                   .background(Tok::color(blocked ? Tk::kColorBgHover : Tk::kColorPrimarySubtle))
                   .alignItems(Align::Center).justifyContent(Justify::Center),
               [&] {
                   Icon(IconProps{ .icon = Tk::kIconInfo, .size = 20.f,
                                   .color = blocked ? Tk::kColorTextDisabled : Tk::kColorPrimary,
                                   .name = rt->directory ? L"folder-plus" : L"cloud-upload" },
                        Modifier{});
               });
        FontSpec mainFont = Tok::font(Tk::kFontBase);
        mainFont.lineHeight = 0.f;
        FontSpec linkFont = mainFont;
        linkFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
        Row(Modifier{}.gapSize(4.f).alignItems(Align::Center), [&] {
            Text(TextProps{ .content = rt->dragText,
                            .color = blocked ? Tk::kColorTextDisabled : Tk::kColorTextSecondary,
                            .maxLines = 1, .wrap = false, .fontSpec = &mainFont },
                 Modifier{});
            Text(TextProps{ .content = rt->pickText,
                            .color = blocked ? Tk::kColorTextDisabled : Tk::kColorPrimary,
                            .maxLines = 1, .wrap = false, .fontSpec = &linkFont },
                 Modifier{});
        });
        const std::wstring hint = (rt->full && !rt->onExceed)
                                      ? rt->strLimitHint
                                      : (rt->directory ? rt->strDropDirHint : rt->accept);
        if (!hint.empty()) {
            FontSpec small = Tok::font(Tk::kFontBase);
            small.size = Tok::number(Tk::kFontSizeXs);
            small.lineHeight = 0.f;
            Text(TextProps{ .content = hint, .color = Tk::kColorTextPlaceholder, .maxLines = 1,
                            .wrap = false, .fontSpec = &small },
                 Modifier{});
        }
    });
}

void emitCustomTrigger(const std::shared_ptr<UploadRuntime>& rt, const Slot& triggerSlot) {
    const bool blocked = isTriggerBlocked(rt);
    Semantics sem;
    sem.role = Role::Button;
    sem.label = rt->pickText;
    sem.disabled = blocked;
    sem.focusable = !blocked;
    if (!blocked) sem.invoke = [rt] { requestPick(rt); };

    EmitSpec wrap;
    wrap.kind = ComponentKind::Upload;
    wrap.layout = LayoutKind::Stack;
    wrap.focusable = !blocked;
    wrap.capture = true;
    wrap.semantics = &sem;
    wrap.onEvent = makeTriggerEvents(rt, blocked);
    Modifier wm;
    applyCursor(wm, blocked);
    Emit(wrap, std::move(wm), triggerSlot);
}

void emitDefaultButtonTrigger(const std::shared_ptr<UploadRuntime>& rt) {
    ButtonProps pick;
    pick.label = rt->pickText;
    pick.type = ButtonType::Primary;
    pick.size = rt->size;
    pick.iconName = rt->directory ? L"folder-open" : L"upload";
    pick.disabled = isTriggerBlocked(rt);
    pick.onClick = [rt] { requestPick(rt); };
    Button(pick, Modifier{});
}

void emitTipSection(const std::shared_ptr<UploadRuntime>& rt, const Slot& tipSlot) {
    if (tipSlot) {
        tipSlot();
        return;
    }
    if (rt->tipText.empty()) return;
    FontSpec small = Tok::font(Tk::kFontBase);
    small.size = Tok::number(Tk::kFontSizeXs);
    small.lineHeight = 0.f;
    Text(TextProps{ .content = rt->tipText, .color = Tk::kColorTextPlaceholder, .maxLines = 2,
                    .wrap = true, .fontSpec = &small },
         Modifier{});
}

UploadController makeController(const std::shared_ptr<UploadRuntime>& rt) {
    std::weak_ptr<UploadRuntime> weak = rt;
    UploadController ctrl;
    ctrl.submit = [weak] {
        if (auto s = weak.lock()) submitReady(s);
    };
    ctrl.abort = [weak](std::wstring_view id) {
        if (auto s = weak.lock()) abortUpload(s, id);
    };
    ctrl.clearFiles = [weak] {
        if (auto s = weak.lock()) clearFiles(s, false, UploadStatus::Ready);
    };
    ctrl.clearByStatus = [weak](UploadStatus status) {
        if (auto s = weak.lock()) clearFiles(s, true, status);
    };
    ctrl.openPicker = [weak] {
        if (auto s = weak.lock()) requestPick(s);
    };
    ctrl.removeFile = [weak](const std::wstring& id) {
        if (auto s = weak.lock()) removeFile(s, id);
    };
    ctrl.addPaths = [weak](const std::vector<std::wstring>& paths) {
        if (auto s = weak.lock()) appendPaths(s, paths);
    };
    return ctrl;
}

uint64_t rowKey(const std::wstring& id, size_t index) {
    const uint64_t h = static_cast<uint64_t>(std::hash<std::wstring>{}(id));
    return id.empty() ? (index + 1u) : ((h ^ (index * 0x9e3779b97f4a7c15ULL)) + 1u);
}

}  // namespace

void Upload(const UploadProps& props, Modifier m) {
    auto rt = UseMemo<std::shared_ptr<UploadRuntime>>(0u, [] { return std::make_shared<UploadRuntime>(); });
    auto internalFiles = UseState<std::vector<UploadFile>>(std::vector<UploadFile>{});
    auto previewIndex = UseState<int>(-1);

    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();

    rt->internalFiles = internalFiles;
    rt->previewIndex = previewIndex;
    rt->controlled = props.files != nullptr;
    rt->files = props.files ? *props.files : internalFiles.get();
    rt->disabled = props.disabled || formStatus.disabled;
    rt->invalid = formStatus.invalid;
    rt->size = effectiveFormSize(props.size, formStatus);
    rt->limit = std::max(0, props.limit);
    rt->maxDirectoryFiles = props.maxDirectoryFiles;
    rt->listType = props.listType;
    rt->multiple = props.multiple;
    rt->useNativePicker = props.useNativePicker;
    rt->drag = props.drag;
    rt->showFileList = props.showFileList;
    rt->autoUpload = props.autoUpload;
    rt->directory = props.directory;
    rt->builtinPreview = props.builtinPreview;
    rt->maxFileSize = std::max(0.0, props.maxFileSize);
    rt->dragHeight = std::max(64.f, props.dragHeight);
    rt->cardSize = std::max(64.f, props.cardSize);
    rt->full = rt->limit > 0 && rt->files.size() >= static_cast<size_t>(rt->limit);

    rt->accept = std::wstring(props.accept);
    rt->pickText = std::wstring(props.pickText);
    rt->dragText = std::wstring(props.dragText);
    rt->tipText = std::wstring(props.tip);

    rt->strReady = loc.uploadReady;
    rt->strDone = loc.uploadDone;
    rt->strError = loc.uploadError;
    rt->strTypeError = loc.uploadTypeError;
    rt->strSizeError = loc.uploadSizeError;
    rt->strRejected = loc.uploadRejected;
    rt->strLimitHint = loc.uploadLimitHint;
    rt->strSelectFolder = loc.uploadSelectFolder;
    rt->strFilterLabel = loc.uploadFilterLabel;
    rt->strDropDirHint = loc.uploadDropDirHint;
    rt->strRetry = loc.retry;
    rt->strClose = loc.close;

    rt->onPick = props.onPickRequested;
    rt->onRemove = props.onRemove;
    rt->onRetry = props.onRetry;
    rt->onChange = props.onChange;
    rt->uploadHandler = props.uploadHandler;
    rt->beforeUpload = props.beforeUpload;
    rt->beforeRemove = props.beforeRemove;
    rt->onPreview = props.onPreview;
    rt->onExceed = props.onExceed;
    rt->onReject = props.onReject;
    rt->onProgress = props.onProgress;
    rt->onSuccess = props.onSuccess;
    rt->onError = props.onError;

    // 组合结束后异步通知控制器就绪，避免在组合期内写入外部 State 触发重入
    if (!rt->readySent && props.onReady) {
        rt->readySent = true;
        postDelayed(0.0, [onReady = props.onReady, ctrl = makeController(rt)] {
            if (onReady) onReady(ctrl);
        });
    }

    const bool isPictureCard = rt->listType == UploadListType::PictureCard;
    const bool allowDrop = rt->drag || isPictureCard || rt->directory || static_cast<bool>(props.triggerSlot);

    EmitSpec root;
    root.kind = ComponentKind::Upload;
    root.layout = LayoutKind::Column;
    root.onEvent = [rt, allowDrop](Event& e) -> bool {
        if (e.type != EventType::DropFiles || rt->disabled || !allowDrop) return false;
        std::vector<std::wstring> paths;
        paths.reserve(static_cast<size_t>(std::max(0, e.fileCount)));
        for (int i = 0; i < e.fileCount; ++i) paths.emplace_back(e.files[i]);
        appendPaths(rt, paths);
        e.stop();
        return true;
    };
    if ((m.set & kModGap) == 0) m.gapSize(Tok::number(Tk::kSpaceSm));
    if ((m.set & kModAlign) == 0) m.alignItems(Align::Stretch);

    Emit(root, std::move(m), [&] {
        if (isPictureCard && rt->showFileList) {
            Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).wrapItems(true).alignItems(Align::Start), [&] {
                for (size_t i = 0; i < rt->files.size(); ++i) {
                    const UploadFile& file = rt->files[i];
                    Key(rowKey(file.id, i), [&] {
                        if (props.fileSlot) props.fileSlot(file, i);
                        else emitPictureCard(rt, file);
                    });
                }
                if (!rt->full || rt->onExceed) {
                    if (props.triggerSlot) emitCustomTrigger(rt, props.triggerSlot);
                    else emitPictureCardAddTile(rt);
                }
            });
            if (props.extraSlot) {
                Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true),
                    props.extraSlot);
            }
            emitTipSection(rt, props.tipSlot);
            return;
        }

        if (props.triggerSlot) {
            Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
                emitCustomTrigger(rt, props.triggerSlot);
                if (props.extraSlot) props.extraSlot();
            });
        } else if (isPictureCard) {
            Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
                emitPictureCardAddTile(rt);
                if (props.extraSlot) props.extraSlot();
            });
        } else if (rt->drag) {
            emitDropZone(rt);
            if (props.extraSlot) {
                Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true),
                    props.extraSlot);
            }
        } else {
            Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
                emitDefaultButtonTrigger(rt);
                if (props.extraSlot) props.extraSlot();
            });
        }

        emitTipSection(rt, props.tipSlot);

        if (!rt->showFileList || rt->files.empty()) return;
        Column(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            for (size_t i = 0; i < rt->files.size(); ++i) {
                const UploadFile& file = rt->files[i];
                Key(rowKey(file.id, i), [&] {
                    if (props.fileSlot) props.fileSlot(file, i);
                    else if (rt->listType == UploadListType::Picture) emitPictureRow(rt, file);
                    else emitTextRow(rt, file);
                });
            }
        });
    });

    // 无条件调用 ImageViewer，保证 Hook Slot 顺序跨帧恒定
    const int openIdx = previewIndex.get();
    std::vector<std::wstring> urls;
    for (const UploadFile& item : rt->files) {
        if (canDisplayImage(item)) urls.push_back(item.path);
    }
    if (openIdx >= 0 && urls.empty()) {
        previewIndex.mutate() = -1;
    }
    ImageViewerProps vp;
    vp.urls = &urls;
    vp.initialIndex = urls.empty() || openIdx < 0 ? 0 : std::min(static_cast<size_t>(openIdx), urls.size() - 1);
    vp.open = openIdx >= 0 && rt->builtinPreview && !rt->onPreview && !urls.empty();
    vp.hideOnClickModal = true;
    vp.onClose = [previewIndex] { previewIndex.set(-1); };
    ImageViewer(vp);
}

}  // namespace el::ui
