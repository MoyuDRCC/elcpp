// Win32 会话电源宿主、闲置查询、URI Scheme 注册与托盘/窗口 RGBA 图标辅助（R4 平台实现）。
#include "plat_win_internal.h"
#include "badge_composite.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

#ifndef WM_WTSSESSION_CHANGE
#define WM_WTSSESSION_CHANGE 0x02B1
#endif
#ifndef WTS_SESSION_LOCK
#define WTS_SESSION_LOCK 0x7
#endif
#ifndef WTS_SESSION_UNLOCK
#define WTS_SESSION_UNLOCK 0x8
#endif
#ifndef NOTIFY_FOR_THIS_SESSION
#define NOTIFY_FOR_THIS_SESSION 0
#endif

namespace elc {
namespace {

using Microsoft::WRL::ComPtr;

struct SessionHost {
    HWND hwnd = nullptr;
    HMODULE wtsLib = nullptr;
    BOOL(WINAPI* fnRegister)(HWND, DWORD) = nullptr;
    BOOL(WINAPI* fnUnregister)(HWND) = nullptr;
    bool wtsRegistered = false;
    std::function<void(el::Platform::SessionEvent)> callback;

    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<SessionHost*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (self && self->callback) {
            if (msg == WM_WTSSESSION_CHANGE) {
                auto cb = self->callback;
                if (wp == WTS_SESSION_LOCK) {
                    cb(el::Platform::SessionEvent::Locked);
                } else if (wp == WTS_SESSION_UNLOCK) {
                    cb(el::Platform::SessionEvent::Unlocked);
                }
                return 0;
            }
            if (msg == WM_POWERBROADCAST) {
                auto cb = self->callback;
                if (wp == PBT_APMSUSPEND) {
                    cb(el::Platform::SessionEvent::Suspending);
                } else if (wp == PBT_APMRESUMEAUTOMATIC) {
                    cb(el::Platform::SessionEvent::Resumed);
                }
                return TRUE;
            }
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    bool start(std::function<void(el::Platform::SessionEvent)> cb) {
        callback = std::move(cb);
        if (hwnd) return true;
        static const wchar_t kCls[] = L"ElcppWinSessionHost";
        static const bool registered = [] {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &SessionHost::wndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kCls;
            return RegisterClassExW(&wc) != 0;
        }();
        if (!registered) return false;
        // WM_POWERBROADCAST 仅投递给顶层窗口，不能使用 HWND_MESSAGE
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kCls, L"", WS_POPUP, 0, 0, 0, 0,
                               nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hwnd) return false;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

        wtsLib = LoadLibraryW(L"wtsapi32.dll");
        if (wtsLib) {
            fnRegister = reinterpret_cast<decltype(fnRegister)>(GetProcAddress(wtsLib, "WTSRegisterSessionNotification"));
            fnUnregister = reinterpret_cast<decltype(fnUnregister)>(GetProcAddress(wtsLib, "WTSUnRegisterSessionNotification"));
            if (fnRegister) {
                wtsRegistered = fnRegister(hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
            }
        }
        return true;
    }

    ~SessionHost() {
        if (hwnd) {
            if (wtsRegistered && fnUnregister) fnUnregister(hwnd);
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        if (wtsLib) {
            FreeLibrary(wtsLib);
            wtsLib = nullptr;
        }
        wtsRegistered = false;
    }
};

std::unique_ptr<SessionHost> gSessionHost;

std::wstring currentExecutablePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size() - 1) {
            buf.resize(n);
            return buf;
        }
        if (buf.size() >= 32768) return {};
        buf.resize(buf.size() * 2);
    }
}

std::wstring sanitizeScheme(std::wstring_view scheme) {
    std::wstring out;
    for (wchar_t ch : scheme) {
        if (ch == L':' || ch == L'/') break;
        const bool isAlpha = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z');
        const bool ok = out.empty() ? isAlpha
                                    : (isAlpha || (ch >= L'0' && ch <= L'9') || ch == L'+' || ch == L'-' || ch == L'.');
        if (!ok) return {};
        out.push_back(static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch))));
    }
    if (out.empty()) return {};
    return out;
}

std::wstring extractExeFromCommand(const std::wstring& cmd) {
    size_t i = 0;
    while (i < cmd.size() && cmd[i] == L' ') ++i;
    if (i >= cmd.size()) return {};
    if (cmd[i] == L'"') {
        const size_t end = cmd.find(L'"', i + 1);
        return (end != std::wstring::npos) ? cmd.substr(i + 1, end - i - 1) : cmd.substr(i + 1);
    }
    const size_t space = cmd.find(L' ', i);
    return (space != std::wstring::npos) ? cmd.substr(i, space - i) : cmd.substr(i);
}

bool pathsEqualCaseInsensitive(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()),
                                b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

}  // namespace

HICON createHiconFromRgba(el::RgbaImageView image) {
    if (image.empty()) return nullptr;
    const int w = image.width;
    const int h = image.height;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        return nullptr;
    }

    auto* dst = static_cast<uint8_t*>(bits);
    const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < pxCount; ++i) {
        const uint8_t r = image.data[i * 4 + 0];
        const uint8_t g = image.data[i * 4 + 1];
        const uint8_t b = image.data[i * 4 + 2];
        const uint8_t a = image.data[i * 4 + 3];
        dst[i * 4 + 0] = b;
        dst[i * 4 + 1] = g;
        dst[i * 4 + 2] = r;
        dst[i * 4 + 3] = a;
    }

    const size_t maskStride = ((static_cast<size_t>(w) + 15u) / 16u) * 2u;
    std::vector<BYTE> maskBits(maskStride * static_cast<size_t>(h), 0);
    HICON icon = nullptr;
    if (HBITMAP mask = CreateBitmap(w, h, 1, 1, maskBits.data())) {
        ICONINFO iconInfo{};
        iconInfo.fIcon = TRUE;
        iconInfo.hbmColor = color;
        iconInfo.hbmMask = mask;
        icon = CreateIconIndirect(&iconInfo);
        DeleteObject(mask);
    }
    DeleteObject(color);
    return icon;
}

el::RgbaImage loadImageFileRgbaWic(const std::wstring& path, int targetW, int targetH) {
    el::RgbaImage result;
    if (path.empty()) return result;

    const HRESULT comInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitCom = SUCCEEDED(comInit);
    {
        ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&factory)))) {
            ComPtr<IWICBitmapDecoder> decoder;
            ComPtr<IWICBitmapFrameDecode> frame;
            ComPtr<IWICFormatConverter> converter;
            UINT srcW = 0;
            UINT srcH = 0;
            if (SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                             WICDecodeMetadataCacheOnDemand, &decoder)) &&
                SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&srcW, &srcH)) &&
                srcW > 0 && srcH > 0 && SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
                SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                if (targetW > 0 && targetH > 0) {
                    const double scale = std::min(static_cast<double>(targetW) / static_cast<double>(srcW),
                                                  static_cast<double>(targetH) / static_cast<double>(srcH));
                    const UINT drawW = std::max(1u, std::min(static_cast<UINT>(targetW),
                                                             static_cast<UINT>(std::lround(srcW * scale))));
                    const UINT drawH = std::max(1u, std::min(static_cast<UINT>(targetH),
                                                             static_cast<UINT>(std::lround(srcH * scale))));
                    ComPtr<IWICBitmapScaler> scaler;
                    if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
                        SUCCEEDED(scaler->Initialize(converter.Get(), drawW, drawH, WICBitmapInterpolationModeFant))) {
                        const UINT drawStride = drawW * 4u;
                        std::vector<uint8_t> scaled(static_cast<size_t>(drawStride) * static_cast<size_t>(drawH));
                        if (SUCCEEDED(scaler->CopyPixels(nullptr, drawStride, static_cast<UINT>(scaled.size()),
                                                         scaled.data()))) {
                            result.width = targetW;
                            result.height = targetH;
                            const size_t dstStride = static_cast<size_t>(targetW) * 4u;
                            result.rgba.assign(dstStride * static_cast<size_t>(targetH), 0);
                            const size_t offX = (static_cast<size_t>(targetW) - drawW) / 2u;
                            const size_t offY = (static_cast<size_t>(targetH) - drawH) / 2u;
                            for (UINT y = 0; y < drawH; ++y) {
                                std::memcpy(result.rgba.data() + (offY + y) * dstStride + offX * 4u,
                                            scaled.data() + static_cast<size_t>(y) * drawStride, drawStride);
                            }
                        }
                    }
                } else {
                    result.width = static_cast<int>(srcW);
                    result.height = static_cast<int>(srcH);
                    const UINT stride = srcW * 4u;
                    result.rgba.resize(static_cast<size_t>(stride) * static_cast<size_t>(srcH));
                    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(result.rgba.size()),
                                                     result.rgba.data()))) {
                        result = {};
                    }
                }
            }
        }
    }
    if (uninitCom) CoUninitialize();
    return result;
}

el::RgbaImage extractHiconRgba(HICON icon, int fallbackW, int fallbackH) {
    el::RgbaImage out;
    if (!icon) return out;

    ICONINFO ii{};
    if (!GetIconInfo(icon, &ii)) return out;

    HDC hdc = GetDC(nullptr);
    if (hdc && ii.hbmColor) {
        BITMAP bm{};
        if (GetObjectW(ii.hbmColor, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 && bm.bmHeight > 0) {
            const int w = bm.bmWidth;
            const int h = bm.bmHeight;
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            std::vector<uint8_t> bgra(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
            if (GetDIBits(hdc, ii.hbmColor, 0, static_cast<UINT>(h), bgra.data(), &bi, DIB_RGB_COLORS) > 0) {
                bool hasAlpha = false;
                for (size_t i = 3; i < bgra.size(); i += 4) {
                    if (bgra[i] != 0) {
                        hasAlpha = true;
                        break;
                    }
                }
                std::vector<uint8_t> maskBgra;
                if (!hasAlpha && ii.hbmMask) {
                    maskBgra.resize(bgra.size());
                    GetDIBits(hdc, ii.hbmMask, 0, static_cast<UINT>(h), maskBgra.data(), &bi, DIB_RGB_COLORS);
                }
                out.width = w;
                out.height = h;
                out.rgba.resize(bgra.size());
                const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
                for (size_t i = 0; i < pxCount; ++i) {
                    out.rgba[i * 4 + 0] = bgra[i * 4 + 2];
                    out.rgba[i * 4 + 1] = bgra[i * 4 + 1];
                    out.rgba[i * 4 + 2] = bgra[i * 4 + 0];
                    out.rgba[i * 4 + 3] = hasAlpha ? bgra[i * 4 + 3]
                                                   : (maskBgra.empty() ? 255u : (maskBgra[i * 4] == 0 ? 255u : 0u));
                }
            }
        }
    }
    if (hdc) ReleaseDC(nullptr, hdc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);

    if (out.empty() && fallbackW > 0 && fallbackH > 0) {
        out.width = fallbackW;
        out.height = fallbackH;
        out.rgba.assign(static_cast<size_t>(fallbackW) * static_cast<size_t>(fallbackH) * 4u, 0);
    }
    return out;
}

void compositeBadgeDotRgba(el::RgbaImage& image, el::Color color) {
    if (image.empty()) return;
    el::detail::compositeRgbaBadgeDot(image.rgba.data(), image.width, image.height, color);
}

void startSessionHost(std::function<void(el::Platform::SessionEvent)> cb) {
    if (!cb) {
        stopSessionHost();
        return;
    }
    if (!gSessionHost) gSessionHost = std::make_unique<SessionHost>();
    gSessionHost->start(std::move(cb));
}

void stopSessionHost() {
    gSessionHost.reset();
}

uint64_t winSystemIdleMs() {
    LASTINPUTINFO lii{};
    lii.cbSize = sizeof(lii);
    if (!GetLastInputInfo(&lii)) return 0;
    const ULONGLONG now = GetTickCount64();
    const DWORD now32 = static_cast<DWORD>(now & 0xFFFFFFFFull);
    return static_cast<uint64_t>(static_cast<DWORD>(now32 - lii.dwTime));
}

el::Platform::UriSchemeInfo winQueryUriScheme(std::wstring_view scheme) {
    el::Platform::UriSchemeInfo info;
    const std::wstring clean = sanitizeScheme(scheme);
    if (clean.empty()) return info;

    const std::wstring baseKey = L"Software\\Classes\\" + clean;
    HKEY protoKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, baseKey.c_str(), 0, KEY_READ, &protoKey) != ERROR_SUCCESS) {
        return info;
    }
    const bool hasProto = (RegQueryValueExW(protoKey, L"URL Protocol", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS);
    RegCloseKey(protoKey);
    if (!hasProto) return info;

    const std::wstring cmdKey = baseKey + L"\\shell\\open\\command";
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, cmdKey.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return info;
    }
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(key, nullptr, nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && bytes >= sizeof(wchar_t)) {
        std::wstring buf(bytes / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(key, nullptr, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &bytes) ==
            ERROR_SUCCESS) {
            while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
            if (type == REG_EXPAND_SZ && !buf.empty()) {
                const DWORD need = ExpandEnvironmentStringsW(buf.c_str(), nullptr, 0);
                if (need > 0) {
                    std::wstring expanded(need, L'\0');
                    const DWORD wrote = ExpandEnvironmentStringsW(buf.c_str(), expanded.data(), need);
                    if (wrote > 0) {
                        while (!expanded.empty() && expanded.back() == L'\0') expanded.pop_back();
                        buf = std::move(expanded);
                    }
                }
            }
            info.registered = !buf.empty();
            info.command = std::move(buf);
            const std::wstring registeredExe = extractExeFromCommand(info.command);
            info.matchesCurrentApp = pathsEqualCaseInsensitive(registeredExe, currentExecutablePath());
        }
    }
    RegCloseKey(key);
    return info;
}

bool winRegisterUriScheme(std::wstring_view scheme, std::wstring_view displayName) {
    const std::wstring clean = sanitizeScheme(scheme);
    const std::wstring exe = currentExecutablePath();
    if (clean.empty() || exe.empty()) return false;

    const std::wstring baseKey = L"Software\\Classes\\" + clean;
    HKEY root = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, baseKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &root, nullptr) !=
        ERROR_SUCCESS) {
        return false;
    }
    const std::wstring desc = displayName.empty() ? (L"URL:" + clean + L" Protocol") : std::wstring(displayName);
    RegSetValueExW(root, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(desc.c_str()),
                   static_cast<DWORD>((desc.size() + 1) * sizeof(wchar_t)));
    const wchar_t emptyVal[] = L"";
    RegSetValueExW(root, L"URL Protocol", 0, REG_SZ, reinterpret_cast<const BYTE*>(emptyVal), sizeof(emptyVal));

    HKEY iconKey = nullptr;
    if (RegCreateKeyExW(root, L"DefaultIcon", 0, nullptr, 0, KEY_WRITE, nullptr, &iconKey, nullptr) == ERROR_SUCCESS) {
        const std::wstring iconVal = L"\"" + exe + L"\",0";
        RegSetValueExW(iconKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(iconVal.c_str()),
                       static_cast<DWORD>((iconVal.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(iconKey);
    }

    bool ok = false;
    HKEY cmdKey = nullptr;
    if (RegCreateKeyExW(root, L"shell\\open\\command", 0, nullptr, 0, KEY_WRITE, nullptr, &cmdKey, nullptr) ==
        ERROR_SUCCESS) {
        const std::wstring cmd = L"\"" + exe + L"\" \"%1\"";
        ok = RegSetValueExW(cmdKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        RegCloseKey(cmdKey);
    }
    RegCloseKey(root);
    return ok;
}

}  // namespace elc
