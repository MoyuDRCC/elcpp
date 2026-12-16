// 组件规范视图：极简画廊式扁平排版（精简页头 / 无框例台 / 按需展开扁平源码 / 无边框 API 表），右侧悬浮目录。
#include "views/showcase.h"

#include "el/widgets/interaction.h"
#include "ui/nav.h"
#include "ui/primitives.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace demo {
namespace {

constexpr float kApiNameWidth = 148.f;
constexpr float kApiTypeWidth = 140.f;
constexpr float kApiDefWidth = 96.f;
constexpr float kTocWidth = 192.f;

constexpr int kGroupCount = 9;
constexpr const char* kGroups[kGroupCount] = { "基础", "表单", "数据", "文档", "图表", "导航", "反馈", "其它", "智能体" };
constexpr const wchar_t* kGroupTitles[kGroupCount] = { L"基础", L"表单", L"数据", L"文档",
                                                       L"图表", L"导航", L"反馈", L"其它", L"智能体" };
constexpr const wchar_t* kGroupKeys[kGroupCount] = { L"group-basic",    L"group-form",   L"group-data",
                                                     L"group-document", L"group-chart",  L"group-nav",
                                                     L"group-feedback", L"group-others", L"group-ai-agent" };
constexpr const wchar_t* kGroupIcons[kGroupCount] = { L"layout-grid",    L"clipboard-check", L"database",
                                                      L"book-open",      L"line-chart",      L"compass",
                                                      L"message-square", L"package",         L"sparkles" };

// 组件规范菜单图标映射：每个组件匹配语义最贴近的内置矢量图标
const wchar_t* sectionIcon(const char* id) {
    struct Entry {
        const char* id;
        const wchar_t* icon;
    };
    static constexpr Entry kMap[] = {
        // 总览
        { "overview", L"layout-dashboard" },
        // 基础
        { "button", L"mouse-pointer" },
        { "link", L"link" },
        { "text", L"type" },
        { "formula", L"sigma" },
        { "markdown", L"markdown" },
        { "codeeditor", L"file-code" },
        { "ide-code-merge", L"git-branch" },
        { "icon", L"sparkles" },
        { "layout", L"panel-left" },
        { "grid24", L"columns" },
        { "grid", L"grid" },
        { "scroll", L"arrow-up-down" },
        { "space", L"move-horizontal" },
        { "image", L"image" },
        { "animation", L"wand" },
        { "enhance-basic", L"zap" },
        // 表单
        { "input", L"text-cursor-input" },
        { "textarea", L"align-left" },
        { "input-number", L"hash" },
        { "input-tag", L"tags" },
        { "input-otp", L"key" },
        { "mention", L"at-sign" },
        { "autocomplete", L"search" },
        { "select", L"chevrons-up-down" },
        { "select-advanced", L"filter" },
        { "tree-select", L"git-branch" },
        { "cascader", L"workflow" },
        { "cascader-panel", L"columns-3" },
        { "checkbox", L"check-square" },
        { "radio", L"circle-dot" },
        { "switch", L"toggle-right" },
        { "slider", L"sliders" },
        { "rate", L"star" },
        { "date-picker", L"calendar-days" },
        { "date-picker-panel", L"calendar" },
        { "date-time-picker", L"calendar-days" },
        { "time-picker", L"clock" },
        { "time-select", L"timer" },
        { "color-picker", L"palette" },
        { "color-picker-panel", L"palette" },
        { "upload", L"upload" },
        { "segmented", L"columns-3" },
        { "form", L"clipboard-check" },
        { "enhance-form", L"sliders-vertical" },
        // 数据
        { "table", L"table" },
        { "enhance-table", L"zap" },
        { "virtual-list", L"list" },
        { "pagination", L"more-horizontal" },
        { "tree", L"folder-tree" },
        { "tag", L"tag" },
        { "badge", L"award" },
        { "progress", L"gauge" },
        { "statistic", L"bar-chart-2" },
        { "descriptions", L"file-text" },
        { "timeline", L"git-commit" },
        { "collapse", L"list-collapse" },
        { "carousel", L"gallery-horizontal" },
        { "calendar", L"calendar" },
        { "transfer", L"arrow-left-right" },
        { "avatar", L"user" },
        { "card", L"panel-top" },
        { "empty", L"inbox" },
        // 图表
        { "chart-line", L"line-chart" },
        { "chart-bar", L"bar-chart-2" },
        { "chart-pie", L"pie-chart" },
        { "chart-scatter", L"sparkles" },
        { "chart-radar", L"compass" },
        { "chart-gauge", L"gauge" },
        { "chart-combo", L"activity" },
        { "chart-heatmap", L"grid" },
        { "chart-funnel", L"filter" },
        { "chart-candlestick", L"sliders-vertical" },
        { "chart-boxplot", L"sliders" },
        { "chart-treemap", L"layout-grid" },
        { "chart-sankey", L"workflow" },
        { "chart-sunburst", L"circle-dot" },
        { "chart-graph", L"git-branch" },
        { "chart-tree", L"folder-tree" },
        { "chart-parallel", L"columns-3" },
        { "chart-themeriver", L"activity" },
        { "mermaid", L"workflow" },
        // 导航
        { "menu", L"menu" },
        { "tabs", L"tabs" },
        { "dropdown", L"square-chevron-down" },
        { "context-menu", L"more-vertical" },
        { "breadcrumb", L"route" },
        { "steps", L"list-ordered" },
        { "anchor", L"anchor" },
        { "splitter", L"columns" },
        { "tour", L"flag" },
        { "enhance-nav", L"navigation" },
        // 反馈
        { "dialog", L"app-window" },
        { "drawer", L"panel-right" },
        { "message", L"message-square" },
        { "messagebox", L"alert-circle" },
        { "notification", L"bell" },
        { "alert", L"warning" },
        { "tooltip", L"help-circle" },
        { "popover", L"message-circle" },
        { "popconfirm", L"check-circle-outline" },
        { "loading", L"loading" },
        { "skeleton", L"layout-list" },
        // 其它
        { "divider", L"separator-horizontal" },
        { "codeblock", L"code" },
        { "box", L"package" },
        { "token", L"settings" },
        { "result", L"check-circle" },
        { "watermark", L"stamp" },
        { "file-dialog", L"folder-open" },
        { "paintbox", L"paintbrush" },
        { "memory-image", L"file-image" },
        { "frame-post", L"cpu" },
        { "terminal", L"terminal" },
        // AI Agent 与扩展新组件
        { "agent-kit", L"cpu" },
        { "rich-composer", L"message-square" },
        { "agent-workbench", L"layout-dashboard" },
        { "ide-workbench", L"panel-left" },
        { "dock-space", L"columns" },
        { "shortcut-recorder", L"key" },
        { "pdf-viewer", L"file-text" },
        { "spreadsheet", L"table" },
        { "docx-viewer", L"file-word" },
        { "pptx-viewer", L"presentation" },
        { "svg-image", L"file-image" },
        { "webview", L"app-window" },
    };
    if (!id) return L"layers";
    for (const Entry& e : kMap) {
        if (std::strcmp(e.id, id) == 0) return e.icon;
    }
    return L"layers";
}

struct CodeExpandState {
    int docIdx = -1;
    uint32_t mask = 0u;
};

void SectionTitle(const wchar_t* title, const wchar_t* badge = nullptr) {
    Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
        Box(Mod().size(2.5f, 12.f).radius(1.25f).background(Tok::color(Tk::kColorPrimary)));
        StyledText(title, makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary);
        if (badge && *badge) {
            StyledText(badge, makeMono(11.f), Tk::kColorTextPlaceholder);
        }
    });
}

// 扁平源码面板：无外边框卡片、无冗余顶栏，仅靠顶部极细分隔线与浅底区分层次；右上角悬停由 CodeBlock 自带复制胶囊
void FlatCodeStrip(const std::wstring& code, bool topLine = true) {
    Column(Mod().background(Tok::color(Tk::kColorBgPage)), [&] {
        if (topLine) HairlineH(Tk::kColorBorderLighter);
        CodeBlock({ .code = code,
                    .language = L"cpp",
                    .showLineNumbers = true,
                    .fontSize = 12.f,
                    .lineHeight = 20.f,
                    .padding = 14.f,
                    .framed = false,
                    .showHeader = false,
                    .showCopy = true });
    });
}

// 扁平 API 表：去掉外层圆角框，仅保留浅底表头与行间 1px 细线
void ApiTable(const wchar_t* label, const showcase::ApiRow* rows, size_t count) {
    if (count == 0) return;
    Column(Mod().gapSize(6.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            StyledText(label, makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary);
            StyledText(std::to_wstring(count), makeMono(11.f), Tk::kColorTextPlaceholder);
        });
        Column(Mod(), [&] {
            Row(Mod().fixedHeight(30.f).padding(8.f, 0.f).gapSize(12.f).alignItems(Align::Center)
                     .background(Tok::color(Tk::kColorBgPage)),
                [] {
                    StyledText(L"名称", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary, Mod().fixedWidth(kApiNameWidth));
                    StyledText(L"类型", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary, Mod().fixedWidth(kApiTypeWidth));
                    StyledText(L"默认值", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary, Mod().fixedWidth(kApiDefWidth));
                    StyledText(L"说明", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary);
                });
            HairlineH(Tk::kColorBorderLight);
            for (size_t i = 0; i < count; ++i) {
                const showcase::ApiRow& row = rows[i];
                Row(Mod().padding(8.f, 9.f).gapSize(12.f).alignItems(Align::Start), [&] {
                    StyledText(widen(row.name), makeMono(12.f), Tk::kColorPrimary, Mod().fixedWidth(kApiNameWidth));
                    StyledText(widen(row.type), makeMono(12.f), Tk::kColorTextSecondary,
                               Mod().fixedWidth(kApiTypeWidth), Align::Start, 0);
                    StyledText(row.def && *row.def ? widen(row.def) : L"—", makeMono(11.5f),
                               Tk::kColorTextPlaceholder, Mod().fixedWidth(kApiDefWidth), Align::Start, 0);
                    StyledText(widen(row.desc), makeFont(Tk::kFontSizeXs), Tk::kColorTextRegular, Mod(),
                               Align::Start, 0);
                });
                HairlineH(Tk::kColorBorderLighter);
            }
        });
    });
}

// ---------- 总览索引块（默认完全无框通透，仅悬停浮现轻底与细描边） ----------

struct OverviewTileVisual : VisualBase {};

void drawOverviewTile(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const OverviewTileVisual*>(raw);
    const bool hover = (v.state & kHover) != 0;
    if (!hover) return;
    const float r = Tok::number(Tk::kRadiusMd);
    c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover));
    c.strokeRoundRect(v.bounds, r, Tok::color(Tk::kColorBorderLight), 1.f);
}

void OverviewTile(const showcase::DocSection& target, std::function<void()> onClick) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Column;
    spec.visual = std::make_shared<OverviewTileVisual>();
    spec.draw = drawOverviewTile;
    spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
    spec.onEvent = makeClickHandler(std::move(onClick));

    Column(Mod(), [&] {
        Emit(spec,
             Mod().padding(12.f, 10.f).gapSize(4.f).alignItems(Align::Stretch).cursorShape(CursorShape::Hand),
             [&] {
                 Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
                     Icon({ .size = 15.f, .color = Tk::kColorPrimary, .name = sectionIcon(target.id) });
                     StyledText(widen(target.title), makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary,
                                Mod().growWeight(1.f));
                     StyledText(widen(target.id), makeMono(11.f), Tk::kColorTextPlaceholder);
                 });
                 StyledText(widen(target.desc), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(),
                            Align::Start, 1);
             });
    });
}

// ---------- 各章节块 ----------

NodeRef DocHeader(const showcase::DocSection& doc) {
    FontSpec titleFont = makeFont(Tk::kFontSizeXl, static_cast<int>(Tok::number(Tk::kFontWeightSemibold)));
    titleFont.size = 20.f;
    titleFont.lineHeight = 28.f;

    return Column(Mod().gapSize(6.f), [&] {
        Row(Mod().gapSize(10.f).alignItems(Align::Center), [&] {
            StyledText(widen(doc.title), titleFont, Tk::kColorTextPrimary);
            Box(Mod().padding(7.f, 2.f).radius(4.f).background(Tok::color(Tk::kColorPrimarySubtle)), [&] {
                StyledText(widen(doc.id), makeMono(11.f), Tk::kColorPrimary);
            });
        });
        if (doc.desc && *doc.desc) {
            StyledText(widen(doc.desc), makeFont(Tk::kFontSizeBase), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
        }
    });
}

// 单个示例：无外框画廊式例台 + 轻量单行标题动作条 + 按需展开扁平源码
NodeRef ExampleBlock(const AppState& st, State<CodeExpandState> codeState, const showcase::DocSection& doc,
                     int docIndex, std::size_t i) {
    const showcase::Example& ex = doc.examples[i];
    const std::wstring code = trimCode(ex.code);
    const int copyKey = docIndex * 100 + (int)i + 1;
    const int layout = st.showcaseLayout.get();  // 0 精简(按需展开) / 1 对照 / 2 展开全部
    const std::wstring num = (i + 1 < 10 ? L"0" : L"") + std::to_wstring(i + 1);
    const uint32_t bit = i < 32 ? (1u << i) : 0u;
    const bool codeExpanded = (layout == 2) || (layout == 0 && (codeState.get().mask & bit) != 0);
    const bool copied = st.copiedIdx.get() == copyKey;

    return Column(Mod().gapSize(10.f), [&] {
        Row(Mod().gapSize(10.f).alignItems(Align::Center), [&] {
            StyledText(num, makeMono(12.f), Tk::kColorPrimary);
            StyledText(widen(ex.title), makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary);
            Box(Mod().growWeight(1.f));
            Button({ .label = copied ? L"已复制" : L"",
                     .type = ButtonType::Text,
                     .size = ControlSize::Sm,
                     .onClick = [st, code, copyKey] {
                         platform().setClipboardText(code);
                         st.copiedIdx.set(copyKey);
                         postDelayed(1.6, [c = st.copiedIdx, copyKey]() {
                             if (c.valid() && c.peek() == copyKey) c.set(-1);
                         });
                     },
                     .iconName = copied ? L"check" : L"copy" });
            if (layout == 0) {
                Button({ .label = codeExpanded ? L"收起源码" : L"源码",
                         .type = ButtonType::Text,
                         .size = ControlSize::Sm,
                         .onClick = [codeState, docIndex, bit] {
                             CodeExpandState next = codeState.peek();
                             if (next.docIdx != docIndex) {
                                 next.docIdx = docIndex;
                                 next.mask = 0u;
                             }
                             next.mask ^= bit;
                             codeState.set(next);
                         },
                         .iconName = L"code" });
            }
        });

        if (ex.desc && *ex.desc) {
            StyledText(widen(ex.desc), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 2);
        }

        Column(Mod(), [&] {
            if (layout == 1) {
                HairlineH(Tk::kColorBorderLighter);
                Row(Mod().alignItems(Align::Stretch), [&] {
                    Column(Mod().growWeight(1.05f).padding(0.f, 18.f, 18.f, 18.f), [&] {
                        if (ex.render) ex.render();
                    });
                    HairlineV(Tk::kColorBorderLighter);
                    Column(Mod().growWeight(1.f), [&] { FlatCodeStrip(code, false); });
                });
            } else {
                Column(Mod().padding(0.f, 14.f, 0.f, 18.f), [&] {
                    if (ex.render) ex.render();
                });
                if (codeExpanded) {
                    FlatCodeStrip(code);
                }
            }
            HairlineH(Tk::kColorBorderLight);
        });
    });
}

NodeRef ApiBlock(const showcase::DocSection& doc) {
    if (doc.propCount == 0 && doc.eventCount == 0 && doc.slotCount == 0 && doc.tokenCount == 0) return NodeRef{};
    return Column(Mod().gapSize(16.f), [&] {
        SectionTitle(L"API");
        ApiTable(L"属性 Props", doc.props, doc.propCount);
        ApiTable(L"事件 Events", doc.events, doc.eventCount);
        ApiTable(L"插槽 Slots", doc.slots, doc.slotCount);
        if (doc.tokens && doc.tokenCount > 0) {
            Row(Mod().gapSize(6.f).alignItems(Align::Center).wrapItems(true), [&] {
                StyledText(L"Tokens", makeMono(11.f), Tk::kColorTextPlaceholder);
                for (size_t i = 0; i < doc.tokenCount; ++i) {
                    Box(Mod().padding(6.f, 2.f).radius(4.f).background(Tok::color(Tk::kColorBgPage)), [&] {
                        StyledText(widen(doc.tokens[i]), makeMono(11.f), Tk::kColorTextSecondary);
                    });
                }
            });
        }
    });
}

// ---------- 页内目录 ----------

std::vector<std::wstring> TocLabels(const showcase::DocSection& doc) {
    std::vector<std::wstring> labels;
    for (std::size_t i = 0; i < doc.exampleCount; ++i) {
        const std::wstring num = (i + 1 < 10 ? L"0" : L"") + std::to_wstring(i + 1);
        labels.push_back(num + L" " + widen(doc.examples[i].title));
    }
    if (doc.propCount || doc.eventCount || doc.slotCount) labels.push_back(L"API");
    return labels;
}

void TocPanel(const std::vector<std::wstring>& labels, const NodeRef* anchors, NodeRef scroll) {
    std::vector<AnchorItem> items;
    items.reserve(labels.size());
    for (const auto& label : labels) items.push_back(AnchorItem{ label });
    AnchorNav({ .scroll = scroll,
                .items = items.data(),
                .anchors = anchors,
                .count = items.size(),
                .title = L"本页目录" });
}

// ---------- 总览页画布：极简分组扁平索引 ----------

void OverviewCanvas(const AppState& st, const showcase::DocSection* docs, std::size_t count) {
    static constexpr GridTrack kCols[3] = { { 1.f, true }, { 1.f, true }, { 1.f, true } };
    static const std::vector<std::wstring> kGroupLabels = {
        L"基础 Basic",    L"表单 Form",       L"数据 Data",     L"文档 Document",
        L"图表 Charts",   L"导航 Navigation", L"反馈 Feedback", L"其它 Others",
        L"智能体 AI Agent",
    };
    EL_ASSERT(static_cast<int>(kGroupLabels.size()) == kGroupCount);

    NodeRef anchors[kGroupCount] = {};
    NodeRef scroll{};

    Row(Mod().growWeight(1.f).alignItems(Align::Stretch), [&] {
        scroll = Scroll(ScrollProps{}, Mod().growWeight(1.f), [&] {
            Column(Mod().padding(36.f, 28.f, 36.f, 36.f), [&] {
                Column(Mod().maxSize(920.f, kInfinity).gapSize(24.f), [&] {
                    DocHeader(docs[0]);
                    HairlineH();

                    for (int g = 0; g < kGroupCount; ++g) {
                        std::vector<std::size_t> members;
                        for (std::size_t i = 0; i < count; ++i) {
                            if (std::strcmp(docs[i].group, kGroups[g]) == 0) members.push_back(i);
                        }
                        if (members.empty()) continue;

                        const std::wstring badge = std::to_wstring(members.size());
                        anchors[g] = Column(Mod().gapSize(10.f), [&] {
                            SectionTitle(kGroupLabels[g].c_str(), badge.c_str());
                            Grid({ .tracks = kCols, .count = 3, .gap = 6.f }, Mod(), [&] {
                                for (std::size_t targetIdx : members) {
                                    OverviewTile(docs[targetIdx], [st, targetIdx] {
                                        st.showcaseIdx.set(static_cast<int>(targetIdx));
                                        st.copiedIdx.set(-1);
                                    });
                                }
                            });
                            if (g < kGroupCount - 1) HairlineH(Tk::kColorBorderLighter);
                        });
                    }

                    Box(Mod().fixedHeight(12.f));
                });
            });
        });
        HairlineV();
        Column(Mod().fixedWidth(kTocWidth).padding(16.f, 20.f), [&] {
            TocPanel(kGroupLabels, anchors, scroll);
        });
    });
}

}  // namespace

ShellContent ShowcaseChrome(const AppState& st, const showcase::DocSection* docs, std::size_t count, int index) {
    const std::wstring query = st.showcaseQuery.get();
    const int layout = st.showcaseLayout.get();
    const bool isOverview = std::strcmp(docs[index].id, "overview") == 0;
    const size_t componentCount = count > 1 ? count - 1 : count;

    ShellContent content;
    content.drawerTitle = L"组件规范";
    content.drawerBadge = std::to_wstring(componentCount) + L" 组件";
    content.drawerNav = [st, docs, count, index, query] {
        Row(Mod().padding(10.f, 10.f, 10.f, 6.f), [&] {
            Input({ .value = query,
                    .placeholder = L"搜索组件...",
                    .onChange = [q = st.showcaseQuery](std::wstring v) { q.set(std::move(v)); },
                    .clearable = true,
                    .prefixIcon = L"search",
                    .size = ControlSize::Sm },
                  Mod().growWeight(1.f));
        });
        Scroll(ScrollProps{}, Mod().growWeight(1.f).padding(4.f, 0.f, 4.f, 8.f), [&] {
            auto visible = [&](std::size_t i) {
                if (query.empty()) return true;
                return containsIgnoreCase(widen(docs[i].title), query) ||
                       containsIgnoreCase(widen(docs[i].id), query) ||
                       containsIgnoreCase(widen(docs[i].group), query);
            };
            auto makeLeaf = [&](std::size_t i) {
                return MenuItem{
                    .key = widen(docs[i].id),
                    .label = widen(docs[i].title),
                    .iconName = sectionIcon(docs[i].id),
                };
            };

            std::vector<MenuItem> menuItems;
            int matched = 0;

            // 总览固定置顶，其余按六大分类装配为可折叠子菜单（搜索时按分组直展，立即可点）
            for (std::size_t i = 0; i < count; ++i) {
                if (std::strcmp(docs[i].id, "overview") == 0 && visible(i)) {
                    menuItems.push_back(makeLeaf(i));
                    ++matched;
                }
            }
            for (int g = 0; g < kGroupCount; ++g) {
                MenuItem branch;
                branch.key = kGroupKeys[g];
                branch.label = kGroupTitles[g];
                branch.iconName = kGroupIcons[g];
                branch.group = !query.empty();
                for (std::size_t i = 0; i < count; ++i) {
                    if (std::strcmp(docs[i].id, "overview") == 0 ||
                        std::strcmp(docs[i].group, kGroups[g]) != 0 || !visible(i)) {
                        continue;
                    }
                    branch.children.push_back(makeLeaf(i));
                    ++matched;
                }
                if (!branch.children.empty()) {
                    menuItems.push_back(std::move(branch));
                }
            }

            if (matched == 0) {
                ui::Key(3u, [] {
                    StyledText(L"未找到匹配组件", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder,
                               Mod().padding(12.f, 14.f));
                });
                return;
            }

            static const std::vector<std::wstring> kDefaultOpeneds = { kGroupKeys[0] };
            const std::wstring activeKey = widen(docs[index].id);
            const uint64_t modeKey = query.empty() ? 1u : 2u;
            ui::Key(modeKey, [&] {
                Menu({ .activeKey = activeKey,
                       .items = &menuItems,
                       .mode = MenuMode::Vertical,
                       .uniqueOpened = query.empty(),
                       .defaultOpeneds = query.empty() ? &kDefaultOpeneds : nullptr,
                       .onSelect = [st, docs, count](std::wstring key) {
                           for (std::size_t i = 0; i < count; ++i) {
                               if (widen(docs[i].id) == key) {
                                   st.showcaseIdx.set(static_cast<int>(i));
                                   st.copiedIdx.set(-1);
                                   break;
                               }
                           }
                       },
                       .width = kDrawerWidth - 8.f });
            });
        });
    };
    content.breadcrumb = [st, docs, index, isOverview] {
        if (isOverview) {
            StyledText(L"组件总览", makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary);
            return;
        }
        const std::vector<BreadcrumbItem> items = {
            { L"组件总览" },
            { widen(docs[index].group), {}, true },
            { widen(docs[index].title) },
        };
        Breadcrumb({ .items = &items, .separatorIcon = L"chevron-right",
                     .onClick = [st](size_t) { st.showcaseIdx.set(0); } });
    };
    content.titleActions = [st, layout, isOverview] {
        if (isOverview) return;
        static const std::vector<SegmentedOption> kModes = {
            { L"0", L"精简" },
            { L"1", L"对照" },
            { L"2", L"源码" },
        };
        Segmented({ .value = std::to_wstring(layout),
                    .options = &kModes,
                    .size = ControlSize::Sm,
                    .onChange = [l = st.showcaseLayout](std::wstring v) {
                        l.set(v == L"1" ? 1 : (v == L"2" ? 2 : 0));
                    } });
    };
    content.statusLeft = [docs, componentCount, index, isOverview] {
        if (isOverview) {
            StyledText(L"组件规范  ·  共 " + std::to_wstring(componentCount) + L" 个组件",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            return;
        }
        StyledText(std::to_wstring(index) + L" / " + std::to_wstring(componentCount) + L"  ·  " +
                       widen(docs[index].group) + L" / " + widen(docs[index].title),
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    };
    return content;
}

void ShowcaseCanvas(const AppState& st, const showcase::DocSection* docs, std::size_t count, int index) {
    // 槽位放在总览早退之前，保证无论在哪一页触发重组，槽位顺序恒定
    auto codeState = UseState<CodeExpandState>(CodeExpandState{});
    if (codeState.peek().docIdx != index) {
        CodeExpandState& mut = codeState.mutate();
        mut.docIdx = index;
        mut.mask = 0u;
    }

    const showcase::DocSection& doc = docs[index];
    if (std::strcmp(doc.id, "overview") == 0) {
        OverviewCanvas(st, docs, count);
        return;
    }

    const bool sideBySide = st.showcaseLayout.get() == 1;
    const std::vector<std::wstring>& labels =
        UseMemo<std::vector<std::wstring>>(static_cast<uint64_t>(index) + 1, [&] { return TocLabels(doc); });

    NodeRef anchors[16] = {};
    int anchorCount = 0;
    NodeRef scroll{};

    // 页标识变化时换新节点树，Scroll 的偏移随旧节点一起丢弃，切页即回到顶部
    ui::Key(static_cast<uint64_t>(index) + 1, [&] {
        Row(Mod().growWeight(1.f).alignItems(Align::Stretch), [&] {
            scroll = Scroll(ScrollProps{}, Mod().growWeight(1.f), [&] {
                Column(Mod().padding(36.f, 28.f, 36.f, 36.f), [&] {
                    Column(Mod().maxSize(sideBySide ? kInfinity : 880.f, kInfinity).gapSize(22.f), [&] {
                        DocHeader(doc);
                        HairlineH();

                        for (std::size_t i = 0; i < doc.exampleCount && anchorCount < 16; ++i) {
                            anchors[anchorCount++] = ExampleBlock(st, codeState, doc, index, i);
                        }
                        if (anchorCount < 16) {
                            NodeRef api = ApiBlock(doc);
                            if (api.valid()) anchors[anchorCount++] = api;
                        }
                        Box(Mod().fixedHeight(12.f));
                    });
                });
            });
            if (st.initialScroll > 0.f) {
                UseEffect(static_cast<uint64_t>(index) + 99u, [scroll, y = st.initialScroll] {
                    postDelayed(0.15, [scroll, y] {
                        if (scroll.valid()) {
                            setScrollOffset(scroll, y);
                            requestRedraw();
                        }
                    });
                });
            }
            if (sideBySide) return;
            HairlineV();
            Column(Mod().fixedWidth(kTocWidth).padding(16.f, 20.f), [&] {
                TocPanel(labels, anchors, scroll);
            });
        });
    });
}

}  // namespace demo
