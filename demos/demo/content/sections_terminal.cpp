// 组件规范 · Terminal 终端模拟器（VT500 + ConPTY/openpty + 等宽 Run 合批 + 框线矢量直绘 + 选区/IME）。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/terminal/pty.h"
#include "ui/primitives.h"

#include <memory>
#include <string>

namespace showcase {
namespace {

struct LivePtyHolder {
    std::shared_ptr<el::terminal::TerminalModel> model;
    std::shared_ptr<el::terminal::PtyProcess> pty;
    bool started = false;
    bool exited = false;
    int exitCode = 0;

    ~LivePtyHolder() {
        stop();
    }

    void stop() {
        if (pty) {
            pty->close();
            pty.reset();
        }
    }

    void restart(const el::State<std::wstring>& titleState, const el::State<int>& statusRev) {
        stop();
        exited = false;
        if (!model) {
            model = std::make_shared<el::terminal::TerminalModel>(el::terminal::TerminalOptions{
                .cols = 90,
                .rows = 24,
                .scrollback = 5000,
            });
        } else {
            model->reset(true);
        }
        el::terminal::PtyOptions opt;
        opt.cols = model->cols();
        opt.rows = model->rows();
        auto spawned = el::terminal::PtyProcess::spawn(opt);
        if (!spawned) {
            model->write("\x1b[31m[error] 无法启动本地 PTY 进程\x1b[0m\r\n");
            return;
        }
        pty = std::shared_ptr<el::terminal::PtyProcess>(std::move(spawned));
        std::weak_ptr<el::terminal::PtyProcess> weakPty = pty;
        std::weak_ptr<el::terminal::TerminalModel> weakModel = model;

        model->setOnData([weakPty](std::string_view data) {
            if (auto p = weakPty.lock()) p->write(data);
        });
        model->setOnResize([weakPty](int cols, int rows) {
            if (auto p = weakPty.lock()) p->resize(cols, rows);
        });
        model->setFlowControlCallback([weakPty](bool pause) {
            if (auto p = weakPty.lock()) p->setPaused(pause);
        });
        const WindowPostToken token = currentWindowPostToken();
        model->setOnTitleChange([token, titleState](std::wstring_view t) {
            std::wstring copy(t);
            postToWindow(
                token,
                [titleState, s = std::move(copy)]() {
                    if (titleState.valid()) titleState.set(s);
                },
                PostScope::Recompose);
        });
        pty->setOnOutput([weakModel](std::string_view out) {
            if (auto m = weakModel.lock()) m->write(out);
        });
        pty->setOnExit([token, weakModel, statusRev](int code) {
            if (auto m = weakModel.lock()) {
                m->write("\r\n\x1b[90m[进程已退出，退出码 " + std::to_string(code) + "]\x1b[0m\r\n");
            }
            postToWindow(
                token,
                [statusRev]() {
                    if (statusRev.valid()) statusRev.set(statusRev.peek() + 1);
                },
                PostScope::Recompose);
        });
        started = true;
    }
};

void demoLivePtyTerminal() {
    auto titleState = UseState<std::wstring>(L"本地 Shell");
    auto statusRev = UseState<int>(0);
    (void)statusRev.get();

    auto& holder = UseMemo<std::shared_ptr<LivePtyHolder>>(0, [] {
        return std::make_shared<LivePtyHolder>();
    });
    if (!holder->started) {
        holder->restart(titleState, statusRev);
    }

    Column(Mod().gapSize(8.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center).fillMaxWidth(), [&] {
            Text(TextProps{ .content = titleState.get(), .font = Tk::kFontSizeSm, .color = Tk::kColorTextSecondary },
                 Mod().growWeight(1.f));
            Button({ .label = L"输入测试命令",
                     .size = ControlSize::Sm,
                     .onClick = [holder] {
                         if (holder->pty && holder->pty->isAlive()) {
                             holder->pty->write("echo elcpp-terminal-ok\r");
                         }
                     } });
            Button({ .label = L"清屏",
                     .size = ControlSize::Sm,
                     .onClick = [holder] {
                         if (holder->model) holder->model->write("\x1b[2J\x1b[H");
                     } });
            Button({ .label = L"重启 Shell",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [holder, titleState, statusRev] { holder->restart(titleState, statusRev); } });
        });
        Terminal({ .model = holder->model, .fontSize = 13.f }, Mod().fillMaxWidth().fixedHeight(220.f));
    });
}

void demoAnsiShowcaseTerminal() {
    auto& model = UseMemo<std::shared_ptr<el::terminal::TerminalModel>>(0, [] {
        auto m = std::make_shared<el::terminal::TerminalModel>(el::terminal::TerminalOptions{
            .cols = 84,
            .rows = 16,
            .scrollback = 1000,
        });
        std::string sample;
        sample += "\x1b[1;36m┌──────────────────────────────────────────────────────────────────────────────────┐\x1b[0m\r\n";
        sample += "\x1b[1;36m│\x1b[0m \x1b[1mel_terminal VT500 能力预览\x1b[0m · 中文全角对齐测试 · ";
        sample += "\x1b]8;;https://github.com/xtermjs/xterm.js\x07\x1b[4;94mCtrl+Click 超链接 (OSC 8)\x1b[0m\x1b]8;;\x07\r\n";
        sample += "\x1b[1;36m├──────────────────────────────────────────────────────────────────────────────────┤\x1b[0m\r\n";
        sample += "\x1b[1;36m│\x1b[0m 16 色: ";
        for (int i = 0; i < 16; ++i) {
            const int bg = i < 8 ? (40 + i) : (100 + i - 8);
            sample += "\x1b[" + std::to_string(bg) + "m  \x1b[0m";
        }
        sample += "\r\n\x1b[1;36m│\x1b[0m 真彩 : ";
        for (int i = 0; i < 36; ++i) {
            const int r = 255 - i * 6;
            const int g = 80 + i * 4;
            const int b = 60 + i * 5;
            sample += "\x1b[48;2;" + std::to_string(r) + ";" + std::to_string(g) + ";" + std::to_string(b) + "m \x1b[0m";
        }
        sample += "\r\n\x1b[1;36m│\x1b[0m 样式 : \x1b[1mBold\x1b[0m  \x1b[2mDim\x1b[0m  \x1b[3mItalic\x1b[0m  "
                  "\x1b[4mUnderline\x1b[0m  \x1b[4:3;58:2:244:112:103mCurly\x1b[0m  \x1b[21mDouble\x1b[0m  \x1b[9mStrike\x1b[0m  \x1b[7mInverse\x1b[0m\r\n";
        sample += "\x1b[1;36m│\x1b[0m 进度 : \x1b[32m████████████████████\x1b[90m░░░░░░░░\x1b[0m 71.4%   \x1b[33m⚡ 状态正常\x1b[0m\r\n";
        sample += "\x1b[1;36m└──────────────────────────────────────────────────────────────────────────────────┘\x1b[0m\r\n";
        sample += "$ ";
        m->write(sample);
        m->flushAllSync();
        return m;
    });

    Terminal({ .model = model, .fontSize = 13.f }, Mod().fillMaxWidth().fixedHeight(210.f));
}

const Example kTerminalExamples[] = {
    { "交互式本地终端（PTY）",
      "通过 PtyProcess 对接 Windows ConPTY / Linux openpty，跨线程 WindowPostToken(RedrawOnly) 投递、支持光标闪烁、IME 跟随与选区复制。",
      demoLivePtyTerminal,
      "auto pty = terminal::PtyProcess::spawn();\n"
      "Terminal({ .model = model }, Mod().fillMaxWidth().fixedHeight(340.f));" },
    { "VT500 / TrueColor / 框线直绘 / 中文对齐",
      "展示 ANSI 16/256/24-bit 真彩、粗斜体/下划线/删除线/反显、U+2500..U+259F 矢量框线与 OSC 8 超链接。",
      demoAnsiShowcaseTerminal,
      "Terminal({ .model = ansiModel }, Mod().fillMaxWidth().fixedHeight(260.f));" },
};

const ApiRow kTerminalProps[] = {
    { "model", "std::shared_ptr<TerminalModel>", "空(内置回环)", "纯 C++20 终端内核会话，支持跨线程 write 与只读查询" },
    { "fontFamily", "const wchar_t*", "L\"Cascadia Mono\"", "自动探测等宽并依次回退 Consolas / Courier New" },
    { "fontSize", "float", "13.f", "字号（DIP），驱动单元格宽高计算与自动 cols/rows 重算" },
    { "lineHeightScale", "float", "1.2f", "行高倍率（对齐到物理像素网格）" },
    { "cursorBlink", "bool", "true", "光标闪烁开关；关闭或隐藏光标时静止 0 唤醒" },
    { "theme", "const TerminalTheme*", "nullptr", "空时自动跟随 Theme::current().dark() 明暗双色板" },
    { "copyOnSelect", "bool", "false", "划词松手后是否自动写入剪贴板" },
    { "rightClickPaste", "bool", "true", "右键有选区时复制、无选区时粘贴" },
    { "altClickMovesCursor", "bool", "true", "Alt+左键单击当前 Prompt 行移动光标" },
    { "enableWebLinks", "bool", "true", "悬停自动识别 http(s):// 明文 URL" },
    { "enableSearch", "bool", "true", "Ctrl+Shift+F 内置滚动缓冲搜索浮层与高亮" },
};

const char* const kTerminalTokens[] = {
    "color.primary", "color.border.base", "radius.md",
};

}  // namespace

void RegisterTerminal(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "terminal",
        .group = "其它",
        .title = "终端",
        .desc = "内置 VT500/SGR 终端引擎与跨平台 PTY 组件：零重组高频刷屏、防全局 LRU 污染、框线直绘与完整 IME 支持。",
        .intro = "复刻 xterm.js 核心协议（VT500 查表状态机、12 字节紧凑 Cell、Normal/Alt 双缓冲、BufferReflow、SGR 1006 鼠标与 Bracketed Paste），"
                 "通过 WindowPostToken(RedrawOnly) 与行级本地 Run 缓存直驱三后端绘制。",
        .points = "零重组投递：后台 PTY 读线程通过 PostScope::RedrawOnly 投递，高频日志不触发全树重组\n"
                  "不洗白 UI 缓存：常规可视行走 TextShaper::createLayout() + 行版本号本地缓存，ASCII ≤16 列分段锚定零漂移\n"
                  "制表符直绘：U+2500..U+259F 与 Powerline 符号像素直绘，三后端无 1px 缝隙\n"
                  "静止 0 出帧：独立可控的光标闪烁定时器，隐藏光标或关闭闪烁时 0 CPU",
        .examples = kTerminalExamples,
        .exampleCount = std::size(kTerminalExamples),
        .props = kTerminalProps,
        .propCount = std::size(kTerminalProps),
        .tokens = kTerminalTokens,
        .tokenCount = std::size(kTerminalTokens),
        .status = "新增",
    });
}

}  // namespace showcase
