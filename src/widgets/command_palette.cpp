// CommandPalette 实现：置顶模态弹出，支持 Scope 标签切换、模糊高亮、键盘快速导航与右侧可选预览。
#include "el/widgets/command_palette.h"

#include "el/core/input.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/input.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "shadow.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kRowH = 42.f;

struct ScoredCandidate {
    CommandCandidate item;
    int score = 0;
    std::vector<size_t> matchedChars;
};

bool isBoundaryChar(std::wstring_view s, size_t idx) {
    if (idx == 0) return true;
    const wchar_t prev = s[idx - 1];
    const wchar_t cur = s[idx];
    if (prev == L' ' || prev == L'_' || prev == L'-' || prev == L'/' || prev == L'\\' || prev == L'.' || prev == L':') {
        return true;
    }
    return std::iswlower(prev) && std::iswupper(cur);
}

// 宽字符模糊打分：支持连续前缀、驼峰/词首加分与子序列位置记录
bool fuzzyMatchWide(std::wstring_view pat, std::wstring_view text, int& outScore, std::vector<size_t>& outPos) {
    outPos.clear();
    if (pat.empty()) {
        outScore = 0;
        return true;
    }
    size_t pi = 0;
    int score = 0;
    int consecutive = 0;
    for (size_t ti = 0; ti < text.size() && pi < pat.size(); ++ti) {
        const wchar_t pc = static_cast<wchar_t>(std::towlower(pat[pi]));
        const wchar_t tc = static_cast<wchar_t>(std::towlower(text[ti]));
        if (pc == tc) {
            outPos.push_back(ti);
            score += 10;
            if (ti == 0) score += 16;
            if (isBoundaryChar(text, ti)) score += 14;
            if (consecutive > 0) score += 12 * consecutive;
            ++consecutive;
            ++pi;
        } else {
            consecutive = 0;
        }
    }
    if (pi < pat.size()) return false;
    score -= static_cast<int>(text.size() / 4);
    outScore = score;
    return true;
}

struct PalettePanelVisual : VisualBase {
    float radius = 10.f;
};

void drawPalettePanel(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PalettePanelVisual*>(raw);
    const bool dark = Theme::current().dark();
    detail::drawSoftShadow(c, v.bounds, v.radius, dark, detail::kModalShadow);
    c.fillRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBgCard));
    c.strokeRoundRect(v.bounds, v.radius, Tok::color(Tk::kColorBorderBase), Tok::number(Tk::kBorderWidth));
}

struct PaletteRowVisual : VisualBase {
    CommandCandidate item;
    std::vector<size_t> matchedChars;
    FontSpec titleFont;
    FontSpec subFont;
    bool selected = false;
};

void drawPaletteRow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PaletteRowVisual*>(raw);
    const float hoverT = std::clamp(v.hoverT, 0.f, 1.f);
    const Color primary = Tok::color(Tk::kColorPrimary);
    if (v.selected) {
        c.fillRoundRect(Rect{ v.bounds.x + 4.f, v.bounds.y + 1.f,
                              std::max(0.f, v.bounds.w - 8.f), std::max(0.f, v.bounds.h - 2.f) },
                        6.f, primary.withAlpha(0.15f));
    } else if (hoverT > 0.01f) {
        c.fillRoundRect(Rect{ v.bounds.x + 4.f, v.bounds.y + 1.f,
                              std::max(0.f, v.bounds.w - 8.f), std::max(0.f, v.bounds.h - 2.f) },
                        6.f, Tok::color(Tk::kColorBgHover).withAlpha(hoverT));
    }

    float x = v.bounds.x + 14.f;
    if (!v.item.iconName.empty()) {
        c.drawSvg(SvgRef{ v.item.iconName.c_str() },
                  Rect{ x, v.bounds.y + (v.bounds.h - 15.f) * 0.5f, 15.f, 15.f },
                  v.selected ? primary : Tok::color(Tk::kColorTextSecondary));
        x += 22.f;
    }

    float rightEdge = v.bounds.right() - 14.f;
    if (!v.item.shortcutHint.empty()) {
        const float sw = measureText(v.item.shortcutHint, v.subFont, kInfinity, false).w + 10.f;
        const Rect sr{ rightEdge - sw, v.bounds.y + (v.bounds.h - 20.f) * 0.5f, sw, 20.f };
        c.fillRoundRect(sr, 4.f, Tok::color(Tk::kColorBgPage));
        c.strokeRoundRect(sr, 4.f, Tok::color(Tk::kColorBorderBase), 1.f);
        paintText(c, v.item.shortcutHint, v.subFont, sr, Tok::color(Tk::kColorTextSecondary),
                  Align::Center, false, false);
        rightEdge -= (sw + 10.f);
    }

    const float textW = std::max(0.f, rightEdge - x);
    const Color fg = v.selected ? primary : Tok::color(Tk::kColorTextPrimary);
    if (!v.matchedChars.empty() && textW > 4.f) {
        const Rect titleRect = v.item.subtitle.empty()
                                   ? Rect{ x, v.bounds.y + (v.bounds.h - 20.f) * 0.5f, textW, 20.f }
                                   : Rect{ x, v.bounds.y + 4.f, textW, 18.f };
        const Color hlBg = primary.withAlpha(0.18f);
        size_t i = 0;
        while (i < v.matchedChars.size()) {
            const size_t runStart = v.matchedChars[i];
            size_t runEnd = runStart + 1;
            while (i + 1 < v.matchedChars.size() && v.matchedChars[i + 1] == runEnd) {
                ++i;
                ++runEnd;
            }
            if (runEnd <= v.item.title.size()) {
                const float x1 = runStart == 0 ? 0.f : measureText(v.item.title.substr(0, runStart), v.titleFont, kInfinity, false).w;
                const float x2 = measureText(v.item.title.substr(0, runEnd), v.titleFont, kInfinity, false).w;
                if (x1 < textW && x2 > x1) {
                    const float rx2 = std::min(textW, x2);
                    c.fillRoundRect(Rect{ x + x1 - 1.f, titleRect.y + 1.f, std::max(2.f, rx2 - x1 + 2.f), titleRect.h - 2.f },
                                    3.f, hlBg);
                }
            }
            ++i;
        }
    }
    if (v.item.subtitle.empty()) {
        paintText(c, v.item.title, v.titleFont, Rect{ x, v.bounds.y, textW, v.bounds.h },
                  fg, Align::Start, false, true);
    } else {
        paintText(c, v.item.title, v.titleFont, Rect{ x, v.bounds.y + 4.f, textW, 18.f },
                  fg, Align::Start, false, true);
        paintText(c, v.item.subtitle, v.subFont, Rect{ x, v.bounds.y + 22.f, textW, 16.f },
                  Tok::color(Tk::kColorTextSecondary), Align::Start, false, true);
    }
}

}  // namespace

struct PaletteQueryCache {
    bool valid = false;
    bool usedProvider = false;
    std::wstring query;
    std::string scope;
    uint64_t version = 0;
    const void* itemsPtr = nullptr;
    size_t itemsSize = 0;
    std::vector<ScoredCandidate> scored;
};

// 裁剪查询首尾空白并剥离 :line[:col] 后缀，用于给 queryProvider 候选项计算标题高亮字符下标
std::wstring highlightTokenFromQuery(std::wstring_view q) {
    size_t b = 0, e = q.size();
    while (b < e && std::iswspace(q[b])) ++b;
    while (e > b && std::iswspace(q[e - 1])) --e;
    std::wstring_view trimmed = q.substr(b, e - b);
    const size_t colon = trimmed.find(L':');
    if (colon != std::wstring_view::npos && colon + 1 < trimmed.size() &&
        trimmed[colon + 1] != L':') {
        trimmed = trimmed.substr(0, colon);
    }
    const size_t dbl = trimmed.rfind(L"::");
    if (dbl != std::wstring_view::npos && dbl + 2 < trimmed.size()) {
        trimmed = trimmed.substr(dbl + 2);
    }
    return std::wstring(trimmed);
}

void CommandPalette(const CommandPaletteProps& props) {
    auto query = UseState<std::wstring>(std::wstring{});
    auto activeIdx = UseState<int>(0);
    auto scrollY = UseState<float>(0.f);
    auto localScope = UseState<std::string>(props.activeScopeId);
    auto wasOpen = UseState<bool>(false);
    auto cache = UseMemo<std::shared_ptr<PaletteQueryCache>>(0, [] {
        return std::make_shared<PaletteQueryCache>();
    });

    PresenceSpec pspec;
    pspec.enterMs = 150;
    pspec.exitMs = 100;
    pspec.enterCurve = Easing::EmphasizedDecel;
    pspec.exitCurve = Easing::EmphasizedAccel;
    pspec.useSpringEnter = true;
    pspec.enterSpring = SpringSpec::snappy();
    const PresenceState ps = UsePresence(props.open, pspec);

    if (!ps.mounted) {
        if (wasOpen.peek()) {
            wasOpen.mutate() = false;
            query.mutate().clear();
            activeIdx.mutate() = 0;
            scrollY.mutate() = 0.f;
            cache->valid = false;
            cache->scored.clear();
        }
        return;
    }
    if (!wasOpen.peek()) {
        wasOpen.mutate() = true;
        query.mutate().clear();
        activeIdx.mutate() = 0;
        scrollY.mutate() = 0.f;
        localScope.mutate() = props.activeScopeId;
        cache->valid = false;
    }

    const std::string curScope = props.activeScopeId.empty() ? localScope.get() : props.activeScopeId;
    const std::wstring curQuery = query.get();
    const bool useProvider = static_cast<bool>(props.queryProvider);
    const void* itemsPtr = props.items ? static_cast<const void*>(props.items->data()) : nullptr;
    const size_t itemsSize = props.items ? props.items->size() : 0;

    // 仅在查询词/Scope/数据源版本变化时重算候选，悬停移动与滚动直接复用缓存（零全表扫描）
    const bool cacheHit = cache->valid && cache->usedProvider == useProvider && cache->query == curQuery &&
                          cache->scope == curScope && cache->version == props.queryVersion &&
                          (useProvider || (cache->itemsPtr == itemsPtr && cache->itemsSize == itemsSize));
    if (!cacheHit) {
        cache->valid = true;
        cache->usedProvider = useProvider;
        cache->query = curQuery;
        cache->scope = curScope;
        cache->version = props.queryVersion;
        cache->itemsPtr = itemsPtr;
        cache->itemsSize = itemsSize;
        cache->scored.clear();

        if (useProvider) {
            std::vector<CommandCandidate> raw;
            props.queryProvider(curQuery, curScope, raw);
            if (raw.size() > 80) raw.resize(80);
            cache->scored.reserve(raw.size());
            const std::wstring hlQuery = highlightTokenFromQuery(curQuery);
            std::vector<size_t> pos;
            for (auto& it : raw) {
                pos.clear();
                int s = 0;
                if (!hlQuery.empty()) fuzzyMatchWide(hlQuery, it.title, s, pos);
                cache->scored.push_back(ScoredCandidate{ std::move(it), s + it.boost, pos });
            }
        } else if (props.items) {
            const bool matchAllScopes = curScope.empty() || curScope == "all";
            cache->scored.reserve(props.items->size());
            std::vector<size_t> pos;
            for (const auto& it : *props.items) {
                if (!matchAllScopes && !it.scopeId.empty() && it.scopeId != curScope) continue;
                int s = 0;
                if (fuzzyMatchWide(curQuery, it.title, s, pos)) {
                    cache->scored.push_back(ScoredCandidate{ it, s + it.boost, pos });
                } else if (fuzzyMatchWide(curQuery, it.subtitle, s, pos)) {
                    cache->scored.push_back(ScoredCandidate{ it, s + it.boost - 20, {} });
                }
            }
            std::stable_sort(cache->scored.begin(), cache->scored.end(),
                             [](const ScoredCandidate& a, const ScoredCandidate& b) { return a.score > b.score; });
            if (cache->scored.size() > 80) cache->scored.resize(80);
        }
    }
    const auto& scored = cache->scored;

    const int n = static_cast<int>(scored.size());
    const int sel = n > 0 ? std::clamp(activeIdx.get(), 0, n - 1) : 0;
    const float bodyH = std::min(props.maxListHeight, std::max(72.f, static_cast<float>(n) * kRowH + 12.f));
    const float contentH = std::max(bodyH, static_cast<float>(n) * kRowH + 8.f);
    const float maxScroll = std::max(0.f, contentH - bodyH);
    const float curScroll = std::clamp(scrollY.get(), 0.f, maxScroll);
    auto ensureRowInView = [scrollY, bodyH, maxScroll](int idx) mutable {
        const float top = static_cast<float>(idx) * kRowH + 4.f;
        const float bot = top + kRowH;
        float sy = std::clamp(scrollY.peek(), 0.f, maxScroll);
        if (top - 4.f < sy) sy = std::max(0.f, top - 4.f);
        else if (bot + 4.f > sy + bodyH) sy = std::min(maxScroll, bot + 4.f - bodyH);
        scrollY.set(sy);
    };

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDialog));
    os.placement = Placement::TopCenter;
    os.margin = 64.f;
    os.dismissOnOutsideClick = true;
    os.onDismiss = props.onDismiss;

    auto pvis = std::make_shared<PalettePanelVisual>();
    pvis->radius = 10.f;

    EmitSpec panel;
    panel.layout = LayoutKind::Column;
    panel.visual = pvis;
    panel.draw = drawPalettePanel;
    panel.captureKeys = true;

    const bool hasPreview = static_cast<bool>(props.previewSlot) && n > 0;
    const float panelW = hasPreview ? std::max(props.width, 820.f) : props.width;
    const Color border = Tok::color(Tk::kColorBorderBase);

    EmitOverlay(
        os, panel,
        Mod().fixedWidth(panelW).clipContent()
             .opacity(ps.opacity)
             .translate(0.f, -8.f * (1.f - ps.progress))
             .scale(0.97f + 0.03f * ps.progress, 0.97f + 0.03f * ps.progress),
        [&] {
        // Scope 标签栏（IDEA 风格：底部 2.5px 主色高亮线 + 快捷键角标 + Tab 切换）
        if (props.scopes && !props.scopes->empty()) {
            const auto& scopes = *props.scopes;
            Row(Mod().fixedHeight(34.f).fillMaxWidth().padding(10.f, 0.f).alignItems(Align::Center).gapSize(4.f),
                [&] {
                    FontSpec sf = Tok::font(Tk::kFontBase);
                    sf.size = Tok::number(Tk::kFontSizeXs);
                    FontSpec hf = sf;
                    hf.size = std::max(10.f, sf.size - 1.5f);
                    for (const auto& sc : scopes) {
                        const bool isAct = (sc.id == curScope);
                        sf.weight = isAct ? 600 : 400;
                        Column(Mod().fillMaxHeight().cursorShape(CursorShape::Hand).alignItems(Align::Center),
                               [id = sc.id, localScope, activeIdx, scrollY, cb = props.onScopeChange](Event& e) mutable -> bool {
                                   if (e.type == EventType::PointerDown && e.button == 0) {
                                       localScope.set(id);
                                       activeIdx.set(0);
                                       scrollY.set(0.f);
                                       if (cb) cb(id);
                                       e.stop();
                                       return true;
                                   }
                                   return false;
                               },
                               [&] {
                                   Row(Mod().growWeight(1.f).padding(8.f, 0.f).alignItems(Align::Center).gapSize(5.f), [&] {
                                       Text(TextProps{ .content = sc.label,
                                                       .color = isAct ? Tk::kColorTextPrimary : Tk::kColorTextSecondary,
                                                       .wrap = false,
                                                       .fontSpec = &sf });
                                       if (!sc.shortcutHint.empty()) {
                                           Text(TextProps{ .content = sc.shortcutHint,
                                                           .color = Tk::kColorTextPlaceholder,
                                                           .wrap = false,
                                                           .fontSpec = &hf });
                                       }
                                   });
                                   Box(Mod().fillMaxWidth().fixedHeight(2.5f).radius(1.25f)
                                           .background(isAct ? Tok::color(Tk::kColorPrimary) : Color{ 0u }));
                               });
                    }
                    if (props.headerRightSlot) {
                        Box(Mod().growWeight(1.f));
                        props.headerRightSlot();
                    }
                });
            Box(Mod().fixedHeight(1.f).fillMaxWidth().background(border));
        }

        // 搜索输入区（提前拷贝 scope ID 列表，禁止在回调中捕获悬垂的 props.scopes 裸指针）
        std::vector<std::string> scopeIds;
        if (props.scopes) {
            scopeIds.reserve(props.scopes->size());
            for (const auto& sc : *props.scopes) scopeIds.push_back(sc.id);
        }
        Box(Mod().fillMaxWidth().padding(8.f, 6.f), [&] {
            Input(InputProps{
                      .value = curQuery,
                      .placeholder = props.placeholder,
                      .onChange = [query, activeIdx, scrollY](std::wstring v) mutable {
                          query.set(std::move(v));
                          activeIdx.set(0);
                          scrollY.set(0.f);
                      },
                      .onSubmit = [n, sel, scored, onSelect = props.onSelect, onDismiss = props.onDismiss]() {
                          if (n > 0 && sel < n && onSelect) onSelect(scored[static_cast<size_t>(sel)].item);
                          if (onDismiss) onDismiss();
                      },
                      .prefixIcon = L"search",
                      .size = ControlSize::Md,
                      .onKeyDown = [n, sel, activeIdx, scrollY, ensureRowInView,
                                    onDismiss = props.onDismiss, onScopeChange = props.onScopeChange,
                                    scopeIds = std::move(scopeIds), localScope, curScope](Event& ev) mutable -> bool {
                          if (ev.vk == Key::kEscape) {
                              if (onDismiss) onDismiss();
                              ev.stop();
                              return true;
                          }
                          if (ev.vk == Key::kDown && n > 0) {
                              const int nxt = (sel + 1) % n;
                              activeIdx.set(nxt);
                              ensureRowInView(nxt);
                              ev.stop();
                              return true;
                          }
                          if (ev.vk == Key::kUp && n > 0) {
                              const int prv = (sel - 1 + n) % n;
                              activeIdx.set(prv);
                              ensureRowInView(prv);
                              ev.stop();
                              return true;
                          }
                          if (ev.vk == Key::kTab && !scopeIds.empty()) {
                              size_t curIdx = 0;
                              for (size_t k = 0; k < scopeIds.size(); ++k) {
                                  if (scopeIds[k] == curScope) { curIdx = k; break; }
                              }
                              const size_t nextIdx = ev.shift
                                                         ? ((curIdx + scopeIds.size() - 1) % scopeIds.size())
                                                         : ((curIdx + 1) % scopeIds.size());
                              const std::string& nxt = scopeIds[nextIdx];
                              localScope.set(nxt);
                              activeIdx.set(0);
                              scrollY.set(0.f);
                              if (onScopeChange) onScopeChange(nxt);
                              ev.stop();
                              return true;
                          }
                          return false;
                      },
                      .borderless = true,
                      .focusRing = false,
                      .autoFocus = true },
                  Mod().fillMaxWidth());
        });
        Box(Mod().fixedHeight(1.f).fillMaxWidth().background(border));

        // 候选列表 + 可选预览栏
        Row(Mod().fillMaxWidth().fixedHeight(bodyH).clipContent(), [&] {
            Scroll(ScrollProps{ .axis = Orientation::Vertical,
                                .offset = curScroll,
                                .contentExtent = contentH,
                                .onScroll = [scrollY](float v) mutable { scrollY.set(v); } },
                   Mod().growWeight(1.f).fillMaxHeight(),
                   [&] {
                       Column(Mod().fillMaxWidth().padding(4.f), [&] {
                           if (n == 0) {
                               const std::wstring_view emptyLabel =
                                   !props.emptyText.empty() ? props.emptyText : std::wstring_view(locale().noMatch);
                               Box(Mod().fillMaxWidth().fixedHeight(56.f).alignItems(Align::Center)
                                        .justifyContent(Justify::Center),
                                   [&] { Text(TextProps{ .content = emptyLabel, .color = Tk::kColorTextPlaceholder }); });
                           } else {
                               FontSpec tf = Tok::font(Tk::kFontBase);
                               tf.size = Tok::number(Tk::kFontSizeSm);
                               FontSpec sf = tf;
                               sf.size = Tok::number(Tk::kFontSizeXs);
                               for (int i = 0; i < n; ++i) {
                                   const auto& sc = scored[static_cast<size_t>(i)];
                                   auto rvis = std::make_shared<PaletteRowVisual>();
                                   rvis->item = sc.item;
                                   rvis->matchedChars = sc.matchedChars;
                                   rvis->titleFont = tf;
                                   rvis->subFont = sf;
                                   rvis->selected = (i == sel);

                                   EmitSpec sp;
                                   sp.visual = rvis;
                                   sp.draw = drawPaletteRow;
                                   sp.interactionPaint = InteractionPaintPolicy::Animated;
                                   sp.onEvent = [item = sc.item, i, activeIdx, onSelect = props.onSelect,
                                                 onDismiss = props.onDismiss](Event& ev) mutable -> bool {
                                       if (ev.type == EventType::PointerEnter) {
                                           if (activeIdx.peek() != i) activeIdx.set(i);
                                           return false;
                                       }
                                       if (ev.type == EventType::PointerDown && ev.button == 0) {
                                           if (onSelect) onSelect(item);
                                           if (onDismiss) onDismiss();
                                           ev.stop();
                                           return true;
                                       }
                                       return false;
                                   };
                                   Emit(sp, Mod().fillMaxWidth().fixedHeight(kRowH).cursorShape(CursorShape::Hand));
                               }
                           }
                       });
                   });

            if (hasPreview) {
                Box(Mod().fixedWidth(1.f).fillMaxHeight().background(border));
                Box(Mod().fixedWidth(panelW * 0.44f).fillMaxHeight().padding(10.f).clipContent(),
                    [&] { props.previewSlot(scored[static_cast<size_t>(sel)].item); });
            }
        });
    });
}

}  // namespace el::ui
