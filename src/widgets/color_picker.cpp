// 颜色选择与独立面板实现：SV 方块、色相条、Alpha 条（原生 GPU 渐变）+ 格式输入 + 预定义色 + 确认/清空。
#include "el/widgets/color_picker.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/form.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {

// ---------------- 颜色空间转换 ----------------
Hsv rgbToHsv(Color color) {
    const float r = static_cast<float>(color.r()) / 255.f;
    const float g = static_cast<float>(color.g()) / 255.f;
    const float b = static_cast<float>(color.b()) / 255.f;
    const float maxv = std::max({ r, g, b });
    const float minv = std::min({ r, g, b });
    const float delta = maxv - minv;
    Hsv out;
    out.v = maxv;
    out.s = maxv <= 0.f ? 0.f : delta / maxv;
    if (delta <= 0.f) return out;
    if (maxv == r) out.h = 60.f * std::fmod((g - b) / delta, 6.f);
    else if (maxv == g) out.h = 60.f * ((b - r) / delta + 2.f);
    else out.h = 60.f * ((r - g) / delta + 4.f);
    if (out.h < 0.f) out.h += 360.f;
    return out;
}

Color hsvToColor(Hsv hsv, float alpha) {
    const float h = std::fmod(hsv.h < 0.f ? hsv.h + 360.f : hsv.h, 360.f);
    const float s = std::clamp(hsv.s, 0.f, 1.f);
    const float v = std::clamp(hsv.v, 0.f, 1.f);
    const float c = v * s;
    const float x = c * (1.f - std::fabs(std::fmod(h / 60.f, 2.f) - 1.f));
    const float m = v - c;
    float r = 0.f, g = 0.f, b = 0.f;
    switch (static_cast<int>(h / 60.f)) {
        case 0: r = c; g = x; break;
        case 1: r = x; g = c; break;
        case 2: g = c; b = x; break;
        case 3: g = x; b = c; break;
        case 4: r = x; b = c; break;
        default: r = c; b = x; break;
    }
    const auto channel = [m](float f) {
        return static_cast<uint32_t>(std::lround(std::clamp(f + m, 0.f, 1.f) * 255.f));
    };
    const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(alpha, 0.f, 1.f) * 255.f));
    return Color::argbV(a, (channel(r) << 16) | (channel(g) << 8) | channel(b));
}

Hsl rgbToHsl(Color color) {
    const float r = static_cast<float>(color.r()) / 255.f;
    const float g = static_cast<float>(color.g()) / 255.f;
    const float b = static_cast<float>(color.b()) / 255.f;
    const float maxv = std::max({ r, g, b });
    const float minv = std::min({ r, g, b });
    const float delta = maxv - minv;
    Hsl out;
    out.l = (maxv + minv) * 0.5f;
    if (delta <= 0.f) return out;
    out.s = out.l > 0.5f ? delta / (2.f - maxv - minv) : delta / (maxv + minv);
    if (maxv == r) out.h = 60.f * std::fmod((g - b) / delta, 6.f);
    else if (maxv == g) out.h = 60.f * ((b - r) / delta + 2.f);
    else out.h = 60.f * ((r - g) / delta + 4.f);
    if (out.h < 0.f) out.h += 360.f;
    return out;
}

Color hslToColor(Hsl hsl, float alpha) {
    const float h = std::fmod(hsl.h < 0.f ? hsl.h + 360.f : hsl.h, 360.f);
    const float s = std::clamp(hsl.s, 0.f, 1.f);
    const float l = std::clamp(hsl.l, 0.f, 1.f);
    const float c = (1.f - std::fabs(2.f * l - 1.f)) * s;
    const float x = c * (1.f - std::fabs(std::fmod(h / 60.f, 2.f) - 1.f));
    const float m = l - c * 0.5f;
    float r = 0.f, g = 0.f, b = 0.f;
    switch (static_cast<int>(h / 60.f)) {
        case 0: r = c; g = x; break;
        case 1: r = x; g = c; break;
        case 2: g = c; b = x; break;
        case 3: g = x; b = c; break;
        case 4: r = x; b = c; break;
        default: r = c; b = x; break;
    }
    const auto channel = [m](float f) {
        return static_cast<uint32_t>(std::lround(std::clamp(f + m, 0.f, 1.f) * 255.f));
    };
    const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(alpha, 0.f, 1.f) * 255.f));
    return Color::argbV(a, (channel(r) << 16) | (channel(g) << 8) | channel(b));
}

Rgb colorToRgb(Color color) {
    Rgb out;
    out.r = static_cast<int>(color.r());
    out.g = static_cast<int>(color.g());
    out.b = static_cast<int>(color.b());
    out.a = static_cast<float>(color.a()) / 255.f;
    return out;
}

Color rgbToColor(Rgb rgb) {
    const auto clamp255 = [](int v) { return static_cast<uint32_t>(std::clamp(v, 0, 255)); };
    const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(rgb.a, 0.f, 1.f) * 255.f));
    return Color::argbV(a, (clamp255(rgb.r) << 16) | (clamp255(rgb.g) << 8) | clamp255(rgb.b));
}

std::wstring colorToHex(Color color, bool withAlpha) {
    wchar_t buf[16];
    if (withAlpha) std::swprintf(buf, std::size(buf), L"#%02X%02X%02X%02X", color.r(), color.g(), color.b(), color.a());
    else std::swprintf(buf, std::size(buf), L"#%02X%02X%02X", color.r(), color.g(), color.b());
    return buf;
}

bool hexToColor(std::wstring_view text, Color* out) {
    if (!out) return false;
    std::wstring_view t = text;
    while (!t.empty() && std::iswspace(t.front())) t.remove_prefix(1);
    while (!t.empty() && std::iswspace(t.back())) t.remove_suffix(1);
    if (!t.empty() && t.front() == L'#') t.remove_prefix(1);
    if (t.empty()) return false;
    for (wchar_t ch : t) {
        if (!std::iswxdigit(ch)) return false;
    }
    const auto digit = [&t](size_t i) { return static_cast<uint32_t>(std::stoul(std::wstring(1, t[i]), nullptr, 16)); };
    const auto pair = [&t](size_t i) { return static_cast<uint32_t>(std::stoul(std::wstring(t.substr(i, 2)), nullptr, 16)); };
    switch (t.size()) {
        case 3:
            *out = Color::rgb((digit(0) * 17u << 16) | (digit(1) * 17u << 8) | digit(2) * 17u);
            return true;
        case 4:  // #RGBA
            *out = Color((digit(3) * 17u << 24) | (digit(0) * 17u << 16) | (digit(1) * 17u << 8) | digit(2) * 17u);
            return true;
        case 6:
            *out = Color::rgb((pair(0) << 16) | (pair(2) << 8) | pair(4));
            return true;
        case 8:  // #RRGGBBAA
            *out = Color((pair(6) << 24) | (pair(0) << 16) | (pair(2) << 8) | pair(4));
            return true;
        default: return false;
    }
}

namespace {

constexpr float kSvHeight = 132.f;
constexpr float kBarHeight = 12.f;
constexpr float kPredefineSize = 18.f;
constexpr float kHandle = 12.f;
constexpr float kRingHalf = 1.6f;

struct PickerState {
    bool open = false;
    bool synced = false;
    bool cleared = false;
    Hsv hsv;
    float alpha = 1.f;
    Color source{ 0u };         // 外部传入的 props.value（检测受控更新）
    Color draft{ 0u };          // confirm 模式下未确认的暂存色
    bool draftCleared = false;
    std::wstring text;          // 输入框文本（提交时才生效）
    int dragZone = 0;           // 0 无 / 1 SV / 2 色相 / 3 alpha
};

bool isClearedValue(Color c, bool showAlpha) {
    return c.argb == 0u || (!showAlpha && c.a() == 0u);
}

void triggerMetrics(ControlSize sz, float* boxOut, float* swatchOut, float* padOut, float* iconOut) {
    switch (sz) {
        case ControlSize::Sm:
            *boxOut = Tok::number(Tk::kControlHeightSm);
            *swatchOut = std::max(14.f, Tok::number(Tk::kControlHeightSm) - 8.f);
            *padOut = 3.f;
            *iconOut = 10.f;
            break;
        case ControlSize::Lg:
            *boxOut = Tok::number(Tk::kControlHeightLg);
            *swatchOut = std::max(24.f, Tok::number(Tk::kControlHeightLg) - 10.f);
            *padOut = 4.f;
            *iconOut = 13.f;
            break;
        default:
            *boxOut = Tok::number(Tk::kInputHeight);
            *swatchOut = std::max(18.f, Tok::number(Tk::kInputHeight) - 10.f);
            *padOut = 4.f;
            *iconOut = 12.f;
            break;
    }
}

void paintCheckerboard(Canvas& c, const Rect& area, float cell, Color light, Color dark) {
    c.fillRect(area, light);
    const int cols = static_cast<int>(std::ceil(area.w / cell));
    const int rows = static_cast<int>(std::ceil(area.h / cell));
    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < cols; ++x) {
            if (((x + y) & 1) == 0) continue;
            const float px = area.x + static_cast<float>(x) * cell;
            const float py = area.y + static_cast<float>(y) * cell;
            const Rect r{ px, py, std::min(cell, area.right() - px), std::min(cell, area.bottom() - py) };
            if (r.w > 0.f && r.h > 0.f) c.fillRect(r, dark);
        }
    }
}

void drawHandle(Canvas& c, const Point& centre, float size, Color ring) {
    const float rad = size * 0.5f;
    c.fillEllipse(Rect{ centre.x - rad - kRingHalf, centre.y - rad - kRingHalf,
                        size + kRingHalf * 2.f, size + kRingHalf * 2.f },
                  Color(0xFF000000u).withAlpha(0.32f));
    c.fillEllipse(Rect{ centre.x - rad, centre.y - rad, size, size }, ring);
}

struct SvVisual : VisualBase {
    Hsv hsv;
    bool disabled = false;
};

void drawSv(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SvVisual*>(raw);
    const Rect r = v.bounds;
    if (r.w <= 0.f || r.h <= 0.f) return;
    const float rad = Tok::number(Tk::kRadiusSm);
    const Color pureHue = hsvToColor(Hsv{ v.hsv.h, 1.f, 1.f });
    c.fillRoundRectGradient(r, rad, LinearGradient::horizontal(r, Color(0xFFFFFFFFu), pureHue));
    c.fillRoundRectGradient(r, rad, LinearGradient::vertical(r, Color(0x00000000u), Color(0xFF000000u)));
    if (v.disabled) {
        c.fillRoundRect(r, rad, Tok::color(Tk::kColorBgPage).withAlpha(0.45f));
    }
    c.strokeRoundRect(r, rad, Tok::color(Tk::kColorBorderBase).scaleAlpha(0.4f), 1.f);
    const float hs = kHandle + (v.disabled ? 0.f : 2.f * v.activeT);
    drawHandle(c, Point{ r.x + r.w * std::clamp(v.hsv.s, 0.f, 1.f),
                         r.y + r.h * (1.f - std::clamp(v.hsv.v, 0.f, 1.f)) },
               hs, Tok::color(Tk::kColorTextOnPrimary));
}

struct BarVisual : VisualBase {
    float hue = 0.f;
    float alpha = 1.f;
    bool alphaBar = false;
    bool disabled = false;
    Color base;
};

void drawBar(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const BarVisual*>(raw);
    const Rect r = v.bounds;
    if (r.w <= 0.f || r.h <= 0.f) return;
    const float rad = r.h * 0.5f;
    c.pushRoundRectClip(r, rad);
    if (v.alphaBar) {
        paintCheckerboard(c, r, 4.f, Tok::color(Tk::kColorBgCard), Tok::color(Tk::kColorBgPage));
        c.fillRectGradient(r, LinearGradient::horizontal(r, v.base.withAlpha(0.f), v.base.withAlpha(1.f)));
    } else {
        static constexpr Color kHueStops[7] = {
            Color(0xFFFF0000u), Color(0xFFFFFF00u), Color(0xFF00FF00u), Color(0xFF00FFFFu),
            Color(0xFF0000FFu), Color(0xFFFF00FFu), Color(0xFFFF0000u),
        };
        const float segW = r.w / 6.f;
        for (int i = 0; i < 6; ++i) {
            const Rect seg{ r.x + segW * static_cast<float>(i), r.y, segW + 0.5f, r.h };
            c.fillRectGradient(seg, LinearGradient::horizontal(seg, kHueStops[i], kHueStops[i + 1]));
        }
    }
    if (v.disabled) c.fillRect(r, Tok::color(Tk::kColorBgPage).withAlpha(0.45f));
    c.popClip();
    c.strokeRoundRect(r, rad, Tok::color(Tk::kColorBorderBase).scaleAlpha(0.35f), 1.f);
    const float ratio = v.alphaBar ? v.alpha : v.hue / 360.f;
    const float hx = std::clamp(r.x + r.w * std::clamp(ratio, 0.f, 1.f), r.x + rad, r.right() - rad);
    const float hs = kBarHeight + (v.disabled ? 0.f : 2.f * v.activeT);
    drawHandle(c, Point{ hx, r.center().y }, hs, Tok::color(Tk::kColorTextOnPrimary));
}

struct SwatchVisual : VisualBase {
    Color color;
    float radius = 2.f;
    Color border;
    bool cleared = false;
    bool selected = false;
    bool disabled = false;
};

void drawSwatch(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SwatchVisual*>(raw);
    const bool focused = !v.disabled && (v.state & kFocus) != 0 && isFocusVisible();
    if (v.selected || focused) {
        const float w = 1.5f;
        const float effR = std::min(std::max(0.f, v.radius), std::min(v.bounds.w, v.bounds.h) * 0.5f);
        const float ringR = effR > 0.f ? (effR + w) : 0.f;
        const Color ring = v.selected ? Tok::color(Tk::kColorPrimary)
                                      : Tok::color(Tk::kColorPrimary).withAlpha(0.55f);
        c.strokeRoundRect(v.bounds.inset(-w), ringR, ring, w);
    }
    c.pushRoundRectClip(v.bounds, v.radius);
    paintCheckerboard(c, v.bounds, 4.f, Tok::color(Tk::kColorBgCard), Tok::color(Tk::kColorBgPage));
    if (!v.cleared) {
        c.fillRect(v.bounds, v.color);
    }
    if (v.disabled) {
        c.fillRect(v.bounds, Tok::color(Tk::kColorBgPage).withAlpha(0.45f));
    }
    c.popClip();
    if (v.cleared) {
        const float ic = std::clamp(v.bounds.w * 0.56f, 8.f, 14.f);
        const Rect iconR{ v.bounds.x + (v.bounds.w - ic) * 0.5f, v.bounds.y + (v.bounds.h - ic) * 0.5f, ic, ic };
        c.drawSvg(SvgRef{ L"close" }, iconR, Tok::color(v.disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary));
    }
    c.strokeRoundRect(v.bounds, v.radius, v.border, Tok::number(Tk::kBorderWidth));
}

EventFn activate(std::function<void()> fn) {
    return [fn = std::move(fn)](Event& e) -> bool {
        if (e.type == EventType::KeyDown) {
            if (e.vk != Key::kEnter && e.vk != Key::kSpace) return false;
            if (!e.repeat && fn) fn();
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerDown) {
            if (e.button != 0) return false;
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp) {
            if (e.button != 0) return false;
            if (e.insideBounds() && fn) fn();
            e.stop();
            return true;
        }
        return false;
    };
}

EventFn dragHandler(State<PickerState> st, int zone, bool disabled, std::function<void(const Rect&, Point)> apply,
                    std::function<bool(int vk, bool shift)> keys) {
    return [st, zone, disabled, apply = std::move(apply), keys = std::move(keys)](Event& e) -> bool {
        if (disabled) return false;
        switch (e.type) {
            case EventType::PointerDown:
                if (e.button != 0) return false;
                st.mutate().dragZone = zone;
                apply(e.bounds, e.windowPos);
                e.stop();
                return true;
            case EventType::PointerMove:
                if (st.peek().dragZone != zone) return false;
                apply(e.bounds, e.windowPos);
                e.stop();
                return true;
            case EventType::PointerUp:
                if (st.peek().dragZone != zone) return false;
                st.mutate().dragZone = 0;
                e.stop();
                return true;
            case EventType::PointerLeave:
                return false;
            case EventType::KeyDown:
                if (!keys || !keys(e.vk, e.shift)) return false;
                e.stop();
                return true;
            default: return false;
        }
    };
}

std::wstring lowerAscii(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

bool parseColorText(std::wstring_view text, ColorFormat format, bool showAlpha, float fallbackAlpha, Color* out) {
    if (hexToColor(text, out)) {
        if (!showAlpha) *out = out->withAlpha(1.f);
        return true;
    }
    std::vector<float> nums;
    size_t i = 0;
    while (i < text.size()) {
        if (!std::iswdigit(text[i]) && text[i] != L'-' && text[i] != L'.') {
            ++i;
            continue;
        }
        size_t end = i;
        while (end < text.size() && (std::iswdigit(text[end]) || text[end] == L'.' ||
                                     (text[end] == L'-' && end == i))) {
            ++end;
        }
        nums.push_back(static_cast<float>(std::wcstod(std::wstring(text.substr(i, end - i)).c_str(), nullptr)));
        i = end;
    }
    if (nums.size() < 3) return false;

    const std::wstring lower = lowerAscii(text);
    ColorFormat kind = format;
    if (lower.find(L"hsl") != std::wstring::npos) kind = ColorFormat::Hsl;
    else if (lower.find(L"hsv") != std::wstring::npos) kind = ColorFormat::Hsv;
    else if (lower.find(L"rgb") != std::wstring::npos) kind = ColorFormat::Rgb;

    const float parsedAlpha = showAlpha ? (nums.size() >= 4 ? std::clamp(nums[3], 0.f, 1.f) : fallbackAlpha) : 1.f;
    if (kind == ColorFormat::Hsv) {
        *out = hsvToColor(Hsv{ nums[0], nums[1] / 100.f, nums[2] / 100.f }, parsedAlpha);
        return true;
    }
    if (kind == ColorFormat::Hsl) {
        *out = hslToColor(Hsl{ nums[0], nums[1] / 100.f, nums[2] / 100.f }, parsedAlpha);
        return true;
    }
    *out = rgbToColor(Rgb{ static_cast<int>(std::lround(nums[0])), static_cast<int>(std::lround(nums[1])),
                           static_cast<int>(std::lround(nums[2])), parsedAlpha });
    return true;
}

std::wstring formatColorText(Color color, ColorFormat format, bool showAlpha) {
    const double a = static_cast<double>(color.a()) / 255.0;
    if (format == ColorFormat::Rgb) {
        wchar_t buf[64];
        if (showAlpha) {
            std::swprintf(buf, std::size(buf), L"rgba(%u, %u, %u, %.2f)", color.r(), color.g(), color.b(), a);
        } else {
            std::swprintf(buf, std::size(buf), L"rgb(%u, %u, %u)", color.r(), color.g(), color.b());
        }
        return buf;
    }
    if (format == ColorFormat::Hsv) {
        const Hsv hsv = rgbToHsv(color);
        wchar_t buf[64];
        if (showAlpha) {
            std::swprintf(buf, std::size(buf), L"hsva(%.0f, %.0f%%, %.0f%%, %.2f)",
                          static_cast<double>(hsv.h), static_cast<double>(hsv.s * 100.f),
                          static_cast<double>(hsv.v * 100.f), a);
        } else {
            std::swprintf(buf, std::size(buf), L"hsv(%.0f, %.0f%%, %.0f%%)",
                          static_cast<double>(hsv.h), static_cast<double>(hsv.s * 100.f),
                          static_cast<double>(hsv.v * 100.f));
        }
        return buf;
    }
    if (format == ColorFormat::Hsl) {
        const Hsl hsl = rgbToHsl(color);
        wchar_t buf[64];
        if (showAlpha) {
            std::swprintf(buf, std::size(buf), L"hsla(%.0f, %.0f%%, %.0f%%, %.2f)",
                          static_cast<double>(hsl.h), static_cast<double>(hsl.s * 100.f),
                          static_cast<double>(hsl.l * 100.f), a);
        } else {
            std::swprintf(buf, std::size(buf), L"hsl(%.0f, %.0f%%, %.0f%%)",
                          static_cast<double>(hsl.h), static_cast<double>(hsl.s * 100.f),
                          static_cast<double>(hsl.l * 100.f));
        }
        return buf;
    }
    return colorToHex(color, showAlpha);
}

// 面板内容（ColorPicker 与独立 ColorPickerPanel 共用）
struct PanelCallbacks {
    Color value;
    bool showAlpha = false;
    ColorFormat colorFormat = ColorFormat::Hex;
    const std::vector<Color>* predefine = nullptr;
    bool disabled = false;
    bool clearable = false;
    bool confirm = false;
    float innerWidth = 212.f;
    ControlSize size = ControlSize::Md;
    std::function<void(Hsv, float)> onPickHsv;
    std::function<void(Color)> onPickColor;
    std::function<void()> onClear;
    std::function<void()> onConfirm;
    std::function<void()> onCancel;
};

void emitColorPanelBody(State<PickerState> st, const PickerState& s, const PanelCallbacks& cb) {
    const Color currentColor = cb.confirm ? s.draft : cb.value;
    const bool currentCleared = cb.confirm ? s.draftCleared : s.cleared;
    const bool showFooter = cb.clearable || cb.confirm;

    Column(Modifier{}.fixedWidth(cb.innerWidth).gapSize(Tok::number(Tk::kSpaceSm))
               .alignItems(Align::Stretch), [&] {
        // 1. SV 方形色板
        auto svVis = std::make_shared<SvVisual>();
        svVis->hsv = s.hsv;
        svVis->disabled = cb.disabled;
        Semantics svSem;
        svSem.role = Role::Slider;
        svSem.label = locale().colorPickerLabel;
        svSem.value = s.text;
        svSem.disabled = cb.disabled;
        svSem.focusable = !cb.disabled;
        EmitSpec sv;
        sv.kind = ComponentKind::ColorPicker;
        sv.visual = svVis;
        sv.draw = drawSv;
        sv.interactionPaint = cb.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        sv.focusable = !cb.disabled;
        sv.semantics = &svSem;
        sv.onEvent = dragHandler(
            st, 1, cb.disabled,
            [st, onPick = cb.onPickHsv](const Rect& r, Point p) {
                const float sat = r.w > 0.f ? std::clamp((p.x - r.x) / r.w, 0.f, 1.f) : 0.f;
                const float val = r.h > 0.f ? 1.f - std::clamp((p.y - r.y) / r.h, 0.f, 1.f) : 0.f;
                const PickerState cur = st.peek();
                onPick(Hsv{ cur.hsv.h, sat, val }, cur.alpha);
            },
            [st, onPick = cb.onPickHsv](int vk, bool shift) {
                const PickerState cur = st.peek();
                const float step = shift ? 0.1f : 0.01f;
                Hsv next = cur.hsv;
                switch (vk) {
                    case Key::kLeft: next.s = std::clamp(next.s - step, 0.f, 1.f); break;
                    case Key::kRight: next.s = std::clamp(next.s + step, 0.f, 1.f); break;
                    case Key::kUp: next.v = std::clamp(next.v + step, 0.f, 1.f); break;
                    case Key::kDown: next.v = std::clamp(next.v - step, 0.f, 1.f); break;
                    default: return false;
                }
                onPick(next, cur.alpha);
                return true;
            });
        Emit(sv, Modifier{}.fixedHeight(kSvHeight).cursorShape(cb.disabled ? CursorShape::NotAllowed : CursorShape::Hand));

        // 2. 色相条
        auto hueVis = std::make_shared<BarVisual>();
        hueVis->hue = s.hsv.h;
        hueVis->disabled = cb.disabled;
        Semantics hueSem;
        hueSem.role = Role::Slider;
        hueSem.value = std::to_wstring(static_cast<int>(std::lround(s.hsv.h)));
        hueSem.disabled = cb.disabled;
        hueSem.focusable = !cb.disabled;
        EmitSpec hue;
        hue.kind = ComponentKind::ColorPicker;
        hue.visual = hueVis;
        hue.draw = drawBar;
        hue.interactionPaint = cb.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        hue.focusable = !cb.disabled;
        hue.semantics = &hueSem;
        hue.onEvent = dragHandler(
            st, 2, cb.disabled,
            [st, onPick = cb.onPickHsv](const Rect& r, Point p) {
                const float t = r.w > 0.f ? std::clamp((p.x - r.x) / r.w, 0.f, 1.f) : 0.f;
                const PickerState cur = st.peek();
                onPick(Hsv{ t * 360.f, cur.hsv.s, cur.hsv.v }, cur.alpha);
            },
            [st, onPick = cb.onPickHsv](int vk, bool shift) {
                const PickerState cur = st.peek();
                const float step = shift ? 10.f : 1.f;
                Hsv next = cur.hsv;
                if (vk == Key::kLeft) next.h = std::fmod(next.h - step + 360.f, 360.f);
                else if (vk == Key::kRight) next.h = std::fmod(next.h + step, 360.f);
                else return false;
                onPick(next, cur.alpha);
                return true;
            });
        Emit(hue, Modifier{}.fixedHeight(kBarHeight).cursorShape(cb.disabled ? CursorShape::NotAllowed : CursorShape::Hand));

        // 3. Alpha 条
        if (cb.showAlpha) {
            auto alphaVis = std::make_shared<BarVisual>();
            alphaVis->alphaBar = true;
            alphaVis->alpha = s.alpha;
            alphaVis->disabled = cb.disabled;
            alphaVis->base = hsvToColor(s.hsv, 1.f);
            Semantics alphaSem;
            alphaSem.role = Role::Slider;
            alphaSem.value = std::to_wstring(static_cast<int>(std::lround(s.alpha * 100.f))) + L"%";
            alphaSem.disabled = cb.disabled;
            alphaSem.focusable = !cb.disabled;
            EmitSpec alpha;
            alpha.kind = ComponentKind::ColorPicker;
            alpha.visual = alphaVis;
            alpha.draw = drawBar;
            alpha.interactionPaint = cb.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
            alpha.focusable = !cb.disabled;
            alpha.semantics = &alphaSem;
            alpha.onEvent = dragHandler(
                st, 3, cb.disabled,
                [st, onPick = cb.onPickHsv](const Rect& r, Point p) {
                    const float t = r.w > 0.f ? std::clamp((p.x - r.x) / r.w, 0.f, 1.f) : 0.f;
                    const PickerState cur = st.peek();
                    onPick(cur.hsv, t);
                },
                [st, onPick = cb.onPickHsv](int vk, bool shift) {
                    const PickerState cur = st.peek();
                    const float step = shift ? 0.1f : 0.01f;
                    float next = cur.alpha;
                    if (vk == Key::kLeft) next = std::clamp(next - step, 0.f, 1.f);
                    else if (vk == Key::kRight) next = std::clamp(next + step, 0.f, 1.f);
                    else return false;
                    onPick(cur.hsv, next);
                    return true;
                });
            Emit(alpha, Modifier{}.fixedHeight(kBarHeight).cursorShape(cb.disabled ? CursorShape::NotAllowed : CursorShape::Hand));
        }

        // 4. 格式文本输入框（回车 / 失焦解析；空串清空或回落当前色）
        InputProps input;
        input.value = currentCleared ? std::wstring{} : s.text;
        input.size = cb.size == ControlSize::Lg ? ControlSize::Md : ControlSize::Sm;
        input.disabled = cb.disabled;
        input.onChange = [st](std::wstring next) {
            st.mutate().text = std::move(next);
            st.touch();
        };
        auto commitText = [st, onPickColor = cb.onPickColor, onClear = cb.onClear, clearable = cb.clearable,
                           format = cb.colorFormat, showAlpha = cb.showAlpha, current = currentColor, currentCleared] {
            PickerState cur = st.peek();
            if (cur.text.empty() && clearable) {
                if (onClear) onClear();
                return;
            }
            Color parsed{ 0u };
            const float alpha = showAlpha ? cur.alpha : 1.f;
            if (parseColorText(cur.text, format, showAlpha, alpha, &parsed)) {
                onPickColor(parsed);
                return;
            }
            PickerState fix = cur;
            fix.text = currentCleared ? std::wstring{} : formatColorText(current, format, showAlpha);
            st.set(std::move(fix));
        };
        input.onSubmit = commitText;
        input.onBlur = commitText;
        Input(input, Modifier{});

        // 5. 预定义色块网格
        if (cb.predefine && !cb.predefine->empty()) {
            Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)).wrapItems(true).alignItems(Align::Start), [&] {
                for (Color color : *cb.predefine) {
                    const Color norm = cb.showAlpha ? color : color.withAlpha(1.f);
                    const bool matched = !currentCleared && currentColor == norm;
                    auto vis = std::make_shared<SwatchVisual>();
                    vis->color = color;
                    vis->radius = Tok::number(Tk::kRadiusSm);
                    vis->border = Tok::color(Tk::kColorBorderLight);
                    vis->selected = matched;
                    vis->disabled = cb.disabled;
                    Semantics swSem;
                    swSem.role = Role::Button;
                    swSem.label = formatColorText(color, cb.colorFormat, cb.showAlpha);
                    swSem.selected = matched;
                    swSem.disabled = cb.disabled;
                    swSem.focusable = !cb.disabled;
                    EmitSpec item;
                    item.kind = ComponentKind::ColorPicker;
                    item.visual = vis;
                    item.draw = drawSwatch;
                    item.focusable = !cb.disabled;
                    item.customFocusRing = true;  // 预设色块已合并自绘选中/聚焦单层外环，避免与根焦环叠加
                    item.semantics = &swSem;
                    item.onEvent = disabledGuard(cb.disabled, activate([onPickColor = cb.onPickColor, color] {
                        onPickColor(color);
                    }));
                    Emit(item, Modifier{}.fixedWidth(kPredefineSize).fixedHeight(kPredefineSize)
                                     .cursorShape(cb.disabled ? CursorShape::NotAllowed : CursorShape::Hand));
                }
            });
        }

        // 6. 底部动作栏（清空 / 取消 / 确定）
        if (showFooter) {
            Row(Modifier{}.justifyContent(Justify::SpaceBetween).alignItems(Align::Center), [&] {
                if (cb.clearable) {
                    ButtonProps clear;
                    clear.label = locale().clear;
                    clear.type = ButtonType::Text;
                    clear.size = ControlSize::Sm;
                    clear.disabled = cb.disabled;
                    clear.onClick = cb.onClear;
                    Button(clear, Modifier{});
                } else {
                    Box(Modifier{}.fixedWidth(1.f).fixedHeight(1.f));
                }
                if (cb.confirm) {
                    Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                        if (cb.onCancel) {
                            ButtonProps cancelBtn;
                            cancelBtn.label = locale().cancel;
                            cancelBtn.type = ButtonType::Text;
                            cancelBtn.size = ControlSize::Sm;
                            cancelBtn.disabled = cb.disabled;
                            cancelBtn.onClick = cb.onCancel;
                            Button(cancelBtn, Modifier{});
                        }
                        if (cb.onConfirm) {
                            ButtonProps okBtn;
                            okBtn.label = locale().confirm;
                            okBtn.type = ButtonType::Primary;
                            okBtn.size = ControlSize::Sm;
                            okBtn.plain = true;
                            okBtn.disabled = cb.disabled;
                            okBtn.onClick = cb.onConfirm;
                            Button(okBtn, Modifier{});
                        }
                    });
                }
            });
        }
    });
}

}  // namespace

void ColorPicker(const ColorPickerProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);
    const bool showAlpha = props.showAlpha;

    auto st = UseState<PickerState>(PickerState{});
    PickerState s = st.get();

    // 外部 value / showAlpha / colorFormat 同步；若外部置 disabled 则自动合上面板
    const bool extCleared = isClearedValue(props.value, showAlpha);
    if (!s.synced || props.value != s.source || (disabled && s.open)) {
        s.synced = true;
        s.source = props.value;
        s.cleared = extCleared;
        s.hsv = extCleared ? Hsv{ 0.f, 1.f, 1.f } : rgbToHsv(props.value);
        s.alpha = extCleared ? 1.f : (showAlpha ? static_cast<float>(props.value.a()) / 255.f : 1.f);
        s.draft = props.value;
        s.draftCleared = extCleared;
        s.text = extCleared ? std::wstring{} : formatColorText(props.value, props.colorFormat, showAlpha);
        if (disabled) {
            s.open = false;
            s.dragZone = 0;
        }
        st.mutate() = s;
    }

    auto setOpen = [st, onActive = props.onActiveChange, notifyBlur = formStatus.onBlur,
                    disabled, confirm = props.confirm, value = props.value,
                    format = props.colorFormat, showAlpha](bool next, bool notifyForm = true) {
        if (disabled && next) return;
        PickerState cur = st.peek();
        if (cur.open == next) return;
        cur.open = next;
        cur.dragZone = 0;
        if (next) {
            cur.draft = value;
            cur.draftCleared = isClearedValue(value, showAlpha);
            cur.hsv = cur.draftCleared ? Hsv{ 0.f, 1.f, 1.f } : rgbToHsv(value);
            cur.alpha = cur.draftCleared ? 1.f : (showAlpha ? static_cast<float>(value.a()) / 255.f : 1.f);
            cur.text = cur.draftCleared ? std::wstring{} : formatColorText(value, format, showAlpha);
        } else if (confirm) {
            // 未点确定就关闭时回滚暂存颜色
            const bool c = isClearedValue(value, showAlpha);
            cur.draft = value;
            cur.draftCleared = c;
            cur.hsv = c ? Hsv{ 0.f, 1.f, 1.f } : rgbToHsv(value);
            cur.alpha = c ? 1.f : (showAlpha ? static_cast<float>(value.a()) / 255.f : 1.f);
            cur.text = c ? std::wstring{} : formatColorText(value, format, showAlpha);
        }
        st.set(std::move(cur));
        if (onActive) onActive(next);
        if (!next && notifyForm && notifyBlur) notifyBlur();
    };

    auto applyHsv = [st, onChange = props.onChange, onActiveColor = props.onActiveChangeColor,
                     showAlpha, format = props.colorFormat, confirm = props.confirm](Hsv hsv, float alpha) {
        const float a = showAlpha ? std::clamp(alpha, 0.f, 1.f) : 1.f;
        const Color next = hsvToColor(hsv, a);
        PickerState cur = st.peek();
        cur.hsv = hsv;
        cur.alpha = a;
        cur.draft = next;
        cur.draftCleared = false;
        cur.text = formatColorText(next, format, showAlpha);
        if (!confirm) {
            cur.source = next;
            cur.cleared = false;
        }
        st.set(std::move(cur));
        if (onActiveColor) onActiveColor(next);
        if (!confirm && onChange) onChange(next);
    };

    auto applyColor = [st, onChange = props.onChange, onActiveColor = props.onActiveChangeColor,
                       showAlpha, format = props.colorFormat, confirm = props.confirm](Color color) {
        const bool c = isClearedValue(color, showAlpha);
        const Color next = c ? Color(0x00000000u) : (showAlpha ? color : color.withAlpha(1.f));
        PickerState cur = st.peek();
        cur.hsv = c ? Hsv{ 0.f, 1.f, 1.f } : rgbToHsv(next);
        cur.alpha = c ? 1.f : (showAlpha ? static_cast<float>(next.a()) / 255.f : 1.f);
        cur.draft = next;
        cur.draftCleared = c;
        cur.text = c ? std::wstring{} : formatColorText(next, format, showAlpha);
        if (!confirm) {
            cur.source = next;
            cur.cleared = c;
        }
        st.set(std::move(cur));
        if (onActiveColor) onActiveColor(next);
        if (!confirm && onChange) onChange(next);
    };

    auto clearAction = [st, setOpen, onChange = props.onChange, onActiveColor = props.onActiveChangeColor,
                        onActive = props.onActiveChange, notifyBlur = formStatus.onBlur,
                        confirm = props.confirm]() {
        PickerState cur = st.peek();
        const bool wasOpen = cur.open;
        cur.cleared = true;
        cur.draftCleared = true;
        cur.draft = Color(0x00000000u);
        cur.source = Color(0x00000000u);
        cur.text.clear();
        cur.open = false;
        cur.dragZone = 0;
        st.set(std::move(cur));
        if (onActiveColor) onActiveColor(Color(0x00000000u));
        if (onChange) onChange(Color(0x00000000u));
        if (wasOpen && onActive) onActive(false);
        if (notifyBlur) notifyBlur();
        (void)confirm;
        (void)setOpen;
    };

    auto confirmAction = [st, onChange = props.onChange, onActive = props.onActiveChange,
                          notifyBlur = formStatus.onBlur]() {
        PickerState cur = st.peek();
        const Color committed = cur.draftCleared ? Color(0x00000000u) : cur.draft;
        const bool wasOpen = cur.open;
        cur.source = committed;
        cur.cleared = cur.draftCleared;
        cur.open = false;
        cur.dragZone = 0;
        st.set(std::move(cur));
        if (onChange) onChange(committed);
        if (wasOpen && onActive) onActive(false);
        if (notifyBlur) notifyBlur();
    };

    // ---- 触发器 ----
    float boxH = 32.f, swatchSz = 22.f, boxPad = 4.f, arrowSz = 12.f;
    triggerMetrics(effSize, &boxH, &swatchSz, &boxPad, &arrowSz);

    const Color shownColor = s.cleared ? Color(0x00000000u) : (showAlpha ? props.value : props.value.withAlpha(1.f));
    auto swatch = std::make_shared<SwatchVisual>();
    swatch->color = shownColor;
    swatch->cleared = s.cleared;
    swatch->disabled = disabled;
    swatch->radius = Tok::number(Tk::kRadiusSm);
    swatch->border = Tok::color(disabled ? Tk::kColorBorderLight : Tk::kColorBorderBase);

    Semantics trigSem;
    trigSem.role = Role::ComboBox;
    trigSem.label = locale().colorPickerLabel;
    trigSem.value = s.cleared ? std::wstring{} : formatColorText(shownColor, props.colorFormat, showAlpha);
    trigSem.disabled = disabled;
    trigSem.focusable = !disabled;
    trigSem.expandable = true;
    trigSem.expanded = s.open;
    trigSem.mergeDescendants = true;
    if (!disabled) {
        trigSem.toggleExpand = [st, setOpen] { setOpen(!st.peek().open); };
        trigSem.invoke = trigSem.toggleExpand;
    }

    const Color borderCol = disabled ? Tok::color(Tk::kColorBorderLight)
                                     : (invalid ? Tok::color(Tk::kColorDanger)
                                                : (s.open ? Tok::color(Tk::kColorBorderFocus) : Tok::color(Tk::kColorBorderBase)));
    Modifier rowMod = std::move(m);
    rowMod.fixedHeight(boxH).padding(Edges{ boxPad, boxPad, boxPad + 2.f, boxPad })
        .gapSize(Tok::number(Tk::kSpaceXs))
        .alignItems(Align::Center)
        .background(Tok::color(disabled ? Tk::kColorBgPage : Tk::kColorBgCard))
        .border(borderCol)
        .radius(Tok::number(Tk::kRadiusMd));
    applyCursor(rowMod, disabled);

    EmitSpec trigRoot;
    trigRoot.kind = ComponentKind::ColorPicker;
    trigRoot.layout = LayoutKind::Row;
    trigRoot.focusable = !disabled;
    trigRoot.semantics = &trigSem;
    trigRoot.onEvent = disabledGuard(disabled, [st, setOpen, clearable = props.clearable,
                                                clearAction](Event& e) -> bool {
        if (e.type == EventType::PointerDown && e.button == 0) {
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp && e.button == 0) {
            if (e.insideBounds()) setOpen(!st.peek().open);
            e.stop();
            return true;
        }
        if (e.type == EventType::KeyDown) {
            if (e.vk == Key::kEnter || e.vk == Key::kSpace || e.vk == Key::kDown) {
                if (!e.repeat) setOpen(!st.peek().open);
                e.stop();
                return true;
            }
            if (clearable && (e.vk == Key::kDelete || e.vk == Key::kBack)) {
                if (!e.repeat) clearAction();
                e.stop();
                return true;
            }
            if (e.vk == Key::kEscape && st.peek().open) {
                setOpen(false);
                e.stop();
                return true;
            }
        }
        return false;
    });

    const NodeRef anchor = Emit(trigRoot, std::move(rowMod), [&] {
        EmitSpec swSpec;
        swSpec.kind = ComponentKind::ColorPicker;
        swSpec.visual = swatch;
        swSpec.draw = drawSwatch;
        Emit(swSpec, Modifier{}.fixedWidth(swatchSz).fixedHeight(swatchSz));
        Icon(IconProps{ .icon = Tk::kIconChevronDown, .size = arrowSz,
                        .color = disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary },
             Modifier{});
    });

    // ---- 弹出面板（OverlaySpec + UsePresence，消除悬空指针 & 退场动画遮挡）----
    PresenceSpec dropSpec;
    dropSpec.enterMs = 160;
    dropSpec.exitMs = 110;
    dropSpec.useSpringEnter = true;
    dropSpec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(s.open, dropSpec);
    if (!ps.mounted) return;

    const float pad = Tok::number(Tk::kSpaceMd);
    const float panelW = std::max(200.f, props.panelWidth);
    const float inner = std::max(160.f, panelW - pad * 2.f);

    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = detail::elevatedSurfaceColor();
    surf->border = Tok::color(Tk::kColorBorderBase);

    EmitSpec panel;
    panel.kind = ComponentKind::ColorPicker;
    panel.layout = LayoutKind::Column;
    panel.visual = surf;
    panel.draw = detail::drawSurface;
    panel.inert = !s.open;
    panel.hitTestable = s.open;

    Modifier panelMod;
    panelMod.fixedWidth(panelW).padding(pad).alignItems(Align::Stretch);
    applyPresenceMotion(panelMod, ps, Placement::BelowStart, 6.f, 0.97f);

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
    os.placement = Placement::BelowStart;
    os.anchor = anchor.p;
    os.margin = Tok::number(Tk::kSpaceXs);
    os.dismissOnOutsideClick = s.open;
    os.onDismiss = s.open ? std::function<void()>([setOpen] { setOpen(false); }) : std::function<void()>{};

    PanelCallbacks cb;
    cb.value = props.value;
    cb.showAlpha = showAlpha;
    cb.colorFormat = props.colorFormat;
    cb.predefine = props.predefine;
    cb.disabled = disabled;
    cb.clearable = props.clearable;
    cb.confirm = props.confirm;
    cb.innerWidth = inner;
    cb.size = effSize;
    cb.onPickHsv = applyHsv;
    cb.onPickColor = applyColor;
    cb.onClear = clearAction;
    if (props.confirm) {
        cb.onConfirm = confirmAction;
        cb.onCancel = [setOpen] { setOpen(false); };
    }

    EmitOverlay(os, panel, panelMod, [&] {
        emitColorPanelBody(st, s, cb);
    });
}

void ColorPickerPanel(const ColorPickerPanelProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);
    const bool showAlpha = props.showAlpha;

    auto st = UseState<PickerState>(PickerState{});
    PickerState s = st.get();

    const bool extCleared = isClearedValue(props.value, showAlpha);
    if (!s.synced || props.value != s.source) {
        s.synced = true;
        s.source = props.value;
        s.cleared = extCleared;
        s.hsv = extCleared ? Hsv{ 0.f, 1.f, 1.f } : rgbToHsv(props.value);
        s.alpha = extCleared ? 1.f : (showAlpha ? static_cast<float>(props.value.a()) / 255.f : 1.f);
        s.text = extCleared ? std::wstring{} : formatColorText(props.value, props.colorFormat, showAlpha);
        st.mutate() = s;
    }

    auto commitHsv = [st, onChange = props.onChange, onActive = props.onActiveChange,
                      showAlpha, format = props.colorFormat](Hsv hsv, float alpha) {
        const float a = showAlpha ? std::clamp(alpha, 0.f, 1.f) : 1.f;
        const Color next = hsvToColor(hsv, a);
        PickerState cur = st.peek();
        cur.hsv = hsv;
        cur.alpha = a;
        cur.source = next;
        cur.cleared = false;
        cur.text = formatColorText(next, format, showAlpha);
        st.set(std::move(cur));
        if (onActive) onActive(next);
        if (onChange) onChange(next);
    };

    auto commitColor = [st, onChange = props.onChange, onActive = props.onActiveChange,
                        showAlpha, format = props.colorFormat](Color color) {
        const bool c = isClearedValue(color, showAlpha);
        const Color next = c ? Color(0x00000000u) : (showAlpha ? color : color.withAlpha(1.f));
        PickerState cur = st.peek();
        cur.hsv = c ? Hsv{ 0.f, 1.f, 1.f } : rgbToHsv(next);
        cur.alpha = c ? 1.f : (showAlpha ? static_cast<float>(next.a()) / 255.f : 1.f);
        cur.source = next;
        cur.cleared = c;
        cur.text = c ? std::wstring{} : formatColorText(next, format, showAlpha);
        st.set(std::move(cur));
        if (onActive) onActive(next);
        if (onChange) onChange(next);
    };

    const float pad = Tok::number(Tk::kSpaceMd);
    const float panelW = std::max(200.f, props.panelWidth);
    const float inner = std::max(160.f, panelW - pad * 2.f);

    if ((m.set & kModWidth) == 0 && (m.set & kModFillWidth) == 0) m.fixedWidth(panelW);
    if ((m.set & kModPadding) == 0) m.padding(pad);
    if ((m.set & kModRadius) == 0) m.radius(Tok::number(Tk::kRadiusLg));
    if ((m.set & kModBackground) == 0) m.background(Tok::color(Tk::kColorBgCard));
    if ((m.set & kModBorder) == 0 && props.border) {
        m.border(Tok::color(formStatus.invalid ? Tk::kColorDanger : Tk::kColorBorderBase));
    }

    PanelCallbacks cb;
    cb.value = props.value;
    cb.showAlpha = showAlpha;
    cb.colorFormat = props.colorFormat;
    cb.predefine = props.predefine;
    cb.disabled = disabled;
    cb.clearable = props.clearable;
    cb.confirm = false;
    cb.innerWidth = inner;
    cb.size = effSize;
    cb.onPickHsv = commitHsv;
    cb.onPickColor = commitColor;
    cb.onClear = [commitColor] { commitColor(Color(0x00000000u)); };

    Box(std::move(m), [&] {
        emitColorPanelBody(st, s, cb);
    });
}

}  // namespace el::ui
