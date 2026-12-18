// RichText 实现：单节点本地布局缓存 + 跨片段自动折行/省略 + 圆角高亮底色 + 链接命中 + 文本选择。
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
    int linkId = 0;         // 同一次逻辑链接（含折行后的多个片段）共享；不同出现位置各自独立
    size_t textStart = 0;   // 本片段在完整纯文本中的起始 UTF-16 偏移（用于选区映射）
    Rect localRect{};       // 相对内容区左上角的绘制与命中矩形
    float baseline = 0.f;
};

struct RichLayoutCache {
    uint64_t hash = 0;
    float maxWidth = -1.f;
    float dpi = 0.f;
    Size totalSize{};
    int lineCount = 0;
    std::wstring plainText;   // 完整原文（选区复制与全选范围）
    std::vector<PlacedRun> runs;

    // 交互态：按逻辑链接 id 区分同一链接的多次出现，仅触发局部重绘（零重组）
    int hoveredLinkId = 0;
    int pressedLinkId = 0;
    int focusedLinkId = 0;
    int selFrom = -1;
    int selTo = -1;
    bool selecting = false;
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
        hashCombine(h, static_cast<uint64_t>((sp.bold ? 1 : 0) | (sp.italic ? 2 : 0) | (sp.underline ? 4 : 0) |
                                              (sp.mono ? 8 : 0)));
        hashCombine(h, static_cast<uint64_t>(sp.weight));
        hashWString(h, sp.linkKey);
    }
    return h;
}

// 内容变化时重置全部交互态，避免旧选区或链接 id 作用到新文本
void resetRichInteraction(RichLayoutCache& cache) {
    cache.hoveredLinkId = 0;
    cache.pressedLinkId = 0;
    cache.focusedLinkId = 0;
    cache.selecting = false;
    cache.selFrom = cache.selTo = -1;
}

FontSpec resolveSpanFont(const FontSpec& base, const RichSpan& sp) {
    FontSpec f = base;
    if (sp.bold) f.weight = std::max(f.weight, 700);
    if (sp.italic) f.italic = true;
    if (sp.mono) {
        const FontSpec& mono = Tok::font(Tk::kFontMono);
        f.family = mono.family;
    }
    if (sp.weight > 0) f.weight = sp.weight;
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
                              Color fg, Color bg, bool underline, const std::wstring& linkKey, size_t textStart,
                              int linkId) {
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
            pr.linkId = linkId;
            pr.textStart = textStart;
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

    const bool contentChanged = cache.hash != v.contentHash;
    cache.hash = v.contentHash;
    cache.maxWidth = effectiveMaxW;
    cache.dpi = curDpi;
    cache.runs.clear();
    // 仅内容变化时清空交互态；纯宽度/DPI 重排时文本下标与链接 id 保持稳定，选区与焦点可延续
    if (contentChanged) resetRichInteraction(cache);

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
    size_t flatCursor = 0;
    int nextLinkId = 1;
    for (const auto& sp : v.spans) {
        if (truncated) break;
        const size_t spanStart = flatCursor;
        flatCursor += sp.text.size();
        if (sp.text.empty()) continue;
        const int linkId = sp.linkKey.empty() ? 0 : nextLinkId++;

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
            size_t segOffset = spanStart + pos;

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
                    pr.linkId = linkId;
                    pr.textStart = segOffset;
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
                                                 seg, font, fg, sp.bg, sp.underline, sp.linkKey, segOffset, linkId);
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
                    pr.linkId = linkId;
                    pr.textStart = segOffset;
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

                const size_t headStart = segOffset;
                std::wstring head = seg.substr(0, take);
                seg.erase(0, take);
                segOffset += take;
                if (!seg.empty() && seg.front() == L' ') {
                    seg.erase(0, 1);
                    ++segOffset;
                }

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
                    pr.linkId = linkId;
                    pr.textStart = headStart;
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
    const int selLo = std::min(cache.selFrom, cache.selTo);
    const int selHi = std::max(cache.selFrom, cache.selTo);
    const bool hasSelection = selLo >= 0 && selHi > selLo;
    const bool showLinkFocus = cache.focusedLinkId != 0 && isFocusVisible();
    for (const auto& run : cache.runs) {
        if (!run.layout) continue;
        const float x = std::floor(v.content.x + run.localRect.x);
        const float y = std::floor(v.content.y + yOffset + run.localRect.y);

        if (run.bg.a() > 0) {
            const Rect pill{ x - kPillPadX, y + 1.f, run.localRect.w + kPillPadX * 2.f,
                             std::max(1.f, run.localRect.h - 2.f) };
            c.fillRoundRect(pill, kPillRadius, run.bg);
        }
        if (hasSelection) {
            const int runStart = static_cast<int>(run.textStart);
            const int runEnd = runStart + static_cast<int>(run.text.size());
            const int lo = std::max(selLo, runStart);
            const int hi = std::min(selHi, runEnd);
            if (lo < hi) {
                const Color selBg = Tok::color(Tk::kColorSelectionBg);
                const float sx = v.content.x + run.localRect.x;
                if (lo == runStart && hi == runEnd) {
                    // 整段选中时覆盖片段完整行盒（含尾随空格），避免跨片段时出现竖向缝隙
                    c.fillRect(Rect{ sx, y, run.localRect.w, run.localRect.h }, selBg);
                } else {
                    const Rect runLocal{ run.localRect.x, run.localRect.y, run.localRect.w, run.localRect.h };
                    auto rects = shaper().selectionRects(*run.layout, lo - runStart, hi - runStart);
                    for (size_t ri = 0; ri < rects.size(); ++ri) {
                        Rect rr = rects[ri];
                        if (ri == 0 && lo == runStart) rr.x = 0.f;
                        if (ri + 1 == rects.size() && hi == runEnd) rr.w = runLocal.w - rr.x;
                        c.fillRect(Rect{ sx + rr.x, y + rr.y, rr.w, rr.h }, selBg);
                    }
                }
            }
        }
        c.drawText(*run.layout, Point{ x, y }, run.fg);

        const bool hoverLink = run.linkId != 0 && run.linkId == cache.hoveredLinkId;
        if (run.underline || hoverLink) {
            const float uy = std::floor(y + (run.baseline > 0.f ? run.baseline + 2.f : run.localRect.h - 2.f)) + 0.5f;
            if (hoverLink) {
                c.drawLineDashed(Point{ x, uy }, Point{ x + run.localRect.w, uy }, run.fg, 1.f, 2.f, 2.f);
            } else {
                c.drawLine(Point{ x, uy }, Point{ x + run.localRect.w, uy }, run.fg, 1.f);
            }
        }
        if (showLinkFocus && run.linkId == cache.focusedLinkId) {
            const Rect ring{ x - 2.f, y - 1.f, run.localRect.w + 4.f, run.localRect.h + 2.f };
            c.strokeRoundRect(ring, 4.f, Tok::color(Tk::kColorBorderFocus), 2.f);
        }
    }
    c.popClip();
}

Point richLocalPoint(const RichLayoutCache& cache, Point winPos) {
    return Point{ winPos.x - cache.lastContent.x, winPos.y - (cache.lastContent.y + cache.lastYOffset) };
}

struct RichHit {
    int index = -1;   // 完整纯文本中的 UTF-16 偏移
    int run = -1;
};

// 选择最近的排版片段，再用该片段的 TextLayout 做字符命中；空白/行尾自动贴近最近行
RichHit hitTestRichText(const RichLayoutCache& cache, Point local) {
    int best = -1;
    float bestDy = 1e9f, bestDx = 1e9f;
    for (size_t i = 0; i < cache.runs.size(); ++i) {
        const auto& run = cache.runs[i];
        if (!run.layout) continue;
        const Rect& r = run.localRect;
        const float dy = local.y < r.y ? r.y - local.y : (local.y > r.bottom() ? local.y - r.bottom() : 0.f);
        const float dx = local.x < r.x ? r.x - local.x : (local.x > r.right() ? local.x - r.right() : 0.f);
        if (dy < bestDy - 0.5f || (std::abs(dy - bestDy) <= 0.5f && dx < bestDx)) {
            best = static_cast<int>(i);
            bestDy = dy;
            bestDx = dx;
        }
    }
    if (best < 0) return {};
    const PlacedRun& run = cache.runs[static_cast<size_t>(best)];
    const float lx = std::clamp(local.x - run.localRect.x, 0.f, run.localRect.w);
    int idx = shaper().hitTest(*run.layout, Point{ lx, run.localRect.h * 0.5f });
    idx = std::clamp(idx, 0, static_cast<int>(run.text.size()));
    return RichHit{ static_cast<int>(run.textStart) + idx, best };
}

int hitLinkRun(const RichLayoutCache& cache, Point local) {
    for (size_t i = 0; i < cache.runs.size(); ++i) {
        const auto& run = cache.runs[i];
        if (run.linkKey.empty()) continue;
        const Rect& r = run.localRect;
        if (local.x >= r.x - 1.f && local.x <= r.right() + 1.f &&
            local.y >= r.y - 1.f && local.y <= r.bottom() + 1.f) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// 按视觉顺序收集逻辑链接 id（同一段折行文本的多个片段只算一个）
std::vector<int> linkIdsOf(const RichLayoutCache& cache) {
    std::vector<int> ids;
    for (const auto& run : cache.runs) {
        if (run.linkId == 0 || run.linkKey.empty()) continue;
        if (ids.empty() || ids.back() != run.linkId) ids.push_back(run.linkId);
    }
    return ids;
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
    // 内容变更先在合成期失效交互态，避免首个重排前的按键事件命中旧选区下标
    if (cache->hash != vis->contentHash) resetRichInteraction(*cache);

    bool hasAnyLink = false;
    std::wstring plainText;
    for (const auto& sp : vis->spans) {
        if (!sp.linkKey.empty()) hasAnyLink = true;
        plainText += sp.text;
    }
    cache->plainText = plainText;

    Semantics sem;
    sem.role = Role::Text;
    sem.label = std::move(plainText);

    EmitSpec spec;
    spec.kind = ComponentKind::RichText;
    spec.semantics = &sem;
    spec.visual = vis;
    spec.measure = measureRichText;
    spec.draw = drawRichText;
    const bool selectable = props.selectable;
    spec.focusable = selectable || hasAnyLink;
    spec.customFocusRing = hasAnyLink;

    if (selectable || hasAnyLink) {
        spec.onEvent = [cache, onLinkClick = props.onLinkClick, selectable, hasAnyLink](Event& e) -> bool {
            auto updateCursor = [&](CursorShape c) {
                if (Window* w = currentWindow()) w->setCursor(c);
            };

            switch (e.type) {
                case EventType::PointerEnter:
                case EventType::PointerMove: {
                    const Point local = richLocalPoint(*cache, e.windowPos);
                    if (cache->selecting) {
                        const RichHit hit = hitTestRichText(*cache, local);
                        if (hit.index >= 0 && hit.index != cache->selTo) {
                            cache->selTo = hit.index;
                            requestRedraw();
                        }
                        updateCursor(CursorShape::IBeam);
                        e.stop();
                        return true;
                    }
                    const int linkRun = hitLinkRun(*cache, local);
                    const int hoveredId = linkRun >= 0 ? cache->runs[static_cast<size_t>(linkRun)].linkId : 0;
                    if (hoveredId != cache->hoveredLinkId) {
                        cache->hoveredLinkId = hoveredId;
                        requestRedraw();
                    }
                    if (hoveredId != 0) {
                        updateCursor(CursorShape::Hand);
                    } else if (selectable) {
                        const Rect& area = cache->lastContent;
                        const bool inside = e.windowPos.x >= area.x - 2.f && e.windowPos.x <= area.right() + 2.f &&
                                            e.windowPos.y >= area.y - 2.f && e.windowPos.y <= area.bottom() + 2.f;
                        updateCursor(inside ? CursorShape::IBeam : CursorShape::Arrow);
                    }
                    return false;
                }
                case EventType::PointerLeave: {
                    const bool changed = cache->hoveredLinkId != 0;
                    cache->hoveredLinkId = 0;
                    cache->pressedLinkId = 0;
                    if (changed) requestRedraw();
                    return false;
                }
                case EventType::PointerDown: {
                    if (e.button != 0) return false;
                    const Point local = richLocalPoint(*cache, e.windowPos);
                    const int linkRun = hitLinkRun(*cache, local);
                    if (linkRun >= 0) {
                        cache->pressedLinkId = cache->runs[static_cast<size_t>(linkRun)].linkId;
                        if (cache->selFrom >= 0) {
                            cache->selFrom = cache->selTo = -1;
                            requestRedraw();
                        }
                        e.stop();
                        return true;
                    }
                    if (selectable) {
                        const RichHit hit = hitTestRichText(*cache, local);
                        if (hit.index >= 0) {
                            cache->selecting = true;
                            cache->selFrom = cache->selTo = hit.index;
                            updateCursor(CursorShape::IBeam);
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                    }
                    return false;
                }
                case EventType::PointerUp: {
                    if (e.button != 0) return false;
                    if (cache->selecting) {
                        cache->selecting = false;
                        if (cache->selFrom == cache->selTo) cache->selFrom = cache->selTo = -1;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    if (cache->pressedLinkId != 0) {
                        const Point local = richLocalPoint(*cache, e.windowPos);
                        const int linkRun = hitLinkRun(*cache, local);
                        const int pressed = cache->pressedLinkId;
                        cache->pressedLinkId = 0;
                        if (linkRun >= 0 && cache->runs[static_cast<size_t>(linkRun)].linkId == pressed && onLinkClick) {
                            auto cb = onLinkClick;
                            const std::wstring key = cache->runs[static_cast<size_t>(linkRun)].linkKey;
                            cb(key);
                        }
                        e.stop();
                        return true;
                    }
                    return false;
                }
                case EventType::FocusIn: {
                    cache->focusedLinkId = 0;
                    if (hasAnyLink && isFocusVisible()) {
                        const auto ids = linkIdsOf(*cache);
                        if (!ids.empty()) cache->focusedLinkId = ids.front();
                    }
                    requestRedraw();
                    return false;
                }
                case EventType::FocusOut: {
                    const bool changed = cache->focusedLinkId != 0 || cache->selecting || cache->selFrom >= 0 ||
                                         cache->hoveredLinkId != 0;
                    cache->focusedLinkId = 0;
                    cache->selecting = false;
                    cache->selFrom = cache->selTo = -1;
                    cache->hoveredLinkId = 0;
                    cache->pressedLinkId = 0;
                    if (changed) requestRedraw();
                    return false;
                }
                case EventType::KeyDown: {
                    const int selLo = std::min(cache->selFrom, cache->selTo);
                    const int selHi = std::max(cache->selFrom, cache->selTo);
                    if (selectable && e.ctrl && e.vk == Key::kC && selHi > selLo) {
                        const std::wstring picked = cache->plainText.substr(static_cast<size_t>(selLo),
                                                                            static_cast<size_t>(selHi - selLo));
                        if (!picked.empty()) {
                            if (Platform* p = platformOrNull()) p->setClipboardText(picked);
                            e.stop();
                            return true;
                        }
                    }
                    if (selectable && e.ctrl && e.vk == Key::kA && !cache->plainText.empty()) {
                        cache->selFrom = 0;
                        cache->selTo = static_cast<int>(cache->plainText.size());
                        cache->selecting = false;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    if (e.vk == Key::kEscape && selHi > selLo) {
                        cache->selFrom = cache->selTo = -1;
                        cache->selecting = false;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    if (cache->focusedLinkId != 0) {
                        if (e.vk == Key::kTab && !e.ctrl && !e.alt) {
                            const auto ids = linkIdsOf(*cache);
                            const auto it = std::find(ids.begin(), ids.end(), cache->focusedLinkId);
                            if (it != ids.end()) {
                                const int next = static_cast<int>(it - ids.begin()) + (e.shift ? -1 : 1);
                                if (next >= 0 && next < static_cast<int>(ids.size())) {
                                    cache->focusedLinkId = ids[static_cast<size_t>(next)];
                                    requestRedraw();
                                    e.stop();
                                    return true;
                                }
                            }
                            return false;
                        }
                        if (e.vk == Key::kEnter || e.vk == Key::kSpace) {
                            for (const auto& run : cache->runs) {
                                if (run.linkId == cache->focusedLinkId && !run.linkKey.empty()) {
                                    if (onLinkClick) {
                                        auto cb = onLinkClick;
                                        const std::wstring key = run.linkKey;
                                        cb(key);
                                    }
                                    e.stop();
                                    return true;
                                }
                            }
                        }
                    }
                    return false;
                }
                default:
                    return false;
            }
        };
    }

    Emit(spec, std::move(m));
}

}  // namespace el::ui
