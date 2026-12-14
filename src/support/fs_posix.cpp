// el::fs 的 POSIX 实现：opendir + lstat 枚举、挂载点扫描、XDG 常用位置。
// 不依赖 GTK/Qt/portal：清单与路径运算全部自己算，保证在没有任何桌面组件的机器上可用。
#include "el/fs/fs.h"

#include "utf.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace el::fs {
namespace {

std::string toUtf8(const std::wstring& wide) { return el::detail::wideToUtf8(wide); }
std::wstring toWide(const std::string& utf8) { return el::detail::utf8ToWide(utf8); }

// 环境变量给出的目录（XDG）：为空或不存在都不返回
std::wstring envDir(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && *value != 0 ? toWide(value) : std::wstring();
}

// 扫描一个父目录下的子目录（/media/$USER、/mnt 这类挂载点集合）；目录本身不存在就跳过
void collectSubdirs(const std::wstring& parent, std::vector<std::wstring>& out) {
    DIR* dir = opendir(toUtf8(parent).c_str());
    if (dir == nullptr) return;
    while (const dirent* entry = readdir(dir)) {
        const std::string name(entry->d_name);
        if (name == "." || name == "..") continue;
        const std::wstring full = parent + L"/" + toWide(name);
        struct stat st{};
        if (lstat(toUtf8(full).c_str(), &st) != 0) continue;
        if (!S_ISDIR(st.st_mode)) continue;
        out.push_back(full);
    }
    closedir(dir);
}

std::wstring userName() {
    const char* user = std::getenv("USER");
    return user != nullptr && *user != 0 ? toWide(user) : std::wstring();
}

}  // namespace

std::wstring normalize(const std::wstring& path) {
    if (path.empty()) return L".";
    const bool absolute = path.front() == L'/';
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
    for (wchar_t ch : path) {
        if (ch == L'/') flush();
        else cur.push_back(ch);
    }
    flush();
    std::wstring out = absolute ? L"/" : L"";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(L'/');
        out += parts[i];
    }
    return out.empty() ? L"." : out;
}

std::wstring parentOf(const std::wstring& path) {
    const std::wstring p = normalize(path);
    if (p == L"/" || p == L".") return p;
    const size_t cut = p.find_last_of(L'/');
    if (cut == std::wstring::npos) return L".";
    return cut == 0 ? std::wstring(L"/") : p.substr(0, cut);
}

bool samePath(const std::wstring& a, const std::wstring& b) { return normalize(a) == normalize(b); }

bool isDirectory(const std::wstring& path) {
    struct stat st{};
    if (stat(toUtf8(normalize(path)).c_str(), &st) != 0) return false;
    return S_ISDIR(st.st_mode);
}

bool exists(const std::wstring& path) {
    struct stat st{};
    return lstat(toUtf8(normalize(path)).c_str(), &st) == 0;
}

bool createDirectory(const std::wstring& path, std::wstring* error) {
    if (mkdir(toUtf8(normalize(path)).c_str(), 0755) == 0) return true;
    if (error) {
        if (errno == EEXIST) *error = L"同名文件或文件夹已存在";
        else if (errno == EACCES || errno == EPERM) *error = L"没有权限在此位置创建文件夹";
        else if (errno == ENOENT) *error = L"父目录不存在";
        else *error = L"无法创建文件夹：" + toWide(std::strerror(errno));
    }
    return false;
}

std::optional<std::vector<DirEntry>> listDir(const std::wstring& path, std::wstring* error) {
    const std::string narrow = toUtf8(normalize(path));
    DIR* dir = opendir(narrow.c_str());
    if (dir == nullptr) {
        if (error) *error = L"无法打开目录：" + toWide(std::strerror(errno));
        return std::nullopt;
    }
    std::vector<DirEntry> out;
    while (const dirent* entry = readdir(dir)) {
        const std::string name(entry->d_name);
        if (name == "." || name == "..") continue;
        DirEntry item;
        item.name = toWide(name);
        item.hidden = name.front() == '.';

        // 只信 lstat：d_type 在部分 NFS/FUSE 上不可靠，且这里还要拿大小与时间
        struct stat st{};
        const std::string full = narrow + "/" + name;
        if (lstat(full.c_str(), &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) item.kind = EntryKind::Symlink;
        else if (S_ISDIR(st.st_mode)) item.kind = EntryKind::Directory;
        else if (S_ISREG(st.st_mode)) item.kind = EntryKind::File;
        else item.kind = EntryKind::Other;
        if (item.kind == EntryKind::File) item.size = static_cast<uint64_t>(st.st_size);
        item.mtime = static_cast<int64_t>(st.st_mtime);
        out.push_back(std::move(item));
    }
    closedir(dir);
    return out;
}

std::vector<VolumeInfo> listVolumes() {
    std::vector<VolumeInfo> out;
    out.push_back(VolumeInfo{ L"/", L"/" });
    std::vector<std::wstring> mounts;
    const std::wstring user = userName();
    if (!user.empty()) {
        collectSubdirs(L"/media/" + user, mounts);
        collectSubdirs(L"/run/media/" + user, mounts);
    }
    collectSubdirs(L"/mnt", mounts);
    for (auto& mount : mounts) out.push_back(VolumeInfo{ mount, mount });
    return out;
}

std::wstring homeDir() {
    const std::wstring home = envDir("HOME");
    return home.empty() ? std::wstring(L"/") : home;
}

std::vector<QuickPlace> listQuickPlaces() {
    std::vector<QuickPlace> out;
    const std::wstring home = normalize(homeDir());
    if (isDirectory(home)) out.push_back(QuickPlace{ L"主目录", home, L"home" });
    struct Entry {
        const char* xdg;
        const wchar_t* fallback;
        const wchar_t* label;
        const wchar_t* icon;
    };
    const Entry wanted[] = {
        { "XDG_DESKTOP_DIR", L"Desktop", L"桌面", L"monitor" },
        { "XDG_DOCUMENTS_DIR", L"Documents", L"文档", L"file-text" },
        { "XDG_PICTURES_DIR", L"Pictures", L"图片", L"image" },
        { "XDG_DOWNLOAD_DIR", L"Downloads", L"下载", L"download" },
    };
    for (const Entry& entry : wanted) {
        std::wstring dir = envDir(entry.xdg);
        if (dir.empty()) dir = home + L"/" + entry.fallback;
        dir = normalize(dir);
        if (!isDirectory(dir)) continue;
        if (samePath(dir, home)) continue;
        out.push_back(QuickPlace{ entry.label, std::move(dir), entry.icon });
    }
    return out;
}

std::vector<std::wstring> quickPlaces() {
    std::vector<std::wstring> out;
    for (QuickPlace& place : listQuickPlaces()) out.push_back(std::move(place.path));
    return out;
}

namespace {

std::wstring errStr(const wchar_t* prefix) {
    return std::wstring(prefix) + L"：" + toWide(std::strerror(errno));
}

bool isIgnoredDir(const std::wstring& name, const std::vector<std::wstring>& ignores) {
    return std::find(ignores.begin(), ignores.end(), name) != ignores.end();
}

std::wstring joinPosix(const std::wstring& base, const std::wstring& name) {
    if (base.empty() || base == L"/") return L"/" + name;
    return base + (base.back() == L'/' ? L"" : L"/") + name;
}

bool writeFdAll(int fd, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        const ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

}  // namespace

bool createDirectories(const std::wstring& path, std::wstring* error) {
    const std::wstring norm = normalize(path);
    if (norm.empty() || norm == L"/" || isDirectory(norm)) return true;
    const std::wstring parent = parentOf(norm);
    if (!parent.empty() && parent != norm && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    if (mkdir(toUtf8(norm).c_str(), 0755) == 0) return true;
    if (errno == EEXIST && isDirectory(norm)) return true;
    if (error) *error = errStr(L"创建目录失败");
    return false;
}

bool readFileBytes(const std::wstring& path, size_t maxBytes, std::string& outBytes, std::wstring* error) {
    outBytes.clear();
    const int fd = open(toUtf8(normalize(path)).c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (error) *error = errStr(L"打开文件失败");
        return false;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0) {
        if (error) *error = errStr(L"读取文件属性失败");
        close(fd);
        return false;
    }
    if (st.st_size < 0 || static_cast<uint64_t>(st.st_size) > maxBytes) {
        if (error) *error = L"文件大小超出读取上限";
        close(fd);
        return false;
    }
    const size_t total = static_cast<size_t>(st.st_size);
    outBytes.resize(total);
    size_t off = 0;
    while (off < total) {
        const ssize_t n = read(fd, outBytes.data() + off, total - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (error) *error = errStr(L"读取文件失败");
            outBytes.clear();
            close(fd);
            return false;
        }
        if (n == 0) break;
        off += static_cast<size_t>(n);
    }
    outBytes.resize(off);
    close(fd);
    return true;
}

bool writeFileAtomic(const std::wstring& path, std::string_view bytes, std::wstring* error) {
    const std::wstring target = normalize(path);
    const std::wstring parent = parentOf(target);
    if (!parent.empty() && parent != L"." && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    static std::atomic<uint64_t> seq{ 0 };
    const std::wstring tmpPath =
        target + L".el_tmp_" + std::to_wstring(getpid()) + L"_" + std::to_wstring(++seq);
    const std::string tmpUtf8 = toUtf8(tmpPath);
    const std::string targetUtf8 = toUtf8(target);
    struct stat st{};
    const bool hadExisting = (stat(targetUtf8.c_str(), &st) == 0);
    const mode_t mode = hadExisting ? (st.st_mode & 07777) : 0644;
    const int fd = open(tmpUtf8.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) {
        if (error) *error = errStr(L"创建临时文件失败");
        return false;
    }
    if (hadExisting) fchmod(fd, mode);
    if (!writeFdAll(fd, bytes.data(), bytes.size())) {
        if (error) *error = errStr(L"写入临时文件失败");
        close(fd);
        unlink(tmpUtf8.c_str());
        return false;
    }
    fsync(fd);
    close(fd);
    if (rename(tmpUtf8.c_str(), targetUtf8.c_str()) != 0) {
        if (error) *error = errStr(L"原子替换文件失败");
        unlink(tmpUtf8.c_str());
        return false;
    }
    // 刷盘父目录元数据，确保断电后目录项原子替换不回滚
    if (!parent.empty()) {
        const int dirFd = open(toUtf8(parent).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dirFd >= 0) {
            fsync(dirFd);
            close(dirFd);
        }
    }
    return true;
}

bool copyFile(const std::wstring& src, const std::wstring& dst, bool overwrite, std::wstring* error) {
    const std::wstring target = normalize(dst);
    if (!overwrite && exists(target)) {
        if (error) *error = L"目标文件已存在";
        return false;
    }
    const std::wstring parent = parentOf(target);
    if (!parent.empty() && parent != L"." && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    const int inFd = open(toUtf8(normalize(src)).c_str(), O_RDONLY | O_CLOEXEC);
    if (inFd < 0) {
        if (error) *error = errStr(L"打开源文件失败");
        return false;
    }
    struct stat st{};
    if (fstat(inFd, &st) != 0) st.st_mode = 0644;
    const int outFd = open(toUtf8(target).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st.st_mode & 0777);
    if (outFd < 0) {
        if (error) *error = errStr(L"创建目标文件失败");
        close(inFd);
        return false;
    }
    char buf[65536];
    while (true) {
        const ssize_t n = read(inFd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            if (error) *error = errStr(L"读取源文件失败");
            close(inFd);
            close(outFd);
            return false;
        }
        if (n == 0) break;
        if (!writeFdAll(outFd, buf, static_cast<size_t>(n))) {
            if (error) *error = errStr(L"写入目标文件失败");
            close(inFd);
            close(outFd);
            return false;
        }
    }
    close(inFd);
    close(outFd);
    return true;
}

bool movePath(const std::wstring& src, const std::wstring& dst, std::wstring* error) {
    const std::wstring s = normalize(src);
    const std::wstring d = normalize(dst);
    const std::wstring parent = parentOf(d);
    if (!parent.empty() && parent != L"." && !isDirectory(parent)) {
        if (!createDirectories(parent, error)) return false;
    }
    if (rename(toUtf8(s).c_str(), toUtf8(d).c_str()) == 0) return true;
    if (errno == EXDEV && !isDirectory(s)) {
        if (!copyFile(s, d, true, error)) return false;
        return removeFile(s, error);
    }
    if (error) *error = errStr(L"移动路径失败");
    return false;
}

bool removeFile(const std::wstring& path, std::wstring* error) {
    if (unlink(toUtf8(normalize(path)).c_str()) == 0 || errno == ENOENT) return true;
    if (error) *error = errStr(L"删除文件失败");
    return false;
}

bool removeDirRecursive(const std::wstring& path, std::wstring* error) {
    const std::wstring norm = normalize(path);
    struct stat st{};
    if (lstat(toUtf8(norm).c_str(), &st) != 0) {
        if (errno == ENOENT) return true;
        if (error) *error = errStr(L"访问路径失败");
        return false;
    }
    if (!S_ISDIR(st.st_mode)) return removeFile(norm, error);
    const auto entries = listDir(norm, error);
    if (!entries.has_value()) return false;
    for (const auto& e : *entries) {
        const std::wstring child = joinPosix(norm, e.name);
        if (e.kind == EntryKind::Directory) {
            if (!removeDirRecursive(child, error)) return false;
        } else {
            if (!removeFile(child, error)) return false;
        }
    }
    if (rmdir(toUtf8(norm).c_str()) != 0) {
        if (error) *error = errStr(L"删除目录失败");
        return false;
    }
    return true;
}

bool moveToTrash(const std::wstring& path, std::wstring* error) {
    const std::wstring src = normalize(path);
    if (!exists(src)) return true;
    std::wstring dataHome = envDir("XDG_DATA_HOME");
    if (dataHome.empty()) dataHome = joinPosix(homeDir(), L".local/share");
    const std::wstring trashFiles = joinPosix(dataHome, L"Trash/files");
    const std::wstring trashInfo = joinPosix(dataHome, L"Trash/info");
    if (!createDirectories(trashFiles, error) || !createDirectories(trashInfo, error)) return false;

    const size_t slash = src.find_last_of(L'/');
    const std::wstring base = (slash == std::wstring::npos) ? src : src.substr(slash + 1);
    std::wstring trashName = base;
    for (int i = 1; exists(joinPosix(trashFiles, trashName)); ++i) {
        trashName = base + L"." + std::to_wstring(i);
    }

    std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    char dateBuf[32];
    std::snprintf(dateBuf, sizeof(dateBuf), "%04d-%02d-%02dT%02d:%02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    const std::string infoBody = "[Trash Info]\nPath=" + toUtf8(src) + "\nDeletionDate=" + dateBuf + "\n";
    if (!writeFileAtomic(joinPosix(trashInfo, trashName + L".trashinfo"), infoBody, error)) return false;
    if (!movePath(src, joinPosix(trashFiles, trashName), error)) {
        removeFile(joinPosix(trashInfo, trashName + L".trashinfo"));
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
            const std::wstring full = joinPosix(cur.dir, e.name);
            WalkEntry we;
            we.path = full;
            we.name = e.name;
            we.kind = e.kind;
            we.size = e.size;
            we.mtime = e.mtime;
            we.hidden = e.hidden;
            we.depth = cur.depth;
            if (!visitor(we)) return true;
            if (e.kind == EntryKind::Directory && (opt.maxDepth < 0 || cur.depth < opt.maxDepth)) {
                stack.push_back(Frame{ full, cur.depth + 1 });
            }
        }
    }
    return true;
}

}  // namespace el::fs
