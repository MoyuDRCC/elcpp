// Autocomplete 实现：Input 承担输入与 IME，浮层负责同步/异步建议、防抖、自定义模板与键盘循环导航。
#include "el/widgets/autocomplete.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"

#include <algorithm>
#include <cwctype>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

struct AutocompleteState {
    bool open = false;
    bool fetching = false;
    bool pointerInPanel = false;
    int active = -1;
    std::vector<Suggestion> items;
    std::wstring query;
    uint32_t token = 0;
    float offset = 0.f;
};

struct SuggestionVisual : VisualBase {
    std::wstring label;
    std::wstring query;
    bool active = false;
    bool muted = false;
    bool secondary = false;
    bool highlight = true;
};

Size measureSuggestion(const void*, const Constraints&) {
    return { 0.f, Tok::number(Tk::kSelectOptionHeight) };
}

size_t findFold(const std::wstring& text, const std::wstring& needle) {
    if (needle.empty() || needle.size() > text.size()) return std::wstring::npos;
    for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && std::towlower(text[i + k]) == std::towlower(needle[k])) ++k;
        if (k == needle.size()) return i;
    }
    return std::wstring::npos;
}

void drawSuggestion(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SuggestionVisual*>(raw);
    const bool hot = !v.muted && !v.secondary && (v.active || (v.state & kHover) != 0);
    if (hot) c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusSm), Tok::color(Tk::kColorBgHover));

    const FontSpec font = Tok::font(Tk::kFontBase);
    Color base = Tok::color(Tk::kColorTextRegular);
    if (v.muted) base = Tok::color(Tk::kColorTextPlaceholder);
    else if (v.secondary) base = Tok::color(Tk::kColorTextSecondary);
    else if (hot) base = Tok::color(Tk::kColorTextPrimary);

    const Rect area = v.content;
    const size_t from = v.highlight ? findFold(v.label, v.query) : std::wstring::npos;
    if (from == std::wstring::npos) {
        paintText(c, v.label, font, area, base, Align::Start, false, true);
        return;
    }
    const std::wstring before = v.label.substr(0, from);
    const std::wstring hit = v.label.substr(from, v.query.size());
    const std::wstring after = v.label.substr(from + v.query.size());
    const float w1 = before.empty() ? 0.f : measureText(before, font, kInfinity, false).w;
    const float w2 = measureText(hit, font, kInfinity, false).w;
    if (w1 + w2 > area.w) {
        paintText(c, v.label, font, area, base, Align::Start, false, true);
        return;
    }
    if (w1 > 0.f) paintText(c, before, font, Rect{ area.x, area.y, w1, area.h }, base, Align::Start, false, false);
    paintText(c, hit, font, Rect{ area.x + w1, area.y, w2, area.h }, Tok::color(Tk::kColorPrimary), Align::Start,
              false, false);
    if (!after.empty()) {
        paintText(c, after, font, Rect{ area.x + w1 + w2, area.y, area.w - w1 - w2, area.h }, base, Align::Start,
                  false, true);
    }
}

using SyncFetchFn = std::function<std::vector<Suggestion>(std::wstring_view)>;
using AsyncFetchFn = std::function<void(std::wstring_view, std::function<void(std::vector<Suggestion>)>)>;

void applyResults(State<AutocompleteState> st, uint32_t token, std::vector<Suggestion> items,
                  int maxItems, bool highlightFirst) {
    if (!st.valid() || st.peek().token != token) return;
    if (maxItems > 0 && static_cast<int>(items.size()) > maxItems) items.resize(static_cast<size_t>(maxItems));
    AutocompleteState cur = st.peek();
    cur.fetching = false;
    cur.items = std::move(items);
    cur.active = (highlightFirst && !cur.items.empty()) ? 0 : -1;
    cur.open = true;
    cur.offset = 0.f;
    st.set(std::move(cur));
}

void requestFetch(State<AutocompleteState> st, const SyncFetchFn& syncFetch, const AsyncFetchFn& asyncFetch,
                  std::wstring query, int debounceMs, int maxItems, bool highlightFirst, bool hideLoading,
                  bool allowEmpty = false) {
    AutocompleteState s = st.peek();
    const uint32_t token = ++s.token;
    s.query = query;
    if (query.empty() && !allowEmpty) {
        s.open = false;
        s.fetching = false;
        s.items.clear();
        s.active = -1;
        st.set(std::move(s));
        return;
    }
    if (!syncFetch && !asyncFetch) {
        st.set(std::move(s));
        return;
    }
    if (asyncFetch) {
        s.fetching = true;
        if (!hideLoading) s.open = true;
    }
    st.set(std::move(s));
    const double delay = static_cast<double>(std::max(0, debounceMs)) / 1000.0;
    postDelayed(delay, [st, token, query, syncFetch, asyncFetch, maxItems, highlightFirst] {
        if (!st.valid() || st.peek().token != token) return;
        if (asyncFetch) {
            asyncFetch(query, [st, token, maxItems, highlightFirst](std::vector<Suggestion> items) {
                applyResults(st, token, std::move(items), maxItems, highlightFirst);
            });
            return;
        }
        std::vector<Suggestion> items = syncFetch(query);
        applyResults(st, token, std::move(items), maxItems, highlightFirst);
    });
}

void chooseSuggestion(State<AutocompleteState> st, const Suggestion& item,
                      const std::function<void(const Suggestion&)>& onSelect,
                      const std::function<void(std::wstring)>& onChange) {
    AutocompleteState s = st.peek();
    s.open = false;
    s.fetching = false;
    s.pointerInPanel = false;
    s.active = -1;
    s.query = item.value;
    ++s.token;
    st.set(std::move(s));
    if (onSelect) onSelect(item);
    if (onChange) onChange(item.value);
}

}  // namespace

void Autocomplete(const AutocompleteProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const Locale& loc = locale();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<AutocompleteState> st = UseState<AutocompleteState>(AutocompleteState{});
    const AutocompleteState state = st.get();
    const bool wantOpen = (state.open || props.loading) && !disabled && !props.readonly &&
                          (props.loading || state.fetching || !state.items.empty() || !props.noMatchText.empty() ||
                           props.header || props.footer);
    const PresenceState ps = UsePresence(wantOpen, PresenceSpec{ .enterMs = 120, .exitMs = 90 });

    const std::function<void(const Suggestion&)> onSelect = props.onSelect;
    const std::function<void(std::wstring)> onChange = props.onChange;
    const SyncFetchFn syncFetch = props.fetchSuggestions;
    const AsyncFetchFn asyncFetch = props.fetchAsync;
    const int maxItems = props.maxSuggestions;
    const int debounceMs = props.debounce;
    const bool highlightFirst = props.highlightFirstItem;
    const bool loopNav = props.loopNavigation;
    const bool hideLoading = props.hideLoading;

    const float rowH0 = Tok::number(Tk::kSelectOptionHeight);
    const float maxH0 = props.dropdownMaxHeight > 0.f ? props.dropdownMaxHeight
                                                      : Tok::number(Tk::kSelectDropdownMaxHeight);
    const std::wstring current = props.value;
    std::function<bool(Event&)> onKeyDown =
        [st, onSelect, onChange, syncFetch, asyncFetch, current, rowH0, maxH0, maxItems,
         highlightFirst, hideLoading, loopNav, selectUnmatched = props.selectWhenUnmatched](Event& e) -> bool {
        AutocompleteState s = st.peek();
        const int count = static_cast<int>(s.items.size());
        auto follow = [&](AutocompleteState& stCur) {
            const float total = static_cast<float>(count) * rowH0;
            const float view = std::min(maxH0, std::max(rowH0, total));
            const float top = static_cast<float>(stCur.active) * rowH0;
            if (top < stCur.offset) stCur.offset = top;
            else if (top + rowH0 > stCur.offset + view) stCur.offset = top + rowH0 - view;
            stCur.offset = std::clamp(stCur.offset, 0.f, std::max(0.f, total - view));
        };
        switch (e.vk) {
            case Key::kDown:
                if (!s.open) {
                    requestFetch(st, syncFetch, asyncFetch, current, 0, maxItems, highlightFirst, hideLoading, true);
                    return true;
                }
                if (count == 0) return false;
                if (s.active < 0) s.active = 0;
                else s.active = loopNav ? ((s.active + 1) % count) : std::min(s.active + 1, count - 1);
                follow(s);
                st.set(std::move(s));
                return true;
            case Key::kUp:
                if (!s.open || count == 0) return false;
                if (s.active < 0) s.active = count - 1;
                else s.active = loopNav ? ((s.active - 1 + count) % count) : std::max(s.active - 1, 0);
                follow(s);
                st.set(std::move(s));
                return true;
            case Key::kEnter: {
                if (s.open && s.active >= 0 && s.active < count) {
                    chooseSuggestion(st, s.items[static_cast<size_t>(s.active)], onSelect, onChange);
                    return true;
                }
                if (selectUnmatched && !current.empty()) {
                    AutocompleteState next = st.peek();
                    next.open = false;
                    next.fetching = false;
                    next.active = -1;
                    st.set(std::move(next));
                    if (onSelect) onSelect(Suggestion{ current, current });
                    if (onChange) onChange(current);
                    return true;
                }
                return false;
            }
            case Key::kEscape:
                if (!s.open) return false;
                s.open = false;
                s.fetching = false;
                st.set(std::move(s));
                return true;
            default: return false;
        }
    };

    InputProps ip;
    ip.value = props.value;
    ip.placeholder = props.placeholder;
    ip.disabled = disabled;
    ip.readonly = props.readonly;
    ip.clearable = props.clearable;
    ip.prefixIcon = props.prefixIcon;
    ip.suffixIcon = props.suffixIcon;
    ip.size = effSize;
    ip.invalid = invalid;
    ip.prefix = props.prefix;
    ip.suffix = props.suffix;
    ip.prepend = props.prepend;
    ip.append = props.append;
    ip.onKeyDown = std::move(onKeyDown);
    ip.onClear = [st, userClear = props.onClear] {
        AutocompleteState s = st.peek();
        ++s.token;
        s.open = false;
        s.fetching = false;
        s.items.clear();
        s.query.clear();
        st.set(std::move(s));
        if (userClear) userClear();
    };
    ip.onChange = [st, onChange, syncFetch, asyncFetch, debounceMs, maxItems, highlightFirst,
                   hideLoading](std::wstring text) {
        if (onChange) onChange(text);
        requestFetch(st, syncFetch, asyncFetch, std::move(text), debounceMs, maxItems, highlightFirst, hideLoading);
    };
    ip.onFocus = [st, syncFetch, asyncFetch, current, debounceMs, maxItems, highlightFirst, hideLoading,
                  triggerOnFocus = props.triggerOnFocus, userFocus = props.onFocus] {
        if (triggerOnFocus) {
            requestFetch(st, syncFetch, asyncFetch, current, debounceMs, maxItems, highlightFirst, hideLoading, true);
        }
        if (userFocus) userFocus();
    };
    ip.onBlur = [st, userBlur = props.onBlur] {
        // 延迟关闭：允许点击面板非选项区（头/尾/加载/滚动条）而不瞬关；若 Tab 把焦点移向其他控件则立即收起
        postDelayed(0.0, [st] {
            if (!st.valid()) return;
            AutocompleteState s = st.peek();
            if (s.pointerInPanel && focusedNodeId() == 0) return;
            ++s.token;
            s.fetching = false;
            s.pointerInPanel = false;
            if (s.open) {
                s.open = false;
                st.set(std::move(s));
            } else {
                st.mutate().token = s.token;
            }
        });
        if (userBlur) userBlur();
    };

    const NodeRef anchor = Stack(m, [&] {
        WithSemantics(SemanticsOf(Role::ComboBox).expanded(wantOpen), [&] { Input(ip, Modifier{}); });
    });

    if (!ps.mounted) return;

    const float rowH = Tok::number(Tk::kSelectOptionHeight);
    const float padX = Tok::number(Tk::kSpaceXs);
    const float maxH = props.dropdownMaxHeight > 0.f ? props.dropdownMaxHeight
                                                     : Tok::number(Tk::kSelectDropdownMaxHeight);
    Rect anchorRect;
    const bool hasAnchor = nodeRect(anchor, &anchorRect);
    const float panelW = std::max(120.f, props.dropdownWidth > 0.f
                                            ? props.dropdownWidth
                                            : (hasAnchor ? anchorRect.w : 240.f));
    const float innerW = std::max(0.f, panelW - padX * 2.f);
    const bool isLoading = (props.loading || state.fetching) && !props.hideLoading;
    const float total = static_cast<float>(state.items.size()) * rowH;
    const float viewH = std::min(maxH, std::max(rowH, total));
    const float offset = std::clamp(state.offset, 0.f, std::max(0.f, total - viewH));

    std::function<void()> close = [st] {
        AutocompleteState s = st.peek();
        ++s.token;
        s.fetching = false;
        s.pointerInPanel = false;
        if (!s.open) return;
        s.open = false;
        st.set(std::move(s));
    };

    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = detail::elevatedSurfaceColor();
    surf->border = Tok::color(Tk::kColorBorderBase);

    EmitSpec panel;
    panel.kind = ComponentKind::Autocomplete;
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
    os.placement = props.placement;
    os.anchor = anchor.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = wantOpen;
    os.dismissIgnoreAnchor = true;
    os.onDismiss = wantOpen ? close : std::function<void()>{};

    const std::wstring loadingStr = props.loadingText.empty() ? loc.loading : std::wstring(props.loadingText);
    const std::wstring noMatchStr = std::wstring(props.noMatchText);

    Modifier panelMod;
    panelMod.padding(padX).fixedWidth(panelW).alignItems(Align::Start);
    detail::applyOverlayMotion(panelMod, ps.progress);

    EmitOverlay(os, panel, std::move(panelMod), [&] {
        if (props.header) Box(Modifier{}.fixedWidth(innerW).padding(padX, 4.f), props.header);

        auto emitLine = [&](std::wstring label, bool muted, bool secondary) {
            auto vis = std::make_shared<SuggestionVisual>();
            vis->label = std::move(label);
            vis->muted = muted;
            vis->secondary = secondary;
            EmitSpec row;
            row.kind = ComponentKind::Autocomplete;
            row.visual = vis;
            row.measure = measureSuggestion;
            row.draw = drawSuggestion;
            row.hitTestable = false;
            Emit(row, Modifier{}.fixedWidth(innerW).fixedHeight(rowH).padding(padX, 0.f));
        };

        if (isLoading) {
            if (props.loadingSlot) Box(Modifier{}.fixedWidth(innerW).padding(padX, 4.f), props.loadingSlot);
            else emitLine(loadingStr, false, true);
        }
        if (state.items.empty()) {
            if (!isLoading && !noMatchStr.empty()) emitLine(noMatchStr, true, false);
        } else {
            Scroll(ScrollProps{ .axis = Orientation::Vertical,
                                .offset = offset,
                                .contentExtent = total,
                                .onScroll = [st](float value) {
                                    st.mutate().offset = value;
                                    st.touch();
                                } },
                   Modifier{}.fixedWidth(innerW).fixedHeight(viewH), [&] {
                       Column(Modifier{}.fixedWidth(innerW), [&] {
                           for (size_t i = 0; i < state.items.size(); ++i) {
                               const Suggestion item = state.items[i];
                               const bool isActive = static_cast<int>(i) == state.active;
                               if (props.itemSlot) {
                                   Modifier rowMod = Modifier{}.minSize(innerW, rowH).fixedWidth(innerW).padding(padX, 4.f);
                                   applyCursor(rowMod, false);
                                   Key(static_cast<uint64_t>(i) + 1u, [&] {
                                       EmitSpec rowSpec;
                                       rowSpec.kind = ComponentKind::Autocomplete;
                                       rowSpec.layout = LayoutKind::Row;
                                       rowSpec.onEvent = [st, item, onSelect, onChange, i](Event& e) -> bool {
                                           if (e.type == EventType::PointerEnter &&
                                               st.peek().active != static_cast<int>(i)) {
                                               st.mutate().active = static_cast<int>(i);
                                               st.touch();
                                           }
                                           if (e.type != EventType::PointerDown || e.button != 0) return false;
                                           chooseSuggestion(st, item, onSelect, onChange);
                                           e.stop();
                                           return true;
                                       };
                                       Emit(rowSpec, std::move(rowMod), [&] { props.itemSlot(item, isActive); });
                                   });
                                   continue;
                               }
                               auto vis = std::make_shared<SuggestionVisual>();
                               vis->label = item.label.empty() ? item.value : item.label;
                               vis->query = state.query;
                               vis->active = isActive;
                               vis->highlight = props.highlightMatch;
                               Semantics optSem;
                               optSem.role = Role::Option;
                               optSem.label = vis->label;
                               optSem.selectable = true;
                               optSem.selected = vis->active;
                               optSem.setSize = static_cast<int32_t>(state.items.size());
                               optSem.posInSet = static_cast<int32_t>(i) + 1;
                               optSem.select = [st, item, onSelect, onChange] {
                                   chooseSuggestion(st, item, onSelect, onChange);
                               };
                               optSem.invoke = optSem.select;

                               EmitSpec row;
                               row.kind = ComponentKind::Autocomplete;
                               row.visual = vis;
                               row.measure = measureSuggestion;
                               row.draw = drawSuggestion;
                               row.interactionPaint = InteractionPaintPolicy::InstantOnly;
                               row.semantics = &optSem;
                               row.onEvent = [st, item, onSelect, onChange, i](Event& e) -> bool {
                                   if (e.type == EventType::PointerEnter &&
                                       st.peek().active != static_cast<int>(i)) {
                                       st.mutate().active = static_cast<int>(i);
                                       st.touch();
                                       return false;
                                   }
                                   if (e.type != EventType::PointerDown || e.button != 0) return false;
                                   chooseSuggestion(st, item, onSelect, onChange);
                                   e.stop();
                                   return true;
                               };
                               Modifier rowMod = Modifier{}.fixedWidth(innerW).fixedHeight(rowH).padding(padX, 0.f);
                               applyCursor(rowMod, false);
                               Key(static_cast<uint64_t>(i) + 1u, [&] { Emit(row, rowMod); });
                           }
                       });
                   });
        }

        if (props.footer) Box(Modifier{}.fixedWidth(innerW).padding(padX, 4.f), props.footer);
    });
}

}  // namespace el::ui
