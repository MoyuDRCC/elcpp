// 文本整形接口：测量、排版、命中、光标几何。实现见 gfx_d2d。
#pragma once

#include "el/base.h"
#include <atomic>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace el {

struct FontSpec {
    const wchar_t* family = L"Microsoft YaHei UI";
    float size = 14.f;        // DIP
    int weight = 400;
    float lineHeight = 0.f;   // 0 = 按字体默认
    float letterSpacing = 0.f;
    bool tabularNums = false; // 开启 OpenType 等宽数字（tnum），消除数值变化时的水平抖动
    bool italic = false;      // 斜体字形（KaTeX_Math 等数学字体仅有 Italic/BoldItalic 变体）

    bool operator==(const FontSpec& o) const {
        const bool sameFamily = (family == o.family) ||
                                (family != nullptr && o.family != nullptr && std::wcscmp(family, o.family) == 0);
        return sameFamily && size == o.size && weight == o.weight &&
               lineHeight == o.lineHeight && letterSpacing == o.letterSpacing &&
               tabularNums == o.tabularNums && italic == o.italic;
    }
};

struct TextMetrics {
    float width = 0.f, height = 0.f, baseline = 0.f;
    int lineCount = 0;
};

// 一次排版的产物：度量 + 供后端绘制的不透明数据（IDWriteTextLayout*）
class TextLayout {
public:
    virtual ~TextLayout() = default;
    virtual float width() const = 0;
    virtual float height() const = 0;
    virtual float baseline() const = 0;
    virtual int lineCount() const = 0;
};

class TextShaper {
public:
    TextShaper() : cacheEpoch_(nextGlobalCacheEpoch()) {}
    virtual ~TextShaper() = default;

    // 后端缓存代次：构造、DPI 切换与 clearCache 时全局单调递增，供上层字形宽度缓存做零成本失效判定
    uint64_t cacheEpoch() const noexcept { return cacheEpoch_; }

    // maxWidth = kInfinity 表示不换行；wrap=false 时按单行省略
    virtual const TextLayout* layout(const std::wstring& text, const FontSpec& font, float maxWidth,
                                     bool wrap, bool ellipsis) = 0;
    // 非全局缓存排版：复用格式/上下文而不写入全局 Layout LRU，供高频动态文本本地缓存使用
    virtual std::unique_ptr<TextLayout> createLayout(const std::wstring& text, const FontSpec& font,
                                                     float maxWidth, bool wrap, bool ellipsis) {
        (void)text;
        (void)font;
        (void)maxWidth;
        (void)wrap;
        (void)ellipsis;
        return nullptr;
    }
    virtual TextMetrics measure(const std::wstring& text, const FontSpec& font, float maxWidth,
                                bool wrap) = 0;
    virtual int hitTest(const TextLayout& layout, Point p) = 0;              // → UTF-16 字符索引
    virtual Rect caretRect(const TextLayout& layout, int index) = 0;
    virtual std::vector<Rect> selectionRects(const TextLayout& layout, int from, int to) = 0;
    // 后端缓存失效（DPI / 字体重建时由应用层调用）
    virtual void clearCache() = 0;
    // 温裁剪：按 LRU 尾部淘汰超出条数或文本字节预算的冷布局（不递增 cacheEpoch，避免当前可见界面整屏重排）
    virtual void trimCache(size_t maxEntries, size_t maxTextBytes) {
        (void)maxEntries;
        (void)maxTextBytes;
    }

protected:
    void bumpCacheEpoch() noexcept { cacheEpoch_ = nextGlobalCacheEpoch(); }

private:
    static uint64_t nextGlobalCacheEpoch() noexcept {
        static std::atomic<uint64_t> sNext{ 1 };
        return sNext.fetch_add(1, std::memory_order_relaxed);
    }

    uint64_t cacheEpoch_ = 0;
};

}  // namespace el
