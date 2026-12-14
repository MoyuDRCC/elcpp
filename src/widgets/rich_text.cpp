// RichText 实现：单节点本地布局缓存 + 跨片段自动折行/省略 + 圆角高亮底色 + 链接命中。
#include "el/widgets/rich_text.h"

#include "el/core/theme.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace el::ui {
namespace {

constexpr float kPillPadX = 2.5f;
constexpr float kPillRadius = 3.f;

struct PlacedRun {
    std::wstring text;
    std::unique_ptr<TextLayout> layout;
    FontSpec font;
    Color fg;
    Color bg;
    bool underline = false;
    std::wstring linkKey;
    Rect localRect{};   // 相对内容区左上角的绘制与命中矩形
    float baseline = 0.f;
};

struct RichLayoutCache {
    uint64_t hash = 0;
    float maxWidth = -1.f;
    float dpi = 0.f;
    Size totalSize{};
    int lineCount = 0;
    std::vector<PlacedRun> runs;

    // 交互态：悬停与按下的链接标识，仅触发局部重绘（零重组）
    std::wstring hoveredLink;
    std::wstring pressedLink;
    Rect lastContent{};
    float lastYOffset = 0.f;
};

struct RichTextVisual : VisualBase {
    std::vector<RichSpan> spans;
    std::wstring fontFamily;
    FontSpec baseFont;
    Color defaultFg;
    Color linkFg;
    bool wrap = true;
    bool ellipsis = false;
    uint64_t contentHash = 0;
    std::shared_ptr<RichLayoutCache> cache;
};

void hashCombine(uint64_t& h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
}

void hashWString(uint64_t& h, std::wstring_view s) {
    hashCombine(h, static_cast<uint64_t>(s.size()));
    for (wchar_t ch : s) {
        h ^= static_cast<uint64_t>(ch);
        h *= 1099511628211ull;
    }
}

uint64_t computeContentHash(const std::vector<RichSpan>& spans, const FontSpec& font,
                            Color defaultFg, Color linkFg, bool wrap, bool ellipsis) {
    uint64_t h = 14695981039346656037ull;
    if (font.family) hashWString(h, font.family);
    hashCombine(h, static_cast<uint64_t>(std::lround(font.size * 100.f)));
    hashCombine(h, static_cast<uint64_t>(font.weight));
    hashCombine(h, static_cast<uint64_t>(std::lround(font.lineHeight * 100.f)));
    hashCombine(h, static_cast<uint64_t>(std::lround(font.letterSpacing * 100.f)));
    hashCombine(h, static_cast<uint64_t>(font.italic ? 1 : 0));
    hashCombine(h, static_cast<uint64_t>(defaultFg.argb));
    hashCombine(h, static_cast<uint64_t>(linkFg.argb));
    hashCombine(h, static_cast<uint64_t>((wrap ? 1 : 0) | (ellipsis ? 2 : 0)));
    hashCombine(h, static_cast<uint64_t>(spans.size()));
    for (const auto& sp : spans) {
        hashWString(h, sp.text);
        hashCombine(h, static_cast<uint64_t>(sp.fg.argb));
        hashCombine(h, static_cast<uint64_t>(sp.bg.argb));
        hashCombine(h, static_cast<uint64_t>((sp.bold ? 1 : 0) | (sp.italic ? 2 : 0) | (sp.underline ? 4 : 0)));
        hashWString(h, sp.linkKey);
    }
    return h;
}

FontSpec resolveSpanFont(const FontSpec& base, const RichSpan& sp) {
    FontSpec f = base;
    if (sp.bold) f.weight = std::max(f.weight, 700);
    if (sp.italic) f.italic = true;
    return f;
}

float defaultLineHeight(const FontSpec& base) {
    if (base.lineHeight > 0.f) return base.lineHeight;
    const TextMetrics m = shaper().measure(L"Ag", base, kInfinity, false);
    return m.height > 0.f ? m.height : std::ceil(base.size * 1.35f);
}

// 避免在 UTF-16 代理对中间切断
size_t firstCodepointLen(std::wstring_view s) {
    if (s.empty()) return 0;
    if constexpr (sizeof(wchar_t) == 2) {
        const uint16_t u = static_cast<uint16_t>(s[0]);
        if (u >= 0xD800u && u <= 0xDBFFu && s.size() >= 2) return 2;
    }
    return 1;
}

size_t alignNotMidSurrogate(std::wstring_view s, size_t idx) {
    if (idx == 0 || idx >= s.size()) return idx;
    if constexpr (sizeof(wchar_t) == 2) {
        const uint16_t u = static_cast<uint16_t>(s[idx]);
        if (u >= 0xDC00u && u <= 0xDFFFu) return idx - 1;
    }
    return idx;
}

bool isBreakAfterChar(wchar_t ch) {
    if (ch == L' ' || ch == L'\t' || ch == L'/' || ch == L'\\' || ch == L'-') return true;
    const uint32_t u = static_cast<uint32_t>(ch);
    return (u >= 0x2E80u && u <= 0x9FFFu) || (u >= 0xAC00u && u <= 0xD7AFu) || (u >= 0xF900u && u <= 0xFAFFu);
}

// 在给定宽度上限内切出最长前缀；复用外部已构造的 fullLayout 避免重复排版
size_t fitPrefixLength(const std::wstring& s, const FontSpec& font, float availW,
                       bool allowBreakWord, bool preferWordBreak, bool forceAtLeastOne = false,
                       const TextLayout* existingFull = nullptr) {
    if (s.empty()) return 0;
    if (availW <= 0.f) return forceAtLeastOne ? firstCodepointLen(s) : 0u;

    std::unique_ptr<TextLayout> ownedFull;
    const TextLayout* full = existingFull;
    if (!full) {
        ownedFull = shaper().createLayout(s, font, kInfinity, false, false);
        full = ownedFull.get();
    }
    if (!full) return s.size();
    if (full->width() <= availW + 0.5f) return s.size();

    int cut = shaper().hitTest(*full, Point{ availW, full->height() * 0.5f });
    cut = static_cast<int>(alignNotMidSurrogate(s, static_cast<size_t>(std::clamp(cut, 0, static_cast<int>(s.size())))));
    while (cut > 0) {
        const TextMetrics m = shaper().measure(s.substr(0, static_cast<size_t>(cut)), font, kInfinity, false);
        if (m.width <= availW + 0.5f) break;
        cut = static_cast<int>(alignNotMidSurrogate(s, static_cast<size_t>(cut - 1)));
    }
    if (cut == 0) return forceAtLeastOne ? firstCodepointLen(s) : 0u;

    if (preferWordBreak && cut < static_cast<int>(s.size())) {
        for (int i = cut; i > 0; --i) {
            if (isBreakAfterChar(s[static_cast<size_t>(i - 1)])) {
                return static_cast<size_t>(i);
            }
        }
    }
    return allowBreakWord ? static_cast<size_t>(cut) : 0u;
}

// 单行省略：截断末尾（必要时回退已有片段）确保 "…" 严丝合缝落在 effectiveMaxW 内
void appendSingleLineEllipsis(std::vector<PlacedRun>& runs, float& curX, float& curLineH, float curY,
                              float baseLineH, float maxW, const std::wstring& seg, const FontSpec& font,
                              Color fg, Color bg, bool underline, const std::wstring& linkKey) {
    const float bgPad = bg.a() > 0 ? kPillPadX : 0.f;
    const TextMetrics ellM = shaper().measure(L"…", font, kInfinity, false);
    const float avail = maxW - curX - bgPad * 2.f;

    if (avail >= ellM.width) {
        const size_t keep = fitPrefixLength(seg, font, avail - ellM.width, true, false);
        std::wstring out = seg.substr(0, keep);
        while (!out.empty() && out.back() == L' ') out.pop_back();
        out.push_back(L'…');
        if (auto ellLay = shaper().createLayout(out, font, kInfinity, false, false)) {
            PlacedRun pr;
            pr.text = std::move(out);
            pr.localRect = Rect{ curX + bgPad, curY, ellLay->width(), std::max(ellLay->height(), baseLineH) };
            pr.baseline = ellLay->baseline();
            pr.layout = std::move(ellLay);
            pr.font = font;
            pr.fg = fg;
            pr.bg = bg;
            pr.underline = underline;
            pr.linkKey = linkKey;
            curX += pr.localRect.w + bgPad * 2.f;
            curLineH = std::max(curLineH, pr.localRect.h);
            runs.push_back(std::move(pr));
        }
        return;
    }

    // 剩余空间连 "…" 都放不下时，回退裁剪前序已放片段以容纳省略号
    while (!runs.empty()) {
        PlacedRun prev = std::move(runs.back());
        runs.pop_back();
        const float prevPad = prev.bg.a() > 0 ? kPillPadX : 0.f;
        const float startX = prev.localRect.x - prevPad;
        const TextMetrics prevEll = shaper().measure(L"…", prev.font, kInfinity, false);
        const float room = maxW - startX - prevPad * 2.f;
        if (room >= prevEll.width || runs.empty()) {
            const size_t keep = (room > prevEll.width)
                                    ? fitPrefixLength(prev.text, prev.font, room - prevEll.width, true, false)
                                    : 0u;
            std::wstring out = prev.text.substr(0, keep);
            while (!out.empty() && out.back() == L' ') out.pop_back();
            out.push_back(L'…');
            if (auto lay = shaper().createLayout(out, prev.font, kInfinity, false, false)) {
                prev.text = std::move(out);
                prev.localRect.w = lay->width();
                prev.localRect.h = std::max(lay->height(), baseLineH);
                prev.baseline = lay->baseline();
                prev.layout = std::move(lay);
                curX = startX + prev.localRect.w + prevPad * 2.f;
                runs.push_back(std::move(prev));
            }
            return;
        }
        curX = startX;
    }
}

// 统一构建行内布局缓存：测量与绘制共用同一套 PlacedRun 几何
void ensureLayout(const RichTextVisual& v, float constraintW) {
    auto& cache = *v.cache;
    const float effectiveMaxW = (v.wrap || v.ellipsis) && std::isfinite(constraintW) && constraintW < 1e6f
                                    ? std::max(1.f, constraintW)
                                    : kInfinity;
    const float curDpi = currentWindow() ? currentWindow()->dpi() : 96.f;
    if (cache.hash == v.contentHash && std::abs(cache.maxWidth - effectiveMaxW) < 0.5f &&
        std::abs(cache.dpi - curDpi) < 0.1f) {
        return;
    }

    cache.hash = v.contentHash;
    cache.maxWidth = effectiveMaxW;
    cache.dpi = curDpi;
    cache.runs.clear();

    const float baseLineH = defaultLineHeight(v.baseFont);
    if (v.spans.empty()) {
        cache.totalSize = Size{ 0.f, baseLineH };
        cache.lineCount = 1;
        return;
    }

    float curX = 0.f;
    float curY = 0.f;
    float curLineH = baseLineH;
    float maxLineW = 0.f;
    int lines = 1;
    size_t lineStartRun = 0;

    auto finishLine = [&] {
        for (size_t i = lineStartRun; i < cache.runs.size(); ++i) {
            auto& r = cache.runs[i];
            const float dy = std::max(0.f, (curLineH - r.localRect.h) * 0.5f);
            r.localRect.y = curY + dy;
        }
        maxLineW = std::max(maxLineW, curX);
        curX = 0.f;
        curY += curLineH;
        curLineH = baseLineH;
        lineStartRun = cache.runs.size();
    };

    bool truncated = false;
    for (const auto& sp : v.spans) {
        if (truncated) break;
        if (sp.text.empty()) continue;

        const FontSpec font = resolveSpanFont(v.baseFont, sp);
        const Color fg = (sp.fg.a() > 0) ? sp.fg : (sp.linkKey.empty() ? v.defaultFg : v.linkFg);
        const float bgPad = sp.bg.a() > 0 ? kPillPadX : 0.f;

        // 单行省略模式下把换行符视作空格，确保严格单行不折行
        std::wstring normalized;
        const std::wstring* srcText = &sp.text;
        if (!v.wrap && v.ellipsis && sp.text.find(L'\n') != std::wstring::npos) {
            normalized = sp.text;
            std::replace(normalized.begin(), normalized.end(), L'\n', L' ');
            srcText = &normalized;
        }

        size_t pos = 0;
        while (pos <= srcText->size() && !truncated) {
            const size_t nl = v.wrap ? srcText->find(L'\n', pos) : std::wstring::npos;
            const bool hasNl = (nl != std::wstring::npos);
            std::wstring seg = hasNl ? srcText->substr(pos, nl - pos) : srcText->substr(pos);

            while (!seg.empty() && !truncated) {
                auto fullLayout = shaper().createLayout(seg, font, kInfinity, false, false);
                if (!fullLayout) break;
                const float runW = fullLayout->width();
                const float runH = std::max(fullLayout->height(), baseLineH);
                const float needW = runW + bgPad * 2.f;

                if (!std::isfinite(effectiveMaxW) || curX + needW <= effectiveMaxW + 0.5f) {
                    PlacedRun pr;
                    pr.text = std::move(seg);
                    pr.layout = std::move(fullLayout);
                    pr.font = font;
                    pr.fg = fg;
                    pr.bg = sp.bg;
                    pr.underline = sp.underline;
                    pr.linkKey = sp.linkKey;
                    pr.localRect = Rect{ curX + bgPad, curY, runW, runH };
                    pr.baseline = pr.layout->baseline();
                    cache.runs.push_back(std::move(pr));
                    curX += needW;
                    curLineH = std::max(curLineH, runH);
                    break;
                }

                if (!v.wrap) {
                    if (v.ellipsis) {
                        appendSingleLineEllipsis(cache.runs, curX, curLineH, curY, baseLineH, effectiveMaxW,
                                                 seg, font, fg, sp.bg, sp.underline, sp.linkKey);
                        truncated = true;
                        break;
                    }
                    PlacedRun pr;
                    pr.text = std::move(seg);
                    pr.localRect = Rect{ curX + bgPad, curY, runW, runH };
                    pr.baseline = fullLayout->baseline();
                    pr.layout = std::move(fullLayout);
                    pr.font = font;
                    pr.fg = fg;
                    pr.bg = sp.bg;
                    pr.underline = sp.underline;
                    pr.linkKey = sp.linkKey;
                    cache.runs.push_back(std::move(pr));
                    curX += needW;
                    curLineH = std::max(curLineH, runH);
                    break;
                }

                // 自动折行：复用 fullLayout 切分前缀；行首强制至少推进一个完整码点防止窄容器死循环
                const float avail = effectiveMaxW - curX - bgPad * 2.f;
                const bool atLineStart = (curX <= 0.5f);
                size_t take = fitPrefixLength(seg, font, avail, atLineStart, true, atLineStart, fullLayout.get());
                if (take == 0 && !atLineStart) {
                    finishLine();
                    ++lines;
                    continue;
                }
                if (take == 0) take = firstCodepointLen(seg);

                std::wstring head = seg.substr(0, take);
                seg.erase(0, take);
                if (!seg.empty() && seg.front() == L' ') seg.erase(0, 1);

                auto headLayout = shaper().createLayout(head, font, kInfinity, false, false);
                if (headLayout) {
                    const float hw = headLayout->width();
                    const float hh = std::max(headLayout->height(), baseLineH);
                    PlacedRun pr;
                    pr.text = std::move(head);
                    pr.localRect = Rect{ curX + bgPad, curY, hw, hh };
                    pr.baseline = headLayout->baseline();
                    pr.layout = std::move(headLayout);
                    pr.font = font;
                    pr.fg = fg;
                    pr.bg = sp.bg;
                    pr.underline = sp.underline;
                    pr.linkKey = sp.linkKey;
                    cache.runs.push_back(std::move(pr));
                    curX += hw + bgPad * 2.f;
                    curLineH = std::max(curLineH, hh);
                }
                if (!seg.empty()) {
                    finishLine();
                    ++lines;
                }
            }

            if (hasNl && !truncated) {
                finishLine();
                ++lines;
                pos = nl + 1;
            } else {
                break;
            }
        }
    }

    finishLine();
    cache.totalSize = Size{ maxLineW, std::max(baseLineH, curY) };
    cache.lineCount = lines;
}

Size measureRichText(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const RichTextVisual*>(raw);
    ensureLayout(v, c.maxW);
    return v.cache->totalSize;
}

void drawRichText(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const RichTextVisual*>(raw);
    ensureLayout(v, v.content.w);
    auto& cache = *v.cache;

    const bool centerV = (cache.lineCount <= 1 && v.content.h > cache.totalSize.h);
    const float yOffset = centerV ? (v.content.h - cache.totalSize.h) * 0.5f : 0.f;
    cache.lastContent = v.content;
    cache.lastYOffset = yOffset;

    c.pushClip(v.content);
    for (const auto& run : cache.runs) {
        if (!run.layout) continue;
        const float x = std::floor(v.content.x + run.localRect.x);
        const float y = std::floor(v.content.y + yOffset + run.localRect.y);

        if (run.bg.a() > 0) {
            const Rect pill{ x - kPillPadX, y + 1.f, run.localRect.w + kPillPadX * 2.f,
                             std::max(1.f, run.localRect.h - 2.f) };
            c.fillRoundRect(pill, kPillRadius, run.bg);
        }
        c.drawText(*run.layout, Point{ x, y }, run.fg);

        const bool hoverLink = !run.linkKey.empty() && run.linkKey == cache.hoveredLink;
        if (run.underline || hoverLink) {
            const float uy = std::floor(y + (run.baseline > 0.f ? run.baseline + 2.f : run.localRect.h - 2.f)) + 0.5f;
            c.drawLine(Point{ x, uy }, Point{ x + run.localRect.w, uy }, run.fg, 1.f);
        }
    }
    c.popClip();
}

std::wstring hitTestLink(const RichLayoutCache& cache, Point winPos) {
    const float lx = winPos.x - cache.lastContent.x;
    const float ly = winPos.y - (cache.lastContent.y + cache.lastYOffset);
    for (const auto& run : cache.runs) {
        if (run.linkKey.empty()) continue;
        if (lx >= run.localRect.x - 1.f && lx <= run.localRect.right() + 1.f &&
            ly >= run.localRect.y && ly <= run.localRect.bottom()) {
            return run.linkKey;
        }
    }
    return {};
}

}  // namespace

void RichText(const RichTextProps& props, Modifier m) {
    auto cache = UseMemo<std::shared_ptr<RichLayoutCache>>(0, [] { return std::make_shared<RichLayoutCache>(); });

    auto vis = std::make_shared<RichTextVisual>();
    if (props.spans) vis->spans = *props.spans;
    vis->baseFont = props.fontSpec ? *props.fontSpec : Tok::font(Tk::kFontBase);
    if (vis->baseFont.family) {
        vis->fontFamily = vis->baseFont.family;
        vis->baseFont.family = vis->fontFamily.c_str();
    }
    vis->defaultFg = Tok::color(props.defaultColor);
    vis->linkFg = Tok::color(Tk::kColorPrimary);
    vis->wrap = props.wrap;
    vis->ellipsis = props.ellipsis;
    vis->contentHash = computeContentHash(vis->spans, vis->baseFont, vis->defaultFg, vis->linkFg,
                                          vis->wrap, vis->ellipsis);
    vis->cache = cache;

    bool hasAnyLink = false;
    std::wstring plainText;
    for (const auto& sp : vis->spans) {
        if (!sp.linkKey.empty()) hasAnyLink = true;
        plainText += sp.text;
    }

    Semantics sem;
    sem.role = Role::Text;
    sem.label = std::move(plainText);

    EmitSpec spec;
    spec.kind = ComponentKind::RichText;
    spec.semantics = &sem;
    spec.visual = vis;
    spec.measure = measureRichText;
    spec.draw = drawRichText;

    if (hasAnyLink) {
        spec.onEvent = [cache, onLinkClick = props.onLinkClick](Event& e) -> bool {
            if (e.type == EventType::PointerMove) {
                std::wstring hit = hitTestLink(*cache, e.windowPos);
                // 仅命中链接时覆盖为手型光标，未命中时保留内核基于祖先容器设置的光标
                if (!hit.empty()) {
                    if (Window* w = currentWindow()) w->setCursor(CursorShape::Hand);
                }
                if (hit != cache->hoveredLink) {
                    cache->hoveredLink = std::move(hit);
                    requestRedraw();
                }
                return false;
            }
            if (e.type == EventType::PointerLeave) {
                if (!cache->hoveredLink.empty()) {
                    cache->hoveredLink.clear();
                    requestRedraw();
                }
                cache->pressedLink.clear();
                return false;
            }
            if (e.type == EventType::PointerDown && e.button == 0) {
                std::wstring hit = hitTestLink(*cache, e.windowPos);
                if (!hit.empty()) {
                    cache->pressedLink = std::move(hit);
                    e.stop();
                    return true;
                }
                return false;
            }
            if (e.type == EventType::PointerUp && e.button == 0) {
                if (!cache->pressedLink.empty()) {
                    const std::wstring hit = hitTestLink(*cache, e.windowPos);
                    const std::wstring pressed = std::move(cache->pressedLink);
                    cache->pressedLink.clear();
                    if (!hit.empty() && hit == pressed && onLinkClick) {
                        auto cb = onLinkClick;
                        cb(hit);
                    }
                    e.stop();
                    return true;
                }
                return false;
            }
            return false;
        };
    }

    Emit(spec, std::move(m));
}

}  // namespace el::ui
