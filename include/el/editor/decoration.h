// 分块区间树 RangeSet 与统一装饰器模型（对标 CodeMirror 6 rangeset.ts + decoration.ts，零 RTTI）。
#pragma once

#include "el/editor/change.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace el::editor {

enum class DecorationKind : uint8_t {
    Mark = 0,     // 区间内文本样式（颜色 / 背景 / 下划线 / 波浪线）
    Line = 1,     // 整行修饰（行背景 / 左侧指示条）
    Replace = 2,  // 原子替换区间（如代码折叠区间替换为 "…" 胶囊）
    Widget = 3,   // 零宽行内/块级挂件（如行尾提示 / 诊断标记）
    Link = 4,     // 可点击超链接/跳转符号区间（target 存于 widgetText）
};

enum StyleFlag : uint8_t {
    kStyleNone = 0,
    kStyleBold = 1u << 0,
    kStyleItalic = 1u << 1,
    kStyleUnderline = 1u << 2,
    kStyleCurlyUnderline = 1u << 3,
    kStyleStrike = 1u << 4,
    kStyleBoxBorder = 1u << 5,
    kStyleInlineFlow = 1u << 6,  // 配合 DecorationKind::Widget：行内流式占位并推开后续文本
    kStyleDimmed = 1u << 7,      // 非激活代码区（如 #if 0 / 未命中预处理器分支）半透明淡化
};

struct Decoration {
    DecorationKind kind = DecorationKind::Mark;
    int16_t startSide = 0;
    int16_t endSide = 0;
    MapMode mapMode = MapMode::TrackDel;
    bool point = false;    // Replace / Widget 为原子点装饰
    bool block = false;    // 块级装饰（影响行高树）
    uint8_t tag = 0;       // 业务语义标签（如 TokenKind / Severity / Fold）
    uint8_t styleFlags = kStyleNone;
    uint32_t fgColor = 0;      // 0xAARRGGBB；0 表示沿用主题默认
    uint32_t bgColor = 0;
    uint32_t borderColor = 0;
    std::string widgetText;    // Replace / Widget 显示文案（如 "…"）

    static Decoration mark(uint32_t fg = 0, uint32_t bg = 0, uint8_t style = kStyleNone,
                           uint32_t border = 0, uint8_t tagVal = 0);
    static Decoration line(uint32_t bg = 0, uint8_t tagVal = 0);
    static Decoration replace(std::string placeholder = "…", uint8_t tagVal = 0);
    static Decoration widget(std::string text, int16_t side = 1, uint8_t tagVal = 0);
    static Decoration link(std::string target, uint32_t fg = 0, uint8_t tagVal = 0);

    bool operator==(const Decoration& o) const;
};

struct DecorationRange {
    size_t from = 0;
    size_t to = 0;
    Decoration value;
};

namespace detail {
struct RangeChunk;
}

// 250 项分块不可变区间集合：支持 ChangeDesc 增量平移、过滤更新与 O(log N) 范围扫描
class RangeSet {
public:
    RangeSet() = default;

    static RangeSet empty();
    static RangeSet of(std::vector<DecorationRange> ranges, bool sort = true);

    bool isEmpty() const { return totalCount_ == 0; }
    size_t size() const { return totalCount_; }

    RangeSet map(const ChangeDesc& change) const;
    RangeSet update(std::vector<DecorationRange> add, bool sort = true,
                    const std::function<bool(size_t from, size_t to, const Decoration&)>& filter = nullptr,
                    size_t filterFrom = 0, size_t filterTo = SIZE_MAX) const;

    // 枚举与 [from, to] 有交集的区间；回调返回 false 提前终止
    void between(size_t from, size_t to,
                 const std::function<bool(size_t from, size_t to, const Decoration&)>& fn) const;

    // 导出全部区间
    std::vector<DecorationRange> toVector() const;

private:
    void rebuildChunkMaxEnd();

    std::vector<size_t> chunkPos_;
    std::vector<size_t> chunkMaxEnd_;  // 前缀最大绝对终点，支撑 between() O(log C) 双端二分裁剪
    std::vector<std::shared_ptr<const detail::RangeChunk>> chunks_;
    size_t totalCount_ = 0;
};

}  // namespace el::editor
