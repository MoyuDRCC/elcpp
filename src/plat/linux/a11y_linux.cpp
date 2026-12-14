// Linux 无障碍：语义快照 → AT-SPI2 D-Bus 服务（19 §4/§5）
// 通过会话总线 org.a11y.Bus 发现无障碍总线，注册私有 D-Bus 连接至主循环 poll()，
// 暴露 org.a11y.atspi.{Accessible,Application,Component,Action,Value,Text,EditableText,Table,Cache} 与标准事件信号。
#include "a11y_linux.h"

#include "el/version.h"
#include "utf.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace elx {
namespace {

constexpr const char* kAtspiRootPath = "/org/a11y/atspi/accessible/root";
constexpr const char* kAtspiPrefix = "/org/a11y/atspi/accessible";
constexpr const char* kAtspiCachePath = "/org/a11y/atspi/cache";
constexpr const char* kAtspiNullPath = "/org/a11y/atspi/null";

constexpr const char* kIfaceIntrospect = "org.freedesktop.DBus.Introspectable";
constexpr const char* kIfaceProps = "org.freedesktop.DBus.Properties";
constexpr const char* kIfaceAccessible = "org.a11y.atspi.Accessible";
constexpr const char* kIfaceApplication = "org.a11y.atspi.Application";
constexpr const char* kIfaceComponent = "org.a11y.atspi.Component";
constexpr const char* kIfaceAction = "org.a11y.atspi.Action";
constexpr const char* kIfaceValue = "org.a11y.atspi.Value";
constexpr const char* kIfaceText = "org.a11y.atspi.Text";
constexpr const char* kIfaceEditableText = "org.a11y.atspi.EditableText";
constexpr const char* kIfaceTable = "org.a11y.atspi.Table";
constexpr const char* kIfaceCache = "org.a11y.atspi.Cache";
constexpr const char* kIfaceEvObject = "org.a11y.atspi.Event.Object";
constexpr const char* kIfaceEvFocus = "org.a11y.atspi.Event.Focus";
constexpr const char* kIfaceEvWindow = "org.a11y.atspi.Event.Window";

// 标准 AT-SPI2 Role 常量（与 atspi-constants.h 对齐）
constexpr uint32_t kRoleAlert = 2;
constexpr uint32_t kRoleCheckBox = 7;
constexpr uint32_t kRoleComboBox = 11;
constexpr uint32_t kRoleDialog = 16;
constexpr uint32_t kRoleFrame = 22;
constexpr uint32_t kRoleLabel = 28;
constexpr uint32_t kRoleList = 30;
constexpr uint32_t kRoleListItem = 31;
constexpr uint32_t kRoleMenu = 32;
constexpr uint32_t kRoleMenuBar = 33;
constexpr uint32_t kRoleMenuItem = 34;
constexpr uint32_t kRolePageTab = 36;
constexpr uint32_t kRolePageTabList = 37;
constexpr uint32_t kRolePanel = 38;
constexpr uint32_t kRoleProgressBar = 41;
constexpr uint32_t kRolePushButton = 42;
constexpr uint32_t kRoleRadioButton = 43;
constexpr uint32_t kRoleScrollBar = 47;
constexpr uint32_t kRoleSeparator = 49;
constexpr uint32_t kRoleSlider = 50;
constexpr uint32_t kRoleSpinButton = 51;
constexpr uint32_t kRoleStatusBar = 53;
constexpr uint32_t kRoleTable = 54;
constexpr uint32_t kRoleTableCell = 55;
constexpr uint32_t kRoleToolTip = 63;
constexpr uint32_t kRoleTree = 64;
constexpr uint32_t kRoleApplication = 75;
constexpr uint32_t kRoleEntry = 77;
constexpr uint32_t kRoleLink = 86;
constexpr uint32_t kRoleTableRow = 88;
constexpr uint32_t kRoleTreeItem = 89;
constexpr uint32_t kRoleListBox = 96;

// 标准 AT-SPI2 State 位索引（AtspiStateType）
constexpr uint32_t kStateActive = 1;
constexpr uint32_t kStateChecked = 4;
constexpr uint32_t kStateEditable = 6;
constexpr uint32_t kStateEnabled = 7;
constexpr uint32_t kStateExpandable = 8;
constexpr uint32_t kStateExpanded = 9;
constexpr uint32_t kStateFocusable = 10;
constexpr uint32_t kStateFocused = 11;
constexpr uint32_t kStateModal = 16;
constexpr uint32_t kStateSelectable = 21;
constexpr uint32_t kStateSelected = 22;
constexpr uint32_t kStateSensitive = 23;
constexpr uint32_t kStateShowing = 24;
constexpr uint32_t kStateVisible = 28;
constexpr uint32_t kStateCheckable = 38;

void setStateBit(uint32_t bits[2], uint32_t state) {
    if (state < 32) bits[0] |= (1u << state);
    else if (state < 64) bits[1] |= (1u << (state - 32));
}

uint32_t atspiRoleOf(el::Role role) {
    switch (role) {
        case el::Role::Button: return kRolePushButton;
        case el::Role::Checkbox: return kRoleCheckBox;
        case el::Role::Radio: return kRoleRadioButton;
        case el::Role::Switch: return kRoleCheckBox;
        case el::Role::TextBox: return kRoleEntry;
        case el::Role::ComboBox: return kRoleComboBox;
        case el::Role::Slider: return kRoleSlider;
        case el::Role::List: return kRoleList;
        case el::Role::ListBox: return kRoleListBox;
        case el::Role::ListItem: return kRoleListItem;
        case el::Role::Option: return kRoleListItem;
        case el::Role::Table: return kRoleTable;
        case el::Role::Row: return kRoleTableRow;
        case el::Role::Cell: return kRoleTableCell;
        case el::Role::Dialog: return kRoleDialog;
        case el::Role::Tooltip: return kRoleToolTip;
        case el::Role::Text: return kRoleLabel;
        case el::Role::Link: return kRoleLink;
        case el::Role::ProgressBar: return kRoleProgressBar;
        case el::Role::ScrollBar: return kRoleScrollBar;
        case el::Role::Menu: return kRoleMenu;
        case el::Role::MenuItem: return kRoleMenuItem;
        case el::Role::MenuBar: return kRoleMenuBar;
        case el::Role::Tab: return kRolePageTab;
        case el::Role::TabList: return kRolePageTabList;
        case el::Role::Tree: return kRoleTree;
        case el::Role::TreeItem: return kRoleTreeItem;
        case el::Role::Alert: return kRoleAlert;
        case el::Role::Status: return kRoleStatusBar;
        case el::Role::Separator: return kRoleSeparator;
        case el::Role::SpinButton: return kRoleSpinButton;
        default: return kRolePanel;
    }
}

const char* atspiRoleName(uint32_t role) {
    switch (role) {
        case kRoleApplication: return "application";
        case kRoleFrame: return "frame";
        case kRoleAlert: return "alert";
        case kRoleCheckBox: return "check box";
        case kRoleComboBox: return "combo box";
        case kRoleDialog: return "dialog";
        case kRoleLabel: return "label";
        case kRoleList: return "list";
        case kRoleListBox: return "list box";
        case kRoleListItem: return "list item";
        case kRoleMenu: return "menu";
        case kRoleMenuBar: return "menu bar";
        case kRoleMenuItem: return "menu item";
        case kRolePageTab: return "page tab";
        case kRolePageTabList: return "page tab list";
        case kRoleProgressBar: return "progress bar";
        case kRolePushButton: return "push button";
        case kRoleRadioButton: return "radio button";
        case kRoleScrollBar: return "scroll bar";
        case kRoleSeparator: return "separator";
        case kRoleSlider: return "slider";
        case kRoleSpinButton: return "spin button";
        case kRoleStatusBar: return "status bar";
        case kRoleTable: return "table";
        case kRoleTableCell: return "table cell";
        case kRoleTableRow: return "table row";
        case kRoleToolTip: return "tool tip";
        case kRoleTree: return "tree";
        case kRoleTreeItem: return "tree item";
        case kRoleEntry: return "text";
        case kRoleLink: return "link";
        default: return "panel";
    }
}

struct ScreenRect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
};

struct CachedNode {
    el::A11yNode raw;
    std::string labelUtf8;
    std::string valueUtf8;
    std::string hintUtf8;
    ScreenRect winRect{};      // 相对窗口客户区像素
    ScreenRect screenRect{};   // 屏幕物理像素
    std::vector<int> children; // 快照内子节点索引
};

struct WindowEntry {
    WindowContext* ctx = nullptr;
    int winId = 0;
    std::vector<CachedNode> nodes;
    std::vector<int> topChildren;
    std::vector<std::pair<uint32_t, int>> byId;
    int32_t originX = 0;
    int32_t originY = 0;

    int findIndex(uint32_t nodeId) const {
        auto it = std::lower_bound(byId.begin(), byId.end(), nodeId,
                                   [](const std::pair<uint32_t, int>& p, uint32_t k) { return p.first < k; });
        return (it != byId.end() && it->first == nodeId) ? it->second : -1;
    }
};

// D-Bus 编组辅助
void appendObjRef(DBusMessageIter* it, const char* bus, const char* path) {
    DBusMessageIter st;
    dbus_message_iter_open_container(it, DBUS_TYPE_STRUCT, nullptr, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &bus);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_OBJECT_PATH, &path);
    dbus_message_iter_close_container(it, &st);
}

void appendStrVariant(DBusMessageIter* it, const char* val) {
    DBusMessageIter var;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(it, &var);
}

void appendI32Variant(DBusMessageIter* it, int32_t val) {
    DBusMessageIter var;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "i", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &val);
    dbus_message_iter_close_container(it, &var);
}

void appendDoubleVariant(DBusMessageIter* it, double val) {
    DBusMessageIter var;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "d", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_DOUBLE, &val);
    dbus_message_iter_close_container(it, &var);
}

void appendObjRefVariant(DBusMessageIter* it, const char* bus, const char* path) {
    DBusMessageIter var;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "(so)", &var);
    appendObjRef(&var, bus, path);
    dbus_message_iter_close_container(it, &var);
}

void appendDictEntryStrStr(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter ent;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(dict, &ent);
}

void appendDictEntryPropStr(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter ent;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    appendStrVariant(&ent, val);
    dbus_message_iter_close_container(dict, &ent);
}

void appendDictEntryPropI32(DBusMessageIter* dict, const char* key, int32_t val) {
    DBusMessageIter ent;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    appendI32Variant(&ent, val);
    dbus_message_iter_close_container(dict, &ent);
}

void appendDictEntryPropDouble(DBusMessageIter* dict, const char* key, double val) {
    DBusMessageIter ent;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    appendDoubleVariant(&ent, val);
    dbus_message_iter_close_container(dict, &ent);
}

void appendDictEntryPropRef(DBusMessageIter* dict, const char* key, const char* bus, const char* path) {
    DBusMessageIter ent;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    appendObjRefVariant(&ent, bus, path);
    dbus_message_iter_close_container(dict, &ent);
}

bool hasAction(const el::A11yNode& n) {
    return n.invokable || n.togglable || n.expandable || n.selectable;
}

bool hasTextIface(const el::A11yNode& n) {
    return n.role == el::Role::TextBox || !n.value.empty() || n.valueSettable;
}

bool hasTableIface(const el::A11yNode& n) {
    return n.role == el::Role::Table && (n.rowCount > 0 || n.colCount > 0);
}

std::vector<const char*> interfacesOfNode(const el::A11yNode& n) {
    std::vector<const char*> list;
    list.push_back(kIfaceAccessible);
    list.push_back(kIfaceComponent);
    if (hasAction(n)) list.push_back(kIfaceAction);
    if (n.hasRange) list.push_back(kIfaceValue);
    if (hasTextIface(n)) list.push_back(kIfaceText);
    if (n.valueSettable) list.push_back(kIfaceEditableText);
    if (hasTableIface(n)) list.push_back(kIfaceTable);
    return list;
}

void statesOfNode(const el::A11yNode& n, uint32_t out[2]) {
    out[0] = 0;
    out[1] = 0;
    if (!n.disabled) {
        setStateBit(out, kStateEnabled);
        setStateBit(out, kStateSensitive);
    }
    setStateBit(out, kStateVisible);
    if (!n.offscreen) setStateBit(out, kStateShowing);
    if (n.focusable) setStateBit(out, kStateFocusable);
    if (n.focused) setStateBit(out, kStateFocused);
    if (n.togglable) {
        setStateBit(out, kStateCheckable);
        if (n.checked) setStateBit(out, kStateChecked);
    }
    if (n.expandable) {
        setStateBit(out, kStateExpandable);
        if (n.expanded) setStateBit(out, kStateExpanded);
    }
    if (n.selectable) {
        setStateBit(out, kStateSelectable);
        if (n.selected) setStateBit(out, kStateSelected);
    }
    if (n.valueSettable) setStateBit(out, kStateEditable);
    if (n.role == el::Role::Dialog) setStateBit(out, kStateModal);
}

void statesOfWindow(const WindowContext& ctx, uint32_t out[2]) {
    out[0] = 0;
    out[1] = 0;
    setStateBit(out, kStateEnabled);
    setStateBit(out, kStateSensitive);
    if (ctx.visible && !ctx.hidden) {
        setStateBit(out, kStateVisible);
        setStateBit(out, kStateShowing);
    }
    if (ctx.focused) setStateBit(out, kStateActive);
}

// 统计 UTF-8 码点数，按码点切片（org.a11y.atspi.Text 索引以 Unicode 字符为单位）
int32_t utf8CharCount(const std::string& s) {
    int32_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0u) != 0x80u) ++count;
    }
    return count;
}

std::string utf8Slice(const std::string& s, int32_t start, int32_t end) {
    const int32_t total = utf8CharCount(s);
    if (start < 0) start = 0;
    if (end < 0 || end > total) end = total;
    if (start >= end) return {};
    size_t byteStart = s.size(), byteEnd = s.size();
    int32_t idx = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0u) != 0x80u) {
            if (idx == start) byteStart = i;
            if (idx == end) {
                byteEnd = i;
                break;
            }
            ++idx;
        }
    }
    if (byteStart >= byteEnd) return {};
    return s.substr(byteStart, byteEnd - byteStart);
}

std::string windowPath(int winId) {
    return std::string(kAtspiPrefix) + "/w" + std::to_string(winId);
}

std::string nodePath(int winId, uint32_t nodeId) {
    return std::string(kAtspiPrefix) + "/w" + std::to_string(winId) + "/n" + std::to_string(nodeId);
}

struct ParsedPath {
    enum Kind { Invalid, Root, Window, Node } kind = Invalid;
    int winId = 0;
    uint32_t nodeId = 0;
};

ParsedPath parseAccessiblePath(const char* path) {
    ParsedPath out;
    if (!path) return out;
    if (std::strcmp(path, kAtspiRootPath) == 0) {
        out.kind = ParsedPath::Root;
        return out;
    }
    const size_t prefixLen = std::strlen(kAtspiPrefix);
    if (std::strncmp(path, kAtspiPrefix, prefixLen) != 0 || path[prefixLen] != '/') return out;
    const char* p = path + prefixLen + 1;
    if (*p != 'w') return out;
    ++p;
    char* end = nullptr;
    const long wid = std::strtol(p, &end, 10);
    if (end == p || wid <= 0) return out;
    out.winId = static_cast<int>(wid);
    if (*end == '\0') {
        out.kind = ParsedPath::Window;
        return out;
    }
    if (end[0] == '/' && end[1] == 'n') {
        char* end2 = nullptr;
        const unsigned long nid = std::strtoul(end + 2, &end2, 10);
        if (end2 != end + 2 && *end2 == '\0' && nid > 0) {
            out.kind = ParsedPath::Node;
            out.nodeId = static_cast<uint32_t>(nid);
            return out;
        }
    }
    return ParsedPath{};
}

// 查询 AT-SPI2 无障碍总线地址：优先 AT_SPI_BUS_ADDRESS，否则向会话总线 org.a11y.Bus.GetAddress 请求
std::string discoverAtspiBusAddress(DBusConnection* sessionBus) {
    if (const char* env = std::getenv("AT_SPI_BUS_ADDRESS"); env && *env) {
        return std::string(env);
    }
    if (!sessionBus) return {};
    DBusMessage* msg = dbus_message_new_method_call("org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress");
    if (!msg) return {};
    DBusError err;
    dbus_error_init(&err);
    DBusMessage* reply = dbus_connection_send_with_reply_and_block(sessionBus, msg, 1500, &err);
    dbus_message_unref(msg);
    std::string addr;
    if (reply) {
        const char* s = nullptr;
        if (dbus_message_get_args(reply, &err, DBUS_TYPE_STRING, &s, DBUS_TYPE_INVALID) && s && *s) {
            addr = s;
        }
        dbus_message_unref(reply);
    }
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    return addr;
}

class LinuxA11yImpl final : public LinuxA11y {
public:
    explicit LinuxA11yImpl(DbusLoopHost* dbus) : dbus_(dbus) {
        init();
    }

    ~LinuxA11yImpl() override {
        shutdown();
    }

    void setHost(const el::A11yHost& host) override { host_ = host; }

    void onWindowCreated(WindowContext& ctx) override {
        WindowEntry entry;
        entry.ctx = &ctx;
        entry.winId = ctx.id;
        windows_.push_back(std::move(entry));
        if (!conn_) return;
        const int idx = static_cast<int>(windows_.size()) - 1;
        const std::string wpath = windowPath(ctx.id);
        emitSignalObjRef(kAtspiRootPath, kIfaceEvObject, "ChildrenChanged", "add", idx, 0, busName_.c_str(),
                         wpath.c_str());
        emitSignalI32(wpath.c_str(), kIfaceEvWindow, "Create", "", 0, 0, 0);
        dbus_connection_flush(conn_);
    }

    void onWindowDestroyed(WindowContext& ctx) override {
        for (size_t i = 0; i < windows_.size(); ++i) {
            if (windows_[i].ctx != &ctx) continue;
            const int wid = windows_[i].winId;
            windows_.erase(windows_.begin() + static_cast<ptrdiff_t>(i));
            if (conn_) {
                const std::string wpath = windowPath(wid);
                emitSignalI32(wpath.c_str(), kIfaceEvWindow, "Destroy", "", 0, 0, 0);
                emitSignalObjRef(kAtspiRootPath, kIfaceEvObject, "ChildrenChanged", "remove", static_cast<int32_t>(i),
                                 0, busName_.c_str(), wpath.c_str());
                dbus_connection_flush(conn_);
            }
            return;
        }
    }

    void refreshWindow(WindowContext& ctx) override {
        if (!conn_ || !clientAttached_ || host_.collect == nullptr) return;
        WindowEntry* entry = findWindowByCtx(&ctx);
        if (!entry) return;
        rebuildWindowSnapshot(*entry);
    }

    bool active() const override { return conn_ != nullptr && clientAttached_; }

    void notify(WindowContext& ctx, el::A11yEvent ev, uint32_t nodeId) override {
        if (!conn_ || !clientAttached_) return;
        WindowEntry* entry = findWindowByCtx(&ctx);
        if (!entry) return;
        rebuildWindowSnapshot(*entry);

        const std::string wpath = windowPath(entry->winId);
        if (ev == el::A11yEvent::StructureChanged) {
            emitSignalObjRef(wpath.c_str(), kIfaceEvObject, "ChildrenChanged", "add", 0, 0, busName_.c_str(),
                             wpath.c_str());
            dbus_connection_flush(conn_);
            return;
        }

        const int idx = entry->findIndex(nodeId);
        if (idx < 0) return;
        const CachedNode& cn = entry->nodes[static_cast<size_t>(idx)];
        const std::string npath = nodePath(entry->winId, nodeId);

        switch (ev) {
            case el::A11yEvent::Focus:
                if (lastFocusedWinId_ > 0 && lastFocusedNodeId_ > 0 &&
                    (lastFocusedWinId_ != entry->winId || lastFocusedNodeId_ != nodeId)) {
                    const std::string prevPath = nodePath(lastFocusedWinId_, lastFocusedNodeId_);
                    emitSignalI32(prevPath.c_str(), kIfaceEvObject, "StateChanged", "focused", 0, 0, 0);
                }
                lastFocusedWinId_ = entry->winId;
                lastFocusedNodeId_ = nodeId;
                emitSignalI32(npath.c_str(), kIfaceEvObject, "StateChanged", "focused", 1, 0, 0);
                emitSignalI32(npath.c_str(), kIfaceEvFocus, "Focus", "", 0, 0, 0);
                break;
            case el::A11yEvent::NameChanged:
                emitSignalStr(npath.c_str(), kIfaceEvObject, "PropertyChange", "accessible-name", 0, 0,
                              cn.labelUtf8.c_str());
                break;
            case el::A11yEvent::ValueChanged:
                emitSignalStr(npath.c_str(), kIfaceEvObject, "PropertyChange", "accessible-value", 0, 0,
                              cn.valueUtf8.c_str());
                break;
            case el::A11yEvent::RangeValueChanged:
                emitSignalDouble(npath.c_str(), kIfaceEvObject, "PropertyChange", "accessible-value", 0, 0,
                                 cn.raw.valueNow);
                break;
            case el::A11yEvent::Toggle:
                emitSignalI32(npath.c_str(), kIfaceEvObject, "StateChanged", "checked", cn.raw.checked ? 1 : 0, 0, 0);
                break;
            case el::A11yEvent::ExpandedChanged:
                emitSignalI32(npath.c_str(), kIfaceEvObject, "StateChanged", "expanded", cn.raw.expanded ? 1 : 0, 0, 0);
                break;
            case el::A11yEvent::SelectionChanged:
                emitSignalI32(npath.c_str(), kIfaceEvObject, "StateChanged", "selected", cn.raw.selected ? 1 : 0, 0, 0);
                break;
            default: break;
        }
        dbus_connection_flush(conn_);
    }

private:
    void init() {
        if (!dbus_) return;
        const std::string addr = discoverAtspiBusAddress(dbus_->sessionBus());
        if (addr.empty()) return;

        DBusError err;
        dbus_error_init(&err);
        DBusConnection* c = dbus_connection_open_private(addr.c_str(), &err);
        if (!c || dbus_error_is_set(&err)) {
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
            if (c) {
                dbus_connection_close(c);
                dbus_connection_unref(c);
            }
            return;
        }
        dbus_connection_set_exit_on_disconnect(c, FALSE);
        if (!dbus_bus_register(c, &err)) {
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
            dbus_connection_close(c);
            dbus_connection_unref(c);
            return;
        }
        const char* unique = dbus_bus_get_unique_name(c);
        if (!unique || !*unique) {
            dbus_connection_close(c);
            dbus_connection_unref(c);
            return;
        }
        conn_ = c;
        busName_ = unique;

        static const DBusObjectPathVTable kAccessibleVTable{ nullptr, &LinuxA11yImpl::onAccessibleMsg,
                                                             nullptr, nullptr, nullptr, nullptr };
        static const DBusObjectPathVTable kCacheVTable{ nullptr, &LinuxA11yImpl::onCacheMsg,
                                                        nullptr, nullptr, nullptr, nullptr };
        dbus_connection_register_fallback(conn_, kAtspiPrefix, &kAccessibleVTable, this);
        dbus_connection_register_object_path(conn_, kAtspiCachePath, &kCacheVTable, this);
        dbus_->registerConnection(conn_);

        // 向 org.a11y.atspi.Registry 挂载本应用根节点
        embedInRegistry();
    }

    void embedInRegistry() {
        DBusMessage* msg = dbus_message_new_method_call("org.a11y.atspi.Registry", "/org/a11y/atspi/root",
                                                        "org.a11y.atspi.Socket", "Embed");
        if (!msg) return;
        DBusMessageIter it;
        dbus_message_iter_init_append(msg, &it);
        appendObjRef(&it, busName_.c_str(), kAtspiRootPath);

        DBusError err;
        dbus_error_init(&err);
        DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn_, msg, 1500, &err);
        dbus_message_unref(msg);
        if (reply) {
            DBusMessageIter rit;
            if (dbus_message_iter_init(reply, &rit) && dbus_message_iter_get_arg_type(&rit) == DBUS_TYPE_STRUCT) {
                DBusMessageIter st;
                dbus_message_iter_recurse(&rit, &st);
                const char* bus = nullptr;
                const char* path = nullptr;
                if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&st, &bus);
                    if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_OBJECT_PATH) {
                        dbus_message_iter_get_basic(&st, &path);
                        if (bus && *bus && path && *path) {
                            desktopBus_ = bus;
                            desktopPath_ = path;
                        }
                    }
                }
            }
            dbus_message_unref(reply);
        }
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
    }

    void shutdown() {
        if (!conn_) return;
        dbus_connection_unregister_object_path(conn_, kAtspiCachePath);
        dbus_connection_unregister_object_path(conn_, kAtspiPrefix);
        if (dbus_) dbus_->unregisterConnection(conn_);
        dbus_connection_close(conn_);
        dbus_connection_unref(conn_);
        conn_ = nullptr;
    }

    WindowEntry* findWindowByCtx(WindowContext* ctx) {
        for (auto& w : windows_) {
            if (w.ctx == ctx) return &w;
        }
        return nullptr;
    }

    WindowEntry* findWindowById(int winId, int* outIdx = nullptr) {
        for (size_t i = 0; i < windows_.size(); ++i) {
            if (windows_[i].winId == winId) {
                if (outIdx) *outIdx = static_cast<int>(i);
                return &windows_[i];
            }
        }
        return nullptr;
    }

    void rebuildWindowSnapshot(WindowEntry& entry) {
        if (!entry.ctx || !host_.collect) return;
        std::vector<el::A11yNode> rawNodes;
        host_.collect(host_.user, entry.ctx->window, rawNodes);

        int rx = 0, ry = 0;
        ::Window child = 0;
        if (entry.ctx->display && entry.ctx->xid) {
            XTranslateCoordinates(entry.ctx->display, entry.ctx->xid,
                                  RootWindow(entry.ctx->display, entry.ctx->screen), 0, 0, &rx, &ry, &child);
        }
        entry.originX = rx;
        entry.originY = ry;

        const double scale = entry.ctx->dpi > 0.f ? static_cast<double>(entry.ctx->dpi) / 96.0 : 1.0;
        entry.nodes.clear();
        entry.nodes.reserve(rawNodes.size());
        entry.topChildren.clear();
        entry.byId.clear();
        entry.byId.reserve(rawNodes.size());

        for (size_t i = 0; i < rawNodes.size(); ++i) {
            CachedNode cn;
            cn.raw = std::move(rawNodes[i]);
            cn.labelUtf8 = el::detail::wideToUtf8(cn.raw.label);
            cn.valueUtf8 = el::detail::wideToUtf8(cn.raw.value);
            cn.hintUtf8 = el::detail::wideToUtf8(cn.raw.hint);
            cn.winRect.x = static_cast<int32_t>(std::lround(cn.raw.bounds.x * scale));
            cn.winRect.y = static_cast<int32_t>(std::lround(cn.raw.bounds.y * scale));
            cn.winRect.w = static_cast<int32_t>(std::lround(cn.raw.bounds.w * scale));
            cn.winRect.h = static_cast<int32_t>(std::lround(cn.raw.bounds.h * scale));
            cn.screenRect = { rx + cn.winRect.x, ry + cn.winRect.y, cn.winRect.w, cn.winRect.h };
            entry.byId.emplace_back(cn.raw.id, static_cast<int>(i));
            entry.nodes.push_back(std::move(cn));
        }
        std::sort(entry.byId.begin(), entry.byId.end(),
                  [](const std::pair<uint32_t, int>& a, const std::pair<uint32_t, int>& b) {
                      return a.first < b.first;
                  });

        for (size_t i = 0; i < entry.nodes.size(); ++i) {
            const int p = entry.nodes[i].raw.parent;
            if (p >= 0 && static_cast<size_t>(p) < entry.nodes.size()) {
                entry.nodes[static_cast<size_t>(p)].children.push_back(static_cast<int>(i));
            } else {
                entry.topChildren.push_back(static_cast<int>(i));
            }
        }
    }

    // ---- 信号发射（标准 AT-SPI2 签名 siiva{sv}）----
    void emitSignalBase(const char* path, const char* iface, const char* member, const char* detail, int32_t d1,
                        int32_t d2, const std::function<void(DBusMessageIter*)>& appendAny) {
        if (!conn_) return;
        DBusMessage* sig = dbus_message_new_signal(path, iface, member);
        if (!sig) return;
        DBusMessageIter it;
        dbus_message_iter_init_append(sig, &it);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &detail);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &d1);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &d2);
        appendAny(&it);
        DBusMessageIter dict;
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
        dbus_message_iter_close_container(&it, &dict);
        dbus_connection_send(conn_, sig, nullptr);
        dbus_message_unref(sig);
    }

    void emitSignalI32(const char* path, const char* iface, const char* member, const char* detail, int32_t d1,
                       int32_t d2, int32_t val) {
        emitSignalBase(path, iface, member, detail, d1, d2,
                       [val](DBusMessageIter* it) { appendI32Variant(it, val); });
    }

    void emitSignalStr(const char* path, const char* iface, const char* member, const char* detail, int32_t d1,
                       int32_t d2, const char* val) {
        emitSignalBase(path, iface, member, detail, d1, d2,
                       [val](DBusMessageIter* it) { appendStrVariant(it, val ? val : ""); });
    }

    void emitSignalDouble(const char* path, const char* iface, const char* member, const char* detail, int32_t d1,
                          int32_t d2, double val) {
        emitSignalBase(path, iface, member, detail, d1, d2,
                       [val](DBusMessageIter* it) { appendDoubleVariant(it, val); });
    }

    void emitSignalObjRef(const char* path, const char* iface, const char* member, const char* detail, int32_t d1,
                          int32_t d2, const char* bus, const char* refPath) {
        emitSignalBase(path, iface, member, detail, d1, d2,
                       [bus, refPath](DBusMessageIter* it) { appendObjRefVariant(it, bus, refPath); });
    }

    // ---- D-Bus 分发 ----
    static DBusHandlerResult onCacheMsg(DBusConnection* conn, DBusMessage* msg, void* user) {
        auto* self = static_cast<LinuxA11yImpl*>(user);
        self->clientAttached_ = true;
        return self->handleCache(conn, msg);
    }

    static DBusHandlerResult onAccessibleMsg(DBusConnection* conn, DBusMessage* msg, void* user) {
        auto* self = static_cast<LinuxA11yImpl*>(user);
        self->clientAttached_ = true;
        return self->handleAccessible(conn, msg);
    }

    void appendCacheItem(DBusMessageIter* arr, const char* objPath, const char* parentBus, const char* parentPath,
                         const std::vector<std::string>& childPaths, const std::vector<const char*>& ifaces,
                         const char* name, uint32_t role, const char* desc, const uint32_t states[2]) {
        DBusMessageIter item;
        dbus_message_iter_open_container(arr, DBUS_TYPE_STRUCT, nullptr, &item);
        appendObjRef(&item, busName_.c_str(), objPath);
        appendObjRef(&item, busName_.c_str(), kAtspiRootPath);
        appendObjRef(&item, parentBus, parentPath);

        DBusMessageIter ch;
        dbus_message_iter_open_container(&item, DBUS_TYPE_ARRAY, "(so)", &ch);
        for (const auto& cp : childPaths) appendObjRef(&ch, busName_.c_str(), cp.c_str());
        dbus_message_iter_close_container(&item, &ch);

        DBusMessageIter ifs;
        dbus_message_iter_open_container(&item, DBUS_TYPE_ARRAY, "s", &ifs);
        for (const char* iface : ifaces) dbus_message_iter_append_basic(&ifs, DBUS_TYPE_STRING, &iface);
        dbus_message_iter_close_container(&item, &ifs);

        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &name);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_UINT32, &role);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &desc);

        DBusMessageIter st;
        dbus_message_iter_open_container(&item, DBUS_TYPE_ARRAY, "u", &st);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_UINT32, &states[0]);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_UINT32, &states[1]);
        dbus_message_iter_close_container(&item, &st);

        dbus_message_iter_close_container(arr, &item);
    }

    DBusHandlerResult handleCache(DBusConnection* conn, DBusMessage* msg) {
        if (dbus_message_is_method_call(msg, kIfaceCache, "GetItems")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, arr;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "((so)(so)(so)a(so)assusau)", &arr);

            // 应用根节点
            std::vector<std::string> winPaths;
            for (const auto& w : windows_) winPaths.push_back(windowPath(w.winId));
            uint32_t appState[2] = { 0, 0 };
            const char* pBus = desktopBus_.empty() ? "" : desktopBus_.c_str();
            const char* pPath = desktopPath_.empty() ? kAtspiNullPath : desktopPath_.c_str();
            appendCacheItem(&arr, kAtspiRootPath, pBus, pPath, winPaths, { kIfaceAccessible, kIfaceApplication },
                            "elcpp", kRoleApplication, "", appState);

            // 各窗口与其节点
            for (auto& w : windows_) {
                if (w.nodes.empty() && w.ctx) rebuildWindowSnapshot(w);
                const std::string wp = windowPath(w.winId);
                std::vector<std::string> topPaths;
                for (int idx : w.topChildren) topPaths.push_back(nodePath(w.winId, w.nodes[static_cast<size_t>(idx)].raw.id));
                uint32_t wState[2] = { 0, 0 };
                if (w.ctx) statesOfWindow(*w.ctx, wState);
                const char* title = (w.ctx && !w.ctx->titleUtf8.empty()) ? w.ctx->titleUtf8.c_str() : "elcpp";
                appendCacheItem(&arr, wp.c_str(), busName_.c_str(), kAtspiRootPath, topPaths,
                                { kIfaceAccessible, kIfaceComponent }, title, kRoleFrame, "", wState);

                for (size_t i = 0; i < w.nodes.size(); ++i) {
                    const CachedNode& cn = w.nodes[i];
                    const std::string np = nodePath(w.winId, cn.raw.id);
                    const std::string pp =
                        cn.raw.parent < 0 ? wp : nodePath(w.winId, w.nodes[static_cast<size_t>(cn.raw.parent)].raw.id);
                    std::vector<std::string> cpaths;
                    cpaths.reserve(cn.children.size());
                    for (int ci : cn.children) {
                        cpaths.push_back(nodePath(w.winId, w.nodes[static_cast<size_t>(ci)].raw.id));
                    }
                    uint32_t nState[2] = { 0, 0 };
                    statesOfNode(cn.raw, nState);
                    appendCacheItem(&arr, np.c_str(), busName_.c_str(), pp.c_str(), cpaths, interfacesOfNode(cn.raw),
                                    cn.labelUtf8.c_str(), atspiRoleOf(cn.raw.role), cn.hintUtf8.c_str(), nState);
                }
            }

            dbus_message_iter_close_container(&it, &arr);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DBusHandlerResult sendNotFound(DBusConnection* conn, DBusMessage* msg) {
        DBusMessage* err = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_OBJECT, "accessible object not found");
        dbus_connection_send(conn, err, nullptr);
        dbus_message_unref(err);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    DBusHandlerResult handleAccessible(DBusConnection* conn, DBusMessage* msg) {
        const ParsedPath pp = parseAccessiblePath(dbus_message_get_path(msg));
        if (pp.kind == ParsedPath::Invalid) return sendNotFound(conn, msg);

        if (dbus_message_is_method_call(msg, kIfaceIntrospect, "Introspect")) {
            static const char* kXml =
                "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
                "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
                "<node>"
                "<interface name=\"org.freedesktop.DBus.Properties\"/>"
                "<interface name=\"org.a11y.atspi.Accessible\"/>"
                "<interface name=\"org.a11y.atspi.Application\"/>"
                "<interface name=\"org.a11y.atspi.Component\"/>"
                "<interface name=\"org.a11y.atspi.Action\"/>"
                "<interface name=\"org.a11y.atspi.Value\"/>"
                "<interface name=\"org.a11y.atspi.Text\"/>"
                "<interface name=\"org.a11y.atspi.EditableText\"/>"
                "<interface name=\"org.a11y.atspi.Table\"/>"
                "</node>";
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &kXml, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        WindowEntry* win = nullptr;
        int winIdx = -1;
        CachedNode* node = nullptr;
        int nodeIdx = -1;
        if (pp.kind == ParsedPath::Window || pp.kind == ParsedPath::Node) {
            win = findWindowById(pp.winId, &winIdx);
            if (!win) return sendNotFound(conn, msg);
            if (win->nodes.empty() && win->ctx) rebuildWindowSnapshot(*win);
            if (pp.kind == ParsedPath::Node) {
                nodeIdx = win->findIndex(pp.nodeId);
                if (nodeIdx < 0) return sendNotFound(conn, msg);
                node = &win->nodes[static_cast<size_t>(nodeIdx)];
            }
        }

        // ---- org.freedesktop.DBus.Properties ----
        if (dbus_message_is_method_call(msg, kIfaceProps, "Get")) {
            return handlePropGet(conn, msg, pp, win, node);
        }
        if (dbus_message_is_method_call(msg, kIfaceProps, "GetAll")) {
            return handlePropGetAll(conn, msg, pp, win, node);
        }
        if (dbus_message_is_method_call(msg, kIfaceProps, "Set")) {
            return handlePropSet(conn, msg, pp, win, node);
        }

        // ---- org.a11y.atspi.Accessible ----
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetRole")) {
            uint32_t role = kRoleApplication;
            if (pp.kind == ParsedPath::Window) role = kRoleFrame;
            else if (node) role = atspiRoleOf(node->raw.role);
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_UINT32, &role, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetRoleName") ||
            dbus_message_is_method_call(msg, kIfaceAccessible, "GetLocalizedRoleName")) {
            uint32_t role = kRoleApplication;
            if (pp.kind == ParsedPath::Window) role = kRoleFrame;
            else if (node) role = atspiRoleOf(node->raw.role);
            const char* name = atspiRoleName(role);
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetState")) {
            uint32_t st[2] = { 0, 0 };
            if (pp.kind == ParsedPath::Window && win->ctx) statesOfWindow(*win->ctx, st);
            else if (node) statesOfNode(node->raw, st);
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, arr;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "u", &arr);
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_UINT32, &st[0]);
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_UINT32, &st[1]);
            dbus_message_iter_close_container(&it, &arr);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetChildAtIndex")) {
            int32_t idx = -1;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &idx, DBUS_TYPE_INVALID);
            std::string childPath = kAtspiNullPath;
            std::string childBus;
            if (pp.kind == ParsedPath::Root) {
                if (idx >= 0 && static_cast<size_t>(idx) < windows_.size()) {
                    childBus = busName_;
                    childPath = windowPath(windows_[static_cast<size_t>(idx)].winId);
                }
            } else if (pp.kind == ParsedPath::Window) {
                if (idx >= 0 && static_cast<size_t>(idx) < win->topChildren.size()) {
                    const int ci = win->topChildren[static_cast<size_t>(idx)];
                    childBus = busName_;
                    childPath = nodePath(win->winId, win->nodes[static_cast<size_t>(ci)].raw.id);
                }
            } else if (node) {
                if (idx >= 0 && static_cast<size_t>(idx) < node->children.size()) {
                    const int ci = node->children[static_cast<size_t>(idx)];
                    childBus = busName_;
                    childPath = nodePath(win->winId, win->nodes[static_cast<size_t>(ci)].raw.id);
                }
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it;
            dbus_message_iter_init_append(reply, &it);
            appendObjRef(&it, childBus.c_str(), childPath.c_str());
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetChildren")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, arr;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(so)", &arr);
            if (pp.kind == ParsedPath::Root) {
                for (const auto& w : windows_) {
                    const std::string p = windowPath(w.winId);
                    appendObjRef(&arr, busName_.c_str(), p.c_str());
                }
            } else if (pp.kind == ParsedPath::Window) {
                for (int ci : win->topChildren) {
                    const std::string p = nodePath(win->winId, win->nodes[static_cast<size_t>(ci)].raw.id);
                    appendObjRef(&arr, busName_.c_str(), p.c_str());
                }
            } else if (node) {
                for (int ci : node->children) {
                    const std::string p = nodePath(win->winId, win->nodes[static_cast<size_t>(ci)].raw.id);
                    appendObjRef(&arr, busName_.c_str(), p.c_str());
                }
            }
            dbus_message_iter_close_container(&it, &arr);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetIndexInParent")) {
            int32_t res = -1;
            if (pp.kind == ParsedPath::Window) {
                res = winIdx;
            } else if (node) {
                const auto& siblings = node->raw.parent < 0
                                           ? win->topChildren
                                           : win->nodes[static_cast<size_t>(node->raw.parent)].children;
                for (size_t i = 0; i < siblings.size(); ++i) {
                    if (siblings[i] == nodeIdx) {
                        res = static_cast<int32_t>(i);
                        break;
                    }
                }
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_INT32, &res, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetInterfaces")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, arr;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &arr);
            if (pp.kind == ParsedPath::Root) {
                const char* a = kIfaceAccessible;
                const char* b = kIfaceApplication;
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &a);
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &b);
            } else if (pp.kind == ParsedPath::Window) {
                const char* a = kIfaceAccessible;
                const char* b = kIfaceComponent;
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &a);
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &b);
            } else if (node) {
                for (const char* iface : interfacesOfNode(node->raw)) {
                    dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &iface);
                }
            }
            dbus_message_iter_close_container(&it, &arr);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetAttributes")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, dict;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{ss}", &dict);
            if (node) {
                if (node->raw.setSize > 0) {
                    const std::string s = std::to_string(node->raw.setSize);
                    appendDictEntryStrStr(&dict, "setsize", s.c_str());
                }
                if (node->raw.posInSet > 0) {
                    const std::string s = std::to_string(node->raw.posInSet);
                    appendDictEntryStrStr(&dict, "posinset", s.c_str());
                }
                if (node->raw.live) {
                    appendDictEntryStrStr(&dict, "live", node->raw.role == el::Role::Alert ? "assertive" : "polite");
                }
            }
            dbus_message_iter_close_container(&it, &dict);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetRelationSet")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, arr;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(ua(so))", &arr);
            dbus_message_iter_close_container(&it, &arr);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAccessible, "GetApplication")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it;
            dbus_message_iter_init_append(reply, &it);
            appendObjRef(&it, busName_.c_str(), kAtspiRootPath);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        // ---- org.a11y.atspi.Component ----
        if (win != nullptr && std::strcmp(dbus_message_get_interface(msg) ? dbus_message_get_interface(msg) : "",
                                          kIfaceComponent) == 0) {
            return handleComponent(conn, msg, *win, node);
        }

        // ---- org.a11y.atspi.Action ----
        if (node != nullptr && std::strcmp(dbus_message_get_interface(msg) ? dbus_message_get_interface(msg) : "",
                                           kIfaceAction) == 0) {
            return handleAction(conn, msg, *win, *node);
        }

        // ---- org.a11y.atspi.Text ----
        if (node != nullptr && std::strcmp(dbus_message_get_interface(msg) ? dbus_message_get_interface(msg) : "",
                                           kIfaceText) == 0) {
            return handleText(conn, msg, *node);
        }

        // ---- org.a11y.atspi.EditableText ----
        if (node != nullptr && std::strcmp(dbus_message_get_interface(msg) ? dbus_message_get_interface(msg) : "",
                                           kIfaceEditableText) == 0) {
            return handleEditableText(conn, msg, *win, *node);
        }

        // ---- org.a11y.atspi.Table ----
        if (node != nullptr && std::strcmp(dbus_message_get_interface(msg) ? dbus_message_get_interface(msg) : "",
                                           kIfaceTable) == 0) {
            return handleTable(conn, msg, *win, nodeIdx, *node);
        }

        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DBusHandlerResult handlePropGet(DBusConnection* conn, DBusMessage* msg, const ParsedPath& pp, WindowEntry* win,
                                    CachedNode* node) {
        const char* iface = nullptr;
        const char* prop = nullptr;
        if (!dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop,
                                   DBUS_TYPE_INVALID) ||
            !iface || !prop) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        DBusMessage* reply = dbus_message_new_method_return(msg);
        DBusMessageIter it;
        dbus_message_iter_init_append(reply, &it);

        bool handled = true;
        if (std::strcmp(iface, kIfaceAccessible) == 0) {
            if (std::strcmp(prop, "Name") == 0) {
                if (pp.kind == ParsedPath::Root) appendStrVariant(&it, "elcpp");
                else if (pp.kind == ParsedPath::Window)
                    appendStrVariant(&it, (win->ctx && !win->ctx->titleUtf8.empty()) ? win->ctx->titleUtf8.c_str()
                                                                                     : "elcpp");
                else appendStrVariant(&it, node->labelUtf8.c_str());
            } else if (std::strcmp(prop, "Description") == 0) {
                appendStrVariant(&it, node ? node->hintUtf8.c_str() : "");
            } else if (std::strcmp(prop, "Locale") == 0) {
                appendStrVariant(&it, "");
            } else if (std::strcmp(prop, "AccessibleId") == 0) {
                const std::string idStr = node ? std::to_string(node->raw.id) : "";
                appendStrVariant(&it, idStr.c_str());
            } else if (std::strcmp(prop, "ChildCount") == 0) {
                int32_t cnt = 0;
                if (pp.kind == ParsedPath::Root) cnt = static_cast<int32_t>(windows_.size());
                else if (pp.kind == ParsedPath::Window) cnt = static_cast<int32_t>(win->topChildren.size());
                else if (node) cnt = static_cast<int32_t>(node->children.size());
                appendI32Variant(&it, cnt);
            } else if (std::strcmp(prop, "Parent") == 0) {
                if (pp.kind == ParsedPath::Root) {
                    appendObjRefVariant(&it, desktopBus_.c_str(),
                                        desktopPath_.empty() ? kAtspiNullPath : desktopPath_.c_str());
                } else if (pp.kind == ParsedPath::Window) {
                    appendObjRefVariant(&it, busName_.c_str(), kAtspiRootPath);
                } else if (node->raw.parent < 0) {
                    const std::string wp = windowPath(win->winId);
                    appendObjRefVariant(&it, busName_.c_str(), wp.c_str());
                } else {
                    const std::string parentPath =
                        nodePath(win->winId, win->nodes[static_cast<size_t>(node->raw.parent)].raw.id);
                    appendObjRefVariant(&it, busName_.c_str(), parentPath.c_str());
                }
            } else {
                handled = false;
            }
        } else if (std::strcmp(iface, kIfaceApplication) == 0 && pp.kind == ParsedPath::Root) {
            if (std::strcmp(prop, "ToolkitName") == 0) appendStrVariant(&it, "elcpp");
            else if (std::strcmp(prop, "Version") == 0) appendStrVariant(&it, el::versionString());
            else if (std::strcmp(prop, "AtspiVersion") == 0) appendStrVariant(&it, "2.1");
            else if (std::strcmp(prop, "Id") == 0) appendI32Variant(&it, appId_);
            else handled = false;
        } else if (std::strcmp(iface, kIfaceAction) == 0 && node) {
            if (std::strcmp(prop, "NActions") == 0) appendI32Variant(&it, hasAction(node->raw) ? 1 : 0);
            else handled = false;
        } else if (std::strcmp(iface, kIfaceValue) == 0 && node && node->raw.hasRange) {
            if (std::strcmp(prop, "MinimumValue") == 0) appendDoubleVariant(&it, node->raw.valueMin);
            else if (std::strcmp(prop, "MaximumValue") == 0) appendDoubleVariant(&it, node->raw.valueMax);
            else if (std::strcmp(prop, "MinimumIncrement") == 0) appendDoubleVariant(&it, node->raw.valueStep);
            else if (std::strcmp(prop, "CurrentValue") == 0) appendDoubleVariant(&it, node->raw.valueNow);
            else handled = false;
        } else if (std::strcmp(iface, kIfaceText) == 0 && node) {
            if (std::strcmp(prop, "CharacterCount") == 0) appendI32Variant(&it, utf8CharCount(node->valueUtf8));
            else if (std::strcmp(prop, "CaretOffset") == 0) appendI32Variant(&it, utf8CharCount(node->valueUtf8));
            else handled = false;
        } else if (std::strcmp(iface, kIfaceTable) == 0 && node) {
            if (std::strcmp(prop, "NRows") == 0) appendI32Variant(&it, node->raw.rowCount);
            else if (std::strcmp(prop, "NColumns") == 0) appendI32Variant(&it, node->raw.colCount);
            else handled = false;
        } else {
            handled = false;
        }

        if (!handled) {
            dbus_message_unref(reply);
            DBusMessage* err = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property");
            dbus_connection_send(conn, err, nullptr);
            dbus_message_unref(err);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        dbus_connection_send(conn, reply, nullptr);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    DBusHandlerResult handlePropGetAll(DBusConnection* conn, DBusMessage* msg, const ParsedPath& pp, WindowEntry* win,
                                       CachedNode* node) {
        const char* iface = nullptr;
        if (!dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID) || !iface) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        DBusMessage* reply = dbus_message_new_method_return(msg);
        DBusMessageIter it, dict;
        dbus_message_iter_init_append(reply, &it);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);

        if (std::strcmp(iface, kIfaceAccessible) == 0) {
            if (pp.kind == ParsedPath::Root) {
                appendDictEntryPropStr(&dict, "Name", "elcpp");
                appendDictEntryPropStr(&dict, "Description", "");
                appendDictEntryPropI32(&dict, "ChildCount", static_cast<int32_t>(windows_.size()));
                appendDictEntryPropRef(&dict, "Parent", desktopBus_.c_str(),
                                       desktopPath_.empty() ? kAtspiNullPath : desktopPath_.c_str());
            } else if (pp.kind == ParsedPath::Window) {
                const char* title =
                    (win->ctx && !win->ctx->titleUtf8.empty()) ? win->ctx->titleUtf8.c_str() : "elcpp";
                appendDictEntryPropStr(&dict, "Name", title);
                appendDictEntryPropStr(&dict, "Description", "");
                appendDictEntryPropI32(&dict, "ChildCount", static_cast<int32_t>(win->topChildren.size()));
                appendDictEntryPropRef(&dict, "Parent", busName_.c_str(), kAtspiRootPath);
            } else if (node) {
                appendDictEntryPropStr(&dict, "Name", node->labelUtf8.c_str());
                appendDictEntryPropStr(&dict, "Description", node->hintUtf8.c_str());
                appendDictEntryPropI32(&dict, "ChildCount", static_cast<int32_t>(node->children.size()));
                const std::string ppath =
                    node->raw.parent < 0
                        ? windowPath(win->winId)
                        : nodePath(win->winId, win->nodes[static_cast<size_t>(node->raw.parent)].raw.id);
                appendDictEntryPropRef(&dict, "Parent", busName_.c_str(), ppath.c_str());
            }
        } else if (std::strcmp(iface, kIfaceApplication) == 0 && pp.kind == ParsedPath::Root) {
            appendDictEntryPropStr(&dict, "ToolkitName", "elcpp");
            appendDictEntryPropStr(&dict, "Version", el::versionString());
            appendDictEntryPropStr(&dict, "AtspiVersion", "2.1");
            appendDictEntryPropI32(&dict, "Id", appId_);
        } else if (std::strcmp(iface, kIfaceValue) == 0 && node && node->raw.hasRange) {
            appendDictEntryPropDouble(&dict, "MinimumValue", node->raw.valueMin);
            appendDictEntryPropDouble(&dict, "MaximumValue", node->raw.valueMax);
            appendDictEntryPropDouble(&dict, "MinimumIncrement", node->raw.valueStep);
            appendDictEntryPropDouble(&dict, "CurrentValue", node->raw.valueNow);
        } else if (std::strcmp(iface, kIfaceAction) == 0 && node) {
            appendDictEntryPropI32(&dict, "NActions", hasAction(node->raw) ? 1 : 0);
        } else if (std::strcmp(iface, kIfaceText) == 0 && node) {
            appendDictEntryPropI32(&dict, "CharacterCount", utf8CharCount(node->valueUtf8));
            appendDictEntryPropI32(&dict, "CaretOffset", utf8CharCount(node->valueUtf8));
        } else if (std::strcmp(iface, kIfaceTable) == 0 && node) {
            appendDictEntryPropI32(&dict, "NRows", node->raw.rowCount);
            appendDictEntryPropI32(&dict, "NColumns", node->raw.colCount);
        }

        dbus_message_iter_close_container(&it, &dict);
        dbus_connection_send(conn, reply, nullptr);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    DBusHandlerResult handlePropSet(DBusConnection* conn, DBusMessage* msg, const ParsedPath& pp, WindowEntry* win,
                                    CachedNode* node) {
        DBusMessageIter it;
        if (!dbus_message_iter_init(msg, &it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        const char* iface = nullptr;
        dbus_message_iter_get_basic(&it, &iface);
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        const char* prop = nullptr;
        dbus_message_iter_get_basic(&it, &prop);
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_VARIANT) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        DBusMessageIter var;
        dbus_message_iter_recurse(&it, &var);

        if (std::strcmp(iface, kIfaceApplication) == 0 && pp.kind == ParsedPath::Root &&
            std::strcmp(prop, "Id") == 0 && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_INT32) {
            dbus_message_iter_get_basic(&var, &appId_);
        } else if (std::strcmp(iface, kIfaceValue) == 0 && node && node->raw.rangeSettable &&
                   std::strcmp(prop, "CurrentValue") == 0 && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_DOUBLE) {
            double val = 0.0;
            dbus_message_iter_get_basic(&var, &val);
            if (host_.setRangeValue && win && win->ctx) {
                host_.setRangeValue(host_.user, win->ctx->window, node->raw.id, val);
            }
        }
        DBusMessage* reply = dbus_message_new_method_return(msg);
        dbus_connection_send(conn, reply, nullptr);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    ScreenRect rectOf(const WindowEntry& win, const CachedNode* node, uint32_t coordType) const {
        if (node) return (coordType == 0) ? node->screenRect : node->winRect;
        if (!win.ctx) return {};
        return (coordType == 0) ? ScreenRect{ win.originX, win.originY, win.ctx->widthPx, win.ctx->heightPx }
                                : ScreenRect{ 0, 0, win.ctx->widthPx, win.ctx->heightPx };
    }

    DBusHandlerResult handleComponent(DBusConnection* conn, DBusMessage* msg, WindowEntry& win, CachedNode* node) {
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GetExtents")) {
            uint32_t coordType = 0;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_UINT32, &coordType, DBUS_TYPE_INVALID);
            const ScreenRect r = rectOf(win, node, coordType);
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, st;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_STRUCT, nullptr, &st);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &r.x);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &r.y);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &r.w);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &r.h);
            dbus_message_iter_close_container(&it, &st);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GetPosition")) {
            uint32_t coordType = 0;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_UINT32, &coordType, DBUS_TYPE_INVALID);
            const ScreenRect r = rectOf(win, node, coordType);
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_INT32, &r.x, DBUS_TYPE_INT32, &r.y, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GetSize")) {
            const ScreenRect r = rectOf(win, node, 0);
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_INT32, &r.w, DBUS_TYPE_INT32, &r.h, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "Contains")) {
            int32_t x = 0, y = 0;
            uint32_t coordType = 0;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &x, DBUS_TYPE_INT32, &y, DBUS_TYPE_UINT32, &coordType,
                                  DBUS_TYPE_INVALID);
            const ScreenRect r = rectOf(win, node, coordType);
            dbus_bool_t hit = (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) ? TRUE : FALSE;
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &hit, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GetAccessibleAtPoint")) {
            int32_t x = 0, y = 0;
            uint32_t coordType = 0;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &x, DBUS_TYPE_INT32, &y, DBUS_TYPE_UINT32, &coordType,
                                  DBUS_TYPE_INVALID);
            std::string hitBus;
            std::string hitPath = kAtspiNullPath;
            for (int i = static_cast<int>(win.nodes.size()) - 1; i >= 0; --i) {
                const ScreenRect& r = (coordType == 0) ? win.nodes[static_cast<size_t>(i)].screenRect
                                                       : win.nodes[static_cast<size_t>(i)].winRect;
                if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                    hitBus = busName_;
                    hitPath = nodePath(win.winId, win.nodes[static_cast<size_t>(i)].raw.id);
                    break;
                }
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it;
            dbus_message_iter_init_append(reply, &it);
            appendObjRef(&it, hitBus.c_str(), hitPath.c_str());
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GrabFocus")) {
            dbus_bool_t ok = FALSE;
            if (node && host_.setFocus && win.ctx && !node->raw.disabled) {
                host_.setFocus(host_.user, win.ctx->window, node->raw.id);
                ok = TRUE;
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &ok, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GetLayer")) {
            uint32_t layer = 3;  // ATSPI_LAYER_WIDGET
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_UINT32, &layer, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GetMDIZOrder")) {
            int16_t z = 0;
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_INT16, &z, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceComponent, "GetAlpha")) {
            double alpha = 1.0;
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_DOUBLE, &alpha, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    const char* primaryActionName(const el::A11yNode& n) const {
        if (n.togglable) return "toggle";
        if (n.expandable) return n.expanded ? "collapse" : "expand";
        if (n.selectable) return "select";
        return "click";
    }

    DBusHandlerResult handleAction(DBusConnection* conn, DBusMessage* msg, WindowEntry& win, CachedNode& node) {
        if (dbus_message_is_method_call(msg, kIfaceAction, "GetName")) {
            int32_t idx = -1;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &idx, DBUS_TYPE_INVALID);
            const char* name = (idx == 0 && hasAction(node.raw)) ? primaryActionName(node.raw) : "";
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAction, "GetDescription") ||
            dbus_message_is_method_call(msg, kIfaceAction, "GetKeyBinding")) {
            const char* empty = "";
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &empty, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAction, "GetActions")) {
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it, arr;
            dbus_message_iter_init_append(reply, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(sss)", &arr);
            if (hasAction(node.raw)) {
                DBusMessageIter st;
                const char* name = primaryActionName(node.raw);
                const char* empty = "";
                dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, nullptr, &st);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &name);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &empty);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &empty);
                dbus_message_iter_close_container(&arr, &st);
            }
            dbus_message_iter_close_container(&it, &arr);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceAction, "DoAction")) {
            int32_t idx = -1;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &idx, DBUS_TYPE_INVALID);
            dbus_bool_t ok = FALSE;
            if (idx == 0 && win.ctx && !node.raw.disabled) {
                if (node.raw.expandable && host_.toggleExpand) {
                    host_.toggleExpand(host_.user, win.ctx->window, node.raw.id);
                    ok = TRUE;
                } else if (node.raw.selectable && host_.select) {
                    host_.select(host_.user, win.ctx->window, node.raw.id);
                    ok = TRUE;
                } else if (host_.invoke) {
                    host_.invoke(host_.user, win.ctx->window, node.raw.id);
                    ok = TRUE;
                }
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &ok, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DBusHandlerResult handleText(DBusConnection* conn, DBusMessage* msg, const CachedNode& node) {
        if (dbus_message_is_method_call(msg, kIfaceText, "GetText")) {
            int32_t start = 0, end = -1;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &start, DBUS_TYPE_INT32, &end, DBUS_TYPE_INVALID);
            const std::string slice = utf8Slice(node.valueUtf8, start, end);
            const char* cstr = slice.c_str();
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &cstr, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kIfaceText, "GetTextAtOffset")) {
            int32_t offset = 0;
            uint32_t boundary = 0;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &offset, DBUS_TYPE_UINT32, &boundary,
                                  DBUS_TYPE_INVALID);
            const char* cstr = node.valueUtf8.c_str();
            int32_t start = 0;
            int32_t end = utf8CharCount(node.valueUtf8);
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &cstr, DBUS_TYPE_INT32, &start, DBUS_TYPE_INT32, &end,
                                     DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DBusHandlerResult handleEditableText(DBusConnection* conn, DBusMessage* msg, WindowEntry& win, CachedNode& node) {
        if (dbus_message_is_method_call(msg, kIfaceEditableText, "SetTextContents")) {
            const char* utf8 = nullptr;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &utf8, DBUS_TYPE_INVALID);
            dbus_bool_t ok = FALSE;
            if (node.raw.valueSettable && host_.setValue && win.ctx) {
                const std::wstring wide = el::detail::utf8ToWide(utf8 ? utf8 : "");
                host_.setValue(host_.user, win.ctx->window, node.raw.id, wide.c_str());
                ok = TRUE;
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &ok, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DBusHandlerResult handleTable(DBusConnection* conn, DBusMessage* msg, const WindowEntry& win, int tableIdx,
                                  const CachedNode&) {
        if (dbus_message_is_method_call(msg, kIfaceTable, "GetAccessibleAt")) {
            int32_t row = -1, col = -1;
            dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &row, DBUS_TYPE_INT32, &col, DBUS_TYPE_INVALID);
            std::string hitBus;
            std::string hitPath = kAtspiNullPath;
            for (size_t i = static_cast<size_t>(tableIdx) + 1; i < win.nodes.size(); ++i) {
                const el::A11yNode& c = win.nodes[i].raw;
                if (c.role != el::Role::Cell || c.rowIndex != row || c.colIndex != col) continue;
                for (int p = c.parent; p >= 0; p = win.nodes[static_cast<size_t>(p)].raw.parent) {
                    if (p == tableIdx) {
                        hitBus = busName_;
                        hitPath = nodePath(win.winId, c.id);
                        break;
                    }
                }
                if (!hitBus.empty()) break;
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            DBusMessageIter it;
            dbus_message_iter_init_append(reply, &it);
            appendObjRef(&it, hitBus.c_str(), hitPath.c_str());
            dbus_connection_send(conn, reply, nullptr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DbusLoopHost* dbus_ = nullptr;
    DBusConnection* conn_ = nullptr;
    std::string busName_;
    std::string desktopBus_;
    std::string desktopPath_;
    int32_t appId_ = 0;
    el::A11yHost host_{};
    std::vector<WindowEntry> windows_;
    int lastFocusedWinId_ = 0;
    uint32_t lastFocusedNodeId_ = 0;
    bool clientAttached_ = false;
};

}  // namespace

std::unique_ptr<LinuxA11y> createLinuxA11y(DbusLoopHost* dbus) {
    return std::make_unique<LinuxA11yImpl>(dbus);
}

}  // namespace elx
