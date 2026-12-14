// Linux Vulkan 文本整形器：复用 Pango + HarfBuzz 排版、命中与选区，光栅化字形进入 Vulkan 双图集。
#include "el/core/log.h"
#include "el/gfx/font_registry.h"
#include "fc_mem_fonts.h"
#include "glyph_atlas_vk.h"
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

namespace el::vk {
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

std::string mapFontFamily(const wchar_t* family) {
    if (family && *family && el::isRegisteredMemoryFontFamily(family)) {
        return el::detail::wideToUtf8(family);
    }
    const std::string raw = (family && *family) ? el::detail::wideToUtf8(family) : std::string();
    if (raw.empty() || raw == "Microsoft YaHei UI" || raw == "Microsoft YaHei" || raw == "Segoe UI") {
        return "Noto Sans CJK SC, WenQuanYi Micro Hei, Source Han Sans SC, DejaVu Sans, sans-serif";
    }
    if (raw == "Cascadia Mono" || raw == "Cascadia Code" || raw == "Consolas") {
        return "JetBrains Mono, Noto Sans Mono, DejaVu Sans Mono, monospace";
    }
    return raw + ", Noto Sans CJK SC, sans-serif";
}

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
    return std::min(idx, static_cast<int>(charToByte.size()) - 1);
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

class TextLayoutVkLinux final : public TextLayout {
public:
    TextLayoutVkLinux(PangoLayout* layout, float w, float h, float baseline, int lines, float topOff,
                      int textLength, std::vector<uint32_t> charToByte)
        : layout_(layout), w_(w), h_(h), baseline_(baseline), lineCount_(lines), topOffset_(topOff),
          textLength_(textLength), charToByte_(std::move(charToByte)) {}
    ~TextLayoutVkLinux() override {
        if (layout_) g_object_unref(layout_);
    }

    PangoLayout* native() const { return layout_; }
    float topOffset() const { return topOffset_; }
    int textLength() const { return textLength_; }
    const std::vector<uint32_t>& charToByte() const { return charToByte_; }
    float width() const override { return w_; }
    float height() const override { return h_; }
    float baseline() const override { return baseline_; }
    int lineCount() const override { return lineCount_; }

private:
    PangoLayout* layout_ = nullptr;
    float w_ = 0.f, h_ = 0.f, baseline_ = 0.f;
    int lineCount_ = 0;
    float topOffset_ = 0.f;
    int textLength_ = 0;
    std::vector<uint32_t> charToByte_;
};

struct LayoutEntry {
    LayoutKey key;
    std::unique_ptr<TextLayoutVkLinux> layout;
};

}  // namespace

class TextShaperVkLinux final : public TextShaper {
public:
    TextShaperVkLinux(float dpi, GlyphAtlasVk* atlas)
        : atlas_(atlas), dpi_(dpi > 0.f ? dpi : 96.f), dpiBucket_(static_cast<int>(std::lround(dpi_ / 8.f))) {
        scratchSurface_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        scratchCr_ = cairo_create(scratchSurface_);
        context_ = pango_cairo_create_context(scratchCr_);
        pango_cairo_context_set_resolution(context_, 96.0);
        cairo_font_options_t* opt = cairo_font_options_create();
        cairo_font_options_set_antialias(opt, CAIRO_ANTIALIAS_GRAY);
        pango_cairo_context_set_font_options(context_, opt);
        cairo_font_options_destroy(opt);
    }

    ~TextShaperVkLinux() override {
        clearCache();
        for (PangoFont* f : keptFonts_) g_object_unref(f);
        if (context_) g_object_unref(context_);
        if (scratchCr_) cairo_destroy(scratchCr_);
        if (scratchSurface_) cairo_surface_destroy(scratchSurface_);
    }

    const TextLayout* layout(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap,
                             bool ellipsis) override;
    std::unique_ptr<TextLayout> createLayout(const std::wstring& text, const FontSpec& font, float maxWidth,
                                             bool wrap, bool ellipsis) override;
    TextMetrics measure(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) override;
    int hitTest(const TextLayout& layout, Point p) override;
    Rect caretRect(const TextLayout& layout, int index) override;
    std::vector<Rect> selectionRects(const TextLayout& layout, int from, int to) override;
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
        dpi_ = dpi > 0.f ? dpi : 96.f;
        dpiBucket_ = static_cast<int>(std::lround(dpi_ / 8.f));
        clearCache();
    }

    GlyphAtlasVk* atlas() const { return atlas_; }
    uint64_t fontIdFor(PangoFont* font) {
        if (!font) return 0;
        const auto it = fontIds_.find(font);
        if (it != fontIds_.end()) return it->second;
        g_object_ref(font);
        keptFonts_.push_back(font);
        const uint64_t id = nextFontId_++;
        fontIds_[font] = id;
        return id;
    }

private:
    std::unique_ptr<TextLayoutVkLinux> buildLayout(const std::wstring& text, const FontSpec& font, int maxWidthKey,
                                                   bool wrap, bool ellipsis);
    cairo_surface_t* scratchSurface_ = nullptr;
    cairo_t* scratchCr_ = nullptr;
    PangoContext* context_ = nullptr;
    GlyphAtlasVk* atlas_ = nullptr;
    float dpi_ = 96.f;
    int dpiBucket_ = 12;
    uint32_t syncedFontGen_ = 0u;
    std::list<LayoutEntry> layouts_;
    std::unordered_map<LayoutKey, std::list<LayoutEntry>::iterator, LayoutKeyHash> layoutIndex_;
    size_t layoutTextBytes_ = 0;
    std::vector<PangoFont*> keptFonts_;
    std::unordered_map<PangoFont*, uint64_t> fontIds_;
    uint64_t nextFontId_ = 1;
};

std::unique_ptr<TextLayoutVkLinux> TextShaperVkLinux::buildLayout(const std::wstring& text, const FontSpec& font,
                                                                  int maxWidthKey, bool wrap, bool ellipsis) {
    PangoLayout* pl = pango_layout_new(context_);
    if (!pl) return nullptr;

    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, mapFontFamily(font.family).c_str());
    const float fontSize = font.size > 0.f ? font.size : 14.f;
    pango_font_description_set_absolute_size(desc, static_cast<double>(fontSize) * PANGO_SCALE);
    pango_font_description_set_weight(desc, static_cast<PangoWeight>(font.weight > 0 ? std::clamp(font.weight, 100, 1000) : 400));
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
        if (ellipsis) pango_layout_set_height(pl, 0);
    }

    PangoAttrList* attrs = nullptr;
    auto ensureAttrs = [&]() { return attrs ? attrs : (attrs = pango_attr_list_new()); };
    if (font.letterSpacing != 0.f) {
        pango_attr_list_insert(ensureAttrs(),
                               pango_attr_letter_spacing_new(static_cast<int>(std::lround(font.letterSpacing * PANGO_SCALE))));
    }
    if (font.tabularNums) pango_attr_list_insert(ensureAttrs(), pango_attr_font_features_new("tnum=1"));
    if (attrs) pango_layout_set_attributes(pl, attrs);

    PangoRectangle logical{};
    pango_layout_get_extents(pl, nullptr, &logical);
    const int lineCount = std::max(1, pango_layout_get_line_count(pl));
    float width = static_cast<float>(logical.width) / static_cast<float>(PANGO_SCALE);
    float height = static_cast<float>(logical.height) / static_cast<float>(PANGO_SCALE);
    float baseline = static_cast<float>(pango_layout_get_baseline(pl)) / static_cast<float>(PANGO_SCALE);
    float topOffset = 0.f;
    if (font.lineHeight > 0.f) {
        const float natLine = lineCount > 0 ? height / lineCount : fontSize;
        if (natLine > 0.f && lineCount == 1) {
            topOffset = (font.lineHeight - natLine) * 0.5f;
            height = font.lineHeight;
            baseline += topOffset;
        }
    }
    if (attrs) pango_attr_list_unref(attrs);

    return std::make_unique<TextLayoutVkLinux>(pl, width, height, baseline, lineCount, topOffset,
                                               static_cast<int>(text.size()), std::move(charToByte));
}

std::unique_ptr<TextLayout> TextShaperVkLinux::createLayout(const std::wstring& text, const FontSpec& font,
                                                            float maxWidth, bool wrap, bool ellipsis) {
    if (el::detail::syncFcMemoryFonts(syncedFontGen_)) {
        clearCache();
    }
    const int maxWidthKey = maxWidth >= kInfinity * 0.5f ? kUnboundedWidthKey
                                                         : std::max(0, static_cast<int>(std::lround(maxWidth)));
    return buildLayout(text, font, maxWidthKey, wrap, ellipsis);
}

const TextLayout* TextShaperVkLinux::layout(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap,
                                            bool ellipsis) {
    if (el::detail::syncFcMemoryFonts(syncedFontGen_)) {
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

TextMetrics TextShaperVkLinux::measure(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) {
    const TextLayout* l = layout(text, font, maxWidth, wrap, false);
    return l ? TextMetrics{ l->width(), l->height(), l->baseline(), l->lineCount() } : TextMetrics{};
}

int TextShaperVkLinux::hitTest(const TextLayout& layout, Point p) {
    const auto& tl = static_cast<const TextLayoutVkLinux&>(layout);
    int byteIdx = 0, trailing = 0;
    pango_layout_xy_to_index(tl.native(), static_cast<int>(std::lround(p.x * PANGO_SCALE)),
                             static_cast<int>(std::lround((p.y - tl.topOffset()) * PANGO_SCALE)), &byteIdx, &trailing);
    const int base = byteToCharIndex(tl.charToByte(), byteIdx);
    return clampIndex(base + (trailing > 0 ? 1 : 0), tl.textLength());
}

Rect TextShaperVkLinux::caretRect(const TextLayout& layout, int index) {
    const auto& tl = static_cast<const TextLayoutVkLinux&>(layout);
    const int ci = clampIndex(index, tl.textLength());
    const int b = ci < static_cast<int>(tl.charToByte().size()) ? static_cast<int>(tl.charToByte()[ci]) : 0;
    PangoRectangle strong{};
    pango_layout_get_cursor_pos(tl.native(), b, &strong, nullptr);
    return Rect{ static_cast<float>(strong.x) / PANGO_SCALE,
                 static_cast<float>(strong.y) / PANGO_SCALE + tl.topOffset(), 1.f,
                 static_cast<float>(strong.height) / PANGO_SCALE };
}

std::vector<Rect> TextShaperVkLinux::selectionRects(const TextLayout& layout, int from, int to) {
    const auto& tl = static_cast<const TextLayoutVkLinux&>(layout);
    const int start = clampIndex(std::min(from, to), tl.textLength());
    const int end = clampIndex(std::max(from, to), tl.textLength());
    std::vector<Rect> rects;
    if (end <= start) return rects;
    const int b0 = static_cast<int>(tl.charToByte()[start]);
    const int b1 = static_cast<int>(tl.charToByte()[end]);
    PangoLayoutIter* it = pango_layout_get_iter(tl.native());
    do {
        PangoLayoutLine* line = pango_layout_iter_get_line_readonly(it);
        const int ls = line->start_index;
        const int le = ls + line->length;
        const int s0 = std::max(b0, ls);
        const int s1 = std::min(b1, le);
        if (s1 <= s0) continue;
        PangoRectangle lrect{};
        pango_layout_iter_get_line_extents(it, nullptr, &lrect);
        int* ranges = nullptr;
        int nRanges = 0;
        pango_layout_line_get_x_ranges(line, s0, s1, &ranges, &nRanges);
        for (int i = 0; i < nRanges; ++i) {
            const float x0 = static_cast<float>(ranges[i * 2]) / PANGO_SCALE;
            const float x1 = static_cast<float>(ranges[i * 2 + 1]) / PANGO_SCALE;
            rects.push_back(Rect{ x0, static_cast<float>(lrect.y) / PANGO_SCALE + tl.topOffset(), std::max(0.f, x1 - x0),
                                  static_cast<float>(lrect.height) / PANGO_SCALE });
        }
        g_free(ranges);
    } while (pango_layout_iter_next_line(it));
    pango_layout_iter_free(it);
    return rects;
}

TextShaper* createTextShaperVk(float dpi, GlyphAtlasVk* atlas) { return new TextShaperVkLinux(dpi, atlas); }
void setShaperVkDpi(TextShaper* shaper, float dpi) { static_cast<TextShaperVkLinux*>(shaper)->setDpi(dpi); }
void setShaperVkGrayscale(TextShaper*, bool) {}

void collectTextDraws(TextShaper* shaper, const TextLayout& layout, Point originDip, Color color,
                      bool /*allowClearType*/, float dpiScale, std::vector<GlyphDrawCmd>& outDraws) {
    outDraws.clear();
    if (!shaper || color.a() == 0) return;
    auto* pshaper = static_cast<TextShaperVkLinux*>(shaper);
    const auto& tl = static_cast<const TextLayoutVkLinux&>(layout);
    if (!tl.native()) return;

    PangoLayoutIter* it = pango_layout_get_iter(tl.native());
    do {
        PangoLayoutRun* run = pango_layout_iter_get_run_readonly(it);
        if (!run || !run->item || !run->item->analysis.font || !run->glyphs) continue;
        PangoFont* font = run->item->analysis.font;
        const uint64_t fontId = pshaper->fontIdFor(font);
        PangoRectangle lrect{};
        pango_layout_iter_get_run_extents(it, nullptr, &lrect);
        const int baselinePango = pango_layout_iter_get_baseline(it);
        float penX = originDip.x + static_cast<float>(lrect.x) / PANGO_SCALE;
        const float baseY = originDip.y + tl.topOffset() + static_cast<float>(baselinePango) / PANGO_SCALE;

        for (int i = 0; i < run->glyphs->num_glyphs; ++i) {
            const PangoGlyphInfo& gi = run->glyphs->glyphs[i];
            const float gx = penX + static_cast<float>(gi.geometry.x_offset) / PANGO_SCALE;
            const float gy = baseY + static_cast<float>(gi.geometry.y_offset) / PANGO_SCALE;
            penX += static_cast<float>(gi.geometry.width) / PANGO_SCALE;
            if (gi.glyph == PANGO_GLYPH_EMPTY || (gi.glyph & PANGO_GLYPH_UNKNOWN_FLAG)) continue;

            const int32_t sizeQ = static_cast<int32_t>(std::lround(dpiScale * 16.f));
            const GlyphKey ckey{ fontId, gi.glyph, sizeQ, static_cast<uint8_t>(GlyphFormat::ColorRgba) };
            const GlyphKey mkey{ fontId, gi.glyph, sizeQ, static_cast<uint8_t>(GlyphFormat::MaskR8) };
            const GlyphEntry* entry = pshaper->atlas()->find(ckey);
            if (!entry) entry = pshaper->atlas()->find(mkey);
            if (!entry) {
                PangoRectangle ink{};
                pango_font_get_glyph_extents(font, gi.glyph, &ink, nullptr);
                const int pxL = static_cast<int>(std::floor(static_cast<double>(ink.x) / PANGO_SCALE * dpiScale)) - 1;
                const int pxT = static_cast<int>(std::floor(static_cast<double>(ink.y) / PANGO_SCALE * dpiScale)) - 1;
                const int pxR = static_cast<int>(std::ceil(static_cast<double>(ink.x + ink.width) / PANGO_SCALE * dpiScale)) + 1;
                const int pxB = static_cast<int>(std::ceil(static_cast<double>(ink.y + ink.height) / PANGO_SCALE * dpiScale)) + 1;
                const int w = std::max(0, pxR - pxL);
                const int h = std::max(0, pxB - pxT);
                if (w <= 0 || h <= 0) {
                    entry = pshaper->atlas()->insert(mkey, 0, 0, 0.f, 0.f, nullptr);
                } else {
                    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
                    cairo_t* cr = cairo_create(surf);
                    cairo_scale(cr, dpiScale, dpiScale);
                    cairo_translate(cr, -static_cast<double>(pxL) / dpiScale, -static_cast<double>(pxT) / dpiScale);
                    PangoGlyphString single{};
                    PangoGlyphInfo oneGi = gi;
                    oneGi.geometry.x_offset = 0;
                    oneGi.geometry.y_offset = 0;
                    single.num_glyphs = 1;
                    single.glyphs = &oneGi;
                    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
                    cairo_move_to(cr, 0.0, 0.0);
                    pango_cairo_show_glyph_string(cr, font, &single);
                    cairo_destroy(cr);
                    cairo_surface_flush(surf);

                    const uint8_t* raw = cairo_image_surface_get_data(surf);
                    const int stride = cairo_image_surface_get_stride(surf);
                    bool colored = false;
                    for (int y = 0; y < h && !colored; ++y) {
                        const uint8_t* row = raw + static_cast<size_t>(y) * static_cast<size_t>(stride);
                        for (int x = 0; x < w; ++x) {
                            const uint8_t b = row[x * 4 + 0], g = row[x * 4 + 1], r = row[x * 4 + 2], a = row[x * 4 + 3];
                            if (b != a || g != a || r != a) { colored = true; break; }
                        }
                    }
                    if (colored) {
                        std::vector<uint8_t> bgra(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                        for (int y = 0; y < h; ++y) {
                            std::memcpy(bgra.data() + static_cast<size_t>(y) * w * 4u,
                                        raw + static_cast<size_t>(y) * stride, static_cast<size_t>(w) * 4u);
                        }
                        entry = pshaper->atlas()->insert(ckey, w, h, static_cast<float>(pxL), static_cast<float>(pxT), bgra.data());
                    } else {
                        std::vector<uint8_t> r8(static_cast<size_t>(w) * static_cast<size_t>(h));
                        for (int y = 0; y < h; ++y) {
                            const uint8_t* row = raw + static_cast<size_t>(y) * static_cast<size_t>(stride);
                            for (int x = 0; x < w; ++x) r8[static_cast<size_t>(y) * w + x] = row[x * 4 + 3];
                        }
                        entry = pshaper->atlas()->insert(mkey, w, h, static_cast<float>(pxL), static_cast<float>(pxT), r8.data());
                    }
                    cairo_surface_destroy(surf);
                }
            }
            if (!entry || !entry->tex || entry->widthPx <= 0.f || entry->heightPx <= 0.f) continue;
            const float snapX = std::round(gx * dpiScale);
            const float snapY = std::round(gy * dpiScale);
            GlyphDrawCmd cmd;
            cmd.tex = entry->tex;
            cmd.dstDip = Rect{ (snapX + entry->offX) / dpiScale, (snapY + entry->offY) / dpiScale,
                               entry->widthPx / dpiScale, entry->heightPx / dpiScale };
            cmd.uv = entry->uv;
            cmd.color = entry->format == static_cast<uint8_t>(GlyphFormat::ColorRgba) ? Color(0xFFFFFFFFu) : color;
            cmd.isColor = (entry->format == static_cast<uint8_t>(GlyphFormat::ColorRgba));
            cmd.isClearType = false;
            outDraws.push_back(cmd);
        }
    } while (pango_layout_iter_next_run(it));
    pango_layout_iter_free(it);
}

}  // namespace el::vk
