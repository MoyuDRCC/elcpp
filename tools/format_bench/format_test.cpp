// el_format 全量自动化测试与性能基准（仅链接 el_format，验证零 el_editor 依赖、黄金用例、三大不变量与 5,000 行 <= 40ms 吞吐）。
#include "el/format/formatter.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

#define FMT_CHECK(cond)                                                                        \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            ++gFailures;                                                                       \
        }                                                                                      \
    } while (false)

void checkInvariants(std::string_view lang, std::string_view input, const el::format::FormatOptions& opts,
                     const std::vector<std::string_view>& preservedTokens) {
    const auto r1 = el::format::formatDocument(lang, input, opts);
    FMT_CHECK(r1.ok);
    if (!r1.ok) {
        std::fprintf(stderr, "  error (%s L%d:C%d): %s\n",
                     std::string(lang).c_str(), r1.errorLine, r1.errorCol, r1.errorMessage.c_str());
        return;
    }
    for (auto tok : preservedTokens) {
        if (r1.formatted.find(tok) == std::string::npos) {
            std::fprintf(stderr, "  missing token (%s): %.*s\n  formatted:\n%s\n",
                         std::string(lang).c_str(), static_cast<int>(tok.size()), tok.data(), r1.formatted.c_str());
        }
        FMT_CHECK(r1.formatted.find(tok) != std::string::npos);
    }
    // 幂等性不变量：format(format(x)) == format(x)
    const auto r2 = el::format::formatDocument(lang, r1.formatted, opts);
    FMT_CHECK(r2.ok);
    if (r2.formatted != r1.formatted) {
        std::fprintf(stderr, "  non-idempotent (%s):\n--- R1 ---\n%s\n--- R2 ---\n%s\n",
                     std::string(lang).c_str(), r1.formatted.c_str(), r2.formatted.c_str());
    }
    FMT_CHECK(r2.formatted == r1.formatted);
}

void testJsonAndJsonc() {
    el::format::FormatOptions opts;
    opts.tabWidth = 2;

    // 严格保留原始对象键顺序与数值精度字面量
    const char* rawJson = "{\"z\":1.0000,\"a\":[1,2,3],\"big\":1e+25,\"neg\":-0}";
    const auto r = el::format::formatDocument("json", rawJson, opts);
    FMT_CHECK(r.ok);
    FMT_CHECK(r.formatted == "{\n  \"z\": 1.0000,\n  \"a\": [1, 2, 3],\n  \"big\": 1e+25,\n  \"neg\": -0\n}\n");
    checkInvariants("json", rawJson, opts, { "\"z\"", "1.0000", "1e+25", "-0" });

    // JSONC 保留行注释/块注释与可选尾随逗号
    const char* rawJsonc =
        "{\n"
        "// top comment\n"
        "\"host\":\"127.0.0.1\", /* inline */\n"
        "\"ports\":[8080,8443]\n"
        "}\n";
    el::format::FormatOptions jsoncOpts = opts;
    jsoncOpts.trailingComma = el::format::TrailingComma::All;
    checkInvariants("jsonc", rawJsonc, jsoncOpts, { "// top comment", "/* inline */", "8080", "8443" });

    // 严格 JSON 拒绝注释与语法错误并精准报行列
    const auto badStrict = el::format::formatDocument("json", "{\"a\":1,\n// bad\n}", opts);
    FMT_CHECK(!badStrict.ok && badStrict.errorLine == 2);
    const auto badSyntax = el::format::formatDocument("json", "{\"a\": [1, 2}", opts);
    FMT_CHECK(!badSyntax.ok && badSyntax.errorLine >= 1 && badSyntax.errorCol >= 1);

    // JSONC：多行行尾注释不吞并、单元素含注释数组强制换行、空对象注释闭合缩进正确
    el::format::FormatOptions jsoncCheckOpts = opts;
    const char* rawJsoncMulti =
        "{\n"
        "  \"a\": 1, // c1\n"
        "  // c2\n"
        "  \"one\": [1 // c3\n"
        "  ],\n"
        "  \"empty\": { // c4\n"
        "  }\n"
        "}\n";
    const auto mc = el::format::formatDocument("jsonc", rawJsoncMulti, jsoncCheckOpts);
    FMT_CHECK(mc.ok);
    FMT_CHECK(mc.formatted.find("// c1\n  // c2") != std::string::npos);
    FMT_CHECK(mc.formatted.find("[\n    1 // c3\n  ]") != std::string::npos);
    FMT_CHECK(mc.formatted.find("{\n    // c4\n  }") != std::string::npos);
    checkInvariants("jsonc", rawJsoncMulti, jsoncCheckOpts, { "// c1", "// c2", "// c3", "// c4" });

    // CJK 显示宽度折叠检查
    el::format::FormatOptions narrowOpts = opts;
    narrowOpts.printWidth = 20;
    checkInvariants("json", "{\"title\":\"你好世界测试文本\",\"count\":42}", narrowOpts,
                    { "\"你好世界测试文本\"", "42" });

    // CRLF 保持
    el::format::FormatOptions autoOpts;
    const auto crlfRes = el::format::formatDocument("json", "{\"a\":1,\"b\":2}\r\n", autoOpts);
    FMT_CHECK(crlfRes.ok && crlfRes.formatted.find("\r\n") != std::string::npos);
    checkInvariants("json", "{\"a\":1,\"b\":2}\r\n", autoOpts, { "\"a\"", "\"b\"" });
    std::printf("[PASS] JSON & JSONC order/literal/comment/error/CRLF verified\n");
}

void testXmlModes() {
    const char* rawXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE root SYSTEM \"schema.dtd\">\n"
        "<!-- header comment -->\n"
        "<root attr1=\"1\" attr2=\"two\"><item xml:space=\"preserve\">  keep  exact  </item><c><![CDATA[<raw & >]]></c></root>";

    el::format::FormatOptions optStrict;
    optStrict.xmlWhitespaceSensitivity = el::format::XmlWhitespaceSensitivity::Strict;
    checkInvariants("xml", rawXml, optStrict,
                    { "<?xml version=\"1.0\" encoding=\"UTF-8\"?>", "<!DOCTYPE root",
                      "<!-- header comment -->", "<![CDATA[<raw & >]]>", "  keep  exact  " });

    el::format::FormatOptions optIgnore;
    optIgnore.xmlWhitespaceSensitivity = el::format::XmlWhitespaceSensitivity::Ignore;
    checkInvariants("xml", rawXml, optIgnore, { "<?xml", "<!-- header comment -->", "<![CDATA[<raw & >]]>" });

    el::format::FormatOptions optPreserve;
    optPreserve.xmlWhitespaceSensitivity = el::format::XmlWhitespaceSensitivity::Preserve;
    checkInvariants("xml", rawXml, optPreserve, { "  keep  exact  ", "<![CDATA[<raw & >]]>" });

    // 错位闭合标签严格报错零破坏
    const auto badXml = el::format::formatDocument("xml", "<a>\n  <b>text</c>\n</a>", optStrict);
    FMT_CHECK(!badXml.ok && badXml.errorLine == 2 && badXml.formatted.empty());

    // xml:space="preserve" 子树继承 + Strict 混合内联零多余空格 + 单属性单行保持
    const char* xmlMixed =
        "<root>\n"
        "  <wrap xml:space=\"preserve\"><inner>  keep  child  </inner></wrap>\n"
        "  <p>hello <b>world</b>!</p>\n"
        "  <item id=\"1\"/>\n"
        "</root>\n";
    el::format::FormatOptions optSingleAttr = optStrict;
    optSingleAttr.singleAttributePerLine = true;
    const auto xmlRes = el::format::formatDocument("xml", xmlMixed, optSingleAttr);
    FMT_CHECK(xmlRes.ok);
    FMT_CHECK(xmlRes.formatted.find("<inner>  keep  child  </inner>") != std::string::npos);
    FMT_CHECK(xmlRes.formatted.find("<b>world</b>!") != std::string::npos);
    FMT_CHECK(xmlRes.formatted.find("<item id=\"1\" />") != std::string::npos ||
              xmlRes.formatted.find("<item id=\"1\"/>") != std::string::npos);
    checkInvariants("xml", xmlMixed, optSingleAttr,
                    { "<inner>  keep  child  </inner>", "<b>world</b>!" });
    std::printf("[PASS] XML 3 whitespace modes, CDATA/PI/DOCTYPE/error verified\n");
}

void testSqlDialectsAndPassthrough() {
    el::format::FormatOptions opts;
    opts.sql.dialect = el::format::SqlDialect::PostgreSQL;
    opts.sql.keywordCase = el::format::SqlKeywordCase::Upper;
    opts.sql.passthroughDelimiters = { { "<%", "%>" } };

    const char* rawSql =
        "select u.id, u.meta->>'name', ${tenant_id}, :user_id, count(*) -- tail cmt\n"
        "from users u left join (select id from roles where flag = true) r on r.id = u.role_id\n"
        "where u.status = 'keep ''this'' literal' and <% if (extra) { AND u.active = 1 } %> "
        "order by u.id desc limit 10;";

    const auto r = el::format::formatDocument("sql", rawSql, opts);
    FMT_CHECK(r.ok);
    FMT_CHECK(r.formatted.find("SELECT") != std::string::npos);
    FMT_CHECK(r.formatted.find("LEFT JOIN") != std::string::npos);
    FMT_CHECK(r.formatted.find("ORDER BY") != std::string::npos);
    FMT_CHECK(r.formatted.find("u.meta->>'name'") != std::string::npos);
    checkInvariants("sql", rawSql, opts,
                    { "${tenant_id}", ":user_id", "-- tail cmt", "'keep ''this'' literal'",
                      "<% if (extra) { AND u.active = 1 } %>" });

    // 关键字小写配置与括号错配检测
    el::format::FormatOptions lowerOpts = opts;
    lowerOpts.sql.keywordCase = el::format::SqlKeywordCase::Lower;
    checkInvariants("postgres", "SELECT id, $$hello$$ FROM tbl WHERE id = $1;", lowerOpts, { "$$hello$$", "$1" });

    const auto badSql = el::format::formatDocument("sql", "SELECT * FROM (SELECT 1;", opts);
    FMT_CHECK(!badSql.ok && badSql.errorLine >= 1);

    // SQL：RParen 后空格、SELECT -- 注释换行不粘连、科学计数法与前缀字面量保留
    const char* sqlEdge =
        "SELECT -- header comment\n"
        "(a + b) AS total, 1e-5 AS eps, N'你好', E'it\\'s', X'FF' FROM t WHERE x IN (1, 2);";
    const auto sqlEdgeRes = el::format::formatDocument("sql", sqlEdge, opts);
    FMT_CHECK(sqlEdgeRes.ok);
    FMT_CHECK(sqlEdgeRes.formatted.find("SELECT -- header comment\n") != std::string::npos);
    FMT_CHECK(sqlEdgeRes.formatted.find("(a + b) AS total") != std::string::npos);
    checkInvariants("sql", sqlEdge, opts,
                    { "-- header comment", "1e-5", "N'你好'", "E'it\\'s'", "X'FF'" });
    std::printf("[PASS] SQL dialects, params, passthrough blocks, subqueries & error verified\n");
}

void testCssScssAndHtmlVueSfc() {
    el::format::FormatOptions opts;
    const char* rawScss =
        "/* card comment */\n"
        ".card, .panel { // line cmt\n"
        "  color: \"#fff\"; @include flex-center(); &:hover { opacity: 0.9; }\n"
        "}\n";
    checkInvariants("scss", rawScss, opts, { "/* card comment */", "// line cmt", "\"#fff\"", "@include flex-center();" });

    const char* badCss = ".broken { color: red;\n";
    const auto badCssRes = el::format::formatDocument("css", badCss, opts);
    FMT_CHECK(!badCssRes.ok && badCssRes.errorLine >= 1);

    // Vue SFC 内置 JS/TS 格式化器联动排版且 <style lang="scss"> 正常排版
    const char* rawVue =
        "<template><div class=\"box\"><span>hi</span></div></template>\n"
        "<script setup lang=\"ts\">\n"
        "  const msg = 'unchanged custom syntax -> keep';\n"
        "</script>\n"
        "<style lang=\"scss\">.box{padding:8px; &:hover{color:red;}}</style>\n";
    checkInvariants("vue", rawVue, opts, { "const msg = \"unchanged custom syntax -> keep\";", "padding: 8px;" });
    checkInvariants("sfc", rawVue, opts, { "const msg = \"unchanged custom syntax -> keep\";", "padding: 8px;" });

    // 注册外部 TypeScript 格式化器时，Vue SFC <script lang="ts"> 自动联动委托排版
    el::format::RegisterFormatter("typescript", [](std::string_view code, const el::format::FormatOptions&) {
        el::format::FormatResult r;
        r.ok = true;
        r.formatted = "// ts-formatted\n" + std::string(code);
        return r;
    });
    const auto vueDelegated = el::format::formatDocument("vue", rawVue, opts);
    FMT_CHECK(vueDelegated.ok);
    FMT_CHECK(vueDelegated.formatted.find("// ts-formatted") != std::string::npos);
    // 清理临时注册，避免影响其它测试
    el::format::RegisterFormatter("typescript", {});

    // 错配标签拒绝
    const auto badHtml = el::format::formatDocument("html", "<div>\n<span>text</div>\n", opts);
    FMT_CHECK(!badHtml.ok && badHtml.errorLine == 2);

    // HTML/Vue/SCSS 边界：相邻内联空格保留、Vue {{ a < b }} 插值、未注册脚本模板字面量保留、SCSS url/插值与错误行偏移
    const auto htmlInline = el::format::formatDocument("html", "<span><b>Hello</b> <i>World</i></span>", opts);
    FMT_CHECK(htmlInline.ok && htmlInline.formatted.find("</b> <i>") != std::string::npos);

    const char* vueInterp =
        "<template>\n"
        "  <div>{{ a < b ? 'y' : 'n' }}</div>\n"
        "</template>\n"
        "<script>\n"
        "const multi = `line1\n"
        "  line2`;\n"
        "</script>\n";
    checkInvariants("vue", vueInterp, opts, { "{{ a < b ? 'y' : 'n' }}", "`line1\n  line2`" });

    el::format::FormatOptions scssOpts = opts;
    scssOpts.singleQuote = true;
    const char* scssEdge =
        "$side: top;\n"
        ".btn { // keep line\n"
        "  background: url(https://example.com/a.png); margin-#{$side}: 4px; content: \"ok\";\n"
        "}\n";
    const auto scssRes = el::format::formatDocument("scss", scssEdge, scssOpts);
    FMT_CHECK(scssRes.ok);
    FMT_CHECK(scssRes.formatted.find("url(https://example.com/a.png)") != std::string::npos);
    FMT_CHECK(scssRes.formatted.find("margin-#{$side}: 4px;") != std::string::npos);
    FMT_CHECK(scssRes.formatted.find("'ok'") != std::string::npos);
    checkInvariants("scss", scssEdge, scssOpts, { "url(https://example.com/a.png)", "margin-#{$side}: 4px;", "// keep line" });

    const char* badVueStyle =
        "<template><div /></template>\n"
        "<style>\n"
        ".ok { color: red; }\n"
        ".bad { color: blue;\n"
        "</style>\n";
    const auto badVueRes = el::format::formatDocument("vue", badVueStyle, opts);
    FMT_CHECK(!badVueRes.ok && badVueRes.errorLine >= 4);
    std::printf("[PASS] CSS/SCSS & HTML/Vue SFC delegation + safety verified\n");
}

void testJsAndTs() {
    el::format::FormatOptions opts;
    opts.tabWidth = 2;
    opts.singleQuote = true;
    opts.semi = false;
    opts.trailingComma = el::format::TrailingComma::All;
    opts.arrowParens = el::format::ArrowParens::Avoid;

    const char* rawTs =
        "import {ref,computed} from \"vue\";\n"
        "// leading comment\n"
        "interface UserItem{id:number;tags:Array<Map<string,number>>;}\n"
        "export const run = async (x) => {\n"
        "  const re = /abc\\/[0-9]+/gi;\n"
        "  const ratio = x / 2;\n"
        "  const tpl = `hello ${x + 1}\n"
        "  world`;\n"
        "  return { re, ratio, tpl }; // trailing\n"
        "};\n";
    const auto tsRes = el::format::formatDocument("typescript", rawTs, opts);
    FMT_CHECK(tsRes.ok);
    FMT_CHECK(tsRes.formatted.find("from 'vue'") != std::string::npos);
    FMT_CHECK(tsRes.formatted.find("Array<Map<string, number>>") != std::string::npos);
    FMT_CHECK(tsRes.formatted.find("async x =>") != std::string::npos);
    FMT_CHECK(tsRes.formatted.find("/abc\\/[0-9]+/gi") != std::string::npos);
    FMT_CHECK(tsRes.formatted.find("x / 2") != std::string::npos);
    FMT_CHECK(tsRes.formatted.find("// trailing") != std::string::npos);
    checkInvariants("typescript", rawTs, opts,
                    { "// leading comment", "from 'vue'", "Array<Map<string, number>>", "/abc\\/[0-9]+/gi", "// trailing" });

    // ASI 防护分号：semi=false 下下一行以 '(' 或 '[' 开头时保留 ';'
    const char* asiCode = "const a = 1;\n(a).toString();\nconst b = 2;\n[1, 2].forEach(x => x);\n";
    const auto asiRes = el::format::formatDocument("js", asiCode, opts);
    FMT_CHECK(asiRes.ok);
    FMT_CHECK(asiRes.formatted.find("const a = 1;") != std::string::npos);
    FMT_CHECK(asiRes.formatted.find("const b = 2;") != std::string::npos);
    checkInvariants("js", asiCode, opts, { "const a = 1;", "const b = 2;" });

    // 裸函数表达式（带前缀包装方式等价于业务 hook 脚本）与箭头函数 Always 括号 + CRLF 保持
    el::format::FormatOptions stdJsOpts;
    stdJsOpts.tabWidth = 2;
    stdJsOpts.semi = true;
    stdJsOpts.singleQuote = true;
    stdJsOpts.arrowParens = el::format::ArrowParens::Always;
    const char* rawJs = "const fn=function(row,index){return row.items.filter(x=>x>0).map(x=>x*2);};\r\n";
    const auto jsRes = el::format::formatDocument("javascript", rawJs, stdJsOpts);
    FMT_CHECK(jsRes.ok);
    FMT_CHECK(jsRes.formatted.find("(x) =>") != std::string::npos);
    FMT_CHECK(jsRes.formatted.find("\r\n") != std::string::npos);
    checkInvariants("javascript", rawJs, stdJsOpts, { "function(row, index)", "(x) =>" });

    // 非法 JS/TS 语法报错定位且零破坏
    const auto badJs = el::format::formatDocument("ts", "const x = {\n  a: [1, 2\n};\n", opts);
    FMT_CHECK(!badJs.ok && badJs.errorLine >= 1 && badJs.errorCol >= 1);
    std::printf("[PASS] JS/TS quotes, ASI, regex/div, templates, generics, errors & CRLF verified\n");
}

void testJava() {
    el::format::FormatOptions opts;
    opts.tabWidth = 4;
    opts.printWidth = 120;

    const char* rawJava =
        "package com.example.demo;\n"
        "import java.util.List;\n"
        "import java.util.Map;\n"
        "/**\n"
        " * Service summary.\n"
        " * @param name input\n"
        " */\n"
        "@SuppressWarnings(\"unchecked\")\n"
        "public class DemoService {\n"
        "    private final String sql = \"\"\"\n"
        "        SELECT id FROM t_user\n"
        "        \"\"\";\n"
        "    @Override\n"
        "    public List<Map<String, Object>> run(@SuppressWarnings(\"rawtypes\") List<String> items) {\n"
        "        try (var res = open()) {\n"
        "            return items.stream().filter(s -> s != null && !s.isEmpty()).map(String::trim).toList();\n"
        "        }\n"
        "    }\n"
        "}\n";
    const auto javaRes = el::format::formatDocument("java", rawJava, opts);
    FMT_CHECK(javaRes.ok);
    FMT_CHECK(javaRes.formatted.find("package com.example.demo;\n\nimport") != std::string::npos);
    FMT_CHECK(javaRes.formatted.find("List<Map<String, Object>>") != std::string::npos);
    FMT_CHECK(javaRes.formatted.find("String::trim") != std::string::npos);
    checkInvariants("java", rawJava, opts,
                    { "* Service summary.", "@SuppressWarnings(\"unchecked\")", "@Override",
                      "List<Map<String, Object>>", "String::trim", "SELECT id FROM t_user" });

    // CRLF 保持与语法报错
    const char* rawJavaCrlf = "public class A{public void f(){for(int i=0;i<3;i++){}}}\r\n";
    const auto crlfRes = el::format::formatDocument("java", rawJavaCrlf, opts);
    FMT_CHECK(crlfRes.ok && crlfRes.formatted.find("\r\n") != std::string::npos);
    checkInvariants("java", rawJavaCrlf, opts, { "for (int i = 0; i < 3; i++)" });

    const auto badJava = el::format::formatDocument("java", "class A {\n  String s = \"unterminated;\n}\n", opts);
    FMT_CHECK(!badJava.ok && badJava.errorLine == 2);
    std::printf("[PASS] Java package/import, generics, annotations, Javadoc, text blocks & CRLF verified\n");
}

void testPerf5000Lines() {
    // 构造约 5,000 行的真实复杂 JSON 文档测试线性时间吞吐（预算 <= 40 ms）
    std::string bigJson = "{\n\"items\": [\n";
    for (int i = 0; i < 1250; ++i) {
        bigJson += "{\"id\":";
        bigJson += std::to_string(i);
        bigJson += ",\"name\":\"item_";
        bigJson += std::to_string(i);
        bigJson += "\",\"tags\":[\"alpha\",\"beta\"]";
        bigJson += (i + 1 < 1250) ? "},\n" : "}\n";
    }
    bigJson += "]}\n";

    el::format::FormatOptions opts;
    opts.tabWidth = 2;
    const auto t0 = std::chrono::steady_clock::now();
    const auto res = el::format::formatDocument("json", bigJson, opts);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    size_t lines = 0;
    for (char c : res.formatted) {
        if (c == '\n') ++lines;
    }
    FMT_CHECK(res.ok);
    FMT_CHECK(lines >= 5000);
    FMT_CHECK(ms <= 40.0);
    std::printf("[BENCH] el_format %zu lines JSON formatted in %.2f ms (budget <= 40.0 ms)\n", lines, ms);

    // 构造 5,000+ 行 JS 与 Java 文档验证吞吐（预算 <= 40 ms）
    std::string bigJs;
    std::string bigJava = "public class BigPerf {\n";
    for (int i = 0; i < 1250; ++i) {
        bigJs += "export function f" + std::to_string(i) + "(a,b){const v=a+b;return {v,idx:" + std::to_string(i) + "};}\n";
        bigJava += "public int m" + std::to_string(i) + "(int a, int b) { int v = a + b; return v + " + std::to_string(i) + "; }\n";
    }
    bigJava += "}\n";

    const auto j0 = std::chrono::steady_clock::now();
    const auto jr = el::format::formatDocument("js", bigJs, opts);
    const auto j1 = std::chrono::steady_clock::now();
    const double jMs = std::chrono::duration<double, std::milli>(j1 - j0).count();
    FMT_CHECK(jr.ok && jMs <= 40.0);
    std::printf("[BENCH] el_format 5k+ lines JS formatted in %.2f ms (budget <= 40.0 ms)\n", jMs);

    el::format::FormatOptions javaOpts;
    javaOpts.tabWidth = 4;
    const auto v0 = std::chrono::steady_clock::now();
    const auto vr = el::format::formatDocument("java", bigJava, javaOpts);
    const auto v1 = std::chrono::steady_clock::now();
    const double vMs = std::chrono::duration<double, std::milli>(v1 - v0).count();
    FMT_CHECK(vr.ok && vMs <= 40.0);
    std::printf("[BENCH] el_format 5k+ lines Java formatted in %.2f ms (budget <= 40.0 ms)\n", vMs);
}

}  // namespace

int main() {
    testJsonAndJsonc();
    testXmlModes();
    testSqlDialectsAndPassthrough();
    testCssScssAndHtmlVueSfc();
    testJsAndTs();
    testJava();
    testPerf5000Lines();
    if (gFailures == 0) {
        std::printf("=== ALL EL_FORMAT CHECKS PASSED (0 failures) ===\n");
        return 0;
    }
    std::fprintf(stderr, "=== EL_FORMAT CHECKS FAILED: %d ===\n", gFailures);
    return 1;
}
