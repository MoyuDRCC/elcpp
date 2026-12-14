// 文件 / 目录选择对话框（06 §10）：Windows 与 Linux 共用同一份自绘实现。
// 扁平双栏结构：左侧满高位置栏（常用位置 + 此电脑）+ 右侧满高主画布（导航/面包屑/工具条 + 列头 + 虚拟列表 + 底部动作区）。
// 枚举在后台线程进行，结果通过互斥邮箱回到 UI 线程；界面状态集中在堆上 Session，跨帧稳定不依赖槽表。
#include "el/ui/file_dialog.h"

#include "el/core/animation.h"
#include "el/core/modal_window.h"
#include "el/core/theme.h"
#include "el/fs/fs.h"
#include "el/widgets/button.h"
#include "el/widgets/dropdown.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "el/widgets/virtual_list.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kSidebarW = 204.f;
constexpr float kHeaderH = 44.f;
constexpr float kColHeaderH = 30.f;
constexpr float kFooterH = 52.f;
constexpr float kRowH = 34.f;
constexpr float kRowGap = 2.f;
constexpr float kDateColW = 124.f;
constexpr float kSizeColW = 78.f;
constexpr float kColGap = 10.f;
constexpr float kListPadX = 6.f;
constexpr float kRowPadL = 10.f;
constexpr float kRowPadR = 14.f;   // 右侧预留滚动条通道，防止大小列被压住
constexpr float kCheckSlotW = 22.f;
constexpr double kListTimeout = 5.0;
constexpr int kFastSyncWaitMs = 16;             // 本地快目录单帧内同步就绪，切换路径零闪烁
constexpr double kLoadingIndicatorDelay = 0.18; // 仅耗时超过 180ms（如慢速网络盘）才浮层提示加载中

// 稳定的条件分支 Key，保证声明式槽表不串位（12 §2）
constexpr uint64_t kKeyPathInput = 1001;
constexpr uint64_t kKeyBreadcrumb = 1002;
constexpr uint64_t kKeyPathErr = 1003;
constexpr uint64_t kKeySearchBar = 2001;
constexpr uint64_t kKeyNewFolderBar = 2002;
constexpr uint64_t kKeyNewFolderErr = 2003;
constexpr uint64_t kKeyOverwriteBar = 3001;
constexpr uint64_t kKeySaveNameBar = 3002;
constexpr uint64_t kKeySaveErr = 3003;
constexpr uint64_t kKeyPlacesBase = 4000;
constexpr uint64_t kKeyVolumesBase = 5000;
constexpr uint64_t kKeyCrumbBase = 6000;

enum class SortField : uint8_t { Name, Mtime, Size };

struct Listing {
    uint32_t id = 0;
    std::vector<fs::DirEntry> entries;
    std::wstring error;
};

struct BreadcrumbSeg {
    std::wstring label;
    std::wstring path;
};

struct FileIconSpec {
    const wchar_t* name = L"file";
    TokenId color = Tk::kColorTextSecondary;
};

struct Session {
    FileDialogOptions options;

    std::wstring path;              // 当前目录（规范化绝对路径）
    std::wstring pathText;          // 路径编辑框文本
    bool pathEditing = false;
    bool pathInvalid = false;

    std::vector<std::wstring> history;
    size_t historyIndex = 0;

    std::vector<fs::DirEntry> entries;
    std::vector<size_t> rows;       // 过滤 + 搜索 + 排序后的展示顺序（下标指进 entries）
    std::vector<uint8_t> selected;  // 与 rows 等长
    size_t cursor = 0;
    size_t anchor = 0;
    float scroll = 0.f;

    SortField sortField = SortField::Name;
    bool sortAsc = true;
    bool showHidden = false;

    bool searchOpen = false;
    std::wstring searchQuery;

    bool newFolderOpen = false;
    std::wstring newFolderName;
    std::wstring newFolderError;
    std::wstring highlightAfterLoad;  // 新建目录后自动滚动并聚焦到它

    std::wstring saveName;
    std::wstring saveError;
    bool overwriteConfirming = false;
    std::wstring overwriteTarget;
    std::wstring overwriteLabel;

    size_t filterIndex = 0;
    std::vector<DropdownItem> filterItems;
    std::vector<std::wstring> filterExtensions;  // 与 filterItems 1:1 对应

    bool loading = false;
    bool hasLoadedOnce = false;
    double loadStart = 0.0;
    bool timedOut = false;
    std::wstring error;

    std::vector<fs::QuickPlace> places;
    std::vector<fs::VolumeInfo> volumes;

    NodeRef listRef{};
    bool started = false;
    bool focusRequested = false;
    bool keysReady = false;
    double lastClickSec = -1.0;
    size_t lastClickRow = 0;
    double lastTitleClickMs = -1000.0;

    std::atomic<bool> finished{ false };
    std::vector<std::wstring> result;

    std::mutex mutex;
    std::condition_variable cv;
    Listing pending;
    bool hasPending = false;
    uint32_t requestId = 0;         // 受 mutex 保护的最新请求序号，防止旧请求覆盖新结果
};

// ---------------- 基础工具函数 ----------------

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::wstring lowerOf(std::wstring text) {
    for (wchar_t& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
    return text;
}

std::wstring trimSpaces(std::wstring s) {
    while (!s.empty() && std::iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && std::iswspace(s.back())) s.pop_back();
    return s;
}

bool containsIgnoreCase(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty()) return true;
    if (needle.size() > hay.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && std::towlower(hay[i + k]) == std::towlower(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

std::wstring joinNormalized(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return fs::normalize(name);
    if (dir.back() == L'/' || dir.back() == L'\\') return fs::normalize(dir + name);
    return fs::normalize(dir + L"/" + name);
}

bool isDirLike(const fs::DirEntry& entry) {
    return entry.kind == fs::EntryKind::Directory || entry.kind == fs::EntryKind::Symlink;
}

bool hasInvalidNameChars(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L"..") return true;
    for (wchar_t ch : name) {
        if (ch == L'/' || ch == L'\\') return true;
#ifdef _WIN32
        if (ch < 32 || ch == L':' || ch == L'*' || ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' ||
            ch == L'|') {
            return true;
        }
#endif
    }
    return false;
}

// 扩展名列表（".png,.jpg" 或 "*.png;*.jpg" 或 "*.*"）匹配
bool matchesFilter(const std::wstring& name, const std::wstring& extensions) {
    if (extensions.empty()) return true;
    const size_t dot = name.find_last_of(L'.');
    const std::wstring suffix = dot == std::wstring::npos ? std::wstring() : lowerOf(name.substr(dot));
    std::wstring item;
    auto check = [&] {
        std::wstring pattern = trimSpaces(item);
        if (pattern.empty()) return false;
        if (pattern == L"*" || pattern == L"*.*") return true;
        while (!pattern.empty() && (pattern.front() == L'*' || pattern.front() == L' ')) pattern.erase(0, 1);
        if (pattern.empty()) return false;
        if (pattern.front() != L'.') pattern.insert(pattern.begin(), L'.');
        return !suffix.empty() && lowerOf(pattern) == suffix;
    };
    for (wchar_t ch : extensions) {
        if (ch == L',' || ch == L';') {
            if (check()) return true;
            item.clear();
        } else {
            item.push_back(ch);
        }
    }
    return check();
}

// 从过滤扩展名串提取首个具体扩展名（供 SaveFile 自动补后缀，如 ".png,.jpg" → ".png"）
std::wstring firstConcreteExtension(const std::wstring& extensions) {
    std::wstring item;
    auto extract = [&]() -> std::wstring {
        std::wstring p = trimSpaces(item);
        if (p.empty() || p == L"*" || p == L"*.*") return {};
        while (!p.empty() && (p.front() == L'*' || p.front() == L' ')) p.erase(0, 1);
        if (p.empty() || p == L".") return {};
        if (p.front() != L'.') p.insert(p.begin(), L'.');
        return p;
    };
    for (wchar_t ch : extensions) {
        if (ch == L',' || ch == L';') {
            std::wstring ext = extract();
            if (!ext.empty()) return ext;
            item.clear();
        } else {
            item.push_back(ch);
        }
    }
    return extract();
}

std::wstring formatSize(uint64_t bytes) {
    static const wchar_t* kUnits[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    int unit = 0;
    double value = static_cast<double>(bytes);
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    wchar_t buf[32];
    if (unit == 0) std::swprintf(buf, std::size(buf), L"%llu B", static_cast<unsigned long long>(bytes));
    else if (value >= 100.0) std::swprintf(buf, std::size(buf), L"%.0f %ls", value, kUnits[unit]);
    else std::swprintf(buf, std::size(buf), L"%.1f %ls", value, kUnits[unit]);
    return buf;
}

std::wstring formatMtime(int64_t unixSec) {
    if (unixSec <= 0) return L"—";
    const std::time_t t = static_cast<std::time_t>(unixSec);
    std::tm tm{};
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) return L"—";
#else
    if (localtime_r(&t, &tm) == nullptr) return L"—";
#endif
    wchar_t buf[32];
    std::swprintf(buf, std::size(buf), L"%04d-%02d-%02d %02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
    return buf;
}

FileIconSpec fileIconOf(const fs::DirEntry& entry) {
    if (entry.kind == fs::EntryKind::Directory) return { L"folder", Tk::kColorPrimary };
    if (entry.kind == fs::EntryKind::Symlink) return { L"folder-symlink", Tk::kColorInfo };
    const size_t dot = entry.name.find_last_of(L'.');
    if (dot == std::wstring::npos) return { L"file", Tk::kColorTextSecondary };
    const std::wstring ext = lowerOf(entry.name.substr(dot + 1));
    if (ext == L"png" || ext == L"jpg" || ext == L"jpeg" || ext == L"gif" || ext == L"bmp" || ext == L"webp" ||
        ext == L"svg" || ext == L"ico" || ext == L"tif" || ext == L"tiff" || ext == L"avif" || ext == L"heic") {
        return { L"file-image", Tk::kColorSuccess };
    }
    if (ext == L"mp4" || ext == L"mkv" || ext == L"mov" || ext == L"avi" || ext == L"webm" || ext == L"wmv" ||
        ext == L"flv" || ext == L"m4v") {
        return { L"file-video", Tk::kColorWarning };
    }
    if (ext == L"mp3" || ext == L"wav" || ext == L"flac" || ext == L"ogg" || ext == L"aac" || ext == L"m4a" ||
        ext == L"wma" || ext == L"opus") {
        return { L"file-audio", Tk::kColorPrimaryHover };
    }
    if (ext == L"cpp" || ext == L"cc" || ext == L"cxx" || ext == L"c" || ext == L"h" || ext == L"hpp" ||
        ext == L"hh" || ext == L"py" || ext == L"js" || ext == L"jsx" || ext == L"ts" || ext == L"tsx" ||
        ext == L"rs" || ext == L"go" || ext == L"java" || ext == L"kt" || ext == L"cs" || ext == L"swift" ||
        ext == L"rb" || ext == L"php" || ext == L"lua" || ext == L"sh" || ext == L"bash" || ext == L"ps1" ||
        ext == L"bat" || ext == L"cmd" || ext == L"json" || ext == L"xml" || ext == L"yaml" || ext == L"yml" ||
        ext == L"toml" || ext == L"cmake" || ext == L"sql" || ext == L"html" || ext == L"htm" || ext == L"css" ||
        ext == L"scss" || ext == L"less" || ext == L"vue" || ext == L"svelte") {
        return { L"file-code", Tk::kColorPrimary };
    }
    if (ext == L"zip" || ext == L"7z" || ext == L"rar" || ext == L"tar" || ext == L"gz" || ext == L"tgz" ||
        ext == L"bz2" || ext == L"xz" || ext == L"zst" || ext == L"deb" || ext == L"rpm" || ext == L"iso" ||
        ext == L"cab") {
        return { L"file-archive", Tk::kColorWarning };
    }
    if (ext == L"txt" || ext == L"md" || ext == L"markdown" || ext == L"pdf" || ext == L"doc" || ext == L"docx" ||
        ext == L"xls" || ext == L"xlsx" || ext == L"ppt" || ext == L"pptx" || ext == L"csv" || ext == L"log" ||
        ext == L"ini" || ext == L"cfg" || ext == L"conf" || ext == L"rtf") {
        return { L"file-text", Tk::kColorTextSecondary };
    }
    if (ext == L"exe" || ext == L"msi" || ext == L"dll" || ext == L"so" || ext == L"dylib" || ext == L"appimage" ||
        ext == L"bin" || ext == L"out") {
        return { L"terminal", Tk::kColorTextSecondary };
    }
    return { L"file", Tk::kColorTextSecondary };
}

FontSpec makeFont(TokenId sizeTok, int weight = 400) {
    FontSpec f = Tok::font(Tk::kFontBase);
    f.size = Tok::number(sizeTok);
    f.weight = weight;
    f.lineHeight = 0.f;
    return f;
}

FontSpec makeMono(float size) {
    FontSpec f = Tok::font(Tk::kFontBase);
    f.family = Theme::current().internFamily(Tok::text(Tk::kFontFamilyMono));
    f.size = size;
    f.lineHeight = 0.f;
    return f;
}

// 拆解当前路径为面包屑段：同时适配 Windows 盘符、UNC 与 POSIX 根路径
std::vector<BreadcrumbSeg> splitBreadcrumbs(const std::wstring& raw) {
    std::vector<BreadcrumbSeg> out;
    const std::wstring p = fs::normalize(raw);
    if (p.empty()) return out;

#ifdef _WIN32
    if (p.compare(0, 2, L"\\\\") == 0) {
        // UNC: \\server\share\a\b
        const size_t s1 = p.find(L'\\', 2);
        if (s1 == std::wstring::npos) {
            out.push_back({ p, p });
            return out;
        }
        const size_t s2 = p.find(L'\\', s1 + 1);
        const std::wstring root = s2 == std::wstring::npos ? p : p.substr(0, s2);
        out.push_back({ root, root });
        if (s2 == std::wstring::npos) return out;
        size_t pos = s2 + 1;
        std::wstring acc = root;
        while (pos < p.size()) {
            const size_t next = p.find(L'\\', pos);
            const std::wstring part = next == std::wstring::npos ? p.substr(pos) : p.substr(pos, next - pos);
            if (!part.empty()) {
                acc += L"\\" + part;
                out.push_back({ part, acc });
            }
            if (next == std::wstring::npos) break;
            pos = next + 1;
        }
        return out;
    }
    if (p.size() >= 2 && p[1] == L':') {
        const std::wstring driveLabel = p.substr(0, 2);
        const std::wstring driveRoot = driveLabel + L"\\";
        out.push_back({ driveLabel, driveRoot });
        size_t pos = p.size() > 2 && p[2] == L'\\' ? 3 : 2;
        std::wstring acc = driveLabel;
        while (pos < p.size()) {
            const size_t next = p.find(L'\\', pos);
            const std::wstring part = next == std::wstring::npos ? p.substr(pos) : p.substr(pos, next - pos);
            if (!part.empty()) {
                acc += L"\\" + part;
                out.push_back({ part, acc });
            }
            if (next == std::wstring::npos) break;
            pos = next + 1;
        }
        return out;
    }
#endif

    if (p.front() == L'/') {
        out.push_back({ L"/", L"/" });
        size_t pos = 1;
        std::wstring acc;
        while (pos < p.size()) {
            const size_t next = p.find(L'/', pos);
            const std::wstring part = next == std::wstring::npos ? p.substr(pos) : p.substr(pos, next - pos);
            if (!part.empty()) {
                acc += L"/" + part;
                out.push_back({ part, acc });
            }
            if (next == std::wstring::npos) break;
            pos = next + 1;
        }
        return out;
    }

    out.push_back({ p, p });
    return out;
}

bool pathInsideVolume(const std::wstring& path, const std::wstring& volumePath) {
    if (volumePath.empty() || path.empty()) return false;
    if (fs::samePath(path, volumePath)) return true;
#ifdef _WIN32
    if (volumePath.size() >= 2 && path.size() >= 2 && volumePath[1] == L':' && path[1] == L':') {
        return std::towlower(path[0]) == std::towlower(volumePath[0]);
    }
    return false;
#else
    if (volumePath == L"/") return false;  // 根目录避免抢占挂载点高亮
    return path.size() > volumePath.size() && path.compare(0, volumePath.size(), volumePath) == 0 &&
           path[volumePath.size()] == L'/';
#endif
}

const wchar_t* defaultTitleOf(FileDialogMode mode) {
    switch (mode) {
        case FileDialogMode::OpenDirectory: return L"选择目录";
        case FileDialogMode::SaveFile: return L"保存文件";
        default: return L"打开文件";
    }
}

const wchar_t* modeIconOf(FileDialogMode mode) {
    switch (mode) {
        case FileDialogMode::OpenDirectory: return L"folder-check";
        case FileDialogMode::SaveFile: return L"save";
        default: return L"folder-open";
    }
}

// ---------------- 会话业务状态与筛选/排序 ----------------

bool isMultiFileMode(const Session& s) {
    return s.options.mode == FileDialogMode::OpenFile && s.options.multiple;
}

size_t resultRowCount(const Session& s) {
    size_t count = 0;
    const bool dirMode = s.options.mode == FileDialogMode::OpenDirectory;
    for (size_t row = 0; row < s.rows.size(); ++row) {
        if (!s.selected[row]) continue;
        const bool dir = isDirLike(s.entries[s.rows[row]]);
        if (dirMode ? dir : !dir) ++count;
    }
    return count;
}

std::wstring currentFilterExtension(const Session& s) {
    if (s.filterIndex >= s.filterExtensions.size()) return {};
    return s.filterExtensions[s.filterIndex];
}

void syncFilterMenuIcons(Session& s) {
    for (size_t i = 0; i < s.filterItems.size(); ++i) {
        s.filterItems[i].iconName = (i == s.filterIndex) ? L"check" : L"";
    }
}

void buildFilterItems(Session& s) {
    s.filterItems.clear();
    s.filterExtensions.clear();
    for (const FileFilter& filter : s.options.filters) {
        if (filter.extensions.empty()) continue;
        const size_t idx = s.filterItems.size();
        s.filterItems.push_back(DropdownItem{ std::to_wstring(idx),
                                              filter.label.empty() ? L"可选文件" : filter.label });
        s.filterExtensions.push_back(filter.extensions);
    }
    const size_t allIdx = s.filterItems.size();
    s.filterItems.push_back(DropdownItem{ std::to_wstring(allIdx), L"所有文件" });
    s.filterExtensions.push_back(L"");
    s.filterIndex = 0;
    syncFilterMenuIcons(s);
}

void ensureCursorVisible(Session& s) {
    Rect rect{};
    const float viewH = nodeRect(s.listRef, &rect) ? rect.h : 0.f;
    if (viewH <= 0.f) return;
    const float step = kRowH + kRowGap;
    const float top = static_cast<float>(s.cursor) * step;
    const float bottom = top + kRowH;
    if (top < s.scroll) s.scroll = top;
    else if (bottom > s.scroll + viewH) s.scroll = std::max(0.f, bottom - viewH);
}

void rebuildRows(Session& s) {
    s.rows.clear();
    const bool applyTypeFilter = s.options.mode != FileDialogMode::OpenDirectory;
    const std::wstring ext = currentFilterExtension(s);
    const std::wstring query = trimSpaces(s.searchQuery);

    for (size_t i = 0; i < s.entries.size(); ++i) {
        const fs::DirEntry& entry = s.entries[i];
        if (entry.hidden && !s.showHidden) continue;
        if (applyTypeFilter && !isDirLike(entry) && !ext.empty() && !matchesFilter(entry.name, ext)) continue;
        if (!query.empty() && !containsIgnoreCase(entry.name, query)) continue;
        s.rows.push_back(i);
    }

    const SortField field = s.sortField;
    const bool asc = s.sortAsc;
    std::sort(s.rows.begin(), s.rows.end(), [&s, field, asc](size_t a, size_t b) {
        const fs::DirEntry& x = s.entries[a];
        const fs::DirEntry& y = s.entries[b];
        const bool xd = isDirLike(x);
        const bool yd = isDirLike(y);
        // 目录始终排在文件之前，组内按所选字段排序
        if (xd != yd) return xd;
        int cmp = 0;
        if (field == SortField::Mtime) {
            if (x.mtime != y.mtime) cmp = x.mtime < y.mtime ? -1 : 1;
        } else if (field == SortField::Size && !xd) {
            if (x.size != y.size) cmp = x.size < y.size ? -1 : 1;
        }
        if (cmp == 0) {
            const std::wstring lx = lowerOf(x.name);
            const std::wstring ly = lowerOf(y.name);
            cmp = lx < ly ? -1 : (lx > ly ? 1 : 0);
        }
        return asc ? (cmp < 0) : (cmp > 0);
    });

    s.selected.assign(s.rows.size(), 0);
    s.cursor = 0;
    s.anchor = 0;
    s.scroll = 0.f;

    if (!s.highlightAfterLoad.empty()) {
        for (size_t row = 0; row < s.rows.size(); ++row) {
            if (lowerOf(s.entries[s.rows[row]].name) == lowerOf(s.highlightAfterLoad)) {
                s.cursor = row;
                s.anchor = row;
                if (s.options.mode == FileDialogMode::OpenDirectory && isDirLike(s.entries[s.rows[row]])) {
                    s.selected[row] = 1;
                }
                ensureCursorVisible(s);
                break;
            }
        }
        s.highlightAfterLoad.clear();
    }
}

bool showLoadingOverlay(const Session& s) {
    return s.loading && (nowSeconds() - s.loadStart >= kLoadingIndicatorDelay);
}

void takePending(const std::shared_ptr<Session>& sp);

void startListing(const std::shared_ptr<Session>& sp, std::wstring path) {
    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(sp->mutex);
        id = ++sp->requestId;
        sp->hasPending = false;
    }
    sp->loading = true;
    sp->loadStart = nowSeconds();
    sp->timedOut = false;
    sp->error.clear();
    // 不提前清空旧目录列表：保留上一目录内容直到新结果落位，彻底杜绝切换路径时白屏与跳动一闪
    // 捕获弱引用窗口投递令牌（而非裸 Platform*），对话框关闭或应用退出后自动安全失效
    WindowPostToken postToken = currentWindowPostToken();
    std::thread([sp, id, path, postToken] {
        std::wstring error;
        auto entries = fs::listDir(path, &error);
        bool delivered = false;
        {
            std::lock_guard<std::mutex> lock(sp->mutex);
            // 仅当会话未结束且仍为最新请求时写入邮箱，防止慢旧请求覆盖快新结果
            if (!sp->finished.load(std::memory_order_acquire) && id == sp->requestId) {
                sp->pending = Listing{ id, entries ? std::move(*entries) : std::vector<fs::DirEntry>{}, std::move(error) };
                sp->hasPending = true;
                delivered = true;
            }
        }
        sp->cv.notify_all();
        if (delivered && !sp->finished.load(std::memory_order_acquire)) {
            postToWindow(postToken, [] { requestCompose(); }, PostScope::Recompose);
        }
    }).detach();

    // 快路径等待（最多 16ms）：绝大多数本地目录在 1–4ms 内完成，单帧无闪烁直接切换到位；
    // 慢速网络盘 / 超大目录超过 16ms 后转入后台异步，绝不阻塞 UI 线程
    {
        std::unique_lock<std::mutex> lock(sp->mutex);
        sp->cv.wait_for(lock, std::chrono::milliseconds(kFastSyncWaitMs),
                        [&] { return sp->finished.load(std::memory_order_acquire) || (sp->hasPending && sp->pending.id == id); });
    }
    takePending(sp);
    requestCompose();
}

void takePending(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    Listing listing;
    uint32_t latestId = 0;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.hasPending) return;
        latestId = s.requestId;
        if (s.pending.id != latestId) {
            s.hasPending = false;
            return;
        }
        listing = std::move(s.pending);
        s.hasPending = false;
    }
    s.loading = false;
    s.hasLoadedOnce = true;
    s.timedOut = false;
    s.error = std::move(listing.error);
    s.entries = std::move(listing.entries);
    rebuildRows(s);
}

void tickLoading(const std::shared_ptr<Session>& sp) {
    if (!sp->loading || sp->finished.load(std::memory_order_acquire)) return;
    if (nowSeconds() - sp->loadStart > kListTimeout) {
        sp->loading = false;
        sp->timedOut = true;
        sp->entries.clear();
        sp->rows.clear();
        sp->selected.clear();
        {
            std::lock_guard<std::mutex> lock(sp->mutex);
            ++sp->requestId;
            sp->hasPending = false;
        }
        return;
    }
    postDelayed(0.03, [sp] {
        if (sp->loading && !sp->finished.load(std::memory_order_acquire)) requestCompose();
    });
}

void navigateTo(const std::shared_ptr<Session>& sp, const std::wstring& dir, bool pushHistory = true) {
    const std::wstring target = fs::normalize(dir);
    if (!fs::isDirectory(target)) {
        sp->pathInvalid = true;
        requestCompose();
        return;
    }
    const bool changed = !fs::samePath(target, sp->path);
    if (changed && pushHistory) {
        if (!sp->history.empty() && sp->historyIndex + 1 < sp->history.size()) {
            sp->history.resize(sp->historyIndex + 1);
        }
        sp->history.push_back(target);
        sp->historyIndex = sp->history.size() - 1;
    }
    sp->path = target;
    sp->pathText = target;
    sp->pathEditing = false;
    sp->pathInvalid = false;
    sp->searchQuery.clear();
    sp->newFolderOpen = false;
    sp->newFolderName.clear();
    sp->newFolderError.clear();
    sp->overwriteConfirming = false;
    sp->saveError.clear();
    startListing(sp, target);
}

void goBack(const std::shared_ptr<Session>& sp) {
    if (sp->historyIndex == 0 || sp->history.empty()) return;
    --sp->historyIndex;
    navigateTo(sp, sp->history[sp->historyIndex], false);
}

void goForward(const std::shared_ptr<Session>& sp) {
    if (sp->historyIndex + 1 >= sp->history.size()) return;
    ++sp->historyIndex;
    navigateTo(sp, sp->history[sp->historyIndex], false);
}

void goUp(const std::shared_ptr<Session>& sp) {
    const std::wstring parent = fs::parentOf(sp->path);
    if (fs::samePath(parent, sp->path)) return;
    navigateTo(sp, parent, true);
}

void refreshDir(const std::shared_ptr<Session>& sp) {
    if (sp->path.empty()) return;
    sp->overwriteConfirming = false;
    startListing(sp, sp->path);
}

void refocusList(const std::shared_ptr<Session>& sp) {
    postDelayed(0.0, [sp] {
        if (!sp->finished.load(std::memory_order_acquire) && sp->listRef.valid()) requestFocus(sp->listRef, true);
    });
}

// ---------------- 结果收集与确认 ----------------

std::vector<std::wstring> collectResult(const Session& s) {
    std::vector<std::wstring> out;
    if (s.options.mode == FileDialogMode::OpenDirectory) {
        bool picked = false;
        for (size_t row = 0; row < s.rows.size(); ++row) {
            if (!s.selected[row]) continue;
            const fs::DirEntry& entry = s.entries[s.rows[row]];
            if (!isDirLike(entry)) continue;
            out.push_back(joinNormalized(s.path, entry.name));
            picked = true;
            break;
        }
        if (!picked) out.push_back(s.path);
        return out;
    }
    for (size_t row = 0; row < s.rows.size(); ++row) {
        if (!s.selected[row]) continue;
        const fs::DirEntry& entry = s.entries[s.rows[row]];
        if (isDirLike(entry)) continue;
        out.push_back(joinNormalized(s.path, entry.name));
        if (!s.options.multiple) break;
    }
    return out;
}

bool canConfirm(const Session& s) {
    if (s.loading) return false;
    if (s.options.mode == FileDialogMode::OpenDirectory) return !s.path.empty();
    if (s.options.mode == FileDialogMode::SaveFile) return !trimSpaces(s.saveName).empty();
    return resultRowCount(s) > 0;
}

std::wstring confirmLabel(const Session& s) {
    if (s.options.mode == FileDialogMode::OpenDirectory) {
        return resultRowCount(s) > 0 ? L"选择" : L"选择此目录";
    }
    if (s.options.mode == FileDialogMode::SaveFile) return L"保存";
    const size_t n = resultRowCount(s);
    if (s.options.multiple && n > 1) return L"打开 (" + std::to_wstring(n) + L")";
    return L"打开";
}

std::wstring statusSummaryText(const Session& s) {
    if (showLoadingOverlay(s)) return L"正在读取目录…";
    if (!s.error.empty() || s.timedOut) return L"目录不可用";
    const std::wstring total = L"共 " + std::to_wstring(s.rows.size()) + L" 项";
    if (s.options.mode == FileDialogMode::SaveFile) {
        return total;
    }
    if (s.options.mode == FileDialogMode::OpenDirectory) {
        for (size_t row = 0; row < s.rows.size(); ++row) {
            if (s.selected[row] && isDirLike(s.entries[s.rows[row]])) {
                return total + L" · 已选目录「" + s.entries[s.rows[row]].name + L"」";
            }
        }
        return total + L" · 未选子目录时将选择当前目录";
    }
    const size_t count = resultRowCount(s);
    if (count == 0) return total;
    return total + L" · 已选 " + std::to_wstring(count) + L" 个文件";
}

void finishWithResult(Session& s, std::vector<std::wstring> paths) {
    if (s.finished.exchange(true, std::memory_order_acq_rel)) return;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        ++s.requestId;
        s.hasPending = false;
    }
    s.cv.notify_all();
    s.result = std::move(paths);
}

void finish(Session& s, bool cancelled) {
    if (s.finished.exchange(true, std::memory_order_acq_rel)) return;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        ++s.requestId;
        s.hasPending = false;
    }
    s.cv.notify_all();
    if (cancelled) {
        s.result.clear();
        return;
    }
    s.result = collectResult(s);
}

void tryConfirmSave(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    std::wstring name = trimSpaces(s.saveName);
    if (name.empty()) {
        s.saveError = L"请输入文件名";
        requestCompose();
        return;
    }
    if (hasInvalidNameChars(name)) {
        s.saveError = L"文件名包含非法字符";
        requestCompose();
        return;
    }
    // 选中了具体类型过滤且未带后缀时，自动补全首个扩展名
    if (name.find(L'.') == std::wstring::npos) {
        const std::wstring autoExt = firstConcreteExtension(currentFilterExtension(s));
        if (!autoExt.empty()) name += autoExt;
    }
    const std::wstring target = joinNormalized(s.path, name);
    if (fs::isDirectory(target)) {
        navigateTo(sp, target, true);
        return;
    }
    s.saveError.clear();
    if (s.options.confirmOverwrite && fs::exists(target)) {
        s.overwriteConfirming = true;
        s.overwriteTarget = target;
        s.overwriteLabel = name;
        requestCompose();
        return;
    }
    finishWithResult(s, { target });
    requestCompose();
}

void triggerConfirm(const std::shared_ptr<Session>& sp) {
    if (!canConfirm(*sp)) return;
    if (sp->options.mode == FileDialogMode::SaveFile) {
        tryConfirmSave(sp);
        return;
    }
    finish(*sp, false);
    requestCompose();
}

void submitNewFolder(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    const std::wstring name = trimSpaces(s.newFolderName);
    if (name.empty()) {
        s.newFolderError = L"请输入文件夹名称";
        requestCompose();
        return;
    }
    if (hasInvalidNameChars(name)) {
        s.newFolderError = L"文件夹名称不能包含非法字符";
        requestCompose();
        return;
    }
    std::wstring err;
    const std::wstring target = joinNormalized(s.path, name);
    if (!fs::createDirectory(target, &err)) {
        s.newFolderError = err.empty() ? L"无法创建文件夹" : err;
        requestCompose();
        return;
    }
    s.newFolderOpen = false;
    s.newFolderName.clear();
    s.newFolderError.clear();
    s.highlightAfterLoad = name;
    startListing(sp, s.path);
    refocusList(sp);
}

// ---------------- 选择与列表交互 ----------------

void clearSelection(Session& s) { std::fill(s.selected.begin(), s.selected.end(), uint8_t{ 0 }); }

void selectRow(Session& s, size_t row, bool range) {
    if (row >= s.rows.size()) return;
    const fs::DirEntry& entry = s.entries[s.rows[row]];
    const bool dir = isDirLike(entry);
    s.overwriteConfirming = false;

    if (s.options.mode == FileDialogMode::OpenDirectory) {
        if (!dir) return;
        const bool wasSelected = s.selected[row] != 0;
        clearSelection(s);
        s.selected[row] = wasSelected ? 0 : 1;
        s.cursor = row;
        s.anchor = row;
        return;
    }

    if (s.options.mode == FileDialogMode::SaveFile) {
        clearSelection(s);
        if (!dir) {
            s.selected[row] = 1;
            s.saveName = entry.name;
            s.saveError.clear();
        }
        s.cursor = row;
        s.anchor = row;
        return;
    }

    // OpenFile 模式：单击目录只移动焦点光标，不误标为"已选文件"
    if (dir) {
        if (!s.options.multiple) clearSelection(s);
        s.cursor = row;
        s.anchor = row;
        return;
    }

    if (range && s.options.multiple) {
        const size_t from = std::min(s.anchor, row);
        const size_t to = std::max(s.anchor, row);
        clearSelection(s);
        for (size_t i = from; i <= to; ++i) {
            if (!isDirLike(s.entries[s.rows[i]])) s.selected[i] = 1;
        }
    } else if (s.options.multiple) {
        s.selected[row] = s.selected[row] ? 0 : 1;
        s.anchor = row;
    } else {
        clearSelection(s);
        s.selected[row] = 1;
        s.anchor = row;
    }
    s.cursor = row;
}

bool isDoubleClick(Session& s, size_t row) {
    const double now = nowSeconds();
    const bool twice = s.lastClickRow == row && s.lastClickSec >= 0.0 && now - s.lastClickSec < 0.45;
    s.lastClickSec = twice ? -1.0 : now;
    s.lastClickRow = row;
    return twice;
}

void activateRow(const std::shared_ptr<Session>& sp, size_t row) {
    Session& s = *sp;
    if (row >= s.rows.size()) return;
    const fs::DirEntry& entry = s.entries[s.rows[row]];
    if (isDirLike(entry)) {
        navigateTo(sp, joinNormalized(s.path, entry.name), true);
        return;
    }
    if (s.options.mode == FileDialogMode::OpenFile) {
        clearSelection(s);
        s.selected[row] = 1;
        finish(s, false);
        requestCompose();
    } else if (s.options.mode == FileDialogMode::SaveFile) {
        s.saveName = entry.name;
        s.saveError.clear();
        tryConfirmSave(sp);
    }
}

bool onRowEvent(const std::shared_ptr<Session>& sp, size_t row, Event& ev) {
    if (ev.type != EventType::PointerDown || ev.button != 0) return false;
    Session& s = *sp;
    if (row >= s.rows.size()) return false;
    const fs::DirEntry& entry = s.entries[s.rows[row]];
    if (s.options.mode == FileDialogMode::OpenDirectory && !isDirLike(entry)) return true;

    if (s.listRef.valid()) requestFocus(s.listRef, false);

    if (isDoubleClick(s, row)) {
        s.cursor = row;
        s.anchor = row;
        activateRow(sp, row);
    } else {
        selectRow(s, row, ev.shift);
    }
    requestCompose();
    ev.stop();
    return true;
}

bool onListKey(const std::shared_ptr<Session>& sp, Event& ev) {
    if (ev.type != EventType::KeyDown) return false;
    Session& s = *sp;
    if (ev.alt) return false;  // Alt+方向键交全局导航处理
    const int page = 10;

    if (ev.vk == Key::kDown || ev.vk == Key::kUp) {
        if (s.rows.empty()) return true;
        const long step = ev.vk == Key::kDown ? 1 : -1;
        long next = static_cast<long>(s.cursor) + step;
        next = std::max(0L, std::min(next, static_cast<long>(s.rows.size()) - 1));
        s.cursor = static_cast<size_t>(next);
        ensureCursorVisible(s);
        requestCompose();
        return true;
    }
    if (ev.vk == Key::kPageDown || ev.vk == Key::kPageUp) {
        if (s.rows.empty()) return true;
        const long step = ev.vk == Key::kPageDown ? page : -page;
        long next = static_cast<long>(s.cursor) + step;
        next = std::max(0L, std::min(next, static_cast<long>(s.rows.size()) - 1));
        s.cursor = static_cast<size_t>(next);
        ensureCursorVisible(s);
        requestCompose();
        return true;
    }
    if (ev.vk == Key::kHome || ev.vk == Key::kEnd) {
        if (s.rows.empty()) return true;
        s.cursor = ev.vk == Key::kHome ? 0 : s.rows.size() - 1;
        ensureCursorVisible(s);
        requestCompose();
        return true;
    }
    if (ev.vk == Key::kSpace) {
        if (s.rows.empty()) return true;
        selectRow(s, s.cursor, ev.shift);
        ensureCursorVisible(s);
        requestCompose();
        return true;
    }
    if (ev.vk == Key::kBack) {
        goUp(sp);
        return true;
    }
    if (ev.vk == Key::kEnter) {
        if (s.options.mode == FileDialogMode::SaveFile) {
            if (!s.rows.empty() && isDirLike(s.entries[s.rows[s.cursor]])) {
                activateRow(sp, s.cursor);
            } else {
                tryConfirmSave(sp);
            }
            return true;
        }
        if (resultRowCount(s) > 0) {
            finish(s, false);
            requestCompose();
            return true;
        }
        if (s.rows.empty()) return true;
        activateRow(sp, s.cursor);
        return true;
    }
    if (ev.vk == Key::kA && ev.ctrl) {
        if (!isMultiFileMode(s)) return true;
        clearSelection(s);
        for (size_t row = 0; row < s.rows.size(); ++row) {
            if (!isDirLike(s.entries[s.rows[row]])) s.selected[row] = 1;
        }
        requestCompose();
        return true;
    }
    return false;
}

// ---------------- 扁平微交互自绘件（零重组 hoverT / activeT 过渡） ----------------

// 1. 顶部扁平图标按钮（无框无底，悬停柔和浅底，激活态主色轻底）
struct ToolIconVisual : VisualBase {
    std::wstring icon;
    bool disabled = false;
    bool active = false;
    float iconSize = 15.f;
};

Size measureToolIcon(const void*, const Constraints&) { return { 28.f, 28.f }; }

void drawToolIcon(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ToolIconVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    const float a = v.disabled ? 0.f : v.activeT;
    const float r = Tok::number(Tk::kRadiusMd);

    if (a > 0.01f) {
        const float sc = 1.f - 0.04f * a;
        c.pushTransform(Mat3x2::scaleAbout(sc, sc, v.bounds.center()));
    }
    if (v.active) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorPrimarySubtle));
    } else if (h > 0.01f) {
        const Color bg = Tok::color(Tk::kColorBgHover).mix(Tok::color(Tk::kColorBgActive), a);
        c.fillRoundRect(v.bounds, r, bg.withAlpha(h * 0.85f));
    }
    const Color fg = v.disabled
                         ? Tok::color(Tk::kColorTextDisabled)
                         : (v.active ? Tok::color(Tk::kColorPrimary)
                                     : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), h));
    const float sz = v.iconSize;
    const Rect ir{ v.bounds.x + (v.bounds.w - sz) * 0.5f, v.bounds.y + (v.bounds.h - sz) * 0.5f, sz, sz };
    c.drawSvg(SvgRef{ v.icon.c_str() }, ir, fg);
    if (a > 0.01f) c.popTransform();
}

void emitToolIconButton(const wchar_t* icon, const wchar_t* tip, bool disabled, bool active,
                        std::function<void()> onClick) {
    Tooltip(TooltipProps{ .text = tip, .placement = Placement::BelowCenter, .disabled = disabled }, [&] {
        auto v = std::make_shared<ToolIconVisual>();
        v->icon = icon;
        v->disabled = disabled;
        v->active = active;

        EmitSpec spec;
        spec.visual = v;
        spec.measure = measureToolIcon;
        spec.draw = drawToolIcon;
        spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        spec.onEvent = disabledGuard(disabled, makeClickHandler(std::move(onClick)));

        Modifier m;
        m.accessibleRole(Role::Button).accessibleName(tip);
        applyCursor(m, disabled);
        Emit(spec, std::move(m));
    });
}

// 2. 窗口控制按钮（最大化/还原 + 关闭，与 elcpp Studio 统一的贴角精绘样式）
struct CaptionBtnVisual : VisualBase {
    bool isClose = false;
    bool maximized = false;
};

Size measureCaptionBtn(const void*, const Constraints&) { return { 40.f, kHeaderH }; }

void drawCaptionBtn(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CaptionBtnVisual*>(raw);
    const float bgT = std::max(v.hoverT, v.activeT);
    const Point mid = v.bounds.center();

    if (bgT > 0.01f) {
        Color bg = v.isClose ? Color(0xFFC42B1Cu).mix(Color(0xFFB32518u), v.activeT)
                             : Tok::color(Tk::kColorBgHover).mix(Tok::color(Tk::kColorBgActive), v.activeT);
        c.fillRect(v.bounds, bg.withAlpha(bgT));
    }

    const Color baseFg = Tok::color(Tk::kColorTextSecondary);
    const Color hotFg = v.isClose ? Tok::color(Tk::kColorTextOnPrimary) : Tok::color(Tk::kColorTextPrimary);
    const Color fg = baseFg.mix(hotFg, bgT);

    if (!v.isClose) {
        if (v.maximized) {
            c.strokeRoundRect(Rect{ mid.x - 5.f, mid.y - 3.f, 8.f, 8.f }, 1.f, fg, 1.f);
            Path back;
            back.moveTo(mid.x - 3.f, mid.y - 5.f)
                .lineTo(mid.x + 4.5f, mid.y - 5.f)
                .lineTo(mid.x + 4.5f, mid.y + 2.5f);
            c.strokePath(back, fg, 1.f);
        } else {
            c.strokeRoundRect(Rect{ mid.x - 4.5f, mid.y - 4.5f, 9.f, 9.f }, 1.f, fg, 1.f);
        }
        return;
    }
    Path x;
    x.moveTo(mid.x - 4.5f, mid.y - 4.5f).lineTo(mid.x + 4.5f, mid.y + 4.5f);
    x.moveTo(mid.x + 4.5f, mid.y - 4.5f).lineTo(mid.x - 4.5f, mid.y + 4.5f);
    c.strokePath(x, fg, 1.1f);
}

void emitCaptionButton(bool isClose, std::function<void()> onClick) {
    auto v = std::make_shared<CaptionBtnVisual>();
    v->isClose = isClose;
    v->maximized = windowIsMaximized();

    EmitSpec spec;
    spec.visual = v;
    spec.measure = measureCaptionBtn;
    spec.draw = drawCaptionBtn;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.onEvent = makeClickHandler(std::move(onClick));
    Emit(spec, Modifier{}.cursorShape(CursorShape::Hand)
                   .accessibleRole(Role::Button)
                   .accessibleName(isClose ? L"关闭" : (v->maximized ? L"还原" : L"最大化")));
}

// 3. 侧栏扁平位置条目（左对齐图标 + 名称 + 左侧主色细指示条 + 柔和悬停）
struct SidebarItemVisual : VisualBase {
    std::wstring label;
    std::wstring icon;
    FontSpec font;
    bool active = false;
    bool ancestorDot = false;  // 当前路径落在此盘符下时的柔和圆点指示
};

Size measureSidebarItem(const void*, const Constraints& c) {
    return { isFinite(c.maxW) ? c.maxW : kSidebarW - 16.f, 30.f };
}

void drawSidebarItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SidebarItemVisual*>(raw);
    const float h = v.hoverT;
    const float r = Tok::number(Tk::kRadiusMd);

    if (v.active) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover));
        c.fillRoundRect(Rect{ v.bounds.x, v.bounds.y + 7.f, 2.5f, v.bounds.h - 14.f }, 1.25f,
                        Tok::color(Tk::kColorPrimary));
    } else if (h > 0.01f) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover).withAlpha(0.65f * h));
    }

    const float iconSz = 15.f;
    const float iconX = v.bounds.x + 11.f;
    const Rect ir{ iconX, v.bounds.y + (v.bounds.h - iconSz) * 0.5f, iconSz, iconSz };
    const Color iconFg = v.active
                             ? Tok::color(Tk::kColorPrimary)
                             : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), h * 0.7f);
    c.drawSvg(SvgRef{ v.icon.c_str() }, ir, iconFg);

    const float textX = iconX + iconSz + 9.f;
    const float dotPad = v.ancestorDot ? 14.f : 8.f;
    const Rect tr{ textX, v.bounds.y, std::max(0.f, v.bounds.right() - dotPad - textX), v.bounds.h };
    const Color textFg = v.active
                             ? Tok::color(Tk::kColorTextPrimary)
                             : Tok::color(Tk::kColorTextRegular).mix(Tok::color(Tk::kColorTextPrimary), h);
    paintText(c, v.label, v.font, tr, textFg, Align::Start, false, true);

    if (v.ancestorDot && !v.active) {
        c.fillEllipse(Rect{ v.bounds.right() - 10.f, v.bounds.y + (v.bounds.h - 5.f) * 0.5f, 5.f, 5.f },
                      Tok::color(Tk::kColorPrimary).withAlpha(0.75f));
    }
}

void emitSidebarItem(const std::wstring& icon, const std::wstring& label, bool active, bool ancestorDot,
                     std::function<void()> onClick) {
    auto v = std::make_shared<SidebarItemVisual>();
    v->icon = icon;
    v->label = label;
    v->active = active;
    v->ancestorDot = ancestorDot;
    v->font = makeFont(Tk::kFontSizeBase, active ? 500 : 400);

    EmitSpec spec;
    spec.visual = v;
    spec.measure = measureSidebarItem;
    spec.draw = drawSidebarItem;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.onEvent = makeClickHandler(std::move(onClick));
    Emit(spec, Modifier{}.fillMaxWidth().cursorShape(CursorShape::Hand)
                   .accessibleRole(Role::Button)
                   .accessibleName(label));
}

// 4. 面包屑路径段（扁平无框，悬停柔灰胶囊）
struct CrumbVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    bool current = false;
    float maxLabelW = 136.f;
};

Size measureCrumb(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CrumbVisual*>(raw);
    const float w = std::min(v.maxLabelW, measureText(v.label, v.font, kInfinity, false).w);
    return { w + 12.f, 24.f };
}

void drawCrumb(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CrumbVisual*>(raw);
    if (v.hoverT > 0.01f) {
        c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusSm),
                        Tok::color(Tk::kColorBgHover).withAlpha(0.85f * v.hoverT));
    }
    const Color fg = v.current
                         ? Tok::color(Tk::kColorTextPrimary)
                         : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), v.hoverT);
    const Rect tr{ v.bounds.x + 6.f, v.bounds.y, std::max(0.f, v.bounds.w - 12.f), v.bounds.h };
    paintText(c, v.label, v.font, tr, fg, Align::Start, false, true);
}

// 5. 面包屑右侧点击切编辑区（空白处 + 微弱编辑图标）
struct PathEditTriggerVisual : VisualBase {};

void drawPathEditTrigger(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PathEditTriggerVisual*>(raw);
    if (v.bounds.w < 20.f) return;
    const float sz = 13.f;
    const Rect ir{ v.bounds.right() - sz - 8.f, v.bounds.y + (v.bounds.h - sz) * 0.5f, sz, sz };
    const Color fg = Tok::color(Tk::kColorTextPlaceholder).mix(Tok::color(Tk::kColorTextPrimary), v.hoverT);
    c.drawSvg(SvgRef{ L"edit" }, ir, fg.withAlpha(0.45f + 0.55f * v.hoverT));
}

// 6. 列头排序按钮（纯排版无背景盒，点击切换升降序）
struct ColHeaderVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    Align align = Align::Start;
    bool sorted = false;
    bool asc = true;
};

void drawColHeader(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ColHeaderVisual*>(raw);
    const Color fg = v.sorted
                         ? Tok::color(Tk::kColorTextPrimary)
                         : Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), v.hoverT);
    const float textW = measureText(v.label, v.font, kInfinity, false).w;
    const float arrowSz = 12.f;
    const float arrowGap = 3.f;
    const float totalW = textW + (v.sorted ? arrowGap + arrowSz : 0.f);

    float startX = v.bounds.x;
    if (v.align == Align::End) startX = std::max(v.bounds.x, v.bounds.right() - totalW);

    paintText(c, v.label, v.font, Rect{ startX, v.bounds.y, textW + 2.f, v.bounds.h }, fg, Align::Start, false, false);
    if (v.sorted) {
        const Rect ar{ startX + textW + arrowGap, v.bounds.y + (v.bounds.h - arrowSz) * 0.5f, arrowSz, arrowSz };
        c.drawSvg(SvgRef{ v.asc ? L"chevron-up" : L"chevron-down" }, ar, Tok::color(Tk::kColorPrimary));
    }
}

void emitColHeader(const wchar_t* label, Align align, SortField field, const std::shared_ptr<Session>& sp,
                   Modifier m) {
    auto v = std::make_shared<ColHeaderVisual>();
    v->label = label;
    v->font = makeFont(Tk::kFontSizeXs, 500);
    v->align = align;
    v->sorted = sp->sortField == field;
    v->asc = sp->sortAsc;

    EmitSpec spec;
    spec.visual = v;
    spec.draw = drawColHeader;
    spec.interactionPaint = InteractionPaintPolicy::Animated;
    spec.onEvent = makeClickHandler([sp, field] {
        if (sp->sortField == field) sp->sortAsc = !sp->sortAsc;
        else {
            sp->sortField = field;
            sp->sortAsc = field == SortField::Name;  // 时间与大小首次点击按降序（最新/最大优先）
        }
        rebuildRows(*sp);
        requestCompose();
    });
    Emit(spec, m.fixedHeight(kColHeaderH).cursorShape(CursorShape::Hand));
}

// 7. 文件列表行（单节点高速自绘：悬停柔底、多选轻勾选、彩色文件类型图标、对齐时间与大小）
struct FileRowVisual : VisualBase {
    std::wstring name;
    std::wstring mtimeText;
    std::wstring sizeText;
    std::wstring iconName;
    Color iconColor;
    FontSpec nameFont;
    FontSpec metaFont;
    bool isDir = false;
    bool selected = false;
    bool cursor = false;
    bool muted = false;       // 目录模式下的文件（仅展示上下文，不可选）
    bool hidden = false;
    bool multiSlot = false;   // 多选文件模式下左侧预留轻量勾选位
};

void drawFileRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const FileRowVisual*>(raw);
    const float h = v.muted ? 0.f : v.hoverT;
    const float r = Tok::number(Tk::kRadiusMd);

    // 扁平底色：选中主色浅底 > 悬停/光标柔和浅底
    if (v.selected) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorPrimarySubtle));
    } else if (v.cursor || h > 0.01f) {
        const float alpha = v.cursor ? std::max(0.85f, h) : 0.72f * h;
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover).withAlpha(alpha));
    }
    if (v.cursor && !v.selected && !v.muted) {
        c.fillRoundRect(Rect{ v.bounds.x + 1.f, v.bounds.y + 8.f, 2.f, v.bounds.h - 16.f }, 1.f,
                        Tok::color(Tk::kColorPrimary).withAlpha(0.7f));
    }

    float x = v.bounds.x + kRowPadL;

    // 多选文件模式：文件行在悬停或选中时浮现轻量勾选框，平时零视觉负担
    if (v.multiSlot) {
        if (!v.isDir && (v.selected || h > 0.05f)) {
            const float boxSz = 14.f;
            const Rect box{ x, v.bounds.y + (v.bounds.h - boxSz) * 0.5f, boxSz, boxSz };
            if (v.selected) {
                c.fillRoundRect(box, 4.f, Tok::color(Tk::kColorPrimary));
                c.drawSvg(SvgRef{ L"check" }, box.inset(2.f), Tok::color(Tk::kColorTextOnPrimary));
            } else {
                c.strokeRoundRect(box, 4.f, Tok::color(Tk::kColorBorderBase).scaleAlpha(0.85f * h), 1.2f);
            }
        }
        x += kCheckSlotW;
    }

    // 语义矢量图标
    const float iconSz = 16.f;
    const Rect ir{ x, v.bounds.y + (v.bounds.h - iconSz) * 0.5f, iconSz, iconSz };
    Color ic = v.muted ? Tok::color(Tk::kColorTextDisabled) : v.iconColor;
    if (v.hidden && !v.muted) ic = ic.withAlpha(0.62f);
    c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, ic);
    x += iconSz + 9.f;

    // 右侧固定列：修改时间 + 大小
    const float sizeX = v.bounds.right() - kRowPadR - kSizeColW;
    const float dateX = sizeX - kColGap - kDateColW;
    const float nameW = std::max(0.f, dateX - kColGap - x);

    Color nameFg;
    if (v.muted) nameFg = Tok::color(Tk::kColorTextDisabled);
    else if (v.selected) nameFg = Tok::color(Tk::kColorTextPrimary);
    else if (v.hidden) nameFg = Tok::color(Tk::kColorTextSecondary);
    else nameFg = v.isDir ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextRegular);

    const Color metaFg = v.muted ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextSecondary);

    paintText(c, v.name, v.nameFont, Rect{ x, v.bounds.y, nameW, v.bounds.h }, nameFg, Align::Start, false, true);
    paintText(c, v.mtimeText, v.metaFont, Rect{ dateX, v.bounds.y, kDateColW, v.bounds.h }, metaFg, Align::Start,
              false, false);
    paintText(c, v.sizeText, v.metaFont, Rect{ sizeX, v.bounds.y, kSizeColW, v.bounds.h }, metaFg, Align::End,
              false, false);
}

// 8. 底部扁平类型过滤触发器（无笨重边框，仅图标 + 文案 + 下拉箭头）
struct FilterTriggerVisual : VisualBase {
    std::wstring label;
    FontSpec font;
};

Size measureFilterTrigger(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const FilterTriggerVisual*>(raw);
    const float textW = std::clamp(measureText(v.label, v.font, kInfinity, false).w, 48.f, 160.f);
    return { 10.f + 13.f + 6.f + textW + 6.f + 12.f + 10.f, 30.f };
}

void drawFilterTrigger(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const FilterTriggerVisual*>(raw);
    const float r = Tok::number(Tk::kRadiusMd);
    const Color baseBg = Tok::color(Tk::kColorBgPage);
    const Color bg = baseBg.mix(Tok::color(Tk::kColorBgHover), std::max(v.hoverT, v.activeT));
    c.fillRoundRect(v.bounds, r, bg);

    float x = v.bounds.x + 10.f;
    const float iconSz = 13.f;
    c.drawSvg(SvgRef{ L"filter" }, Rect{ x, v.bounds.y + (v.bounds.h - iconSz) * 0.5f, iconSz, iconSz },
              Tok::color(Tk::kColorTextSecondary));
    x += iconSz + 6.f;

    const float arrowSz = 12.f;
    const float arrowX = v.bounds.right() - 10.f - arrowSz;
    const float textW = std::max(0.f, arrowX - 6.f - x);
    paintText(c, v.label, v.font, Rect{ x, v.bounds.y, textW, v.bounds.h },
              Tok::color(Tk::kColorTextRegular).mix(Tok::color(Tk::kColorTextPrimary), v.hoverT),
              Align::Start, false, true);
    c.drawSvg(SvgRef{ L"chevron-down" }, Rect{ arrowX, v.bounds.y + (v.bounds.h - arrowSz) * 0.5f, arrowSz, arrowSz },
              Tok::color(Tk::kColorTextPlaceholder));
}

// 9. 加载中平滑旋转圆弧
void paintLoadingSpinner(Canvas& c, const Rect& r) {
    const double ms = animationNowMs();
    const float deg = static_cast<float>(std::fmod(ms * 0.30, 360.0));
    const Point center = r.center();
    const float rad = std::min(r.w, r.h) * 0.42f;
    c.strokeRoundRect(Rect{ center.x - rad, center.y - rad, rad * 2.f, rad * 2.f }, rad,
                      Tok::color(Tk::kColorBorderLight), 2.2f);
    Path arc;
    constexpr float kDegToRad = 3.14159265358979f / 180.f;
    constexpr int kSegs = 20;
    const float start = deg * kDegToRad;
    const float sweep = 115.f * kDegToRad;
    for (int i = 0; i <= kSegs; ++i) {
        const float ang = start + sweep * (static_cast<float>(i) / static_cast<float>(kSegs));
        const float px = center.x + rad * std::cos(ang);
        const float py = center.y + rad * std::sin(ang);
        if (i == 0) arc.moveTo(px, py);
        else arc.lineTo(px, py);
    }
    c.strokePath(arc, Tok::color(Tk::kColorPrimary), 2.2f);
    scheduleRedrawTick(16.0);
}

// 标题区拖拽 + 双击最大化
EventFn makeTitleDragHandler(const std::shared_ptr<Session>& sp) {
    return [sp](Event& e) -> bool {
        if (e.type != EventType::PointerDown || e.button != 0) return false;
        const double now = animationNowMs();
        if (now - sp->lastTitleClickMs < 400.0) {
            sp->lastTitleClickMs = -1000.0;
            windowToggleMaximize();
        } else {
            sp->lastTitleClickMs = now;
            windowBeginDrag();
        }
        e.stop();
        return true;
    };
}

// ---------------- 界面区块发射 ----------------

void emitSidebar(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    const std::wstring title = !s.options.title.empty() ? s.options.title : defaultTitleOf(s.options.mode);
    const FontSpec titleFont = makeFont(Tk::kFontSizeBase, 600);
    const FontSpec secFont = makeFont(Tk::kFontSizeXs, 500);

    Column(Modifier{}.fixedWidth(kSidebarW).fillMaxHeight().background(Tok::color(Tk::kColorBgPage)), [&] {
        // 顶部标题区：可拖拽窗口、双击最大化
        Row(Modifier{}.fillMaxWidth().fixedHeight(kHeaderH).padding(14.f, 0.f, 10.f, 0.f).gapSize(8.f)
                .alignItems(Align::Center),
            makeTitleDragHandler(sp), [&] {
                Icon(IconProps{ .size = 16.f, .color = Tk::kColorPrimary, .name = modeIconOf(s.options.mode) });
                Text(TextProps{ .content = title,
                                .color = Tk::kColorTextPrimary,
                                .ellipsis = true,
                                .wrap = false,
                                .fontSpec = &titleFont },
                     Modifier{}.growWeight(1.f));
            });

        // 可滚动位置列表（无嵌套卡片、无边框）
        Scroll(ScrollProps{ .axis = Orientation::Vertical, .showBar = true },
               Modifier{}.fillMaxWidth().growWeight(1.f), [&] {
                   Column(Modifier{}.fillMaxWidth().padding(8.f, 4.f, 8.f, 12.f).gapSize(2.f), [&] {
                       if (!s.places.empty()) {
                           Text(TextProps{ .content = L"常用位置",
                                           .color = Tk::kColorTextPlaceholder,
                                           .wrap = false,
                                           .fontSpec = &secFont },
                                Modifier{}.padding(10.f, 6.f, 8.f, 4.f));
                           for (size_t i = 0; i < s.places.size(); ++i) {
                               const fs::QuickPlace& place = s.places[i];
                               const bool active = fs::samePath(s.path, place.path);
                               Key(kKeyPlacesBase + i, [&] {
                                   emitSidebarItem(place.icon, place.label, active, false,
                                                   [sp, p = place.path] { navigateTo(sp, p, true); });
                               });
                           }
                       }

                       if (!s.volumes.empty()) {
                           Text(TextProps{ .content = s.volumes.size() > 1 ? L"此电脑" : L"存储位置",
                                           .color = Tk::kColorTextPlaceholder,
                                           .wrap = false,
                                           .fontSpec = &secFont },
                                Modifier{}.padding(10.f, s.places.empty() ? 6.f : 14.f, 8.f, 4.f));
                           for (size_t i = 0; i < s.volumes.size(); ++i) {
                               const fs::VolumeInfo& vol = s.volumes[i];
                               const bool active = fs::samePath(s.path, vol.path);
                               const bool inside = !active && pathInsideVolume(s.path, vol.path);
                               Key(kKeyVolumesBase + i, [&] {
                                   emitSidebarItem(L"hard-drive", vol.label, active, inside,
                                                   [sp, p = vol.path] { navigateTo(sp, p, true); });
                               });
                           }
                       }
                   });
               });
    });
}

void emitBreadcrumbBar(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    if (s.pathEditing) {
        Key(kKeyPathInput, [&] {
            Input(InputProps{ .value = s.pathText,
                              .placeholder = L"输入完整目录路径后按 Enter 跳转",
                              .onChange = [sp](std::wstring value) {
                                  sp->pathText = std::move(value);
                                  sp->pathInvalid = false;
                                  requestCompose();
                              },
                              .onSubmit = [sp] { navigateTo(sp, sp->pathText, true); },
                              .prefixIcon = L"folder-open",
                              .size = ControlSize::Md,
                              .onBlur = [sp] {
                                  sp->pathEditing = false;
                                  sp->pathInvalid = false;
                                  sp->pathText = sp->path;
                                  requestCompose();
                              },
                              .onKeyDown = [sp](Event& e) -> bool {
                                  if (e.vk == Key::kEscape) {
                                      sp->pathEditing = false;
                                      sp->pathText = sp->path;
                                      sp->pathInvalid = false;
                                      requestCompose();
                                      refocusList(sp);
                                      return true;
                                  }
                                  return false;
                              },
                              .invalid = s.pathInvalid,
                              .selectAllOnFocus = true,
                              .borderless = true,
                              .autoFocus = true },
                  Modifier{}.growWeight(1.f));
        });
        return;
    }

    Key(kKeyBreadcrumb, [&] {
        const std::vector<BreadcrumbSeg> all = splitBreadcrumbs(s.path);
        // 深层路径自动折叠中间段：保留根 + "…"（可点回到父级）+ 末尾 3 段
        std::vector<BreadcrumbSeg> shown;
        if (all.size() <= 4) {
            shown = all;
        } else {
            shown.push_back(all.front());
            shown.push_back(BreadcrumbSeg{ L"…", all[all.size() - 4].path });
            for (size_t i = all.size() - 3; i < all.size(); ++i) shown.push_back(all[i]);
        }

        // 不用 clipContent（圆角裁剪在 D2D 下会压透明图层，破坏亮色模式 ClearType 亚像素抗锯齿）；
        // 靠段数折叠与单段宽度上限天然防溢出
        const float segMaxW = shown.size() >= 4 ? 104.f : 136.f;
        Row(Modifier{}.growWeight(1.f).fixedHeight(30.f).padding(4.f, 0.f, 2.f, 0.f).gapSize(1.f)
                .radius(Tok::number(Tk::kRadiusMd))
                .background(Tok::color(Tk::kColorBgPage))
                .alignItems(Align::Center),
            [&] {
                for (size_t i = 0; i < shown.size(); ++i) {
                    const bool last = i + 1 == shown.size();
                    Key(kKeyCrumbBase + i, [&] {
                        if (i > 0) {
                            Icon(IconProps{ .size = 11.f,
                                            .color = Tk::kColorTextPlaceholder,
                                            .name = L"chevron-right" });
                        }
                        auto cv = std::make_shared<CrumbVisual>();
                        cv->label = shown[i].label;
                        cv->current = last;
                        cv->maxLabelW = segMaxW;
                        cv->font = makeFont(Tk::kFontSizeSm, last ? 500 : 400);

                        EmitSpec seg;
                        seg.visual = cv;
                        seg.measure = measureCrumb;
                        seg.draw = drawCrumb;
                        seg.interactionPaint = InteractionPaintPolicy::Animated;
                        const std::wstring target = shown[i].path;
                        seg.onEvent = makeClickHandler([sp, target, last] {
                            if (last) {
                                // 点当前末尾段同样方便直接编辑路径
                                sp->pathEditing = true;
                                sp->pathText = sp->path;
                                sp->pathInvalid = false;
                                requestCompose();
                            } else {
                                navigateTo(sp, target, true);
                            }
                        });
                        Emit(seg, Modifier{}.cursorShape(CursorShape::Hand));
                    });
                }

                // 尾部留白区域：点击切入文本路径编辑
                auto tv = std::make_shared<PathEditTriggerVisual>();
                EmitSpec tail;
                tail.visual = tv;
                tail.draw = drawPathEditTrigger;
                tail.interactionPaint = InteractionPaintPolicy::Animated;
                tail.onEvent = makeClickHandler([sp] {
                    sp->pathEditing = true;
                    sp->pathText = sp->path;
                    sp->pathInvalid = false;
                    requestCompose();
                });
                Emit(tail, Modifier{}.growWeight(1.f).minSize(24.f, 24.f).fillMaxHeight()
                               .cursorShape(CursorShape::IBeam));
            });
    });
}

void emitTopBar(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    const bool canBack = s.historyIndex > 0;
    const bool canForward = s.historyIndex + 1 < s.history.size();
    const bool atRoot = fs::samePath(fs::parentOf(s.path), s.path);

    Row(Modifier{}.fillMaxWidth().fixedHeight(kHeaderH).alignItems(Align::Center),
        makeTitleDragHandler(sp), [&] {
            Row(Modifier{}.padding(10.f, 0.f, 6.f, 0.f).gapSize(2.f).alignItems(Align::Center), [&] {
                emitToolIconButton(L"arrow-left", L"后退 (Alt+←)", !canBack, false, [sp] { goBack(sp); });
                emitToolIconButton(L"arrow-right", L"前进 (Alt+→)", !canForward, false, [sp] { goForward(sp); });
                emitToolIconButton(L"arrow-up", L"上一级 (Backspace)", atRoot, false, [sp] { goUp(sp); });
            });

            emitBreadcrumbBar(sp);

            Row(Modifier{}.padding(6.f, 0.f, 6.f, 0.f).gapSize(2.f).alignItems(Align::Center), [&] {
                emitToolIconButton(L"search", L"搜索当前目录 (Ctrl+F)", false,
                                   s.searchOpen || !s.searchQuery.empty(), [sp] {
                                       if (sp->searchOpen) {
                                           sp->searchOpen = false;
                                           if (!sp->searchQuery.empty()) {
                                               sp->searchQuery.clear();
                                               rebuildRows(*sp);
                                           }
                                           refocusList(sp);
                                       } else {
                                           sp->searchOpen = true;
                                       }
                                       requestCompose();
                                   });
                emitToolIconButton(L"folder-plus", L"新建文件夹", false, s.newFolderOpen, [sp] {
                    sp->newFolderOpen = !sp->newFolderOpen;
                    sp->newFolderName.clear();
                    sp->newFolderError.clear();
                    if (!sp->newFolderOpen) refocusList(sp);
                    requestCompose();
                });
                emitToolIconButton(s.showHidden ? L"eye" : L"eye-off",
                                   s.showHidden ? L"隐藏隐藏文件 (Ctrl+H)" : L"显示隐藏文件 (Ctrl+H)",
                                   false, s.showHidden, [sp] {
                                       sp->showHidden = !sp->showHidden;
                                       rebuildRows(*sp);
                                       requestCompose();
                                   });
                emitToolIconButton(L"refresh", L"刷新 (F5)", showLoadingOverlay(s), false, [sp] { refreshDir(sp); });
            });

            Box(Modifier{}.fixedWidth(1.f).fixedHeight(16.f).background(Tok::color(Tk::kColorBorderLighter)));

            Row(Modifier{}.alignItems(Align::Center), [&] {
                emitCaptionButton(false, [] { windowToggleMaximize(); });
                emitCaptionButton(true, [sp] {
                    finish(*sp, true);
                    requestCompose();
                });
            });
        });
}

void emitInlineBars(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    const FontSpec xsFont = makeFont(Tk::kFontSizeXs);

    if (s.pathEditing && s.pathInvalid) {
        Key(kKeyPathErr, [&] {
            Row(Modifier{}.fillMaxWidth().padding(14.f, 5.f).gapSize(6.f).alignItems(Align::Center)
                    .background(Tok::color(Tk::kColorDangerSubtle)),
                [&] {
                    Icon(IconProps{ .size = 13.f, .color = Tk::kColorDanger, .name = L"alert-circle" });
                    Text(TextProps{ .content = L"目录不存在或无法访问，请检查路径后重试",
                                    .color = Tk::kColorDanger,
                                    .wrap = false,
                                    .fontSpec = &xsFont });
                });
        });
    }

    if (s.searchOpen) {
        Key(kKeySearchBar, [&] {
            Row(Modifier{}.fillMaxWidth().padding(12.f, 4.f, 10.f, 6.f).gapSize(8.f).alignItems(Align::Center), [&] {
                Input(InputProps{ .value = s.searchQuery,
                                  .placeholder = L"搜索当前目录中的文件或文件夹…",
                                  .onChange = [sp](std::wstring value) {
                                      sp->searchQuery = std::move(value);
                                      rebuildRows(*sp);
                                      requestCompose();
                                  },
                                  .clearable = true,
                                  .prefixIcon = L"search",
                                  .size = ControlSize::Sm,
                                  .onKeyDown = [sp](Event& e) -> bool {
                                      if (e.vk == Key::kEscape) {
                                          sp->searchOpen = false;
                                          if (!sp->searchQuery.empty()) {
                                              sp->searchQuery.clear();
                                              rebuildRows(*sp);
                                          }
                                          requestCompose();
                                          refocusList(sp);
                                          return true;
                                      }
                                      return false;
                                  },
                                  .borderless = true,
                                  .autoFocus = true },
                      Modifier{}.growWeight(1.f));
                if (!s.searchQuery.empty()) {
                    Text(TextProps{ .content = std::to_wstring(s.rows.size()) + L" 项匹配",
                                    .color = Tk::kColorTextSecondary,
                                    .wrap = false,
                                    .fontSpec = &xsFont });
                }
                Button(ButtonProps{ .type = ButtonType::Text,
                                    .size = ControlSize::Sm,
                                    .onClick = [sp] {
                                        sp->searchOpen = false;
                                        if (!sp->searchQuery.empty()) {
                                            sp->searchQuery.clear();
                                            rebuildRows(*sp);
                                        }
                                        requestCompose();
                                        refocusList(sp);
                                    },
                                    .iconName = L"close" });
            });
        });
    }

    if (s.newFolderOpen) {
        Key(kKeyNewFolderBar, [&] {
            Column(Modifier{}.fillMaxWidth().padding(12.f, 4.f, 12.f, 6.f).gapSize(4.f), [&] {
                Row(Modifier{}.fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
                    Input(InputProps{ .value = s.newFolderName,
                                      .placeholder = L"输入新文件夹名称…",
                                      .onChange = [sp](std::wstring value) {
                                          sp->newFolderName = std::move(value);
                                          sp->newFolderError.clear();
                                          requestCompose();
                                      },
                                      .onSubmit = [sp] { submitNewFolder(sp); },
                                      .prefixIcon = L"folder-plus",
                                      .size = ControlSize::Sm,
                                      .onKeyDown = [sp](Event& e) -> bool {
                                          if (e.vk == Key::kEscape) {
                                              sp->newFolderOpen = false;
                                              sp->newFolderName.clear();
                                              sp->newFolderError.clear();
                                              requestCompose();
                                              refocusList(sp);
                                              return true;
                                          }
                                          return false;
                                      },
                                      .invalid = !s.newFolderError.empty(),
                                      .borderless = true,
                                      .autoFocus = true },
                          Modifier{}.growWeight(1.f));
                    Button(ButtonProps{ .label = L"创建",
                                        .type = ButtonType::Primary,
                                        .size = ControlSize::Sm,
                                        .disabled = trimSpaces(s.newFolderName).empty(),
                                        .onClick = [sp] { submitNewFolder(sp); } });
                    Button(ButtonProps{ .label = L"取消",
                                        .type = ButtonType::Text,
                                        .size = ControlSize::Sm,
                                        .onClick = [sp] {
                                            sp->newFolderOpen = false;
                                            sp->newFolderName.clear();
                                            sp->newFolderError.clear();
                                            requestCompose();
                                            refocusList(sp);
                                        } });
                });
                if (!s.newFolderError.empty()) {
                    Key(kKeyNewFolderErr, [&] {
                        Text(TextProps{ .content = s.newFolderError,
                                        .color = Tk::kColorDanger,
                                        .wrap = false,
                                        .fontSpec = &xsFont },
                             Modifier{}.padding(4.f, 0.f));
                    });
                }
            });
        });
    }
}

void emitColumnHeader(const std::shared_ptr<Session>& sp) {
    const float leftPad = kListPadX + kRowPadL + (isMultiFileMode(*sp) ? kCheckSlotW : 0.f) + 25.f;
    const float rightPad = kListPadX + kRowPadR;

    Row(Modifier{}.fillMaxWidth().fixedHeight(kColHeaderH).padding(leftPad, 0.f, rightPad, 0.f).gapSize(kColGap)
            .alignItems(Align::Center),
        [&] {
            emitColHeader(L"名称", Align::Start, SortField::Name, sp, Modifier{}.growWeight(1.f));
            emitColHeader(L"修改时间", Align::Start, SortField::Mtime, sp, Modifier{}.fixedWidth(kDateColW));
            emitColHeader(L"大小", Align::End, SortField::Size, sp, Modifier{}.fixedWidth(kSizeColW));
        });
    Box(Modifier{}.fillMaxWidth().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));
}

void emitRow(const std::shared_ptr<Session>& sp, size_t row) {
    Session& s = *sp;
    const fs::DirEntry& entry = s.entries[s.rows[row]];
    const bool dir = isDirLike(entry);
    const bool muted = s.options.mode == FileDialogMode::OpenDirectory && !dir;
    const FileIconSpec icon = fileIconOf(entry);

    auto rv = std::make_shared<FileRowVisual>();
    rv->name = entry.name;
    rv->mtimeText = formatMtime(entry.mtime);
    rv->sizeText = dir ? L"—" : formatSize(entry.size);
    rv->iconName = icon.name;
    rv->iconColor = Tok::color(icon.color);
    rv->nameFont = makeFont(Tk::kFontSizeBase, dir ? 500 : 400);
    rv->metaFont = makeMono(11.5f);
    rv->isDir = dir;
    rv->selected = s.selected[row] != 0;
    rv->cursor = row == s.cursor && !muted;
    rv->muted = muted;
    rv->hidden = entry.hidden;
    rv->multiSlot = isMultiFileMode(s);

    Semantics sem;
    sem.role = Role::ListItem;
    sem.label = entry.name;
    sem.selected = rv->selected;
    sem.disabled = muted;

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.visual = rv;
    spec.draw = drawFileRow;
    spec.interactionPaint = muted ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.hitTestable = !muted;
    spec.semantics = &sem;
    spec.onEvent = [sp, row](Event& ev) { return onRowEvent(sp, row, ev); };

    Modifier m = Modifier{}.fillMaxWidth().fixedHeight(kRowH);
    if (!muted) m.cursorShape(CursorShape::Hand);
    Emit(spec, std::move(m));
}

void emitEmptyIconBadge(const wchar_t* iconName, TokenId iconColor, TokenId bgColor) {
    Column(Modifier{}.fixedWidth(52.f).fixedHeight(52.f).radius(26.f)
               .background(Tok::color(bgColor))
               .alignItems(Align::Center).justifyContent(Justify::Center),
           [&] {
               Icon(IconProps{ .size = 24.f, .color = iconColor, .name = iconName });
           });
}

void emitEmptyState(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    const FontSpec titleFont = makeFont(Tk::kFontSizeBase, 500);
    const FontSpec subFont = makeFont(Tk::kFontSizeXs);

    // 占满整个右侧列表区，确保图标、文案与按钮始终水平+垂直严格居中
    Column(Modifier{}.fillMaxSize().gapSize(10.f).alignItems(Align::Center).justifyContent(Justify::Center)
               .padding(24.f),
           [&] {
               // 首次加载宽限期内保持干净空白，避免一闪而过的“此目录为空”或加载动画
               if (s.loading && !s.hasLoadedOnce) {
                   if (showLoadingOverlay(s)) {
                       Key(7001, [&] {
                           PaintBox(PaintBoxProps{ .measure = [](const Constraints&) { return Size{ 28.f, 28.f }; },
                                                   .paint = paintLoadingSpinner });
                           Text(TextProps{ .content = L"正在读取目录…",
                                           .color = Tk::kColorTextSecondary,
                                           .wrap = false,
                                           .fontSpec = &titleFont });
                       });
                   }
                   return;
               }
               if (s.timedOut) {
                   Key(7002, [&] {
                       emitEmptyIconBadge(L"clock", Tk::kColorWarning, Tk::kColorWarningSubtle);
                       Text(TextProps{ .content = L"读取目录超时",
                                       .color = Tk::kColorTextPrimary,
                                       .wrap = false,
                                       .fontSpec = &titleFont });
                       Text(TextProps{ .content = L"该网络或外接路径响应过慢，可重试或返回上一级",
                                       .color = Tk::kColorTextSecondary,
                                       .wrap = false,
                                       .fontSpec = &subFont });
                       Row(Modifier{}.gapSize(8.f).padding(0.f, 4.f), [&] {
                           Button(ButtonProps{ .label = L"重试", .size = ControlSize::Sm,
                                               .onClick = [sp] { refreshDir(sp); } });
                           Button(ButtonProps{ .label = L"返回上一级",
                                               .type = ButtonType::Text,
                                               .size = ControlSize::Sm,
                                               .onClick = [sp] { goUp(sp); } });
                       });
                   });
                   return;
               }
               if (!s.error.empty()) {
                   Key(7003, [&] {
                       emitEmptyIconBadge(L"alert-circle", Tk::kColorDanger, Tk::kColorDangerSubtle);
                       Text(TextProps{ .content = s.error,
                                       .color = Tk::kColorTextPrimary,
                                       .align = Align::Center,
                                       .fontSpec = &titleFont });
                       Row(Modifier{}.gapSize(8.f).padding(0.f, 4.f), [&] {
                           Button(ButtonProps{ .label = L"重试", .size = ControlSize::Sm,
                                               .onClick = [sp] { refreshDir(sp); } });
                           Button(ButtonProps{ .label = L"返回上一级",
                                               .type = ButtonType::Text,
                                               .size = ControlSize::Sm,
                                               .onClick = [sp] { goUp(sp); } });
                       });
                   });
                   return;
               }
               if (!trimSpaces(s.searchQuery).empty()) {
                   Key(7004, [&] {
                       emitEmptyIconBadge(L"file-search", Tk::kColorTextSecondary, Tk::kColorBgPage);
                       Text(TextProps{ .content = L"未找到匹配「" + trimSpaces(s.searchQuery) + L"」的项目",
                                       .color = Tk::kColorTextPrimary,
                                       .wrap = false,
                                       .fontSpec = &titleFont });
                       Text(TextProps{ .content = L"可尝试调整关键字或清除搜索条件",
                                       .color = Tk::kColorTextSecondary,
                                       .wrap = false,
                                       .fontSpec = &subFont });
                       Button(ButtonProps{ .label = L"清除搜索",
                                           .type = ButtonType::Default,
                                           .size = ControlSize::Sm,
                                           .onClick = [sp] {
                                               sp->searchQuery.clear();
                                               rebuildRows(*sp);
                                               requestCompose();
                                           } },
                              Modifier{}.padding(0.f, 2.f));
                   });
                   return;
               }
               if (!s.entries.empty() && !currentFilterExtension(s).empty()) {
                   Key(7005, [&] {
                       emitEmptyIconBadge(L"filter", Tk::kColorTextSecondary, Tk::kColorBgPage);
                       Text(TextProps{ .content = L"当前类型过滤下没有匹配的文件",
                                       .color = Tk::kColorTextPrimary,
                                       .wrap = false,
                                       .fontSpec = &titleFont });
                       Text(TextProps{ .content = L"该目录中共有 " + std::to_wstring(s.entries.size()) +
                                                  L" 个其他项目，可切换为查看全部文件",
                                       .color = Tk::kColorTextSecondary,
                                       .wrap = false,
                                       .fontSpec = &subFont });
                       Button(ButtonProps{ .label = L"显示所有文件",
                                           .type = ButtonType::Default,
                                           .size = ControlSize::Sm,
                                           .onClick = [sp] {
                                               sp->filterIndex = sp->filterItems.size() - 1;
                                               syncFilterMenuIcons(*sp);
                                               rebuildRows(*sp);
                                               requestCompose();
                                           } },
                              Modifier{}.padding(0.f, 2.f));
                   });
                   return;
               }
               Key(7006, [&] {
                   emitEmptyIconBadge(L"folder-open", Tk::kColorTextPlaceholder, Tk::kColorBgPage);
                   Text(TextProps{ .content = L"此目录为空",
                                   .color = Tk::kColorTextSecondary,
                                   .wrap = false,
                                   .fontSpec = &titleFont });
               });
           });
}

void emitList(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    VirtualListProps props;
    props.itemCount = s.rows.size();
    props.itemSize = kRowH;
    props.gap = kRowGap;
    props.offset = s.scroll;
    props.onScroll = [sp](float value) {
        sp->scroll = value;
        requestCompose();
    };
    props.item = [sp](size_t index) { emitRow(sp, index); };
    props.empty = [sp] { emitEmptyState(sp); };

    const bool floatingLoading = showLoadingOverlay(s) && s.hasLoadedOnce;

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Stack;
    spec.focusable = true;
    spec.hitTestable = true;
    spec.customFocusRing = true;  // 列表内用行指示器表达焦点，外沿不再叠额外焦框
    spec.onEvent = [sp](Event& ev) { return onListKey(sp, ev); };
    s.listRef = Emit(spec, Modifier{}.fillMaxWidth().growWeight(1.f).alignItems(Align::Center)
                         .justifyContent(Justify::Center),
                     [props, floatingLoading] {
                         VirtualList(props, Modifier{}.fillMaxSize().padding(kListPadX, 4.f));
                         if (floatingLoading) {
                             // 仅慢速路径超过 180ms 时叠加居中轻量浮层胶囊，不卸载列表、不引起界面跳动
                             const FontSpec xsFont = makeFont(Tk::kFontSizeXs, 500);
                             Row(Modifier{}.padding(14.f, 8.f).gapSize(8.f).alignItems(Align::Center)
                                     .background(Tok::color(Tk::kColorBgCard))
                                     .border(Tok::color(Tk::kColorBorderBase), 1.f)
                                     .radius(Tok::number(Tk::kRadiusLg)),
                                 [&] {
                                     PaintBox(PaintBoxProps{
                                         .measure = [](const Constraints&) { return Size{ 16.f, 16.f }; },
                                         .paint = paintLoadingSpinner });
                                     Text(TextProps{ .content = L"正在读取目录…",
                                                     .color = Tk::kColorTextSecondary,
                                                     .wrap = false,
                                                     .fontSpec = &xsFont });
                                 });
                         }
                     });
}

void emitSaveSection(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    if (s.options.mode != FileDialogMode::SaveFile) return;
    const FontSpec labelFont = makeFont(Tk::kFontSizeSm, 500);
    const FontSpec xsFont = makeFont(Tk::kFontSizeXs);

    if (s.overwriteConfirming) {
        Key(kKeyOverwriteBar, [&] {
            Row(Modifier{}.fillMaxWidth().padding(14.f, 8.f).gapSize(8.f).alignItems(Align::Center)
                    .background(Tok::color(Tk::kColorWarningSubtle)),
                [&] {
                    Icon(IconProps{ .size = 15.f, .color = Tk::kColorWarning, .name = L"warning" });
                    Text(TextProps{ .content = L"文件「" + s.overwriteLabel + L"」已存在，是否覆盖？",
                                    .color = Tk::kColorTextPrimary,
                                    .ellipsis = true,
                                    .wrap = false,
                                    .fontSpec = &labelFont },
                         Modifier{}.growWeight(1.f));
                    Button(ButtonProps{ .label = L"取消",
                                        .type = ButtonType::Text,
                                        .size = ControlSize::Sm,
                                        .onClick = [sp] {
                                            sp->overwriteConfirming = false;
                                            requestCompose();
                                        } });
                    Button(ButtonProps{ .label = L"覆盖",
                                        .type = ButtonType::Danger,
                                        .size = ControlSize::Sm,
                                        .onClick = [sp] {
                                            finishWithResult(*sp, { sp->overwriteTarget });
                                            requestCompose();
                                        } });
                });
        });
    }

    Key(kKeySaveNameBar, [&] {
        Box(Modifier{}.fillMaxWidth().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));
        Column(Modifier{}.fillMaxWidth().padding(14.f, 8.f).gapSize(4.f), [&] {
            Row(Modifier{}.fillMaxWidth().gapSize(10.f).alignItems(Align::Center), [&] {
                Text(TextProps{ .content = L"文件名",
                                .color = Tk::kColorTextSecondary,
                                .wrap = false,
                                .fontSpec = &labelFont });
                Input(InputProps{ .value = s.saveName,
                                  .placeholder = L"输入要保存的文件名…",
                                  .onChange = [sp](std::wstring value) {
                                      sp->saveName = std::move(value);
                                      sp->saveError.clear();
                                      sp->overwriteConfirming = false;
                                      requestCompose();
                                  },
                                  .onSubmit = [sp] { tryConfirmSave(sp); },
                                  .clearable = true,
                                  .size = ControlSize::Md,
                                  .invalid = !s.saveError.empty(),
                                  .borderless = true },
                      Modifier{}.growWeight(1.f));
            });
            if (!s.saveError.empty()) {
                Key(kKeySaveErr, [&] {
                    Text(TextProps{ .content = s.saveError,
                                    .color = Tk::kColorDanger,
                                    .wrap = false,
                                    .fontSpec = &xsFont },
                         Modifier{}.padding(48.f, 0.f, 0.f, 0.f));
                });
            }
        });
    });
}

void emitFooter(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    const std::wstring summary = statusSummaryText(s);
    const std::wstring actionLabel = confirmLabel(s);
    const bool can = canConfirm(s);
    const FontSpec xsFont = makeFont(Tk::kFontSizeXs);

    Box(Modifier{}.fillMaxWidth().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));
    Row(Modifier{}.fillMaxWidth().fixedHeight(kFooterH).padding(14.f, 0.f).gapSize(8.f).alignItems(Align::Center),
        [&] {
            Text(TextProps{ .content = summary,
                            .color = Tk::kColorTextSecondary,
                            .ellipsis = true,
                            .wrap = false,
                            .fontSpec = &xsFont },
                 Modifier{}.growWeight(1.f));

            if (s.options.mode != FileDialogMode::OpenDirectory && !s.filterItems.empty()) {
                const std::wstring filterLabel = s.filterItems[s.filterIndex].label;
                Dropdown(DropdownProps{ .items = &s.filterItems,
                                        .placement = Placement::AboveEnd,
                                        .onCommand = [sp](std::wstring key) {
                                            const size_t idx = static_cast<size_t>(std::stoul(key));
                                            if (idx >= sp->filterItems.size() || idx == sp->filterIndex) return;
                                            sp->filterIndex = idx;
                                            syncFilterMenuIcons(*sp);
                                            rebuildRows(*sp);
                                            requestCompose();
                                        } },
                         [filterLabel] {
                             auto fv = std::make_shared<FilterTriggerVisual>();
                             fv->label = filterLabel;
                             fv->font = makeFont(Tk::kFontSizeSm);

                             EmitSpec trig;
                             trig.visual = fv;
                             trig.measure = measureFilterTrigger;
                             trig.draw = drawFilterTrigger;
                             trig.interactionPaint = InteractionPaintPolicy::Animated;
                             Emit(trig, Modifier{}.cursorShape(CursorShape::Hand));
                         });
            }

            Button(ButtonProps{ .label = L"取消",
                                .type = ButtonType::Text,
                                .onClick = [sp] {
                                    finish(*sp, true);
                                    requestCompose();
                                } });
            Button(ButtonProps{ .label = actionLabel,
                                .type = ButtonType::Primary,
                                .disabled = !can,
                                .onClick = [sp] { triggerConfirm(sp); } });
        });
}

bool onGlobalKey(const std::shared_ptr<Session>& sp, Event& e) {
    if (e.type != EventType::KeyDown) return false;
    Session& s = *sp;

    if (e.vk == Key::kEscape) {
        if (s.overwriteConfirming) {
            s.overwriteConfirming = false;
            requestCompose();
            return true;
        }
        if (s.newFolderOpen) {
            s.newFolderOpen = false;
            s.newFolderName.clear();
            s.newFolderError.clear();
            requestCompose();
            refocusList(sp);
            return true;
        }
        if (s.pathEditing) {
            s.pathEditing = false;
            s.pathText = s.path;
            s.pathInvalid = false;
            requestCompose();
            refocusList(sp);
            return true;
        }
        if (s.searchOpen) {
            s.searchOpen = false;
            if (!s.searchQuery.empty()) {
                s.searchQuery.clear();
                rebuildRows(s);
            }
            requestCompose();
            refocusList(sp);
            return true;
        }
        finish(s, true);
        requestCompose();
        return true;
    }

    if (e.vk == Key::kF5) {
        refreshDir(sp);
        return true;
    }
    if (e.alt && e.vk == Key::kLeft) {
        goBack(sp);
        return true;
    }
    if (e.alt && e.vk == Key::kRight) {
        goForward(sp);
        return true;
    }
    if (e.alt && e.vk == Key::kUp) {
        goUp(sp);
        return true;
    }
    if (e.ctrl && e.vk == 'L') {
        s.pathEditing = true;
        s.pathText = s.path;
        s.pathInvalid = false;
        requestCompose();
        return true;
    }
    if (e.ctrl && e.vk == 'F') {
        s.searchOpen = true;
        requestCompose();
        return true;
    }
    if (e.ctrl && e.vk == 'H') {
        s.showHidden = !s.showHidden;
        rebuildRows(s);
        requestCompose();
        return true;
    }
    return false;
}

void emitRoot(const std::shared_ptr<Session>& sp) {
    Session& s = *sp;
    if (!s.keysReady) {
        s.keysReady = true;
        setGlobalKeyHandler([sp](Event& e) { return onGlobalKey(sp, e); });
    }
    // 首帧在对话框自身窗口上下文里启动初始枚举，避免未开窗就起线程，也避免首帧闪空态
    if (!s.started) {
        s.started = true;
        startListing(sp, s.path);
    }

    takePending(sp);
    tickLoading(sp);

    // 扁平双栏满铺窗口：左侧位置栏 + 单条细分隔线 + 右侧主工作画布（无卡片嵌套、无冗余外框）
    Row(Modifier{}.fillMaxSize().alignItems(Align::Stretch), [&] {
        emitSidebar(sp);
        Box(Modifier{}.fixedWidth(1.f).fillMaxHeight().background(Tok::color(Tk::kColorBorderLighter)));
        Column(Modifier{}.growWeight(1.f).fillMaxHeight().background(Tok::color(Tk::kColorBgCard)), [&] {
            emitTopBar(sp);
            emitInlineBars(sp);
            emitColumnHeader(sp);
            emitList(sp);
            emitSaveSection(sp);
            emitFooter(sp);
        });
    });

    if (!s.focusRequested) {
        s.focusRequested = true;
        refocusList(sp);
    }
}

}  // namespace

std::vector<std::wstring> showFileDialog(const FileDialogOptions& options) {
    if (currentWindow() == nullptr) {
        logMessage(LogLevel::Warn, "ui   ", "showFileDialog: 没有当前窗口");
        return {};
    }
    auto session = std::make_shared<Session>();
    session->options = options;
    session->places = fs::listQuickPlaces();
    session->volumes = fs::listVolumes();
    session->saveName = options.defaultName;
    buildFilterItems(*session);

    std::wstring start = options.initialDir.empty() ? fs::homeDir() : options.initialDir;
    if (!fs::isDirectory(start)) start = fs::homeDir();
    session->path = fs::normalize(start);
    session->pathText = session->path;
    session->history.push_back(session->path);
    session->historyIndex = 0;

    // 独立窗口 + 自绘标题栏：尺寸、最大化与缩放都交给窗口系统（06 §10）
    ModalWindowRequest request;
    request.config.title = !options.title.empty() ? options.title : defaultTitleOf(options.mode);
    request.config.size = { options.width > 0.f ? options.width : 860.f,
                            options.height > 0.f ? options.height : 600.f };
    request.config.customChrome = true;
    request.config.resizable = true;
    request.config.placement = WindowPlacement::Center;
    request.root = [session] { emitRoot(session); };
    request.done = [session] { return session->finished.load(std::memory_order_acquire); };

    const bool ran = runModalWindow(std::move(request));
    // 无论正常确认、取消还是外部强制关闭窗口，退出模态循环后统一置 finished 并推进请求序号
    session->finished.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(session->mutex);
        ++session->requestId;
        session->hasPending = false;
    }
    session->cv.notify_all();
    if (!ran) {
        logMessage(LogLevel::Warn, "ui   ", "showFileDialog: 当前无法打开（不在事件回调里，或已有对话框在运行）");
        return {};
    }
    return session->result;
}

}  // namespace el::ui
