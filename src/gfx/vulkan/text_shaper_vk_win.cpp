// Windows Vulkan 文本整形器：复用 DirectWrite 排版/光标/命中，将灰度、ClearType 与彩色 Emoji 字形光栅化入 Vulkan 双图集。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dwrite.h>
#include <dwrite_1.h>
#include <dwrite_2.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "dwrite_mem_fonts.h"
#include "el/core/log.h"
#include "el/gfx/font_registry.h"
#include "glyph_atlas_vk.h"

#include <algorithm>
#include <climits>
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

using Microsoft::WRL::ComPtr;

constexpr size_t kLayoutCacheLimit = 1024;
constexpr size_t kLayoutCacheTextBytesLimit = 2ull * 1024ull * 1024ull;
constexpr size_t kFormatCacheLimit = 256;
constexpr float kUnboundedWidth = 1e6f;
constexpr float kUnboundedHeight = 1e6f;
constexpr int kUnboundedWidthKey = -1;

// 按 CSS 半行距模型计算等距行高基线：将额外行距均分到字形上下两侧，避免紧凑控件内文字贴底
float computeHalfLeadingBaseline(IDWriteFactory* factory, IDWriteFontCollection* customColl,
                                 const wchar_t* familyName, const FontSpec& font, float emSize) {
    float ascent = emSize * 0.96f;
    float descent = emSize * 0.24f;
    ComPtr<IDWriteFontCollection> sysColl;
    IDWriteFontCollection* coll = customColl;
    if (!coll && factory && SUCCEEDED(factory->GetSystemFontCollection(&sysColl))) {
        coll = sysColl.Get();
    }
    if (coll) {
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(coll->FindFamilyName(familyName, &idx, &exists)) && exists) {
            ComPtr<IDWriteFontFamily> family;
            if (SUCCEEDED(coll->GetFontFamily(idx, &family)) && family) {
                ComPtr<IDWriteFont> matched;
                const DWRITE_FONT_STYLE style =
                    font.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
                if (SUCCEEDED(family->GetFirstMatchingFont(static_cast<DWRITE_FONT_WEIGHT>(font.weight),
                                                           DWRITE_FONT_STRETCH_NORMAL, style, &matched)) &&
                    matched) {
                    DWRITE_FONT_METRICS fm{};
                    matched->GetMetrics(&fm);
                    if (fm.designUnitsPerEm > 0) {
                        const float scale = emSize / static_cast<float>(fm.designUnitsPerEm);
                        ascent = static_cast<float>(fm.ascent) * scale;
                        descent = static_cast<float>(fm.descent) * scale;
                    }
                }
            }
        }
    }
    return std::clamp((font.lineHeight + ascent - descent) * 0.5f, 0.f, font.lineHeight);
}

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

struct FormatKey {
    std::wstring family;
    float size = 0.f;
    float lineHeight = 0.f;
    int weight = 400;
    bool wrap = true;
    bool ellipsis = false;
    bool italic = false;
    bool operator==(const FormatKey& o) const {
        return family == o.family && size == o.size && lineHeight == o.lineHeight && weight == o.weight &&
               wrap == o.wrap && ellipsis == o.ellipsis && italic == o.italic;
    }
};

struct FormatKeyHash {
    size_t operator()(const FormatKey& k) const {
        size_t h = hashWide(k.family);
        h = combine(h, hashFloat(k.size));
        h = combine(h, hashFloat(k.lineHeight));
        h = combine(h, static_cast<size_t>(k.weight));
        h = combine(h, static_cast<size_t>(k.wrap ? 1 : 0));
        h = combine(h, static_cast<size_t>(k.ellipsis ? 1 : 0));
        return combine(h, static_cast<size_t>(k.italic ? 1 : 0));
    }
};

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

class TextLayoutVkWin final : public TextLayout {
public:
    TextLayoutVkWin(IDWriteTextLayout* layout, const DWRITE_TEXT_METRICS& metrics, float baseline, int textLength)
        : layout_(layout), metrics_(metrics), baseline_(baseline), textLength_(textLength) {}

    IDWriteTextLayout* native() const { return layout_.Get(); }
    int textLength() const { return textLength_; }
    float width() const override { return metrics_.widthIncludingTrailingWhitespace; }
    float height() const override { return metrics_.height; }
    float baseline() const override { return baseline_; }
    int lineCount() const override { return static_cast<int>(metrics_.lineCount); }

private:
    ComPtr<IDWriteTextLayout> layout_;
    DWRITE_TEXT_METRICS metrics_{};
    float baseline_ = 0.f;
    int textLength_ = 0;
};

struct LayoutEntry {
    LayoutKey key;
    std::unique_ptr<TextLayoutVkWin> layout;
};

size_t layoutEntryTextBytes(const LayoutKey& k) noexcept {
    return (k.text.size() + k.family.size()) * sizeof(wchar_t);
}

}  // namespace

class TextShaperVkWin final : public TextShaper {
public:
    TextShaperVkWin(float dpi, GlyphAtlasVk* atlas)
        : dpi_(dpi > 0.f ? dpi : 96.f), dpiBucket_(static_cast<int>(std::lround(dpi_ / 8.f))), atlas_(atlas) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
        EL_ASSERT(dwrite_ != nullptr);
        if (dwrite_) {
            dwrite_.As(&dwrite2_);
            if (SUCCEEDED(dwrite_->CreateTypography(&tabularTypography_)) && tabularTypography_) {
                tabularTypography_->AddFontFeature(
                    DWRITE_FONT_FEATURE{ DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1u });
            }
        }
    }

    ~TextShaperVkWin() override {
        clearCache();
        keptFaces_.clear();
        fontIds_.clear();
        memFonts_.reset();
    }

    const TextLayout* layout(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap,
                             bool ellipsis) override;
    std::unique_ptr<TextLayout> createLayout(const std::wstring& text, const FontSpec& font, float maxWidth,
                                             bool wrap, bool ellipsis) override;
    TextMetrics measure(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) override;
    int hitTest(const TextLayout& layout, Point p) override;
    Rect caretRect(const TextLayout& layout, int index) override;
    std::vector<Rect> selectionRects(const TextLayout& layout, int from, int to) override;
    void clearCache() override;
    void trimCache(size_t maxEntries, size_t maxTextBytes) override;

    void setDpi(float dpi) {
        dpi_ = dpi > 0.f ? dpi : 96.f;
        dpiBucket_ = static_cast<int>(std::lround(dpi_ / 8.f));
        clearCache();
    }

    IDWriteFactory* dwrite() const { return dwrite_.Get(); }
    IDWriteFactory2* dwrite2() const { return dwrite2_.Get(); }
    GlyphAtlasVk* atlas() const { return atlas_; }

    uint64_t fontIdFor(IDWriteFontFace* face) {
        if (!face) return 0;
        const auto it = fontIds_.find(face);
        if (it != fontIds_.end()) return it->second;
        keptFaces_.push_back(face);  // 持有 ComPtr 防止指针复用造成字形键 ABA 冲突
        const uint64_t id = nextFontId_++;
        fontIds_[face] = id;
        return id;
    }

private:
    IDWriteTextFormat* format(const FontSpec& font, bool wrap, bool ellipsis);
    std::unique_ptr<TextLayoutVkWin> buildLayout(const std::wstring& text, const FontSpec& font, int maxWidthKey,
                                                 bool wrap, bool ellipsis);

    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IDWriteFactory2> dwrite2_;
    ComPtr<IDWriteTypography> tabularTypography_;
    el::detail::DWriteMemoryFontSet memFonts_;
    GlyphAtlasVk* atlas_ = nullptr;
    float dpi_ = 96.f;
    int dpiBucket_ = 12;
    std::unordered_map<FormatKey, ComPtr<IDWriteTextFormat>, FormatKeyHash> formats_;
    std::list<LayoutEntry> layouts_;
    std::unordered_map<LayoutKey, std::list<LayoutEntry>::iterator, LayoutKeyHash> layoutIndex_;
    size_t layoutTextBytes_ = 0;
    std::vector<ComPtr<IDWriteFontFace>> keptFaces_;
    std::unordered_map<IDWriteFontFace*, uint64_t> fontIds_;
    uint64_t nextFontId_ = 1;
    el::detail::DWriteFontChainCache fontChainCache_;
};

IDWriteTextFormat* TextShaperVkWin::format(const FontSpec& font, bool wrap, bool ellipsis) {
    if (memFonts_.sync(dwrite_.Get())) {
        clearCache();
    }
    const wchar_t* familyName = (font.family && *font.family) ? font.family : L"Microsoft YaHei UI";
    FormatKey key{ std::wstring(familyName), font.size, font.lineHeight, font.weight, wrap, ellipsis, font.italic };
    const auto it = formats_.find(key);
    if (it != formats_.end()) return it->second.Get();
    if (formats_.size() >= kFormatCacheLimit) formats_.clear();

    const el::detail::DWriteResolvedFontChain& chain =
        fontChainCache_.resolve(dwrite_.Get(), memFonts_.collection(), familyName);
    const std::wstring& primaryFamily = chain.primaryFamily;
    IDWriteFontCollection* fontColl = chain.primaryCollection;
    IDWriteFontFallback* customFallback = chain.fallback.Get();

    const float emSize = font.size > 0.f ? font.size : 14.f;
    ComPtr<IDWriteTextFormat> created;
    const HRESULT hr = dwrite_->CreateTextFormat(
        primaryFamily.c_str(), fontColl, static_cast<DWRITE_FONT_WEIGHT>(font.weight),
        font.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, emSize, L"zh-cn", &created);
    if (FAILED(hr) || !created) return nullptr;
    if (customFallback) {
        ComPtr<IDWriteTextFormat1> fmt1;
        if (SUCCEEDED(created.As(&fmt1)) && fmt1) {
            fmt1->SetFontFallback(customFallback);
        }
    }
    created->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_EMERGENCY_BREAK : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (ellipsis) {
        DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        ComPtr<IDWriteInlineObject> sign;
        if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(created.Get(), &sign))) {
            created->SetTrimming(&trimming, sign.Get());
        }
    }
    if (font.lineHeight > 0.f) {
        const float baseline = computeHalfLeadingBaseline(dwrite_.Get(), fontColl, primaryFamily.c_str(), font, emSize);
        created->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, font.lineHeight, baseline);
    }
    IDWriteTextFormat* raw = created.Get();
    formats_.emplace(std::move(key), std::move(created));
    return raw;
}

std::unique_ptr<TextLayoutVkWin> TextShaperVkWin::buildLayout(const std::wstring& text, const FontSpec& font,
                                                              int maxWidthKey, bool wrap, bool ellipsis) {
    IDWriteTextFormat* fmt = format(font, wrap, ellipsis);
    if (!fmt) return nullptr;
    const float layoutWidth = maxWidthKey == kUnboundedWidthKey ? kUnboundedWidth : static_cast<float>(maxWidthKey);
    const UINT32 length = static_cast<UINT32>(text.size());
    ComPtr<IDWriteTextLayout> created;
    if (FAILED(dwrite_->CreateTextLayout(text.c_str(), length, fmt, layoutWidth, kUnboundedHeight, &created)) ||
        !created) {
        return nullptr;
    }
    if (font.letterSpacing != 0.f) {
        ComPtr<IDWriteTextLayout1> spacing;
        if (SUCCEEDED(created.As(&spacing))) {
            spacing->SetCharacterSpacing(0.f, font.letterSpacing, 0.f, DWRITE_TEXT_RANGE{ 0, length });
        }
    }
    if (font.tabularNums && tabularTypography_ && length > 0) {
        created->SetTypography(tabularTypography_.Get(), DWRITE_TEXT_RANGE{ 0, length });
    }

    DWRITE_TEXT_METRICS metrics{};
    created->GetMetrics(&metrics);
    float baseline = 0.f;
    UINT32 lineCount = 0;
    created->GetLineMetrics(nullptr, 0, &lineCount);
    if (lineCount > 0) {
        DWRITE_LINE_METRICS first{};
        UINT32 fetched = 0;
        created->GetLineMetrics(&first, 1, &fetched);
        baseline = first.baseline;
    }
    return std::make_unique<TextLayoutVkWin>(created.Get(), metrics, baseline, static_cast<int>(length));
}

std::unique_ptr<TextLayout> TextShaperVkWin::createLayout(const std::wstring& text, const FontSpec& font,
                                                          float maxWidth, bool wrap, bool ellipsis) {
    if (memFonts_.sync(dwrite_.Get())) {
        clearCache();
    }
    const int maxWidthKey = maxWidth >= kInfinity * 0.5f ? kUnboundedWidthKey
                                                         : std::max(0, static_cast<int>(std::lround(maxWidth)));
    return buildLayout(text, font, maxWidthKey, wrap, ellipsis);
}

const TextLayout* TextShaperVkWin::layout(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap,
                                          bool ellipsis) {
    if (memFonts_.sync(dwrite_.Get())) {
        clearCache();
    }
    const wchar_t* familyName = (font.family && *font.family) ? font.family : L"Microsoft YaHei UI";
    const int maxWidthKey = maxWidth >= kInfinity * 0.5f ? kUnboundedWidthKey
                                                         : std::max(0, static_cast<int>(std::lround(maxWidth)));
    LayoutKey key{ text,
                   std::wstring(familyName),
                   font.size,
                   font.lineHeight,
                   font.letterSpacing,
                   font.weight,
                   maxWidthKey,
                   dpiBucket_,
                   wrap,
                   ellipsis,
                   font.tabularNums,
                   font.italic };

    auto insertCache = [&](LayoutKey&& k, std::unique_ptr<TextLayoutVkWin> item) -> const TextLayoutVkWin* {
        const size_t addBytes = layoutEntryTextBytes(k);
        while (!layouts_.empty() &&
               (layouts_.size() >= kLayoutCacheLimit || layoutTextBytes_ + addBytes > kLayoutCacheTextBytesLimit)) {
            const size_t backBytes = layoutEntryTextBytes(layouts_.back().key);
            layoutTextBytes_ = layoutTextBytes_ > backBytes ? (layoutTextBytes_ - backBytes) : 0u;
            layoutIndex_.erase(layouts_.back().key);
            layouts_.pop_back();
        }
        layoutTextBytes_ += addBytes;
        layouts_.push_front(LayoutEntry{ std::move(k), std::move(item) });
        layoutIndex_[layouts_.front().key] = layouts_.begin();
        return layouts_.front().layout.get();
    };

    // 无换行符的受限单行/可折行文本：若无界单行自然宽度不超限，复用同一条无界布局，避免拖动缩放时逐像素重建
    const bool canReuseNatural =
        maxWidthKey != kUnboundedWidthKey && text.size() <= 256 &&
        text.find(L'\n') == std::wstring::npos && text.find(L'\r') == std::wstring::npos &&
        ((!wrap && ellipsis) || (wrap && !ellipsis));
    bool naturalChecked = false;
    if (canReuseNatural) {
        LayoutKey naturalKey = key;
        naturalKey.maxWidth = kUnboundedWidthKey;
        naturalKey.wrap = false;
        naturalKey.ellipsis = false;
        const auto naturalHit = layoutIndex_.find(naturalKey);
        if (naturalHit != layoutIndex_.end()) {
            naturalChecked = true;
            if (naturalHit->second->layout->width() <= maxWidth) {
                layouts_.splice(layouts_.begin(), layouts_, naturalHit->second);
                return naturalHit->second->layout.get();
            }
        }
    }

    const auto hit = layoutIndex_.find(key);
    if (hit != layoutIndex_.end()) {
        layouts_.splice(layouts_.begin(), layouts_, hit->second);
        return hit->second->layout.get();
    }

    if (canReuseNatural && !naturalChecked) {
        LayoutKey naturalKey = key;
        naturalKey.maxWidth = kUnboundedWidthKey;
        naturalKey.wrap = false;
        naturalKey.ellipsis = false;
        if (auto naturalItem = buildLayout(text, font, kUnboundedWidthKey, false, false)) {
            const TextLayoutVkWin* cached = insertCache(std::move(naturalKey), std::move(naturalItem));
            if (cached->width() <= maxWidth) return cached;
        }
    }

    auto item = buildLayout(text, font, key.maxWidth, wrap, ellipsis);
    if (!item) return nullptr;
    return insertCache(std::move(key), std::move(item));
}

TextMetrics TextShaperVkWin::measure(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) {
    const TextLayout* l = layout(text, font, maxWidth, wrap, false);
    if (!l) return TextMetrics{};
    return TextMetrics{ l->width(), l->height(), l->baseline(), l->lineCount() };
}

int TextShaperVkWin::hitTest(const TextLayout& layout, Point p) {
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    static_cast<const TextLayoutVkWin&>(layout).native()->HitTestPoint(p.x, p.y, &trailing, &inside, &metrics);
    return static_cast<int>(metrics.textPosition) + (trailing != FALSE ? static_cast<int>(metrics.length) : 0);
}

Rect TextShaperVkWin::caretRect(const TextLayout& layout, int index) {
    const auto& tl = static_cast<const TextLayoutVkWin&>(layout);
    FLOAT x = 0.f, y = 0.f;
    DWRITE_HIT_TEST_METRICS metrics{};
    tl.native()->HitTestTextPosition(static_cast<UINT32>(clampIndex(index, tl.textLength())), FALSE, &x, &y, &metrics);
    return Rect{ x, y, 1.f, metrics.height };
}

std::vector<Rect> TextShaperVkWin::selectionRects(const TextLayout& layout, int from, int to) {
    const auto& tl = static_cast<const TextLayoutVkWin&>(layout);
    const int start = clampIndex(std::min(from, to), tl.textLength());
    const int end = clampIndex(std::max(from, to), tl.textLength());
    std::vector<Rect> rects;
    if (end <= start) return rects;
    const UINT32 span = static_cast<UINT32>(end - start);
    UINT32 count = 0;
    tl.native()->HitTestTextRange(static_cast<UINT32>(start), span, 0.f, 0.f, nullptr, 0, &count);
    if (count == 0) return rects;
    std::vector<DWRITE_HIT_TEST_METRICS> raw(count);
    tl.native()->HitTestTextRange(static_cast<UINT32>(start), span, 0.f, 0.f, raw.data(), count, &count);
    rects.reserve(count);
    for (UINT32 i = 0; i < count; ++i) {
        rects.push_back(Rect{ raw[i].left, raw[i].top, raw[i].width, raw[i].height });
    }
    return rects;
}

void TextShaperVkWin::clearCache() {
    layouts_.clear();
    layoutIndex_.clear();
    layoutTextBytes_ = 0;
    formats_.clear();
    fontChainCache_.clear();
    bumpCacheEpoch();
}

void TextShaperVkWin::trimCache(size_t maxEntries, size_t maxTextBytes) {
    while (!layouts_.empty() && (layouts_.size() > maxEntries || layoutTextBytes_ > maxTextBytes)) {
        const size_t backBytes = layoutEntryTextBytes(layouts_.back().key);
        layoutTextBytes_ = layoutTextBytes_ > backBytes ? (layoutTextBytes_ - backBytes) : 0u;
        layoutIndex_.erase(layouts_.back().key);
        layouts_.pop_back();
    }
}

namespace {

// 将 DWrite TextLayout 的字符运行收集并按需光栅化至 Vulkan 字形双图集
class GlyphCollectorRenderer final : public IDWriteTextRenderer {
public:
    GlyphCollectorRenderer(TextShaperVkWin* shaper, Point originDip, Color color, bool allowClearType, float dpiScale,
                           std::vector<GlyphDrawCmd>& outDraws)
        : shaper_(shaper),
          origin_(originDip),
          color_(color),
          allowClearType_(allowClearType),
          dpiScale_(dpiScale),
          out_(outDraws) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** obj) override {
        if (!obj) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWritePixelSnapping) || iid == __uuidof(IDWriteTextRenderer)) {
            *obj = static_cast<IDWriteTextRenderer*>(this);
            return S_OK;
        }
        *obj = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* isDisabled) override {
        *isDisabled = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override {
        *transform = DWRITE_MATRIX{ 1.f, 0.f, 0.f, 1.f, 0.f, 0.f };
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixelsPerDip) override {
        *pixelsPerDip = dpiScale_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT baselineOriginX, FLOAT baselineOriginY,
                                           DWRITE_MEASURING_MODE measuringMode, const DWRITE_GLYPH_RUN* glyphRun,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION* glyphRunDesc, IUnknown*) override {
        if (!glyphRun || glyphRun->glyphCount == 0 || !glyphRun->fontFace) return S_OK;

        const uint64_t fontId = shaper_->fontIdFor(glyphRun->fontFace);
        const int32_t sizeQ = static_cast<int32_t>(std::lround(glyphRun->fontEmSize * dpiScale_ * 16.f));
        const GlyphFormat textFmt = allowClearType_ ? GlyphFormat::ClearTypeRgb : GlyphFormat::MaskR8;

        float penX = origin_.x + baselineOriginX;
        const float baseY = origin_.y + baselineOriginY;
        const int sign = (glyphRun->bidiLevel & 1) ? -1 : 1;

        for (UINT32 i = 0; i < glyphRun->glyphCount; ++i) {
            const float adv = glyphRun->glyphAdvances ? glyphRun->glyphAdvances[i] : 0.f;
            const FLOAT offX = glyphRun->glyphOffsets ? glyphRun->glyphOffsets[i].advanceOffset : 0.f;
            const FLOAT offY = glyphRun->glyphOffsets ? glyphRun->glyphOffsets[i].ascenderOffset : 0.f;
            const float gx = penX + offX * static_cast<float>(sign);
            const float gy = baseY - offY;
            penX += adv * static_cast<float>(sign);

            const uint16_t gid = glyphRun->glyphIndices[i];
            const GlyphEntry* entry = findOrRasterizeGlyph(fontId, gid, sizeQ, textFmt, measuringMode, glyphRun, i, glyphRunDesc);
            if (!entry || !entry->tex || entry->widthPx <= 0.f || entry->heightPx <= 0.f) continue;

            const float snapX = std::round(gx * dpiScale_);
            const float snapY = std::round(gy * dpiScale_);
            GlyphDrawCmd cmd;
            cmd.tex = entry->tex;
            cmd.dstDip = Rect{ (snapX + entry->offX) / dpiScale_, (snapY + entry->offY) / dpiScale_,
                               entry->widthPx / dpiScale_, entry->heightPx / dpiScale_ };
            cmd.uv = entry->uv;
            cmd.color = entry->format == static_cast<uint8_t>(GlyphFormat::ColorRgba) ? Color(0xFFFFFFFFu) : color_;
            cmd.isColor = (entry->format == static_cast<uint8_t>(GlyphFormat::ColorRgba));
            cmd.isClearType = (entry->format == static_cast<uint8_t>(GlyphFormat::ClearTypeRgb));
            out_.push_back(cmd);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override {
        return S_OK;
    }

private:
    static uint32_t packFgColor(Color c) {
        return (static_cast<uint32_t>(c.a()) << 24) | (static_cast<uint32_t>(c.r()) << 16) |
               (static_cast<uint32_t>(c.g()) << 8) | static_cast<uint32_t>(c.b());
    }

    const GlyphEntry* findOrRasterizeGlyph(uint64_t fontId, uint16_t gid, int32_t sizeQ, GlyphFormat textFmt,
                                           DWRITE_MEASURING_MODE measuringMode, const DWRITE_GLYPH_RUN* run,
                                           UINT32 /*idx*/, const DWRITE_GLYPH_RUN_DESCRIPTION* /*desc*/) {
        GlyphAtlasVk* atlas = shaper_->atlas();
        const GlyphKey colorKey{ fontId, gid, sizeQ, static_cast<uint8_t>(GlyphFormat::ColorRgba), 0u };
        if (const GlyphEntry* hit = atlas->find(colorKey)) return hit;
        const GlyphKey fgColorKey{ fontId, gid, sizeQ, static_cast<uint8_t>(GlyphFormat::ColorRgba), packFgColor(color_) };
        if (const GlyphEntry* hit = atlas->find(fgColorKey)) return hit;

        const GlyphKey textKey{ fontId, gid, sizeQ, static_cast<uint8_t>(textFmt), 0u };
        if (const GlyphEntry* hit = atlas->find(textKey)) return hit;

        const FLOAT zeroAdv = 0.f;
        const DWRITE_GLYPH_OFFSET zeroOff{ 0.f, 0.f };
        DWRITE_GLYPH_RUN single{};
        single.fontFace = run->fontFace;
        single.fontEmSize = run->fontEmSize;
        single.glyphCount = 1;
        single.glyphIndices = &gid;
        single.glyphAdvances = &zeroAdv;
        single.glyphOffsets = &zeroOff;
        single.isSideways = run->isSideways;
        single.bidiLevel = 0;

        // 先探测是否为彩色 Emoji 字形（COLR/CPAL 多色分层）
        if (IDWriteFactory2* dw2 = shaper_->dwrite2()) {
            ComPtr<IDWriteColorGlyphRunEnumerator> colorEnum;
            const HRESULT chr =
                dw2->TranslateColorGlyphRun(0.f, 0.f, &single, nullptr, measuringMode, nullptr, 0, &colorEnum);
            if (SUCCEEDED(chr) && colorEnum) {
                if (const GlyphEntry* ce = rasterizeColorEmoji(colorKey, colorEnum.Get(), measuringMode)) {
                    return ce;
                }
            }
        }

        // 普通单色字形：用 DWRITE_TEXTURE_CLEARTYPE_3x1 生成平滑覆盖率，必要时转亮度成 R8 灰度
        ComPtr<IDWriteGlyphRunAnalysis> analysis;
        const DWRITE_RENDERING_MODE renderMode = allowClearType_
                                                     ? DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL
                                                     : DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC;
        HRESULT hr = shaper_->dwrite()->CreateGlyphRunAnalysis(&single, dpiScale_, nullptr, renderMode, measuringMode,
                                                               0.f, 0.f, &analysis);
        if (FAILED(hr) || !analysis) return nullptr;

        RECT rc{};
        hr = analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &rc);
        if (FAILED(hr) || rc.right <= rc.left || rc.bottom <= rc.top) {
            return atlas->insert(textKey, 0, 0, 0.f, 0.f, nullptr);
        }
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        rgbScratch_.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
        hr = analysis->CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1, &rc, rgbScratch_.data(),
                                          static_cast<UINT32>(rgbScratch_.size()));
        if (FAILED(hr)) return nullptr;

        if (textFmt == GlyphFormat::ClearTypeRgb) {
            bgraScratch_.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
            for (int p = 0; p < w * h; ++p) {
                const uint8_t r = rgbScratch_[static_cast<size_t>(p) * 3u + 0u];
                const uint8_t g = rgbScratch_[static_cast<size_t>(p) * 3u + 1u];
                const uint8_t b = rgbScratch_[static_cast<size_t>(p) * 3u + 2u];
                bgraScratch_[static_cast<size_t>(p) * 4u + 0u] = b;
                bgraScratch_[static_cast<size_t>(p) * 4u + 1u] = g;
                bgraScratch_[static_cast<size_t>(p) * 4u + 2u] = r;
                bgraScratch_[static_cast<size_t>(p) * 4u + 3u] = std::max({ r, g, b });
            }
            return atlas->insert(textKey, w, h, static_cast<float>(rc.left), static_cast<float>(rc.top),
                                 bgraScratch_.data());
        }

        r8Scratch_.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
        for (int p = 0; p < w * h; ++p) {
            const uint32_t r = rgbScratch_[static_cast<size_t>(p) * 3u + 0u];
            const uint32_t g = rgbScratch_[static_cast<size_t>(p) * 3u + 1u];
            const uint32_t b = rgbScratch_[static_cast<size_t>(p) * 3u + 2u];
            r8Scratch_[static_cast<size_t>(p)] = static_cast<uint8_t>((r * 77u + g * 150u + b * 29u + 128u) >> 8);
        }
        return atlas->insert(textKey, w, h, static_cast<float>(rc.left), static_cast<float>(rc.top), r8Scratch_.data());
    }

    const GlyphEntry* rasterizeColorEmoji(const GlyphKey& key, IDWriteColorGlyphRunEnumerator* enumerator,
                                           DWRITE_MEASURING_MODE measuringMode) {
        struct LayerPixels {
            RECT rc{};
            float r = 1.f, g = 1.f, b = 1.f, a = 1.f;
            std::vector<uint8_t> alpha;
        };
        std::vector<LayerPixels> layers;
        RECT total{ INT_MAX, INT_MAX, INT_MIN, INT_MIN };
        BOOL hasRun = FALSE;
        bool usesFgColor = false;
        while (SUCCEEDED(enumerator->MoveNext(&hasRun)) && hasRun) {
            const DWRITE_COLOR_GLYPH_RUN* cg = nullptr;
            if (FAILED(enumerator->GetCurrentRun(&cg)) || !cg) continue;
            ComPtr<IDWriteGlyphRunAnalysis> analysis;
            if (FAILED(shaper_->dwrite()->CreateGlyphRunAnalysis(&cg->glyphRun, dpiScale_, nullptr,
                                                                 DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
                                                                 measuringMode, cg->baselineOriginX,
                                                                 cg->baselineOriginY, &analysis)) ||
                !analysis) {
                continue;
            }
            RECT rc{};
            if (FAILED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &rc)) ||
                rc.right <= rc.left || rc.bottom <= rc.top) {
                continue;
            }
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            rgbScratch_.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
            if (FAILED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1, &rc, rgbScratch_.data(),
                                                    static_cast<UINT32>(rgbScratch_.size())))) {
                continue;
            }
            LayerPixels lp;
            lp.rc = rc;
            const bool useFg = (cg->paletteIndex == 0xFFFF);
            if (useFg) usesFgColor = true;
            lp.r = useFg ? static_cast<float>(color_.r()) / 255.f : cg->runColor.r;
            lp.g = useFg ? static_cast<float>(color_.g()) / 255.f : cg->runColor.g;
            lp.b = useFg ? static_cast<float>(color_.b()) / 255.f : cg->runColor.b;
            lp.a = useFg ? static_cast<float>(color_.a()) / 255.f : cg->runColor.a;
            lp.alpha.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
            for (int p = 0; p < w * h; ++p) {
                const uint32_t r = rgbScratch_[static_cast<size_t>(p) * 3u + 0u];
                const uint32_t g = rgbScratch_[static_cast<size_t>(p) * 3u + 1u];
                const uint32_t b = rgbScratch_[static_cast<size_t>(p) * 3u + 2u];
                lp.alpha[static_cast<size_t>(p)] = static_cast<uint8_t>((r * 77u + g * 150u + b * 29u + 128u) >> 8);
            }
            total.left = std::min(total.left, rc.left);
            total.top = std::min(total.top, rc.top);
            total.right = std::max(total.right, rc.right);
            total.bottom = std::max(total.bottom, rc.bottom);
            layers.push_back(std::move(lp));
        }
        if (layers.empty() || total.right <= total.left || total.bottom <= total.top) return nullptr;

        const int tw = total.right - total.left;
        const int th = total.bottom - total.top;
        std::vector<float> accum(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u, 0.f);
        for (const LayerPixels& lp : layers) {
            const int lw = lp.rc.right - lp.rc.left;
            const int lh = lp.rc.bottom - lp.rc.top;
            const int ox = lp.rc.left - total.left;
            const int oy = lp.rc.top - total.top;
            for (int y = 0; y < lh; ++y) {
                for (int x = 0; x < lw; ++x) {
                    const float sa = (static_cast<float>(lp.alpha[static_cast<size_t>(y) * lw + x]) / 255.f) * lp.a;
                    if (sa <= 0.f) continue;
                    const size_t di = (static_cast<size_t>(y + oy) * tw + static_cast<size_t>(x + ox)) * 4u;
                    const float inv = 1.f - sa;
                    accum[di + 0] = accum[di + 0] * inv + lp.b * sa;
                    accum[di + 1] = accum[di + 1] * inv + lp.g * sa;
                    accum[di + 2] = accum[di + 2] * inv + lp.r * sa;
                    accum[di + 3] = accum[di + 3] * inv + sa;
                }
            }
        }
        bgraScratch_.resize(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u);
        for (size_t i = 0; i < bgraScratch_.size(); ++i) {
            bgraScratch_[i] = static_cast<uint8_t>(std::clamp(accum[i] * 255.f + 0.5f, 0.f, 255.f));
        }
        GlyphKey insertKey = key;
        if (usesFgColor) insertKey.rgba = packFgColor(color_);
        return shaper_->atlas()->insert(insertKey, tw, th, static_cast<float>(total.left), static_cast<float>(total.top),
                                        bgraScratch_.data());
    }

    TextShaperVkWin* shaper_ = nullptr;
    Point origin_{};
    Color color_{};
    bool allowClearType_ = false;
    float dpiScale_ = 1.f;
    std::vector<GlyphDrawCmd>& out_;
    std::vector<uint8_t> rgbScratch_;
    std::vector<uint8_t> r8Scratch_;
    std::vector<uint8_t> bgraScratch_;
};

}  // namespace

TextShaper* createTextShaperVk(float dpi, GlyphAtlasVk* atlas) { return new TextShaperVkWin(dpi, atlas); }
void setShaperVkDpi(TextShaper* shaper, float dpi) { static_cast<TextShaperVkWin*>(shaper)->setDpi(dpi); }
void setShaperVkGrayscale(TextShaper*, bool) {}

void collectTextDraws(TextShaper* shaper, const TextLayout& layout, Point originDip, Color color,
                      bool allowClearType, float dpiScale, std::vector<GlyphDrawCmd>& outDraws) {
    outDraws.clear();
    if (!shaper || color.a() == 0) return;
    auto* winShaper = static_cast<TextShaperVkWin*>(shaper);
    const auto& tl = static_cast<const TextLayoutVkWin&>(layout);
    if (!tl.native()) return;
    GlyphCollectorRenderer collector(winShaper, originDip, color, allowClearType, dpiScale, outDraws);
    tl.native()->Draw(nullptr, &collector, 0.f, 0.f);
}

}  // namespace el::vk
