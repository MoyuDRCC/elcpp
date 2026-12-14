// 无障碍语义树收集、动作路由与帧末增量事件上报（19 §3/§5）。
#include "runtime.h"

#include "composer_impl.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

namespace el::detail {

namespace {

uint64_t hashWide(std::wstring_view s) {
    uint64_t h = 14695981039346656037ull;
    for (wchar_t ch : s) {
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(ch));
        h *= 1099511628211ull;
    }
    return h;
}

void appendDescendantText(const Node& n, std::wstring& out) {
    if (const Semantics* sem = n.semanticsPtr(); sem && !sem->label.empty()) {
        if (!out.empty()) out += L' ';
        out += sem->label;
    }
    for (const auto& c : n.children) appendDescendantText(*c, out);
}

void gatherA11y(Node& n, int parent, Size windowSize, std::vector<A11yNode>& out) {
    const Semantics* sem = n.semanticsPtr();
    const bool laid = n.visible() && n.size.w > 0.5f && n.size.h > 0.5f;
    const bool own = laid && n.hasSemantics() && sem && sem->role != Role::Presentation;
    int parentIndex = parent;
    if (own) {
        A11yNode node;
        node.id = n.a11yId;
        node.parent = parent;
        node.bounds = n.abs;
        node.role = sem->role;
        node.label = sem->label;
        node.value = sem->value;
        node.hint = sem->hint;
        node.disabled = sem->disabled;
        node.checked = sem->checked;
        node.selected = sem->selected;
        node.selectable = sem->selectable || sem->role == Role::Radio ||
                          sem->role == Role::Tab || sem->role == Role::Option;
        node.expanded = sem->expanded;
        node.expandable = sem->expandable || sem->toggleExpand != nullptr;
        node.focusable = (n.focusable() || sem->focusable) && !sem->disabled;
        node.focused = n.focused();
        node.live = sem->live || sem->role == Role::Alert || sem->role == Role::Status;
        node.invokable = sem->invoke != nullptr && !sem->disabled;
        node.togglable = sem->role == Role::Switch || sem->role == Role::Checkbox;
        node.valueSettable = sem->setValue != nullptr && !sem->disabled;
        node.hasRange = sem->hasRange;
        node.rangeSettable = sem->setRangeValue != nullptr && !sem->disabled;
        node.valueNow = sem->valueNow;
        node.valueMin = sem->valueMin;
        node.valueMax = sem->valueMax;
        node.valueStep = sem->valueStep;
        node.setSize = sem->setSize;
        node.posInSet = sem->posInSet;
        node.rowCount = sem->rowCount;
        node.colCount = sem->colCount;
        node.rowIndex = sem->rowIndex;
        node.colIndex = sem->colIndex;
        node.offscreen = n.abs.x + n.abs.w <= 0.f || n.abs.y + n.abs.h <= 0.f ||
                         n.abs.x >= windowSize.w || n.abs.y >= windowSize.h;
        out.push_back(std::move(node));
        parentIndex = static_cast<int>(out.size()) - 1;
        if (sem->mergeDescendants) {
            if (out[parentIndex].label.empty()) {
                std::wstring merged;
                for (const auto& c : n.children) appendDescendantText(*c, merged);
                out[parentIndex].label = merged;
            }
            return;
        }
    }
    for (auto& c : n.children) gatherA11y(*c, parentIndex, windowSize, out);
}

Node* findByA11yIdRec(Node& n, uint32_t nodeId) {
    if (n.a11yId == nodeId) return &n;
    for (auto& c : n.children) {
        if (Node* found = findByA11yIdRec(*c, nodeId)) return found;
    }
    return nullptr;
}

}  // namespace

Node* firstFocusableDescendant(Node& n) {
    if (n.focusable() && n.visible()) return &n;
    for (auto& c : n.children) {
        if (Node* hit = firstFocusableDescendant(*c)) return hit;
    }
    return nullptr;
}

void View::collectA11y(std::vector<A11yNode>& out) {
    out.clear();
    for (auto& overlay : overlays_) {
        if (!overlay->overlayAnchorHidden() && !overlay->inert() && overlay->visible()) {
            gatherA11y(*overlay, -1, windowSize_, out);
        }
    }
    for (auto& c : root_.children) gatherA11y(*c, -1, windowSize_, out);
}

Node* View::findA11yNode(uint32_t nodeId) {
    if (nodeId == 0) return nullptr;
    if (Node* found = findByA11yIdRec(root_, nodeId)) return found;
    for (auto& overlay : overlays_) {
        if (Node* found = findByA11yIdRec(*overlay, nodeId)) return found;
    }
    return nullptr;
}

Node* View::resolveNode(Node* ptr, uint32_t stableId, uint64_t savedEpoch) {
    if (ptr == nullptr) return nullptr;
    if (ptr == &root_) return &root_;
    if (nodeDestroyEpoch_ == savedEpoch) return ptr;
    return stableId != 0 ? findA11yNode(stableId) : nullptr;
}

bool View::invokeA11y(uint32_t nodeId) {
    Node* node = findA11yNode(nodeId);
    const Semantics* sem = node ? node->semanticsPtr() : nullptr;
    if (!sem || sem->disabled) return false;
    auto fn = sem->invoke;
    if (!fn) fn = sem->select;
    if (!fn) fn = sem->toggleExpand;
    if (!fn) return false;
    ViewScope scope(*this);
    fn();
    markLayoutDirty();
    markPaintDirty();
    if (window_) window_->requestFrame();
    return true;
}

bool View::setA11yValue(uint32_t nodeId, const wchar_t* text) {
    Node* node = findA11yNode(nodeId);
    const Semantics* sem = node ? node->semanticsPtr() : nullptr;
    if (!sem || sem->disabled || !sem->setValue) return false;
    auto setValue = sem->setValue;
    ViewScope scope(*this);
    setValue(text != nullptr ? std::wstring(text) : std::wstring());
    markLayoutDirty();
    markPaintDirty();
    if (window_) window_->requestFrame();
    return true;
}

bool View::setA11yFocus(uint32_t nodeId) {
    Node* node = findA11yNode(nodeId);
    const Semantics* sem = node ? node->semanticsPtr() : nullptr;
    if (node == nullptr || (sem && sem->disabled)) return false;
    Node* target = nullptr;
    if (node->focusable()) {
        target = node;
    } else if (Node* child = firstFocusableDescendant(*node)) {
        target = child;
    } else {
        for (Node* p = node->parent; p != nullptr; p = p->parent) {
            if (p->focusable()) {
                target = p;
                break;
            }
        }
    }
    if (target == nullptr) return false;
    ViewScope scope(*this);
    setFocus(target, true);
    markPaintDirty();
    if (window_) window_->requestFrame();
    return true;
}

bool View::setA11yRangeValue(uint32_t nodeId, double value) {
    Node* node = findA11yNode(nodeId);
    const Semantics* sem = node ? node->semanticsPtr() : nullptr;
    if (!sem || sem->disabled || !sem->setRangeValue) return false;
    const double clamped = std::clamp(value, sem->valueMin, sem->valueMax);
    auto setRange = sem->setRangeValue;
    ViewScope scope(*this);
    setRange(clamped);
    markLayoutDirty();
    markPaintDirty();
    if (window_) window_->requestFrame();
    return true;
}

bool View::selectA11y(uint32_t nodeId) {
    Node* node = findA11yNode(nodeId);
    const Semantics* sem = node ? node->semanticsPtr() : nullptr;
    if (!sem || sem->disabled) return false;
    auto fn = sem->select ? sem->select : sem->invoke;
    if (!fn) return false;
    ViewScope scope(*this);
    fn();
    markLayoutDirty();
    markPaintDirty();
    if (window_) window_->requestFrame();
    return true;
}

bool View::toggleExpandA11y(uint32_t nodeId) {
    Node* node = findA11yNode(nodeId);
    const Semantics* sem = node ? node->semanticsPtr() : nullptr;
    if (!sem || sem->disabled) return false;
    auto fn = sem->toggleExpand ? sem->toggleExpand : sem->invoke;
    if (!fn) return false;
    ViewScope scope(*this);
    fn();
    markLayoutDirty();
    markPaintDirty();
    if (window_) window_->requestFrame();
    return true;
}

uint64_t View::a11yShape() {
    std::vector<A11yNode> nodes;
    collectA11y(nodes);
    uint64_t shape = nodes.size();
    for (const auto& n : nodes) shape = shape * 1315423911u + n.id;
    return shape;
}

void View::emitA11yChanges() {
    if (!platform_ || !platform_->a11yActive(window_)) {
        if (a11yInitialized_) {
            a11yInitialized_ = false;
            a11yPrev_.clear();
            a11yFocusId_ = 0;
            a11yShape_ = 0;
        }
        return;
    }
    std::vector<A11yNode> nodes;
    collectA11y(nodes);

    uint64_t shape = nodes.size();
    std::vector<A11yDigest> cur;
    cur.reserve(nodes.size());
    for (const auto& n : nodes) {
        shape = shape * 1315423911u + n.id;
        A11yDigest d;
        d.id = n.id;
        d.labelHash = hashWide(n.label);
        d.valueHash = hashWide(n.value);
        d.valueNow = n.valueNow;
        d.flags = static_cast<uint8_t>((n.checked ? 1u : 0u) | (n.selected ? 2u : 0u) |
                                       (n.expanded ? 4u : 0u) | (n.hasRange ? 8u : 0u));
        cur.push_back(d);
    }
    std::sort(cur.begin(), cur.end(), [](const A11yDigest& a, const A11yDigest& b) { return a.id < b.id; });

    const uint32_t focusId = focused_ != nullptr ? focused_->a11yId : 0;
    if (focusId != a11yFocusId_) {
        a11yFocusId_ = focusId;
        if (focusId != 0) platform_->notifyA11y(window_, A11yEvent::Focus, focusId);
    }

    if (!a11yInitialized_) {
        a11yInitialized_ = true;
        a11yShape_ = shape;
        a11yPrev_ = std::move(cur);
        return;
    }

    if (shape != a11yShape_) {
        a11yShape_ = shape;
        platform_->notifyA11y(window_, A11yEvent::StructureChanged, 0);
    }

    size_t pi = 0;
    for (const A11yDigest& d : cur) {
        while (pi < a11yPrev_.size() && a11yPrev_[pi].id < d.id) ++pi;
        if (pi >= a11yPrev_.size() || a11yPrev_[pi].id != d.id) continue;
        const A11yDigest& prev = a11yPrev_[pi];
        if (d.labelHash != prev.labelHash) {
            platform_->notifyA11y(window_, A11yEvent::NameChanged, d.id);
        }
        if (d.valueHash != prev.valueHash) {
            platform_->notifyA11y(window_, A11yEvent::ValueChanged, d.id);
        }
        if ((d.flags & 1u) != (prev.flags & 1u)) {
            platform_->notifyA11y(window_, A11yEvent::Toggle, d.id);
        }
        if ((d.flags & 2u) != (prev.flags & 2u)) {
            platform_->notifyA11y(window_, A11yEvent::SelectionChanged, d.id);
        }
        if ((d.flags & 4u) != (prev.flags & 4u)) {
            platform_->notifyA11y(window_, A11yEvent::ExpandedChanged, d.id);
        }
        if ((d.flags & 8u) && std::fabs(d.valueNow - prev.valueNow) > 1e-9) {
            platform_->notifyA11y(window_, A11yEvent::RangeValueChanged, d.id);
        }
    }
    a11yPrev_ = std::move(cur);
}

}  // namespace el::detail
