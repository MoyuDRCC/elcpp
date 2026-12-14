// el::fs 的 Windows 实现：FindFirstFileExW 枚举、盘符/卷标、已知文件夹、长路径与 UNC。
#include "el/fs/fs.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cwctype>

namespace el::fs {
namespace {

// 长路径：超过 MAX_PATH 的路径要显式加 \\?\ 前缀（UNC 走 \\?\UNC\ 形式）
std::wstring longPath(const std::wstring& path) {
    if (path.size() < 248 || path.compare(0, 4, L"\\\\?\\") == 0) return path;
    if (path.compare(0, 2, L"\\\\") == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

// 对外呈现不带前缀：返回给调用方与展示的路径保持普通形式
std::wstring stripLong(const std::wstring& path) {
    if (path.compare(0, 8, L"\\\\?\\UNC\\") == 0) return L"\\\\" + path.substr(8);
    if (path.compare(0, 4, L"\\\\?\\") == 0) return path.substr(4);
    return path;
}

int64_t fileTimeToUnix(const FILETIME& ft) {
    ULARGE_INTEGER v{};
    v.LowPart = ft.dwLowDateTime;
    v.HighPart = ft.dwHighDateTime;
    if (v.QuadPart == 0) return 0;
    constexpr uint64_t kEpochDiff = 116444736000000000ull;   // 1601-01-01 → 1970-01-01
    if (v.QuadPart < kEpochDiff) return 0;
    return static_cast<int64_t>((v.QuadPart - kEpochDiff) / 10000000ull);
}

// 已知文件夹：中文系统上"桌面""文档"在磁盘上是本地化名字，只能问系统要。
// 壳层 API 在 COM 单元里工作，而对话框可能早于任何图片加载（那时进程还没初始化过 COM）
std::wstring knownFolder(REFKNOWNFOLDERID id) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool ownsCom = SUCCEEDED(init);
    std::wstring result;
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw))) {
        result.assign(raw);
        CoTaskMemFree(raw);
    }
    if (ownsCom) CoUninitialize();
    return result;
}

}  // namespace

std::wstring normalize(const std::wstring& path) {
    if (path.empty()) return L".";
    std::wstring in = path;
    for (wchar_t& ch : in) {
        if (ch == L'/') ch = L'\\';
    }
    const bool unc = in.compare(0, 2, L"\\\\") == 0;
    std::vector<std::wstring> parts;
    std::wstring cur;
    auto flush = [&] {
        if (cur.empty() || cur == L".") {
            cur.clear();
            return;
        }
        if (cur == L".." && !parts.empty() && parts.back() != L"..") {
            parts.pop_back();
            cur.clear();
            return;
        }
        parts.push_back(cur);
        cur.clear();
    };
    for (wchar_t ch : in) {
        if (ch == L'\\') flush();
        else cur.push_back(ch);
    }
    flush();
    std::wstring out = unc ? L"\\\\" : L"";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(L'\\');
        out += parts[i];
    }
    if (out.empty()) return L".";
    // 盘符根补回反斜杠（例如 "C:" 规范化为 "C:\\"）
    if (!unc && out.size() == 2 && out[1] == L':') out.push_back(L'\\');
    return stripLong(out);
}

std::wstring parentOf(const std::wstring& path) {
    const std::wstring p = normalize(path);
    if (p == L"." || p.size() <= 3) return p;   // 盘符根 / "C:\" 到顶
    if (p.compare(0, 2, L"\\\\") == 0) {
        // \\server\share 的父级不是可列目录：到顶即自身
        const size_t first = p.find(L'\\', 2);
        if (first == std::wstring::npos) return p;
        if (p.find(L'\\', first + 1) == std::wstring::npos) return p;
    }
    const size_t cut = p.find_last_of(L'\\');
    if (cut == std::wstring::npos) return p;
    std::wstring out = p.substr(0, cut);
    if (out.size() == 2 && out[1] == L':') out.push_back(L'\\');
    return out.empty() ? p : out;
}

bool samePath(const std::wstring& a, const std::wstring& b) {
    const std::wstring x = normalize(a);
    const std::wstring y = normalize(b);
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); ++i) {
        if (std::towlower(x[i]) != std::towlower(y[i])) return false;
    }
    return true;
}

bool isDirectory(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(longPath(normalize(path)).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool exists(const std::wstring& path) {
    return GetFileAttributesW(longPath(normalize(path)).c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool createDirectory(const std::wstring& path, std::wstring* error) {
    if (CreateDirectoryW(longPath(normalize(path)).c_str(), nullptr) != FALSE) return true;
    if (error) {
        const DWORD err = GetLastError();
        if (err == ERROR_ALREADY_EXISTS) *error = L"同名文件或文件夹已存在";
        else if (err == ERROR_ACCESS_DENIED) *error = L"没有权限在此位置创建文件夹";
        else if (err == ERROR_PATH_NOT_FOUND) *error = L"父目录不存在";
        else if (err == ERROR_INVALID_NAME) *error = L"文件夹名称包含非法字符";
        else *error = L"无法创建文件夹（错误码 " + std::to_wstring(err) + L"）";
    }
    return false;
}

std::optional<std::vector<DirEntry>> listDir(const std::wstring& path, std::wstring* error) {
    std::vector<DirEntry> out;
    std::wstring pattern = longPath(normalize(path));
    if (!pattern.empty() && pattern.back() != L'\\') pattern.push_back(L'\\');
    pattern += L'*';

    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                                   FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        if (error) {
            const DWORD err = GetLastError();
            if (err == ERROR_ACCESS_DENIED) *error = L"没有权限访问此目录";
            else if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) *error = L"目录不存在或已被移除";
            else if (err == ERROR_NOT_READY) *error = L"设备未就绪";
            else *error = L"无法读取目录（错误码 " + std::to_wstring(err) + L"）";
        }
        return std::nullopt;
    }
    do {
        const std::wstring name = data.cFileName;
        if (name == L"." || name == L"..") continue;
        DirEntry entry;
        entry.name = name;
        entry.mtime = fileTimeToUnix(data.ftLastWriteTime);
        entry.hidden = (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) entry.kind = EntryKind::Symlink;
        else if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) entry.kind = EntryKind::Directory;
        else entry.kind = EntryKind::File;
        if (entry.kind == EntryKind::File) {
            entry.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        }
        out.push_back(std::move(entry));
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return out;
}

std::vector<VolumeInfo> listVolumes() {
    std::vector<VolumeInfo> out;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        std::wstring root{ static_cast<wchar_t>(L'A' + i), L':' };
        root.push_back(L'\\');
        const UINT type = GetDriveTypeW(root.c_str());
        if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
        wchar_t label[MAX_PATH]{};
        // 卷标只问本地盘：断开的网络驱动器上 GetVolumeInformationW 要等超时（几秒），
        // 而这一步在 UI 线程上做（对话框打开前枚举位置栏）——宁可只显示盘符
        if (type != DRIVE_REMOTE &&
            !GetVolumeInformationW(root.c_str(), label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0)) {
            label[0] = 0;
        }
        VolumeInfo info;
        info.path = root;
        info.label = label[0] != 0 ? std::wstring(label) + L" (" + root.substr(0, 2) + L")" : root.substr(0, 2);
        out.push_back(std::move(info));
    }
    return out;
}

std::wstring homeDir() {
    std::wstring profile = knownFolder(FOLDERID_Profile);
    if (!profile.empty()) return profile;
    wchar_t buffer[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buffer, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::wstring(buffer, n) : std::wstring();
}

std::vector<QuickPlace> listQuickPlaces() {
    struct Entry {
        const KNOWNFOLDERID* id;
        const wchar_t* label;
        const wchar_t* icon;
    };
    const Entry wanted[] = {
        { &FOLDERID_Desktop, L"桌面", L"monitor" },
        { &FOLDERID_Documents, L"文档", L"file-text" },
        { &FOLDERID_Pictures, L"图片", L"image" },
        { &FOLDERID_Downloads, L"下载", L"download" },
    };
    std::vector<QuickPlace> out;
    const std::wstring home = homeDir();
    if (!home.empty() && isDirectory(home)) {
        out.push_back(QuickPlace{ L"主目录", normalize(home), L"home" });
    }
    for (const Entry& entry : wanted) {
        const std::wstring dir = knownFolder(*entry.id);
        if (dir.empty() || !isDirectory(dir)) continue;
        if (samePath(dir, home)) continue;
        out.push_back(QuickPlace{ entry.label, normalize(dir), entry.icon });
    }
    return out;
}

std::vector<std::wstring> quickPlaces() {
    std::vector<std::wstring> out;
    for (QuickPlace& place : listQuickPlaces()) out.push_back(std::move(place.path));
    return out;
}

namespace {

std::wstring formatWinErr(const wchar_t* prefix, DWORD err) {
    return std::wstring(prefix) + L"（错误码 " + std::to_wstring(err) + L"）";
}

bool isIgnoredDir(const std::wstring& name, const std::vector<std::wstring>& ignores) {
    for (const auto& ig : ignores) {
        if (name.size() == ig.size()) {
            bool eq = true;
            for (size_t i = 0; i < name.size(); ++i) {
                if (std::towlower(name[i]) != std::towlower(ig[i])) {
                    eq = false;
                    break;
                }
            }
            if (eq) return true;
        }
    }
    return false;
}

}  // namespace

bool createDirectories(const std::wstring& path, std::wstring* error) {
    const std::wstring norm = normalize(path);
    if (norm.empty() || isDirectory(norm)) return true;
    const std::wstring parent = parentOf(norm);
    if (!parent.empty() && !samePath(parent, norm) && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    if (CreateDirectoryW(longPath(norm).c_str(), nullptr) != FALSE) return true;
    const DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS && isDirectory(norm)) return true;
    if (error) *error = formatWinErr(L"创建目录失败", err);
    return false;
}

bool readFileBytes(const std::wstring& path, size_t maxBytes, std::string& outBytes, std::wstring* error) {
    outBytes.clear();
    const HANDLE h = CreateFileW(longPath(normalize(path)).c_str(), GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (error) *error = formatWinErr(L"打开文件失败", GetLastError());
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size)) {
        if (error) *error = formatWinErr(L"获取文件大小失败", GetLastError());
        CloseHandle(h);
        return false;
    }
    if (size.QuadPart < 0 || static_cast<uint64_t>(size.QuadPart) > maxBytes) {
        if (error) *error = L"文件大小超出读取上限";
        CloseHandle(h);
        return false;
    }
    const size_t total = static_cast<size_t>(size.QuadPart);
    outBytes.resize(total);
    size_t offset = 0;
    while (offset < total) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(total - offset, 1u << 20));
        DWORD readBytes = 0;
        if (!ReadFile(h, outBytes.data() + offset, chunk, &readBytes, nullptr)) {
            if (error) *error = formatWinErr(L"读取文件失败", GetLastError());
            outBytes.clear();
            CloseHandle(h);
            return false;
        }
        if (readBytes == 0) break;
        offset += readBytes;
    }
    outBytes.resize(offset);
    CloseHandle(h);
    return true;
}

bool writeFileAtomic(const std::wstring& path, std::string_view bytes, std::wstring* error) {
    const std::wstring target = normalize(path);
    const std::wstring parent = parentOf(target);
    if (!parent.empty() && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    static std::atomic<uint64_t> seq{ 0 };
    const std::wstring tmpPath =
        target + L".el_tmp_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(++seq);
    const HANDLE h = CreateFileW(longPath(tmpPath).c_str(), GENERIC_WRITE, 0, nullptr,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (error) *error = formatWinErr(L"创建临时文件失败", GetLastError());
        return false;
    }
    size_t offset = 0;
    while (offset < bytes.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - offset, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(h, bytes.data() + offset, chunk, &written, nullptr)) {
            if (error) *error = formatWinErr(L"写入临时文件失败", GetLastError());
            CloseHandle(h);
            DeleteFileW(longPath(tmpPath).c_str());
            return false;
        }
        offset += written;
    }
    FlushFileBuffers(h);
    CloseHandle(h);
    const std::wstring lpTmp = longPath(tmpPath);
    const std::wstring lpTarget = longPath(target);
    // 目标文件已存在时优先使用 ReplaceFileW 原子替换并保留原 ACL / 属性，不存在时走 MoveFileExW
    if (GetFileAttributesW(lpTarget.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (ReplaceFileW(lpTarget.c_str(), lpTmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) {
            return true;
        }
    }
    if (!MoveFileExW(lpTmp.c_str(), lpTarget.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (error) *error = formatWinErr(L"原子替换文件失败", GetLastError());
        DeleteFileW(lpTmp.c_str());
        return false;
    }
    return true;
}

bool copyFile(const std::wstring& src, const std::wstring& dst, bool overwrite, std::wstring* error) {
    const std::wstring target = normalize(dst);
    const std::wstring parent = parentOf(target);
    if (!parent.empty() && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    if (!CopyFileW(longPath(normalize(src)).c_str(), longPath(target).c_str(), overwrite ? FALSE : TRUE)) {
        if (error) *error = formatWinErr(L"复制文件失败", GetLastError());
        return false;
    }
    return true;
}

bool movePath(const std::wstring& src, const std::wstring& dst, std::wstring* error) {
    const std::wstring target = normalize(dst);
    const std::wstring parent = parentOf(target);
    if (!parent.empty() && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    if (!MoveFileExW(longPath(normalize(src)).c_str(), longPath(target).c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        if (error) *error = formatWinErr(L"移动路径失败", GetLastError());
        return false;
    }
    return true;
}

bool removeFile(const std::wstring& path, std::wstring* error) {
    const std::wstring lp = longPath(normalize(path));
    if (DeleteFileW(lp.c_str()) != FALSE) return true;
    const DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return true;
    if (error) *error = formatWinErr(L"删除文件失败", err);
    return false;
}

bool removeDirRecursive(const std::wstring& path, std::wstring* error) {
    const std::wstring norm = normalize(path);
    const DWORD attr = GetFileAttributesW(longPath(norm).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return true;
    if ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0 || (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        if ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (RemoveDirectoryW(longPath(norm).c_str()) != FALSE) return true;
            if (error) *error = formatWinErr(L"移除符号链接目录失败", GetLastError());
            return false;
        }
        return removeFile(norm, error);
    }
    const auto entries = listDir(norm, error);
    if (!entries.has_value()) return false;
    for (const auto& e : *entries) {
        const std::wstring child = norm + (norm.back() == L'\\' ? L"" : L"\\") + e.name;
        if (e.kind == EntryKind::Directory) {
            if (!removeDirRecursive(child, error)) return false;
        } else if (e.kind == EntryKind::Symlink && isDirectory(child)) {
            if (RemoveDirectoryW(longPath(child).c_str()) == FALSE) {
                if (error) *error = formatWinErr(L"移除目录链接失败", GetLastError());
                return false;
            }
        } else {
            if (!removeFile(child, error)) return false;
        }
    }
    if (RemoveDirectoryW(longPath(norm).c_str()) == FALSE) {
        if (error) *error = formatWinErr(L"移除目录失败", GetLastError());
        return false;
    }
    return true;
}

bool moveToTrash(const std::wstring& path, std::wstring* error) {
    std::wstring norm = normalize(path);
    // SHFileOperationW 要求双 null 结尾，且不支持 \\?\ 长路径前缀
    norm.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = norm.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    const int rc = SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted) {
        if (error) *error = L"移入回收站失败（错误码 " + std::to_wstring(rc) + L"）";
        return false;
    }
    return true;
}

bool walkDir(const std::wstring& root, const WalkOptions& opt,
             const std::function<bool(const WalkEntry&)>& visitor, std::wstring* error) {
    const std::wstring normRoot = normalize(root);
    if (!isDirectory(normRoot)) {
        if (error) *error = L"根目录不存在或不是目录";
        return false;
    }
    struct Frame {
        std::wstring dir;
        int depth = 0;
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{ normRoot, 0 });
    while (!stack.empty()) {
        const Frame cur = std::move(stack.back());
        stack.pop_back();
        const auto entries = listDir(cur.dir, error);
        if (!entries.has_value()) return false;
        for (const auto& e : *entries) {
            if (!opt.includeHidden && e.hidden) continue;
            if (e.kind == EntryKind::Directory && isIgnoredDir(e.name, opt.ignoreDirNames)) continue;
            const std::wstring full = cur.dir + (cur.dir.back() == L'\\' ? L"" : L"\\") + e.name;
            WalkEntry we;
            we.path = full;
            we.name = e.name;
            we.kind = e.kind;
            we.size = e.size;
            we.mtime = e.mtime;
            we.hidden = e.hidden;
            we.depth = cur.depth;
            if (!visitor(we)) return true;
            // 不跟随目录符号链接以防循环
            if (e.kind == EntryKind::Directory && (opt.maxDepth < 0 || cur.depth < opt.maxDepth)) {
                stack.push_back(Frame{ full, cur.depth + 1 });
            }
        }
    }
    return true;
}

}  // namespace el::fs
