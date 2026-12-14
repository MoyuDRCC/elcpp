// 不可变 32 叉 B-Tree UTF-8 文本绳索实现（对标 CodeMirror 6 text.ts，零 RTTI）。
#include "el/editor/text.h"
#include "editor_internal.h"

#include <algorithm>
#include <cassert>

namespace el::editor {

namespace detail {

constexpr size_t kBranchShift = 5;
constexpr size_t kBranch = static_cast<size_t>(1) << kBranchShift;  // 32

enum OpenFlag : uint8_t {
    kOpenNone = 0,
    kOpenFrom = 1,
    kOpenTo = 2,
};

struct TextNode {
    bool isLeaf = true;
    size_t length = 0;  // 总 UTF-8 字节数（含行间隐式 '\n'）
    size_t lines = 1;   // 总行数（恒 >= 1）
    std::vector<std::string> leafLines;                      // isLeaf == true
    std::vector<std::shared_ptr<const TextNode>> children;   // isLeaf == false
};

namespace {

size_t computeLeafLength(const std::vector<std::string>& lines) {
    if (lines.empty()) return 0;
    size_t len = lines.size() - 1;  // 行间 '\n'
    for (const auto& s : lines) len += s.size();
    return len;
}

std::shared_ptr<const TextNode> makeLeaf(std::vector<std::string> lines) {
    if (lines.empty()) lines.emplace_back();
    auto node = std::make_shared<TextNode>();
    node->isLeaf = true;
    node->lines = lines.size();
    node->length = computeLeafLength(lines);
    node->leafLines = std::move(lines);
    return node;
}

std::shared_ptr<const TextNode> makeBranch(std::vector<std::shared_ptr<const TextNode>> children,
                                           size_t totalLength) {
    auto node = std::make_shared<TextNode>();
    node->isLeaf = false;
    node->length = totalLength;
    size_t totalLines = 0;
    for (const auto& ch : children) totalLines += ch->lines;
    node->lines = totalLines;
    node->children = std::move(children);
    return node;
}

void flattenNode(const TextNode& node, std::vector<std::string>& out) {
    if (node.isLeaf) {
        for (const auto& s : node.leafLines) out.push_back(s);
    } else {
        for (const auto& ch : node.children) flattenNode(*ch, out);
    }
}

std::vector<std::string> sliceLeafLines(const std::vector<std::string>& lines, size_t from, size_t to) {
    std::vector<std::string> result;
    size_t pos = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        const size_t end = pos + line.size();
        if (end >= from && pos <= to) {
            const size_t s = from > pos ? (from - pos) : 0;
            const size_t e = to < end ? (to - pos) : line.size();
            result.emplace_back(line.substr(s, e - s));
        }
        pos = end + 1;
        if (pos > to && !result.empty()) break;
    }
    if (result.empty()) result.emplace_back();
    return result;
}

// 将 rhs 的首行拼接到 lhs 的末行，其余行依次追加
std::vector<std::string> joinLines(std::vector<std::string> lhs, const std::vector<std::string>& rhs) {
    if (lhs.empty()) return rhs;
    if (rhs.empty()) return lhs;
    lhs.back().append(rhs[0]);
    for (size_t i = 1; i < rhs.size(); ++i) {
        lhs.push_back(rhs[i]);
    }
    return lhs;
}

void splitIntoLeaves(const std::vector<std::string>& lines,
                     std::vector<std::shared_ptr<const TextNode>>& out) {
    if (lines.empty()) {
        out.push_back(makeLeaf({ std::string() }));
        return;
    }
    size_t i = 0;
    while (i < lines.size()) {
        const size_t count = std::min(kBranch, lines.size() - i);
        std::vector<std::string> chunk;
        chunk.reserve(count);
        for (size_t k = 0; k < count; ++k) chunk.push_back(lines[i + k]);
        out.push_back(makeLeaf(std::move(chunk)));
        i += count;
    }
}

void decomposeNode(const std::shared_ptr<const TextNode>& node, size_t from, size_t to,
                   std::vector<std::shared_ptr<const TextNode>>& target, uint8_t open) {
    if (node->isLeaf) {
        const bool full = (from == 0 && to >= node->length);
        std::shared_ptr<const TextNode> piece =
            full ? node : makeLeaf(sliceLeafLines(node->leafLines, from, to));
        if ((open & kOpenFrom) != 0 && !target.empty()) {
            auto prev = target.back();
            target.pop_back();
            std::vector<std::string> joined = joinLines(prev->leafLines, piece->leafLines);
            if (joined.size() <= kBranch) {
                target.push_back(makeLeaf(std::move(joined)));
            } else {
                const size_t mid = joined.size() >> 1;
                std::vector<std::string> left(joined.begin(), joined.begin() + static_cast<ptrdiff_t>(mid));
                std::vector<std::string> right(joined.begin() + static_cast<ptrdiff_t>(mid), joined.end());
                target.push_back(makeLeaf(std::move(left)));
                target.push_back(makeLeaf(std::move(right)));
            }
        } else {
            target.push_back(std::move(piece));
        }
        return;
    }

    size_t pos = 0;
    for (size_t i = 0; i < node->children.size(); ++i) {
        const auto& child = node->children[i];
        const size_t end = pos + child->length;
        if (from <= end && to >= pos) {
            const bool whole = (from <= pos && to >= end);
            const bool firstHit = (from >= pos && from <= end);
            const bool lastHit = (to >= pos && to <= end);
            const uint8_t childOpen =
                static_cast<uint8_t>((firstHit ? (open & kOpenFrom) : 0) | (lastHit ? (open & kOpenTo) : 0));
            if (whole && childOpen == 0) {
                target.push_back(child);
            } else {
                const size_t cFrom = from > pos ? (from - pos) : 0;
                const size_t cTo = to < end ? (to - pos) : child->length;
                decomposeNode(child, cFrom, cTo, target, childOpen);
            }
        }
        pos = end + 1;
        if (pos > to) break;
    }
}

std::shared_ptr<const TextNode> buildFromParts(std::vector<std::shared_ptr<const TextNode>> parts,
                                               size_t totalLength) {
    if (parts.empty()) return makeLeaf({ std::string() });
    if (parts.size() == 1) return parts[0];

    size_t totalLines = 0;
    for (const auto& p : parts) totalLines += p->lines;

    if (totalLines <= kBranch) {
        std::vector<std::string> all;
        all.reserve(totalLines);
        for (const auto& p : parts) flattenNode(*p, all);
        return makeLeaf(std::move(all));
    }

    // 1. 合并相邻的小叶子，防止高频编辑产生碎片叶子；同时展开过深的极端不平衡分支
    const size_t maxBranchLines = std::max(kBranch * 2, totalLines >> (kBranchShift - 1));
    std::vector<std::shared_ptr<const TextNode>> compact;
    compact.reserve(parts.size());

    auto pushNode = [&](const std::shared_ptr<const TextNode>& node) {
        if (!compact.empty() && compact.back()->isLeaf && node->isLeaf &&
            compact.back()->lines + node->lines <= kBranch) {
            std::vector<std::string> merged = compact.back()->leafLines;
            merged.insert(merged.end(), node->leafLines.begin(), node->leafLines.end());
            compact.back() = makeLeaf(std::move(merged));
        } else {
            compact.push_back(node);
        }
    };

    for (const auto& p : parts) {
        if (!p->isLeaf && p->lines > maxBranchLines && p->children.size() <= kBranch) {
            for (const auto& ch : p->children) pushNode(ch);
        } else {
            pushNode(p);
        }
    }

    if (compact.size() == 1) return compact[0];

    // 2. 迭代式自底向上 32 叉打包（零递归，每轮节点数严格缩减 32×，最多 4 轮覆盖百万行）
    std::vector<std::shared_ptr<const TextNode>> cur = std::move(compact);
    while (cur.size() > kBranch) {
        std::vector<std::shared_ptr<const TextNode>> next;
        next.reserve((cur.size() + kBranch - 1) / kBranch);
        size_t idx = 0;
        while (idx < cur.size()) {
            const size_t remain = cur.size() - idx;
            // 避免末尾出现孤立单节点，均匀切分最后两组
            const size_t cnt = (remain > kBranch && remain < kBranch + (kBranch >> 1))
                                   ? (remain >> 1)
                                   : std::min(kBranch, remain);
            std::vector<std::shared_ptr<const TextNode>> grp;
            grp.reserve(cnt);
            size_t gLen = 0;
            for (size_t k = 0; k < cnt; ++k) {
                if (k > 0) gLen += 1;
                gLen += cur[idx + k]->length;
                grp.push_back(std::move(cur[idx + k]));
            }
            next.push_back(cnt == 1 ? std::move(grp[0]) : makeBranch(std::move(grp), gLen));
            idx += cnt;
        }
        cur = std::move(next);
    }

    if (cur.size() == 1) return cur[0];
    return makeBranch(std::move(cur), totalLength);
}

struct BorrowedLine {
    size_t from = 0;
    size_t to = 0;
    size_t number = 1;
    std::string_view text;
};

BorrowedLine lineViewInner(const TextNode& node, size_t target, bool byLineNumber, size_t lineNum, size_t offset) {
    if (node.isLeaf) {
        for (size_t i = 0; i < node.leafLines.size(); ++i) {
            const std::string& s = node.leafLines[i];
            const size_t end = offset + s.size();
            if ((byLineNumber ? lineNum : end) >= target || i + 1 == node.leafLines.size()) {
                return BorrowedLine{ offset, end, lineNum, s };
            }
            offset = end + 1;
            ++lineNum;
        }
        return BorrowedLine{ offset, offset, lineNum, {} };
    }
    for (size_t i = 0; i < node.children.size(); ++i) {
        const auto& ch = node.children[i];
        const size_t endOffset = offset + ch->length;
        const size_t endLine = lineNum + ch->lines - 1;
        if ((byLineNumber ? endLine : endOffset) >= target || i + 1 == node.children.size()) {
            return lineViewInner(*ch, target, byLineNumber, lineNum, offset);
        }
        offset = endOffset + 1;
        lineNum = endLine + 1;
    }
    return BorrowedLine{ offset, offset, lineNum, {} };
}

struct LeafLineCursor {
    struct Frame {
        const TextNode* node = nullptr;
        size_t idx = 0;
    };
    std::vector<Frame> stack;

    explicit LeafLineCursor(const TextNode* root) {
        if (!root) return;
        const TextNode* cur = root;
        while (cur && !cur->isLeaf) {
            if (cur->children.empty()) return;
            stack.push_back(Frame{ cur, 0 });
            cur = cur->children[0].get();
        }
        if (cur && !cur->leafLines.empty()) {
            stack.push_back(Frame{ cur, 0 });
        }
    }

    bool valid() const { return !stack.empty(); }

    std::string_view current() const {
        const Frame& top = stack.back();
        return top.node->leafLines[top.idx];
    }

    void next() {
        if (stack.empty()) return;
        Frame& leaf = stack.back();
        if (leaf.idx + 1 < leaf.node->leafLines.size()) {
            ++leaf.idx;
            return;
        }
        stack.pop_back();
        while (!stack.empty()) {
            Frame& branch = stack.back();
            if (branch.idx + 1 < branch.node->children.size()) {
                ++branch.idx;
                const TextNode* cur = branch.node->children[branch.idx].get();
                while (cur && !cur->isLeaf) {
                    if (cur->children.empty()) {
                        stack.clear();
                        return;
                    }
                    stack.push_back(Frame{ cur, 0 });
                    cur = cur->children[0].get();
                }
                if (cur && !cur->leafLines.empty()) {
                    stack.push_back(Frame{ cur, 0 });
                }
                return;
            }
            stack.pop_back();
        }
    }
};

LineInfo lineInner(const TextNode& node, size_t target, bool byLineNumber, size_t lineNum, size_t offset) {
    const BorrowedLine b = lineViewInner(node, target, byLineNumber, lineNum, offset);
    return LineInfo{ b.from, b.to, b.number, std::string(b.text) };
}

void sliceStringInner(const TextNode& node, size_t from, size_t to, size_t baseOffset,
                      std::string_view lineSep, std::string& out) {
    if (node.isLeaf) {
        size_t pos = baseOffset;
        for (size_t i = 0; i < node.leafLines.size(); ++i) {
            const std::string& s = node.leafLines[i];
            const size_t end = pos + s.size();
            if (pos > from && pos <= to && i > 0) {
                out.append(lineSep);
            }
            if (from < end && to > pos) {
                const size_t a = from > pos ? (from - pos) : 0;
                const size_t b = to < end ? (to - pos) : s.size();
                out.append(s.data() + a, b - a);
            }
            pos = end + 1;
            if (pos > to) break;
        }
        return;
    }

    size_t pos = baseOffset;
    for (size_t i = 0; i < node.children.size(); ++i) {
        const auto& ch = node.children[i];
        const size_t end = pos + ch->length;
        if (i > 0 && pos > from && pos <= to) {
            out.append(lineSep);
        }
        if (from <= end && to >= pos) {
            sliceStringInner(*ch, from, to, pos, lineSep, out);
        }
        pos = end + 1;
        if (pos > to) break;
    }
}

bool forEachLineInner(const TextNode& node, size_t fromLine, size_t toLine, size_t lineNum,
                      size_t offset, const std::function<bool(const LineInfo&)>& fn) {
    const size_t nodeEndLine = lineNum + node.lines - 1;
    if (nodeEndLine < fromLine || lineNum > toLine) return true;
    if (node.isLeaf) {
        for (size_t i = 0; i < node.leafLines.size(); ++i) {
            const std::string& s = node.leafLines[i];
            const size_t end = offset + s.size();
            if (lineNum >= fromLine && lineNum <= toLine) {
                LineInfo info{ offset, end, lineNum, s };
                if (!fn(info)) return false;
            }
            offset = end + 1;
            ++lineNum;
            if (lineNum > toLine) return true;
        }
        return true;
    }
    for (const auto& ch : node.children) {
        if (!forEachLineInner(*ch, fromLine, toLine, lineNum, offset, fn)) return false;
        offset += ch->length + 1;
        lineNum += ch->lines;
        if (lineNum > toLine) break;
    }
    return true;
}

size_t approxBytesInner(const TextNode& node) {
    size_t total = sizeof(TextNode);
    if (node.isLeaf) {
        total += node.leafLines.capacity() * sizeof(std::string);
        for (const auto& s : node.leafLines) {
            if (s.capacity() > 15) total += s.capacity();
        }
    } else {
        total += node.children.capacity() * sizeof(std::shared_ptr<const TextNode>);
        for (const auto& ch : node.children) total += approxBytesInner(*ch);
    }
    return total;
}

}  // namespace
}  // namespace detail

Text::Text() : root_(empty().root_) {}

Text::Text(std::shared_ptr<const detail::TextNode> root)
    : root_(root ? std::move(root) : empty().root_) {}

Text::Text(Text&& other) noexcept : root_(other.root_ ? std::move(other.root_) : empty().root_) {
    other.root_ = empty().root_;
}

Text& Text::operator=(Text&& other) noexcept {
    if (this != &other) {
        root_ = other.root_ ? std::move(other.root_) : empty().root_;
        other.root_ = empty().root_;
    }
    return *this;
}

const Text& Text::empty() {
    static const Text kEmpty(detail::makeLeaf({ std::string() }));
    return kEmpty;
}

Text Text::of(std::string_view utf8) {
    if (utf8.empty()) return empty();
    std::vector<std::string> lines;
    size_t start = 0;
    for (size_t i = 0; i < utf8.size(); ++i) {
        const char c = utf8[i];
        if (c == '\r' || c == '\n') {
            lines.emplace_back(utf8.data() + start, i - start);
            if (c == '\r' && i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
            start = i + 1;
        }
    }
    lines.emplace_back(utf8.data() + start, utf8.size() - start);
    return ofLines(std::move(lines));
}

Text Text::ofLines(std::vector<std::string> lines) {
    if (lines.empty() || (lines.size() == 1 && lines[0].empty())) return empty();
    if (lines.size() <= detail::kBranch) {
        return Text(detail::makeLeaf(std::move(lines)));
    }
    size_t totalLen = lines.size() - 1;
    for (const auto& s : lines) totalLen += s.size();
    std::vector<std::shared_ptr<const detail::TextNode>> leaves;
    leaves.reserve((lines.size() + detail::kBranch - 1) / detail::kBranch);
    detail::splitIntoLeaves(lines, leaves);
    return Text(detail::buildFromParts(std::move(leaves), totalLen));
}

size_t Text::length() const { return root_ ? root_->length : 0; }
size_t Text::lines() const { return root_ ? root_->lines : 1; }

LineInfo Text::line(size_t oneBasedLine) const {
    const size_t total = lines();
    const size_t clamped = std::clamp<size_t>(oneBasedLine, 1, total);
    return detail::lineInner(*root_, clamped, true, 1, 0);
}

LineInfo Text::lineAt(size_t bytePos) const {
    const size_t clamped = std::min(bytePos, length());
    return detail::lineInner(*root_, clamped, false, 1, 0);
}

Text Text::replace(size_t from, size_t to, const Text& inserted) const {
    const size_t len = length();
    from = std::min(from, len);
    to = std::clamp(to, from, len);
    if (from == to && inserted.length() == 0) return *this;

    // 单叶子快路径
    if (root_->isLeaf && inserted.root_->isLeaf) {
        std::vector<std::string> pre = detail::sliceLeafLines(root_->leafLines, 0, from);
        if (inserted.length() > 0) {
            pre = detail::joinLines(std::move(pre), inserted.root_->leafLines);
        }
        std::vector<std::string> suf = detail::sliceLeafLines(root_->leafLines, to, len);
        std::vector<std::string> merged = detail::joinLines(std::move(pre), suf);
        return ofLines(std::move(merged));
    }

    std::vector<std::shared_ptr<const detail::TextNode>> parts;
    detail::decomposeNode(root_, 0, from, parts, detail::kOpenTo);
    if (inserted.length() > 0) {
        detail::decomposeNode(inserted.root_, 0, inserted.length(), parts,
                              detail::kOpenFrom | detail::kOpenTo);
    }
    detail::decomposeNode(root_, to, len, parts, detail::kOpenFrom);
    const size_t newLen = len - (to - from) + inserted.length();
    if (newLen == 0) return empty();
    return Text(detail::buildFromParts(std::move(parts), newLen));
}

Text Text::replace(size_t from, size_t to, std::string_view insertedUtf8) const {
    return replace(from, to, Text::of(insertedUtf8));
}

Text Text::append(const Text& other) const {
    if (other.length() == 0) return *this;
    if (length() == 0) return other;
    return replace(length(), length(), other);
}

Text Text::slice(size_t from, size_t to) const {
    const size_t len = length();
    from = std::min(from, len);
    to = std::clamp(to, from, len);
    if (from == 0 && to == len) return *this;
    if (from == to) return empty();
    std::vector<std::shared_ptr<const detail::TextNode>> parts;
    detail::decomposeNode(root_, from, to, parts, detail::kOpenNone);
    return Text(detail::buildFromParts(std::move(parts), to - from));
}

std::string Text::sliceString(size_t from, size_t to, std::string_view lineSep) const {
    const size_t len = length();
    from = std::min(from, len);
    to = std::clamp(to, from, len);
    if (from >= to) return {};
    std::string out;
    out.reserve(to - from);
    detail::sliceStringInner(*root_, from, to, 0, lineSep, out);
    return out;
}

std::string Text::toString() const {
    return sliceString(0, length(), "\n");
}

std::vector<std::string> Text::toLines() const {
    std::vector<std::string> out;
    out.reserve(lines());
    detail::flattenNode(*root_, out);
    return out;
}

void Text::forEachLine(size_t fromLine, size_t toLine, const std::function<bool(const LineInfo&)>& fn) const {
    if (!fn) return;
    const size_t total = lines();
    if (fromLine > total || fromLine > toLine) return;
    fromLine = std::max<size_t>(1, fromLine);
    toLine = std::min(toLine, total);
    detail::forEachLineInner(*root_, fromLine, toLine, 1, 0, fn);
}

bool Text::equals(const Text& other) const {
    if (root_ == other.root_) return true;
    if (length() != other.length() || lines() != other.lines()) return false;
    detail::LeafLineCursor ca(root_.get());
    detail::LeafLineCursor cb(other.root_.get());
    while (ca.valid() && cb.valid()) {
        if (ca.current() != cb.current()) return false;
        ca.next();
        cb.next();
    }
    return ca.valid() == cb.valid();
}

size_t Text::clampBoundary(size_t pos) const {
    const size_t len = length();
    if (pos >= len || !root_) return len;
    const detail::BorrowedLine li = detail::lineViewInner(*root_, pos, false, 1, 0);
    const size_t rel = pos - li.from;
    return li.from + detail::clampUtf8BoundaryInStr(li.text, rel);
}

size_t Text::prevChar(size_t pos) const {
    if (pos == 0 || !root_) return 0;
    const size_t len = length();
    if (pos > len) pos = len;
    const detail::BorrowedLine li = detail::lineViewInner(*root_, pos, false, 1, 0);
    if (pos == li.from) {
        return pos - 1;  // 跨过 '\n' 到上一行末尾
    }
    return li.from + detail::prevUtf8InStr(li.text, pos - li.from);
}

size_t Text::nextChar(size_t pos) const {
    const size_t len = length();
    if (pos >= len || !root_) return len;
    const detail::BorrowedLine li = detail::lineViewInner(*root_, pos, false, 1, 0);
    if (pos == li.to) {
        return std::min(len, pos + 1);  // 跨过 '\n' 到下一行行首
    }
    return li.from + detail::nextUtf8InStr(li.text, pos - li.from);
}

uint32_t Text::codepointAt(size_t pos, size_t* outByteLen) const {
    if (pos >= length() || !root_) {
        if (outByteLen) *outByteLen = 0;
        return 0;
    }
    const detail::BorrowedLine li = detail::lineViewInner(*root_, pos, false, 1, 0);
    if (pos == li.to) {
        if (outByteLen) *outByteLen = 1;
        return '\n';
    }
    return detail::decodeUtf8(li.text, pos - li.from, outByteLen);
}

size_t Text::approxMemoryBytes() const {
    return root_ ? detail::approxBytesInner(*root_) : 0;
}

}  // namespace el::editor
