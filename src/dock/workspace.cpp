// WorkspaceDockModel 实现：IDE 四边 ToolWindow 状态管理、抽屉切分与 JSON 持久化。
#include "el/dock/workspace.h"
#include "dock_internal.h"

#include "json.h"
#include "utf.h"

#include <algorithm>
#include <cstdio>

namespace el::dock {

WorkspaceDockModel::WorkspaceDockModel() : editorArea_(std::make_shared<DockModel>()) {
    // 中心编辑区不限制分栏数
    editorArea_->setMaxDockedPanes(0);
    edges_[0].extent = 250.f;  // Left
    edges_[1].extent = 280.f;  // Right
    edges_[2].extent = 220.f;  // Bottom
}

ToolWindowItem* WorkspaceDockModel::findToolMut(std::wstring_view id) {
    for (auto& t : tools_) {
        if (t.id == id) return &t;
    }
    return nullptr;
}

const ToolWindowItem* WorkspaceDockModel::findTool(std::wstring_view id) const {
    for (const auto& t : tools_) {
        if (t.id == id) return &t;
    }
    return nullptr;
}

AnchorStripeState& WorkspaceDockModel::edgeMut(ToolAnchor anchor) {
    return edges_[static_cast<size_t>(anchor)];
}

const AnchorStripeState& WorkspaceDockModel::edgeState(ToolAnchor anchor) const {
    return edges_[static_cast<size_t>(anchor)];
}

std::vector<const ToolWindowItem*> WorkspaceDockModel::toolsAt(ToolAnchor anchor, ToolSlot slot) const {
    std::vector<const ToolWindowItem*> out;
    for (const auto& t : tools_) {
        if (t.anchor == anchor && t.slot == slot) out.push_back(&t);
    }
    return out;
}

void WorkspaceDockModel::syncEdgeActiveFromTools(ToolAnchor anchor) {
    AnchorStripeState& es = edgeMut(anchor);
    std::wstring firstPrimary;
    std::wstring firstSecondary;
    bool primaryValid = false;
    bool secondaryValid = false;
    for (const auto& t : tools_) {
        if (t.anchor != anchor || !t.open) continue;
        if (t.mode != ToolMode::DockedPinned && t.mode != ToolMode::DockedUnpinned) continue;
        if (t.slot == ToolSlot::Primary) {
            if (firstPrimary.empty()) firstPrimary = t.id;
            if (t.id == es.activePrimaryId) primaryValid = true;
        } else {
            if (firstSecondary.empty()) firstSecondary = t.id;
            if (t.id == es.activeSecondaryId) secondaryValid = true;
        }
    }
    if (!primaryValid) es.activePrimaryId = std::move(firstPrimary);
    if (!secondaryValid) es.activeSecondaryId = std::move(firstSecondary);
    es.open = !es.activePrimaryId.empty() || !es.activeSecondaryId.empty();
}

void WorkspaceDockModel::registerTool(ToolWindowItem item) {
    if (item.id.empty()) return;
    ToolAnchor oldAnchor = item.anchor;
    bool existed = false;
    ToolWindowItem* target = findToolMut(item.id);
    if (target) {
        oldAnchor = target->anchor;
        existed = true;
        *target = std::move(item);
    } else {
        tools_.push_back(std::move(item));
        target = &tools_.back();
    }
    const ToolAnchor newAnchor = target->anchor;
    if (target->open && (target->mode == ToolMode::DockedPinned || target->mode == ToolMode::DockedUnpinned)) {
        for (auto& other : tools_) {
            if (&other != target && other.anchor == newAnchor && other.slot == target->slot &&
                (other.mode == ToolMode::DockedPinned || other.mode == ToolMode::DockedUnpinned)) {
                other.open = false;
            }
        }
    }
    if (existed && oldAnchor != newAnchor) syncEdgeActiveFromTools(oldAnchor);
    syncEdgeActiveFromTools(newAnchor);
    notifyChanged();
}

bool WorkspaceDockModel::removeTool(std::wstring_view id) {
    auto it = std::find_if(tools_.begin(), tools_.end(), [&](const ToolWindowItem& t) { return t.id == id; });
    if (it == tools_.end()) return false;
    const ToolAnchor anc = it->anchor;
    tools_.erase(it);
    syncEdgeActiveFromTools(anc);
    notifyChanged();
    return true;
}

bool WorkspaceDockModel::activateTool(std::wstring_view id) {
    ToolWindowItem* t = findToolMut(id);
    if (!t) return false;
    const bool docked = (t->mode == ToolMode::DockedPinned || t->mode == ToolMode::DockedUnpinned);
    if (docked) {
        for (auto& other : tools_) {
            if (other.anchor == t->anchor && other.slot == t->slot && other.id != t->id &&
                (other.mode == ToolMode::DockedPinned || other.mode == ToolMode::DockedUnpinned)) {
                other.open = false;
            }
        }
    }
    t->open = true;
    AnchorStripeState& es = edgeMut(t->anchor);
    if (docked) {
        if (t->slot == ToolSlot::Primary) es.activePrimaryId = t->id;
        else es.activeSecondaryId = t->id;
        es.open = true;
    }
    notifyChanged();
    return true;
}

bool WorkspaceDockModel::toggleTool(std::wstring_view id) {
    ToolWindowItem* t = findToolMut(id);
    if (!t) return false;
    if (t->open) return closeTool(id);
    return activateTool(id);
}

bool WorkspaceDockModel::closeTool(std::wstring_view id) {
    ToolWindowItem* t = findToolMut(id);
    if (!t || !t->open) return false;
    t->open = false;
    syncEdgeActiveFromTools(t->anchor);
    notifyChanged();
    return true;
}

bool WorkspaceDockModel::collapseEdge(ToolAnchor anchor) {
    bool changed = false;
    for (auto& t : tools_) {
        if (t.anchor == anchor && t.open &&
            (t.mode == ToolMode::DockedPinned || t.mode == ToolMode::DockedUnpinned)) {
            t.open = false;
            changed = true;
        }
    }
    if (!changed) return false;
    syncEdgeActiveFromTools(anchor);
    notifyChanged();
    return true;
}

bool WorkspaceDockModel::moveTool(std::wstring_view id, ToolAnchor anchor, ToolSlot slot) {
    ToolWindowItem* t = findToolMut(id);
    if (!t) return false;
    const ToolAnchor oldAnchor = t->anchor;
    t->anchor = anchor;
    t->slot = slot;
    if (t->mode == ToolMode::Float || t->mode == ToolMode::Window) t->mode = ToolMode::DockedPinned;
    if (t->open) {
        for (auto& other : tools_) {
            if (other.anchor == anchor && other.slot == slot && other.id != t->id &&
                (other.mode == ToolMode::DockedPinned || other.mode == ToolMode::DockedUnpinned)) {
                other.open = false;
            }
        }
    }
    syncEdgeActiveFromTools(oldAnchor);
    syncEdgeActiveFromTools(anchor);
    notifyChanged();
    return true;
}

bool WorkspaceDockModel::setToolMode(std::wstring_view id, ToolMode mode) {
    ToolWindowItem* t = findToolMut(id);
    if (!t || t->mode == mode) return false;
    t->mode = mode;
    // 从浮动切回停靠且当前已打开时，遵循同侧同槽单开互斥
    if (t->open && (mode == ToolMode::DockedPinned || mode == ToolMode::DockedUnpinned)) {
        for (auto& other : tools_) {
            if (&other != t && other.anchor == t->anchor && other.slot == t->slot &&
                (other.mode == ToolMode::DockedPinned || other.mode == ToolMode::DockedUnpinned)) {
                other.open = false;
            }
        }
        AnchorStripeState& es = edgeMut(t->anchor);
        if (t->slot == ToolSlot::Primary) es.activePrimaryId = t->id;
        else es.activeSecondaryId = t->id;
    }
    syncEdgeActiveFromTools(t->anchor);
    notifyChanged();
    return true;
}

bool WorkspaceDockModel::setToolFloatRect(std::wstring_view id, const Rect& rect) {
    ToolWindowItem* t = findToolMut(id);
    if (!t) return false;
    t->floatRect = rect;
    notifyChanged();
    return true;
}

bool WorkspaceDockModel::setToolWindowRect(std::wstring_view id, const Rect& screenRect) {
    ToolWindowItem* t = findToolMut(id);
    if (!t) return false;
    t->windowRect = screenRect;
    notifyChanged();
    return true;
}

void WorkspaceDockModel::setEdgeExtent(ToolAnchor anchor, float extent) {
    AnchorStripeState& es = edgeMut(anchor);
    const float clamped = std::clamp(extent, 140.f, 720.f);
    if (std::abs(es.extent - clamped) < 0.5f) return;
    es.extent = clamped;
    notifyChanged();
}

void WorkspaceDockModel::setEdgeSplitFraction(ToolAnchor anchor, float fraction) {
    AnchorStripeState& es = edgeMut(anchor);
    const float clamped = std::clamp(fraction, 0.2f, 0.8f);
    if (std::abs(es.splitFraction - clamped) < 1e-3f) return;
    es.splitFraction = clamped;
    notifyChanged();
}

uint64_t WorkspaceDockModel::addChangeListener(std::function<void()> cb) {
    if (!cb) return 0;
    const uint64_t token = nextListenerToken_++;
    listeners_.emplace_back(token, std::move(cb));
    return token;
}

void WorkspaceDockModel::removeChangeListener(uint64_t token) {
    if (token == 0) return;
    listeners_.erase(
        std::remove_if(listeners_.begin(), listeners_.end(),
                       [token](const auto& item) { return item.first == token; }),
        listeners_.end());
}

void WorkspaceDockModel::notifyChanged() {
    ++version_;
    if (onChange_) onChange_();
    // 拷贝快照后逐个回调，允许监听者在回调中安全增删监听
    auto snapshot = listeners_;
    for (const auto& [_, cb] : snapshot) {
        if (cb) cb();
    }
}

std::string WorkspaceDockModel::saveToJson() const {
    std::string out = "{\"editorArea\":";
    out += editorArea_->saveToJson();
    out += ",\"edges\":[";
    for (int i = 0; i < 3; ++i) {
        if (i > 0) out.push_back(',');
        char buf[64];
        std::snprintf(buf, sizeof(buf), "{\"open\":%s,\"extent\":%.1f,\"split\":%.3f}",
                      edges_[i].open ? "true" : "false", edges_[i].extent, edges_[i].splitFraction);
        out += buf;
    }
    out += "],\"tools\":[";
    for (size_t i = 0; i < tools_.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& t = tools_[i];
        out += "{\"id\":\"";
        for (unsigned char c : el::detail::wideToUtf8(t.id)) {
            if (c == '"' || c == '\\') out.push_back('\\');
            if (c >= 0x20) out.push_back(static_cast<char>(c));
        }
        out += "\",\"anchor\":";
        out += std::to_string(static_cast<int>(t.anchor));
        out += ",\"slot\":";
        out += std::to_string(static_cast<int>(t.slot));
        out += ",\"mode\":";
        out += std::to_string(static_cast<int>(t.mode));
        out += ",\"open\":";
        out += (t.open ? "true" : "false");
        char rbuf[160];
        std::snprintf(rbuf, sizeof(rbuf),
                      ",\"rect\":[%.1f,%.1f,%.1f,%.1f],\"windowRect\":[%.1f,%.1f,%.1f,%.1f]}",
                      t.floatRect.x, t.floatRect.y, t.floatRect.w, t.floatRect.h,
                      t.windowRect.x, t.windowRect.y, t.windowRect.w, t.windowRect.h);
        out += rbuf;
    }
    out += "]}";
    return out;
}

bool WorkspaceDockModel::loadFromJson(std::string_view json) {
    el::detail::JsonValue root;
    std::string err;
    if (!el::detail::parseJson(std::string(json), &root, &err) || !root.asObject()) return false;
    if (const auto* ea = root.field("editorArea")) {
        if (!DockSerializer::load(*ea, *editorArea_)) return false;
    }
    if (const auto* edgesV = root.field("edges"); edgesV && edgesV->asArray()) {
        const auto& arr = *edgesV->asArray();
        for (size_t i = 0; i < std::min<size_t>(3, arr.size()); ++i) {
            if (const auto* ex = arr[i].field("extent")) edges_[i].extent = std::clamp(static_cast<float>(ex->asNumber(240.0)), 140.f, 720.f);
            if (const auto* sp = arr[i].field("split")) edges_[i].splitFraction = std::clamp(static_cast<float>(sp->asNumber(0.5)), 0.2f, 0.8f);
        }
    }
    if (const auto* toolsV = root.field("tools"); toolsV && toolsV->asArray()) {
        for (const auto& tv : *toolsV->asArray()) {
            const auto* idV = tv.field("id");
            if (!idV || !idV->asString()) continue;
            ToolWindowItem* t = findToolMut(el::detail::utf8ToWide(*idV->asString()));
            if (!t) continue;
            if (const auto* a = tv.field("anchor")) t->anchor = static_cast<ToolAnchor>(std::clamp<int>(static_cast<int>(a->asNumber(0.0)), 0, 2));
            if (const auto* s = tv.field("slot")) t->slot = static_cast<ToolSlot>(std::clamp<int>(static_cast<int>(s->asNumber(0.0)), 0, 1));
            if (const auto* m = tv.field("mode")) t->mode = static_cast<ToolMode>(std::clamp<int>(static_cast<int>(m->asNumber(0.0)), 0, 3));
            if (const auto* o = tv.field("open")) t->open = o->asBool(false);
            if (const auto* r = tv.field("rect"); r && r->asArray() && r->asArray()->size() == 4) {
                const auto& ra = *r->asArray();
                t->floatRect = Rect{ static_cast<float>(ra[0].asNumber(80.0)),
                                     static_cast<float>(ra[1].asNumber(80.0)),
                                     static_cast<float>(ra[2].asNumber(380.0)),
                                     static_cast<float>(ra[3].asNumber(320.0)) };
            }
            if (const auto* wr = tv.field("windowRect"); wr && wr->asArray() && wr->asArray()->size() == 4) {
                const auto& wa = *wr->asArray();
                t->windowRect = Rect{ static_cast<float>(wa[0].asNumber(120.0)),
                                      static_cast<float>(wa[1].asNumber(120.0)),
                                      static_cast<float>(wa[2].asNumber(640.0)),
                                      static_cast<float>(wa[3].asNumber(480.0)) };
            }
        }
    }
    // 强制停靠单开互斥：防止外部编辑的 JSON 同边同槽同时存在多个 open=true 停靠面板
    bool slotOpen[3][2] = {};
    for (auto& t : tools_) {
        if (!t.open) continue;
        if (t.mode != ToolMode::DockedPinned && t.mode != ToolMode::DockedUnpinned) continue;
        const size_t a = static_cast<size_t>(t.anchor);
        const size_t s = static_cast<size_t>(t.slot);
        if (slotOpen[a][s]) t.open = false;
        else slotOpen[a][s] = true;
    }
    for (int i = 0; i < 3; ++i) syncEdgeActiveFromTools(static_cast<ToolAnchor>(i));
    notifyChanged();
    return true;
}

}  // namespace el::dock
