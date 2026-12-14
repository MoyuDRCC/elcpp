// Terminal 声明式组件接口：对接 el_terminal 引擎，支持等宽 Run 合批绘制、选区、IME 与主题瞬切。
#pragma once

#include "el/core/composer.h"
#include "el/terminal/model.h"

#include <functional>
#include <memory>
#include <string_view>
#include <utility>

namespace el::ui {

namespace detail {
struct TerminalViewState;
}  // namespace detail

// 可跨 DockSpace / 独立 OS 窗口迁移的终端视图会话（保活模型与滚动状态）
class TerminalSession {
public:
    TerminalSession();
    ~TerminalSession();
    static std::shared_ptr<TerminalSession> create() { return std::make_shared<TerminalSession>(); }
    const std::shared_ptr<detail::TerminalViewState>& state() const { return state_; }

    // 同步查询并按步进 (-1/0/+1) 跳转终端搜索结果，返回 {当前 1-based 序号, 总命中数}
    std::pair<int, int> searchAndNavigate(const terminal::TerminalModel& model, std::wstring_view query,
                                          int step = 0, bool openOverlay = true);

private:
    std::shared_ptr<detail::TerminalViewState> state_;
};

struct TerminalTheme {
    Color background{};
    Color foreground{};
    Color cursor{};
    Color cursorText{};
    Color selection{};
    Color ansi[16]{};
};

// 内置高对比度明/暗两套终端配色
const TerminalTheme& defaultTerminalTheme(bool dark);

struct TerminalProps {
    std::shared_ptr<terminal::TerminalModel> model;  // 为空时组件内自动托管一份回环模型
    std::shared_ptr<TerminalSession> session;        // 可选视图会话（跨窗拖出保活）
    const wchar_t* fontFamily = L"Cascadia Mono";    // 运行期自动校验等宽并回退 Consolas / Courier New
    float fontSize = 13.f;
    float lineHeightScale = 1.2f;
    float padding = 8.f;
    bool framed = true;
    bool cursorBlink = true;
    terminal::CursorShape defaultCursor = terminal::CursorShape::Block;
    const TerminalTheme* theme = nullptr;            // 空则自动跟随 Theme::current().dark()
    bool copyOnSelect = false;
    bool rightClickPaste = true;
    bool dropFilesAsPath = true;
    bool altClickMovesCursor = true;   // Alt+左键无拖动时移动同 Prompt 行光标
    bool enableWebLinks = true;        // 悬停自动识别 http(s):// 明文 URL 并 Ctrl+Click 打开
    bool enableSearch = true;          // Ctrl+Shift+F 内置滚动区搜索栏与高亮
    bool showScrollbar = true;
    bool readOnly = false;             // 只读回放模式：禁键盘/粘贴/拖入写入，保留选区复制、搜索、URL 点击与滚屏
    std::function<void(std::wstring_view url)> onLinkClick;  // 空则默认 platform().openUrl(url)
};

void Terminal(const TerminalProps& props, Modifier m = {});

}  // namespace el::ui
