// Terminal 声明式组件实现：等宽字体探测、行级本地 Run 缓存（0 污染全局 LRU）、框线矢量直绘、选区、IME 与防抖 Resize。
#include "el/widgets/terminal.h"

#include "el/core/animation.h"
#include "el/core/input.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {

const TerminalTheme& defaultTerminalTheme(bool dark) {
    static const TerminalTheme kDark{
        .background = Color(0xFF14161Bu),
        .foreground = Color(0xFFE5E7EBu),
        .cursor = Color(0xFFE5E7EBu),
        .cursorText = Color(0xFF14161Bu),
        .selection = Color(0x663B82F6u),
        .ansi = {
            Color(0xFF1E222Au), Color(0xFFE06C75u), Color(0xFF98C379u), Color(0xFFE5C07Bu),
            Color(0xFF61AFEFu), Color(0xFFC678DDu), Color(0xFF56B6C2u), Color(0xFFABB2BFu),
            Color(0xFF5C6370u), Color(0xFFF47067u), Color(0xFFA9DC76u), Color(0xFFFFD866u),
            Color(0xFF78DCE8u), Color(0xFFAB9DF2u), Color(0xFF66D9EFu), Color(0xFFFFFFFFu),
        },
    };
    static const TerminalTheme kLight{
        .background = Color(0xFFFAFAFCu),
        .foreground = Color(0xFF1F2328u),
        .cursor = Color(0xFF1F2328u),
        .cursorText = Color(0xFFFAFAFCu),
        .selection = Color(0x4D3B82F6u),
        .ansi = {
            Color(0xFF24292Fu), Color(0xFFCF222Eu), Color(0xFF1A7F37u), Color(0xFF9A6700u),
            Color(0xFF0969DAu), Color(0xFF8250DFu), Color(0xFF1B7C83u), Color(0xFF6E7781u),
            Color(0xFF57606Au), Color(0xFFA40E26u), Color(0xFF2DA44Eu), Color(0xFFBF8700u),
            Color(0xFF218BFFu), Color(0xFFA475F9u), Color(0xFF3192AAu), Color(0xFF1F2328u),
        },
    };
    return dark ? kDark : kLight;
}

namespace {

constexpr float kScrollBarWidth = 6.f;
constexpr float kScrollBarMargin = 2.f;
constexpr double kDoubleClickMs = 400.0;
constexpr float kClickSlack = 4.f;
constexpr int kMaxAsciiRunCols = 16;

double monotonicMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

void pushCodepointWide(uint32_t cp, std::wstring& out) {
    if constexpr (sizeof(wchar_t) == 2) {
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<wchar_t>(cp));
        } else {
            cp -= 0x10000u;
            out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
        }
    } else {
        out.push_back(static_cast<wchar_t>(cp));
    }
}

Color resolveTermColor(terminal::TermColorMode mode, uint32_t val, Color defColor, const TerminalTheme& theme,
                       const terminal::TerminalModel* model = nullptr) {
    switch (mode) {
        case terminal::TermColorMode::Default:
            return defColor;
        case terminal::TermColorMode::Palette16:
            return theme.ansi[val & 0xFu];
        case terminal::TermColorMode::Palette256: {
            const uint32_t idx = val & 0xFFu;
            if (idx < 16u) return theme.ansi[idx];
            uint32_t ov = 0;
            if (model && model->hasPaletteOverride(static_cast<uint8_t>(idx), ov)) {
                return Color(0xFF000000u | (ov & 0xFFFFFFu));
            }
            if (idx < 232u) {
                const uint32_t c = idx - 16u;
                const uint32_t rIdx = c / 36u;
                const uint32_t gIdx = (c / 6u) % 6u;
                const uint32_t bIdx = c % 6u;
                const auto ch = [](uint32_t i) -> uint8_t {
                    return i == 0 ? 0u : static_cast<uint8_t>(55u + i * 40u);
                };
                return Color::argbV(0xFFu, (static_cast<uint32_t>(ch(rIdx)) << 16) |
                                               (static_cast<uint32_t>(ch(gIdx)) << 8) |
                                               static_cast<uint32_t>(ch(bIdx)));
            }
            const uint32_t gray = 8u + (idx - 232u) * 10u;
            return Color::argbV(0xFFu, (gray << 16) | (gray << 8) | gray);
        }
        case terminal::TermColorMode::Rgb24:
            return Color(0xFF000000u | (val & 0xFFFFFFu));
    }
    return defColor;
}

bool findWebLinkAt(const terminal::TerminalLine& line, int col, int maxCols, std::wstring& outUrl,
                     int& outStartCol, int& outEndCol) {
    const int limit = std::min(maxCols, std::min(line.trimmedLength(), static_cast<int>(line.cells.size())));
    if (col < 0 || col >= limit) return false;
    auto isUrlChar = [](uint32_t cp) -> bool {
        if (cp <= 0x20u || cp == 0x7Fu) return false;
        if (cp == '<' || cp == '>' || cp == '"' || cp == '\'' || cp == '`') return false;
        return cp < 0x110000u;
    };
    auto isTrailPunct = [](wchar_t ch) -> bool {
        return ch == L'.' || ch == L',' || ch == L';' || ch == L':' || ch == L'!' || ch == L'?' ||
               ch == L')' || ch == L']' || ch == L'}';
    };

    std::wstring rowStr;
    std::vector<int> strToCol;
    rowStr.reserve(static_cast<size_t>(limit));
    strToCol.reserve(static_cast<size_t>(limit));
    int targetIdx = -1;
    for (int c = 0; c < limit; ++c) {
        const terminal::Cell& cell = line.cells[static_cast<size_t>(c)];
        if (cell.isWideTrail()) continue;
        if (c == col || (c + 1 == col && cell.width() == 2)) targetIdx = static_cast<int>(rowStr.size());
        const uint32_t cp = cell.codepoint();
        rowStr.push_back(cp == 0 ? L' ' : static_cast<wchar_t>(cp <= 0xFFFFu ? cp : 0xFFFDu));
        strToCol.push_back(c);
    }
    if (targetIdx < 0 || !isUrlChar(static_cast<uint32_t>(rowStr[static_cast<size_t>(targetIdx)]))) return false;

    int l = targetIdx;
    int r = targetIdx + 1;
    while (l > 0 && isUrlChar(static_cast<uint32_t>(rowStr[static_cast<size_t>(l - 1)]))) --l;
    while (r < static_cast<int>(rowStr.size()) && isUrlChar(static_cast<uint32_t>(rowStr[static_cast<size_t>(r)]))) ++r;
    while (r > l && isTrailPunct(rowStr[static_cast<size_t>(r - 1)])) --r;
    if (targetIdx < l || targetIdx >= r) return false;

    const std::wstring_view tok(rowStr.data() + l, static_cast<size_t>(r - l));
    size_t schemePos = tok.find(L"https://");
    if (schemePos == std::wstring_view::npos) schemePos = tok.find(L"http://");
    if (schemePos == std::wstring_view::npos) return false;

    const int urlStartIdx = l + static_cast<int>(schemePos);
    if (targetIdx < urlStartIdx || r - urlStartIdx < 10) return false;
    outUrl.assign(rowStr.data() + urlStartIdx, static_cast<size_t>(r - urlStartIdx));
    outStartCol = strToCol[static_cast<size_t>(urlStartIdx)];
    const int lastCol = strToCol[static_cast<size_t>(r - 1)];
    outEndCol = lastCol + std::max(1, line.cells[static_cast<size_t>(lastCol)].width());
    return true;
}

bool isBoxOrBlockGlyph(uint32_t cp) {
    return (cp >= 0x2500u && cp <= 0x259Fu) || (cp >= 0xE0B0u && cp <= 0xE0B3u);
}

// 像素级自绘框线/方块/Powerline 字符，返回 false 表示回退常规字体绘制
bool drawBoxOrBlockGlyph(Canvas& c, uint32_t cp, const Rect& r, Color color) {
    const float x = r.x;
    const float y = r.y;
    const float w = r.w;
    const float h = r.h;
    const float cx = x + w * 0.5f;
    const float cy = y + h * 0.5f;
    const float lw = std::max(1.f, std::round(std::min(w, h) * 0.11f));

    // ---- Block Elements U+2580..U+259F ----
    if (cp == 0x2580u) { c.fillRect(Rect{ x, y, w, h * 0.5f }, color); return true; }
    if (cp >= 0x2581u && cp <= 0x2588u) {
        const float frac = static_cast<float>(cp - 0x2580u) / 8.f;
        const float bh = h * frac;
        c.fillRect(Rect{ x, y + h - bh, w, bh }, color);
        return true;
    }
    if (cp >= 0x2589u && cp <= 0x258Fu) {
        const float frac = static_cast<float>(0x2590u - cp) / 8.f;
        c.fillRect(Rect{ x, y, w * frac, h }, color);
        return true;
    }
    if (cp == 0x2590u) { c.fillRect(Rect{ cx, y, w * 0.5f, h }, color); return true; }
    if (cp >= 0x2591u && cp <= 0x2593u) {
        const float a = (cp == 0x2591u) ? 0.25f : (cp == 0x2592u ? 0.50f : 0.75f);
        c.fillRect(r, color.withAlpha(a));
        return true;
    }
    if (cp == 0x2594u) { c.fillRect(Rect{ x, y, w, h * 0.125f }, color); return true; }
    if (cp == 0x2595u) { c.fillRect(Rect{ x + w * 0.875f, y, w * 0.125f, h }, color); return true; }

    // ---- Powerline Triangles U+E0B0..U+E0B3 ----
    if (cp == 0xE0B0u) {
        Path p;
        p.moveTo(x, y);
        p.lineTo(x + w, cy);
        p.lineTo(x, y + h);
        p.close();
        c.fillPath(p, color);
        return true;
    }
    if (cp == 0xE0B2u) {
        Path p;
        p.moveTo(x + w, y);
        p.lineTo(x, cy);
        p.lineTo(x + w, y + h);
        p.close();
        c.fillPath(p, color);
        return true;
    }
    if (cp == 0xE0B1u) {
        Path p;
        p.moveTo(x, y);
        p.lineTo(x + w, cy);
        p.lineTo(x, y + h);
        c.strokePath(p, color, lw);
        return true;
    }
    if (cp == 0xE0B3u) {
        Path p;
        p.moveTo(x + w, y);
        p.lineTo(x, cy);
        p.lineTo(x + w, y + h);
        c.strokePath(p, color, lw);
        return true;
    }

    // ---- 常见 Box Drawing：单线/粗线/双线/圆角 ----
    // 掩码：bit0=左, bit1=右, bit2=上, bit3=下, bit4=粗, bit5=双
    uint8_t mask = 0;
    switch (cp) {
        case 0x2500u: mask = 0x03; break;
        case 0x2501u: mask = 0x13; break;
        case 0x2502u: mask = 0x0C; break;
        case 0x2503u: mask = 0x1C; break;
        case 0x250Cu: case 0x256Du: mask = 0x0A; break;
        case 0x250Fu: mask = 0x1A; break;
        case 0x2510u: case 0x256Eu: mask = 0x09; break;
        case 0x2513u: mask = 0x19; break;
        case 0x2514u: case 0x2570u: mask = 0x06; break;
        case 0x2517u: mask = 0x16; break;
        case 0x2518u: case 0x256Fu: mask = 0x05; break;
        case 0x251Bu: mask = 0x15; break;
        case 0x251Cu: mask = 0x0E; break;
        case 0x2523u: mask = 0x1E; break;
        case 0x2524u: mask = 0x0D; break;
        case 0x252Bu: mask = 0x1D; break;
        case 0x252Cu: mask = 0x0B; break;
        case 0x2533u: mask = 0x1B; break;
        case 0x2534u: mask = 0x07; break;
        case 0x253Bu: mask = 0x17; break;
        case 0x253Cu: mask = 0x0F; break;
        case 0x254Bu: mask = 0x1F; break;
        case 0x2550u: mask = 0x23; break;
        case 0x2551u: mask = 0x2C; break;
        case 0x2554u: mask = 0x2A; break;
        case 0x2557u: mask = 0x29; break;
        case 0x255Au: mask = 0x26; break;
        case 0x255Du: mask = 0x25; break;
        case 0x2560u: mask = 0x2E; break;
        case 0x2563u: mask = 0x2D; break;
        case 0x2566u: mask = 0x2B; break;
        case 0x2569u: mask = 0x27; break;
        case 0x256Cu: mask = 0x2F; break;
        case 0x2571u: c.drawLine({ x + w, y }, { x, y + h }, color, lw); return true;
        case 0x2572u: c.drawLine({ x, y }, { x + w, y + h }, color, lw); return true;
        case 0x2573u:
            c.drawLine({ x + w, y }, { x, y + h }, color, lw);
            c.drawLine({ x, y }, { x + w, y + h }, color, lw);
            return true;
        case 0x2574u: mask = 0x01; break;
        case 0x2575u: mask = 0x04; break;
        case 0x2576u: mask = 0x02; break;
        case 0x2577u: mask = 0x08; break;
        default: return false;
    }

    const float t = (mask & 0x10u) ? lw * 1.8f : lw;
    const float halfT = t * 0.5f;
    if (mask & 0x20u) {
        const float gap = std::max(1.2f, lw);
        if (mask & 0x01u) {
            c.fillRect(Rect{ x, cy - gap - halfT, w * 0.5f + gap, t }, color);
            c.fillRect(Rect{ x, cy + gap - halfT, w * 0.5f + gap, t }, color);
        }
        if (mask & 0x02u) {
            c.fillRect(Rect{ cx - gap, cy - gap - halfT, w * 0.5f + gap, t }, color);
            c.fillRect(Rect{ cx - gap, cy + gap - halfT, w * 0.5f + gap, t }, color);
        }
        if (mask & 0x04u) {
            c.fillRect(Rect{ cx - gap - halfT, y, t, h * 0.5f + gap }, color);
            c.fillRect(Rect{ cx + gap - halfT, y, t, h * 0.5f + gap }, color);
        }
        if (mask & 0x08u) {
            c.fillRect(Rect{ cx - gap - halfT, cy - gap, t, h * 0.5f + gap }, color);
            c.fillRect(Rect{ cx + gap - halfT, cy - gap, t, h * 0.5f + gap }, color);
        }
        return true;
    }

    if (mask & 0x01u) c.fillRect(Rect{ x, cy - halfT, w * 0.5f + halfT, t }, color);
    if (mask & 0x02u) c.fillRect(Rect{ cx - halfT, cy - halfT, w * 0.5f + halfT, t }, color);
    if (mask & 0x04u) c.fillRect(Rect{ cx - halfT, y, t, h * 0.5f + halfT }, color);
    if (mask & 0x08u) c.fillRect(Rect{ cx - halfT, cy - halfT, t, h * 0.5f + halfT }, color);
    return true;
}

bool isWordChar(uint32_t cp) {
    if (cp == '_' || cp == '-' || cp == '.' || cp == '/' || cp == ':' || cp == '~') return true;
    if (cp < 128u) return std::iswalnum(static_cast<wint_t>(cp)) != 0;
    return cp >= 0x80u;
}

std::wstring quoteShellPath(std::wstring_view path) {
    if (path.find_first_of(L" \t'\"()&") == std::wstring_view::npos) return std::wstring(path);
    std::wstring out = L"\"";
    for (wchar_t ch : path) {
        if (ch == L'"') out.append(L"\\\"");
        else out.push_back(ch);
    }
    out.push_back(L'"');
    return out;
}

struct CachedRun {
    int startCol = 0;
    Color fg{};
    std::unique_ptr<TextLayout> owned;
    const TextLayout* fallback = nullptr;
    bool isWideOrNonAscii = false;
    int colSpan = 1;
};

struct CachedBox {
    int col = 0;
    uint32_t cp = 0;
    Color fg{};
};

struct CachedRow {
    uint64_t seqLine = ~0ull;
    uint64_t version = 0;
    uint64_t styleEpoch = 0;
    std::vector<CachedRun> runs;
    std::vector<CachedBox> boxes;
};

void armSyncOutputTimeout(std::weak_ptr<terminal::TerminalModel> weakModel,
                          std::shared_ptr<bool> syncArmed) {
    if (*syncArmed) return;
    *syncArmed = true;
    postDelayed(0.205, [weakModel = std::move(weakModel), syncArmed = std::move(syncArmed)]() {
        *syncArmed = false;
        auto m = weakModel.lock();
        if (!m) return;
        if (m->isSynchronizedOutput() && m->synchronizedOutputTimedOut(monotonicMs())) {
            m->expireSynchronizedOutput();
            requestRedraw();
        }
    });
}

void scheduleDrainStep(std::weak_ptr<terminal::TerminalModel> weakModel,
                       std::shared_ptr<bool> armed,
                       std::shared_ptr<bool> syncArmed) {
    if (*armed) return;
    *armed = true;
    postDelayed(0.0, [weakModel = std::move(weakModel), armed = std::move(armed),
                      syncArmed = std::move(syncArmed)]() {
        *armed = false;
        auto m = weakModel.lock();
        if (!m) return;
        const bool stillMore = m->drain(10.0);
        if (!m->isSynchronizedOutput() || m->synchronizedOutputTimedOut(monotonicMs())) {
            if (m->synchronizedOutputTimedOut(monotonicMs())) m->expireSynchronizedOutput();
            requestRedraw();
        } else {
            armSyncOutputTimeout(weakModel, syncArmed);
        }
        if (stillMore) {
            scheduleDrainStep(weakModel, armed, syncArmed);
        }
    });
}

}  // namespace

namespace detail {
struct TerminalViewState {
    std::shared_ptr<terminal::TerminalModel> ownedFallbackModel;
    std::weak_ptr<terminal::TerminalModel> boundModel;
    uint64_t modelBindGen = 0;

    // 字体探测与格网度量缓存
    std::wstring reqFamily;
    std::wstring resolvedFamily;
    float reqFontSize = 0.f;
    float reqLineScale = 0.f;
    float cachedDpi = 0.f;
    float cellW = 8.f;
    float cellH = 16.f;
    uint64_t styleEpoch = 1;

    // 滚动与选区（统一使用单调绝对行号 seqLine，并隔离主/备屏视图态）
    uint64_t viewportSeqLine = 0;
    bool stickToBottom = true;
    bool lastInAlt = false;
    uint64_t savedNormalViewportSeq = 0;
    bool savedNormalStickToBottom = true;
    bool hasSel = false;
    bool selecting = false;
    bool blockSel = false;
    uint64_t selAnchorSeq = 0;
    int selAnchorCol = 0;
    uint64_t selFocusSeq = 0;
    int selFocusCol = 0;

    // 鼠标双击/三击与链接悬停
    double lastClickMs = -1.0;
    Point lastClickPos{};
    int clickStreak = 0;
    bool mouseTrackingPressed = false;
    int mouseTrackingButton = -1;
    uint32_t hoverLinkId = 0;
    uint32_t pressedLinkId = 0;
    uint64_t hoverWebSeq = ~0ull;
    int hoverWebStartCol = -1;
    int hoverWebEndCol = -1;
    std::wstring hoverWebUrl;
    std::wstring pressedWebUrl;
    bool draggedSinceDown = false;

    // 滚动条拖动
    bool draggingBar = false;
    float dragAnchorY = 0.f;
    uint64_t dragStartSeq = 0;

    // Ctrl+Shift+F 内置滚动区搜索
    bool searchOpen = false;
    bool searchCaseSensitive = false;
    std::wstring searchQuery;
    std::vector<terminal::TerminalSearchResult> searchMatches;
    int searchActiveIdx = -1;
    uint64_t searchMatchedVersion = 0;

    // 焦点与光标闪烁（独立定时器，静止/隐藏时 0 唤醒）
    bool focused = false;
    bool cursorBlinkPref = true;
    bool blinkOn = true;
    bool blinkRunning = false;
    bool blinkResumeArmed = false;
    uint64_t blinkGen = 0;
    std::wstring composition;
    wchar_t pendingHighSurrogate = 0;

    // 防抖 Resize
    bool hasInitialResize = false;
    bool resizeArmed = false;
    int pendingResizeCols = 0;
    int pendingResizeRows = 0;

    // 行级本地 Run 缓存
    std::vector<CachedRow> rowCache;
    uint64_t lastThemeHash = 0;

    void ensureFontMetrics(const wchar_t* wanted, float fontSize, float lineScale, float dpiScale) {
        const std::wstring wantStr = (wanted && *wanted) ? wanted : L"Cascadia Mono";
        if (reqFamily == wantStr && reqFontSize == fontSize && reqLineScale == lineScale && cachedDpi == dpiScale &&
            !resolvedFamily.empty()) {
            return;
        }
        reqFamily = wantStr;
        reqFontSize = fontSize;
        reqLineScale = lineScale;
        cachedDpi = dpiScale;

        const wchar_t* candidates[4] = { wantStr.c_str(), L"Cascadia Mono", L"Consolas", L"Courier New" };
        resolvedFamily = L"Consolas";
        float chosenW = 8.f;
        float chosenH = fontSize * lineScale;
        for (const wchar_t* fam : candidates) {
            if (!fam || !*fam) continue;
            FontSpec spec;
            spec.family = fam;
            spec.size = fontSize;
            const TextMetrics mi = shaper().measure(L"i", spec, kInfinity, false);
            const TextMetrics mw = shaper().measure(L"W", spec, kInfinity, false);
            const TextMetrics m32 = shaper().measure(L"0123456789ABCDEF0123456789ABCDEF", spec, kInfinity, false);
            if (mw.width > 1.f && std::fabs(mi.width - mw.width) <= 0.6f && m32.width > 10.f) {
                resolvedFamily = fam;
                chosenW = m32.width / 32.f;
                chosenH = std::max(mw.height, fontSize);
                break;
            }
        }
        // cellW 保留字体真实浮点 advance，避免多列 ASCII Run 累积漂移出现半格缝隙
        cellW = std::max(4.f, chosenW);
        cellH = std::max(8.f, std::round(chosenH * lineScale * dpiScale) / dpiScale);
        ++styleEpoch;
        rowCache.clear();
    }

    void bindModel(const std::shared_ptr<terminal::TerminalModel>& model) {
        if (boundModel.lock() == model) return;
        boundModel = model;
        ++modelBindGen;
        hasInitialResize = false;
        resizeArmed = false;
        rowCache.clear();
        hasSel = false;
        selecting = false;
        stickToBottom = true;
        viewportSeqLine = model->baseSeqLine();
        lastInAlt = model->isAltBuffer();
        savedNormalViewportSeq = viewportSeqLine;
        savedNormalStickToBottom = true;

        const WindowPostToken token = currentWindowPostToken();
        std::weak_ptr<terminal::TerminalModel> weakModel = model;
        // 每次绑定独立分配 drain/sync 调度标记，避免切换 model 时与旧模型定时器互相干扰
        auto armed = std::make_shared<bool>(false);
        auto syncArmed = std::make_shared<bool>(false);

        model->setWakeCallback([token, weakModel, armed, syncArmed]() {
            postToWindow(
                token,
                [weakModel, armed, syncArmed]() {
                    auto m = weakModel.lock();
                    if (!m) return;
                    const bool more = m->drain(10.0);
                    if (!m->isSynchronizedOutput() || m->synchronizedOutputTimedOut(monotonicMs())) {
                        if (m->synchronizedOutputTimedOut(monotonicMs())) m->expireSynchronizedOutput();
                        requestRedraw();
                    } else {
                        armSyncOutputTimeout(weakModel, syncArmed);
                    }
                    if (more) {
                        scheduleDrainStep(weakModel, armed, syncArmed);
                    }
                },
                PostScope::CallbackOnly);
        });
    }
};
}  // namespace detail

TerminalSession::TerminalSession() : state_(std::make_shared<detail::TerminalViewState>()) {}
TerminalSession::~TerminalSession() = default;

namespace {
using TerminalViewState = detail::TerminalViewState;

struct TerminalVisual : VisualBase {
    std::shared_ptr<TerminalViewState> st;
    std::shared_ptr<terminal::TerminalModel> model;
    TerminalTheme theme{};
    std::wstring fontFamily;
    float fontSize = 13.f;
    float lineHeightScale = 1.2f;
    float padding = 8.f;
    float radius = 0.f;
    Color borderColor{};
    bool framed = true;
    bool cursorBlink = true;
    terminal::CursorShape defaultCursor = terminal::CursorShape::Block;
    bool copyOnSelect = false;
    bool rightClickPaste = true;
    bool dropFilesAsPath = true;
    bool altClickMovesCursor = true;
    bool enableWebLinks = true;
    bool enableSearch = true;
    bool showScrollbar = true;
    bool readOnly = false;
    std::function<void(std::wstring_view)> onLinkClick;
    Semantics semantics{};
};

TerminalTheme effectiveThemeOf(const TerminalVisual& v) {
    TerminalTheme eff = v.theme;
    if (v.model) {
        uint32_t ov = 0;
        if (v.model->hasForegroundOverride(ov)) eff.foreground = Color(0xFF000000u | ov);
        if (v.model->hasBackgroundOverride(ov)) eff.background = Color(0xFF000000u | ov);
        if (v.model->hasCursorColorOverride(ov)) eff.cursor = Color(0xFF000000u | ov);
        for (int i = 0; i < 16; ++i) {
            if (v.model->hasPaletteOverride(static_cast<uint8_t>(i), ov)) {
                eff.ansi[i] = Color(0xFF000000u | ov);
            }
        }
    }
    return eff;
}

Rect searchBarRectOf(const TerminalVisual& v) {
    const float w = std::min(316.f, std::max(200.f, v.content.w - 24.f));
    const float h = 30.f;
    return Rect{ v.content.right() - w - 12.f, v.content.y + 8.f, w, h };
}

void refreshSearchMatches(TerminalViewState& st, const terminal::TerminalModel& m, bool jumpToClosest) {
    st.searchMatchedVersion = m.contentVersion();
    if (st.searchQuery.empty()) {
        st.searchMatches.clear();
        st.searchActiveIdx = -1;
        return;
    }
    st.searchMatches = m.search(st.searchQuery, { .caseSensitive = st.searchCaseSensitive });
    if (st.searchMatches.empty()) {
        st.searchActiveIdx = -1;
        return;
    }
    if (jumpToClosest || st.searchActiveIdx < 0 || st.searchActiveIdx >= static_cast<int>(st.searchMatches.size())) {
        st.searchActiveIdx = static_cast<int>(st.searchMatches.size()) - 1;
    }
}

void scrollToSearchMatch(TerminalViewState& st, const terminal::TerminalModel& m, int idx) {
    if (idx < 0 || idx >= static_cast<int>(st.searchMatches.size())) return;
    st.searchActiveIdx = idx;
    const uint64_t targetSeq = st.searchMatches[static_cast<size_t>(idx)].seqLine;
    const uint64_t minSeq = m.evictedLines();
    const uint64_t baseSeq = m.baseSeqLine();
    const int nRows = std::max(1, m.rows());
    const uint64_t half = static_cast<uint64_t>(nRows / 2);
    const uint64_t desired = targetSeq > half ? (targetSeq - half) : 0;
    st.viewportSeqLine = std::clamp(desired, minSeq, std::max(minSeq, baseSeq));
    st.stickToBottom = (st.viewportSeqLine >= baseSeq);
}

}  // namespace

std::pair<int, int> TerminalSession::searchAndNavigate(const terminal::TerminalModel& model, std::wstring_view query,
                                                       int step, bool openOverlay) {
    if (!state_) return { 0, 0 };
    if (query.empty()) {
        state_->searchQuery.clear();
        state_->searchMatches.clear();
        state_->searchActiveIdx = -1;
        state_->searchOpen = false;
        return { 0, 0 };
    }
    const bool queryChanged = (state_->searchQuery != query);
    if (queryChanged) {
        state_->searchQuery.assign(query);
    }
    state_->searchOpen = openOverlay;
    if (queryChanged || state_->searchMatchedVersion != model.contentVersion()) {
        refreshSearchMatches(*state_, model, queryChanged);
    }
    const int total = static_cast<int>(state_->searchMatches.size());
    if (total <= 0) return { 0, 0 };
    if (step != 0) {
        const int cur = std::clamp(state_->searchActiveIdx, 0, total - 1);
        const int next = (cur + step % total + total) % total;
        scrollToSearchMatch(*state_, model, next);
    } else if (queryChanged) {
        scrollToSearchMatch(*state_, model, state_->searchActiveIdx);
    }
    return { state_->searchActiveIdx + 1, total };
}

namespace {

Rect contentRectOf(const TerminalVisual& v) {
    const float barReserve = v.showScrollbar ? (kScrollBarWidth + kScrollBarMargin * 2.f) : 0.f;
    return Rect{
        v.content.x + v.padding,
        v.content.y + v.padding,
        std::max(0.f, v.content.w - v.padding * 2.f - barReserve),
        std::max(0.f, v.content.h - v.padding * 2.f),
    };
}

uint64_t clampViewport(const TerminalVisual& v, uint64_t desired) {
    const uint64_t minSeq = v.model->evictedLines();
    const uint64_t maxSeq = v.model->baseSeqLine();
    return std::clamp(desired, minSeq, std::max(minSeq, maxSeq));
}

void syncSelectionRange(const TerminalViewState& st, uint64_t& loSeq, int& loCol, uint64_t& hiSeq, int& hiCol) {
    loSeq = st.selAnchorSeq;
    loCol = st.selAnchorCol;
    hiSeq = st.selFocusSeq;
    hiCol = st.selFocusCol;
    if (loSeq > hiSeq || (loSeq == hiSeq && loCol > hiCol)) {
        std::swap(loSeq, hiSeq);
        std::swap(loCol, hiCol);
    }
}

bool cellSelected(const TerminalViewState& st, uint64_t seq, int col) {
    if (!st.hasSel) return false;
    uint64_t loSeq = 0, hiSeq = 0;
    int loCol = 0, hiCol = 0;
    syncSelectionRange(st, loSeq, loCol, hiSeq, hiCol);
    if (seq < loSeq || seq > hiSeq) return false;
    if (st.blockSel) {
        const int c0 = std::min(loCol, hiCol);
        const int c1 = std::max(loCol, hiCol);
        return col >= c0 && col < c1;
    }
    if (loSeq == hiSeq) return col >= loCol && col < hiCol;
    if (seq == loSeq) return col >= loCol;
    if (seq == hiSeq) return col < hiCol;
    return true;
}

void scheduleBlinkTick(std::weak_ptr<TerminalViewState> weakSt,
                       std::weak_ptr<terminal::TerminalModel> weakM, uint64_t gen) {
    postDelayed(0.53, [weakSt = std::move(weakSt), weakM = std::move(weakM), gen]() {
        auto s = weakSt.lock();
        auto m = weakM.lock();
        if (!s || !m || s->blinkGen != gen) return;
        if (!s->focused || !s->cursorBlinkPref || !m->cursorVisible() || !m->cursorBlinkFromVt() ||
            !windowIsActive()) {
            s->blinkOn = true;
            s->blinkRunning = false;
            return;
        }
        s->blinkOn = !s->blinkOn;
        requestRedraw();
        scheduleBlinkTick(weakSt, weakM, gen);
    });
}

void scheduleBlinkIfNeeded(const std::shared_ptr<TerminalViewState>& st, const TerminalVisual& v) {
    st->cursorBlinkPref = v.cursorBlink;
    const bool wantBlink = st->focused && st->cursorBlinkPref && v.model->cursorVisible() &&
                           v.model->cursorBlinkFromVt() && windowIsActive();
    if (!wantBlink) {
        ++st->blinkGen;
        st->blinkOn = true;
        st->blinkRunning = false;
        return;
    }
    const uint64_t gen = ++st->blinkGen;
    st->blinkOn = true;
    st->blinkRunning = true;
    scheduleBlinkTick(st, v.model, gen);
}

void updateImeRect(const TerminalVisual& v) {
    const Rect area = contentRectOf(v);
    const float cx = area.x + static_cast<float>(v.model->cursorX()) * v.st->cellW;
    const float cy = area.y + static_cast<float>(v.model->cursorY()) * v.st->cellH;
    el::setFocusedImeRect(Rect{ cx, cy, std::max(2.f, v.st->cellW), v.st->cellH });
}

void hitTestCell(const TerminalVisual& v, Point winPos, uint64_t& outSeq, int& outCol, int& outScreenRow) {
    const Rect area = contentRectOf(v);
    const int nCols = std::max(1, v.model->cols());
    const int nRows = std::max(1, v.model->rows());
    const float rx = winPos.x - area.x;
    const float ry = winPos.y - area.y;
    outScreenRow = std::clamp(static_cast<int>(std::floor(ry / v.st->cellH)), 0, nRows - 1);
    outCol = std::clamp(static_cast<int>(std::floor(rx / v.st->cellW)), 0, nCols);
    const uint64_t vp = v.st->stickToBottom ? v.model->baseSeqLine() : clampViewport(v, v.st->viewportSeqLine);
    const uint64_t maxSeq = v.model->endSeqLine();
    outSeq = std::min(vp + static_cast<uint64_t>(outScreenRow), maxSeq > 0 ? maxSeq - 1 : 0);
}

void rebuildCachedRow(const TerminalVisual& v, const TerminalTheme& effTheme, CachedRow& row, uint64_t seqLine,
                      const terminal::TerminalLine& line, uint64_t styleEpoch) {
    row.seqLine = seqLine;
    row.version = line.version;
    row.styleEpoch = styleEpoch;
    row.runs.clear();
    row.boxes.clear();

    const int cols = std::min(v.model->cols(), static_cast<int>(line.cells.size()));
    std::wstring asciiBuf;
    Color runFg{};
    bool runBold = false;
    bool runItalic = false;
    int runStartCol = -1;

    auto makeLayout = [&](const std::wstring& txt, bool bold, bool italic) -> std::pair<std::unique_ptr<TextLayout>, const TextLayout*> {
        FontSpec spec;
        spec.family = v.st->resolvedFamily.c_str();
        spec.size = v.fontSize;
        spec.weight = bold ? 700 : 400;
        spec.italic = italic;
        auto owned = shaper().createLayout(txt, spec, kInfinity, false, false);
        const TextLayout* fb = owned ? nullptr : shaper().layout(txt, spec, kInfinity, false, false);
        return { std::move(owned), fb };
    };

    auto flushAscii = [&]() {
        if (asciiBuf.empty()) return;
        auto [owned, fb] = makeLayout(asciiBuf, runBold, runItalic);
        row.runs.push_back(CachedRun{
            runStartCol, runFg, std::move(owned), fb, false, static_cast<int>(asciiBuf.size()),
        });
        asciiBuf.clear();
        runStartCol = -1;
    };

    for (int col = 0; col < cols; ++col) {
        const terminal::Cell& cell = line.cells[static_cast<size_t>(col)];
        if (cell.isWideTrail() || cell.isInvisible()) {
            flushAscii();
            continue;
        }
        const uint32_t cp = cell.codepoint();
        if (cp == 0 && !cell.isCombined()) {
            flushAscii();
            continue;
        }

        Color fg = resolveTermColor(cell.fgMode(), cell.fgColor(), effTheme.foreground, effTheme, v.model.get());
        Color bg = resolveTermColor(cell.bgMode(), cell.bgColor(), effTheme.background, effTheme, v.model.get());
        if (cell.isInverse()) std::swap(fg, bg);
        if (cell.isDim()) fg = fg.mix(bg, 0.35f);

        if (!cell.isCombined() && isBoxOrBlockGlyph(cp)) {
            flushAscii();
            row.boxes.push_back(CachedBox{ col, cp, fg });
            continue;
        }

        const bool bold = cell.isBold();
        const bool italic = cell.isItalic();
        if (!cell.isCombined() && cp >= 0x20u && cp <= 0x7Eu) {
            if (cp == ' ') {
                // 空格无需绘制字形（背景已在 Pass 1 绘出）
                flushAscii();
                continue;
            }
            const bool canMerge = !asciiBuf.empty() && static_cast<int>(asciiBuf.size()) < kMaxAsciiRunCols &&
                                  runStartCol + static_cast<int>(asciiBuf.size()) == col &&
                                  runFg == fg && runBold == bold && runItalic == italic;
            if (!canMerge) {
                flushAscii();
                runStartCol = col;
                runFg = fg;
                runBold = bold;
                runItalic = italic;
            }
            asciiBuf.push_back(static_cast<wchar_t>(cp));
            continue;
        }

        // 非 ASCII / 宽字符 / 组合字符单独对齐到格子坐标
        flushAscii();
        std::wstring glyph;
        if (cell.isCombined()) {
            if (const auto* comb = line.findCombined(col)) {
                for (char32_t c32 : *comb) pushCodepointWide(static_cast<uint32_t>(c32), glyph);
            }
        } else {
            pushCodepointWide(cp, glyph);
        }
        if (!glyph.empty()) {
            auto [owned, fb] = makeLayout(glyph, bold, italic);
            row.runs.push_back(CachedRun{ col, fg, std::move(owned), fb, true, std::max(1, cell.width()) });
        }
    }
    flushAscii();
}

Size measureTerminal(const void* raw, const Constraints& c) {
    (void)raw;
    const float w = isFinite(c.maxW) ? c.maxW : std::max(c.minW, 640.f);
    const float h = isFinite(c.maxH) ? c.maxH : std::max(c.minH, 360.f);
    return { w, h };
}

void drawTerminal(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TerminalVisual*>(raw);
    const TerminalViewState& st = *v.st;

    const float dpiScale = c.dpiScale();
    v.st->ensureFontMetrics(v.fontFamily.c_str(), v.fontSize, v.lineHeightScale, dpiScale);

    // 同步基础主题色至引擎（用于 OSC 4/10/11/12 查询），并应用动态覆盖
    {
        uint32_t ansiRgb[16]{};
        for (int i = 0; i < 16; ++i) ansiRgb[i] = v.theme.ansi[i].argb & 0xFFFFFFu;
        v.model->setThemeRgb(v.theme.foreground.argb & 0xFFFFFFu, v.theme.background.argb & 0xFFFFFFu,
                             v.theme.cursor.argb & 0xFFFFFFu, ansiRgb);
    }
    const TerminalTheme effTheme = effectiveThemeOf(v);

    // 绘制外框（圆角仅在框线层，内容区用直角 pushClip 保留 ClearType 且零离屏层开销）
    if (v.framed) {
        c.fillRoundRect(v.bounds, v.radius, effTheme.background);
        const Color border = v.st->focused ? Tok::color(Tk::kColorPrimary) : v.borderColor;
        c.strokeRoundRect(v.bounds, v.radius, border, 1.f);
    } else {
        c.fillRect(v.bounds, effTheme.background);
    }

    const Rect area = contentRectOf(v);
    if (area.w <= 4.f || area.h <= 4.f) return;

    // 防抖计算目标行列数（DrawFn 只读调度定时器，不在绘制期同步重排）
    const int targetCols = std::max(2, static_cast<int>(std::floor(area.w / st.cellW)));
    const int targetRows = std::max(1, static_cast<int>(std::floor(area.h / st.cellH)));
    if (targetCols != v.model->cols() || targetRows != v.model->rows()) {
        v.st->pendingResizeCols = targetCols;
        v.st->pendingResizeRows = targetRows;
        if (!v.st->resizeArmed) {
            v.st->resizeArmed = true;
            const double delay = v.st->hasInitialResize ? 0.04 : 0.0;
            const uint64_t bindGen = v.st->modelBindGen;
            std::weak_ptr<TerminalViewState> weakSt = v.st;
            std::weak_ptr<terminal::TerminalModel> weakM = v.model;
            postDelayed(delay, [weakSt, weakM, bindGen]() {
                auto s = weakSt.lock();
                auto m = weakM.lock();
                if (!s || !m || s->modelBindGen != bindGen) return;
                s->resizeArmed = false;
                s->hasInitialResize = true;
                if (s->pendingResizeCols >= 2 && s->pendingResizeRows >= 1) {
                    m->resize(s->pendingResizeCols, s->pendingResizeRows);
                    s->rowCache.clear();
                    if (s->stickToBottom) s->viewportSeqLine = m->baseSeqLine();
                    requestRedraw();
                }
            });
        }
    }

    const uint64_t themeHash = (static_cast<uint64_t>(effTheme.background.argb) << 32) ^
                               static_cast<uint64_t>(effTheme.foreground.argb) ^
                               (static_cast<uint64_t>(effTheme.cursor.argb) << 16) ^
                               static_cast<uint64_t>(effTheme.ansi[1].argb) ^
                               (static_cast<uint64_t>(effTheme.ansi[4].argb) << 8);
    if (v.st->lastThemeHash != themeHash) {
        v.st->lastThemeHash = themeHash;
        ++v.st->styleEpoch;
        v.st->rowCache.clear();
    }

    if (v.st->searchOpen && !v.st->searchQuery.empty() &&
        v.st->searchMatchedVersion != v.model->contentVersion()) {
        refreshSearchMatches(*v.st, *v.model, false);
    }

    // 同步闪烁偏好；若 VT/属性关闭闪烁则立刻停表，再次开启时补挂一次闪烁调度
    v.st->cursorBlinkPref = v.cursorBlink;
    const bool wantBlink = v.st->focused && v.cursorBlink && v.model->cursorVisible() &&
                           v.model->cursorBlinkFromVt() && windowIsActive();
    if (!wantBlink && v.st->blinkRunning) {
        ++v.st->blinkGen;
        v.st->blinkOn = true;
        v.st->blinkRunning = false;
    } else if (wantBlink && !v.st->blinkRunning && !v.st->blinkResumeArmed) {
        v.st->blinkResumeArmed = true;
        auto visCopy = std::make_shared<TerminalVisual>(v);
        postDelayed(0.0, [visCopy]() {
            visCopy->st->blinkResumeArmed = false;
            scheduleBlinkIfNeeded(visCopy->st, *visCopy);
        });
    }

    // Normal ↔ Alt 双缓冲切换时隔离视口、选区、悬停链接与行缓存
    const bool curInAlt = v.model->isAltBuffer();
    if (curInAlt != v.st->lastInAlt) {
        if (curInAlt) {
            v.st->savedNormalViewportSeq = v.st->viewportSeqLine;
            v.st->savedNormalStickToBottom = v.st->stickToBottom;
            v.st->stickToBottom = true;
            v.st->viewportSeqLine = v.model->baseSeqLine();
        } else {
            v.st->stickToBottom = v.st->savedNormalStickToBottom;
            v.st->viewportSeqLine = v.st->savedNormalViewportSeq;
        }
        v.st->hasSel = false;
        v.st->selecting = false;
        v.st->hoverLinkId = 0;
        v.st->hoverWebSeq = ~0ull;
        v.st->hoverWebStartCol = -1;
        v.st->hoverWebEndCol = -1;
        v.st->hoverWebUrl.clear();
        v.st->rowCache.clear();
        v.st->lastInAlt = curInAlt;
    }

    const uint64_t minSeq = v.model->evictedLines();
    const uint64_t baseSeq = v.model->baseSeqLine();
    uint64_t vpSeq = v.st->stickToBottom ? baseSeq : std::clamp(v.st->viewportSeqLine, minSeq, std::max(minSeq, baseSeq));
    v.st->viewportSeqLine = vpSeq;

    const int nCols = v.model->cols();
    const int nRows = v.model->rows();
    if (v.st->rowCache.size() != static_cast<size_t>(nRows)) {
        v.st->rowCache.clear();
        v.st->rowCache.resize(static_cast<size_t>(nRows));
    }

    c.pushClip(area);

    // ---- Pass 1: 背景与选区矩形合批 ----
    for (int r = 0; r < nRows; ++r) {
        const uint64_t seq = vpSeq + static_cast<uint64_t>(r);
        const terminal::TerminalLine* line = v.model->lineBySeq(seq);
        if (!line) continue;
        const float y = area.y + static_cast<float>(r) * st.cellH;
        const int limit = std::min(nCols, static_cast<int>(line->cells.size()));

        int runStart = -1;
        Color runBg{};
        auto flushBg = [&](int endCol) {
            if (runStart < 0 || endCol <= runStart) return;
            c.fillRect(Rect{ area.x + static_cast<float>(runStart) * st.cellW, y,
                             static_cast<float>(endCol - runStart) * st.cellW, st.cellH },
                       runBg);
            runStart = -1;
        };

        for (int col = 0; col < limit; ++col) {
            const terminal::Cell& cell = line->cells[static_cast<size_t>(col)];
            const bool sel = cellSelected(st, seq, col);
            Color fg = resolveTermColor(cell.fgMode(), cell.fgColor(), effTheme.foreground, effTheme, v.model.get());
            Color bg = resolveTermColor(cell.bgMode(), cell.bgColor(), effTheme.background, effTheme, v.model.get());
            if (cell.isInverse()) std::swap(fg, bg);
            const bool hasNonDefaultBg = !(bg == effTheme.background);

            if (!sel && !hasNonDefaultBg) {
                flushBg(col);
                continue;
            }
            const Color effectiveBg = sel ? bg.mix(effTheme.selection, 0.72f) : bg;
            if (runStart < 0) {
                runStart = col;
                runBg = effectiveBg;
            } else if (!(runBg == effectiveBg)) {
                flushBg(col);
                runStart = col;
                runBg = effectiveBg;
            }
        }
        flushBg(limit);

        // 搜索高亮覆盖（普通命中琥珀半透明，当前焦点命中更亮）
        if (st.searchOpen && !st.searchMatches.empty()) {
            for (size_t mi = 0; mi < st.searchMatches.size(); ++mi) {
                const auto& mr = st.searchMatches[mi];
                if (mr.seqLine != seq) continue;
                const int c0 = std::clamp(mr.startCol, 0, nCols);
                const int c1 = std::clamp(mr.endCol, c0, nCols);
                if (c1 <= c0) continue;
                const bool active = (static_cast<int>(mi) == st.searchActiveIdx);
                const Color hl = active ? Color(0x99F59E0Bu) : Color(0x4DF59E0Bu);
                c.fillRect(Rect{ area.x + static_cast<float>(c0) * st.cellW, y,
                                 static_cast<float>(c1 - c0) * st.cellW, st.cellH },
                           hl);
            }
        }
    }

    // ---- Pass 2: 文本 Run 与自绘框线 ----
    for (int r = 0; r < nRows; ++r) {
        const uint64_t seq = vpSeq + static_cast<uint64_t>(r);
        const terminal::TerminalLine* line = v.model->lineBySeq(seq);
        if (!line) continue;

        CachedRow& cr = v.st->rowCache[static_cast<size_t>(r)];
        if (cr.seqLine != seq || cr.version != line->version || cr.styleEpoch != st.styleEpoch) {
            rebuildCachedRow(v, effTheme, cr, seq, *line, st.styleEpoch);
        }
        const float rowY = area.y + static_cast<float>(r) * st.cellH;

        for (const CachedBox& box : cr.boxes) {
            const float bx0 = std::round((area.x + static_cast<float>(box.col) * st.cellW) * dpiScale) / dpiScale;
            const float bx1 = std::round((area.x + static_cast<float>(box.col + 1) * st.cellW) * dpiScale) / dpiScale;
            const float by0 = std::round(rowY * dpiScale) / dpiScale;
            const float by1 = std::round((rowY + st.cellH) * dpiScale) / dpiScale;
            const Rect cellRect{ bx0, by0, std::max(1.f, bx1 - bx0), std::max(1.f, by1 - by0) };
            if (!drawBoxOrBlockGlyph(c, box.cp, cellRect, box.fg)) {
                FontSpec spec;
                spec.family = st.resolvedFamily.c_str();
                spec.size = v.fontSize;
                std::wstring tmp;
                pushCodepointWide(box.cp, tmp);
                if (const TextLayout* l = shaper().layout(tmp, spec, kInfinity, false, false)) {
                    c.drawText(*l, { cellRect.x, rowY + (st.cellH - l->height()) * 0.5f }, box.fg);
                }
            }
        }

        for (const CachedRun& run : cr.runs) {
            const TextLayout* tl = run.owned ? run.owned.get() : run.fallback;
            if (!tl) continue;
            const float x = area.x + static_cast<float>(run.startCol) * st.cellW;
            const float y = rowY + (st.cellH - tl->height()) * 0.5f;
            if (run.isWideOrNonAscii) {
                const float boxW = static_cast<float>(run.colSpan) * st.cellW;
                c.pushClip(Rect{ x, rowY, boxW + 1.f, st.cellH });
                c.drawText(*tl, { x, y }, run.fg);
                c.popClip();
            } else {
                c.drawText(*tl, { x, y }, run.fg);
            }
        }

        // ---- Pass 3a: 下划线 / 波浪线 / 删除线 / 上划线 / OSC 8 与明文 URL 悬停高亮 ----
        const int limit = std::min(nCols, static_cast<int>(line->cells.size()));
        for (int col = 0; col < limit; ++col) {
            const terminal::Cell& cell = line->cells[static_cast<size_t>(col)];
            if (cell.isWideTrail()) continue;
            uint32_t linkId = 0;
            terminal::UnderlineStyle ul = cell.isUnderline() ? terminal::UnderlineStyle::Single
                                                             : terminal::UnderlineStyle::None;
            Color ulColor = resolveTermColor(cell.fgMode(), cell.fgColor(), effTheme.foreground, effTheme, v.model.get());
            if (cell.hasExtended()) {
                if (const auto* ext = line->findExtended(col)) {
                    linkId = ext->oscLinkId;
                    if (ext->underlineStyle != terminal::UnderlineStyle::None) ul = ext->underlineStyle;
                    if (ext->underlineColor != 0) {
                        const auto m = static_cast<terminal::TermColorMode>(ext->underlineColor >> 30);
                        ulColor = resolveTermColor(m, ext->underlineColor & 0xFFFFFFu, ulColor, effTheme, v.model.get());
                    }
                }
            }
            const bool hoverOscLink = (linkId != 0 && linkId == st.hoverLinkId);
            const bool hoverWebLink = (seq == st.hoverWebSeq && col >= st.hoverWebStartCol && col < st.hoverWebEndCol);
            if ((hoverOscLink || hoverWebLink) && ul == terminal::UnderlineStyle::None) {
                ul = terminal::UnderlineStyle::Single;
            }
            const float x0 = area.x + static_cast<float>(col) * st.cellW;
            const float x1 = x0 + static_cast<float>(std::max(1, cell.width())) * st.cellW;
            if (ul != terminal::UnderlineStyle::None) {
                const float uy = rowY + st.cellH - 2.f;
                if (ul == terminal::UnderlineStyle::Double) {
                    c.drawLine({ x0, uy - 2.f }, { x1, uy - 2.f }, ulColor, 1.f);
                    c.drawLine({ x0, uy }, { x1, uy }, ulColor, 1.f);
                } else if (ul == terminal::UnderlineStyle::Curly) {
                    Path wave;
                    const float step = 3.f;
                    const float amp = 1.4f;
                    wave.moveTo(x0, uy);
                    bool up = true;
                    for (float wx = x0 + step; wx < x1; wx += step) {
                        wave.lineTo(wx, uy + (up ? -amp : amp));
                        up = !up;
                    }
                    wave.lineTo(x1, uy);
                    c.strokePath(wave, ulColor, 1.f);
                } else if (ul == terminal::UnderlineStyle::Dashed || ul == terminal::UnderlineStyle::Dotted) {
                    c.drawLineDashed({ x0, uy }, { x1, uy }, ulColor, 1.f,
                                     ul == terminal::UnderlineStyle::Dotted ? 1.5f : 3.f, 2.f);
                } else {
                    c.drawLine({ x0, uy }, { x1, uy }, ulColor, 1.f);
                }
            }
            if (cell.isStrikethrough()) {
                c.drawLine({ x0, rowY + st.cellH * 0.5f }, { x1, rowY + st.cellH * 0.5f }, ulColor, 1.f);
            }
            if (cell.isOverline()) {
                c.drawLine({ x0, rowY + 1.f }, { x1, rowY + 1.f }, ulColor, 1.f);
            }
        }
    }

    // ---- Pass 3b: 光标与 IME 组合串 ----
    const uint64_t cursorSeq = baseSeq + static_cast<uint64_t>(v.model->cursorY());
    if (v.model->cursorVisible() && cursorSeq >= vpSeq && cursorSeq < vpSeq + static_cast<uint64_t>(nRows)) {
        const int visRow = static_cast<int>(cursorSeq - vpSeq);
        const int cx = std::clamp(v.model->cursorX(), 0, std::max(0, nCols - 1));
        const terminal::TerminalLine* curLine = v.model->lineBySeq(cursorSeq);
        const terminal::Cell* curCell =
            (curLine && cx < static_cast<int>(curLine->cells.size())) ? &curLine->cells[static_cast<size_t>(cx)] : nullptr;
        const int curCols = (curCell && !curCell->isWideTrail() && curCell->width() == 2 && cx + 1 < nCols) ? 2 : 1;
        const Rect curRect{ area.x + static_cast<float>(cx) * st.cellW, area.y + static_cast<float>(visRow) * st.cellH,
                            st.cellW * static_cast<float>(curCols), st.cellH };
        const terminal::CursorShape shape = v.model->cursorShapeFromVt();
        const bool drawFilled = !st.focused ? false : (!v.cursorBlink || !v.model->cursorBlinkFromVt() || st.blinkOn);

        if (!st.focused) {
            c.strokeRoundRect(curRect, 0.f, effTheme.cursor, 1.f);
        } else if (drawFilled) {
            if (shape == terminal::CursorShape::Block) {
                c.fillRect(curRect, effTheme.cursor);
                // 反色重绘当前光标下字符（支持全角宽字符、组合字符与自绘框线）
                if (curCell && !curCell->isWideTrail() && !curCell->isInvisible()) {
                    const uint32_t cp = curCell->codepoint();
                    if (!curCell->isCombined() && isBoxOrBlockGlyph(cp) &&
                        drawBoxOrBlockGlyph(c, cp, curRect, effTheme.cursorText)) {
                        // 矢量直绘已完成
                    } else if (curCell->isCombined() || cp >= 0x20u) {
                        std::wstring chStr;
                        if (curCell->isCombined()) {
                            if (const auto* comb = curLine->findCombined(cx)) {
                                for (char32_t c32 : *comb) pushCodepointWide(static_cast<uint32_t>(c32), chStr);
                            }
                        } else {
                            pushCodepointWide(cp, chStr);
                        }
                        if (!chStr.empty()) {
                            FontSpec spec;
                            spec.family = st.resolvedFamily.c_str();
                            spec.size = v.fontSize;
                            spec.weight = curCell->isBold() ? 700 : 400;
                            spec.italic = curCell->isItalic();
                            if (const TextLayout* tl = shaper().layout(chStr, spec, kInfinity, false, false)) {
                                c.pushClip(curRect);
                                c.drawText(*tl, { curRect.x, curRect.y + (st.cellH - tl->height()) * 0.5f },
                                           effTheme.cursorText);
                                c.popClip();
                            }
                        }
                    }
                }
            } else if (shape == terminal::CursorShape::Underline) {
                c.fillRect(Rect{ curRect.x, curRect.bottom() - 2.f, curRect.w, 2.f }, effTheme.cursor);
            } else {
                c.fillRect(Rect{ curRect.x, curRect.y, 2.f, curRect.h }, effTheme.cursor);
            }
        }

        // IME 预编辑组合串预览（搜索栏打开时由搜索栏承接，不在终端正文叠绘）
        if (!st.composition.empty() && !(v.enableSearch && st.searchOpen)) {
            FontSpec spec;
            spec.family = st.resolvedFamily.c_str();
            spec.size = v.fontSize;
            if (const TextLayout* tl = shaper().layout(st.composition, spec, kInfinity, false, false)) {
                const float preW = std::max(st.cellW, tl->width() + 4.f);
                const float preX = std::min(curRect.x, std::max(area.x, area.right() - preW));
                const Rect preBox{ preX, curRect.y, preW, st.cellH };
                c.fillRect(preBox, effTheme.background);
                c.drawText(*tl, { preBox.x + 2.f, preBox.y + (st.cellH - tl->height()) * 0.5f }, effTheme.foreground);
                c.drawLine({ preBox.x, preBox.bottom() - 1.f }, { preBox.right(), preBox.bottom() - 1.f },
                           effTheme.cursor, 1.5f);
            }
        }
    }

    c.popClip();

    // ---- Pass 4: 历史滚动条 ----
    if (v.showScrollbar && baseSeq > minSeq) {
        const double totalRange = static_cast<double>(baseSeq - minSeq + static_cast<uint64_t>(nRows));
        const float trackH = std::max(0.f, area.h - 4.f);
        if (trackH > 12.f && totalRange > static_cast<double>(nRows)) {
            const float ratio = static_cast<float>(static_cast<double>(nRows) / totalRange);
            const float thumbH = std::max(24.f, trackH * ratio);
            const double posRatio =
                static_cast<double>(vpSeq - minSeq) / static_cast<double>(baseSeq - minSeq);
            const float thumbY = area.y + 2.f + static_cast<float>(posRatio) * (trackH - thumbH);
            const float barX = v.content.right() - v.padding - kScrollBarWidth - kScrollBarMargin;
            const Color barColor = effTheme.foreground.withAlpha(st.draggingBar ? 0.55f : 0.28f);
            c.fillRoundRect(Rect{ barX, thumbY, kScrollBarWidth, thumbH }, kScrollBarWidth * 0.5f, barColor);
        }
    }

    // ---- Pass 5: Ctrl+Shift+F 内置搜索浮层 ----
    if (v.enableSearch && st.searchOpen) {
        const Rect bar = searchBarRectOf(v);
        c.fillRoundRect(bar, 6.f, Tok::color(Tk::kColorBgCard));
        c.strokeRoundRect(bar, 6.f, Tok::color(Tk::kColorBorderBase), 1.f);
        FontSpec fspec;
        fspec.size = 12.f;

        // 先测量右侧命中计数，按真实宽度排布，避免大数量命中与 [Aa] 按钮重叠
        std::wstring countTxt;
        if (st.searchQuery.empty()) countTxt = L"";
        else if (st.searchMatches.empty()) countTxt = L"0/0";
        else countTxt = std::to_wstring(st.searchActiveIdx + 1) + L"/" + std::to_wstring(st.searchMatches.size());

        const float btnsLeft = bar.right() - 86.f;
        float textRightLimit = btnsLeft - 6.f;
        if (!countTxt.empty()) {
            if (const TextLayout* ctl = shaper().layout(countTxt, fspec, 84.f, false, false)) {
                const float countW = std::min(84.f, ctl->width());
                const float countX = btnsLeft - countW - 6.f;
                c.drawText(*ctl, { countX, bar.y + (bar.h - ctl->height()) * 0.5f },
                           Tok::color(Tk::kColorTextSecondary));
                textRightLimit = countX - 6.f;
            }
        }

        const std::wstring displayQuery = st.composition.empty() ? st.searchQuery : (st.searchQuery + st.composition);
        const std::wstring label = displayQuery.empty() ? L"查找 (Ctrl+Shift+F)..." : displayQuery;
        const Color labelColor =
            displayQuery.empty() ? Tok::color(Tk::kColorTextPlaceholder) : Tok::color(Tk::kColorTextPrimary);
        const float queryClipW = std::max(36.f, textRightLimit - (bar.x + 8.f));
        if (const TextLayout* tl = shaper().layout(label, fspec, kInfinity, false, false)) {
            c.pushClip(Rect{ bar.x + 8.f, bar.y, queryClipW, bar.h });
            const float scrollX = tl->width() > queryClipW ? (tl->width() - queryClipW) : 0.f;
            c.drawText(*tl, { bar.x + 8.f - scrollX, bar.y + (bar.h - tl->height()) * 0.5f }, labelColor);
            c.popClip();
        }
        // 右侧小按钮组：[Aa] [<] [>] [x] 各 20px
        const wchar_t* btnLabels[4] = { L"Aa", L"↑", L"↓", L"×" };
        for (int bi = 0; bi < 4; ++bi) {
            const float bx = bar.right() - 86.f + static_cast<float>(bi) * 20.f;
            const Rect br{ bx, bar.y + 5.f, 18.f, 20.f };
            if (bi == 0 && st.searchCaseSensitive) {
                c.fillRoundRect(br, 3.f, Tok::color(Tk::kColorPrimary).withAlpha(0.22f));
            }
            if (const TextLayout* btl = shaper().layout(btnLabels[bi], fspec, 20.f, false, false)) {
                c.drawText(*btl, { br.x + (br.w - btl->width()) * 0.5f, br.y + (br.h - btl->height()) * 0.5f },
                           (bi == 0 && st.searchCaseSensitive) ? Tok::color(Tk::kColorPrimary)
                                                                : Tok::color(Tk::kColorTextSecondary));
            }
        }
    }
}

bool handleTerminalEvent(const std::shared_ptr<TerminalVisual>& vp, Event& e) {
    const TerminalVisual& v = *vp;
    const auto& st = v.st;
    const auto& model = v.model;

    switch (e.type) {
        case EventType::FocusIn:
            st->focused = true;
            model->notifyFocus(true);
            updateImeRect(v);
            scheduleBlinkIfNeeded(st, v);
            requestRedraw();
            return true;

        case EventType::FocusOut:
            st->focused = false;
            st->composition.clear();
            st->pendingHighSurrogate = 0;
            st->selecting = false;
            st->draggingBar = false;
            model->notifyFocus(false);
            scheduleBlinkIfNeeded(st, v);
            requestRedraw();
            return true;

        case EventType::PointerDown: {
            const Point absPos{ e.bounds.x + e.pos.x, e.bounds.y + e.pos.y };
            if (e.button == 0 && v.enableSearch && st->searchOpen) {
                const Rect sbar = searchBarRectOf(v);
                if (sbar.contains(absPos)) {
                    for (int bi = 0; bi < 4; ++bi) {
                        const float bx = sbar.right() - 86.f + static_cast<float>(bi) * 20.f;
                        const Rect br{ bx, sbar.y + 5.f, 18.f, 20.f };
                        if (br.contains(absPos)) {
                            if (bi == 0) {
                                st->searchCaseSensitive = !st->searchCaseSensitive;
                                refreshSearchMatches(*st, *model, true);
                                if (!st->searchMatches.empty()) scrollToSearchMatch(*st, *model, st->searchActiveIdx);
                            } else if (bi == 1 && !st->searchMatches.empty()) {
                                const int prev = (st->searchActiveIdx - 1 + static_cast<int>(st->searchMatches.size())) %
                                                 static_cast<int>(st->searchMatches.size());
                                scrollToSearchMatch(*st, *model, prev);
                            } else if (bi == 2 && !st->searchMatches.empty()) {
                                const int next = (st->searchActiveIdx + 1) % static_cast<int>(st->searchMatches.size());
                                scrollToSearchMatch(*st, *model, next);
                            } else if (bi == 3) {
                                st->searchOpen = false;
                                st->composition.clear();
                                updateImeRect(v);
                            }
                            requestRedraw();
                            return true;
                        }
                    }
                    return true;
                }
            }

            const Rect area = contentRectOf(v);
            const uint64_t minSeq = model->evictedLines();
            const uint64_t baseSeq = model->baseSeqLine();
            // 检查滚动条轨道点击/拖动
            if (e.button == 0 && v.showScrollbar && baseSeq > minSeq && absPos.x >= area.right()) {
                st->draggingBar = true;
                st->dragAnchorY = absPos.y;
                st->dragStartSeq = st->stickToBottom ? baseSeq : clampViewport(v, st->viewportSeqLine);
                st->stickToBottom = false;
                requestRedraw();
                return true;
            }

            uint64_t seq = 0;
            int col = 0;
            int srow = 0;
            hitTestCell(v, absPos, seq, col, srow);

            if (model->isMouseTrackingActive() && !e.shift) {
                const int mcol = std::clamp(col, 0, std::max(0, model->cols() - 1));
                st->mouseTrackingPressed = true;
                st->mouseTrackingButton = e.button;
                model->handleMouse(terminal::MouseAction::Down, e.button, mcol, srow, e.shift, e.ctrl, e.alt);
                return true;
            }

            if (e.button == 1 && v.rightClickPaste) {
                if (st->hasSel) {
                    uint64_t loS, hiS;
                    int loC, hiC;
                    syncSelectionRange(*st, loS, loC, hiS, hiC);
                    const std::wstring picked = model->extractText(loS, loC, hiS, hiC, st->blockSel);
                    if (!picked.empty()) platform().setClipboardText(picked);
                    st->hasSel = false;
                    requestRedraw();
                } else if (!v.readOnly) {
                    const std::wstring clip = platform().clipboardText();
                    if (!clip.empty()) {
                        st->stickToBottom = true;
                        st->viewportSeqLine = model->baseSeqLine();
                        model->sendPaste(clip);
                    }
                }
                return true;
            }

            if (e.button == 0) {
                const double now = monotonicMs();
                const float dx = absPos.x - st->lastClickPos.x;
                const float dy = absPos.y - st->lastClickPos.y;
                if (now - st->lastClickMs <= kDoubleClickMs && (dx * dx + dy * dy) <= kClickSlack * kClickSlack) {
                    st->clickStreak = (st->clickStreak % 3) + 1;
                } else {
                    st->clickStreak = 1;
                }
                st->lastClickMs = now;
                st->lastClickPos = absPos;
                st->draggedSinceDown = false;
                st->pressedLinkId = (e.ctrl && st->hoverLinkId != 0) ? st->hoverLinkId : 0;
                st->pressedWebUrl = (e.ctrl && st->hoverLinkId == 0 && !st->hoverWebUrl.empty())
                                        ? st->hoverWebUrl
                                        : std::wstring();

                if (st->clickStreak == 2) {
                    if (const terminal::TerminalLine* line = model->lineBySeq(seq)) {
                        const int limit = std::min(model->cols(), static_cast<int>(line->cells.size()));
                        int c = std::clamp(col, 0, std::max(0, limit - 1));
                        if (c < limit && line->cells[static_cast<size_t>(c)].isWideTrail() && c > 0) --c;
                        int l = c;
                        int r = (c < limit) ? std::min(limit, c + std::max(1, line->cells[static_cast<size_t>(c)].width()))
                                            : c;
                        while (l > 0) {
                            int prev = l - 1;
                            if (line->cells[static_cast<size_t>(prev)].isWideTrail() && prev > 0) --prev;
                            if (!isWordChar(line->cells[static_cast<size_t>(prev)].codepoint())) break;
                            l = prev;
                        }
                        while (r < limit) {
                            const terminal::Cell& rc = line->cells[static_cast<size_t>(r)];
                            if (rc.isWideTrail()) {
                                ++r;
                                continue;
                            }
                            if (!isWordChar(rc.codepoint())) break;
                            r = std::min(limit, r + std::max(1, rc.width()));
                        }
                        st->hasSel = true;
                        st->selecting = false;
                        st->blockSel = false;
                        st->selAnchorSeq = seq;
                        st->selAnchorCol = l;
                        st->selFocusSeq = seq;
                        st->selFocusCol = r;
                    }
                } else if (st->clickStreak == 3) {
                    uint64_t lo = seq;
                    uint64_t hi = seq;
                    while (lo > minSeq) {
                        const terminal::TerminalLine* cur = model->lineBySeq(lo);
                        if (!cur || !cur->isWrapped) break;
                        --lo;
                    }
                    const uint64_t endSeq = model->endSeqLine();
                    while (hi + 1 < endSeq) {
                        const terminal::TerminalLine* next = model->lineBySeq(hi + 1);
                        if (!next || !next->isWrapped) break;
                        ++hi;
                    }
                    st->hasSel = true;
                    st->selecting = false;
                    st->blockSel = false;
                    st->selAnchorSeq = lo;
                    st->selAnchorCol = 0;
                    st->selFocusSeq = hi;
                    st->selFocusCol = model->cols();
                } else {
                    st->hasSel = false;
                    st->selecting = true;
                    st->blockSel = e.alt;
                    st->selAnchorSeq = seq;
                    st->selAnchorCol = col;
                    st->selFocusSeq = seq;
                    st->selFocusCol = col;
                }
                requestRedraw();
                return true;
            }
            return true;
        }

        case EventType::PointerMove: {
            const Point absPos{ e.bounds.x + e.pos.x, e.bounds.y + e.pos.y };
            const Rect area = contentRectOf(v);
            if (st->draggingBar) {
                const uint64_t minSeq = model->evictedLines();
                const uint64_t baseSeq = model->baseSeqLine();
                const float trackH = std::max(1.f, area.h - 4.f);
                const float delta = absPos.y - st->dragAnchorY;
                const int64_t totalLines = static_cast<int64_t>(baseSeq - minSeq);
                const int64_t deltaLines = static_cast<int64_t>(std::llround((delta / trackH) * totalLines));
                const int64_t next = std::clamp<int64_t>(static_cast<int64_t>(st->dragStartSeq) + deltaLines,
                                                         static_cast<int64_t>(minSeq),
                                                         static_cast<int64_t>(baseSeq));
                st->viewportSeqLine = static_cast<uint64_t>(next);
                st->stickToBottom = (st->viewportSeqLine >= baseSeq);
                requestRedraw();
                return true;
            }

            uint64_t seq = 0;
            int col = 0;
            int srow = 0;
            hitTestCell(v, absPos, seq, col, srow);

            if (model->isMouseTrackingActive() && !e.shift) {
                const int mcol = std::clamp(col, 0, std::max(0, model->cols() - 1));
                const int btn = st->mouseTrackingPressed ? st->mouseTrackingButton : -1;
                model->handleMouse(terminal::MouseAction::Move, btn, mcol, srow, e.shift, e.ctrl, e.alt);
                return true;
            }

            if (st->selecting) {
                st->draggedSinceDown = true;
                st->selFocusSeq = seq;
                st->selFocusCol = col;
                st->hasSel = (st->selAnchorSeq != st->selFocusSeq || st->selAnchorCol != st->selFocusCol);
                requestRedraw();
                return true;
            }

            // 悬停探测 OSC 8 链接、明文 URL 与光标形状
            uint32_t linkId = 0;
            uint64_t webSeq = ~0ull;
            int webS = -1;
            int webE = -1;
            std::wstring webUrl;
            if (area.contains(absPos)) {
                if (const terminal::TerminalLine* line = model->lineBySeq(seq)) {
                    if (col < static_cast<int>(line->cells.size()) && line->cells[static_cast<size_t>(col)].hasExtended()) {
                        if (const auto* ext = line->findExtended(col)) linkId = ext->oscLinkId;
                    }
                    if (linkId == 0 && v.enableWebLinks &&
                        findWebLinkAt(*line, col, model->cols(), webUrl, webS, webE)) {
                        webSeq = seq;
                    }
                }
                window().setCursor((linkId != 0 || !webUrl.empty()) ? CursorShape::Hand : CursorShape::IBeam);
            }
            if (linkId != st->hoverLinkId || webSeq != st->hoverWebSeq || webS != st->hoverWebStartCol ||
                webE != st->hoverWebEndCol) {
                st->hoverLinkId = linkId;
                st->hoverWebSeq = webSeq;
                st->hoverWebStartCol = webS;
                st->hoverWebEndCol = webE;
                st->hoverWebUrl = std::move(webUrl);
                requestRedraw();
            }
            return true;
        }

        case EventType::PointerLeave:
            window().setCursor(CursorShape::Arrow);
            if (st->hoverLinkId != 0 || st->hoverWebSeq != ~0ull) {
                st->hoverLinkId = 0;
                st->hoverWebSeq = ~0ull;
                st->hoverWebStartCol = -1;
                st->hoverWebEndCol = -1;
                st->hoverWebUrl.clear();
                requestRedraw();
            }
            return false;

        case EventType::PointerUp: {
            const Point absPos{ e.bounds.x + e.pos.x, e.bounds.y + e.pos.y };
            if (st->draggingBar) {
                st->draggingBar = false;
                requestRedraw();
                return true;
            }
            uint64_t seq = 0;
            int col = 0;
            int srow = 0;
            hitTestCell(v, absPos, seq, col, srow);

            if (st->mouseTrackingPressed) {
                const int mcol = std::clamp(col, 0, std::max(0, model->cols() - 1));
                st->mouseTrackingPressed = false;
                model->handleMouse(terminal::MouseAction::Up, st->mouseTrackingButton, mcol, srow, e.shift, e.ctrl,
                                   e.alt);
                st->mouseTrackingButton = -1;
                return true;
            }
            if (st->selecting) {
                st->selecting = false;
                if (st->hasSel && v.copyOnSelect) {
                    uint64_t loS, hiS;
                    int loC, hiC;
                    syncSelectionRange(*st, loS, loC, hiS, hiC);
                    const std::wstring picked = model->extractText(loS, loC, hiS, hiC, st->blockSel);
                    if (!picked.empty()) platform().setClipboardText(picked);
                }
            }
            if (st->pressedLinkId != 0 && !st->draggedSinceDown && e.ctrl) {
                const std::wstring url = model->oscLinkUrl(st->pressedLinkId);
                if (!url.empty()) {
                    if (v.onLinkClick) v.onLinkClick(url);
                    else platform().openUrl(url);
                }
            } else if (!st->pressedWebUrl.empty() && !st->draggedSinceDown && e.ctrl) {
                if (v.onLinkClick) v.onLinkClick(st->pressedWebUrl);
                else platform().openUrl(st->pressedWebUrl);
            } else if (v.altClickMovesCursor && e.alt && !st->draggedSinceDown && !model->isAltBuffer() &&
                       seq == model->baseSeqLine() + static_cast<uint64_t>(model->cursorY())) {
                const int curX = model->cursorX();
                const int delta = std::clamp(col, 0, std::max(0, model->cols() - 1)) - curX;
                const int key = delta > 0 ? Key::kRight : Key::kLeft;
                for (int step = 0; step < std::abs(delta); ++step) {
                    model->handleKeyDown(key, false, false, false, false);
                }
            }
            st->pressedLinkId = 0;
            st->pressedWebUrl.clear();
            requestRedraw();
            return true;
        }

        case EventType::Wheel: {
            const Point absPos{ e.bounds.x + e.pos.x, e.bounds.y + e.pos.y };
            uint64_t seq = 0;
            int col = 0;
            int srow = 0;
            hitTestCell(v, absPos, seq, col, srow);
            const bool up = e.wheel > 0.f;
            const int steps = std::max(1, static_cast<int>(std::lround(std::fabs(e.wheel) * 3.f)));

            if (model->isMouseTrackingActive() && !e.shift) {
                const int mcol = std::clamp(col, 0, std::max(0, model->cols() - 1));
                model->handleMouse(up ? terminal::MouseAction::WheelUp : terminal::MouseAction::WheelDown, 0, mcol,
                                   srow, e.shift, e.ctrl, e.alt);
                return true;
            }
            if (model->isAltBuffer() && model->alternateScrollEnabled()) {
                for (int i = 0; i < steps; ++i) {
                    model->handleKeyDown(up ? Key::kUp : Key::kDown, false, false, false, false);
                }
                return true;
            }
            const uint64_t minSeq = model->evictedLines();
            const uint64_t baseSeq = model->baseSeqLine();
            const uint64_t cur = st->stickToBottom ? baseSeq : clampViewport(v, st->viewportSeqLine);
            const int64_t next = std::clamp<int64_t>(
                static_cast<int64_t>(cur) + (up ? -steps : steps),
                static_cast<int64_t>(minSeq),
                static_cast<int64_t>(baseSeq));
            st->viewportSeqLine = static_cast<uint64_t>(next);
            st->stickToBottom = (st->viewportSeqLine >= baseSeq);
            requestRedraw();
            return true;
        }

        case EventType::KeyDown: {
            if (v.enableSearch && e.ctrl && e.shift && e.vk == 'F') {
                st->searchOpen = true;
                if (st->hasSel && st->selAnchorSeq == st->selFocusSeq) {
                    uint64_t loS, hiS;
                    int loC, hiC;
                    syncSelectionRange(*st, loS, loC, hiS, hiC);
                    const std::wstring picked = model->extractText(loS, loC, hiS, hiC, false);
                    if (!picked.empty() && picked.size() <= 80) st->searchQuery = picked;
                }
                refreshSearchMatches(*st, *model, true);
                if (!st->searchMatches.empty()) scrollToSearchMatch(*st, *model, st->searchActiveIdx);
                el::setFocusedImeRect(searchBarRectOf(v));
                requestRedraw();
                return true;
            }
            if (v.enableSearch && st->searchOpen) {
                if (e.vk == Key::kEscape) {
                    st->searchOpen = false;
                    st->composition.clear();
                    updateImeRect(v);
                    requestRedraw();
                    return true;
                }
                if (e.vk == Key::kBack) {
                    if (!st->searchQuery.empty()) {
                        st->searchQuery.pop_back();
                        refreshSearchMatches(*st, *model, true);
                        if (!st->searchMatches.empty()) scrollToSearchMatch(*st, *model, st->searchActiveIdx);
                        requestRedraw();
                    }
                    return true;
                }
                if (e.vk == Key::kEnter) {
                    if (!st->searchMatches.empty()) {
                        const int cnt = static_cast<int>(st->searchMatches.size());
                        const int next = e.shift ? ((st->searchActiveIdx - 1 + cnt) % cnt) : ((st->searchActiveIdx + 1) % cnt);
                        scrollToSearchMatch(*st, *model, next);
                        requestRedraw();
                    }
                    return true;
                }
                if (e.alt && e.vk == Key::kC) {
                    st->searchCaseSensitive = !st->searchCaseSensitive;
                    refreshSearchMatches(*st, *model, true);
                    if (!st->searchMatches.empty()) scrollToSearchMatch(*st, *model, st->searchActiveIdx);
                    requestRedraw();
                    return true;
                }
                if (e.ctrl && !e.alt && e.vk == Key::kV) {
                    const std::wstring clip = platform().clipboardText();
                    if (!clip.empty()) {
                        for (wchar_t ch : clip) {
                            if (ch != L'\r' && ch != L'\n' && st->searchQuery.size() < 256) {
                                st->searchQuery.push_back(ch);
                            }
                        }
                        refreshSearchMatches(*st, *model, true);
                        if (!st->searchMatches.empty()) scrollToSearchMatch(*st, *model, st->searchActiveIdx);
                        requestRedraw();
                    }
                    return true;
                }
                return true;
            }
            if (!st->composition.empty()) {
                if (e.vk == Key::kEscape) {
                    window().cancelImeComposition();
                    st->composition.clear();
                    requestRedraw();
                }
                return true;
            }

            // 剪贴板快捷键
            if (e.ctrl && e.shift && e.vk == Key::kC) {
                if (st->hasSel) {
                    uint64_t loS, hiS;
                    int loC, hiC;
                    syncSelectionRange(*st, loS, loC, hiS, hiC);
                    const std::wstring picked = model->extractText(loS, loC, hiS, hiC, st->blockSel);
                    if (!picked.empty()) platform().setClipboardText(picked);
                }
                return true;
            }
            if ((e.ctrl && e.shift && e.vk == Key::kV) || (e.shift && e.vk == Key::kInsert)) {
                if (v.readOnly) return true;
                const std::wstring clip = platform().clipboardText();
                if (!clip.empty()) {
                    st->stickToBottom = true;
                    st->viewportSeqLine = model->baseSeqLine();
                    model->sendPaste(clip);
                }
                return true;
            }
            if (e.ctrl && !e.shift && !e.alt && e.vk == Key::kC && st->hasSel) {
                uint64_t loS, hiS;
                int loC, hiC;
                syncSelectionRange(*st, loS, loC, hiS, hiC);
                const std::wstring picked = model->extractText(loS, loC, hiS, hiC, st->blockSel);
                if (!picked.empty()) platform().setClipboardText(picked);
                st->hasSel = false;
                requestRedraw();
                return true;
            }
            if (e.ctrl && !e.shift && !e.alt && e.vk == Key::kInsert && st->hasSel) {
                uint64_t loS, hiS;
                int loC, hiC;
                syncSelectionRange(*st, loS, loC, hiS, hiC);
                const std::wstring picked = model->extractText(loS, loC, hiS, hiC, st->blockSel);
                if (!picked.empty()) platform().setClipboardText(picked);
                return true;
            }
            // Shift+PageUp / Shift+PageDown 本地翻阅 scrollback
            if (e.shift && !e.ctrl && !e.alt && (e.vk == Key::kPageUp || e.vk == Key::kPageDown) &&
                !model->isAltBuffer()) {
                const uint64_t minSeq = model->evictedLines();
                const uint64_t baseSeq = model->baseSeqLine();
                const uint64_t cur = st->stickToBottom ? baseSeq : clampViewport(v, st->viewportSeqLine);
                const int page = std::max(1, model->rows() - 1);
                const int64_t next = std::clamp<int64_t>(
                    static_cast<int64_t>(cur) + (e.vk == Key::kPageUp ? -page : page),
                    static_cast<int64_t>(minSeq),
                    static_cast<int64_t>(baseSeq));
                st->viewportSeqLine = static_cast<uint64_t>(next);
                st->stickToBottom = (st->viewportSeqLine >= baseSeq);
                requestRedraw();
                return true;
            }

            if (v.readOnly) return false;
            if (model->handleKeyDown(e.vk, e.shift, e.ctrl, e.alt, e.repeat)) {
                st->hasSel = false;
                st->stickToBottom = true;
                st->viewportSeqLine = model->baseSeqLine();
                scheduleBlinkIfNeeded(st, v);
                updateImeRect(v);
                requestRedraw();
                return true;
            }
            // Tab / Escape 等控制键已由上面 handleKeyDown 消费；普通字母交由 Char 处理
            return false;
        }

        case EventType::Char: {
            wchar_t scratch = 0;
            const std::wstring_view raw = e.charText(scratch);
            if (raw.empty()) return true;
            if (raw.size() == 1 && (raw[0] < 0x20 || raw[0] == 0x7F)) return true;
            if (v.enableSearch && st->searchOpen) {
                if (!e.ctrl && !e.alt) {
                    st->searchQuery.append(raw);
                    refreshSearchMatches(*st, *model, true);
                    if (!st->searchMatches.empty()) scrollToSearchMatch(*st, *model, st->searchActiveIdx);
                    requestRedraw();
                }
                return true;
            }
            if (v.readOnly) return true;
            if (e.ctrl || e.alt) return true;
            std::wstring piece;
            if constexpr (sizeof(wchar_t) == 2) {
                if (raw.size() == 1 && raw[0] >= 0xD800 && raw[0] <= 0xDBFF) {
                    st->pendingHighSurrogate = raw[0];
                    return true;
                }
                if (raw.size() == 1 && raw[0] >= 0xDC00 && raw[0] <= 0xDFFF && st->pendingHighSurrogate != 0) {
                    piece.push_back(st->pendingHighSurrogate);
                    piece.push_back(raw[0]);
                    st->pendingHighSurrogate = 0;
                } else {
                    st->pendingHighSurrogate = 0;
                    piece.assign(raw);
                }
            } else {
                piece.assign(raw);
            }
            model->sendUserText(piece);
            st->hasSel = false;
            st->stickToBottom = true;
            st->viewportSeqLine = model->baseSeqLine();
            scheduleBlinkIfNeeded(st, v);
            updateImeRect(v);
            requestRedraw();
            return true;
        }

        case EventType::CompositionUpdate:
            if (v.readOnly && !(v.enableSearch && st->searchOpen)) {
                st->composition.clear();
                return true;
            }
            st->composition = (e.text && e.textLength > 0) ? std::wstring(e.text, static_cast<size_t>(e.textLength))
                                                           : std::wstring();
            if (v.enableSearch && st->searchOpen) el::setFocusedImeRect(searchBarRectOf(v));
            else updateImeRect(v);
            requestRedraw();
            return true;

        case EventType::CompositionCommit:
            st->composition.clear();
            if (v.enableSearch && st->searchOpen) {
                if (e.text && e.textLength > 0) {
                    st->searchQuery.append(e.text, static_cast<size_t>(e.textLength));
                    refreshSearchMatches(*st, *model, true);
                    if (!st->searchMatches.empty()) scrollToSearchMatch(*st, *model, st->searchActiveIdx);
                }
                el::setFocusedImeRect(searchBarRectOf(v));
                requestRedraw();
                return true;
            }
            if (v.readOnly) return true;
            if (e.text && e.textLength > 0) {
                model->sendUserText(std::wstring_view(e.text, static_cast<size_t>(e.textLength)));
                st->hasSel = false;
                st->stickToBottom = true;
                st->viewportSeqLine = model->baseSeqLine();
            }
            updateImeRect(v);
            requestRedraw();
            return true;

        case EventType::DropFiles:
            if (!v.readOnly && v.dropFilesAsPath && e.files && e.fileCount > 0) {
                std::wstring joined;
                for (int i = 0; i < e.fileCount; ++i) {
                    if (!e.files[i]) continue;
                    if (!joined.empty()) joined.push_back(L' ');
                    joined.append(quoteShellPath(e.files[i]));
                }
                if (!joined.empty()) {
                    st->stickToBottom = true;
                    st->viewportSeqLine = model->baseSeqLine();
                    model->sendPaste(joined);
                }
                return true;
            }
            return false;

        default:
            return false;
    }
}

}  // namespace

void Terminal(const TerminalProps& props, Modifier m) {
    auto memoSt = UseMemo<std::shared_ptr<detail::TerminalViewState>>(0, [] {
        return std::make_shared<detail::TerminalViewState>();
    });
    std::shared_ptr<detail::TerminalViewState> st = memoSt;
    if (props.session && props.session->state()) st = props.session->state();

    std::shared_ptr<terminal::TerminalModel> model = props.model;
    if (!model) {
        if (!st->ownedFallbackModel) {
            st->ownedFallbackModel = std::make_shared<terminal::TerminalModel>();
            st->ownedFallbackModel->setOnData(
                [weak = std::weak_ptr<terminal::TerminalModel>(st->ownedFallbackModel)](std::string_view d) {
                    if (auto mPtr = weak.lock()) {
                        // 无外部 PTY 时提供本地回车换行基础回显
                        if (d == "\r") mPtr->write("\r\n");
                        else mPtr->write(d);
                        mPtr->drain(2.0);
                    }
                });
        }
        model = st->ownedFallbackModel;
    }
    st->bindModel(model);
    st->cursorBlinkPref = props.cursorBlink;

    auto vis = std::make_shared<TerminalVisual>();
    vis->st = st;
    vis->model = model;
    vis->theme = props.theme ? *props.theme : defaultTerminalTheme(Theme::current().dark());
    vis->fontFamily = (props.fontFamily && *props.fontFamily) ? props.fontFamily : L"Cascadia Mono";
    vis->fontSize = std::clamp(props.fontSize, 8.f, 40.f);
    vis->lineHeightScale = std::clamp(props.lineHeightScale, 1.0f, 2.0f);
    vis->padding = std::max(0.f, props.padding);
    vis->radius = Tok::number(Tk::kRadiusMd);
    vis->borderColor = Tok::color(Tk::kColorBorderBase);
    vis->framed = props.framed;
    vis->cursorBlink = props.cursorBlink;
    vis->defaultCursor = props.defaultCursor;
    vis->copyOnSelect = props.copyOnSelect;
    vis->rightClickPaste = props.rightClickPaste;
    vis->dropFilesAsPath = props.dropFilesAsPath;
    vis->altClickMovesCursor = props.altClickMovesCursor;
    vis->enableWebLinks = props.enableWebLinks;
    vis->enableSearch = props.enableSearch;
    vis->showScrollbar = props.showScrollbar;
    vis->readOnly = props.readOnly;
    vis->onLinkClick = props.onLinkClick;
    vis->semantics.role = Role::TextBox;
    vis->semantics.label = L"Terminal";
    vis->semantics.focusable = true;

    EmitSpec spec;
    spec.kind = ComponentKind::Terminal;
    spec.visual = vis;
    spec.semantics = &vis->semantics;
    spec.measure = &measureTerminal;
    spec.draw = &drawTerminal;
    spec.layout = LayoutKind::Leaf;
    spec.focusable = true;
    spec.hitTestable = true;
    spec.textInput = true;
    spec.captureKeys = true;
    spec.autoCaretBlink = false;
    spec.customFocusRing = true;
    spec.onEvent = [vis](Event& e) { return handleTerminalEvent(vis, e); };

    Emit(spec, m);
}

}  // namespace el::ui
