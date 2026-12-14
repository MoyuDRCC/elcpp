// 组件规范 · 长尾增补：漫游引导 / 水印 / 验证码输入 / 提及输入。
// 四个组件都受控：开合、步骤、正文、验证码全部留在示例里的 UseState，组件只回调请求。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace showcase {
namespace {

// 小号说明文字：在 font.base 上覆盖字号，行高交回字体自身
void note(const std::wstring& text) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.lineHeight = 0.f;
    Text(TextProps{ .content = text, .color = Tk::kColorTextSecondary, .wrap = true, .fontSpec = &font });
}

// 开关旁的单行标签
void switchLabel(std::wstring_view text) {
    StyledText(text, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
}

// ---------------- 漫游引导 ----------------

// 步骤文案：target 每帧由节点引用填，其余字段是静态数据
struct GuideStepText {
    const wchar_t* title;
    const wchar_t* description;
    Placement placement;
};

static const GuideStepText kGuideText[] = {
    { L"第一步 · 搜索", L"组件与页面的统一入口：输入关键词后直接跳到对应节。", Placement::BelowCenter },
    { L"第二步 · 发布", L"改完样式从这里发布，右侧预览会跟着刷新。", Placement::AboveCenter },
    { L"第三步 · 结束", L"这一步没有目标：气泡居中且不挖洞，用来收尾。", Placement::Center },
};

// 三步引导：目标节点先用 Box 发射取得 NodeRef，再把 ref 交给 Tour 挖洞与锚定气泡。
// NodeRef 存的是元素 id（按树中位置逐帧重算），所以 ref 当帧取用即可，不必进 State。
void demoGuide() {
    auto open = UseState(false);
    auto current = UseState(0);
    const bool running = open.get();
    const int step = current.get();

    NodeRef searchTarget{};
    NodeRef publishTarget{};

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(460.f), [&] {
        // 两个目标无条件发射在最前：树形稳定，元素 id 才不会因下方的条件分支而前移
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            searchTarget = Box(Mod()
                                   .growWeight(1.f)
                                   .padding(Tok::number(Tk::kSpaceSm), 7.f)
                                   .radius(Tok::number(Tk::kRadiusSm))
                                   .border(Tok::color(Tk::kColorBorderBase))
                                   .background(Tok::color(Tk::kColorBgCard)),
                               [&] {
                                   StyledText(L"搜索组件、页面或 API…", makeFont(Tk::kFontSizeSm),
                                              Tk::kColorTextPlaceholder);
                               });
            publishTarget = Box(Mod(), [&] {
                Button({ .label = L"发布", .type = ButtonType::Primary });
            });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = running ? L"引导进行中" : L"开始引导",
                     .disabled = running,
                     .onClick = [open, current] {
                         current.set(0);
                         open.set(true);
                     } });
            switchLabel(running ? L"跟随气泡导航" : L"三步：搜索 → 发布 → 结束");
        });
        const std::wstring total = std::to_wstring(std::size(kGuideText));
        note(running ? L"第 " + std::to_wstring(step + 1) + L" / " + total +
                           L" 步：气泡里可上一步、下一步、跳过或关闭，键盘 ← → Esc 同样生效"
                     : L"点开始后遮罩按 target 挖洞；关闭与跳过都走 onClose，最后一步的「完成」走 onFinish");
    });

    // 步骤表只在本帧有效（头文件约定）：每帧按当帧的 target 重新拼一份
    const NodeRef targets[] = { searchTarget, publishTarget, NodeRef{} };
    std::vector<TourStep> steps;
    steps.reserve(std::size(kGuideText));
    for (size_t i = 0; i < std::size(kGuideText); ++i) {
        steps.push_back(TourStep{ .target = targets[i],
                                  .title = kGuideText[i].title,
                                  .description = kGuideText[i].description,
                                  .placement = kGuideText[i].placement });
    }

    Tour({ .steps = &steps,
           .current = step,
           .open = running,
           .onChange = [current](int index) { current.set(index); },
           .onClose = [open, current] {
               open.set(false);
               current.set(0);
           },
           .onFinish = [open, current] {
               open.set(false);
               current.set(0);
           },
           .nextText = L"下一步",
           .prevText = L"上一步",
           .finishText = L"完成",
           .skipText = L"跳过",
           .mask = true,
           .holePadding = 6.f });
}

const Example kTourExamples[] = {
    { "三步引导",
      "两个目标分别是搜索框与发布按钮，第三步不挂 target；气泡内的导航与键盘都由组件完成。",
      demoGuide,
      R"cpp(// 目标先发射，Box 的返回值即 NodeRef
NodeRef search = Box(Mod().padding(8.f), [&] { Text(L"搜索组件…"); });
NodeRef publish = Box(Mod(), [&] { Button({ .label = L"发布" }); });

// steps 只在本帧有效，每帧按当前 target 重新拼
std::vector<TourStep> steps = {
    { .target = search, .title = L"第一步 · 搜索", .placement = Placement::BelowCenter },
    { .target = publish, .title = L"第二步 · 发布", .placement = Placement::AboveCenter },
    { .title = L"第三步 · 结束", .placement = Placement::Center },
};

auto open = UseState(true);
auto current = UseState(0);
Tour({ .steps = &steps, .current = current.get(), .open = open.get(),
       .onChange = [current](int i) { current.set(i); },
       .onClose = [open] { open.set(false); },
       .onFinish = [open] { open.set(false); } });
)cpp" },
};

const ApiRow kTourProps[] = {
    { "steps", "const std::vector<TourStep>*", "nullptr", "步骤表，只在本次渲染内有效（target 逐帧变）" },
    { "current", "int", "0", "受控当前步下标，越界按 0..count-1 钳制" },
    { "open", "bool", "false", "受控开合；false 时不发射任何节点" },
    { "nextText", "wstring_view", "L\"下一步\"", "非末步的主按钮文案" },
    { "prevText", "wstring_view", "L\"上一步\"", "非首步的次要按钮文案" },
    { "finishText", "wstring_view", "L\"完成\"", "末步主按钮文案" },
    { "skipText", "wstring_view", "L\"跳过\"", "跳过按钮文案；空串不显示" },
    { "mask", "bool", "true", "画 color.mask 遮罩并按高亮区挖洞" },
    { "showClose", "bool", "true", "标题行右侧关闭按钮" },
    { "closeOnEsc", "bool", "true", "Esc 触发 onClose（← → 始终可用）" },
    { "holePadding", "float", "0", "高亮区外扩量，<= 0 取 space.xs" },
    { "closeIcon", "TokenId", "icon.close", "关闭按钮图标 token" },
    { "steps[].target", "NodeRef", "{}", "高亮目标；为空时气泡居中且不挖洞" },
    { "steps[].title", "wstring_view", "", "气泡标题，同时用作无障碍标签" },
    { "steps[].description", "wstring_view", "", "气泡正文，空则只留标题与底栏" },
    { "steps[].placement", "Placement", "BelowCenter", "气泡相对目标的方位，越界自动翻转" },
};

const ApiRow kTourEvents[] = {
    { "onChange", "void(int)", "", "请求切步（上一步 / 下一步 / ← →），由调用方回写 current" },
    { "onClose", "void()", "", "关闭按钮、Esc 与「跳过」都归到这里" },
    { "onFinish", "void()", "", "末步「完成」；为空时退化成 onClose" },
};

const char* const kTourTokens[] = {
    "color.mask",           "color.bg.card",        "color.bg.hover",         "color.border.base",
    "color.text.primary",   "color.text.secondary", "color.text.placeholder", "radius.lg",
    "radius.sm",            "space.xs",             "space.sm",               "border.width",
    "font.base",            "font.size.lg",         "font.size.xs",           "font.weight.semibold",
    "dialog.padding",       "popover.maxWidth",     "z.overlay",              "z.dialog",
    "icon.close",
};

// ---------------- 水印 ----------------

// 卡片正文：静态文案行，避免示例里堆字符串
static const wchar_t* const kChangeLogLines[] = {
    L"窗口 11-23 22:00 - 23:00 · 影响华东 1 区 3 台节点",
    L"审批：李楠（研发）→ 周航（运维值班），当前状态：待执行",
    L"回滚预案：切换流量到 edg-1147，30 秒内生效",
};

// 文本水印：text 为空即不绘制，所以开关只切文案、不改树形；整块节点不拦指针
void demoWatermarkCard() {
    auto shown = UseState(true);
    auto overlay = UseState(true);
    const bool on = shown.get();
    const bool above = overlay.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(460.f), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center), [&] {
            Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                Switch({ .checked = on, .onChange = [shown](bool v) { shown.set(v); } });
                switchLabel(L"显示水印");
            });
            Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                Switch({ .checked = above, .onChange = [overlay](bool v) { overlay.set(v); } });
                switchLabel(L"画在内容之上");
            });
        });
        Watermark({ .text = on ? L"内部资料 · 禁止外传" : L"",
                    .rotate = -22.f,
                    .opacity = 0.14f,
                    .layer = above ? WatermarkLayer::Overlay : WatermarkLayer::Background },
                  [&] {
                      Column(Mod()
                                 .gapSize(Tok::number(Tk::kSpaceXs))
                                 .padding(Tok::number(Tk::kSpaceLg))
                                 .radius(Tok::number(Tk::kRadiusLg))
                                 .border(Tok::color(Tk::kColorBorderLight))
                                 .background(Tok::color(Tk::kColorBgCard)),
                             [&] {
                                 StyledText(L"变更单 CR-2041 · 边缘网关灰度发布", makeFont(Tk::kFontSizeBase, 600),
                                            Tk::kColorTextPrimary);
                                 for (const wchar_t* line : kChangeLogLines) {
                                     StyledText(line, makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular, Mod(),
                                                Align::Start, 0);
                                 }
                             });
                  },
                  Mod().fixedWidth(460.f));
        note(L"平铺网格由文本尺寸 + space.xl 推出；Overlay 压住内容防截屏外传，Background 只当底纹");
    });
}

const Example kWatermarkExamples[] = {
    { "卡片水印与层级",
      "开关只切 text（空串不绘制）与 layer；水印整块不参与命中，点击穿透到卡片。",
      demoWatermarkCard,
      R"cpp(auto shown = UseState(true);
Watermark({ .text = shown.get() ? L"内部资料 · 禁止外传" : L"",
            .rotate = -22.f,
            .opacity = 0.14f,
            .layer = WatermarkLayer::Overlay },
          [&] {
              Column(Mod().padding(16.f).background(Tok::color(Tk::kColorBgCard)), [&] {
                  Text(L"变更单 CR-2041");
                  Text(L"窗口 11-23 22:00 - 23:00");
              });
          });
Switch({ .checked = shown.get(), .onChange = [shown](bool on) { shown.set(on); } });
)cpp" },
};

const ApiRow kWatermarkProps[] = {
    { "text", "wstring_view", "L\"内部资料\"", "水印文案；空串表示不绘制" },
    { "color", "Color", "透明", "水印色；alpha 为 0 时取 color.text.placeholder" },
    { "fontSize", "float", "0", "字号；<= 0 取 font.size.sm" },
    { "rotate", "float", "-22", "旋转角度（度），负值逆时针" },
    { "opacity", "float", "0.12", "0..1，只改 color 的透明度；<= 0 保留 token 原有透明度" },
    { "gapX", "float", "0", "平铺水平间距；<= 0 取 space.xl" },
    { "gapY", "float", "0", "平铺垂直间距；<= 0 取 space.xl" },
    { "repeat", "bool", "true", "false 只在内容中心画一个" },
    { "layer", "WatermarkLayer", "Overlay", "Overlay 画在内容之上 / Background 画在内容之下" },
};

const char* const kWatermarkTokens[] = { "color.text.placeholder", "font.base", "font.size.sm", "space.xl" };

// ---------------- 验证码输入 ----------------

// 6 位口令：受控 value，回显与清空都读同一份 State
void demoOtpCode() {
    auto code = UseState<std::wstring>(std::wstring{});
    auto masked = UseState(false);
    const std::wstring& value = code.get();
    const bool hidden = masked.get();
    const std::wstring shownValue = value.empty() ? std::wstring(L"（未输入）") : value;

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(460.f), [&] {
        InputOtp({ .length = 6,
                   .value = value,
                   .onChange = [code](std::wstring next) { code.set(std::move(next)); },
                   .mask = hidden });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                Switch({ .checked = hidden, .onChange = [masked](bool v) { masked.set(v); } });
                switchLabel(L"掩码显示");
            });
            Button({ .label = L"清空",
                     .size = ControlSize::Sm,
                     .disabled = value.empty(),
                     .onClick = [code] { code.set(std::wstring{}); } });
            switchLabel(L"当前值 " + shownValue + L"（" + std::to_wstring(value.size()) + L"/6）");
        });
        note(L"输入自动跳格、退格回退一格、Ctrl+V 逐格铺开；活动格是组件内部状态，内容全部受控");
    });
}

// 风格变体、分隔符、仅数字校验与填满回调
void demoOtpVariants() {
    auto filled = UseState<std::wstring>(L"4829");
    auto under = UseState<std::wstring>(L"12");
    auto finished = UseState<std::wstring>(L"");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(460.f), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            InputOtp({ .length = 4,
                       .value = filled.get(),
                       .onChange = [filled](std::wstring v) { filled.set(std::move(v)); },
                       .size = ControlSize::Sm,
                       .validator = [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; },
                       .type = InputOtpType::Filled,
                       .separatorFn = [](int i) -> std::wstring { return i == 1 ? L"-" : L""; },
                       .onFinish = [finished](std::wstring full) { finished.set(std::move(full)); } });
            InputOtp({ .length = 6,
                       .value = under.get(),
                       .onChange = [under](std::wstring v) { under.set(std::move(v)); },
                       .size = ControlSize::Lg,
                       .type = InputOtpType::Underlined,
                       .separator = L"·" });
        });
        note(finished.get().empty() ? L"上方 4 位 Filled（只收数字）填满后触发 onFinish"
                                    : L"onFinish 收到：" + finished.get());
    });
}

const Example kInputOtpExamples[] = {
    { "6 位验证码与掩码",
      "value 与 onChange 成对；掩码只改绘制，清空按钮把同一份 State 写回空串。",
      demoOtpCode,
      R"cpp(auto code = UseState<std::wstring>(std::wstring{});
InputOtp({ .length = 6,
           .value = code.get(),
           .onChange = [code](std::wstring next) { code.set(std::move(next)); },
           .mask = false });
Text(L"当前值 " + code.get());
)cpp" },
    { "样式变体、分隔符与数字校验",
      "type 切 Outlined / Filled / Underlined，separator / separatorFn 插分隔符，validator 过滤字符，onFinish 填满触发。",
      demoOtpVariants,
      R"cpp(InputOtp({ .length = 4, .value = code.get(),
           .onChange = [code](std::wstring v) { code.set(std::move(v)); },
           .onFinish = [](std::wstring full) { /* 验证提交 */ },
           .validator = [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; },
           .type = InputOtpType::Filled,
           .separatorFn = [](int i) -> std::wstring { return i == 1 ? L"-" : L""; } });
)cpp" },
};

const ApiRow kInputOtpProps[] = {
    { "length", "int", "6", "格数，值按格顺序密集存放" },
    { "value", "wstring", "", "受控值：第 i 个字符进第 i 格，超出 length 的部分被忽略" },
    { "mask", "bool", "false", "掩码显示（圆点）" },
    { "disabled", "bool", "false", "禁用：置灰、不进焦点链、不收按键" },
    { "readonly", "bool", "false", "只读：可移动光标/复制，不改内容" },
    { "size", "ControlSize", "Md", "Sm / Md / Lg，决定格高 24 / 32 / 40" },
    { "cellWidth", "float", "0", "> 0 固定格宽；<= 0 用格高（方形格）" },
    { "type", "InputOtpType", "Outlined", "Outlined 描边 / Filled 填充 / Underlined 下划线" },
    { "separator / separatorFn", "wstring_view / fn(int)", "", "格间静态或动态分隔符" },
    { "validator", "bool(wchar_t)", "nullptr", "字符准入校验（如只允许数字）" },
};

const ApiRow kInputOtpEvents[] = {
    { "onChange", "void(std::wstring)", "", "逐字符输入、退格、删除或粘贴后回报新值" },
    { "onFinish", "void(std::wstring)", "", "长度达到 length 时回调完整口令" },
    { "onFocus / onBlur", "void()", "", "焦点进出回调" },
};

const char* const kInputOtpTokens[] = {
    "control.height.sm",    "control.height.md",     "control.height.lg",       "space.sm",
    "input.radius",         "input.border.width",    "input.border.width.focus", "border.width",
    "color.bg.page",        "color.bg.card",         "color.border.base",       "color.border.focus",
    "color.text.primary",   "color.text.disabled",   "color.primary",           "font.base",
    "font.size.lg",
};

// ---------------- 提及输入 ----------------

// 建议候选：本地成员表与话题表
static const std::vector<MentionItem> kMentionMembers = {
    { .key = L"wang-ke", .label = L"王珂", .description = L"研发 · 杭州" },
    { .key = L"zhou-hang", .label = L"周航", .description = L"运维 · 杭州" },
    { .key = L"li-nan", .label = L"李楠", .description = L"研发 · 北京" },
    { .key = L"chen-yu", .label = L"陈昱", .description = L"设计 · 上海", .disabled = true },
    { .key = L"oncall", .label = L"运维值班", .description = L"群组 · 7×24" },
};

static const std::vector<MentionItem> kMentionTopics = {
    { .key = L"release", .label = L"灰度发布", .description = L"版本发布频道" },
    { .key = L"incident", .label = L"故障复盘", .description = L"事故跟踪" },
    { .key = L"perf", .label = L"性能优化", .description = L"渲染与功耗" },
};

std::vector<MentionItem> mentionSuggestions(std::wstring_view query) {
    std::vector<MentionItem> hits;
    for (const MentionItem& member : kMentionMembers) {
        if (query.empty() || member.label.find(query) != std::wstring::npos ||
            member.key.find(query) != std::wstring::npos) {
            hits.push_back(member);
        }
    }
    return hits;
}

// 评论框：多行正文 + @ 建议 + 光标定位弹层
void demoMentionComment() {
    auto draft = UseState<std::wstring>(std::wstring{});
    auto picked = UseState<std::wstring>(std::wstring{});
    const std::wstring& value = draft.get();
    const std::wstring& who = picked.get();
    const std::wstring status = who.empty()
        ? L"输入 @ 触发建议：跟随光标弹出，↑↓ 移动、Enter 选中、Esc 收起"
        : L"最近选中 " + who + L" · 正文 " + std::to_wstring(value.size()) + L" 字";

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(460.f), [&] {
        Mention({ .value = value,
                  .suggestions = mentionSuggestions,
                  .onSelect = [picked](const MentionItem& item) { picked.set(item.label); },
                  .onChange = [draft](std::wstring next) { draft.set(std::move(next)); },
                  .maxLength = 200,
                  .placeholder = L"输入 @ 提及成员，回车选中建议",
                  .minLines = 3,
                  .maxSuggestions = 6,
                  .anchorAtCaret = true },
                Mod());
        note(status);
    });
}

// 多前缀（@ 成员 / # 话题）+ 整体删标签 + 面板头部插槽
void demoMentionAdvanced() {
    auto draft = UseState<std::wstring>(L"请 @王珂 跟进 #灰度发布 ");
    auto lastTrigger = UseState<std::wstring>(L"");
    auto activePrefix = UseState<wchar_t>(L'@');

    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(460.f), [&] {
        Mention({ .value = draft.get(),
                  .suggestions = [activePrefix](std::wstring_view query) {
                      const auto& pool = (activePrefix.peek() == L'#') ? kMentionTopics : kMentionMembers;
                      std::vector<MentionItem> hits;
                      for (const auto& item : pool) {
                          if (query.empty() || item.label.find(query) != std::wstring::npos ||
                              item.key.find(query) != std::wstring::npos) {
                              hits.push_back(item);
                          }
                      }
                      return hits;
                  },
                  .onChange = [draft](std::wstring next) { draft.set(std::move(next)); },
                  .placeholder = L"支持 @ 成员 与 # 话题；Backspace 整段删标签",
                  .multiline = false,
                  .prefixes = L"@#",
                  .whole = true,
                  .anchorAtCaret = true,
                  .onSearch = [lastTrigger, activePrefix](std::wstring_view query, wchar_t pfx) {
                      activePrefix.set(pfx);
                      lastTrigger.set(std::wstring(1, pfx) + std::wstring(query));
                  },
                  .header = [] {
                      FontSpec f = Tok::font(Tk::kFontBase);
                      f.size = Tok::number(Tk::kFontSizeXs);
                      f.lineHeight = 0.f;
                      Text(TextProps{ .content = L"↑↓ 选择 · 禁用项不可选", .color = Tk::kColorTextPlaceholder, .fontSpec = &f },
                           Mod().padding(Tok::number(Tk::kSpaceSm), 4.f));
                  } },
                Mod());
        note(lastTrigger.get().empty() ? L"prefixes = \"@#\" · whole = true 整体删"
                                       : L"最近触发筛选：" + lastTrigger.get());
    });
}

const Example kMentionExamples[] = {
    { "评论提及与光标跟随",
      "suggestions 按光标前最后一个触发符后的查询串取候选；anchorAtCaret 让浮层紧贴文本光标。",
      demoMentionComment,
      R"cpp(Mention({ .value = draft.get(),
          .suggestions = suggest,
          .onSelect = [](const MentionItem& item) { /* 记下 item.key */ },
          .onChange = [draft](std::wstring next) { draft.set(std::move(next)); },
          .placeholder = L"输入 @ 提及成员",
          .minLines = 3,
          .anchorAtCaret = true });
)cpp" },
    { "多前缀、整体删除与面板头部",
      "prefixes + onSearch 感知当前前缀并切换候选集；whole = true 让退格一次删掉整个已插入的提及片段。",
      demoMentionAdvanced,
      R"cpp(Mention({ .value = draft.get(),
          .suggestions = [&](std::wstring_view query) {
              return activePfx.peek() == L'#' ? queryTopics(query) : queryMembers(query);
          },
          .onChange = [draft](std::wstring next) { draft.set(std::move(next)); },
          .prefixes = L"@#",
          .whole = true,
          .onSearch = [&](std::wstring_view query, wchar_t pfx) { activePfx.set(pfx); } });
)cpp" },
};

const ApiRow kMentionProps[] = {
    { "value", "wstring", "", "受控正文；选中建议后把触发片段替换成「prefix + 标签 + split」再回调" },
    { "suggestions", "std::vector<MentionItem>(wstring_view)", "nullptr", "按查询串取候选" },
    { "prefixes", "wstring_view", "空", "多触发字符集（如 L\"@#\"），非空时优先于 trigger" },
    { "split", "wchar_t", "L' '", "选中后在标签尾部插入的分隔字符" },
    { "whole", "bool", "false", "Backspace 光标落在已插入标签末尾时整段删" },
    { "anchorAtCaret", "bool", "true", "建议浮层紧贴文本光标位置（单行与多行均支持）" },
    { "loading / disabled / readonly", "bool", "false", "加载态、禁用态、只读态（均继承 FormItemStatus）" },
    { "maxLength / multiline / minLines / maxLines", "int / bool", "0 / true / 3 / 0", "输入约束与多行高度控制" },
    { "trigger / noMatchText / maxSuggestions", "wchar_t / wstring_view / int", "L'@' / 无匹配 / 0", "触发符、空文案与条数上限" },
};

const ApiRow kMentionEvents[] = {
    { "onChange", "void(std::wstring)", "", "每次编辑回报新正文（选中或 whole 删除后都会回调）" },
    { "onSelect / onSelectWithPrefix", "void(const MentionItem&, ...)", "", "选中建议项及其触发前缀回调" },
    { "onSearch", "void(wstring_view query, wchar_t prefix)", "", "触发字符后面开始搜索时回调" },
    { "onWholeRemove", "void(wstring_view value)", "", "whole 模式下整段删除提及标签时回调" },
};

const ApiRow kMentionSlots[] = {
    { "labelSlot", "void(const MentionItem&, bool active)", "", "自定义每条候选行内容" },
    { "header / footer", "Slot", "", "固定在建议面板顶部与底部的插槽" },
};

const char* const kMentionTokens[] = {
    "select.option.height",   "select.dropdown.maxHeight", "radius.sm",          "radius.md",
    "space.xs",               "space.sm",                  "color.bg.hover",     "color.bg.card",
    "color.border.base",      "color.text.primary",       "color.text.regular", "color.text.secondary",
    "color.text.placeholder", "z.dropdown",                "font.base",          "font.size.xs",
};

// ---------------- 登记 ----------------

}  // namespace

void RegisterAdditionsLongtail(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "tour", .group = "导航", .title = "漫游引导",
        .desc = "新手引导：整窗遮罩按目标挖洞，气泡锚定到目标旁逐步讲解。",
        .intro = "Tour 完全受控：open 决定是否发射，current 决定讲第几步，onChange / onClose / onFinish "
                 "只报告请求，状态由调用方回写。target 是 NodeRef，必须在 Tour 之前把目标节点发射出来——"
                 "组件用它的矩形挖洞并锚定气泡；取不到目标时气泡退化为窗口居中且不挖洞。"
                 "steps 指针只在本帧有效，target 变化后重新拼一份即可。",
        .points = "先有目标再有引导：target 来自 Box / Row / Scroll 的返回值，同帧发射后才查得到矩形\n"
                  "树形要稳：开合只改 props 别改节点数量，否则元素 id 前移会让旧 ref 指错节点\n"
                  "导航内置：上一步 / 下一步 / 跳过 / 关闭按钮与 ← → Esc 都由组件完成\n"
                  "遮挡策略：mask 打开遮罩，holePadding 调高亮区外扩量，target 为空即整窗压暗",
        .examples = kTourExamples, .exampleCount = std::size(kTourExamples),
        .props = kTourProps, .propCount = std::size(kTourProps),
        .events = kTourEvents, .eventCount = std::size(kTourEvents),
        .tokens = kTourTokens, .tokenCount = std::size(kTourTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "watermark", .group = "其它", .title = "水印",
        .desc = "内容水印：文本按网格旋转平铺，可压在路上或铺成底纹，不拦指针。",
        .intro = "Watermark 是一层包装：内容交给它，水印用同一份绘制函数平铺在内容之上（Overlay）"
                 "或内容之下（Background），整块节点关闭命中测试，点击穿透到内容。"
                 "文本为空或容器尺寸为 0 时不绘制，所以开关水印只要切 text，不必增删节点。",
        .points = "层级选择：Overlay 压住内容防截屏外传，Background 只当底纹不挡阅读\n"
                  "透明度：opacity 只调整 color 的透明度，color.a 为 0 时取 color.text.placeholder\n"
                  "平铺节奏：gapX / gapY 是格间空隙，<= 0 取 space.xl；repeat = false 只在中心画一个\n"
                  "尺寸来源：内容自然尺寸或 Modifier 给的尺寸，纯水印块可直接用 Modifier 占位",
        .examples = kWatermarkExamples, .exampleCount = std::size(kWatermarkExamples),
        .props = kWatermarkProps, .propCount = std::size(kWatermarkProps),
        .tokens = kWatermarkTokens, .tokenCount = std::size(kWatermarkTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "input-otp", .group = "表单", .title = "验证码输入",
        .desc = "一次性口令输入：逐格光标、自动跳格，内容完全受控。",
        .intro = "InputOtp 把值按格顺序密集存放（value[i] 即第 i 格），只有「活动格」是组件内部状态。"
                 "字符插在光标处并自动前进一格，退格回退一格，粘贴或输入法提交会从活动格起逐格铺开、填满即止。",
        .points = "受控成对：value 与 onChange 必须成对使用，回调里回写同一份字符串\n"
                  "格数与宽度：length 定格数，cellWidth <= 0 时用格高做方形格，size 三档改格高\n"
                  "掩码：mask 只改绘制（圆点），值本身不变\n"
                  "键盘：← → / Home / End 移光标，Delete 删当前格，Ctrl+V 粘贴整串",
        .examples = kInputOtpExamples, .exampleCount = std::size(kInputOtpExamples),
        .props = kInputOtpProps, .propCount = std::size(kInputOtpProps),
        .events = kInputOtpEvents, .eventCount = std::size(kInputOtpEvents),
        .tokens = kInputOtpTokens, .tokenCount = std::size(kInputOtpTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "mention", .group = "表单", .title = "提及输入",
        .desc = "多行正文 + @ 建议浮层：候选来自回调，选中后把查询片段替换成标签。",
        .intro = "Mention 复用 Input 承担编辑与输入法，只在输入变化时取一次候选：查询串是最后一个触发符之后的片段，"
                 "含空白说明这次 @ 已经结束，浮层随即收起。选中后把「触发符 + 查询串」整段替换成「@标签 」，"
                 "并先回调 onSelect、再回调 onChange 交出新正文。输入框本体沿用 input.* token，浮层行取 select.option.height。",
        .points = "候选来源：suggestions 收到查询串后返回列表，本地成员表直接过滤即可，不必做防抖\n"
                  "提交顺序：onSelect 先报选中的条目，onChange 再交出替换后的正文，回写正文即完成编辑\n"
                  "空结果：noMatchText 非空时弹一行占位提示，空串则无候选不弹浮层\n"
                  "键盘：↑↓ 移动高亮、Enter 选中、Esc 收起；浮层高度受 select.dropdown.maxHeight 限制",
        .examples = kMentionExamples, .exampleCount = std::size(kMentionExamples),
        .props = kMentionProps, .propCount = std::size(kMentionProps),
        .events = kMentionEvents, .eventCount = std::size(kMentionEvents),
        .slots = kMentionSlots, .slotCount = std::size(kMentionSlots),
        .tokens = kMentionTokens, .tokenCount = std::size(kMentionTokens), .status = "新增" });
}

}  // namespace showcase
