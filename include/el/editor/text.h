// 不可变 32 叉 B-Tree UTF-8 文本绳索（对标 CodeMirror 6 @codemirror/state/text.ts）。
// 严格零平台头、零 UI 依赖、无 RTTI。所有位置偏移均为 UTF-8 字节偏移，换行统一为 '\n'。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace el::editor {

namespace detail {
struct TextNode;
}

// 一行文本的只读描述：number 为 1-based 行号，[from, to) 为不含 '\n' 的 UTF-8 字节区间
struct LineInfo {
    size_t from = 0;
    size_t to = 0;
    size_t number = 1;
    std::string text;

    size_t length() const { return to - from; }
};

// 不可变文档树：结构共享，按行/按偏移查询均为 O(log N)
class Text {
public:
    Text();
    ~Text() = default;
    Text(const Text&) = default;
    Text(Text&& other) noexcept;
    Text& operator=(const Text&) = default;
    Text& operator=(Text&& other) noexcept;

    static const Text& empty();
    // 从 UTF-8 构造（自动将 \r\n 与孤立 \r 规范化为 \n）
    static Text of(std::string_view utf8);
    // 从行数组构造（不含换行符；空数组自动归一为单空行）
    static Text ofLines(std::vector<std::string> lines);

    size_t length() const;
    size_t lines() const;
    bool isEmpty() const { return length() == 0; }

    // 1-based 行号查行（越界自动钳制到 [1, lines()]）
    LineInfo line(size_t oneBasedLine) const;
    // UTF-8 字节偏移查所在行（越界自动钳制到 [0, length()]）
    LineInfo lineAt(size_t bytePos) const;

    // 不可变区间替换与切片（不修改当前对象，返回共享未变子树的新 Text）
    Text replace(size_t from, size_t to, const Text& inserted) const;
    Text replace(size_t from, size_t to, std::string_view insertedUtf8) const;
    Text append(const Text& other) const;
    Text slice(size_t from, size_t to) const;

    std::string sliceString(size_t from, size_t to, std::string_view lineSep = "\n") const;
    std::string toString() const;
    std::vector<std::string> toLines() const;

    // 遍历 [fromLine, toLine]（1-based 闭区间）；回调返回 false 提前终止
    void forEachLine(size_t fromLine, size_t toLine, const std::function<bool(const LineInfo&)>& fn) const;

    // 指针相等快路径 + 逐行内容比对
    bool equals(const Text& other) const;
    bool operator==(const Text& other) const { return equals(other); }
    bool operator!=(const Text& other) const { return !equals(other); }

    // UTF-8 码点边界安全工具：保证位置绝不落在多字节字符中间
    size_t clampBoundary(size_t pos) const;
    size_t prevChar(size_t pos) const;
    size_t nextChar(size_t pos) const;
    uint32_t codepointAt(size_t pos, size_t* outByteLen = nullptr) const;

    // 估算内存占用（字节，供性能基准与历史护栏统计）
    size_t approxMemoryBytes() const;

private:
    explicit Text(std::shared_ptr<const detail::TextNode> root);
    std::shared_ptr<const detail::TextNode> root_;
};

}  // namespace el::editor
