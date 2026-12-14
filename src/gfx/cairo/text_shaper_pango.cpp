// TextShaper 的 PangoCairo + HarfBuzz 实现：字体回退、两级缓存、固定行高基线对齐、UTF-32↔UTF-8 索引。
#include "el/core/log.h"
#include "el/gfx/font_registry.h"
#include "el/gfx/text_shaper.h"
#include "fc_mem_fonts.h"
#include "text_layout_pango.h"
#include "utf.h"

#include <cairo/cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el::detail {
namespace {

constexpr size_t kLayoutCacheLimit = 1024;
constexpr size_t kLayoutCacheTextBytesLimit = 2ull * 1024ull * 1024ull;
constexpr int kUnboundedWidthKey = -1;

size_t hashFloat(float v) {
    if (v == 0.f) v = 0.f;
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

size_t hashWide(const std::wstring& s) {
    size_t h = 1469598103934665603ull;
    for (const wchar_t c : s) {
        h ^= static_cast<size_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

size_t combine(size_t h, size_t v) { return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2)); }

int clampIndex(int index, int length) { return std::min(std::max(index, 0), length); }

// Windows 默认字体名 → Linux Fontconfig 规范回退链
std::string mapFontFamily(const wchar_t* family) {
    if (family && *family && isRegisteredMemoryFontFamily(family)) {
        return wideToUtf8(family);
    }
    const std::string raw = (family && *family) ? wideToUtf8(family) : std::string();
    if (raw.empty() || raw == "Microsoft YaHei UI" || raw == "Microsoft YaHei" || raw == "Segoe UI") {
        return "Noto Sans CJK SC, WenQuanYi Micro Hei, Source Han Sans SC, DejaVu Sans, sans-serif";
    }
    if (raw == "Cascadia Mono" || raw == "Cascadia Code" || raw == "Consolas") {
        return "JetBrains Mono, Noto Sans Mono, DejaVu Sans Mono, monospace";
    }
    return raw + ", Noto Sans CJK SC, sans-serif";
}

// 构造 UTF-8 串及逐 wchar_t 到 UTF-8 字节偏移的映射表
void encodeWithOffsets(const std::wstring& wide, std::string& utf8, std::vector<uint32_t>& charToByte) {
    utf8.clear();
    utf8.reserve(wide.size());
    charToByte.clear();
    charToByte.reserve(wide.size() + 1);
    for (size_t i = 0; i < wide.size(); ++i) {
        charToByte.push_back(static_cast<uint32_t>(utf8.size()));
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
        if (cp < 0x80u) {
            utf8.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            utf8.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            utf8.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            utf8.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            utf8.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            utf8.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            utf8.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            utf8.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            utf8.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            utf8.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    charToByte.push_back(static_cast<uint32_t>(utf8.size()));
}

int byteToCharIndex(const std::vector<uint32_t>& charToByte, int byteIndex) {
    if (charToByte.empty()) return 0;
    const uint32_t target = byteIndex <= 0 ? 0u : static_cast<uint32_t>(byteIndex);
    const auto it = std::upper_bound(charToByte.begin(), charToByte.end(), target);
    if (it == charToByte.begin()) return 0;
    const int idx = static_cast<int>((it - charToByte.begin()) - 1);
    const int maxIdx = static_cast<int>(charToByte.size()) - 1;
    return std::min(idx, maxIdx);
}

struct LayoutKey {
    std::wstring text;
    std::wstring family;
    float size = 0.f;
    float lineHeight = 0.f;
    float letterSpacing = 0.f;
    int weight = 400;
    int maxWidth = kUnboundedWidthKey;
    int dpiBucket = 0;
    bool wrap = true;
    bool ellipsis = false;
    bool tabularNums = false;
    bool italic = false;

    bool operator==(const LayoutKey& o) const {
        return text == o.text && family == o.family && size == o.size && lineHeight == o.lineHeight &&
               letterSpacing == o.letterSpacing && weight == o.weight && maxWidth == o.maxWidth &&
               dpiBucket == o.dpiBucket && wrap == o.wrap && ellipsis == o.ellipsis &&
               tabularNums == o.tabularNums && italic == o.italic;
    }
};

struct LayoutKeyHash {
    size_t operator()(const LayoutKey& k) const {
        size_t h = hashWide(k.text);
        h = combine(h, hashWide(k.family));
        h = combine(h, hashFloat(k.size));
        h = combine(h, hashFloat(k.lineHeight));
        h = combine(h, hashFloat(k.letterSpacing));
        h = combine(h, static_cast<size_t>(k.weight));
        h = combine(h, static_cast<size_t>(k.maxWidth));
        h = combine(h, static_cast<size_t>(k.dpiBucket));
        h = combine(h, static_cast<size_t>(k.wrap ? 1 : 0));
        h = combine(h, static_cast<size_t>(k.ellipsis ? 1 : 0));
        h = combine(h, static_cast<size_t>(k.tabularNums ? 1 : 0));
        return combine(h, static_cast<size_t>(k.italic ? 1 : 0));
    }
};

struct LayoutEntry {
    LayoutKey key;
    std::unique_ptr<TextLayoutPango> layout;
};

}  // namespace

class TextShaperPango final : public TextShaper {
public:
    explicit TextShaperPango(float dpi) : dpi_(dpi > 0.f ? dpi : 96.f), dpiBucket_(static_cast<int>(std::lround(dpi_ / 8.f))) {
        // 1x1 哑表面仅用于创建 PangoContext：保持单位 CTM + 96 DPI，使 absolute_size 严格等于 DIP；
        // 绘制时 CanvasCairo::drawText() 通过 cr_ 的 dpiScale 矩阵执行 2x 矢量光栅化（不调 pango_cairo_update_layout）
        scratchSurface_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        scratchCr_ = cairo_create(scratchSurface_);
        context_ = pango_cairo_create_context(scratchCr_);
        pango_cairo_context_set_resolution(context_, 96.0);
        applyFontOptions();
    }

    ~TextShaperPango() override {
        clearCache();
        if (context_) g_object_unref(context_);
        if (scratchCr_) cairo_destroy(scratchCr_);
        if (scratchSurface_) cairo_surface_destroy(scratchSurface_);
    }

    std::unique_ptr<TextLayout> createLayout(const std::wstring& text, const FontSpec& font, float maxWidth,
                                             bool wrap, bool ellipsis) override {
        if (syncFcMemoryFonts(syncedFontGen_)) {
            clearCache();
        }
        const int maxWidthKey = maxWidth >= kInfinity * 0.5f ? kUnboundedWidthKey
                                                             : std::max(0, static_cast<int>(std::lround(maxWidth)));
        return buildLayout(text, font, maxWidthKey, wrap, ellipsis);
    }

    const TextLayout* layout(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap,
                             bool ellipsis) override {
        if (syncFcMemoryFonts(syncedFontGen_)) {
            clearCache();
        }
        LayoutKey key{ text,
                       std::wstring(font.family ? font.family : L""),
                       font.size,
                       font.lineHeight,
                       font.letterSpacing,
                       font.weight,
                       maxWidth >= kInfinity * 0.5f ? kUnboundedWidthKey
                                                    : std::max(0, static_cast<int>(std::lround(maxWidth))),
                       dpiBucket_,
                       wrap,
                       ellipsis,
                       font.tabularNums,
                       font.italic };
        const auto hit = layoutIndex_.find(key);
        if (hit != layoutIndex_.end()) {
            layouts_.splice(layouts_.begin(), layouts_, hit->second);
            return hit->second->layout.get();
        }

        auto item = buildLayout(text, font, key.maxWidth, wrap, ellipsis);
        if (!item) return nullptr;
        const size_t addBytes = (key.text.size() + key.family.size()) * sizeof(wchar_t);
        while (!layouts_.empty() &&
               (layouts_.size() >= kLayoutCacheLimit || layoutTextBytes_ + addBytes > kLayoutCacheTextBytesLimit)) {
            const size_t backBytes = (layouts_.back().key.text.size() + layouts_.back().key.family.size()) * sizeof(wchar_t);
            layoutTextBytes_ = layoutTextBytes_ > backBytes ? (layoutTextBytes_ - backBytes) : 0u;
            layoutIndex_.erase(layouts_.back().key);
            layouts_.pop_back();
        }
        layoutTextBytes_ += addBytes;
        layouts_.push_front(LayoutEntry{ std::move(key), std::move(item) });
        layoutIndex_[layouts_.front().key] = layouts_.begin();
        return layouts_.front().layout.get();
    }

private:
    std::unique_ptr<TextLayoutPango> buildLayout(const std::wstring& text, const FontSpec& font, int maxWidthKey,
                                                 bool wrap, bool ellipsis) {
        PangoLayout* pl = pango_layout_new(context_);
        if (!pl) return nullptr;

        PangoFontDescription* desc = pango_font_description_new();
        const std::string familyUtf8 = mapFontFamily(font.family);
        pango_font_description_set_family(desc, familyUtf8.c_str());
        const float fontSize = font.size > 0.f ? font.size : 14.f;
        // 绝对 DIP 像素字号：配合 96 DPI context 与 CanvasCairo 的 scale，避免双重缩放
        pango_font_description_set_absolute_size(desc, static_cast<double>(fontSize) * PANGO_SCALE);
        const int clampedWeight = font.weight > 0 ? std::clamp(font.weight, 100, 1000) : 400;
        pango_font_description_set_weight(desc, static_cast<PangoWeight>(clampedWeight));
        pango_font_description_set_style(desc, font.italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
        pango_layout_set_font_description(pl, desc);
        pango_font_description_free(desc);

        std::string utf8;
        std::vector<uint32_t> charToByte;
        encodeWithOffsets(text, utf8, charToByte);
        pango_layout_set_text(pl, utf8.c_str(), static_cast<int>(utf8.size()));

        if (maxWidthKey == kUnboundedWidthKey) {
            pango_layout_set_width(pl, -1);
            pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_NONE);
        } else if (wrap) {
            pango_layout_set_width(pl, maxWidthKey * PANGO_SCALE);
            pango_layout_set_wrap(pl, PANGO_WRAP_WORD_CHAR);
            pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_NONE);
        } else {
            pango_layout_set_width(pl, ellipsis ? maxWidthKey * PANGO_SCALE : -1);
            pango_layout_set_ellipsize(pl, ellipsis ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_NONE);
            if (ellipsis) pango_layout_set_height(pl, 0);  // 单行省略
        }

        PangoAttrList* attrs = nullptr;
        auto ensureAttrs = [&]() -> PangoAttrList* {
            if (!attrs) attrs = pango_attr_list_new();
            return attrs;
        };
        if (font.letterSpacing != 0.f) {
            pango_attr_list_insert(
                ensureAttrs(),
                pango_attr_letter_spacing_new(static_cast<int>(std::lround(font.letterSpacing * PANGO_SCALE))));
        }
        if (font.tabularNums) {
            pango_attr_list_insert(ensureAttrs(), pango_attr_font_features_new("tnum=1"));
        }

        // 先测自然行高与首行基线（用于固定行高对齐与老版 Pango < 1.50 兼容）
        if (attrs) pango_layout_set_attributes(pl, attrs);
        PangoRectangle logical{};
        pango_layout_get_extents(pl, nullptr, &logical);
        const int lineCount = std::max(1, pango_layout_get_line_count(pl));
        float firstBaseline = static_cast<float>(pango_layout_get_baseline(pl)) / static_cast<float>(PANGO_SCALE);
        float naturalLineH =
            lineCount > 0 ? (static_cast<float>(logical.height) / static_cast<float>(PANGO_SCALE) / lineCount)
                          : fontSize;
        if (naturalLineH <= 0.f) naturalLineH = fontSize;

        float width = static_cast<float>(logical.width) / static_cast<float>(PANGO_SCALE);
        float height = static_cast<float>(logical.height) / static_cast<float>(PANGO_SCALE);
        float baseline = firstBaseline;
        float topOffset = 0.f;

        if (font.lineHeight > 0.f) {
            const float naturalBaseline = firstBaseline;
            const float targetBaseline =
                std::clamp(naturalBaseline + (font.lineHeight - naturalLineH) * 0.5f, 0.f, font.lineHeight);
#if PANGO_VERSION_CHECK(1, 50, 0)
            pango_attr_list_insert(
                ensureAttrs(),
                pango_attr_line_height_new_absolute(static_cast<int>(std::lround(font.lineHeight * PANGO_SCALE))));
            pango_layout_set_attributes(pl, attrs);
            pango_layout_get_extents(pl, nullptr, &logical);
            firstBaseline = static_cast<float>(pango_layout_get_baseline(pl)) / static_cast<float>(PANGO_SCALE);
            const int updatedLines = std::max(1, pango_layout_get_line_count(pl));
            width = static_cast<float>(logical.width) / static_cast<float>(PANGO_SCALE);
            height = static_cast<float>(updatedLines) * font.lineHeight;
            baseline = targetBaseline;
            topOffset = baseline - firstBaseline;
#else
            const int spacingPango =
                static_cast<int>(std::lround((font.lineHeight - naturalLineH) * static_cast<float>(PANGO_SCALE)));
            pango_layout_set_spacing(pl, spacingPango);
            pango_layout_get_extents(pl, nullptr, &logical);
            width = static_cast<float>(logical.width) / static_cast<float>(PANGO_SCALE);
            height = static_cast<float>(lineCount) * font.lineHeight;
            baseline = targetBaseline;
            topOffset = baseline - firstBaseline;
#endif
        }
        if (attrs) pango_attr_list_unref(attrs);

        if (text.empty()) {
            width = 0.f;
            if (font.lineHeight > 0.f) height = font.lineHeight;
        }

        const int finalLines = std::max(1, pango_layout_get_line_count(pl));
        return std::make_unique<TextLayoutPango>(pl, std::move(utf8), std::move(charToByte), width, height,
                                                 baseline, topOffset, finalLines, static_cast<int>(text.size()));
    }

public:

    TextMetrics measure(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) override {
        const TextLayout* l = layout(text, font, maxWidth, wrap, false);
        if (!l) return TextMetrics{};
        return TextMetrics{ l->width(), l->height(), l->baseline(), l->lineCount() };
    }

    int hitTest(const TextLayout& layout, Point p) override {
        const TextLayoutPango& tl = asLayoutPango(layout);
        const int x = static_cast<int>(std::lround(p.x * static_cast<float>(PANGO_SCALE)));
        const int y = static_cast<int>(std::lround((p.y - tl.topOffset()) * static_cast<float>(PANGO_SCALE)));
        int byteIdx = 0;
        int trailing = 0;
        pango_layout_xy_to_index(tl.native(), x, y, &byteIdx, &trailing);
        const int base = byteToCharIndex(tl.charToByte(), byteIdx);
        return clampIndex(base + trailing, tl.textLength());
    }

    Rect caretRect(const TextLayout& layout, int index) override {
        const TextLayoutPango& tl = asLayoutPango(layout);
        const int clamped = clampIndex(index, tl.textLength());
        const int byteIdx = static_cast<int>(tl.charToByte()[static_cast<size_t>(clamped)]);
        PangoRectangle strong{};
        pango_layout_get_cursor_pos(tl.native(), byteIdx, &strong, nullptr);
        const float inv = 1.f / static_cast<float>(PANGO_SCALE);
        return Rect{ static_cast<float>(strong.x) * inv, static_cast<float>(strong.y) * inv + tl.topOffset(), 1.f,
                     std::max(1.f, static_cast<float>(strong.height) * inv) };
    }

    std::vector<Rect> selectionRects(const TextLayout& layout, int from, int to) override {
        const TextLayoutPango& tl = asLayoutPango(layout);
        const int start = clampIndex(std::min(from, to), tl.textLength());
        const int end = clampIndex(std::max(from, to), tl.textLength());
        std::vector<Rect> rects;
        if (end <= start) return rects;

        const int byteFrom = static_cast<int>(tl.charToByte()[static_cast<size_t>(start)]);
        const int byteTo = static_cast<int>(tl.charToByte()[static_cast<size_t>(end)]);
        const float inv = 1.f / static_cast<float>(PANGO_SCALE);

        PangoLayoutIter* iter = pango_layout_get_iter(tl.native());
        if (!iter) return rects;
        do {
            PangoLayoutLine* line = pango_layout_iter_get_line_readonly(iter);
            if (!line) continue;
            const int lineStart = line->start_index;
            const int lineEnd = line->start_index + line->length;
            const int segStart = std::max(byteFrom, lineStart);
            const int segEnd = std::min(byteTo, lineEnd);
            const bool emptyLineSelected = (line->length == 0 && byteFrom <= lineEnd && byteTo > lineEnd);
            if (segStart >= segEnd && !emptyLineSelected) continue;

            PangoRectangle lineLogical{};
            pango_layout_iter_get_line_extents(iter, nullptr, &lineLogical);
            const float y = static_cast<float>(lineLogical.y) * inv + tl.topOffset();
            const float h = std::max(1.f, static_cast<float>(lineLogical.height) * inv);

            if (emptyLineSelected) {
                const float x0 = static_cast<float>(lineLogical.x) * inv;
                rects.push_back(Rect{ x0, y, std::max(4.f, h * 0.25f), h });
                continue;
            }

            int* ranges = nullptr;
            int nRanges = 0;
            pango_layout_line_get_x_ranges(line, segStart, segEnd, &ranges, &nRanges);
            for (int i = 0; i < nRanges; ++i) {
                const float x0 = static_cast<float>(ranges[i * 2]) * inv;
                const float x1 = static_cast<float>(ranges[i * 2 + 1]) * inv;
                if (x1 > x0) rects.push_back(Rect{ x0, y, x1 - x0, h });
            }
            if (ranges) g_free(ranges);
        } while (pango_layout_iter_next_line(iter));
        pango_layout_iter_free(iter);
        return rects;
    }

    void clearCache() override {
        layouts_.clear();
        layoutIndex_.clear();
        layoutTextBytes_ = 0;
        bumpCacheEpoch();
    }

    void trimCache(size_t maxEntries, size_t maxTextBytes) override {
        while (!layouts_.empty() && (layouts_.size() > maxEntries || layoutTextBytes_ > maxTextBytes)) {
            const size_t backBytes = (layouts_.back().key.text.size() + layouts_.back().key.family.size()) * sizeof(wchar_t);
            layoutTextBytes_ = layoutTextBytes_ > backBytes ? (layoutTextBytes_ - backBytes) : 0u;
            layoutIndex_.erase(layouts_.back().key);
            layouts_.pop_back();
        }
    }

    void setDpi(float dpi) {
        const float next = dpi > 0.f ? dpi : 96.f;
        if (std::fabs(next - dpi_) < 0.25f) return;
        dpi_ = next;
        dpiBucket_ = static_cast<int>(std::lround(dpi_ / 8.f));
        clearCache();
    }

    void setGrayscaleText(bool grayscale) {
        if (grayscale_ == grayscale) return;
        grayscale_ = grayscale;
        applyFontOptions();
        clearCache();
    }

private:
    void applyFontOptions() {
        cairo_font_options_t* opts = cairo_font_options_create();
        cairo_font_options_set_antialias(opts, grayscale_ ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_SUBPIXEL);
        if (!grayscale_) cairo_font_options_set_subpixel_order(opts, CAIRO_SUBPIXEL_ORDER_RGB);
        cairo_font_options_set_hint_style(opts, CAIRO_HINT_STYLE_SLIGHT);
        cairo_font_options_set_hint_metrics(opts, CAIRO_HINT_METRICS_ON);
        pango_cairo_context_set_font_options(context_, opts);
        cairo_font_options_destroy(opts);
    }

    cairo_surface_t* scratchSurface_ = nullptr;
    cairo_t* scratchCr_ = nullptr;
    PangoContext* context_ = nullptr;
    float dpi_ = 96.f;
    int dpiBucket_ = 12;
    bool grayscale_ = false;
    uint32_t syncedFontGen_ = 0u;
    std::list<LayoutEntry> layouts_;
    std::unordered_map<LayoutKey, std::list<LayoutEntry>::iterator, LayoutKeyHash> layoutIndex_;
    size_t layoutTextBytes_ = 0;
};

TextShaper* createTextShaperPango(float dpi) { return new TextShaperPango(dpi); }
void setShaperPangoDpi(TextShaper* shaper, float dpi) { static_cast<TextShaperPango*>(shaper)->setDpi(dpi); }
void setShaperPangoGrayscale(TextShaper* shaper, bool grayscale) {
    static_cast<TextShaperPango*>(shaper)->setGrayscaleText(grayscale);
}

}  // namespace el::detail
