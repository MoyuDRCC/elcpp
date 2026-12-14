// Win32 托盘实现：一个隐藏宿主窗口承载 Shell_NotifyIcon 的回调与原生菜单。
// 宿主窗口独立于业务窗口：托盘必须在"没有窗口 / 窗口全部隐藏"时工作（06 §9）。
#include "el/plat/platform.h"
#include "plat_win_internal.h"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kTrayClass[] = L"ElcppTrayHost";
constexpr UINT kTrayId = 1;

// 平台层内部错误直接进调试输出（托盘不链接核心日志实现）
void logError(const wchar_t* text) {
    OutputDebugStringW(L"[plat] error: ");
    OutputDebugStringW(text);
    OutputDebugStringW(L"\n");
}

// explorer.exe 重启后任务栏会广播 TaskbarCreated：收到就重挂图标，否则图标永久消失
UINT taskbarCreatedMessage() {
    static const UINT message = RegisterWindowMessageW(L"TaskbarCreated");
    return message;
}

class TrayWin final : public el::Tray {
public:
    TrayWin(const el::TrayConfig& cfg, void* platform);
    ~TrayWin() override;

    bool init();

    void setTooltip(std::wstring_view tooltip) override;
    void setIcon(std::wstring_view iconFile) override;
    void setIconRgba(el::RgbaImageView image) override;
    void setBadgeDot(el::Color color) override;
    void clearBadgeDot() override;
    void setMenu(std::vector<el::TrayMenuItem> menu) override;

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    void handleCallback(LPARAM lp);
    void showMenu();
    bool addIcon();
    void copyTooltip(std::wstring_view tooltip);
    HICON loadIconAndExtractBase(std::wstring_view iconFile, bool* owned, el::RgbaImage* outBase) const;
    void applyIconWithBadge(bool notify);
    void destroyIconIfOwned();

    NOTIFYICONDATAW data_{};
    HWND hwnd_ = nullptr;
    void* platform_ = nullptr;
    void* user_ = nullptr;
    void (*onCommand_)(void*, int) = nullptr;
    void (*onActivate_)(void*) = nullptr;
    std::wstring iconFile_;
    std::wstring initialTooltip_;
    std::vector<el::TrayMenuItem> menu_;
    el::RgbaImage baseRgba_;
    bool customRgba_ = false;
    std::optional<el::Color> badgeDot_;
    HICON icon_ = nullptr;
    bool ownsIcon_ = false;
    bool added_ = false;
    bool initialized_ = false;
    bool inMenu_ = false;
    bool* destroyedInMenu_ = nullptr;
};

TrayWin::TrayWin(const el::TrayConfig& cfg, void* platform)
    : platform_(platform),
      user_(cfg.user),
      onCommand_(cfg.onCommand),
      onActivate_(cfg.onActivate),
      iconFile_(cfg.iconFile),
      initialTooltip_(cfg.tooltip),
      menu_(cfg.menu) {}

bool TrayWin::init() {
    // 窗口类与宿主窗口：不可见、不进任务栏，只用来收托盘回调与挂菜单
    static const bool classRegistered = [] {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &TrayWin::wndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kTrayClass;
        return RegisterClassExW(&wc) != 0;
    }();
    if (!classRegistered) {
        logError(L"RegisterClassExW for tray failed");
        return false;
    }

    hwnd_ = CreateWindowExW(0, kTrayClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (!hwnd_) {
        logError(L"CreateWindowExW for tray failed");
        return false;
    }

    // 提权进程默认被 UIPI 拦截来自非提权 explorer.exe 的 TaskbarCreated 广播：显式放行
    if (const UINT taskbarCreated = taskbarCreatedMessage(); taskbarCreated != 0) {
        ChangeWindowMessageFilterEx(hwnd_, taskbarCreated, MSGFLT_ALLOW, nullptr);
    }

    icon_ = loadIconAndExtractBase(iconFile_, &ownsIcon_, &baseRgba_);
    data_.cbSize = sizeof(data_);
    data_.hWnd = hwnd_;
    data_.uID = kTrayId;
    data_.uCallbackMessage = elc::kTrayMessage;
    data_.hIcon = icon_;
    copyTooltip(initialTooltip_);
    if (!addIcon()) return false;

    initialized_ = true;
    return true;
}

TrayWin::~TrayWin() {
    // 嵌套菜单循环进行中析构时通知栈帧立即中止，并用 EndMenu 退出 TrackPopupMenuEx 避免 UAF
    if (destroyedInMenu_) *destroyedInMenu_ = true;
    if (inMenu_) EndMenu();
    if (added_ && hwnd_) Shell_NotifyIconW(NIM_DELETE, &data_);
    destroyIconIfOwned();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    // 仅在 init() 成功后才递减平台托盘计数，避免失败析构误扣减其他存活托盘
    if (initialized_ && platform_) elc::releaseTray(platform_);
}

void TrayWin::copyTooltip(std::wstring_view tooltip) {
    if (tooltip.empty()) {
        data_.szTip[0] = L'\0';
        return;
    }
    size_t count = tooltip.size() < 127 ? tooltip.size() : 127;
    // 避免把 UTF-16 代理对从中间截断
    if (count == 127 && count < tooltip.size() &&
        tooltip[count - 1] >= 0xD800 && tooltip[count - 1] <= 0xDBFF) {
        --count;
    }
    std::wmemcpy(data_.szTip, tooltip.data(), count);
    data_.szTip[count] = L'\0';
}

HICON TrayWin::loadIconAndExtractBase(std::wstring_view iconFile, bool* owned, el::RgbaImage* outBase) const {
    if (owned) *owned = false;
    const int cx = std::max(16, GetSystemMetrics(SM_CXSMICON));
    const int cy = std::max(16, GetSystemMetrics(SM_CYSMICON));
    if (!iconFile.empty()) {
        const std::wstring path(iconFile);
        // .ico 与 .png 等统一经 WIC 提取基础 RGBA 缓冲，同时按托盘 DPI 尺度生成 HICON
        el::RgbaImage wicBase = elc::loadImageFileRgbaWic(path, cx, cy);
        HICON icon = static_cast<HICON>(LoadImageW(nullptr, path.c_str(), IMAGE_ICON, cx, cy, LR_LOADFROMFILE));
        if (icon) {
            if (outBase) *outBase = !wicBase.empty() ? std::move(wicBase) : elc::extractHiconRgba(icon, cx, cy);
            if (owned) *owned = true;
            return icon;
        }
        if (!wicBase.empty()) {
            HICON fromWic = elc::createHiconFromRgba(wicBase.view());
            if (fromWic) {
                if (outBase) *outBase = std::move(wicBase);
                if (owned) *owned = true;
                return fromWic;
            }
        }
        logError(L"tray icon file load failed");
    }
    // 未显式传 iconFile 时回退 EXE 内嵌图标或系统默认图标，并提取基础 RGBA 供角标合成
    if (HICON appIcon = elc::loadExecutableIcon(cx, cy)) {
        if (outBase) *outBase = elc::extractHiconRgba(appIcon, cx, cy);
        if (owned) *owned = true;
        return appIcon;
    }
    HICON defIcon = LoadIconW(nullptr, IDI_APPLICATION);
    if (outBase) *outBase = elc::extractHiconRgba(defIcon, cx, cy);
    return defIcon;
}

void TrayWin::applyIconWithBadge(bool notify) {
    bool nextOwned = false;
    HICON next = nullptr;
    if (!baseRgba_.empty() && (customRgba_ || badgeDot_.has_value())) {
        el::RgbaImage composed = baseRgba_;
        if (badgeDot_.has_value()) elc::compositeBadgeDotRgba(composed, *badgeDot_);
        next = elc::createHiconFromRgba(composed.view());
        nextOwned = (next != nullptr);
    }
    if (!next) {
        if (customRgba_ && !baseRgba_.empty()) {
            next = elc::createHiconFromRgba(baseRgba_.view());
            nextOwned = (next != nullptr);
        } else {
            next = loadIconAndExtractBase(iconFile_, &nextOwned, &baseRgba_);
        }
    }
    destroyIconIfOwned();
    icon_ = next;
    ownsIcon_ = nextOwned;
    data_.hIcon = icon_;
    if (notify && hwnd_ && added_) {
        data_.uFlags = NIF_ICON;
        if (!Shell_NotifyIconW(NIM_MODIFY, &data_)) logError(L"Shell_NotifyIcon icon failed");
    }
}

void TrayWin::destroyIconIfOwned() {
    if (icon_ && ownsIcon_) DestroyIcon(icon_);
    icon_ = nullptr;
    ownsIcon_ = false;
}

bool TrayWin::addIcon() {
    // 首次挂图标与任务栏重建后重挂共用：字段标志按完整集重置（setIcon/setTooltip 会改 uFlags）
    data_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    if (!Shell_NotifyIconW(NIM_ADD, &data_)) {
        logError(L"Shell_NotifyIcon NIM_ADD failed");
        return false;
    }
    added_ = true;
    return true;
}

void TrayWin::setTooltip(std::wstring_view tooltip) {
    copyTooltip(tooltip);
    data_.uFlags = NIF_TIP;
    if (!hwnd_ || !added_) return;
    if (!Shell_NotifyIconW(NIM_MODIFY, &data_)) logError(L"Shell_NotifyIcon tooltip failed");
}

void TrayWin::setIcon(std::wstring_view iconFile) {
    iconFile_.assign(iconFile);
    customRgba_ = false;
    bool nextOwned = false;
    HICON next = loadIconAndExtractBase(iconFile_, &nextOwned, &baseRgba_);
    destroyIconIfOwned();
    icon_ = next;
    ownsIcon_ = nextOwned;
    data_.hIcon = icon_;
    if (badgeDot_.has_value() && !baseRgba_.empty()) {
        applyIconWithBadge(true);
        return;
    }
    data_.uFlags = NIF_ICON;
    if (!hwnd_ || !added_) return;
    if (!Shell_NotifyIconW(NIM_MODIFY, &data_)) logError(L"Shell_NotifyIcon icon failed");
}

void TrayWin::setIconRgba(el::RgbaImageView image) {
    if (image.empty()) return;
    baseRgba_.width = image.width;
    baseRgba_.height = image.height;
    const size_t bytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4u;
    baseRgba_.rgba.assign(image.data, image.data + bytes);
    customRgba_ = true;
    applyIconWithBadge(true);
}

void TrayWin::setBadgeDot(el::Color color) {
    badgeDot_ = color;
    applyIconWithBadge(true);
}

void TrayWin::clearBadgeDot() {
    if (!badgeDot_.has_value()) return;
    badgeDot_.reset();
    applyIconWithBadge(true);
}

void TrayWin::setMenu(std::vector<el::TrayMenuItem> menu) { menu_ = std::move(menu); }

void TrayWin::showMenu() {
    if (inMenu_ || menu_.empty() || !hwnd_) return;
    // 拷贝菜单快照：TrackPopupMenuEx 期间跑嵌套消息循环，外部可能异步调用 setMenu 修改 menu_
    const std::vector<el::TrayMenuItem> items = menu_;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = 0; i < items.size(); ++i) {
        const el::TrayMenuItem& item = items[i];
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        if (item.separator) {
            mii.fMask = MIIM_FTYPE;
            mii.fType = MFT_SEPARATOR;
        } else {
            mii.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STRING | MIIM_STATE;
            mii.wID = static_cast<UINT>(i + 1);
            mii.fType = MFT_STRING;
            // InsertMenuItemW + MFS_DEFAULT 才是 Win32 官方支持的菜单加粗标志（AppendMenuW 的 MF_DEFAULT 无效）
            mii.fState = item.enabled ? MFS_ENABLED : MFS_GRAYED;
            if (item.bold) mii.fState |= MFS_DEFAULT;
            mii.dwTypeData = const_cast<LPWSTR>(item.label.c_str());
        }
        InsertMenuItemW(menu, static_cast<UINT>(i), TRUE, &mii);
    }

    inMenu_ = true;
    bool destroyed = false;
    destroyedInMenu_ = &destroyed;
    const HWND hwnd = hwnd_;

    POINT pt{};
    GetCursorPos(&pt);
    // 必须先把宿主窗口拉到前台，否则点菜单外面菜单不会收起（Win32 托盘的既有行为）
    SetForegroundWindow(hwnd);
    const int chosen = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, hwnd,
                                        nullptr);
    DestroyMenu(menu);
    if (destroyed) return;
    destroyedInMenu_ = nullptr;
    inMenu_ = false;
    if (hwnd_) PostMessageW(hwnd_, WM_NULL, 0, 0);   // 修正菜单残留：不补这条，某些系统上菜单会一直挂着

    if (chosen > 0 && static_cast<size_t>(chosen) <= items.size()) {
        const el::TrayMenuItem& picked = items[static_cast<size_t>(chosen) - 1];
        if (!picked.separator && picked.enabled && onCommand_) {
            auto* cmd = onCommand_;
            void* user = user_;
            const int command = picked.command;
            cmd(user, command);
        }
    }
}

void TrayWin::handleCallback(LPARAM lp) {
    switch (LOWORD(lp)) {
    case WM_LBUTTONUP:
        if (onActivate_) {
            auto* cb = onActivate_;
            void* user = user_;
            cb(user);
        }
        break;
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU:
        showMenu();
        break;
    default:
        break;
    }
}

LRESULT CALLBACK TrayWin::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<TrayWin*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        if (msg == WM_NCCREATE) {
            auto* created = static_cast<TrayWin*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            created->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
    case elc::kTrayMessage:
        self->handleCallback(lp);
        return 0;
    case WM_NCDESTROY:
        self->hwnd_ = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_COMMAND:
        // 菜单走 TPM_RETURNCMD，不会到这里；保留给将来的交互项
        return 0;
    default: {
        // 任务栏重建（explorer.exe 重启）：重新按当前系统指标加载图标并重挂，否则托盘永久消失
        const UINT taskbarCreated = taskbarCreatedMessage();
        if (taskbarCreated != 0 && msg == taskbarCreated) {
            if (!self->customRgba_) {
                bool nextOwned = false;
                HICON next = self->loadIconAndExtractBase(self->iconFile_, &nextOwned, &self->baseRgba_);
                if (self->badgeDot_.has_value()) {
                    if (next && nextOwned) DestroyIcon(next);
                    self->applyIconWithBadge(false);
                } else if (next) {
                    self->destroyIconIfOwned();
                    self->icon_ = next;
                    self->ownsIcon_ = nextOwned;
                    self->data_.hIcon = self->icon_;
                }
            } else {
                self->applyIconWithBadge(false);
            }
            self->addIcon();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    }
}

}  // namespace

namespace elc {

namespace {

struct FirstIconQuery {
    int width = 0;
    int height = 0;
    HICON icon = nullptr;
};

BOOL CALLBACK enumFirstGroupIcon(HMODULE hMod, LPCWSTR, LPWSTR name, LONG_PTR lParam) {
    auto* q = reinterpret_cast<FirstIconQuery*>(lParam);
    q->icon = static_cast<HICON>(LoadImageW(hMod, name, IMAGE_ICON, q->width, q->height, LR_DEFAULTCOLOR));
    return q->icon == nullptr ? TRUE : FALSE;
}

}  // namespace

HICON loadExecutableIcon(int width, int height) {
    FirstIconQuery q{ width, height, nullptr };
    EnumResourceNamesW(GetModuleHandleW(nullptr), RT_GROUP_ICON, &enumFirstGroupIcon,
                       reinterpret_cast<LONG_PTR>(&q));
    return q.icon;
}

el::Tray* createTray(const el::TrayConfig& cfg, void* platform) {
    auto* tray = new TrayWin(cfg, platform);
    if (!tray->init()) {
        delete tray;
        return nullptr;
    }
    return tray;
}

}  // namespace elc
