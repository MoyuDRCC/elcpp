// code 组件内部契约：扫描结果、语言/主题注册表版本与取色，只在 code_*.cpp 之间使用。
#pragma once

#include "el/widgets/code.h"

#include <memory>
#include <string>
#include <vector>

namespace el::ui {

// ASCII 大小写工具：语言名与关键字匹配只看 ASCII，避免 locale 依赖
inline wchar_t asciiLower(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}

inline bool asciiEqualsIgnoreCase(const wchar_t* a, const wchar_t* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (asciiLower(*a++) != asciiLower(*b++)) return false;
    }
    return *a == *b;
}

namespace detail {

// 一行代码的着色片段：扫描器产出，绘制期逐段取色
struct CodeSpanText {
    CodeToken kind = CodeToken::Plain;
    std::wstring text;
};
using ScannedLines = std::vector<std::vector<CodeSpanText>>;

// 语言表版本：注册新语言后自增，作为扫描缓存键的一部分
uint64_t languageRegistryVersion();
void bumpLanguageRegistryVersion();

// 名字/别名查语言；未注册时返回内置纯文本规则
const CodeLanguage& findLanguage(const wchar_t* name);

// 带行末干净词法边界元数据的扫描快照（用于流式增量续扫，严格等价于全量扫描）
struct IncrementalCodeScan {
    std::shared_ptr<const ScannedLines> lines;
    std::vector<uint8_t> lineCleanEnd;   // 1 表示该行末尾不处于跨行注释/多行串/续行宏/XML/CSS大括号内
    std::vector<size_t> lineEndOffsets;  // 该行对应 '\n' 后的源码字符偏移
};

// 解析并按内容缓存扫描结果（同一份代码与语言只扫一次）
std::shared_ptr<const ScannedLines> scanCode(const std::wstring& code, const CodeLanguage& language);

// 生成带行边界状态的全量或流式增量扫描快照（复用前序干净闭合行并返回复用行数）
IncrementalCodeScan scanCodeWithState(std::wstring_view code, const CodeLanguage& language);
IncrementalCodeScan scanCodeIncremental(const std::wstring& prevCode,
                                        const IncrementalCodeScan& prevScan,
                                        std::wstring_view newCode,
                                        const CodeLanguage& language,
                                        size_t* reusedLinesOut);

// 主题取色：扩展色 alpha 为 0 时回退到基础色
Color tokenColor(CodeToken kind, const CodeTheme& theme);
Color resolveLineNumberColor(const CodeTheme& theme);
Color resolveGutterBg(const CodeTheme& theme);
Color resolveLineHoverColor(const CodeTheme& theme);

}  // namespace detail

}  // namespace el::ui
