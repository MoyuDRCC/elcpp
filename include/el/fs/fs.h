// 文件系统抽象（06 §10）：文件对话框需要的最小面——目录枚举、卷/挂载点、常用位置、路径运算。
// 约定：只枚举一层，不递归、不跟随符号链接；失败通过 error 返回可读原因，不抛异常、不阻塞重试。
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace el::fs {

enum class EntryKind : uint8_t { File, Directory, Symlink, Other };

struct DirEntry {
    std::wstring name;                  // 文件名，不含路径
    EntryKind kind = EntryKind::Other;
    uint64_t size = 0;                  // 目录填 0
    int64_t mtime = 0;                  // Unix 秒；取不到填 0
    bool hidden = false;                // Windows 看属性位，Linux 看名字前缀 '.'
};

// 一个可进入的根：Windows 是盘符，Linux 是挂载点
struct VolumeInfo {
    std::wstring label;                 // "C:" / "/" / "/media/user/U盘"
    std::wstring path;                  // 传给 listDir 的路径
};

// 侧栏常用位置：带本地化名称与内置图标名（两端一致）
struct QuickPlace {
    std::wstring label;                 // "主目录" / "桌面" / "文档" / "图片" / "下载"
    std::wstring path;                  // 规范化后的目录路径
    std::wstring icon;                  // 内置矢量图标名（home / monitor / file-text / image / download）
};

// 列一层目录；不存在 / 无权限返回 nullopt 并在 error 里写原因。
// 网络路径不可达时同样走 error —— 调用方负责放到后台线程里跑（慢速挂载会长时间阻塞）
std::optional<std::vector<DirEntry>> listDir(const std::wstring& path, std::wstring* error);

std::vector<VolumeInfo> listVolumes();
std::vector<std::wstring> quickPlaces();          // 主目录 / 桌面 / 文档 / 图片 / 下载（不存在的不返回）
std::vector<QuickPlace> listQuickPlaces();        // 同 quickPlaces，附带本地化展示名与图标名
std::wstring homeDir();
std::wstring parentOf(const std::wstring& path);  // 到顶返回自身
std::wstring normalize(const std::wstring& path); // 消掉 ".." 与多余分隔符；Windows 统一反斜杠
bool samePath(const std::wstring& a, const std::wstring& b);  // Windows 不敏感、Linux 敏感
bool isDirectory(const std::wstring& path);       // 跳转前的可读性校验（不抛异常）
bool exists(const std::wstring& path);            // 文件或目录是否存在（不抛异常）
bool createDirectory(const std::wstring& path, std::wstring* error = nullptr);  // 创建单层目录
bool createDirectories(const std::wstring& path, std::wstring* error = nullptr); // 递归创建目录

// ---- 完整文件读写与安全操作（IDE 工程管理用，零异常、错误通过 error 返回） ----
bool readFileBytes(const std::wstring& path, size_t maxBytes, std::string& outBytes,
                   std::wstring* error = nullptr);
// 原子写入：先写入同目录临时文件再替换目标，避免保存中断损毁文件
bool writeFileAtomic(const std::wstring& path, std::string_view bytes, std::wstring* error = nullptr);
bool copyFile(const std::wstring& src, const std::wstring& dst, bool overwrite = true,
              std::wstring* error = nullptr);
bool movePath(const std::wstring& src, const std::wstring& dst, std::wstring* error = nullptr);
bool removeFile(const std::wstring& path, std::wstring* error = nullptr);
bool removeDirRecursive(const std::wstring& path, std::wstring* error = nullptr);
// 移入系统回收站（Windows 走 Shell 回收站，Linux 遵循 FreeDesktop Trash 规范）
bool moveToTrash(const std::wstring& path, std::wstring* error = nullptr);

struct WalkOptions {
    bool includeHidden = true;
    int maxDepth = -1;                      // < 0 表示不限制递归深度
    std::vector<std::wstring> ignoreDirNames; // 跳过的目录名（如 L".git", L"build"）
};

struct WalkEntry {
    std::wstring path;                      // 规范化完整路径
    std::wstring name;                      // 文件或目录名
    EntryKind kind = EntryKind::Other;
    uint64_t size = 0;
    int64_t mtime = 0;
    bool hidden = false;
    int depth = 0;                          // 相对根目录深度（直属子项为 0）
};

// 递归遍历目录树（不跟随目录符号链接防止环路）；visitor 返回 false 时中止遍历
bool walkDir(const std::wstring& root, const WalkOptions& opt,
             const std::function<bool(const WalkEntry&)>& visitor, std::wstring* error = nullptr);

}  // namespace el::fs
