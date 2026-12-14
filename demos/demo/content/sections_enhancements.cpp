// 组件规范 · 增强组：基础 / 表单 / 导航 / 表格四组新增能力的集中展示。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <cstddef>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace showcase {
namespace {

// ---------------- 基础增强 ----------------

// 阴影模式轮换的文案：下标与 ShadowMode 的枚举顺序一致
static const wchar_t* const kShadowNames[] = { L"Always：常驻阴影", L"Hover：悬停显现", L"Never：无阴影" };

// 卡片自定义头部：图标 + 标题 + 状态徽标 + 右侧操作（整块替代 title / extra）
void basicCardHeader() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Icon({ .size = Tok::number(Tk::kIconMd), .color = Tk::kColorPrimary, .name = L"layers" });
        StyledText(L"边缘网关", makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
        Tag({ .text = L"运行中", .type = 1, .size = ControlSize::Sm });
        Box(Mod().growWeight(1.f));
        Button({ .label = L"详情", .type = ButtonType::Text, .size = ControlSize::Sm, .iconName = L"external-link" });
    });
}

// 空状态的自定义占位图：替代默认的图标徽章，尺寸由 imageSize 决定
void basicEmptyImage() {
    Row(Mod()
            .fixedWidth(56.f)
            .fixedHeight(56.f)
            .radius(Tok::number(Tk::kRadiusMd))
            .background(Tok::color(Tk::kColorPrimarySubtle))
            .alignItems(Align::Center)
            .justifyContent(Justify::Center),
        [&] { Icon({ .size = Tok::number(Tk::kIconLg), .color = Tk::kColorPrimary, .name = L"inbox" }); });
}

// 角标的自定义内容：底色、药丸圆角与描边由 Badge 提供，这里只管内容
void basicBadgeMark() {
    FontSpec font = makeFont(Tk::kFontSizeXs, 600);
    Text(TextProps{ .content = L"NEW", .color = Tk::kColorTextOnPrimary, .maxLines = 1, .fontSpec = &font });
}

void demoBasicEnhancements() {
    auto tagHits = UseState(0);
    auto shadow = UseState(0);
    const int mode = shadow.get();
    const int hits = tagHits.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        // 按钮：虚线描边、链接形态与按钮组
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"虚线按钮", .dashed = true });
            Button({ .label = L"虚线朴素主要", .type = ButtonType::Primary, .plain = true, .dashed = true });
            Button({ .label = L"链接按钮", .type = ButtonType::Primary, .link = true });
            Button({ .label = L"链接危险", .type = ButtonType::Danger, .link = true });
            ButtonGroup({ .content = [&] {
                Button({ .label = L"左", .size = ControlSize::Sm });
                Button({ .label = L"中", .size = ControlSize::Sm });
                Button({ .label = L"右", .size = ControlSize::Sm });
            } });
            ButtonGroup({ .direction = Orientation::Vertical, .content = [&] {
                Button({ .label = L"上", .size = ControlSize::Sm, .iconName = L"chevron-up" });
                Button({ .label = L"下", .size = ControlSize::Sm, .iconName = L"chevron-down", .iconRight = true });
            } });
        });

        // 标签：三档尺寸、无边框、前置图标、自定义主色与整块可点
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Tag({ .text = L"小号", .size = ControlSize::Sm });
            Tag({ .text = L"默认" });
            Tag({ .text = L"大号", .size = ControlSize::Lg });
            Tag({ .text = L"无边框", .type = 4, .bordered = false });
            Tag({ .text = L"带图标", .type = 1, .iconName = L"check" });
            Tag({ .text = L"自定义色", .color = Tok::color(Tk::kColorWarning) });
            Tag({ .text = L"点我 +1", .type = 4, .hit = true,
                  .onClick = [tagHits] { tagHits.set(tagHits.peek() + 1); } });
            StyledText(L"onClick 触发 " + std::to_wstring(hits) + L" 次", makeFont(Tk::kFontSizeXs),
                       Tk::kColorTextSecondary);
        });

        // 角标：0 值常显、偏移、自定义内容与圆点
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center).wrapItems(true), [&] {
            Badge({ .count = 0,
                    .child = [] { Button({ .label = L"未读 0", .size = ControlSize::Sm }); },
                    .showZero = true });
            Badge({ .count = 128, .max = 99, .child = [] { Button({ .label = L"告警", .size = ControlSize::Sm }); },
                    .type = 1, .offset = Point{ 8.f, -6.f } });
            Badge({ .child = [] { Button({ .label = L"发布", .size = ControlSize::Sm }); }, .type = 2,
                    .content = basicBadgeMark });
            Badge({ .dot = true,
                    .child = [] {
                        Icon({ .size = Tok::number(Tk::kIconLg), .color = Tk::kColorTextSecondary,
                               .name = L"settings" });
                    },
                    .type = 4, .offset = Point{ 4.f, -2.f } });
        });

        // 卡片：自定义头部 + 阴影时机 + 底部操作区
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start).wrapItems(true), [&] {
            Card({ .footer = [] {
                      Button({ .label = L"确定", .type = ButtonType::Primary, .size = ControlSize::Sm });
                  },
                   .header = basicCardHeader,
                   .shadowMode = mode == 0   ? ShadowMode::Always
                                 : mode == 1 ? ShadowMode::Hover
                                             : ShadowMode::Never },
                 Mod().fixedWidth(320.f), [&] {
                     StyledText(L"header 整块替换 title + extra，footer 为空时不占位。", makeFont(Tk::kFontSizeSm),
                                Tk::kColorTextSecondary, Mod(), Align::Start, 2);
                 });
            Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                Button({ .label = L"切换 shadowMode", .size = ControlSize::Sm,
                         .onClick = [shadow] { shadow.set((shadow.peek() + 1) % 3); }, .iconName = L"refresh" });
                StyledText(kShadowNames[mode], makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            });
        });

        // 间距：spacer 换成自定义分隔，fill 让子项等分主轴
        Space(SpaceProps{ .size = Tk::kSpaceSm,
                          .fill = true,
                          .spacer = [] {
                              Box(Mod()
                                      .fixedWidth(Tok::number(Tk::kBorderWidth))
                                      .fixedHeight(20.f)
                                      .background(Tok::color(Tk::kColorBorderBase)));
                          } },
              Mod().fixedWidth(360.f),
              { [] { chip(L"采集", Tk::kColorPrimarySubtle); },
                [] { chip(L"聚合", Tk::kColorBgHover); },
                [] { chip(L"落库", Tk::kColorPrimarySubtle); } });

        // 分割线：实线 / 虚线 / 点线，横竖通用
        Divider({ .text = L"实线 Solid", .borderStyle = BorderStyle::Solid });
        Divider({ .text = L"虚线 Dashed", .borderStyle = BorderStyle::Dashed });
        Divider({ .text = L"点线 Dotted", .contentPosition = DividerPosition::Right,
                  .borderStyle = BorderStyle::Dotted });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
            StyledText(L"竖排同样支持线型", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            Divider({ .orientation = Orientation::Vertical, .borderStyle = BorderStyle::Dotted },
                    Mod().fixedHeight(16.f));
            StyledText(L"右侧说明", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
        });

        // 空状态：image 插槽替代默认图标徽章
        Empty({ .description = L"image 插槽替代默认图标徽章", .image = basicEmptyImage },
              Mod().border(Tok::color(Tk::kColorBorderLight), 1.f).radius(Tok::number(Tk::kRadiusMd)),
              [] { Button({ .label = L"新建部署", .type = ButtonType::Primary, .size = ControlSize::Sm }); });

        // 文本：可拖选复制 + 多行截断；没开 selectable 的文本可以 Alt + 拖选
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            StyledText(L"selectable = true，maxLines = 2", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
            Text(TextProps{ .content = L"这段文字可以拖选并按 Ctrl+C 复制；超出两行后按 maxLines 截断，"
                                       L"省略号只在单行（maxLines = 1）时补。",
                            .color = Tk::kColorTextRegular,
                            .maxLines = 2,
                            .selectable = true },
                 Mod().fixedWidth(420.f));
            StyledText(L"这段没有 selectable：按住 Alt 拖选也能选中，Ctrl+C 复制（05 §10）",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
        });
    });
}

// ---------------- Scope 边界 Compose 局部重绘观测卡 ----------------

void demoScopePartialRedraw() {
    auto localCount = UseState<int>(0);
    auto localText = UseState<std::wstring>(L"局部打字验证 D2D Present1 局部提交");

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        // 用 Scope 隔离局部状态读取：点击按钮或打字仅重跑本作用域，布局不变时自动走 D2D Present1 局部脏区提交
        Scope([&] {
            const int cnt = localCount.get();
            const FrameWorkStats st = currentFrameWorkStats();
            Column(Mod().fillMaxWidth().gapSize(8.f).padding(12.f).radius(6.f)
                       .background(Tok::color(Tk::kColorBgCard))
                       .border(Tok::color(Tk::kColorBorderBase), 1.f),
                   [&] {
                       Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
                           Button({ .label = L"局部计数 +1 (" + std::to_wstring(cnt) + L")",
                                    .type = ButtonType::Primary,
                                    .size = ControlSize::Sm,
                                    .onClick = [localCount]() mutable { localCount.set(localCount.peek() + 1); } },
                                  Mod().fixedWidth(148.f));
                           Input({ .value = localText.get(),
                                   .placeholder = L"输入文字观察局部重绘计数",
                                   .onChange = [localText](std::wstring v) mutable { localText.set(std::move(v)); } },
                                 Mod().fixedWidth(260.f));
                           Box(Mod().growWeight(1.f));
                           Tag({ .text = L"partial=" + std::to_wstring(st.partialPaintFrames) +
                                         L" · full=" + std::to_wstring(st.fullPaintFrames) +
                                         L" · memoSkips=" + std::to_wstring(st.memoSkips),
                                 .type = 1,
                                 .size = ControlSize::Sm },
                               Mod().fixedWidth(256.f));
                       });
                       StyledText(L"点击上方按钮或连续输入时，仅 Scope 内节点标局部脏区，partialPaintFrames 递增而 fullPaintFrames 保持平稳。",
                                  makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                   });
        });
    });
}

const Example kBasicEnhancementExamples[] = {
    { "形态与状态一览",
      "同一屏内并排展示本批新增的按钮形态、标签、角标、卡片头部、间距、分割线、空状态与可选文本。",
      demoBasicEnhancements,
      R"cpp(Button({ .label = L"虚线按钮", .dashed = true });
Button({ .label = L"链接按钮", .type = ButtonType::Primary, .link = true });
ButtonGroup({ .content = [&] {
    Button({ .label = L"左", .size = ControlSize::Sm });
    Button({ .label = L"右", .size = ControlSize::Sm });
} });
auto hits = UseState(0);
Tag({ .text = L"点我 +1", .hit = true,
      .onClick = [hits] { hits.set(hits.peek() + 1); } });
Badge({ .count = 0,
        .child = [] { Button({ .label = L"未读", .size = ControlSize::Sm }); },
        .showZero = true });
Card({ .header = BuildHeader, .shadowMode = ShadowMode::Hover }, Mod(), [&] { Text(L"内容"); });
Space(SpaceProps{ .fill = true, .spacer = [] { Divider({ .orientation = Orientation::Vertical }); } },
      Mod(), { [] { Text(L"A"); }, [] { Text(L"B"); } });
Divider({ .text = L"点线", .borderStyle = BorderStyle::Dotted });
Empty({ .image = MyEmptyImage }, Mod(), [] { Button({ .label = L"新建" }); });
Text(TextProps{ .content = L"可复制文本", .maxLines = 2, .selectable = true });
)cpp" },
    { "Scope 边界 Compose 局部重绘观测卡",
      "依托 Scope/MemoScope 跳过边界：在布局未变更的局部状态更新中自动标脏受影响节点，D2D 直接走 Present1 多脏区提交。",
      demoScopePartialRedraw,
      R"cpp(Scope([&] {
    const int n = counter.get();
    const FrameWorkStats st = currentFrameWorkStats();
    Button({ .label = L"+1 (" + std::to_wstring(n) + L")",
             .onClick = [counter] { counter.set(counter.peek() + 1); } });
});
)cpp" },
};

const ApiRow kBasicEnhancementProps[] = {
    { "Button.dashed", "bool", "false", "虚线描边：默认与朴素按钮生效" },
    { "Button.link", "bool", "false", "链接形态：无底无边，悬停主色并加下划线" },
    { "ButtonGroup.direction", "Orientation", "Horizontal", "组内排布方向；相邻按钮间距 0、接缝合并" },
    { "Tag.size", "ControlSize", "Md", "高度按 tag.height 的 0.8 / 1 / 1.2 倍缩放" },
    { "Tag.bordered", "bool", "true", "1px 描边" },
    { "Tag.iconName", "wstring_view", "", "前置内置图标名" },
    { "Tag.hit", "bool", "false", "无关闭按钮时也参与命中，配合 onClick 整块可点" },
    { "Tag.color", "Color", "透明", "alpha > 0 时作主色，替代 type 推出的配色" },
    { "Badge.showZero", "bool", "false", "计数为 0 时仍显示 0" },
    { "Badge.offset", "Point", "{0, 0}", "角标平移：正 x 向右、正 y 向下，不参与布局" },
    { "Card.shadowMode", "ShadowMode", "Always", "Always 常驻 / Hover 悬停显现 / Never 无" },
    { "Space.fill", "bool", "false", "主轴吃满容器，子项按 fillRatio 等分（多子项重载生效）" },
    { "Space.fillRatio", "float", "1", "fill 时每个子项的主轴权重" },
    { "Divider.borderStyle", "BorderStyle", "Solid", "Solid / Dashed / Dotted，横竖通用" },
    { "Empty.imageSize", "float", "52", "占位区边长，下限 28；image 为空时才用" },
    { "Text.selectable", "bool", "false", "可拖选，并支持 Ctrl+C 复制" },
    { "Text.maxLines", "int", "0", "0 不限；>1 时截断到该行数" },
};

const ApiRow kBasicEnhancementEvents[] = {
    { "Button.onClick", "void()", "", "点击或 Enter / Space 触发" },
    { "Tag.onClick", "void()", "", "整块可点；closable 时关闭命中区优先" },
};

const ApiRow kBasicEnhancementSlots[] = {
    { "ButtonGroup.content", "Slot", "", "组内按钮：接缝与圆角由组统一处理" },
    { "Card.header", "Slot", "", "自定义头部，整块替代 title + extra" },
    { "Card.footer", "Slot", "", "底部操作区：上方 1px 分隔线、内容靠右；为空不占位" },
    { "Badge.content", "Slot", "", "自定义角标内容，非空时替代数字" },
    { "Space.spacer", "Slot", "", "相邻子项之间的自定义分隔（多子项重载生效）" },
    { "Empty.image", "Slot", "", "自定义占位图，替代默认图标徽章" },
};

const char* const kBasicEnhancementTokens[] = {
    "color.primary",   "color.primary.subtle",  "color.bg.hover",      "color.border.base",
    "color.border.light", "color.text.primary", "color.text.secondary", "color.text.placeholder",
    "color.text.onPrimary", "color.warning",    "space.xs",            "space.sm",
    "space.md",        "radius.sm",             "radius.md",           "border.width",
    "font.base",       "font.size.xs",          "font.size.sm",        "icon.md",
};

// ---------------- 导航增强 ----------------

// 页签数据：labelSlot 让「灰度」带上状态徽标，label 仍参与宽度测算
static const std::vector<TabItem> kPipelineTabs = [] {
    std::vector<TabItem> tabs = {
        { L"build", L"构建" },   { L"stage", L"灰度" },    { L"verify", L"验证" },
        { L"release", L"全量发布" }, { L"rollback", L"回滚预案" }, { L"audit", L"审计" },
        { L"setting", L"流水线设置" },
    };
    tabs[1].labelSlot = [] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            StyledText(L"灰度", makeFont(Tk::kFontSizeSm), Tk::kColorTextPrimary);
            Tag({ .text = L"3", .type = 2, .size = ControlSize::Sm });
        });
    };
    return tabs;
}();

// onReady 交付的命令式句柄：切到别的页面后调用是空转，不会悬垂
static TabsProps::Api gPipelineTabsApi;

// 分页各段的编排：顺序即渲染顺序
static const std::vector<PaginationPart> kPagerLayout = {
    PaginationPart::Total, PaginationPart::Prev, PaginationPart::Pager,
    PaginationPart::Next,  PaginationPart::Jumper,
};

// 节点菜单：两个二级子菜单，最后一个危险项
static const std::vector<DropdownItem> kNodeMenu = {
    { L"open", L"打开控制台", L"external-link" },
    { L"restart", L"重启节点", L"rotate-cw", false, false, false, false,
      {
          { L"soft", L"平滑重启" },
          { L"force", L"强制重启", {}, false, false, true },
      } },
    { L"scale", L"扩缩容", L"layers", false, false, false, false,
      {
          { L"up", L"扩容 1 台" },
          { L"down", L"缩容 1 台", {}, true },
      } },
    { L"remove", L"下线节点", L"trash", false, true, true },
};

// 行右键菜单：移动分组带二级子菜单
static const std::vector<ContextMenuItem> kRowMenu = {
    { L"copy", L"复制行", L"copy", L"Ctrl+C" },
    { L"move", L"移动到", L"folder", L"", false, false, false,
      {
          { L"region-a", L"华东集群" },
          { L"region-b", L"华北集群" },
          { L"archive", L"归档区", L"archive", L"", true },
      } },
    { L"delete", L"删除节点", L"trash", L"", false, true, true },
};

static const AnchorItem kReleaseAnchors[3] = { { L"接入" }, { L"灰度" }, { L"全量" } };

static const std::vector<SegmentedOption> kViewOptions = {
    { L"list", L"列表", L"list" },
    { L"board", L"看板", L"layout-dashboard" },
    { L"chart", L"图表", L"activity" },
};

// 锚点目标块：整块作为 AnchorNav 的锚点引用
void navReleaseBlocks(NodeRef* targets) {
    static const wchar_t* const kTitles[] = { L"1. 接入配置", L"2. 灰度策略", L"3. 全量发布" };
    static const wchar_t* const kHints[] = { L"域名、证书与回流地址", L"3 台节点 · 观察 30 分钟",
                                             L"分批 20% → 50% → 100%" };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        for (int i = 0; i < 3; ++i) {
            targets[i] = Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                StyledText(kTitles[i], makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                chip(kHints[i], Tk::kColorBgHover);
            });
        }
    });
}

// 右键演示的目标块：整块都是可右键区域
void navRowTarget(std::wstring_view title, std::wstring_view hint) {
    Column(Mod()
               .padding(Tok::number(Tk::kSpaceSm))
               .radius(Tok::number(Tk::kRadiusMd))
               .background(Tok::color(Tk::kColorBgHover))
               .gapSize(2.f),
           [&] {
               StyledText(title, makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
               StyledText(hint, makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
           });
}

void demoNavEnhancements() {
    auto tabs = UseState<std::vector<TabItem>>(kPipelineTabs);
    auto active = UseState<std::wstring>(L"build");
    auto clicked = UseState<std::wstring>(L"无");
    auto seq = UseState(0);
    auto page = UseState(6);
    auto menuOpen = UseState(false);
    auto command = UseState<std::wstring>(L"无");
    auto rowCommand = UseState<std::wstring>(L"无");
    auto view = UseState<std::wstring>(L"list");
    const std::vector<TabItem>& tabList = tabs.get();
    const bool& openValue = menuOpen.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        // 页签：自定义标签、自定义 + 按钮、每次点击都回调、onReady 句柄
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Tabs({ .activeKey = active.get(),
                   .items = &tabList,
                   .onChange = [active](std::wstring key) { active.set(std::move(key)); },
                   .addable = true,
                   .onAdd = [tabs, active, seq] {
                       std::vector<TabItem> next = tabs.peek();
                       const int n = seq.peek() + 1;
                       seq.set(n);
                       const std::wstring key = L"extra" + std::to_wstring(n);
                       next.push_back(TabItem{ key, L"新标签 " + std::to_wstring(n) });
                       tabs.set(std::move(next));
                       active.set(key);
                   },
                   .onTabClick = [clicked](std::wstring key) { clicked.set(std::move(key)); },
                   .addIcon = [] {
                       Icon({ .size = Tok::number(Tk::kIconSm), .color = Tk::kColorPrimary, .name = L"plus" });
                   },
                   .onReady = [](const TabsProps::Api& api) { gPipelineTabsApi = api; } },
                 Mod().fixedWidth(420.f), [&] {
                     StyledText(L"当前面板：" + active.get(), makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
                 });
            Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
                Button({ .label = L"scrollToActiveTab", .size = ControlSize::Sm,
                         .onClick = [] {
                             if (gPipelineTabsApi.scrollToActiveTab) gPipelineTabsApi.scrollToActiveTab();
                         },
                         .iconName = L"chevron-right", .iconRight = true });
                StyledText(L"onTabClick 最近：" + clicked.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            });
        });

        // 分页：pagerCount / background / small / layout
        Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
            Pagination({ .page = page.get(),
                         .pageCount = 46,
                         .total = 918,
                         .onChange = [page](int next) { page.set(next); },
                         .jumper = true,
                         .pagerCount = 9,
                         .background = true,
                         .layout = &kPagerLayout });
            Pagination({ .page = page.get(),
                         .pageCount = 46,
                         .total = 918,
                         .showTotal = false,
                         .onChange = [page](int next) { page.set(next); },
                         .background = true,
                         .small = true });
        });

        // 下拉菜单：二级子菜单、splitButton、受控开合
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Dropdown({ .items = &kNodeMenu,
                       .onCommand = [command](std::wstring key) { command.set(std::move(key)); },
                       .splitButton = true,
                       .onClick = [command] { command.set(L"主区点击（未开菜单）"); },
                       .open = &openValue,
                       .onVisibleChange = [menuOpen](bool on) { menuOpen.set(on); } },
                     [] {
                         Button({ .label = L"节点操作", .type = ButtonType::Primary, .plain = true });
                     });
            Button({ .label = openValue ? L"收起（受控）" : L"展开（受控）", .size = ControlSize::Sm,
                     .onClick = [menuOpen] { menuOpen.set(!menuOpen.peek()); } });
            StyledText(L"最近命令：" + command.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        // 右键菜单：二级子菜单沿用同一套层级
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            ContextMenu({ .items = &kRowMenu,
                          .onCommand = [rowCommand](const std::wstring& key) { rowCommand.set(key); } },
                        [] { navRowTarget(L"edge-shanghai-01", L"在此块上点右键，走「移动到」的二级菜单"); });
            StyledText(L"最近命令：" + rowCommand.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        // 锚点：Dot 标记 + 横竖两种排布
        NodeRef scroll{};
        NodeRef targets[3] = {};
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start), [&] {
            scroll = Scroll(ScrollProps{}, Mod().fixedHeight(180.f).growWeight(1.f), [&] {
                Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).padding(2.f), [&] {
                    navReleaseBlocks(targets);
                    Box(Mod().fixedHeight(48.f));  // 末尾留白，末章节也能滚到顶部
                });
            });
            AnchorNav({ .scroll = scroll,
                        .items = kReleaseAnchors,
                        .anchors = targets,
                        .count = 3,
                        .title = L"发布环节",
                        .marker = AnchorMarker::Dot },
                      Mod().fixedWidth(120.f));
        });
        AnchorNav({ .scroll = scroll,
                    .items = kReleaseAnchors,
                    .anchors = targets,
                    .count = 3,
                    .marker = AnchorMarker::Dot,
                    .direction = Orientation::Horizontal });

        // 分段控制器：竖排铺满轨道宽
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start), [&] {
            Segmented({ .value = view.get(),
                        .options = &kViewOptions,
                        .onChange = [view](std::wstring next) { view.set(std::move(next)); },
                        .direction = Orientation::Vertical },
                      Mod().fixedWidth(120.f));
            StyledText(L"当前视图：" + view.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

const Example kNavEnhancementExamples[] = {
    { "导航件的交互细节",
      "页签自定义标签与命令式滚动、分页编排、下拉与右键的二级菜单、锚点标记与竖排分段。",
      demoNavEnhancements,
      R"cpp(Tabs({ .activeKey = cur.get(), .items = &tabList,
       .onChange = [cur](std::wstring k) { cur.set(std::move(k)); },
       .addable = true,
       .onAdd = [tabs] { /* 追加一项 */ },
       .onTabClick = [clicked](std::wstring k) { clicked.set(std::move(k)); },
       .addIcon = [] { Icon({ .name = L"plus" }); },
       .onReady = [](const TabsProps::Api& api) { gApi = api; } },
     Mod().fixedWidth(420.f), [&] { Text(L"内容"); });
Button({ .label = L"滚动到激活标签",
         .onClick = [] { if (gApi.scrollToActiveTab) gApi.scrollToActiveTab(); } });
Pagination({ .page = 6, .pageCount = 46, .jumper = true,
             .pagerCount = 9, .background = true, .layout = &kLayout });
Dropdown({ .items = &kMenu, .splitButton = true, .open = &openValue,
           .onVisibleChange = [open](bool v) { open.set(v); } },
         [] { Button({ .label = L"节点操作" }); });
ContextMenu({ .items = &kRowMenu, .onCommand = OnCommand }, [] { RowCard(); });
AnchorNav({ .scroll = scroll, .items = kItems, .anchors = targets, .count = 3,
            .marker = AnchorMarker::Dot, .direction = Orientation::Horizontal });
Segmented({ .value = view.get(), .options = &kViews,
            .onChange = [view](std::wstring v) { view.set(std::move(v)); },
            .direction = Orientation::Vertical });
)cpp" },
};

const ApiRow kNavEnhancementProps[] = {
    { "Tabs.addable", "bool", "false", "标签条末尾显示 + 按钮" },
    { "Pagination.pagerCount", "int", "7", "页码按钮个数，规整到 5..21 的奇数" },
    { "Pagination.background", "bool", "false", "实心页码：浅底无描边" },
    { "Pagination.small", "bool", "false", "小尺寸：项高取 control.height.sm" },
    { "Pagination.layout", "const std::vector<PaginationPart>*", "nullptr", "各段顺序与取舍；为空取默认顺序" },
    { "Dropdown.splitButton", "bool", "false", "触发器右侧独立箭头：主区走 onClick，箭头才开合" },
    { "Dropdown.open", "const bool*", "nullptr", "非空即受控开合，回调只报告意图" },
    { "DropdownItem.children", "std::vector<DropdownItem>", "空", "二级子菜单；非空时该行右侧出现箭头" },
    { "ContextMenuItem.children", "std::vector<ContextMenuItem>", "空", "二级子菜单，只展开一层" },
    { "AnchorNav.marker", "AnchorMarker", "Line", "当前章节标记：Line 竖线 / Dot 圆点 / None 不画" },
    { "AnchorNav.direction", "Orientation", "Vertical", "Horizontal 横排，此时不显示 title" },
    { "Segmented.direction", "Orientation", "Horizontal", "Vertical 时轨道竖排且分段铺满轨道宽" },
};

const ApiRow kNavEnhancementEvents[] = {
    { "Tabs.onTabClick", "void(std::wstring)", "", "每次点击标签都回调，含当前已激活项" },
    { "Tabs.onAdd", "void()", "", "点击 + 按钮，由调用方往 items 追加一项" },
    { "Tabs.onReady", "void(const TabsProps::Api&)", "", "首次挂载交付一次，Api.scrollToActiveTab 把激活项滚入可视区" },
    { "Pagination.onChange", "void(int)", "", "页码变化回调" },
    { "Dropdown.onClick", "void()", "", "splitButton 时主区点击（箭头留给开合）" },
    { "Dropdown.onVisibleChange", "void(bool)", "", "开合变化事件，受控时由调用方落地" },
    { "ContextMenu.onCommand", "void(const std::wstring&)", "", "点击可用项时回传 key（含二级子菜单）" },
    { "AnchorNav.onPick", "void(int)", "", "点击目录项并定位后回调" },
    { "Segmented.onChange", "void(std::wstring)", "", "选中项变化后回传 value" },
};

const ApiRow kNavEnhancementSlots[] = {
    { "Tabs.labelSlot", "Slot", "", "自定义标签内容，替代 label 的文字绘制；label 仍参与宽度测算" },
    { "Tabs.addIcon", "Slot", "", "+ 按钮的自定义内容，为空画 plus 图标" },
};

const char* const kNavEnhancementTokens[] = {
    "color.primary", "color.bg.card",     "color.bg.hover",      "color.border.base",
    "color.text.primary", "color.text.secondary", "color.text.placeholder", "color.text.onPrimary",
    "z.dropdown",    "radius.md",         "radius.lg",           "space.xs",
    "space.sm",      "space.md",          "space.lg",            "icon.sm",
    "font.size.xs",  "font.size.sm",
};

// ---------------- 表格增强 ----------------

struct ClusterRow {
    const wchar_t* region;
    const wchar_t* cluster;
    const wchar_t* nodes;
    const wchar_t* status;
    const wchar_t* owner;
};

// 区域列每两行一组，正好是 spanMethod 的合并单元
static const ClusterRow kClusters[] = {
    { L"华东", L"edge-shanghai-01", L"12", L"运行中", L"张伟" },
    { L"华东", L"edge-hangzhou-02", L"8", L"运行中", L"李娜" },
    { L"华北", L"edge-beijing-01", L"16", L"重启中", L"王强" },
    { L"华北", L"edge-tianjin-02", L"6", L"运行中", L"赵敏" },
    { L"华南", L"edge-shenzhen-01", L"10", L"已停止", L"周涛" },
    { L"华南", L"edge-guangzhou-02", L"9", L"运行中", L"孙磊" },
};

static const std::vector<TableColumn> kClusterColumns = {
    { .title = L"区域", .width = 88.f },
    { .title = L"集群", .width = 200.f },
    { .title = L"节点数", .width = 88.f, .align = Align::End },
    { .title = L"状态", .width = 88.f },
    { .title = L"负责人", .width = 88.f },
};

// 多级表头：区间是列定义下标，内外层按包含关系推导层级
static const std::vector<TableHeaderGroup> kClusterGroups = {
    { .title = L"集群总览", .first = 0, .last = 5 },
    { .title = L"资源", .first = 0, .last = 2 },
    { .title = L"运行", .first = 2, .last = 5 },
};

// 受控列顺序必须是完整排列：两套顺序只交换「节点数」与「状态」
static const std::vector<int> kClusterOrderNatural = { 0, 1, 2, 3, 4 };
static const std::vector<int> kClusterOrderStatusFirst = { 0, 1, 3, 2, 4 };

struct ConfigRow {
    const wchar_t* key;
    const wchar_t* name;
    const wchar_t* scope;
};

static const ConfigRow kConfigs[] = {
    { L"cfg-timeout", L"请求超时", L"网关" },
    { L"cfg-retry", L"重试次数", L"网关" },
    { L"cfg-buffer", L"缓冲区上限", L"缓存" },
    { L"cfg-ttl", L"缓存存活时间", L"缓存" },
};

static const std::vector<TableColumn> kConfigColumns = {
    { .title = L"", .width = 36.f, .expand = true },
    { .title = L"配置项", .width = 150.f },
    { .title = L"作用域", .width = 72.f },
};

void demoTableEnhancements() {
    auto statusFirst = UseState(false);
    auto reversed = UseState(false);
    const std::vector<int>* order = statusFirst.get() ? &kClusterOrderStatusFirst : &kClusterOrderNatural;
    const bool flipped = reversed.get();
    // 行号到数据下标的映射：重排后行键跟着数据走，preserveExpanded 才能按行键找回展开行
    auto at = [flipped](size_t row) { return flipped ? std::size(kConfigs) - 1 - row : row; };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
            // 合并单元格 + 多级表头 + 受控列顺序
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).growWeight(1.6f), [&] {
                StyledText(L"spanMethod · headerGroups · columnOrder", makeMono(11.f), Tk::kColorTextPlaceholder);
                Table({ .columns = &kClusterColumns,
                        .rowCount = std::size(kClusters),
                        .cellText = [](size_t row, size_t col) -> std::wstring {
                            const ClusterRow& r = kClusters[row];
                            switch (col) {
                                case 0: return r.region;
                                case 1: return r.cluster;
                                case 2: return r.nodes;
                                case 3: return r.status;
                                default: return r.owner;
                            }
                        },
                        .border = true,
                        .spanMethod = [](size_t row, size_t col) -> TableSpan {
                            // 只合并区域列：偶数行起两行一格，奇数行已被覆盖
                            if (col != 0 || row % 2 != 0) return TableSpan{};
                            return TableSpan{ .rowSpan = 2 };
                        },
                        .headerGroups = &kClusterGroups,
                        .columnOrder = order },
                      Mod().fixedHeight(260.f));
                Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
                    Button({ .label = L"交换节点数 / 状态", .size = ControlSize::Sm,
                             .onClick = [statusFirst] { statusFirst.set(!statusFirst.peek()); },
                             .iconName = L"refresh" });
                    StyledText(L"受控 columnOrder；多级表头的区间按列定义下标走",
                               makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
                });
            });
            // 展开行 + 数据刷新后按 rowId 保持展开
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).growWeight(1.f), [&] {
                StyledText(L"expandSlot · preserveExpanded", makeMono(11.f), Tk::kColorTextPlaceholder);
                Table({ .columns = &kConfigColumns,
                        .rowCount = std::size(kConfigs),
                        .cellText = [at](size_t row, size_t col) -> std::wstring {
                            const ConfigRow& r = kConfigs[at(row)];
                            return col == 1 ? r.name : r.scope;
                        },
                        .rowId = [at](size_t row) { return std::wstring(kConfigs[at(row)].key); },
                        .expandSlot = [at](size_t row) {
                            const ConfigRow& r = kConfigs[at(row)];
                            Row(Mod()
                                    .padding(Tok::number(Tk::kSpaceSm))
                                    .alignItems(Align::Center),
                                [&] {
                                    StyledText(L"键 " + std::wstring(r.key) + L" · 修改后需重启作用域内的服务",
                                               makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                                });
                            return true;
                        },
                        .expandHeight = 64.f,
                        .border = true,
                        .preserveExpanded = true },
                      Mod().fixedHeight(260.f));
                Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
                    Button({ .label = flipped ? L"恢复原顺序" : L"重排数据", .size = ControlSize::Sm,
                             .onClick = [reversed] { reversed.set(!reversed.peek()); },
                             .iconName = L"refresh" });
                    StyledText(L"重排后展开行按 rowId 重新定位", makeFont(Tk::kFontSizeXs),
                               Tk::kColorTextPlaceholder);
                });
            });
        });
    });
}

const Example kTableEnhancementExamples[] = {
    { "合并、多级表头与展开保持",
      "左表合并区域列并叠两层表头、列顺序受控；右表展开行在数据重排后按 rowId 保持展开。",
      demoTableEnhancements,
      R"cpp(static const std::vector<TableHeaderGroup> kGroups = {
    { .title = L"集群总览", .first = 0, .last = 5 },
    { .title = L"资源", .first = 0, .last = 2 },
    { .title = L"运行", .first = 2, .last = 5 },
};
static const std::vector<int> kOrder = { 0, 1, 3, 2, 4 };   // 列的完整排列
Table({ .columns = &kColumns, .rowCount = 6,
        .cellText = [](size_t row, size_t col) { return CellText(row, col); },
        .spanMethod = [](size_t row, size_t col) -> TableSpan {
            if (col != 0 || row % 2 != 0) return TableSpan{};    // 被覆盖的格子返回默认
            return TableSpan{ .rowSpan = 2 };
        },
        .headerGroups = &kGroups,
        .columnOrder = &kOrder },
      Mod().fixedHeight(260.f));
Table({ .columns = &kConfigColumns, .rowCount = 4,
        .cellText = CellText, .rowId = RowKey,
        .expandSlot = [](size_t row) { return DrawDetail(row); },
        .expandHeight = 64.f,
        .preserveExpanded = true },        // 数据重排后按 rowId 找回展开行
      Mod().fixedHeight(260.f));
)cpp" },
};

const ApiRow kTableEnhancementProps[] = {
    { "spanMethod", "TableSpan(size_t row, size_t col)", "",
      "合并单元格：row 是数据行号、col 是列定义下标；返回 {1, 1} 表示不合并" },
    { "columnOrder", "const std::vector<int>*", "nullptr", "受控列顺序：必须是列定义下标的完整排列，固定列会被提到两端" },
    { "preserveExpanded", "bool", "false", "数据刷新后按 rowId 重新定位展开行（要求内部维护展开状态）" },
    { "headerGroups", "const std::vector<TableHeaderGroup>*", "nullptr", "多级表头：区间为列定义下标，嵌套由包含关系推导" },
};

const ApiRow kTableEnhancementEvents[] = {
    { "expandSlot", "bool(size_t row)", "", "展开行的内容槽：在槽内自绘，返回 false 表示该行无内容" },
    { "onColumnOrderChange", "void(const std::vector<int>&)", "", "表头拖动整列后回报新顺序（columnOrder 受控时由调用方落地）" },
    { "onExpandChange", "void(size_t row, bool expanded)", "", "展开行变化时回调（expandedRows 受控时由调用方回写）" },
};

const char* const kTableEnhancementTokens[] = {
    "color.bg.page",       "color.bg.card",       "color.border.base",  "color.text.primary",
    "color.text.secondary", "table.row.height",   "table.border",       "space.sm",
    "font.base",           "font.size.xs",
};

// ---------------- 登记 ----------------

}  // namespace

void RegisterEnhancements(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "enhance-basic", .group = "基础", .title = "基础组件增强",
        .desc = "按钮的虚线/链接形态、标签与角标的补充能力，以及卡片头部、间距分隔与空状态插槽。",
        .intro = "按钮组只负责排布与接缝圆角：相邻按钮间距归零，外沿圆角留在组上。"
                 "Tag / Badge / Card / Empty 的增补字段都是可选项，缺省仍走原有视觉；"
                 "Badge 的 content 与 Empty 的 image 是整块替换型插槽，给了就完全接管那一小块。",
        .points = "形态表达：dashed 弱化次级动作，link 用于行内跳转\n"
                  "整块可点：Tag 同时给 hit 与 onClick，点击才不会被父节点吃掉\n"
                  "角标让位：offset 只平移不参与布局，不挤动被标注元素\n"
                  "插槽替换：Card.header / Badge.content / Empty.image 给了就整块接管\n"
                  "间距可选：Space 的 spacer 换掉默认间隙，fill 让子项等分主轴",
        .examples = kBasicEnhancementExamples, .exampleCount = std::size(kBasicEnhancementExamples),
        .props = kBasicEnhancementProps, .propCount = std::size(kBasicEnhancementProps),
        .events = kBasicEnhancementEvents, .eventCount = std::size(kBasicEnhancementEvents),
        .slots = kBasicEnhancementSlots, .slotCount = std::size(kBasicEnhancementSlots),
        .tokens = kBasicEnhancementTokens, .tokenCount = std::size(kBasicEnhancementTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "enhance-nav", .group = "导航", .title = "导航增强",
        .desc = "页签的自定义标签与命令式滚动、分页编排、二级菜单、锚点标记与竖排分段。",
        .intro = "Tabs 的 onReady 交付一个命令式句柄，滚动位置由组件自己算，调用方不必知道标签条滚到哪；"
                 "addable 只提供入口，标签集合始终由调用方的 items 决定。"
                 "Dropdown 与 ContextMenu 的 children 只展开一层，够表达「移动到 → 具体分组」这类操作。",
        .points = "自定义标签：labelSlot 接管内容，label 仍参与宽度测算\n"
                  "受控开合：open 非空即受控，onVisibleChange 只报告意图\n"
                  "分页编排：layout 决定各段的顺序与取舍，pagerCount 规整到 5..21 的奇数\n"
                  "锚点标记：marker 换当前章节标识，Horizontal 时不再显示 title\n"
                  "竖排分段：direction = Vertical 时轨道竖排、分段铺满轨道宽",
        .examples = kNavEnhancementExamples, .exampleCount = std::size(kNavEnhancementExamples),
        .props = kNavEnhancementProps, .propCount = std::size(kNavEnhancementProps),
        .events = kNavEnhancementEvents, .eventCount = std::size(kNavEnhancementEvents),
        .slots = kNavEnhancementSlots, .slotCount = std::size(kNavEnhancementSlots),
        .tokens = kNavEnhancementTokens, .tokenCount = std::size(kNavEnhancementTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "enhance-table", .group = "数据", .title = "表格增强",
        .desc = "合并单元格、多级表头、受控列顺序，以及数据刷新后按行键保持展开行。",
        .intro = "spanMethod 与 headerGroups 都以列定义下标为准，不受 columnOrder 影响；"
                 "columnOrder 必须是完整排列，给不全时整表退回列定义顺序。"
                 "preserveExpanded 只对内部维护的展开状态生效，受控的 expandedRows 由调用方自己保持。",
        .points = "合并规则：rowSpan / colSpan 至少为 1，被覆盖的格子直接返回默认值\n"
                  "表头分组：区间用包含关系推导层级，叶子层仍是列定义本身\n"
                  "列顺序：固定列会被提到两端，中间保持调用方给的相对顺序\n"
                  "保持展开：rowId 必须稳定，重排数据后组件按旧行键重新定位展开行",
        .examples = kTableEnhancementExamples, .exampleCount = std::size(kTableEnhancementExamples),
        .props = kTableEnhancementProps, .propCount = std::size(kTableEnhancementProps),
        .events = kTableEnhancementEvents, .eventCount = std::size(kTableEnhancementEvents),
        .tokens = kTableEnhancementTokens, .tokenCount = std::size(kTableEnhancementTokens), .status = "新增" });
}

}  // namespace showcase
