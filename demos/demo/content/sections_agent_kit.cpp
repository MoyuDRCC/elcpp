// 组件规范 · 桌面端扩展套件（Agent 场景演练）：
// 变高虚拟列表（Fenwick Tree + 贴底锚定 + 粘性分组头）· MemoScope 局部记忆化 · 原子内联胶囊与撤销栈 ·
// 双轴 ScrollBoth · Tabs 溢出菜单与中键关闭 · 动态主题 Token · Diff 代码块 · 只读 Terminal · Markdown 划词浮层。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/core/theme.h"
#include "el/gfx/image.h"
#include "el/plat/single_instance.h"
#include "el/widgets/code.h"
#include "el/widgets/input.h"
#include "el/widgets/markdown.h"
#include "el/widgets/tabs.h"
#include "el/widgets/terminal.h"
#include "el/widgets/virtual_list.h"
#include "ui/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace showcase {
namespace {

// 演示用动态扩展业务 Token（首次使用时向 Theme::current() 注册，亮暗瞬切与热重载自动生效）
struct AgentThemeTokens {
    TokenId userBubbleBg = kInvalidToken;
    TokenId toolCardBg = kInvalidToken;
    TokenId toolCardBorder = kInvalidToken;
    TokenId stickyHeaderBg = kInvalidToken;
};

const AgentThemeTokens& agentTokens() {
    static const AgentThemeTokens tk = [] {
        AgentThemeTokens t;
        Theme& th = Theme::current();
        t.userBubbleBg = th.registerColorToken("agent.bubble.user.bg", "#EBF0F5", "#1E2936");
        t.toolCardBg = th.registerColorToken("agent.tool.card.bg", "#F5F7FA", "#161B22");
        t.toolCardBorder = th.registerColorToken("agent.tool.card.border", "#CFD7E2", "#323D4D");
        t.stickyHeaderBg = th.registerColorToken("agent.list.sticky.bg", "#EDF1F6", "#1C232D");
        return t;
    }();
    return tk;
}

// ---------------- 示例 1：5,000 条变高会话流 + 粘性分组头 + 贴底锚定 + MemoScope ----------------

struct ChatRow {
    bool isGroupHeader = false;
    bool isUser = false;
    bool isDiff = false;
    std::wstring title;
    std::wstring body;
};

std::shared_ptr<std::vector<ChatRow>> buildDemoChatRows(size_t count) {
    auto rows = std::make_shared<std::vector<ChatRow>>();
    rows->reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (i == 0 || i == 40 || i == 200 || (i > 200 && i % 250 == 0)) {
            ChatRow hdr;
            hdr.isGroupHeader = true;
            if (i == 0) hdr.title = L"更早历史 · 第 1 阶段（共 5,000 条变高消息）";
            else if (i == 40) hdr.title = L"昨天 · 架构评审与性能压测";
            else if (i == 200) hdr.title = L"今天 · elcpp 框架扩展联调";
            else hdr.title = L"归档分段 #" + std::to_wstring(i / 250);
            rows->push_back(std::move(hdr));
            continue;
        }
        ChatRow r;
        r.isUser = (i % 3 == 1);
        r.isDiff = (!r.isUser && i % 5 == 0);
        if (r.isUser) {
            r.title = L"User · #" + std::to_wstring(i);
            r.body = L"请检查 @src/core/composer.cpp 的 MemoScope 依赖比对逻辑，并验证 5,000 条消息滚动帧率。";
        } else if (r.isDiff) {
            r.title = L"Tool · apply_patch (src/widgets/virtual_list.cpp)";
            r.body = L"@@ -18,4 +18,7 @@\n"
                     L"- float itemSize = 32.f;\n"
                     L"+ float itemSize = 32.f;\n"
                     L"+ bool variableHeight = false;\n"
                     L"+ bool stickToBottom = false;\n"
                     L"+ std::function<bool(size_t)> isSticky;";
        } else {
            r.title = L"Assistant · #" + std::to_wstring(i);
            r.body = L"已完成变高测量索引重构：采用 Fenwick Tree（树状数组）维护动态前缀和，单点更新与前缀二分均为 O(log N)；"
                     L"同时引入视口上方锚点补偿与粘性分组头顶推，保障长会话滚动 60fps 且阅读位置零跳动。";
            if (i % 4 == 0) {
                r.body += L"\n补充细节：每条消息包裹在 MemoScope(rowHash) 中，流式追加末尾消息时历史行 0 重组、0 节点重建。";
            }
        }
        rows->push_back(std::move(r));
    }
    return rows;
}

void demoVariableChatStream() {
    const auto& tk = agentTokens();
    auto rowsState = UseState<std::shared_ptr<std::vector<ChatRow>>>(buildDemoChatRows(5000));
    auto stickingState = UseState<bool>(true);
    auto apiHolder = UseMemo<std::shared_ptr<VirtualListProps::Api>>(1, [] {
        return std::make_shared<VirtualListProps::Api>();
    });
    auto streamSeq = UseState<int>(0);
    const auto rows = rowsState.get();

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).justifyContent(Justify::SpaceBetween), [&] {
            Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
                Tag({ .text = L"消息总数: " + std::to_wstring(rows->size()), .type = 4 });
                Tag({ .text = stickingState.get() ? L"贴底锚定: 开启" : L"贴底锚定: 已暂停(自由浏览)",
                      .type = stickingState.get() ? 1 : 2 });
            });
            Row(Mod().gapSize(6.f), [&] {
                Button({ .label = L"模拟流式追加",
                         .type = ButtonType::Primary,
                         .size = ControlSize::Sm,
                         .onClick = [rowsState, streamSeq] {
                             auto next = std::make_shared<std::vector<ChatRow>>(*rowsState.peek());
                             const int seq = streamSeq.peek() + 1;
                             streamSeq.set(seq);
                             ChatRow msg;
                             msg.title = L"Assistant · 流式增量 #" + std::to_wstring(seq);
                             msg.body = L"新到达的流式回复片段（第 " + std::to_wstring(seq) +
                                        L" 条）：若处于贴底态将自动平滑跟随底部；若用户已上滚翻阅历史则绝不强行拽回。";
                             next->push_back(std::move(msg));
                             rowsState.set(std::move(next));
                         } });
                Button({ .label = L"跳至顶部",
                         .size = ControlSize::Sm,
                         .onClick = [apiHolder] {
                             if (apiHolder->scrollToIndex) apiHolder->scrollToIndex(0);
                         } });
                Button({ .label = L"滚到底部",
                         .size = ControlSize::Sm,
                         .onClick = [apiHolder] {
                             if (apiHolder->scrollToEnd) apiHolder->scrollToEnd();
                         } });
            });
        });

        VirtualListProps vp;
        vp.itemCount = rows->size();
        vp.itemSize = 72.f;
        vp.gap = 8.f;
        vp.overscan = 3;
        vp.variableHeight = true;
        vp.stickToBottom = true;
        vp.estimatedHeight = [rows](size_t i) -> float {
            const ChatRow& r = (*rows)[i];
            if (r.isGroupHeader) return 32.f;
            if (r.isDiff) return 156.f;
            return r.body.size() > 90 ? 112.f : 76.f;
        };
        vp.isSticky = [rows](size_t i) -> bool {
            return i < rows->size() && (*rows)[i].isGroupHeader;
        };
        vp.onStickChange = [stickingState](bool s) { stickingState.set(s); };
        vp.onReady = [apiHolder](const VirtualListProps::Api& api) { *apiHolder = api; };
        vp.item = [rows, tk](size_t i) {
            const ChatRow& r = (*rows)[i];
            const uint64_t rowHash = (static_cast<uint64_t>(i) * 1315423911ull) ^
                                     static_cast<uint64_t>(r.body.size() * 2654435761ull);
            MemoScope(rowHash, [&] {
                if (r.isGroupHeader) {
                    Row(Mod().fillMaxWidth()
                            .padding(12.f, 6.f)
                            .background(Tok::color(tk.stickyHeaderBg))
                            .border(Tok::color(Tk::kColorBorderLight), 1.f)
                            .radius(6.f)
                            .alignItems(Align::Center),
                        [&] {
                            Icon({ .size = 13.f, .color = Tk::kColorPrimary, .name = L"clock" });
                            Box(Mod().fixedWidth(6.f));
                            StyledText(r.title, makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary, Mod(),
                                       Align::Start, 1);
                        });
                    return;
                }
                const Color cardBg = r.isUser ? Tok::color(tk.userBubbleBg)
                                              : (r.isDiff ? Tok::color(tk.toolCardBg) : Tok::color(Tk::kColorBgCard));
                const Color cardBorder = r.isDiff ? Tok::color(tk.toolCardBorder) : Tok::color(Tk::kColorBorderLight);
                Column(Mod().fillMaxWidth()
                           .padding(12.f, 10.f)
                           .gapSize(6.f)
                           .background(cardBg)
                           .border(cardBorder, 1.f)
                           .radius(8.f),
                       [&] {
                           Row(Mod().fillMaxWidth().alignItems(Align::Center).justifyContent(Justify::SpaceBetween), [&] {
                               StyledText(r.title, makeFont(Tk::kFontSizeXs, 600),
                                          r.isUser ? Tk::kColorPrimary : Tk::kColorTextSecondary, Mod(), Align::Start, 1);
                               Tag({ .text = r.isDiff ? L"Diff" : (r.isUser ? L"Prompt" : L"Memoized"),
                                     .type = r.isDiff ? 2 : (r.isUser ? 4 : 0),
                                     .size = ControlSize::Sm });
                           });
                           if (r.isDiff) {
                               CodeBlock({ .code = r.body,
                                           .language = L"diff",
                                           .showLineNumbers = true,
                                           .fontSize = 11.5f,
                                           .lineHeight = 17.f,
                                           .padding = 6.f,
                                           .showHeader = false,
                                           .showCopy = false,
                                           .highlightDiffLines = true },
                                         Mod().fillMaxWidth());
                           } else {
                               Text({ .content = r.body, .font = Tk::kFontBase, .color = Tk::kColorTextRegular, .wrap = true },
                                    Mod().fillMaxWidth());
                           }
                       });
            });
        };

        VirtualList(vp, Mod().fillMaxWidth()
                            .fixedHeight(380.f)
                            .padding(10.f)
                            .background(Tok::color(Tk::kColorBgPage))
                            .border(Tok::color(Tk::kColorBorderBase), 1.f)
                            .radius(10.f));
    });
}

// ---------------- 示例 2：原子内联胶囊 + Undo/Redo + 图片粘贴 Composer ----------------

void demoAgentComposer() {
    auto draft = UseState<std::wstring>(
        L"请对照 @src/core/composer.cpp 与 @src/widgets/virtual_list.cpp 执行 /review 并输出性能报告。");
    auto lastRemoved = UseState<std::wstring>(L"无");
    auto pastedInfo = UseState<std::wstring>(L"尚未粘贴图像（可点右侧按钮写入测试图后按 Ctrl+V）");

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Input({ .value = draft.get(),
                .placeholder = L"输入提示词，支持 @引用 /命令 原子胶囊、Ctrl+Z/Y 撤销重做、Ctrl+V 粘贴图片…",
                .multiline = true,
                .minLines = 3,
                .maxLines = 6,
                .onChange = [draft](std::wstring s) { draft.set(std::move(s)); },
                .undoLimit = 100,
                .onPasteImage = [pastedInfo](const ClipboardImage& img) -> bool {
                    pastedInfo.set(L"已捕获剪贴板图像：" + std::to_wstring(img.width) + L"×" +
                                   std::to_wstring(img.height) + L" RGBA (" +
                                   std::to_wstring(img.rgba.size() / 1024u) + L" KB)");
                    return true;
                },
                .chipPrefixes = L"@/",
                .onChipRemove = [lastRemoved](std::wstring_view chip) {
                    lastRemoved.set(std::wstring(chip));
                } },
              Mod().fillMaxWidth());

        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).justifyContent(Justify::SpaceBetween), [&] {
            Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
                Tag({ .text = L"最近整删胶囊: " + lastRemoved.get(), .type = 0 });
                StyledText(pastedInfo.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 1);
            });
            Row(Mod().gapSize(6.f), [&] {
                Button({ .label = L"写入测试图到剪贴板",
                         .size = ControlSize::Sm,
                         .onClick = [pastedInfo] {
                             ClipboardImage img;
                             img.width = 64;
                             img.height = 64;
                             img.rgba.resize(64u * 64u * 4u);
                             for (int y = 0; y < 64; ++y) {
                                 for (int x = 0; x < 64; ++x) {
                                     const size_t o = (static_cast<size_t>(y) * 64u + static_cast<size_t>(x)) * 4u;
                                     img.rgba[o + 0] = static_cast<uint8_t>(x * 4);
                                     img.rgba[o + 1] = static_cast<uint8_t>(y * 4);
                                     img.rgba[o + 2] = 220u;
                                     img.rgba[o + 3] = 255u;
                                 }
                             }
                             if (platform().setClipboardImage(img)) {
                                 pastedInfo.set(L"64×64 测试图像已写入剪贴板，现在在输入框按 Ctrl+V 即可捕获");
                             }
                         } });
                Button({ .label = L"发送系统通知",
                         .size = ControlSize::Sm,
                         .onClick = [] {
                             platform().showSystemNotification(
                                 { L"elcpp Agent 桌面端", L"构建与性能测试已完成，所有 6 项扩展校验通过。", 0 });
                         } });
            });
        });
    });
}

// ---------------- 示例 3：双轴滚动 ScrollBoth + Tabs 溢出下拉与中键关闭 ----------------

void demoScrollBothAndTabs() {
    auto tabItems = UseState<std::vector<TabItem>>([] {
        std::vector<TabItem> list;
        const wchar_t* names[] = {
            L"composer.cpp", L"virtual_list.cpp", L"theme.cpp", L"input_editor.cpp",
            L"layout.cpp", L"tree.cpp", L"runtime.cpp", L"desktop_win.cpp",
            L"tabs.cpp", L"markdown.cpp", L"terminal.cpp", L"code.cpp"
        };
        for (int i = 0; i < 12; ++i) {
            list.push_back(TabItem{ L"tab-" + std::to_wstring(i), names[i], L"file-text", false, true, {} });
        }
        return list;
    }());
    auto activeTab = UseState<std::wstring>(L"tab-0");
    auto selQuote = UseState<std::wstring>(L"在下方 Markdown 中拖选任意文本，将触发 onSelectionChange 返回选区与矩形。");

    Column(Mod().fillMaxWidth().gapSize(14.f), [&] {
        // Tabs 溢出下拉 + 中键关闭
        const auto items = tabItems.get();
        Tabs({ .activeKey = activeTab.get(),
               .items = &items,
               .type = TabType::Card,
               .onChange = [activeTab](std::wstring k) { activeTab.set(std::move(k)); },
               .onRemove = [tabItems, activeTab](std::wstring k) {
                   auto next = tabItems.peek();
                   next.erase(std::remove_if(next.begin(), next.end(),
                                             [&](const TabItem& it) { return it.key == k; }),
                              next.end());
                   if (activeTab.peek() == k && !next.empty()) activeTab.set(next.front().key);
                   tabItems.set(std::move(next));
               },
               .editable = true,
               .middleClickClose = true,
               .overflowMenu = true },
             Mod().fillMaxWidth(),
             [&] {
                 StyledText(L"当前激活标签：" + activeTab.get() + L"（支持滚轮/箭头滚动、右侧 ⌄ 溢出列表直达、鼠标中键快速关闭）",
                            makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 1);
             });

        // 双轴滚动 ScrollBoth
        ScrollBoth(
            ScrollProps{ .showBar = true },
            Mod().fillMaxWidth()
                .fixedHeight(170.f)
                .background(Tok::color(Tk::kColorBgPage))
                .border(Tok::color(Tk::kColorBorderBase), 1.f)
                .radius(8.f),
            [&] {
                Column(Mod().fixedWidth(1280.f).padding(12.f).gapSize(8.f), [&] {
                    for (int r = 0; r < 10; ++r) {
                        Row(Mod().gapSize(8.f), [&] {
                            for (int c = 0; c < 8; ++c) {
                                Box(Mod().size(144.f, 34.f)
                                        .padding(8.f, 6.f)
                                        .background(Tok::color(Tk::kColorBgCard))
                                        .border(Tok::color(Tk::kColorBorderLight), 1.f)
                                        .radius(6.f)
                                        .alignItems(Align::Center),
                                    [&] {
                                        Text({ .content = L"Cell (" + std::to_wstring(r + 1) + L"," +
                                                          std::to_wstring(c + 1) + L")",
                                               .font = Tk::kFontMono,
                                               .color = Tk::kColorTextRegular,
                                               .wrap = false });
                                    });
                            }
                        });
                    }
                });
            });

        // Markdown 划词选区回调演示
        Column(Mod().fillMaxWidth()
                   .padding(12.f)
                   .gapSize(8.f)
                   .background(Tok::color(Tk::kColorBgCard))
                   .border(Tok::color(Tk::kColorBorderLight), 1.f)
                   .radius(8.f),
               [&] {
                   Markdown(
                       { .markdown = L"### Markdown 划词选区回调与 Diff 代码块\n"
                                     L"拖动选中这句话中的任意词组，`onSelectionChange` 会实时上报选区文本与窗口坐标矩形，便于弹出引用/复制工具条。\n\n"
                                     L"```diff\n"
                                     L"@@ -10,2 +10,3 @@\n"
                                     L"- Scroll(ScrollProps{ .axis = Orientation::Vertical })\n"
                                     L"+ ScrollBoth(ScrollProps{ .showBar = true })\n"
                                     L"+ MemoScope(rowHash, [&]{ /* O(1) skip */ });\n"
                                     L"```",
                         .showCodeBlockHeader = false,
                         .onSelectionChange = [selQuote](std::wstring_view text, Rect box) {
                             if (text.empty()) {
                                 selQuote.set(L"选区已清空");
                             } else {
                                 selQuote.set(L"划词捕获：「" + std::wstring(text) + L"」 @ (" +
                                              std::to_wstring(static_cast<int>(box.x)) + L"," +
                                              std::to_wstring(static_cast<int>(box.y)) + L" " +
                                              std::to_wstring(static_cast<int>(box.w)) + L"×" +
                                              std::to_wstring(static_cast<int>(box.h)) + L")");
                             }
                         } },
                       Mod().fillMaxWidth());
                   Tag({ .text = selQuote.get(), .type = 4 });
               });
    });
}

const Example kAgentKitExamples[] = {
    { "变高虚拟列表 + 贴底锚定 + 粘性分组头 + MemoScope",
      "5,000 条异构变高消息流（文本/Diff 卡片/分组头），Fenwick 树 O(log N) 动态前缀和、视口上方锚点补偿与流式贴底锚定。",
      demoVariableChatStream,
      R"cpp(VirtualList({
    .itemCount = rows.size(),
    .variableHeight = true,
    .stickToBottom = true,
    .isSticky = [&](size_t i) { return rows[i].isGroupHeader; },
    .item = [&](size_t i) { MemoScope(hashOf(i), [&] { renderRow(rows[i]); }); }
});)cpp" },
    { "原子内联胶囊 + Undo/Redo + 图片粘贴 Composer",
      "基于 TextShaper 精确排版的 @文件 /命令 原子胶囊（方向键整跳、退格整删）、100 步 Ctrl+Z/Y 撤销栈与 Ctrl+V 图像剪贴板捕获。",
      demoAgentComposer,
      R"cpp(Input({
    .value = draft,
    .multiline = true,
    .undoLimit = 100,
    .onPasteImage = [](const ClipboardImage& img) { attach(img); return true; },
    .chipPrefixes = L"@/",
    .onChipRemove = [](std::wstring_view chip) { logRemoved(chip); }
});)cpp" },
    { "双轴 ScrollBoth + Tabs 溢出菜单/中键关闭 + Markdown 划词与 Diff",
      "双轴滚动（支持 WM_MOUSEHWHEEL 与 Shift+滚轮）、12 标签溢出下拉与中键关闭、Markdown 划词坐标回调及 Diff 语义着底。",
      demoScrollBothAndTabs,
      R"cpp(ScrollBoth(ScrollProps{ .showBar = true }, Mod().fixedHeight(170.f), [&] {
    Column(Mod().fixedWidth(1280.f), [&] { /* 宽表格/画布 */ });
});)cpp" },
};

const ApiRow kAgentKitProps[] = {
    { "VirtualListProps::variableHeight", "bool", "false", "开启变高测量与 Fenwick 树 O(log N) 动态前缀和" },
    { "VirtualListProps::stickToBottom", "bool", "false", "开启贴底锚定，内容增长自动追底，用户上滚暂停" },
    { "VirtualListProps::isSticky", "fn(size_t)->bool", "空", "粘性分组头判定，滚过顶边自动吸顶并平滑顶推" },
    { "ui::MemoScope", "void(uint64_t, Slot)", "—", "依赖哈希与内部 State 版本未变时 O(1) 跳过整棵子树重组与协调" },
    { "ScrollBoth / bothAxes", "bool", "false", "横纵双轴滚动与双滚动条自动避让，配合 WM_MOUSEHWHEEL" },
    { "InputProps::chipPrefixes / undoLimit", "wstring_view / int", "空 / 100", "原子内联胶囊、100 步撤销重做与 onPasteImage 图片粘贴钩子" },
    { "Theme::registerColorToken", "TokenId(...)", "—", "动态注册业务语义 Token，自动参与亮暗瞬切与 JSON 热重载" },
    { "Platform 桌面能力", "methods", "—", "clipboardImage / showSystemNotification / startFileDrag / SingleInstance" },
};

const char* const kAgentKitTokens[] = {
    "agent.bubble.user.bg", "agent.tool.card.bg", "agent.tool.card.border", "agent.list.sticky.bg",
};

}  // namespace

void RegisterAgentKit(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "agent-kit",
        .group = "智能体",
        .title = "智能体扩展套件",
        .desc = "面向高密度 Agent 桌面端的框架扩展总览：变高会话流、MemoScope、原子胶囊输入、双轴滚动、动态主题与桌面集成。",
        .intro = "聚合验证 elcpp 为原生 Agent 桌面端补齐的核心内核与组件能力，全部保持通用正交设计、零 JS 依赖且 100% 向后兼容既有 API。",
        .points = "变高 VirtualList：Fenwick 树 O(log N) 定位、视口上方锚点补偿、贴底锚定与粘性分组头\n"
                  "MemoScope 局部记忆化：按依赖哈希 + State 版本号 O(1) 跳过未变子树重组与节点协调\n"
                  "Input 富交互：Ctrl+Z/Y 撤销重做栈、@ / 原子内联胶囊、Ctrl+V 图片剪贴板捕获\n"
                  "桌面基础设施：双轴滚动 + WM_MOUSEHWHEEL、动态主题 Token、OLE 文件拖出、系统通知与单实例",
        .examples = kAgentKitExamples,
        .exampleCount = std::size(kAgentKitExamples),
        .props = kAgentKitProps,
        .propCount = std::size(kAgentKitProps),
        .tokens = kAgentKitTokens,
        .tokenCount = std::size(kAgentKitTokens),
        .status = "新增",
    });
}

}  // namespace showcase
