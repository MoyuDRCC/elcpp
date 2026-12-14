// TextShaper 的 DirectWrite 实现：字体格式与文本布局的两级缓存、命中、光标与选区几何（03 §4、04）。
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
#include <wrl/client.h>

#include "dwrite_mem_fonts.h"
#include "el/core/log.h"
#include "el/gfx/font_registry.h"
#include "el/gfx/text_shaper.h"
#include "text_layout_d2d.h"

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

using Microsoft::WRL::ComPtr;

constexpr size_t kLayoutCacheLimit = 1024;                    // 布局条数上限（防多会话切屏堆积）
constexpr size_t kLayoutCacheTextBytesLimit = 2ull * 1024ull * 1024ull;  // 布局缓存文本总字节上限（2MB）
constexpr size_t kFormatCacheLimit = 256;
constexpr float kUnboundedWidth = 1e6f;     // 无界排版的宽度上界
constexpr float kUnboundedHeight = 1e6f;
constexpr int kUnboundedWidthKey = -1;      // kInfinity 在缓存键里的哨兵

// 浮点按位参与哈希：先归一 +0/-0，避免 == 相等但哈希不同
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

// 索引限制在 [0, 文本长度]：命中与选区都按 UTF-16 索引寻址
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
    int maxWidth = kUnboundedWidthKey;  // 取整后的排版宽度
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
    std::unique_ptr<TextLayoutD2D> layout;
};

size_t layoutEntryTextBytes(const LayoutKey& k) noexcept {
    return (k.text.size() + k.family.size()) * sizeof(wchar_t);
}

}  // namespace

class TextShaperD2D final : public TextShaper {
public:
    explicit TextShaperD2D(float dpi);
    ~TextShaperD2D() override {
        clearCache();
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

    // DPI 变化：进入布局键并整体失效（03 §4）
    void setDpi(float dpi);

    // 命中率与规模（诊断用）
    float layoutHitRate() const {
        return layoutLookups_ ? static_cast<float>(layoutHits_) / static_cast<float>(layoutLookups_) : 0.f;
    }
    size_t layoutCacheSize() const { return layouts_.size(); }

private:
    IDWriteTextFormat* format(const FontSpec& font, bool wrap, bool ellipsis);
    std::unique_ptr<TextLayoutD2D> buildLayout(const std::wstring& text, const FontSpec& font, int maxWidthKey,
                                               bool wrap, bool ellipsis);

    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IDWriteTypography> tabularTypography_;
    DWriteMemoryFontSet memFonts_;
    DWriteFontChainCache fontChainCache_;
    float dpi_ = 96.f;
    int dpiBucket_ = 12;
    std::unordered_map<FormatKey, ComPtr<IDWriteTextFormat>, FormatKeyHash> formats_;
    std::list<LayoutEntry> layouts_;  // 头为最近使用
    std::unordered_map<LayoutKey, std::list<LayoutEntry>::iterator, LayoutKeyHash> layoutIndex_;
    size_t layoutTextBytes_ = 0;
    uint64_t layoutLookups_ = 0;
    uint64_t layoutHits_ = 0;
};

TextShaperD2D::TextShaperD2D(float dpi) : dpi_(dpi), dpiBucket_(static_cast<int>(std::lround(dpi / 8.f))) {
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
    EL_ASSERT(dwrite_ != nullptr);
    if (dwrite_ && SUCCEEDED(dwrite_->CreateTypography(&tabularTypography_)) && tabularTypography_) {
        tabularTypography_->AddFontFeature(DWRITE_FONT_FEATURE{ DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1u });
    }
}

IDWriteTextFormat* TextShaperD2D::format(const FontSpec& font, bool wrap, bool ellipsis) {
    if (memFonts_.sync(dwrite_.Get())) {
        clearCache();
    }
    const wchar_t* familyName = (font.family && *font.family) ? font.family : L"Microsoft YaHei UI";
    FormatKey key{ std::wstring(familyName), font.size, font.lineHeight, font.weight, wrap, ellipsis, font.italic };
    const auto it = formats_.find(key);
    if (it != formats_.end()) return it->second.Get();

    if (formats_.size() >= kFormatCacheLimit) formats_.clear();

    const DWriteResolvedFontChain& chain =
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
        // 单行省略：按字符粒度裁剪，省略号用 DWrite 自带的符号对象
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

std::unique_ptr<TextLayoutD2D> TextShaperD2D::buildLayout(const std::wstring& text, const FontSpec& font,
                                                          int maxWidthKey, bool wrap, bool ellipsis) {
    IDWriteTextFormat* fmt = format(font, wrap, ellipsis);
    if (!fmt) return nullptr;
    // 无界宽度：给 DWrite 一个足够大的排版宽度，换行与省略都不会触发
    const float layoutWidth = maxWidthKey == kUnboundedWidthKey ? kUnboundedWidth : static_cast<float>(maxWidthKey);
    const UINT32 length = static_cast<UINT32>(text.size());
    ComPtr<IDWriteTextLayout> created;
    if (FAILED(dwrite_->CreateTextLayout(text.c_str(), length, fmt, layoutWidth, kUnboundedHeight, &created)) ||
        !created) {
        return nullptr;
    }
    if (font.letterSpacing != 0.f) {
        // 字间距只能按范围设在布局上，不参与字体格式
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
    // 基线取首行：多行文本的第一行基线决定整段的视觉位置
    float baseline = 0.f;
    UINT32 lineCount = 0;
    created->GetLineMetrics(nullptr, 0, &lineCount);
    if (lineCount > 0) {
        DWRITE_LINE_METRICS first{};
        UINT32 fetched = 0;
        created->GetLineMetrics(&first, 1, &fetched);
        baseline = first.baseline;
    }
    return std::make_unique<TextLayoutD2D>(created.Get(), metrics, baseline, static_cast<int>(length));
}

std::unique_ptr<TextLayout> TextShaperD2D::createLayout(const std::wstring& text, const FontSpec& font,
                                                        float maxWidth, bool wrap, bool ellipsis) {
    if (memFonts_.sync(dwrite_.Get())) {
        clearCache();
    }
    const int maxWidthKey = maxWidth >= kInfinity * 0.5f ? kUnboundedWidthKey
                                                         : std::max(0, static_cast<int>(std::lround(maxWidth)));
    return buildLayout(text, font, maxWidthKey, wrap, ellipsis);
}

const TextLayout* TextShaperD2D::layout(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap,
                                        bool ellipsis) {
    ++layoutLookups_;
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

    auto insertCache = [&](LayoutKey&& k, std::unique_ptr<TextLayoutD2D> item) -> const TextLayoutD2D* {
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
                ++layoutHits_;
                layouts_.splice(layouts_.begin(), layouts_, naturalHit->second);
                return naturalHit->second->layout.get();
            }
        }
    }

    const auto hit = layoutIndex_.find(key);
    if (hit != layoutIndex_.end()) {
        ++layoutHits_;
        layouts_.splice(layouts_.begin(), layouts_, hit->second);
        return hit->second->layout.get();
    }

    if (canReuseNatural && !naturalChecked) {
        LayoutKey naturalKey = key;
        naturalKey.maxWidth = kUnboundedWidthKey;
        naturalKey.wrap = false;
        naturalKey.ellipsis = false;
        if (std::unique_ptr<TextLayoutD2D> naturalItem = buildLayout(text, font, kUnboundedWidthKey, false, false)) {
            const TextLayoutD2D* cached = insertCache(std::move(naturalKey), std::move(naturalItem));
            if (cached->width() <= maxWidth) return cached;
        }
    }

    std::unique_ptr<TextLayoutD2D> item = buildLayout(text, font, key.maxWidth, wrap, ellipsis);
    if (!item) return nullptr;
    return insertCache(std::move(key), std::move(item));
}

TextMetrics TextShaperD2D::measure(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) {
    const TextLayout* l = layout(text, font, maxWidth, wrap, false);
    if (!l) return TextMetrics{};
    return TextMetrics{ l->width(), l->height(), l->baseline(), l->lineCount() };
}

int TextShaperD2D::hitTest(const TextLayout& layout, Point p) {
    // 落点在该字符右半侧时插入点后移整个字簇长度（支持 UTF-16 代理对，04 §3）
    BOOL trailing = FALSE;
    BOOL inside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    asLayoutD2D(layout).native()->HitTestPoint(p.x, p.y, &trailing, &inside, &metrics);
    return static_cast<int>(metrics.textPosition) + (trailing != FALSE ? static_cast<int>(metrics.length) : 0);
}

Rect TextShaperD2D::caretRect(const TextLayout& layout, int index) {
    const TextLayoutD2D& text = asLayoutD2D(layout);
    FLOAT x = 0.f;
    FLOAT y = 0.f;
    DWRITE_HIT_TEST_METRICS metrics{};
    text.native()->HitTestTextPosition(static_cast<UINT32>(clampIndex(index, text.textLength())), FALSE, &x, &y, &metrics);
    return Rect{ x, y, 1.f, metrics.height };
}

std::vector<Rect> TextShaperD2D::selectionRects(const TextLayout& layout, int from, int to) {
    const TextLayoutD2D& text = asLayoutD2D(layout);
    const int start = clampIndex(std::min(from, to), text.textLength());
    const int end = clampIndex(std::max(from, to), text.textLength());
    std::vector<Rect> rects;
    if (end <= start) return rects;

    const UINT32 span = static_cast<UINT32>(end - start);
    UINT32 count = 0;
    text.native()->HitTestTextRange(static_cast<UINT32>(start), span, 0.f, 0.f, nullptr, 0, &count);
    if (count == 0) return rects;

    // 每个视觉行一段矩形，DWrite 用两次调用先问数量再取数据
    std::vector<DWRITE_HIT_TEST_METRICS> raw(count);
    text.native()->HitTestTextRange(static_cast<UINT32>(start), span, 0.f, 0.f, raw.data(), count, &count);
    rects.reserve(count);
    for (UINT32 i = 0; i < count; ++i) {
        rects.push_back(Rect{ raw[i].left, raw[i].top, raw[i].width, raw[i].height });
    }
    return rects;
}

void TextShaperD2D::clearCache() {
    layouts_.clear();
    layoutIndex_.clear();
    layoutTextBytes_ = 0;
    formats_.clear();
    fontChainCache_.clear();
    bumpCacheEpoch();
}

void TextShaperD2D::trimCache(size_t maxEntries, size_t maxTextBytes) {
    // 仅淘汰 LRU 尾部冷布局，不递增 cacheEpoch，避免当前屏幕可见文本整屏失效重排
    while (!layouts_.empty() && (layouts_.size() > maxEntries || layoutTextBytes_ > maxTextBytes)) {
        const size_t backBytes = layoutEntryTextBytes(layouts_.back().key);
        layoutTextBytes_ = layoutTextBytes_ > backBytes ? (layoutTextBytes_ - backBytes) : 0u;
        layoutIndex_.erase(layouts_.back().key);
        layouts_.pop_back();
    }
}

void TextShaperD2D::setDpi(float dpi) {
    dpi_ = dpi;
    dpiBucket_ = static_cast<int>(std::lround(dpi / 8.f));
    clearCache();
}

// ---- 后端入口（renderer_d2d.cpp 有相同声明） ----

TextShaper* createTextShaperD2D(float dpi) { return new TextShaperD2D(dpi); }

void setShaperD2Dpi(TextShaper* shaper, float dpi) { static_cast<TextShaperD2D*>(shaper)->setDpi(dpi); }

}  // namespace el::detail
