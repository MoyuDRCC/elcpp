// 内置编程语言定义表与线程安全语言注册中心。
#include "el/editor/language.h"
#include "editor_internal.h"

#include <cctype>
#include <mutex>
#include <utility>

namespace el::editor {

namespace {

std::vector<LanguageDef> buildBuiltinLanguages() {
    std::vector<LanguageDef> langs;

    // 1. C / C++
    langs.push_back(LanguageDef{
        .name = "cpp",
        .displayName = "C / C++",
        .aliases = { "c++", "c", "h", "hpp", "cc", "cxx", "inl", "hh" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .charLiteral = true,
        .rawCppString = true,
        .stringPrefix = true,
        .preprocessor = true,
        .cFamilyHeuristics = true,
        .keywords = { "alignas", "alignof", "and", "asm", "auto", "class", "concept", "const", "consteval",
                      "constexpr", "constinit", "const_cast", "decltype", "delete", "dynamic_cast", "enum",
                      "explicit", "export", "extern", "final", "friend", "import", "inline", "module",
                      "mutable", "namespace", "new", "noexcept", "not", "operator", "or", "override",
                      "private", "protected", "public", "requires", "reinterpret_cast", "sizeof", "static",
                      "static_assert", "static_cast", "struct", "template", "this", "typedef", "typeid",
                      "typename", "union", "using", "virtual", "volatile" },
        .controlKeywords = { "break", "case", "catch", "continue", "co_await", "co_return", "co_yield",
                             "default", "do", "else", "for", "goto", "if", "return", "switch", "throw",
                             "try", "while" },
        .types = { "bool", "char", "char8_t", "char16_t", "char32_t", "double", "float", "int", "long",
                   "short", "signed", "unsigned", "void", "wchar_t", "size_t", "ptrdiff_t", "intptr_t",
                   "uintptr_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t",
                   "int32_t", "int64_t", "string", "wstring", "string_view", "wstring_view", "vector",
                   "map", "unordered_map", "set", "unordered_set", "array", "span", "pair", "tuple",
                   "optional", "variant", "shared_ptr", "unique_ptr", "weak_ptr", "function", "mutex",
                   "thread", "atomic" },
        .constants = { "true", "false", "nullptr", "NULL", "SIZE_MAX" },
    });

    // 2. Rust
    langs.push_back(LanguageDef{
        .name = "rust",
        .displayName = "Rust",
        .aliases = { "rs" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .nestedBlockComments = true,
        .charLiteral = true,
        .stringPrefix = true,
        .cFamilyHeuristics = true,
        .keywords = { "as", "async", "await", "const", "crate", "dyn", "enum", "extern", "fn", "impl", "in",
                      "let", "mod", "move", "mut", "pub", "ref", "self", "Self", "static", "struct", "super",
                      "trait", "type", "unsafe", "use", "where" },
        .controlKeywords = { "break", "continue", "else", "for", "if", "loop", "match", "return", "while",
                             "yield" },
        .types = { "bool", "char", "str", "i8", "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32",
                   "u64", "u128", "usize", "f32", "f64", "String", "Vec", "Option", "Result", "Box", "Rc",
                   "Arc", "HashMap", "HashSet", "BTreeMap", "Pin", "Future" },
        .constants = { "true", "false", "Some", "None", "Ok", "Err" },
    });

    // 3. Go
    langs.push_back(LanguageDef{
        .name = "go",
        .displayName = "Go",
        .aliases = { "golang" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .backtickString = true,
        .charLiteral = true,
        .cFamilyHeuristics = true,
        .keywords = { "chan", "const", "func", "import", "interface", "map", "package", "struct", "type",
                      "var" },
        .controlKeywords = { "break", "case", "continue", "default", "defer", "else", "fallthrough", "for",
                             "go", "goto", "if", "range", "return", "select", "switch" },
        .types = { "any", "bool", "byte", "comparable", "complex64", "complex128", "error", "float32",
                   "float64", "int", "int8", "int16", "int32", "int64", "rune", "string", "uint", "uint8",
                   "uint16", "uint32", "uint64", "uintptr" },
        .constants = { "true", "false", "nil", "iota" },
    });

    // 4. Python
    langs.push_back(LanguageDef{
        .name = "python",
        .displayName = "Python",
        .aliases = { "py", "pyw" },
        .lineComment = "#",
        .singleQuoteString = true,
        .tripleQuoteString = true,
        .stringPrefix = true,
        .cFamilyHeuristics = true,
        .atDirective = true,
        .indentFolding = true,
        .keywords = { "and", "as", "assert", "async", "await", "class", "def", "del", "from", "global", "import",
                      "in", "is", "lambda", "nonlocal", "not", "or", "self", "cls" },
        .controlKeywords = { "break", "case", "continue", "elif", "else", "except", "finally", "for", "if",
                             "match", "pass", "raise", "return", "try", "while", "with", "yield" },
        .types = { "int", "float", "str", "bool", "bytes", "bytearray", "list", "dict", "tuple", "set",
                   "frozenset", "object", "type", "range", "Any", "Optional", "Union", "List", "Dict",
                   "Tuple", "Set", "Callable", "Sequence", "Exception" },
        .constants = { "True", "False", "None" },
        .builtins = { "print", "len", "enumerate", "zip", "map", "filter", "isinstance", "super", "open" },
    });

    // 5. TypeScript
    langs.push_back(LanguageDef{
        .name = "typescript",
        .displayName = "TypeScript",
        .aliases = { "ts", "tsx", "mts", "cts" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .singleQuoteString = true,
        .backtickString = true,
        .cFamilyHeuristics = true,
        .atDirective = true,
        .keywords = { "abstract", "as", "asserts", "async", "class", "const", "declare", "delete", "enum",
                      "export", "extends", "from", "function", "get", "implements", "import", "in", "infer",
                      "instanceof", "interface", "is", "keyof", "let", "module", "namespace", "new", "of",
                      "override", "private", "protected", "public", "readonly", "satisfies", "set", "static",
                      "super", "this", "type", "typeof", "var" },
        .controlKeywords = { "await", "break", "case", "catch", "continue", "default", "do", "else", "finally",
                             "for", "if", "return", "switch", "throw", "try", "while", "yield" },
        .types = { "any", "bigint", "boolean", "never", "number", "object", "string", "symbol", "unknown",
                   "void", "Array", "Promise", "Map", "Set", "Record", "Partial", "Required", "Readonly",
                   "Pick", "Omit", "Date", "RegExp", "Error" },
        .constants = { "true", "false", "null", "undefined", "NaN", "Infinity" },
        .builtins = { "console", "setTimeout", "clearTimeout", "parseInt", "parseFloat", "isNaN" },
    });

    // 6. JavaScript
    langs.push_back(LanguageDef{
        .name = "javascript",
        .displayName = "JavaScript",
        .aliases = { "js", "jsx", "mjs", "cjs" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .singleQuoteString = true,
        .backtickString = true,
        .cFamilyHeuristics = true,
        .keywords = { "as", "async", "class", "const", "debugger", "delete", "export", "extends", "from",
                      "function", "get", "import", "in", "instanceof", "let", "new", "of", "set", "static",
                      "super", "this", "typeof", "var", "void" },
        .controlKeywords = { "await", "break", "case", "catch", "continue", "default", "do", "else", "finally",
                             "for", "if", "return", "switch", "throw", "try", "while", "yield" },
        .types = { "Array", "Boolean", "Date", "Error", "Function", "Map", "Math", "Number", "Object",
                   "Promise", "RegExp", "Set", "String", "Symbol", "JSON", "console" },
        .constants = { "true", "false", "null", "undefined", "NaN", "Infinity" },
        .builtins = { "setTimeout", "clearTimeout", "parseInt", "parseFloat", "isNaN" },
    });

    // 7. C#
    langs.push_back(LanguageDef{
        .name = "csharp",
        .displayName = "C#",
        .aliases = { "cs", "c#" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .charLiteral = true,
        .stringPrefix = true,
        .preprocessor = true,
        .cFamilyHeuristics = true,
        .keywords = { "abstract", "as", "async", "await", "base", "checked", "class", "const", "delegate",
                      "enum", "event", "explicit", "extern", "fixed", "get", "implicit", "in", "init",
                      "interface", "internal", "is", "lock", "namespace", "new", "operator", "out", "override",
                      "params", "partial", "private", "protected", "public", "readonly", "record", "ref",
                      "required", "sealed", "set", "sizeof", "stackalloc", "static", "struct", "this",
                      "typeof", "unchecked", "unsafe", "using", "var", "virtual", "volatile", "where", "with" },
        .controlKeywords = { "break", "case", "catch", "continue", "default", "do", "else", "finally", "for",
                             "foreach", "goto", "if", "return", "switch", "throw", "try", "while", "yield" },
        .types = { "bool", "byte", "sbyte", "char", "decimal", "double", "float", "int", "uint", "long",
                   "ulong", "short", "ushort", "object", "string", "void", "dynamic", "Task", "List",
                   "Dictionary", "IEnumerable", "Span" },
        .constants = { "true", "false", "null" },
    });

    // 8. Java
    langs.push_back(LanguageDef{
        .name = "java",
        .displayName = "Java",
        .aliases = {},
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .charLiteral = true,
        .cFamilyHeuristics = true,
        .atDirective = true,
        .keywords = { "abstract", "assert", "class", "const", "enum", "extends", "final", "implements",
                      "import", "instanceof", "interface", "native", "new", "package", "private", "protected",
                      "public", "record", "sealed", "static", "strictfp", "super", "synchronized", "this",
                      "throws", "transient", "var", "volatile" },
        .controlKeywords = { "break", "case", "catch", "continue", "default", "do", "else", "finally", "for",
                             "if", "return", "switch", "throw", "try", "while", "yield" },
        .types = { "boolean", "byte", "char", "double", "float", "int", "long", "short", "void", "String",
                   "Object", "Integer", "Long", "Double", "Boolean", "List", "Map", "Set", "Optional" },
        .constants = { "true", "false", "null" },
    });

    // 9. JSON
    langs.push_back(LanguageDef{
        .name = "json",
        .displayName = "JSON",
        .aliases = { "jsonc" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .keyColonProperty = true,
        .constants = { "true", "false", "null" },
    });

    // 10. SQL
    langs.push_back(LanguageDef{
        .name = "sql",
        .displayName = "SQL",
        .aliases = { "mysql", "postgres", "sqlite" },
        .lineComment = "--",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .singleQuoteString = true,
        .ignoreCase = true,
        .keywords = { "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET", "DELETE",
                      "CREATE", "TABLE", "INDEX", "VIEW", "DROP", "ALTER", "ADD", "COLUMN", "PRIMARY", "KEY",
                      "FOREIGN", "REFERENCES", "JOIN", "INNER", "LEFT", "RIGHT", "FULL", "OUTER", "ON", "AS",
                      "AND", "OR", "NOT", "IN", "IS", "LIKE", "BETWEEN", "ORDER", "BY", "GROUP", "HAVING",
                      "LIMIT", "OFFSET", "DISTINCT", "UNION", "ALL", "EXISTS", "ASC", "DESC", "BEGIN",
                      "COMMIT", "ROLLBACK", "TRANSACTION", "DEFAULT", "UNIQUE", "CHECK", "CONSTRAINT" },
        .controlKeywords = { "CASE", "WHEN", "THEN", "ELSE", "END", "IF", "WHILE", "RETURN" },
        .types = { "INT", "INTEGER", "BIGINT", "SMALLINT", "DECIMAL", "NUMERIC", "FLOAT", "DOUBLE", "REAL",
                   "VARCHAR", "CHAR", "TEXT", "BLOB", "BOOLEAN", "BOOL", "DATE", "TIME", "TIMESTAMP", "JSON",
                   "JSONB", "UUID" },
        .constants = { "NULL", "TRUE", "FALSE", "CURRENT_TIMESTAMP" },
        .builtins = { "COUNT", "SUM", "AVG", "MIN", "MAX", "COALESCE", "IFNULL", "NULLIF", "CAST", "NOW",
                      "LOWER", "UPPER", "CONCAT" },
    });

    // 11. HTML / XML
    langs.push_back(LanguageDef{
        .name = "html",
        .displayName = "HTML / XML",
        .aliases = { "xml", "svg", "xhtml" },
        .blockCommentOpen = "<!--",
        .blockCommentClose = "-->",
        .singleQuoteString = true,
        .xmlTags = true,
    });

    // 12. CSS
    langs.push_back(LanguageDef{
        .name = "css",
        .displayName = "CSS",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .singleQuoteString = true,
        .keyColonProperty = true,
        .atDirective = true,
        .cssRules = true,
        .keywords = { "important", "inherit", "initial", "unset", "none", "auto", "solid", "dashed", "flex",
                      "grid", "block", "inline", "inline-block", "relative", "absolute", "fixed", "sticky",
                      "hidden", "visible", "center", "nowrap", "wrap" },
    });

    // 13. SCSS / LESS
    langs.push_back(LanguageDef{
        .name = "scss",
        .displayName = "SCSS",
        .aliases = { "less" },
        .lineComment = "//",
        .blockCommentOpen = "/*",
        .blockCommentClose = "*/",
        .singleQuoteString = true,
        .keyColonProperty = true,
        .atDirective = true,
        .cssRules = true,
        .keywords = { "important", "inherit", "initial", "unset", "none", "auto", "solid", "dashed", "flex",
                      "grid", "block", "inline", "inline-block", "relative", "absolute", "fixed", "sticky",
                      "hidden", "visible", "center", "nowrap", "wrap" },
    });

    // 14. YAML
    langs.push_back(LanguageDef{
        .name = "yaml",
        .displayName = "YAML",
        .aliases = { "yml" },
        .lineComment = "#",
        .singleQuoteString = true,
        .keyColonProperty = true,
        .indentFolding = true,
        .constants = { "true", "false", "null", "yes", "no", "on", "off" },
    });

    // 15. Shell / Bash
    langs.push_back(LanguageDef{
        .name = "shell",
        .displayName = "Shell",
        .aliases = { "sh", "bash", "zsh", "ps1", "powershell" },
        .lineComment = "#",
        .singleQuoteString = true,
        .backtickString = true,
        .shellVars = true,
        .keywords = { "export", "local", "readonly", "declare", "function", "alias", "unalias", "source",
                      "echo", "printf", "read", "cd", "pwd", "exit", "set", "unset", "shift", "trap" },
        .controlKeywords = { "if", "then", "else", "elif", "fi", "for", "in", "do", "done", "while", "until",
                             "case", "esac", "select", "break", "continue", "return" },
        .constants = { "true", "false" },
    });

    // 16. Markdown
    langs.push_back(LanguageDef{
        .name = "markdown",
        .displayName = "Markdown",
        .aliases = { "md" },
        .backtickString = true,
        .markdownRules = true,
    });

    // 17. CMake
    langs.push_back(LanguageDef{
        .name = "cmake",
        .displayName = "CMake",
        .aliases = { "cmakelists" },
        .lineComment = "#",
        .ignoreCase = true,
        .shellVars = true,
        .keywords = { "cmake_minimum_required", "project", "add_executable", "add_library",
                      "target_link_libraries", "target_include_directories", "target_compile_options",
                      "target_compile_definitions", "target_sources", "set", "unset", "option", "find_package",
                      "include", "install", "add_custom_command", "add_custom_target", "configure_file",
                      "file", "list", "string", "message", "function", "endfunction", "macro", "endmacro",
                      "PUBLIC", "PRIVATE", "INTERFACE", "STATIC", "SHARED", "REQUIRED", "FATAL_ERROR" },
        .controlKeywords = { "if", "elseif", "else", "endif", "foreach", "endforeach", "while", "endwhile",
                             "break", "continue", "return" },
        .constants = { "ON", "OFF", "TRUE", "FALSE", "WIN32", "UNIX", "APPLE", "MSVC" },
    });

    // 18. Vue SFC 嵌入式单文件模板组件（HTML 宿主 + <template>/<script>/<style> 子语言委托）
    auto probeLangAttr = [](std::string_view tag, std::string_view targetAttr) -> std::string {
        char quote = '\0';
        for (size_t i = 0; i + targetAttr.size() + 2 <= tag.size(); ++i) {
            const char c = tag[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < tag.size()) ++i;
                else if (c == quote) quote = '\0';
                continue;
            }
            if (c == '"' || c == '\'') {
                quote = c;
                continue;
            }
            if (i > 0 && tag[i - 1] != ' ' && tag[i - 1] != '\t' && tag[i - 1] != '\r' && tag[i - 1] != '\n') {
                continue;
            }
            if (!detail::asciiEqualsIgnoreCase(tag.substr(i, targetAttr.size()), targetAttr)) continue;
            size_t k = i + targetAttr.size();
            while (k < tag.size() && (tag[k] == ' ' || tag[k] == '\t')) ++k;
            if (k >= tag.size() || tag[k] != '=') continue;
            ++k;
            while (k < tag.size() && (tag[k] == ' ' || tag[k] == '\t')) ++k;
            if (k >= tag.size()) break;
            const char q = tag[k];
            if (q == '"' || q == '\'') {
                const size_t end = tag.find(q, k + 1);
                if (end != std::string_view::npos && end > k + 1) {
                    return std::string(tag.substr(k + 1, end - (k + 1)));
                }
            }
        }
        return {};
    };
    langs.push_back(LanguageDef{
        .name = "vue",
        .displayName = "Vue SFC",
        .aliases = { "sfc" },
        .blockCommentOpen = "<!--",
        .blockCommentClose = "-->",
        .singleQuoteString = true,
        .xmlTags = true,
        .embeddedRules = {
            EmbeddedRule{
                .openDelimiter = "<script",
                .closeDelimiter = "</script>",
                .defaultSubLang = "javascript",
                .matchOpenTagClose = true,
                .resolveSubLang = [probeLangAttr](std::string_view tag) -> std::string {
                    const std::string val = probeLangAttr(tag, "lang");
                    if (detail::asciiEqualsIgnoreCase(val, "ts") || detail::asciiEqualsIgnoreCase(val, "tsx") ||
                        detail::asciiEqualsIgnoreCase(val, "typescript")) {
                        return "typescript";
                    }
                    return val.empty() ? std::string{} : std::string("javascript");
                },
            },
            EmbeddedRule{
                .openDelimiter = "<style",
                .closeDelimiter = "</style>",
                .defaultSubLang = "css",
                .matchOpenTagClose = true,
                .resolveSubLang = [probeLangAttr](std::string_view tag) -> std::string {
                    const std::string val = probeLangAttr(tag, "lang");
                    if (detail::asciiEqualsIgnoreCase(val, "scss") || detail::asciiEqualsIgnoreCase(val, "less")) {
                        return "scss";
                    }
                    return val.empty() ? std::string{} : std::string("css");
                },
            },
            EmbeddedRule{
                .openDelimiter = "<template",
                .closeDelimiter = "</template>",
                .defaultSubLang = "html",
                .matchOpenTagClose = true,
            },
        },
    });

    // 19. PlainText
    langs.push_back(LanguageDef{
        .name = "plaintext",
        .displayName = "Plain Text",
        .aliases = { "text", "txt", "plain" },
    });

    // 为内置语言按数据配置默认自动闭合/选区包裹对（纯文本不自动配对）
    for (auto& d : langs) {
        if (d.name == "plaintext" || !d.autoClosingPairs.empty()) continue;
        d.autoClosingPairs = { { "(", ")" }, { "[", "]" }, { "{", "}" }, { "\"", "\"" } };
        if (d.singleQuoteString || d.name == "python" || d.name == "shell" || d.name == "yaml") {
            d.autoClosingPairs.push_back({ "'", "'" });
        }
        if (d.backtickString) {
            d.autoClosingPairs.push_back({ "`", "`" });
        }
        d.surroundingPairs = d.autoClosingPairs;
    }

    return langs;
}

std::mutex& registryMutex() {
    static std::mutex m;
    return m;
}

std::shared_ptr<const LanguageDef> plaintextLanguage() {
    static const auto kPlain = std::make_shared<const LanguageDef>(LanguageDef{
        .name = "plaintext",
        .displayName = "Plain Text",
        .aliases = { "text", "txt", "plain" },
    });
    return kPlain;
}

std::vector<std::shared_ptr<const LanguageDef>>& registryLanguages() {
    static std::vector<std::shared_ptr<const LanguageDef>> langs = [] {
        std::vector<std::shared_ptr<const LanguageDef>> ptrs;
        auto built = buildBuiltinLanguages();
        ptrs.reserve(built.size());
        for (auto& d : built) {
            ptrs.push_back(std::make_shared<const LanguageDef>(std::move(d)));
        }
        return ptrs;
    }();
    return langs;
}

}  // namespace

bool RegisterLanguage(LanguageDef def) {
    if (def.name.empty()) return false;
    std::lock_guard<std::mutex> lk(registryMutex());
    auto& langs = registryLanguages();
    auto nextPtr = std::make_shared<const LanguageDef>(std::move(def));
    for (auto& existing : langs) {
        if (detail::asciiEqualsIgnoreCase(existing->name, nextPtr->name)) {
            existing = std::move(nextPtr);
            return true;
        }
    }
    langs.push_back(std::move(nextPtr));
    return true;
}

std::shared_ptr<const LanguageDef> FindLanguage(std::string_view name) {
    std::lock_guard<std::mutex> lk(registryMutex());
    const auto& langs = registryLanguages();
    if (!name.empty()) {
        // 先精确匹配主语言名，再匹配别名，确保自定义主名始终优先于其他语言的别名
        for (const auto& l : langs) {
            if (detail::asciiEqualsIgnoreCase(l->name, name)) return l;
        }
        for (const auto& l : langs) {
            for (const auto& alias : l->aliases) {
                if (detail::asciiEqualsIgnoreCase(alias, name)) return l;
            }
        }
    }
    return plaintextLanguage();
}

uint16_t FindLanguageIndex(std::string_view name) {
    if (name.empty()) return 0;
    std::lock_guard<std::mutex> lk(registryMutex());
    const auto& langs = registryLanguages();
    for (size_t i = 0; i < langs.size(); ++i) {
        if (detail::asciiEqualsIgnoreCase(langs[i]->name, name)) return static_cast<uint16_t>(i + 1);
    }
    for (size_t i = 0; i < langs.size(); ++i) {
        for (const auto& alias : langs[i]->aliases) {
            if (detail::asciiEqualsIgnoreCase(alias, name)) return static_cast<uint16_t>(i + 1);
        }
    }
    return 0;
}

std::shared_ptr<const LanguageDef> LanguageByIndex(uint16_t index) {
    if (index == 0) return {};
    std::lock_guard<std::mutex> lk(registryMutex());
    const auto& langs = registryLanguages();
    const size_t i = static_cast<size_t>(index - 1);
    return (i < langs.size()) ? langs[i] : std::shared_ptr<const LanguageDef>{};
}

std::vector<std::string> ListLanguages() {
    std::lock_guard<std::mutex> lk(registryMutex());
    std::vector<std::string> out;
    for (const auto& l : registryLanguages()) out.push_back(l->name);
    return out;
}

}  // namespace el::editor
