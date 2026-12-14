// Linux 桌面扩展原语与剪贴板状态机（对应 Windows desktop_win.cpp）：
// 1. 纯 C++ 零依赖 PNG 编码与平台内部图像解码；
// 2. X11 CLIPBOARD 文本/图像读写与 ICCCM INCR 分块收发状态机；
// 3. D-Bus org.freedesktop.Notifications 系统通知；
// 4. XDND v5 跨应用文件拖出源（TARGETS + text/uri-list，支持 Escape 取消与后台事件转发）。
#include "plat_linux_internal.h"

#include "utf.h"

#include <X11/keysym.h>
#include <cerrno>
#include <poll.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace elx {
namespace {

int ignoreX11Error(Display*, XErrorEvent*) { return 0; }

void pollX11Fd(Display* dpy, int timeoutMs) {
    pollfd pfd{ ConnectionNumber(dpy), POLLIN, 0 };
    while (poll(&pfd, 1, timeoutMs) < 0 && errno == EINTR) {
    }
}

size_t maxX11PropertyChunkBytes(Display* dpy) {
    if (!dpy) return 64u * 1024u;
    const long ext = XExtendedMaxRequestSize(dpy);
    const long maxLongs = ext > 0 ? ext : XMaxRequestSize(dpy);
    const size_t safeBytes = static_cast<size_t>(std::max<long>(4096L, maxLongs - 64L)) * 4u;
    return std::min<size_t>(safeBytes, 1024u * 1024u);
}

uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
    static const std::array<uint32_t, 256> kTable = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    for (size_t i = 0; i < len; ++i) crc = kTable[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return crc;
}

void pushBe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void appendPngChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* payload, size_t len) {
    pushBe32(out, static_cast<uint32_t>(len));
    const size_t typeOff = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0) out.insert(out.end(), payload, payload + len);
    uint32_t crc = 0xFFFFFFFFu;
    crc = crc32Update(crc, out.data() + typeOff, 4 + len);
    pushBe32(out, crc ^ 0xFFFFFFFFu);
}

std::string percentEncodePathUri(const std::string& path) {
    std::string out = "file://";
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (unsigned char c : path) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xFu]);
            out.push_back(kHex[c & 0xFu]);
        }
    }
    return out;
}

::Window findXdndAwareTarget(Display* dpy, ::Window root, Atom xdndAware, int rootX, int rootY, int* outVersion) {
    ::Window cur = root;
    ::Window found = 0;
    int version = 0;
    for (int depth = 0; depth < 32; ++depth) {
        Atom type = 0;
        int fmt = 0;
        unsigned long n = 0, after = 0;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(dpy, cur, xdndAware, 0, 2, False, AnyPropertyType, &type, &fmt, &n, &after, &data) ==
                Success &&
            data) {
            if (fmt == 32 && n >= 1) {
                const long v = *reinterpret_cast<long*>(data);
                if (v >= 3) {
                    found = cur;
                    version = static_cast<int>(std::min<long>(v, 5));
                }
            }
            XFree(data);
        }
        ::Window child = 0;
        int rx = 0, ry = 0;
        if (!XTranslateCoordinates(dpy, root, cur, rootX, rootY, &rx, &ry, &child) || child == 0) break;
        cur = child;
    }
    if (outVersion) *outVersion = version;
    return found;
}

}  // namespace

bool linuxEncodeRgbaToPng(const el::ClipboardImage& image, std::vector<uint8_t>& outPng) {
    outPng.clear();
    if (image.empty() || image.width > 16384 || image.height > 16384 ||
        static_cast<uint64_t>(image.width) * static_cast<uint64_t>(image.height) > 64ull * 1024ull * 1024ull) {
        return false;
    }
    const uint32_t w = static_cast<uint32_t>(image.width);
    const uint32_t h = static_cast<uint32_t>(image.height);
    const size_t rowBytes = static_cast<size_t>(w) * 4u;
    const size_t rawSize = (rowBytes + 1u) * static_cast<size_t>(h);

    // PNG 签名
    static constexpr uint8_t kSig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    outPng.insert(outPng.end(), kSig, kSig + 8);

    // IHDR
    std::vector<uint8_t> ihdr;
    ihdr.reserve(13);
    pushBe32(ihdr, w);
    pushBe32(ihdr, h);
    ihdr.push_back(8);  // 8-bit
    ihdr.push_back(6);  // RGBA
    ihdr.push_back(0);  // deflate
    ihdr.push_back(0);  // adaptive filter
    ihdr.push_back(0);  // no interlace
    appendPngChunk(outPng, "IHDR", ihdr.data(), ihdr.size());

    // IDAT：使用无损 Stored DEFLATE 块（零 zlib 外部依赖，完全符合 RFC 1950 / PNG 规范）
    std::vector<uint8_t> raw;
    raw.reserve(rawSize);
    uint32_t s1 = 1, s2 = 0;
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);  // Filter None
        s1 = (s1 + 0u) % 65521u;
        s2 = (s2 + s1) % 65521u;
        const uint8_t* src = image.rgba.data() + static_cast<size_t>(y) * rowBytes;
        raw.insert(raw.end(), src, src + rowBytes);
        for (size_t i = 0; i < rowBytes; ++i) {
            s1 += src[i];
            if (s1 >= 65521u) s1 -= 65521u;
            s2 += s1;
            if (s2 >= 65521u) s2 -= 65521u;
        }
    }

    std::vector<uint8_t> zlib;
    zlib.reserve(raw.size() + (raw.size() / 65535u + 2u) * 5u + 6u);
    zlib.push_back(0x78);  // CMF: 32K window, deflate
    zlib.push_back(0x01);  // FLG: no dict, check bits
    size_t off = 0;
    while (off < raw.size()) {
        const size_t chunk = std::min<size_t>(65535u, raw.size() - off);
        const bool last = (off + chunk == raw.size());
        zlib.push_back(last ? 0x01 : 0x00);
        const uint16_t len16 = static_cast<uint16_t>(chunk);
        const uint16_t nlen16 = static_cast<uint16_t>(~len16);
        zlib.push_back(static_cast<uint8_t>(len16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((len16 >> 8) & 0xFFu));
        zlib.push_back(static_cast<uint8_t>(nlen16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((nlen16 >> 8) & 0xFFu));
        zlib.insert(zlib.end(), raw.data() + off, raw.data() + off + chunk);
        off += chunk;
    }
    pushBe32(zlib, (s2 << 16) | s1);
    appendPngChunk(outPng, "IDAT", zlib.data(), zlib.size());
    appendPngChunk(outPng, "IEND", nullptr, 0);
    return true;
}

bool linuxDecodeImageBytesToRgba(const uint8_t* data, size_t size, el::ClipboardImage& out) {
    out = {};
    return decodeImageMemoryRgba(data, size, 16384, 64ull * 1024ull * 1024ull, &out.width, &out.height, out.rgba);
}

bool linuxShowSystemNotification(DBusConnection* bus, const el::SystemNotification& notice) {
    if (!bus) return false;
    DBusMessage* msg = dbus_message_new_method_call(
        "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify");
    if (!msg) return false;

    const std::string appName = "elcpp";
    const uint32_t replacesId = 0;
    const std::string appIcon = "";
    const std::string summary = el::detail::wideToUtf8(notice.title);
    const std::string body = el::detail::wideToUtf8(notice.body);
    const int32_t expireTimeout = -1;

    DBusMessageIter iter;
    dbus_message_iter_init_append(msg, &iter);
    const char* sApp = appName.c_str();
    const char* sIcon = appIcon.c_str();
    const char* sSum = summary.c_str();
    const char* sBody = body.c_str();
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &sApp);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &replacesId);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &sIcon);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &sSum);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &sBody);

    // actions: as (空数组)
    DBusMessageIter actionsIter;
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING_AS_STRING, &actionsIter);
    dbus_message_iter_close_container(&iter, &actionsIter);

    // hints: a{sv} (urgency = 0/1/2)
    DBusMessageIter hintsIter;
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &hintsIter);
    DBusMessageIter entryIter;
    dbus_message_iter_open_container(&hintsIter, DBUS_TYPE_DICT_ENTRY, nullptr, &entryIter);
    const char* key = "urgency";
    dbus_message_iter_append_basic(&entryIter, DBUS_TYPE_STRING, &key);
    DBusMessageIter varIter;
    dbus_message_iter_open_container(&entryIter, DBUS_TYPE_VARIANT, DBUS_TYPE_BYTE_AS_STRING, &varIter);
    const uint8_t urgency = static_cast<uint8_t>(std::clamp(notice.level, 0, 2));
    dbus_message_iter_append_basic(&varIter, DBUS_TYPE_BYTE, &urgency);
    dbus_message_iter_close_container(&entryIter, &varIter);
    dbus_message_iter_close_container(&hintsIter, &entryIter);
    dbus_message_iter_close_container(&iter, &hintsIter);

    dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &expireTimeout);

    const dbus_bool_t ok = dbus_connection_send(bus, msg, nullptr);
    dbus_connection_flush(bus);
    dbus_message_unref(msg);
    return ok != FALSE;
}

ScopedXErrorTrap::ScopedXErrorTrap(Display* d) : dpy(d) {
    if (dpy) {
        XSync(dpy, False);
        prevHandler = XSetErrorHandler(&ignoreX11Error);
    }
}

ScopedXErrorTrap::~ScopedXErrorTrap() {
    if (dpy) {
        XSync(dpy, False);
        XSetErrorHandler(prevHandler);
    }
}

void LinuxClipboard::restoreRequestorMask(Display* dpy, ::Window requestor, long savedMask, bool hasSavedMask) const {
    if (!dpy || requestor == 0 || !hasSavedMask) return;
    for (const auto& s : incrTransfers_) {
        if (s.requestor == requestor) return;
    }
    ScopedXErrorTrap trap(dpy);
    XSelectInput(dpy, requestor, savedMask);
}

void LinuxClipboard::clearIncrTransfers(Display* dpy) {
    const auto old = std::move(incrTransfers_);
    incrTransfers_.clear();
    for (size_t i = 0; i < old.size(); ++i) {
        if (!old[i].hasSavedMask) continue;
        bool seenEarlier = false;
        for (size_t j = 0; j < i; ++j) {
            if (old[j].requestor == old[i].requestor) {
                seenEarlier = true;
                break;
            }
        }
        if (!seenEarlier) {
            restoreRequestorMask(dpy, old[i].requestor, old[i].savedEventMask, true);
        }
    }
}

void LinuxClipboard::shutdown(Display* dpy) {
    clearIncrTransfers(dpy);
    ownedUtf8_.clear();
    ownedPng_.clear();
}

bool LinuxClipboard::readEntireProperty(Display* dpy, ::Window clipWin, const X11Atoms& atoms, Atom propAtom,
                                        std::string* dst, bool* outIsIncr) const {
    if (outIsIncr) *outIsIncr = false;
    long longOffset = 0;
    constexpr long kChunkLongs = 256 * 1024;
    constexpr size_t kMaxBytes = 64u * 1024u * 1024u;
    for (;;) {
        Atom type = 0;
        int fmt = 0;
        unsigned long n = 0, after = 0;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(dpy, clipWin, propAtom, longOffset, kChunkLongs, False, AnyPropertyType, &type, &fmt,
                               &n, &after, &data) != Success) {
            XDeleteProperty(dpy, clipWin, propAtom);
            return false;
        }
        if (type == atoms.incr) {
            if (data) XFree(data);
            XDeleteProperty(dpy, clipWin, propAtom);
            if (outIsIncr) *outIsIncr = true;
            return true;
        }
        if (data && n > 0) {
            const size_t bytes = (fmt == 32) ? (n * sizeof(long)) : ((fmt == 16) ? (n * 2u) : n);
            if (dst->size() + bytes > kMaxBytes) {
                XFree(data);
                XDeleteProperty(dpy, clipWin, propAtom);
                return false;
            }
            dst->append(reinterpret_cast<const char*>(data), bytes);
            longOffset += static_cast<long>((n * static_cast<unsigned long>(fmt / 8) + 3ul) / 4ul);
        }
        if (data) XFree(data);
        if (after == 0 || n == 0) break;
    }
    XDeleteProperty(dpy, clipWin, propAtom);
    return true;
}

bool LinuxClipboard::requestRaw(Display* dpy, ::Window clipWin, const X11Atoms& atoms, Atom targetAtom,
                                std::string* out) const {
    if (!dpy || !clipWin || !out) return false;
    out->clear();
    XDeleteProperty(dpy, clipWin, atoms.xselData);
    XEvent stale{};
    while (XCheckTypedWindowEvent(dpy, clipWin, PropertyNotify, &stale)) {
    }
    XConvertSelection(dpy, atoms.clipboard, targetAtom, atoms.xselData, clipWin, CurrentTime);
    XFlush(dpy);

    const auto hardDeadline = Clock::now() + std::chrono::milliseconds(5000);
    auto chunkDeadline = Clock::now() + std::chrono::milliseconds(600);
    bool waitingIncr = false;
    while (Clock::now() < chunkDeadline && Clock::now() < hardDeadline) {
        XEvent ev{};
        if (!waitingIncr && XCheckTypedWindowEvent(dpy, clipWin, SelectionNotify, &ev)) {
            if (ev.xselection.property == 0) return false;
            bool isIncr = false;
            if (!readEntireProperty(dpy, clipWin, atoms, atoms.xselData, out, &isIncr)) {
                out->clear();
                return false;
            }
            if (isIncr) {
                waitingIncr = true;
                chunkDeadline = Clock::now() + std::chrono::milliseconds(800);
                continue;
            }
            return true;
        }
        if (waitingIncr && XCheckTypedWindowEvent(dpy, clipWin, PropertyNotify, &ev)) {
            if (ev.xproperty.atom == atoms.xselData && ev.xproperty.state == PropertyNewValue) {
                const size_t before = out->size();
                if (!readEntireProperty(dpy, clipWin, atoms, atoms.xselData, out, nullptr)) {
                    out->clear();
                    return false;
                }
                if (out->size() == before) {
                    return true;  // 0 长度属性块标记 ICCCM INCR 传输结束
                }
                chunkDeadline = Clock::now() + std::chrono::milliseconds(800);
            }
            continue;
        }
        pollX11Fd(dpy, 10);
    }
    out->clear();
    return false;
}

std::wstring LinuxClipboard::readText(Display* dpy, ::Window clipWin, const X11Atoms& atoms) {
    if (!dpy || !clipWin) return {};
    const ::Window owner = XGetSelectionOwner(dpy, atoms.clipboard);
    if (owner == 0) return {};
    if (owner == clipWin) return el::detail::utf8ToWide(ownedUtf8_);

    std::string result;
    if (!requestRaw(dpy, clipWin, atoms, atoms.utf8String, &result)) {
        requestRaw(dpy, clipWin, atoms, XA_STRING, &result);
    }
    return el::detail::utf8ToWide(result);
}

void LinuxClipboard::writeText(Display* dpy, ::Window clipWin, const X11Atoms& atoms, std::wstring_view text,
                               bool concealed) {
    if (!dpy || !clipWin) return;
    clearIncrTransfers(dpy);
    ownedUtf8_ = el::detail::wideToUtf8(text);
    ownedPng_.clear();
    concealed_ = concealed;
    XSetSelectionOwner(dpy, atoms.clipboard, clipWin, CurrentTime);
    XFlush(dpy);
}

bool LinuxClipboard::hasImage(Display* dpy, ::Window clipWin, const X11Atoms& atoms) {
    if (!dpy || !clipWin) return false;
    const ::Window owner = XGetSelectionOwner(dpy, atoms.clipboard);
    if (owner == 0) return false;
    if (owner == clipWin) return !ownedPng_.empty();
    std::string raw;
    if (!requestRaw(dpy, clipWin, atoms, atoms.targets, &raw)) return false;
    const size_t count = raw.size() / sizeof(Atom);
    const auto* list = reinterpret_cast<const Atom*>(raw.data());
    for (size_t i = 0; i < count; ++i) {
        if (list[i] == atoms.imagePng || list[i] == atoms.imageBmp) return true;
    }
    return false;
}

el::ClipboardImage LinuxClipboard::readImage(Display* dpy, ::Window clipWin, const X11Atoms& atoms) {
    el::ClipboardImage img;
    if (!dpy || !clipWin) return img;
    const ::Window owner = XGetSelectionOwner(dpy, atoms.clipboard);
    if (owner == 0) return img;
    if (owner == clipWin) {
        if (!ownedPng_.empty()) {
            linuxDecodeImageBytesToRgba(ownedPng_.data(), ownedPng_.size(), img);
        }
        return img;
    }
    std::string raw;
    if (requestRaw(dpy, clipWin, atoms, atoms.imagePng, &raw) && !raw.empty()) {
        linuxDecodeImageBytesToRgba(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), img);
        if (!img.empty()) return img;
    }
    raw.clear();
    if (requestRaw(dpy, clipWin, atoms, atoms.imageBmp, &raw) && !raw.empty()) {
        linuxDecodeImageBytesToRgba(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), img);
    }
    return img;
}

bool LinuxClipboard::writeImage(Display* dpy, ::Window clipWin, const X11Atoms& atoms,
                                const el::ClipboardImage& image) {
    if (!dpy || !clipWin || image.empty()) return false;
    std::vector<uint8_t> png;
    if (!linuxEncodeRgbaToPng(image, png)) return false;
    clearIncrTransfers(dpy);
    ownedPng_ = std::move(png);
    ownedUtf8_.clear();
    concealed_ = false;
    XSetSelectionOwner(dpy, atoms.clipboard, clipWin, CurrentTime);
    XFlush(dpy);
    return true;
}

bool LinuxClipboard::advanceIncrTransfer(Display* dpy, const XPropertyEvent& pev) {
    if (!dpy || incrTransfers_.empty()) return false;
    const auto now = Clock::now();
    for (size_t i = 0; i < incrTransfers_.size();) {
        if (now > incrTransfers_[i].deadline) {
            const ::Window reqWin = incrTransfers_[i].requestor;
            const long savedMask = incrTransfers_[i].savedEventMask;
            const bool hasSaved = incrTransfers_[i].hasSavedMask;
            incrTransfers_.erase(incrTransfers_.begin() + static_cast<ptrdiff_t>(i));
            restoreRequestorMask(dpy, reqWin, savedMask, hasSaved);
        } else {
            ++i;
        }
    }

    for (auto it = incrTransfers_.begin(); it != incrTransfers_.end(); ++it) {
        if (it->requestor != pev.window || it->property != pev.atom) continue;
        const uint8_t* base =
            it->isPng ? ownedPng_.data() : reinterpret_cast<const uint8_t*>(ownedUtf8_.data());
        const size_t total = it->isPng ? ownedPng_.size() : ownedUtf8_.size();
        if (it->offset >= total) {
            const ::Window reqWin = it->requestor;
            const Atom prop = it->property;
            const Atom target = it->target;
            const long savedMask = it->savedEventMask;
            const bool hasSaved = it->hasSavedMask;
            {
                ScopedXErrorTrap trap(dpy);
                XChangeProperty(dpy, reqWin, prop, target, 8, PropModeReplace, nullptr, 0);
            }
            incrTransfers_.erase(it);
            restoreRequestorMask(dpy, reqWin, savedMask, hasSaved);
            return true;
        }
        const size_t chunk = std::min(maxX11PropertyChunkBytes(dpy), total - it->offset);
        {
            ScopedXErrorTrap trap(dpy);
            XChangeProperty(dpy, it->requestor, it->property, it->target, 8, PropModeReplace, base + it->offset,
                            static_cast<int>(chunk));
        }
        it->offset += chunk;
        it->deadline = now + std::chrono::seconds(10);
        return true;
    }
    return false;
}

void LinuxClipboard::sendPayloadOrIncr(Display* dpy, const X11Atoms& atoms, const XSelectionRequestEvent& req,
                                       Atom propType, const uint8_t* bytes, size_t totalLen, bool isPng,
                                       XSelectionEvent& reply) {
    const size_t cap = maxX11PropertyChunkBytes(dpy);
    if (totalLen <= cap) {
        ScopedXErrorTrap trap(dpy);
        XChangeProperty(dpy, req.requestor, req.property, propType, 8, PropModeReplace, bytes,
                        static_cast<int>(totalLen));
        reply.property = req.property;
        return;
    }

    long savedMask = 0;
    bool hasSavedMask = false;
    for (const auto& s : incrTransfers_) {
        if (s.requestor == req.requestor && s.hasSavedMask) {
            savedMask = s.savedEventMask;
            hasSavedMask = true;
            break;
        }
    }
    {
        ScopedXErrorTrap trap(dpy);
        if (!hasSavedMask) {
            XWindowAttributes attrs{};
            if (XGetWindowAttributes(dpy, req.requestor, &attrs) != 0) {
                savedMask = attrs.your_event_mask;
                hasSavedMask = true;
            }
        }
        XSelectInput(dpy, req.requestor, savedMask | PropertyChangeMask);
        const long estSize = static_cast<long>(std::min<size_t>(totalLen, 0x7FFFFFFFu));
        XChangeProperty(dpy, req.requestor, req.property, atoms.incr, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(&estSize), 1);
    }

    incrTransfers_.erase(
        std::remove_if(incrTransfers_.begin(), incrTransfers_.end(),
                       [&](const IncrSendSession& s) {
                           return s.requestor == req.requestor && s.property == req.property;
                       }),
        incrTransfers_.end());
    incrTransfers_.push_back(IncrSendSession{
        .requestor = req.requestor,
        .property = req.property,
        .target = propType,
        .offset = 0,
        .isPng = isPng,
        .savedEventMask = savedMask,
        .hasSavedMask = hasSavedMask,
        .deadline = Clock::now() + std::chrono::seconds(10),
    });
    reply.property = req.property;
}

void LinuxClipboard::handleSelectionRequest(Display* dpy, const X11Atoms& atoms, const XSelectionRequestEvent& req) {
    if (!dpy) return;
    XSelectionEvent reply{};
    reply.type = SelectionNotify;
    reply.display = req.display;
    reply.requestor = req.requestor;
    reply.selection = req.selection;
    reply.target = req.target;
    reply.time = req.time;
    reply.property = 0;

    if (req.selection == atoms.clipboard && req.property != 0) {
        if (req.target == atoms.targets) {
            Atom supported[5]{};
            int n = 0;
            supported[n++] = atoms.targets;
            if (!ownedPng_.empty()) {
                supported[n++] = atoms.imagePng;
            } else {
                supported[n++] = atoms.utf8String;
                supported[n++] = XA_STRING;
                if (concealed_ && atoms.kdePasswordHint != 0) {
                    supported[n++] = atoms.kdePasswordHint;
                }
            }
            ScopedXErrorTrap trap(dpy);
            XChangeProperty(dpy, req.requestor, req.property, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(supported), n);
            reply.property = req.property;
        } else if (concealed_ && atoms.kdePasswordHint != 0 && req.target == atoms.kdePasswordHint) {
            static constexpr char kSecret[] = "secret";
            ScopedXErrorTrap trap(dpy);
            XChangeProperty(dpy, req.requestor, req.property, atoms.utf8String, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(kSecret), 6);
            reply.property = req.property;
        } else if (req.target == atoms.imagePng && !ownedPng_.empty()) {
            sendPayloadOrIncr(dpy, atoms, req, atoms.imagePng, ownedPng_.data(), ownedPng_.size(), true, reply);
        } else if ((req.target == atoms.utf8String || req.target == XA_STRING) && ownedPng_.empty()) {
            sendPayloadOrIncr(dpy, atoms, req, req.target, reinterpret_cast<const uint8_t*>(ownedUtf8_.data()),
                              ownedUtf8_.size(), false, reply);
        }
    }
    {
        ScopedXErrorTrap trap(dpy);
        XSendEvent(dpy, req.requestor, False, 0, reinterpret_cast<XEvent*>(&reply));
    }
}

bool linuxStartFileDrag(Display* dpy, int screen, ::Window srcWin, const X11Atoms& atoms,
                        const std::vector<std::wstring>& paths,
                        const std::function<void(const XEvent&)>& onUnrelatedEvent) {
    if (!dpy || srcWin == 0 || paths.empty()) return false;
    std::string uriList;
    for (const auto& p : paths) {
        const std::string utf8 = el::detail::wideToUtf8(p);
        if (utf8.empty()) continue;
        uriList += percentEncodePathUri(utf8);
        uriList += "\r\n";
    }
    if (uriList.empty()) return false;

    XSetSelectionOwner(dpy, atoms.xdndSelection, srcWin, CurrentTime);
    if (XGetSelectionOwner(dpy, atoms.xdndSelection) != srcWin) return false;

    const ::Window root = RootWindow(dpy, screen);
    if (XGrabPointer(dpy, root, False, PointerMotionMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, 0, 0,
                     CurrentTime) != GrabSuccess) {
        return false;
    }
    const bool kbdGrabbed =
        (XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess);
    auto releaseGrabs = [&] {
        XUngrabPointer(dpy, CurrentTime);
        if (kbdGrabbed) XUngrabKeyboard(dpy, CurrentTime);
    };

    auto sendClientMsg = [&](::Window dst, Atom type, long d0, long d1, long d2, long d3, long d4) {
        XClientMessageEvent cm{};
        cm.type = ClientMessage;
        cm.window = dst;
        cm.message_type = type;
        cm.format = 32;
        cm.data.l[0] = d0;
        cm.data.l[1] = d1;
        cm.data.l[2] = d2;
        cm.data.l[3] = d3;
        cm.data.l[4] = d4;
        XSendEvent(dpy, dst, False, NoEventMask, reinterpret_cast<XEvent*>(&cm));
    };

    ::Window currentTarget = 0;
    int targetVersion = 5;
    bool targetAccepts = false;
    bool dropped = false;
    const auto dragDeadline = Clock::now() + std::chrono::seconds(30);

    auto serveXdndSelection = [&](const XSelectionRequestEvent& req, bool markDropped) {
        XSelectionEvent reply{};
        reply.type = SelectionNotify;
        reply.display = req.display;
        reply.requestor = req.requestor;
        reply.selection = req.selection;
        reply.target = req.target;
        reply.time = req.time;
        reply.property = 0;
        ScopedXErrorTrap trap(dpy);
        if (req.property != 0) {
            if (req.target == atoms.targets) {
                const Atom supported[2] = { atoms.targets, atoms.textUriList };
                XChangeProperty(dpy, req.requestor, req.property, XA_ATOM, 32, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(supported), 2);
                reply.property = req.property;
            } else if (req.target == atoms.textUriList) {
                XChangeProperty(dpy, req.requestor, req.property, atoms.textUriList, 8, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(uriList.data()),
                                static_cast<int>(uriList.size()));
                reply.property = req.property;
                if (markDropped) dropped = true;
            }
        }
        XSendEvent(dpy, req.requestor, False, 0, reinterpret_cast<XEvent*>(&reply));
    };

    while (Clock::now() < dragDeadline) {
        XEvent ev{};
        if (XPending(dpy) > 0) {
            XNextEvent(dpy, &ev);
            if (ev.type == KeyPress) {
                const KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape) {
                    releaseGrabs();
                    if (currentTarget != 0) {
                        ScopedXErrorTrap trap(dpy);
                        sendClientMsg(currentTarget, atoms.xdndLeave, static_cast<long>(srcWin), 0, 0, 0, 0);
                    }
                    return false;
                }
                continue;
            }
            if (ev.type == SelectionRequest && ev.xselectionrequest.selection == atoms.xdndSelection) {
                serveXdndSelection(ev.xselectionrequest, false);
            } else if (ev.type == MotionNotify) {
                ScopedXErrorTrap trap(dpy);
                int ver = 0;
                const ::Window target =
                    findXdndAwareTarget(dpy, root, atoms.xdndAware, ev.xmotion.x_root, ev.xmotion.y_root, &ver);
                if (target != currentTarget) {
                    if (currentTarget != 0) {
                        sendClientMsg(currentTarget, atoms.xdndLeave, static_cast<long>(srcWin), 0, 0, 0, 0);
                    }
                    currentTarget = target;
                    targetVersion = ver;
                    targetAccepts = false;
                    if (currentTarget != 0) {
                        sendClientMsg(currentTarget, atoms.xdndEnter, static_cast<long>(srcWin),
                                      (static_cast<long>(targetVersion) << 24), static_cast<long>(atoms.textUriList), 0,
                                      0);
                    }
                }
                if (currentTarget != 0) {
                    const long packedPos =
                        (static_cast<long>(ev.xmotion.x_root) << 16) | (ev.xmotion.y_root & 0xFFFF);
                    sendClientMsg(currentTarget, atoms.xdndPosition, static_cast<long>(srcWin), 0, packedPos,
                                  static_cast<long>(ev.xmotion.time), static_cast<long>(atoms.xdndActionCopy));
                }
            } else if (ev.type == ClientMessage && ev.xclient.message_type == atoms.xdndStatus) {
                if (static_cast<::Window>(ev.xclient.data.l[0]) == currentTarget) {
                    targetAccepts = (ev.xclient.data.l[1] & 1L) != 0;
                }
            } else if (ev.type == ButtonRelease) {
                releaseGrabs();
                if (currentTarget != 0 && targetAccepts) {
                    {
                        ScopedXErrorTrap trap(dpy);
                        sendClientMsg(currentTarget, atoms.xdndDrop, static_cast<long>(srcWin), 0,
                                      static_cast<long>(ev.xbutton.time), 0, 0);
                    }
                    const auto finishDeadline = Clock::now() + std::chrono::milliseconds(1500);
                    while (Clock::now() < finishDeadline) {
                        if (XPending(dpy) > 0) {
                            XEvent dev{};
                            XNextEvent(dpy, &dev);
                            if (dev.type == SelectionRequest && dev.xselectionrequest.selection == atoms.xdndSelection) {
                                serveXdndSelection(dev.xselectionrequest, true);
                            } else if (dev.type == ClientMessage && dev.xclient.message_type == atoms.xdndFinished) {
                                dropped = true;
                                break;
                            } else if (onUnrelatedEvent) {
                                onUnrelatedEvent(dev);
                            }
                        } else {
                            pollX11Fd(dpy, 10);
                        }
                    }
                } else if (currentTarget != 0) {
                    ScopedXErrorTrap trap(dpy);
                    sendClientMsg(currentTarget, atoms.xdndLeave, static_cast<long>(srcWin), 0, 0, 0, 0);
                }
                return dropped;
            } else if (onUnrelatedEvent) {
                onUnrelatedEvent(ev);
            }
        } else {
            pollX11Fd(dpy, 10);
        }
    }

    releaseGrabs();
    if (currentTarget != 0) {
        ScopedXErrorTrap trap(dpy);
        sendClientMsg(currentTarget, atoms.xdndLeave, static_cast<long>(srcWin), 0, 0, 0, 0);
    }
    return false;
}

}  // namespace elx
