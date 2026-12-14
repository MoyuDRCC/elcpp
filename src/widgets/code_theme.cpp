// 代码高亮主题表与取色：一套配色 = 一张表；扩展色 alpha 为 0 时回退到基础色。
#include "code_internal.h"

#include "el/core/theme.h"

#include <string>
#include <vector>

namespace el::ui {
namespace {

const CodeTheme kVsLight{
    .name = L"vs",
    .background = Color(0xFFFFFFFFu),
    .plain = Color(0xFF1E1E1Eu),
    .keyword = Color(0xFF0000FFu),        // 关键字：纯蓝
    .type = Color(0xFF2B91AFu),           // 类型/枚举/类：青
    .string = Color(0xFFA31515u),         // 字符串/头文件路径：暗红
    .number = Color(0xFF098658u),         // 数字：深绿
    .comment = Color(0xFF008000u),        // 注释：绿
    .preproc = Color(0xFF808080u),        // 预处理指令：灰
    .controlKeyword = Color(0xFF8F08C4u), // 控制流关键字：VS 紫
    .function = Color(0xFF74531Fu),       // 函数/方法：VS 褐金
    .property = Color(0xFF0451A5u),       // 成员/键/属性：深海蓝
    .macro = Color(0xFF6F008Au),          // 宏/常量：紫红
    .punct = Color(0xFF383838u),          // 标点：深灰
    .lineNumber = Color(0xFF8A94A6u),     // 行号：柔和灰蓝
    .gutterBg = Color(0xFFF8F9FBu),       // 行号区底色
    .lineHover = Color(0x08000000u),      // 悬停行高亮
};

const CodeTheme kVsDark{
    .name = L"vs-dark",
    .background = Color(0xFF1E1E1Eu),
    .plain = Color(0xFFD4D4D4u),
    .keyword = Color(0xFF569CD6u),
    .type = Color(0xFF4EC9B0u),
    .string = Color(0xFFCE9178u),
    .number = Color(0xFFB5CEA8u),
    .comment = Color(0xFF6A9955u),
    .preproc = Color(0xFFC586C0u),
    .controlKeyword = Color(0xFFD8A0DFu),
    .function = Color(0xFFDCDCAAu),
    .property = Color(0xFF9CDCFEu),
    .macro = Color(0xFFBEB7FFu),
    .punct = Color(0xFFC8C8C8u),
    .lineNumber = Color(0xFF858585u),
    .gutterBg = Color(0xFF242426u),
    .lineHover = Color(0x0BFFFFFFu),
};

const CodeTheme kGithubLight{
    .name = L"github-light",
    .background = Color(0xFFFFFFFFu),
    .plain = Color(0xFF24292Fu),
    .keyword = Color(0xFFCF222Eu),
    .type = Color(0xFF953800u),
    .string = Color(0xFF0A3069u),
    .number = Color(0xFF0550AEu),
    .comment = Color(0xFF6E7781u),
    .preproc = Color(0xFF8250DFu),
    .controlKeyword = Color(0xFFCF222Eu),
    .function = Color(0xFF8250DFu),
    .property = Color(0xFF0550AEu),
    .macro = Color(0xFF0550AEu),
    .punct = Color(0xFF24292Fu),
    .lineNumber = Color(0xFF8C959Fu),
    .gutterBg = Color(0xFFF6F8FAu),
    .lineHover = Color(0x08000000u),
};

const CodeTheme kOneDark{
    .name = L"one-dark",
    .background = Color(0xFF282C34u),
    .plain = Color(0xFFABB2BFu),
    .keyword = Color(0xFFC678DDu),
    .type = Color(0xFFE5C07Bu),
    .string = Color(0xFF98C379u),
    .number = Color(0xFFD19A66u),
    .comment = Color(0xFF5C6370u),
    .preproc = Color(0xFFC678DDu),
    .controlKeyword = Color(0xFFC678DDu),
    .function = Color(0xFF61AFEFu),
    .property = Color(0xFFE06C75u),
    .macro = Color(0xFFD19A66u),
    .punct = Color(0xFFABB2BFu),
    .lineNumber = Color(0xFF636D83u),
    .gutterBg = Color(0xFF21252Bu),
    .lineHover = Color(0x0BFFFFFFu),
};

std::vector<CodeTheme>& Themes() {
    static std::vector<CodeTheme> themes{ kVsLight, kVsDark, kGithubLight, kOneDark };
    return themes;
}

Color orFallback(Color c, Color fallback) { return c.a() != 0 ? c : fallback; }

}  // namespace

const CodeTheme& FindCodeTheme(const wchar_t* name) {
    auto& themes = Themes();
    if (name && *name) {
        for (const auto& theme : themes) {
            if (theme.name && asciiEqualsIgnoreCase(theme.name, name)) return theme;
        }
    }
    // 未指定或未注册：跟随界面亮暗，亮色用 vs、暗色用 vs-dark
    return Theme::current().dark() ? themes[1] : themes[0];
}

bool RegisterCodeTheme(const CodeTheme& theme) {
    if (!theme.name || !*theme.name) return false;
    auto& themes = Themes();
    for (auto& existing : themes) {
        if (existing.name && asciiEqualsIgnoreCase(existing.name, theme.name)) {
            existing = theme;
            return true;
        }
    }
    themes.push_back(theme);
    return true;
}

namespace detail {

Color tokenColor(CodeToken kind, const CodeTheme& theme) {
    switch (kind) {
        case CodeToken::Keyword: return theme.keyword;
        case CodeToken::ControlKeyword: return orFallback(theme.controlKeyword, theme.keyword);
        case CodeToken::Type: return theme.type;
        case CodeToken::Function: return orFallback(theme.function, theme.plain);
        case CodeToken::Property: return orFallback(theme.property, theme.plain);
        case CodeToken::String: return theme.string;
        case CodeToken::Number: return theme.number;
        case CodeToken::Comment: return theme.comment;
        case CodeToken::Preproc: return theme.preproc;
        case CodeToken::Macro: return orFallback(theme.macro, theme.preproc);
        case CodeToken::Punct: return orFallback(theme.punct, theme.plain);
        default: return theme.plain;
    }
}

Color resolveLineNumberColor(const CodeTheme& theme) {
    return orFallback(theme.lineNumber, theme.comment.withAlpha(0.65f));
}

Color resolveGutterBg(const CodeTheme& theme) {
    if (theme.gutterBg.a() != 0) return theme.gutterBg;
    const bool isDark = theme.background.r() < 128;
    return isDark ? theme.background.mix(Color(0xFFFFFFFFu), 0.03f)
                  : theme.background.mix(Color(0xFF000000u), 0.025f);
}

Color resolveLineHoverColor(const CodeTheme& theme) {
    if (theme.lineHover.a() != 0) return theme.lineHover;
    const bool isDark = theme.background.r() < 128;
    return isDark ? Color(0x0BFFFFFFu) : Color(0x08000000u);
}

}  // namespace detail

}  // namespace el::ui
