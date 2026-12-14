// el_dock 归一化分裂树、原子可逆操作、几何求解与落区计算实现。
#include "el/dock/model.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace el::dock {

DockModel::DockModel() {
    ensureFirstDockedPane();
    history_.push_back(state_);
    historyCursor_ = 0;
}

void DockModel::setMinPaneFraction(float f) {
    minPaneFraction_ = std::clamp(f, 0.05f, 0.45f);
}

void DockModel::pushHistory() {
    if (historyCursor_ + 1 < history_.size()) {
        history_.erase(history_.begin() + static_cast<ptrdiff_t>(historyCursor_ + 1), history_.end());
    }
    history_.push_back(state_);
    const size_t cap = std::max<size_t>(1, maxHistory_);
    while (history_.size() > cap) {
        history_.pop_front();
    }
    historyCursor_ = history_.size() - 1;
}

void DockModel::notifyChanged() {
    ++version_;
    if (onChange_) onChange_();
    const auto copy = listeners_;
    for (const auto& l : copy) {
        if (l.cb) l.cb();
    }
}

uint64_t DockModel::addChangeListener(std::function<void()> cb) {
    if (!cb) return 0;
    const uint64_t tok = nextListenerToken_++;
    listeners_.push_back(ChangeListener{ tok, std::move(cb) });
    return tok;
}

void DockModel::removeChangeListener(uint64_t token) {
    if (token == 0) return;
    listeners_.erase(
        std::remove_if(listeners_.begin(), listeners_.end(),
                       [token](const ChangeListener& l) { return l.token == token; }),
        listeners_.end());
}

const DockTab* DockModel::findTab(TabId id) const {
    auto it = state_.tabs.find(id.v);
    return it == state_.tabs.end() ? nullptr : &it->second;
}

const DockPane* DockModel::findPane(PaneId id) const {
    auto it = state_.panes.find(id.v);
    return it == state_.panes.end() ? nullptr : &it->second;
}

const DockSplit* DockModel::findSplit(SplitId id) const {
    auto it = state_.splits.find(id.v);
    return it == state_.splits.end() ? nullptr : &it->second;
}

PaneId DockModel::ownerPaneOf(TabId id) const {
    for (const auto& [pid, pane] : state_.panes) {
        if (std::find(pane.tabs.begin(), pane.tabs.end(), id) != pane.tabs.end()) {
            return PaneId{ pid };
        }
    }
    return {};
}

TabId DockModel::findContentTab(std::wstring_view kind, std::wstring_view contentId) const {
    for (const auto& [tid, tab] : state_.tabs) {
        if (tab.kind == kind && tab.contentId == contentId) return TabId{ tid };
    }
    return {};
}

void DockModel::collectDockedPanes(DockNodeRef ref, std::vector<PaneId>& out) const {
    if (ref.id == 0) return;
    if (!ref.isSplit) {
        if (state_.panes.count(ref.id)) out.push_back(PaneId{ ref.id });
        return;
    }
    auto it = state_.splits.find(ref.id);
    if (it == state_.splits.end()) return;
    for (const auto& ch : it->second.children) collectDockedPanes(ch, out);
}

size_t DockModel::dockedPaneCount() const {
    std::vector<PaneId> list;
    collectDockedPanes(state_.root, list);
    return list.size();
}

std::vector<PaneId> DockModel::dockedPanesOrdered() const {
    std::vector<PaneId> list;
    collectDockedPanes(state_.root, list);
    return list;
}

std::vector<TabId> DockModel::allTabsOrdered() const {
    std::vector<TabId> ids;
    ids.reserve(state_.tabs.size());
    for (const auto& [tid, _] : state_.tabs) ids.push_back(TabId{ tid });
    std::sort(ids.begin(), ids.end(), [](TabId a, TabId b) { return a.v < b.v; });
    return ids;
}

PaneId DockModel::ensureFirstDockedPane() {
    std::vector<PaneId> docked;
    collectDockedPanes(state_.root, docked);
    if (!docked.empty()) {
        if (!state_.focusedPane.valid() || !state_.panes.count(state_.focusedPane.v)) {
            state_.focusedPane = docked.front();
        }
        return docked.front();
    }
    const PaneId pid = allocPaneId();
    DockPane p;
    p.id = pid;
    p.isFloat = false;
    state_.panes[pid.v] = std::move(p);
    state_.root = DockNodeRef{ false, pid.v };
    state_.focusedPane = pid;
    return pid;
}

TabId DockModel::openContent(std::wstring_view kind, std::wstring_view contentId, std::wstring_view title,
                             std::wstring_view iconName, bool closable, bool keepMounted, PaneId preferredPane,
                             bool revealIfOpened, Color iconColor, Color bgTint) {
    if (!contentId.empty()) {
        const TabId existing = findContentTab(kind, contentId);
        if (existing.valid()) {
            if (revealIfOpened) activateTab(existing);
            return existing;
        }
    }

    PaneId target = preferredPane;
    if (!target.valid() || !state_.panes.count(target.v) || state_.panes[target.v].isFloat) {
        if (state_.focusedPane.valid() && state_.panes.count(state_.focusedPane.v) &&
            !state_.panes[state_.focusedPane.v].isFloat) {
            target = state_.focusedPane;
        } else {
            target = ensureFirstDockedPane();
        }
    }

    DockTab tab;
    tab.id = allocTabId();
    tab.kind.assign(kind);
    tab.contentId.assign(contentId);
    tab.title.assign(title);
    tab.iconName.assign(iconName);
    tab.iconColor = iconColor;
    tab.bgTint = bgTint;
    tab.closable = closable;
    tab.keepMounted = keepMounted;

    const TabId id = tab.id;
    state_.tabs[id.v] = std::move(tab);
    DockPane& pane = state_.panes[target.v];
    pane.tabs.push_back(id);
    pane.activeTab = id;
    state_.focusedPane = target;

    pushHistory();
    notifyChanged();
    return id;
}

TabId DockModel::replaceTab(TabId oldTabId, std::wstring_view kind, std::wstring_view contentId,
                            std::wstring_view title, std::wstring_view iconName, Color iconColor,
                            bool closable, bool keepMounted) {
    const PaneId owner = ownerPaneOf(oldTabId);
    if (!owner.valid()) {
        return openContent(kind, contentId, title, iconName, closable, keepMounted, {}, true, iconColor);
    }

    // 若目标 contentId 已存在且不是 oldTabId 本身：关闭 oldTabId 并激活已有标签
    if (!contentId.empty()) {
        const TabId existing = findContentTab(kind, contentId);
        if (existing.valid() && existing != oldTabId) {
            removeTabFromOwner(oldTabId, true);
            state_.tabs.erase(oldTabId.v);
            const PaneId existOwner = ownerPaneOf(existing);
            if (existOwner.valid()) {
                state_.panes[existOwner.v].activeTab = existing;
                state_.focusedPane = existOwner;
            }
            pushHistory();
            notifyChanged();
            return existing;
        }
    }

    DockPane& pane = state_.panes[owner.v];
    auto it = std::find(pane.tabs.begin(), pane.tabs.end(), oldTabId);
    if (it == pane.tabs.end()) {
        return openContent(kind, contentId, title, iconName, closable, keepMounted, owner, true, iconColor);
    }

    DockTab tab;
    tab.id = allocTabId();
    tab.kind.assign(kind);
    tab.contentId.assign(contentId);
    tab.title.assign(title);
    tab.iconName.assign(iconName);
    tab.iconColor = iconColor;
    tab.closable = closable;
    tab.keepMounted = keepMounted;

    const TabId newId = tab.id;
    *it = newId;
    pane.activeTab = newId;
    state_.focusedPane = owner;
    state_.tabs.erase(oldTabId.v);
    state_.tabs[newId.v] = std::move(tab);

    pushHistory();
    notifyChanged();
    return newId;
}

TabId DockModel::splitPaneWithNewTab(PaneId targetPane, Orientation orientation, std::wstring_view kind,
                                     std::wstring_view contentId, std::wstring_view title,
                                     std::wstring_view iconName, Color iconColor, bool closable,
                                     bool keepMounted, bool placeSecond) {
    if (!canSplitMore()) return {};
    if (!targetPane.valid() || !state_.panes.count(targetPane.v) || state_.panes[targetPane.v].isFloat) {
        targetPane = ensureFirstDockedPane();
    }

    DockTab tab;
    tab.id = allocTabId();
    tab.kind.assign(kind);
    tab.contentId.assign(contentId);
    tab.title.assign(title);
    tab.iconName.assign(iconName);
    tab.iconColor = iconColor;
    tab.closable = closable;
    tab.keepMounted = keepMounted;
    const TabId newTabId = tab.id;
    state_.tabs[newTabId.v] = std::move(tab);

    const PaneId newPaneId = allocPaneId();
    DockPane newPane;
    newPane.id = newPaneId;
    newPane.isFloat = false;
    newPane.tabs.push_back(newTabId);
    newPane.activeTab = newTabId;
    state_.panes[newPaneId.v] = std::move(newPane);

    const SplitId sid = allocSplitId();
    DockSplit sp;
    sp.id = sid;
    sp.orientation = orientation;
    const DockNodeRef existingRef{ false, targetPane.v };
    const DockNodeRef newRef{ false, newPaneId.v };
    sp.children = placeSecond ? std::vector<DockNodeRef>{ existingRef, newRef }
                              : std::vector<DockNodeRef>{ newRef, existingRef };
    sp.weights = { 0.5f, 0.5f };

    replaceNodeRef(existingRef, DockNodeRef{ true, sid.v });
    state_.splits[sid.v] = std::move(sp);
    normalizeTree();
    state_.focusedPane = newPaneId;

    pushHistory();
    notifyChanged();
    return newTabId;
}

bool DockModel::updateTabMeta(TabId tabId, std::wstring_view title, std::wstring_view iconName,
                              Color iconColor, bool updateIcon) {
    auto it = state_.tabs.find(tabId.v);
    if (it == state_.tabs.end()) return false;
    bool changed = false;
    if (!title.empty() && it->second.title != title) {
        it->second.title.assign(title);
        changed = true;
    }
    if (updateIcon) {
        if (it->second.iconName != iconName) {
            it->second.iconName.assign(iconName);
            changed = true;
        }
        if (it->second.iconColor != iconColor) {
            it->second.iconColor = iconColor;
            changed = true;
        }
    }
    if (changed) notifyChanged();
    return changed;
}

bool DockModel::setTabTitleColor(TabId tabId, Color titleColor) {
    auto it = state_.tabs.find(tabId.v);
    if (it == state_.tabs.end() || it->second.titleColor == titleColor) return false;
    it->second.titleColor = titleColor;
    notifyChanged();
    return true;
}

bool DockModel::setTabDirty(TabId tabId, bool dirty) {
    auto it = state_.tabs.find(tabId.v);
    if (it == state_.tabs.end() || it->second.dirty == dirty) return false;
    it->second.dirty = dirty;
    notifyChanged();
    return true;
}

bool DockModel::setTabBgTint(TabId tabId, Color bgTint) {
    auto it = state_.tabs.find(tabId.v);
    if (it == state_.tabs.end() || it->second.bgTint == bgTint) return false;
    it->second.bgTint = bgTint;
    notifyChanged();
    return true;
}

bool DockModel::setTabTooltip(TabId tabId, std::wstring_view tooltip) {
    auto it = state_.tabs.find(tabId.v);
    if (it == state_.tabs.end() || it->second.tooltip == tooltip) return false;
    it->second.tooltip.assign(tooltip);
    notifyChanged();
    return true;
}

bool DockModel::setTabClosable(TabId tabId, bool closable) {
    auto it = state_.tabs.find(tabId.v);
    if (it == state_.tabs.end() || it->second.closable == closable) return false;
    it->second.closable = closable;
    notifyChanged();
    return true;
}

bool DockModel::setTabPinned(TabId tabId, bool pinned) {
    auto it = state_.tabs.find(tabId.v);
    if (it == state_.tabs.end() || it->second.pinned == pinned) return false;
    const PaneId owner = ownerPaneOf(tabId);
    it->second.pinned = pinned;
    if (owner.valid()) {
        // 维持固定标签聚拢在窗格最左侧、非固定标签紧随其后的分区顺序
        DockPane& pane = state_.panes[owner.v];
        auto posIt = std::find(pane.tabs.begin(), pane.tabs.end(), tabId);
        if (posIt != pane.tabs.end()) {
            pane.tabs.erase(posIt);
            size_t pinEnd = 0;
            while (pinEnd < pane.tabs.size()) {
                const DockTab* t = findTab(pane.tabs[pinEnd]);
                if (!t || !t->pinned) break;
                ++pinEnd;
            }
            pane.tabs.insert(pane.tabs.begin() + static_cast<ptrdiff_t>(pinEnd), tabId);
        }
    }
    pushHistory();
    notifyChanged();
    return true;
}

bool DockModel::activateTab(TabId tabId) {
    const PaneId owner = ownerPaneOf(tabId);
    if (!owner.valid()) return false;
    DockPane& pane = state_.panes[owner.v];
    const bool alreadyActive = (pane.activeTab == tabId && state_.focusedPane == owner);
    if (alreadyActive && (!pane.isFloat || (!state_.floats.empty() && state_.floats.back() == owner))) {
        return false;
    }
    pane.activeTab = tabId;
    state_.focusedPane = owner;
    if (pane.isFloat) {
        auto it = std::find(state_.floats.begin(), state_.floats.end(), owner);
        if (it != state_.floats.end()) {
            state_.floats.erase(it);
            state_.floats.push_back(owner);
        }
    }
    notifyChanged();
    return true;
}

bool DockModel::focusPane(PaneId paneId) {
    auto it = state_.panes.find(paneId.v);
    if (it == state_.panes.end()) return false;
    if (state_.focusedPane == paneId) return false;
    state_.focusedPane = paneId;
    if (it->second.isFloat) {
        auto fit = std::find(state_.floats.begin(), state_.floats.end(), paneId);
        if (fit != state_.floats.end()) {
            state_.floats.erase(fit);
            state_.floats.push_back(paneId);
        }
    }
    notifyChanged();
    return true;
}

void DockModel::replaceNodeRef(DockNodeRef oldRef, DockNodeRef newRef) {
    if (state_.root.isSplit == oldRef.isSplit && state_.root.id == oldRef.id) {
        state_.root = newRef;
        return;
    }
    for (auto& [_, sp] : state_.splits) {
        for (auto& ch : sp.children) {
            if (ch.isSplit == oldRef.isSplit && ch.id == oldRef.id) {
                ch = newRef;
                return;
            }
        }
    }
}

void DockModel::removePaneFromTree(PaneId paneId) {
    auto pit = state_.panes.find(paneId.v);
    if (pit == state_.panes.end()) return;
    if (pit->second.isFloat) {
        state_.floats.erase(std::remove(state_.floats.begin(), state_.floats.end(), paneId), state_.floats.end());
        state_.panes.erase(pit);
        if (state_.focusedPane == paneId) {
            state_.focusedPane = ensureFirstDockedPane();
        }
        return;
    }

    // 停靠根本身就是该唯一窗格：保留空根格不销毁
    if (!state_.root.isSplit && state_.root.id == paneId.v) return;

    for (auto& [sid, sp] : state_.splits) {
        for (size_t i = 0; i < sp.children.size(); ++i) {
            if (!sp.children[i].isSplit && sp.children[i].id == paneId.v) {
                sp.children.erase(sp.children.begin() + static_cast<ptrdiff_t>(i));
                sp.weights.erase(sp.weights.begin() + static_cast<ptrdiff_t>(i));
                float sum = 0.f;
                for (float w : sp.weights) sum += w;
                if (sum > 1e-4f) {
                    for (float& w : sp.weights) w /= sum;
                }
                state_.panes.erase(pit);
                normalizeTree();
                if (state_.focusedPane == paneId) ensureFirstDockedPane();
                return;
            }
        }
    }
}

void DockModel::normalizeTree() {
    bool changed = true;
    while (changed) {
        changed = false;
        std::vector<uint64_t> splitIds;
        splitIds.reserve(state_.splits.size());
        for (const auto& [sid, _] : state_.splits) splitIds.push_back(sid);

        for (uint64_t sid : splitIds) {
            auto it = state_.splits.find(sid);
            if (it == state_.splits.end()) continue;
            DockSplit& sp = it->second;
            if (sp.children.empty()) {
                state_.splits.erase(it);
                changed = true;
                break;
            }
            if (sp.children.size() == 1) {
                const DockNodeRef only = sp.children[0];
                replaceNodeRef(DockNodeRef{ true, sid }, only);
                state_.splits.erase(it);
                changed = true;
                break;
            }
            // 同向嵌套 Split 扁平化合并
            for (size_t i = 0; i < sp.children.size(); ++i) {
                if (!sp.children[i].isSplit) continue;
                auto cit = state_.splits.find(sp.children[i].id);
                if (cit == state_.splits.end()) continue;
                if (cit->second.orientation == sp.orientation) {
                    const float parentW = sp.weights[i];
                    auto subChildren = cit->second.children;
                    auto subWeights = cit->second.weights;
                    const uint64_t subId = cit->first;
                    sp.children.erase(sp.children.begin() + static_cast<ptrdiff_t>(i));
                    sp.weights.erase(sp.weights.begin() + static_cast<ptrdiff_t>(i));
                    for (size_t k = 0; k < subChildren.size(); ++k) {
                        sp.children.insert(sp.children.begin() + static_cast<ptrdiff_t>(i + k), subChildren[k]);
                        sp.weights.insert(sp.weights.begin() + static_cast<ptrdiff_t>(i + k),
                                          subWeights[k] * parentW);
                    }
                    state_.splits.erase(subId);
                    changed = true;
                    break;
                }
            }
            if (changed) break;
        }
    }
}

void DockModel::removeTabFromOwner(TabId tabId, bool collapseEmptyPane) {
    const PaneId owner = ownerPaneOf(tabId);
    if (!owner.valid()) return;
    DockPane& pane = state_.panes[owner.v];
    auto it = std::find(pane.tabs.begin(), pane.tabs.end(), tabId);
    if (it == pane.tabs.end()) return;
    const size_t idx = static_cast<size_t>(it - pane.tabs.begin());
    pane.tabs.erase(it);
    if (pane.activeTab == tabId) {
        if (pane.tabs.empty()) {
            pane.activeTab = {};
        } else {
            pane.activeTab = pane.tabs[std::min(idx, pane.tabs.size() - 1)];
        }
    }
    if (collapseEmptyPane && pane.tabs.empty()) {
        removePaneFromTree(owner);
    }
}

bool DockModel::closeTab(TabId tabId) {
    return !closeTabs(ownerPaneOf(tabId), std::span{ &tabId, 1u }).empty();
}

std::vector<DockTab> DockModel::closeTabs(PaneId paneId, std::span<const TabId> tabs, TabId activateAfter,
                                          bool includePinned) {
    auto paneIt = state_.panes.find(paneId.v);
    if (paneIt == state_.panes.end()) return {};
    DockPane& pane = paneIt->second;

    // 先取得快照，输入可能直接引用该窗格的标签数组。
    std::vector<DockTab> closed;
    for (TabId id : pane.tabs) {
        if (std::find(tabs.begin(), tabs.end(), id) == tabs.end()) continue;
        if (const DockTab* tab = findTab(id); tab && tab->closable && (includePinned || !tab->pinned)) {
            closed.push_back(*tab);
        }
    }
    if (closed.empty()) return closed;

    for (const DockTab& tab : closed) {
        removeTabFromOwner(tab.id, false);
        state_.tabs.erase(tab.id.v);
    }
    if (pane.tabs.empty()) {
        removePaneFromTree(paneId);
        ensureFirstDockedPane();
    } else if (std::find(pane.tabs.begin(), pane.tabs.end(), activateAfter) != pane.tabs.end()) {
        pane.activeTab = activateAfter;
        state_.focusedPane = paneId;
    }
    pushHistory();
    notifyChanged();
    return closed;
}

bool DockModel::closeOtherTabs(TabId keepTabId) {
    const PaneId owner = ownerPaneOf(keepTabId);
    if (!owner.valid()) return false;
    auto pit = state_.panes.find(owner.v);
    if (pit == state_.panes.end()) return false;

    std::vector<TabId> toClose;
    std::copy_if(pit->second.tabs.begin(), pit->second.tabs.end(), std::back_inserter(toClose),
                 [keepTabId](TabId id) { return id != keepTabId; });
    return !closeTabs(owner, toClose, keepTabId).empty();
}

bool DockModel::closeTabsToRight(TabId pivotTabId) {
    const PaneId owner = ownerPaneOf(pivotTabId);
    if (!owner.valid()) return false;
    auto pit = state_.panes.find(owner.v);
    if (pit == state_.panes.end()) return false;

    const auto& tabs = pit->second.tabs;
    auto it = std::find(tabs.begin(), tabs.end(), pivotTabId);
    if (it == tabs.end()) return false;

    return !closeTabs(owner, std::span{ std::next(it), tabs.end() }).empty();
}

bool DockModel::moveTab(TabId tabId, PaneId targetPane, int insertIndex) {
    if (!state_.tabs.count(tabId.v) || !state_.panes.count(targetPane.v)) return false;
    const PaneId srcPane = ownerPaneOf(tabId);
    if (!srcPane.valid()) return false;
    const bool tabPinned = state_.tabs[tabId.v].pinned;

    auto pinnedCountExcluding = [&](const DockPane& p, TabId exclude) -> int {
        int cnt = 0;
        for (TabId id : p.tabs) {
            if (id == exclude) continue;
            if (const DockTab* t = findTab(id); t && t->pinned) ++cnt;
        }
        return cnt;
    };

    if (srcPane == targetPane) {
        DockPane& pane = state_.panes[targetPane.v];
        auto it = std::find(pane.tabs.begin(), pane.tabs.end(), tabId);
        if (it == pane.tabs.end()) return false;
        const int oldIdx = static_cast<int>(it - pane.tabs.begin());
        const int otherPinned = pinnedCountExcluding(pane, tabId);
        const int minIdx = tabPinned ? 0 : otherPinned;
        const int maxIdx = tabPinned ? otherPinned : static_cast<int>(pane.tabs.size()) - 1;
        int dest = (insertIndex < 0) ? maxIdx : std::clamp(insertIndex, minIdx, std::max(minIdx, maxIdx));
        if (oldIdx == dest) {
            return activateTab(tabId);
        }
        pane.tabs.erase(it);
        pane.tabs.insert(pane.tabs.begin() + dest, tabId);
        pane.activeTab = tabId;
        state_.focusedPane = targetPane;
        pushHistory();
        notifyChanged();
        return true;
    }

    removeTabFromOwner(tabId, true);
    if (!state_.panes.count(targetPane.v)) targetPane = ensureFirstDockedPane();
    DockPane& dst = state_.panes[targetPane.v];
    const int dstPinned = pinnedCountExcluding(dst, {});
    const int minIdx = tabPinned ? 0 : dstPinned;
    const int maxIdx = tabPinned ? dstPinned : static_cast<int>(dst.tabs.size());
    int dest = (insertIndex < 0) ? maxIdx : std::clamp(insertIndex, minIdx, std::max(minIdx, maxIdx));
    dst.tabs.insert(dst.tabs.begin() + dest, tabId);
    dst.activeTab = tabId;
    state_.focusedPane = targetPane;
    pushHistory();
    notifyChanged();
    return true;
}

bool DockModel::canSplitWithTab(PaneId targetPane, TabId tabId) const {
    auto tit = state_.tabs.find(tabId.v);
    auto pit = state_.panes.find(targetPane.v);
    if (tit == state_.tabs.end() || pit == state_.panes.end() || pit->second.isFloat || pit->second.tabs.empty()) {
        return false;
    }
    const PaneId srcPane = ownerPaneOf(tabId);
    if (srcPane == targetPane && pit->second.tabs.size() <= 1) return false;
    // 若源窗格是仅含该唯一标签的停靠窗格，移出后源窗格折叠、目标窗格分裂，停靠窗格总数净增为 0
    if (srcPane.valid() && srcPane != targetPane) {
        auto sit = state_.panes.find(srcPane.v);
        if (sit != state_.panes.end() && !sit->second.isFloat && sit->second.tabs.size() == 1) {
            return true;
        }
    }
    return canSplitMore();
}

PaneId DockModel::createSplitPane(PaneId targetPane, Orientation orientation, TabId firstTab, bool placeSecond) {
    removeTabFromOwner(firstTab, true);
    if (!state_.panes.count(targetPane.v)) targetPane = ensureFirstDockedPane();

    const PaneId newPaneId = allocPaneId();
    DockPane newPane;
    newPane.id = newPaneId;
    newPane.isFloat = false;
    newPane.tabs.push_back(firstTab);
    newPane.activeTab = firstTab;
    state_.panes[newPaneId.v] = std::move(newPane);

    const SplitId sid = allocSplitId();
    DockSplit sp;
    sp.id = sid;
    sp.orientation = orientation;
    const DockNodeRef existingRef{ false, targetPane.v };
    const DockNodeRef newRef{ false, newPaneId.v };
    sp.children = placeSecond ? std::vector<DockNodeRef>{ existingRef, newRef }
                              : std::vector<DockNodeRef>{ newRef, existingRef };
    sp.weights = { 0.5f, 0.5f };

    replaceNodeRef(existingRef, DockNodeRef{ true, sid.v });
    state_.splits[sid.v] = std::move(sp);
    normalizeTree();
    return newPaneId;
}

bool DockModel::splitPaneWithTab(PaneId targetPane, Orientation orientation, TabId tabId, bool placeSecond) {
    if (!canSplitWithTab(targetPane, tabId)) return false;
    state_.focusedPane = createSplitPane(targetPane, orientation, tabId, placeSecond);
    pushHistory();
    notifyChanged();
    return true;
}

bool DockModel::floatTab(TabId tabId, const Rect& floatRect) {
    if (!state_.tabs.count(tabId.v)) return false;
    const PaneId src = ownerPaneOf(tabId);
    if (src.valid() && state_.panes[src.v].isFloat && state_.panes[src.v].tabs.size() == 1) {
        return moveFloatPane(src, floatRect, true);
    }
    removeTabFromOwner(tabId, true);
    const PaneId fid = allocPaneId();
    DockPane fp;
    fp.id = fid;
    fp.isFloat = true;
    fp.floatRect = floatRect;
    fp.tabs.push_back(tabId);
    fp.activeTab = tabId;
    state_.panes[fid.v] = std::move(fp);
    state_.floats.push_back(fid);
    state_.focusedPane = fid;
    ensureFirstDockedPane();
    pushHistory();
    notifyChanged();
    return true;
}

bool DockModel::dropTabOnZone(TabId tabId, PaneId targetPane, DropZone zone, const Rect& floatRect) {
    switch (zone) {
        case DropZone::Center: return moveTab(tabId, targetPane, -1);
        case DropZone::Left: return splitPaneWithTab(targetPane, Orientation::Horizontal, tabId, false);
        case DropZone::Right: return splitPaneWithTab(targetPane, Orientation::Horizontal, tabId, true);
        case DropZone::Top: return splitPaneWithTab(targetPane, Orientation::Vertical, tabId, false);
        case DropZone::Bottom: return splitPaneWithTab(targetPane, Orientation::Vertical, tabId, true);
        case DropZone::Float: return floatTab(tabId, floatRect);
        case DropZone::None:
        default: return false;
    }
}

bool DockModel::dockFloatPane(PaneId floatPaneId, PaneId targetPane, DropZone zone) {
    auto it = state_.panes.find(floatPaneId.v);
    if (it == state_.panes.end() || !it->second.isFloat || it->second.tabs.empty()) return false;
    const std::vector<TabId> tabsToMove = it->second.tabs;
    const TabId origActive = it->second.activeTab.valid() ? it->second.activeTab : tabsToMove.front();
    if (!targetPane.valid() || !state_.panes.count(targetPane.v) || state_.panes[targetPane.v].isFloat) {
        targetPane = ensureFirstDockedPane();
    }
    if (zone == DropZone::Float || zone == DropZone::None) zone = DropZone::Center;
    if (tabsToMove.size() == 1) {
        return dropTabOnZone(tabsToMove.front(), targetPane, zone);
    }

    // 多标签浮窗整体停靠：以单步原子事务迁移所有标签并保持原激活项，仅生成 1 条撤销记录
    const TabId firstTab = tabsToMove.front();
    if (zone != DropZone::Center && !canSplitWithTab(targetPane, firstTab)) {
        zone = DropZone::Center;
    }
    PaneId destPane = targetPane;
    if (zone == DropZone::Center) {
        removeTabFromOwner(firstTab, true);
        if (!state_.panes.count(destPane.v)) destPane = ensureFirstDockedPane();
        state_.panes[destPane.v].tabs.push_back(firstTab);
    } else {
        const Orientation ori = (zone == DropZone::Left || zone == DropZone::Right)
                                    ? Orientation::Horizontal
                                    : Orientation::Vertical;
        const bool placeSecond = (zone == DropZone::Right || zone == DropZone::Bottom);
        destPane = createSplitPane(targetPane, ori, firstTab, placeSecond);
    }
    for (size_t i = 1; i < tabsToMove.size(); ++i) {
        removeTabFromOwner(tabsToMove[i], true);
        state_.panes[destPane.v].tabs.push_back(tabsToMove[i]);
    }
    state_.panes[destPane.v].activeTab = origActive;
    state_.focusedPane = destPane;
    pushHistory();
    notifyChanged();
    return true;
}

bool DockModel::moveFloatPane(PaneId floatPaneId, const Rect& rect, bool recordHistory) {
    auto it = state_.panes.find(floatPaneId.v);
    if (it == state_.panes.end() || !it->second.isFloat) return false;
    it->second.floatRect = rect;
    auto fit = std::find(state_.floats.begin(), state_.floats.end(), floatPaneId);
    if (fit != state_.floats.end() && (fit + 1) != state_.floats.end()) {
        state_.floats.erase(fit);
        state_.floats.push_back(floatPaneId);
    }
    state_.focusedPane = floatPaneId;
    if (recordHistory) pushHistory();
    notifyChanged();
    return true;
}

bool DockModel::bringFloatToFront(PaneId floatPaneId) {
    auto fit = std::find(state_.floats.begin(), state_.floats.end(), floatPaneId);
    if (fit == state_.floats.end()) return false;
    if ((fit + 1) == state_.floats.end() && state_.focusedPane == floatPaneId) return false;
    state_.floats.erase(fit);
    state_.floats.push_back(floatPaneId);
    state_.focusedPane = floatPaneId;
    notifyChanged();
    return true;
}

bool DockModel::setSplitChildWeight(SplitId splitId, size_t childIndex, float targetWeight, bool recordHistory) {
    auto it = state_.splits.find(splitId.v);
    if (it == state_.splits.end()) return false;
    DockSplit& sp = it->second;
    if (childIndex + 1 >= sp.weights.size()) return false;
    const float pairSum = sp.weights[childIndex] + sp.weights[childIndex + 1];
    const float minW = pairSum * std::clamp(minPaneFraction_, 0.05f, 0.45f);
    const float nextA = std::clamp(targetWeight, minW, pairSum - minW);
    const float nextB = pairSum - nextA;
    if (std::fabs(nextA - sp.weights[childIndex]) < 1e-4f) return false;
    sp.weights[childIndex] = nextA;
    sp.weights[childIndex + 1] = nextB;
    if (recordHistory) pushHistory();
    notifyChanged();
    return true;
}

bool DockModel::resizeSplit(SplitId splitId, size_t childIndex, float deltaWeight, bool recordHistory) {
    auto it = state_.splits.find(splitId.v);
    if (it == state_.splits.end() || childIndex + 1 >= it->second.weights.size()) return false;
    return setSplitChildWeight(splitId, childIndex, it->second.weights[childIndex] + deltaWeight, recordHistory);
}

void DockModel::commitResizeSnapshot() {
    pushHistory();
}

bool DockModel::undo() {
    if (!canUndo()) return false;
    --historyCursor_;
    state_ = history_[historyCursor_];
    notifyChanged();
    return true;
}

bool DockModel::redo() {
    if (!canRedo()) return false;
    ++historyCursor_;
    state_ = history_[historyCursor_];
    notifyChanged();
    return true;
}

void DockModel::layoutRecursive(DockNodeRef ref, const Rect& box, float handleThickness, LayoutGeometry& out) const {
    if (ref.id == 0 || box.w <= 0.f || box.h <= 0.f) return;
    if (!ref.isSplit) {
        if (state_.panes.count(ref.id)) {
            out.dockedPanes.push_back(PaneLayout{ PaneId{ ref.id }, box, false });
        }
        return;
    }
    auto it = state_.splits.find(ref.id);
    if (it == state_.splits.end() || it->second.children.empty()) return;
    const DockSplit& sp = it->second;
    const size_t n = sp.children.size();
    const float totalHandles = handleThickness * static_cast<float>(n > 1 ? n - 1 : 0);
    const bool horiz = (sp.orientation == Orientation::Horizontal);
    const float avail = std::max(0.f, (horiz ? box.w : box.h) - totalHandles);
    float wSum = 0.f;
    for (float w : sp.weights) wSum += w;
    if (wSum <= 1e-4f) wSum = static_cast<float>(n);

    float cursor = horiz ? box.x : box.y;
    for (size_t i = 0; i < n; ++i) {
        const float frac = (i < sp.weights.size() ? sp.weights[i] : 1.f) / wSum;
        const float span = (i + 1 == n) ? std::max(0.f, (horiz ? box.right() : box.bottom()) - cursor)
                                        : std::round(avail * frac);
        const Rect childBox = horiz ? Rect{ cursor, box.y, span, box.h } : Rect{ box.x, cursor, box.w, span };
        layoutRecursive(sp.children[i], childBox, handleThickness, out);
        cursor += span;
        if (i + 1 < n) {
            const Rect hRect =
                horiz ? Rect{ cursor, box.y, handleThickness, box.h } : Rect{ box.x, cursor, box.w, handleThickness };
            out.handles.push_back(SplitHandleLayout{ sp.id, i, sp.orientation, hRect, avail });
            cursor += handleThickness;
        }
    }
}

LayoutGeometry DockModel::computeLayout(const Rect& viewport, float handleThickness) const {
    LayoutGeometry geom;
    layoutRecursive(state_.root, viewport, handleThickness, geom);
    return geom;
}

DropZone DockModel::hitDropZone(const Rect& r, Point pos, bool allowSplit, bool horizontalOnly) {
    if (!r.contains(pos) || r.w <= 1.f || r.h <= 1.f) return DropZone::None;
    if (!allowSplit) return DropZone::Center;
    const float fx = (pos.x - r.x) / r.w;
    const float fy = (pos.y - r.y) / r.h;
    const float edge = horizontalOnly ? 0.30f : 0.27f;
    if (fx < edge) return DropZone::Left;
    if (fx > 1.f - edge) return DropZone::Right;
    if (!horizontalOnly) {
        if (fy < edge) return DropZone::Top;
        if (fy > 1.f - edge) return DropZone::Bottom;
    }
    return DropZone::Center;
}

Rect DockModel::previewRectForZone(const Rect& r, DropZone zone) {
    const float inset = 6.f;
    Rect inner{ r.x + inset, r.y + inset, std::max(0.f, r.w - inset * 2.f), std::max(0.f, r.h - inset * 2.f) };
    switch (zone) {
        case DropZone::Left: return Rect{ inner.x, inner.y, inner.w * 0.5f, inner.h };
        case DropZone::Right: return Rect{ inner.x + inner.w * 0.5f, inner.y, inner.w * 0.5f, inner.h };
        case DropZone::Top: return Rect{ inner.x, inner.y, inner.w, inner.h * 0.5f };
        case DropZone::Bottom: return Rect{ inner.x, inner.y + inner.h * 0.5f, inner.w, inner.h * 0.5f };
        case DropZone::Center: return inner;
        default: return {};
    }
}

Rect DockModel::clampFloatRect(const Rect& rect, const Rect& viewport, float minW, float minH) {
    Rect out = rect;
    out.w = std::clamp(out.w, minW, std::max(minW, viewport.w - 16.f));
    out.h = std::clamp(out.h, minH, std::max(minH, viewport.h - 16.f));
    out.x = std::clamp(out.x, viewport.x + 8.f, std::max(viewport.x + 8.f, viewport.right() - out.w - 8.f));
    out.y = std::clamp(out.y, viewport.y + 8.f, std::max(viewport.y + 8.f, viewport.bottom() - out.h - 8.f));
    return out;
}

}  // namespace el::dock
