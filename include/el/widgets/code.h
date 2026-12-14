// 代码块：轻量语法高亮。语言与配色都是"一张表"，新增语言/主题不写新代码。
#pragma once

#include "el/core/composer.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// 语法分类：扫描器产出这些语义/词法类别，配色由 CodeTheme 决定，与具体语言无关
enum class CodeToken : uint8_t {
    Plain,
    Keyword,
    ControlKeyword,
    Type,
    Function,
    Property,
    String,
    Comment,
    Number,
    Punct,
    Preproc,
    Macro,
};

// 语言规则表：注释符号、字符串形式、关键字集合与轻量语义开关。
// 关键字/类型名/别名数组的生命周期必须长于使用期（内置语言用静态数组）
struct CodeLanguage {
    const wchar_t* name = L"text";
    const wchar_t* lineComment = nullptr;         // 例：L"//"
    const wchar_t* blockCommentOpen = nullptr;    // 例：L"/*"
    const wchar_t* blockCommentClose = nullptr;   // 例：L"*/"
    const wchar_t* const* keywords = nullptr;
    std::size_t keywordCount = 0;
    const wchar_t* const* types = nullptr;
    std::size_t typeCount = 0;
    bool singleQuoteString = false;  // sh / py / js / sql 一类语言用 '...' 表示字符串
    bool preprocessor = false;       // 行首 '#' 预处理指令（C/C++/C#）
    // ---- 扩展字段（置后以兼容既有指定初始化） ----
    const wchar_t* const* aliases = nullptr;
    std::size_t aliasCount = 0;
    const wchar_t* const* controlKeywords = nullptr;
    std::size_t controlKeywordCount = 0;
    const wchar_t* displayName = nullptr;  // 顶栏显示名（为空时用 name）
    bool backtickString = false;           // `...` 模板/原始字符串（js / ts / go / md）
    bool tripleQuoteString = false;        // """...""" / '''...''' 多行字符串（py）
    bool charLiteral = false;              // C/C++/Rust/C#/Java 单引号字符字面量
    bool rawCppString = false;             // C++ R"delim(...)delim"
    bool stringPrefix = false;             // L"..." / u8"..." / f"..." / r"..." 等前缀
    bool ignoreCase = false;               // SQL 等大小写不敏感关键字
    bool cFamilyHeuristics = false;        // 识别 fn()、.prop、PascalCase 类型与 ALL_CAPS 宏
    bool keyColonProperty = false;         // "key": / key: 识别为 Property（json / yaml / css）
    bool atDirective = false;              // @decorator / @media 等识别为 Preproc
    bool shellVars = false;                // $VAR / ${VAR} 变量高亮
    bool xmlTags = false;                  // HTML/XML 标签与属性高亮
    bool cssRules = false;                 // CSS #hex 颜色、选择器与单位数字
    bool markdownRules = false;            // Markdown 标题/引用/代码围栏/行内代码
};

// 高亮主题：一套配色即一张表。内置 vs（亮）与 vs-dark（暗），默认按界面亮暗自动选
struct CodeTheme {
    const wchar_t* name = L"vs";
    Color background{};
    Color plain{};
    Color keyword{};
    Color type{};
    Color string{};
    Color number{};
    Color comment{};
    Color preproc{};
    // ---- 扩展配色（alpha == 0 时在运行时自动回退到基础配色） ----
    Color controlKeyword{};
    Color function{};
    Color property{};
    Color macro{};
    Color punct{};
    Color lineNumber{};
    Color gutterBg{};
    Color lineHover{};
};

// 注册（或同名覆盖）语言与主题；name 为空、或规则自相矛盾时返回 false
bool RegisterCodeLanguage(const CodeLanguage& language);
bool RegisterCodeTheme(const CodeTheme& theme);

// 按名字取主题；name 为空时跟随界面亮暗（亮色取 vs，暗色取 vs-dark）
const CodeTheme& FindCodeTheme(const wchar_t* name);

// 代码块顶栏自定义操作按钮
struct CodeBlockAction {
    std::wstring key;
    std::wstring label;            // 按钮短文案（如 L"运行" / L"下载"）
    std::wstring tooltip;
    bool disabled = false;
    std::function<void(std::wstring_view code, std::wstring_view language)> onClick;
};

struct CodeBlockProps {
    std::wstring_view code;
    const wchar_t* language = L"cpp";  // 未注册的语言退化为纯文本
    const wchar_t* theme = nullptr;    // 为空：亮色用 vs、暗色用 vs-dark
    bool showLineNumbers = true;
    float fontSize = 12.f;
    float lineHeight = 18.f;
    float padding = -1.f;  // <0 取 space.md
    bool framed = true;    // false 时不画底色 / 描边 / 圆角，由外层容器负责
    bool showHeader = false;       // 显示顶部语言标签栏与复制按钮
    bool showCopy = true;          // framed 为 true 且无顶栏时，悬停右上角显示快捷复制按钮
    const wchar_t* title = nullptr;  // 顶栏自定义标题（为空时显示语言名）
    // ---- 扩展字段（置后以保持既有指定初始化 100% 兼容） ----
    bool enableHighlight = true;     // false 时以纯文本等宽渲染，跳过词法着色
    int lineNumberStart = 1;         // 起始行号（支持自定义偏移）
    bool collapsible = false;        // showHeader 时显示折叠/展开切换按钮
    bool defaultCollapsed = false;   // 初始是否折叠
    float maxHeight = 0.f;           // >0 时代码区限高并开启内部纵向滚动
    const std::vector<CodeBlockAction>* actions = nullptr;  // 顶栏右侧自定义操作按钮
    const wchar_t* copyLabel = nullptr;    // 复制按钮文案覆写（为空默认 L"复制"）
    const wchar_t* copiedLabel = nullptr;  // 已复制文案覆写（为空默认 L"已复制"）
    bool stickyHeader = false;             // 长代码块滚动时顶栏吸顶
    float stickyTopY = 0.f;                // 吸顶基准 Y（窗口坐标，通常取外层 Scroll 视口顶边）
    bool highlightDiffLines = true;        // language 为 diff/patch 时自动对 +/-/@@ 行着语义底色
    bool streaming = false;                // 流式追加模式：启用行级增量词法扫描与行宽缓存，避免全量重扫
    bool animateNewLines = false;          // 流式新增代码行渐入动画（纯绘制期 Per-Color Alpha，零离屏层）
    bool showStreamingCaret = false;       // 在末行代码尾部绘制柔和呼吸光标
};

// 代码块：自带主题底色 + 1px 描边 + 行号 + 悬停复制/横向滚动；解析结果按内容缓存
void CodeBlock(const CodeBlockProps& props, Modifier m = {});

}  // namespace el::ui
