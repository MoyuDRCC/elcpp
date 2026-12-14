// 输入控件的文本编辑模型：只依赖文本整形与平台 IME，不碰 Canvas 与节点树。
// 视觉构建、绘制与事件装配在 input.cpp；索引换算、编辑命令、按键语义集中在这里。
#pragma once

#include "el/core/composer.h"
#include "el/gfx/text_shaper.h"
#include "el/widgets/input.h"

#include <cstddef>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace el::ui::detail {

struct UndoSnapshot {
    std::wstring text;
    int caret = 0;
    int anchor = 0;
    std::vector<InputChipSpan> syncedChips;
};

// ---- 编辑器状态（跨帧保存在槽位里） ----

struct EditorState {
    std::wstring text;         // 明文（密码框也不做安全擦除，04 §4）
    std::wstring lastValue;    // 上次与外部 value 对齐的内容
    std::wstring composition;  // IME 组合串（未上屏）
    int caret = 0;             // UTF-16 索引
    int anchor = 0;            // 选区锚点；== caret 表示无选区
    int editingPrefixStart = -1; // 正在逐字输入的前缀胶囊起点（未提交前允许逐字退格/移光标）
    float scrollX = 0.f;       // 单行横向偏移
    float scrollY = 0.f;       // 多行纵向偏移
    bool passwordVisible = false;  // showPassword 明文切换态
    int hoverBtn = 0;              // 0=无, 1=清空按钮, 2=密码切换按钮
    int hoverChip = -1;            // 悬停中的内联引用下标（非原子引用悬停浅蓝底色与 Ctrl 手型提示）
    bool hoverChipCtrl = false;    // 悬停引用时是否按住 Ctrl
    wchar_t pendingHighSurrogate = 0; // 防御性暂存直接单码元送入的高代理项
    // 显式内联胶囊跨事件实时偏移同步（防止单帧内连续按键使用陈旧区间）
    bool hasSyncedChips = false;
    std::vector<InputChipSpan> syncedChips;
    // 撤销 / 重做双端队列（带连续打字合并、步数上限与总字符内存上限）
    std::deque<UndoSnapshot> undoStack;
    std::deque<UndoSnapshot> redoStack;
    size_t undoChars = 0;
    size_t redoChars = 0;
    double lastEditMs = 0.0;
    uint8_t lastEditKind = 0;  // 0=none, 1=insert, 2=delete
    bool lastEditFromPaste = false;         // 区分粘贴与普通输入，供 Mention 抑制粘贴后误弹窗
    bool preserveCaretOnNextFocus = false;  // 外部命令或右键菜单归还焦点时保留当前光标与选区
};

// 事件处理与度量需要的字段属性

struct FieldGeom {
    FontSpec font;
    float padLeft = 0.f;
    float padRight = 0.f;
    float padY = 0.f;
    float padBottom = 0.f;
    float lineHeight = 0.f;
    float minHeight = 0.f;
    float fixedHeight = 0.f;
    int minLines = 1;
    int maxLines = 0;
    bool multiline = false;
    bool autosize = true;
    bool password = false;
    int maxLength = 0;
    int undoLimit = 100;
    std::wstring chipPrefixes;
    std::vector<InputChipSpan> explicitChips;
};

// ---- 索引工具（UTF-16 码元；光标不落在代理对中间，04 §3） ----
int fixCaret(const std::wstring& text, int index);
std::vector<InputChipSpan> resolveChipSpans(const std::wstring& text, const FieldGeom& g, bool forVisual = false);
std::vector<InputChipSpan> resolveChipSpans(const EditorState& s, const FieldGeom& g, bool forVisual = false);
int hitTestChipIndex(Point pos, const EditorState& s, const FieldGeom& g, const Rect& bounds,
                     const std::vector<InputChipSpan>& spans);
void recordUndo(EditorState& s, uint8_t kind, int undoLimit, bool forceNew = false);

// ---- 显示串与布局 ----
std::wstring displayOf(const EditorState& s, bool password, int& caretDisp);
int toDisplayIndex(int index, int caret, int compLen);
float wrapWidthOf(const Rect& bounds, const FieldGeom& g);
float computeMultilineHeight(float textHeight, float lineHeight, float padY, float padBottom,
                             float minHeight, float fixedHeight, int minLines, int maxLines, bool autosize);
const TextLayout* layoutOf(const std::wstring& display, const FieldGeom& g, float wrapW);
void clampScroll(EditorState& s, const FieldGeom& g, const Rect& bounds);
void syncCaret(EditorState& s, const FieldGeom& g, const Rect& bounds);

// ---- 编辑命令与事件（返回是否消费该事件） ----
bool insertText(EditorState& s, std::wstring_view text, int maxLength);
void afterEdit(EditorState& s, const std::function<void(std::wstring)>& onChange);
bool pasteFromClipboard(EditorState& s, const FieldGeom& g, bool readonly,
                        const std::function<void(std::wstring)>& onChange,
                        const std::function<bool(const ClipboardImage&)>& onPasteImage = {},
                        const std::function<bool(const std::vector<std::wstring>&)>& onPasteFiles = {});
bool applyEditCommand(InputEditCommand cmd, EditorState& s, const FieldGeom& g, bool readonly,
                      const std::function<void(std::wstring)>& onChange,
                      const std::function<bool(const ClipboardImage&)>& onPasteImage = {},
                      const std::function<bool(const std::vector<std::wstring>&)>& onPasteFiles = {});
bool keyDown(Event& e, EditorState& s, const FieldGeom& g, bool readonly,
             const std::function<void(std::wstring)>& onChange, const std::function<void()>& onSubmit,
             const std::function<bool(const ClipboardImage&)>& onPasteImage = {},
             const std::function<void(std::wstring_view)>& onChipRemove = {},
             const std::function<bool(const std::vector<std::wstring>&)>& onPasteFiles = {});
bool charInput(wchar_t ch, EditorState& s, const FieldGeom& g, bool readonly,
               const std::function<void(std::wstring)>& onChange);
bool charTextInput(std::wstring_view text, EditorState& s, const FieldGeom& g, bool readonly,
                   const std::function<void(std::wstring)>& onChange);
bool placeCaret(Point pos, EditorState& s, const FieldGeom& g, const Rect& bounds, bool extend);
// 双击选词（按空白切词，与 Ctrl+←/→ 同一套边界）；三击选整段
void selectWordAt(EditorState& s);
void selectAllText(EditorState& s);

// 组合控件（如 Mention）读取精准光标下标与窗口坐标，及外部回写聚焦/光标跳转
struct InputBridge {
    std::function<void(int caret, const Rect& caretRect, const Rect& bounds, std::wstring_view text,
                       const InputEditState& editState, bool fromPaste)> onCaret;
    int* pendingCaret = nullptr;
    NodeRef* outNode = nullptr;
};

void notifyBridgeCaret(const EditorState& s, const FieldGeom& g, const Rect& bounds,
                       const std::function<void(int, const Rect&, const Rect&, std::wstring_view,
                                                const InputEditState&, bool)>& onCaret,
                       const std::function<void(const InputEditState&)>& onEditState = {});

}  // namespace el::ui::detail
