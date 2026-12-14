// 组件规范 · 其它组：分割线 / 代码块 / 容器与修饰符 / 主题 Token。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <iterator>
#include <string>

namespace showcase {
namespace {

// ---------------- 分割线 ----------------

void demoDivider() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Divider({ .text = L"左对齐标题", .contentPosition = DividerPosition::Left });
        Divider({ .text = L"虚线居中分割", .dashed = true });
        Divider({ .text = L"右对齐", .contentPosition = DividerPosition::Right });
        Row(Mod().fixedHeight(24.f).gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
            StyledText(L"左侧内容", makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
            Divider({ .orientation = Orientation::Vertical });
            StyledText(L"右侧内容", makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
        });
    });
}

const Example kDividerExamples[] = {
    { "文本对齐、虚线与垂直", "支持 Left / Center / Right 文案定位、虚线及 Stretch 行内垂直线。", demoDivider,
      R"cpp(Divider({ .text = L"左对齐标题", .contentPosition = DividerPosition::Left });
Divider({ .text = L"虚线居中分割", .dashed = true });
Row(Mod().fixedHeight(24.f).alignItems(Align::Stretch), [&] {
    Text(L"左侧");
    Divider({ .orientation = Orientation::Vertical });
    Text(L"右侧");
});
)cpp" },
};

const ApiRow kDividerProps[] = {
    { "orientation", "Orientation", "Horizontal", "水平 / 垂直；垂直时高度由所在行给出" },
    { "text", "wstring_view", "", "仅水平可用，嵌在线段上的说明文字" },
    { "contentPosition", "DividerPosition", "Center", "Left / Center / Right 文本水平位置" },
    { "dashed", "bool", "false", "水平分割线使用虚线绘制" },
};

const char* const kDividerTokens[] = { "color.border.light", "color.text.placeholder", "space.md" };

// ---------------- 代码块 ----------------

const wchar_t* const kCppSample =
    L"#include <string>\n"
    L"using namespace el::ui;\n"
    L"\n"
    L"// 声明式计数按钮：贴近 Visual Studio 的函数、类型、控制流与成员着色\n"
    L"void CounterCard(const demo::AppState& st) {\n"
    L"    auto count = UseState(0);\n"
    L"    if (count.get() >= 10) return;\n"
    L"    Button({ .label = L\"点赞 \" + std::to_wstring(count.get()),\n"
    L"             .type = ButtonType::Primary,\n"
    L"             .onClick = [count] { count.set(count.peek() + 1); } });\n"
    L"}";

const wchar_t* const kJsonSample =
    L"{\n"
    L"  \"theme\": \"dark\",\n"
    L"  \"scale\": 1.5,\n"
    L"  \"effects\": [\"animations\", \"shadows\"],\n"
    L"  \"plugins\": null\n"
    L"}";

const wchar_t* const kPySample =
    L"from dataclasses import dataclass\n"
    L"\n"
    L"@dataclass\n"
    L"class BuildTask:\n"
    L"    target: str = \"el_demo\"\n"
    L"    jobs: int = 8\n"
    L"\n"
    L"def run_build(task: BuildTask) -> bool:\n"
    L"    if task.jobs <= 0:\n"
    L"        return False\n"
    L"    print(f\"Building {task.target} with {task.jobs} jobs\")\n"
    L"    return True";

const wchar_t* const kMultiLangSample =
    L"-- SQL 查询示例\n"
    L"SELECT id, name, updated_at\n"
    L"FROM components\n"
    L"WHERE status = 'stable' AND score >= 95\n"
    L"ORDER BY updated_at DESC LIMIT 20;";

const wchar_t* const kShSample =
    L"# 打包并启动演示程序\n"
    L"cmake --build build/release --parallel\n"
    L"./build/release/el_demo --mode showcase\n";

void demoCodeCpp() {
    CodeBlock({ .code = kCppSample, .language = L"cpp", .showHeader = true, .title = L"counter_card.cpp" });
}

void demoCodeJson() {
    CodeBlock({ .code = kJsonSample, .language = L"json", .showLineNumbers = false });
}

void demoCodePy() {
    CodeBlock({ .code = kPySample, .language = L"python", .showHeader = true });
}

void demoCodeSql() {
    CodeBlock({ .code = kMultiLangSample, .language = L"sql", .showHeader = true });
}

void demoCodeSh() {
    CodeBlock({ .code = kShSample, .language = L"sh" });
}

void demoCodeThemes() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Column(Mod().growWeight(1.f).gapSize(6.f), [&] {
            CodeBlock({ .code = kCppSample, .language = L"cpp", .theme = L"vs", .showLineNumbers = false });
            StyledText(L"vs（浅色）", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
        });
        Column(Mod().growWeight(1.f).gapSize(6.f), [&] {
            CodeBlock({ .code = kCppSample, .language = L"cpp", .theme = L"vs-dark", .showLineNumbers = false });
            StyledText(L"vs-dark（深色）", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
        });
    });
}

const Example kCodeExamples[] = {
    { "C++（Visual Studio 风格）",
      "区分类型（青）、函数（褐金）、控制流（紫）、成员属性（蓝）、预处理路径与宏常量，带顶栏与一键复制。",
      demoCodeCpp,
      R"cpp(CodeBlock({ .code = kCppSample, .language = L"cpp",
            .showHeader = true, .title = L"counter_card.cpp" });
)cpp" },
    { "Python", "支持三引号、f-string 前缀、@装饰器、控制流与类型标注。", demoCodePy,
      R"cpp(CodeBlock({ .code = kPySample, .language = L"python", .showHeader = true });
)cpp" },
    { "SQL", "大小写不敏感关键字/类型、-- 行注释与单引号字符串。", demoCodeSql,
      R"cpp(CodeBlock({ .code = kMultiLangSample, .language = L"sql", .showHeader = true });
)cpp" },
    { "JSON", "自动区分键名（Property）与字符串值，适合配置与接口回包；不需要行号可关掉。", demoCodeJson,
      R"cpp(CodeBlock({ .code = kJsonSample, .language = L"json", .showLineNumbers = false });
)cpp" },
    { "Shell", "# 到行尾算注释，单引号、双引号与 $VAR 变量各自着色。", demoCodeSh,
      R"cpp(CodeBlock({ .code = kShSample, .language = L"sh" });
)cpp" },
    { "高亮主题", "内置 vs / vs-dark / github-light / one-dark；不指定 theme 时跟随界面亮暗自动选。", demoCodeThemes,
      R"cpp(CodeBlock({ .code = kCode, .language = L"cpp", .theme = L"vs" });
CodeBlock({ .code = kCode, .language = L"cpp", .theme = L"vs-dark" });
)cpp" },
};

const ApiRow kCodeProps[] = {
    { "code", "wstring_view", "", "整段源码；按内容缓存扫描结果，重组不重复解析" },
    { "language", "const wchar_t*", "L\"cpp\"",
      "支持 cpp/cs/java/py/js/ts/rs/go/json/yaml/sql/xml/html/css/cmake/sh/md，大小写不敏感" },
    { "theme", "const wchar_t*", "nullptr", "vs / vs-dark / github-light / one-dark；为空时跟随界面亮暗" },
    { "showLineNumbers", "bool", "true", "行号列宽按总行数位数自适应，带行号栏底色与分隔线" },
    { "showHeader", "bool", "false", "是否显示顶部语言标签/文件名与复制栏" },
    { "showCopy", "bool", "true", "framed 时在顶栏或悬停右上角显示快捷复制胶囊" },
    { "title", "const wchar_t*", "nullptr", "顶栏自定义标题，为空时显示语言名" },
    { "fontSize", "float", "12", "等宽字号，行高由 lineHeight 单独控制" },
    { "lineHeight", "float", "18", "单行高度（DIP）" },
    { "padding", "float", "-1", "内边距，小于 0 取 space.md" },
    { "framed", "bool", "true", "是否画主题底色、1px 描边与圆角" },
};

const char* const kCodeTokens[] = { "font.mono", "color.border.light", "radius.lg", "space.md" };

// ---------------- 容器与修饰符 ----------------

void demoBoxPaint() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Box(Mod().padding(Tok::number(Tk::kSpaceMd)).radius(Tok::number(Tk::kRadiusMd))
                .background(Tok::color(Tk::kColorPrimarySubtle)),
            [&] { Text(L"padding + radius + background"); });
        Box(Mod().padding(Tok::number(Tk::kSpaceSm), Tok::number(Tk::kSpaceMd)).radius(Tok::number(Tk::kRadiusMd))
                .border(Tok::color(Tk::kColorBorderBase), Tok::number(Tk::kBorderWidth)),
            [&] { Text(L"border + radius"); });
        Box(Mod().size(72.f, 48.f).radius(Tok::number(Tk::kRadiusLg))
                .background(Tok::color(Tk::kColorBgHover)));
    });
}

void demoBoxClickable() {
    auto clicks = UseState(0);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Box(Mod().padding(Tok::number(Tk::kSpaceMd)).radius(Tok::number(Tk::kRadiusMd))
                .background(Tok::color(Tk::kColorPrimarySubtle)).cursorShape(CursorShape::Hand),
            makeClickHandler([clicks] { clicks.set(clicks.peek() + 1); }),
            [&] { Text(L"点我（整块可点）"); });
        Text(TextProps{ .content = L"已点击 " + std::to_wstring(clicks.get()) + L" 次", .color = Tk::kColorTextSecondary });
    });
}

const Example kBoxExamples[] = {
    { "背景、边框与圆角", "三个 Box 只差修饰符：内边距、边框、尺寸；空 Box 就是纯色块。", demoBoxPaint, R"cpp(Box(Mod().padding(12.f).radius(Tok::number(Tk::kRadiusMd))
        .background(Tok::color(Tk::kColorPrimarySubtle)), [&] { Text(L"内容"); });
Box(Mod().padding(8.f, 12.f).border(Tok::color(Tk::kColorBorderBase), 1.f), [&] { Text(L"边框"); });
Box(Mod().size(72.f, 48.f).background(Tok::color(Tk::kColorBgHover)));   // 空 Box
)cpp" },
    { "整块可点", "Box 本身不响应事件；带 EventFn 的重载才能在整块区域上收点击。", demoBoxClickable, R"cpp(auto clicks = UseState(0);
Box(Mod().padding(12.f).cursorShape(CursorShape::Hand),
    makeClickHandler([clicks] { clicks.set(clicks.peek() + 1); }),
    [&] { Text(L"点我"); });
)cpp" },
};

const ApiRow kBoxProps[] = {
    { "padding", "float / Edges", "0", "内边距；一参、两参（水平/垂直）或 Edges 四值" },
    { "margin", "float / Edges", "0", "外边距，计入父容器的排布占位" },
    { "size", "float, float", "无", "固定宽高；空 Box 没有内在尺寸，只能靠它或 fixedWidth/fixedHeight" },
    { "background", "Color", "无", "底色；未设置时不绘制背景" },
    { "border", "Color, float", "宽度 1", "边框色与宽度，宽度通常取 border.width" },
    { "radius", "float", "0", "圆角半径，取 radius.sm / md / lg" },
    { "growWeight", "float", "0", "在父容器主轴上的增长权重，用于占满剩余空间" },
    { "alignItems", "Align", "Start", "有内容时按 Stack 叠放，决定子项的水平位置" },
    { "justifyContent", "Justify", "Start", "有内容时决定子项的垂直位置" },
    { "hitSlopSize", "float", "0", "命中区外扩，视觉不变但更好点" },
};

const ApiRow kBoxEvents[] = {
    { "onEvent", "EventFn", "", "带 EventFn 的重载才可交互；makeClickHandler 封装了点击判定" },
};

const ApiRow kBoxSlots[] = {
    { "content", "Slot", "", "子节点；有内容按 Stack 叠放，空内容退化为叶子节点" },
};

const char* const kBoxTokens[] = { "space.sm", "space.md", "radius.md", "radius.lg",
                                   "border.width", "color.border.base", "color.primary.subtle" };

// ---------------- 主题 Token ----------------

void demoTokenScales() {
    static constexpr GridTrack kCols[6] = { { 1.f, true }, { 1.f, true }, { 1.f, true },
                                            { 1.f, true }, { 1.f, true }, { 1.f, true } };
    static constexpr TokenId kColors[6] = { Tk::kColorPrimary, Tk::kColorSuccess, Tk::kColorWarning,
                                            Tk::kColorDanger, Tk::kColorInfo, Tk::kColorTextSecondary };
    static const wchar_t* const kNames[6] = { L"primary", L"success", L"warning",
                                              L"danger", L"info", L"text.secondary" };
    static constexpr TokenId kSpaces[4] = { Tk::kSpaceXs, Tk::kSpaceSm, Tk::kSpaceMd, Tk::kSpaceLg };
    static const wchar_t* const kSpaceNames[4] = { L"space.xs", L"space.sm", L"space.md", L"space.lg" };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Grid({ .tracks = kCols, .count = 6, .gap = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
            for (int i = 0; i < 6; ++i) {
                Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [i] {
                    Box(Mod().fixedHeight(36.f).radius(Tok::number(Tk::kRadiusSm)).background(Tok::color(kColors[i])));
                    Text(TextProps{ .content = kNames[i], .maxLines = 1, .align = Align::Center });
                });
            }
        });
        for (int i = 0; i < 4; ++i) {
            Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [i] {
                Text(TextProps{ .content = kSpaceNames[i], .maxLines = 1 }, Mod().fixedWidth(72.f));
                Box(Mod().fixedWidth(Tok::number(kSpaces[i]) * 2.f).fixedHeight(8.f)
                        .radius(Tok::number(Tk::kRadiusSm)).background(Tok::color(Tk::kColorPrimary)));
            });
        }
    });
}

const Example kTokenExamples[] = {
    { "色板与刻度", "颜色 token 直接当底色；间距与圆角用 Tok::number 取回 float 再参与尺寸计算。", demoTokenScales, R"cpp(for (TokenId color : { Tk::kColorPrimary, Tk::kColorSuccess, Tk::kColorDanger })
    Box(Mod().fixedHeight(36.f).radius(Tok::number(Tk::kRadiusSm)).background(Tok::color(color)));
Box(Mod().fixedWidth(Tok::number(Tk::kSpaceMd) * 2.f).fixedHeight(8.f));   // 间距 token 当宽度
)cpp" },
};

const ApiRow kTokenProps[] = {
    { "Tok::color", "Color", "无", "取颜色 token；类型用错会静默拿到透明黑" },
    { "Tok::number", "float", "无", "取数值 token（间距、圆角、尺寸、时长）" },
    { "Tok::font", "const FontSpec&", "无", "取字体组合 token，如 font.base" },
    { "Tok::text", "const std::wstring&", "无", "取字符串 token，图标名走这里" },
    { "Theme::current().find", "TokenId", "无", "按名字查 TokenId，未知返回 kInvalidToken" },
};

const char* const kTokenListTokens[] = { "color.primary", "color.success", "color.warning", "color.danger",
                                         "color.info", "color.text.secondary", "space.md", "radius.sm" };

// ---------------- 结果页 ----------------

// 各状态的短标题：演示里直接复用，避免四份几乎一样的字面量
const wchar_t* resultCaption(ResultStatus status) {
    switch (status) {
        case ResultStatus::Success: return L"发布成功";
        case ResultStatus::Warning: return L"部分失败";
        case ResultStatus::Info: return L"正在同步";
        case ResultStatus::Error: return L"发布失败";
        case ResultStatus::Forbidden: return L"403";
        case ResultStatus::NotFound: return L"404";
        default: return L"500";
    }
}

// 四态并列：compact 内嵌卡片，图标与配色完全由 status 推导
void demoResultCompact() {
    static constexpr ResultStatus kStatuses[4] = { ResultStatus::Success, ResultStatus::Warning,
                                                   ResultStatus::Info, ResultStatus::Error };
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        for (ResultStatus status : kStatuses) {
            Card({ .padding = Tok::number(Tk::kSpaceMd) }, Mod().growWeight(1.f), [status] {
                Result({ .status = status, .title = resultCaption(status), .compact = true });
            });
        }
    });
}

// 完整成功页：状态图标 + 标题 + 副标题 + 两个按钮的 extra 区
void demoResultSuccess() {
    Result({ .status = ResultStatus::Success, .title = L"发布完成",
             .subTitle = L"版本 v2.4.0 已滚动发布到 12 个边缘节点，健康检查全部通过。" },
           Mod(),
           [] {
               Button({ .label = L"返回列表" });
               Button({ .label = L"查看详情", .type = ButtonType::Primary });
           });
}

// 错误页 + 说明块：content 插槽里放错误码与排查建议
void demoResultError() {
    Result({ .status = ResultStatus::Error, .title = L"构建失败",
             .subTitle = L"链接阶段中断，安装包未生成。", .iconSize = 64.f },
           Mod(),
           [] { Button({ .label = L"重新构建", .type = ButtonType::Primary }); },
           [] {
               Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [] {
                   StyledText(L"错误码 EL_LINK_1042", makeFont(Tk::kFontSizeSm, 500), Tk::kColorTextPrimary);
                   StyledText(L"排查建议：确认 ninja 已加入 PATH，清理 build/release 后重试；若仍失败，请附上日志末尾 200 行。",
                              makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
               });
           });
}

// 页面级状态：403 锁 / 404 文件检索 / 500 服务图标，一屏内横向对比
void demoResultPages() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceXl)).alignItems(Align::Start).wrapItems(true), [&] {
        Result({ .status = ResultStatus::Forbidden, .title = L"403", .subTitle = L"没有访问权限" });
        Result({ .status = ResultStatus::NotFound, .title = L"404", .subTitle = L"页面不存在" });
        Result({ .status = ResultStatus::ServerError, .title = L"500", .subTitle = L"服务内部异常" });
    });
}

const Example kResultExamples[] = {
    { "四种状态并列",
      "Success / Warning / Info / Error 内嵌卡片；compact 把圆收到 40、标题降为正文大小，配色与图标全部由 status 推导。",
      demoResultCompact,
      R"cpp(Row(Mod().gapSize(12.f).alignItems(Align::Stretch), [&] {
    for (ResultStatus status : { ResultStatus::Success, ResultStatus::Warning,
                                 ResultStatus::Info, ResultStatus::Error }) {
        Card({ .padding = 12.f }, Mod().growWeight(1.f), [status] {
            Result({ .status = status, .title = L"发布成功", .compact = true });
        });
    }
});
)cpp" },
    { "完整成功页", "状态图标 + 标题 + 副标题，extra 里给两个按钮（自动横排并居中）。", demoResultSuccess,
      R"cpp(Result({ .status = ResultStatus::Success, .title = L"发布完成",
         .subTitle = L"版本 v2.4.0 已滚动发布到 12 个边缘节点。" },
       Mod(),
       [] {                                   // extra：多个按钮自动横排
           Button({ .label = L"返回列表" });
           Button({ .label = L"查看详情", .type = ButtonType::Primary });
       });
)cpp" },
    { "错误页与说明块",
      "content 插槽给出一整块灰色说明区，放错误码与排查建议；iconSize 可单独放大状态圆。", demoResultError,
      R"cpp(Result({ .status = ResultStatus::Error, .title = L"构建失败",
         .subTitle = L"链接阶段中断，安装包未生成。", .iconSize = 64.f },
       Mod(),
       [] { Button({ .label = L"重新构建", .type = ButtonType::Primary }); },
       [] {
           Column(Mod().gapSize(4.f), [] {
               StyledText(L"错误码 EL_LINK_1042", makeFont(Tk::kFontSizeSm, 500), Tk::kColorTextPrimary);
               StyledText(L"排查建议：确认 ninja 已加入 PATH，清理 build/release 后重试。",
                          makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
           });
       });
)cpp" },
    { "页面级状态对比",
      "403 用锁、404 用文件检索、500 用服务图标，语义色分别取 warning / info / danger。", demoResultPages,
      R"cpp(Row(Mod().gapSize(24.f).alignItems(Align::Start).wrapItems(true), [&] {
    Result({ .status = ResultStatus::Forbidden, .title = L"403", .subTitle = L"没有访问权限" });
    Result({ .status = ResultStatus::NotFound, .title = L"404", .subTitle = L"页面不存在" });
    Result({ .status = ResultStatus::ServerError, .title = L"500", .subTitle = L"服务内部异常" });
});
)cpp" },
};

const ApiRow kResultProps[] = {
    { "status", "ResultStatus", "Info",
      "Info / Success / Warning / Error / Forbidden / NotFound / ServerError，决定默认图标与语义色" },
    { "title", "wstring_view", "", "主标题：font.size.xl + semibold 居中，最多 2 行" },
    { "subTitle", "wstring_view", "", "副标题：限宽 480 自动换行，颜色 color.text.secondary" },
    { "iconName", "wstring_view", "", "非空时替换状态默认图标，配色仍按状态取" },
    { "iconSize", "float", "56", "状态圆直径，图标边长取直径的 0.46" },
    { "compact", "bool", "false", "圆 40、标题降为 font.size.base、各段间距收到 space.xs" },
};

const ApiRow kResultSlots[] = {
    { "extra", "Slot", "", "标题下方的操作区，一般放按钮组；自带 space.md 上间距并横排" },
    { "content", "Slot", "", "灰色说明块：color.bg.page 底 + radius.md + space.lg 内边距，限宽 560" },
};

const char* const kResultTokens[] = { "color.success", "color.warning", "color.danger", "color.info",
                                      "color.text.primary", "color.text.secondary", "color.bg.page",
                                      "font.size.xl", "space.xl", "radius.md" };

}  // namespace

void RegisterOthers(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "divider",
        .group = "基础",
        .title = "分割线",
        .desc = "1px 极细分隔线，可带居中说明文字。",
        .intro = "以 1px 细线替代多层卡片来区分信息层级；水平线自动撑满宽度，垂直线跟随行高。",
        .points = "分组隔离：仅在分组边界画线，组内不逐行加线\n垂直撑满：垂直线须放在 Align::Stretch 的行内",
        .examples = kDividerExamples,
        .exampleCount = std::size(kDividerExamples),
        .props = kDividerProps,
        .propCount = std::size(kDividerProps),
        .tokens = kDividerTokens,
        .tokenCount = std::size(kDividerTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "codeblock",
        .group = "文档",
        .title = "代码块",
        .desc = "等宽字体的语法高亮代码块，支持多语言与多套高亮主题。",
        .intro = "内置语法高亮与主题配色表，按「语言 + 内容」缓存扫描结果，单节点高效绘制整段源码。",
        .points = "内建语言：支持 cpp/cs/java/py/js/ts/rs/go/json/yaml/sql/xml/css/cmake/sh/md，支持别名与大小写无关匹配\n"
                  "跟随主题：内置 vs / vs-dark / github-light / one-dark，未指定时自动匹配亮暗\n"
                  "轻量语义：识别函数调用、成员属性、控制流、宏常量、原始字符串与预处理路径\n"
                  "完整交互：行号栏底色与分隔线、悬停行高亮、超宽视口裁剪+Shift滚轮横向滚动、一键复制\n"
                  "规则扩展：支持注册自定义 CodeLanguage 与 CodeTheme，且更新规则自动失效旧缓存",
        .examples = kCodeExamples,
        .exampleCount = std::size(kCodeExamples),
        .props = kCodeProps,
        .propCount = std::size(kCodeProps),
        .tokens = kCodeTokens,
        .tokenCount = std::size(kCodeTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "box",
        .group = "其它",
        .title = "容器与修饰符",
        .desc = "无语义底层容器：背景、边框、圆角、内外边距与事件自由组合。",
        .intro = "空 Box 作为纯色块叶子节点存在；含子项时按 Stack 叠放，样式与交互均通过 Modifier 链式附加。",
        .points = "点击交互：需悬停/点击反馈请用带 EventFn 的重载\n"
                  "空盒占位：无子节点时必须显式设置 size 才占位\n"
                  "命中外扩：用 hitSlopSize 增大热区而非硬塞 padding",
        .examples = kBoxExamples,
        .exampleCount = std::size(kBoxExamples),
        .props = kBoxProps,
        .propCount = std::size(kBoxProps),
        .events = kBoxEvents,
        .eventCount = std::size(kBoxEvents),
        .slots = kBoxSlots,
        .slotCount = std::size(kBoxSlots),
        .tokens = kBoxTokens,
        .tokenCount = std::size(kBoxTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "token",
        .group = "其它",
        .title = "主题令牌",
        .desc = "颜色、间距、圆角与字体全部来自主题 token，换肤时整块联动。",
        .intro = "全框架唯一设计常量源：JSON 定义并生成 tokens.h，运行时通过 Tok::color / number / font / text 读取。",
        .points = "类型匹配：color / number / font / text 须与定义一致\n"
                  "派生透明：优先用 Color::withAlpha 与 Color::mix\n"
                  "事务覆盖：加载主题失败时自动回退保留旧主题",
        .examples = kTokenExamples,
        .exampleCount = std::size(kTokenExamples),
        .props = kTokenProps,
        .propCount = std::size(kTokenProps),
        .tokens = kTokenListTokens,
        .tokenCount = std::size(kTokenListTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "result",
        .group = "反馈",
        .title = "结果页",
        .desc = "整块结果反馈：语义状态图标 + 标题 + 副标题 + 操作区与说明块。",
        .intro = "用于承载一次完整流程的终态（成功 / 失败 / 无权限 / 未找到 / 服务异常）。"
                 "调用方只给状态与文案，圆形底与图标配色由 ResultStatus 推导，纵向居中排列。",
        .points = "状态驱动：ResultStatus 同时决定图标名与语义色，iconName 只换图标不换配色\n"
                  "两段插槽：extra 放按钮组（自动横排），content 放错误码与排查建议等灰色说明块\n"
                  "紧凑内嵌：compact 把圆直径收到 40、标题降到正文大小，适配卡片与弹窗内嵌",
        .examples = kResultExamples,
        .exampleCount = std::size(kResultExamples),
        .props = kResultProps,
        .propCount = std::size(kResultProps),
        .slots = kResultSlots,
        .slotCount = std::size(kResultSlots),
        .tokens = kResultTokens,
        .tokenCount = std::size(kResultTokens),
        .status = "新增",
    });
}

}  // namespace showcase
