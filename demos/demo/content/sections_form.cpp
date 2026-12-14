// 组件规范 · 表单组：输入框 / 多行文本 / 选择器 / 多选框 / 单选框 / 开关 / 滑块 / 表单 / 分段控制器。
// 约定：控件全部受控（value + onChange），示例完整覆盖 Element Plus 对标演示用例与 API 表。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <cwctype>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace showcase {
namespace {

void note(const std::wstring& text) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.lineHeight = 0.f;
    Text(TextProps{ .content = text, .color = Tk::kColorTextSecondary, .wrap = true, .fontSpec = &font });
}

std::wstring joinValues(const std::vector<std::wstring>& values, const wchar_t* sep) {
    if (values.empty()) return L"（空）";
    std::wstring out;
    for (const auto& v : values) {
        if (!out.empty()) out += sep;
        out += v;
    }
    return out;
}

// ---------------- 输入框 ----------------

void demoInputControlled() {
    auto name = UseState<std::wstring>(L"elcpp");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(260.f), [&] {
        Input({ .value = name.get(), .placeholder = L"请输入项目名（可清空）",
                .onChange = [name](std::wstring v) { name.set(std::move(v)); },
                .clearable = true, .prefixIcon = L"search" });
        note(L"当前值：" + name.get());
    });
}

void demoInputStates() {
    auto password = UseState<std::wstring>(L"123456");
    auto bio = UseState<std::wstring>(L"win2d");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(260.f), [&] {
        Input({ .value = password.get(), .placeholder = L"密码（点右侧眼睛可切换明文）", .password = true,
                .maxLength = 16, .onChange = [password](std::wstring v) { password.set(std::move(v)); },
                .showPassword = true, .prefixIcon = L"lock" });
        Input({ .value = bio.get(), .placeholder = L"带字数上限与清空", .maxLength = 20,
                .onChange = [bio](std::wstring v) { bio.set(std::move(v)); },
                .clearable = true, .showWordLimit = true });
        Input({ .value = L"只读：可选中复制", .readonly = true });
        Input({ .value = L"禁用状态", .disabled = true });
    });
}

void demoInputEvents() {
    auto text = UseState<std::wstring>(L"");
    auto focusCount = UseState(0);
    auto blurCount = UseState(0);
    auto clearCount = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(300.f), [&] {
        Input({ .value = text.get(), .placeholder = L"点进来、点出去，再点右侧清空",
                .onChange = [text](std::wstring v) { text.set(std::move(v)); },
                .clearable = true,
                .onFocus = [focusCount] { focusCount.set(focusCount.peek() + 1); },
                .onBlur = [blurCount] { blurCount.set(blurCount.peek() + 1); },
                .onClear = [clearCount] { clearCount.set(clearCount.peek() + 1); } });
        note(L"聚焦 " + std::to_wstring(focusCount.get()) + L" 次 · 失焦 " +
             std::to_wstring(blurCount.get()) + L" 次 · 清空 " + std::to_wstring(clearCount.get()) + L" 次");
    });
}

void demoInputSlotsAndComposite() {
    auto price = UseState<std::wstring>(L"12800");
    auto site = UseState<std::wstring>(L"antigravity");
    auto proto = UseState<std::wstring>(L"https://");
    static const std::vector<SelectOption> kProtos = {
        { L"https://", L"https://" }, { L"http://", L"http://" },
    };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(380.f), [&] {
        Input({ .value = price.get(), .placeholder = L"请输入金额",
                .onChange = [price](std::wstring v) { price.set(std::move(v)); },
                .prefix = [] { Text(TextProps{ .content = L"¥", .color = Tk::kColorTextSecondary }); },
                .suffix = [price] {
                    Button({ .label = L"重置", .type = ButtonType::Text, .size = ControlSize::Sm,
                             .onClick = [price] { price.set(L"12800"); } });
                },
                .formatter = [](std::wstring_view raw) {
                    if (raw.empty()) return std::wstring{};
                    std::wstring digits;
                    for (wchar_t ch : raw) {
                        if (ch >= L'0' && ch <= L'9') digits.push_back(ch);
                    }
                    if (digits.empty()) return std::wstring(raw);
                    std::wstring out;
                    for (size_t i = 0; i < digits.size(); ++i) {
                        if (i > 0 && ((digits.size() - i) % 3) == 0) out.push_back(L',');
                        out.push_back(digits[i]);
                    }
                    return out;
                },
                .parser = [](std::wstring_view disp) {
                    std::wstring out;
                    for (wchar_t ch : disp) {
                        if (ch != L',') out.push_back(ch);
                    }
                    return out;
                } });
        Input({ .value = site.get(), .placeholder = L"站点域名",
                .onChange = [site](std::wstring v) { site.set(std::move(v)); },
                .clearable = true,
                .prepend = [proto] {
                    Select({ .value = proto.get(), .options = &kProtos,
                             .onChange = [proto](std::wstring v) { proto.set(std::move(v)); } },
                           Mod().fixedWidth(96.f));
                },
                .append = [] {
                    Text(TextProps{ .content = L".com", .color = Tk::kColorTextSecondary },
                         Mod().padding(Edges{ 10.f, 0.f, 10.f, 0.f }));
                } });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [] {
            Input({ .value = L"Sm 尺寸", .size = ControlSize::Sm }, Mod().fixedWidth(110.f));
            Input({ .value = L"Md 默认", .size = ControlSize::Md }, Mod().fixedWidth(110.f));
            Input({ .value = L"Lg 尺寸", .size = ControlSize::Lg }, Mod().fixedWidth(110.f));
        });
        note(L"复合网址：" + proto.get() + site.get() + L".com · 金额原始值 " + price.get());
    });
}

// ---------------- 多行文本 ----------------

void demoTextarea() {
    auto text = UseState<std::wstring>(L"");
    auto resizable = UseState<std::wstring>(L"拖动右下角可自由调整高度与宽度");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(340.f), [&] {
        Input({ .value = text.get(), .placeholder = L"三行起步、六行封顶，字数统计置于外部右下角",
                .maxLength = 120, .multiline = true, .minLines = 3, .maxLines = 6,
                .onChange = [text](std::wstring v) { text.set(std::move(v)); },
                .showWordLimit = true,
                .wordLimitOutside = true });
        Input({ .value = resizable.get(), .placeholder = L"支持垂直/双向拖拽缩放",
                .maxLength = 200, .multiline = true, .minLines = 2, .maxLines = 5,
                .onChange = [resizable](std::wstring v) { resizable.set(std::move(v)); },
                .showWordLimit = true,
                .resize = InputResize::Both });
        note(L"已输入 " + std::to_wstring(text.get().size()) + L" / 120 个字符");
    });
}

// ---------------- 选择器 ----------------

static const std::vector<SelectOption> kInstancePool = {
    { L"杭州三区 · 网关", L"cn-hz-gw" },   { L"杭州三区 · 缓存", L"cn-hz-cache" },
    { L"上海一区 · 网关", L"cn-sh-gw" },   { L"上海一区 · 队列", L"cn-sh-mq" },
    { L"北京一区 · 网关", L"cn-bj-gw" },   { L"深圳一区 · 网关", L"cn-sz-gw" },
    { L"新加坡 · 网关", L"ap-sg-gw" },     { L"法兰克福 · 网关", L"eu-de-gw" },
};

bool containsFold(std::wstring_view text, std::wstring_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > text.size()) return false;
    for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && std::towlower(text[i + k]) == std::towlower(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

std::vector<SelectOption> searchInstances(const std::wstring& query) {
    std::vector<SelectOption> hits;
    for (const SelectOption& option : kInstancePool) {
        if (containsFold(option.label, query) || option.value.rfind(query, 0) == 0) hits.push_back(option);
    }
    return hits;
}

void demoSelect() {
    auto role = UseState<std::wstring>(L"admin");
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Select({ .value = role.get(), .options = &sampleRoles(),
                 .onChange = [role](std::wstring v) { role.set(std::move(v)); },
                 .clearable = true, .size = ControlSize::Sm },
               Mod().fixedWidth(150.f));
        Select({ .value = role.get(), .options = &sampleRoles(),
                 .onChange = [role](std::wstring v) { role.set(std::move(v)); },
                 .clearable = true },
               Mod().fixedWidth(170.f));
        Select({ .value = role.get(), .options = &sampleRoles(),
                 .onChange = [role](std::wstring v) { role.set(std::move(v)); },
                 .clearable = true, .size = ControlSize::Lg },
               Mod().fixedWidth(180.f));
        note(L"选中：" + (role.get().empty() ? L"(未选)" : role.get()));
    });
}

void demoSelectFilter() {
    static const std::vector<SelectOption> kMultiOpts = {
        { L"华东节点", L"cn-east" },
        { L"华北节点", L"cn-north" },
        { L"华南节点", L"cn-south" },
        { L"新加坡 (维护中)", L"ap-sg", true },
        { L"法兰克福", L"eu-de" },
    };
    auto picked = UseState<std::wstring>(L"");
    auto multi = UseState<std::vector<std::wstring>>({ L"cn-east", L"cn-north" });
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Select({ .value = picked.get(), .options = &sampleRoles(), .filterable = true,
                     .placeholder = L"输入以过滤", .onChange = [picked](std::wstring v) { picked.set(std::move(v)); },
                     .clearable = true },
                   Mod().fixedWidth(180.f));
            Select({ .value = L"", .options = &sampleRoles(), .disabled = true, .placeholder = L"禁用" },
                   Mod().fixedWidth(110.f));
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Select({ .options = &kMultiOpts, .placeholder = L"多选节点", .clearable = true,
                     .multiple = true, .values = multi.get(),
                     .onChangeMultiple = [multi](std::vector<std::wstring> v) { multi.set(std::move(v)); } },
                   Mod().fixedWidth(280.f));
            note(L"已选 " + std::to_wstring(multi.get().size()) + L" 项");
        });
    });
}

void demoSelectRemoteMulti() {
    auto options = UseState<std::vector<SelectOption>>(kInstancePool);
    auto picked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"cn-hz-gw", L"cn-sh-gw", L"cn-bj-gw" });
    auto loading = UseState(false);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Select({ .options = &options.get(),
                 .placeholder = L"搜索实例，或输入新名字回车创建",
                 .clearable = true,
                 .multiple = true,
                 .collapseTags = true,
                 .values = picked.get(),
                 .onChangeMultiple = [picked](std::vector<std::wstring> next) { picked.set(std::move(next)); },
                 .emptyText = L"没有匹配的实例",
                 .remote = true,
                 .remoteMethod = [options, loading](std::wstring query) {
                     loading.set(true);
                     postDelayed(0.3, [options, loading, query] {
                         if (!options.valid()) return;
                         options.set(searchInstances(query));
                         loading.set(false);
                     });
                 },
                 .debounceMs = 250,
                 .loading = loading.get(),
                 .loadingText = L"正在检索实例…",
                 .multipleLimit = 5,
                 .maxCollapseTags = 2,
                 .allowCreate = true,
                 .createText = L"新建",
                 .itemSlot = [](size_t, const SelectOption& option) {
                     Row(Mod().fixedHeight(Tok::number(Tk::kSelectOptionHeight))
                             .alignItems(Align::Center).gapSize(Tok::number(Tk::kSpaceSm)),
                         [&] {
                             Box(Mod().fixedWidth(6.f).fixedHeight(6.f).radius(3.f)
                                     .background(Tok::color(Tk::kColorSuccess)));
                             StyledText(option.label, makeFont(Tk::kFontSizeBase), Tk::kColorTextPrimary);
                             StyledText(option.value, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                         });
                     return true;
                 },
                 .header = [] {
                     FontSpec f = Tok::font(Tk::kFontBase);
                     f.size = Tok::number(Tk::kFontSizeXs);
                     f.lineHeight = 0.f;
                     Text(TextProps{ .content = L"远程筛选与自定义条目 · +N 悬停可预览全部已选",
                                     .color = Tk::kColorTextPlaceholder, .fontSpec = &f },
                          Mod().padding(Edges{ 8.f, 4.f, 8.f, 4.f }));
                 },
                 .footer = [picked] {
                     Button({ .label = L"清空已选", .type = ButtonType::Text, .size = ControlSize::Sm,
                              .onClick = [picked] { picked.set(std::vector<std::wstring>{}); } });
                 },
                 .collapseTagsTooltip = true },
               Mod().fixedWidth(340.f));
        note(L"已选 " + std::to_wstring(picked.get().size()) + L" / 5 项：" + joinValues(picked.get(), L"、"));
    });
}

void demoSelectGroups() {
    static const std::vector<SelectOptionGroup> kRegions = {
        { L"华东", { { L"上海一区", L"cn-sh" }, { L"杭州二区", L"cn-hz" } } },
        { L"华北", { { L"北京一区", L"cn-bj" }, { L"张家口节点", L"cn-zjk" } } },
        { L"海外（维护）", { { L"新加坡", L"ap-sg" }, { L"法兰克福", L"eu-de" } }, true },
    };
    auto picked = UseState<std::wstring>(L"");
    auto opens = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Select({ .value = picked.get(), .filterable = true, .placeholder = L"分组选项（海外整组禁用）",
                 .onChange = [picked](std::wstring v) { picked.set(std::move(v)); },
                 .clearable = true, .groups = &kRegions,
                 .filterMethod = [](const SelectOption& option, std::wstring_view query) {
                     if (query.size() > option.value.size()) return false;
                     for (size_t i = 0; i < query.size(); ++i) {
                         if (std::towlower(option.value[i]) != std::towlower(query[i])) return false;
                     }
                     return true;
                 },
                 .onVisibleChange = [opens](bool) { opens.set(opens.peek() + 1); } },
               Mod().fixedWidth(260.f));
        note(L"开合 " + std::to_wstring(opens.get()) + L" 次");
    });
}

void demoSelectVirtualized() {
    static const std::vector<SelectOption> kBigData = [] {
        std::vector<SelectOption> out;
        out.reserve(10000);
        for (int i = 0; i < 10000; ++i) {
            out.push_back({ L"虚拟节点 instance-" + std::to_wstring(i + 1), L"node-" + std::to_wstring(i + 1) });
        }
        return out;
    }();
    auto picked = UseState<std::wstring>(L"node-420");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Select({ .value = picked.get(),
                 .options = &kBigData,
                 .filterable = true,
                 .placeholder = L"万级数据源虚拟滚动（Select V2）",
                 .onChange = [picked](std::wstring v) { picked.set(std::move(v)); },
                 .clearable = true,
                 .virtualThreshold = 100 },
               Mod().fixedWidth(280.f));
        note(L"当前 10,000 条记录 · O(N) 采样测宽 + 按视口虚拟渲染 · 值 " + picked.get());
    });
}

// ---------------- 多选框 ----------------

static const std::vector<ToggleOption> kPermissionOptions = {
    { L"read", L"只读" },
    { L"write", L"写入" },
    { L"admin", L"管理员", true },
};

void demoCheckbox() {
    static const std::vector<std::wstring> kCities = { L"上海", L"北京", L"广州", L"深圳" };
    auto checkedCities = UseState<std::vector<std::wstring>>({ L"上海", L"北京" });
    const size_t cnt = checkedCities.get().size();
    const bool allChecked = cnt == kCities.size();
    const bool isIndet = cnt > 0 && cnt < kCities.size();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Checkbox({ .checked = allChecked,
                   .indeterminate = isIndet,
                   .label = L"全选城市（indeterminate 中间态联动）",
                   .onChange = [checkedCities](bool checkAll) {
                       checkedCities.set(checkAll ? kCities : std::vector<std::wstring>{});
                   } });
        CheckboxGroup({ .values = checkedCities.get(),
                        .onChange = [checkedCities](std::vector<std::wstring> v) { checkedCities.set(std::move(v)); } },
                      Mod(), [&] {
                          for (const auto& c : kCities) Checkbox({ .label = c, .value = c });
                      });
        Checkbox({ .checked = false, .disabled = true, .label = L"禁用勾选" });
    });
}

void demoCheckboxGroup() {
    auto picked = UseState<std::vector<std::wstring>>({ L"logs" });
    auto perms = UseState<std::vector<std::wstring>>({ L"read" });
    auto permsButton = UseState<std::vector<std::wstring>>({ L"write" });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        CheckboxGroup({ .values = picked.get(), .min = 1, .max = 2,
                        .onChange = [picked](std::vector<std::wstring> v) { picked.set(std::move(v)); } },
                      Mod(), [&] {
                          Checkbox({ .label = L"访问日志", .value = L"logs" });
                          Checkbox({ .label = L"指标", .value = L"metrics" });
                          Checkbox({ .label = L"链路", .value = L"traces" });
                      });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
            CheckboxGroup({ .values = perms.get(),
                            .onChange = [perms](std::vector<std::wstring> next) { perms.set(std::move(next)); },
                            .options = &kPermissionOptions,
                            .border = true });
            CheckboxGroup({ .values = permsButton.get(),
                            .onChange = [permsButton](std::vector<std::wstring> next) {
                                permsButton.set(std::move(next));
                            },
                            .options = &kPermissionOptions,
                            .size = ControlSize::Sm,
                            .style = CheckboxStyle::Button });
        });
        note(L"数量限制 [1, 2]：已选 " + std::to_wstring(picked.get().size()) +
             L" 项 · 带框/按钮风格由 CheckboxGroup 下发");
    });
}

// ---------------- 单选框 ----------------

static const std::vector<ToggleOption> kPlanOptions = {
    { L"month", L"按月订阅" },
    { L"year", L"按年订阅" },
    { L"once", L"一次性买断" },
};

void demoRadio() {
    auto channel = UseState(0);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center), [&] {
        Radio({ .checked = channel.get() == 0, .label = L"站内信", .onChange = [channel] { channel.set(0); } });
        Radio({ .checked = channel.get() == 1, .label = L"邮件", .onChange = [channel] { channel.set(1); } });
        Radio({ .checked = channel.get() == 2, .label = L"短信", .onChange = [channel] { channel.set(2); } });
        Radio({ .checked = false, .disabled = true, .label = L"已停用" });
    });
}

void demoRadioGroup() {
    auto size = UseState<std::wstring>(L"md");
    auto plan = UseState<std::wstring>(L"month");
    auto planButton = UseState<std::wstring>(L"once");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
            RadioGroup({ .value = size.get(),
                         .onChange = [size](std::wstring v) { size.set(std::move(v)); } },
                       Mod(), [&] {
                           Radio({ .label = L"小", .value = L"sm" });
                           Radio({ .label = L"中", .value = L"md" });
                           Radio({ .label = L"大", .value = L"lg" });
                       });
            note(L"方向键可在组内漫游切换 · 当前 " + size.get());
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
            RadioGroup({ .value = plan.get(),
                         .onChange = [plan](std::wstring next) { plan.set(std::move(next)); },
                         .options = &kPlanOptions,
                         .border = true });
            RadioGroup({ .value = planButton.get(),
                         .onChange = [planButton](std::wstring next) { planButton.set(std::move(next)); },
                         .options = &kPlanOptions,
                         .size = ControlSize::Sm,
                         .style = RadioStyle::Button,
                         .direction = Orientation::Vertical });
        });
    });
}

// ---------------- 开关 ----------------

void demoSwitch() {
    auto enabled = UseState(true);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Switch({ .checked = enabled.get(), .onChange = [enabled](bool v) { enabled.set(v); } });
        note(enabled.get() ? L"已开启" : L"已关闭");
        Switch({ .checked = false, .disabled = true });
    });
}

void demoSwitchTextAndCustom() {
    auto shipping = UseState(true);
    auto inlineOn = UseState(false);
    auto themed = UseState(true);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center).wrapItems(true), [&] {
            Switch({ .checked = shipping.get(),
                     .onChange = [shipping](bool v) { shipping.set(v); },
                     .activeText = L"按月付费", .inactiveText = L"按年付费" });
            Switch({ .checked = inlineOn.get(),
                     .onChange = [inlineOn](bool v) { inlineOn.set(v); },
                     .activeText = L"ON", .inactiveText = L"OFF", .inlinePrompt = true });
            Switch({ .checked = true, .activeText = L"同步中", .inactiveText = L"同步中", .loading = true });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center).wrapItems(true), [&] {
            Switch({ .checked = themed.get(), .onChange = [themed](bool on) { themed.set(on); },
                     .size = ControlSize::Sm, .activeIcon = L"check", .inactiveIcon = L"close" });
            Switch({ .checked = themed.get(), .onChange = [themed](bool on) { themed.set(on); },
                     .size = ControlSize::Lg, .activeIcon = L"check", .inactiveIcon = L"close",
                     .activeColor = Tk::kColorSuccess, .inactiveColor = Tk::kColorBgActive,
                     .borderColor = Tk::kColorSuccess, .width = 60.f });
            note(L"双侧外置标签 / 轨道内字 / 滑块动作图标 / 自定义配色与宽度");
        });
    });
}

void demoSwitchGuard() {
    auto value = UseState(false);
    auto locked = UseState(true);
    auto blocked = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
            Switch({ .checked = value.get(),
                     .onChange = [value](bool v) { value.set(v); },
                     .beforeChange = [locked, blocked](bool) {
                         if (!locked.peek()) return true;
                         blocked.set(blocked.peek() + 1);
                         return false;
                     } });
            Checkbox({ .checked = locked.get(), .label = L"锁定（勾上时点击被拦截）",
                       .onChange = [locked](bool v) { locked.set(v); } });
        });
        note(L"已拦截 " + std::to_wstring(blocked.get()) + L" 次 · 当前" +
             (value.get() ? std::wstring(L"已开启") : std::wstring(L"已关闭")));
    });
}

// ---------------- 滑块 ----------------

static const std::vector<SliderMark> kLatencyMarks = {
    { 0.f, L"0°C" },
    { 37.f, L"37°C" },
    { 100.f, L"100°C" },
};

void demoSliderSingle() {
    auto value = UseState(40.f);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(420.f), [&] {
        Slider({ .value = value.get(), .min = 0.f, .max = 100.f, .step = 1.f,
                 .onChange = [value](float v, float) { value.set(v); },
                 .showInput = true, .tooltip = SliderTooltip::Hover, .showInputControls = true },
               Mod().fillMaxWidth());
        note(L"showInput + InputNumber 双向同步 · Hover 悬停提示只在交互时挂浮层");
    });
}

void demoSliderRangeAndMarks() {
    auto low = UseState(20.f);
    auto high = UseState(70.f);
    auto markVal = UseState(37.f);
    auto concurrency = UseState(4.f);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXl)).alignItems(Align::Start).wrapItems(true), [&] {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(360.f), [&] {
                Slider({ .value = low.get(), .min = 0.f, .max = 100.f, .step = 5.f, .range = true,
                         .valueEnd = high.get(),
                         .onChange = [low, high](float a, float b) { low.set(a); high.set(b); },
                         .showStops = true, .tooltip = SliderTooltip::Hover });
                note(L"双端范围 [" + std::to_wstring(static_cast<int>(low.get())) + L", " +
                     std::to_wstring(static_cast<int>(high.get())) + L"] · 支持 Space/Enter 切活动滑块");

                Slider({ .value = markVal.get(), .min = 0.f, .max = 100.f, .step = 1.f,
                         .onChange = [markVal](float v, float) { markVal.set(v); },
                         .marks = &kLatencyMarks, .tooltip = SliderTooltip::Always,
                         .formatTooltip = [](float v) { return std::to_wstring(static_cast<int>(v)) + L"°C"; },
                         .restrictToMarks = true });
                note(L"restrictToMarks 吸附固定刻度，点击下方刻度文本也可快速跳转");
            });
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                Slider({ .value = concurrency.get(), .min = 0.f, .max = 16.f, .step = 1.f,
                         .onChange = [concurrency](float v, float) { concurrency.set(v); },
                         .vertical = true, .showStops = true, .tooltip = SliderTooltip::Hover },
                       Mod().fixedHeight(140.f));
                note(L"竖排 " + std::to_wstring(static_cast<int>(concurrency.get())));
            });
        });
    });
}

// ---------------- 表单 ----------------

void demoForm() {
    auto name = UseState<std::wstring>(L"");
    auto email = UseState<std::wstring>(L"");
    Form({ .labelWidth = 72.f, .labelAlign = Align::End }, Mod().fixedWidth(360.f), [&] {
        FormItem({ .label = L"用户名" }, [&] {
            Input({ .value = name.get(), .placeholder = L"请输入用户名",
                    .onChange = [name](std::wstring v) { name.set(std::move(v)); } });
        });
        FormItem({ .label = L"邮箱" }, [&] {
            Input({ .value = email.get(), .placeholder = L"name@example.com",
                    .onChange = [email](std::wstring v) { email.set(std::move(v)); } });
        });
    });
}

void demoFormError() {
    auto name = UseState<std::wstring>(L"");
    Form({ .labelWidth = 72.f, .labelAlign = Align::End }, Mod().fixedWidth(360.f), [&] {
        FormItem({ .label = L"用户名", .error = name.get().empty() ? L"用户名不能为空" : L"" }, [&] {
            Input({ .value = name.get(), .placeholder = L"输入任意内容即消除错误",
                    .onChange = [name](std::wstring v) { name.set(std::move(v)); } });
        });
    });
}

const std::vector<FormRule> kServiceRules = {
    { .type = FormRuleType::Required, .message = L"请填写服务名" },
    { .type = FormRuleType::MinLength, .message = L"服务名至少 3 个字符", .minValue = 3.f },
    { .type = FormRuleType::MaxLength, .maxValue = 24.f },
    { .type = FormRuleType::Custom,
      .asyncValidate = [](std::wstring_view val, std::function<void(std::wstring)> done) {
          const std::wstring copy(val);
          postDelayed(0.45, [copy, done = std::move(done)] {
              done(copy == L"admin" ? L"名称 admin 已被系统占用" : std::wstring{});
          });
      } },
};
const std::vector<FormRule> kEmailRules = {
    { .type = FormRuleType::Email },
};
const std::vector<FormRule> kProjectRules = {
    { .type = FormRuleType::Required, .message = L"请填写项目名" },
};

void demoFormRulesAndAsync() {
    auto service = UseState<std::wstring>(L"");
    auto pwd = UseState<std::wstring>(L"");
    auto pwdConfirm = UseState<std::wstring>(L"");
    auto email = UseState<std::wstring>(L"");
    auto message = UseState<std::wstring>(L"");
    auto passed = UseState(true);
    auto form = UseMemo<std::shared_ptr<FormContext>>(0u, [] { return std::make_shared<FormContext>(); });

    static const std::vector<FormRule> kPwdRules = {
        { .type = FormRuleType::Required, .message = L"请输入密码" },
        { .type = FormRuleType::MinLength, .minValue = 6.f },
    };
    const std::vector<FormRule> confirmRules = {
        { .type = FormRuleType::Required, .message = L"请再次输入密码" },
        { .type = FormRuleType::Custom, .message = L"两次输入密码不一致",
          .modelValidate = [](const FormModel& model) {
              return model.get(L"pwdConfirm") == model.get(L"pwd");
          } },
    };

    FormModel model;
    model.read = [service, pwd, pwdConfirm, email](std::wstring_view field) -> std::wstring {
        if (field == L"service") return service.peek();
        if (field == L"pwd") return pwd.peek();
        if (field == L"pwdConfirm") return pwdConfirm.peek();
        if (field == L"email") return email.peek();
        return {};
    };
    model.write = [service, pwd, pwdConfirm, email](std::wstring_view field, std::wstring val) {
        if (field == L"service") service.set(std::move(val));
        else if (field == L"pwd") pwd.set(std::move(val));
        else if (field == L"pwdConfirm") pwdConfirm.set(std::move(val));
        else if (field == L"email") email.set(std::move(val));
    };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(420.f), [&] {
        Form({ .labelWidth = 84.f, .labelAlign = Align::End,
               .onReady = [form](FormContext ctx) { *form = std::move(ctx); },
               .onValidateResult = [message, passed](bool ok, std::wstring first) {
                   passed.set(ok);
                   message.set(ok ? L"全部规则（含异步唯一性）校验通过" : first);
               },
               .model = model,
               .statusIcon = true },
             Mod(), [&] {
                 FormItem({ .label = L"服务名", .rules = &kServiceRules, .value = service.get(),
                            .field = L"service", .validateTrigger = FormTrigger::Blur }, [&] {
                     Input({ .value = service.get(), .placeholder = L"失焦触发（输入 admin 模拟异步占用）",
                             .onChange = [service](std::wstring v) { service.set(std::move(v)); } });
                 });
                 FormItem({ .label = L"密码", .rules = &kPwdRules, .value = pwd.get(), .field = L"pwd",
                            .validateTrigger = FormTrigger::Change }, [&] {
                     Input({ .value = pwd.get(), .placeholder = L"至少 6 位", .password = true,
                             .onChange = [pwd](std::wstring v) { pwd.set(std::move(v)); } });
                 });
                 FormItem({ .label = L"确认密码", .rules = &confirmRules, .value = pwdConfirm.get(),
                            .field = L"pwdConfirm", .validateTrigger = FormTrigger::Change }, [&] {
                     Input({ .value = pwdConfirm.get(), .placeholder = L"跨字段比对密码", .password = true,
                             .onChange = [pwdConfirm](std::wstring v) { pwdConfirm.set(std::move(v)); } });
                 });
                 FormItem({ .label = L"邮箱", .rules = &kEmailRules, .value = email.get(),
                            .field = L"email", .validateTrigger = FormTrigger::Blur }, [&] {
                     Input({ .value = email.get(), .placeholder = L"name@example.com（可空）",
                             .onChange = [email](std::wstring v) { email.set(std::move(v)); } });
                 });
             });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"提交校验", .type = ButtonType::Primary,
                     .onClick = [form] { if (form->validateAll) form->validateAll(); } });
            Button({ .label = L"重置表单",
                     .onClick = [form, message] {
                         if (form->resetFields) form->resetFields();
                         message.set(L"");
                     } });
            Button({ .label = L"清错", .type = ButtonType::Text,
                     .onClick = [form, message] {
                         if (form->clearValidate) form->clearValidate();
                         message.set(L"");
                     } });
            if (!message.get().empty()) {
                Text(TextProps{ .content = message.get(),
                                .color = passed.get() ? Tk::kColorSuccess : Tk::kColorDanger });
            }
        });
    });
}

void demoFormTop() {
    auto project = UseState<std::wstring>(L"");
    auto sz = UseState<std::wstring>(L"md");
    auto form = UseMemo<std::shared_ptr<FormContext>>(0u, [] { return std::make_shared<FormContext>(); });
    const ControlSize csz = sz.get() == L"sm" ? ControlSize::Sm
                                              : (sz.get() == L"lg" ? ControlSize::Lg : ControlSize::Md);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(360.f), [&] {
        RadioGroup({ .value = sz.get(),
                     .onChange = [sz](std::wstring next) { sz.set(std::move(next)); },
                     .style = RadioStyle::Button },
                   Mod(), [] {
                       Radio({ .label = L"Sm 紧凑", .value = L"sm" });
                       Radio({ .label = L"Md 默认", .value = L"md" });
                       Radio({ .label = L"Lg 宽松", .value = L"lg" });
                   });
        Form({ .onReady = [form](FormContext ctx) { *form = std::move(ctx); },
               .labelPosition = FormLabelPosition::Top, .labelSuffix = L"",
               .size = csz, .requireAsteriskRight = true },
             Mod(), [&] {
                 FormItem({ .label = L"项目名", .rules = &kProjectRules, .value = project.get() }, [&] {
                     Input({ .value = project.get(), .placeholder = L"Form 统一下发 size 到内部控件",
                             .onChange = [project](std::wstring v) { project.set(std::move(v)); } });
                 });
             });
        Button({ .label = L"校验", .size = csz, .onClick = [form] { if (form->validateAll) form->validateAll(); } });
    });
}

void demoFormInline() {
    auto keyword = UseState<std::wstring>(L"");
    auto role = UseState<std::wstring>(L"admin");
    Form({ .inlineMode = true, .labelSuffix = L"" },
         Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
             FormItem({ .label = L"关键字", .required = true }, [&] {
                 Input({ .value = keyword.get(), .placeholder = L"服务名 / 实例 ID",
                         .onChange = [keyword](std::wstring v) { keyword.set(std::move(v)); } },
                       Mod().fixedWidth(180.f));
             });
             FormItem({ .label = L"角色" }, [&] {
                 Select({ .value = role.get(), .options = &sampleRoles(),
                          .onChange = [role](std::wstring v) { role.set(std::move(v)); } },
                        Mod().fixedWidth(140.f));
             });
             Button({ .label = L"查询", .type = ButtonType::Primary });
         });
}

// ---------------- 分段控制器 ----------------

void demoSegmented() {
    static const std::vector<SegmentedOption> kViews = {
        { L"list", L"列表视图", L"list" },
        { L"grid", L"网格视图", L"layout-grid" },
        { L"code", L"源码", L"code" },
        { L"locked", L"锁定", L"lock", true },
    };
    auto mode = UseState<std::wstring>(L"list");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Segmented({ .value = mode.get(), .options = &kViews,
                    .onChange = [mode](std::wstring v) { mode.set(std::move(v)); } });
        note(L"当前视图：" + mode.get());
    });
}

// ---------------- 示例表 ----------------

const Example kInputExamples[] = {
    { "前置图标与一键清空", "支持 prefixIcon / suffixIcon、clearable 一键清空以及 Sm/Md/Lg 三档尺寸。", demoInputControlled,
      R"cpp(Input({ .value = name.get(), .placeholder = L"请输入项目名（可清空）",
        .onChange = [name](std::wstring v) { name.set(std::move(v)); },
        .clearable = true, .prefixIcon = L"search" });
)cpp" },
    { "密码切换、字数限制与状态", "showPassword 显示明/暗切换眼睛，showWordLimit 显示剩余字符配额。", demoInputStates,
      R"cpp(Input({ .value = password.get(), .password = true, .maxLength = 16,
        .onChange = [password](std::wstring v) { password.set(std::move(v)); },
        .showPassword = true, .prefixIcon = L"lock" });
)cpp" },
    { "焦点、失焦与清空回调", "onFocus / onBlur 随焦点进出各触发一次，onClear 只由清空按钮触发。", demoInputEvents,
      R"cpp(Input({ .value = text.get(), .clearable = true,
        .onFocus = [focusCount] { ... }, .onBlur = [blurCount] { ... }, .onClear = [clearCount] { ... } });
)cpp" },
    { "复合前后缀、千分位格式化与尺寸", "prepend/append 无缝接边框（支持嵌套 Select），formatter/parser 做金额格式化，三档尺寸齐备。",
      demoInputSlotsAndComposite,
      R"cpp(Input({ .value = site.get(), .clearable = true,
        .prepend = [] { Select({ ... }); },
        .append = [] { Text(L".com"); } });
)cpp" },
};

const Example kTextareaExamples[] = {
    { "自适应行高、外置计数与拖拽缩放", "minLines / maxLines 夹住高度，wordLimitOutside 计数外置，resize 支持 Vertical / Both / Horizontal。",
      demoTextarea,
      R"cpp(Input({ .value = text.get(), .maxLength = 120, .multiline = true, .minLines = 3, .maxLines = 6,
        .onChange = [text](std::wstring v) { text.set(std::move(v)); },
        .showWordLimit = true, .wordLimitOutside = true },
      Mod().fixedWidth(340.f));
Input({ .value = resizable.get(), .multiline = true, .resize = InputResize::Both });
)cpp" },
};

const Example kSelectExamples[] = {
    { "基础单选、一键清空与三档尺寸", "Sm / Md / Lg 三档尺寸，clearable 在悬停且已选时一键清除并回调 onClear。",
      demoSelect,
      R"cpp(Select({ .value = role.get(), .options = &sampleRoles(),
         .onChange = [role](std::wstring v) { role.set(std::move(v)); },
         .clearable = true }, Mod().fixedWidth(170.f));
)cpp" },
    { "多选标签、过滤与禁用项", "multiple 下以标签呈现并支持独立关闭或 Backspace 删末标签，下拉项可设 disabled。",
      demoSelectFilter,
      R"cpp(Select({ .options = &kMultiOpts, .placeholder = L"多选节点", .clearable = true,
         .multiple = true, .values = multi.get(),
         .onChangeMultiple = [multi](std::vector<std::wstring> v) { multi.set(std::move(v)); } },
       Mod().fixedWidth(280.f));
)cpp" },
    { "远程搜索、创建条目、自定义行与折叠预览",
      "remote 防抖调 remoteMethod；allowCreate 首行出现创建项；itemSlot/header/footer 定制面板；collapseTagsTooltip 悬停弹出已选标签。",
      demoSelectRemoteMulti,
      R"cpp(Select({ .options = &options.get(), .multiple = true, .collapseTags = true,
         .values = picked.get(), .remote = true, .remoteMethod = ..., .allowCreate = true,
         .itemSlot = [](size_t, const SelectOption& o) { /* 自定义行 */ return true; },
         .header = [] { /* 固定顶部 */ }, .footer = [] { /* 固定底部 */ },
         .collapseTagsTooltip = true });
)cpp" },
    { "分组与整组禁用", "groups 标题不可选，SelectOptionGroup::disabled 可一键禁用整组选项，filterMethod 定制匹配。",
      demoSelectGroups,
      R"cpp(static const std::vector<SelectOptionGroup> kRegions = {
    { L"华东", { { L"上海一区", L"cn-sh" } } },
    { L"海外（维护）", { { L"新加坡", L"ap-sg" } }, true },
};
Select({ .value = picked.get(), .filterable = true, .groups = &kRegions });
)cpp" },
    { "万级大数据集虚拟化（Select V2）",
      "10,000 条记录借助 VirtualList 只发射可视区节点，长标签抽样 O(N) 计算面板宽，滚动与搜索零卡顿。",
      demoSelectVirtualized,
      R"cpp(Select({ .value = picked.get(), .options = &kBigData, .filterable = true,
         .clearable = true, .virtualThreshold = 100 });
)cpp" },
};

const Example kCheckboxExamples[] = {
    { "全选中间态与勾选", "indeterminate 实现全选三态联动，checked 与 values 由外部 State 控制。", demoCheckbox,
      R"cpp(Checkbox({ .checked = allChecked, .indeterminate = isIndet, .label = L"全选",
           .onChange = [checkedCities](bool all) { ... } });
)cpp" },
    { "组内约束、带框与按钮形态", "CheckboxGroup 下发 values / min / max / border / style / size 到内部（手写与 options 数据驱动均生效）。",
      demoCheckboxGroup,
      R"cpp(CheckboxGroup({ .values = perms.get(), .options = &kPermissionOptions, .border = true,
                .onChange = [perms](auto v) { perms.set(std::move(v)); } });
CheckboxGroup({ .values = permsButton.get(), .options = &kPermissionOptions,
                .size = ControlSize::Sm, .style = CheckboxStyle::Button });
)cpp" },
};

const Example kRadioExamples[] = {
    { "单选组与禁用态", "同组 checked 互斥或放进 RadioGroup；内置方向键漫游焦点切换。", demoRadio,
      R"cpp(Radio({ .checked = channel.get() == 0, .label = L"站内信", .onChange = [channel] { channel.set(0); } });
)cpp" },
    { "数据驱动、带框与竖排按钮组", "RadioGroup 支持 options、border、RadioStyle::Button 与 Vertical 方向。",
      demoRadioGroup,
      R"cpp(RadioGroup({ .value = plan.get(), .options = &kPlanOptions, .border = true,
             .onChange = [plan](std::wstring v) { plan.set(std::move(v)); } });
RadioGroup({ .value = planButton.get(), .options = &kPlanOptions,
             .style = RadioStyle::Button, .direction = Orientation::Vertical });
)cpp" },
};

const Example kSwitchExamples[] = {
    { "即时开关", "点击或 Enter / Space 交回取反值，滑块按 motion.fast 补间。", demoSwitch,
      R"cpp(Switch({ .checked = enabled.get(), .onChange = [enabled](bool v) { enabled.set(v); } });
)cpp" },
    { "双向文案、轨道图标、自定义尺寸与配色",
      "左右双文本随状态高亮当前侧，inlinePrompt 收进轨道内，loading 时屏蔽输入且不遮挡转圈。",
      demoSwitchTextAndCustom,
      R"cpp(Switch({ .checked = on, .activeText = L"按月", .inactiveText = L"按年" });
Switch({ .checked = on, .size = ControlSize::Lg, .activeIcon = L"check", .inactiveIcon = L"close",
         .activeColor = Tk::kColorSuccess, .width = 60.f });
)cpp" },
    { "切换前拦截", "beforeChange 返回 false 时本次切换不生效，异步确认由调用方安排。", demoSwitchGuard,
      R"cpp(Switch({ .checked = value.get(), .beforeChange = [](bool) { return !locked; } });
)cpp" },
};

const Example kSliderExamples[] = {
    { "单值输入框同步与悬停提示", "showInput 自动联动无边框或带步进 InputNumber；SliderTooltip::Hover 采用被动浮层不撑高布局。",
      demoSliderSingle,
      R"cpp(Slider({ .value = value.get(), .onChange = [value](float v, float) { value.set(v); },
         .showInput = true, .tooltip = SliderTooltip::Hover, .showInputControls = true });
)cpp" },
    { "双端范围、刻度吸附、步进点与竖排",
      "range 模式下 Space/Enter 切活动端点；marks 可点跳转，restrictToMarks 吸附刻度点，vertical 竖排独立调整。",
      demoSliderRangeAndMarks,
      R"cpp(Slider({ .value = low.get(), .range = true, .valueEnd = high.get(),
         .onChange = [low, high](float a, float b) { low.set(a); high.set(b); },
         .showStops = true, .tooltip = SliderTooltip::Hover });
Slider({ .value = markVal.get(), .marks = &kMarks, .tooltip = SliderTooltip::Always, .restrictToMarks = true });
)cpp" },
};

const Example kFormExamples[] = {
    { "标签与受控字段", "labelWidth 统一标签列宽，FormItem 向下提供 FormItemStatus。", demoForm,
      R"cpp(Form({ .labelWidth = 72.f, .labelAlign = Align::End }, Mod().fixedWidth(360.f), [&] {
    FormItem({ .label = L"用户名" }, [&] { Input({ .value = name.get(), .onChange = ... }); });
    FormItem({ .label = L"邮箱" }, [&] { Input({ .value = email.get(), .onChange = ... }); });
});
)cpp" },
    { "外部错误受控联动", "error 非空时覆盖规则错误并立即红框警示，错误行左对齐控件列。", demoFormError,
      R"cpp(FormItem({ .label = L"用户名", .error = name.get().empty() ? L"用户名不能为空" : L"" }, ...);
)cpp" },
    { "异步校验、跨字段比对、状态图标与整表重置",
      "asyncValidate 校验期间转圈；modelValidate 实现两次密码一致比对；Blur/Change 自动校验，resetFields 一键复位。",
      demoFormRulesAndAsync,
      R"cpp(Form({ .model = model, .statusIcon = true, .onReady = [form](FormContext ctx) { *form = std::move(ctx); } }, ...);
FormItem({ .label = L"确认密码", .rules = &confirmRules, .field = L"pwdConfirm", .validateTrigger = FormTrigger::Change }, ...);
)cpp" },
    { "顶部标签、右星号与全局尺寸下发", "Form.size 统一下发给下游支持 FormItemStatus 的全部输入与按钮控件。",
      demoFormTop,
      R"cpp(Form({ .labelPosition = FormLabelPosition::Top, .size = csz, .requireAsteriskRight = true }, ...);
)cpp" },
    { "行内表单", "inlineMode 让各项横排、标签宽度随内容，常配 labelSuffix 去掉冒号。", demoFormInline,
      R"cpp(Form({ .inlineMode = true, .labelSuffix = L"" }, ...);
)cpp" },
};

const Example kSegmentedExamples[] = {
    { "多选切换与图标项", "支持图标、单选项禁用以及 block 撑满宽度。", demoSegmented,
      R"cpp(Segmented({ .value = mode.get(), .options = &kViews,
            .onChange = [mode](std::wstring v) { mode.set(std::move(v)); } });
)cpp" },
};

// ---------------- API 表 ----------------

const ApiRow kInputProps[] = {
    { "value", "wstring", "", "受控文本：每次重组都以它为准" },
    { "placeholder / disabled / readonly", "wstring_view / bool", "", "提示文本、禁用与只读（自动继承 FormItemStatus）" },
    { "password / showPassword", "bool", "false", "密码掩码与明暗切换按钮" },
    { "clearable / clearIcon", "bool / wstring_view", "false / x-circle", "一键清空及自定义清空图标" },
    { "maxLength / showWordLimit", "int / bool", "0 / false", "UTF-16 最大码元与当前字数统计" },
    { "prefixIcon / suffixIcon", "wstring_view", "", "前置/后置内置图标名" },
    { "size / invalid / borderless", "ControlSize / bool", "Md / false", "Sm / Md / Lg 尺寸档、错误框与无框态" },
    { "formatter / parser", "function", "nullptr", "输入显示格式化与解析器" },
    { "selectAllOnFocus / autoFocus", "bool", "false", "获焦全选、挂载自动获焦" },
};

const ApiRow kInputEvents[] = {
    { "onChange / onInput", "void(std::wstring)", "", "解析后值变化 / 原始编辑即时回调" },
    { "onSubmit / onClear", "void()", "", "Enter 提交 / 点击清空" },
    { "onFocus / onBlur / onKeyDown", "callback", "", "焦点进出与前置按键钩子（同步通知 FormItem 失焦校验）" },
};

const ApiRow kInputSlots[] = {
    { "prefix / suffix", "Slot", "", "输入框内前后置插槽" },
    { "prepend / append", "Slot", "", "输入框外左右紧贴的三边合框复合区块（可嵌 Select / Button）" },
};

const ApiRow kTextareaProps[] = {
    { "value / placeholder", "wstring / wstring_view", "", "受控文本与占位提示" },
    { "multiline / autosize", "bool", "true / true", "多行开关与自适应高度开关" },
    { "minLines / maxLines / rows", "int", "1 / 0 / 0", "高度上下边界或固定起始行数" },
    { "maxLength / showWordLimit / wordLimitOutside", "int / bool", "0 / false", "字数上限与内嵌/外置计数" },
    { "resize", "InputResize", "None", "None / Vertical / Both / Horizontal 右下角拖拽改尺寸" },
    { "readonly / disabled / invalid", "bool", "false", "只读、禁用与错误红框（继承 FormItemStatus）" },
};

const ApiRow kTextareaEvents[] = {
    { "onChange / onInput / onFocus / onBlur", "callback", "", "编辑与焦点事件" },
};

const ApiRow kSelectProps[] = {
    { "value / values", "wstring / vector<wstring>", "", "单选选中值或多选选中集合" },
    { "options / groups", "vector* / vector<Group>*", "nullptr", "扁平列表或带禁用控制的分组列表" },
    { "multiple / multipleLimit / collapseTags", "bool / int", "false / 0", "多选标签、数量上限与折叠开关" },
    { "maxCollapseTags / collapseTagsTooltip", "int / bool", "2 / false", "折叠保留枚数、悬停 +N 展示全部已选项" },
    { "filterable / filterMethod / remote / remoteMethod", "bool / fn", "false", "本地过滤或防抖远程检索" },
    { "allowCreate / createText / defaultFirstOption", "bool / wstring_view", "false / 创建", "输入即建新条目与默认首项高亮" },
    { "loading / loadingText / emptyText / noMatchText", "bool / wstring_view", "locale()", "加载态与自定义空态文案" },
    { "clearable / disabled / size / invalid", "bool / ControlSize", "false / Md", "一键清空与三档尺寸（继承 FormItemStatus）" },
    { "virtualThreshold / dropdownWidth / dropdownHeight / itemHeight", "int / float", "100 / 0", "虚拟滚动阈值及自定义浮层尺寸" },
};

const ApiRow kSelectEvents[] = {
    { "onChange / onChangeMultiple", "callback", "", "单选或多选集合变更回调" },
    { "onVisibleChange / onPopupScroll", "callback", "", "面板开合与滚动位置通知" },
    { "onClear / onRemoveTag / onFocus / onBlur", "callback", "", "清空、移除标签与焦点事件" },
};

const ApiRow kSelectSlots[] = {
    { "itemSlot / optionSlot / labelSlot", "callback", "", "自定义选项行内容或已选摘要标签" },
    { "header / footer / prefix / emptySlot / loadingSlot", "Slot", "", "浮层头尾固定区、前缀及加载/空态插槽" },
    { "tagSlot", "void(label, value, close)", "", "自定义多选标签芯片渲染" },
};

const ApiRow kSegmentedProps[] = {
    { "value / options / size / block / disabled", "props", "", "分段值、数据表、尺寸、撑满与禁用" },
};
const ApiRow kSegmentedEvents[] = {
    { "onChange", "void(std::wstring)", "", "点击非禁用分段时触发" },
};

const ApiRow kCheckboxProps[] = {
    { "checked / indeterminate / disabled / label / value", "bool / wstring_view", "", "勾选、半选、禁用、文案与组内标识" },
    { "border / style / size / fill / textColor", "bool / enum / TokenId", "Md / Box", "边框底、Button 按钮风格及自定义配色" },
    { "CheckboxGroup.values / options / min / max / direction", "props", "", "组内选中集合、数据驱动、个数上限与排布方向" },
};

const ApiRow kCheckboxEvents[] = {
    { "onChange / CheckboxGroup.onChange", "callback", "", "单项切换或组集合变更回调" },
};

const ApiRow kRadioProps[] = {
    { "checked / disabled / label / value", "bool / wstring_view", "", "选中态、禁用与组内匹配值" },
    { "border / style / size / fill / textColor", "bool / enum / TokenId", "Md / Box", "边框底、Button 分段按钮风格及配色" },
    { "RadioGroup.value / options / direction / disabled", "props", "", "受控组值、数据驱动、排布方向与整组禁用（内置方向键漫游）" },
};

const ApiRow kRadioEvents[] = {
    { "onChange / RadioGroup.onChange", "callback", "", "单选点击或方向键切换后回调" },
};

const ApiRow kSwitchProps[] = {
    { "checked / disabled / loading", "bool", "false", "开关受控态、禁用与滑块转圈" },
    { "activeText / inactiveText / inlinePrompt", "wstring_view / bool", "false", "两侧高亮文案或轨道内置文字" },
    { "activeIcon / inactiveIcon / width / size", "wstring_view / float / Size", "Md", "滑块内图标、自定义轨道宽度与三档尺寸" },
    { "activeColor / inactiveColor / borderColor", "TokenId", "", "定制开启、关闭轨道与边框颜色" },
    { "beforeChange", "bool(bool next)", "", "切换前拦截裁决" },
};

const ApiRow kSwitchEvents[] = {
    { "onChange", "void(bool)", "", "点击或 Enter / Space 触发切换" },
};

const ApiRow kSliderProps[] = {
    { "value / valueEnd / min / max / step", "float", "0..100 / 1", "受控值、上下界与步进" },
    { "range / vertical / disabled / size", "bool / ControlSize", "false / Md", "双端范围、竖排、禁用与尺寸档" },
    { "showInput / showInputControls / showStops", "bool", "false", "联动 InputNumber 与步进刻度圆点" },
    { "marks / restrictToMarks", "const vector<SliderMark>* / bool", "nullptr / false", "可点击刻度标注与吸附开关" },
    { "tooltip / formatTooltip", "SliderTooltip / fn", "None", "被动浮层值提示（Hover/Always/None）与自定义格式化" },
};

const ApiRow kSliderEvents[] = {
    { "onChange", "void(float a, float b)", "", "值变化时实时触发（单值 mode 下 a == b）" },
    { "onChangeEnd", "void(float a, float b)", "", "松手或按键步进确认后的最终值回调" },
};

const ApiRow kFormProps[] = {
    { "labelWidth / labelAlign / labelPosition / labelSuffix", "props", "", "全局标签宽、对齐方式、位置（Right/Left/Top）与后缀" },
    { "inlineMode / autoLabelWidth / size / disabled", "bool / ControlSize", "false / Md", "行内布局、自动对齐、统一下发控件尺寸与禁用态" },
    { "statusIcon / inlineMessage / showMessage", "bool", "false / false / true", "校验状态图标（含异步加载圈）与错误排版" },
    { "hideRequiredAsterisk / requireAsteriskRight / scrollToError", "bool", "false / false / true", "星号控制与失败自动滚动聚焦" },
    { "model / rules / scroll", "FormModel / vector* / NodeRef", "", "模型读写通道、表单级规则与滚动宿主" },
    { "FormItem.field / value / rules / validateTrigger", "props", "", "模型字段路径、受控值、规则表与 Change/Blur/Submit 触发" },
    { "FormRule.asyncValidate / modelValidate / maxValue", "fn / float", "", "异步请求校验、跨字段校验与最大长度上限" },
    { "FormContext", "handle", "", "validateAll / validateField / resetFields / resetField / clearValidate / clearField / scrollToField" },
};

const ApiRow kFormEvents[] = {
    { "Form.onReady", "void(FormContext)", "", "首次挂载异步或同帧交付命令式操作句柄" },
    { "Form.onValidateResult", "void(bool, std::wstring)", "", "整表校验完成：是否全部通过与首条错误" },
    { "Form.onValidate", "void(field, ok, message)", "", "单个表单项校验结束通知" },
};

const ApiRow kFormSlots[] = {
    { "content / FormItem.labelSlot / FormItem.errorSlot", "Slot", "", "表单项列表、自定义标签栏与自定义错误展示" },
};

// ---------------- 关联 token ----------------

const char* const kInputTokens[] = { "input.height", "input.padding.x", "input.radius", "input.border.width",
                                     "input.border.width.focus", "color.bg.card", "color.border.base",
                                     "color.border.focus", "color.text.placeholder", "color.selection.bg",
                                     "color.composition.underline" };
const char* const kTextareaTokens[] = { "input.textarea.minHeight", "input.padding.x", "input.radius",
                                        "input.border.width", "font.lineHeight.base", "color.text.primary",
                                        "color.text.secondary" };
const char* const kSelectTokens[] = { "select.dropdown.maxHeight", "select.option.height",
                                      "select.option.padding.x", "input.height", "input.radius",
                                      "radius.lg", "color.primary.subtle", "color.bg.hover",
                                      "color.border.base" };
const char* const kCheckboxTokens[] = { "checkbox.size", "checkbox.gap", "checkbox.radius", "border.width",
                                        "color.primary", "color.primary.hover", "color.text.onPrimary",
                                        "color.text.regular", "color.text.disabled" };
const char* const kRadioTokens[] = { "radio.size", "checkbox.gap", "color.primary", "color.primary.hover",
                                     "color.border.base", "color.text.onPrimary", "color.text.disabled" };
const char* const kSwitchTokens[] = { "switch.width", "switch.height", "switch.knob", "motion.fast",
                                      "color.primary", "color.border.base", "color.bg.active",
                                      "color.text.onPrimary" };
const char* const kSliderTokens[] = { "slider.track.height", "slider.thumb.size", "space.xs", "color.primary",
                                      "color.primary.hover", "color.primary.active", "color.bg.active",
                                      "color.border.light" };
const char* const kFormTokens[] = { "form.label.width", "form.label.gap", "form.item.gap", "form.error.fontSize",
                                    "color.danger", "color.text.secondary" };
const char* const kSegmentedTokens[] = { "color.bg.hover", "color.bg.card", "color.border.light",
                                         "color.text.primary", "color.text.secondary", "radius.md" };

}  // namespace

void RegisterForm(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "input", .group = "表单", .title = "输入框",
        .desc = "单行文本输入：支持图标、一键清空、密码显隐、千分位格式化与前后复合区块。",
        .intro = "完全受控的文本输入组件，内置 IME 组合串与光标选区处理；支持 prepend/append 三边合框复合布局并自动继承 FormItemStatus。",
        .points = "受控配对：value 与 onChange 回写同一份状态；onInput 实时回调原始编辑串\n"
                  "复合边框：prepend / append 与输入本体无缝共框并共享错误警示描边\n"
                  "格式化：formatter / parser 成对实现金额千分位等自定义显示与解析",
        .examples = kInputExamples, .exampleCount = std::size(kInputExamples),
        .props = kInputProps, .propCount = std::size(kInputProps),
        .events = kInputEvents, .eventCount = std::size(kInputEvents),
        .slots = kInputSlots, .slotCount = std::size(kInputSlots),
        .tokens = kInputTokens, .tokenCount = std::size(kInputTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "textarea", .group = "表单", .title = "多行文本",
        .desc = "多行文本输入：高度随 minLines/maxLines 自适应，支持外置字数统计与右下角拖拽缩放。",
        .intro = "Input 开启 multiline 后的多行模式，内置滚动条、字数外置模式及 Vertical/Both/Horizontal 三向手柄缩放。",
        .points = "自适应高度：autosize 下夹在 minLines 与 maxLines 之间；超限内部滚动\n"
                  "拖拽缩放：resize = Vertical / Both / Horizontal 时右下角提供直观抓手与尺寸限制",
        .examples = kTextareaExamples, .exampleCount = std::size(kTextareaExamples),
        .props = kTextareaProps, .propCount = std::size(kTextareaProps),
        .events = kTextareaEvents, .eventCount = std::size(kTextareaEvents),
        .tokens = kTextareaTokens, .tokenCount = std::size(kTextareaTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "select", .group = "表单", .title = "选择器",
        .desc = "下拉选择（覆盖 Select / Select V2）：单选/多选标签、防抖远程搜索、创建条目、自定义模板与万级虚拟滚动。",
        .intro = "统一整合常规 Select 与虚拟滚动 V2 能力，超 threshold 自动切换虚拟列表并采用 O(N) 采样测宽；支持折叠 +N 悬停全览。",
        .points = "虚实合一：万级数据源与分组列表均支持虚拟化发射可视行，不卡顿不爆内存\n"
                  "多选标签：支持 collapseTagsTooltip 悬停预览全部、Backspace 删末标签及自定义 tagSlot\n"
                  "远程创建：remote + allowCreate 无完全匹配时首行出现创建入口并按回车直选",
        .examples = kSelectExamples, .exampleCount = std::size(kSelectExamples),
        .props = kSelectProps, .propCount = std::size(kSelectProps),
        .events = kSelectEvents, .eventCount = std::size(kSelectEvents),
        .slots = kSelectSlots, .slotCount = std::size(kSelectSlots),
        .tokens = kSelectTokens, .tokenCount = std::size(kSelectTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "checkbox", .group = "表单", .title = "多选框",
        .desc = "多选勾选框：支持全选中间态、组内个数限制、数据驱动、带框与分段按钮形态。",
        .intro = "单用由 checked 驱动；放入 CheckboxGroup 支持手写子项或 options 数据驱动，并将 size/border/style 统一下发。",
        .points = "数量限制：min / max 越界时相应子项自动视觉置灰与禁用指针\n"
                  "按钮合缝：CheckboxStyle::Button 自动由 ButtonSegmentInfo 合并相邻边界圆角",
        .examples = kCheckboxExamples, .exampleCount = std::size(kCheckboxExamples),
        .props = kCheckboxProps, .propCount = std::size(kCheckboxProps),
        .events = kCheckboxEvents, .eventCount = std::size(kCheckboxEvents),
        .tokens = kCheckboxTokens, .tokenCount = std::size(kCheckboxTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "radio", .group = "表单", .title = "单选框",
        .desc = "单选按钮：支持组容器统一值比对、数据驱动、带框、横竖排分段按钮及方向键导航。",
        .intro = "RadioGroup 持有组值并与子项 value 匹配，内置 WAI-ARIA 方向键漫游焦点与单选按键切换。",
        .points = "漫游焦点：同一组内方向键直接切换选中项并自动聚焦\n"
                  "多样外观：Border 带框、Button 分段按钮与 Horizontal/Vertical 任意组合",
        .examples = kRadioExamples, .exampleCount = std::size(kRadioExamples),
        .props = kRadioProps, .propCount = std::size(kRadioProps),
        .events = kRadioEvents, .eventCount = std::size(kRadioEvents),
        .tokens = kRadioTokens, .tokenCount = std::size(kRadioTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "switch", .group = "表单", .title = "开关",
        .desc = "布尔开关：支持双侧外置文字、轨道内置字、滑块图标、加载圈与 beforeChange 拦截。",
        .intro = "遵循 FormItemStatus，支持 Sm/Md/Lg 尺寸、自定义轨道宽度与配色 Token。",
        .points = "智能布局：activeText/inactiveText 在 inlinePrompt=false 时左右对齐高亮展示\n"
                  "加载互斥：loading 期间只画滑块中央转圈，屏蔽点击与键盘并隐藏普通动作图标",
        .examples = kSwitchExamples, .exampleCount = std::size(kSwitchExamples),
        .props = kSwitchProps, .propCount = std::size(kSwitchProps),
        .events = kSwitchEvents, .eventCount = std::size(kSwitchEvents),
        .tokens = kSwitchTokens, .tokenCount = std::size(kSwitchTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "slider", .group = "表单", .title = "滑块",
        .desc = "滑块取值：单值与双端区间、可点击刻度、吸附、步进点、输入框联动与竖排。",
        .intro = "通过被动浮层 EmitOverlay 实现零布局侵入的 Hover / Always 值提示，支持 Space/Enter 切换多手柄及 4 向键盘调整。",
        .points = "被动浮层：tooltip = Hover 时悬停或拖拽才弹出气泡，零布局占位晃动\n"
                  "精准控制：支持 restrictToMarks 吸附到刻度与 showInput 联动 InputNumber",
        .examples = kSliderExamples, .exampleCount = std::size(kSliderExamples),
        .props = kSliderProps, .propCount = std::size(kSliderProps),
        .events = kSliderEvents, .eventCount = std::size(kSliderEvents),
        .tokens = kSliderTokens, .tokenCount = std::size(kSliderTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "form", .group = "表单", .title = "表单",
        .desc = "表单容器与校验引擎：同步/异步/跨字段校验、失焦联动、状态图标、尺寸下发与命令式控制。",
        .intro = "通过 FormItemStatus 向下游自动下发 size、disabled、invalid 与 onBlur 失焦通知，无需手动连线校验事件。",
        .points = "全自动联动：表单控件自动读取 FormItemStatus::onBlur / invalid / size / disabled\n"
                  "完备引擎：支持 Required/Length/Pattern/Email/Custom、modelValidate 跨字段与 asyncValidate 异步代际取消\n"
                  "局部与整表：支持 validateField、resetField、clearField 与 scrollToField",
        .examples = kFormExamples, .exampleCount = std::size(kFormExamples),
        .props = kFormProps, .propCount = std::size(kFormProps),
        .events = kFormEvents, .eventCount = std::size(kFormEvents),
        .slots = kFormSlots, .slotCount = std::size(kFormSlots),
        .tokens = kFormTokens, .tokenCount = std::size(kFormTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "segmented", .group = "表单", .title = "分段控制器",
        .desc = "横向胶囊式多选一开关，适合视图切换或模式切换。",
        .intro = "选项高亮滑块位于浅色轨道中，支持图标与单选项禁用。",
        .points = "紧凑切换：适用于 2～5 项高频视图或筛选模式切换\n"
                  "等分铺满：block = true 时选项按权重均分轨道宽度",
        .examples = kSegmentedExamples, .exampleCount = std::size(kSegmentedExamples),
        .props = kSegmentedProps, .propCount = std::size(kSegmentedProps),
        .events = kSegmentedEvents, .eventCount = std::size(kSegmentedEvents),
        .tokens = kSegmentedTokens, .tokenCount = std::size(kSegmentedTokens), .status = "新增" });
}

}  // namespace showcase
