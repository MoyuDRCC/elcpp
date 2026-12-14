// 分块区间树 RangeSet 与统一装饰器实现（对标 CodeMirror 6 rangeset.ts + decoration.ts）。
#include "el/editor/decoration.h"

#include <algorithm>
#include <iterator>

namespace el::editor {

Decoration Decoration::mark(uint32_t fg, uint32_t bg, uint8_t style, uint32_t border, uint8_t tagVal) {
    Decoration d;
    d.kind = DecorationKind::Mark;
    d.startSide = 1;
    d.endSide = -1;
    d.mapMode = MapMode::TrackDel;
    d.point = false;
    d.tag = tagVal;
    d.styleFlags = style;
    d.fgColor = fg;
    d.bgColor = bg;
    d.borderColor = border;
    return d;
}

Decoration Decoration::line(uint32_t bg, uint8_t tagVal) {
    Decoration d;
    d.kind = DecorationKind::Line;
    d.startSide = -1;
    d.endSide = -1;
    d.mapMode = MapMode::TrackBefore;
    d.point = true;
    d.tag = tagVal;
    d.bgColor = bg;
    return d;
}

Decoration Decoration::replace(std::string placeholder, uint8_t tagVal) {
    Decoration d;
    d.kind = DecorationKind::Replace;
    d.startSide = 1;
    d.endSide = -1;
    d.mapMode = MapMode::TrackDel;
    d.point = true;
    d.tag = tagVal;
    d.widgetText = std::move(placeholder);
    return d;
}

Decoration Decoration::widget(std::string text, int16_t side, uint8_t tagVal) {
    Decoration d;
    d.kind = DecorationKind::Widget;
    d.startSide = side;
    d.endSide = side;
    d.mapMode = MapMode::TrackDel;
    d.point = true;
    d.tag = tagVal;
    d.widgetText = std::move(text);
    return d;
}

Decoration Decoration::link(std::string target, uint32_t fg, uint8_t tagVal) {
    Decoration d;
    d.kind = DecorationKind::Link;
    d.startSide = 1;
    d.endSide = -1;
    d.mapMode = MapMode::TrackDel;
    d.point = false;
    d.tag = tagVal;
    d.styleFlags = kStyleUnderline;
    d.fgColor = fg;
    d.widgetText = std::move(target);
    return d;
}

bool Decoration::operator==(const Decoration& o) const {
    return kind == o.kind && startSide == o.startSide && endSide == o.endSide &&
           mapMode == o.mapMode && point == o.point && block == o.block && tag == o.tag &&
           styleFlags == o.styleFlags && fgColor == o.fgColor && bgColor == o.bgColor &&
           borderColor == o.borderColor && widgetText == o.widgetText;
}

namespace detail {

constexpr size_t kChunkSize = 250;

struct RangeChunk {
    std::vector<size_t> from;     // 相对块起始偏移
    std::vector<size_t> to;       // 相对块起始偏移
    std::vector<Decoration> value;
    size_t maxTo = 0;             // 本块最大相对终点（用于 O(log N) 裁剪）
};

}  // namespace detail

namespace {

bool cmpRange(const DecorationRange& a, const DecorationRange& b) {
    if (a.from != b.from) return a.from < b.from;
    if (a.value.startSide != b.value.startSide) return a.value.startSide < b.value.startSide;
    return a.to < b.to;
}

RangeSet buildFromSorted(std::vector<DecorationRange>&& sorted) {
    if (sorted.empty()) return RangeSet::empty();
    return RangeSet::of(std::move(sorted), false);
}

}  // namespace

void RangeSet::rebuildChunkMaxEnd() {
    chunkMaxEnd_.resize(chunks_.size());
    size_t runningMax = 0;
    for (size_t i = 0; i < chunks_.size(); ++i) {
        const size_t end = chunkPos_[i] + chunks_[i]->maxTo;
        if (end > runningMax) runningMax = end;
        chunkMaxEnd_[i] = runningMax;
    }
}

RangeSet RangeSet::empty() {
    return RangeSet{};
}

RangeSet RangeSet::of(std::vector<DecorationRange> ranges, bool sort) {
    RangeSet rs;
    if (ranges.empty()) return rs;

    if (sort || !std::is_sorted(ranges.begin(), ranges.end(), cmpRange)) {
        std::stable_sort(ranges.begin(), ranges.end(), cmpRange);
    }

    rs.totalCount_ = ranges.size();
    const size_t n = ranges.size();
    for (size_t i = 0; i < n; i += detail::kChunkSize) {
        const size_t end = std::min(n, i + detail::kChunkSize);
        const size_t base = ranges[i].from;
        auto ch = std::make_shared<detail::RangeChunk>();
        const size_t cnt = end - i;
        ch->from.reserve(cnt);
        ch->to.reserve(cnt);
        ch->value.reserve(cnt);
        for (size_t k = i; k < end; ++k) {
            const size_t rf = ranges[k].from - base;
            const size_t rt = (ranges[k].to >= base) ? (ranges[k].to - base) : rf;
            ch->from.push_back(rf);
            ch->to.push_back(rt);
            if (rt > ch->maxTo) ch->maxTo = rt;
            ch->value.push_back(std::move(ranges[k].value));
        }
        rs.chunkPos_.push_back(base);
        rs.chunks_.push_back(std::move(ch));
    }
    rs.rebuildChunkMaxEnd();
    return rs;
}

namespace {

bool mapDecorationSpan(ChangeDesc::PosMapper& fromMapper, size_t curFrom, size_t curTo,
                       const Decoration& val, size_t& outFrom, size_t& outTo) {
    if (curFrom == curTo) {
        const auto mapped = fromMapper.mapPos(curFrom, val.startSide, val.mapMode);
        if (!mapped.has_value()) return false;
        outFrom = outTo = *mapped;
        if (val.startSide != val.endSide) {
            ChangeDesc::PosMapper endMapper = fromMapper;
            outTo = endMapper.mapPos(curFrom, val.endSide);
            if (outTo < outFrom) return false;
        }
        return true;
    }
    outFrom = fromMapper.mapPos(curFrom, val.startSide);
    ChangeDesc::PosMapper endMapper = fromMapper;
    outTo = endMapper.mapPos(curTo, val.endSide);
    if (outFrom > outTo || (outFrom == outTo && val.startSide > 0 && val.endSide <= 0)) {
        return false;
    }
    return true;
}

}  // namespace

RangeSet RangeSet::map(const ChangeDesc& change) const {
    if (isEmpty() || change.empty()) return *this;

    RangeSet out;
    out.chunkPos_.reserve(chunkPos_.size());
    out.chunks_.reserve(chunks_.size());

    ChangeDesc::PosMapper fromMapper(change);
    bool hasPrev = false;
    size_t prevFrom = 0;
    int16_t prevStartSide = -32768;

    auto rebuildAllSorted = [&]() -> RangeSet {
        std::vector<DecorationRange> fallback;
        fallback.reserve(totalCount_);
        ChangeDesc::PosMapper cleanMapper(change);
        for (size_t ck = 0; ck < chunks_.size(); ++ck) {
            const size_t b = chunkPos_[ck];
            const auto& oc = *chunks_[ck];
            for (size_t j = 0; j < oc.value.size(); ++j) {
                size_t nf = 0;
                size_t nt = 0;
                if (mapDecorationSpan(cleanMapper, b + oc.from[j], b + oc.to[j], oc.value[j], nf, nt)) {
                    fallback.push_back(DecorationRange{ nf, nt, oc.value[j] });
                }
            }
        }
        return RangeSet::of(std::move(fallback), true);
    };

    for (size_t c = 0; c < chunks_.size(); ++c) {
        const size_t base = chunkPos_[c];
        const auto& ch = *chunks_[c];
        if (ch.value.empty()) continue;
        const size_t chunkEnd = base + ch.maxTo;

        ChangeDesc::PosMapper touchCheck = fromMapper;
        // 整块未被变更触及：零拷贝共享 Chunk，仅平移块首偏移
        if (!touchCheck.touchesRange(base, chunkEnd)) {
            const size_t newBase = fromMapper.mapPos(base, 1);
            const size_t firstFrom = newBase + ch.from.front();
            const int16_t firstSide = ch.value.front().startSide;
            if (hasPrev && (firstFrom < prevFrom || (firstFrom == prevFrom && firstSide < prevStartSide))) {
                return rebuildAllSorted();
            }
            out.chunkPos_.push_back(newBase);
            out.chunks_.push_back(chunks_[c]);
            out.totalCount_ += ch.value.size();
            hasPrev = true;
            prevFrom = newBase + ch.from.back();
            prevStartSide = ch.value.back().startSide;
            continue;
        }

        auto next = std::make_shared<detail::RangeChunk>();
        size_t newBase = SIZE_MAX;
        for (size_t i = 0; i < ch.value.size(); ++i) {
            const Decoration& val = ch.value[i];
            size_t newFrom = 0;
            size_t newTo = 0;
            if (!mapDecorationSpan(fromMapper, base + ch.from[i], base + ch.to[i], val, newFrom, newTo)) {
                continue;
            }
            if (hasPrev && (newFrom < prevFrom || (newFrom == prevFrom && val.startSide < prevStartSide))) {
                return rebuildAllSorted();
            }
            if (newBase == SIZE_MAX) newBase = newFrom;
            const size_t rf = newFrom - newBase;
            const size_t rt = newTo - newBase;
            next->from.push_back(rf);
            next->to.push_back(rt);
            if (rt > next->maxTo) next->maxTo = rt;
            next->value.push_back(val);
            hasPrev = true;
            prevFrom = newFrom;
            prevStartSide = val.startSide;
        }

        if (!next->value.empty()) {
            out.chunkPos_.push_back(newBase);
            out.totalCount_ += next->value.size();
            out.chunks_.push_back(std::move(next));
        }
    }
    out.rebuildChunkMaxEnd();
    return out;
}

RangeSet RangeSet::update(std::vector<DecorationRange> add, bool sort,
                          const std::function<bool(size_t from, size_t to, const Decoration&)>& filter,
                          size_t filterFrom, size_t filterTo) const {
    if (add.empty() && !filter) return *this;

    std::vector<DecorationRange> kept;
    kept.reserve(totalCount_ + add.size());
    for (size_t c = 0; c < chunks_.size(); ++c) {
        const size_t base = chunkPos_[c];
        const auto& ch = *chunks_[c];
        for (size_t i = 0; i < ch.value.size(); ++i) {
            const size_t f = base + ch.from[i];
            const size_t t = base + ch.to[i];
            if (filter && t >= filterFrom && f <= filterTo) {
                if (!filter(f, t, ch.value[i])) continue;
            }
            kept.push_back(DecorationRange{ f, t, ch.value[i] });
        }
    }
    if (sort && !add.empty()) {
        std::stable_sort(add.begin(), add.end(), cmpRange);
    }
    if (!add.empty()) {
        std::vector<DecorationRange> merged;
        merged.reserve(kept.size() + add.size());
        std::merge(kept.begin(), kept.end(), add.begin(), add.end(), std::back_inserter(merged), cmpRange);
        return buildFromSorted(std::move(merged));
    }
    return buildFromSorted(std::move(kept));
}

void RangeSet::between(size_t from, size_t to,
                       const std::function<bool(size_t from, size_t to, const Decoration&)>& fn) const {
    if (!fn || isEmpty() || from > to) return;
    // 利用 chunkMaxEnd_ 前缀最大终点二分跳过所有整体在 from 之前的块，利用 chunkPos_ 二分截断在 to 之后的块
    const size_t startChunk = static_cast<size_t>(
        std::lower_bound(chunkMaxEnd_.begin(), chunkMaxEnd_.end(), from) - chunkMaxEnd_.begin());
    const size_t endChunk = static_cast<size_t>(
        std::upper_bound(chunkPos_.begin(), chunkPos_.end(), to) - chunkPos_.begin());
    for (size_t c = startChunk; c < endChunk; ++c) {
        const size_t base = chunkPos_[c];
        const auto& ch = *chunks_[c];
        if (base + ch.maxTo < from) continue;
        const size_t relTo = to - base;
        const size_t limitIdx = static_cast<size_t>(
            std::upper_bound(ch.from.begin(), ch.from.end(), relTo) - ch.from.begin());
        for (size_t i = 0; i < limitIdx; ++i) {
            const size_t rt = base + ch.to[i];
            if (rt >= from) {
                if (!fn(base + ch.from[i], rt, ch.value[i])) return;
            }
        }
    }
}

std::vector<DecorationRange> RangeSet::toVector() const {
    std::vector<DecorationRange> out;
    out.reserve(totalCount_);
    for (size_t c = 0; c < chunks_.size(); ++c) {
        const size_t base = chunkPos_[c];
        const auto& ch = *chunks_[c];
        for (size_t i = 0; i < ch.value.size(); ++i) {
            out.push_back(DecorationRange{ base + ch.from[i], base + ch.to[i], ch.value[i] });
        }
    }
    return out;
}

}  // namespace el::editor
