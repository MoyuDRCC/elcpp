// 无障碍：语义快照 → Windows UIA Provider（19 §4/§5）
// 客户端在别的进程、可能在任意线程调用：Provider 只持有稳定 nodeId 并只读快照，动作统一 Post 回 UI 线程。
#include "a11y_win.h"

#include "plat_win_internal.h"

#include <objbase.h>
#include <oleauto.h>
#include <uiautomationclient.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace elc {

namespace {

constexpr UINT kMsgA11yInvoke = WM_APP + 40;
constexpr UINT kMsgA11ySetValue = WM_APP + 41;
constexpr UINT kMsgA11ySetFocus = WM_APP + 42;
constexpr UINT kMsgA11ySetRangeValue = WM_APP + 43;
constexpr UINT kMsgA11ySelect = WM_APP + 44;
constexpr UINT kMsgA11yToggleExpand = WM_APP + 45;

// 语义快照：UI 线程整块替换，UIA 线程只读（19 §5.2）
struct Snapshot {
    std::vector<el::A11yNode> nodes;
    std::vector<RECT> rects;                       // 屏幕物理像素
    std::vector<int> firstChild;
    std::vector<int> nextSibling;
    std::vector<int> topNext;                      // 顶层节点（parent < 0）的兄弟链
    std::vector<std::pair<uint32_t, int>> byId;    // 按稳定 a11yId 排序的索引表
    int topFirst = -1;

    int findIndex(uint32_t id) const {
        auto it = std::lower_bound(byId.begin(), byId.end(), id,
                                   [](const std::pair<uint32_t, int>& p, uint32_t key) { return p.first < key; });
        return (it != byId.end() && it->first == id) ? it->second : -1;
    }
};

class Provider;

int controlTypeOf(el::Role role) {
    switch (role) {
        case el::Role::Button: return UIA_ButtonControlTypeId;
        case el::Role::Checkbox: return UIA_CheckBoxControlTypeId;
        case el::Role::Radio: return UIA_RadioButtonControlTypeId;
        case el::Role::Switch: return UIA_CheckBoxControlTypeId;
        case el::Role::TextBox: return UIA_EditControlTypeId;
        case el::Role::ComboBox: return UIA_ComboBoxControlTypeId;
        case el::Role::Slider: return UIA_SliderControlTypeId;
        case el::Role::List: return UIA_ListControlTypeId;
        case el::Role::ListBox: return UIA_ListControlTypeId;
        case el::Role::ListItem: return UIA_ListItemControlTypeId;
        case el::Role::Option: return UIA_ListItemControlTypeId;
        case el::Role::Table: return UIA_TableControlTypeId;
        case el::Role::Row: return UIA_DataItemControlTypeId;
        case el::Role::Cell: return UIA_DataItemControlTypeId;
        case el::Role::Dialog: return UIA_WindowControlTypeId;
        case el::Role::Tooltip: return UIA_ToolTipControlTypeId;
        case el::Role::Text: return UIA_TextControlTypeId;
        case el::Role::Link: return UIA_HyperlinkControlTypeId;
        case el::Role::ProgressBar: return UIA_ProgressBarControlTypeId;
        case el::Role::ScrollBar: return UIA_ScrollBarControlTypeId;
        case el::Role::Menu: return UIA_MenuControlTypeId;
        case el::Role::MenuItem: return UIA_MenuItemControlTypeId;
        case el::Role::MenuBar: return UIA_MenuBarControlTypeId;
        case el::Role::Tab: return UIA_TabItemControlTypeId;
        case el::Role::TabList: return UIA_TabControlTypeId;
        case el::Role::Tree: return UIA_TreeControlTypeId;
        case el::Role::TreeItem: return UIA_TreeItemControlTypeId;
        case el::Role::Alert: return UIA_TextControlTypeId;
        case el::Role::Status: return UIA_TextControlTypeId;
        case el::Role::Separator: return UIA_SeparatorControlTypeId;
        case el::Role::SpinButton: return UIA_SpinnerControlTypeId;
        default: return UIA_GroupControlTypeId;
    }
}

bool supportsValuePattern(const el::A11yNode& n) {
    return n.role == el::Role::TextBox || n.valueSettable || !n.value.empty();
}

bool supportsGridPattern(const el::A11yNode& n) {
    return n.role == el::Role::Table && (n.rowCount > 0 || n.colCount > 0);
}

bool supportsGridItemPattern(const el::A11yNode& n) {
    return n.role == el::Role::Cell && n.rowIndex >= 0 && n.colIndex >= 0;
}

bool isSelectionContainerRole(el::Role r) {
    return r == el::Role::List || r == el::Role::ListBox || r == el::Role::TabList ||
           r == el::Role::ComboBox || r == el::Role::Tree || r == el::Role::Table || r == el::Role::Group;
}

struct EmbeddedProviderEntry {
    HWND hostHwnd = nullptr;
    void* tag = nullptr;
    IUnknown* provider = nullptr;
    RECT screenPx{};
    bool visible = false;
};

std::mutex& embeddedProvidersMutex() {
    static std::mutex mu;
    return mu;
}

std::vector<EmbeddedProviderEntry>& embeddedProviders() {
    static std::vector<EmbeddedProviderEntry> list;
    return list;
}

}  // namespace

// 一个窗口的无障碍状态：根对象、最近快照、宿主回调与活跃 Provider 表。WindowContext 持有一份 shared_ptr。
struct A11yWindow {
    HWND hwnd = nullptr;
    el::A11yHost host{};
    std::mutex mutex;
    std::shared_ptr<const Snapshot> snapshot;
    std::vector<Provider*> liveProviders;       // 窗口销毁时逐个 UiaDisconnectProvider
    bool attached = false;                      // 客户端来要过根对象
    std::atomic<bool> disconnected{ false };    // 窗口已销毁：接口调用一律返回 ELEMENTNOTAVAILABLE
};

namespace {

std::shared_ptr<const Snapshot> buildSnapshot(const std::vector<el::A11yNode>& nodes, float dpi, POINT origin) {
    auto s = std::make_shared<Snapshot>();
    s->nodes = nodes;
    const double scale = dpi > 0.f ? static_cast<double>(dpi) / 96.0 : 1.0;
    s->rects.reserve(nodes.size());
    s->byId.reserve(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& n = nodes[i];
        RECT r{};
        r.left = origin.x + static_cast<LONG>(std::lround(n.bounds.x * scale));
        r.top = origin.y + static_cast<LONG>(std::lround(n.bounds.y * scale));
        r.right = r.left + static_cast<LONG>(std::lround(n.bounds.w * scale));
        r.bottom = r.top + static_cast<LONG>(std::lround(n.bounds.h * scale));
        s->rects.push_back(r);
        s->byId.emplace_back(n.id, static_cast<int>(i));
    }
    std::sort(s->byId.begin(), s->byId.end(),
              [](const std::pair<uint32_t, int>& a, const std::pair<uint32_t, int>& b) { return a.first < b.first; });

    s->firstChild.assign(nodes.size(), -1);
    s->nextSibling.assign(nodes.size(), -1);
    s->topNext.assign(nodes.size(), -1);
    // 倒序插入保持文档顺序；parent < 0 的节点进顶层链
    for (int i = static_cast<int>(nodes.size()) - 1; i >= 0; --i) {
        const int parent = nodes[static_cast<size_t>(i)].parent;
        if (parent >= 0) {
            s->nextSibling[static_cast<size_t>(i)] = s->firstChild[static_cast<size_t>(parent)];
            s->firstChild[static_cast<size_t>(parent)] = i;
        } else {
            s->topNext[static_cast<size_t>(i)] = s->topFirst;
            s->topFirst = i;
        }
    }
    return s;
}

// 单个语义节点的 UIA Provider：nodeId_=0 表示窗口根（额外实现 FragmentRoot / HwndOverride），>0 为稳定节点 id
class Provider final : public IRawElementProviderSimple,
                       public IRawElementProviderFragment,
                       public IRawElementProviderFragmentRoot,
                       public IRawElementProviderHwndOverride,
                       public IInvokeProvider,
                       public IValueProvider,
                       public IToggleProvider,
                       public IRangeValueProvider,
                       public IExpandCollapseProvider,
                       public ISelectionItemProvider,
                       public IGridProvider,
                       public IGridItemProvider {
public:
    Provider(std::shared_ptr<A11yWindow> win, uint32_t nodeId) : win_(std::move(win)), nodeId_(nodeId) {
        std::lock_guard<std::mutex> lock(win_->mutex);
        if (!win_->disconnected.load(std::memory_order_acquire)) {
            win_->liveProviders.push_back(this);
        }
    }

    ~Provider() {
        std::lock_guard<std::mutex> lock(win_->mutex);
        auto& list = win_->liveProviders;
        list.erase(std::remove(list.begin(), list.end(), this), list.end());
    }

    // 供 a11yRelease 在持锁期间安全增加引用：若引用已归零（正在析构）返回 false
    bool tryAddRef() {
        ULONG r = refs_.load(std::memory_order_acquire);
        while (r > 0) {
            if (refs_.compare_exchange_weak(r, r + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return true;
            }
        }
        return false;
    }

    // ---- IUnknown ----
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;

        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *out = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *out = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot)) {
            if (nodeId_ != 0) return E_NOINTERFACE;
            *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else if (riid == __uuidof(IRawElementProviderHwndOverride)) {
            if (nodeId_ != 0) return E_NOINTERFACE;
            *out = static_cast<IRawElementProviderHwndOverride*>(this);
        } else {
            auto snap = current();
            const el::A11yNode* n = snap ? resolve(*snap, nullptr) : nullptr;
            if (n == nullptr) return E_NOINTERFACE;
            if (riid == __uuidof(IInvokeProvider) && n->invokable) {
                *out = static_cast<IInvokeProvider*>(this);
            } else if (riid == __uuidof(IValueProvider) && supportsValuePattern(*n)) {
                *out = static_cast<IValueProvider*>(this);
            } else if (riid == __uuidof(IToggleProvider) && n->togglable) {
                *out = static_cast<IToggleProvider*>(this);
            } else if (riid == __uuidof(IRangeValueProvider) && n->hasRange) {
                *out = static_cast<IRangeValueProvider*>(this);
            } else if (riid == __uuidof(IExpandCollapseProvider) && n->expandable) {
                *out = static_cast<IExpandCollapseProvider*>(this);
            } else if (riid == __uuidof(ISelectionItemProvider) && n->selectable) {
                *out = static_cast<ISelectionItemProvider*>(this);
            } else if (riid == __uuidof(IGridProvider) && supportsGridPattern(*n)) {
                *out = static_cast<IGridProvider*>(this);
            } else if (riid == __uuidof(IGridItemProvider) && supportsGridItemPattern(*n)) {
                *out = static_cast<IGridItemProvider*>(this);
            } else {
                return E_NOINTERFACE;
            }
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1, std::memory_order_acq_rel) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (left == 0) delete this;
        return left;
    }

    // ---- IRawElementProviderSimple ----
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* options) override {
        if (options == nullptr) return E_INVALIDARG;
        *options = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown** provider) override {
        if (provider == nullptr) return E_INVALIDARG;
        *provider = nullptr;
        auto snap = current();
        if (!snap) return UIA_E_ELEMENTNOTAVAILABLE;
        if (nodeId_ == 0) return S_OK;
        const el::A11yNode* n = resolve(*snap, nullptr);
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;

        if (patternId == UIA_InvokePatternId && n->invokable) {
            *provider = static_cast<IInvokeProvider*>(this);
        } else if (patternId == UIA_ValuePatternId && supportsValuePattern(*n)) {
            *provider = static_cast<IValueProvider*>(this);
        } else if (patternId == UIA_TogglePatternId && n->togglable) {
            *provider = static_cast<IToggleProvider*>(this);
        } else if (patternId == UIA_RangeValuePatternId && n->hasRange) {
            *provider = static_cast<IRangeValueProvider*>(this);
        } else if (patternId == UIA_ExpandCollapsePatternId && n->expandable) {
            *provider = static_cast<IExpandCollapseProvider*>(this);
        } else if (patternId == UIA_SelectionItemPatternId && n->selectable) {
            *provider = static_cast<ISelectionItemProvider*>(this);
        } else if (patternId == UIA_GridPatternId && supportsGridPattern(*n)) {
            *provider = static_cast<IGridProvider*>(this);
        } else if (patternId == UIA_GridItemPatternId && supportsGridItemPattern(*n)) {
            *provider = static_cast<IGridItemProvider*>(this);
        }
        if (*provider != nullptr) AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* value) override {
        if (value == nullptr) return E_INVALIDARG;
        VariantInit(value);
        auto snapshot = current();
        if (!snapshot) return UIA_E_ELEMENTNOTAVAILABLE;
        if (nodeId_ == 0) {
            return windowProperty(*snapshot, propertyId, value);
        }
        int idx = -1;
        const el::A11yNode* n = resolve(*snapshot, &idx);
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;

        switch (propertyId) {
            case UIA_NamePropertyId: setBstr(value, n->label); break;
            case UIA_HelpTextPropertyId: setBstr(value, n->hint); break;
            case UIA_ControlTypePropertyId:
                value->vt = VT_I4;
                value->lVal = controlTypeOf(n->role);
                break;
            case UIA_IsEnabledPropertyId: setBool(value, !n->disabled); break;
            case UIA_IsKeyboardFocusablePropertyId: setBool(value, n->focusable); break;
            case UIA_HasKeyboardFocusPropertyId: setBool(value, n->focused); break;
            case UIA_IsOffscreenPropertyId: setBool(value, n->offscreen); break;
            case UIA_SizeOfSetPropertyId:
                if (n->setSize > 0) {
                    value->vt = VT_I4;
                    value->lVal = static_cast<LONG>(n->setSize);
                }
                break;
            case UIA_PositionInSetPropertyId:
                if (n->posInSet > 0) {
                    value->vt = VT_I4;
                    value->lVal = static_cast<LONG>(n->posInSet);
                }
                break;
            case UIA_LiveSettingPropertyId:
                if (n->live) {
                    value->vt = VT_I4;
                    value->lVal = (n->role == el::Role::Alert) ? Assertive : Polite;
                }
                break;
            case UIA_ValueValuePropertyId:
                if (supportsValuePattern(*n)) setBstr(value, n->value);
                break;
            case UIA_ValueIsReadOnlyPropertyId:
                if (supportsValuePattern(*n)) setBool(value, !n->valueSettable);
                break;
            case UIA_ToggleToggleStatePropertyId:
                if (n->togglable) {
                    value->vt = VT_I4;
                    value->lVal = n->checked ? ToggleState_On : ToggleState_Off;
                }
                break;
            case UIA_RangeValueValuePropertyId:
                if (n->hasRange) setDouble(value, n->valueNow);
                break;
            case UIA_RangeValueMinimumPropertyId:
                if (n->hasRange) setDouble(value, n->valueMin);
                break;
            case UIA_RangeValueMaximumPropertyId:
                if (n->hasRange) setDouble(value, n->valueMax);
                break;
            case UIA_RangeValueSmallChangePropertyId:
                if (n->hasRange) setDouble(value, n->valueStep);
                break;
            case UIA_RangeValueLargeChangePropertyId:
                if (n->hasRange) setDouble(value, n->valueStep * 5.0);
                break;
            case UIA_RangeValueIsReadOnlyPropertyId:
                if (n->hasRange) setBool(value, !n->rangeSettable);
                break;
            case UIA_ExpandCollapseExpandCollapseStatePropertyId:
                if (n->expandable) {
                    value->vt = VT_I4;
                    value->lVal = n->expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
                }
                break;
            case UIA_SelectionItemIsSelectedPropertyId:
                if (n->selectable) setBool(value, n->selected);
                break;
            case UIA_GridRowCountPropertyId:
                if (supportsGridPattern(*n)) {
                    value->vt = VT_I4;
                    value->lVal = static_cast<LONG>(n->rowCount);
                }
                break;
            case UIA_GridColumnCountPropertyId:
                if (supportsGridPattern(*n)) {
                    value->vt = VT_I4;
                    value->lVal = static_cast<LONG>(n->colCount);
                }
                break;
            case UIA_GridItemRowPropertyId:
                if (supportsGridItemPattern(*n)) {
                    value->vt = VT_I4;
                    value->lVal = static_cast<LONG>(n->rowIndex);
                }
                break;
            case UIA_GridItemColumnPropertyId:
                if (supportsGridItemPattern(*n)) {
                    value->vt = VT_I4;
                    value->lVal = static_cast<LONG>(n->colIndex);
                }
                break;
            case UIA_IsInvokePatternAvailablePropertyId: setBool(value, n->invokable); break;
            case UIA_IsValuePatternAvailablePropertyId: setBool(value, supportsValuePattern(*n)); break;
            case UIA_IsTogglePatternAvailablePropertyId: setBool(value, n->togglable); break;
            case UIA_IsRangeValuePatternAvailablePropertyId: setBool(value, n->hasRange); break;
            case UIA_IsExpandCollapsePatternAvailablePropertyId: setBool(value, n->expandable); break;
            case UIA_IsSelectionItemPatternAvailablePropertyId: setBool(value, n->selectable); break;
            case UIA_IsGridPatternAvailablePropertyId: setBool(value, supportsGridPattern(*n)); break;
            case UIA_IsGridItemPatternAvailablePropertyId: setBool(value, supportsGridItemPattern(*n)); break;
            case UIA_IsControlElementPropertyId:
            case UIA_IsContentElementPropertyId: setBool(value, true); break;
            case UIA_FrameworkIdPropertyId: setBstr(value, L"elcpp"); break;
            case UIA_ClassNamePropertyId: setBstr(value, L"elcpp"); break;
            case UIA_ProcessIdPropertyId:
                value->vt = VT_I4;
                value->lVal = static_cast<LONG>(GetCurrentProcessId());
                break;
            case UIA_BoundingRectanglePropertyId:
                setRect(value, snapshot->rects[static_cast<size_t>(idx)]);
                break;
            default: break;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** provider) override {
        if (provider == nullptr) return E_INVALIDARG;
        *provider = nullptr;
        if (nodeId_ != 0) return S_OK;
        if (win_->disconnected.load(std::memory_order_acquire)) return UIA_E_ELEMENTNOTAVAILABLE;
        return UiaHostProviderFromHwnd(win_->hwnd, provider);
    }

    // ---- IRawElementProviderFragment ----
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* rect) override {
        if (rect == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        if (!snapshot) return UIA_E_ELEMENTNOTAVAILABLE;
        if (nodeId_ == 0) {
            RECT client{};
            if (!GetClientRect(win_->hwnd, &client)) return UIA_E_ELEMENTNOTAVAILABLE;
            POINT origin{ 0, 0 };
            ClientToScreen(win_->hwnd, &origin);
            rect->left = origin.x;
            rect->top = origin.y;
            rect->width = client.right - client.left;
            rect->height = client.bottom - client.top;
            return S_OK;
        }
        int idx = -1;
        if (resolve(*snapshot, &idx) == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        const RECT& r = snapshot->rects[static_cast<size_t>(idx)];
        rect->left = r.left;
        rect->top = r.top;
        rect->width = r.right - r.left;
        rect->height = r.bottom - r.top;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** root) override {
        if (root == nullptr) return E_INVALIDARG;
        if (win_->disconnected.load(std::memory_order_acquire)) return UIA_E_ELEMENTNOTAVAILABLE;
        *root = static_cast<IRawElementProviderFragmentRoot*>(new Provider(win_, 0));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** roots) override {
        if (roots == nullptr) return E_INVALIDARG;
        *roots = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFocus() override {
        auto snapshot = current();
        if (!snapshot) return UIA_E_ELEMENTNOTAVAILABLE;
        if (nodeId_ == 0) {
            SetForegroundWindow(win_->hwnd);
            return S_OK;
        }
        const el::A11yNode* n = resolve(*snapshot, nullptr);
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->disabled) return UIA_E_INVALIDOPERATION;
        return PostMessageW(win_->hwnd, kMsgA11ySetFocus, static_cast<WPARAM>(nodeId_), 0)
                   ? S_OK
                   : UIA_E_ELEMENTNOTAVAILABLE;
    }

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** runtimeId) override {
        if (runtimeId == nullptr) return E_INVALIDARG;
        *runtimeId = nullptr;
        if (win_->disconnected.load(std::memory_order_acquire)) return UIA_E_ELEMENTNOTAVAILABLE;
        // MSDN 约定：HWND 托管的 FragmentRoot 返回 nullptr，由 UIA 使用宿主 HWND 自身的 RuntimeId，
        // 避免同进程多窗口根节点的 RuntimeId 冲突；子片段前导 UiaAppendRuntimeId 自动拼接 HWND。
        if (nodeId_ == 0) return S_OK;
        *runtimeId = SafeArrayCreateVector(VT_I4, 0, 2);
        if (*runtimeId == nullptr) return E_OUTOFMEMORY;
        int values[2] = { UiaAppendRuntimeId, static_cast<int>(nodeId_) };
        for (LONG i = 0; i < 2; ++i) SafeArrayPutElement(*runtimeId, &i, &values[i]);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;

        auto snapshot = current();
        if (!snapshot) return UIA_E_ELEMENTNOTAVAILABLE;
        if (nodeId_ == 0) {
            if (direction == NavigateDirection_FirstChild && snapshot->topFirst >= 0) {
                *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(snapshot->topFirst)].id);
            } else if (direction == NavigateDirection_LastChild) {
                int last = -1;
                for (int i = snapshot->topFirst; i >= 0; i = snapshot->topNext[static_cast<size_t>(i)]) last = i;
                if (last >= 0) *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(last)].id);
            }
            return S_OK;
        }
        int idx = -1;
        const el::A11yNode* n = resolve(*snapshot, &idx);
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;

        switch (direction) {
            case NavigateDirection_Parent:
                if (n->parent < 0) {
                    *out = new Provider(win_, 0);
                } else {
                    *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(n->parent)].id);
                }
                break;
            case NavigateDirection_NextSibling: {
                const int next = n->parent < 0 ? snapshot->topNext[static_cast<size_t>(idx)]
                                               : snapshot->nextSibling[static_cast<size_t>(idx)];
                if (next >= 0) *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(next)].id);
                break;
            }
            case NavigateDirection_PreviousSibling: {
                const int first = n->parent < 0 ? snapshot->topFirst
                                                : snapshot->firstChild[static_cast<size_t>(n->parent)];
                const auto& link = n->parent < 0 ? snapshot->topNext : snapshot->nextSibling;
                int prev = -1;
                for (int i = first; i >= 0; i = link[static_cast<size_t>(i)]) {
                    if (i == idx) break;
                    prev = i;
                }
                if (prev >= 0) *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(prev)].id);
                break;
            }
            case NavigateDirection_FirstChild: {
                const int first = snapshot->firstChild[static_cast<size_t>(idx)];
                if (first >= 0) *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(first)].id);
                break;
            }
            case NavigateDirection_LastChild: {
                int last = -1;
                for (int i = snapshot->firstChild[static_cast<size_t>(idx)]; i >= 0;
                     i = snapshot->nextSibling[static_cast<size_t>(i)]) {
                    last = i;
                }
                if (last >= 0) *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(last)].id);
                break;
            }
            default: break;
        }
        return S_OK;
    }

    // ---- IRawElementProviderFragmentRoot ----
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;
        auto snapshot = current();
        if (!snapshot) return UIA_E_ELEMENTNOTAVAILABLE;
        // 覆盖层在前、主树在后；同子树内子节点在父节点之后，倒序优先命中叶子
        for (int i = static_cast<int>(snapshot->nodes.size()) - 1; i >= 0; --i) {
            const RECT& r = snapshot->rects[static_cast<size_t>(i)];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) {
                *out = new Provider(win_, snapshot->nodes[static_cast<size_t>(i)].id);
                return S_OK;
            }
        }
        // 命中落在合成态原生宿主（如 WebView2 Composition）矩形内时，委托给其 UIA 子树
        IUnknown* emb = nullptr;
        {
            std::lock_guard<std::mutex> lock(embeddedProvidersMutex());
            for (const auto& e : embeddedProviders()) {
                if (e.hostHwnd == win_->hwnd && e.visible && e.provider &&
                    x >= e.screenPx.left && x < e.screenPx.right &&
                    y >= e.screenPx.top && y < e.screenPx.bottom) {
                    emb = e.provider;
                    emb->AddRef();
                    break;
                }
            }
        }
        if (emb) {
            IRawElementProviderFragmentRoot* embRoot = nullptr;
            HRESULT hr = emb->QueryInterface(__uuidof(IRawElementProviderFragmentRoot),
                                             reinterpret_cast<void**>(&embRoot));
            if (SUCCEEDED(hr) && embRoot) {
                hr = embRoot->ElementProviderFromPoint(x, y, out);
                embRoot->Release();
                emb->Release();
                if (SUCCEEDED(hr) && *out) return S_OK;
            } else {
                emb->Release();
            }
        }
        *out = new Provider(win_, 0);
        return S_OK;
    }

    // ---- IRawElementProviderHwndOverride ----
    HRESULT STDMETHODCALLTYPE GetOverrideProviderForHwnd(HWND hwnd, IRawElementProviderSimple** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (hwnd == win_->hwnd) return S_OK;
        std::lock_guard<std::mutex> lock(embeddedProvidersMutex());
        for (const auto& e : embeddedProviders()) {
            if (e.hostHwnd == win_->hwnd && e.visible && e.provider) {
                IRawElementProviderSimple* simp = nullptr;
                if (SUCCEEDED(e.provider->QueryInterface(__uuidof(IRawElementProviderSimple),
                                                         reinterpret_cast<void**>(&simp))) && simp) {
                    *out = simp;
                    return S_OK;
                }
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override {
        if (out == nullptr) return E_INVALIDARG;
        *out = nullptr;
        auto snapshot = current();
        if (!snapshot) return UIA_E_ELEMENTNOTAVAILABLE;
        uint32_t focusedId = 0;
        for (const auto& n : snapshot->nodes) {
            if (n.focused) {
                focusedId = n.id;
                break;
            }
        }
        *out = new Provider(win_, focusedId);
        return S_OK;
    }

    // ---- IInvokeProvider ----
    HRESULT STDMETHODCALLTYPE Invoke() override {
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->disabled) return UIA_E_ELEMENTNOTENABLED;
        if (!n->invokable) return UIA_E_NOTSUPPORTED;
        return PostMessageW(win_->hwnd, kMsgA11yInvoke, static_cast<WPARAM>(nodeId_), 0)
                   ? S_OK
                   : UIA_E_ELEMENTNOTAVAILABLE;
    }

    // ---- IValueProvider ----
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) override {
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->disabled) return UIA_E_ELEMENTNOTENABLED;
        if (!n->valueSettable) return UIA_E_NOTSUPPORTED;
        auto* text = new std::wstring(value != nullptr ? value : L"");
        if (!PostMessageW(win_->hwnd, kMsgA11ySetValue, static_cast<WPARAM>(nodeId_),
                          reinterpret_cast<LPARAM>(text))) {
            delete text;
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_Value(BSTR* value) override {
        if (value == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *value = SysAllocString(n->value.c_str());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* readonly) override {
        if (readonly == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *readonly = n->valueSettable ? FALSE : TRUE;
        return S_OK;
    }

    // ---- IToggleProvider ----
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* state) override {
        if (state == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *state = n->checked ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Toggle() override { return Invoke(); }

    // ---- IRangeValueProvider ----
    HRESULT STDMETHODCALLTYPE SetValue(double val) override {
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->disabled) return UIA_E_ELEMENTNOTENABLED;
        if (!n->rangeSettable) return UIA_E_NOTSUPPORTED;
        if (val < n->valueMin || val > n->valueMax) return E_INVALIDARG;
        auto* boxed = new double(val);
        if (!PostMessageW(win_->hwnd, kMsgA11ySetRangeValue, static_cast<WPARAM>(nodeId_),
                          reinterpret_cast<LPARAM>(boxed))) {
            delete boxed;
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_Value(double* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->valueNow;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_Maximum(double* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->valueMax;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_Minimum(double* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->valueMin;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_SmallChange(double* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->valueStep;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_LargeChange(double* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->valueStep * 5.0;
        return S_OK;
    }

    // ---- IExpandCollapseProvider ----
    HRESULT STDMETHODCALLTYPE Expand() override {
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->disabled) return UIA_E_ELEMENTNOTENABLED;
        if (n->expanded) return S_OK;
        return PostMessageW(win_->hwnd, kMsgA11yToggleExpand, static_cast<WPARAM>(nodeId_), 0)
                   ? S_OK
                   : UIA_E_ELEMENTNOTAVAILABLE;
    }

    HRESULT STDMETHODCALLTYPE Collapse() override {
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->disabled) return UIA_E_ELEMENTNOTENABLED;
        if (!n->expanded) return S_OK;
        return PostMessageW(win_->hwnd, kMsgA11yToggleExpand, static_cast<WPARAM>(nodeId_), 0)
                   ? S_OK
                   : UIA_E_ELEMENTNOTAVAILABLE;
    }

    HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(ExpandCollapseState* state) override {
        if (state == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *state = n->expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
        return S_OK;
    }

    // ---- ISelectionItemProvider ----
    HRESULT STDMETHODCALLTYPE Select() override {
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->disabled) return UIA_E_ELEMENTNOTENABLED;
        return PostMessageW(win_->hwnd, kMsgA11ySelect, static_cast<WPARAM>(nodeId_), 0)
                   ? S_OK
                   : UIA_E_ELEMENTNOTAVAILABLE;
    }

    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Select(); }

    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }

    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->selected ? TRUE : FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        *retVal = nullptr;
        auto snapshot = current();
        int idx = -1;
        const el::A11yNode* n = snapshot ? resolve(*snapshot, &idx) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        for (int p = n->parent; p >= 0; p = snapshot->nodes[static_cast<size_t>(p)].parent) {
            if (isSelectionContainerRole(snapshot->nodes[static_cast<size_t>(p)].role)) {
                *retVal = static_cast<IRawElementProviderSimple*>(
                    new Provider(win_, snapshot->nodes[static_cast<size_t>(p)].id));
                return S_OK;
            }
        }
        return S_OK;
    }

    // ---- IGridProvider ----
    HRESULT STDMETHODCALLTYPE GetItem(int row, int column, IRawElementProviderSimple** retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        *retVal = nullptr;
        auto snapshot = current();
        int idx = -1;
        const el::A11yNode* table = snapshot ? resolve(*snapshot, &idx) : nullptr;
        if (table == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        if (row < 0 || column < 0 || row >= table->rowCount || column >= table->colCount) return E_INVALIDARG;

        // 在当前 Table 子树内查找对应 (row, column) 单元格
        for (size_t i = static_cast<size_t>(idx) + 1; i < snapshot->nodes.size(); ++i) {
            const el::A11yNode& cand = snapshot->nodes[i];
            if (cand.role != el::Role::Cell || cand.rowIndex != row || cand.colIndex != column) continue;
            // 验证确属本 Table 后代
            for (int p = cand.parent; p >= 0; p = snapshot->nodes[static_cast<size_t>(p)].parent) {
                if (p == idx) {
                    *retVal = static_cast<IRawElementProviderSimple*>(new Provider(win_, cand.id));
                    return S_OK;
                }
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_RowCount(int* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->rowCount;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ColumnCount(int* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->colCount;
        return S_OK;
    }

    // ---- IGridItemProvider ----
    HRESULT STDMETHODCALLTYPE get_Row(int* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->rowIndex;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_Column(int* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        *retVal = n->colIndex;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_RowSpan(int* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        *retVal = 1;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ColumnSpan(int* retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        *retVal = 1;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ContainingGrid(IRawElementProviderSimple** retVal) override {
        if (retVal == nullptr) return E_INVALIDARG;
        *retVal = nullptr;
        auto snapshot = current();
        const el::A11yNode* n = snapshot ? resolve(*snapshot, nullptr) : nullptr;
        if (n == nullptr) return UIA_E_ELEMENTNOTAVAILABLE;
        for (int p = n->parent; p >= 0; p = snapshot->nodes[static_cast<size_t>(p)].parent) {
            if (snapshot->nodes[static_cast<size_t>(p)].role == el::Role::Table) {
                *retVal = static_cast<IRawElementProviderSimple*>(
                    new Provider(win_, snapshot->nodes[static_cast<size_t>(p)].id));
                return S_OK;
            }
        }
        return S_OK;
    }

private:
    std::shared_ptr<const Snapshot> current() const {
        if (win_->disconnected.load(std::memory_order_acquire)) return nullptr;
        std::lock_guard<std::mutex> lock(win_->mutex);
        return win_->snapshot;
    }

    const el::A11yNode* resolve(const Snapshot& snapshot, int* outIdx) const {
        if (nodeId_ == 0) return nullptr;
        const int idx = snapshot.findIndex(nodeId_);
        if (idx < 0 || idx >= static_cast<int>(snapshot.nodes.size())) return nullptr;
        if (outIdx != nullptr) *outIdx = idx;
        return &snapshot.nodes[static_cast<size_t>(idx)];
    }

    HRESULT windowProperty(const Snapshot&, PROPERTYID propertyId, VARIANT* value) const {
        switch (propertyId) {
            case UIA_NamePropertyId: {
                wchar_t title[256]{};
                GetWindowTextW(win_->hwnd, title, 256);
                setBstr(value, title);
                break;
            }
            case UIA_ControlTypePropertyId:
                value->vt = VT_I4;
                value->lVal = UIA_WindowControlTypeId;
                break;
            case UIA_IsEnabledPropertyId:
            case UIA_IsControlElementPropertyId:
            case UIA_IsContentElementPropertyId: setBool(value, true); break;
            case UIA_IsOffscreenPropertyId: setBool(value, false); break;
            case UIA_FrameworkIdPropertyId: setBstr(value, L"elcpp"); break;
            case UIA_ClassNamePropertyId: setBstr(value, L"elcpp"); break;
            case UIA_ProcessIdPropertyId:
                value->vt = VT_I4;
                value->lVal = static_cast<LONG>(GetCurrentProcessId());
                break;
            case UIA_NativeWindowHandlePropertyId:
                value->vt = VT_I4;
                value->lVal = static_cast<LONG>(reinterpret_cast<INT_PTR>(win_->hwnd));
                break;
            case UIA_BoundingRectanglePropertyId: {
                RECT client{};
                GetClientRect(win_->hwnd, &client);
                POINT origin{ 0, 0 };
                ClientToScreen(win_->hwnd, &origin);
                RECT r{ origin.x, origin.y, origin.x + client.right, origin.y + client.bottom };
                setRect(value, r);
                break;
            }
            default: break;
        }
        return S_OK;
    }

    static void setBstr(VARIANT* value, const std::wstring& text) {
        value->vt = VT_BSTR;
        value->bstrVal = SysAllocString(text.c_str());
    }
    static void setBool(VARIANT* value, bool flag) {
        value->vt = VT_BOOL;
        value->boolVal = flag ? VARIANT_TRUE : VARIANT_FALSE;
    }
    static void setDouble(VARIANT* value, double num) {
        value->vt = VT_R8;
        value->dblVal = num;
    }
    static void setRect(VARIANT* value, const RECT& r) {
        double dims[4] = { static_cast<double>(r.left), static_cast<double>(r.top),
                           static_cast<double>(r.right - r.left), static_cast<double>(r.bottom - r.top) };
        SAFEARRAY* array = SafeArrayCreateVector(VT_R8, 0, 4);
        if (array == nullptr) return;
        for (LONG i = 0; i < 4; ++i) SafeArrayPutElement(array, &i, &dims[i]);
        value->vt = VT_ARRAY | VT_R8;
        value->parray = array;
    }

    std::shared_ptr<A11yWindow> win_;
    uint32_t nodeId_ = 0;
    std::atomic<ULONG> refs_{ 1 };
};

A11yWindow* ensure(WindowContext& ctx) {
    if (!ctx.a11y) {
        auto win = std::make_shared<A11yWindow>();
        win->hwnd = ctx.hwnd;
        win->host = ctx.a11yHost;
        ctx.a11y = std::move(win);
    }
    return ctx.a11y.get();
}

VARIANT makeBstrVariant(const std::wstring& s) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(s.c_str());
    return v;
}

VARIANT makeI4Variant(LONG n) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = n;
    return v;
}

VARIANT makeBoolVariant(bool b) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BOOL;
    v.boolVal = b ? VARIANT_TRUE : VARIANT_FALSE;
    return v;
}

VARIANT makeDoubleVariant(double d) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_R8;
    v.dblVal = d;
    return v;
}

}  // namespace

void a11yBindHost(WindowContext& ctx, const el::A11yHost& host) {
    ctx.a11yHost = host;
    if (ctx.a11y) ctx.a11y->host = host;
}

void a11yRefresh(WindowContext& ctx) {
    if (!ctx.a11y) return;
    A11yWindow* win = ctx.a11y.get();
    if (win->host.collect == nullptr) return;
    std::vector<el::A11yNode> nodes;
    win->host.collect(win->host.user, ctx.window, nodes);
    POINT origin{ 0, 0 };
    ClientToScreen(ctx.hwnd, &origin);
    auto snapshot = buildSnapshot(nodes, static_cast<float>(GetDpiForWindow(ctx.hwnd)), origin);
    std::lock_guard<std::mutex> lock(win->mutex);
    win->snapshot = std::move(snapshot);
}

bool a11yTryHandleMessage(WindowContext& ctx, UINT msg, WPARAM wp, LPARAM lp, LRESULT* result) {
    if (msg == WM_GETOBJECT) {
        if (static_cast<LONG>(lp) != UiaRootObjectId) return false;
        A11yWindow* win = ensure(ctx);
        win->attached = true;
        a11yRefresh(ctx);   // 客户端拿到根对象后立刻会读属性，先把快照备好
        auto* root = new Provider(ctx.a11y, 0);
        *result = UiaReturnRawElementProvider(ctx.hwnd, wp, lp, root);
        root->Release();
        return true;
    }
    if (msg == kMsgA11yInvoke) {
        A11yWindow* win = ctx.a11y.get();
        if (win != nullptr && win->host.invoke != nullptr) {
            win->host.invoke(win->host.user, ctx.window, static_cast<uint32_t>(wp));
        }
        *result = 0;
        return true;
    }
    if (msg == kMsgA11ySetValue) {
        auto* text = reinterpret_cast<std::wstring*>(lp);
        A11yWindow* win = ctx.a11y.get();
        if (win != nullptr && win->host.setValue != nullptr && text != nullptr) {
            win->host.setValue(win->host.user, ctx.window, static_cast<uint32_t>(wp), text->c_str());
        }
        delete text;
        *result = 0;
        return true;
    }
    if (msg == kMsgA11ySetFocus) {
        A11yWindow* win = ctx.a11y.get();
        if (win != nullptr && win->host.setFocus != nullptr) {
            win->host.setFocus(win->host.user, ctx.window, static_cast<uint32_t>(wp));
        }
        *result = 0;
        return true;
    }
    if (msg == kMsgA11ySetRangeValue) {
        auto* boxed = reinterpret_cast<double*>(lp);
        A11yWindow* win = ctx.a11y.get();
        if (win != nullptr && win->host.setRangeValue != nullptr && boxed != nullptr) {
            win->host.setRangeValue(win->host.user, ctx.window, static_cast<uint32_t>(wp), *boxed);
        }
        delete boxed;
        *result = 0;
        return true;
    }
    if (msg == kMsgA11ySelect) {
        A11yWindow* win = ctx.a11y.get();
        if (win != nullptr && win->host.select != nullptr) {
            win->host.select(win->host.user, ctx.window, static_cast<uint32_t>(wp));
        }
        *result = 0;
        return true;
    }
    if (msg == kMsgA11yToggleExpand) {
        A11yWindow* win = ctx.a11y.get();
        if (win != nullptr && win->host.toggleExpand != nullptr) {
            win->host.toggleExpand(win->host.user, ctx.window, static_cast<uint32_t>(wp));
        }
        *result = 0;
        return true;
    }
    return false;
}

void a11yNotify(WindowContext& ctx, el::A11yEvent ev, uint32_t nodeId) {
    if (!a11yAttached(ctx)) return;
    a11yRefresh(ctx);   // 事件带的属性要与事件同步，先刷新再发

    if (ev == el::A11yEvent::StructureChanged) {
        auto* root = new Provider(ctx.a11y, 0);
        UiaRaiseStructureChangedEvent(root, StructureChangeType_ChildrenInvalidated, nullptr, 0);
        root->Release();
        return;
    }

    auto snapshot = [&]() -> std::shared_ptr<const Snapshot> {
        std::lock_guard<std::mutex> lock(ctx.a11y->mutex);
        return ctx.a11y->snapshot;
    }();
    if (!snapshot) return;
    const int idx = snapshot->findIndex(nodeId);
    if (idx < 0) return;
    const el::A11yNode& n = snapshot->nodes[static_cast<size_t>(idx)];
    auto* node = new Provider(ctx.a11y, nodeId);

    VARIANT empty;
    VariantInit(&empty);
    switch (ev) {
        case el::A11yEvent::Focus:
            UiaRaiseAutomationEvent(node, UIA_AutomationFocusChangedEventId);
            break;
        case el::A11yEvent::Invoke:
            UiaRaiseAutomationEvent(node, UIA_Invoke_InvokedEventId);
            break;
        case el::A11yEvent::NameChanged: {
            VARIANT next = makeBstrVariant(n.label);
            UiaRaiseAutomationPropertyChangedEvent(node, UIA_NamePropertyId, empty, next);
            VariantClear(&next);
            break;
        }
        case el::A11yEvent::ValueChanged: {
            VARIANT next = makeBstrVariant(n.value);
            UiaRaiseAutomationPropertyChangedEvent(node, UIA_ValueValuePropertyId, empty, next);
            VariantClear(&next);
            break;
        }
        case el::A11yEvent::Toggle: {
            VARIANT oldV = makeI4Variant(n.checked ? ToggleState_Off : ToggleState_On);
            VARIANT newV = makeI4Variant(n.checked ? ToggleState_On : ToggleState_Off);
            UiaRaiseAutomationPropertyChangedEvent(node, UIA_ToggleToggleStatePropertyId, oldV, newV);
            break;
        }
        case el::A11yEvent::ExpandedChanged: {
            VARIANT oldV = makeI4Variant(n.expanded ? ExpandCollapseState_Collapsed : ExpandCollapseState_Expanded);
            VARIANT newV = makeI4Variant(n.expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed);
            UiaRaiseAutomationPropertyChangedEvent(node, UIA_ExpandCollapseExpandCollapseStatePropertyId, oldV, newV);
            break;
        }
        case el::A11yEvent::SelectionChanged: {
            VARIANT oldV = makeBoolVariant(!n.selected);
            VARIANT newV = makeBoolVariant(n.selected);
            UiaRaiseAutomationPropertyChangedEvent(node, UIA_SelectionItemIsSelectedPropertyId, oldV, newV);
            if (n.selected) UiaRaiseAutomationEvent(node, UIA_SelectionItem_ElementSelectedEventId);
            break;
        }
        case el::A11yEvent::RangeValueChanged: {
            VARIANT next = makeDoubleVariant(n.valueNow);
            UiaRaiseAutomationPropertyChangedEvent(node, UIA_RangeValueValuePropertyId, empty, next);
            break;
        }
        default: break;
    }
    node->Release();
}

bool a11yAttached(const WindowContext& ctx) {
    return ctx.a11y && ctx.a11y->attached && !ctx.a11y->disconnected.load(std::memory_order_acquire);
}

void a11yRelease(WindowContext& ctx) {
    if (!ctx.a11y) return;
    auto win = std::move(ctx.a11y);
    win->disconnected.store(true, std::memory_order_release);

    // 取出当前仍存活的所有 Provider 并逐个 UiaDisconnectProvider（19 §5.2）
    std::vector<Provider*> active;
    {
        std::lock_guard<std::mutex> lock(win->mutex);
        active.reserve(win->liveProviders.size());
        for (Provider* p : win->liveProviders) {
            if (p != nullptr && p->tryAddRef()) active.push_back(p);
        }
    }
    for (Provider* p : active) {
        UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(p));
        p->Release();
    }
    // 清理挂在该窗口上的嵌入式 UIA Provider 引用
    std::vector<IUnknown*> toRelease;
    {
        std::lock_guard<std::mutex> lock(embeddedProvidersMutex());
        auto& list = embeddedProviders();
        for (auto it = list.begin(); it != list.end();) {
            if (it->hostHwnd == win->hwnd) {
                if (it->provider) toRelease.push_back(it->provider);
                it = list.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (IUnknown* p : toRelease) p->Release();
}

void a11yRegisterEmbeddedProvider(HWND hostHwnd, void* tag, IUnknown* uiaProvider, const RECT& screenPx, bool visible) {
    if (!hostHwnd || !tag) return;
    IUnknown* oldRelease = nullptr;
    {
        std::lock_guard<std::mutex> lock(embeddedProvidersMutex());
        auto& list = embeddedProviders();
        for (auto& e : list) {
            if (e.hostHwnd == hostHwnd && e.tag == tag) {
                if (e.provider != uiaProvider) {
                    oldRelease = e.provider;
                    e.provider = uiaProvider;
                    if (e.provider) e.provider->AddRef();
                }
                e.screenPx = screenPx;
                e.visible = visible;
                break;
            }
        }
        bool found = false;
        for (const auto& e : list) {
            if (e.hostHwnd == hostHwnd && e.tag == tag) { found = true; break; }
        }
        if (!found && uiaProvider) {
            uiaProvider->AddRef();
            list.push_back(EmbeddedProviderEntry{ hostHwnd, tag, uiaProvider, screenPx, visible });
        }
    }
    if (oldRelease) oldRelease->Release();
}

void a11yUnregisterEmbeddedProvider(HWND hostHwnd, void* tag) {
    if (!hostHwnd || !tag) return;
    IUnknown* oldRelease = nullptr;
    {
        std::lock_guard<std::mutex> lock(embeddedProvidersMutex());
        auto& list = embeddedProviders();
        for (auto it = list.begin(); it != list.end(); ++it) {
            if (it->hostHwnd == hostHwnd && it->tag == tag) {
                oldRelease = it->provider;
                list.erase(it);
                break;
            }
        }
    }
    if (oldRelease) oldRelease->Release();
}

}  // namespace elc
