// el_dock 布局树 JSON 序列化与反序列化实现（复用 el_support JSON，零平台头）。
#include "el/dock/model.h"
#include "dock_internal.h"

#include "json.h"
#include "utf.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>

namespace el::dock {
namespace {

void appendJsonStr(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void appendWideJsonStr(std::string& out, std::wstring_view ws) {
    appendJsonStr(out, el::detail::wideToUtf8(ws));
}

void serializeNode(const DockState& st, DockNodeRef ref, std::string& out) {
    if (ref.id == 0) {
        out += "null";
        return;
    }
    if (!ref.isSplit) {
        auto pit = st.panes.find(ref.id);
        if (pit == st.panes.end()) {
            out += "null";
            return;
        }
        const DockPane& pane = pit->second;
        out += "{\"type\":\"pane\",\"id\":";
        out += std::to_string(pane.id.v);
        out += ",\"activeTab\":";
        out += std::to_string(pane.activeTab.v);
        out += ",\"tabs\":[";
        for (size_t i = 0; i < pane.tabs.size(); ++i) {
            if (i > 0) out.push_back(',');
            out += std::to_string(pane.tabs[i].v);
        }
        out += "]}";
        return;
    }
    auto sit = st.splits.find(ref.id);
    if (sit == st.splits.end()) {
        out += "null";
        return;
    }
    const DockSplit& sp = sit->second;
    out += "{\"type\":\"split\",\"id\":";
    out += std::to_string(sp.id.v);
    out += ",\"orient\":\"";
    out += (sp.orientation == Orientation::Horizontal ? "h" : "v");
    out += "\",\"weights\":[";
    for (size_t i = 0; i < sp.weights.size(); ++i) {
        if (i > 0) out.push_back(',');
        char num[32];
        std::snprintf(num, sizeof(num), "%.5f", sp.weights[i]);
        out += num;
    }
    out += "],\"children\":[";
    for (size_t i = 0; i < sp.children.size(); ++i) {
        if (i > 0) out.push_back(',');
        serializeNode(st, sp.children[i], out);
    }
    out += "]}";
}

bool deserializeNode(const el::detail::JsonValue& v, DockState& st, uint64_t& maxId, DockNodeRef& outRef) {
    const auto* obj = v.asObject();
    if (!obj) return false;
    const auto* typeV = v.field("type");
    const std::string* typeS = typeV ? typeV->asString() : nullptr;
    if (!typeS) return false;

    const auto* idV = v.field("id");
    uint64_t id = idV ? static_cast<uint64_t>(idV->asNumber(0.0)) : 0;
    if (id == 0) return false;
    maxId = std::max(maxId, id);

    if (*typeS == "pane") {
        DockPane pane;
        pane.id = PaneId{ id };
        pane.isFloat = false;
        if (const auto* at = v.field("activeTab")) pane.activeTab = TabId{ static_cast<uint64_t>(at->asNumber(0.0)) };
        if (const auto* tabsV = v.field("tabs")) {
            if (const auto* arr = tabsV->asArray()) {
                for (const auto& item : *arr) {
                    const uint64_t tid = static_cast<uint64_t>(item.asNumber(0.0));
                    if (tid != 0 && st.tabs.count(tid)) pane.tabs.push_back(TabId{ tid });
                }
            }
        }
        if (pane.activeTab.v != 0 &&
            std::find(pane.tabs.begin(), pane.tabs.end(), pane.activeTab) == pane.tabs.end()) {
            pane.activeTab = pane.tabs.empty() ? TabId{} : pane.tabs.front();
        }
        st.panes[id] = std::move(pane);
        outRef = DockNodeRef{ false, id };
        return true;
    }

    if (*typeS == "split") {
        DockSplit sp;
        sp.id = SplitId{ id };
        if (const auto* o = v.field("orient")) {
            sp.orientation = (o->asString() && *o->asString() == "v") ? Orientation::Vertical : Orientation::Horizontal;
        }
        if (const auto* chV = v.field("children")) {
            if (const auto* arr = chV->asArray()) {
                for (const auto& ch : *arr) {
                    DockNodeRef childRef{};
                    if (deserializeNode(ch, st, maxId, childRef)) sp.children.push_back(childRef);
                }
            }
        }
        if (const auto* wV = v.field("weights")) {
            if (const auto* arr = wV->asArray()) {
                for (const auto& w : *arr) sp.weights.push_back(static_cast<float>(w.asNumber(1.0)));
            }
        }
        while (sp.weights.size() < sp.children.size()) sp.weights.push_back(1.0f);
        if (sp.weights.size() > sp.children.size()) sp.weights.resize(sp.children.size());
        if (sp.children.empty()) return false;
        st.splits[id] = std::move(sp);
        outRef = DockNodeRef{ true, id };
        return true;
    }
    return false;
}

}  // namespace

std::string DockModel::saveToJson() const {
    std::string out;
    out.reserve(1024);
    out += "{\"focusedPane\":";
    out += std::to_string(state_.focusedPane.v);
    out += ",\"tabs\":[";
    bool firstTab = true;
    for (const TabId tid : allTabsOrdered()) {
        const DockTab* t = findTab(tid);
        if (!t) continue;
        if (!firstTab) out.push_back(',');
        firstTab = false;
        out += "{\"id\":";
        out += std::to_string(t->id.v);
        out += ",\"kind\":";
        appendWideJsonStr(out, t->kind);
        out += ",\"contentId\":";
        appendWideJsonStr(out, t->contentId);
        out += ",\"title\":";
        appendWideJsonStr(out, t->title);
        out += ",\"iconName\":";
        appendWideJsonStr(out, t->iconName);
        out += ",\"iconColor\":";
        out += std::to_string(t->iconColor.argb);
        if (t->titleColor.argb != 0) {
            out += ",\"titleColor\":";
            out += std::to_string(t->titleColor.argb);
        }
        out += ",\"closable\":";
        out += (t->closable ? "true" : "false");
        if (t->pinned) {
            out += ",\"pinned\":true";
        }
        out += ",\"keepMounted\":";
        out += (t->keepMounted ? "true" : "false");
        out += ",\"allowDetachWindow\":";
        out += (t->allowDetachWindow ? "true" : "false");
        out.push_back('}');
    }
    out += "],\"root\":";
    serializeNode(state_, state_.root, out);
    out += ",\"floats\":[";
    bool firstFloat = true;
    for (const PaneId fpid : state_.floats) {
        const DockPane* fp = findPane(fpid);
        if (!fp) continue;
        if (!firstFloat) out.push_back(',');
        firstFloat = false;
        char rectBuf[128];
        std::snprintf(rectBuf, sizeof(rectBuf), "[%.2f,%.2f,%.2f,%.2f]",
                      fp->floatRect.x, fp->floatRect.y, fp->floatRect.w, fp->floatRect.h);
        out += "{\"id\":";
        out += std::to_string(fp->id.v);
        out += ",\"activeTab\":";
        out += std::to_string(fp->activeTab.v);
        out += ",\"rect\":";
        out += rectBuf;
        out += ",\"tabs\":[";
        for (size_t i = 0; i < fp->tabs.size(); ++i) {
            if (i > 0) out.push_back(',');
            out += std::to_string(fp->tabs[i].v);
        }
        out += "]}";
    }
    out += "]}";
    return out;
}

bool DockSerializer::load(const el::detail::JsonValue& root, DockModel& out) {
    if (!root.asObject()) return false;

    DockState next;
    uint64_t maxId = 0;

    if (const auto* tabsV = root.field("tabs")) {
        if (const auto* arr = tabsV->asArray()) {
            for (const auto& tv : *arr) {
                if (!tv.asObject()) continue;
                DockTab t;
                if (const auto* idV = tv.field("id")) t.id = TabId{ static_cast<uint64_t>(idV->asNumber(0.0)) };
                if (t.id.v == 0) continue;
                maxId = std::max(maxId, t.id.v);
                if (const auto* v = tv.field("kind"); v && v->asString()) t.kind = el::detail::utf8ToWide(*v->asString());
                if (const auto* v = tv.field("contentId"); v && v->asString()) t.contentId = el::detail::utf8ToWide(*v->asString());
                if (const auto* v = tv.field("title"); v && v->asString()) t.title = el::detail::utf8ToWide(*v->asString());
                if (const auto* v = tv.field("iconName"); v && v->asString()) t.iconName = el::detail::utf8ToWide(*v->asString());
                if (const auto* v = tv.field("iconColor")) t.iconColor = Color(static_cast<uint32_t>(v->asNumber(0.0)));
                if (const auto* v = tv.field("titleColor")) t.titleColor = Color(static_cast<uint32_t>(v->asNumber(0.0)));
                if (const auto* v = tv.field("closable")) t.closable = v->asBool(true);
                if (const auto* v = tv.field("pinned")) t.pinned = v->asBool(false);
                if (const auto* v = tv.field("keepMounted")) t.keepMounted = v->asBool(true);
                if (const auto* v = tv.field("allowDetachWindow")) t.allowDetachWindow = v->asBool(true);
                next.tabs[t.id.v] = std::move(t);
            }
        }
    }

    if (const auto* rootV = root.field("root")) {
        if (!deserializeNode(*rootV, next, maxId, next.root)) return false;
    } else {
        return false;
    }

    if (const auto* floatsV = root.field("floats")) {
        if (const auto* arr = floatsV->asArray()) {
            for (const auto& fv : *arr) {
                if (!fv.asObject()) continue;
                DockPane fp;
                fp.isFloat = true;
                if (const auto* idV = fv.field("id")) fp.id = PaneId{ static_cast<uint64_t>(idV->asNumber(0.0)) };
                if (fp.id.v == 0) continue;
                maxId = std::max(maxId, fp.id.v);
                if (const auto* rV = fv.field("rect"); rV && rV->asArray() && rV->asArray()->size() == 4) {
                    const auto& ra = *rV->asArray();
                    fp.floatRect = Rect{ static_cast<float>(ra[0].asNumber(60.0)),
                                         static_cast<float>(ra[1].asNumber(60.0)),
                                         static_cast<float>(ra[2].asNumber(420.0)),
                                         static_cast<float>(ra[3].asNumber(320.0)) };
                }
                if (const auto* at = fv.field("activeTab")) fp.activeTab = TabId{ static_cast<uint64_t>(at->asNumber(0.0)) };
                if (const auto* ts = fv.field("tabs"); ts && ts->asArray()) {
                    for (const auto& item : *ts->asArray()) {
                        const uint64_t tid = static_cast<uint64_t>(item.asNumber(0.0));
                        if (tid != 0 && next.tabs.count(tid)) fp.tabs.push_back(TabId{ tid });
                    }
                }
                if (!fp.tabs.empty()) {
                    if (fp.activeTab.v == 0) fp.activeTab = fp.tabs.front();
                    next.floats.push_back(fp.id);
                    next.panes[fp.id.v] = std::move(fp);
                }
            }
        }
    }

    if (const auto* fpV = root.field("focusedPane")) {
        next.focusedPane = PaneId{ static_cast<uint64_t>(fpV->asNumber(0.0)) };
    }
    out.state_ = std::move(next);
    out.nextId_ = std::max(out.nextId_, maxId + 1);
    out.normalizeTree();
    out.ensureFirstDockedPane();
    out.history_.clear();
    out.history_.push_back(out.state_);
    out.historyCursor_ = 0;
    out.notifyChanged();
    return true;
}

bool DockModel::loadFromJson(std::string_view json) {
    el::detail::JsonValue root;
    std::string err;
    if (!el::detail::parseJson(std::string(json), &root, &err)) return false;
    return DockSerializer::load(root, *this);
}

}  // namespace el::dock
