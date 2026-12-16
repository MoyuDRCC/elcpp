// 共享只读与诊断内部接缝 DebugBridge 实现（仅在 EL_ENABLE_INSPECTOR 或 EL_ENABLE_AUTOMATION 开启时编译）。
#include "debug_bridge.h"

#include "composer_impl.h"
#include "node.h"
#include "runtime.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

namespace el::detail::debug {

namespace {

std::wstring utf8AsciiToWide(const char* s) {
    std::wstring out;
    if (!s) return out;
    for (; *s; ++s) out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*s)));
    return out;
}

NodeSnapshot snapshotOf(const Node& n, uint32_t parentId, int depth, bool isOv) {
    NodeSnapshot s;
    s.elementId = n.elementId;
    s.parentId = parentId;
    s.a11yId = n.a11yId;
    s.depth = depth;
    s.kind = n.kind;
    s.layout = n.layout;
    s.key = n.key;
    s.abs = n.abs;
    s.frame = n.frame;
    s.pad = n.mod.pad;
    s.gap = n.mod.gap;
    s.radius = n.mod.corner;
    s.opacity = (n.mod.set & kModOpacity) ? n.mod.opacityValue : 1.f;
    s.width = (n.mod.set & kModWidth) ? n.mod.width : -1.f;
    s.height = (n.mod.set & kModHeight) ? n.mod.height : -1.f;
    s.bg = (n.mod.set & kModBackground) ? n.mod.bg : Color{ 0u };
    s.borderColor = (n.mod.set & kModBorder) ? n.mod.borderColor : Color{ 0u };
    s.borderWidth = (n.mod.set & kModBorder) ? n.mod.borderWidth : 0.f;
    s.state = n.state;
    s.uncounted = n.uncounted();
    s.isOverlay = isOv || n.isOverlay();
    s.childCount = static_cast<uint32_t>(n.children.size());
    if (const Semantics* sem = n.semanticsPtr()) {
        s.label = sem->label;
    }
#ifdef EL_ENABLE_INSPECTOR
    if (const NodeDebugExt* dbg = n.debugExt()) {
        s.file = dbg->file;
        s.line = dbg->line;
        s.tag = dbg->tag;
        s.forcedPseudo = dbg->forcedPseudoMask;
        s.hasModOverride = dbg->hasModOverride;
    }
#endif
    return s;
}

void collectRec(const Node& n, uint32_t parentId, int depth, bool isOv,
                bool includeUncounted, std::vector<NodeSnapshot>& out) {
    if (!includeUncounted && n.uncounted()) return;
    if (n.elementId != 0 || depth == 0) {
        out.push_back(snapshotOf(n, parentId, depth, isOv));
    }
    const uint32_t nextParent = n.elementId != 0 ? n.elementId : parentId;
    for (const auto& ch : n.children) {
        collectRec(*ch, nextParent, depth + 1, isOv, includeUncounted, out);
    }
}

uint32_t hitRec(const Node& n, Point p) {
    if (n.uncounted() || !n.visible()) return 0;
    // 子节点从后往前命中（后绘在上），优先选最深层可见业务节点
    for (size_t i = n.children.size(); i > 0; --i) {
        const Node& ch = *n.children[i - 1];
        if (ch.uncounted() || !ch.visible()) continue;
        // 裁剪容器外跳过
        if (n.mod.clipToBounds && !n.abs.empty() && !n.abs.contains(p)) continue;
        const uint32_t sub = hitRec(ch, p);
        if (sub != 0) return sub;
    }
    if (n.elementId != 0 && !n.abs.empty() && n.abs.contains(p)) {
        return n.elementId;
    }
    return 0;
}

void checkTreeIssuesRec(const Node& n, int depth, std::vector<DebugIssue>& out) {
    if (n.uncounted()) return;
    if (depth > 28 && out.size() < 32) {
        DebugIssue iss;
        iss.code = "DEEP_TREE";
        iss.elementId = n.elementId;
        iss.detail = L"节点树深度超过 28 层（当前 " + std::to_wstring(depth) + L" 层），建议拆平包装容器";
        out.push_back(std::move(iss));
    }
    if (n.children.size() > 1) {
        std::unordered_map<uint64_t, uint32_t> seenKeys;
        for (const auto& ch : n.children) {
            if (ch->uncounted() || ch->key == 0) continue;
            auto it = seenKeys.find(ch->key);
            if (it != seenKeys.end()) {
                if (out.size() < 32) {
                    DebugIssue iss;
                    iss.code = "DUPLICATE_KEY";
                    iss.elementId = ch->elementId;
                    iss.detail = L"同父节点下存在重复 Key=" + std::to_wstring(ch->key) +
                                 L"（节点 #" + std::to_wstring(it->second) + L" 与 #" +
                                 std::to_wstring(ch->elementId) + L"）";
                    out.push_back(std::move(iss));
                }
            } else {
                seenKeys.emplace(ch->key, ch->elementId);
            }
        }
    }
    for (const auto& ch : n.children) {
        checkTreeIssuesRec(*ch, depth + 1, out);
    }
}

#ifdef EL_ENABLE_INSPECTOR
void checkMemoBustsRec(const ComposerImpl::SlotGroup& g, std::vector<DebugIssue>& out) {
    if (g.groupKey.kind == ComposerImpl::GroupKind::MemoScope && g.consecutiveRuns >= 8 && out.size() < 32) {
        DebugIssue iss;
        iss.code = "MEMO_BUST";
        std::wstring loc = g.siteFile ? (utf8AsciiToWide(g.siteFile) + L":" + std::to_wstring(g.siteLine))
                                      : L"(unknown site)";
        iss.detail = L"MemoScope 已连续 " + std::to_wstring(g.consecutiveRuns) +
                     L" 帧未跳过，请检查 depsHash 或活跃动画依赖：" + loc;
        out.push_back(std::move(iss));
    }
    for (const auto& ch : g.children) {
        checkMemoBustsRec(*ch, out);
    }
}
#endif

}  // namespace

const char* componentKindName(ComponentKind kind) {
    switch (kind) {
        case ComponentKind::None: return "Root";
        case ComponentKind::Box: return "Box";
        case ComponentKind::PaintBox: return "PaintBox";
        case ComponentKind::Text: return "Text";
        case ComponentKind::Icon: return "Icon";
        case ComponentKind::Code: return "Code";
        case ComponentKind::Button: return "Button";
        case ComponentKind::Input: return "Input";
        case ComponentKind::Checkbox: return "Checkbox";
        case ComponentKind::Radio: return "Radio";
        case ComponentKind::Switch: return "Switch";
        case ComponentKind::Slider: return "Slider";
        case ComponentKind::Link: return "Link";
        case ComponentKind::Tag: return "Tag";
        case ComponentKind::Badge: return "Badge";
        case ComponentKind::Divider: return "Divider";
        case ComponentKind::Space: return "Space";
        case ComponentKind::Card: return "Card";
        case ComponentKind::Select: return "Select";
        case ComponentKind::Table: return "Table";
        case ComponentKind::Form: return "Form";
        case ComponentKind::Tooltip: return "Tooltip";
        case ComponentKind::Popover: return "Popover";
        case ComponentKind::Dialog: return "Dialog";
        case ComponentKind::Message: return "Message";
        case ComponentKind::Tabs: return "Tabs";
        case ComponentKind::Breadcrumb: return "Breadcrumb";
        case ComponentKind::Segmented: return "Segmented";
        case ComponentKind::Dropdown: return "Dropdown";
        case ComponentKind::Alert: return "Alert";
        case ComponentKind::Progress: return "Progress";
        case ComponentKind::Drawer: return "Drawer";
        case ComponentKind::Empty: return "Empty";
        case ComponentKind::Tree: return "Tree";
        case ComponentKind::Image: return "Image";
        case ComponentKind::Loading: return "Loading";
        case ComponentKind::Menu: return "Menu";
        case ComponentKind::Splitter: return "Splitter";
        case ComponentKind::Steps: return "Steps";
        case ComponentKind::Collapse: return "Collapse";
        case ComponentKind::Skeleton: return "Skeleton";
        case ComponentKind::Avatar: return "Avatar";
        case ComponentKind::InputNumber: return "InputNumber";
        case ComponentKind::VirtualList: return "VirtualList";
        case ComponentKind::Rate: return "Rate";
        case ComponentKind::Calendar: return "Calendar";
        case ComponentKind::ColorPicker: return "ColorPicker";
        case ComponentKind::Chart: return "Chart";
        case ComponentKind::Formula: return "Formula";
        case ComponentKind::Mermaid: return "Mermaid";
        case ComponentKind::Markdown: return "Markdown";
        case ComponentKind::Terminal: return "Terminal";
        case ComponentKind::CodeEditor: return "CodeEditor";
        case ComponentKind::CodeDiff: return "CodeDiff";
        case ComponentKind::DockSpace: return "DockSpace";
        case ComponentKind::RichComposer: return "RichComposer";
        case ComponentKind::RichText: return "RichText";
        case ComponentKind::PdfViewer: return "PdfViewer";
        case ComponentKind::Spreadsheet: return "Spreadsheet";
        case ComponentKind::DocxViewer: return "DocxViewer";
        case ComponentKind::PptxViewer: return "PptxViewer";
        case ComponentKind::WebView: return "WebView";
        default: return "Widget";
    }
}

const char* layoutKindName(LayoutKind layout) {
    switch (layout) {
        case LayoutKind::Leaf: return "Leaf";
        case LayoutKind::Row: return "Row";
        case LayoutKind::Column: return "Column";
        case LayoutKind::Stack: return "Stack";
        case LayoutKind::Grid: return "Grid";
        case LayoutKind::Scroll: return "Scroll";
        case LayoutKind::World: return "World";
    }
    return "Leaf";
}

const char* roleName(Role role) {
    switch (role) {
        case Role::Presentation: return "Presentation";
        case Role::Button: return "Button";
        case Role::Checkbox: return "Checkbox";
        case Role::Radio: return "Radio";
        case Role::Switch: return "Switch";
        case Role::TextBox: return "TextBox";
        case Role::ComboBox: return "ComboBox";
        case Role::Slider: return "Slider";
        case Role::List: return "List";
        case Role::ListItem: return "ListItem";
        case Role::Table: return "Table";
        case Role::Row: return "Row";
        case Role::Cell: return "Cell";
        case Role::Dialog: return "Dialog";
        case Role::Tooltip: return "Tooltip";
        case Role::Group: return "Group";
        case Role::Text: return "Text";
        case Role::Link: return "Link";
        case Role::ProgressBar: return "ProgressBar";
        case Role::ScrollBar: return "ScrollBar";
        case Role::Menu: return "Menu";
        case Role::MenuItem: return "MenuItem";
        case Role::MenuBar: return "MenuBar";
        case Role::Tab: return "Tab";
        case Role::TabList: return "TabList";
        case Role::Tree: return "Tree";
        case Role::TreeItem: return "TreeItem";
        case Role::Option: return "Option";
        case Role::ListBox: return "ListBox";
        case Role::SpinButton: return "SpinButton";
        case Role::Alert: return "Alert";
        case Role::Status: return "Status";
        case Role::Separator: return "Separator";
    }
    return "Group";
}

std::vector<WindowInfo> listWindows() {
    std::vector<WindowInfo> out;
    for (View* v : View::allRegisteredViews()) {
        if (!v) continue;
        Window* w = v->windowOrNull();
        WindowInfo info;
        info.windowId = w ? w->id() : 0;
        info.window = w;
        info.view = v;
        info.size = v->windowSize();
        info.dpi = v->dpi();
        info.visible = w ? w->isVisible() : false;
        info.active = v->windowActive();
        out.push_back(info);
    }
    return out;
}

View* findViewByWindowId(int windowId) {
    const auto& vs = View::allRegisteredViews();
    if (windowId <= 0 && !vs.empty()) return vs.front();
    for (View* v : vs) {
        if (v && v->windowOrNull() && v->windowOrNull()->id() == windowId) return v;
    }
    return nullptr;
}

void collectNodeTree(View& view, std::vector<NodeSnapshot>& out, bool includeUncounted) {
    out.clear();
    collectRec(view.rootNode(), 0, 0, false, includeUncounted, out);
    for (const auto& ov : view.overlays()) {
        if (!ov) continue;
        collectRec(*ov, 0, 1, true, includeUncounted, out);
    }
}

bool findNodeSnapshot(View& view, uint32_t elementId, NodeSnapshot* out) {
    if (!out || elementId == 0) return false;
    Node* n = view.findNodeByElement(elementId);
    if (!n) return false;
    const uint32_t pid = n->parent ? n->parent->elementId : 0;
    *out = snapshotOf(*n, pid, 0, n->isOverlay());
    return true;
}

uint32_t hitTestElementId(View& view, Point windowDip) {
    const auto& ovs = view.overlays();
    for (size_t i = ovs.size(); i > 0; --i) {
        const Node* ov = ovs[i - 1].get();
        if (!ov || ov->uncounted() || ov->overlayAnchorHidden()) continue;
        const uint32_t hit = hitRec(*ov, windowDip);
        if (hit != 0) return hit;
    }
    return hitRec(view.rootNode(), windowDip);
}

void collectIssues(View& view, std::vector<DebugIssue>& out) {
    out.clear();
    checkTreeIssuesRec(view.rootNode(), 0, out);
    for (const auto& ov : view.overlays()) {
        if (ov) checkTreeIssuesRec(*ov, 1, out);
    }
#ifdef EL_ENABLE_INSPECTOR
    checkMemoBustsRec(view.composer().rootGroup, out);
#endif
    const FrameWorkStats& st = view.workStats();
    if (st.framesRendered > 60 && st.composeRuns == st.framesRendered && st.memoSkips == 0 && out.size() < 32) {
        DebugIssue iss;
        iss.code = "CONTINUOUS_RECOMPOSE";
        iss.detail = L"已连续渲染 " + std::to_wstring(st.framesRendered) +
                     L" 帧且每帧均发生全树重组（memoSkips=0），请确认是否存在动画或定时器驱动顶层状态";
        out.push_back(std::move(iss));
    }
}

bool isViewIdle(const View& view) {
    return !view.hasPendingWork();
}

void settleHiddenView(View& view) {
    Window* w = view.windowOrNull();
    const Size sz = view.windowSize();
    const bool hiddenOrMin = !w || !w->isVisible() || sz.w <= 0.f || sz.h <= 0.f;
    if (hiddenOrMin) {
        view.forceComposeAndLayoutIfHidden();
    }
}

#ifdef EL_ENABLE_INSPECTOR
bool setForcedPseudo(View& view, uint32_t elementId, uint8_t mask) {
    Node* n = view.findNodeByElement(elementId);
    if (!n) return false;
    if (mask != 0) {
        NodeExt& ext = n->ensureExt();
        if (!ext.debug) ext.debug = std::make_unique<NodeDebugExt>();
        ext.debug->forcedPseudoMask = mask;
    } else if (NodeDebugExt* dbg = n->debugExt()) {
        dbg->forcedPseudoMask = 0;
        if (!dbg->file && !dbg->tag && !dbg->hasModOverride) {
            n->ext->debug.reset();
            n->compactExt();
        }
    }
    n->state &= ~(kHover | kActive | kFocus | kDisabled);
    if (n->hovered()) n->state |= kHover;
    if (n->pressed()) n->state |= kActive;
    if (n->focused()) n->state |= kFocus;
    n->state |= mask;
    view.markNodePaintDirty(*n, n->abs, 16.f);
    return true;
}

bool setModifierOverride(View& view, uint32_t elementId, const Modifier& patch) {
    Node* n = view.findNodeByElement(elementId);
    if (!n) return false;
    NodeExt& ext = n->ensureExt();
    if (!ext.debug) ext.debug = std::make_unique<NodeDebugExt>();
    ext.debug->hasModOverride = true;
    ext.debug->modOverride = patch;
    // 立即标记重组与布局失效，下一帧通过 applyElement 合并覆写并刷新画面
    view.composer().dirtyCompose = true;
    view.composer().fullComposeDirty = true;
    view.invalidateLayoutAll();
    return true;
}

bool clearModifierOverride(View& view, uint32_t elementId) {
    Node* n = view.findNodeByElement(elementId);
    if (!n) return false;
    if (NodeDebugExt* dbg = n->debugExt()) {
        dbg->hasModOverride = false;
        dbg->modOverride = Modifier{};
        if (!dbg->file && !dbg->tag && dbg->forcedPseudoMask == 0) {
            n->ext->debug.reset();
            n->compactExt();
        }
        view.composer().dirtyCompose = true;
        view.composer().fullComposeDirty = true;
        view.invalidateLayoutAll();
    }
    return true;
}

bool getModifierOverride(View& view, uint32_t elementId, Modifier* out) {
    if (!out) return false;
    Node* n = view.findNodeByElement(elementId);
    if (!n) return false;
    if (const NodeDebugExt* dbg = n->debugExt(); dbg && dbg->hasModOverride) {
        *out = dbg->modOverride;
        return true;
    }
    return false;
}

UncountedScopeGuard::UncountedScopeGuard() {
    ++currentComposer().uncountedDepth;
}

UncountedScopeGuard::~UncountedScopeGuard() {
    auto& d = currentComposer().uncountedDepth;
    if (d > 0) --d;
}
#endif

}  // namespace el::detail::debug
