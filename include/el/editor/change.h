// 变更描述与变更集（对标 CodeMirror 6 @codemirror/state/change.ts）。
// 以紧凑整数对 (oldLen, insLen|-1) 表示编辑，支持 apply / invert / compose / mapPos。
#pragma once

#include "el/editor/text.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace el::editor {

// 位置映射删除追踪模式
enum class MapMode : uint8_t {
    Simple = 0,       // 即使原位置被删，也映射到合法新位置
    TrackDel = 1,     // 删除跨越该位置时返回 nullopt
    TrackBefore = 2,  // 该位置之前紧邻字符被删时返回 nullopt
    TrackAfter = 3,   // 该位置之后紧邻字符被删时返回 nullopt
};

// 单条原子编辑规格：[from, to) 替换为 insert（自动规范化 \r\n → \n）
struct ChangeSpec {
    size_t from = 0;
    size_t to = 0;
    std::string insert;
};

struct ChangedRange {
    size_t fromA = 0;
    size_t toA = 0;
    size_t fromB = 0;
    size_t toB = 0;
};

// 不含插入文本的轻量变更描述：用于历史映射、RangeSet 平移与装饰器追踪
class ChangeDesc {
public:
    ChangeDesc() = default;
    explicit ChangeDesc(std::vector<int64_t> sections);

    size_t length() const;
    size_t newLength() const;
    bool empty() const;

    const std::vector<int64_t>& sections() const { return sections_; }

    ChangeDesc invertedDesc() const;
    ChangeDesc composeDesc(const ChangeDesc& other) const;
    ChangeDesc mapDesc(const ChangeDesc& other, bool before = false) const;

    // assoc < 0 贴合前一个字符（插入点保持在插入前）；assoc >= 0 贴合后一个字符（随插入后移）
    size_t mapPos(size_t pos, int assoc = -1) const;
    std::optional<size_t> mapPos(size_t pos, int assoc, MapMode mode) const;

    // 单调前进游标映射器：对有序区间集合（RangeSet / 诊断 / Snippet 占位符）提供均摊 O(1) 映射
    class PosMapper {
    public:
        explicit PosMapper(const ChangeDesc& desc) : desc_(&desc) {}
        size_t mapPos(size_t pos, int assoc = -1);
        std::optional<size_t> mapPos(size_t pos, int assoc, MapMode mode);
        bool touchesRange(size_t from, size_t to);

    private:
        void rewindTo(size_t pos);
        const ChangeDesc* desc_ = nullptr;
        size_t secIdx_ = 0;
        size_t posA_ = 0;
        size_t posB_ = 0;
    };

    void iterGaps(const std::function<void(size_t posA, size_t posB, size_t len)>& fn) const;
    void iterChangedRanges(const std::function<void(size_t fromA, size_t toA, size_t fromB, size_t toB)>& fn,
                           bool individual = false) const;
    std::vector<ChangedRange> changedRanges(bool individual = false) const;
    bool touchesRange(size_t from, size_t to) const;

protected:
    // 成对存储：[oldLen0, insLen0, oldLen1, insLen1, ...]；insLen < 0 表示未变更段
    std::vector<int64_t> sections_;
};

// 携带插入文本的完整变更集：可应用到文档、求逆（用于 Undo/Redo）、与后续变更复合
class ChangeSet : public ChangeDesc {
public:
    ChangeSet() = default;
    ChangeSet(std::vector<int64_t> sections, std::vector<Text> inserted);

    static ChangeSet emptySet(size_t docLength);
    // 从一组变更规格构造（自动按 from 排序并校验区间合法性）
    static ChangeSet of(const std::vector<ChangeSpec>& specs, size_t docLength);
    static ChangeSet single(size_t from, size_t to, std::string_view insertUtf8, size_t docLength);

    const ChangeDesc& desc() const { return *this; }

    Text apply(const Text& doc) const;
    ChangeSet invert(const Text& docBefore) const;
    ChangeSet compose(const ChangeSet& other) const;
    ChangeSet map(const ChangeDesc& other, bool before = false) const;

    void iterChanges(
        const std::function<void(size_t fromA, size_t toA, size_t fromB, size_t toB, const Text& inserted)>& fn,
        bool individual = false) const;

    size_t approxMemoryBytes() const;

private:
    // 与 sections_ 中 insLen >= 0 的段按顺序对应（每个非负段存一条 Text，空插入可为 Text::empty()）
    std::vector<Text> inserted_;
};

}  // namespace el::editor
