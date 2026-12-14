// 内置语言规则表与注册表：一种语言 = 一张表，扫描器只有一份。
// 关键字/类型/别名数组的生命周期必须长于使用期，因此全部是静态数组。
#include "code_internal.h"

#include <iterator>
#include <string>
#include <vector>

namespace el::ui {
namespace {

// ---------------- 内置语言规则表 ----------------

// C / C++
const wchar_t* const kCppAliases[] = { L"c++", L"c", L"h", L"hpp", L"cc", L"cxx", L"inl" };
const wchar_t* const kCppControlKeywords[] = {
    L"break", L"case", L"catch", L"continue", L"co_await", L"co_return", L"co_yield", L"default",
    L"do",    L"else", L"for",   L"goto",     L"if",       L"return",    L"switch",   L"throw",
    L"try",   L"while",
};
const wchar_t* const kCppKeywords[] = {
    L"alignas",   L"alignof",  L"and",      L"asm",       L"auto",     L"class",    L"concept",
    L"const",     L"consteval", L"constexpr", L"constinit", L"const_cast", L"decltype", L"delete",
    L"dynamic_cast", L"enum",  L"explicit", L"export",    L"extern",   L"false",    L"final",
    L"friend",    L"import",   L"inline",   L"module",    L"mutable",  L"namespace", L"new",
    L"noexcept",  L"not",      L"nullptr",  L"operator",  L"or",       L"override", L"private",
    L"protected", L"public",   L"requires", L"reinterpret_cast", L"sizeof", L"static",
    L"static_assert", L"static_cast", L"struct", L"template", L"this", L"true", L"typedef",
    L"typeid",    L"typename", L"union",    L"using",     L"virtual",  L"volatile",
};
const wchar_t* const kCppTypes[] = {
    L"bool",     L"char",      L"char8_t",   L"char16_t",     L"char32_t", L"double",
    L"float",    L"int",       L"long",      L"short",        L"signed",   L"unsigned",
    L"void",     L"wchar_t",   L"size_t",    L"ptrdiff_t",    L"intptr_t", L"uintptr_t",
    L"uint8_t",  L"uint16_t",  L"uint32_t",  L"uint64_t",     L"int8_t",   L"int16_t",
    L"int32_t",  L"int64_t",   L"string",    L"wstring",      L"string_view", L"wstring_view",
    L"vector",   L"map",       L"unordered_map", L"set",      L"unordered_set", L"array",
    L"span",     L"pair",      L"tuple",     L"optional",     L"variant",  L"shared_ptr",
    L"unique_ptr", L"weak_ptr", L"function", L"mutex",        L"thread",   L"atomic",
};

// C#
const wchar_t* const kCSharpAliases[] = { L"cs", L"c#" };
const wchar_t* const kCSharpControlKeywords[] = {
    L"break", L"case",   L"catch",  L"continue", L"default", L"do",    L"else",  L"finally",
    L"for",   L"foreach", L"goto",  L"if",       L"return",  L"switch", L"throw", L"try",
    L"while", L"yield",
};
const wchar_t* const kCSharpKeywords[] = {
    L"abstract", L"as",       L"async",    L"await",     L"base",      L"checked",  L"class",
    L"const",    L"delegate", L"enum",     L"event",     L"explicit",  L"extern",   L"false",
    L"fixed",    L"get",      L"implicit", L"in",        L"init",      L"interface", L"internal",
    L"is",       L"lock",     L"namespace", L"new",      L"null",      L"operator", L"out",
    L"override", L"params",   L"partial",  L"private",   L"protected", L"public",   L"readonly",
    L"record",   L"ref",      L"required", L"sealed",    L"set",       L"sizeof",   L"stackalloc",
    L"static",   L"struct",   L"this",     L"true",      L"typeof",    L"unchecked", L"unsafe",
    L"using",    L"var",      L"virtual",  L"volatile",  L"where",     L"with",
};
const wchar_t* const kCSharpTypes[] = {
    L"bool",   L"byte",   L"sbyte",  L"char",   L"decimal", L"double", L"float",
    L"int",    L"uint",   L"nint",   L"nuint",  L"long",    L"ulong",  L"short",
    L"ushort", L"object", L"string", L"void",   L"dynamic", L"Task",   L"List",
    L"Dictionary", L"IEnumerable", L"Span",
};

// Java
const wchar_t* const kJavaControlKeywords[] = {
    L"break", L"case", L"catch", L"continue", L"default", L"do", L"else", L"finally",
    L"for",   L"if",   L"return", L"switch",  L"throw",   L"try", L"while", L"yield",
};
const wchar_t* const kJavaKeywords[] = {
    L"abstract", L"assert",   L"class",     L"const",     L"enum",      L"extends",    L"false",
    L"final",    L"implements", L"import",  L"instanceof", L"interface", L"native",    L"new",
    L"null",     L"package",  L"private",   L"protected", L"public",    L"record",     L"sealed",
    L"static",   L"strictfp", L"super",     L"synchronized", L"this",   L"throws",     L"transient",
    L"true",     L"var",      L"volatile",
};
const wchar_t* const kJavaTypes[] = {
    L"boolean", L"byte", L"char", L"double", L"float", L"int", L"long", L"short", L"void",
    L"String",  L"Object", L"Integer", L"Long", L"Double", L"Boolean", L"List", L"Map", L"Set",
};

// Python
const wchar_t* const kPythonAliases[] = { L"py", L"pyw" };
const wchar_t* const kPythonControlKeywords[] = {
    L"break", L"case",   L"continue", L"elif",  L"else",  L"except", L"finally",
    L"for",   L"if",     L"match",    L"pass",  L"raise", L"return", L"try",
    L"while", L"with",   L"yield",
};
const wchar_t* const kPythonKeywords[] = {
    L"False",  L"None",     L"True",  L"and",    L"as",     L"assert", L"async",
    L"await",  L"class",    L"def",   L"del",    L"from",   L"global", L"import",
    L"in",     L"is",       L"lambda", L"nonlocal", L"not", L"or",     L"self",
    L"cls",
};
const wchar_t* const kPythonTypes[] = {
    L"int",    L"float", L"str",   L"bool",   L"bytes", L"bytearray", L"list",
    L"dict",   L"tuple", L"set",   L"frozenset", L"object", L"type",  L"range",
    L"Any",    L"Optional", L"Union", L"List", L"Dict",  L"Tuple",    L"Set",
    L"Callable", L"Sequence", L"Exception",
};

// JavaScript / TypeScript
const wchar_t* const kJsAliases[] = { L"js", L"jsx", L"mjs", L"cjs" };
const wchar_t* const kTsAliases[] = { L"ts", L"tsx", L"mts", L"cts" };
const wchar_t* const kJsControlKeywords[] = {
    L"await", L"break",   L"case",  L"catch",  L"continue", L"default", L"do",     L"else",
    L"finally", L"for",   L"if",    L"return", L"switch",   L"throw",   L"try",    L"while",
    L"yield",
};
const wchar_t* const kJsKeywords[] = {
    L"as",      L"async",   L"class",   L"const",     L"debugger", L"delete",  L"export",
    L"extends", L"false",   L"from",    L"function",  L"get",      L"import",  L"in",
    L"instanceof", L"let",  L"new",     L"null",      L"of",       L"set",     L"static",
    L"super",   L"this",    L"true",    L"typeof",    L"undefined", L"var",    L"void",
};
const wchar_t* const kTsKeywords[] = {
    L"abstract", L"as",     L"asserts", L"async",    L"class",    L"const",     L"declare",
    L"delete",   L"enum",   L"export",  L"extends",  L"false",    L"from",      L"function",
    L"get",      L"implements", L"import", L"in",     L"infer",    L"instanceof", L"interface",
    L"is",       L"keyof",  L"let",     L"module",   L"namespace", L"new",      L"null",
    L"of",       L"override", L"private", L"protected", L"public", L"readonly", L"satisfies",
    L"set",      L"static", L"super",   L"this",     L"true",     L"type",      L"typeof",
    L"undefined", L"var",   L"void",
};
const wchar_t* const kTsTypes[] = {
    L"any",    L"bigint",  L"boolean", L"never",  L"number",  L"object", L"string",
    L"symbol", L"unknown", L"Array",   L"Date",   L"Error",   L"Map",    L"Partial",
    L"Promise", L"Record", L"RegExp",  L"Required", L"Set",
};

// Rust
const wchar_t* const kRustAliases[] = { L"rs" };
const wchar_t* const kRustControlKeywords[] = {
    L"break", L"continue", L"else", L"for", L"if", L"loop", L"match", L"return", L"while",
};
const wchar_t* const kRustKeywords[] = {
    L"as",    L"async", L"await", L"const", L"crate", L"dyn",   L"enum",   L"extern",
    L"false", L"fn",    L"impl",  L"in",    L"let",   L"mod",   L"move",   L"mut",
    L"pub",   L"ref",   L"self",  L"Self",  L"static", L"struct", L"super", L"trait",
    L"true",  L"type",  L"unsafe", L"use",  L"where",
};
const wchar_t* const kRustTypes[] = {
    L"bool",  L"char",  L"str",   L"i8",   L"i16",  L"i32",  L"i64",  L"i128",  L"isize",
    L"u8",    L"u16",   L"u32",   L"u64",  L"u128", L"usize", L"f32", L"f64",
    L"String", L"Vec",  L"Option", L"Result", L"Box", L"Rc", L"Arc", L"HashMap", L"HashSet",
};

// Go
const wchar_t* const kGoAliases[] = { L"golang" };
const wchar_t* const kGoControlKeywords[] = {
    L"break", L"case",  L"continue", L"default", L"defer", L"else", L"fallthrough",
    L"for",   L"go",    L"goto",     L"if",      L"range", L"return", L"select",
    L"switch",
};
const wchar_t* const kGoKeywords[] = {
    L"chan",  L"const", L"false", L"func", L"import", L"interface", L"iota",
    L"map",   L"nil",   L"package", L"struct", L"true", L"type", L"var",
};
const wchar_t* const kGoTypes[] = {
    L"any",    L"bool",    L"byte",   L"comparable", L"complex64", L"complex128", L"error",
    L"float32", L"float64", L"int",   L"int8",       L"int16",     L"int32",      L"int64",
    L"rune",   L"string",  L"uint",   L"uint8",      L"uint16",    L"uint32",     L"uint64",
    L"uintptr",
};

// JSON / YAML / SQL / CSS / CMake / Shell
const wchar_t* const kJsonAliases[] = { L"jsonc" };
const wchar_t* const kJsonKeywords[] = { L"true", L"false", L"null" };

const wchar_t* const kYamlAliases[] = { L"yml" };
const wchar_t* const kYamlKeywords[] = { L"true", L"false", L"null", L"yes", L"no", L"on", L"off" };

const wchar_t* const kSqlKeywords[] = {
    L"ADD",      L"ALL",      L"ALTER",   L"AND",      L"AS",       L"ASC",      L"AVG",
    L"BETWEEN",  L"BY",       L"CASE",    L"COUNT",    L"CREATE",   L"CROSS",    L"DEFAULT",
    L"DELETE",   L"DESC",     L"DISTINCT", L"DROP",    L"ELSE",     L"END",      L"EXISTS",
    L"FOREIGN",  L"FROM",     L"FULL",    L"GROUP",    L"HAVING",   L"IN",       L"INDEX",
    L"INNER",    L"INSERT",   L"INTO",    L"IS",       L"JOIN",     L"KEY",      L"LEFT",
    L"LIKE",     L"LIMIT",    L"MAX",     L"MIN",      L"NOT",      L"NULL",     L"OFFSET",
    L"ON",       L"OR",       L"ORDER",   L"OUTER",    L"PRIMARY",  L"REFERENCES", L"RIGHT",
    L"SELECT",   L"SET",      L"SUM",     L"TABLE",    L"THEN",     L"UNION",    L"UNIQUE",
    L"UPDATE",   L"VALUES",   L"VIEW",    L"WHEN",     L"WHERE",
};
const wchar_t* const kSqlTypes[] = {
    L"BIGINT",  L"BLOB",    L"BOOL",   L"BOOLEAN", L"CHAR",   L"DATE",     L"DATETIME",
    L"DECIMAL", L"DOUBLE",  L"FLOAT",  L"INT",     L"INTEGER", L"JSON",    L"NUMERIC",
    L"NVARCHAR", L"SMALLINT", L"TEXT", L"TIMESTAMP", L"UUID", L"VARCHAR",
};

const wchar_t* const kXmlAliases[] = { L"html", L"htm", L"svg" };
const wchar_t* const kCssAliases[] = { L"scss", L"less" };
const wchar_t* const kCssKeywords[] = {
    L"important", L"inherit", L"initial", L"unset", L"auto", L"none", L"solid",
    L"flex",      L"grid",    L"block",   L"inline", L"relative", L"absolute", L"fixed",
};

const wchar_t* const kCmakeKeywords[] = {
    L"AND",      L"COMMAND", L"COMMENT",  L"CONFIG",   L"FALSE",   L"INTERFACE", L"MATCHES",
    L"NOT",      L"OFF",     L"ON",       L"OR",       L"PRIVATE", L"PUBLIC",    L"REQUIRED",
    L"SHARED",   L"STATIC",  L"TARGET",   L"TRUE",
};
const wchar_t* const kCmakeControlKeywords[] = {
    L"break", L"continue", L"else", L"elseif", L"endforeach", L"endfunction", L"endif",
    L"endmacro", L"endwhile", L"foreach", L"function", L"if", L"macro", L"return", L"while",
};

const wchar_t* const kShAliases[] = { L"bash", L"zsh", L"shell", L"ps1", L"powershell" };
const wchar_t* const kShControlKeywords[] = {
    L"break", L"case", L"continue", L"do", L"done", L"elif", L"else", L"esac",
    L"exit",  L"fi",   L"for",      L"if", L"in",   L"return", L"select", L"then",
    L"until", L"while",
};
const wchar_t* const kShKeywords[] = {
    L"alias",   L"awk",    L"cd",     L"chmod",  L"cmake", L"cp",    L"curl",   L"echo",
    L"export",  L"false",  L"function", L"git",  L"grep",  L"local", L"mkdir",  L"mv",
    L"printf",  L"readonly", L"rm",   L"sed",    L"set",   L"shift", L"source", L"sudo",
    L"true",    L"unset",
};

const wchar_t* const kMdAliases[] = { L"md" };
const wchar_t* const kTextAliases[] = { L"txt", L"plain" };

// text 永远在最后，作为未知语言的兜底
const CodeLanguage kBuiltins[] = {
    { .name = L"cpp",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kCppKeywords,
      .keywordCount = std::size(kCppKeywords),
      .types = kCppTypes,
      .typeCount = std::size(kCppTypes),
      .preprocessor = true,
      .aliases = kCppAliases,
      .aliasCount = std::size(kCppAliases),
      .controlKeywords = kCppControlKeywords,
      .controlKeywordCount = std::size(kCppControlKeywords),
      .displayName = L"C++",
      .charLiteral = true,
      .rawCppString = true,
      .stringPrefix = true,
      .cFamilyHeuristics = true },
    { .name = L"csharp",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kCSharpKeywords,
      .keywordCount = std::size(kCSharpKeywords),
      .types = kCSharpTypes,
      .typeCount = std::size(kCSharpTypes),
      .preprocessor = true,
      .aliases = kCSharpAliases,
      .aliasCount = std::size(kCSharpAliases),
      .controlKeywords = kCSharpControlKeywords,
      .controlKeywordCount = std::size(kCSharpControlKeywords),
      .displayName = L"C#",
      .charLiteral = true,
      .stringPrefix = true,
      .cFamilyHeuristics = true },
    { .name = L"java",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kJavaKeywords,
      .keywordCount = std::size(kJavaKeywords),
      .types = kJavaTypes,
      .typeCount = std::size(kJavaTypes),
      .controlKeywords = kJavaControlKeywords,
      .controlKeywordCount = std::size(kJavaControlKeywords),
      .displayName = L"Java",
      .charLiteral = true,
      .cFamilyHeuristics = true,
      .atDirective = true },
    { .name = L"python",
      .lineComment = L"#",
      .keywords = kPythonKeywords,
      .keywordCount = std::size(kPythonKeywords),
      .types = kPythonTypes,
      .typeCount = std::size(kPythonTypes),
      .singleQuoteString = true,
      .aliases = kPythonAliases,
      .aliasCount = std::size(kPythonAliases),
      .controlKeywords = kPythonControlKeywords,
      .controlKeywordCount = std::size(kPythonControlKeywords),
      .displayName = L"Python",
      .tripleQuoteString = true,
      .stringPrefix = true,
      .cFamilyHeuristics = true,
      .atDirective = true },
    { .name = L"javascript",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kJsKeywords,
      .keywordCount = std::size(kJsKeywords),
      .singleQuoteString = true,
      .aliases = kJsAliases,
      .aliasCount = std::size(kJsAliases),
      .controlKeywords = kJsControlKeywords,
      .controlKeywordCount = std::size(kJsControlKeywords),
      .displayName = L"JavaScript",
      .backtickString = true,
      .cFamilyHeuristics = true },
    { .name = L"typescript",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kTsKeywords,
      .keywordCount = std::size(kTsKeywords),
      .types = kTsTypes,
      .typeCount = std::size(kTsTypes),
      .singleQuoteString = true,
      .aliases = kTsAliases,
      .aliasCount = std::size(kTsAliases),
      .controlKeywords = kJsControlKeywords,
      .controlKeywordCount = std::size(kJsControlKeywords),
      .displayName = L"TypeScript",
      .backtickString = true,
      .cFamilyHeuristics = true,
      .atDirective = true },
    { .name = L"rust",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kRustKeywords,
      .keywordCount = std::size(kRustKeywords),
      .types = kRustTypes,
      .typeCount = std::size(kRustTypes),
      .aliases = kRustAliases,
      .aliasCount = std::size(kRustAliases),
      .controlKeywords = kRustControlKeywords,
      .controlKeywordCount = std::size(kRustControlKeywords),
      .displayName = L"Rust",
      .charLiteral = true,
      .stringPrefix = true,
      .cFamilyHeuristics = true },
    { .name = L"go",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kGoKeywords,
      .keywordCount = std::size(kGoKeywords),
      .types = kGoTypes,
      .typeCount = std::size(kGoTypes),
      .aliases = kGoAliases,
      .aliasCount = std::size(kGoAliases),
      .controlKeywords = kGoControlKeywords,
      .controlKeywordCount = std::size(kGoControlKeywords),
      .displayName = L"Go",
      .backtickString = true,
      .charLiteral = true,
      .cFamilyHeuristics = true },
    { .name = L"json",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kJsonKeywords,
      .keywordCount = std::size(kJsonKeywords),
      .aliases = kJsonAliases,
      .aliasCount = std::size(kJsonAliases),
      .displayName = L"JSON",
      .keyColonProperty = true },
    { .name = L"yaml",
      .lineComment = L"#",
      .keywords = kYamlKeywords,
      .keywordCount = std::size(kYamlKeywords),
      .singleQuoteString = true,
      .aliases = kYamlAliases,
      .aliasCount = std::size(kYamlAliases),
      .displayName = L"YAML",
      .ignoreCase = true,
      .keyColonProperty = true },
    { .name = L"sql",
      .lineComment = L"--",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kSqlKeywords,
      .keywordCount = std::size(kSqlKeywords),
      .types = kSqlTypes,
      .typeCount = std::size(kSqlTypes),
      .singleQuoteString = true,
      .displayName = L"SQL",
      .ignoreCase = true,
      .cFamilyHeuristics = true },
    { .name = L"xml",
      .blockCommentOpen = L"<!--",
      .blockCommentClose = L"-->",
      .singleQuoteString = true,
      .aliases = kXmlAliases,
      .aliasCount = std::size(kXmlAliases),
      .displayName = L"XML / HTML",
      .xmlTags = true },
    { .name = L"css",
      .lineComment = L"//",
      .blockCommentOpen = L"/*",
      .blockCommentClose = L"*/",
      .keywords = kCssKeywords,
      .keywordCount = std::size(kCssKeywords),
      .singleQuoteString = true,
      .aliases = kCssAliases,
      .aliasCount = std::size(kCssAliases),
      .displayName = L"CSS",
      .keyColonProperty = true,
      .atDirective = true,
      .cssRules = true },
    { .name = L"cmake",
      .lineComment = L"#",
      .keywords = kCmakeKeywords,
      .keywordCount = std::size(kCmakeKeywords),
      .controlKeywords = kCmakeControlKeywords,
      .controlKeywordCount = std::size(kCmakeControlKeywords),
      .displayName = L"CMake",
      .cFamilyHeuristics = true,
      .shellVars = true },
    { .name = L"sh",
      .lineComment = L"#",
      .keywords = kShKeywords,
      .keywordCount = std::size(kShKeywords),
      .singleQuoteString = true,
      .aliases = kShAliases,
      .aliasCount = std::size(kShAliases),
      .controlKeywords = kShControlKeywords,
      .controlKeywordCount = std::size(kShControlKeywords),
      .displayName = L"Shell",
      .backtickString = true,
      .shellVars = true },
    { .name = L"markdown",
      .aliases = kMdAliases,
      .aliasCount = std::size(kMdAliases),
      .displayName = L"Markdown",
      .backtickString = true,
      .markdownRules = true },
    { .name = L"text",
      .aliases = kTextAliases,
      .aliasCount = std::size(kTextAliases),
      .displayName = L"Text" },
};

std::vector<CodeLanguage>& Languages() {
    static std::vector<CodeLanguage> languages(kBuiltins, kBuiltins + std::size(kBuiltins));
    return languages;
}

}  // namespace

namespace detail {

namespace {
// 语言表版本：注册新语言后自增，扫描缓存键带它，旧条目自然失效
uint64_t gLanguageVersion = 1;
}  // namespace

uint64_t languageRegistryVersion() { return gLanguageVersion; }

void bumpLanguageRegistryVersion() { ++gLanguageVersion; }

const CodeLanguage& findLanguage(const wchar_t* name) {
    auto& languages = Languages();
    if (name && *name) {
        for (const auto& language : languages) {
            if (asciiEqualsIgnoreCase(language.name, name)) return language;
            for (size_t i = 0; i < language.aliasCount; ++i) {
                if (asciiEqualsIgnoreCase(language.aliases[i], name)) return language;
            }
        }
    }
    // 未注册：用内置表的纯文本规则（不依赖注册表顺序，也不随新增语言漂移）
    return kBuiltins[std::size(kBuiltins) - 1];
}

}  // namespace detail

bool RegisterCodeLanguage(const CodeLanguage& language) {
    if (!language.name || !*language.name) return false;
    // 块注释必须成对出现，否则扫描会一路吃到结尾
    if ((language.blockCommentOpen == nullptr) != (language.blockCommentClose == nullptr)) return false;

    auto& languages = Languages();
    for (auto& existing : languages) {
        if (existing.name && asciiEqualsIgnoreCase(existing.name, language.name)) {
            existing = language;
            detail::bumpLanguageRegistryVersion();
            return true;
        }
    }
    languages.push_back(language);
    detail::bumpLanguageRegistryVersion();
    return true;
}

}  // namespace el::ui
