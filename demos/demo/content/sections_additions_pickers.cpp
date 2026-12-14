// 组件规范 · 增补组（选择类）：树选择 / 自动补全 / 标签输入 / 级联选择 / 级联面板。
// 全部控件受控：值留在示例状态里，回调只负责回写；选项数据统一放函数外的 static。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <cwctype>
#include <iterator>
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

std::wstring join(const std::vector<std::wstring>& values, const wchar_t* separator) {
    if (values.empty()) return L"（空）";
    std::wstring text;
    for (const std::wstring& value : values) {
        if (!text.empty()) text += separator;
        text += value;
    }
    return text;
}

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

// ---------------- 树选择 ----------------

static const std::vector<TreeNode> kDeployTree = {
    { .key = L"cn",
      .label = L"中国区",
      .children = {
          { .key = L"cn-east",
            .label = L"华东",
            .children = { { .key = L"cn-hz",
                            .label = L"杭州",
                            .children = { { .key = L"cn-hz-a", .label = L"可用区 A", .isLeaf = true },
                                          { .key = L"cn-hz-b", .label = L"可用区 B", .isLeaf = true } } },
                          { .key = L"cn-sh",
                            .label = L"上海",
                            .children = { { .key = L"cn-sh-a", .label = L"可用区 A", .isLeaf = true } } } } },
          { .key = L"cn-north",
            .label = L"华北",
            .children = { { .key = L"cn-bj",
                            .label = L"北京",
                            .children = { { .key = L"cn-bj-a", .label = L"可用区 A", .isLeaf = true } } } } } } },
    { .key = L"ap",
      .label = L"亚太",
      .children = { { .key = L"ap-sg",
                      .label = L"新加坡",
                      .children = { { .key = L"ap-sg-a", .label = L"可用区 A", .isLeaf = true } } },
                    { .key = L"ap-syd", .label = L"悉尼（规划中）", .disabled = true, .isLeaf = true } } },
};

static const std::vector<std::wstring> kDeployExpanded = { L"cn", L"cn-east" };

void demoTreeSelectPath() {
    auto place = UseState<std::wstring>(L"cn-hz-a");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        TreeSelect({ .value = place.get(),
                     .data = &kDeployTree,
                     .placeholder = L"选择部署区域",
                     .clearable = true,
                     .filterable = true,
                     .treeProps = { .defaultExpandedKeys = &kDeployExpanded, .expandOnClickNode = true },
                     .onChange = [place](std::wstring key) { place.set(std::move(key)); },
                     .separator = L" / ",
                     .dropdownWidth = 280.f },
                   Mod().fixedWidth(300.f));
        note(place.get().empty() ? L"未选择：点右侧清空按钮即回到占位文案"
                                 : L"选中 key：" + place.get() + L"（过滤器里输入「杭州」可缩到命中路径）");
    });
}

void demoTreeSelectMultiple() {
    auto checked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"cn-hz-a", L"cn-sh-a" });
    auto strict = UseState<std::wstring>(L"cn-east");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start).wrapItems(true), [&] {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                TreeSelect({ .data = &kDeployTree,
                             .placeholder = L"多选复选框（折叠标签）",
                             .clearable = true,
                             .filterable = true,
                             .treeProps = { .defaultExpandAll = true },
                             .dropdownWidth = 280.f,
                             .multiple = true,
                             .values = checked.get(),
                             .onChangeMultiple = [checked](std::vector<std::wstring> next) {
                                 checked.set(std::move(next));
                             },
                             .collapseTags = true,
                             .maxCollapseTags = 2,
                             .header = [] {
                                 FontSpec f = Tok::font(Tk::kFontBase);
                                 f.size = Tok::number(Tk::kFontSizeXs);
                                 f.lineHeight = 0.f;
                                 Text(TextProps{ .content = L"多选部署域 · Backspace 退删末标签",
                                                 .color = Tk::kColorTextPlaceholder, .fontSpec = &f },
                                      Mod().padding(Edges{ 8.f, 4.f, 8.f, 4.f }));
                             } },
                           Mod().fixedWidth(290.f));
                note(L"已选 " + std::to_wstring(checked.get().size()) + L" 项：" + join(checked.get(), L"、"));
            });
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                TreeSelect({ .value = strict.get(),
                             .data = &kDeployTree,
                             .placeholder = L"checkStrictly 可选父节点",
                             .clearable = true,
                             .onChange = [strict](std::wstring key) { strict.set(std::move(key)); },
                             .checkStrictly = true,
                             .showAllLevels = false },
                           Mod().fixedWidth(240.f));
                note(L"checkStrictly + showAllLevels = false · 值 " + (strict.get().empty() ? L"（空）" : strict.get()));
            });
        });
    });
}

const Example kTreeSelectExamples[] = {
    { "层级路径与过滤",
      "面板内是完整的 Tree：默认展开到华东，只选叶子或配合 checkStrictly 选任意级；"
      "filterable 下输入按树的过滤规则裁剪并自动展开命中路径，Esc / 方向键直接导航进树。",
      demoTreeSelectPath,
      R"cpp(auto place = UseState<std::wstring>(L"cn-hz-a");
TreeSelect({ .value = place.get(), .data = &kDeployTree,
             .clearable = true, .filterable = true,
             .treeProps = { .defaultExpandAll = true },
             .onChange = [place](std::wstring key) { place.set(std::move(key)); } },
           Mod().fixedWidth(280.f));
)cpp" },
    { "多选复选框、任意级选择与头部插槽",
      "multiple 开启勾选与标签栏；checkStrictly 可单选/独立勾选父节点；showAllLevels = false 只显示当前节点名。",
      demoTreeSelectMultiple,
      R"cpp(auto checked = UseState<std::vector<std::wstring>>({ L"cn-hz-a" });
TreeSelect({ .data = &kDeployTree, .clearable = true, .filterable = true,
             .multiple = true, .values = checked.get(),
             .collapseTags = true, .maxCollapseTags = 2,
             .onChangeMultiple = [checked](std::vector<std::wstring> next) { checked.set(std::move(next)); } });
)cpp" },
};

const ApiRow kTreeSelectProps[] = {
    { "value / values", "wstring / vector<wstring>", "", "单选选中节点 key 或多选选中 key 集合" },
    { "multiple", "bool", "false", "多选模式：面板显示勾选框，触发器呈现标签" },
    { "checkStrictly", "bool", "false", "false 时单选只选叶子；true 时任意级可选且多选不父子联动" },
    { "data / cacheData", "const std::vector<TreeNode>*", "nullptr", "树数据源与懒加载标签兜底缓存数据源" },
    { "showAllLevels / separator", "bool / wstring_view", "true / \" / \"", "拼接完整祖先路径或仅当前节点名" },
    { "collapseTags / maxCollapseTags", "bool / int", "false / 2", "多选标签折叠为 +N 徽标" },
    { "placeholder / clearable / filterable", "wstring_view / bool", "locale() / false", "提示文案、一键清空与输入过滤" },
    { "disabled / invalid / size", "bool / ControlSize", "false / Md", "自动继承 FormItemStatus" },
    { "treeProps", "TreeProps", "{}", "透传面板内 Tree 的展开、图标等配置" },
    { "dropdownWidth / dropdownMaxHeight / placement", "float / Placement", "0 / BelowStart", "浮层宽高与弹出方位" },
};

const ApiRow kTreeSelectEvents[] = {
    { "onChange", "void(std::wstring)", "", "单选选中或清空（回传空串）回调" },
    { "onChangeMultiple", "void(std::vector<std::wstring>)", "", "多选勾选集合变更回调" },
    { "onRemoveTag", "void(std::wstring_view)", "", "点击标签关闭或 Backspace 删除末标签时回调" },
    { "onClear / onFocus / onBlur / onVisibleChange", "callback", "", "清空、焦点进出与面板开合回调" },
};

const ApiRow kTreeSelectSlots[] = {
    { "header / footer", "Slot", "", "固定在树下拉面板顶部和底部的插槽" },
};

const char* const kTreeSelectTokens[] = { "select.dropdown.maxHeight", "control.height.sm",
                                         "input.height", "input.padding.x", "input.radius",
                                         "input.border.width", "input.border.width.focus", "radius.lg",
                                         "space.xs", "font.base", "z.dropdown", "color.bg.page",
                                         "color.bg.card", "color.border.base", "color.border.focus",
                                         "color.border.light", "color.text.primary", "color.text.regular",
                                         "color.text.secondary", "color.text.placeholder",
                                         "color.text.disabled" };

// ---------------- 自动补全 ----------------

static const std::vector<Suggestion> kCommandPool = {
    { .value = L"deploy cn-east", .label = L"deploy cn-east · 部署到华东" },
    { .value = L"deploy cn-north", .label = L"deploy cn-north · 部署到华北" },
    { .value = L"rollback cn-east", .label = L"rollback cn-east · 回滚华东" },
    { .value = L"scale cn-east 6", .label = L"scale cn-east 6 · 华东扩到 6 副本" },
    { .value = L"logs cn-east edge-01", .label = L"logs cn-east edge-01 · 查看实例日志" },
    { .value = L"status", .label = L"status · 查看集群状态" },
};

std::vector<Suggestion> suggestCommands(std::wstring_view query) {
    std::vector<Suggestion> hits;
    for (const Suggestion& item : kCommandPool) {
        if (containsFold(item.label, query) || containsFold(item.value, query)) hits.push_back(item);
        if (hits.size() >= 6) break;
    }
    return hits;
}

void demoAutocompleteKeyboard() {
    auto command = UseState<std::wstring>(L"");
    auto chosen = UseState<std::wstring>(L"");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Autocomplete({ .value = command.get(),
                       .fetchSuggestions = [](std::wstring_view query) { return suggestCommands(query); },
                       .debounce = 200,
                       .triggerOnFocus = true,
                       .selectWhenUnmatched = true,
                       .onSelect = [chosen](const Suggestion& item) { chosen.set(item.value); },
                       .onChange = [command](std::wstring text) { command.set(std::move(text)); },
                       .placeholder = L"输入 deploy / status，↑↓ 选择、回车确认",
                       .maxSuggestions = 5,
                       .noMatchText = L"没有匹配命令，回车按原文执行",
                       .dropdownWidth = 340.f,
                       .highlightMatch = true,
                       .clearable = true },
                     Mod().fixedWidth(340.f));
        note(chosen.get().empty() ? L"尚未执行命令" : L"最近一次执行：" + chosen.get());
    });
}

void demoAutocompleteAsync() {
    auto query = UseState<std::wstring>(L"");
    auto chosen = UseState<std::wstring>(L"");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Autocomplete({ .value = query.get(),
                       .debounce = 250,
                       .onSelect = [chosen](const Suggestion& item) { chosen.set(item.value); },
                       .onChange = [query](std::wstring text) { query.set(std::move(text)); },
                       .placeholder = L"异步建议 + 自定义模板（输入 cn / deploy）",
                       .dropdownWidth = 360.f,
                       .fetchAsync = [](std::wstring_view q, std::function<void(std::vector<Suggestion>)> cb) {
                           const std::wstring key(q);
                           postDelayed(0.35, [key, cb = std::move(cb)] { cb(suggestCommands(key)); });
                       },
                       .highlightFirstItem = true,
                       .clearable = true,
                       .header = [] {
                           FontSpec f = Tok::font(Tk::kFontBase);
                           f.size = Tok::number(Tk::kFontSizeXs);
                           f.lineHeight = 0.f;
                           Text(TextProps{ .content = L"异步检索命令模板", .color = Tk::kColorTextPlaceholder, .fontSpec = &f },
                                Mod().padding(Edges{ 8.f, 4.f, 8.f, 4.f }));
                       },
                       .itemSlot = [](const Suggestion& item, bool active) {
                           Column(Mod().gapSize(2.f), [&] {
                               StyledText(item.value, makeFont(Tk::kFontSizeBase, active ? 600 : 400),
                                          active ? Tk::kColorPrimary : Tk::kColorTextPrimary);
                               if (!item.label.empty() && item.label != item.value) {
                                   StyledText(item.label, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                               }
                           });
                       } },
                     Mod().fixedWidth(360.f));
        note(chosen.get().empty() ? L"fetchAsync 请求期间自动展示加载状态并丢弃过期响应"
                                  : L"已填充：" + chosen.get());
    });
}

const Example kAutocompleteExamples[] = {
    { "同步建议与键盘选择",
      "每次输入后按 debounce 等待再取数，高亮与查询串匹配的片段；↓ 键可自动展开，↑↓ 移动高亮、Enter 选中、Esc 收起。",
      demoAutocompleteKeyboard,
      R"cpp(Autocomplete({ .value = command.get(),
               .fetchSuggestions = [](std::wstring_view query) { return suggestCommands(query); },
               .debounce = 200, .triggerOnFocus = true, .selectWhenUnmatched = true,
               .onSelect = [chosen](const Suggestion& item) { chosen.set(item.value); },
               .onChange = [command](std::wstring text) { command.set(std::move(text)); },
               .clearable = true });
)cpp" },
    { "异步远程搜索与自定义模板",
      "fetchAsync 回调在异步结果返回后调 cb(items)，组件自动管理 loading 态与过期请求丢弃；itemSlot 定制两行卡片。",
      demoAutocompleteAsync,
      R"cpp(Autocomplete({ .value = query.get(),
               .fetchAsync = [](std::wstring_view q, auto cb) {
                   postDelayed(0.35, [key = std::wstring(q), cb] { cb(suggestCommands(key)); });
               },
               .highlightFirstItem = true,
               .itemSlot = [](const Suggestion& item, bool active) { /* 自定义行 */ },
               .onChange = [query](std::wstring text) { query.set(std::move(text)); } });
)cpp" },
};

const ApiRow kAutocompleteProps[] = {
    { "value", "wstring", "", "受控输入值，同时也是取数与片段高亮的查询串" },
    { "fetchSuggestions", "std::vector<Suggestion>(std::wstring_view)", "", "同步建议取数函数，按 debounce 窗口调用" },
    { "fetchAsync", "void(query, cb(vector<Suggestion>))", "", "异步取数回调（自动管理 loading 并丢弃过期返回）" },
    { "debounce", "int", "300", "取数防抖窗口（毫秒）" },
    { "triggerOnFocus", "bool", "false", "聚焦即按当前值取一次建议" },
    { "highlightFirstItem / loopNavigation", "bool", "false / true", "默认高亮首项、方向键首尾循环" },
    { "selectWhenUnmatched", "bool", "false", "没有高亮建议时 Enter 把当前输入当成结果回传" },
    { "loading / hideLoading / loadingText", "bool / wstring_view", "false / locale()", "加载态与自定义提示文案" },
    { "clearable / readonly / disabled / size", "bool / ControlSize", "false / Md", "透传 Input 外观交互（自动继承 FormItemStatus）" },
    { "prefixIcon / suffixIcon", "wstring_view", "", "输入框前后置内置图标" },
    { "dropdownWidth / dropdownMaxHeight / placement", "float / Placement", "0 / BelowStart", "浮层尺寸与弹出方向" },
    { "highlightMatch", "bool", "true", "高亮与查询串匹配的片段" },
};

const ApiRow kAutocompleteEvents[] = {
    { "onSelect", "void(const Suggestion&)", "", "点选或 Enter 选中建议时回调" },
    { "onChange", "void(std::wstring)", "", "输入变化与选中回填回调" },
    { "onFocus / onBlur / onClear", "void()", "", "焦点进出与一键清空回调" },
};

const ApiRow kAutocompleteSlots[] = {
    { "itemSlot", "void(const Suggestion&, bool active)", "", "自定义每条建议行内容" },
    { "header / footer / loadingSlot", "Slot", "", "浮层头部、底部与自定义加载提示插槽" },
    { "prefix / suffix / prepend / append", "Slot", "", "透传给内部 Input 的前后插槽与复合区" },
};

const char* const kAutocompleteTokens[] = { "select.option.height", "select.dropdown.maxHeight",
                                           "radius.md", "radius.sm", "space.xs", "font.base",
                                           "z.dropdown", "color.primary", "color.bg.hover",
                                           "color.border.base", "color.text.primary", "color.text.regular",
                                           "color.text.secondary", "color.text.placeholder" };

// ---------------- 标签输入 ----------------

void demoInputTagCreate() {
    auto tags = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"edge", L"gateway" });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        InputTag({ .values = tags.get(),
                   .maxTags = 5,
                   .delimiter = L",",
                   .placeholder = L"输入后回车或逗号创建，粘贴按逗号自动拆成多个",
                   .onChange = [tags](std::vector<std::wstring> next) { tags.set(std::move(next)); },
                   .clearable = true },
                 Mod().fixedWidth(360.f));
        note(L"共 " + std::to_wstring(tags.get().size()) + L" 个标签（上限 5）：" + join(tags.get(), L"、") +
             L" · 空输入 Backspace 删末项，实时键入逗号立即切分");
    });
}

void demoInputTagWrapAndSpace() {
    auto tags = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"C++20", L"Direct2D", L"WinUI" });
    auto collapsed = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"Prod", L"CN-East", L"Canary", L"v2.4" });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        InputTag({ .values = tags.get(),
                   .delimiter = L",",
                   .placeholder = L"collapseTags = false 自动多行折行（空格或失焦自动成标签）",
                   .onChange = [tags](std::vector<std::wstring> next) { tags.set(std::move(next)); },
                   .clearable = true,
                   .saveOnBlur = true,
                   .collapseTags = false,
                   .triggerSpace = true,
                   .prefix = [] { Icon(IconProps{ .size = 13.f, .color = Tk::kColorTextSecondary, .name = L"tag" }); } },
                 Mod().fixedWidth(340.f));
        InputTag({ .values = collapsed.get(),
                   .placeholder = L"折叠保留最多 2 枚标签",
                   .onChange = [collapsed](std::vector<std::wstring> next) { collapsed.set(std::move(next)); },
                   .clearable = true,
                   .size = ControlSize::Sm,
                   .collapseTags = true,
                   .maxCollapseTags = 2 },
                 Mod().fixedWidth(340.f));
    });
}

const Example kInputTagExamples[] = {
    { "创建、分隔符实时切分与粘贴",
      "键入 delimiter（默认逗号）或按 Enter 立即成标签；粘贴自动按分隔符拆段；clearable 一键清空且重置草稿。",
      demoInputTagCreate,
      R"cpp(auto tags = UseState<std::vector<std::wstring>>({ L"edge", L"gateway" });
InputTag({ .values = tags.get(), .maxTags = 5, .delimiter = L",",
           .onChange = [tags](std::vector<std::wstring> next) { tags.set(std::move(next)); },
           .clearable = true },
         Mod().fixedWidth(360.f));
)cpp" },
    { "多行折行、空格触发、失焦保存与折叠 +N",
      "collapseTags = false 时自动多行折行；triggerSpace = true 按空格即生标签；saveOnBlur 失焦提交草稿。",
      demoInputTagWrapAndSpace,
      R"cpp(InputTag({ .values = tags.get(), .clearable = true,
           .saveOnBlur = true, .collapseTags = false, .triggerSpace = true,
           .onChange = [tags](std::vector<std::wstring> next) { tags.set(std::move(next)); } });
InputTag({ .values = collapsed.get(), .size = ControlSize::Sm,
           .collapseTags = true, .maxCollapseTags = 2 });
)cpp" },
};

const ApiRow kInputTagProps[] = {
    { "values", "std::vector<std::wstring>", "{}", "受控标签集合，增删结果都由它回填" },
    { "maxTags / allowDuplicate", "int / bool", "0 / false", "数量上限与是否允许重复标签" },
    { "delimiter", "wstring_view", ",", "输入 / 粘贴 / 提交时的拆分符（键入即切）" },
    { "triggerSpace / saveOnBlur", "bool", "false / true", "空格创建标签、失焦时自动保存当前草稿" },
    { "collapseTags / maxCollapseTags", "bool / int", "true / 0", "true 单行截断并展示 +N；false 自动多行折行" },
    { "clearable / readonly / disabled", "bool", "false", "一键清空、只读与禁用（自动继承 FormItemStatus）" },
    { "size / invalid / placeholder", "ControlSize / bool / wstring_view", "Md / false", "三档高度与校验状态" },
};

const ApiRow kInputTagEvents[] = {
    { "onChange", "void(std::vector<std::wstring>)", "", "标签增删后回报新集合" },
    { "onAddTag / onRemoveTag", "callback", "", "新增单枚标签、移除单枚标签回调" },
    { "onClear / onFocus / onBlur", "void()", "", "清空与焦点进出回调" },
};

const ApiRow kInputTagSlots[] = {
    { "prefix / suffix", "Slot", "", "输入框内前后置插槽" },
};

const char* const kInputTagTokens[] = { "tag.height", "tag.padding.x", "tag.radius",
                                        "select.tag.gap", "input.height", "input.padding.x",
                                        "input.radius", "input.border.width", "input.border.width.focus",
                                        "radius.sm", "space.sm", "font.base", "font.size.xs",
                                        "color.primary", "color.bg.page", "color.bg.card",
                                        "color.bg.hover", "color.bg.active", "color.border.base",
                                        "color.border.focus", "color.border.light", "color.text.primary",
                                        "color.text.regular", "color.text.placeholder",
                                        "color.text.disabled", "color.selection.bg",
                                        "color.composition.underline" };

// ---------------- 级联选择 ----------------

static const std::vector<CascaderOption> kCloudRegions = {
    { .value = L"cn",
      .label = L"中国",
      .children = { { .value = L"east",
                      .label = L"华东",
                      .children = { { .value = L"hz", .label = L"杭州", .isLeaf = true },
                                    { .value = L"sh", .label = L"上海", .isLeaf = true } } },
                    { .value = L"north",
                      .label = L"华北",
                      .children = { { .value = L"bj", .label = L"北京", .isLeaf = true } } } } },
    { .value = L"ap",
      .label = L"亚太",
      .children = { { .value = L"sg", .label = L"新加坡", .isLeaf = true },
                    { .value = L"syd", .label = L"悉尼（未开放）", .disabled = true, .isLeaf = true } } },
};

static const std::vector<CascaderOption> kAsyncRoots = {
    { .value = L"zone-1", .label = L"华东异步节点", .isLeaf = false },
    { .value = L"zone-2", .label = L"北美异步节点", .isLeaf = false },
};

void demoCascaderPath() {
    auto single = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"cn", L"east", L"hz" });
    auto multi = UseState<std::vector<std::vector<std::wstring>>>(
        std::vector<std::vector<std::wstring>>{ { L"cn", L"east", L"sh" }, { L"cn", L"north", L"bj" } });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(300.f), [&] {
                Cascader({ .value = single.get(),
                           .options = &kCloudRegions,
                           .filterable = true,
                           .clearable = true,
                           .placeholder = L"单选机房（可输入过滤）",
                           .onChange = [single](const std::vector<std::wstring>& values) { single.set(values); } },
                         Mod().fixedWidth(300.f));
                note(single.get().empty() ? L"未选择：value 是空路径"
                                          : L"value = " + join(single.get(), L" / "));
            });
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(300.f), [&] {
                Cascader({ .values = multi.get(),
                           .options = &kCloudRegions,
                           .multiple = true,
                           .collapseTags = true,
                           .maxCollapseTags = 2,
                           .clearable = true,
                           .placeholder = L"多选机房（勾选，父子联动）",
                           .onChangeMultiple =
                               [multi](const std::vector<std::vector<std::wstring>>& values) {
                                   multi.set(values);
                               } },
                         Mod().fixedWidth(300.f));
                note(L"values 共 " + std::to_wstring(multi.get().size()) + L" 条路径（首项：" +
                     (multi.get().empty() ? std::wstring(L"空") : join(multi.get().front(), L" / ")) + L"）");
            });
        });
    });
}

void demoCascaderAdvanced() {
    auto hoverPicked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"cn", L"north" });
    auto lazyPicked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{});

    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(280.f), [&] {
            Cascader({ .value = hoverPicked.get(),
                       .options = &kCloudRegions,
                       .checkStrictly = true,
                       .showAllLevels = false,
                       .clearable = true,
                       .placeholder = L"悬停展开 + 单选任意级",
                       .onChange = [hoverPicked](const std::vector<std::wstring>& v) { hoverPicked.set(v); },
                       .expandTrigger = CascaderExpandTrigger::Hover },
                     Mod().fixedWidth(280.f));
            note(L"expandTrigger=Hover · checkStrictly=true（点任意节点单选圆点）");
        });
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(280.f), [&] {
            Cascader({ .value = lazyPicked.get(),
                       .options = &kAsyncRoots,
                       .lazy = true,
                       .clearable = true,
                       .placeholder = L"异步懒加载下级节点",
                       .onChange = [lazyPicked](const std::vector<std::wstring>& v) { lazyPicked.set(v); },
                       .lazyLoadAsync = [](const CascaderOption& node, int level,
                                           const std::vector<std::wstring>&,
                                           std::function<void(std::vector<CascaderOption>)> resolve) {
                           const std::wstring prefix = node.value;
                           postDelayed(0.35, [prefix, level, resolve = std::move(resolve)] {
                               std::vector<CascaderOption> children;
                               children.push_back({ .value = prefix + L"-a", .label = prefix + L" · 集群 A", .isLeaf = level >= 1 });
                               children.push_back({ .value = prefix + L"-b", .label = prefix + L" · 集群 B", .isLeaf = true });
                               resolve(std::move(children));
                           });
                       } },
                     Mod().fixedWidth(280.f));
            note(lazyPicked.get().empty() ? L"点击父节点触发 lazyLoadAsync 与加载旋转圈"
                                          : L"异步选中：" + join(lazyPicked.get(), L" / "));
        });
    });
}

const Example kCascaderExamples[] = {
    { "单选路径、搜索与多选联动",
      "左：filterable 后面板按路径文本平铺；右：multiple 每级带勾选框并联动父子子树，超限折叠为 +N。",
      demoCascaderPath,
      R"cpp(Cascader({ .value = single.get(), .options = &kCloudRegions,
           .filterable = true, .clearable = true,
           .onChange = [single](const std::vector<std::wstring>& values) { single.set(values); } },
         Mod().fixedWidth(300.f));
Cascader({ .values = multi.get(), .options = &kCloudRegions,
           .multiple = true, .collapseTags = true, .maxCollapseTags = 2,
           .onChangeMultiple = [multi](const auto& values) { multi.set(values); } },
         Mod().fixedWidth(300.f));
)cpp" },
    { "悬停展开、任意级选择与异步懒加载",
      "expandTrigger = Hover 悬停展开；checkStrictly 支持单选任一级（带单选圆框）；lazyLoadAsync 按需异步拉取下级。",
      demoCascaderAdvanced,
      R"cpp(Cascader({ .value = picked.get(), .options = &kCloudRegions,
           .checkStrictly = true, .showAllLevels = false,
           .expandTrigger = CascaderExpandTrigger::Hover,
           .onChange = ... });
Cascader({ .value = lazyPicked.get(), .options = &kAsyncRoots, .lazy = true,
           .lazyLoadAsync = [](const auto& node, int level, const auto&, auto resolve) {
               postDelayed(0.35, [resolve] { resolve({ /* 子节点 */ }); });
           } });
)cpp" },
};

const ApiRow kCascaderProps[] = {
    { "value / values", "vector<wstring> / vector<vector<wstring>>", "", "单选路径或多选叶路径集合" },
    { "options", "const std::vector<CascaderOption>*", "nullptr", "选项树指针，同级 value 唯一" },
    { "expandTrigger", "CascaderExpandTrigger", "Click", "Click 点击展开 / Hover 悬停即展开下级列" },
    { "multiple / checkStrictly / showCheckedStrategy", "bool / Enum", "false / Child", "多选、任一级独立选中及 Child/Parent 勾选回传策略" },
    { "emitPath / showAllLevels / separator", "bool / wstring_view", "true / true / \" / \"", "完整路径或末级值、回显开关与分隔符" },
    { "filterable / filterMethod", "bool / callback", "false", "输入关键词平铺过滤并可定制匹配逻辑" },
    { "collapseTags / maxCollapseTags", "bool / int", "false / 2", "多选折叠标签" },
    { "lazy / lazyLoad / lazyLoadAsync", "bool / callback", "false", "同步或异步（带加载圈）按需拉取子节点" },
    { "clearable / disabled / size / invalid", "bool / ControlSize", "false / Md", "自动继承 FormItemStatus" },
};

const ApiRow kCascaderEvents[] = {
    { "onChange", "void(const std::vector<std::wstring>&)", "", "单选选中路径或清空时回调" },
    { "onChangeMultiple", "void(const std::vector<std::vector<std::wstring>>&)", "", "多选勾选集合变更回调" },
    { "onExpandChange / onVisibleChange", "callback", "", "展开级路径与浮层开合回调" },
    { "onRemoveTag / onClear / onFocus / onBlur", "callback", "", "删标签、清空与焦点回调" },
};

const ApiRow kCascaderSlots[] = {
    { "nodeSlot", "void(const CascaderOption&, bool isLeaf, int level)", "", "自定义节点行内容" },
    { "header / footer / emptySlot", "Slot", "", "浮层顶部、底部与空态插槽" },
};

const char* const kCascaderTokens[] = { "select.option.height", "select.option.padding.x",
                                       "select.dropdown.maxHeight", "select.tag.gap", "checkbox.size",
                                       "checkbox.gap", "checkbox.radius", "input.height", "input.padding.x",
                                       "input.radius", "input.border.width", "input.border.width.focus",
                                       "control.height.sm", "control.height.lg", "radius.sm", "radius.lg",
                                       "space.xs", "border.width", "popover.maxWidth", "font.base",
                                       "font.size.xs", "font.weight.medium", "z.dropdown",
                                       "color.primary", "color.primary.subtle", "color.text.onPrimary",
                                       "color.bg.page", "color.bg.card", "color.bg.hover",
                                       "color.border.base", "color.border.focus", "color.border.light",
                                       "color.border.lighter", "color.text.primary", "color.text.regular",
                                       "color.text.secondary", "color.text.placeholder",
                                       "color.text.disabled" };

// ---------------- 级联面板（独立内联组件）----------------

void demoCascaderPanelInline() {
    auto single = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"cn", L"east", L"hz" });
    auto multi = UseState<std::vector<std::vector<std::wstring>>>(
        std::vector<std::vector<std::wstring>>{ { L"cn", L"north", L"bj" } });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start).wrapItems(true), [&] {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                CascaderPanel({ .value = single.get(),
                                .options = &kCloudRegions,
                                .onChange = [single](const std::vector<std::wstring>& v) { single.set(v); },
                                .expandTrigger = CascaderExpandTrigger::Hover });
                note(L"单选面板（Hover 展开）：" + join(single.get(), L" / "));
            });
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                CascaderPanel({ .values = multi.get(),
                                .options = &kCloudRegions,
                                .multiple = true,
                                .onChangeMultiple = [multi](const auto& v) { multi.set(v); },
                                .showCheckedStrategy = CascaderCheckedStrategy::Parent });
                note(L"多选面板（Parent 合并回传）：共 " + std::to_wstring(multi.get().size()) + L" 项");
            });
        });
    });
}

const Example kCascaderPanelExamples[] = {
    { "独立级联面板（单选悬停与多选策略）",
      "CascaderPanel 直接嵌入页面或抽屉内，无触发器与弹出层；左侧单选 Hover 展开，右侧多选按 Parent 折叠回传整子树。",
      demoCascaderPanelInline,
      R"cpp(CascaderPanel({ .value = single.get(), .options = &kCloudRegions,
                .expandTrigger = CascaderExpandTrigger::Hover,
                .onChange = [single](const std::vector<std::wstring>& v) { single.set(v); } });
CascaderPanel({ .values = multi.get(), .options = &kCloudRegions,
                .multiple = true, .showCheckedStrategy = CascaderCheckedStrategy::Parent,
                .onChangeMultiple = [multi](const auto& v) { multi.set(v); } });
)cpp" },
};

const ApiRow kCascaderPanelProps[] = {
    { "Props", "CascaderProps", "", "完整复用 CascaderProps（options / multiple / checkStrictly / expandTrigger / showCheckedStrategy / lazyLoadAsync / nodeSlot）" },
};

const ApiRow kCascaderPanelEvents[] = {
    { "onChange / onChangeMultiple / onExpandChange", "callback", "", "与 Cascader 完全一致" },
};

const char* const kCascaderPanelTokens[] = { "select.option.height", "select.option.padding.x", "radius.md",
                                             "color.bg.card", "color.border.base", "color.primary" };

}  // namespace

void RegisterAdditionsPickers(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "tree-select", .group = "表单", .title = "树选择",
        .desc = "下拉面板里选层级节点，支持单选/多选复选框、父子联动、过滤与任意级选择。",
        .intro = "TreeSelect = Select 触发器 + 覆盖层 + Tree：同时支持单选叶子与 multiple 多选复选框，"
                 "触发器按 showAllLevels 与 separator 拼装路径回显，并在关闭后跨开合记忆折叠状态。",
        .points = "单多选通吃：multiple 开启多选复选框与标签芯片，支持 Backspace 删末标签\n"
                  "任意级与联动：checkStrictly 允许单选父节点且多选互不联动；false 时单选只选叶子\n"
                  "路径回显：showAllLevels 为真按祖先路径拼接，cacheData 可为懒加载节点提供标签兜底\n"
                  "键盘导航：展开态 ↓ 键切入内部 Tree 行导航，Esc 一键收起回锚点",
        .examples = kTreeSelectExamples, .exampleCount = std::size(kTreeSelectExamples),
        .props = kTreeSelectProps, .propCount = std::size(kTreeSelectProps),
        .events = kTreeSelectEvents, .eventCount = std::size(kTreeSelectEvents),
        .slots = kTreeSelectSlots, .slotCount = std::size(kTreeSelectSlots),
        .tokens = kTreeSelectTokens, .tokenCount = std::size(kTreeSelectTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "autocomplete", .group = "表单", .title = "自动补全",
        .desc = "输入框 + 建议浮层：防抖同步/异步取数、片段高亮、自定义行模板与键盘选择。",
        .intro = "Autocomplete 让输入框承担文本编辑与 IME，支持同步 fetchSuggestions 与异步 fetchAsync(query, cb)，"
                 "内置防抖令牌防竞态并透传 Input 全套形态属性与插槽。",
        .points = "同步与异步：fetchAsync 非空优先于 fetchSuggestions，内部自动管理 loading 态与过期丢弃\n"
                  "光标防打断：浮层按 dismissIgnoreAnchor 开启，在建议栏拖滚动条也不会误触发失焦收起\n"
                  "键盘：↓ 自动弹出建议列表，↑↓ 高亮切换（支持 loopNavigation），Enter 确认",
        .examples = kAutocompleteExamples, .exampleCount = std::size(kAutocompleteExamples),
        .props = kAutocompleteProps, .propCount = std::size(kAutocompleteProps),
        .events = kAutocompleteEvents, .eventCount = std::size(kAutocompleteEvents),
        .slots = kAutocompleteSlots, .slotCount = std::size(kAutocompleteSlots),
        .tokens = kAutocompleteTokens, .tokenCount = std::size(kAutocompleteTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "input-tag", .group = "表单", .title = "标签输入",
        .desc = "输入框外观内的多标签：实时分隔符切分、多行折行、折叠 +N、粘贴拆分与失焦保存。",
        .intro = "InputTag 复用单行输入框编辑模型与 IME 组合流，支持单行折叠 +N 与多行自动折行两种排版，"
                 "可通过 triggerSpace、delimiter、saveOnBlur 适配不同高频录入场景。",
        .points = "实时切分：键入 delimiter 立即落盘为标签，Ctrl+V 粘贴保留尾部草稿\n"
                  "失焦保存：saveOnBlur 默认开启，失焦自动将未提交草稿生成为标签\n"
                  "两种排布：collapseTags = false 自动多行换行；true 单行截断并给出 +N 数量提示",
        .examples = kInputTagExamples, .exampleCount = std::size(kInputTagExamples),
        .props = kInputTagProps, .propCount = std::size(kInputTagProps),
        .events = kInputTagEvents, .eventCount = std::size(kInputTagEvents),
        .slots = kInputTagSlots, .slotCount = std::size(kInputTagSlots),
        .tokens = kInputTagTokens, .tokenCount = std::size(kInputTagTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "cascader", .group = "表单", .title = "级联选择",
        .desc = "逐列展开的多级选择器：点击/悬停展开、单选任意级、多选策略与异步懒加载。",
        .intro = "Cascader 每级一列并高亮整条激活路径（inActivePath），支持单选任一级（checkStrictly 带单选圆点）、"
                 "多选按 Child/Parent 策略回传路径集合，以及 lazyLoadAsync 带加载态的动态下钻。",
        .points = "展开触发：expandTrigger 支持 Click 点击与 Hover 悬停展开下一列\n"
                  "单多选语义：checkStrictly 控制单选任一级及多选父子去联动；showCheckedStrategy 控制折叠回传叶子或父节点\n"
                  "异步懒加载：lazyLoadAsync 返回子节点前在行尾展示加载旋转圈",
        .examples = kCascaderExamples, .exampleCount = std::size(kCascaderExamples),
        .props = kCascaderProps, .propCount = std::size(kCascaderProps),
        .events = kCascaderEvents, .eventCount = std::size(kCascaderEvents),
        .slots = kCascaderSlots, .slotCount = std::size(kCascaderSlots),
        .tokens = kCascaderTokens, .tokenCount = std::size(kCascaderTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "cascader-panel", .group = "表单", .title = "级联面板",
        .desc = "无触发器与弹出层的独立级联面板，适合内嵌筛选条、卡片配置或自定义弹层。",
        .intro = "CascaderPanel 与 Cascader 共用同一份树模型与多级展开逻辑，直接作为普通布局容器参与父级排版。",
        .points = "零浮层开销：无 PickerTrigger 与 Overlay 包裹，尺寸与边框通过 Modifier 控制\n"
                  "特性全继承：单多选、Hover 展开、checkStrictly、showCheckedStrategy 与 nodeSlot 全部可用",
        .examples = kCascaderPanelExamples, .exampleCount = std::size(kCascaderPanelExamples),
        .props = kCascaderPanelProps, .propCount = std::size(kCascaderPanelProps),
        .events = kCascaderPanelEvents, .eventCount = std::size(kCascaderPanelEvents),
        .tokens = kCascaderPanelTokens, .tokenCount = std::size(kCascaderPanelTokens), .status = "新增" });
}

}  // namespace showcase
