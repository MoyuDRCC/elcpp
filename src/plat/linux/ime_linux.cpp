// Linux 中文输入法三级适配：Fcitx5 D-Bus → IBus D-Bus（Portal 优先）→ Xlib XIM 兜底。
// 遵循 13-IME交互时序.md：150ms 有界超时防死锁、实时候选窗跟随、禁用/失焦必清组合态。
#include "plat_linux_internal.h"
#include "utf.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace elx {
namespace {

constexpr int kDbusKeyTimeoutMs = 150;

// ---- 优先级 1：Fcitx5 D-Bus ----
class Fcitx5ImeClient final : public LinuxImeClient {
public:
    Fcitx5ImeClient(DbusLoopHost* host, const LinuxImeCallbacks& cb) : host_(host), cb_(cb) {}

    ~Fcitx5ImeClient() override { destroyContext(); }

    bool init() {
        DBusConnection* conn = host_ ? host_->sessionBus() : nullptr;
        if (!conn) return false;
        DBusError err;
        dbus_error_init(&err);
        dbus_bool_t hasOwner = dbus_bus_name_has_owner(conn, "org.fcitx.Fcitx5", &err);
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        if (!hasOwner) {
            dbus_error_init(&err);
            hasOwner = dbus_bus_name_has_owner(conn, "org.freedesktop.portal.Fcitx", &err);
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
        }
        if (!hasOwner) return false;

        service_ = dbus_bus_name_has_owner(conn, "org.freedesktop.portal.Fcitx", nullptr)
                       ? "org.freedesktop.portal.Fcitx"
                       : "org.fcitx.Fcitx5";
        constexpr const char* kImPath = "/org/freedesktop/portal/inputmethod";
        DBusMessage* msg =
            dbus_message_new_method_call(service_.c_str(), kImPath, "org.fcitx.Fcitx.InputMethod1", "CreateInputContext");
        if (!msg) return false;
        DBusMessageIter iter, arr, entry;
        dbus_message_iter_init_append(msg, &iter);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "(ss)", &arr);
        const char* k1 = "program";
        const char* v1 = "elcpp";
        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, nullptr, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k1);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &v1);
        dbus_message_iter_close_container(&arr, &entry);
        dbus_message_iter_close_container(&iter, &arr);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, kDbusKeyTimeoutMs, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            return false;
        }
        const char* path = nullptr;
        DBusMessageIter riter;
        if (dbus_message_iter_init(reply, &riter) && dbus_message_iter_get_arg_type(&riter) == DBUS_TYPE_OBJECT_PATH) {
            dbus_message_iter_get_basic(&riter, &path);
        }
        if (path && *path) icPath_ = path;
        dbus_message_unref(reply);
        if (icPath_.empty()) return false;

        // 启用客户端内联预编辑（Capability::Preedit = 1 << 1 | FormattedPreedit = 1 << 4）
        DBusMessage* capMsg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                           "org.fcitx.Fcitx.InputContext1", "SetCapability");
        if (capMsg) {
            const uint64_t caps = (1ull << 1) | (1ull << 4);
            dbus_message_append_args(capMsg, DBUS_TYPE_UINT64, &caps, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, capMsg, nullptr);
            dbus_message_unref(capMsg);
        }

        matchRule_ = "type='signal',interface='org.fcitx.Fcitx.InputContext1',path='" + icPath_ + "'";
        dbus_bus_add_match(conn, matchRule_.c_str(), nullptr);
        dbus_connection_add_filter(conn, &Fcitx5ImeClient::dbusFilter, this, nullptr);
        filterInstalled_ = true;
        alive_ = true;
        return true;
    }

    void setEnabled(bool enabled) override {
        if (enabled_ == enabled) return;
        enabled_ = enabled;
        if (!enabled) cancelComposition();
        syncFocus();
    }

    void setFocus(bool focused) override {
        if (focused_ == focused) return;
        focused_ = focused;
        if (!focused) cancelComposition();
        syncFocus();
    }

    void setCursorRectScreen(int x, int y, int w, int h) override {
        if (!alive_ || icPath_.empty()) return;
        DBusConnection* conn = host_->sessionBus();
        if (!conn) return;
        DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                        "org.fcitx.Fcitx.InputContext1", "SetCursorRect");
        if (!msg) return;
        const int32_t ix = x, iy = y, iw = w, ih = h;
        dbus_message_append_args(msg, DBUS_TYPE_INT32, &ix, DBUS_TYPE_INT32, &iy, DBUS_TYPE_INT32, &iw,
                                 DBUS_TYPE_INT32, &ih, DBUS_TYPE_INVALID);
        dbus_connection_send(conn, msg, nullptr);
        dbus_message_unref(msg);
    }

    void cancelComposition() override {
        if (composing_) {
            composing_ = false;
            if (cb_.onPreeditEnd) cb_.onPreeditEnd(cb_.user);
        }
        if (!alive_ || icPath_.empty()) return;
        DBusConnection* conn = host_->sessionBus();
        if (!conn) return;
        DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                        "org.fcitx.Fcitx.InputContext1", "Reset");
        if (msg) {
            dbus_connection_send(conn, msg, nullptr);
            dbus_message_unref(msg);
        }
    }

    bool filterKeyEvent(const XKeyEvent& ev, uint32_t keysym, bool isRelease) override {
        if (!alive_ || !enabled_ || !focused_ || icPath_.empty()) return false;
        DBusConnection* conn = host_->sessionBus();
        if (!conn) return false;
        DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                        "org.fcitx.Fcitx.InputContext1", "ProcessKeyEvent");
        if (!msg) return false;
        const uint32_t sym = keysym;
        const uint32_t keycode = ev.keycode;
        const uint32_t state = ev.state;
        const dbus_bool_t rel = isRelease ? TRUE : FALSE;
        const uint32_t ts = static_cast<uint32_t>(ev.time);
        dbus_message_append_args(msg, DBUS_TYPE_UINT32, &sym, DBUS_TYPE_UINT32, &keycode, DBUS_TYPE_UINT32, &state,
                                 DBUS_TYPE_BOOLEAN, &rel, DBUS_TYPE_UINT32, &ts, DBUS_TYPE_INVALID);

        DBusError err;
        dbus_error_init(&err);
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, kDbusKeyTimeoutMs, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            // 守护进程超时或重启：立即放行按键并清除组合态，避免卡死
            cancelComposition();
            return false;
        }
        dbus_bool_t handled = FALSE;
        dbus_message_get_args(reply, nullptr, DBUS_TYPE_BOOLEAN, &handled, DBUS_TYPE_INVALID);
        dbus_message_unref(reply);
        host_->drainDbus();  // 同帧排空预编辑/提交信号，消除 1 帧延迟
        return handled != FALSE;
    }

    bool isComposing() const override { return composing_; }

private:
    void syncFocus() {
        if (!alive_ || icPath_.empty()) return;
        DBusConnection* conn = host_->sessionBus();
        if (!conn) return;
        const char* method = (focused_ && enabled_) ? "FocusIn" : "FocusOut";
        DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                        "org.fcitx.Fcitx.InputContext1", method);
        if (msg) {
            dbus_connection_send(conn, msg, nullptr);
            dbus_message_unref(msg);
        }
    }

    void destroyContext() {
        DBusConnection* conn = host_ ? host_->sessionBus() : nullptr;
        if (conn && filterInstalled_) {
            dbus_connection_remove_filter(conn, &Fcitx5ImeClient::dbusFilter, this);
            if (!matchRule_.empty()) dbus_bus_remove_match(conn, matchRule_.c_str(), nullptr);
            filterInstalled_ = false;
        }
        if (conn && alive_ && !icPath_.empty()) {
            DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                            "org.fcitx.Fcitx.InputContext1", "DestroyIC");
            if (msg) {
                dbus_connection_send(conn, msg, nullptr);
                dbus_message_unref(msg);
            }
        }
        alive_ = false;
        icPath_.clear();
    }

    static DBusHandlerResult dbusFilter(DBusConnection*, DBusMessage* msg, void* user) {
        auto* self = static_cast<Fcitx5ImeClient*>(user);
        if (!self || dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_SIGNAL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        const char* path = dbus_message_get_path(msg);
        if (!path || self->icPath_ != path) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;

        if (dbus_message_is_signal(msg, "org.fcitx.Fcitx.InputContext1", "CommitString")) {
            const char* text = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID) && text) {
                const bool wasComposing = self->composing_;
                self->composing_ = false;
                if (self->cb_.onCommit) self->cb_.onCommit(self->cb_.user, el::detail::utf8ToWide(text));
                if (wasComposing && self->cb_.onPreeditEnd) self->cb_.onPreeditEnd(self->cb_.user);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal(msg, "org.fcitx.Fcitx.InputContext1", "UpdateFormattedPreedit")) {
            DBusMessageIter iter, arr;
            std::string combined;
            if (dbus_message_iter_init(msg, &iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&iter, &arr);
                while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT) {
                    DBusMessageIter st;
                    dbus_message_iter_recurse(&arr, &st);
                    if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING) {
                        const char* seg = nullptr;
                        dbus_message_iter_get_basic(&st, &seg);
                        if (seg) combined += seg;
                    }
                    dbus_message_iter_next(&arr);
                }
            }
            if (!combined.empty()) {
                if (!self->composing_) {
                    self->composing_ = true;
                    if (self->cb_.onPreeditStart) self->cb_.onPreeditStart(self->cb_.user);
                }
                if (self->cb_.onPreeditUpdate) self->cb_.onPreeditUpdate(self->cb_.user, el::detail::utf8ToWide(combined));
            } else if (self->composing_) {
                self->composing_ = false;
                if (self->cb_.onPreeditEnd) self->cb_.onPreeditEnd(self->cb_.user);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DbusLoopHost* host_ = nullptr;
    LinuxImeCallbacks cb_{};
    std::string service_;
    std::string icPath_;
    std::string matchRule_;
    bool filterInstalled_ = false;
    bool alive_ = false;
    bool enabled_ = false;
    bool focused_ = false;
    bool composing_ = false;
};

// ---- 优先级 2：IBus D-Bus（Portal 优先，回退私有总线；按当前 DISPLAY 优先匹配会话文件） ----
std::vector<std::string> discoverIBusAddresses() {
    std::vector<std::string> addrs;
    if (const char* env = std::getenv("IBUS_ADDRESS")) {
        if (*env) addrs.emplace_back(env);
    }
    const char* home = std::getenv("HOME");
    if (!home || !*home) return addrs;
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(home) / ".config" / "ibus" / "bus";
    if (!std::filesystem::exists(dir, ec)) return addrs;

    // 从 DISPLAY 提取编号（如 ":0.0" → "unix-0"）以优先命中当前会话文件
    std::string displayTag;
    if (const char* dpy = std::getenv("DISPLAY")) {
        if (const char* colon = std::strrchr(dpy, ':')) {
            std::string num(colon + 1);
            const size_t dot = num.find('.');
            if (dot != std::string::npos) num.resize(dot);
            if (!num.empty()) displayTag = "unix-" + num;
        }
    }

    std::vector<std::string> matched;
    std::vector<std::string> others;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file()) continue;
        std::ifstream in(entry.path());
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("IBUS_ADDRESS=", 0) == 0) {
                const std::string addr = line.substr(13);
                if (addr.empty()) break;
                const std::string fname = entry.path().filename().string();
                if (!displayTag.empty() && fname.find(displayTag) != std::string::npos) matched.push_back(addr);
                else others.push_back(addr);
                break;
            }
        }
    }
    for (auto& a : matched) addrs.push_back(std::move(a));
    for (auto& a : others) addrs.push_back(std::move(a));
    return addrs;
}

class IBusImeClient final : public LinuxImeClient {
public:
    IBusImeClient(DbusLoopHost* host, const LinuxImeCallbacks& cb) : host_(host), cb_(cb) {}
    ~IBusImeClient() override { cleanup(); }

    bool init() {
        // 1. 优先尝试 session D-Bus 上的 org.freedesktop.portal.IBus
        if (DBusConnection* session = host_ ? host_->sessionBus() : nullptr) {
            if (dbus_bus_name_has_owner(session, "org.freedesktop.portal.IBus", nullptr)) {
                conn_ = session;
                ownsConn_ = false;
                service_ = "org.freedesktop.portal.IBus";
                if (createContext("/org/freedesktop/IBus", "org.freedesktop.IBus.Portal")) return true;
                conn_ = nullptr;
            }
        }
        // 2. 回退到 IBus 私有 D-Bus 地址（按候选列表逐一尝试，避免命中过期会话文件）
        for (const std::string& addr : discoverIBusAddresses()) {
            DBusError err;
            dbus_error_init(&err);
            conn_ = dbus_connection_open_private(addr.c_str(), &err);
            if (!conn_ || dbus_error_is_set(&err)) {
                if (dbus_error_is_set(&err)) dbus_error_free(&err);
                if (conn_) {
                    dbus_connection_close(conn_);
                    dbus_connection_unref(conn_);
                    conn_ = nullptr;
                }
                continue;
            }
            // 必须关闭 exit_on_disconnect：否则 ibus-daemon 重启会直接 _exit(1) 杀死宿主进程
            dbus_connection_set_exit_on_disconnect(conn_, FALSE);
            ownsConn_ = true;
            dbus_bus_register(conn_, nullptr);
            if (host_) host_->registerConnection(conn_);
            service_ = "org.freedesktop.IBus";
            if (createContext("/org/freedesktop/IBus", "org.freedesktop.IBus")) return true;
            cleanup();
        }
        return false;
    }

    void setEnabled(bool enabled) override {
        if (enabled_ == enabled) return;
        enabled_ = enabled;
        if (!enabled) cancelComposition();
        syncFocus();
    }

    void setFocus(bool focused) override {
        if (focused_ == focused) return;
        focused_ = focused;
        if (!focused) cancelComposition();
        syncFocus();
    }

    void setCursorRectScreen(int x, int y, int w, int h) override {
        if (!conn_ || icPath_.empty()) return;
        DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                        "org.freedesktop.IBus.InputContext", "SetCursorLocation");
        if (!msg) return;
        const int32_t ix = x, iy = y, iw = w, ih = h;
        dbus_message_append_args(msg, DBUS_TYPE_INT32, &ix, DBUS_TYPE_INT32, &iy, DBUS_TYPE_INT32, &iw,
                                 DBUS_TYPE_INT32, &ih, DBUS_TYPE_INVALID);
        dbus_connection_send(conn_, msg, nullptr);
        dbus_message_unref(msg);
    }

    void cancelComposition() override {
        if (composing_) {
            composing_ = false;
            if (cb_.onPreeditEnd) cb_.onPreeditEnd(cb_.user);
        }
        if (!conn_ || icPath_.empty()) return;
        DBusMessage* msg =
            dbus_message_new_method_call(service_.c_str(), icPath_.c_str(), "org.freedesktop.IBus.InputContext", "Reset");
        if (msg) {
            dbus_connection_send(conn_, msg, nullptr);
            dbus_message_unref(msg);
        }
    }

    bool filterKeyEvent(const XKeyEvent& ev, uint32_t keysym, bool isRelease) override {
        if (!conn_ || !enabled_ || !focused_ || icPath_.empty()) return false;
        DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                        "org.freedesktop.IBus.InputContext", "ProcessKeyEvent");
        if (!msg) return false;
        const uint32_t sym = keysym;
        const uint32_t keycode = ev.keycode >= 8 ? (ev.keycode - 8) : ev.keycode;  // IBus 使用 evdev 码
        uint32_t state = ev.state;
        if (isRelease) state |= (1u << 30);  // IBUS_RELEASE_MASK
        dbus_message_append_args(msg, DBUS_TYPE_UINT32, &sym, DBUS_TYPE_UINT32, &keycode, DBUS_TYPE_UINT32, &state,
                                 DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn_, msg, kDbusKeyTimeoutMs, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            cancelComposition();
            return false;
        }
        dbus_bool_t handled = FALSE;
        dbus_message_get_args(reply, nullptr, DBUS_TYPE_BOOLEAN, &handled, DBUS_TYPE_INVALID);
        dbus_message_unref(reply);
        if (host_) host_->drainDbus();
        return handled != FALSE;
    }

    bool isComposing() const override { return composing_; }

private:
    bool createContext(const char* objPath, const char* iface) {
        DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), objPath, iface, "CreateInputContext");
        if (!msg) return false;
        const char* name = "elcpp";
        dbus_message_append_args(msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn_, msg, kDbusKeyTimeoutMs, &err);
        dbus_message_unref(msg);
        if (!reply || dbus_error_is_set(&err)) {
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
            if (reply) dbus_message_unref(reply);
            return false;
        }
        const char* path = nullptr;
        if (dbus_message_get_args(reply, nullptr, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID) && path) {
            icPath_ = path;
        }
        dbus_message_unref(reply);
        if (icPath_.empty()) return false;

        // IBUS_CAP_PREEDIT_TEXT (1) | IBUS_CAP_FOCUS (8)
        DBusMessage* capMsg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                           "org.freedesktop.IBus.InputContext", "SetCapabilities");
        if (capMsg) {
            const uint32_t caps = 1u | 8u;
            dbus_message_append_args(capMsg, DBUS_TYPE_UINT32, &caps, DBUS_TYPE_INVALID);
            dbus_connection_send(conn_, capMsg, nullptr);
            dbus_message_unref(capMsg);
        }
        matchRule_ = "type='signal',interface='org.freedesktop.IBus.InputContext',path='" + icPath_ + "'";
        dbus_bus_add_match(conn_, matchRule_.c_str(), nullptr);
        dbus_connection_add_filter(conn_, &IBusImeClient::dbusFilter, this, nullptr);
        filterInstalled_ = true;
        return true;
    }

    void syncFocus() {
        if (!conn_ || icPath_.empty()) return;
        const char* method = (focused_ && enabled_) ? "FocusIn" : "FocusOut";
        DBusMessage* msg =
            dbus_message_new_method_call(service_.c_str(), icPath_.c_str(), "org.freedesktop.IBus.InputContext", method);
        if (msg) {
            dbus_connection_send(conn_, msg, nullptr);
            dbus_message_unref(msg);
        }
    }

    void cleanup() {
        if (conn_ && filterInstalled_) {
            dbus_connection_remove_filter(conn_, &IBusImeClient::dbusFilter, this);
            if (!matchRule_.empty()) dbus_bus_remove_match(conn_, matchRule_.c_str(), nullptr);
            filterInstalled_ = false;
        }
        if (conn_ && !icPath_.empty()) {
            DBusMessage* msg = dbus_message_new_method_call(service_.c_str(), icPath_.c_str(),
                                                            "org.freedesktop.IBus.Service", "Destroy");
            if (msg) {
                dbus_connection_send(conn_, msg, nullptr);
                dbus_message_unref(msg);
            }
            icPath_.clear();
        }
        if (conn_ && ownsConn_) {
            if (host_) host_->unregisterConnection(conn_);
            dbus_connection_close(conn_);
            dbus_connection_unref(conn_);
        }
        conn_ = nullptr;
        ownsConn_ = false;
    }

    // 从 IBusText variant 中取出字符串（结构为 (sa{sv}sv) 的第 3 个字段）
    static std::string extractIBusText(DBusMessageIter* iter) {
        if (dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_VARIANT) return {};
        DBusMessageIter var, st;
        dbus_message_iter_recurse(iter, &var);
        if (dbus_message_iter_get_arg_type(&var) != DBUS_TYPE_STRUCT) return {};
        dbus_message_iter_recurse(&var, &st);
        if (!dbus_message_iter_next(&st)) return {};  // 跳过类型名 "IBusText"
        if (!dbus_message_iter_next(&st)) return {};  // 跳过 attachments dict
        if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING) {
            const char* text = nullptr;
            dbus_message_iter_get_basic(&st, &text);
            return text ? std::string(text) : std::string();
        }
        return {};
    }

    static DBusHandlerResult dbusFilter(DBusConnection*, DBusMessage* msg, void* user) {
        auto* self = static_cast<IBusImeClient*>(user);
        if (!self || dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_SIGNAL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        const char* path = dbus_message_get_path(msg);
        if (!path || self->icPath_ != path) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;

        if (dbus_message_is_signal(msg, "org.freedesktop.IBus.InputContext", "CommitText")) {
            DBusMessageIter iter;
            if (dbus_message_iter_init(msg, &iter)) {
                const std::string text = extractIBusText(&iter);
                const bool wasComposing = self->composing_;
                self->composing_ = false;
                if (!text.empty() && self->cb_.onCommit) {
                    self->cb_.onCommit(self->cb_.user, el::detail::utf8ToWide(text));
                }
                if (wasComposing && self->cb_.onPreeditEnd) self->cb_.onPreeditEnd(self->cb_.user);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal(msg, "org.freedesktop.IBus.InputContext", "UpdatePreeditText") ||
            dbus_message_is_signal(msg, "org.freedesktop.IBus.InputContext", "UpdatePreeditTextWithMode")) {
            DBusMessageIter iter;
            std::string text;
            dbus_bool_t visible = TRUE;
            if (dbus_message_iter_init(msg, &iter)) {
                text = extractIBusText(&iter);
                if (dbus_message_iter_next(&iter) && dbus_message_iter_next(&iter) &&
                    dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_BOOLEAN) {
                    dbus_message_iter_get_basic(&iter, &visible);
                }
            }
            if (visible && !text.empty()) {
                if (!self->composing_) {
                    self->composing_ = true;
                    if (self->cb_.onPreeditStart) self->cb_.onPreeditStart(self->cb_.user);
                }
                if (self->cb_.onPreeditUpdate) self->cb_.onPreeditUpdate(self->cb_.user, el::detail::utf8ToWide(text));
            } else if (self->composing_) {
                self->composing_ = false;
                if (self->cb_.onPreeditEnd) self->cb_.onPreeditEnd(self->cb_.user);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal(msg, "org.freedesktop.IBus.InputContext", "HidePreeditText")) {
            if (self->composing_) {
                self->composing_ = false;
                if (self->cb_.onPreeditEnd) self->cb_.onPreeditEnd(self->cb_.user);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DbusLoopHost* host_ = nullptr;
    LinuxImeCallbacks cb_{};
    DBusConnection* conn_ = nullptr;
    bool ownsConn_ = false;
    std::string service_;
    std::string icPath_;
    std::string matchRule_;
    bool filterInstalled_ = false;
    bool enabled_ = false;
    bool focused_ = false;
    bool composing_ = false;
};

// ---- 优先级 3：Xlib XIM 兜底 ----
class XimImeClient final : public LinuxImeClient {
public:
    XimImeClient(Display* dpy, ::Window xid, const LinuxImeCallbacks& cb) : dpy_(dpy), xid_(xid), cb_(cb) {}
    ~XimImeClient() override {
        if (ic_) XDestroyIC(ic_);
        if (im_) XCloseIM(im_);
    }

    bool init() {
        if (!XSupportsLocale()) return false;
        XSetLocaleModifiers("");
        im_ = XOpenIM(dpy_, nullptr, nullptr, nullptr);
        if (!im_) return false;
        ic_ = XCreateIC(im_, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, xid_, XNFocusWindow,
                        xid_, nullptr);
        if (!ic_) {
            XCloseIM(im_);
            im_ = nullptr;
            return false;
        }
        return true;
    }

    void setEnabled(bool enabled) override {
        enabled_ = enabled;
        syncFocus();
    }
    void setFocus(bool focused) override {
        focused_ = focused;
        syncFocus();
    }
    void setCursorRectScreen(int, int, int, int) override {}
    void cancelComposition() override {
        if (ic_) {
            if (char* pending = Xutf8ResetIC(ic_)) XFree(pending);
        }
    }

    bool filterKeyEvent(const XKeyEvent& ev, uint32_t, bool isRelease) override {
        if (!ic_ || !enabled_ || !focused_) return false;
        XEvent copy{};
        copy.xkey = ev;
        if (XFilterEvent(&copy, xid_)) return true;
        if (isRelease) return false;
        char buf[128];
        KeySym ks = 0;
        int status = 0;
        const int len = Xutf8LookupString(ic_, &copy.xkey, buf, static_cast<int>(sizeof(buf) - 1), &ks, &status);
        if ((status == XLookupChars || status == XLookupBoth) && len > 0) {
            buf[len] = '\0';
            const std::wstring wide = el::detail::utf8ToWide(std::string_view(buf, static_cast<size_t>(len)));
            // XLookupChars 表示输入法/死键直出串（含英文候选词）；XLookupBoth 仅截获多字符或非 ASCII，避免抢占常规按键
            const bool isImeCommit =
                (status == XLookupChars) || (!wide.empty() && (wide.size() > 1 || wide[0] >= 0x80));
            if (!wide.empty() && isImeCommit && cb_.onCommit) {
                cb_.onCommit(cb_.user, wide);
                return true;
            }
        }
        return false;
    }

    bool isComposing() const override { return false; }

private:
    void syncFocus() {
        if (!ic_) return;
        if (focused_ && enabled_) XSetICFocus(ic_);
        else XUnsetICFocus(ic_);
    }

    Display* dpy_ = nullptr;
    ::Window xid_ = 0;
    LinuxImeCallbacks cb_{};
    XIM im_ = nullptr;
    XIC ic_ = nullptr;
    bool enabled_ = false;
    bool focused_ = false;
};

}  // namespace

std::unique_ptr<LinuxImeClient> createLinuxImeClient(WindowContext& ctx, const LinuxImeCallbacks& cb) {
    auto fcitx = std::make_unique<Fcitx5ImeClient>(ctx.dbus, cb);
    if (fcitx->init()) return fcitx;

    auto ibus = std::make_unique<IBusImeClient>(ctx.dbus, cb);
    if (ibus->init()) return ibus;

    auto xim = std::make_unique<XimImeClient>(ctx.display, ctx.xid, cb);
    if (xim->init()) return xim;

    return nullptr;
}

}  // namespace elx
