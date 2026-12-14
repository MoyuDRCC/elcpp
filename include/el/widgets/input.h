// 文本输入（08 §5.1、04 §4/§6、13）：单行 Input 与多行 TextArea 共用一套编辑器。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>

namespace el::ui {

// 多行输入右下角拖拽：None 固定高度 / Vertical 只改高 / Both 高与宽都可改 / Horizontal 只改宽
enum class InputResize : uint8_t { None, Vertical, Both, Horizontal };

// 原子内联胶囊或纯文本装饰区间（std::wstring 下标，与 InputProps::value 及 TextShaper 索引一致）：
// atomic=true 为不可拆分原子块（方向键跳过、退格整删）；atomic=false 仅视觉高亮，光标可自由进入编辑
struct InputChipSpan {
    int start = 0;
    int length = 0;
    Color bg{ 0u };         // alpha == 0 且 atomic 时按主题浅底自动配色；!atomic 时保持透明
    Color border{ 0u };     // alpha == 0 且 atomic 时按主题细描边自动配色；!atomic 时无描边
    Color textColor{ 0u };  // alpha > 0 时对区间内文字着色（跨后端裁剪绘制）
    bool atomic = true;
};

// 供右键菜单 / 编辑菜单直接驱动输入框的编辑命令（无需伪造系统按键且保留当前选区）
enum class InputEditCommand : uint8_t { None = 0, Undo, Redo, Cut, Copy, Paste, SelectAll };

struct InputCommandRequest {
    uint64_t seq = 0;
    InputEditCommand cmd = InputEditCommand::None;
};

// 编辑器实时选区与撤销栈可用态（供右键菜单精确同步禁用态）
struct InputEditState {
    bool hasSelection = false;
    bool canUndo = false;
    bool canRedo = false;
};

struct InputProps {
    std::wstring value;
    std::wstring_view placeholder;
    bool disabled = false;
    bool readonly = false;
    bool password = false;
    int maxLength = 0;          // 0 = 不限
    bool multiline = false;     // true 走 TextArea 行为
    int minLines = 1;
    int maxLines = 0;           // 0 = 不限
    std::function<void(std::wstring)> onChange;
    std::function<void()> onSubmit;
    // ---- 扩展增强 ----
    bool clearable = false;              // 非空且可编辑时右侧显示一键清空按钮
    bool showPassword = false;           // password=true 时显示明/暗文切换按钮
    bool showWordLimit = false;          // maxLength > 0 时显示当前字数/上限
    std::wstring_view prefixIcon{};      // 单行前置内置图标名
    std::wstring_view suffixIcon{};      // 单行后置内置图标名
    ControlSize size = ControlSize::Md;  // 单行控件尺寸档（Sm / Md / Lg）
    std::function<void()> onFocus;        // 获得焦点后触发一次
    std::function<void()> onBlur;         // 失去焦点后触发一次
    std::function<void()> onClear;        // 点清空按钮：先 onClear 再 onChange(L"")
    Slot prefix;                          // 前置插槽：画在前置图标之后
    Slot suffix;                          // 后置插槽：画在右侧附属区之前

    // ---- 输入增强：格式化、自适应与附加区 ----
    bool autosize = true;                          // 多行高度随内容增长；false 时按 rows/minLines 固定并内部滚动
    int rows = 0;                                  // 多行初始行数，>0 时优先于 minLines
    InputResize resize = InputResize::None;        // 右下角拖拽改尺寸
    std::function<std::wstring(std::wstring_view)> formatter;  // 值 → 显示串
    std::function<std::wstring(std::wstring_view)> parser;     // 显示串 → 值（与 formatter 配对）
    Slot prepend;                                  // 输入框左侧附加区：与输入框同一个边框分组
    Slot append;                                   // 输入框右侧附加区
    std::function<void(std::wstring)> onInput;     // 每次编辑后立即回调（先于 onChange）
    std::function<bool(Event&)> onKeyDown;          // 按键前置钩子：返回 true 表示已消费
    bool invalid = false;                          // 校验失败：描边转警示色（内容与焦点行为不变）
    bool selectAllOnFocus = false;                 // 聚焦时全选内容
    std::wstring_view clearIcon = L"x-circle";     // 清空按钮图标名
    std::wstring_view passwordIcon = L"eye";       // 密码隐藏态图标名
    std::wstring_view passwordIconVisible = L"eye-off";  // 密码明文态图标名
    bool borderless = false;                       // 扁平无框态：常态柔和浅底无描边，聚焦或校验失败时显隐细描边
    bool transparent = false;                      // 透明底模式：不绘制背景填充（适合内嵌至自定义容器）
    bool focusRing = true;                         // 聚焦时是否绘制聚焦描边/光晕环（嵌入式无框输入可置 false 消除重框）
    bool autoFocus = false;                        // 首次挂载时自动请求焦点（行内编辑、搜索栏等）
    Color placeholderColor{ 0u };                  // 可选占位符文本色（alpha != 0 时覆盖 kColorTextPlaceholder，避免全局改写 Theme）
    float padX = -1.f;                             // 可选水平内边距覆盖（>= 0 时覆盖 kInputPaddingX）
    float minHeight = -1.f;                        // 可选最小高度覆盖（>= 0 时覆盖 kInputHeight）
    float fontSize = 0.f;                          // >0 时覆盖默认字号（支持跟随正文动态字号）
    float lineHeight = 0.f;                        // >0 时覆盖默认行高
    bool wordLimitOutside = false;                 // 多行字数统计放在输入框外右下方（默认为内嵌右下角）

    // ---- 富交互增强：撤销/重做、图片粘贴与原子内联胶囊（Composer 场景） ----
    int undoLimit = 100;                           // Ctrl+Z / Ctrl+Y 历史栈容量（<=0 禁用撤销栈）
    // Ctrl+V 时若剪贴板包含位图图像触发回调；返回 true 表示已消费（图文混合时允许继续粘贴文本）
    std::function<bool(const ClipboardImage&)> onPasteImage;
    // Ctrl+V 时若剪贴板包含文件列表（如 Win32 CF_HDROP）优先触发回调；返回 true 表示已消费不再粘贴文本/位图
    std::function<bool(const std::vector<std::wstring>& files)> onPasteFiles;
    // 外部编辑命令触发（seq 递增时执行剪切/复制/粘贴/撤销/重做/全选并保留光标语义）
    InputCommandRequest commandRequest{};
    // 选区或撤销/重做可用态变化回调（供右键菜单精确同步禁用态）
    std::function<void(const InputEditState&)> onEditStateChange;
    // 自动内联胶囊前缀集（如 L"@/"）：空白/行首后紧跟前缀的非空词段自动呈现圆角胶囊并按原子移动/整块删除
    std::wstring_view chipPrefixes{};
    // 可选显式胶囊区间（优先级高于 chipPrefixes）
    const std::vector<InputChipSpan>* chips = nullptr;
    // 原子整块删除胶囊时的回调（传回被删除的胶囊文本）
    std::function<void(std::wstring_view removedChip)> onChipRemove;
    // 单击内联胶囊回调（传回胶囊序号与胶囊完整文本，如点击 @src/main.cpp 跳转文件预览）
    std::function<void(int chipIndex, std::wstring_view chipText)> onChipClick;
    // 拖入文件回调（窗口外文件拖放到输入区域时触发）
    std::function<void(const std::vector<std::wstring>& files)> onDropFiles;
};

void Input(const InputProps& props, Modifier m = {});

}  // namespace el::ui
