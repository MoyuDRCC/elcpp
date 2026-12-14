// Linux 托盘实现：StatusNotifierItem (org.kde.StatusNotifierItem) + com.canonical.dbusmenu，
// 以及 SNI 优先 / XEmbed 回退的后端选路。
// 复用主线程 D-Bus 连接与 poll()，不拉后台轮询线程；图标解码统一走 icon_linux.cpp。
#include "plat_linux_internal.h"
#include "utf.h"

#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace elx {
namespace {

std::atomic<uint32_t> gTraySeq{ 1 };
std::atomic<bool> gPrimarySlotTaken{ false };

constexpr const char* kSniPath = "/StatusNotifierItem";
constexpr const char* kMenuPath = "/MenuBar";
constexpr const char* kWatcherName = "org.kde.StatusNotifierWatcher";
// Watcher 重生（面板重启）时用它触发重新注册
constexpr const char* kWatcherMatch =
    "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged',"
    "arg0='org.kde.StatusNotifierWatcher'";
constexpr const char* kSniIface = "org.kde.StatusNotifierItem";
constexpr const char* kMenuIface = "com.canonical.dbusmenu";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";
constexpr const char* kIntrospectIface = "org.freedesktop.DBus.Introspectable";
constexpr const char* kUnknownPropErr = "org.freedesktop.DBus.Error.UnknownProperty";

struct SniIconBitmap {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> argbBigEndian;  // SNI 协议要求网络字节序（大端）ARGB32
};

// RGBA8888 → SNI 大端 ARGB32
SniIconBitmap packArgbBigEndian(const TrayIconImage& img) {
    SniIconBitmap out;
    out.width = img.width;
    out.height = img.height;
    const size_t pixels = static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    out.argbBigEndian.resize(pixels * 4u);
    for (size_t i = 0; i < pixels; ++i) {
        out.argbBigEndian[i * 4 + 0] = img.rgba[i * 4 + 3];  // A
        out.argbBigEndian[i * 4 + 1] = img.rgba[i * 4 + 0];  // R
        out.argbBigEndian[i * 4 + 2] = img.rgba[i * 4 + 1];  // G
        out.argbBigEndian[i * 4 + 3] = img.rgba[i * 4 + 2];  // B
    }
    return out;
}

void sendAndUnref(DBusConnection* conn, DBusMessage* msg) {
    if (!conn || !msg) return;
    dbus_connection_send(conn, msg, nullptr);
    dbus_message_unref(msg);
}

void sendEmptyReply(DBusConnection* conn, DBusMessage* req) {
    sendAndUnref(conn, dbus_message_new_method_return(req));
}

void sendUnknownProperty(DBusConnection* conn, DBusMessage* req, const char* prop) {
    const std::string detail = std::string("Unknown property: ") + (prop ? prop : "");
    sendAndUnref(conn, dbus_message_new_error(req, kUnknownPropErr, detail.c_str()));
}

void appendStringVariant(DBusMessageIter* iter, const char* val) {
    DBusMessageIter var;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(iter, &var);
}

void appendBoolVariant(DBusMessageIter* iter, bool val) {
    DBusMessageIter var;
    dbus_bool_t b = val ? TRUE : FALSE;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(iter, &var);
}

void appendUint32Variant(DBusMessageIter* iter, uint32_t val) {
    DBusMessageIter var;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "u", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &val);
    dbus_message_iter_close_container(iter, &var);
}

void appendObjectPathVariant(DBusMessageIter* iter, const char* path) {
    DBusMessageIter var;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "o", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_OBJECT_PATH, &path);
    dbus_message_iter_close_container(iter, &var);
}

void appendEmptyPixmapVariant(DBusMessageIter* iter) {
    DBusMessageIter var, arr;
    dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a(iiay)", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(iiay)", &arr);
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(iter, &var);
}

void appendDictEntryStr(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter entry;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    appendStringVariant(&entry, val);
    dbus_message_iter_close_container(dict, &entry);
}

void appendDictEntryBool(DBusMessageIter* dict, const char* key, bool val) {
    DBusMessageIter entry;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    appendBoolVariant(&entry, val);
    dbus_message_iter_close_container(dict, &entry);
}

void appendDictEntryUint32(DBusMessageIter* dict, const char* key, uint32_t val) {
    DBusMessageIter entry;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    appendUint32Variant(&entry, val);
    dbus_message_iter_close_container(dict, &entry);
}

class SniTrayLinux final : public el::Tray {
public:
    SniTrayLinux(const el::TrayConfig& cfg, DbusLoopHost* dbus, TrayLoopHost* host)
        : dbus_(dbus),
          host_(host),
          user_(cfg.user),
          onCommand_(cfg.onCommand),
          onActivate_(cfg.onActivate),
          id_(!cfg.id.empty() ? cfg.id : processExecutableName()),
          tooltipUtf8_(el::detail::wideToUtf8(cfg.tooltip)),
          menu_(cfg.menu),
          baseIcon_(loadTrayIconRgba(cfg.iconFile, 64)),
          icon_(packArgbBigEndian(baseIcon_)) {}

    ~SniTrayLinux() override {
        stopWatcherWatch();
        cleanupDbus();
        if (ownsPrimarySlot_) gPrimarySlotTaken.store(false, std::memory_order_release);
        // 仅在 init() 成功后才递减平台托盘计数，避免失败析构误扣减其他存活托盘的计数
        if (initialized_ && host_) host_->onTrayReleased();
    }

    // 调用方（createLinuxTray）已确认 watcher 在位；这里负责注册对象路径与初始登记
    bool init() {
        DBusConnection* conn = dbus_ ? dbus_->sessionBus() : nullptr;
        if (!conn) {
            std::fprintf(stderr, "[plat] tray requires session D-Bus\n");
            return false;
        }

        // 优先占用主槽位（/StatusNotifierItem + 具名服务名），释放后可复用，兼容所有老版 Watcher；
        // 同一进程同时存在多个托盘时，后续托盘按 SNI 规范直接以唯一对象路径注册，不额外占无用服务名。
        bool expected = false;
        ownsPrimarySlot_ = gPrimarySlotTaken.compare_exchange_strong(expected, true, std::memory_order_acq_rel);
        const uint32_t seq = gTraySeq.fetch_add(1, std::memory_order_relaxed);
        if (ownsPrimarySlot_) {
            sniPath_ = kSniPath;
            menuPath_ = kMenuPath;
            busName_ = "org.kde.StatusNotifierItem-" + std::to_string(getpid()) + "-" + std::to_string(seq);
            DBusError err;
            dbus_error_init(&err);
            const int rc = dbus_bus_request_name(conn, busName_.c_str(), DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
            if (dbus_error_is_set(&err) || rc != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
                if (dbus_error_is_set(&err)) dbus_error_free(&err);
                busName_.clear();
                return false;
            }
            registerArg_ = busName_;
        } else {
            sniPath_ = std::string(kSniPath) + "_" + std::to_string(seq);
            menuPath_ = std::string(kMenuPath) + "_" + std::to_string(seq);
            registerArg_ = sniPath_;
        }

        static const DBusObjectPathVTable kSniVTable{ nullptr, &SniTrayLinux::handleSniMessage, nullptr, nullptr, nullptr,
                                                      nullptr };
        static const DBusObjectPathVTable kMenuVTable{ nullptr, &SniTrayLinux::handleMenuMessage, nullptr, nullptr,
                                                       nullptr, nullptr };
        if (!dbus_connection_register_object_path(conn, sniPath_.c_str(), &kSniVTable, this)) {
            cleanupDbus();
            return false;
        }
        registeredSniPath_ = true;
        if (!dbus_connection_register_object_path(conn, menuPath_.c_str(), &kMenuVTable, this)) {
            cleanupDbus();
            return false;
        }
        registeredMenuPath_ = true;

        if (!registerWithWatcher(/*blocking=*/true)) {
            cleanupDbus();
            return false;
        }
        startWatcherWatch(conn);
        initialized_ = true;
        return true;
    }

    void setTooltip(std::wstring_view tooltip) override {
        tooltipUtf8_ = el::detail::wideToUtf8(tooltip);
        emitSniSignal("NewToolTip");
        emitSniSignal("NewTitle");
    }

    void setIcon(std::wstring_view iconFile) override {
        baseIcon_ = loadTrayIconRgba(iconFile, 64);
        rebuildIcon();
    }

    void setIconRgba(el::RgbaImageView image) override {
        if (image.empty()) return;
        baseIcon_.width = image.width;
        baseIcon_.height = image.height;
        const size_t bytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4u;
        baseIcon_.rgba.assign(image.data, image.data + bytes);
        rebuildIcon();
    }

    void setBadgeDot(el::Color color) override {
        badgeDot_ = color;
        rebuildIcon();
    }

    void clearBadgeDot() override {
        if (!badgeDot_.has_value()) return;
        badgeDot_.reset();
        rebuildIcon();
    }

    void setMenu(std::vector<el::TrayMenuItem> menu) override {
        menu_ = std::move(menu);
        ++menuRevision_;
        DBusConnection* conn = dbus_ ? dbus_->sessionBus() : nullptr;
        if (!conn) return;
        if (DBusMessage* sig = dbus_message_new_signal(menuPath_.c_str(), kMenuIface, "LayoutUpdated")) {
            const uint32_t rev = menuRevision_;
            const int32_t parent = 0;
            dbus_message_append_args(sig, DBUS_TYPE_UINT32, &rev, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INVALID);
            sendAndUnref(conn, sig);
        }
    }

private:
    void rebuildIcon() {
        TrayIconImage composed = baseIcon_;
        if (badgeDot_.has_value()) compositeTrayBadgeDot(composed, *badgeDot_);
        icon_ = packArgbBigEndian(composed);
        emitSniSignal("NewIcon");
    }

    void cleanupDbus() {
        DBusConnection* conn = dbus_ ? dbus_->sessionBus() : nullptr;
        if (!conn) return;
        if (registeredSniPath_) {
            dbus_connection_unregister_object_path(conn, sniPath_.c_str());
            registeredSniPath_ = false;
        }
        if (registeredMenuPath_) {
            dbus_connection_unregister_object_path(conn, menuPath_.c_str());
            registeredMenuPath_ = false;
        }
        if (!busName_.empty()) {
            dbus_bus_release_name(conn, busName_.c_str(), nullptr);
            busName_.clear();
        }
    }

    void emitSniSignal(const char* name) {
        DBusConnection* conn = dbus_ ? dbus_->sessionBus() : nullptr;
        if (!conn) return;
        sendAndUnref(conn, dbus_message_new_signal(sniPath_.c_str(), kSniIface, name));
    }

    // 向 Watcher 注册本 item：init 期同步确认宿主接受，filter 重生回调走异步发送，绝不在 dispatch 中阻塞死锁
    bool registerWithWatcher(bool blocking) {
        DBusConnection* conn = dbus_ ? dbus_->sessionBus() : nullptr;
        if (!conn || registerArg_.empty()) return false;
        DBusMessage* reg = dbus_message_new_method_call(kWatcherName, "/StatusNotifierWatcher", kWatcherName,
                                                        "RegisterStatusNotifierItem");
        if (!reg) return false;
        const char* arg = registerArg_.c_str();
        dbus_message_append_args(reg, DBUS_TYPE_STRING, &arg, DBUS_TYPE_INVALID);
        if (!blocking) {
            dbus_message_set_no_reply(reg, TRUE);
            const bool ok = dbus_connection_send(conn, reg, nullptr) != 0;
            dbus_message_unref(reg);
            if (ok) dbus_connection_flush(conn);
            return ok;
        }
        DBusError err;
        dbus_error_init(&err);
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, reg, 500, &err);
        dbus_message_unref(reg);
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        if (reply) dbus_message_unref(reply);
        return reply != nullptr;
    }

    // 监听 Watcher 重生：面板重启后 watcher 一出现就异步重注册，图标随之恢复
    void startWatcherWatch(DBusConnection* conn) {
        dbus_bus_add_match(conn, kWatcherMatch, nullptr);
        dbus_connection_add_filter(conn, &SniTrayLinux::watcherFilter, this, nullptr);
        watchingWatcher_ = true;
    }

    void stopWatcherWatch() {
        if (!watchingWatcher_) return;
        DBusConnection* conn = dbus_ ? dbus_->sessionBus() : nullptr;
        if (conn) {
            dbus_connection_remove_filter(conn, &SniTrayLinux::watcherFilter, this);
            dbus_bus_remove_match(conn, kWatcherMatch, nullptr);
        }
        watchingWatcher_ = false;
    }

    static DBusHandlerResult watcherFilter(DBusConnection* conn, DBusMessage* msg, void* user) {
        auto* self = static_cast<SniTrayLinux*>(user);
        if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
            const char* name = nullptr;
            const char* oldOwner = nullptr;
            const char* newOwner = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &oldOwner,
                                      DBUS_TYPE_STRING, &newOwner, DBUS_TYPE_INVALID) &&
                name && newOwner && *newOwner && std::strcmp(name, kWatcherName) == 0) {
                self->registerWithWatcher(/*blocking=*/false);
            }
        }
        (void)conn;
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    void appendIconPixmapVariant(DBusMessageIter* iter) const {
        DBusMessageIter var, arr, st, bytes;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a(iiay)", &var);
        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(iiay)", &arr);
        if (icon_.width > 0 && icon_.height > 0 && !icon_.argbBigEndian.empty()) {
            dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, nullptr, &st);
            const int32_t w = icon_.width;
            const int32_t h = icon_.height;
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &w);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &h);
            dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &bytes);
            const uint8_t* ptr = icon_.argbBigEndian.data();
            dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &ptr,
                                                 static_cast<int>(icon_.argbBigEndian.size()));
            dbus_message_iter_close_container(&st, &bytes);
            dbus_message_iter_close_container(&arr, &st);
        }
        dbus_message_iter_close_container(&var, &arr);
        dbus_message_iter_close_container(iter, &var);
    }

    void appendToolTipVariant(DBusMessageIter* iter) const {
        DBusMessageIter var, st, arr;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &var);
        dbus_message_iter_open_container(&var, DBUS_TYPE_STRUCT, nullptr, &st);
        const char* empty = "";
        const char* title = tooltipUtf8_.c_str();
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &empty);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "(iiay)", &arr);
        dbus_message_iter_close_container(&st, &arr);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &title);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &empty);
        dbus_message_iter_close_container(&var, &st);
        dbus_message_iter_close_container(iter, &var);
    }

    bool appendSniProperty(DBusMessageIter* iter, const char* prop) const {
        if (std::strcmp(prop, "Category") == 0) appendStringVariant(iter, "ApplicationStatus");
        else if (std::strcmp(prop, "Id") == 0) appendStringVariant(iter, id_.c_str());
        else if (std::strcmp(prop, "Title") == 0) appendStringVariant(iter, tooltipUtf8_.c_str());
        else if (std::strcmp(prop, "Status") == 0) appendStringVariant(iter, "Active");
        else if (std::strcmp(prop, "IconName") == 0) appendStringVariant(iter, "");
        else if (std::strcmp(prop, "IconThemePath") == 0) appendStringVariant(iter, "");
        else if (std::strcmp(prop, "OverlayIconName") == 0) appendStringVariant(iter, "");
        else if (std::strcmp(prop, "AttentionIconName") == 0) appendStringVariant(iter, "");
        else if (std::strcmp(prop, "AttentionMovieName") == 0) appendStringVariant(iter, "");
        else if (std::strcmp(prop, "IconPixmap") == 0) appendIconPixmapVariant(iter);
        else if (std::strcmp(prop, "OverlayIconPixmap") == 0) appendEmptyPixmapVariant(iter);
        else if (std::strcmp(prop, "AttentionIconPixmap") == 0) appendEmptyPixmapVariant(iter);
        else if (std::strcmp(prop, "ToolTip") == 0) appendToolTipVariant(iter);
        else if (std::strcmp(prop, "ItemIsMenu") == 0) appendBoolVariant(iter, false);
        else if (std::strcmp(prop, "Menu") == 0) appendObjectPathVariant(iter, menuPath_.c_str());
        else if (std::strcmp(prop, "WindowId") == 0) appendUint32Variant(iter, 0);
        else return false;
        return true;
    }

    static DBusHandlerResult handleSniMessage(DBusConnection* conn, DBusMessage* msg, void* user) {
        auto* self = static_cast<SniTrayLinux*>(user);
        if (dbus_message_is_method_call(msg, kSniIface, "Activate")) {
            auto* cb = self->onActivate_;
            void* cbUser = self->user_;
            // 先回 D-Bus 再调业务回调：回调里跑模态循环或销毁托盘均安全且不卡面板
            sendEmptyReply(conn, msg);
            if (cb) cb(cbUser);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kSniIface, "SecondaryActivate") ||
            dbus_message_is_method_call(msg, kSniIface, "ContextMenu") ||
            dbus_message_is_method_call(msg, kSniIface, "Scroll")) {
            sendEmptyReply(conn, msg);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "Get")) {
            const char* iface = nullptr;
            const char* prop = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop,
                                      DBUS_TYPE_INVALID) &&
                prop) {
                DBusMessage* reply = dbus_message_new_method_return(msg);
                if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
                DBusMessageIter iter;
                dbus_message_iter_init_append(reply, &iter);
                if (self->appendSniProperty(&iter, prop)) {
                    sendAndUnref(conn, reply);
                } else {
                    dbus_message_unref(reply);
                    sendUnknownProperty(conn, msg, prop);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "GetAll")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
            DBusMessageIter iter, dict;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
            static const char* kProps[] = {
                "Category",      "Id",           "Title",           "Status",
                "IconName",      "IconThemePath","OverlayIconName", "AttentionIconName",
                "AttentionMovieName", "IconPixmap", "OverlayIconPixmap", "AttentionIconPixmap",
                "ToolTip",       "ItemIsMenu",   "Menu",            "WindowId"
            };
            for (const char* p : kProps) {
                DBusMessageIter entry;
                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &p);
                self->appendSniProperty(&entry, p);
                dbus_message_iter_close_container(&dict, &entry);
            }
            dbus_message_iter_close_container(&iter, &dict);
            sendAndUnref(conn, reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIntrospectIface, "Introspect")) {
            static const char* kXml =
                "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
                "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
                "<node>"
                "<interface name=\"org.freedesktop.DBus.Introspectable\">"
                "<method name=\"Introspect\"><arg name=\"xml\" type=\"s\" direction=\"out\"/></method>"
                "</interface>"
                "<interface name=\"org.freedesktop.DBus.Properties\">"
                "<method name=\"Get\"><arg name=\"interface\" type=\"s\" direction=\"in\"/>"
                "<arg name=\"property\" type=\"s\" direction=\"in\"/><arg name=\"value\" type=\"v\" direction=\"out\"/></method>"
                "<method name=\"GetAll\"><arg name=\"interface\" type=\"s\" direction=\"in\"/>"
                "<arg name=\"properties\" type=\"a{sv}\" direction=\"out\"/></method>"
                "</interface>"
                "<interface name=\"org.kde.StatusNotifierItem\">"
                "<method name=\"Activate\"><arg name=\"x\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"y\" type=\"i\" direction=\"in\"/></method>"
                "<method name=\"SecondaryActivate\"><arg name=\"x\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"y\" type=\"i\" direction=\"in\"/></method>"
                "<method name=\"ContextMenu\"><arg name=\"x\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"y\" type=\"i\" direction=\"in\"/></method>"
                "<method name=\"Scroll\"><arg name=\"delta\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"orientation\" type=\"s\" direction=\"in\"/></method>"
                "<signal name=\"NewTitle\"/><signal name=\"NewIcon\"/><signal name=\"NewToolTip\"/>"
                "<signal name=\"NewStatus\"><arg name=\"status\" type=\"s\"/></signal>"
                "<property name=\"Category\" type=\"s\" access=\"read\"/>"
                "<property name=\"Id\" type=\"s\" access=\"read\"/>"
                "<property name=\"Title\" type=\"s\" access=\"read\"/>"
                "<property name=\"Status\" type=\"s\" access=\"read\"/>"
                "<property name=\"IconName\" type=\"s\" access=\"read\"/>"
                "<property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\"/>"
                "<property name=\"ToolTip\" type=\"(sa(iiay)ss)\" access=\"read\"/>"
                "<property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/>"
                "<property name=\"Menu\" type=\"o\" access=\"read\"/>"
                "<property name=\"WindowId\" type=\"u\" access=\"read\"/>"
                "</interface></node>";
            if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                dbus_message_append_args(reply, DBUS_TYPE_STRING, &kXml, DBUS_TYPE_INVALID);
                sendAndUnref(conn, reply);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    static void appendMenuItemProps(DBusMessageIter* props, const el::TrayMenuItem& item) {
        if (item.separator) {
            appendDictEntryStr(props, "type", "separator");
        } else {
            const std::string label = el::detail::wideToUtf8(item.label);
            appendDictEntryStr(props, "label", label.c_str());
            appendDictEntryBool(props, "enabled", item.enabled);
            appendDictEntryBool(props, "visible", true);
        }
    }

    static DBusHandlerResult handleMenuMessage(DBusConnection* conn, DBusMessage* msg, void* user) {
        auto* self = static_cast<SniTrayLinux*>(user);
        if (dbus_message_is_method_call(msg, kMenuIface, "GetLayout")) {
            int32_t parentId = 0;
            DBusMessageIter reqIt;
            if (dbus_message_iter_init(msg, &reqIt) && dbus_message_iter_get_arg_type(&reqIt) == DBUS_TYPE_INT32) {
                dbus_message_iter_get_basic(&reqIt, &parentId);
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
            DBusMessageIter iter, rootSt, rootProps, children;
            dbus_message_iter_init_append(reply, &iter);
            const uint32_t rev = self->menuRevision_;
            dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &rev);

            dbus_message_iter_open_container(&iter, DBUS_TYPE_STRUCT, nullptr, &rootSt);
            dbus_message_iter_append_basic(&rootSt, DBUS_TYPE_INT32, &parentId);
            dbus_message_iter_open_container(&rootSt, DBUS_TYPE_ARRAY, "{sv}", &rootProps);
            if (parentId == 0) {
                if (!self->menu_.empty()) appendDictEntryStr(&rootProps, "children-display", "submenu");
            } else if (parentId >= 1 && static_cast<size_t>(parentId - 1) < self->menu_.size()) {
                appendMenuItemProps(&rootProps, self->menu_[static_cast<size_t>(parentId - 1)]);
            }
            dbus_message_iter_close_container(&rootSt, &rootProps);

            dbus_message_iter_open_container(&rootSt, DBUS_TYPE_ARRAY, "v", &children);
            if (parentId == 0) {
                for (size_t i = 0; i < self->menu_.size(); ++i) {
                    const int32_t itemId = static_cast<int32_t>(i + 1);
                    DBusMessageIter var, itemSt, props, sub;
                    dbus_message_iter_open_container(&children, DBUS_TYPE_VARIANT, "(ia{sv}av)", &var);
                    dbus_message_iter_open_container(&var, DBUS_TYPE_STRUCT, nullptr, &itemSt);
                    dbus_message_iter_append_basic(&itemSt, DBUS_TYPE_INT32, &itemId);
                    dbus_message_iter_open_container(&itemSt, DBUS_TYPE_ARRAY, "{sv}", &props);
                    appendMenuItemProps(&props, self->menu_[i]);
                    dbus_message_iter_close_container(&itemSt, &props);
                    dbus_message_iter_open_container(&itemSt, DBUS_TYPE_ARRAY, "v", &sub);
                    dbus_message_iter_close_container(&itemSt, &sub);
                    dbus_message_iter_close_container(&var, &itemSt);
                    dbus_message_iter_close_container(&children, &var);
                }
            }
            dbus_message_iter_close_container(&rootSt, &children);
            dbus_message_iter_close_container(&iter, &rootSt);
            sendAndUnref(conn, reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "GetGroupProperties")) {
            std::vector<int32_t> ids;
            DBusMessageIter reqIt;
            if (dbus_message_iter_init(msg, &reqIt) && dbus_message_iter_get_arg_type(&reqIt) == DBUS_TYPE_ARRAY) {
                DBusMessageIter idArr;
                dbus_message_iter_recurse(&reqIt, &idArr);
                while (dbus_message_iter_get_arg_type(&idArr) == DBUS_TYPE_INT32) {
                    int32_t id = 0;
                    dbus_message_iter_get_basic(&idArr, &id);
                    ids.push_back(id);
                    dbus_message_iter_next(&idArr);
                }
            }
            if (ids.empty()) {
                for (size_t i = 0; i < self->menu_.size(); ++i) ids.push_back(static_cast<int32_t>(i + 1));
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
            DBusMessageIter iter, arr;
            dbus_message_iter_init_append(reply, &iter);
            dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "(ia{sv})", &arr);
            for (int32_t id : ids) {
                DBusMessageIter st, props;
                dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, nullptr, &st);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &id);
                dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &props);
                if (id == 0) {
                    if (!self->menu_.empty()) appendDictEntryStr(&props, "children-display", "submenu");
                } else if (id >= 1 && static_cast<size_t>(id - 1) < self->menu_.size()) {
                    appendMenuItemProps(&props, self->menu_[static_cast<size_t>(id - 1)]);
                }
                dbus_message_iter_close_container(&st, &props);
                dbus_message_iter_close_container(&arr, &st);
            }
            dbus_message_iter_close_container(&iter, &arr);
            sendAndUnref(conn, reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "Event")) {
            int32_t id = 0;
            const char* eventId = nullptr;
            DBusMessageIter iter;
            if (dbus_message_iter_init(msg, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_INT32) {
                dbus_message_iter_get_basic(&iter, &id);
                if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&iter, &eventId);
                }
            }
            void (*cb)(void*, int) = nullptr;
            void* cbUser = nullptr;
            int command = 0;
            if (eventId && std::strcmp(eventId, "clicked") == 0 && id >= 1 &&
                static_cast<size_t>(id - 1) < self->menu_.size()) {
                const el::TrayMenuItem& item = self->menu_[static_cast<size_t>(id - 1)];
                if (!item.separator && item.enabled && self->onCommand_) {
                    cb = self->onCommand_;
                    cbUser = self->user_;
                    command = item.command;
                }
            }
            // 先回复 D-Bus 再执行回调，防止回调里阻塞/模态/销毁托盘影响宿主
            sendEmptyReply(conn, msg);
            if (cb) cb(cbUser, command);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "AboutToShow")) {
            if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                dbus_bool_t needUpdate = FALSE;
                dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &needUpdate, DBUS_TYPE_INVALID);
                sendAndUnref(conn, reply);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "Get")) {
            const char* iface = nullptr;
            const char* prop = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop,
                                      DBUS_TYPE_INVALID) &&
                prop) {
                DBusMessage* reply = dbus_message_new_method_return(msg);
                if (!reply) return DBUS_HANDLER_RESULT_HANDLED;
                DBusMessageIter iter;
                dbus_message_iter_init_append(reply, &iter);
                if (std::strcmp(prop, "Version") == 0) {
                    appendUint32Variant(&iter, 3);
                    sendAndUnref(conn, reply);
                } else if (std::strcmp(prop, "TextDirection") == 0) {
                    appendStringVariant(&iter, "ltr");
                    sendAndUnref(conn, reply);
                } else if (std::strcmp(prop, "Status") == 0) {
                    appendStringVariant(&iter, "normal");
                    sendAndUnref(conn, reply);
                } else {
                    dbus_message_unref(reply);
                    sendUnknownProperty(conn, msg, prop);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "GetAll")) {
            if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                DBusMessageIter iter, dict;
                dbus_message_iter_init_append(reply, &iter);
                dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
                appendDictEntryUint32(&dict, "Version", 3);
                appendDictEntryStr(&dict, "TextDirection", "ltr");
                appendDictEntryStr(&dict, "Status", "normal");
                dbus_message_iter_close_container(&iter, &dict);
                sendAndUnref(conn, reply);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIntrospectIface, "Introspect")) {
            static const char* kMenuXml =
                "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
                "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
                "<node>"
                "<interface name=\"org.freedesktop.DBus.Introspectable\">"
                "<method name=\"Introspect\"><arg name=\"xml\" type=\"s\" direction=\"out\"/></method>"
                "</interface>"
                "<interface name=\"org.freedesktop.DBus.Properties\">"
                "<method name=\"Get\"><arg name=\"interface\" type=\"s\" direction=\"in\"/>"
                "<arg name=\"property\" type=\"s\" direction=\"in\"/><arg name=\"value\" type=\"v\" direction=\"out\"/></method>"
                "<method name=\"GetAll\"><arg name=\"interface\" type=\"s\" direction=\"in\"/>"
                "<arg name=\"properties\" type=\"a{sv}\" direction=\"out\"/></method>"
                "</interface>"
                "<interface name=\"com.canonical.dbusmenu\">"
                "<method name=\"GetLayout\">"
                "<arg name=\"parentId\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"recursionDepth\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>"
                "<arg name=\"revision\" type=\"u\" direction=\"out\"/>"
                "<arg name=\"layout\" type=\"(ia{sv}av)\" direction=\"out\"/>"
                "</method>"
                "<method name=\"GetGroupProperties\">"
                "<arg name=\"ids\" type=\"ai\" direction=\"in\"/>"
                "<arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>"
                "<arg name=\"properties\" type=\"a(ia{sv})\" direction=\"out\"/>"
                "</method>"
                "<method name=\"Event\">"
                "<arg name=\"id\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"eventId\" type=\"s\" direction=\"in\"/>"
                "<arg name=\"data\" type=\"v\" direction=\"in\"/>"
                "<arg name=\"timestamp\" type=\"u\" direction=\"in\"/>"
                "</method>"
                "<method name=\"AboutToShow\">"
                "<arg name=\"id\" type=\"i\" direction=\"in\"/>"
                "<arg name=\"needUpdate\" type=\"b\" direction=\"out\"/>"
                "</method>"
                "<signal name=\"LayoutUpdated\">"
                "<arg name=\"revision\" type=\"u\"/><arg name=\"parent\" type=\"i\"/>"
                "</signal>"
                "<property name=\"Version\" type=\"u\" access=\"read\"/>"
                "<property name=\"TextDirection\" type=\"s\" access=\"read\"/>"
                "<property name=\"Status\" type=\"s\" access=\"read\"/>"
                "</interface></node>";
            if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                dbus_message_append_args(reply, DBUS_TYPE_STRING, &kMenuXml, DBUS_TYPE_INVALID);
                sendAndUnref(conn, reply);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DbusLoopHost* dbus_ = nullptr;
    TrayLoopHost* host_ = nullptr;
    void* user_ = nullptr;
    void (*onCommand_)(void*, int) = nullptr;
    void (*onActivate_)(void*) = nullptr;
    std::string id_;
    std::string busName_;
    std::string sniPath_;
    std::string menuPath_;
    std::string registerArg_;      // 注册给 Watcher 的参数：主槽位为服务名，其余为对象路径
    std::string tooltipUtf8_;
    std::vector<el::TrayMenuItem> menu_;
    TrayIconImage baseIcon_;
    std::optional<el::Color> badgeDot_;
    SniIconBitmap icon_;
    uint32_t menuRevision_ = 1;
    bool ownsPrimarySlot_ = false;
    bool registeredSniPath_ = false;
    bool registeredMenuPath_ = false;
    bool watchingWatcher_ = false;
    bool initialized_ = false;
};

// 开发/验证开关：EL_TRAY_BACKEND=auto|sni|xembed
enum class BackendChoice { Auto, Sni, XEmbed };

BackendChoice trayBackendChoice() {
    const char* env = std::getenv("EL_TRAY_BACKEND");
    if (!env) return BackendChoice::Auto;
    if (std::strcmp(env, "sni") == 0) return BackendChoice::Sni;
    if (std::strcmp(env, "xembed") == 0) return BackendChoice::XEmbed;
    return BackendChoice::Auto;
}

bool trayTraceEnabled() {
    static const bool enabled = std::getenv("EL_TRACE_TRAY") != nullptr;
    return enabled;
}

bool watcherPresent(DBusConnection* conn) {
    DBusError err;
    dbus_error_init(&err);
    const bool present = dbus_bus_name_has_owner(conn, kWatcherName, &err) != 0;
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    return present;
}

}  // namespace

// 选路：auto 时 SNI 优先、XEmbed 回退；无宿主时返回 nullptr（避免应用把主窗口藏进不存在的托盘）
el::Tray* createLinuxTray(const el::TrayConfig& cfg, DbusLoopHost* dbus, TrayLoopHost* host) {
    DBusConnection* conn = dbus ? dbus->sessionBus() : nullptr;
    const BackendChoice choice = trayBackendChoice();

    if (choice != BackendChoice::XEmbed && conn && watcherPresent(conn)) {
        auto* sni = new SniTrayLinux(cfg, dbus, host);
        if (sni->init()) {
            if (trayTraceEnabled()) std::fprintf(stderr, "[plat] tray backend: sni\n");
            return sni;
        }
        delete sni;
    }
    if (choice != BackendChoice::Sni) {
        if (el::Tray* xembed = createXEmbedTrayLinux(cfg, host)) {
            if (trayTraceEnabled()) std::fprintf(stderr, "[plat] tray backend: xembed\n");
            return xembed;
        }
    }
    if (choice == BackendChoice::Sni && !conn) {
        std::fprintf(stderr, "[plat] tray requires session D-Bus\n");
    } else {
        std::fprintf(stderr, "[plat] no tray host (StatusNotifierWatcher / XEmbed selection both unavailable)\n");
    }
    return nullptr;
}

}  // namespace elx
