// 输入控件文本编辑模型实现：索引换算、显示串与排版、编辑命令、按键/字符/点击命中。
#include "input_editor.h"

#include "el/core/animation.h"

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace el::ui::detail {

constexpr wchar_t kPasswordChar = L'\u2022';
constexpr size_t kMaxUndoChars = 2u * 1024u * 1024u;  // 撤销/重做栈单栈最大 2M UTF-16 字符（约 4 MB）

namespace {

std::vector<InputChipSpan> resolveChipSpansInternal(const std::wstring& text,
                                                    const std::vector<InputChipSpan>* explicitList,
                                                    std::wstring_view chipPrefixes,
                                                    bool password, bool forVisual,
                                                    int editingPrefixStart) {
    std::vector<InputChipSpan> out;
    if (password || text.empty()) return out;
    const int n = static_cast<int>(text.size());
    if (explicitList && !explicitList->empty()) {
        for (const auto& sp : *explicitList) {
            if (sp.length <= 0 || sp.start < 0 || sp.start + sp.length > n) continue;
            // 校验代理对边界，禁止将胶囊起点或终点劈在 UTF-16 代理对中间
            if constexpr (sizeof(wchar_t) == 2) {
                const int end = sp.start + sp.length;
                if (sp.start > 0 && text[static_cast<size_t>(sp.start)] >= 0xDC00 &&
                    text[static_cast<size_t>(sp.start)] <= 0xDFFF &&
                    text[static_cast<size_t>(sp.start - 1)] >= 0xD800 &&
                    text[static_cast<size_t>(sp.start - 1)] <= 0xDBFF) {
                    continue;
                }
                if (end < n && text[static_cast<size_t>(end)] >= 0xDC00 &&
                    text[static_cast<size_t>(end)] <= 0xDFFF &&
                    text[static_cast<size_t>(end - 1)] >= 0xD800 &&
                    text[static_cast<size_t>(end - 1)] <= 0xDBFF) {
                    continue;
                }
            }
            out.push_back(sp);
        }
        std::sort(out.begin(), out.end(), [](const InputChipSpan& a, const InputChipSpan& b) {
            return a.start < b.start;
        });
        return out;
    }
    if (chipPrefixes.empty()) return out;
    int i = 0;
    while (i < n) {
        const wchar_t ch = text[static_cast<size_t>(i)];
        const bool atBoundary = (i == 0 || std::iswspace(text[static_cast<size_t>(i - 1)]) != 0);
        if (atBoundary && chipPrefixes.find(ch) != std::wstring_view::npos) {
            int j = i + 1;
            while (j < n && std::iswspace(text[static_cast<size_t>(j)]) == 0) ++j;
            // 正在输入中的前缀词视觉上实时高亮，编辑命令阶段保持逐字可修改，提交后整块响应删除与跳过
            const bool committed = forVisual || (i != editingPrefixStart);
            if (j - i >= 2 && committed) {
                InputChipSpan sp{};
                sp.start = i;
                sp.length = j - i;
                out.push_back(sp);
            }
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

int findActivePrefixTokenStart(const std::wstring& text, int caret, std::wstring_view chipPrefixes) {
    if (chipPrefixes.empty() || text.empty() || caret <= 0 || caret > static_cast<int>(text.size())) return -1;
    int start = caret;
    while (start > 0 && std::iswspace(text[static_cast<size_t>(start - 1)]) == 0) --start;
    if (start >= caret) return -1;
    const bool atBoundary = (start == 0 || std::iswspace(text[static_cast<size_t>(start - 1)]) != 0);
    if (!atBoundary) return -1;
    return chipPrefixes.find(text[static_cast<size_t>(start)]) != std::wstring_view::npos ? start : -1;
}

void syncEditingPrefixAfterMove(EditorState& s, std::wstring_view chipPrefixes) {
    if (s.editingPrefixStart < 0) return;
    if (s.caret != s.anchor) {
        s.editingPrefixStart = -1;
        return;
    }
    if (findActivePrefixTokenStart(s.text, s.caret, chipPrefixes) != s.editingPrefixStart) {
        s.editingPrefixStart = -1;
    }
}

void pushBoundedSnapshot(std::deque<UndoSnapshot>& stack, size_t& totalChars, UndoSnapshot snap, int limit) {
    if (limit <= 0) return;
    totalChars += snap.text.size();
    stack.push_back(std::move(snap));
    while (static_cast<int>(stack.size()) > limit || (stack.size() > 1 && totalChars > kMaxUndoChars)) {
        totalChars -= stack.front().text.size();
        stack.pop_front();
    }
}

void replaceTextAndSyncChips(EditorState& s, int from, int to, std::wstring_view insert) {
    from = std::clamp(from, 0, static_cast<int>(s.text.size()));
    to = std::clamp(to, from, static_cast<int>(s.text.size()));
    const int delta = static_cast<int>(insert.size()) - (to - from);
    s.text.replace(static_cast<size_t>(from), static_cast<size_t>(to - from), insert);
    if (!s.syncedChips.empty()) {
        std::vector<InputChipSpan> updated;
        updated.reserve(s.syncedChips.size());
        for (auto sp : s.syncedChips) {
            const int spEnd = sp.start + sp.length;
            if (spEnd <= from) {
                updated.push_back(sp);
            } else if (sp.start >= to) {
                sp.start += delta;
                updated.push_back(sp);
            }
            // 与被编辑区间交叠的显式胶囊已被破坏，自动移除避免悬空偏移
        }
        s.syncedChips = std::move(updated);
    }
}

int snapOutsideChip(int idx, const std::vector<InputChipSpan>& chips, int dir) {
    for (const auto& sp : chips) {
        if (!sp.atomic) continue;
        const int end = sp.start + sp.length;
        if (idx > sp.start && idx < end) {
            if (dir < 0) return sp.start;
            if (dir > 0) return end;
            return (idx - sp.start <= end - idx) ? sp.start : end;
        }
    }
    return idx;
}

}  // namespace

std::vector<InputChipSpan> resolveChipSpans(const std::wstring& text, const FieldGeom& g, bool forVisual) {
    return resolveChipSpansInternal(text, g.explicitChips.empty() ? nullptr : &g.explicitChips,
                                    g.chipPrefixes, g.password, forVisual, -1);
}

std::vector<InputChipSpan> resolveChipSpans(const EditorState& s, const FieldGeom& g, bool forVisual) {
    const std::vector<InputChipSpan>* explicitPtr =
        s.hasSyncedChips ? &s.syncedChips : (g.explicitChips.empty() ? nullptr : &g.explicitChips);
    return resolveChipSpansInternal(s.text, explicitPtr, g.chipPrefixes, g.password, forVisual,
                                    s.editingPrefixStart);
}

void recordUndo(EditorState& s, uint8_t kind, int undoLimit, bool forceNew) {
    if (undoLimit <= 0) return;
    const double now = animationNowMs();
    const bool coalesce = !forceNew && kind != 0 && kind == s.lastEditKind &&
                          !s.undoStack.empty() && (now - s.lastEditMs) < 400.0;
    s.lastEditMs = now;
    s.lastEditKind = kind;
    s.redoStack.clear();
    s.redoChars = 0;
    if (coalesce) return;
    if (!s.undoStack.empty() && s.undoStack.back().text == s.text) return;
    pushBoundedSnapshot(s.undoStack, s.undoChars, UndoSnapshot{ s.text, s.caret, s.anchor, s.syncedChips }, undoLimit);
}

bool isHighSurrogate(wchar_t c) {
    if constexpr (sizeof(wchar_t) == 2) return c >= 0xD800 && c <= 0xDBFF;
    else return false;
}
bool isLowSurrogate(wchar_t c) {
    if constexpr (sizeof(wchar_t) == 2) return c >= 0xDC00 && c <= 0xDFFF;
    else return false;
}

int clampIndex(const std::wstring& text, int index) {
    return std::clamp(index, 0, static_cast<int>(text.size()));
}

int fixCaret(const std::wstring& text, int index) {
    int i = clampIndex(text, index);
    if (i > 0 && i < static_cast<int>(text.size()) && isLowSurrogate(text[(size_t)i]) &&
        isHighSurrogate(text[(size_t)i - 1])) {
        --i;
    }
    return i;
}

int prevIndex(const std::wstring& text, int index) {
    int i = clampIndex(text, index);
    if (i == 0) return 0;
    --i;
    if (i > 0 && isLowSurrogate(text[(size_t)i]) && isHighSurrogate(text[(size_t)i - 1])) --i;
    return i;
}

int nextIndex(const std::wstring& text, int index) {
    int i = clampIndex(text, index);
    if (i >= static_cast<int>(text.size())) return static_cast<int>(text.size());
    ++i;
    if (i < static_cast<int>(text.size()) && isLowSurrogate(text[(size_t)i])) ++i;
    return i;
}

int wordLeft(const std::wstring& text, int index) {
    int i = clampIndex(text, index);
    while (i > 0 && std::iswspace(text[(size_t)i - 1])) --i;
    while (i > 0 && !std::iswspace(text[(size_t)i - 1])) --i;
    return i;
}

int wordRight(const std::wstring& text, int index) {
    int i = clampIndex(text, index);
    const int size = static_cast<int>(text.size());
    while (i < size && std::iswspace(text[(size_t)i])) ++i;
    while (i < size && !std::iswspace(text[(size_t)i])) ++i;
    return i;
}

int lineStart(const std::wstring& text, int index) {
    if (index <= 0) return 0;
    const size_t pos = text.rfind(L'\n', static_cast<size_t>(index) - 1);
    return pos == std::wstring::npos ? 0 : static_cast<int>(pos) + 1;
}

int lineEnd(const std::wstring& text, int index) {
    const size_t pos = text.find(L'\n', static_cast<size_t>(clampIndex(text, index)));
    return pos == std::wstring::npos ? static_cast<int>(text.size()) : static_cast<int>(pos);
}

std::wstring displayOf(const EditorState& s, bool password, int& caretDisp) {
    std::wstring display = password ? std::wstring(s.text.size(), kPasswordChar) : s.text;
    const int caret = clampIndex(s.text, s.caret);
    display.insert(static_cast<size_t>(caret), s.composition);
    caretDisp = caret + static_cast<int>(s.composition.size());
    return display;
}

int toDisplayIndex(int index, int caret, int compLen) { return index <= caret ? index : index + compLen; }
int toTextIndex(int index, int caret, int compLen) { return index <= caret ? index : index - compLen; }

float wrapWidthOf(const Rect& bounds, const FieldGeom& g) {
    return std::max(0.f, bounds.w - g.padLeft - g.padRight);
}

// measureInput 与 syncCaret 共用的多行高度公式：编辑当帧即可精确推算 autosize 增高后的视口高度
float computeMultilineHeight(float textHeight, float lineHeight, float padY, float padBottom,
                             float minHeight, float fixedHeight, int minLines, int maxLines, bool autosize) {
    if (fixedHeight > 0.f) return fixedHeight;
    const float lh = std::max(1.f, lineHeight);
    int lines = !autosize ? std::max(1, minLines)
                          : (textHeight > 0.f
                                 ? std::max(1, static_cast<int>(std::ceil((textHeight - 0.5f) / lh)))
                                 : 1);
    lines = std::max(lines, std::max(1, minLines));
    if (maxLines > 0) lines = std::min(lines, maxLines);
    return std::max(minHeight, static_cast<float>(lines) * lh + padY + padBottom);
}

const TextLayout* layoutOf(const std::wstring& display, const FieldGeom& g, float wrapW) {
    return shaper().layout(display, g.font, g.multiline ? wrapW : kInfinity, g.multiline, false);
}

// 空文本的排版高度为 0：统一用行高代替，保证光标与候选窗高度稳定
float textHeightOf(const TextLayout& layout, const FieldGeom& g) {
    return layout.height() > 0.f ? layout.height() : g.lineHeight;
}

// 文本绘制起点：多行顶对齐并随纵向滚动，单行垂直居中
float textOriginY(const Rect& bounds, const FieldGeom& g, float textHeight, float scrollY) {
    return g.multiline ? bounds.y + g.padY - scrollY : bounds.y + (bounds.h - textHeight) * 0.5f;
}

void clampScroll(EditorState& s, const FieldGeom& g, const Rect& bounds) {
    if (!g.multiline || bounds.w <= 0.f || bounds.h <= 0.f) return;
    int caretDisp = 0;
    const std::wstring display = displayOf(s, g.password, caretDisp);
    const float wrapW = wrapWidthOf(bounds, g);
    const TextLayout* layout = layoutOf(display, g, wrapW);
    if (!layout) return;
    const float viewH = std::max(0.f, bounds.h - g.padY - g.padBottom);
    s.scrollY = std::clamp(s.scrollY, 0.f, std::max(0.f, layout->height() - viewH));
}

// 光标移动或组合串变化后的收尾：滚动跟随 + 候选窗定位（04 §4、13 §3）
void syncCaret(EditorState& s, const FieldGeom& g, const Rect& bounds) {
    if (bounds.w <= 0.f) return;
    int caretDisp = 0;
    const std::wstring display = displayOf(s, g.password, caretDisp);
    const float wrapW = wrapWidthOf(bounds, g);
    const TextLayout* layout = layoutOf(display, g, wrapW);
    if (!layout) return;
    const Rect caret = shaper().caretRect(*layout, caretDisp);
    const float viewW = wrapW;

    if (g.multiline) {
        // autosize 模式下按新排版高度直接推算目标盒高，避免粘贴/换行当帧用旧高度把 scrollY 算爆
        const float targetH = (g.autosize && g.fixedHeight <= 0.f)
                                  ? computeMultilineHeight(layout->height(), g.lineHeight, g.padY, g.padBottom,
                                                           g.minHeight, g.fixedHeight, g.minLines, g.maxLines, true)
                                  : bounds.h;
        const float viewH = std::max(0.f, targetH - g.padY - g.padBottom);
        if (caret.y - s.scrollY > viewH - caret.h) s.scrollY = caret.y - viewH + caret.h;
        if (caret.y - s.scrollY < 0.f) s.scrollY = caret.y;
        s.scrollY = std::clamp(s.scrollY, 0.f, std::max(0.f, layout->height() - viewH));
    } else {
        if (caret.x - s.scrollX > viewW - caret.w) s.scrollX = caret.x - viewW + caret.w;
        if (caret.x - s.scrollX < 0.f) s.scrollX = caret.x;
        s.scrollX = std::clamp(s.scrollX, 0.f, std::max(0.f, layout->width() - viewW));
    }

    // 候选窗与组合窗经统一通道换算成窗口 DIP 坐标，且包含滚动偏移（13 §3）
    const float textH = textHeightOf(*layout, g);
    const float originY = textOriginY(bounds, g, textH, s.scrollY);
    el::setFocusedImeRect(
        Rect{ bounds.x + g.padLeft + caret.x - s.scrollX, originY + caret.y, caret.w,
              caret.h > 0.f ? caret.h : g.lineHeight });
}

// 删除选区；返回是否真的删掉了内容
bool deleteSelection(EditorState& s) {
    if (s.caret == s.anchor) return false;
    const int from = std::min(s.caret, s.anchor);
    const int to = std::max(s.caret, s.anchor);
    replaceTextAndSyncChips(s, from, to, {});
    s.caret = from;
    s.anchor = from;
    return true;
}

// 插入文本：先替换选区，再按 maxLength 安全截断（不劈开 UTF-16 代理对）；返回是否实际修改了文本
bool insertText(EditorState& s, std::wstring_view text, int maxLength) {
    const int from = std::min(s.caret, s.anchor);
    const int to = std::max(s.caret, s.anchor);
    std::wstring insert(text);
    if (maxLength > 0) {
        const int room = maxLength - (static_cast<int>(s.text.size()) - (to - from));
        if (room <= 0) return false;
        if (static_cast<int>(insert.size()) > room) {
            size_t cut = static_cast<size_t>(room);
            // 避免把高代理项孤留在末尾
            if constexpr (sizeof(wchar_t) == 2) {
                if (cut > 0 && insert[cut - 1] >= 0xD800 && insert[cut - 1] <= 0xDBFF) --cut;
            }
            insert.resize(cut);
        }
    }
    if constexpr (sizeof(wchar_t) == 2) {
        // 防御性清理孤立的高/低代理项，保证内部文本始终是合法 UTF-16
        if (insert.size() == 1 && insert[0] >= 0xD800 && insert[0] <= 0xDFFF) return false;
    }
    if (insert.empty() && from == to) return false;
    replaceTextAndSyncChips(s, from, to, insert);
    s.caret = from + static_cast<int>(insert.size());
    s.anchor = s.caret;
    return true;
}

bool backspace(EditorState& s, bool byWord) {
    if (deleteSelection(s)) return true;
    if (s.caret == 0) return false;
    const int from = byWord ? wordLeft(s.text, s.caret) : prevIndex(s.text, s.caret);
    if (from >= s.caret) return false;
    replaceTextAndSyncChips(s, from, s.caret, {});
    s.caret = from;
    s.anchor = from;
    return true;
}

// 清洗外部粘贴文本：剥离 U+FFFC / 内部占位符与非法控制字符，单行折空格、多行归一 \r\n → \n
void sanitizePasteText(std::wstring& text, bool multiline) {
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t ch = text[i];
        if (ch == L'\uFFFC' || (ch >= L'\uE100' && ch <= L'\uE11D')) continue;
        if (ch == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n') continue;
            out.push_back(multiline ? L'\n' : L' ');
        } else if (ch == L'\n') {
            out.push_back(multiline ? L'\n' : L' ');
        } else if (ch == L'\t') {
            out.push_back(multiline ? L'\t' : L' ');
        } else if (ch < 32 || ch == 0x7F) {
            continue;
        } else {
            out.push_back(ch);
        }
    }
    text.swap(out);
}

bool deleteForward(EditorState& s, bool byWord) {
    if (deleteSelection(s)) return true;
    if (s.caret >= static_cast<int>(s.text.size())) return false;
    const int to = byWord ? wordRight(s.text, s.caret) : nextIndex(s.text, s.caret);
    if (to <= s.caret) return false;
    replaceTextAndSyncChips(s, s.caret, to, {});
    return true;
}

void moveCaret(EditorState& s, int index, bool extend) {
    s.caret = fixCaret(s.text, index);
    if (!extend) s.anchor = s.caret;
}

std::wstring selectedText(const EditorState& s) {
    const int from = std::min(s.caret, s.anchor);
    const int to = std::max(s.caret, s.anchor);
    return s.text.substr(static_cast<size_t>(from), static_cast<size_t>(to - from));
}

// 文本变更后的统一收尾：受控基线跟随内部文本，再通知外部（避免旧值回灌覆盖输入）
void afterEdit(EditorState& s, const std::function<void(std::wstring)>& onChange) {
    s.lastValue = s.text;
    if (onChange) onChange(s.text);
}


namespace {

bool insertWithSnapshot(EditorState& s, std::wstring_view text, const FieldGeom& g,
                        const std::function<void(std::wstring)>& onChange) {
    UndoSnapshot before{ s.text, s.caret, s.anchor, s.syncedChips };
    if (!insertText(s, text, g.maxLength)) return false;
    pushBoundedSnapshot(s.undoStack, s.undoChars, std::move(before), g.undoLimit);
    s.redoStack.clear();
    s.redoChars = 0;
    s.lastEditKind = 1;
    s.lastEditMs = animationNowMs();
    s.editingPrefixStart =
        (!text.empty() && std::iswspace(text.back()) == 0)
            ? findActivePrefixTokenStart(s.text, s.caret, g.chipPrefixes)
            : -1;
    afterEdit(s, onChange);
    return true;
}

void stepHistory(EditorState& s, std::deque<UndoSnapshot>& srcStack, size_t& srcChars,
                 std::deque<UndoSnapshot>& dstStack, size_t& dstChars, int undoLimit,
                 const std::function<void(std::wstring)>& onChange) {
    if (srcStack.empty()) return;
    pushBoundedSnapshot(dstStack, dstChars, UndoSnapshot{ s.text, s.caret, s.anchor, s.syncedChips }, undoLimit);
    UndoSnapshot target = std::move(srcStack.back());
    srcChars -= target.text.size();
    srcStack.pop_back();
    s.text = std::move(target.text);
    s.caret = fixCaret(s.text, target.caret);
    s.anchor = fixCaret(s.text, target.anchor);
    s.syncedChips = std::move(target.syncedChips);
    s.editingPrefixStart = -1;
    s.lastEditKind = 0;
    afterEdit(s, onChange);
}

}  // namespace

// 统一剪贴板粘贴管线（Ctrl+V 与右键粘贴共用）：
// 1) 优先消费 CF_HDROP 文件列表（保留原始文件格式与文件名，避免重复读位图或糊路径文本）；
// 2) 位图与文本共存时排除 Office 富文本快照，真实图文混合允许图像进附件栏且文本正常入框；
// 3) 纯文本经占位符/控制字符清洗后按独立撤销步插入。
bool pasteFromClipboard(EditorState& s, const FieldGeom& g, bool readonly,
                        const std::function<void(std::wstring)>& onChange,
                        const std::function<bool(const ClipboardImage&)>& onPasteImage,
                        const std::function<bool(const std::vector<std::wstring>&)>& onPasteFiles) {
    if (readonly) return false;
    s.lastEditFromPaste = true;
    if (onPasteFiles && platform().hasClipboardFiles()) {
        const std::vector<std::wstring> files = platform().clipboardFiles();
        if (!files.empty() && onPasteFiles(files)) return true;
    }

    const bool hasImg = onPasteImage && platform().hasClipboardImage();
    std::wstring clip = platform().clipboardText();
    if (hasImg && (clip.empty() || !platform().clipboardHasOfficeRichFormat())) {
        const ClipboardImage img = platform().clipboardImage();
        if (!img.empty()) (void)onPasteImage(img);
    }

    if (clip.empty()) return true;
    sanitizePasteText(clip, g.multiline);
    if (!clip.empty()) {
        insertWithSnapshot(s, clip, g, onChange);
        s.lastEditFromPaste = true;
    }
    return true;
}

bool applyEditCommand(InputEditCommand cmd, EditorState& s, const FieldGeom& g, bool readonly,
                      const std::function<void(std::wstring)>& onChange,
                      const std::function<bool(const ClipboardImage&)>& onPasteImage,
                      const std::function<bool(const std::vector<std::wstring>&)>& onPasteFiles) {
    s.lastEditFromPaste = false;
    switch (cmd) {
        case InputEditCommand::Undo:
            if (readonly || g.undoLimit <= 0) return false;
            stepHistory(s, s.undoStack, s.undoChars, s.redoStack, s.redoChars, g.undoLimit, onChange);
            return true;
        case InputEditCommand::Redo:
            if (readonly || g.undoLimit <= 0) return false;
            stepHistory(s, s.redoStack, s.redoChars, s.undoStack, s.undoChars, g.undoLimit, onChange);
            return true;
        case InputEditCommand::Cut:
            if (readonly || s.caret == s.anchor) return false;
            if (!g.password) platform().setClipboardText(selectedText(s));
            recordUndo(s, 2, g.undoLimit, true);
            deleteSelection(s);
            s.editingPrefixStart = -1;
            afterEdit(s, onChange);
            return true;
        case InputEditCommand::Copy:
            if (g.password || s.caret == s.anchor) return false;
            platform().setClipboardText(selectedText(s));
            return true;
        case InputEditCommand::Paste:
            return pasteFromClipboard(s, g, readonly, onChange, onPasteImage, onPasteFiles);
        case InputEditCommand::SelectAll:
            selectAllText(s);
            return true;
        default:
            return false;
    }
}

bool keyDown(Event& e, EditorState& s, const FieldGeom& g, bool readonly,
             const std::function<void(std::wstring)>& onChange, const std::function<void()>& onSubmit,
             const std::function<bool(const ClipboardImage&)>& onPasteImage,
             const std::function<void(std::wstring_view)>& onChipRemove,
             const std::function<bool(const std::vector<std::wstring>&)>& onPasteFiles) {
    s.lastEditFromPaste = false;
    // 组合态下屏蔽全部快捷键与导航，避免拼音被吞为命令或 Tab 抢走焦点（13 §5）
    if (!s.composition.empty()) {
        if (e.vk == Key::kEscape) {
            window().cancelImeComposition();
            s.composition.clear();
        } else if (e.vk == Key::kEnter) {
            const std::wstring pending = s.composition;
            window().cancelImeComposition();
            s.composition.clear();
            if (!readonly && !pending.empty()) {
                insertWithSnapshot(s, pending, g, onChange);
            }
        }
        return true;
    }

    const std::vector<InputChipSpan> chips = resolveChipSpans(s, g, false);
    const bool extend = e.shift;
    switch (e.vk) {
        case Key::kLeft:
            if (!extend && !e.ctrl && s.caret != s.anchor) {
                moveCaret(s, std::min(s.caret, s.anchor), false);
            } else {
                int target = e.ctrl ? wordLeft(s.text, s.caret) : prevIndex(s.text, s.caret);
                target = snapOutsideChip(target, chips, -1);
                moveCaret(s, target, extend);
            }
            syncEditingPrefixAfterMove(s, g.chipPrefixes);
            return true;
        case Key::kRight:
            if (!extend && !e.ctrl && s.caret != s.anchor) {
                moveCaret(s, std::max(s.caret, s.anchor), false);
            } else {
                int target = e.ctrl ? wordRight(s.text, s.caret) : nextIndex(s.text, s.caret);
                target = snapOutsideChip(target, chips, 1);
                moveCaret(s, target, extend);
            }
            syncEditingPrefixAfterMove(s, g.chipPrefixes);
            return true;
        case Key::kHome:
            moveCaret(s, e.ctrl ? 0 : lineStart(s.text, s.caret), extend);
            syncEditingPrefixAfterMove(s, g.chipPrefixes);
            return true;
        case Key::kEnd:
            moveCaret(s, e.ctrl ? static_cast<int>(s.text.size()) : lineEnd(s.text, s.caret), extend);
            syncEditingPrefixAfterMove(s, g.chipPrefixes);
            return true;
        case Key::kUp:
        case Key::kDown: {
            if (!g.multiline) return false;
            // 上下移动按行中线 + 同列命中相邻行；首行按 ↑ 归零，末行按 ↓ 到尾
            int caretDisp = 0;
            const std::wstring display = displayOf(s, g.password, caretDisp);
            const float wrapW = wrapWidthOf(e.bounds, g);
            const TextLayout* layout = layoutOf(display, g, wrapW);
            if (!layout) return true;
            const Rect caret = shaper().caretRect(*layout, caretDisp);
            const float midY = caret.y + (caret.h > 0.f ? caret.h : g.lineHeight) * 0.5f;
            const float dy = e.vk == Key::kDown ? g.lineHeight : -g.lineHeight;
            if (e.vk == Key::kUp && midY + dy < 0.f) {
                moveCaret(s, 0, extend);
                syncEditingPrefixAfterMove(s, g.chipPrefixes);
                return true;
            }
            if (e.vk == Key::kDown && midY + dy > layout->height()) {
                moveCaret(s, static_cast<int>(s.text.size()), extend);
                syncEditingPrefixAfterMove(s, g.chipPrefixes);
                return true;
            }
            const int moved = snapOutsideChip(shaper().hitTest(*layout, Point{ caret.x, midY + dy }), chips, 0);
            moveCaret(s, clampIndex(s.text, moved), extend);
            syncEditingPrefixAfterMove(s, g.chipPrefixes);
            return true;
        }
        case Key::kBack: {
            if (readonly) return false;
            if (s.caret == s.anchor && !chips.empty()) {
                for (const auto& sp : chips) {
                    if (!sp.atomic) continue;
                    const int end = sp.start + sp.length;
                    if (s.caret == end) {
                        recordUndo(s, 2, g.undoLimit, true);
                        const std::wstring removed = s.text.substr(static_cast<size_t>(sp.start),
                                                                   static_cast<size_t>(sp.length));
                        replaceTextAndSyncChips(s, sp.start, end, {});
                        s.caret = sp.start;
                        s.anchor = sp.start;
                        s.editingPrefixStart = -1;
                        if (onChipRemove) onChipRemove(removed);
                        afterEdit(s, onChange);
                        return true;
                    }
                }
            }
            if (s.caret == s.anchor && s.caret == 0) return true;
            recordUndo(s, 2, g.undoLimit, e.ctrl || s.caret != s.anchor);
            if (!backspace(s, e.ctrl)) return true;
            syncEditingPrefixAfterMove(s, g.chipPrefixes);
            afterEdit(s, onChange);
            return true;
        }
        case Key::kDelete: {
            if (readonly) return false;
            if (s.caret == s.anchor && !chips.empty()) {
                for (const auto& sp : chips) {
                    if (!sp.atomic) continue;
                    if (s.caret == sp.start) {
                        recordUndo(s, 2, g.undoLimit, true);
                        const std::wstring removed = s.text.substr(static_cast<size_t>(sp.start),
                                                                   static_cast<size_t>(sp.length));
                        replaceTextAndSyncChips(s, sp.start, sp.start + sp.length, {});
                        s.editingPrefixStart = -1;
                        if (onChipRemove) onChipRemove(removed);
                        afterEdit(s, onChange);
                        return true;
                    }
                }
            }
            if (s.caret == s.anchor && s.caret >= static_cast<int>(s.text.size())) return true;
            recordUndo(s, 2, g.undoLimit, e.ctrl || s.caret != s.anchor);
            if (!deleteForward(s, e.ctrl)) return true;
            syncEditingPrefixAfterMove(s, g.chipPrefixes);
            afterEdit(s, onChange);
            return true;
        }
        case Key::kEnter:
            if (!g.multiline) {
                s.editingPrefixStart = -1;
                if (onSubmit) onSubmit();
                return true;
            }
            if (!readonly) insertWithSnapshot(s, L"\n", g, onChange);
            return true;
        case Key::kZ:
            if (!e.ctrl || readonly || g.undoLimit <= 0) return false;
            if (e.shift) {
                stepHistory(s, s.redoStack, s.redoChars, s.undoStack, s.undoChars, g.undoLimit, onChange);
            } else {
                stepHistory(s, s.undoStack, s.undoChars, s.redoStack, s.redoChars, g.undoLimit, onChange);
            }
            return true;
        case Key::kY:
            if (!e.ctrl || readonly || g.undoLimit <= 0) return false;
            stepHistory(s, s.redoStack, s.redoChars, s.undoStack, s.undoChars, g.undoLimit, onChange);
            return true;
        case Key::kA:
            if (!e.ctrl) return false;
            s.anchor = 0;
            s.caret = static_cast<int>(s.text.size());
            s.editingPrefixStart = -1;
            return true;
        case Key::kC:
            if (!e.ctrl) return false;
            if (!g.password && s.caret != s.anchor) platform().setClipboardText(selectedText(s));
            return true;
        case Key::kX:
            if (!e.ctrl || readonly) return false;
            if (s.caret == s.anchor) return true;
            if (!g.password) platform().setClipboardText(selectedText(s));
            recordUndo(s, 2, g.undoLimit, true);
            deleteSelection(s);
            s.editingPrefixStart = -1;
            afterEdit(s, onChange);
            return true;
        case Key::kV: {
            if (!e.ctrl || readonly) return false;
            return pasteFromClipboard(s, g, readonly, onChange, onPasteImage, onPasteFiles);
        }
        case Key::kEscape:
            // 无选区时不吞 Esc，让外层 Dialog / Popover / Select 正常响应关闭
            if (s.anchor == s.caret) return false;
            s.anchor = s.caret;
            return true;
        default:
            return false;
    }
}

bool charTextInput(std::wstring_view raw, EditorState& s, const FieldGeom& g, bool readonly,
                   const std::function<void(std::wstring)>& onChange) {
    if (readonly) return false;
    if (!s.composition.empty()) return false;  // 组合态由 IME 提交，避免双倍上屏（13 §4.1）
    if (raw.empty()) return false;
    s.lastEditFromPaste = false;

    std::wstring piece;
    if constexpr (sizeof(wchar_t) == 2) {
        if (raw.size() == 1) {
            const wchar_t ch = raw[0];
            if (ch < 32 || ch == 0x7F) return false;
            if (isHighSurrogate(ch)) {
                s.pendingHighSurrogate = ch;
                return true;
            }
            if (isLowSurrogate(ch)) {
                if (s.pendingHighSurrogate == 0) return true;
                piece.push_back(s.pendingHighSurrogate);
                piece.push_back(ch);
                s.pendingHighSurrogate = 0;
            } else {
                s.pendingHighSurrogate = 0;
                piece.push_back(ch);
            }
        } else {
            s.pendingHighSurrogate = 0;
            piece.assign(raw);
        }
    } else {
        if (raw.size() == 1 && (raw[0] < 32 || raw[0] == 0x7F)) return false;
        piece.assign(raw);
    }

    const int from = std::min(s.caret, s.anchor);
    const int to = std::max(s.caret, s.anchor);
    if (g.maxLength > 0) {
        const int room = g.maxLength - (static_cast<int>(s.text.size()) - (to - from));
        // 完整字符（含 2 码元代理对）放不下时整对拒绝，绝不残留孤立高代理项
        if (room < static_cast<int>(piece.size())) return true;
    }
    const bool wordBreak = (piece.size() == 1 && std::iswspace(piece[0]) != 0) || (s.caret != s.anchor);
    recordUndo(s, 1, g.undoLimit, wordBreak);
    if (insertText(s, piece, g.maxLength)) {
        s.editingPrefixStart =
            (piece.size() > 1 || std::iswspace(piece[0]) == 0)
                ? findActivePrefixTokenStart(s.text, s.caret, g.chipPrefixes)
                : -1;
        afterEdit(s, onChange);
    }
    return true;
}

bool charInput(wchar_t ch, EditorState& s, const FieldGeom& g, bool readonly,
               const std::function<void(std::wstring)>& onChange) {
    const wchar_t buf[1] = { ch };
    return charTextInput(std::wstring_view(buf, 1), s, g, readonly, onChange);
}

void selectWordAt(EditorState& s) {
    const int n = static_cast<int>(s.text.size());
    if (n == 0) return;
    int pos = std::clamp(s.caret, 0, n);
    auto isWord = [](wchar_t ch) { return std::iswalnum(static_cast<wint_t>(ch)) || ch == L'_'; };
    if (pos == n) pos = n - 1;
    // 若落在词首或词中，向左右扩展当前词；若落在空白/标点，向左右扩展同类别字符
    const bool word = isWord(s.text[static_cast<size_t>(pos)]);
    int from = pos;
    int to = pos;
    while (from > 0 && isWord(s.text[static_cast<size_t>(from - 1)]) == word) --from;
    while (to < n && isWord(s.text[static_cast<size_t>(to)]) == word) ++to;
    s.anchor = from;
    s.caret = to;
    s.editingPrefixStart = -1;
}

void selectAllText(EditorState& s) {
    s.anchor = 0;
    s.caret = static_cast<int>(s.text.size());
    s.editingPrefixStart = -1;
}

int hitTestChipIndex(Point pos, const EditorState& s, const FieldGeom& g, const Rect& bounds,
                     const std::vector<InputChipSpan>& spans) {
    if (spans.empty() || g.password) return -1;
    const float clipTop = g.multiline ? g.padY : 0.f;
    const float clipBottom = g.multiline ? std::max(clipTop, bounds.h - g.padBottom) : bounds.h;
    if (pos.x < g.padLeft || pos.x > bounds.w - g.padRight || pos.y < clipTop || pos.y > clipBottom) {
        return -1;
    }
    int caretDisp = 0;
    const std::wstring display = displayOf(s, g.password, caretDisp);
    const float wrapW = wrapWidthOf(bounds, g);
    const TextLayout* layout = layoutOf(display, g, wrapW);
    if (!layout) return -1;
    const float localOriginY = textOriginY(bounds, g, textHeightOf(*layout, g), s.scrollY) - bounds.y;
    const Point local{ pos.x - g.padLeft + s.scrollX, pos.y - localOriginY };
    const int compLen = static_cast<int>(s.composition.size());
    for (size_t ci = 0; ci < spans.size(); ++ci) {
        const auto& sp = spans[ci];
        const int dFrom = toDisplayIndex(sp.start, s.caret, compLen);
        const int dTo = toDisplayIndex(sp.start + sp.length, s.caret, compLen);
        if (dTo <= dFrom) continue;
        for (const Rect& r : shaper().selectionRects(*layout, dFrom, dTo)) {
            const Rect pill{ r.x - 2.f, r.y + 1.f, r.w + 4.f, std::max(0.f, r.h - 2.f) };
            if (pill.contains(local)) return static_cast<int>(ci);
        }
    }
    return -1;
}

bool placeCaret(Point pos, EditorState& s, const FieldGeom& g, const Rect& bounds, bool extend) {
    s.lastEditFromPaste = false;
    if (!s.composition.empty()) {
        window().cancelImeComposition();
        s.composition.clear();
    }
    int caretDisp = 0;
    const std::wstring display = displayOf(s, g.password, caretDisp);
    const float wrapW = wrapWidthOf(bounds, g);
    const TextLayout* layout = layoutOf(display, g, wrapW);
    if (!layout) return false;
    const float localOriginY = textOriginY(bounds, g, textHeightOf(*layout, g), s.scrollY) - bounds.y;
    const Point local{ pos.x - g.padLeft + s.scrollX, pos.y - localOriginY };
    const int index = clampIndex(display, shaper().hitTest(*layout, local));
    int textIdx = toTextIndex(index, s.caret, static_cast<int>(s.composition.size()));
    s.editingPrefixStart = -1;
    const std::vector<InputChipSpan> chips = resolveChipSpans(s, g, false);
    if (!chips.empty()) textIdx = snapOutsideChip(textIdx, chips, 0);
    moveCaret(s, textIdx, extend);
    return true;
}

void notifyBridgeCaret(const EditorState& s, const FieldGeom& g, const Rect& bounds,
                       const std::function<void(int, const Rect&, const Rect&, std::wstring_view,
                                                const InputEditState&, bool)>& onCaret,
                       const std::function<void(const InputEditState&)>& onEditState) {
    const InputEditState editState{ s.anchor != s.caret, !s.undoStack.empty(), !s.redoStack.empty() };
    if (onEditState) onEditState(editState);
    if (!onCaret) return;
    int caretDisp = 0;
    const std::wstring disp = displayOf(s, g.password, caretDisp);
    const float wrapW = g.multiline ? std::max(0.f, bounds.w - g.padLeft - g.padRight) : kInfinity;
    const TextLayout* tl = layoutOf(disp, g, wrapW);
    if (!tl) return;
    const Rect cr = shaper().caretRect(*tl, caretDisp);
    const float textH = tl->height() > 0.f ? tl->height() : g.lineHeight;
    const float ox = bounds.x + g.padLeft - s.scrollX;
    const float oy = g.multiline ? (bounds.y + g.padY - s.scrollY) : (bounds.y + (bounds.h - textH) * 0.5f);
    const Rect winCaret{ ox + cr.x, oy + cr.y, std::max(1.5f, cr.w), cr.h > 0.f ? cr.h : g.lineHeight };
    onCaret(s.caret, winCaret, bounds, s.text, editState, s.lastEditFromPaste);
}

}  // namespace el::ui::detail
