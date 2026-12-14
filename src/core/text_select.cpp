// 全局文本选择层（05 §6）：按住 Alt 拖选可选中任意 Text 文本，Ctrl+C 复制。
// 核心只管节点顺序、坐标与复制拼接；字符索引、显示串与高亮矩形由组件层通过 TextSpanHost 提供。
#include "composer_impl.h"
#include "runtime.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace el::detail {

// 按绘制顺序收集文本节点：根树前序，之后是覆盖层（与覆盖层的绘制顺序一致）
std::vector<Node*> View::textNodes() {
    std::vector<Node*> out;
    if (textSpanHost().hitIndex == nullptr) return out;   // 组件层没注册：选择层整体不工作
    std::function<void(Node&)> walk = [&out, &walk](Node& n) {
        if (!n.visible() || n.inert() || n.overlayAnchorHidden()) return;
        if (n.kind == ComponentKind::Text && n.visual) out.push_back(&n);
        for (auto& child : n.children) walk(*child);
    };
    walk(root_);
    for (auto& overlay : overlays_) walk(*overlay);
    return out;
}

bool View::textSpanAt(Point p, int* span, int* index) const {
    const TextSpanHost& host = textSpanHost();
    if (host.hitIndex == nullptr) return false;
    View* self = const_cast<View*>(this);
    std::vector<Node*> nodes = self->textNodes();
    // 后画的在上层：从末尾往前找第一个命中的
    for (int i = static_cast<int>(nodes.size()) - 1; i >= 0; --i) {
        int at = 0;
        if (!host.hitIndex(host.user, nodes[(size_t)i]->visual.get(), p, &at)) continue;
        *span = i;
        *index = at;
        return true;
    }
    return false;
}

// 免修饰键拖选：只有"默认可选"的文本（Text.selectable）才走这里，其它文本仍要 Alt
bool View::beginTextSelection(Point p, bool requireSelectable) {
    int span = 0, index = 0;
    if (!textSpanAt(p, &span, &index)) return false;
    if (requireSelectable) {
        const TextSpanHost& host = textSpanHost();
        if (host.selectable == nullptr) return false;
        std::vector<Node*> nodes = textNodes();
        if (!host.selectable(host.user, nodes[(size_t)span]->visual.get())) return false;
    }
    textSel_.fromSpan = textSel_.toSpan = span;
    textSel_.fromIndex = textSel_.toIndex = index;
    textSel_.active = true;
    selectingText_ = true;
    markPaintDirty();
    return true;
}

void View::extendTextSelection(Point p) {
    int span = 0, index = 0;
    // 拖到空白处不改选区：保留上一次位置，指针回到文本上继续扩选
    if (!textSpanAt(p, &span, &index)) return;
    if (span == textSel_.toSpan && index == textSel_.toIndex) return;
    textSel_.toSpan = span;
    textSel_.toIndex = index;
    markPaintDirty();
}

void View::clearTextSelection() {
    selectingText_ = false;
    if (!textSel_.active) return;
    textSel_ = TextSel{};
    markPaintDirty();
    markAllDirty();
}

bool View::normalizeTextSel(int spanCount, int* lo, int* hi, int* loIndex, int* hiIndex) const {
    if (!textSel_.active) return false;
    if (textSel_.fromSpan < 0 || textSel_.toSpan < 0) return false;
    if (textSel_.fromSpan >= spanCount || textSel_.toSpan >= spanCount) return false;
    const bool forward = textSel_.fromSpan < textSel_.toSpan ||
                         (textSel_.fromSpan == textSel_.toSpan && textSel_.fromIndex <= textSel_.toIndex);
    *lo = forward ? textSel_.fromSpan : textSel_.toSpan;
    *hi = forward ? textSel_.toSpan : textSel_.fromSpan;
    *loIndex = forward ? textSel_.fromIndex : textSel_.toIndex;
    *hiIndex = forward ? textSel_.toIndex : textSel_.fromIndex;
    return true;
}

// 复制内容：跨节点按文档顺序拼接，节点之间补换行（跨段复制才像"整段拿走"）
std::wstring View::textSelectionContent() const {
    const TextSpanHost& host = textSpanHost();
    if (host.textOf == nullptr) return {};
    View* self = const_cast<View*>(this);
    std::vector<Node*> nodes = self->textNodes();
    int lo = 0, hi = 0, loIndex = 0, hiIndex = 0;
    if (!normalizeTextSel(static_cast<int>(nodes.size()), &lo, &hi, &loIndex, &hiIndex)) return {};
    std::wstring out;
    for (int i = lo; i <= hi; ++i) {
        std::wstring text;
        if (!host.textOf(host.user, nodes[(size_t)i]->visual.get(), &text)) continue;
        const int size = static_cast<int>(text.size());
        const int from = (i == lo) ? std::clamp(loIndex, 0, size) : 0;
        const int to = (i == hi) ? std::clamp(hiIndex, 0, size) : size;
        if (to <= from) continue;
        if (!out.empty()) out.push_back(L'\n');
        out.append(text, static_cast<size_t>(from), static_cast<size_t>(to - from));
    }
    return out;
}

// 绘制前把选区落到节点上：先清掉上一帧的标记（树变了之后旧节点可能已不在选区里）
void View::applyTextSelection() {
    std::vector<Node*> nodes = textNodes();
    for (Node* n : nodes) {
        n->textSelFrom = -1;
        n->textSelTo = -1;
    }
    const TextSpanHost& host = textSpanHost();
    if (host.textOf == nullptr) return;
    int lo = 0, hi = 0, loIndex = 0, hiIndex = 0;
    if (!normalizeTextSel(static_cast<int>(nodes.size()), &lo, &hi, &loIndex, &hiIndex)) return;
    for (int i = lo; i <= hi; ++i) {
        Node* n = nodes[(size_t)i];
        std::wstring text;
        if (!host.textOf(host.user, n->visual.get(), &text)) continue;
        const int size = static_cast<int>(text.size());
        const int from = (i == lo) ? std::clamp(loIndex, 0, size) : 0;
        const int to = (i == hi) ? std::clamp(hiIndex, 0, size) : size;
        if (to <= from) continue;
        n->textSelFrom = from;
        n->textSelTo = to;
    }
}

TextSelectionInfo View::textSelectionInfo() const {
    TextSelectionInfo info{};
    info.selecting = selectingText_;
    if (!textSel_.active) return info;
    const std::wstring content = textSelectionContent();
    if (content.empty()) return info;

    View* self = const_cast<View*>(this);
    std::vector<Node*> nodes = self->textNodes();
    int lo = 0, hi = 0, loIndex = 0, hiIndex = 0;
    if (!normalizeTextSel(static_cast<int>(nodes.size()), &lo, &hi, &loIndex, &hiIndex)) return info;

    bool hasBounds = false;
    float minX = 0.f, minY = 0.f, maxX = 0.f, maxY = 0.f;
    for (int i = lo; i <= hi; ++i) {
        const Rect& b = nodes[(size_t)i]->visual->bounds;
        if (b.w <= 0.f || b.h <= 0.f) continue;
        if (!hasBounds) {
            minX = b.x;
            minY = b.y;
            maxX = b.x + b.w;
            maxY = b.y + b.h;
            hasBounds = true;
        } else {
            minX = std::min(minX, b.x);
            minY = std::min(minY, b.y);
            maxX = std::max(maxX, b.x + b.w);
            maxY = std::max(maxY, b.y + b.h);
        }
    }
    if (!hasBounds) return info;
    info.active = true;
    info.text = content;
    info.bounds = Rect{ minX, minY, maxX - minX, maxY - minY };
    return info;
}

}  // namespace el::detail

namespace el {

TextSelectionInfo textSelectionInfo() {
    Window* w = currentWindow();
    if (!w) return {};
    detail::View* v = detail::View::findByWindow(w);
    return v ? v->textSelectionInfo() : TextSelectionInfo{};
}

void clearTextSelection() {
    Window* w = currentWindow();
    if (!w) return;
    if (detail::View* v = detail::View::findByWindow(w)) v->clearTextSelectionPublic();
}

bool isFileDraggingOver() {
    Window* w = currentWindow();
    if (!w) return false;
    detail::View* v = detail::View::findByWindow(w);
    return v ? v->isFileDraggingOver() : false;
}

int fileDragCount() {
    Window* w = currentWindow();
    if (!w) return 0;
    detail::View* v = detail::View::findByWindow(w);
    return v ? v->fileDragCount() : 0;
}

}  // namespace el
