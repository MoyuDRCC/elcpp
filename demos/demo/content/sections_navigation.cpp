// 组件规范 · 导航组：锚点导航（AnchorNav）。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace showcase {
namespace {

void demoAnchorNav() {
    auto picked = UseState(0);
    static const AnchorItem kItems[3] = {
        { L"基础配置" },
        { L"运行指标" },
        { L"变更记录" },
    };

    NodeRef anchors[3] = {};
    NodeRef scroll{};

    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start), [&] {
        scroll = Scroll(ScrollProps{}, Mod().fixedHeight(168.f).growWeight(1.f), [&] {
            Column(Mod().gapSize(12.f).padding(4.f, 4.f, 12.f, 4.f), [&] {
                anchors[0] = Column(Mod().gapSize(6.f), [&] {
                    StyledText(L"1. 基础配置", makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                    chip(L"集群地域：cn-east-1 / 可用区 A", Tk::kColorPrimarySubtle);
                    chip(L"副本策略：跨区三副本自动容灾", Tk::kColorBgHover);
                });
                anchors[1] = Column(Mod().gapSize(6.f), [&] {
                    StyledText(L"2. 运行指标", makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                    chip(L"P99 延迟：12.4 ms · 吞吐 48k RPS", Tk::kColorBgHover);
                    chip(L"内存水位：43 MB / 阈值 120 MB", Tk::kColorPrimarySubtle);
                });
                anchors[2] = Column(Mod().gapSize(6.f), [&] {
                    StyledText(L"3. 变更记录", makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                    chip(L"v2.4.0 · 启用无边框窗体外观同步", Tk::kColorBgHover);
                    chip(L"v2.3.1 · 修复滚动容器可控偏移同步", Tk::kColorPrimarySubtle);
                });
                Box(Mod().fixedHeight(64.f));
            });
        });

        Column(Mod().fixedWidth(136.f).gapSize(8.f), [&] {
            AnchorNav({ .scroll = scroll,
                        .items = kItems,
                        .anchors = anchors,
                        .count = 3,
                        .title = L"章节目录",
                        .onPick = [picked](int idx) { picked.set(idx); } });
            StyledText(L"当前选中：" + std::wstring(kItems[picked.get()].label),
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
        });
    });
}

const Example kAnchorExamples[] = {
    { "滚动联动与点击定位", "左侧 Scroll 内容滚动时自动高亮当前章节；点击右侧目录直接跳转到对应锚点顶部。", demoAnchorNav,
      R"cpp(static const AnchorItem kItems[2] = { { L"基础配置" }, { L"运行指标" } };
NodeRef anchors[2] = {};
NodeRef scroll = Scroll(ScrollProps{}, Mod().fixedHeight(168.f).growWeight(1.f), [&] {
    Column(Mod().gapSize(12.f), [&] {
        anchors[0] = Column(Mod(), [&] { Text(L"1. 基础配置"); });
        anchors[1] = Column(Mod(), [&] { Text(L"2. 运行指标"); });
    });
});
// AnchorNav 必须放在 Scroll 之外（作为同级兄弟），天然固定在右侧
AnchorNav({ .scroll = scroll, .items = kItems, .anchors = anchors, .count = 2 });
)cpp" },
};

const ApiRow kAnchorProps[] = {
    { "scroll", "NodeRef", "", "目标滚动容器（Scroll 返回的节点引用）" },
    { "items", "const AnchorItem*", "nullptr", "目录项数组，items[i].label 为显示标题" },
    { "anchors", "const NodeRef*", "nullptr", "与 items 一一对应的锚点节点引用数组（最多 12 个）" },
    { "count", "size_t", "0", "目录项数量，必须与 items / anchors 长度一致" },
    { "title", "wstring_view", "L\"本页目录\"", "顶部小标题，空串则不渲染" },
};

const ApiRow kAnchorEvents[] = {
    { "onPick", "void(int index)", "", "点击目录项并触发定位后回调，可用于同步业务状态" },
};

const char* const kAnchorTokens[] = { "color.primary", "color.text.secondary", "color.text.placeholder",
                                      "font.size.sm", "font.size.xs", "space.sm", "radius.sm" };

// 导航组其他新增示例：Tabs / Dropdown / Breadcrumb

void demoTabs() {
    static const std::vector<TabItem> kTabList = {
        { L"overview", L"概览", L"gauge" },
        { L"metrics", L"监控指标", L"activity" },
        { L"logs", L"实时日志", L"terminal" },
        { L"audit", L"审计（禁用）", L"lock", true },
    };
    auto cur = UseState<std::wstring>(L"overview");
    auto cardCur = UseState<std::wstring>(L"overview");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Tabs({ .activeKey = cur.get(), .items = &kTabList, .type = TabType::Line,
               .onChange = [cur](std::wstring k) { cur.set(std::move(k)); } },
             Mod(), [&] {
                 StyledText(L"当前激活标签：" + cur.get(), makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
             });
        Tabs({ .activeKey = cardCur.get(), .items = &kTabList, .type = TabType::BorderCard,
               .onChange = [cardCur](std::wstring k) { cardCur.set(std::move(k)); } },
             Mod(), [&] {
                 StyledText(L"BorderCard 风格内容区域：" + cardCur.get(), makeFont(Tk::kFontSizeSm),
                            Tk::kColorTextSecondary);
             });
    });
}

// 溢出滚动：10 个标签塞进窄容器，两侧出现平移箭头，切换激活项时自动滚入可视区
void demoTabsOverflow() {
    static const std::vector<TabItem> kMany = {
        { L"n01", L"节点 01" }, { L"n02", L"节点 02" }, { L"n03", L"节点 03" }, { L"n04", L"节点 04" },
        { L"n05", L"节点 05" }, { L"n06", L"节点 06" }, { L"n07", L"节点 07" }, { L"n08", L"节点 08" },
        { L"n09", L"节点 09" }, { L"n10", L"节点 10" },
    };
    auto cur = UseState<std::wstring>(L"n01");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Tabs({ .activeKey = cur.get(), .items = &kMany, .type = TabType::Line,
               .onChange = [cur](std::wstring k) { cur.set(std::move(k)); } },
             Mod().fixedWidth(420.f), [&] {
                 StyledText(L"当前激活：" + cur.get(), makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
             });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"定位到节点 10", .size = ControlSize::Sm, .onClick = [cur] { cur.set(L"n10"); } });
            Button({ .label = L"回到节点 01", .size = ControlSize::Sm, .onClick = [cur] { cur.set(L"n01"); } });
            StyledText(L"标签总宽超出容器：两侧箭头平移，激活项自动滚回可视区", makeFont(Tk::kFontSizeXs),
                       Tk::kColorTextPlaceholder);
        });
    });
}

// 竖排标签条：Left 时标签列在左、内容在右
void demoTabsPosition() {
    static const std::vector<TabItem> kLeft = {
        { L"basic", L"基本信息", L"info" },
        { L"network", L"网络配置", L"link" },
        { L"security", L"安全策略", L"lock" },
    };
    auto cur = UseState<std::wstring>(L"basic");
    Tabs({ .activeKey = cur.get(), .items = &kLeft, .type = TabType::Line,
           .onChange = [cur](std::wstring k) { cur.set(std::move(k)); },
           .tabPosition = TabPosition::Left },
         Mod().fixedWidth(520.f), [&] {
             Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).padding(Tok::number(Tk::kSpaceMd)), [&] {
                 StyledText(L"当前面板：" + cur.get(), makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                 StyledText(L"指示条贴标签列内侧，内容区占满剩余宽度", makeFont(Tk::kFontSizeXs),
                            Tk::kColorTextPlaceholder);
             });
         });
}

// 可编辑标签条：editable 给每个标签加关闭图标，addable 在末尾给 + 号，增删都由调用方改 items
void demoTabsEditable() {
    auto items = UseState<std::vector<TabItem>>(
        { { L"t1", L"标签 1" }, { L"t2", L"标签 2" }, { L"t3", L"标签 3" } });
    auto cur = UseState<std::wstring>(L"t1");
    auto seq = UseState(3);
    const std::vector<TabItem>& list = items.get();
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Tabs({ .activeKey = cur.get(), .items = &list,
               .onChange = [cur](std::wstring k) { cur.set(std::move(k)); },
               .onRemove = [items, cur](std::wstring k) {
                   std::vector<TabItem> next;
                   for (const TabItem& it : items.peek()) {
                       if (it.key != k) next.push_back(it);
                   }
                   if (cur.peek() == k && !next.empty()) cur.set(next.front().key);
                   items.set(std::move(next));
               },
               .editable = true, .addable = true,
               .onAdd = [items, cur, seq] {
                   std::vector<TabItem> next = items.peek();
                   const int n = seq.peek() + 1;
                   seq.set(n);
                   const std::wstring key = L"t" + std::to_wstring(n);
                   next.push_back(TabItem{ key, L"标签 " + std::to_wstring(n) });
                   items.set(std::move(next));
                   cur.set(key);
               } },
             Mod().fixedWidth(460.f), [&] {
                 StyledText(L"当前激活：" + cur.get() + L" · 共 " + std::to_wstring(list.size()) + L" 个标签",
                            makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
             });
    });
}

// 切换拦截：beforeLeave 返回 false 时停在原标签，并记下被拦截次数
void demoTabsBeforeLeave() {
    static const std::vector<TabItem> kSteps = {
        { L"draft", L"草稿" }, { L"review", L"待审核" }, { L"publish", L"已发布" },
    };
    auto cur = UseState<std::wstring>(L"draft");
    auto locked = UseState(true);
    auto blocked = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Switch({ .checked = locked.get(), .onChange = [locked](bool v) { locked.set(v); },
                 .activeText = L"有未保存修改", .inactiveText = L"已保存" });
        Tabs({ .activeKey = cur.get(), .items = &kSteps,
               .onChange = [cur](std::wstring k) { cur.set(std::move(k)); },
               .beforeLeave = [locked, blocked](std::wstring_view) {
                   if (!locked.peek()) return true;
                   blocked.set(blocked.peek() + 1);
                   return false;
               } },
             Mod().fixedWidth(420.f), [&] {
                 StyledText(L"当前步骤：" + cur.get() + L" · 被拦截 " + std::to_wstring(blocked.get()) + L" 次",
                            makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
             });
    });
}

void demoDropdown() {
    static const std::vector<DropdownItem> kMenu = {
        { L"deploy", L"立即部署", L"rocket" },
        { L"clone", L"复制配置", L"copy" },
        { L"pause", L"暂停调度", L"pause", true },
        { L"remove", L"下线节点", L"trash", false, true, true },
    };
    auto picked = UseState<std::wstring>(L"无");
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Dropdown({ .items = &kMenu, .trigger = DropdownTrigger::Click,
                   .onCommand = [picked](std::wstring k) { picked.set(std::move(k)); } },
                 [] { Button({ .label = L"点击展开菜单", .iconName = L"chevron-down", .iconRight = true }); });
        Dropdown({ .items = &kMenu, .trigger = DropdownTrigger::Hover,
                   .onCommand = [picked](std::wstring k) { picked.set(std::move(k)); } },
                 [] { Button({ .label = L"悬停展开", .type = ButtonType::Primary,
                               .iconName = L"chevron-down", .plain = true, .iconRight = true }); });
        StyledText(L"最近命令：" + picked.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

void demoBreadcrumb() {
    static const std::vector<BreadcrumbItem> kItems = {
        { L"首页", L"home" },
        { L"集群管理", L"server" },
        { L"生产环境", L"layers" },
        { L"节点详情" },
    };
    auto lastClick = UseState<std::wstring>(L"-");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Breadcrumb({ .items = &kItems, .separatorIcon = L"chevron-right",
                     .onClick = [lastClick](size_t idx) { lastClick.set(kItems[idx].label); } });
        StyledText(L"点击跳转：" + lastClick.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

const Example kTabsExamples[] = {
    { "线条与卡片选项卡", "支持 Line / Card / BorderCard 三种风格，可配置图标、禁用与可关闭按钮。", demoTabs,
      R"cpp(static const std::vector<TabItem> kTabList = {
    { L"overview", L"概览", L"gauge" },
    { L"metrics", L"监控指标", L"activity" },
    { L"audit", L"禁用", L"lock", true },
};
auto cur = UseState<std::wstring>(L"overview");
Tabs({ .activeKey = cur.get(), .items = &kTabList, .type = TabType::Line,
       .onChange = [cur](std::wstring k) { cur.set(std::move(k)); } },
     Mod(), [&] { Text(L"当前标签：" + cur.get()); });
)cpp" },
    { "溢出滚动与激活项自动可见", "10 个标签挤进 420 宽的容器：两侧出现平移箭头，切换激活项时自动把它滚入可视区。",
      demoTabsOverflow,
      R"cpp(static const std::vector<TabItem> kMany = {
    { L"n01", L"节点 01" }, { L"n02", L"节点 02" }, { L"n03", L"节点 03" },
    { L"n04", L"节点 04" }, { L"n05", L"节点 05" }, { L"n06", L"节点 06" },
    { L"n07", L"节点 07" }, { L"n08", L"节点 08" }, { L"n09", L"节点 09" },
    { L"n10", L"节点 10" },
};
auto cur = UseState<std::wstring>(L"n01");
Tabs({ .activeKey = cur.get(), .items = &kMany, .type = TabType::Line,
       .onChange = [cur](std::wstring k) { cur.set(std::move(k)); } },
     Mod().fixedWidth(420.f),                 // 窄于标签总宽：两侧自动出现箭头
     [&] { Text(L"当前激活：" + cur.get()); });
)cpp" },
    { "Left 竖排标签条", "tabPosition 支持 Top / Bottom 横排与 Left / Right 竖排，竖排时内容区在另一侧并占满剩余宽度。",
      demoTabsPosition,
      R"cpp(static const std::vector<TabItem> kLeft = {
    { L"basic", L"基本信息", L"info" },
    { L"network", L"网络配置", L"link" },
    { L"security", L"安全策略", L"lock" },
};
auto cur = UseState<std::wstring>(L"basic");
Tabs({ .activeKey = cur.get(), .items = &kLeft, .type = TabType::Line,
       .tabPosition = TabPosition::Left,       // 标签竖排在左，内容在右
       .onChange = [cur](std::wstring k) { cur.set(std::move(k)); } },
     Mod().fixedWidth(520.f),
     [&] { Text(L"当前面板：" + cur.get()); });
)cpp" },
    { "可编辑与新增标签", "editable 给每个标签加关闭图标，addable 在末尾加 + 号；标签集合由调用方的 items 决定。",
      demoTabsEditable,
      R"cpp(auto items = UseState<std::vector<TabItem>>({ { L"t1", L"标签 1" }, { L"t2", L"标签 2" } });
auto cur = UseState<std::wstring>(L"t1");
auto seq = UseState(2);                        // 自增序号：删过再新增也不会撞 key
Tabs({ .activeKey = cur.get(), .items = &items.get(),
       .onChange = [cur](std::wstring k) { cur.set(std::move(k)); },
       .onRemove = [items, cur](std::wstring k) { /* 删掉 k，必要时换激活项 */ },
       .editable = true, .addable = true,
       .onAdd = [items, cur, seq] {
           std::vector<TabItem> next = items.peek();
           const int n = seq.peek() + 1; seq.set(n);
           const std::wstring key = L"t" + std::to_wstring(n);
           next.push_back(TabItem{ key, L"新标签 " + std::to_wstring(n) });
           items.set(std::move(next));
           cur.set(key); } },
     Mod().fixedWidth(460.f), [&] { Text(L"当前激活：" + cur.get()); });
)cpp" },
    { "切换前拦截", "beforeLeave 返回 false 时既不切换也不回调 onChange，适合拦下「有未保存修改」的跳转。",
      demoTabsBeforeLeave,
      R"cpp(static const std::vector<TabItem> kSteps = { { L"draft", L"草稿" }, { L"review", L"待审核" } };
auto cur = UseState<std::wstring>(L"draft");
auto locked = UseState(true);                  // 有未保存修改时为真
auto blocked = UseState(0);                    // 被拦截次数
Switch({ .checked = locked.get(), .onChange = [locked](bool v) { locked.set(v); },
         .activeText = L"有未保存修改", .inactiveText = L"已保存" });
Tabs({ .activeKey = cur.get(), .items = &kSteps,
       .onChange = [cur](std::wstring k) { cur.set(std::move(k)); },
       .beforeLeave = [locked, blocked](std::wstring_view) {
           if (!locked.peek()) return true;      // 放行
           blocked.set(blocked.peek() + 1);
           return false;                         // 停在原标签
       } },
     Mod().fixedWidth(420.f), [&] { Text(L"被拦截 " + std::to_wstring(blocked.get()) + L" 次"); });
)cpp" },
};

const ApiRow kTabsProps[] = {
    { "activeKey", "wstring", "", "当前激活 TabItem::key（受控）" },
    { "items", "const std::vector<TabItem>*", "nullptr", "标签项（key / label / iconName / disabled / closable）" },
    { "type", "TabType", "Line", "Line 下划线 / Card 标签卡片 / BorderCard 边框卡片" },
    { "stretch", "bool", "false", "标签均分整行宽度" },
    { "tabPosition", "TabPosition", "Top", "Top / Bottom 横排，Left / Right 竖排且内容在另一侧" },
    { "editable", "bool", "false", "全部标签显示关闭图标（禁用项除外）" },
    { "addable", "bool", "false", "标签条末尾显示 + 按钮" },
};
const ApiRow kTabsEvents[] = {
    { "onChange", "void(std::wstring)", "", "点击非禁用选项卡回传 key" },
    { "onRemove", "void(std::wstring)", "", "点击 closable / editable 的关闭图标回传 key" },
    { "onAdd", "void()", "", "点击 addable 的 + 按钮，由调用方往 items 追加一项" },
    { "beforeLeave", "bool(wstring_view nextKey)", "nullptr", "切换前拦截：返回 false 则不切换、也不回调 onChange" },
};
const char* const kTabsTokens[] = { "color.primary", "color.bg.card", "color.border.base", "color.text.regular" };

const Example kDropdownExamples[] = {
    { "点击与悬停触发", "支持图标、禁用项、分组线(divided)以及危险动作(danger)高亮。", demoDropdown,
      R"cpp(static const std::vector<DropdownItem> kMenu = {
    { L"deploy", L"立即部署", L"rocket" },
    { L"remove", L"下线节点", L"trash", false, true, true },
};
Dropdown({ .items = &kMenu, .trigger = DropdownTrigger::Click,
           .onCommand = [](std::wstring k) { /* 处理命令 */ } },
         [] { Button({ .label = L"操作菜单", .iconName = L"chevron-down", .iconRight = true }); });
)cpp" },
};

const ApiRow kDropdownProps[] = {
    { "items", "const std::vector<DropdownItem>*", "nullptr", "菜单项（key / label / iconName / disabled / divided / danger）" },
    { "trigger", "DropdownTrigger", "Click", "Click 点击切换 / Hover 悬停浮出" },
    { "placement", "Placement", "BelowStart", "相对触发器的定位方向，越界自动翻转" },
    { "hideOnClick", "bool", "true", "点选菜单项后是否自动收起" },
    { "disabled", "bool", "false", "禁用触发" },
};
const ApiRow kDropdownEvents[] = {
    { "onCommand", "void(std::wstring)", "", "点击可用菜单项时回传 item.key" },
};
const char* const kDropdownTokens[] = { "z.dropdown", "radius.lg", "color.bg.card", "color.danger", "color.bg.hover" };

const Example kBreadcrumbExamples[] = {
    { "图标与自定义分隔符", "最后一级加粗为当前页，前序可用层级可点击导航。", demoBreadcrumb,
      R"cpp(Breadcrumb({ .items = &kItems, .separatorIcon = L"chevron-right",
             .onClick = [](size_t idx) { /* 回跳层级 */ } });
)cpp" },
};

const ApiRow kBreadcrumbProps[] = {
    { "items", "const std::vector<BreadcrumbItem>*", "nullptr", "层级项（label / iconName / disabled）" },
    { "separator", "wstring_view", "/", "文本分隔符" },
    { "separatorIcon", "wstring_view", "", "内置矢量分隔图标名（非空时覆盖文本分隔符）" },
};
const ApiRow kBreadcrumbEvents[] = {
    { "onClick", "void(size_t index)", "", "点击非末级且未禁用的路径项时回调" },
};
const char* const kBreadcrumbTokens[] = { "color.primary", "color.text.primary", "color.text.secondary" };

// ---------------- 右键菜单 ----------------

// 右键演示用的目标块：整块都是可右键区域
void cmTarget(std::wstring_view title, std::wstring_view hint) {
    Column(Mod()
               .padding(10.f)
               .radius(Tok::number(Tk::kRadiusMd))
               .background(Tok::color(Tk::kColorBgHover))
               .gapSize(2.f),
           [&] {
               StyledText(title, makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
               StyledText(hint, makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
           });
}

void demoContextMenuBasic() {
    static const std::vector<ContextMenuItem> kMenu = {
        { L"copy", L"复制行" },
        { L"rename", L"重命名" },
        { L"remove", L"删除此节点", {}, {}, false, true, true },
    };
    auto last = UseState<std::wstring>(L"无");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        ContextMenu({ .items = &kMenu, .onCommand = [last](const std::wstring& key) { last.set(key); } },
                    [] { cmTarget(L"edge-gateway-07", L"华东节点 · 运行中 —— 在此块上点右键"); });
        StyledText(L"最近命令：" + last.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

void demoContextMenuShortcut() {
    static const std::vector<ContextMenuItem> kMenu = {
        { L"copy", L"复制", L"copy", L"Ctrl+C" },
        { L"paste", L"粘贴", L"clipboard", L"Ctrl+V" },
        { L"selectAll", L"全选", L"check-square", L"Ctrl+A" },
    };
    auto last = UseState<std::wstring>(L"无");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        ContextMenu({ .items = &kMenu, .onCommand = [last](const std::wstring& key) { last.set(key); } },
                    [] { cmTarget(L"config.yaml", L"最后修改于 22:14 —— 图标与快捷键示例"); });
        StyledText(L"最近命令：" + last.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

void demoContextMenuDisabled() {
    static const std::vector<ContextMenuItem> kMenu = {
        { L"open", L"打开目录", L"folder-open" },
        { L"link", L"复制分享链接", L"link", L"", true },
        { L"archive", L"归档", L"archive", L"", true },
        { L"remove", L"彻底删除", L"trash", L"", false, true, true },
    };
    auto last = UseState<std::wstring>(L"无");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        ContextMenu({ .items = &kMenu, .onCommand = [last](const std::wstring& key) { last.set(key); } },
                    [] { cmTarget(L"report-2026-11.pdf", L"3.2 MB —— 灰项不可点，末项为危险操作"); });
        StyledText(L"最近命令：" + last.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

void demoContextMenuBeforeOpen() {
    static const std::vector<ContextMenuItem> kMenu = {
        { L"copy", L"复制内容" },
        { L"clear", L"清空内容", {}, {}, false, true, true },
    };
    auto editable = UseState(true);
    auto last = UseState<std::wstring>(L"无");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Switch({ .checked = editable.get(), .onChange = [editable](bool v) { editable.set(v); } });
            StyledText(editable.get() ? L"可编辑：右键弹出菜单"
                                      : L"只读：beforeOpen 返回 false，右键不弹",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        ContextMenu({ .items = &kMenu,
                      .onCommand = [last](const std::wstring& key) { last.set(key); },
                      .beforeOpen = [editable] { return editable.peek(); } },
                    [] { cmTarget(L"备注：上线窗口 22:00 - 23:00", L"切换开关后在此块上点右键"); });
        StyledText(L"最近命令：" + last.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

const Example kContextMenuExamples[] = {
    { "基础用法", "包住任意内容即可获得右键菜单，弹出位置跟随指针，删除类动作加分隔线与危险色。",
      demoContextMenuBasic,
      R"cpp(static const std::vector<ContextMenuItem> kMenu = {
    { L"copy", L"复制行" },
    { L"rename", L"重命名" },
    { L"remove", L"删除此节点", {}, {}, false, true, true },   // divided + danger
};
auto last = UseState<std::wstring>(L"无");
ContextMenu({ .items = &kMenu,
              .onCommand = [last](const std::wstring& key) { last.set(key); } },
            [] { RowCard(); });   // 任意内容都会成为右键区域
)cpp" },
    { "图标与快捷键", "iconName 走内置矢量图标表，shortcut 只作展示（快捷键由业务自行注册）。",
      demoContextMenuShortcut,
      R"cpp(static const std::vector<ContextMenuItem> kMenu = {
    { L"copy", L"复制", L"copy", L"Ctrl+C" },
    { L"paste", L"粘贴", L"clipboard", L"Ctrl+V" },
    { L"selectAll", L"全选", L"check-square", L"Ctrl+A" },
};
ContextMenu({ .items = &kMenu, .onCommand = OnCommand },
            [] { EditorSurface(); });
)cpp" },
    { "禁用与危险项", "disabled 项保留占位但吃掉点击且不吃键盘回车，danger 项悬停用 danger.subtle 底色。",
      demoContextMenuDisabled,
      R"cpp(static const std::vector<ContextMenuItem> kMenu = {
    { L"open", L"打开目录", L"folder-open" },
    { L"link", L"复制分享链接", L"link", L"", true },          // disabled
    { L"remove", L"彻底删除", L"trash", L"", false, true, true },
};
ContextMenu({ .items = &kMenu, .onCommand = OnCommand }, [] { RowCard(); });
)cpp" },
    { "beforeOpen 拦截", "beforeOpen 返回 false 时本次右键不弹菜单，适合只读行或权限不足的条目。",
      demoContextMenuBeforeOpen,
      R"cpp(auto editable = UseState(true);
Switch({ .checked = editable.get(), .onChange = [editable](bool v) { editable.set(v); } });
ContextMenu({ .items = &kMenu,
              .onCommand = OnCommand,
              .beforeOpen = [editable] { return editable.peek(); } },
            [] { RowCard(); });
)cpp" },
};

const ApiRow kContextMenuProps[] = {
    { "items", "const std::vector<ContextMenuItem>*", "nullptr",
      "菜单项（key / label / iconName / shortcut / disabled / divided / danger）" },
    { "disabled", "bool", "false", "整体禁用右键触发" },
    { "beforeOpen", "std::function<bool()>", "nullptr", "弹菜单前拦截：返回 false 则本次右键不弹" },
};

const ApiRow kContextMenuEvents[] = {
    { "onCommand", "void(const std::wstring& key)", "", "点击可用项（或键盘 Enter）时回传 item.key" },
};

const char* const kContextMenuTokens[] = { "z.dropdown", "radius.lg",       "color.bg.card",
                                           "color.bg.hover", "color.danger.subtle", "color.text.placeholder",
                                           "font.size.xs" };

}  // namespace

void RegisterNavigation(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "tabs", .group = "导航", .title = "标签页",
        .desc = "分隔同级内容视图的选项卡容器，支持下划线、卡片与边框卡片风格。",
        .intro = "支持多样式标签栏与关联内容区组合，支持图标前缀、可关闭页签与禁用态控制。",
        .points = "三种风格：Line / Card / BorderCard 覆盖从页面级到面板级切换\n"
                  "闭环受控：activeKey 由调用方持有，切换与关闭分别由 onChange / onRemove 驱动\n"
                  "溢出滚动：容器窄于标签总宽时两侧出现平移箭头，切换激活项自动滚入可视区\n"
                  "增删与拦截：editable / addable 把增删入口交给调用方，beforeLeave 返回 false 可作废本次切换",
        .examples = kTabsExamples, .exampleCount = std::size(kTabsExamples),
        .props = kTabsProps, .propCount = std::size(kTabsProps),
        .events = kTabsEvents, .eventCount = std::size(kTabsEvents),
        .tokens = kTabsTokens, .tokenCount = std::size(kTabsTokens), .status = "新增",
    });

    out->push_back(DocSection{
        .id = "dropdown", .group = "导航", .title = "下拉菜单",
        .desc = "挂载于任意触发器之上的浮动命令列表，区分于选值的 Select。",
        .intro = "承接页面/表格行级上下文操作菜单，支持 Click 与 Hover 两种展开方式、键盘导航与危险项警示。",
        .points = "悬停宽限：Hover 模式下指针移入浮层面板不会闪烁收起\n"
                  "分组与警示：item.divided 画细分割线，item.danger 标红操作",
        .examples = kDropdownExamples, .exampleCount = std::size(kDropdownExamples),
        .props = kDropdownProps, .propCount = std::size(kDropdownProps),
        .events = kDropdownEvents, .eventCount = std::size(kDropdownEvents),
        .tokens = kDropdownTokens, .tokenCount = std::size(kDropdownTokens), .status = "新增",
    });

    out->push_back(DocSection{
        .id = "breadcrumb", .group = "导航", .title = "面包屑",
        .desc = "展示当前页面在系统层级结构中的路径，支持快速返跳上级。",
        .intro = "位于工作区顶部指示层级路线，最后一项表示当前停留节点。",
        .points = "语义分隔：支持文本 / 或 chevron-right 矢量分隔图标\n禁用保护：disabled 层级不响应点击",
        .examples = kBreadcrumbExamples, .exampleCount = std::size(kBreadcrumbExamples),
        .props = kBreadcrumbProps, .propCount = std::size(kBreadcrumbProps),
        .events = kBreadcrumbEvents, .eventCount = std::size(kBreadcrumbEvents),
        .tokens = kBreadcrumbTokens, .tokenCount = std::size(kBreadcrumbTokens), .status = "新增",
    });

    out->push_back(DocSection{
        .id = "anchor",
        .group = "导航",
        .title = "锚点导航",
        .desc = "页内目录与滚动锚点联动组件，自动高亮当前章节并支持点击跳转。",
        .intro =
            "直接绑定文档流容器节点（NodeRef）作为滚动锚点，从布局树实时测算坐标，无需手算偏移量。",
        .points =
            "顺序对应：anchors 与 items 按文档从上到下顺序一致\n"
            "同级发射：置于目标 Scroll 容器外侧并列，天然固定悬浮\n"
            "上限说明：单组最多自动跟踪 12 个锚点章节",
        .examples = kAnchorExamples,
        .exampleCount = std::size(kAnchorExamples),
        .props = kAnchorProps,
        .propCount = std::size(kAnchorProps),
        .events = kAnchorEvents,
        .eventCount = std::size(kAnchorEvents),
        .tokens = kAnchorTokens,
        .tokenCount = std::size(kAnchorTokens),
        .status = "稳定",
    });

    out->push_back(DocSection{
        .id = "context-menu",
        .group = "导航",
        .title = "右键菜单",
        .desc = "在任意区域上按指针位置弹出的命令菜单，等价 el-dropdown 的 contextmenu 触发方式。",
        .intro =
            "把需要响应右键的内容包进 ContextMenu 即可，无需额外的触发按钮；面板越界时自动向左 / 向上翻到指针另一侧。",
        .points =
            "指针定位：Placement::AtPoint 让面板左上角落在右键坐标\n"
            "业务拦截：beforeOpen 返回 false 时本次右键不弹菜单（只读行）\n"
            "项态表达：divided 画分组线，danger 标红危险动作，disabled 项不吃点击\n"
            "键盘可用：↑↓ 在可用项间移动，Enter 触发，Esc 收起",
        .examples = kContextMenuExamples,
        .exampleCount = std::size(kContextMenuExamples),
        .props = kContextMenuProps,
        .propCount = std::size(kContextMenuProps),
        .events = kContextMenuEvents,
        .eventCount = std::size(kContextMenuEvents),
        .tokens = kContextMenuTokens,
        .tokenCount = std::size(kContextMenuTokens),
        .status = "新增",
    });
}

}  // namespace showcase
