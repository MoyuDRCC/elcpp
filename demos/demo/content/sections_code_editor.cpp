// 组件规范 · CodeEditor 代码编辑器（归类于「文档」：B-Tree 绳索 / ChangeSet / RangeSet / 多光标 / 折叠 / 软换行 / 搜索替换 / 补全片段 / 诊断 / Minimap / Sticky Scroll / 自定义语言与主题 / Diff）。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "ui/primitives.h"

#if !defined(EL_NO_EDITOR)
#include "el/editor/formatter.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#endif

namespace showcase {
#if !defined(EL_NO_EDITOR)
namespace {

const char* kSampleCpp =
R"EL(#include "el/ui.h"
#include "el/editor/document.h"

#include <algorithm>
#include <string>
#include <vector>

namespace el::demo {

// 演示：语法高亮、彩虹括号、缩进参考线、代码折叠、Sticky Scroll、Lint 波浪线与 Ctrl+Space 片段补全
struct PipelineMetrics {
	uint64_t framesRendered = 0;  // 本行含 Tab 缩进（开启"空白符"可观察 ──→ 箭头）
	double avgFrameMs = 1.42;
	bool zeroRecompose = true;
};

class CodeMirrorPort {
public:
    explicit CodeMirrorPort(std::string language = "cpp")
        : language_(std::move(language)) {}

    std::string summarize(const PipelineMetrics& m) const {
        /* 多行块注释测试：
           支持 64 行检查点增量词法缓存与状态收敛 */
        if (m.zeroRecompose && (m.avgFrameMs < 2.0)) {
            return "el_editor ready (" + language_ + ")";
        }
        int unusedWarning = 42;
        return std::to_string(unusedWarning);
    }

    static std::vector<int> fibonacci(int n) {
        std::vector<int> out{ 0, 1 };
        for (int i = 2; i < n; ++i) {
            out.push_back(out[i - 1] + out[i - 2]);
        }
        return out;
    }

    static int nestedExpr(int a, int b) {
        return ((a + (b * 2)) + ((a - b) * (a + 1)));
    }

private:
    std::string language_;
};

}  // namespace el::demo
)EL";

const char* kSampleTs =
R"(import { EditorState, ChangeSet, RangeSet } from "@codemirror/state";

interface DiagnosticItem {
  from: number;
  to: number;
  severity: "error" | "warning" | "info";
  message: string;
}

export class VirtualViewport {
  private readonly lineHeight = 20;

  constructor(private readonly totalLines: number) {}

  visibleRange(scrollY: number, height: number): [number, number] {
    const first = Math.max(0, Math.floor(scrollY / this.lineHeight));
    const last = Math.min(this.totalLines - 1, Math.ceil((scrollY + height) / this.lineHeight));
    return [first, last];
  }
}
)";

const char* kSamplePy =
R"(from dataclasses import dataclass
from typing import List

@dataclass
class TokenSpan:
    start: int
    end: int
    kind: str

def incremental_highlight(lines: List[str], dirty_line: int) -> int:
    """仅从最近 64 行检查点重扫，词法状态收敛即提前退出。"""
    scanned = 0
    for idx in range(dirty_line, len(lines)):
        line = lines[idx].strip()
        if line.startswith("#"):
            scanned += 1
            continue
        scanned += 1
    return scanned
)";

const char* kSampleRust =
R"(use std::sync::Arc;

#[derive(Debug, Clone)]
pub struct RopeLeaf {
    pub lines: Vec<String>,
    pub byte_len: usize,
}

pub fn clamp_utf8_boundary(s: &str, mut pos: usize) -> usize {
    /* Rust 支持 /* 嵌套块注释 */ 词法状态机 */
    pos = pos.min(s.len());
    while pos > 0 && !s.is_char_boundary(pos) {
        pos -= 1;
    }
    pos
}
)";

const char* kSampleJson =
R"({
  "engine": "el_editor",
  "architecture": "CodeMirror 6 Core in C++20",
  "zeroDependencies": true,
  "features": [
    "32-ary Immutable B-Tree Rope",
    "ChangeSet Invert & Compose",
    "Multi-Cursor & Column Selection",
    "64-Line Checkpoint Incremental Lexer",
    "Code Folding & Word Wrap",
    "Fuzzy Autocomplete & Snippets"
  ],
  "budget": {
    "load100kLinesMs": 60,
    "singleEditMs": 0.5,
    "idleFramesPerSec": 0
  }
}
)";

const char* kSampleSql =
R"(-- 窗口函数与增量指标查询示例
select u.service_name, u.meta->>'env', count(*) as total_requests, round(avg(u.latency_ms), 2) as avg_latency
from telemetry_events u left join (select id from active_services where enabled = true) s on s.id = u.service_id
where u.created_at >= current_timestamp and u.status_code between 200 and 299
group by u.service_name order by avg_latency desc limit 20;
)";

const char* kSampleVueSfc =
R"(<template>
  <section class="panel" v-if="count > 0">
    <h2>{{ title }}</h2>
    <button @click="increment">+1 ({{ count < 10 ? 'low' : 'ok' }})</button>
  </section>
</template>

<script lang="ts">
interface PanelState {
  title: string;
  count: number;
}
export function createPanel(title: string): PanelState {
  return { title, count: 1 };
}
</script>

<style lang="scss">
$accent: #2563eb;
.panel { border: 1px solid $accent; h2 { color: $accent; } }
</style>
)";

const char* kSampleXml =
R"(<?xml version="1.0" encoding="UTF-8"?>
<workspace name="elcpp" version="2.0"><module id="graph" enabled="true">  <desc xml:space="preserve">  exact spaces  </desc><entry><![CDATA[<node id="1"/>]]></entry></module></workspace>
)";

const char* kSampleCss =
R"(@use "tokens";
/* 可格式化 CSS / SCSS 与自定义行注释 */
.card-header, .card-footer { display:flex; align-items:center; background-image: url(https://elcpp.dev/bg.png); }
.btn-#{$variant} { padding: 6px 12px; color: #3B82F6; } // inline SCSS comment
)";

const char* kSampleCustomLog =
R"EL(2026-11-28 12:00:01.012 [INFO ] editor.rope   action=load lines=100000 bytes=9982400 cost_ms=28.4
2026-11-28 12:00:01.041 [INFO ] editor.lexer  action=checkpoint stride=64 converged_lines=95
2026-11-28 12:00:02.118 [WARN ] editor.search query=".*foo" matches=50000 truncated=true
2026-11-28 12:00:03.405 [ERROR] editor.regex  pattern="[unclosed" reason="invalid character class"
2026-11-28 12:00:03.880 [INFO ] render.d2d    idle_frames=0 lru_pollution=0.0%
2026-11-28 12:00:04.120 [DEBUG] diff.myers    hunks=4 modified=12 inline_lcs_ms=0.18
)EL";

void ensureCustomLogLanguageRegistered() {
    static const bool kRegistered = [] {
        el::editor::LanguageDef def;
        def.name = "el-log";
        def.displayName = "Structured Log";
        def.lineComment = "#";
        def.customTokenizer = [](el::editor::StringStream& s, el::editor::LineLexerState&, uint8_t& outStyle) {
            outStyle = 0;
            if (s.eatSpace()) return el::editor::TokenKind::Plain;
            // 时间戳 2026-11-28 或 12:00:01.012
            if (s.peek() >= '0' && s.peek() <= '9') {
                s.eatWhile([](char c) {
                    return (c >= '0' && c <= '9') || c == '-' || c == ':' || c == '.' || c == '%';
                });
                return el::editor::TokenKind::Number;
            }
            // 日志级别标签 [ERROR] / [WARN ] / [INFO ] / [DEBUG]
            if (s.peek() == '[') {
                s.skipTo(']');
                s.eat(']');
                const auto cur = s.current();
                outStyle = el::editor::kStyleBold;
                if (cur.find("ERROR") != std::string_view::npos) return el::editor::TokenKind::Tag;
                if (cur.find("WARN") != std::string_view::npos) return el::editor::TokenKind::Macro;
                if (cur.find("INFO") != std::string_view::npos) return el::editor::TokenKind::Type;
                return el::editor::TokenKind::Comment;
            }
            // 字符串字面量 "..."
            if (s.eat('"')) {
                while (!s.eol()) {
                    const char ch = s.next();
                    if (ch == '\\') {
                        s.next();
                    } else if (ch == '"') {
                        break;
                    }
                }
                return el::editor::TokenKind::String;
            }
            // key=value 键名与模块名
            if ((s.peek() >= 'a' && s.peek() <= 'z') || (s.peek() >= 'A' && s.peek() <= 'Z') || s.peek() == '_') {
                s.eatWhile([](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                           c == '.';
                });
                if (s.peek() == '=') return el::editor::TokenKind::Property;
                const auto cur = s.current();
                if (cur == "true" || cur == "false") return el::editor::TokenKind::Constant;
                return el::editor::TokenKind::Function;
            }
            s.next();
            return el::editor::TokenKind::Punct;
        };
        return el::editor::RegisterLanguage(std::move(def));
    }();
    (void)kRegistered;
}

const el::ui::CodeEditorTheme& nordCustomTheme() {
    static const el::ui::CodeEditorTheme kNord = [] {
        el::ui::CodeEditorTheme t = el::ui::defaultCodeEditorTheme(true);
        t.background = Color(0xFF1E222Du);
        t.gutterBg = Color(0xFF191D26u);
        t.gutterBorder = Color(0xFF2E3440u);
        t.activeLineBg = Color(0xFF272D3Bu);
        t.keyword = Color(0xFF81A1C1u);
        t.controlKeyword = Color(0xFFB48EADu);
        t.type = Color(0xFF88C0D0u);
        t.function = Color(0xFF8FBCBBu);
        t.property = Color(0xFF81A1C1u);
        t.string = Color(0xFFA3BE8Cu);
        t.number = Color(0xFFD08770u);
        t.macro = Color(0xFFEBCB8Bu);
        t.tag = Color(0xFFBF616Au);
        t.comment = Color(0xFF616E88u);
        t.caret = Color(0xFF88C0D0u);
        return t;
    }();
    return kNord;
}

void attachDemoDiagnostics(const std::shared_ptr<el::editor::EditorModel>& model, std::string_view lang) {
    if (!model) return;
    std::vector<el::editor::Diagnostic> diags;
    if (lang == "cpp") {
        const std::string txt = model->textUtf8();
        auto addDiag = [&](std::string_view needle, el::editor::Diagnostic::Severity sev, const char* msg) {
            const size_t pos = txt.find(needle);
            if (pos != std::string::npos) {
                diags.push_back(el::editor::Diagnostic{ pos, pos + needle.size(), sev, msg, "clang-tidy" });
            }
        };
        addDiag("unusedWarning", el::editor::Diagnostic::Severity::Warning,
                "局部变量 'unusedWarning' 仅用于演示诊断波浪线与悬停提示");
        addDiag("avgFrameMs", el::editor::Diagnostic::Severity::Info,
                "目标帧耗时预算 <= 2.0 ms（静止态 0 出帧）");
        addDiag("out[i - 1]", el::editor::Diagnostic::Severity::Error,
                "示例错误标记：建议使用 static_cast<size_t>(i - 1) 避免有符号缩窄");

        // 演示 RangeSet 自定义装饰：Line 高亮条 + 行内 Widget 提示胶囊
        std::vector<el::editor::DecorationRange> decos;
        const size_t zeroPos = txt.find("bool zeroRecompose = true;");
        if (zeroPos != std::string::npos) {
            const auto li = model->lineAt(zeroPos);
            decos.push_back(el::editor::DecorationRange{ li.from, li.to,
                                                         el::editor::Decoration::line(0x1E22C55Eu, 1) });
            auto hint = el::editor::Decoration::widget("⚡ 零重组 · 0% LRU 污染", 1, 2);
            hint.bgColor = 0x2822C55Eu;
            hint.fgColor = el::Theme::current().dark() ? 0xFF4ADE80u : 0xFF15803Du;
            decos.push_back(el::editor::DecorationRange{ li.to, li.to, std::move(hint) });
        }
        model->setCustomDecorations(el::editor::RangeSet::of(std::move(decos), true));
    } else {
        model->setCustomDecorations(el::editor::RangeSet::empty());
    }
    model->setDiagnostics(std::move(diags));
}

void attachDemoCompletion(const std::shared_ptr<el::editor::EditorModel>& model) {
    if (!model) return;
    model->setCompletionProvider([](const el::editor::CompletionContext&, std::vector<el::editor::CompletionItem>& out) {
        out.push_back({ "fori", "for (int ${1:i} = 0; ${1:i} < ${2:n}; ++${1:i}) {\n    $0\n}", "Snippet · 索引循环", "snippet", 50 });
        out.push_back({ "fn", "${1:void} ${2:handleEvent}(${3:int value}) {\n    $0\n}", "Snippet · 函数模板", "snippet", 45 });
        out.push_back({ "CodeEditor", "CodeEditor({ .model = ${1:model}, .showMinimap = true })", "ui::CodeEditor 组件", "func", 40 });
        out.push_back({ "CodeEditorController", "CodeEditorController::create()", "外部程序化控制句柄", "type", 38 });
        out.push_back({ "EditorModel", "EditorModel", "el::editor::EditorModel", "type", 35 });
        out.push_back({ "ChangeSet", "ChangeSet", "紧凑段不可变变更集", "type", 30 });
        out.push_back({ "RangeSet", "RangeSet", "250 项分块装饰区间树", "type", 30 });
        out.push_back({ "HeightMap", "HeightMap", "折叠与软换行视口映射", "type", 30 });
        out.push_back({ "TransactionSpec", "TransactionSpec", "事务提交规格", "type", 25 });
        out.push_back({ "fuzzyMatch", "fuzzyMatch(${1:pattern}, ${2:candidate}, score, ranges)", "CM6 模糊打分", "func", 25 });
    });
}

void demoFullWorkbenchEditor() {
    auto langIdx = UseState<int>(0);
    auto sqlProfileIdx = UseState<int>(0);
    auto wordWrap = UseState<bool>(false);
    auto showMinimap = UseState<bool>(true);
    auto showWhitespace = UseState<bool>(false);
    auto rainbowBrackets = UseState<bool>(true);
    auto stickyScroll = UseState<bool>(true);
    auto readOnly = UseState<bool>(false);
    auto formatErrMsg = UseState<std::wstring>(L"");
    auto statusRev = UseState<int>(0);
    (void)statusRev.get();

    auto& ctrl = UseMemo<std::shared_ptr<el::ui::CodeEditorController>>(0, [] {
        return el::ui::CodeEditorController::create();
    });

    auto& model = UseMemo<std::shared_ptr<el::editor::EditorModel>>(1, [] {
        el::editor::EditorConfig cfg;
        cfg.language = "cpp";
        auto m = std::make_shared<el::editor::EditorModel>(kSampleCpp, cfg);
        attachDemoDiagnostics(m, "cpp");
        attachDemoCompletion(m);
        const size_t bracePos = m->textUtf8().find('{');
        if (bracePos != std::string::npos) {
            el::editor::TransactionSpec tr;
            tr.selection = el::editor::EditorSelection::cursor(bracePos);
            tr.addToHistory = false;
            m->dispatch(tr);
        }
        return m;
    });

    struct LangPreset {
        const wchar_t* label;
        const char* id;
        const char* sample;
    };
    static const LangPreset kPresets[] = {
        { L"C++", "cpp", kSampleCpp },
        { L"TypeScript", "typescript", kSampleTs },
        { L"Vue SFC", "vue", kSampleVueSfc },
        { L"JSON", "json", kSampleJson },
        { L"XML", "xml", kSampleXml },
        { L"SQL", "sql", kSampleSql },
        { L"SCSS", "scss", kSampleCss },
        { L"Python", "python", kSamplePy },
        { L"Rust", "rust", kSampleRust },
    };
    static constexpr const wchar_t* kSqlProfiles[] = { L"postgres", L"mysql", L"oracle" };
    static constexpr const wchar_t* kSqlProfileLabels[] = { L"PG", L"MySQL", L"Oracle" };

    const int curLang = langIdx.get();
    const bool isSql = (std::string_view(kPresets[curLang].id) == "sql");
    const wchar_t* curProfile = isSql ? kSqlProfiles[sqlProfileIdx.get() % 3] : nullptr;

    Column(Mod().gapSize(8.f).fillMaxWidth(), [&] {
        // 第 1 排：语言切换 + 格式化/片段/快捷命令入口
        Row(Mod().gapSize(6.f).alignItems(Align::Center).fillMaxWidth(), [&] {
            for (int i = 0; i < static_cast<int>(std::size(kPresets)); ++i) {
                Button({ .label = kPresets[i].label,
                         .type = (curLang == i) ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [i, langIdx, model, formatErrMsg, statusRev] {
                             langIdx.set(i);
                             formatErrMsg.set(L"");
                             model->setLanguage(kPresets[i].id);
                             model->setText(kPresets[i].sample);
                             attachDemoDiagnostics(model, kPresets[i].id);
                             statusRev.set(statusRev.peek() + 1);
                         },
                         .plain = (curLang == i) });
            }
            if (isSql) {
                Button({ .label = std::wstring(L"方言:") + kSqlProfileLabels[sqlProfileIdx.get() % 3],
                         .size = ControlSize::Sm,
                         .onClick = [sqlProfileIdx] { sqlProfileIdx.set((sqlProfileIdx.peek() + 1) % 3); } });
            }
            Box(Mod().growWeight(1.f));
            Button({ .label = L"格式化",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .disabled = !el::editor::HasDocumentFormatter(kPresets[curLang].id),
                     .onClick = [ctrl, formatErrMsg, statusRev] {
                         formatErrMsg.set(L"");
                         if (ctrl->formatDocument()) statusRev.set(statusRev.peek() + 1);
                     },
                     .plain = true });
            Button({ .label = L"片段",
                     .size = ControlSize::Sm,
                     .onClick = [ctrl, statusRev] {
                         ctrl->insertSnippet("/* ${1:note}: $2 */$0");
                         statusRev.set(statusRev.peek() + 1);
                     } });
            Button({ .label = L"查找",
                     .size = ControlSize::Sm,
                     .onClick = [ctrl] { ctrl->openSearch(false); } });
            Button({ .label = L"替换",
                     .size = ControlSize::Sm,
                     .onClick = [ctrl] { ctrl->openSearch(true); } });
            Button({ .label = L"跳行",
                     .size = ControlSize::Sm,
                     .onClick = [ctrl] { ctrl->openGotoLine(); } });
            Button({ .label = L"补全",
                     .size = ControlSize::Sm,
                     .onClick = [ctrl] { ctrl->triggerAutocomplete(); } });
            Button({ .label = L"多光标选 out",
                     .size = ControlSize::Sm,
                     .onClick = [model, ctrl, statusRev] {
                         el::editor::SearchOptions so;
                         so.query = "out";
                         so.wholeWord = true;
                         so.caseSensitive = true;
                         const auto res = model->search(so);
                         if (!res.matches.empty()) {
                             std::vector<el::editor::SelectionRange> rs;
                             for (const auto& m : res.matches) {
                                 rs.push_back(el::editor::SelectionRange::range(m.from, m.to));
                             }
                             el::editor::TransactionSpec tr;
                             tr.selection = el::editor::EditorSelection::create(std::move(rs), 0);
                             tr.addToHistory = false;
                             model->dispatch(tr);
                             ctrl->focus();
                             statusRev.set(statusRev.peek() + 1);
                         }
                     } });
        });

        // 第 2 排：视图特性开关 + 折叠 / 撤销重做 / 10 万行压测（精简标签确保零省略号裁切）
        Row(Mod().gapSize(5.f).alignItems(Align::Center).fillMaxWidth(), [&] {
            Button({ .label = L"软换行",
                     .type = wordWrap.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [wordWrap] { wordWrap.set(!wordWrap.peek()); },
                     .plain = wordWrap.get() });
            Button({ .label = L"Minimap",
                     .type = showMinimap.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [showMinimap] { showMinimap.set(!showMinimap.peek()); },
                     .plain = showMinimap.get() });
            Button({ .label = L"彩虹括号",
                     .type = rainbowBrackets.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [rainbowBrackets] { rainbowBrackets.set(!rainbowBrackets.peek()); },
                     .plain = rainbowBrackets.get() });
            Button({ .label = L"吸顶作用域",
                     .type = stickyScroll.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [stickyScroll] { stickyScroll.set(!stickyScroll.peek()); },
                     .plain = stickyScroll.get() });
            Button({ .label = L"空白符",
                     .type = showWhitespace.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [showWhitespace] { showWhitespace.set(!showWhitespace.peek()); },
                     .plain = showWhitespace.get() });
            Button({ .label = L"只读",
                     .type = readOnly.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [readOnly] { readOnly.set(!readOnly.peek()); },
                     .plain = readOnly.get() });
            Box(Mod().growWeight(1.f));
            Button({ .label = L"撤销",
                     .size = ControlSize::Sm,
                     .disabled = !model->canUndo(),
                     .onClick = [model, statusRev] {
                         model->undo();
                         statusRev.set(statusRev.peek() + 1);
                     } });
            Button({ .label = L"重做",
                     .size = ControlSize::Sm,
                     .disabled = !model->canRedo(),
                     .onClick = [model, statusRev] {
                         model->redo();
                         statusRev.set(statusRev.peek() + 1);
                     } });
            Button({ .label = L"折叠",
                     .size = ControlSize::Sm,
                     .onClick = [model, statusRev] {
                         model->foldAll();
                         statusRev.set(statusRev.peek() + 1);
                     } });
            Button({ .label = L"展开",
                     .size = ControlSize::Sm,
                     .onClick = [model, statusRev] {
                         model->unfoldAll();
                         statusRev.set(statusRev.peek() + 1);
                     } });
            Button({ .label = L"10 万行",
                     .type = ButtonType::Warning,
                     .size = ControlSize::Sm,
                     .onClick = [model, langIdx, statusRev] {
                         std::string big;
                         big.reserve(5400000);
                         for (int i = 1; i <= 100000; ++i) {
                             big += "int computeNode_";
                             big += std::to_string(i);
                             big += "(int x) { return x * ";
                             big += std::to_string((i % 31) + 1);
                             big += " + ";
                             big += std::to_string(i);
                             big += "; } // 100k line rope benchmark\n";
                         }
                         langIdx.set(0);
                         model->setLanguage("cpp");
                         model->setText(big);
                         model->setDiagnostics({});
                         statusRev.set(statusRev.peek() + 1);
                     },
                     .plain = true });
        });

        std::vector<el::ui::EditorContextAction> customCtx = {
            { L"插入片段注释", L"Snippet", [ro = readOnly.get()] { return !ro; },
              [ctrl] { ctrl->insertSnippet("// TODO(${1:owner}): $0"); } },
        };
        CodeEditor({ .model = model,
                     .fontSize = 13.f,
                     .lineHeight = 20.f,
                     .readOnly = readOnly.get(),
                     .showWhitespace = showWhitespace.get(),
                     .wordWrap = wordWrap.get(),
                     .onCursorChange = [statusRev](size_t, size_t, size_t) {
                         statusRev.set(statusRev.peek() + 1);
                     },
                     .showMinimap = showMinimap.get(),
                     .controller = ctrl,
                     .bracketPairColorization = rainbowBrackets.get(),
                     .stickyScroll = stickyScroll.get(),
                     .formatProfile = curProfile,
                     .onFormatError = [formatErrMsg](std::wstring_view err) {
                         formatErrMsg.set(std::wstring(err));
                     },
                     .contextActions = std::move(customCtx) },
                   Mod().fillMaxWidth().fixedHeight(380.f));

        // 底部状态栏
        const auto mainHead = model->selection().main().head;
        const auto li = model->lineAt(mainHead);
        const size_t col = (mainHead - li.from) + 1;
        const int fontPct = static_cast<int>(std::round(((13.f + ctrl->zoomDelta()) / 13.f) * 100.f));
        const std::wstring errSuffix =
            formatErrMsg.get().empty() ? std::wstring{} : (L"   |   格式化错误: " + formatErrMsg.get());
        const std::wstring statusText =
            L"Ln " + std::to_wstring(li.number) + L", Col " + std::to_wstring(col) +
            L"   |   行数: " + std::to_wstring(model->lineCount()) +
            L"   |   光标数: " + std::to_wstring(model->selection().size()) +
            L"   |   缩放: " + std::to_wstring(fontPct) + L"%" + errSuffix +
            L"   |   Ctrl+Alt+L 格式化 · Ctrl+F/H/G · Ctrl+Space 片段补全 · 右键菜单";
        Text(TextProps{ .content = statusText, .font = Tk::kFontSizeXs, .color = Tk::kColorTextSecondary });
    });
}

void demoFoldingAndDecorationsEditor() {
    auto showMarks = UseState<bool>(true);

    auto& model = UseMemo<std::shared_ptr<el::editor::EditorModel>>(2, [] {
        el::editor::EditorConfig cfg;
        cfg.language = "json";
        auto m = std::make_shared<el::editor::EditorModel>(kSampleJson, cfg);
        m->foldAtLine(5);  // 预折叠 "features" 数组以直观展示 "…" 折叠胶囊
        return m;
    });

    auto applyMarks = [&](bool enable) {
        if (!enable) {
            model->setCustomDecorations(el::editor::RangeSet::empty());
            return;
        }
        const std::string txt = model->textUtf8();
        const bool dark = el::Theme::current().dark();
        std::vector<el::editor::DecorationRange> decos;
        if (const size_t p = txt.find("\"el_editor\""); p != std::string::npos) {
            auto boxMark = el::editor::Decoration::mark(0, 0x2A3B82F6u, el::editor::kStyleBoxBorder, 1);
            boxMark.borderColor = dark ? 0xCC60A5FAu : 0xCC2563EBu;
            decos.push_back({ p, p + 11, boxMark });
        }
        if (const size_t p = txt.find("\"zeroDependencies\""); p != std::string::npos) {
            auto underMark = el::editor::Decoration::mark(dark ? 0xFF4ADE80u : 0xFF15803Du, 0,
                                                          el::editor::kStyleUnderline, 2);
            decos.push_back({ p, p + 18, underMark });
        }
        if (const size_t p = txt.find("\"idleFramesPerSec\": 0"); p != std::string::npos) {
            const auto li = model->lineAt(p);
            decos.push_back({ li.from, li.to, el::editor::Decoration::line(0x1E22C55Eu, 0) });
            auto w = el::editor::Decoration::widget("实测 0 帧/秒", 1, 3);
            w.bgColor = 0x2A22C55Eu;
            w.fgColor = dark ? 0xFF4ADE80u : 0xFF15803Du;
            decos.push_back({ li.to, li.to, std::move(w) });
        }
        model->setCustomDecorations(el::editor::RangeSet::of(std::move(decos), true));
    };

    UseMemo<int>(3, [&] {
        applyMarks(true);
        return 1;
    });

    Column(Mod().gapSize(8.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
            Button({ .label = showMarks.get() ? L"自定义 Mark/Line/Widget 装饰: 开" : L"自定义 Mark/Line/Widget 装饰: 关",
                     .type = showMarks.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [showMarks, applyMarks] {
                         const bool next = !showMarks.peek();
                         showMarks.set(next);
                         applyMarks(next);
                     },
                     .plain = showMarks.get() });
            Button({ .label = L"切换第 5 行折叠",
                     .size = ControlSize::Sm,
                     .onClick = [model] { model->toggleFoldAtLine(5); } });
        });
        CodeEditor({ .model = model, .fontSize = 13.f, .lineHeight = 20.f },
                   Mod().fillMaxWidth().fixedHeight(240.f));
    });
}

void demoCustomLanguageAndTheme() {
    ensureCustomLogLanguageRegistered();
    auto useNord = UseState<bool>(true);
    auto readOnly = UseState<bool>(true);

    auto& model = UseMemo<std::shared_ptr<el::editor::EditorModel>>(4, [] {
        el::editor::EditorConfig cfg;
        cfg.language = "el-log";
        cfg.readOnly = true;
        return std::make_shared<el::editor::EditorModel>(kSampleCustomLog, cfg);
    });

    Column(Mod().gapSize(8.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
            Button({ .label = useNord.get() ? L"自定义 Nord 主题" : L"跟随系统亮/暗主题",
                     .type = useNord.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [useNord] { useNord.set(!useNord.peek()); },
                     .plain = useNord.get() });
            Button({ .label = readOnly.get() ? L"只读日志查看器" : L"允许编辑",
                     .size = ControlSize::Sm,
                     .onClick = [readOnly] { readOnly.set(!readOnly.peek()); } });
        });
        CodeEditor({ .model = model,
                     .fontSize = 12.5f,
                     .lineHeight = 20.f,
                     .readOnly = readOnly.get(),
                     .showFoldGutter = false,
                     .showIndentGuides = false,
                     .theme = useNord.get() ? &nordCustomTheme() : nullptr },
                   Mod().fillMaxWidth().fixedHeight(175.f));
    });
}

void demoCodeDiffView() {
    auto sideBySide = UseState<bool>(true);
    auto collapse = UseState<bool>(false);

    static const wchar_t* kDiffBefore =
LR"EL(#include "el/editor/text.h"
#include <vector>

namespace el::editor {

// 旧版：递归建树（极端不平衡分支下存在栈溢出隐患）
struct RopeStats {
    size_t lines = 0;
    size_t bytes = 0;
};

size_t computeChecksum(const std::vector<std::string>& lines) {
    size_t h = 0;
    for (const auto& s : lines) {
        h = h * 31 + s.size();
    }
    return h;
}

bool validateLine(std::string_view line) {
    return line.size() < 4096;
}

std::string formatDiagnosticSummary(size_t errors, size_t warnings) {
    return "errors=" + std::to_string(errors) + ", warnings=" + std::to_string(warnings);
}

void resetHighlighterCache(bool fullReset) {
    if (fullReset) {
        // 清空全部行缓存
    }
}

}  // namespace el::editor
)EL";

    static const wchar_t* kDiffAfter =
LR"EL(#include "el/editor/text.h"
#include <cstdint>
#include <vector>

namespace el::editor {

// 新版：无递归迭代式 32 叉自底向上归并建树（最多 4 轮覆盖百万行，严格 O(log N) 深度）
struct RopeStats {
    size_t lines = 0;
    size_t bytes = 0;
    size_t leaves = 0;
};

uint64_t computeChecksum(const std::vector<std::string>& lines) {
    uint64_t h = 14695981039346656037ull;
    for (const auto& s : lines) {
        h ^= s.size();
        h *= 1099511628211ull;
    }
    return h;
}

bool validateLine(std::string_view line) {
    return line.size() <= 16384;
}

std::string formatDiagnosticSummary(size_t errors, size_t warnings) {
    return "errors=" + std::to_string(errors) + ", warnings=" + std::to_string(warnings);
}

void resetHighlighterCache(bool fullReset, size_t dirtyFromLine) {
    if (fullReset) {
        // 仅在语言切换或全量替换时重置检查点
    } else if (dirtyFromLine > 0) {
        // 64 行检查点增量重扫并在词法状态收敛时提前退出
    }
}

}  // namespace el::editor
)EL";

    Column(Mod().gapSize(8.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(6.f).alignItems(Align::Center).fillMaxWidth(), [&] {
            Button({ .label = L"双栏并排 (Side-by-Side)",
                     .type = sideBySide.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [sideBySide] { sideBySide.set(true); },
                     .plain = sideBySide.get() });
            Button({ .label = L"统一单栏 (Unified)",
                     .type = !sideBySide.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [sideBySide] { sideBySide.set(false); },
                     .plain = !sideBySide.get() });
            Button({ .label = collapse.get() ? L"折叠未变更上下文: 开" : L"折叠未变更上下文: 关",
                     .type = collapse.get() ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [collapse] { collapse.set(!collapse.peek()); },
                     .plain = collapse.get() });
        });

        CodeDiffView({ .leftText = kDiffBefore,
                       .rightText = kDiffAfter,
                       .leftTitle = L"src/editor/text.cpp (旧版)",
                       .rightTitle = L"src/editor/text.cpp (优化后)",
                       .language = L"cpp",
                       .sideBySide = sideBySide.get(),
                       .collapseUnchanged = collapse.get() },
                     Mod().fillMaxWidth().fixedHeight(340.f));

        Text(TextProps{ .content = L"提示：点击顶栏 ↑/↓ 或按 F7 跳转变更块 · 支持鼠标拖选并 Ctrl+C 复制 · 右侧滚动条标尺红/绿/黄指示变更分布",
                        .font = Tk::kFontSizeXs,
                        .color = Tk::kColorTextSecondary });
    });
}

const Example kCodeEditorExamples[] = {
    { "全功能代码编辑器（多语言 / Minimap / 彩虹括号 / Sticky Scroll / 片段补全 / 右键菜单 / 10 万行）",
      "复刻 CodeMirror 6 核心数据结构（32 叉不可变 B-Tree 绳索、ChangeSet、RangeSet、64 行增量词法检查点），配套 CodeEditorController 程序化控制、右键菜单与亮/暗主题瞬切。",
      demoFullWorkbenchEditor,
      "auto ctrl = el::ui::CodeEditorController::create();\n"
      "auto model = std::make_shared<el::editor::EditorModel>(code, { .language = \"cpp\" });\n"
      "CodeEditor({ .model = model, .showMinimap = true, .controller = ctrl, .stickyScroll = true },\n"
      "           Mod().fillMaxWidth().fixedHeight(380.f));" },
    { "代码折叠、多光标与 RangeSet 自定义装饰（Line / Mark / Widget）",
      "展示折叠箭头与行尾 '…' 胶囊，以及 RangeSet 提供的整行高亮（Line）、边框/下划线标记（Mark）和行内提示胶囊（Widget）。",
      demoFoldingAndDecorationsEditor,
      "model->foldAtLine(5);\n"
      "auto mark = el::editor::Decoration::mark(0x2A3B82F6u, 0, el::editor::kStyleBoxBorder, 1);\n"
      "model->setCustomDecorations(el::editor::RangeSet::of({ { from, to, mark } }, true));" },
    { "自定义流式语言注册（RegisterLanguage）与自定义配色主题（CodeEditorTheme）",
      "通过 CustomStreamTokenizer 为结构化日志注册自定义词法高亮器，并演示覆盖 CodeEditorTheme（Nord 配色）与只读查看器模式。",
      demoCustomLanguageAndTheme,
      "el::editor::LanguageDef def{ .name = \"el-log\", .customTokenizer = myTokenizer };\n"
      "el::editor::RegisterLanguage(std::move(def));\n"
      "CodeEditor({ .model = model, .readOnly = true, .theme = &nordTheme }, Mod().fixedHeight(175.f));" },
    { "只读双栏 / 统一 Diff 对比视图（CodeDiffView）",
      "基于纯 C++20 Myers 行级 + 行内字符级差异引擎，支持双栏/单栏切换、顶栏 Hunk ↑/↓ 跳转、滚动条红绿概览标尺、横/纵滚动条与鼠标拖选 Ctrl+C 复制。",
      demoCodeDiffView,
      "CodeDiffView({ .leftText = oldCode, .rightText = newCode, .language = L\"cpp\",\n"
      "               .sideBySide = true, .collapseUnchanged = false },\n"
      "             Mod().fillMaxWidth().fixedHeight(340.f));" },
};

const ApiRow kCodeEditorProps[] = {
    { "model", "std::shared_ptr<EditorModel>", "空(内置托管)", "纯 C++20 编辑器内核会话，支持事务派发、可映射撤销栈、折叠与诊断" },
    { "controller", "std::shared_ptr<CodeEditorController>", "空", "外部控制句柄：openSearch / openGotoLine / triggerAutocomplete / scrollToLine / focus / zoomIn/Out/Reset" },
    { "language", "const wchar_t*", "L\"cpp\"", "内置 18 种语言（含 vue/sfc 三分区嵌入），并支持 RegisterLanguage 注册自定义流式语言" },
    { "formatProfile / contextActions", "const wchar_t* / vector", "空", "覆盖格式化器配置名（如 mysql/postgres）并向右键菜单追加外部动作" },
    { "fontFamily / fontSize / lineHeight", "const wchar_t* / float", "Cascadia Mono / 13 / 20", "自动探测等宽字体回退；支持 Ctrl+滚轮与 Ctrl+±/0 动态缩放（9..26 DIP）" },
    { "readOnly / tabSize", "bool / int", "false / 4", "只读查看模式与制表符宽度（1..16）" },
    { "wordWrap", "bool", "false", "开启后由 HeightMap 轻量前缀和自动维护软换行（25 万行内全速支持）" },
    { "showMinimap / minimapWidth", "bool / float", "false / 84.f", "右侧矢量代码缩略图（0 TextShaper 开销），支持点击跳转与滑块拖拽" },
    { "showOverviewRuler", "bool", "true", "垂直滚动条概览标尺：标出错误/警告诊断、搜索命中与主光标位置" },
    { "bracketPairColorization", "bool", "true", "彩虹括号配对着色，跳过字符串与注释按嵌套层级循环着色 ()[]{}" },
    { "stickyScroll", "bool", "false", "顶部吸顶作用域条：滚动长文件时固定显示外层 namespace/class/函数头，点击可回跳" },
    { "showLineNumbers / showFoldGutter", "bool", "true / true", "显示行号列、诊断严重度圆点与代码折叠箭头" },
    { "showIndentGuides / showWhitespace", "bool", "true / false", "缩进参考线；空白符模式区分空格中点 '·' 与 Tab 矢量箭头 '──→'" },
    { "highlightActiveLine / BracketMatch / SelectionMatches", "bool", "true", "活动行高亮、括号匹配框与选中词可视窗高亮" },
    { "enableSearch / enableAutocomplete", "bool", "true / true", "查找/替换/跳行浮层，以及 CM6 FuzzyMatcher 命中高亮补全与 Snippet Tab 跳转" },
    { "cursorBlink / theme", "bool / const CodeEditorTheme*", "true / nullptr", "失焦或关闭时严格 0 出帧；theme 为空自动跟随亮/暗系统主题" },
    { "CodeDiffProps::leftText / rightText", "std::wstring_view", "\"\"", "CodeDiffView 左右对比文本（内部执行 Myers 行级 + 行内字符级 LCS Diff）" },
    { "CodeDiffProps::sideBySide / collapseUnchanged", "bool", "true / false", "双栏并排或统一单栏；可折叠长段未变更上下文并点击展开" },
    { "CodeDiffProps::showHeader / contextLines", "bool / int", "true / 3", "顶栏显示文件名、+增/-删统计及 Hunk ↑/↓ 跳转按钮；支持滚动条标尺与拖选 Ctrl+C 复制" },
};

const ApiRow kCodeEditorEvents[] = {
    { "onChange", "void(std::wstring_view)", "空", "文档内容发生实质变更时触发（接收最新完整文本）" },
    { "onSave", "void()", "空", "用户按下 Ctrl+S 时触发" },
    { "onCursorChange", "void(size_t line, size_t col, size_t cursors)", "空", "主光标行列或光标数量变化时触发（仅订阅时生效，不影响默认零重组性能）" },
    { "onFormatError", "void(std::wstring_view errMsg)", "空", "Ctrl+Alt+L 或 formatDocument() 遇语法错误拒绝修改时回调精确行列提示" },
    { "onDropFiles", "void(const std::vector<std::wstring>&)", "空", "从系统文件管理器向编辑器拖入文件时回调绝对路径列表" },
};

const char* const kCodeEditorTokens[] = {
    "color.primary", "color.border.base", "radius.md",
};

}  // namespace

void RegisterCodeEditor(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "codeeditor",
        .group = "文档",
        .title = "代码编辑器",
        .desc = "原生 C++20 代码编辑器与 Diff 视图（对标 CodeMirror 6 核心架构）：不可变 B-Tree 绳索、ChangeSet、RangeSet、多光标、Minimap、Sticky Scroll、Snippet 补全与双栏 Diff。",
        .intro = "完全独立于浏览器 DOM，纯 C++20 / 零外部依赖 / 无 RTTI 复刻 CodeMirror 6 核心算法层（el_editor），"
                 "并通过零重组局部重绘、可视行本地 createLayout 缓存与基准布局锚定多色绘制无缝融入 D2D / Cairo / Vulkan 三后端。",
        .points = "不可变 B-Tree 文本绳索与 ChangeSet：十万行秒开，O(log N) 定位、可逆组合撤销历史与外部变更映射保留\n"
                  "64 行检查点增量词法高亮：内置 17 种语言并支持 RegisterLanguage 自定义词法，单次编辑仅重扫数行\n"
                  "现代 IDE 体验：Minimap 缩略图 / 滚动条概览标尺 / 彩虹括号 / Sticky Scroll / 右键菜单 / Snippet Tab 占位符跳转\n"
                  "内置 CodeDiffView：Myers 行级 + 行内字符级差异高亮、双栏/单栏切换、Hunk ↑/↓ 跳转与鼠标拖选复制",
        .examples = kCodeEditorExamples,
        .exampleCount = std::size(kCodeEditorExamples),
        .props = kCodeEditorProps,
        .propCount = std::size(kCodeEditorProps),
        .events = kCodeEditorEvents,
        .eventCount = std::size(kCodeEditorEvents),
        .tokens = kCodeEditorTokens,
        .tokenCount = std::size(kCodeEditorTokens),
        .status = "新增",
    });
}

#else
void RegisterCodeEditor(std::vector<DocSection>* out) {
    (void)out;
}
#endif

}  // namespace showcase
