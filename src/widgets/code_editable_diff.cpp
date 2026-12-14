// 可编辑双栏代码对比视图：左只读基线 + 中间 Hunk 还原操作栏（>>）+ 右实时可编辑 CodeEditor。
// 复用 EditorViewSession、HeightMap 块间隙对齐与 Myers Diff，支持同步滚屏、实时重算与 Ctrl+Z 撤销。
#include "code_editor_internal.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {
namespace {

constexpr float kEditableDiffHeaderH = 34.f;
constexpr float kEditableDiffGutterW = 36.f;
constexpr uint64_t kAlignGapBaseId = 1000u;

uint64_t fnvWide(std::wstring_view s) {
    uint64_t h = 14695981039346656037ull;
    for (wchar_t ch : s) {
        const uint32_t u = static_cast<uint32_t>(ch);
        h ^= (u & 0xFFu);
        h *= 1099511628211ull;
        h ^= ((u >> 8) & 0xFFu);
        h *= 1099511628211ull;
    }
    return h ^ static_cast<uint64_t>(s.size());
}

struct EditableDiffHunk {
    size_t hunkIndex = 0;
    editor::DiffRowKind kind = editor::DiffRowKind::Modified;
    size_t leftStartLine = 0;     // 1-based，纯新增块为 0
    size_t leftEndLine = 0;       // 1-based 闭区间末行
    size_t leftLineCount = 0;
    size_t leftAnchorAfter = 0;   // 该块之前最后一个 1-based 左行号（位于顶部时为 0）
    size_t rightStartLine = 0;    // 1-based，纯删除块为 0
    size_t rightEndLine = 0;      // 1-based 闭区间末行
    size_t rightLineCount = 0;
    size_t rightAnchorAfter = 0;  // 该块之前最后一个 1-based 右行号（位于顶部时为 0）
    std::vector<std::string> leftLines;
};

struct EditableDiffState : detail::CodeDiffTarget {
    uint64_t leftKey = 0;
    bool ignoreWhitespace = false;
    std::string language = "cpp";
    std::string leftUtf8;
    float lineHeight = 20.f;

    std::shared_ptr<editor::EditorModel> leftModel;
    std::shared_ptr<editor::EditorModel> rightModel;
    std::shared_ptr<EditorViewSession> leftSession = EditorViewSession::create();
    std::shared_ptr<EditorViewSession> rightSession = EditorViewSession::create();
    std::shared_ptr<CodeEditorController> leftCtrl = CodeEditorController::create();
    std::shared_ptr<CodeEditorController> rightCtrl = CodeEditorController::create();

    editor::DiffResult diff;
    std::vector<EditableDiffHunk> hunks;
    int activeHunkIdx = -1;
    int hoverHunkIdx = -1;
    int hoverBtnIdx = -1;
    Rect hoverBtnRect{};
    int hoverChkIdx = -1;
    bool syncingScroll = false;
    bool dirtyDiff = false;
    bool readOnly = false;
    bool showIncludeCheckboxes = false;
    uint64_t recomputeTicket = 0;
    uint64_t diffRev = 0;

    std::vector<DiffHunkButton> hunkButtons;
    std::function<void(const DiffHunkActionEvent&)> onApplyLeftToRight;
    std::function<void(const DiffHunkActionEvent&, std::wstring_view)> onHunkButtonClick;
    std::function<bool(size_t)> isLineIncluded;
    std::function<bool(const DiffHunkActionEvent&)> isHunkIncluded;
    std::function<void(size_t)> onToggleLineIncluded;
    std::function<void(const DiffHunkActionEvent&)> onToggleHunkIncluded;
    std::function<void()> onStateChanged;

    size_t diffHunkCount() const override { return hunks.size(); }
    int diffActiveHunkIndex() const override { return activeHunkIdx; }
    bool diffJumpToHunk(size_t index) override { return jumpToHunkAt(index); }
    bool diffStepHunk(int delta) override { return jumpToHunk(delta); }

    // 仅清理属于对齐占位（id >= kAlignGapBaseId）的间隙，避免影响其他内联间隙
    static void clearAlignGaps(editor::HeightMap& hm) {
        std::vector<uint64_t> toRemove;
        for (const auto& g : hm.gaps()) {
            if (g.id >= kAlignGapBaseId) toRemove.push_back(g.id);
        }
        for (uint64_t id : toRemove) hm.removeGap(id);
    }

    // 重算 Diff、提取可还原变更块、设置行背景/行内差异装饰并同步左右对齐间隙
    void recomputeDiff() {
        dirtyDiff = false;
        ++recomputeTicket;  // 取消已排队但未触发的 120ms 去抖重算
        if (!leftModel || !rightModel) return;
        const std::string rightUtf8 = rightModel->textUtf8();
        editor::DiffOptions opt;
        opt.ignoreWhitespace = ignoreWhitespace;
        diff = editor::computeDiff(leftUtf8, rightUtf8, opt);
        hunks.clear();

        std::vector<editor::DecorationRange> leftDecos;
        std::vector<editor::DecorationRange> rightDecos;
        const auto& lDoc = leftModel->doc();
        const auto& rDoc = rightModel->doc();
        const size_t lTotal = lDoc.lines();
        const size_t rTotal = rDoc.lines();

        size_t lastLeftLine = 0;
        size_t lastRightLine = 0;

        // 先按行收集背景色与行内字符级差异高亮
        for (const auto& row : diff.rows) {
            if (row.kind == editor::DiffRowKind::Equal) continue;
            if (row.leftLine > 0 && row.leftLine <= lTotal) {
                const auto li = lDoc.line(row.leftLine);
                const uint32_t bg = (row.kind == editor::DiffRowKind::Removed) ? 0x34EF4444u : 0x26E5A030u;
                leftDecos.push_back(editor::DecorationRange{ li.from, li.from, editor::Decoration::line(bg) });
                for (const auto& sp : row.leftInline) {
                    const size_t f = std::min(li.to, li.from + sp.from);
                    const size_t t = std::min(li.to, li.from + sp.to);
                    if (t > f) {
                        leftDecos.push_back(editor::DecorationRange{ f, t, editor::Decoration::mark(0, 0x55EF4444u) });
                    }
                }
            }
            if (row.rightLine > 0 && row.rightLine <= rTotal) {
                const auto ri = rDoc.line(row.rightLine);
                const uint32_t bg = (row.kind == editor::DiffRowKind::Added) ? 0x2C22C55Eu : 0x263B82F6u;
                rightDecos.push_back(editor::DecorationRange{ ri.from, ri.from, editor::Decoration::line(bg) });
                for (const auto& sp : row.rightInline) {
                    const size_t f = std::min(ri.to, ri.from + sp.from);
                    const size_t t = std::min(ri.to, ri.from + sp.to);
                    if (t > f) {
                        rightDecos.push_back(editor::DecorationRange{ f, t, editor::Decoration::mark(0, 0x5522C55Eu) });
                    }
                }
            }
        }

        // 按 hunk 提取起止行号与左侧源码，用于渲染中间 >> 按钮与对齐间隙
        size_t rowCursor = 0;
        for (size_t hi = 0; hi < diff.hunks.size(); ++hi) {
            const auto& dh = diff.hunks[hi];
            while (rowCursor < dh.startRow && rowCursor < diff.rows.size()) {
                if (diff.rows[rowCursor].leftLine > 0) lastLeftLine = diff.rows[rowCursor].leftLine;
                if (diff.rows[rowCursor].rightLine > 0) lastRightLine = diff.rows[rowCursor].rightLine;
                ++rowCursor;
            }
            EditableDiffHunk eh;
            eh.hunkIndex = hi;
            eh.leftAnchorAfter = lastLeftLine;
            eh.rightAnchorAfter = lastRightLine;
            bool hasLeft = false;
            bool hasRight = false;
            for (size_t r = dh.startRow; r < dh.endRow && r < diff.rows.size(); ++r) {
                const auto& row = diff.rows[r];
                if (row.leftLine > 0) {
                    if (!hasLeft) eh.leftStartLine = row.leftLine;
                    eh.leftEndLine = row.leftLine;
                    ++eh.leftLineCount;
                    eh.leftLines.push_back(row.leftText);
                    lastLeftLine = row.leftLine;
                    hasLeft = true;
                }
                if (row.rightLine > 0) {
                    if (!hasRight) eh.rightStartLine = row.rightLine;
                    eh.rightEndLine = row.rightLine;
                    ++eh.rightLineCount;
                    lastRightLine = row.rightLine;
                    hasRight = true;
                }
            }
            rowCursor = dh.endRow;
            if (hasLeft && hasRight) eh.kind = editor::DiffRowKind::Modified;
            else if (hasRight) eh.kind = editor::DiffRowKind::Added;
            else eh.kind = editor::DiffRowKind::Removed;
            hunks.push_back(std::move(eh));
        }

        // 左右差异高亮均写入视图独占 viewDecorations，绝不覆写共享 rightModel->customDecorations（保护 Inlay Hints 与主编辑器标签）
        auto lSt = leftSession->state();
        auto rSt = rightSession->state();
        if (lSt) lSt->viewDecorations = editor::RangeSet::of(std::move(leftDecos), true);
        if (rSt) rSt->viewDecorations = editor::RangeSet::of(std::move(rightDecos), true);

        // 通过 HeightMap 块间隙把左右不对称的新增/删除行高拉齐
        if (lSt && rSt) {
            lSt->heightMap.setLineHeight(lineHeight);
            rSt->heightMap.setLineHeight(lineHeight);
            clearAlignGaps(lSt->heightMap);
            clearAlignGaps(rSt->heightMap);
            for (size_t i = 0; i < hunks.size(); ++i) {
                const auto& h = hunks[i];
                if (h.rightLineCount > h.leftLineCount) {
                    const size_t afterLn = (h.leftEndLine > 0) ? h.leftEndLine : h.leftAnchorAfter;
                    const float gapH = static_cast<float>(h.rightLineCount - h.leftLineCount) * lineHeight;
                    lSt->heightMap.setGap(kAlignGapBaseId + i, afterLn, gapH);
                } else if (h.leftLineCount > h.rightLineCount) {
                    const size_t afterLn = (h.rightEndLine > 0) ? h.rightEndLine : h.rightAnchorAfter;
                    const float gapH = static_cast<float>(h.leftLineCount - h.rightLineCount) * lineHeight;
                    rSt->heightMap.setGap(kAlignGapBaseId + i, afterLn, gapH);
                }
            }
            // 立即同步左右高度树，避免首帧或编辑后中栏读到未更新的 rSt->heightMap
            detail::ensureEditorHeightMap(*lSt, lSt->lastCodeArea.w);
            detail::ensureEditorHeightMap(*rSt, rSt->lastCodeArea.w);
        }

        hoverHunkIdx = -1;
        hoverBtnIdx = -1;
        hoverBtnRect = Rect{};
        if (activeHunkIdx >= static_cast<int>(hunks.size())) {
            activeHunkIdx = hunks.empty() ? -1 : static_cast<int>(hunks.size()) - 1;
        }
        ++diffRev;
        if (onStateChanged) onStateChanged();
        requestRedraw();
    }

    void applyHunkLeftToRight(size_t idx) {
        if (idx >= hunks.size() || !rightModel) return;
        const EditableDiffHunk h = hunks[idx];
        if (onApplyLeftToRight) {
            onApplyLeftToRight(DiffHunkActionEvent{
                .hunkIndex = h.hunkIndex,
                .leftStartLine = h.leftStartLine,
                .leftLineCount = h.leftLineCount,
                .rightStartLine = h.rightStartLine > 0 ? h.rightStartLine : h.rightAnchorAfter,
                .rightLineCount = h.rightLineCount,
            });
            return;
        }
        const auto& doc = rightModel->doc();
        const size_t totalLines = doc.lines();
        std::string joined;
        for (size_t i = 0; i < h.leftLines.size(); ++i) {
            if (i > 0) joined.push_back('\n');
            joined += h.leftLines[i];
        }

        editor::ChangeSpec ch;
        if (h.rightLineCount > 0 && h.leftLineCount > 0) {
            const size_t fLn = std::clamp<size_t>(h.rightStartLine, 1, totalLines);
            const size_t tLn = std::clamp<size_t>(h.rightEndLine, fLn, totalLines);
            ch.from = doc.line(fLn).from;
            ch.to = doc.line(tLn).to;
            ch.insert = std::move(joined);
        } else if (h.rightLineCount > 0 && h.leftLineCount == 0) {
            const size_t fLn = std::clamp<size_t>(h.rightStartLine, 1, totalLines);
            const size_t tLn = std::clamp<size_t>(h.rightEndLine, fLn, totalLines);
            if (tLn < totalLines) {
                ch.from = doc.line(fLn).from;
                ch.to = doc.line(tLn + 1).from;
            } else if (fLn > 1) {
                ch.from = doc.line(fLn - 1).to;
                ch.to = doc.line(tLn).to;
            } else {
                ch.from = 0;
                ch.to = doc.length();
            }
        } else if (h.leftLineCount > 0) {
            if (doc.length() == 0) {
                ch.from = 0;
                ch.to = 0;
                ch.insert = std::move(joined);
            } else if (h.rightAnchorAfter == 0) {
                ch.from = 0;
                ch.to = 0;
                ch.insert = joined + "\n";
            } else {
                const size_t afterLn = std::clamp<size_t>(h.rightAnchorAfter, 1, totalLines);
                ch.from = doc.line(afterLn).to;
                ch.to = ch.from;
                ch.insert = "\n" + joined;
            }
        } else {
            return;
        }

        editor::TransactionSpec tr;
        tr.changes.push_back(std::move(ch));
        tr.addToHistory = true;
        tr.userEvent = "diff.revert";
        rightModel->dispatch(tr);
        recomputeDiff();
    }

    bool jumpToHunkAt(size_t idx) {
        if (dirtyDiff) recomputeDiff();
        if (idx >= hunks.size()) return false;
        activeHunkIdx = static_cast<int>(idx);
        const auto& h = hunks[idx];
        const size_t rLine = h.rightStartLine > 0 ? h.rightStartLine : std::max<size_t>(1, h.rightAnchorAfter);
        const size_t lLine = h.leftStartLine > 0 ? h.leftStartLine : std::max<size_t>(1, h.leftAnchorAfter);
        // 由右侧主编辑区主导居中滚动并通过 onScrollYChangedInternal 同步左侧，两侧仅做闪亮高亮不互相抢滚
        rightCtrl->flashLine(rLine, 600, 1400, true);
        if (auto lSt = leftSession->state(); lSt) {
            lSt->flashLine = lLine;
            lSt->flashStartMs = detail::editorMonotonicMs();
            lSt->flashHoldMs = 600;
            lSt->flashFadeMs = 1400;
            requestRedraw();
        }
        if (onStateChanged) onStateChanged();
        return true;
    }

    bool jumpToHunk(int delta) {
        if (dirtyDiff) recomputeDiff();
        if (hunks.empty()) return false;
        const int n = static_cast<int>(hunks.size());
        const int idx = (activeHunkIdx < 0 || activeHunkIdx >= n)
                            ? ((delta >= 0) ? 0 : (n - 1))
                            : (((activeHunkIdx + delta) % n + n) % n);
        return jumpToHunkAt(static_cast<size_t>(idx));
    }
};

DiffHunkActionEvent makeHunkActionEvent(const EditableDiffHunk& h) {
    return DiffHunkActionEvent{
        .hunkIndex = h.hunkIndex,
        .leftStartLine = h.leftStartLine,
        .leftLineCount = h.leftLineCount,
        .rightStartLine = h.rightStartLine > 0 ? h.rightStartLine : h.rightAnchorAfter,
        .rightLineCount = h.rightLineCount,
    };
}

struct HunkGutterVisual : VisualBase {
    std::shared_ptr<EditableDiffState> st;
    CodeEditorTheme theme;
    Color borderCol;
    Color barBg;
};

struct HunkButtonRect {
    size_t hunkIdx = 0;
    size_t btnIdx = 0;
    Rect rect;
};

struct DiffCheckRect {
    size_t hunkIdx = 0;
    size_t rightLine = 0;  // >0 时按行勾选（Partial Commit），==0 时按块勾选（纯删除块或块模式）
    Rect rect;
    bool checked = true;
};

constexpr float kPartialCheckStripW = 22.f;

float computeEditableDiffGutterWidth(size_t customBtnCount, bool showCheckboxes, bool readOnly) {
    float btnW = kEditableDiffGutterW;
    if (customBtnCount > 0) {
        const size_t n = std::min<size_t>(3, customBtnCount);
        btnW = (n == 1) ? 32.f : (n == 2 ? 52.f : 74.f);
    } else if (readOnly && showCheckboxes) {
        btnW = 4.f;
    }
    return btnW + (showCheckboxes ? kPartialCheckStripW : 0.f);
}

float hunkTopYInPane(const std::shared_ptr<detail::CodeEditorViewState>& pane, size_t startLine, size_t anchorAfter,
                     float fallbackLh) {
    if (!pane || !pane->model) return 0.f;
    if (startLine > 0) {
        const size_t vis = pane->heightMap.visualLineForLogical(startLine);
        return detail::kEditorPadY + pane->heightMap.yForVisualLine(vis) - pane->scrollY;
    }
    if (anchorAfter > 0) {
        const size_t vis = pane->heightMap.visualLineForLogical(anchorAfter);
        return detail::kEditorPadY + pane->heightMap.yForVisualLine(vis) + fallbackLh - pane->scrollY;
    }
    return detail::kEditorPadY - pane->scrollY;
}

std::vector<HunkButtonRect> computeHunkButtons(const EditableDiffState& st, const Rect& bounds) {
    std::vector<HunkButtonRect> out;
    auto lSt = st.leftSession->state();
    if (!lSt) return out;
    const float btnAreaW = std::max(0.f, bounds.w - (st.showIncludeCheckboxes ? kPartialCheckStripW : 0.f));
    const size_t customCount = std::min<size_t>(3, st.hunkButtons.size());
    const float btnH = 18.f;
    if (customCount == 0) {
        if (st.readOnly || btnAreaW < 24.f) return out;
        const float btnW = 24.f;
        const float bx = bounds.x + std::round((btnAreaW - btnW) * 0.5f);
        for (size_t i = 0; i < st.hunks.size(); ++i) {
            const auto& h = st.hunks[i];
            const float topY = bounds.y + hunkTopYInPane(lSt, h.leftStartLine, h.leftAnchorAfter, st.lineHeight);
            if (topY + btnH < bounds.y - 4.f || topY > bounds.bottom() + 4.f) continue;
            out.push_back(HunkButtonRect{ i, 0, Rect{ bx, topY + 1.f, btnW, btnH } });
        }
        return out;
    }
    const float btnW = 20.f;
    const float gap = 3.f;
    const float groupW = static_cast<float>(customCount) * btnW + static_cast<float>(customCount - 1) * gap;
    const float startX = bounds.x + std::round((btnAreaW - groupW) * 0.5f);
    for (size_t i = 0; i < st.hunks.size(); ++i) {
        const auto& h = st.hunks[i];
        const float topY = bounds.y + hunkTopYInPane(lSt, h.leftStartLine, h.leftAnchorAfter, st.lineHeight);
        if (topY + btnH < bounds.y - 4.f || topY > bounds.bottom() + 4.f) continue;
        for (size_t b = 0; b < customCount; ++b) {
            const float bx = startX + static_cast<float>(b) * (btnW + gap);
            out.push_back(HunkButtonRect{ i, b, Rect{ bx, topY + 1.f, btnW, btnH } });
        }
    }
    return out;
}

std::vector<DiffCheckRect> computeLineCheckboxes(const EditableDiffState& st, const Rect& bounds) {
    std::vector<DiffCheckRect> out;
    if (!st.showIncludeCheckboxes) return out;
    auto rSt = st.rightSession->state();
    if (!rSt) return out;
    constexpr float boxSz = 13.f;
    const float bx = bounds.right() - kPartialCheckStripW + std::round((kPartialCheckStripW - boxSz) * 0.5f);
    for (size_t hi = 0; hi < st.hunks.size(); ++hi) {
        const auto& h = st.hunks[hi];
        if (h.rightLineCount > 0 && st.onToggleLineIncluded) {
            for (size_t ln = h.rightStartLine; ln <= h.rightEndLine; ++ln) {
                const float topY = bounds.y + hunkTopYInPane(rSt, ln, 0, st.lineHeight) +
                                   std::round((st.lineHeight - boxSz) * 0.5f);
                if (topY + boxSz < bounds.y - 4.f || topY > bounds.bottom() + 4.f) continue;
                const bool chk = st.isLineIncluded ? st.isLineIncluded(ln) : true;
                out.push_back(DiffCheckRect{ hi, ln, Rect{ bx, topY, boxSz, boxSz }, chk });
            }
        } else if (st.onToggleHunkIncluded) {
            const float topY = bounds.y + hunkTopYInPane(rSt, h.rightStartLine, h.rightAnchorAfter, st.lineHeight) +
                               std::round((st.lineHeight - boxSz) * 0.5f);
            if (topY + boxSz < bounds.y - 4.f || topY > bounds.bottom() + 4.f) continue;
            const bool chk = st.isHunkIncluded
                                 ? st.isHunkIncluded(makeHunkActionEvent(h))
                                 : ((h.rightStartLine > 0 && st.isLineIncluded) ? st.isLineIncluded(h.rightStartLine) : false);
            out.push_back(DiffCheckRect{ hi, 0, Rect{ bx, topY, boxSz, boxSz }, chk });
        }
    }
    return out;
}

void drawHunkGutter(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const HunkGutterVisual*>(raw);
    const Rect b = v.bounds;
    c.fillRect(b, v.theme.gutterBg);
    c.fillRect(Rect{ b.x, b.y, 1.f, b.h }, v.borderCol);
    c.fillRect(Rect{ b.right() - 1.f, b.y, 1.f, b.h }, v.borderCol);
    if (!v.st) return;

    c.pushClip(b);
    auto lSt = v.st->leftSession->state();
    auto rSt = v.st->rightSession->state();
    // 首帧或切换模型时右栏编辑器尚未 paint，先保证左右 heightMap 与 Hunk 行坐标一致
    if (lSt && lSt->model) detail::ensureEditorHeightMap(*lSt, std::max(120.f, lSt->lastCodeArea.w));
    if (rSt && rSt->model) detail::ensureEditorHeightMap(*rSt, std::max(120.f, rSt->lastCodeArea.w));
    const float lh = v.st->lineHeight;

    FontSpec bf = Tok::font(Tk::kFontBase);
    bf.size = 11.f;
    bf.weight = 700;

    // 先为可见变更块绘制连贯背景带（避免多按钮时重复叠加色带）
    for (size_t i = 0; i < v.st->hunks.size(); ++i) {
        const auto& h = v.st->hunks[i];
        const float lTop = b.y + hunkTopYInPane(lSt, h.leftStartLine, h.leftAnchorAfter, lh);
        const float rTop = b.y + hunkTopYInPane(rSt, h.rightStartLine, h.rightAnchorAfter, lh);
        const float bandH = std::max(lh, static_cast<float>(std::max(h.leftLineCount, h.rightLineCount)) * lh);
        const float yMin = std::min(lTop, rTop);
        if (yMin + bandH < b.y - 4.f || yMin > b.bottom() + 4.f) continue;
        Color bandCol = Color(0x283B82F6u);
        if (h.kind == editor::DiffRowKind::Added) bandCol = Color(0x2822C55Eu);
        else if (h.kind == editor::DiffRowKind::Removed) bandCol = Color(0x2CEF4444u);
        c.fillRect(Rect{ b.x + 1.f, yMin, std::max(0.f, b.w - 2.f), bandH }, bandCol);
    }

    const bool hasCustomBtns = !v.st->hunkButtons.empty();
    const auto btns = computeHunkButtons(*v.st, b);
    for (const auto& hb : btns) {
        const auto& h = v.st->hunks[hb.hunkIdx];
        Color accentCol = Color(0xFF60A5FAu);
        if (h.kind == editor::DiffRowKind::Added) accentCol = Color(0xFF4ADE80u);
        else if (h.kind == editor::DiffRowKind::Removed) accentCol = Color(0xFFF87171u);

        const bool hovered = (static_cast<int>(hb.hunkIdx) == v.st->hoverHunkIdx &&
                              static_cast<int>(hb.btnIdx) == v.st->hoverBtnIdx);
        const bool active = (static_cast<int>(hb.hunkIdx) == v.st->activeHunkIdx);
        const Color pillBg = hovered ? accentCol.withAlpha(0.28f)
                                     : (active ? accentCol.withAlpha(0.18f) : v.theme.background.withAlpha(0.85f));
        const Color pillBorder = (hovered || active) ? accentCol : v.borderCol;
        const Color fg = hovered ? v.theme.plain : accentCol;
        c.fillRoundRect(hb.rect, 4.f, pillBg);
        c.strokeRoundRect(hb.rect, 4.f, pillBorder, 1.f);
        if (hasCustomBtns && hb.btnIdx < v.st->hunkButtons.size() &&
            !v.st->hunkButtons[hb.btnIdx].iconName.empty()) {
            c.drawSvg(SvgRef{ v.st->hunkButtons[hb.btnIdx].iconName.c_str() }, hb.rect.inset(3.f), fg);
        } else {
            paintText(c, L"\u00BB", bf, hb.rect, fg, Align::Center, false, false);
        }
    }

    // Partial Commit 变更行/块勾选框
    const auto chks = computeLineCheckboxes(*v.st, b);
    if (!chks.empty()) {
        const Color chkAccent = Tok::color(Tk::kColorPrimary);
        for (size_t ci = 0; ci < chks.size(); ++ci) {
            const auto& dc = chks[ci];
            const bool hov = (static_cast<int>(ci) == v.st->hoverChkIdx);
            if (dc.checked) {
                c.fillRoundRect(dc.rect, 3.f, hov ? chkAccent.mix(Color(0xFFFFFFFFu), 0.14f) : chkAccent);
                const Point p1{ dc.rect.x + 2.8f, dc.rect.y + 6.7f };
                const Point p2{ dc.rect.x + 5.6f, dc.rect.y + 9.4f };
                const Point p3{ dc.rect.x + 10.2f, dc.rect.y + 3.6f };
                c.drawLine(p1, p2, Color(0xFFFFFFFFu), 1.6f);
                c.drawLine(p2, p3, Color(0xFFFFFFFFu), 1.6f);
            } else {
                c.fillRoundRect(dc.rect, 3.f, v.theme.background.withAlpha(0.90f));
                c.strokeRoundRect(dc.rect, 3.f, hov ? chkAccent : v.borderCol, 1.2f);
            }
        }
    }
    c.popClip();
}

void emitEditablePaneTitle(std::wstring_view title, Color bg, Color border) {
    Row(Mod().fixedHeight(26.f).fillMaxWidth().padding(10.f, 0.f).background(bg).alignItems(Align::Center), [&] {
        FontSpec f = Tok::font(Tk::kFontBase);
        f.size = Tok::number(Tk::kFontSizeXs);
        f.weight = 600;
        Text(TextProps{ .content = title, .color = Tk::kColorTextPrimary, .ellipsis = true, .wrap = false, .fontSpec = &f });
    });
    Box(Mod().fixedHeight(1.f).fillMaxWidth().background(border));
}

}  // namespace

void CodeEditableDiffView(const CodeEditableDiffProps& props, Modifier m) {
    auto st = UseMemo<std::shared_ptr<EditableDiffState>>(0, [] { return std::make_shared<EditableDiffState>(); });
    if (props.controller) props.controller->bindTarget(st);
    auto rev = UseState<uint64_t>(0);
    (void)rev.get();

    const std::wstring_view langW = props.language ? std::wstring_view(props.language) : std::wstring_view(L"cpp");
    const std::string langUtf8 = el::detail::wideToUtf8(langW);
    const uint64_t lKey = fnvWide(props.leftText) ^ (fnvWide(langW) << 1) ^ (props.ignoreWhitespace ? 0x9E3779B9u : 0u);

    st->lineHeight = std::max(12.f, props.lineHeight);
    st->readOnly = props.readOnly;
    st->showIncludeCheckboxes = props.showIncludeCheckboxes;
    st->onApplyLeftToRight = props.onApplyLeftToRight;
    st->onHunkButtonClick = props.onHunkButtonClick;
    st->isLineIncluded = props.isLineIncluded;
    st->isHunkIncluded = props.isHunkIncluded;
    st->onToggleLineIncluded = props.onToggleLineIncluded;
    st->onToggleHunkIncluded = props.onToggleHunkIncluded;
    if (props.hunkButtons) {
        const size_t n = std::min<size_t>(3, props.hunkButtons->size());
        st->hunkButtons.assign(props.hunkButtons->begin(), props.hunkButtons->begin() + static_cast<std::ptrdiff_t>(n));
    } else {
        st->hunkButtons.clear();
    }
    st->onStateChanged = [rev]() mutable { rev.set(rev.peek() + 1); };

    bool needRecompute = false;
    if (!st->rightModel || (props.rightModel && st->rightModel != props.rightModel)) {
        if (props.rightModel) {
            st->rightModel = props.rightModel;
        } else {
            editor::EditorConfig rwCfg;
            rwCfg.language = langUtf8;
            rwCfg.tabSize = props.tabSize;
            rwCfg.readOnly = false;
            st->rightModel = std::make_shared<editor::EditorModel>("", rwCfg);
        }
        needRecompute = true;
    }

    if (!st->leftModel || st->leftKey != lKey) {
        st->leftKey = lKey;
        st->ignoreWhitespace = props.ignoreWhitespace;
        st->language = langUtf8;
        st->leftUtf8 = el::detail::wideToUtf8(props.leftText);
        editor::EditorConfig roCfg;
        roCfg.language = langUtf8;
        roCfg.tabSize = props.tabSize;
        roCfg.readOnly = true;
        st->leftModel = std::make_shared<editor::EditorModel>(st->leftUtf8, roCfg);
        needRecompute = true;
    }

    // 绑定左右滚动实时联动钩子
    if (auto lSt = st->leftSession->state(); lSt) {
        std::weak_ptr<EditableDiffState> weak = st;
        lSt->onScrollYChangedInternal = [weak](float y) {
            auto s = weak.lock();
            if (!s || s->syncingScroll) return;
            s->syncingScroll = true;
            if (auto rSt = s->rightSession->state(); rSt) {
                const float maxY = std::max(0.f, rSt->heightMap.totalHeight() + detail::kEditorPadY * 2.f - rSt->lastCodeArea.h);
                rSt->scrollY = std::clamp(y, 0.f, maxY);
            }
            if (s->hoverHunkIdx != -1 || s->hoverBtnIdx != -1) {
                s->hoverHunkIdx = -1;
                s->hoverBtnIdx = -1;
                s->hoverBtnRect = Rect{};
                if (!s->hunkButtons.empty()) requestCompose();
            }
            s->syncingScroll = false;
            requestRedraw();
        };
    }
    if (auto rSt = st->rightSession->state(); rSt) {
        std::weak_ptr<EditableDiffState> weak = st;
        rSt->onScrollYChangedInternal = [weak](float y) {
            auto s = weak.lock();
            if (!s || s->syncingScroll) return;
            s->syncingScroll = true;
            if (auto lSt = s->leftSession->state(); lSt) {
                const float maxY = std::max(0.f, lSt->heightMap.totalHeight() + detail::kEditorPadY * 2.f - lSt->lastCodeArea.h);
                lSt->scrollY = std::clamp(y, 0.f, maxY);
            }
            if (s->hoverHunkIdx != -1 || s->hoverBtnIdx != -1) {
                s->hoverHunkIdx = -1;
                s->hoverBtnIdx = -1;
                s->hoverBtnRect = Rect{};
                if (!s->hunkButtons.empty()) requestCompose();
            }
            s->syncingScroll = false;
            requestRedraw();
        };
    }

    // 监听右侧模型编辑，120ms 防抖自动刷新差异高亮与对齐间隙；卸载时仅清理视图独占高亮，不触碰共享模型装饰
    UseEffectCleanup(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(st->rightModel.get())),
                     [st]() -> std::function<void()> {
                         auto model = st->rightModel;
                         if (!model) return {};
                         std::weak_ptr<EditableDiffState> weak = st;
                         const uint64_t tok = model->addChangeListener(
                             [weak](const editor::EditorModel&, const editor::ChangeDesc*) {
                                 auto s = weak.lock();
                                 if (!s) return;
                                 s->dirtyDiff = true;
                                 const uint64_t ticket = ++s->recomputeTicket;
                                 postDelayed(0.12, [weak, ticket]() {
                                     auto s2 = weak.lock();
                                     if (!s2 || s2->recomputeTicket != ticket) return;
                                     s2->recomputeDiff();
                                 });
                             });
                         return [model, tok, weak]() {
                             model->removeChangeListener(tok);
                             if (auto s = weak.lock()) {
                                 if (auto rSt = s->rightSession ? s->rightSession->state() : nullptr) {
                                     rSt->viewDecorations = editor::RangeSet::empty();
                                 }
                             }
                         };
                     });

    if (needRecompute) {
        st->recomputeDiff();
    }

    const CodeEditorTheme theme = props.theme ? *props.theme : defaultCodeEditorTheme(Theme::current().dark());
    const Color borderCol = Tok::color(Tk::kColorBorderBase);
    const Color barBg = Tok::color(Tk::kColorBgCard);
    const auto& loc = locale();

    Modifier rootMod = std::move(m).clipContent();
    if (props.framed) rootMod.border(borderCol, 1.f).radius(Tok::number(Tk::kRadiusMd));

    Column(std::move(rootMod), [&] {
        if (props.showHeader) {
            Row(Mod().fixedHeight(kEditableDiffHeaderH).fillMaxWidth().background(barBg).padding(10.f, 0.f)
                     .alignItems(Align::Center).gapSize(8.f),
                [&] {
                    FontSpec bf = Tok::font(Tk::kFontBase);
                    bf.size = Tok::number(Tk::kFontSizeXs);
                    bf.weight = 600;
                    const std::wstring stats = L"+" + std::to_wstring(st->diff.addedLines) + L"  -" +
                                               std::to_wstring(st->diff.removedLines) + L"  ~" +
                                               std::to_wstring(st->diff.modifiedLines) + L"  (" +
                                               std::to_wstring(st->hunks.size()) + L")";
                    Text(TextProps{ .content = stats, .color = Tk::kColorTextSecondary, .fontSpec = &bf });
                    Box(Mod().growWeight(1.f));
                    Button(ButtonProps{
                        .label = loc.diffPrevChange,
                        .size = ControlSize::Sm,
                        .disabled = st->hunks.empty(),
                        .onClick = [st]() { st->jumpToHunk(-1); },
                    });
                    Button(ButtonProps{
                        .label = loc.diffNextChange,
                        .size = ControlSize::Sm,
                        .disabled = st->hunks.empty(),
                        .onClick = [st]() { st->jumpToHunk(1); },
                    });
                });
            Box(Mod().fixedHeight(1.f).fillMaxWidth().background(borderCol));
        }

        // 双栏编辑主体：Left（只读）| Hunk Gutter（>>）| Right（可编辑）
        Row(Mod().growWeight(1.f).fillMaxWidth().clipContent(), [&] {
            Column(Mod().growWeight(1.f).fillMaxHeight().clipContent(), [&] {
                emitEditablePaneTitle(props.leftTitle ? props.leftTitle : L"HEAD", barBg, borderCol);
                CodeEditor(CodeEditorProps{
                    .model = st->leftModel,
                    .language = props.language,
                    .fontFamily = props.fontFamily,
                    .fontSize = props.fontSize,
                    .lineHeight = props.lineHeight,
                    .framed = false,
                    .readOnly = true,
                    .showLineNumbers = props.showLineNumbers,
                    .showFoldGutter = false,
                    .tabSize = props.tabSize,
                    .theme = props.theme,
                    .controller = st->leftCtrl,
                    .session = st->leftSession,
                    .onKeyDown = [st](const Event& ev, CodeEditorController&) -> bool {
                        if (ev.vk == Key::kF7 && !ev.ctrl && !ev.alt) {
                            st->jumpToHunk(ev.shift ? -1 : 1);
                            return true;
                        }
                        return false;
                    },
                }, Mod().growWeight(1.f).fillMaxWidth());
            });

            const float gutterW = computeEditableDiffGutterWidth(
                st->hunkButtons.size(), props.showIncludeCheckboxes, props.readOnly);
            Column(Mod().fixedWidth(gutterW).fillMaxHeight().clipContent(), [&] {
                Box(Mod().fixedHeight(27.f).fillMaxWidth().background(barBg));
                auto gVis = std::make_shared<HunkGutterVisual>();
                gVis->st = st;
                gVis->theme = theme;
                gVis->borderCol = borderCol;
                gVis->barBg = barBg;

                EmitSpec gSpec;
                gSpec.kind = ComponentKind::CodeDiff;
                gSpec.visual = gVis;
                gSpec.draw = drawHunkGutter;
                gSpec.hitTestable = true;
                gSpec.onEvent = [st, gVis](Event& e) -> bool {
                    if (e.type == EventType::PointerMove) {
                        const auto btns = computeHunkButtons(*st, gVis->bounds);
                        const auto chks = computeLineCheckboxes(*st, gVis->bounds);
                        int hitHunk = -1;
                        int hitBtn = -1;
                        int hitChk = -1;
                        Rect hitRect{};
                        for (size_t ci = 0; ci < chks.size(); ++ci) {
                            if (chks[ci].rect.contains(e.windowPos)) {
                                hitChk = static_cast<int>(ci);
                                break;
                            }
                        }
                        if (hitChk < 0) {
                            for (const auto& hb : btns) {
                                if (hb.rect.contains(e.windowPos)) {
                                    hitHunk = static_cast<int>(hb.hunkIdx);
                                    hitBtn = static_cast<int>(hb.btnIdx);
                                    hitRect = hb.rect;
                                    break;
                                }
                            }
                        }
                        window().setCursor((hitHunk >= 0 || hitChk >= 0) ? CursorShape::Hand : CursorShape::Arrow);
                        if (hitHunk != st->hoverHunkIdx || hitBtn != st->hoverBtnIdx || hitChk != st->hoverChkIdx) {
                            st->hoverHunkIdx = hitHunk;
                            st->hoverBtnIdx = hitBtn;
                            st->hoverBtnRect = hitRect;
                            st->hoverChkIdx = hitChk;
                            const bool hasCustomTip = !st->hunkButtons.empty();
                            if (hasCustomTip) requestCompose();
                            requestRedraw();
                        }
                        return false;
                    }
                    if (e.type == EventType::PointerLeave) {
                        if (st->hoverHunkIdx != -1 || st->hoverBtnIdx != -1 || st->hoverChkIdx != -1) {
                            st->hoverHunkIdx = -1;
                            st->hoverBtnIdx = -1;
                            st->hoverBtnRect = Rect{};
                            st->hoverChkIdx = -1;
                            if (!st->hunkButtons.empty()) requestCompose();
                            requestRedraw();
                        }
                        return false;
                    }
                    if (e.type == EventType::PointerDown && e.button == 0) {
                        // 120ms 防抖期间点击按钮或复选框先同步刷新差异，杜绝错位 hunkIndex
                        if (st->dirtyDiff) st->recomputeDiff();
                        const auto chks = computeLineCheckboxes(*st, gVis->bounds);
                        for (const auto& dc : chks) {
                            if (dc.rect.contains(e.windowPos)) {
                                if (dc.rightLine > 0 && st->onToggleLineIncluded) {
                                    invokeCopy(st->onToggleLineIncluded, dc.rightLine);
                                } else if (st->onToggleHunkIncluded && dc.hunkIdx < st->hunks.size()) {
                                    invokeCopy(st->onToggleHunkIncluded, makeHunkActionEvent(st->hunks[dc.hunkIdx]));
                                }
                                requestRedraw();
                                e.stop();
                                return true;
                            }
                        }
                        const auto btns = computeHunkButtons(*st, gVis->bounds);
                        for (const auto& hb : btns) {
                            if (hb.rect.contains(e.windowPos)) {
                                if (!st->hunkButtons.empty() && hb.btnIdx < st->hunkButtons.size()) {
                                    const DiffHunkActionEvent ev = makeHunkActionEvent(st->hunks[hb.hunkIdx]);
                                    if (st->onHunkButtonClick) {
                                        const std::wstring keyCopy = st->hunkButtons[hb.btnIdx].key;
                                        invokeCopy(st->onHunkButtonClick, ev, std::wstring_view(keyCopy));
                                    } else if (!st->readOnly) {
                                        st->applyHunkLeftToRight(hb.hunkIdx);
                                    }
                                } else if (!st->readOnly) {
                                    st->applyHunkLeftToRight(hb.hunkIdx);
                                }
                                e.stop();
                                return true;
                            }
                        }
                        return false;
                    }
                    if (e.type == EventType::Wheel) {
                        if (st->hoverHunkIdx != -1 || st->hoverBtnIdx != -1 || st->hoverChkIdx != -1) {
                            st->hoverHunkIdx = -1;
                            st->hoverBtnIdx = -1;
                            st->hoverBtnRect = Rect{};
                            st->hoverChkIdx = -1;
                            if (!st->hunkButtons.empty()) requestCompose();
                        }
                        if (auto rSt = st->rightSession->state(); rSt) {
                            const float step = e.wheel * st->lineHeight * 3.f;
                            const float maxY = std::max(
                                0.f, rSt->heightMap.totalHeight() + detail::kEditorPadY * 2.f - rSt->lastCodeArea.h);
                            rSt->scrollY = std::clamp(rSt->scrollY - step, 0.f, maxY);
                            if (rSt->onScrollYChangedInternal) rSt->onScrollYChangedInternal(rSt->scrollY);
                            requestRedraw();
                        }
                        e.stop();
                        return true;
                    }
                    return false;
                };
                Emit(gSpec, Mod().growWeight(1.f).fillMaxWidth());
            });

            Column(Mod().growWeight(1.f).fillMaxHeight().clipContent(), [&] {
                emitEditablePaneTitle(props.rightTitle ? props.rightTitle : L"Working Tree", barBg, borderCol);
                CodeEditor(CodeEditorProps{
                    .model = st->rightModel,
                    .language = props.language,
                    .fontFamily = props.fontFamily,
                    .fontSize = props.fontSize,
                    .lineHeight = props.lineHeight,
                    .framed = false,
                    .readOnly = props.readOnly,
                    .showLineNumbers = props.showLineNumbers,
                    .showFoldGutter = false,
                    .tabSize = props.tabSize,
                    .theme = props.theme,
                    .onSave = props.onSave,
                    .controller = st->rightCtrl,
                    .session = st->rightSession,
                    .onKeyDown = [st](const Event& ev, CodeEditorController&) -> bool {
                        if (ev.vk == Key::kF7 && !ev.ctrl && !ev.alt) {
                            st->jumpToHunk(ev.shift ? -1 : 1);
                            return true;
                        }
                        return false;
                    },
                    .columnSelectionMode = props.columnSelectionMode,
                    .onColumnSelectionModeChanged = props.onColumnSelectionModeChanged,
                }, Mod().growWeight(1.f).fillMaxWidth());
            });
        });
    });

    // 自定义多动作 Hunk 按钮悬停提示浮层（不裁剪、不抢点击）
    if (st->hoverHunkIdx >= 0 && static_cast<size_t>(st->hoverHunkIdx) < st->hunks.size() &&
        st->hoverBtnIdx >= 0 && static_cast<size_t>(st->hoverBtnIdx) < st->hunkButtons.size() &&
        st->hoverBtnRect.w > 0.f) {
        const std::wstring& tip = st->hunkButtons[static_cast<size_t>(st->hoverBtnIdx)].tooltip;
        if (!tip.empty()) {
            OverlaySpec ov;
            ov.z = static_cast<int32_t>(Tok::number(Tk::kZTooltip));
            ov.placement = Placement::AboveCenter;
            ov.hasAnchorRect = true;
            ov.anchorRect = st->hoverBtnRect;
            ov.dismissOnOutsideClick = false;
            ov.offset = Point{ 0.f, -4.f };

            EmitSpec box;
            box.layout = LayoutKind::Row;
            box.hitTestable = false;
            EmitOverlay(ov, box,
                        Mod().padding(Edges{ 8.f, 4.f, 8.f, 4.f }).radius(Tok::number(Tk::kRadiusSm))
                             .background(Tok::color(Tk::kColorBgCard))
                             .border(Tok::color(Tk::kColorBorderBase), 1.f),
                        [&] {
                            FontSpec tf = Tok::font(Tk::kFontBase);
                            tf.size = Tok::number(Tk::kFontSizeXs);
                            Text(TextProps{ .content = tip, .color = Tk::kColorTextPrimary, .wrap = false, .fontSpec = &tf });
                        });
        }
    }
}

size_t CodeDiffController::hunkCount() const {
    auto t = target_.lock();
    return t ? t->diffHunkCount() : 0;
}

int CodeDiffController::activeHunkIndex() const {
    auto t = target_.lock();
    return t ? t->diffActiveHunkIndex() : -1;
}

bool CodeDiffController::jumpToHunk(size_t index) {
    auto t = target_.lock();
    return t ? t->diffJumpToHunk(index) : false;
}

bool CodeDiffController::nextHunk() {
    auto t = target_.lock();
    return t ? t->diffStepHunk(1) : false;
}

bool CodeDiffController::prevHunk() {
    auto t = target_.lock();
    return t ? t->diffStepHunk(-1) : false;
}

}  // namespace el::ui
