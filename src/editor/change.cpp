// 变更描述与变更集实现（对标 CodeMirror 6 change.ts：紧凑段编码、复合、映射、求逆）。
#include "el/editor/change.h"
#include "editor_internal.h"

#include <algorithm>
#include <cassert>

namespace el::editor {

namespace {

void addSection(std::vector<int64_t>& sections, int64_t len, int64_t ins, bool forceJoin = false) {
    if (len == 0 && ins <= 0) return;
    const size_t last = sections.size();
    if (last >= 2) {
        const int64_t prevLen = sections[last - 2];
        const int64_t prevIns = sections[last - 1];
        if (ins < 0 && prevIns < 0) {
            sections[last - 2] = prevLen + len;
            return;
        }
        if (forceJoin && ins >= 0 && prevIns >= 0) {
            sections[last - 2] = prevLen + len;
            sections[last - 1] = prevIns + ins;
            return;
        }
    }
    sections.push_back(len);
    sections.push_back(ins);
}

struct SectionIter {
    const std::vector<int64_t>& sections;
    const std::vector<Text>* inserted = nullptr;
    size_t secIdx = 0;
    size_t insIdx = 0;
    int64_t len = 0;
    int64_t ins = 0;
    size_t textOff = 0;
    const Text* curText = nullptr;

    explicit SectionIter(const std::vector<int64_t>& s, const std::vector<Text>* insVec = nullptr)
        : sections(s), inserted(insVec) {
        next();
    }

    bool done() const { return len == 0 && ins < 0 && secIdx >= sections.size(); }

    void next() {
        if (secIdx < sections.size()) {
            len = sections[secIdx++];
            ins = sections[secIdx++];
            textOff = 0;
            if (ins >= 0 && inserted && insIdx < inserted->size()) {
                curText = &(*inserted)[insIdx++];
            } else {
                curText = nullptr;
            }
        } else {
            len = 0;
            ins = -1;
            textOff = 0;
            curText = nullptr;
        }
    }

    Text sliceText(size_t count) const {
        if (!curText || count == 0) return Text::empty();
        return curText->slice(textOff, textOff + count);
    }
};

void appendChangeSection(std::vector<int64_t>& sections, std::vector<Text>* inserted,
                         int64_t len, int64_t ins, const Text& text, bool mergeAdjacentChanges) {
    if (len == 0 && ins <= 0) return;
    if (ins < 0) {
        addSection(sections, len, -1, false);
        return;
    }
    if (mergeAdjacentChanges && sections.size() >= 2 && sections.back() >= 0) {
        sections[sections.size() - 2] += len;
        sections[sections.size() - 1] += ins;
        if (inserted && !inserted->empty()) {
            inserted->back() = inserted->back().append(text);
        }
        return;
    }
    sections.push_back(len);
    sections.push_back(ins);
    if (inserted) {
        inserted->push_back(text);
    }
}

void composeImpl(const std::vector<int64_t>& secA, const std::vector<Text>* insA,
                 const std::vector<int64_t>& secB, const std::vector<Text>* insB,
                 std::vector<int64_t>& outSec, std::vector<Text>* outIns) {
    SectionIter a(secA, insA);
    SectionIter b(secB, insB);

    bool open = false;
    while (!a.done() || !b.done()) {
        // A 删除段：不消耗 B
        if (a.ins == 0 && a.len > 0) {
            appendChangeSection(outSec, outIns, a.len, 0, Text::empty(), open);
            open = true;
            a.next();
            continue;
        }
        // B 纯插入段：不消耗 A
        if (b.len == 0 && b.ins >= 0) {
            const Text t = b.curText ? *b.curText : Text::empty();
            appendChangeSection(outSec, outIns, 0, b.ins, t, open);
            open = true;
            b.next();
            continue;
        }
        if (a.done() || b.done()) break;

        const int64_t aOut = a.ins < 0 ? a.len : a.ins;
        const int64_t take = std::min(aOut, b.len);

        if (a.ins < 0 && b.ins < 0) {
            // 两侧都未改
            appendChangeSection(outSec, outIns, take, -1, Text::empty(), false);
            open = false;
            a.len -= take;
            b.len -= take;
        } else if (a.ins < 0 && b.ins >= 0) {
            // A 未改，B 替换：消费 A 的 take 字节；仅在 B 全部消费完时吐出 B 的插入文本
            const bool bFinishes = (take == b.len);
            const int64_t emitIns = bFinishes ? b.ins : 0;
            const Text emitText = (bFinishes && b.curText) ? *b.curText : Text::empty();
            appendChangeSection(outSec, outIns, take, emitIns, emitText, open);
            open = true;
            a.len -= take;
            b.len -= take;
            if (bFinishes) b.ins = -1;
        } else if (a.ins >= 0 && b.ins < 0) {
            // A 替换，B 保留：把 A 剩余的 oldLen 在本次吐出，并切出对应段插入文本
            const int64_t emitOld = a.len;
            a.len = 0;
            const Text piece = a.sliceText(static_cast<size_t>(take));
            appendChangeSection(outSec, outIns, emitOld, take, piece, open);
            open = true;
            a.ins -= take;
            a.textOff += static_cast<size_t>(take);
            b.len -= take;
        } else {
            // A 替换且 B 替换：A 插入的 take 字节被 B 覆盖丢弃
            const int64_t emitOld = a.len;
            a.len = 0;
            const bool bFinishes = (take == b.len);
            const int64_t emitIns = bFinishes ? b.ins : 0;
            const Text emitText = (bFinishes && b.curText) ? *b.curText : Text::empty();
            appendChangeSection(outSec, outIns, emitOld, emitIns, emitText, open);
            open = true;
            a.ins -= take;
            a.textOff += static_cast<size_t>(take);
            b.len -= take;
            if (bFinishes) b.ins = -1;
        }

        if (a.len == 0 && a.ins <= 0) a.next();
        if (b.len == 0 && b.ins <= 0) b.next();
    }
}

void mapImpl(const std::vector<int64_t>& secA, const std::vector<Text>* insA,
             const std::vector<int64_t>& secB, bool before,
             std::vector<int64_t>& outSec, std::vector<Text>* outIns) {
    SectionIter a(secA, insA);
    SectionIter b(secB, nullptr);

    while (!a.done() || !b.done()) {
        // 处理零宽插入的先后次序
        if (a.len == 0 && a.ins >= 0 && (before || b.len > 0 || b.ins < 0)) {
            const Text t = a.curText ? *a.curText : Text::empty();
            appendChangeSection(outSec, outIns, 0, a.ins, t, false);
            a.next();
            continue;
        }
        if (b.len == 0 && b.ins >= 0) {
            appendChangeSection(outSec, outIns, b.ins, -1, Text::empty(), false);
            b.next();
            continue;
        }
        if (a.done() || b.done()) break;

        const int64_t take = std::min(a.len, b.len);
        if (a.ins < 0) {
            // A 未改该段：在 B 应用后的文档里对应的是 B 的输出长度
            const int64_t mappedLen = (b.ins < 0) ? take : ((take == b.len) ? b.ins : 0);
            if (mappedLen > 0) appendChangeSection(outSec, outIns, mappedLen, -1, Text::empty(), false);
            a.len -= take;
            b.len -= take;
            if (b.len == 0 && b.ins >= 0) b.ins = -1;
        } else if (b.ins < 0) {
            // B 未改该段：A 的变更保留
            const bool aFinishes = (take == a.len);
            const int64_t emitIns = aFinishes ? a.ins : 0;
            const Text emitText = (aFinishes && a.curText) ? *a.curText : Text::empty();
            appendChangeSection(outSec, outIns, take, emitIns, emitText, false);
            a.len -= take;
            if (aFinishes) a.ins = -1;
            b.len -= take;
        } else {
            // A 与 B 都改了同一段：B 已经替掉了旧文本，A 的插入按 before 放在 B 输出侧边
            const bool bFinishes = (take == b.len);
            const bool aFinishes = (take == a.len);
            if (before && aFinishes && a.ins > 0) {
                const Text emitText = a.curText ? *a.curText : Text::empty();
                appendChangeSection(outSec, outIns, 0, a.ins, emitText, false);
            }
            if (bFinishes && b.ins > 0) {
                appendChangeSection(outSec, outIns, b.ins, -1, Text::empty(), false);
            }
            if (!before && aFinishes && a.ins > 0) {
                const Text emitText = a.curText ? *a.curText : Text::empty();
                appendChangeSection(outSec, outIns, 0, a.ins, emitText, false);
            }
            a.len -= take;
            if (aFinishes) a.ins = -1;
            b.len -= take;
            if (bFinishes) b.ins = -1;
        }

        if (a.len == 0 && a.ins <= 0) a.next();
        if (b.len == 0 && b.ins <= 0) b.next();
    }
}

}  // namespace

// ---------------- ChangeDesc ----------------

ChangeDesc::ChangeDesc(std::vector<int64_t> sections) : sections_(std::move(sections)) {}

size_t ChangeDesc::length() const {
    size_t total = 0;
    for (size_t i = 0; i + 1 < sections_.size(); i += 2) {
        total += static_cast<size_t>(sections_[i]);
    }
    return total;
}

size_t ChangeDesc::newLength() const {
    size_t total = 0;
    for (size_t i = 0; i + 1 < sections_.size(); i += 2) {
        const int64_t ins = sections_[i + 1];
        total += static_cast<size_t>(ins < 0 ? sections_[i] : ins);
    }
    return total;
}

bool ChangeDesc::empty() const {
    return sections_.empty() || (sections_.size() == 2 && sections_[1] < 0);
}

ChangeDesc ChangeDesc::invertedDesc() const {
    std::vector<int64_t> inv;
    inv.reserve(sections_.size());
    for (size_t i = 0; i + 1 < sections_.size(); i += 2) {
        const int64_t len = sections_[i];
        const int64_t ins = sections_[i + 1];
        if (ins < 0) {
            inv.push_back(len);
            inv.push_back(ins);
        } else {
            inv.push_back(ins);
            inv.push_back(len);
        }
    }
    return ChangeDesc(std::move(inv));
}

ChangeDesc ChangeDesc::composeDesc(const ChangeDesc& other) const {
    if (empty()) return other;
    if (other.empty()) return *this;
    std::vector<int64_t> out;
    composeImpl(sections_, nullptr, other.sections_, nullptr, out, nullptr);
    return ChangeDesc(std::move(out));
}

ChangeDesc ChangeDesc::mapDesc(const ChangeDesc& other, bool before) const {
    if (other.empty()) return *this;
    std::vector<int64_t> out;
    mapImpl(sections_, nullptr, other.sections_, before, out, nullptr);
    return ChangeDesc(std::move(out));
}

void ChangeDesc::PosMapper::rewindTo(size_t pos) {
    if (pos < posA_) {
        secIdx_ = 0;
        posA_ = 0;
        posB_ = 0;
    }
}

size_t ChangeDesc::PosMapper::mapPos(size_t pos, int assoc) {
    const auto r = mapPos(pos, assoc, MapMode::Simple);
    return r.value_or(desc_ ? desc_->newLength() : pos);
}

std::optional<size_t> ChangeDesc::PosMapper::mapPos(size_t pos, int assoc, MapMode mode) {
    if (!desc_) return pos;
    rewindTo(pos);
    const auto& secs = desc_->sections_;
    size_t idx = secIdx_;
    size_t curA = posA_;
    size_t curB = posB_;
    while (idx + 1 < secs.size()) {
        const size_t len = static_cast<size_t>(secs[idx]);
        const int64_t ins = secs[idx + 1];
        const size_t endA = curA + len;
        if (endA < pos) {
            curA = endA;
            curB += (ins < 0) ? len : static_cast<size_t>(ins);
            idx += 2;
            secIdx_ = idx;
            posA_ = curA;
            posB_ = curB;
            continue;
        }
        if (ins < 0) {
            if (endA > pos) return curB + (pos - curA);
            curB += len;
        } else {
            if (mode != MapMode::Simple && endA >= pos) {
                if ((mode == MapMode::TrackDel && curA < pos && endA > pos) ||
                    (mode == MapMode::TrackBefore && curA < pos) ||
                    (mode == MapMode::TrackAfter && endA > pos)) {
                    return std::nullopt;
                }
            }
            if (endA > pos || (endA == pos && assoc < 0 && len == 0)) {
                return (pos == curA || assoc < 0) ? curB : (curB + static_cast<size_t>(ins));
            }
            curB += static_cast<size_t>(ins);
        }
        curA = endA;
        idx += 2;
    }
    return curB;
}

bool ChangeDesc::PosMapper::touchesRange(size_t from, size_t to) {
    if (!desc_) return false;
    rewindTo(from);
    const auto& secs = desc_->sections_;
    size_t idx = secIdx_;
    size_t pos = posA_;
    size_t posB = posB_;
    while (idx + 1 < secs.size() && pos <= to) {
        const size_t len = static_cast<size_t>(secs[idx]);
        const int64_t ins = secs[idx + 1];
        const size_t end = pos + len;
        if (end < from) {
            pos = end;
            posB += (ins < 0) ? len : static_cast<size_t>(ins);
            idx += 2;
            secIdx_ = idx;
            posA_ = pos;
            posB_ = posB;
            continue;
        }
        if (ins >= 0 && pos <= to && end >= from) return true;
        pos = end;
        idx += 2;
    }
    return false;
}

size_t ChangeDesc::mapPos(size_t pos, int assoc) const {
    const auto r = mapPos(pos, assoc, MapMode::Simple);
    return r.value_or(newLength());
}

std::optional<size_t> ChangeDesc::mapPos(size_t pos, int assoc, MapMode mode) const {
    PosMapper mapper(*this);
    return mapper.mapPos(pos, assoc, mode);
}

void ChangeDesc::iterGaps(const std::function<void(size_t posA, size_t posB, size_t len)>& fn) const {
    if (!fn) return;
    size_t posA = 0;
    size_t posB = 0;
    for (size_t i = 0; i + 1 < sections_.size(); i += 2) {
        const size_t len = static_cast<size_t>(sections_[i]);
        const int64_t ins = sections_[i + 1];
        if (ins < 0) {
            fn(posA, posB, len);
            posB += len;
        } else {
            posB += static_cast<size_t>(ins);
        }
        posA += len;
    }
}

void ChangeDesc::iterChangedRanges(
    const std::function<void(size_t fromA, size_t toA, size_t fromB, size_t toB)>& fn,
    bool individual) const {
    if (!fn) return;
    size_t posA = 0;
    size_t posB = 0;
    for (size_t i = 0; i + 1 < sections_.size();) {
        const size_t len = static_cast<size_t>(sections_[i++]);
        const int64_t ins = sections_[i++];
        if (ins < 0) {
            posA += len;
            posB += len;
        } else {
            size_t endA = posA + len;
            size_t endB = posB + static_cast<size_t>(ins);
            if (!individual) {
                while (i + 1 < sections_.size() && sections_[i + 1] >= 0) {
                    endA += static_cast<size_t>(sections_[i++]);
                    endB += static_cast<size_t>(sections_[i++]);
                }
            }
            fn(posA, endA, posB, endB);
            posA = endA;
            posB = endB;
        }
    }
}

std::vector<ChangedRange> ChangeDesc::changedRanges(bool individual) const {
    std::vector<ChangedRange> out;
    iterChangedRanges(
        [&](size_t fa, size_t ta, size_t fb, size_t tb) {
            out.push_back(ChangedRange{ fa, ta, fb, tb });
        },
        individual);
    return out;
}

bool ChangeDesc::touchesRange(size_t from, size_t to) const {
    size_t pos = 0;
    for (size_t i = 0; i + 1 < sections_.size() && pos <= to; i += 2) {
        const size_t len = static_cast<size_t>(sections_[i]);
        const int64_t ins = sections_[i + 1];
        const size_t end = pos + len;
        if (ins >= 0 && pos <= to && end >= from) return true;
        pos = end;
    }
    return false;
}

// ---------------- ChangeSet ----------------

ChangeSet::ChangeSet(std::vector<int64_t> sections, std::vector<Text> inserted)
    : ChangeDesc(std::move(sections)), inserted_(std::move(inserted)) {}

ChangeSet ChangeSet::emptySet(size_t docLength) {
    std::vector<int64_t> sec;
    if (docLength > 0) {
        sec.push_back(static_cast<int64_t>(docLength));
        sec.push_back(-1);
    }
    return ChangeSet(std::move(sec), {});
}

ChangeSet ChangeSet::single(size_t from, size_t to, std::string_view insertUtf8, size_t docLength) {
    ChangeSpec sp;
    sp.from = from;
    sp.to = to;
    sp.insert.assign(insertUtf8);
    return of({ std::move(sp) }, docLength);
}

ChangeSet ChangeSet::of(const std::vector<ChangeSpec>& specs, size_t docLength) {
    if (specs.empty()) return emptySet(docLength);

    struct NormSpec {
        size_t from = 0;
        size_t to = 0;
        Text inserted;
        size_t origIdx = 0;
    };
    std::vector<NormSpec> sorted;
    sorted.reserve(specs.size());
    for (size_t i = 0; i < specs.size(); ++i) {
        const size_t f = std::min(specs[i].from, docLength);
        const size_t t = std::clamp(specs[i].to, f, docLength);
        Text ins = specs[i].insert.empty() ? Text::empty() : Text::of(specs[i].insert);
        if (f == t && ins.length() == 0) continue;
        sorted.push_back(NormSpec{ f, t, std::move(ins), i });
    }
    if (sorted.empty()) return emptySet(docLength);

    std::stable_sort(sorted.begin(), sorted.end(), [](const NormSpec& a, const NormSpec& b) {
        if (a.from != b.from) return a.from < b.from;
        if (a.to != b.to) return a.to < b.to;
        return a.origIdx < b.origIdx;
    });

    std::vector<int64_t> sections;
    std::vector<Text> inserted;
    size_t pos = 0;
    for (auto& sp : sorted) {
        const size_t f = std::max(sp.from, pos);
        const size_t t = std::max(sp.to, f);
        if (f > pos) {
            sections.push_back(static_cast<int64_t>(f - pos));
            sections.push_back(-1);
        }
        sections.push_back(static_cast<int64_t>(t - f));
        sections.push_back(static_cast<int64_t>(sp.inserted.length()));
        inserted.push_back(std::move(sp.inserted));
        pos = t;
    }
    if (pos < docLength) {
        sections.push_back(static_cast<int64_t>(docLength - pos));
        sections.push_back(-1);
    }
    return ChangeSet(std::move(sections), std::move(inserted));
}

Text ChangeSet::apply(const Text& doc) const {
    if (empty()) return doc;
    Text cur = doc;
    iterChanges(
        [&](size_t fromA, size_t toA, size_t fromB, size_t /*toB*/, const Text& ins) {
            cur = cur.replace(fromB, fromB + (toA - fromA), ins);
        },
        false);
    return cur;
}

ChangeSet ChangeSet::invert(const Text& docBefore) const {
    std::vector<int64_t> invSec;
    std::vector<Text> invIns;
    invSec.reserve(sections_.size());
    size_t pos = 0;
    for (size_t i = 0; i + 1 < sections_.size(); i += 2) {
        const size_t len = static_cast<size_t>(sections_[i]);
        const int64_t ins = sections_[i + 1];
        if (ins < 0) {
            invSec.push_back(static_cast<int64_t>(len));
            invSec.push_back(-1);
        } else {
            invSec.push_back(ins);
            invSec.push_back(static_cast<int64_t>(len));
            invIns.push_back(len > 0 ? docBefore.slice(pos, pos + len) : Text::empty());
        }
        pos += len;
    }
    return ChangeSet(std::move(invSec), std::move(invIns));
}

ChangeSet ChangeSet::compose(const ChangeSet& other) const {
    if (empty()) return other;
    if (other.empty()) return *this;
    std::vector<int64_t> outSec;
    std::vector<Text> outIns;
    composeImpl(sections_, &inserted_, other.sections_, &other.inserted_, outSec, &outIns);
    return ChangeSet(std::move(outSec), std::move(outIns));
}

ChangeSet ChangeSet::map(const ChangeDesc& other, bool before) const {
    if (other.empty()) return *this;
    std::vector<int64_t> outSec;
    std::vector<Text> outIns;
    mapImpl(sections_, &inserted_, other.sections(), before, outSec, &outIns);
    return ChangeSet(std::move(outSec), std::move(outIns));
}

void ChangeSet::iterChanges(
    const std::function<void(size_t fromA, size_t toA, size_t fromB, size_t toB, const Text& inserted)>& fn,
    bool individual) const {
    if (!fn) return;
    size_t posA = 0;
    size_t posB = 0;
    size_t insIdx = 0;
    for (size_t i = 0; i + 1 < sections_.size();) {
        const size_t len = static_cast<size_t>(sections_[i++]);
        const int64_t ins = sections_[i++];
        if (ins < 0) {
            posA += len;
            posB += len;
        } else {
            size_t endA = posA + len;
            size_t endB = posB + static_cast<size_t>(ins);
            Text text = (insIdx < inserted_.size()) ? inserted_[insIdx++] : Text::empty();
            if (!individual) {
                while (i + 1 < sections_.size() && sections_[i + 1] >= 0) {
                    endA += static_cast<size_t>(sections_[i++]);
                    endB += static_cast<size_t>(sections_[i++]);
                    if (insIdx < inserted_.size()) {
                        text = text.append(inserted_[insIdx++]);
                    }
                }
            }
            fn(posA, endA, posB, endB, text);
            posA = endA;
            posB = endB;
        }
    }
}

size_t ChangeSet::approxMemoryBytes() const {
    size_t bytes = sections_.capacity() * sizeof(int64_t) + inserted_.capacity() * sizeof(Text);
    for (const auto& t : inserted_) bytes += t.approxMemoryBytes();
    return bytes;
}

}  // namespace el::editor
