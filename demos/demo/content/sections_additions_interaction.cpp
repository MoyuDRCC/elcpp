// 组件规范 · 交互组：菜单 / 分栏 / 数字输入 / 评分 / 通知 / 气泡确认 / 虚拟列表。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "ui/primitives.h"

#include <cmath>
#include <cstdio>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

namespace showcase {
namespace {

// 数值文本：固定小数位，避免 to_wstring 拖出六位小数
std::wstring numberText(float value, int digits = 0) {
    wchar_t buf[32];
    std::swprintf(buf, std::size(buf), L"%.*f", digits, static_cast<double>(value));
    return buf;
}

// 分栏尺寸文案：<=0 是自动栏，不冒充像素
std::wstring sizesText(const std::vector<float>& sizes) {
    std::wstring out;
    for (size_t i = 0; i < sizes.size(); ++i) {
        if (i > 0) out += L" · ";
        out += sizes[i] > 0.f ? numberText(sizes[i]) + L"px" : std::wstring(L"自动");
    }
    return out;
}

// ---------------- 菜单 ----------------

// 侧边导航数据：两级子菜单 + 一个叶子项
const std::vector<MenuItem>& workspaceMenu() {
    static const std::vector<MenuItem> kItems = {
        { .key = L"dashboard", .label = L"仪表盘", .iconName = L"layout-dashboard" },
        { .key = L"services",
          .label = L"服务管理",
          .iconName = L"server",
          .children = {
              { .key = L"services-list", .label = L"服务列表" },
              { .key = L"services-topology", .label = L"调用拓扑" },
              { .key = L"services-logs", .label = L"运行日志" },
          } },
        { .key = L"deploy",
          .label = L"发布",
          .iconName = L"rocket",
          .children = {
              { .key = L"deploy-history", .label = L"发布记录" },
              { .key = L"deploy-gray", .label = L"灰度批次" },
          } },
        { .key = L"settings", .label = L"设置", .iconName = L"settings" },
    };
    return kItems;
}

// 设置导航：分组标题 + 两个子菜单 + 一个禁用项
const std::vector<MenuItem>& settingsMenu() {
    static const std::vector<MenuItem> kItems = {
        { .key = L"g-account",
          .label = L"账号",
          .children = {
              { .key = L"account-profile", .label = L"基本资料", .iconName = L"user" },
              { .key = L"account-security", .label = L"安全设置", .iconName = L"lock" },
          },
          .group = true },
        { .key = L"notify",
          .label = L"通知",
          .iconName = L"bell",
          .children = {
              { .key = L"notify-mail", .label = L"邮件" },
              { .key = L"notify-webhook", .label = L"Webhook" },
          } },
        { .key = L"billing",
          .label = L"计费",
          .iconName = L"bar-chart-2",
          .children = {
              { .key = L"billing-invoice", .label = L"账单" },
              { .key = L"billing-quota", .label = L"配额" },
          } },
        { .key = L"audit", .label = L"审计日志", .iconName = L"list", .disabled = true },
    };
    return kItems;
}

const std::vector<std::wstring>& settingsOpened() {
    static const std::vector<std::wstring> kOpened = { L"notify" };
    return kOpened;
}

void demoMenuModes() {
    auto mode = UseState(MenuMode::Vertical);
    auto collapse = UseState(false);
    auto active = UseState<std::wstring>(L"dashboard");
    const bool horizontal = mode.get() == MenuMode::Horizontal;

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"竖排",
                     .type = horizontal ? ButtonType::Default : ButtonType::Primary,
                     .onClick = [mode] { mode.set(MenuMode::Vertical); } });
            Button({ .label = L"横排",
                     .type = horizontal ? ButtonType::Primary : ButtonType::Default,
                     .onClick = [mode] { mode.set(MenuMode::Horizontal); } });
            Button({ .label = collapse.get() ? L"展开宽度" : L"折叠图标",
                     .onClick = [collapse] { collapse.set(!collapse.get()); } });
        });
        Menu({ .activeKey = active.get(),
               .items = &workspaceMenu(),
               .mode = mode.get(),
               .collapse = collapse.get(),
               .onSelect = [active](std::wstring key) { active.set(std::move(key)); } });
        StyledText(L"当前选中：" + active.get() + (horizontal ? L"（横排忽略 collapse）" : L"（折叠只显图标，悬停出名称）"),
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

void demoMenuUnique() {
    auto active = UseState<std::wstring>(L"notify-mail");
    auto last = UseState<std::wstring>(L"还没开合过子菜单");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Menu({ .activeKey = active.get(),
               .items = &settingsMenu(),
               .uniqueOpened = true,
               .defaultOpeneds = &settingsOpened(),
               .onSelect = [active](std::wstring key) { active.set(std::move(key)); },
               .onOpenChange = [last](std::wstring key, bool open) {
                   last.set((open ? L"展开 " : L"收起 ") + key);
               } });
        StyledText(last.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
        StyledText(L"uniqueOpened 打开一个子菜单时自动收起同级其它子菜单；group 只出分组标题，不可选中。",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
    });
}

const Example kMenuExamples[] = {
    { "竖向、折叠与横排",
      "同一份 items 三副形态：竖向 200px、折叠 64px 只显图标、横排顶栏（子菜单走浮层）。", demoMenuModes,
      R"cpp(static const std::vector<MenuItem> kItems = {
    { .key = L"dashboard", .label = L"仪表盘", .iconName = L"layout-dashboard" },
    { .key = L"deploy", .label = L"发布", .iconName = L"rocket", .children = {
        { .key = L"deploy-history", .label = L"发布记录" },
    } },
};
auto mode = UseState(MenuMode::Vertical);
auto active = UseState<std::wstring>(L"dashboard");
Menu({ .activeKey = active.get(), .items = &kItems, .mode = mode.get(), .collapse = false,
       .onSelect = [active](std::wstring key) { active.set(std::move(key)); } });
Button({ .label = L"切到横排", .onClick = [mode] { mode.set(MenuMode::Horizontal); } });
)cpp" },
    { "子菜单、分组与唯一展开",
      "children 非空即子菜单，group 渲染分组标题；uniqueOpened 让同级只保留一个打开的子树。", demoMenuUnique,
      R"cpp(static const std::vector<std::wstring> kOpened = { L"notify" };
Menu({ .activeKey = L"notify-mail", .items = &kItems,
       .uniqueOpened = true,                  // 同级只留一个展开
       .defaultOpeneds = &kOpened,            // 首帧展开 notify
       .onSelect = [](std::wstring key) { /* 选中 */ },
       .onOpenChange = [](std::wstring key, bool open) { /* 开合通知 */ } });
)cpp" },
};

const ApiRow kMenuProps[] = {
    { "activeKey", "wstring_view", "空", "受控选中项 key；点击只回调 onSelect，组件不改它" },
    { "items", "const std::vector<MenuItem>*", "nullptr", "菜单数据；children 非空即子菜单" },
    { "mode", "MenuMode", "Vertical", "Vertical 侧边导航 / Horizontal 顶栏（一级项铺开，溢出横向滚动）" },
    { "collapse", "bool", "false", "竖向折叠：只显图标，悬停 120ms 出名称浮层" },
    { "uniqueOpened", "bool", "false", "同时只保留一个展开的子菜单" },
    { "defaultOpeneds", "const std::vector<std::wstring>*", "nullptr", "首次挂载展开的子菜单 key" },
    { "width", "float", "-1", "竖向展开宽度，<0 取 200" },
    { "collapsedWidth", "float", "-1", "竖向折叠宽度，<0 取 64" },
    { "items[].children", "std::vector<MenuItem>", "空", "非空即有子菜单，一级子菜单在行内缩进展开" },
    { "items[].group", "bool", "false", "分组标题：label 作标题，children 为组内项，本身不可选中" },
    { "items[].iconName", "wstring_view", "空", "标签前的内置矢量图标名（折叠态唯一可见内容）" },
    { "items[].disabled", "bool", "false", "禁用项：置灰、跳过方向键、不触发 onSelect" },
};

const ApiRow kMenuEvents[] = {
    { "onSelect", "void(std::wstring key)", "", "点击叶子项；由调用方回写 activeKey" },
    { "onOpenChange", "void(std::wstring key, bool open)", "", "子菜单展开 / 收起，第二参数为操作后的状态" },
};

const char* const kMenuTokens[] = { "control.height.md", "control.height.lg", "control.padding.x.md",
                                    "icon.md", "icon.sm", "radius.sm", "space.xs", "space.lg",
                                    "color.primary", "color.primary.subtle", "color.text.regular",
                                    "color.text.disabled", "color.bg.hover", "popover.maxWidth", "z.dropdown" };

// ---------------- 分栏 ----------------

// 面板内容：标题 + 一句说明，底色区分相邻两栏
void panelBody(const wchar_t* title, const wchar_t* note, TokenId bg) {
    Column(Mod()
               .padding(Tok::number(Tk::kSpaceMd))
               .gapSize(Tok::number(Tk::kSpaceXs))
               .background(Tok::color(bg))
               .radius(Tok::number(Tk::kRadiusMd)),
           [&] {
               StyledText(title, makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
               StyledText(note, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
           });
}

void demoSplitterHorizontal() {
    auto hint = UseState<std::wstring>(L"拖动中间分隔条改宽度，双击它折叠 / 恢复左侧导航栏");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Splitter({ .direction = Orientation::Horizontal,
                   .onResize = [hint](const std::vector<float>& next) {
                       hint.set(L"拖动中：" + sizesText(next));
                   },
                   .onResizeEnd = [hint](const std::vector<float>& next) {
                       hint.set(L"松手：" + sizesText(next));
                   } },
                 [&] {
                     SplitterPanel({ .size = 220.f, .min = 120.f, .max = 320.f, .collapsible = true },
                                   [] { panelBody(L"导航栏", L"220px 起，夹在 120–320 之间", Tk::kColorBgPage); });
                     SplitterPanel({}, [] { panelBody(L"主内容", L"自动宽度，吸收剩余空间", Tk::kColorBgCard); });
                 },
                 Mod().fixedHeight(190.f));
        StyledText(hint.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

void demoSplitterVertical() {
    auto sizes = UseState<std::vector<float>>({ 96.f, 0.f, 150.f });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Splitter({ .direction = Orientation::Vertical,
                   .sizes = &sizes.get(),
                   .onResize = [sizes](const std::vector<float>& next) { sizes.set(next); },
                   .onResizeEnd = [sizes](const std::vector<float>& next) { sizes.set(next); } },
                 [&] {
                     SplitterPanel({ .size = 96.f, .min = 64.f },
                                   [] { panelBody(L"工具栏", L"96px 固定，最小 64", Tk::kColorBgPage); });
                     SplitterPanel({}, [] { panelBody(L"工作区", L"自动高度，吸收中间剩余", Tk::kColorBgCard); });
                     SplitterPanel({ .size = 150.f, .min = 80.f, .collapsible = true },
                                   [] { panelBody(L"输出", L"双击上沿折叠，再次双击恢复", Tk::kColorBgPage); });
                 },
                 Mod().fixedHeight(280.f));
        StyledText(L"受控 sizes：" + sizesText(sizes.get()), makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

const Example kSplitterExamples[] = {
    { "左右分栏与双击折叠",
      "左侧 220px（钳制 120–320）可折叠，右侧自动吸收剩余；拖动结果经 onResize / onResizeEnd 回抛。",
      demoSplitterHorizontal,
      R"cpp(Splitter({ .direction = Orientation::Horizontal,
           .onResize = [](const std::vector<float>& sizes) { /* 拖动中 */ },
           .onResizeEnd = [](const std::vector<float>& sizes) { /* 松手 */ } },
         [] {
             SplitterPanel({ .size = 220.f, .min = 120.f, .max = 320.f, .collapsible = true },
                           [] { /* 导航栏 */ });
             SplitterPanel({}, [] { /* 主内容：自动宽度 */ });
         },
         Mod().fixedHeight(190.f));
)cpp" },
    { "上下分栏与受控尺寸",
      "direction 取 Vertical，sizes 非空即受控：拖动只回调，由调用方回写后下一帧生效。", demoSplitterVertical,
      R"cpp(auto sizes = UseState<std::vector<float>>({ 96.f, 0.f, 150.f });
Splitter({ .direction = Orientation::Vertical,
           .sizes = &sizes.get(),                                   // 受控
           .onResize = [sizes](const std::vector<float>& next) { sizes.set(next); },
           .onResizeEnd = [sizes](const std::vector<float>& next) { sizes.set(next); } },
         [] {
             SplitterPanel({ .size = 96.f, .min = 64.f }, [] { /* 工具栏 */ });
             SplitterPanel({}, [] { /* 工作区：自动高度 */ });
             SplitterPanel({ .size = 150.f, .min = 80.f, .collapsible = true }, [] { /* 输出 */ });
         },
         Mod().fixedHeight(280.f));
)cpp" },
};

const ApiRow kSplitterProps[] = {
    { "direction", "Orientation", "Horizontal", "Horizontal 左右分栏 / Vertical 上下分栏" },
    { "sizes", "const std::vector<float>*", "nullptr", "非空即受控：每栏像素尺寸，<=0 表示自动；拖动只回调" },
    { "barSize", "float", "-1", "分隔条粗细，<0 取 6（命中区再外扩 2）" },
    { "panel.size", "float", "0", "SplitterPanel：初始像素尺寸，<=0 自动并参与剩余空间均分" },
    { "panel.min / panel.max", "float", "0 / 0", "拖拽时对两侧的钳制范围，0 表示不限" },
    { "panel.collapsible", "bool", "false", "双击相邻分隔条折叠 / 恢复该栏，折叠会卸载内容" },
};

const ApiRow kSplitterEvents[] = {
    { "onResize", "void(const std::vector<float>& sizes)", "", "拖动过程中的尺寸快照（受控时须回写 sizes）" },
    { "onResizeEnd", "void(const std::vector<float>& sizes)", "", "松手，或双击折叠 / 恢复之后" },
};

const char* const kSplitterTokens[] = { "space.xs", "space.md", "radius.md", "color.border.light",
                                        "color.primary", "color.bg.page", "color.bg.card" };

// ---------------- 数字输入 ----------------

void demoInputNumberBasic() {
    auto count = UseState(3.f);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            InputNumber({ .value = count.get(),
                          .min = 1.f,
                          .max = 20.f,
                          .step = 1.f,
                          .onChange = [count](float next) { count.set(next); } },
                        Mod().fixedWidth(150.f));
            StyledText(L"1–20 的整数，当前 " + numberText(count.get()) + L" 个", makeFont(Tk::kFontSizeXs),
                       Tk::kColorTextSecondary);
        });
        StyledText(L"↑↓ / PageUp / PageDown 与右侧步进按钮走同一条规范化路径，越界钳制到边界。",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

// 金额文本：固定两位小数带单位；解析时忽略单位（wcstod 停在第一个非数字）
std::wstring priceText(float value) { return numberText(value, 2) + L" 元"; }

float parsePrice(std::wstring_view text) {
    const std::wstring raw(text);
    const wchar_t* begin = raw.c_str();
    wchar_t* end = nullptr;
    const double parsed = std::wcstod(begin, &end);
    if (end == begin) return std::nanf("");
    return static_cast<float>(parsed);
}

void demoInputNumberFormat() {
    auto price = UseState(1299.f);
    auto qty = UseState(10.f);
    auto budget = UseState(24500.f);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            InputNumber({ .value = price.get(),
                          .min = 0.f,
                          .max = 99999.f,
                          .step = 0.1f,
                          .precision = 2,
                          .controlsPosition = ControlsPosition::Both,
                          .formatter = priceText,
                          .parser = parsePrice,
                          .onChange = [price](float next) { price.set(next); } },
                        Mod().fixedWidth(190.f));
            InputNumber({ .value = qty.get(),
                          .min = 0.f,
                          .max = 100.f,
                          .step = 5.f,
                          .stepStrictly = true,
                          .controls = false,
                          .placeholder = L"5 的整数倍",
                          .onChange = [qty](float next) { qty.set(next); } },
                        Mod().fixedWidth(140.f));
            InputNumber({ .value = budget.get(),
                          .min = 0.f,
                          .max = 1000000.f,
                          .step = 500.f,
                          .size = ControlSize::Sm,
                          .formatter = priceText,
                          .parser = parsePrice,
                          .onChange = [budget](float next) { budget.set(next); },
                          .prefix = [] {
                              FontSpec f = Tok::font(Tk::kFontBase);
                              f.size = Tok::number(Tk::kFontSizeXs);
                              f.lineHeight = 0.f;
                              Text(TextProps{ .content = L"¥", .color = Tk::kColorTextSecondary, .fontSpec = &f });
                          } },
                        Mod().fixedWidth(180.f));
        });
        StyledText(L"金额 " + priceText(price.get()) + L" × 数量 " + numberText(qty.get()) + L" = " +
                       priceText(price.get() * qty.get()),
                   makeFont(Tk::kFontSizeSm, 500), Tk::kColorTextPrimary);
    });
}

void demoInputNumberStates() {
    auto vSm = UseState(1.f);
    auto vLg = UseState(8.f);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        InputNumber({ .value = vSm.get(), .size = ControlSize::Sm,
                      .onChange = [vSm](float next) { vSm.set(next); } },
                    Mod().fixedWidth(120.f));
        InputNumber({ .value = 5.f, .disabled = true }, Mod().fixedWidth(120.f));
        InputNumber({ .value = 6.f, .readonly = true }, Mod().fixedWidth(120.f));
        InputNumber({ .value = vLg.get(), .controlsPosition = ControlsPosition::Both,
                      .size = ControlSize::Lg,
                      .onChange = [vLg](float next) { vLg.set(next); } },
                    Mod().fixedWidth(160.f));
    });
}

const Example kInputNumberExamples[] = {
    { "基础步进与区间",
      "min / max 钳制、step 步进（支持按住连发与 double 高精度）；聚焦期文本是草稿，失焦或 Enter 才解析并回调。",
      demoInputNumberBasic,
      R"cpp(auto count = UseState(3.f);
InputNumber({ .value = count.get(), .min = 1.f, .max = 20.f, .step = 1.f,
              .onChange = [count](float next) { count.set(next); } },
            Mod().fixedWidth(150.f));
)cpp" },
    { "精度、格式化与前后缀",
      "formatter / parser 定制格式，stepStrictly 锁整倍数，prefix / suffix 插槽可直接摆放货币单位。",
      demoInputNumberFormat,
      R"cpp(InputNumber({ .value = budget.get(), .step = 500.f, .size = ControlSize::Sm,
              .formatter = priceText, .parser = parsePrice,
              .onChange = [budget](float next) { budget.set(next); },
              .prefix = [] { Text(L"¥"); } });
)cpp" },
    { "尺寸与禁用 / 只读状态",
      "Sm / Md / Lg 三档尺寸，支持 disabled 与 readonly，边界触发时步进按钮保持占位并自动置灰。",
      demoInputNumberStates,
      R"cpp(InputNumber({ .value = 1.f, .size = ControlSize::Sm, .onChange = ... });
InputNumber({ .value = 5.f, .disabled = true });
InputNumber({ .value = 6.f, .readonly = true });
InputNumber({ .value = 8.f, .controlsPosition = ControlsPosition::Both, .size = ControlSize::Lg, .onChange = ... });
)cpp" },
};

const ApiRow kInputNumberProps[] = {
    { "value", "float", "0", "受控值（内部以 double 计算并回传）；外部变化时刷新文本" },
    { "min / max", "float", "-kInfinity / kInfinity", "区间钳制，kInfinity 表示该侧不限" },
    { "step", "float", "1", "步进量；支持长按 400ms 后 65ms 连发" },
    { "stepStrictly", "bool", "false", "取值必须是 step 的整数倍" },
    { "precision", "int", "-1", "小数位，<0 从 max(digits(value), digits(step)) 推断（上限 6 位）" },
    { "controls / controlsPosition", "bool / ControlsPosition", "true / Right", "显示按钮及位置（Right / Both）" },
    { "disabled / readonly / invalid", "bool", "false", "禁用 / 只读 / 错误描边（自动继承 FormItemStatus）" },
    { "size", "ControlSize", "Md", "Sm / Md / Lg，对齐控件高度（继承 FormItemStatus）" },
    { "placeholder", "wstring_view", "空", "空值时的提示文本" },
    { "formatter / parser", "function", "空", "自定义显示格式与解析器" },
    { "prefix / suffix", "Slot", "空", "自定义前缀与后缀插槽（如货币符号/单位）" },
    { "decreaseIcon / increaseIcon", "wstring_view", "空", "自定义加减步进按钮图标名" },
    { "valueOnClear", "float", "0", "文本被清空并提交时写入的值" },
};

const ApiRow kInputNumberEvents[] = {
    { "onChange", "void(float value)", "", "值变化时回调（步进、Enter、失焦提交）" },
    { "onInput", "void(float)", "", "聚焦编辑过程中解析成功的实时数值回调" },
    { "onFocus / onBlur", "void()", "", "焦点进出回调（同步触发 FormItem 失焦校验）" },
};

const char* const kInputNumberTokens[] = { "input.height", "input.padding.x", "input.radius",
                                           "input.border.width", "input.border.width.focus", "control.height.sm",
                                           "icon.sm", "radius.md", "color.border.base", "color.primary",
                                           "color.text.secondary", "color.text.disabled", "color.bg.hover",
                                           "color.bg.active" };

// ---------------- 评分 ----------------

const std::vector<std::wstring>& rateLabels() {
    static const std::vector<std::wstring> kTexts = { L"很差", L"较差", L"一般", L"不错", L"很好" };
    return kTexts;
}

void demoRateBasic() {
    auto score = UseState(3.5f);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Start), [&] {
        Rate({ .value = score.get(),
               .allowHalf = true,
               .clearable = true,
               .showScore = true,
               .onChange = [score](float next) { score.set(next); },
               .scoreTemplate = L"{value} 分" });
        StyledText(L"当前评分 " + numberText(score.get(), 1) + L" / 5（再点同一颗星清零，scoreTemplate 自定义模板）",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

void demoRateText() {
    auto value = UseState(4.f);
    const std::vector<Color> colors = { Tok::color(Tk::kColorDanger), Tok::color(Tk::kColorWarning),
                                        Tok::color(Tk::kColorSuccess) };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Rate({ .value = value.get(),
               .showText = true,
               .texts = &rateLabels(),
               .colors = &colors,
               .size = ControlSize::Lg,
               .onChange = [value](float next) { value.set(next); },
               .lowThreshold = 2,
               .highThreshold = 4,
               .thresholdColors = true });
        Rate({ .value = 3.7f, .disabled = true, .showScore = true, .scoreTemplate = L"{value} 分（只读保留小数）" });
        StyledText(L"lowThreshold/highThreshold 按总分分档着色；disabled 只读模式完整保留 3.7 两位小数评分。",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

const Example kRateExamples[] = {
    { "半星、清零与自定义分数模板",
      "allowHalf 取 0.5 粒度，clearable 再点同一颗星清零，scoreTemplate 支持 {value} 占位。", demoRateBasic,
      R"cpp(auto score = UseState(3.5f);
Rate({ .value = score.get(), .allowHalf = true, .clearable = true, .showScore = true,
       .onChange = [score](float next) { score.set(next); },
       .scoreTemplate = L"{value} 分" });
)cpp" },
    { "三段阈值分色、文案与只读保留小数",
      "lowThreshold / highThreshold + thresholdColors 整行随总分切换三档配色，texts 按整数档呈现文案。",
      demoRateText,
      R"cpp(Rate({ .value = value.get(), .showText = true, .texts = &kTexts,
       .size = ControlSize::Lg, .onChange = [value](float next) { value.set(next); },
       .lowThreshold = 2.f, .highThreshold = 4.f, .thresholdColors = &colors });
Rate({ .value = 3.7f, .disabled = true, .showScore = true });
)cpp" },
};

const ApiRow kRateProps[] = {
    { "value", "float", "0", "受控评分；点击与键盘只回调 onChange（遵循 FormItemStatus）" },
    { "max", "int", "5", "星数，至少 1" },
    { "disabled", "bool", "false", "只读：星条置灰、不进入焦点链，只读时 showScore 保留实际小数" },
    { "allowHalf", "bool", "false", "允许半星（每颗星左半边取 0.5 粒度）" },
    { "clearable", "bool", "false", "再点一次当前分值即清零" },
    { "showText / texts", "bool / const vector*", "false / 内置", "显示分档文案（默认极差..惊喜 5 档）" },
    { "showScore / scoreTemplate", "bool / wstring_view", "false / {value}", "显示当前分数，scoreTemplate 用 {value} 格式化" },
    { "colors / thresholdColors", "const vector<Color>*", "nullptr", "按星序号分档 / 按 lowThreshold & highThreshold 整条分档" },
    { "voidColor / disabledVoidColor", "Color", "transparent", "未选中及禁用空星描边颜色" },
    { "iconName / voidIconName / disabledVoidIconName", "wstring_view", "star", "选中 / 未选中 / 禁用空星图标" },
    { "textColor", "Color", "transparent", "右侧辅助文案与分数颜色" },
    { "size", "ControlSize", "Md", "Sm / Md / Lg，对应图标尺寸与弹簧悬停动效" },
};

const ApiRow kRateEvents[] = {
    { "onChange", "void(float value)", "", "点击、键盘调节后的目标分值（0 表示清零）" },
};

const char* const kRateTokens[] = { "icon.md", "icon.lg", "space.xs", "font.size.sm", "color.warning",
                                    "color.text.disabled", "color.text.secondary" };

// ---------------- 通知 ----------------

const wchar_t* notificationTitle(NotificationType type) {
    switch (type) {
        case NotificationType::Success: return L"发布完成";
        case NotificationType::Warning: return L"配额告警";
        case NotificationType::Error: return L"发布失败";
        default: return L"有新版本可用";
    }
}

const wchar_t* notificationBody(NotificationType type) {
    switch (type) {
        case NotificationType::Success: return L"v2.14.0 已全量发布，12 个可用区健康检查通过。";
        case NotificationType::Warning: return L"cn-east-1 配额已用到 92%，扩容入口在设置页。";
        case NotificationType::Error: return L"edge-gateway-03 升级超时，已回滚到 v2.13.6。";
        default: return L"控制台 v2.14.0 可用，刷新后生效；本次包含 6 项改进。";
    }
}

void demoNotificationBasic() {
    auto open = UseState(false);
    auto type = UseState(NotificationType::Success);
    auto pos = UseState(NotificationPosition::TopRight);
    const bool topRight = pos.get() == NotificationPosition::TopRight;

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"成功通知",
                     .type = ButtonType::Primary,
                     .onClick = [open, type] {
                         type.set(NotificationType::Success);
                         open.set(true);
                     } });
            Button({ .label = L"警告通知",
                     .onClick = [open, type] {
                         type.set(NotificationType::Warning);
                         open.set(true);
                     } });
            Button({ .label = topRight ? L"改到左下角" : L"改回右上角",
                     .onClick = [pos, topRight] {
                         pos.set(topRight ? NotificationPosition::BottomLeft : NotificationPosition::TopRight);
                     } });
        });
        StyledText(L"4.5 秒后自动关闭，鼠标悬停卡片可同步暂停倒计时与底边进度条。",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Notification({ .title = notificationTitle(type.get()),
                       .content = notificationBody(type.get()),
                       .type = type.get(),
                       .duration = 4500,
                       .position = pos.get(),
                       .showProgress = true,
                       .onClose = [open] { open.set(false); },
                       .pauseOnHover = true },
                     open.get());
    });
}

void demoNotificationTypes() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [] {
        Button({ .label = L"Primary", .type = ButtonType::Primary,
                 .onClick = [] {
                     showNotification({ .title = L"主要通知", .content = L"检测到新版本可供升级。",
                                        .type = NotificationType::Primary, .showProgress = true });
                 } });
        Button({ .label = L"Success", .type = ButtonType::Success,
                 .onClick = [] { notifySuccess(L"发布成功", L"12 个可用区节点已完成滚动升级。"); } });
        Button({ .label = L"Warning", .type = ButtonType::Warning,
                 .onClick = [] { notifyWarning(L"容量预警", L"华东集群存储水位达到 85%。"); } });
        Button({ .label = L"Info", .onClick = [] { notifyInfo(L"同步完成", L"最近一次巡检共校验 48 项策略。"); } });
        Button({ .label = L"Error", .type = ButtonType::Danger,
                 .onClick = [] { notifyError(L"发布失败", L"节点 cn-east-03 健康检查超时。"); } });
        Button({ .label = L"无图标 (None)",
                 .onClick = [] {
                     showNotification({ .title = L"纯文字通知", .content = L"type = NotificationType::None 不展示左侧图标。",
                                        .type = NotificationType::None });
                 } });
    });
}

void demoNotificationPositions() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [] {
        auto corner = [](const wchar_t* label, NotificationPosition pos) {
            Button({ .label = label, .size = ControlSize::Sm, .onClick = [label, pos] {
                         showNotification({ .title = label,
                                            .content = L"从该角落滑入，同角落多条自动垂直堆叠。",
                                            .type = NotificationType::Info,
                                            .position = pos,
                                            .showProgress = true });
                     } });
        };
        corner(L"右上角", NotificationPosition::TopRight);
        corner(L"左上角", NotificationPosition::TopLeft);
        corner(L"右下角", NotificationPosition::BottomRight);
        corner(L"左下角", NotificationPosition::BottomLeft);
    });
}

void demoNotificationStack() {
    auto seq = UseState(0);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"追加一条通知（自动堆叠）",
                     .type = ButtonType::Primary,
                     .onClick = [seq] {
                         const int n = seq.peek() + 1;
                         seq.set(n);
                         showNotification({ .title = L"自动堆叠通知 #" + std::to_wstring(n),
                                            .content = L"无需手算 offset，悬停卡片可暂停倒计时与进度条。",
                                            .type = (n % 2 == 0) ? NotificationType::Success : NotificationType::Info,
                                            .duration = 5000,
                                            .showProgress = true,
                                            .pauseOnHover = true });
                     } });
            Button({ .label = L"全部关闭", .onClick = [] { closeAllNotifications(); } });
        });
        StyledText(L"由 FeedbackHost + NotificationStack 自动垂直堆叠，遵循 config().maxNotification 上限。",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

void demoNotificationInteractive() {
    auto clicks = UseState(0);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"可点击卡片 + 自定义图标",
                 .onClick = [clicks] {
                     showNotification({ .title = L"发现待审批工单",
                                        .content = L"点击本通知卡片主体可跳转处理（点右上角 × 仅关闭）。",
                                        .type = NotificationType::Primary,
                                        .duration = 6000,
                                        .showProgress = true,
                                        .iconName = L"sparkles",
                                        .onClick = [clicks] {
                                            clicks.set(clicks.peek() + 1);
                                            toastInfo(L"触发了通知卡片 onClick");
                                        } });
                 } });
        Button({ .label = L"隐藏关闭按钮 (3s 自动收)",
                 .onClick = [] {
                     showNotification({ .title = L"后台备份完成",
                                        .content = L"closable = false 隐藏关闭按钮，3 秒后自动收起。",
                                        .type = NotificationType::Success,
                                        .duration = 3000,
                                        .closable = false,
                                        .showProgress = true });
                 } });
        StyledText(L"卡片点击 " + std::to_wstring(clicks.get()) + L" 次", makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextSecondary);
    });
}

const Example kNotificationExamples[] = {
    { "类型、进度条与悬停暂停",
      "声明式受控通知：4.5 秒自动关闭并走底边进度条，悬停暂停倒计时与进度条。", demoNotificationBasic,
      R"cpp(Notification({ .title = L"发布完成", .content = L"v2.14.0 已全量发布。",
               .type = NotificationType::Success, .duration = 4500,
               .showProgress = true, .onClose = [open] { open.set(false); },
               .pauseOnHover = true }, open.get());
)cpp" },
    { "五种语义类型与无图标", "支持 Primary / Success / Warning / Info / Error 与 None 无图标通知。",
      demoNotificationTypes,
      R"cpp(notifySuccess(L"发布成功", L"12 个节点已升级");
notifyError(L"发布失败", L"健康检查超时");
showNotification({ .title = L"纯文字", .content = L"无图标模式", .type = NotificationType::None });
)cpp" },
    { "四角自定义位置", "四个角落各自维护独立堆叠队列，自动贴角滑入。", demoNotificationPositions,
      R"cpp(showNotification({ .title = L"左下角", .content = L"自动堆叠",
                   .position = NotificationPosition::BottomLeft, .showProgress = true });
)cpp" },
    { "自动堆叠队列与批量关闭",
      "FeedbackHost + NotificationStack 自动垂直堆叠并遵循 config().maxNotification 上限。", demoNotificationStack,
      R"cpp(showNotification({ .title = L"自动堆叠", .content = L"无需手算 offset",
                   .duration = 5000, .showProgress = true, .pauseOnHover = true });
closeAllNotifications();
)cpp" },
    { "整卡点击、自定义图标与隐藏关闭按钮", "onClick 响应卡片主体点击，closable = false 隐藏关闭按钮。",
      demoNotificationInteractive,
      R"cpp(showNotification({ .title = L"待审批工单", .content = L"点击跳转",
                   .iconName = L"sparkles", .onClick = onCardClick });
)cpp" },
};

const ApiRow kNotificationProps[] = {
    { "title / content", "wstring_view", "空", "标题行（半粗字重）与自动换行正文" },
    { "type", "NotificationType", "Info", "Info / Success / Warning / Error / Primary / None" },
    { "duration", "int", "-1", "自动关闭毫秒数；<0 取 message.duration，0 不自动关闭" },
    { "position", "NotificationPosition", "TopRight", "TopRight / TopLeft / BottomRight / BottomLeft" },
    { "closable / closeIconName", "bool / wstring_view", "true / 空", "关闭按钮开关及自定义关闭图标名" },
    { "showProgress / pauseOnHover", "bool", "false / true", "底边倒计时进度条与悬停暂停" },
    { "iconName / offset", "wstring_view / float", "空 / 0", "自定义图标名与额外纵向偏移" },
    { "NotificationStackProps::maxCount", "int", "-1", "<0 自动取 config().maxNotification；0 不限" },
};

const ApiRow kNotificationEvents[] = {
    { "onClose", "void()", "", "自动关闭到期、点关闭图标或按 Esc 时回调" },
    { "onClick", "void()", "", "点击通知卡片主体时触发（点关闭按钮不会误触）" },
    { "showNotification / notify* / closeAllNotifications", "命令式 API", "", "配合 FeedbackHost() 一行呼出与自动堆叠" },
};

const char* const kNotificationTokens[] = { "z.message", "message.padding", "message.gap", "message.duration",
                                            "radius.lg", "popover.maxWidth", "space.xl", "color.primary",
                                            "color.success", "color.warning", "color.danger", "color.border.light",
                                            "color.text.primary", "icon.info" };

// ---------------- 气泡确认 ----------------

void demoPopconfirmPlacementGrid() {
    auto cell = [](Placement p, const wchar_t* label) {
        Popconfirm({ .title = std::wstring(L"方向：") + label + L"，确认继续？", .placement = p },
                   [label] { Button({ .label = label, .size = ControlSize::Sm }); });
    };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
            cell(Placement::AboveStart, L"上左");
            cell(Placement::AboveCenter, L"上方");
            cell(Placement::AboveEnd, L"上右");
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXl)), [&] {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                cell(Placement::LeftStart, L"左上");
                cell(Placement::LeftCenter, L"左侧");
                cell(Placement::LeftEnd, L"左下");
            });
            Box(Mod().fixedWidth(72.f));
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                cell(Placement::RightStart, L"右上");
                cell(Placement::RightCenter, L"右侧");
                cell(Placement::RightEnd, L"右下");
            });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
            cell(Placement::BelowStart, L"下左");
            cell(Placement::BelowCenter, L"下方");
            cell(Placement::BelowEnd, L"下右");
        });
    });
}

void demoPopconfirmDanger() {
    auto removed = UseState(false);

    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        if (!removed.get()) {
            Popconfirm({ .title = L"删除 edge-gateway-07 后实例不可恢复，仍要继续吗？",
                         .confirmText = L"删除",
                         .cancelText = L"再想想",
                         .danger = true,
                         .onConfirm = [removed] { removed.set(true); } },
                       [] { Button({ .label = L"删除节点", .type = ButtonType::Danger }); });
        } else {
            Button({ .label = L"重新加入节点", .onClick = [removed] { removed.set(false); } });
        }
        StyledText(removed.get() ? L"节点已从集群移除（共 11 个实例）" : L"节点仍在集群中（共 12 个实例）",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

void demoPopconfirmCustom() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [] {
        Popconfirm({ .title = L"自定义图标、颜色与固定宽度（240 DIP）",
                     .confirmText = L"立即执行",
                     .cancelText = L"暂不",
                     .onConfirm = [] { toastSuccess(L"已执行自定义操作"); },
                     .width = 240.f,
                     .iconName = L"info",
                     .iconColor = Tok::color(Tk::kColorPrimary) },
                   [] { Button({ .label = L"自定义图标与宽度" }); });
        Popconfirm({ .title = L"隐藏图标 + 深色气泡风格",
                     .onConfirm = [] { toastInfo(L"深色气泡已确认"); },
                     .hideIcon = true,
                     .effect = TooltipEffect::Dark },
                   [] { Button({ .label = L"无图标 · 深色" }); });
        Popconfirm({ .title = L"通过 actions 插槽完全自定义按钮行：",
                     .width = 240.f,
                     .actions = [](std::function<void()> confirm, std::function<void()> cancel) {
                         Button({ .label = L"跳过", .type = ButtonType::Text, .size = ControlSize::Sm,
                                  .onClick = cancel });
                         Button({ .label = L"仅备份", .size = ControlSize::Sm,
                                  .onClick = [cancel] {
                                      toastInfo(L"已执行仅备份");
                                      cancel();
                                  } });
                         Button({ .label = L"备份并删除", .type = ButtonType::Danger, .size = ControlSize::Sm,
                                  .onClick = confirm });
                     } },
                   [] { Button({ .label = L"自定义操作区 (#actions)", .plain = true }); });
    });
}

void demoPopconfirmPlacement() {
    auto open = UseState(false);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Popconfirm({ .title = L"受控开合：点面板外收起",
                         .placement = Placement::BelowCenter,
                         .open = &open.get(),
                         .onOpenChange = [open](bool next) { open.set(next); } },
                       [] { Button({ .label = L"受控气泡" }); });
            Popconfirm({ .title = L"向左弹出，越界自动翻转", .placement = Placement::LeftCenter },
                       [] { Button({ .label = L"左侧弹出" }); });
            Popconfirm({ .title = L"禁用时不弹面板", .disabled = true },
                       [] { Button({ .label = L"禁用触发器" }); });
        });
        StyledText(open.get() ? L"open = true（由 onOpenChange 回写）" : L"open = false",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

const Example kPopconfirmExamples[] = {
    { "12 向定位", "支持 Above/Below/Left/Right × Start/Center/End 共 12 个方位并自动越界翻转。",
      demoPopconfirmPlacementGrid,
      R"cpp(Popconfirm({ .title = L"确认继续？", .placement = Placement::LeftEnd },
           [] { Button({ .label = L"左下" }); });
)cpp" },
    { "删除确认",
      "danger 让确认按钮走危险色；取消按钮默认轻量 Text 样式更贴合 Element Plus 视觉。", demoPopconfirmDanger,
      R"cpp(Popconfirm({ .title = L"删除后不可恢复，继续吗？", .confirmText = L"删除", .cancelText = L"再想想",
             .danger = true, .onConfirm = [removed] { removed.set(true); } },
           [] { Button({ .label = L"删除节点", .type = ButtonType::Danger }); });
)cpp" },
    { "自定义图标、主题与操作区插槽",
      "支持 iconName / iconColor / hideIcon / width / Dark 气泡以及 actions(confirm, cancel) 自定义按钮行。",
      demoPopconfirmCustom,
      R"cpp(Popconfirm({ .title = L"自定义操作区", .width = 240.f,
             .actions = [](auto confirm, auto cancel) {
                 Button({ .label = L"取消", .type = ButtonType::Text, .size = ControlSize::Sm, .onClick = cancel });
                 Button({ .label = L"确定", .type = ButtonType::Danger, .size = ControlSize::Sm, .onClick = confirm });
             } }, trigger);
)cpp" },
    { "受控与禁用",
      "open 受控时由 onOpenChange 落地；disabled 为真时不弹面板。",
      demoPopconfirmPlacement,
      R"cpp(Popconfirm({ .title = L"受控开合", .open = &open.get(),
             .onOpenChange = [open](bool next) { open.set(next); } }, trigger);
Popconfirm({ .title = L"禁用", .disabled = true }, trigger);
)cpp" },
};

const ApiRow kPopconfirmProps[] = {
    { "title", "wstring_view", "空", "面板正文，默认自适应宽度" },
    { "confirmText / cancelText", "wstring_view", "locale()", "确认 / 取消按钮文案（空串回退 locale()）" },
    { "type / cancelButtonType / danger", "ButtonType / bool", "Primary / Text / false", "确认与取消按钮风格" },
    { "placement", "Placement", "AboveCenter", "完整 12 方位，越界自动翻转" },
    { "width / showArrow / effect", "float / bool / TooltipEffect", "-1 / true / Light", "固定宽、箭头与深浅风格" },
    { "iconName / iconColor / hideIcon", "wstring_view / Color / bool", "空 / 透明 / false", "自定义图标、颜色或隐藏图标" },
    { "disabled / open", "bool / const bool*", "false / nullptr", "禁用或受控开合" },
};

const ApiRow kPopconfirmEvents[] = {
    { "onConfirm", "void()", "", "点确认：先回调再收起面板" },
    { "onCancel", "void()", "", "点取消：先回调再收起面板" },
    { "onOpenChange", "void(bool open)", "", "每次开合请求都回调，受控时由调用方落地" },
};

const ApiRow kPopconfirmSlots[] = {
    { "trigger", "Slot", "", "触发器内容；任意可点组件（Button / 自定义容器）" },
    { "actions", "void(confirm, cancel)", "", "自定义操作区插槽，接收确认与取消收起回调" },
};

const char* const kPopconfirmTokens[] = { "popover.maxWidth", "space.md", "space.sm", "button.gap", "radius.lg",
                                          "color.border.base", "color.primary", "color.danger", "z.dropdown" };

// ---------------- 虚拟列表 ----------------

constexpr size_t kVirtualRows = 10000;

// 行内容：序号 / 状态 / 归属节点，全部按 index 现算
void virtualListRow(size_t index) {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        StyledText(L"row-" + std::to_wstring(index), makeMono(12.f), Tk::kColorTextSecondary,
                   Mod().fixedWidth(88.f));
        Tag({ .text = index % 3 == 0 ? L"异常" : (index % 3 == 1 ? L"正常" : L"待同步"),
              .type = index % 3 == 0 ? 3 : (index % 3 == 1 ? 1 : 4) });
        StyledText(L"edge-gateway-" + std::to_wstring(index % 64 + 1), makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextRegular);
    });
}

void demoVirtualListRange() {
    auto range = UseState<std::wstring>(L"滚动后这里显示当前发射的行区间");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        VirtualList({ .itemCount = kVirtualRows,
                      .itemSize = 34.f,
                      .gap = 4.f,
                      .overscan = 3,
                      .item = virtualListRow,
                      .onVisibleRange = [range](size_t first, size_t last) {
                          range.set(L"可视区间 [" + std::to_wstring(first) + L", " + std::to_wstring(last) +
                                    L")　本次发射 " + std::to_wstring(last - first) + L" 行");
                      } },
                    Mod().fixedHeight(240.f));
        StyledText(range.get(), makeMono(11.5f), Tk::kColorTextPlaceholder);
    });
}

void demoVirtualListApi() {
    auto api = UseState<VirtualListProps::Api>(VirtualListProps::Api{});
    auto count = UseState(kVirtualRows);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"跳到第 5000 行", .onClick = [api] { api.peek().scrollToIndex(5000); } });
            Button({ .label = L"回到顶部", .onClick = [api] { api.peek().scrollTo(0.f); } });
            Button({ .label = count.get() == 0 ? L"恢复 10000 行" : L"清空数据",
                     .onClick = [count] { count.set(count.get() == 0 ? kVirtualRows : 0); } });
        });
        VirtualList({ .itemCount = count.get(),
                      .itemSize = 32.f,
                      .item = virtualListRow,
                      .empty = [] {
                          Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                              Icon({ .size = 22.f, .name = L"inbox" });
                              Text(TextProps{ .content = L"itemCount 为 0：只剩空态插槽",
                                              .color = Tk::kColorTextPlaceholder });
                          });
                      },
                      .onReady = [api](const VirtualListProps::Api& handle) { api.set(handle); } },
                    Mod().fixedHeight(200.f));
        StyledText(count.get() == 0 ? L"itemCount = 0：不发射 Scroll，只显示 empty"
                                    : L"onReady 交付的句柄按内容范围钳制落点",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

const Example kVirtualListExamples[] = {
    { "一万行的可视区间",
      "240px 视口只发射窗口内的行；onVisibleRange 实时回报区间，滚动、行高与缓冲都由组件算。",
      demoVirtualListRange,
      R"cpp(VirtualList({ .itemCount = 10000, .itemSize = 34.f, .gap = 4.f, .overscan = 3,
                  .item = [](size_t index) { /* 按 index 发射该行内容 */ },
                  .onVisibleRange = [range](size_t first, size_t last) {
                      range.set(L"[" + std::to_wstring(first) + L", " + std::to_wstring(last) + L")");
                  } },
                Mod().fixedHeight(240.f));   // 高度决定可视行数
)cpp" },
    { "命令式滚动与空态",
      "onReady 交付 scrollTo / scrollToIndex；itemCount 归零时只剩 empty 插槽。", demoVirtualListApi,
      R"cpp(auto api = UseState<VirtualListProps::Api>(VirtualListProps::Api{});
auto count = UseState<size_t>(10000);   // 改 0 看空态
VirtualList({ .itemCount = count.get(), .itemSize = 32.f,
              .item = [](size_t index) { /* 行内容 */ },
              .empty = [] { Text(L"没有可显示的行"); },
              .onReady = [api](const VirtualListProps::Api& handle) { api.set(handle); } },
            Mod().fixedHeight(200.f));
Button({ .label = L"跳到第 5000 行", .onClick = [api] { api.peek().scrollToIndex(5000); } });
Button({ .label = L"回到顶部", .onClick = [api] { api.peek().scrollTo(0.f); } });
)cpp" },
};

const ApiRow kVirtualListProps[] = {
    { "itemCount", "size_t", "0", "行数；0 时只显示 empty，不发射 Scroll" },
    { "itemSize", "float", "32", "固定行高；<=0 取 table.row.height（不做逐行测量）" },
    { "gap", "float", "0", "行间距，不算进行高" },
    { "overscan", "int", "2", "视口上下各多发射的行数（滚轮缓冲）" },
    { "offset", "float", "-1", "滚动偏移；>=0 受控（须在 onScroll 回写），<0 由组件维护" },
    { "item", "function<void(size_t)>", "空", "可视行内容工厂，只对窗口内的行走一次" },
    { "showBar", "bool", "true", "是否画滚动条" },
    { "empty", "Slot", "空", "0 行时的空态；缺省显示 Locale::noData" },
};

const ApiRow kVirtualListEvents[] = {
    { "onScroll", "void(float offset)", "", "滚动偏移变化；受控模式下必须回写 offset" },
    { "onVisibleRange", "void(size_t first, size_t last)", "", "可视区间变化（尾下标不含），区间不变不重复上报" },
    { "onReady", "void(const Api& api)", "", "首次挂载交付 scrollTo / scrollToIndex，卸载后失效" },
};

const ApiRow kVirtualListSlots[] = {
    { "empty", "Slot", "", "0 行时的空态内容，容器自己撑满可用区" },
};

const char* const kVirtualListTokens[] = { "table.row.height", "space.xs", "font.size.xs", "color.text.regular",
                                           "color.text.placeholder", "color.bg.hover" };

}  // namespace

void RegisterAdditionsInteraction(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "menu",
                               .group = "导航",
                               .title = "菜单",
                               .desc = "数据驱动的侧边 / 顶栏导航：子菜单、分组、折叠图标模式与唯一展开。",
                               .intro = "菜单树由 MenuItem 描述：children 非空即子菜单，group 为真时把 children 渲染成"
                                        "带标题的分组。选中项由 activeKey 受控，点击只回调 onSelect；子菜单开合由组件内部"
                                        "维护，onOpenChange 只做通知。",
                               .points = "两种方向：mode 取 Vertical / Horizontal，横排一级项溢出时沿主轴滚动\n"
                                         "折叠导航：collapse 只显图标（64 DIP），悬停 120ms 出名称浮层\n"
                                         "唯一展开：uniqueOpened 让同级只保留一个打开的子菜单\n"
                                         "键位：↑↓ 移动，→ 展开或进子菜单，← 收起，Enter / Space 触发\n"
                                         "数据即结构：子菜单与分组都写在 items 里，不额外发射容器组件",
                               .examples = kMenuExamples,
                               .exampleCount = std::size(kMenuExamples),
                               .props = kMenuProps,
                               .propCount = std::size(kMenuProps),
                               .events = kMenuEvents,
                               .eventCount = std::size(kMenuEvents),
                               .tokens = kMenuTokens,
                               .tokenCount = std::size(kMenuTokens),
                               .status = "新增" });

    out->push_back(DocSection{ .id = "splitter",
                               .group = "基础",
                               .title = "分栏",
                               .desc = "可拖分栏：像素尺寸、拖拽相邻两栏、双击分隔条折叠与恢复。",
                               .intro = "面板按顺序声明，分隔条由分栏自己发射在相邻两栏之间；尺寸以像素记，0 表示自动"
                                        "并参与剩余空间均分。建议至少留一栏自动：全部写死像素时容器剩余空间不会被占用。",
                               .points = "受控与非受控：sizes 非空即受控，拖动只经 onResize 回调，由调用方回写\n"
                                         "双向钳制：SplitterPanel 的 min / max 同时约束拖动两侧\n"
                                         "双击折叠：collapsible 的面板在双击相邻分隔条时折叠，折叠会卸载内容\n"
                                         "方向：direction 取 Horizontal 左右分栏 / Vertical 上下分栏",
                               .examples = kSplitterExamples,
                               .exampleCount = std::size(kSplitterExamples),
                               .props = kSplitterProps,
                               .propCount = std::size(kSplitterProps),
                               .events = kSplitterEvents,
                               .eventCount = std::size(kSplitterEvents),
                               .tokens = kSplitterTokens,
                               .tokenCount = std::size(kSplitterTokens),
                               .status = "新增" });

    out->push_back(DocSection{ .id = "input-number",
                               .group = "表单",
                               .title = "数字输入",
                               .desc = "数字输入：步进、区间钳制、精度与自定义格式化 / 解析。",
                               .intro = "文本编辑复用 Input：聚焦期间是草稿，失焦或 Enter 才解析、规范化并回调 onChange；"
                                        "↑↓ / PageUp / PageDown 与步进按钮走同一条路径。",
                               .points = "规范化顺序：step 对齐（stepStrictly）→ 精度舍入 → min / max 钳制\n"
                                         "精度：precision < 0 时按 step 的小数位数推断（上限 6 位）\n"
                                         "按钮位置：controlsPosition 取 Right（上下叠放）/ Both（左减右加）\n"
                                         "格式与解析：formatter / parser 成对使用，parser 返回 NaN 表示解析失败并回滚\n"
                                         "清空：文本被清空并提交时写入 valueOnClear",
                               .examples = kInputNumberExamples,
                               .exampleCount = std::size(kInputNumberExamples),
                               .props = kInputNumberProps,
                               .propCount = std::size(kInputNumberProps),
                               .events = kInputNumberEvents,
                               .eventCount = std::size(kInputNumberEvents),
                               .tokens = kInputNumberTokens,
                               .tokenCount = std::size(kInputNumberTokens),
                               .status = "新增" });

    out->push_back(DocSection{ .id = "rate",
                               .group = "表单",
                               .title = "评分",
                               .desc = "评分：整星 / 半星、悬停预览、清零、分档文案与颜色。",
                               .intro = "星条按 max 发射，悬停即预览可点分值；点击写入、再点当前值清零（clearable）。"
                                        "组件是受控的：value 由调用方持有，交互只回调 onChange。",
                               .points = "半星：allowHalf 打开后按每颗星左半边取 0.5 粒度\n"
                                         "文案：showText 时按 ceil(value) - 1 从 texts 取一档\n"
                                         "分色：colors 按星的序号分档，越界取最后一档\n"
                                         "键盘：←↓ 减一档，→↑ 加一档，Home 归零，End 拉满",
                               .examples = kRateExamples,
                               .exampleCount = std::size(kRateExamples),
                               .props = kRateProps,
                               .propCount = std::size(kRateProps),
                               .events = kRateEvents,
                               .eventCount = std::size(kRateEvents),
                               .tokens = kRateTokens,
                               .tokenCount = std::size(kRateTokens),
                               .status = "新增" });

    out->push_back(DocSection{ .id = "notification",
                               .group = "反馈",
                               .title = "通知",
                               .desc = "角落堆叠的通知卡片：类型图标、自动关闭与底部剩余时间进度条。",
                               .intro = "受控组件：open 为真时挂载到窗口角落，onClose 由调用方把 open 置回 false；"
                                        "duration < 0 取 message.duration，0 表示不自动关闭。多条约角时需要调用方按堆叠"
                                        "序号传 offset，组件不维护队列。",
                               .points = "四个角：position 取 TopRight / TopLeft / BottomRight / BottomLeft\n"
                                         "自动关闭：duration > 0 由组件计时并回调 onClose，Esc 同样关闭\n"
                                         "进度条：showProgress 需 duration > 0，底边随剩余时间收缩\n"
                                         "堆叠：offset 叠加在角落留白上，调用方按序号递增",
                               .examples = kNotificationExamples,
                               .exampleCount = std::size(kNotificationExamples),
                               .props = kNotificationProps,
                               .propCount = std::size(kNotificationProps),
                               .events = kNotificationEvents,
                               .eventCount = std::size(kNotificationEvents),
                               .tokens = kNotificationTokens,
                               .tokenCount = std::size(kNotificationTokens),
                               .status = "新增" });

    out->push_back(DocSection{ .id = "popconfirm",
                               .group = "反馈",
                               .title = "气泡确认",
                               .desc = "气泡确认：在触发器旁弹出标题与确认 / 取消按钮的二次确认。",
                               .intro = "Popover + Button 的组合：确认与取消都先回调再收起（受控时由 onOpenChange 落地）；"
                                        "面板宽度按标题与按钮行自适应，按钮右对齐。",
                               .points = "危险操作：danger 为真时确认按钮改危险色\n"
                                         "受控开合：open 非空时面板开合以它为准，指针须在组件存活期内有效\n"
                                         "禁用：disabled 为真时不弹面板，触发器照常工作\n"
                                         "定位：placement 默认压在触发器上方，越界自动翻转",
                               .examples = kPopconfirmExamples,
                               .exampleCount = std::size(kPopconfirmExamples),
                               .props = kPopconfirmProps,
                               .propCount = std::size(kPopconfirmProps),
                               .events = kPopconfirmEvents,
                               .eventCount = std::size(kPopconfirmEvents),
                               .slots = kPopconfirmSlots,
                               .slotCount = std::size(kPopconfirmSlots),
                               .tokens = kPopconfirmTokens,
                               .tokenCount = std::size(kPopconfirmTokens),
                               .status = "新增" });

    out->push_back(DocSection{ .id = "virtual-list",
                               .group = "数据",
                               .title = "虚拟列表",
                               .desc = "固定行高的虚拟列表：只发射可视行，万行数据只影响占位高度。",
                               .intro = "视口高度在绘制期回写，可视窗口按 offset 与 overscan 计算；行内容只对可视行调用"
                                        "item，行容器是固定高度的 Row。受控：offset >= 0 时由调用方持有偏移并在 onScroll"
                                        "回写，其余情况组件自己维护。",
                               .points = "0 行只显示 empty 插槽（缺省取 Locale::noData）\n"
                                         "行高必须由数据侧给定：itemSize <= 0 取 table.row.height，不做逐行测量\n"
                                         "可视区间：onVisibleRange 只在区间变化时上报，尾下标不含\n"
                                         "命令句柄：onReady 交付 scrollTo / scrollToIndex，落点按内容范围钳制\n"
                                         "行身份：窗口滚动时同一行复用同一节点，行内状态不因位移重建",
                               .examples = kVirtualListExamples,
                               .exampleCount = std::size(kVirtualListExamples),
                               .props = kVirtualListProps,
                               .propCount = std::size(kVirtualListProps),
                               .events = kVirtualListEvents,
                               .eventCount = std::size(kVirtualListEvents),
                               .slots = kVirtualListSlots,
                               .slotCount = std::size(kVirtualListSlots),
                               .tokens = kVirtualListTokens,
                               .tokenCount = std::size(kVirtualListTokens),
                               .status = "新增" });
}

}  // namespace showcase
