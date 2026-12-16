// Mention 实现：通过 InputBridge 获取真实光标下标与屏幕坐标，实现精准提及匹配、光标定位、滚动条防误关与整块删除。
#include "el/widgets/mention.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "input_editor.h"
#include "overlay_common.h"

#include <algorithm>
#include <cwctype>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

struct MentionState {
    bool open = false;
    int active = -1;
    std::vector<MentionItem> items;
    float offset = 0.f;
    size_t triggerPos = std::wstring::npos;
    size_t queryEnd = 0;
    wchar_t matchedPrefix = L'@';
    int lastCaret = 0;
    std::wstring lastText;
    bool hasSelection = false;
    Rect caretRect{};
    bool hasCaretRect = false;
    int pendingCaret = -1;
    bool pointerInPanel = false;
};

struct MentionRowVisual : VisualBase {
    std::wstring label;
    std::wstring alias;
    std::wstring description;
    FontSpec labelFont;
    FontSpec descFont;
    float rowHeight = 0.f;
    bool active = false;
    bool muted = false;
    bool disabled = false;
    bool keepPrimaryOnActive = false;
};

struct MentionSlotRowVisual : VisualBase {
    bool active = false;
    bool disabled = false;
};

struct MentionSectionVisual : VisualBase {
    std::wstring title;
    bool first = true;
};

struct MentionLayoutMetrics {
    std::vector<float> itemTops;
    float totalHeight = 0.f;
};

constexpr float kMentionSectionFirstH = 23.f;
constexpr float kMentionSectionNextH = 26.f;  // 3px top margin + 23px

MentionLayoutMetrics computeMentionLayout(const std::vector<MentionItem>& items, float rowH) {
    MentionLayoutMetrics out;
    out.itemTops.resize(items.size(), 0.f);
    float y = 0.f;
    bool anySection = false;
    for (size_t i = 0; i < items.size(); ++i) {
        if (!items[i].section.empty() && (i == 0 || items[i].section != items[i - 1].section)) {
            y += anySection ? kMentionSectionNextH : kMentionSectionFirstH;
            anySection = true;
        }
        out.itemTops[i] = y;
        y += rowH;
    }
    out.totalHeight = y;
    return out;
}

Size measureMentionRow(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const MentionRowVisual*>(raw);
    return { 0.f, v.rowHeight > 0.f ? v.rowHeight : Tok::number(Tk::kSelectOptionHeight) };
}

void drawMentionRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const MentionRowVisual*>(raw);
    const bool hot = !v.muted && !v.disabled && v.active;
    if (hot) c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgHover));

    Color color = Tok::color(Tk::kColorTextPrimary);
    if (v.muted) color = Tok::color(Tk::kColorTextPlaceholder);
    else if (v.disabled) color = Tok::color(Tk::kColorTextDisabled);
    else if (hot && !v.keepPrimaryOnActive) color = Tok::color(Tk::kColorPrimary);

    if (v.description.empty() && v.alias.empty()) {
        paintText(c, v.label, v.labelFont, v.content, color, Align::Start, false, true);
        return;
    }
    const float gap = 6.f;
    const float labelW = std::min(v.content.w * 0.40f, measureText(v.label, v.labelFont, kInfinity, false).w);
    paintText(c, v.label, v.labelFont, Rect{ v.content.x, v.content.y, labelW, v.content.h },
              color, Align::Start, false, true);
    float curX = v.content.x + labelW;
    if (!v.alias.empty()) {
        curX += gap;
        const float aliasW = std::min(v.content.w * 0.22f, measureText(v.alias, v.descFont, kInfinity, false).w);
        paintText(c, v.alias, v.descFont, Rect{ curX, v.content.y, aliasW, v.content.h },
                  Tok::color(Tk::kColorTextPlaceholder), Align::Start, false, true);
        curX += aliasW;
    }
    if (!v.description.empty()) {
        const float descX = curX + gap;
        const float avail = std::max(0.f, v.content.right() - descX);
        if (avail > 4.f) {
            paintText(c, v.description, v.descFont, Rect{ descX, v.content.y, avail, v.content.h },
                      Tok::color(Tk::kColorTextPlaceholder), Align::End, false, true);
        }
    }
}

void drawMentionSlotRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const MentionSlotRowVisual*>(raw);
    if (!v.disabled && v.active) {
        c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgHover));
    }
}

Size measureMentionSection(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const MentionSectionVisual*>(raw);
    return { 0.f, v.first ? kMentionSectionFirstH : kMentionSectionNextH };
}

void drawMentionSection(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const MentionSectionVisual*>(raw);
    FontSpec sf = Tok::font(Tk::kFontBase);
    sf.size = 11.f;
    sf.weight = 500;
    sf.lineHeight = 16.f;
    const float topPad = v.first ? 5.f : 8.f;
    const Rect tr{ v.bounds.x + 8.f, v.bounds.y + topPad, std::max(0.f, v.bounds.w - 16.f), 16.f };
    paintText(c, v.title, sf, tr, Tok::color(Tk::kColorTextPlaceholder), Align::Start, false, true);
}

uint64_t hashKey(const std::wstring& key, size_t fallbackIdx) {
    if (key.empty()) return 0x9E3779B97F4A7C15ull ^ (fallbackIdx + 1ull);
    uint64_t h = 14695981039346656037ull;
    for (wchar_t ch : key) {
        h ^= static_cast<uint64_t>(ch);
        h *= 1099511628211ull;
    }
    return h == 0 ? 1ull : h;
}

bool isPrefixChar(wchar_t ch, std::wstring_view prefixes) {
    return prefixes.find(ch) != std::wstring_view::npos;
}

bool isMentionBoundaryBefore(wchar_t prev) {
    if (std::iswspace(static_cast<wint_t>(prev))) return true;
    switch (prev) {
        case L'(': case L'[': case L'{': case L',': case L';':
        case L'\uFF0C': case L'\u3002': case L'\u3001': case L'\uFF1B': case L'\uFF1A':
        case L'\uFF08': case L'\u3010':
            return true;
        default:
            return false;
    }
}

bool mentionQueryAt(const std::wstring& text, size_t caret, std::wstring_view prefixes,
                    size_t* outTriggerPos, wchar_t* outPrefix, std::wstring* outQuery) {
    const size_t pos = std::min(caret, text.size());
    size_t lineStart = pos;
    while (lineStart > 0 && text[lineStart - 1] != L'\n' && text[lineStart - 1] != L'\r') {
        --lineStart;
    }

    // 1) 普通未加引号词元：从光标向前扫描至首个空白或引号
    bool sawSpace = false;
    for (size_t i = pos; i > lineStart; --i) {
        const wchar_t ch = text[i - 1];
        if (ch == L'"') {
            // 仅当光标紧邻开引号 @" 时匹配，避免闭合引号后误触发
            if (i >= 2 && isPrefixChar(text[i - 2], prefixes) &&
                (i == 2 || isMentionBoundaryBefore(text[i - 3]))) {
                *outTriggerPos = i - 2;
                *outPrefix = text[i - 2];
                *outQuery = text.substr(i, pos - i);
                return true;
            }
            return false;
        }
        if (std::iswspace(static_cast<wint_t>(ch))) {
            sawSpace = true;
            break;
        }
        if (isPrefixChar(ch, prefixes)) {
            // 词边界与 URL/注释豁免（对齐原版 detect.ts）：:// 与 // 视作普通字符继续向左扫描，避免误弹补全
            if (ch == L'/' && i >= 2 && text[i - 2] == L'/') continue;
            if (ch == L'/' && pos > i && text[i] == L'/') continue;
            if (ch == L'/' && i >= 3 && text[i - 2] == L':' && !std::iswspace(static_cast<wint_t>(text[i - 3]))) {
                continue;
            }
            if (i > 1 && !isMentionBoundaryBefore(text[i - 2])) return false;
            *outTriggerPos = i - 1;
            *outPrefix = ch;
            *outQuery = text.substr(i, pos - i);
            return true;
        }
    }

    // 2) 带空格的未闭合引用路径（如 @"path with spaces）：同行内向前找最近的引号并确认前缀
    if (sawSpace) {
        for (size_t i = pos; i > lineStart; --i) {
            if (text[i - 1] != L'"') continue;
            if (i >= 2 && isPrefixChar(text[i - 2], prefixes) &&
                (i == 2 || isMentionBoundaryBefore(text[i - 3]))) {
                *outTriggerPos = i - 2;
                *outPrefix = text[i - 2];
                *outQuery = text.substr(i, pos - i);
                return true;
            }
            return false;
        }
    }
    return false;
}

std::wstring insertMentionAt(const std::wstring& text, size_t triggerPos, size_t queryEnd,
                             wchar_t prefix, wchar_t split, const MentionItem& item, int* outCaret) {
    const std::wstring& val = item.value.empty() ? item.label : item.value;
    const size_t end = (triggerPos == std::wstring::npos || triggerPos > text.size())
                           ? text.size()
                           : std::clamp(queryEnd, triggerPos, text.size());
    const std::wstring tail = (triggerPos == std::wstring::npos || triggerPos > text.size()) ? std::wstring{} : text.substr(end);
    std::wstring head;
    head.push_back(prefix);
    head.append(val);
    // 后方已存在分隔符时不重复插入空格
    if (split != L'\0' && (tail.empty() || tail.front() != split)) {
        head.push_back(split);
    }
    const size_t base = (triggerPos == std::wstring::npos || triggerPos > text.size()) ? text.size() : triggerPos;
    const std::wstring before = (triggerPos == std::wstring::npos || triggerPos > text.size()) ? text : text.substr(0, triggerPos);
    if (outCaret) *outCaret = static_cast<int>(base + head.size());
    return before + head + tail;
}

int firstEnabledIndex(const std::vector<MentionItem>& items) {
    for (size_t i = 0; i < items.size(); ++i) {
        if (!items[i].disabled) return static_cast<int>(i);
    }
    return -1;
}

int stepEnabledIndex(const std::vector<MentionItem>& items, int cur, int dir) {
    const int n = static_cast<int>(items.size());
    if (n <= 0) return -1;
    for (int step = 1; step <= n; ++step) {
        const int idx = (cur + dir * step + n * 2) % n;
        if (!items[static_cast<size_t>(idx)].disabled) return idx;
    }
    return -1;
}

FontSpec smallFont() {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.lineHeight = 0.f;
    return font;
}

}  // namespace

void Mention(const MentionProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<MentionState> st = UseState<MentionState>(MentionState{});
    auto& inputNodeRef = UseMemo<NodeRef>(0u, [] { return NodeRef{}; });
    const MentionState state = st.get();

    const std::function<std::vector<MentionItem>(std::wstring_view)> fetch = props.suggestions;
    const std::function<std::vector<MentionItem>(std::wstring_view, wchar_t, bool)> queryFetch =
        props.querySuggestions;
    const std::function<void(const MentionItem&)> onSelect = props.onSelect;
    const std::function<void(const MentionItem&, wchar_t)> onSelectWithPrefix = props.onSelectWithPrefix;
    const std::function<bool(const MentionItem&, wchar_t, size_t, size_t)> onPickOverride = props.onPickOverride;
    const auto onTabDrillDown = props.onTabDrillDown;
    const std::function<void(std::wstring)> onChange = props.onChange;
    const std::function<void(std::wstring_view, wchar_t)> onSearch = props.onSearch;
    const std::function<void(std::wstring_view)> onWholeRemove = props.onWholeRemove;
    const std::wstring prefixes =
        !props.prefixes.empty() ? std::wstring(props.prefixes) : std::wstring(1, props.trigger);
    const wchar_t splitChar = props.split;
    const int maxItems = props.maxSuggestions;
    const int maxLength = props.maxLength;
    const bool explicitEmpty = (props.noMatchText.data() != nullptr && props.noMatchText.empty());
    const std::wstring noMatch = explicitEmpty ? std::wstring{}
                                               : (!props.noMatchText.empty() ? std::wstring(props.noMatchText) : loc.noMatch);
    const std::wstring text = props.value;

    auto syncSuggestionsAt = [st, fetch, queryFetch, onSearch, prefixes, maxItems, noMatch,
                              loading = props.loading](const std::wstring& txt, size_t caret, bool textChanged) {
        size_t trigPos = std::wstring::npos;
        wchar_t pfx = L'@';
        std::wstring query;
        if (!mentionQueryAt(txt, caret, prefixes, &trigPos, &pfx, &query)) {
            MentionState& s = st.mutate();
            if (s.open || !s.items.empty()) {
                s.open = false;
                s.active = -1;
                s.items.clear();
                s.triggerPos = std::wstring::npos;
                st.touch();
            }
            return;
        }
        bool leading = true;
        for (size_t k = 0; k < trigPos && k < txt.size(); ++k) {
            if (!std::iswspace(static_cast<wint_t>(txt[k]))) {
                leading = false;
                break;
            }
        }
        MentionState& s = st.mutate();
        const bool triggerChanged = !s.open || s.matchedPrefix != pfx || s.triggerPos != trigPos;
        if ((textChanged || triggerChanged) && onSearch) onSearch(query, pfx);
        std::vector<MentionItem> items = queryFetch ? queryFetch(query, pfx, leading)
                                                    : (fetch ? fetch(query) : std::vector<MentionItem>{});
        if (maxItems > 0 && static_cast<int>(items.size()) > maxItems) items.resize(static_cast<size_t>(maxItems));
        s.items = std::move(items);
        s.active = firstEnabledIndex(s.items);
        s.open = loading || !s.items.empty() || !noMatch.empty();
        s.offset = 0.f;
        s.triggerPos = trigPos;
        s.queryEnd = caret;
        s.matchedPrefix = pfx;
        st.touch();
    };

    auto choose = [st, onSelect, onSelectWithPrefix, onPickOverride, onChange, splitChar, maxLength, text,
                   &inputNodeRef](MentionItem item, bool refocusInput) {
        if (item.disabled) return;
        MentionState s = st.peek();
        const size_t trigPos = s.triggerPos;
        const size_t qEnd = s.queryEnd;
        const wchar_t pfx = s.matchedPrefix;
        s.open = false;
        s.active = -1;
        s.items.clear();
        s.offset = 0.f;
        s.triggerPos = std::wstring::npos;
        s.pointerInPanel = false;
        if (onPickOverride && onPickOverride(item, pfx, trigPos, qEnd)) {
            s.hasSelection = false;
            st.set(std::move(s));
            return;
        }
        int nextCaret = 0;
        std::wstring next = insertMentionAt(text, trigPos, qEnd, pfx, splitChar, item, &nextCaret);
        if (maxLength > 0 && static_cast<int>(next.size()) > maxLength) {
            next.resize(static_cast<size_t>(maxLength));
            nextCaret = std::min(nextCaret, maxLength);
        }
        s.pendingCaret = nextCaret;
        s.lastCaret = nextCaret;
        s.lastText = next;
        s.hasSelection = false;
        st.set(std::move(s));
        // 先回写新草稿，再触发 onSelect/onSelectWithPrefix，允许外部回调清空草稿（如即时执行裸斜杠指令）而不被覆盖
        if (onChange) onChange(std::move(next));
        if (onSelect) onSelect(item);
        if (onSelectWithPrefix) onSelectWithPrefix(item, pfx);
        if (refocusInput && inputNodeRef.valid()) {
            const NodeRef target = inputNodeRef;
            postDelayed(0.0, [target] { requestFocus(target, false); });
        }
    };

    const float rowH0 = props.rowHeight > 0.f ? props.rowHeight : Tok::number(Tk::kSelectOptionHeight);
    const float padX0 = Tok::number(Tk::kSpaceXs);
    const float effMargin0 = props.dropdownMargin >= 0.f ? props.dropdownMargin : Tok::number(Tk::kSpaceXs);
    float effMaxH = props.dropdownMaxHeight > 0.f ? props.dropdownMaxHeight
                                                  : Tok::number(Tk::kSelectDropdownMaxHeight);
    const bool placedAbove0 = !props.anchorAtCaret &&
                              (props.placement == Placement::AboveStart ||
                               props.placement == Placement::AboveCenter ||
                               props.placement == Placement::AboveEnd);
    // 提前按锚点上方可用高度钳制，保证键盘 ↑/↓ 滚动视口与实际绘制高度完全一致（如 Hero 居中态）
    if (placedAbove0 && props.anchorRef.valid() && props.dropdownTopMargin > 0.f) {
        Rect preAnchor{};
        if (nodeRect(props.anchorRef, &preAnchor)) {
            const float avail = preAnchor.y - props.dropdownTopMargin - padX0 * 2.f - effMargin0;
            if (avail > rowH0) effMaxH = std::min(effMaxH, avail);
        }
    }
    const std::function<bool(Event&)> onKeyDown =
        [st, choose, syncSuggestionsAt, maxLength = props.maxLength, rowH0, maxH0 = effMaxH, whole = props.whole, text,
         prefixes, splitChar, onChange, onWholeRemove, onTabDrillDown](Event& e) -> bool {
        MentionState s = st.peek();
        const int count = static_cast<int>(s.items.size());
        auto follow = [&](MentionState& cur) {
            if (cur.active < 0 || cur.active >= count) return;
            const MentionLayoutMetrics lay = computeMentionLayout(cur.items, rowH0);
            const float total = lay.totalHeight;
            const float view = std::min(maxH0, std::max(rowH0, total));
            const float top = lay.itemTops[static_cast<size_t>(cur.active)];
            if (top < cur.offset) cur.offset = top;
            else if (top + rowH0 > cur.offset + view) cur.offset = top + rowH0 - view;
            cur.offset = std::clamp(cur.offset, 0.f, std::max(0.f, total - view));
        };
        switch (e.vk) {
            case Key::kDown:
                if (!s.open || count == 0) return false;
                s.active = stepEnabledIndex(s.items, s.active < 0 ? -1 : s.active, 1);
                follow(s);
                st.set(std::move(s));
                return true;
            case Key::kUp:
                if (!s.open || count == 0) return false;
                s.active = stepEnabledIndex(s.items, s.active < 0 ? 0 : s.active, -1);
                follow(s);
                st.set(std::move(s));
                return true;
            case Key::kEnter: {
                // 修饰键（Shift+Enter 换行、Ctrl+Enter 插话、Alt+Enter）一律放行，不触发候选确认
                if (!s.open || e.shift || e.ctrl || e.alt || s.active < 0 || s.active >= count) return false;
                const MentionItem item = s.items[static_cast<size_t>(s.active)];
                if (item.disabled) return false;
                choose(item, false);
                return true;
            }
            case Key::kTab: {
                if (!s.open || e.ctrl || e.alt) return false;
                // Shift+Tab 关闭候选菜单但不改动草稿；Tab 接受当前高亮候选项
                if (e.shift) {
                    s.open = false;
                    st.set(std::move(s));
                    return true;
                }
                if (s.active < 0 || s.active >= count) return false;
                const MentionItem item = s.items[static_cast<size_t>(s.active)];
                if (item.disabled) return false;
                if (onTabDrillDown) {
                    if (auto repl = onTabDrillDown(item, s.matchedPrefix, s.triggerPos, s.queryEnd)) {
                        const size_t trig = std::min(s.triggerPos, text.size());
                        const size_t qend = std::clamp(s.queryEnd, trig + 1, text.size());
                        std::wstring next = text.substr(0, trig + 1) + *repl + text.substr(qend);
                        int nextCaret = static_cast<int>(trig + 1 + repl->size());
                        if (maxLength > 0 && static_cast<int>(next.size()) > maxLength) {
                            next.resize(static_cast<size_t>(maxLength));
                            nextCaret = std::min(nextCaret, maxLength);
                        }
                        MentionState& cur = st.mutate();
                        cur.pendingCaret = nextCaret;
                        cur.lastCaret = nextCaret;
                        cur.lastText = next;
                        cur.hasSelection = false;
                        st.touch();
                        if (onChange) onChange(next);
                        syncSuggestionsAt(next, static_cast<size_t>(std::max(0, nextCaret)), true);
                        return true;
                    }
                }
                choose(item, false);
                return true;
            }
            case Key::kEscape:
                if (!s.open) return false;
                s.open = false;
                st.set(std::move(s));
                return true;
            case Key::kBack: {
                // 仅对已提交（带尾随分隔符且候选菜单未打开）的合法边界词元执行整块退格，避免打断正在输入的 @/ 查询或误删 URL 路径
                if (!whole || e.ctrl || s.hasSelection || s.open) return false;
                const int cpos = std::clamp(s.lastCaret, 0, static_cast<int>(text.size()));
                if (cpos <= 0) return false;
                size_t end = static_cast<size_t>(cpos);
                if (splitChar != L'\0') {
                    if (text[end - 1] != splitChar) return false;
                    --end;
                }
                size_t pos = end;
                while (pos > 0 && !std::iswspace(static_cast<wint_t>(text[pos - 1])) &&
                       !isPrefixChar(text[pos - 1], prefixes)) {
                    --pos;
                }
                if (pos > 0 && isPrefixChar(text[pos - 1], prefixes) && end > pos) {
                    const size_t start = pos - 1;
                    if (start > 0 && !isMentionBoundaryBefore(text[start - 1])) return false;
                    if (text[start] == L'/' && start + 1 < end && text[start + 1] == L'/') return false;
                    const std::wstring removed = text.substr(start, static_cast<size_t>(cpos) - start);
                    std::wstring next = text.substr(0, start) + text.substr(static_cast<size_t>(cpos));
                    MentionState& cur = st.mutate();
                    cur.open = false;
                    cur.active = -1;
                    cur.items.clear();
                    cur.triggerPos = std::wstring::npos;
                    cur.pendingCaret = static_cast<int>(start);
                    cur.lastCaret = static_cast<int>(start);
                    cur.lastText = next;
                    cur.hasSelection = false;
                    st.touch();
                    if (onWholeRemove) onWholeRemove(removed);
                    if (onChange) onChange(std::move(next));
                    return true;
                }
                return false;
            }
            default: return false;
        }
    };

    std::function<bool(Event&)> composedKeyDown = [onKeyDown, userKey = props.onKeyDown](Event& e) -> bool {
        if (onKeyDown && onKeyDown(e)) return true;
        if (userKey && userKey(e)) return true;
        return false;
    };

    auto lastCaretSeq = UseState<uint64_t>(0u);
    if (props.moveCaretToEndSeq != 0u && props.moveCaretToEndSeq != lastCaretSeq.peek()) {
        lastCaretSeq.mutate() = props.moveCaretToEndSeq;
        st.mutate().pendingCaret = static_cast<int>(props.value.size());
    }
    auto lastSetCaretSeq = UseState<uint64_t>(0u);
    if (props.setCaretSeq != 0u && props.setCaretSeq != lastSetCaretSeq.peek()) {
        lastSetCaretSeq.mutate() = props.setCaretSeq;
        st.mutate().pendingCaret = props.setCaretPos < 0
                                       ? static_cast<int>(props.value.size())
                                       : std::clamp(props.setCaretPos, 0, static_cast<int>(props.value.size()));
    }
    auto lastFocusSeq = UseState<uint64_t>(0u);
    if (props.focusRequestSeq != 0u && props.focusRequestSeq != lastFocusSeq.peek()) {
        lastFocusSeq.mutate() = props.focusRequestSeq;
        if (inputNodeRef.valid()) {
            const NodeRef target = inputNodeRef;
            postDelayed(0.0, [target] { requestFocus(target, false); });
        }
    }

    detail::InputBridge bridge;
    bridge.pendingCaret = &st.mutate().pendingCaret;
    bridge.outNode = &inputNodeRef;
    bridge.onCaret = [st, syncSuggestionsAt, onCaretChange = props.onCaretChange](
                         int caret, const Rect& cRect, const Rect&, std::wstring_view liveText,
                         const InputEditState& editState, bool fromPaste) {
        MentionState& s = st.mutate();
        const bool caretMoved = (caret != s.lastCaret);
        const bool textChanged = (liveText != s.lastText);
        s.lastCaret = caret;
        if (textChanged) s.lastText.assign(liveText);
        s.hasSelection = editState.hasSelection;
        s.caretRect = cRect;
        s.hasCaretRect = true;
        if (onCaretChange) onCaretChange(caret, static_cast<int>(liveText.size()));
        if (fromPaste) {
            // 粘贴文本后不主动弹出补全下拉窗，避免紧随其后按 Enter 发送时被菜单劫持
            if (s.open || !s.items.empty()) {
                s.open = false;
                s.active = -1;
                s.items.clear();
                s.triggerPos = std::wstring::npos;
                st.touch();
            }
            return;
        }
        if (textChanged || caretMoved) {
            syncSuggestionsAt(s.lastText, static_cast<size_t>(std::max(0, caret)), textChanged);
        }
    };

    InputProps ip;
    ip.value = props.value;
    ip.placeholder = props.placeholder;
    ip.disabled = disabled;
    ip.readonly = props.readonly;
    ip.maxLength = props.maxLength;
    ip.multiline = props.multiline;
    ip.minLines = props.minLines;
    ip.maxLines = props.maxLines;
    ip.clearable = props.clearable;
    ip.showWordLimit = props.showWordLimit;
    ip.size = effSize;
    ip.invalid = invalid;
    ip.borderless = props.borderless;
    ip.transparent = props.transparent;
    ip.focusRing = props.focusRing;
    ip.autoFocus = props.autoFocus;
    ip.autosize = props.autosize;
    ip.placeholderColor = props.placeholderColor;
    ip.padX = props.padX;
    ip.minHeight = props.minHeight;
    ip.fontSize = props.fontSize;
    ip.lineHeight = props.lineHeight;
    ip.undoLimit = props.undoLimit;
    ip.chipPrefixes = props.chipPrefixes;
    ip.chips = props.chips;
    ip.onChipRemove = props.onChipRemove;
    ip.onChipClick = props.onChipClick;
    ip.onPasteImage = props.onPasteImage;
    ip.onPasteFiles = props.onPasteFiles;
    ip.commandRequest = props.commandRequest;
    ip.onEditStateChange = props.onEditStateChange;
    ip.onDropFiles = props.onDropFiles;
    ip.onSubmit = props.onSubmit;
    ip.onKeyDown = composedKeyDown;
    ip.onChange = onChange;
    ip.onBlur = [st] {
        // 延迟一拍检查：仅当点击面板非选项区导致临时无焦点时保持展开；若焦点明确移走（如 Tab）则关闭
        postDelayed(0.0, [st] {
            if (!st.valid()) return;
            MentionState cur = st.peek();
            if (!cur.open || (cur.pointerInPanel && focusedNodeId() == 0)) return;
            cur.open = false;
            cur.pointerInPanel = false;
            st.set(std::move(cur));
        });
    };
    const NodeRef anchor = Stack(m, [&] {
        Provide<detail::InputBridge>(bridge, [&] { Input(ip, Modifier{}); });
    });

    const bool wantOpen = state.open && !disabled && !props.readonly &&
                          (props.loading || !state.items.empty() || !noMatch.empty());
    const PresenceState ps = UsePresence(wantOpen, PresenceSpec{ .enterMs = 110, .exitMs = 90 });
    if (!ps.mounted) return;

    const float rowH = rowH0;
    const float padX = padX0;
    const float effMargin = effMargin0;
    const NodeRef effAnchor = (!props.anchorAtCaret && props.anchorRef.valid()) ? props.anchorRef : anchor;
    Rect anchorRect;
    const bool hasAnchor = nodeRect(effAnchor, &anchorRect);
    float maxH = effMaxH;
    if (placedAbove0 && hasAnchor && props.dropdownTopMargin > 0.f) {
        const float avail = anchorRect.y - props.dropdownTopMargin - padX * 2.f - effMargin;
        if (avail > rowH) maxH = std::min(maxH, avail);
    }
    const float panelW = std::max(140.f, props.dropdownWidth > 0.f
                                             ? props.dropdownWidth
                                             : (hasAnchor ? (props.matchAnchorWidth ? anchorRect.w
                                                                                    : std::min(anchorRect.w, 260.f))
                                                          : 240.f));
    const float innerW = std::max(0.f, panelW - padX * 2.f);
    const MentionLayoutMetrics layout = computeMentionLayout(state.items, rowH);
    const float total = (props.loading || state.items.empty()) ? rowH : layout.totalHeight;
    const float viewH = std::min(maxH, std::max(rowH, total));
    const float offset = std::clamp(state.offset, 0.f, std::max(0.f, total - viewH));

    std::function<void()> close = [st] {
        MentionState s = st.peek();
        if (!s.open) return;
        s.open = false;
        s.pointerInPanel = false;
        st.set(std::move(s));
    };

    const float dropRadius = props.dropdownRadius > 0.f ? props.dropdownRadius : Tok::number(Tk::kRadiusMd);
    auto surf = std::make_shared<detail::SurfaceVisual>();
    if (Theme::current().find("menu.surface.fill") != kInvalidToken) {
        detail::configureMenuSurface(*surf, dropRadius);
    } else {
        surf->radius = dropRadius;
        surf->bg = detail::elevatedSurfaceColor();
        surf->border = Tok::color(Tk::kColorBorderBase);
    }
    const Color surfBg = surf->bg;

    EmitSpec panel;
    panel.kind = ComponentKind::Mention;
    panel.layout = LayoutKind::Column;
    panel.visual = surf;
    panel.draw = detail::drawSurface;
    panel.hitTestable = wantOpen;
    panel.inert = !wantOpen;
    panel.onEvent = [st](Event& e) -> bool {
        if (e.type == EventType::PointerEnter) st.mutate().pointerInPanel = true;
        else if (e.type == EventType::PointerLeave) st.mutate().pointerInPanel = false;
        return false;
    };

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.anchor = effAnchor.p;
    os.margin = effMargin;
    os.dismissOnOutsideClick = wantOpen;
    os.dismissIgnoreAnchor = true;
    os.onDismiss = wantOpen ? close : std::function<void()>{};
    if (props.anchorAtCaret && state.hasCaretRect) {
        os.placement = Placement::AtPoint;
        Window* winPtr = currentWindow();
        const Size win = winPtr ? winPtr->size() : Size{ 800.f, 600.f };
        const float px = std::clamp(state.caretRect.x, 4.f, std::max(4.f, win.w - panelW - 4.f));
        float py = state.caretRect.bottom() + 4.f;
        if (py + viewH + 16.f > win.h && state.caretRect.y - viewH - 16.f > 4.f) {
            py = std::max(4.f, state.caretRect.y - viewH - 16.f);
        }
        os.at = Point{ px, py };
    } else {
        os.placement = props.placement;
    }

    Modifier panelMod;
    panelMod.padding(padX).fixedWidth(panelW).alignItems(Align::Start);
    detail::applyOverlayMotion(panelMod, ps.progress);

    FontSpec labelFont = Tok::font(Tk::kFontBase);
    labelFont.size = 13.f;
    labelFont.lineHeight = 0.f;
    const FontSpec descFont = smallFont();

    EmitOverlay(os, panel, std::move(panelMod), [&] {
        if (props.headerSlot) {
            const MentionState snap = st.peek();
            const size_t trig = std::min(snap.triggerPos, text.size());
            const size_t qstart = std::min(trig + 1, text.size());
            const size_t qend = std::clamp(snap.queryEnd, qstart, text.size());
            const std::wstring curQuery = text.substr(qstart, qend - qstart);
            std::function<void(std::wstring_view)> replaceQuery =
                [st, syncSuggestionsAt, onChange, text, trig, qend, maxLength = props.maxLength,
                 inputNodeRef](std::wstring_view newQ) {
                    std::wstring next = text.substr(0, trig + 1) + std::wstring(newQ) + text.substr(qend);
                    int nextCaret = static_cast<int>(trig + 1 + newQ.size());
                    if (maxLength > 0 && static_cast<int>(next.size()) > maxLength) {
                        next.resize(static_cast<size_t>(maxLength));
                        nextCaret = std::min(nextCaret, maxLength);
                    }
                    MentionState& cur = st.mutate();
                    cur.pendingCaret = nextCaret;
                    cur.lastCaret = nextCaret;
                    cur.lastText = next;
                    cur.hasSelection = false;
                    st.touch();
                    if (onChange) onChange(next);
                    syncSuggestionsAt(next, static_cast<size_t>(std::max(0, nextCaret)), true);
                    if (inputNodeRef.valid()) {
                        const NodeRef target = inputNodeRef;
                        postDelayed(0.0, [target] { requestFocus(target, false); });
                    }
                };
            props.headerSlot(snap.matchedPrefix, curQuery, replaceQuery);
        } else if (props.header) {
            props.header();
        }

        auto emitSection = [&](const std::wstring& title, size_t secIdx, bool first) {
            auto sv = std::make_shared<MentionSectionVisual>();
            sv->title = title;
            sv->first = first;
            EmitSpec secSpec;
            secSpec.kind = ComponentKind::Mention;
            secSpec.visual = sv;
            secSpec.measure = measureMentionSection;
            secSpec.draw = drawMentionSection;
            secSpec.hitTestable = false;
            Key(0x5EC70000ull ^ hashKey(title, secIdx), [&] {
                Emit(secSpec, Modifier{}.fixedWidth(innerW).fixedHeight(first ? kMentionSectionFirstH : kMentionSectionNextH));
            });
        };

        auto emitRow = [&](const MentionItem& item, size_t idx, bool active, bool muted) {
            if (!muted && props.labelSlot) {
                auto sv = std::make_shared<MentionSlotRowVisual>();
                sv->active = active;
                sv->disabled = item.disabled;
                Modifier rowMod = Modifier{}.fixedWidth(innerW).fixedHeight(rowH).padding(8.f, 6.f)
                                      .gapSize(6.f).alignItems(Align::Center);
                applyCursor(rowMod, item.disabled);
                Key(hashKey(item.key, idx), [&] {
                    EmitSpec rowSpec;
                    rowSpec.kind = ComponentKind::Mention;
                    rowSpec.layout = LayoutKind::Row;
                    rowSpec.visual = sv;
                    rowSpec.draw = drawMentionSlotRow;
                    rowSpec.hitTestable = !item.disabled;
                    if (!item.disabled) {
                        rowSpec.onEvent = [choose, item, st, idx](Event& e) -> bool {
                            // 仅鼠标实际移动时切换高亮，避免键盘滚行时静止指针抢焦点
                            if (e.type == EventType::PointerMove) {
                                if (st.peek().active != static_cast<int>(idx)) {
                                    st.mutate().active = static_cast<int>(idx);
                                    st.touch();
                                }
                                return false;
                            }
                            if (e.type != EventType::PointerDown || e.button != 0) return false;
                            choose(item, true);
                            e.stop();
                            return true;
                        };
                    }
                    Emit(rowSpec, std::move(rowMod), [&] { props.labelSlot(item, active); });
                });
                return;
            }
            auto vis = std::make_shared<MentionRowVisual>();
            vis->label = item.label;
            vis->alias = item.alias;
            vis->description = item.description;
            vis->labelFont = labelFont;
            vis->descFont = descFont;
            vis->rowHeight = rowH;
            vis->active = active;
            vis->muted = muted;
            vis->disabled = item.disabled;
            vis->keepPrimaryOnActive = props.keepPrimaryOnActive;
            Semantics rowSem;
            rowSem.role = muted ? Role::Status : Role::Option;
            rowSem.label = item.label;
            rowSem.hint = item.description;
            rowSem.selectable = !muted && !item.disabled;
            rowSem.selected = active;
            rowSem.disabled = item.disabled;
            if (!muted && !item.disabled) {
                rowSem.select = [choose, item] { choose(item, true); };
                rowSem.invoke = rowSem.select;
            }

            EmitSpec row;
            row.kind = ComponentKind::Mention;
            row.visual = vis;
            row.measure = measureMentionRow;
            row.draw = drawMentionRow;
            row.hitTestable = !muted;
            row.semantics = &rowSem;
            if (!muted && !item.disabled) {
                row.onEvent = [choose, item, st, idx](Event& e) -> bool {
                    if (e.type == EventType::PointerMove) {
                        if (st.peek().active != static_cast<int>(idx)) {
                            st.mutate().active = static_cast<int>(idx);
                            st.touch();
                        }
                        return false;
                    }
                    if (e.type != EventType::PointerDown || e.button != 0) return false;
                    choose(item, true);
                    e.stop();
                    return true;
                };
            }
            Modifier rowMod = Modifier{}.fixedWidth(innerW).fixedHeight(rowH).padding(8.f, 0.f);
            if (!muted) applyCursor(rowMod, item.disabled);
            Key(hashKey(item.key, idx), [&] { Emit(row, rowMod); });
        };

        if (props.loading) {
            MentionItem loadingRow;
            loadingRow.label = loc.loading;
            emitRow(loadingRow, 0, false, true);
        } else if (state.items.empty()) {
            MentionItem placeholderRow;
            placeholderRow.label = noMatch;
            emitRow(placeholderRow, 0, false, true);
        } else {
            const bool hasOverflowBelow = (offset + viewH < total - 1.f);
            Stack(Modifier{}.fixedWidth(innerW).fixedHeight(viewH), [&] {
                Scroll(ScrollProps{ .axis = Orientation::Vertical,
                                    .offset = offset,
                                    .contentExtent = total,
                                    .onScroll = [st](float value) {
                                        st.mutate().offset = value;
                                        st.touch();
                                    } },
                       Modifier{}.fixedWidth(innerW).fixedHeight(viewH), [&] {
                           Column(Modifier{}.fixedWidth(innerW), [&] {
                               bool sawSection = false;
                               for (size_t i = 0; i < state.items.size(); ++i) {
                                   const auto& it = state.items[i];
                                   if (!it.section.empty() && (i == 0 || it.section != state.items[i - 1].section)) {
                                       emitSection(it.section, i, !sawSection);
                                       sawSection = true;
                                   }
                                   emitRow(it, i, static_cast<int>(i) == state.active, false);
                               }
                           });
                       });
                // 底部仍有更多候选时渲染 16px 渐隐遮罩提示（对齐原版 MenuView data-overflow-below，PaintBox 默认不拦截点击）
                if (hasOverflowBelow) {
                    PaintBoxProps fade;
                    fade.paint = [surfBg](Canvas& cv, const Rect& r) {
                        const Rect strip{ r.x, r.bottom() - 16.f, std::max(0.f, r.w - 10.f), 16.f };
                        cv.fillRectGradient(strip, LinearGradient::vertical(strip, surfBg.withAlpha(0.f), surfBg));
                    };
                    PaintBox(fade, Modifier{}.fixedWidth(innerW).fixedHeight(viewH));
                }
            });
        }

        if (props.footer) props.footer();
    });
}

}  // namespace el::ui
