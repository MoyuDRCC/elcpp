// 代码块组件：把扫描结果画成带行号栏、顶栏（折叠 + 语言标签 + 自定义操作 + 复制）与横/纵向滚动的代码视图。
// 扫描与取色在 code_scan.cpp / code_theme.cpp，本文件只管几何与交互。
#include "el/widgets/code.h"

#include "code_internal.h"
#include "code_scrollbar.h"
#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {
namespace {

using detail::CodeSpanText;
using detail::findLanguage;
using detail::resolveGutterBg;
using detail::resolveLineHoverColor;
using detail::resolveLineNumberColor;
using detail::IncrementalCodeScan;
using detail::ScannedLines;
using detail::scanCode;
using detail::scanCodeIncremental;
using detail::scanCodeWithState;
using detail::tokenColor;

constexpr float kHeaderHeight = 32.f;
constexpr float kCopyBtnHeight = 22.f;

// ---------------- 视图与交互状态 ----------------

struct CodeScrollBars {
    detail::CodeScrollBarAxis vBar;
    detail::CodeScrollBarAxis hBar;
};

struct CodeSpanMetrics {
    std::vector<float> widths;
    std::vector<size_t> offsets;
};

// 组件级持久词法与行宽缓存：流式追加时复用前序冻结行与已测宽度，消除长代码块 O(L^2) 重扫与每帧向量深拷贝
struct CodeLayoutCache {
    bool initialized = false;
    std::wstring lastCode;
    std::wstring lastLang;
    uint64_t lastLangVer = 0;
    bool lastHighlight = true;
    float lastFontSize = 0.f;
    float lastLineHeight = 0.f;
    IncrementalCodeScan scan;
    std::shared_ptr<CodeSpanMetrics> metrics;
    std::vector<float> lineWidths;
    float textWidth = 0.f;
    std::shared_ptr<std::vector<double>> lineAppearMs;
    bool caretPulsePending = false;
};

struct CodeViewState {
    uint64_t contentKey = 0;
    bool collapsedInit = false;
    bool collapsed = false;
    float scrollX = 0.f;
    float scrollY = 0.f;
    int hoverLine = -1;
    bool hoverCopy = false;
    bool hoverCollapse = false;
    int hoverAction = -1;
    bool copied = false;
};

uint64_t hashCodeContent(std::wstring_view code, const wchar_t* langName, bool enableHighlight) {
    uint64_t h = 14695981039346656037ull;
    if (langName) {
        for (const wchar_t* p = langName; *p; ++p) {
            h ^= static_cast<uint64_t>(*p);
            h *= 1099511628211ull;
        }
    }
    h ^= enableHighlight ? 0x2fu : 0x1fu;
    h *= 1099511628211ull;
    for (const wchar_t ch : code) {
        h ^= static_cast<uint64_t>(ch);
        h *= 1099511628211ull;
    }
    return h;
}

std::shared_ptr<const ScannedLines> splitPlainLines(std::wstring_view code) {
    auto out = std::make_shared<ScannedLines>();
    size_t pos = 0;
    while (pos <= code.size()) {
        size_t nl = code.find(L'\n', pos);
        std::wstring_view seg = (nl == std::wstring_view::npos) ? code.substr(pos) : code.substr(pos, nl - pos);
        if (!seg.empty() && seg.back() == L'\r') seg.remove_suffix(1);
        std::vector<CodeSpanText> line;
        if (!seg.empty()) {
            line.push_back(CodeSpanText{ CodeToken::Plain, std::wstring(seg.begin(), seg.end()) });
        }
        out->push_back(std::move(line));
        if (nl == std::wstring_view::npos) break;
        pos = nl + 1;
    }
    if (out->empty()) out->push_back({});
    return out;
}

struct ActionSnap {
    std::wstring label;
    float width = 44.f;
    bool disabled = false;
    std::function<void(std::wstring_view, std::wstring_view)> onClick;
};

struct CodeBlockVisual : VisualBase {
    std::shared_ptr<const ScannedLines> lines;
    std::shared_ptr<const CodeSpanMetrics> metrics;
    std::weak_ptr<CodeLayoutCache> cacheRef;
    float textWidth = 0.f;
    FontSpec font;
    FontSpec uiFont;
    float lineHeight = 18.f;
    int lineNumberStart = 1;
    float gutter = 0.f;       // 行号列宽（含右侧到代码的间隙）；0 表示不画行号
    float gutterPadRight = 10.f;
    float padding = 0.f;
    float headerHeight = 0.f; // 顶栏高度（0 表示无顶栏）
    float maxHeight = 0.f;    // >0 时代码区最大可视高度
    float radius = 0.f;
    bool framed = true;
    bool showCopy = true;
    bool collapsible = false;
    bool collapsed = false;
    bool stickyHeader = false;
    float stickyTopY = 0.f;
    bool highlightDiffLines = true;
    std::wstring languageLabel;
    std::wstring headerTitle;
    std::wstring copyLabel;
    std::wstring copiedLabel;
    float copyBtnW = 54.f;
    float copiedBtnW = 64.f;
    std::vector<ActionSnap> actions;
    CodeTheme theme;
    bool followSystemTheme = false;
    Color borderColor;
    // 帧内交互状态快照
    float scrollX = 0.f;
    float scrollY = 0.f;
    int hoverLine = -1;
    bool hoverCopy = false;
    bool hoverCollapse = false;
    int hoverAction = -1;
    bool copied = false;
    bool animateNewLines = false;
    bool showStreamingCaret = false;
    std::shared_ptr<const std::vector<double>> lineAppearMs;
    std::shared_ptr<CodeScrollBars> scrollBars;
};

float naturalCodeHeightOf(const CodeBlockVisual& v) {
    return v.lineHeight * static_cast<float>(std::max<size_t>(1, v.lines->size()));
}

Rect codeAreaOf(const CodeBlockVisual& v) {
    if (v.collapsed) return Rect{};
    const float top = v.bounds.y + v.headerHeight + v.padding;
    const float bottom = std::max(top, v.bounds.bottom() - v.padding);
    // 行内左右留白直接基于 bounds 与 v.padding 计算，避免与节点 Modifier padding 叠加造成双重留白
    const float left = v.bounds.x + v.padding + v.gutter;
    const float right = v.bounds.right() - v.padding;
    return Rect{ left, top, std::max(0.f, right - left), std::max(0.f, bottom - top) };
}

float headerTopOf(const CodeBlockVisual& v) {
    if (!v.stickyHeader || v.collapsed || v.headerHeight <= 0.f) return v.bounds.y;
    const float minY = v.bounds.y;
    const float maxY = std::max(minY, v.bounds.bottom() - v.headerHeight);
    return std::clamp(v.stickyTopY, minY, maxY);
}

Rect collapseRectOf(const CodeBlockVisual& v) {
    if (!v.collapsible || v.headerHeight <= 0.f) return Rect{};
    return Rect{ v.bounds.x + 8.f, headerTopOf(v) + (v.headerHeight - 22.f) * 0.5f, 22.f, 22.f };
}

Rect copyButtonRectOf(const CodeBlockVisual& v) {
    const float w = v.copied ? v.copiedBtnW : v.copyBtnW;
    if (v.headerHeight > 0.f) {
        return Rect{ v.bounds.right() - 10.f - w, headerTopOf(v) + (v.headerHeight - kCopyBtnHeight) * 0.5f, w,
                     kCopyBtnHeight };
    }
    return Rect{ v.bounds.right() - 8.f - w, v.bounds.y + 8.f, w, kCopyBtnHeight };
}

Rect actionRectOf(const CodeBlockVisual& v, size_t idx) {
    if (v.headerHeight <= 0.f || idx >= v.actions.size()) return Rect{};
    float rightEdge = v.showCopy ? (copyButtonRectOf(v).x - 6.f) : (v.bounds.right() - 10.f);
    for (size_t i = v.actions.size(); i > idx; --i) {
        const float w = v.actions[i - 1].width;
        if (i - 1 == idx) {
            return Rect{ rightEdge - w, headerTopOf(v) + (v.headerHeight - kCopyBtnHeight) * 0.5f, w, kCopyBtnHeight };
        }
        rightEdge -= (w + 6.f);
    }
    return Rect{};
}

Rect vScrollHostOf(const CodeBlockVisual& v) {
    return Rect{ v.bounds.x, v.bounds.y + v.headerHeight, v.bounds.w, std::max(0.f, v.bounds.h - v.headerHeight) };
}

Rect hScrollHostOf(const CodeBlockVisual& v) {
    const Rect area = codeAreaOf(v);
    return Rect{ area.x, v.bounds.y + v.headerHeight, area.w, std::max(0.f, v.bounds.h - v.headerHeight) };
}

Size measureCode(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const CodeBlockVisual*>(raw);
    const float headerReserve = v.headerHeight > 0.f ? 180.f : 0.f;
    const float naturalWidth = std::max(headerReserve, v.textWidth + v.gutter + v.padding * 2.f);
    const float width = isFinite(c.maxW) ? c.maxW : naturalWidth;
    if (v.collapsed && v.headerHeight > 0.f) {
        return { width, v.headerHeight + (v.framed ? 2.f : 0.f) };
    }
    const float fullCodeH = naturalCodeHeightOf(v);
    const float shownCodeH = (v.maxHeight > 0.f) ? std::min(fullCodeH, v.maxHeight) : fullCodeH;
    return { width, v.headerHeight + shownCodeH + v.padding * 2.f };
}

void drawChevron(Canvas& c, const Rect& r, bool collapsed, Color color) {
    Path p;
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    if (collapsed) {
        p.moveTo(cx - 2.5f, cy - 4.f);
        p.lineTo(cx + 2.5f, cy);
        p.lineTo(cx - 2.5f, cy + 4.f);
    } else {
        p.moveTo(cx - 4.f, cy - 2.f);
        p.lineTo(cx, cy + 2.5f);
        p.lineTo(cx + 4.f, cy - 2.f);
    }
    c.strokePath(p, color, 1.6f);
}

const CodeTheme& activeThemeOf(const CodeBlockVisual& v) {
    return v.followSystemTheme ? FindCodeTheme(nullptr) : v.theme;
}

bool isThemeDark(const CodeBlockVisual& v, const CodeTheme& theme) {
    if (v.followSystemTheme) return Theme::current().dark();
    const float lum = 0.299f * static_cast<float>(theme.background.r()) +
                      0.587f * static_cast<float>(theme.background.g()) +
                      0.114f * static_cast<float>(theme.background.b());
    return lum < 128.f;
}

void drawHeader(const CodeBlockVisual& v, Canvas& c) {
    const CodeTheme& theme = activeThemeOf(v);
    const bool isDark = isThemeDark(v, theme);
    const Color borderColor = Tok::color(Tk::kColorBorderLight);
    const float hTop = headerTopOf(v);
    const bool pinned = v.stickyHeader && !v.collapsed && (hTop > v.bounds.y + 0.5f);
    const float r = (v.framed && !pinned) ? std::max(0.f, v.radius - 1.f) : 0.f;
    const float inset = v.framed ? 1.f : 0.f;
    const Rect bar{ v.bounds.x + inset, hTop + (pinned ? 0.f : inset),
                    std::max(0.f, v.bounds.w - inset * 2.f),
                    std::max(0.f, v.headerHeight - ((v.collapsed || pinned) ? 0.f : inset)) };
    const Color barBg = resolveGutterBg(theme);
    const Corners corners = v.collapsed ? Corners(r) : Corners{ r, r, 0.f, 0.f };
    if (r > 0.f) {
        c.fillRoundRect(bar, corners, barBg);
    } else {
        c.fillRect(bar, barBg);
    }
    if (!v.collapsed) {
        const float sepY = hTop + v.headerHeight;
        c.drawLine(Point{ v.bounds.x + inset, sepY }, Point{ v.bounds.right() - inset, sepY }, borderColor, 1.f);
    }

    float titleX = v.bounds.x + 12.f;
    if (v.collapsible) {
        const Rect cr = collapseRectOf(v);
        if (v.hoverCollapse) {
            c.fillRoundRect(cr, 4.f, isDark ? Color(0x18FFFFFFu) : Color(0x12000000u));
        }
        drawChevron(c, cr, v.collapsed, resolveLineNumberColor(theme));
        titleX = cr.right() + 4.f;
    }

    float rightOccupied = v.showCopy ? (v.copied ? v.copiedBtnW : v.copyBtnW) + 18.f : 12.f;
    for (const auto& act : v.actions) rightOccupied += act.width + 6.f;

    if (!v.headerTitle.empty()) {
        paintText(c, v.headerTitle, v.uiFont,
                  Rect{ titleX, hTop, std::max(0.f, v.bounds.right() - rightOccupied - titleX), v.headerHeight },
                  resolveLineNumberColor(theme), Align::Start, false, true);
    }

    // 自定义动作按钮
    const Color baseBg = isDark ? Color(0xFF2D2D30u) : Color(0xFFF3F4F6u);
    const Color hoverBg = isDark ? Color(0xFF3A3A3Fu) : Color(0xFFE5E7EBu);
    const Color pillBorder = isDark ? Color(0x33FFFFFFu) : Color(0x1F000000u);
    for (size_t i = 0; i < v.actions.size(); ++i) {
        const Rect ar = actionRectOf(v, i);
        if (ar.x < titleX + 20.f) continue;
        const bool hov = (static_cast<int>(i) == v.hoverAction) && !v.actions[i].disabled;
        const Color bg = hov ? hoverBg : baseBg;
        const Color fg = v.actions[i].disabled ? theme.plain.withAlpha(0.35f) : theme.plain.withAlpha(0.88f);
        c.fillRoundRect(ar, 4.f, bg.withAlpha(0.95f));
        c.strokeRoundRect(ar, 4.f, pillBorder, 1.f);
        paintText(c, v.actions[i].label, v.uiFont, ar, fg, Align::Center, false, true);
    }
}

bool equalsAsciiCi(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        wchar_t ca = a[i];
        wchar_t cb = b[i];
        if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return true;
}

void drawCopyPill(const CodeBlockVisual& v, Canvas& c) {
    const bool visible = v.headerHeight > 0.f || (v.showCopy && ((v.state & kHover) != 0 || v.copied));
    if (!visible || !v.showCopy) return;

    const Rect btn = copyButtonRectOf(v);
    if (btn.x < v.bounds.x + 40.f) return;

    const CodeTheme& theme = activeThemeOf(v);
    const bool isDark = isThemeDark(v, theme);
    const Color baseBg = isDark ? Color(0xFF2D2D30u) : Color(0xFFF3F4F6u);
    const Color pillBg = v.hoverCopy ? (isDark ? Color(0xFF3A3A3Fu) : Color(0xFFE5E7EBu)) : baseBg;
    const Color pillBorder = isDark ? Color(0x33FFFFFFu) : Color(0x1F000000u);
    const Color labelColor = v.copied ? theme.number : theme.plain.withAlpha(0.88f);

    c.fillRoundRect(btn, 4.f, pillBg.withAlpha(0.95f));
    c.strokeRoundRect(btn, 4.f, pillBorder, 1.f);
    paintText(c, v.copied ? v.copiedLabel : v.copyLabel, v.uiFont, btn, labelColor, Align::Center, false, false);
}

void drawCode(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CodeBlockVisual*>(raw);
    const CodeTheme& theme = activeThemeOf(v);
    const Color borderColor = Tok::color(Tk::kColorBorderLight);
    if (v.framed && v.followSystemTheme) {
        c.fillRoundRect(v.bounds, v.radius, theme.background);
        c.strokeRoundRect(v.bounds, v.radius, borderColor, 1.f);
    }
    if (v.collapsed && v.headerHeight > 0.f) {
        drawHeader(v, c);
        drawCopyPill(v, c);
        return;
    }

    const Rect area = codeAreaOf(v);
    const float bodyClipTop = v.bounds.y + (v.headerHeight > 0.f ? v.headerHeight + 1.f : (v.framed ? 1.f : 0.f));
    const float bodyClipBottom = v.bounds.bottom() - (v.framed ? 1.f : 0.f);
    const Rect bodyRect{ v.bounds.x + (v.framed ? 1.f : 0.f), bodyClipTop,
                         std::max(0.f, v.bounds.w - (v.framed ? 2.f : 0.f)),
                         std::max(0.f, bodyClipBottom - bodyClipTop) };

    // 行号栏底色与分隔线
    if (v.gutter > 0.f && bodyRect.h > 0.f) {
        const float sepX = v.bounds.x + v.padding + v.gutter - v.gutterPadRight;
        if (v.framed && sepX > v.bounds.x + 1.f) {
            const float r = std::max(0.f, v.radius - 1.f);
            const Corners gCorners = v.headerHeight > 0.f ? Corners{ 0.f, 0.f, 0.f, r } : Corners{ r, 0.f, 0.f, r };
            c.fillRoundRect(Rect{ v.bounds.x + 1.f, bodyClipTop, sepX - (v.bounds.x + 1.f), bodyRect.h },
                            gCorners, resolveGutterBg(theme));
        }
        c.drawLine(Point{ sepX, bodyClipTop }, Point{ sepX, bodyClipBottom },
                   borderColor.scaleAlpha(v.framed ? 0.75f : 0.65f), 1.f);
    }

    const Color lineNumColor = resolveLineNumberColor(theme);
    const Color hoverBg = resolveLineHoverColor(theme);
    const bool isDiffLang = v.highlightDiffLines &&
                            (equalsAsciiCi(v.languageLabel, L"diff") || equalsAsciiCi(v.languageLabel, L"patch"));
    const bool isDark = isThemeDark(v, theme);
    const Color diffAddBg = isDark ? Color(0x332EA043u) : Color(0x282DA44Eu);
    const Color diffDelBg = isDark ? Color(0x38F85149u) : Color(0x26CF222Eu);
    const Color diffHunkBg = isDark ? Color(0x2E388BFDu) : Color(0x220969DAu);
    const float maxScrollX = std::max(0.f, v.textWidth - area.w);
    const float maxScrollY = std::max(0.f, naturalCodeHeightOf(v) - area.h);
    const float effScrollX = std::clamp(v.scrollX, 0.f, maxScrollX);
    const float effScrollY = std::clamp(v.scrollY, 0.f, maxScrollY);
    const float top = area.y - effScrollY;

    // 计算可视行范围（大代码块 O(可视行) 裁剪）
    const size_t totalLines = v.lines->size();
    const size_t firstVis = (effScrollY > v.lineHeight)
                                ? static_cast<size_t>(std::floor((effScrollY - v.lineHeight) / v.lineHeight))
                                : 0;
    const size_t lastVis = std::min(totalLines,
                                    static_cast<size_t>(std::ceil((effScrollY + area.h + v.lineHeight) / v.lineHeight)) + 1);

    const double animNow = animationNowMs();
    bool needsNextAnimFrame = false;
    bool needsCaretPulse = false;
    auto evalLineAlpha = [&](size_t lineIdx) -> float {
        if (!v.animateNewLines || !v.lineAppearMs || lineIdx >= v.lineAppearMs->size()) return 1.f;
        const double appear = (*v.lineAppearMs)[lineIdx];
        if (appear <= 0.0) return 1.f;
        const double age = animNow - appear;
        if (age >= 180.0) return 1.f;
        needsNextAnimFrame = true;
        if (age <= 0.0) return 0.08f;
        const float inv = 1.f - std::clamp(static_cast<float>(age / 180.0), 0.f, 1.f);
        return std::clamp(1.f - inv * inv * inv, 0.08f, 1.f);
    };

    // Diff 语义增删行底色 + 悬停整行底色 + 行号（统一按 bodyRect 纵向裁剪）
    if (bodyRect.w > 0.f && bodyRect.h > 0.f) {
        c.pushClip(bodyRect);
        if (isDiffLang && area.w > 0.f) {
            for (size_t i = firstVis; i < lastVis; ++i) {
                const auto& spans = (*v.lines)[i];
                if (spans.empty() || spans[0].text.empty()) continue;
                const wchar_t lead = spans[0].text[0];
                Color rowTint{ 0u };
                if (lead == L'+' && !(spans[0].text.size() >= 3 && spans[0].text[1] == L'+' && spans[0].text[2] == L'+')) {
                    rowTint = diffAddBg;
                } else if (lead == L'-' && !(spans[0].text.size() >= 3 && spans[0].text[1] == L'-' && spans[0].text[2] == L'-')) {
                    rowTint = diffDelBg;
                } else if (lead == L'@' && spans[0].text.size() >= 2 && spans[0].text[1] == L'@') {
                    rowTint = diffHunkBg;
                }
                if (rowTint.a() > 0) {
                    const float dy = top + static_cast<float>(i) * v.lineHeight;
                    c.fillRect(Rect{ area.x - 4.f, dy, area.w + 4.f, v.lineHeight }, rowTint);
                }
            }
        }
        if (v.hoverLine >= 0 && static_cast<size_t>(v.hoverLine) < totalLines && area.w > 0.f) {
            const float hy = top + static_cast<float>(v.hoverLine) * v.lineHeight;
            c.fillRect(Rect{ area.x - 4.f, hy, area.w + 4.f, v.lineHeight }, hoverBg);
        }
        if (v.gutter > 0.f) {
            const float numW = std::max(0.f, v.gutter - v.gutterPadRight - 6.f);
            for (size_t i = firstVis; i < lastVis; ++i) {
                const float y = top + static_cast<float>(i) * v.lineHeight;
                const float lineAlpha = evalLineAlpha(i);
                const Color numFg = ((static_cast<int>(i) == v.hoverLine) ? theme.plain.withAlpha(0.85f) : lineNumColor)
                                        .scaleAlpha(lineAlpha);
                const long long num = static_cast<long long>(v.lineNumberStart) + static_cast<long long>(i);
                paintText(c, std::to_wstring(num), v.font, Rect{ v.bounds.x + v.padding, y, numW, v.lineHeight }, numFg,
                          Align::End, false, false);
            }
        }
        c.popClip();
    }

    // 代码内容区按视口裁剪绘制（同时支持横向与纵向滚动）
    if (area.w > 0.f && area.h > 0.f) {
        const Rect codeClip{ area.x, std::max(area.y - 2.f, bodyClipTop), area.w,
                             std::max(0.f, std::min(area.bottom() + 2.f, bodyClipBottom) -
                                               std::max(area.y - 2.f, bodyClipTop)) };
        if (codeClip.w > 0.f && codeClip.h > 0.f) {
            c.pushClip(codeClip);
            for (size_t i = firstVis; i < lastVis; ++i) {
                const float y = top + static_cast<float>(i) * v.lineHeight;
                const float lineAlpha = evalLineAlpha(i);
                float x = area.x - effScrollX;
                const auto& spans = (*v.lines)[i];
                for (size_t k = 0; k < spans.size(); ++k) {
                    const float width = v.metrics ? v.metrics->widths[v.metrics->offsets[i] + k] : 0.f;
                    if (width <= 0.f) continue;
                    if (x + width > area.x && x < area.right()) {
                        paintText(c, spans[k].text, v.font, Rect{ x, y, width, v.lineHeight },
                                  tokenColor(spans[k].kind, theme).scaleAlpha(lineAlpha), Align::Start, false, false);
                    }
                    x += width;
                    if (x >= area.right()) break;
                }
                if (v.showStreamingCaret && i + 1 == totalLines) {
                    const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(animNow) * 0.0056f);
                    const float dotD = std::clamp(v.font.size * 0.40f, 5.f, 6.5f);
                    const float haloD = dotD + 4.5f + 2.f * pulse;
                    const float cx = x + dotD * 0.5f + 4.f;
                    const float cy = y + v.lineHeight * 0.5f;
                    const Color accent = Tok::color(Tk::kColorPrimary);
                    c.fillEllipse(Rect{ cx - haloD * 0.5f, cy - haloD * 0.5f, haloD, haloD },
                                  accent.withAlpha(0.10f + 0.14f * pulse));
                    c.fillEllipse(Rect{ cx - dotD * 0.5f, cy - dotD * 0.5f, dotD, dotD },
                                  accent.withAlpha(0.42f + 0.53f * pulse));
                    needsCaretPulse = true;
                }
            }
            c.popClip();
        }
    }
    if (needsNextAnimFrame) {
        requestPaintFrame();
    } else if (needsCaretPulse) {
        if (auto lc = v.cacheRef.lock(); lc && !lc->caretPulsePending) {
            lc->caretPulsePending = true;
            std::weak_ptr<CodeLayoutCache> weakLc = lc;
            const Rect dirtyRect = v.bounds;
            postDelayed(0.033, [weakLc, dirtyRect] {
                if (auto p = weakLc.lock()) {
                    p->caretPulsePending = false;
                    requestPaintRect(dirtyRect);
                }
            });
        }
    }

    // 溢出时绘制平滑动画纵/横滚动条（常规 4px/0.14，悬停/拖拽平滑加粗高亮至 8px）
    if (v.scrollBars) {
        const Rect vHost = vScrollHostOf(v);
        const bool vAnim = v.scrollBars->vBar.advance(animNow);
        v.scrollBars->vBar.computeVertical(vHost, 4.f, 4.f, effScrollY, naturalCodeHeightOf(v), area.h, 20.f);
        v.scrollBars->vBar.paint(c, theme.plain, true, vAnim);

        const Rect hHost = hScrollHostOf(v);
        const bool hAnim = v.scrollBars->hBar.advance(animNow);
        const float hRightInset = v.scrollBars->vBar.active() ? detail::kCodeScrollHot : 0.f;
        v.scrollBars->hBar.computeHorizontal(hHost, 0.f, hRightInset, v.scrollBars->vBar.active(),
                                             effScrollX, v.textWidth, area.w, 24.f);
        v.scrollBars->hBar.paint(c, theme.plain, false, hAnim);
    }

    // 顶栏最后绘制：启用 stickyHeader 时保证代码体滚过顶栏下方而不遮挡顶栏
    if (v.headerHeight > 0.f) drawHeader(v, c);
    drawCopyPill(v, c);
}

// props + 语言规则 → 本帧视觉：借助组件级 CodeLayoutCache 实现流式增量扫描与行宽复用
std::shared_ptr<CodeBlockVisual> buildCodeVisual(const CodeBlockProps& props, const CodeLanguage& lang,
                                                 CodeLayoutCache& cache) {
    auto visual = std::make_shared<CodeBlockVisual>();
    visual->font = Tok::font(Tk::kFontMono);
    visual->font.size = props.fontSize;
    visual->font.lineHeight = props.lineHeight;
    visual->uiFont = Tok::font(Tk::kFontBase);
    visual->uiFont.size = 11.f;
    visual->uiFont.lineHeight = kCopyBtnHeight;
    visual->lineHeight = props.lineHeight;
    visual->lineNumberStart = props.lineNumberStart;
    visual->framed = props.framed;
    visual->showCopy = props.showCopy;
    visual->collapsible = props.collapsible && props.showHeader;
    visual->stickyHeader = props.stickyHeader && props.showHeader;
    visual->stickyTopY = props.stickyTopY;
    visual->highlightDiffLines = props.highlightDiffLines;
    visual->languageLabel = (props.language && *props.language) ? props.language : L"text";
    visual->headerHeight = props.showHeader ? kHeaderHeight : 0.f;
    visual->maxHeight = props.maxHeight;
    visual->radius = Tok::number(Tk::kRadiusLg);
    visual->borderColor = Tok::color(Tk::kColorBorderLight);
    visual->copyLabel = (props.copyLabel && *props.copyLabel) ? props.copyLabel : L"复制";
    visual->copiedLabel = (props.copiedLabel && *props.copiedLabel) ? props.copiedLabel : L"已复制";
    visual->copyBtnW = std::max(46.f, measureText(visual->copyLabel, visual->uiFont, kInfinity, false).w + 18.f);
    visual->copiedBtnW = std::max(54.f, measureText(visual->copiedLabel, visual->uiFont, kInfinity, false).w + 18.f);

    const std::wstring langKey = lang.name ? lang.name : L"text";
    const uint64_t langVer = detail::languageRegistryVersion();
    const bool sameMeta = cache.initialized && cache.scan.lines && cache.lastLang == langKey &&
                          cache.lastLangVer == langVer && cache.lastHighlight == props.enableHighlight &&
                          std::fabs(cache.lastFontSize - props.fontSize) < 0.05f &&
                          std::fabs(cache.lastLineHeight - props.lineHeight) < 0.05f;
    const bool exactHit = sameMeta && cache.lastCode == props.code;

    if (!exactHit) {
        const size_t prevLineCount = cache.scan.lines ? cache.scan.lines->size() : 0;
        const bool isAppend = sameMeta && props.code.size() > cache.lastCode.size() &&
                              props.code.compare(0, cache.lastCode.size(), cache.lastCode) == 0;
        size_t reusedLines = 0;
        IncrementalCodeScan nextScan;
        if (props.streaming && props.enableHighlight) {
            nextScan = isAppend ? scanCodeIncremental(cache.lastCode, cache.scan, props.code, lang, &reusedLines)
                                : scanCodeWithState(props.code, lang);
        } else if (props.enableHighlight) {
            nextScan.lines = scanCode(std::wstring(props.code), lang);
        } else {
            nextScan.lines = splitPlainLines(props.code);
        }

        const size_t totalLines = nextScan.lines->size();
        auto nextMetrics = (cache.metrics && reusedLines > 0)
                               ? std::make_shared<CodeSpanMetrics>(*cache.metrics)
                               : std::make_shared<CodeSpanMetrics>();
        reusedLines = std::min({ reusedLines, nextMetrics->offsets.size(), cache.lineWidths.size(), totalLines });
        if (reusedLines > 0) {
            const size_t keepSpanCount =
                (reusedLines < nextMetrics->offsets.size()) ? nextMetrics->offsets[reusedLines] : nextMetrics->widths.size();
            nextMetrics->offsets.resize(reusedLines);
            nextMetrics->widths.resize(keepSpanCount);
            cache.lineWidths.resize(reusedLines);
        } else {
            nextMetrics->offsets.clear();
            nextMetrics->widths.clear();
            cache.lineWidths.clear();
            nextMetrics->offsets.reserve(totalLines);
            nextMetrics->widths.reserve(totalLines * 4);
            cache.lineWidths.reserve(totalLines);
        }

        for (size_t i = reusedLines; i < totalLines; ++i) {
            nextMetrics->offsets.push_back(nextMetrics->widths.size());
            float lw = 0.f;
            for (const auto& span : (*nextScan.lines)[i]) {
                const float w = span.text.empty() ? 0.f : measureText(span.text, visual->font, kInfinity, false).w;
                nextMetrics->widths.push_back(w);
                lw += w;
            }
            cache.lineWidths.push_back(lw);
        }
        cache.metrics = std::move(nextMetrics);
        float maxW = 0.f;
        for (float lw : cache.lineWidths) maxW = std::max(maxW, lw);
        cache.textWidth = maxW;
        cache.scan = std::move(nextScan);

        // 记录流式新增行出现时间（COW 共享指针，零每帧拷贝；历史静态加载零动画）
        if (props.animateNewLines && !isReducedMotion() && isAppend) {
            const double nowMs = animationNowMs();
            auto nextAppear = cache.lineAppearMs
                                  ? std::make_shared<std::vector<double>>(*cache.lineAppearMs)
                                  : std::make_shared<std::vector<double>>();
            if (nextAppear->size() < totalLines) {
                const size_t oldSz = std::max(nextAppear->size(), prevLineCount);
                nextAppear->resize(totalLines, 0.0);
                for (size_t i = oldSz; i < totalLines; ++i) {
                    (*nextAppear)[i] = nowMs;
                }
            } else if (nextAppear->size() > totalLines) {
                nextAppear->resize(totalLines);
            }
            cache.lineAppearMs = std::move(nextAppear);
        } else {
            cache.lineAppearMs.reset();
        }

        cache.lastCode.assign(props.code.begin(), props.code.end());
        cache.lastLang = langKey;
        cache.lastLangVer = langVer;
        cache.lastHighlight = props.enableHighlight;
        cache.lastFontSize = props.fontSize;
        cache.lastLineHeight = props.lineHeight;
        cache.initialized = true;
    }

    visual->lines = cache.scan.lines;
    visual->metrics = cache.metrics;
    visual->textWidth = cache.textWidth;
    visual->animateNewLines = props.animateNewLines && !isReducedMotion();
    visual->showStreamingCaret = props.showStreamingCaret && !isReducedMotion();
    if (visual->animateNewLines) {
        visual->lineAppearMs = cache.lineAppearMs;
    }

    if (props.showHeader) {
        if (props.title && *props.title) {
            visual->headerTitle = props.title;
        } else if (lang.displayName && *lang.displayName) {
            visual->headerTitle = lang.displayName;
        } else if (lang.name) {
            visual->headerTitle = lang.name;
        }
        if (props.actions) {
            visual->actions.reserve(props.actions->size());
            for (const auto& act : *props.actions) {
                ActionSnap snap;
                snap.label = act.label.empty() ? act.key : act.label;
                snap.disabled = act.disabled;
                snap.onClick = act.onClick;
                snap.width = std::clamp(measureText(snap.label, visual->uiFont, kInfinity, false).w + 16.f, 36.f, 96.f);
                visual->actions.push_back(std::move(snap));
            }
        }
    }

    if (props.showLineNumbers) {
        const long long firstNum = static_cast<long long>(props.lineNumberStart);
        const long long lastNum = firstNum + static_cast<long long>(std::max<size_t>(1, visual->lines->size())) - 1;
        const size_t digits = std::max({ size_t(1), std::to_wstring(firstNum).size(), std::to_wstring(lastNum).size() });
        const float digitW = measureText(L"8", visual->font, kInfinity, false).w;
        visual->gutterPadRight = 12.f;
        visual->gutter = static_cast<float>(digits) * std::max(digitW, props.fontSize * 0.6f) + 20.f;
    }

    visual->followSystemTheme = (props.theme == nullptr || *props.theme == L'\0');
    visual->theme = FindCodeTheme(props.theme);
    visual->padding = props.padding >= 0.f ? props.padding : Tok::number(Tk::kSpaceMd);
    return visual;
}

// 事件闭包：折叠按钮、自定义动作、复制按钮、悬停行、横纵向滚动条平滑交互
EventFn makeCodeHandler(State<CodeViewState> st, std::weak_ptr<CodeBlockVisual> weakVis,
                        std::shared_ptr<CodeScrollBars> sb, std::wstring copyPayload, std::wstring langPayload) {
    return [st, weakVis, sb = std::move(sb), copyPayload = std::move(copyPayload),
            langPayload = std::move(langPayload)](Event& e) -> bool {
        const auto vis = weakVis.lock();
        if (!vis) return false;
        CodeViewState& s = st.mutate();
        const Rect area = codeAreaOf(*vis);
        const float maxScrollX = std::max(0.f, vis->textWidth - area.w);
        const float maxScrollY = std::max(0.f, naturalCodeHeightOf(*vis) - area.h);
        s.scrollX = std::clamp(s.scrollX, 0.f, maxScrollX);
        s.scrollY = std::clamp(s.scrollY, 0.f, maxScrollY);

        const bool copyVisible =
            vis->showCopy && (vis->headerHeight > 0.f || (vis->state & kHover) != 0 || s.copied);
        const Rect copyRect = copyVisible ? copyButtonRectOf(*vis) : Rect{};
        const Rect colRect = collapseRectOf(*vis);
        // 使用与 v.bounds 同坐标系的布局坐标，避免 DockSpace translate 祖先导致代码块滚动条与按钮偏移
        const Point winPos = e.layoutPos();

        auto hitActionIndex = [&](Point p) -> int {
            for (size_t i = 0; i < vis->actions.size(); ++i) {
                if (actionRectOf(*vis, i).contains(p)) return static_cast<int>(i);
            }
            return -1;
        };

        auto dirtyCode = [&]() { requestPaintFrame(); };

        switch (e.type) {
            case EventType::PointerMove: {
                if (sb && sb->vBar.dragging && maxScrollY > 0.f) {
                    window().setCursor(CursorShape::Arrow);
                    const Rect vHost = vScrollHostOf(*vis);
                    const float prevY = s.scrollY;
                    sb->vBar.updateDrag(winPos, true, std::max(1.f, vHost.h - 8.f), s.scrollY, maxScrollY);
                    if (s.scrollY != prevY) {
                        vis->scrollY = s.scrollY;
                        dirtyCode();
                    }
                    return true;
                }
                if (sb && sb->hBar.dragging && maxScrollX > 0.f) {
                    window().setCursor(CursorShape::Arrow);
                    const Rect hHost = hScrollHostOf(*vis);
                    const float hTrackW = std::max(1.f, hHost.w - (sb->vBar.active() ? detail::kCodeScrollHot : 0.f));
                    const float prevX = s.scrollX;
                    sb->hBar.updateDrag(winPos, false, hTrackW, s.scrollX, maxScrollX);
                    if (s.scrollX != prevX) {
                        vis->scrollX = s.scrollX;
                        dirtyCode();
                    }
                    return true;
                }
                const bool overVBar = sb && !vis->collapsed && sb->vBar.active() && sb->vBar.trackRect.contains(winPos);
                const bool overHBar = sb && !vis->collapsed && !overVBar && sb->hBar.active() && sb->hBar.trackRect.contains(winPos);
                if (sb && (sb->vBar.setHovered(overVBar) || sb->hBar.setHovered(overHBar))) {
                    dirtyCode();
                }
                if (overVBar || overHBar) {
                    window().setCursor(CursorShape::Arrow);
                    if (s.hoverLine != -1 || s.hoverCopy || s.hoverCollapse || s.hoverAction != -1) {
                        s.hoverLine = -1;
                        s.hoverCopy = false;
                        s.hoverCollapse = false;
                        s.hoverAction = -1;
                        vis->hoverLine = -1;
                        vis->hoverCopy = false;
                        vis->hoverCollapse = false;
                        vis->hoverAction = -1;
                        dirtyCode();
                    }
                    return false;
                }
                const bool nextCollapse = vis->collapsible && colRect.contains(winPos);
                const bool nextCopy = copyVisible && copyRect.contains(winPos);
                const int nextAction = (!nextCopy && !nextCollapse) ? hitActionIndex(winPos) : -1;
                if (nextCopy || nextCollapse || nextAction >= 0) {
                    window().setCursor(CursorShape::Hand);
                }
                int nextLine = -1;
                if (!vis->collapsed && !nextCopy && !nextCollapse && nextAction < 0 && area.contains(winPos)) {
                    const int idx = static_cast<int>((winPos.y - area.y + s.scrollY) / vis->lineHeight);
                    if (idx >= 0 && static_cast<size_t>(idx) < vis->lines->size()) nextLine = idx;
                }
                if (nextCopy != s.hoverCopy || nextCollapse != s.hoverCollapse || nextAction != s.hoverAction ||
                    nextLine != s.hoverLine) {
                    s.hoverCopy = nextCopy;
                    s.hoverCollapse = nextCollapse;
                    s.hoverAction = nextAction;
                    s.hoverLine = nextLine;
                    vis->hoverCopy = nextCopy;
                    vis->hoverCollapse = nextCollapse;
                    vis->hoverAction = nextAction;
                    vis->hoverLine = nextLine;
                    dirtyCode();
                }
                return false;
            }
            case EventType::PointerLeave: {
                const bool sbChanged = sb && (sb->vBar.setHovered(false) || sb->hBar.setHovered(false) ||
                                              sb->vBar.setDragging(false) || sb->hBar.setDragging(false));
                if (s.hoverLine != -1 || s.hoverCopy || s.hoverCollapse || s.hoverAction != -1 || sbChanged) {
                    s.hoverLine = -1;
                    s.hoverCopy = false;
                    s.hoverCollapse = false;
                    s.hoverAction = -1;
                    vis->hoverLine = -1;
                    vis->hoverCopy = false;
                    vis->hoverCollapse = false;
                    vis->hoverAction = -1;
                    dirtyCode();
                }
                window().setCursor(CursorShape::Arrow);
                return false;
            }
            case EventType::PointerDown: {
                if (e.button != 0) return false;
                if (vis->collapsible && colRect.contains(winPos)) {
                    s.collapsed = !s.collapsed;
                    s.hoverLine = -1;
                    st.touch();
                    e.stop();
                    return true;
                }
                if (copyVisible && copyRect.contains(winPos)) {
                    if (Platform* p = platformOrNull()) p->setClipboardText(copyPayload);
                    s.copied = true;
                    st.touch();
                    postDelayed(1.6, [st]() {
                        if (st.valid() && st.peek().copied) {
                            st.mutate().copied = false;
                            st.touch();
                        }
                    });
                    e.stop();
                    return true;
                }
                const int actIdx = hitActionIndex(winPos);
                if (actIdx >= 0 && !vis->actions[static_cast<size_t>(actIdx)].disabled) {
                    auto fn = vis->actions[static_cast<size_t>(actIdx)].onClick;
                    if (fn) fn(copyPayload, langPayload);
                    e.stop();
                    return true;
                }
                if (!vis->collapsed && sb) {
                    const Rect vHost = vScrollHostOf(*vis);
                    if (sb->vBar.beginPress(winPos, true, vHost, s.scrollY, maxScrollY, true, area.h * 0.85f)) {
                        window().setCursor(CursorShape::Arrow);
                        vis->scrollY = s.scrollY;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    const Rect hHost = hScrollHostOf(*vis);
                    if (sb->hBar.beginPress(winPos, false, hHost, s.scrollX, maxScrollX, true, area.w * 0.85f)) {
                        window().setCursor(CursorShape::Arrow);
                        vis->scrollX = s.scrollX;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                }
                return false;
            }
            case EventType::PointerUp: {
                if (sb && (sb->vBar.dragging || sb->hBar.dragging)) {
                    sb->vBar.setDragging(false);
                    sb->hBar.setDragging(false);
                    const bool overV = sb->vBar.active() && sb->vBar.trackRect.contains(winPos);
                    const bool overH = !overV && sb->hBar.active() && sb->hBar.trackRect.contains(winPos);
                    sb->vBar.setHovered(overV);
                    sb->hBar.setHovered(overH);
                    if (overV || overH) window().setCursor(CursorShape::Arrow);
                    requestRedraw();
                    e.stop();
                    return true;
                }
                return false;
            }
            case EventType::Wheel: {
                if (vis->collapsed) return false;
                if (e.wheelX != 0.f && maxScrollX > 0.f) {
                    const float nextX = std::clamp(s.scrollX + e.wheelX * 48.f, 0.f, maxScrollX);
                    if (nextX != s.scrollX) {
                        s.scrollX = nextX;
                        st.touch();
                        return true;
                    }
                    return false;
                }
                if (e.shift && maxScrollX > 0.f) {
                    const float nextX = std::clamp(s.scrollX - e.wheel * 48.f, 0.f, maxScrollX);
                    if (nextX != s.scrollX) {
                        s.scrollX = nextX;
                        st.touch();
                        e.stop();
                        return true;
                    }
                } else if (!e.shift && maxScrollY > 0.f) {
                    const float nextY = std::clamp(s.scrollY - e.wheel * 48.f, 0.f, maxScrollY);
                    if (nextY != s.scrollY) {
                        s.scrollY = nextY;
                        st.touch();
                        e.stop();
                        return true;
                    }
                }
                return false;
            }
            default:
                return false;
        }
    };
}

}  // namespace

void CodeBlock(const CodeBlockProps& props, Modifier m) {
    const CodeLanguage& lang = findLanguage(props.language);
    auto layoutCache =
        UseMemo<std::shared_ptr<CodeLayoutCache>>(0xC0DE5CA1u, [] { return std::make_shared<CodeLayoutCache>(); });
    auto visual = buildCodeVisual(props, lang, *layoutCache);
    visual->cacheRef = layoutCache;

    // 内容变化复位悬停/横向滚动，但保留用户手动折叠状态（流式吐字不会意外展开用户已折叠的代码块）
    auto st = UseState<CodeViewState>(CodeViewState{});
    auto sb = UseMemo<std::shared_ptr<CodeScrollBars>>(0xC0DE5B01u, [] { return std::make_shared<CodeScrollBars>(); });
    if (!st.peek().collapsedInit) {
        CodeViewState& mut = st.mutate();
        mut.collapsedInit = true;
        mut.collapsed = props.collapsible && props.defaultCollapsed;
    }
    const uint64_t curKey = hashCodeContent(props.code, lang.name, props.enableHighlight);
    if (st.peek().contentKey != curKey) {
        CodeViewState& mut = st.mutate();
        mut.contentKey = curKey;
        mut.scrollX = 0.f;
        mut.hoverLine = -1;
        mut.hoverCopy = false;
        mut.copied = false;
        sb->vBar.setDragging(false);
        sb->hBar.setDragging(false);
    }
    const CodeViewState& stateSnap = st.peek();
    visual->collapsed = visual->collapsible && stateSnap.collapsed;
    visual->scrollX = stateSnap.scrollX;
    visual->scrollY = stateSnap.scrollY;
    visual->hoverLine = stateSnap.hoverLine;
    visual->hoverCopy = stateSnap.hoverCopy;
    visual->hoverCollapse = stateSnap.hoverCollapse;
    visual->hoverAction = stateSnap.hoverAction;
    visual->copied = stateSnap.copied;
    visual->scrollBars = sb;

    Semantics codeSem;
    codeSem.role = Role::Text;
    codeSem.label = (props.title != nullptr && *props.title != L'\0') ? std::wstring(props.title) : L"代码块";
    codeSem.value = std::wstring(props.code);

    EmitSpec spec;
    spec.kind = ComponentKind::Code;
    spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
    spec.visual = visual;
    spec.measure = measureCode;
    spec.draw = drawCode;
    spec.hitTestable = true;
    spec.semantics = &codeSem;
    spec.onEvent = makeCodeHandler(st, visual, sb, std::wstring(props.code),
                                   props.language ? std::wstring(props.language) : std::wstring(L"text"));

    // 代码块内边距由 measureCode 与 drawCode 内部统一管理，显式清零 Modifier::padding 避免外部误传造成双重留白
    Modifier style = std::move(m);
    style.padding(0.f);
    if ((stateSnap.hoverCopy || stateSnap.hoverCollapse || stateSnap.hoverAction >= 0) &&
        !(style.set & kModCursor)) {
        style.cursorShape(CursorShape::Hand);
    }
    if (props.framed) {
        style.background(visual->theme.background)
            .border(visual->borderColor, 1.f)
            .radius(visual->radius);
    }
    Emit(spec, std::move(style));
}

}  // namespace el::ui
