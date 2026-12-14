// 键盘与鼠标事件 VT 序列编码器（对齐 xterm.js Keyboard / Mouse 编码规范）。
#include "el/core/input.h"
#include "term_internal.h"

#include <cstdio>

namespace el::terminal::detail {
namespace {

void appendCsiMod(std::string& out, char prefix, int code, int mod, char finalChar) {
    char buf[32];
    if (mod > 1) {
        if (prefix) std::snprintf(buf, sizeof(buf), "\x1b[%c;%d%c", prefix, mod, finalChar);
        else std::snprintf(buf, sizeof(buf), "\x1b[%d;%d%c", code, mod, finalChar);
    } else {
        if (prefix) std::snprintf(buf, sizeof(buf), "\x1b[%c%c", prefix, finalChar);
        else std::snprintf(buf, sizeof(buf), "\x1b[%d%c", code, finalChar);
    }
    out.append(buf);
}

void appendArrow(std::string& out, bool appCursor, int mod, char letter) {
    if (mod > 1) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "\x1b[1;%d%c", mod, letter);
        out.append(buf);
    } else {
        out.push_back('\x1b');
        out.push_back(appCursor ? 'O' : '[');
        out.push_back(letter);
    }
}

}  // namespace

bool encodeKeyDown(const TerminalCore& core, int vk, bool shift, bool ctrl, bool alt, std::string& out) {
    out.clear();
    const int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);

    // Kitty 键盘增强协议（当启用 flags != 0 时：disambiguate / report-all-keys）
    if (core.opt.kittyKeyboard && core.activeKittyFlags() != 0) {
        const uint32_t kflags = core.activeKittyFlags();
        int kittyCode = 0;
        switch (vk) {
            case Key::kEnter: kittyCode = 13; break;
            case Key::kTab: kittyCode = 9; break;
            case Key::kBack: kittyCode = 127; break;
            case Key::kEscape: kittyCode = 27; break;
            default:
                if (vk >= 'A' && vk <= 'Z') kittyCode = vk - 'A' + 'a';
                else if (vk >= '0' && vk <= '9') kittyCode = vk;
                else if (vk == Key::kSpace) kittyCode = ' ';
                break;
        }
        const bool disambiguateMod = (mod > 1) || (kittyCode == 27 && (kflags & 1u));
        const bool reportAll = (kflags & 8u) != 0;
        if (kittyCode != 0 && (disambiguateMod || reportAll)) {
            char buf[32];
            if (mod > 1) std::snprintf(buf, sizeof(buf), "\x1b[%d;%du", kittyCode, mod);
            else std::snprintf(buf, sizeof(buf), "\x1b[%du", kittyCode);
            out.append(buf);
            return true;
        }
    }

    switch (vk) {
        case Key::kEnter:
            if (alt) out.push_back('\x1b');
            out.push_back('\r');
            return true;
        case Key::kBack:
            if (alt) out.push_back('\x1b');
            out.push_back(ctrl ? '\x08' : '\x7F');
            return true;
        case Key::kTab:
            if (shift) out.append("\x1b[Z");
            else out.push_back('\t');
            return true;
        case Key::kEscape:
            if (alt) out.push_back('\x1b');
            out.push_back('\x1b');
            return true;
        case Key::kUp: appendArrow(out, core.appCursorMode_, mod, 'A'); return true;
        case Key::kDown: appendArrow(out, core.appCursorMode_, mod, 'B'); return true;
        case Key::kRight: appendArrow(out, core.appCursorMode_, mod, 'C'); return true;
        case Key::kLeft: appendArrow(out, core.appCursorMode_, mod, 'D'); return true;
        case Key::kHome: appendArrow(out, core.appCursorMode_, mod, 'H'); return true;
        case Key::kEnd: appendArrow(out, core.appCursorMode_, mod, 'F'); return true;
        case Key::kInsert: appendCsiMod(out, 0, 2, mod, '~'); return true;
        case Key::kDelete: appendCsiMod(out, 0, 3, mod, '~'); return true;
        case Key::kPageUp: appendCsiMod(out, 0, 5, mod, '~'); return true;
        case Key::kPageDown: appendCsiMod(out, 0, 6, mod, '~'); return true;
        case Key::kF1:
        case Key::kF2:
        case Key::kF3:
        case Key::kF4: {
            const char f = static_cast<char>('P' + (vk - Key::kF1));
            if (mod > 1) {
                char buf[16];
                std::snprintf(buf, sizeof(buf), "\x1b[1;%d%c", mod, f);
                out.append(buf);
            } else {
                out.append("\x1bO");
                out.push_back(f);
            }
            return true;
        }
        case Key::kF5: appendCsiMod(out, 0, 15, mod, '~'); return true;
        case Key::kF6: appendCsiMod(out, 0, 17, mod, '~'); return true;
        case Key::kF7: appendCsiMod(out, 0, 18, mod, '~'); return true;
        case Key::kF8: appendCsiMod(out, 0, 19, mod, '~'); return true;
        case Key::kF9: appendCsiMod(out, 0, 20, mod, '~'); return true;
        case Key::kF10: appendCsiMod(out, 0, 21, mod, '~'); return true;
        case Key::kF11: appendCsiMod(out, 0, 23, mod, '~'); return true;
        case Key::kF12: appendCsiMod(out, 0, 24, mod, '~'); return true;
        default: break;
    }

    // Ctrl 组合键（不经由 WM_CHAR 二次投递，统一在此生成）
    if (ctrl) {
        if (vk >= 'A' && vk <= 'Z') {
            if (alt) out.push_back('\x1b');
            out.push_back(static_cast<char>(vk - 'A' + 1));
            return true;
        }
        if (vk == Key::kSpace || vk == '2') {
            if (alt) out.push_back('\x1b');
            out.push_back('\x00');
            return true;
        }
        if (vk == Key::kOemLBracket || vk == '3') {
            if (alt) out.push_back('\x1b');
            out.push_back('\x1b');
            return true;
        }
        if (vk == Key::kOemBackslash || vk == '4') {
            if (alt) out.push_back('\x1b');
            out.push_back('\x1c');
            return true;
        }
        if (vk == Key::kOemRBracket || vk == '5') {
            if (alt) out.push_back('\x1b');
            out.push_back('\x1d');
            return true;
        }
        if (vk == '6') {
            if (alt) out.push_back('\x1b');
            out.push_back('\x1e');
            return true;
        }
        if (vk == Key::kMinus || vk == '7' || vk == Key::kOemSlash) {
            if (alt) out.push_back('\x1b');
            out.push_back('\x1f');
            return true;
        }
        return false;
    }

    // Alt + 字符（readline Meta 键：ESC + 小写/大写字母或符号）
    if (alt) {
        char ch = 0;
        if (vk >= 'A' && vk <= 'Z') {
            ch = static_cast<char>(shift ? vk : (vk - 'A' + 'a'));
        } else if (vk >= '0' && vk <= '9') {
            ch = static_cast<char>(vk);
        } else if (vk == Key::kSpace) {
            ch = ' ';
        } else {
            switch (vk) {
                case Key::kOemSemicolon: ch = shift ? ':' : ';'; break;
                case Key::kPlus: ch = shift ? '+' : '='; break;
                case Key::kOemComma: ch = shift ? '<' : ','; break;
                case Key::kMinus: ch = shift ? '_' : '-'; break;
                case Key::kOemPeriod: ch = shift ? '>' : '.'; break;
                case Key::kOemSlash: ch = shift ? '?' : '/'; break;
                case Key::kOemBacktick: ch = shift ? '~' : '`'; break;
                case Key::kOemLBracket: ch = shift ? '{' : '['; break;
                case Key::kOemBackslash: ch = shift ? '|' : '\\'; break;
                case Key::kOemRBracket: ch = shift ? '}' : ']'; break;
                case Key::kOemQuote: ch = shift ? '"' : '\''; break;
                default: break;
            }
        }
        if (ch != 0) {
            out.push_back('\x1b');
            out.push_back(ch);
            return true;
        }
    }

    return false;
}

bool encodeMouse(const TerminalCore& core, MouseAction action, int button, int col, int row, bool shift, bool ctrl,
                 bool alt, std::string& out) {
    out.clear();
    if (core.mouseProtocol_ == TerminalCore::MouseProtocol::None) return false;
    if (action == MouseAction::Move &&
        core.mouseProtocol_ != TerminalCore::MouseProtocol::Any &&
        !(core.mouseProtocol_ == TerminalCore::MouseProtocol::Button && button >= 0)) {
        return false;
    }

    int cb = 0;
    if (action == MouseAction::WheelUp) cb = 64;
    else if (action == MouseAction::WheelDown) cb = 65;
    else if (action == MouseAction::Up && !core.mouseSgr_) cb = 3;
    else cb = (button >= 0 && button <= 2) ? button : 0;

    if (action == MouseAction::Move) cb += 32;
    if (shift) cb |= 4;
    if (alt) cb |= 8;
    if (ctrl) cb |= 16;

    const int cx = col + 1;
    const int cy = row + 1;

    if (core.mouseSgr_) {
        char buf[32];
        const char endCh = (action == MouseAction::Up) ? 'm' : 'M';
        std::snprintf(buf, sizeof(buf), "\x1b[<%d;%d;%d%c", cb, cx, cy, endCh);
        out.append(buf);
        return true;
    }
    if (cx <= 223 && cy <= 223) {
        out.append("\x1b[M");
        out.push_back(static_cast<char>(32 + cb));
        out.push_back(static_cast<char>(32 + cx));
        out.push_back(static_cast<char>(32 + cy));
        return true;
    }
    return false;
}

}  // namespace el::terminal::detail
