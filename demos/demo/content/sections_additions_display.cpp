// 组件规范 · 新增展示组：步骤条 / 折叠面板 / 描述列表 / 统计数值 / 时间线 / 骨架屏 / 头像。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace showcase {
namespace {

// ---------------- 步骤条 ----------------

// 结账四步：标题与描述都走 Text，图标行由 Steps 自绘
static const std::vector<StepItem> kCheckoutSteps = {
    { .title = L"填写账号", .description = L"邮箱与登录密码" },
    { .title = L"验证身份", .description = L"短信验证码或扫码" },
    { .title = L"完善资料", .description = L"企业与开票信息" },
    { .title = L"提交审核", .description = L"一个工作日内完成" },
};

void demoStepsFlow() {
    auto active = UseState(0);
    const int at = active.get();
    const int last = static_cast<int>(kCheckoutSteps.size()) - 1;

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Steps({ .items = &kCheckoutSteps,
                .active = at,
                .onChange = [active](int index) { active.set(index); } });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"上一步",
                     .disabled = at <= 0,
                     .onClick = [active] { active.set(std::max(0, active.peek() - 1)); } });
            Button({ .label = L"下一步",
                     .type = ButtonType::Primary,
                     .disabled = at >= last,
                     .onClick = [active, last] { active.set(std::min(last, active.peek() + 1)); } });
            StyledText(L"第 " + std::to_wstring(at + 1) + L" / " + std::to_wstring(last + 1) + L" 步",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

// 显式 status 优先于按 active 推导：灰度步骤固定 Process、末步固定 Error
static const std::vector<StepItem> kDeploySteps = {
    { .title = L"提交变更", .description = L"生成发布单" },
    { .title = L"构建镜像", .description = L"单元测试 + 制品" },
    { .title = L"灰度验证", .description = L"3 台节点 · 进行中", .status = StepStatus::Process },
    { .title = L"全量发布", .description = L"队列等待，上一轮失败", .iconName = L"warning",
      .status = StepStatus::Error },
};

void demoStepsModes() {
    auto vertical = UseState(false);
    auto simple = UseState(false);
    const bool stacked = vertical.get();
    const bool compact = simple.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center), [&] {
            Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                Switch({ .checked = stacked, .onChange = [vertical](bool on) { vertical.set(on); } });
                StyledText(L"竖排", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            });
            Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                Switch({ .checked = compact, .onChange = [simple](bool on) { simple.set(on); } });
                StyledText(L"简洁模式", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            });
        });
        Steps({ .items = &kDeploySteps,
                .active = 2,
                .direction = stacked ? Orientation::Vertical : Orientation::Horizontal,
                .simple = compact });
    });
}

const Example kStepsExamples[] = {
    { "上一步 / 下一步",
      "点击任意步骤或按钮改变当前步骤；active 之前的步骤按 finishStatus 显示为完成。",
      demoStepsFlow,
      R"cpp(static const std::vector<StepItem> kSteps = {
    { .title = L"填写账号", .description = L"邮箱与登录密码" },
    { .title = L"验证身份" },
    { .title = L"提交审核" },
};
auto active = UseState(0);
Steps({ .items = &kSteps, .active = active.get(),
        .onChange = [active](int index) { active.set(index); } });
Button({ .label = L"下一步", .disabled = active.get() + 1 >= 3,
         .onClick = [active] { active.set(active.peek() + 1); } });
)cpp" },
    { "竖排、简洁与固定状态",
      "direction 换轴向、simple 压成一行；某一步显式给 status 后不再随 active 变化。",
      demoStepsModes,
      R"cpp(static const std::vector<StepItem> kSteps = {
    { .title = L"提交变更" },
    { .title = L"灰度验证", .status = StepStatus::Process },
    { .title = L"全量发布", .iconName = L"warning", .status = StepStatus::Error },
};
Steps({ .items = &kSteps, .active = 1,
        .direction = Orientation::Vertical, .simple = false });
)cpp" },
};

const ApiRow kStepsProps[] = {
    { "items", "const std::vector<StepItem>*", "nullptr", "步骤数据，按顺序铺开" },
    { "active", "int", "0", "当前步骤下标，决定 process / finish / wait 的分布" },
    { "processStatus", "StepStatus", "Process", "active 那一步显示的状态" },
    { "finishStatus", "StepStatus", "Finish", "active 之前步骤显示的状态" },
    { "direction", "Orientation", "Horizontal", "Horizontal 横排 / Vertical 竖排；simple 时忽略" },
    { "simple", "bool", "false", "一行模式：只留圆点与标题，步骤间用 chevron 箭头分隔" },
    { "alignCenter", "bool", "false", "水平模式下图标与文案居中" },
    { "items[].title", "wstring", "", "步骤标题" },
    { "items[].description", "wstring", "", "步骤描述，simple 模式不显示" },
    { "items[].iconName", "wstring", "", "非空时替代序号或状态图标" },
    { "items[].status", "optional<StepStatus>", "nullopt", "显式状态，优先级高于 active 推导" },
};

const ApiRow kStepsEvents[] = {
    { "onChange", "void(int)", "", "非空时步骤可点，点击回报序号（键盘 Enter / Space 同样触发）" },
};

const char* const kStepsTokens[] = { "color.primary", "color.text.primary", "color.text.secondary",
                                     "color.text.onPrimary", "color.bg.hover", "color.border.base",
                                     "icon.sm", "space.xs", "space.sm", "space.md", "border.width",
                                     "font.base", "font.size.sm", "font.weight.medium" };

// ---------------- 折叠面板 ----------------

static const std::vector<std::wstring> kNetworkOpen = { L"network" };

void demoCollapseBasic() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        StyledText(L"非受控：defaultValues 只决定首帧展开项，之后由组件自持",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Collapse({ .defaultValues = &kNetworkOpen }, Mod(), [&] {
            CollapseItem({ .value = L"network", .title = L"网络与连接" }, Mod(), [&] {
                Text(L"优先使用有线网络；无线接入需通过 802.1X 认证，认证失败时回退到访客网络。");
            });
            CollapseItem({ .value = L"startup", .title = L"开机与启动项" }, Mod(), [&] {
                Text(L"默认只启动签名通过的扩展；安全模式下自定义启动项不加载。");
            });
            CollapseItem({ .value = L"advanced", .title = L"高级选项（需管理员权限）", .disabled = true },
                         Mod(), [&] {
                             Text(L"该面板对只读账号禁用，点击不会展开。");
                         });
        });
    });
}

void demoCollapseAccordion() {
    auto open = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"billing" });
    const std::vector<std::wstring>& values = open.get();
    const std::wstring current = values.empty() ? std::wstring(L"全部收起") : values.front();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        StyledText(L"受控手风琴：同时只开一项 · 当前展开「" + current + L"」",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Collapse({ .values = &values,
                   .accordion = true,
                   .beforeCollapse = [](std::wstring_view value) { return value != L"audit"; },
                   .onChange = [open](std::vector<std::wstring> next) { open.set(std::move(next)); } },
                 Mod(), [&] {
                     CollapseItem({ .value = L"billing", .title = L"账单与发票" }, Mod(), [&] {
                         Text(L"电子发票在付款后 2 小时内开到注册邮箱，可在控制台改开票信息。");
                     });
                     CollapseItem({ .value = L"team", .title = L"团队成员" }, Mod(), [&] {
                         Text(L"成员上限随套餐变化；移除成员不会删除其历史操作记录。");
                     });
                     CollapseItem({ .value = L"audit", .title = L"审计日志（需提工单开通）" }, Mod(), [&] {
                         Text(L"这一项被 beforeCollapse 拦截，永远打不开。");
                     });
                 });
    });
}

const Example kCollapseExamples[] = {
    { "基础折叠",
      "一个展开、一个收起、一个禁用；展开高度按内容量出后做 motion.base 动画。",
      demoCollapseBasic,
      R"cpp(static const std::vector<std::wstring> kDefaultOpen = { L"network" };
Collapse({ .defaultValues = &kDefaultOpen }, Mod(), [&] {
    CollapseItem({ .value = L"network", .title = L"网络与连接" }, Mod(), [&] {
        Text(L"面板内容");
    });
    CollapseItem({ .value = L"advanced", .title = L"高级选项", .disabled = true }, Mod(), [&] {
        Text(L"禁用项不会展开");
    });
});
)cpp" },
    { "受控手风琴与拦截",
      "values 非空即受控，onChange 回写集合；beforeCollapse 返回 false 取消本次切换。",
      demoCollapseAccordion,
      R"cpp(auto open = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"billing" });
const std::vector<std::wstring>& values = open.get();
Collapse({ .values = &values,
           .accordion = true,
           .beforeCollapse = [](std::wstring_view value) { return value != L"audit"; },
           .onChange = [open](std::vector<std::wstring> next) { open.set(std::move(next)); } },
         Mod(), [&] {
             CollapseItem({ .value = L"billing", .title = L"账单与发票" }, Mod(), [&] {
                 Text(L"面板内容");
             });
         });
)cpp" },
};

const ApiRow kCollapseProps[] = {
    { "values", "const std::vector<std::wstring>*", "nullptr", "受控展开集合；指针非空即受控，组件不再自持状态" },
    { "accordion", "bool", "false", "手风琴：同时只展开一项" },
    { "defaultValues", "const std::vector<std::wstring>*", "nullptr", "非受控模式的初始展开项" },
    { "item.value", "wstring_view", "", "面板唯一标识，受控集合里存的就是它" },
    { "item.title", "wstring_view", "", "标题行文案" },
    { "item.disabled", "bool", "false", "禁用：不可点、不进入焦点链、箭头置灰" },
    { "item.iconName", "wstring_view", "", "展开箭头图标，空则用 chevron-right" },
};

const ApiRow kCollapseEvents[] = {
    { "onChange", "void(std::vector<std::wstring>)", "", "展开集合变化后回报新集合（受控时必须回写 values）" },
    { "beforeCollapse", "bool(std::wstring_view)", "", "切换前调用，返回 false 取消本次展开/收起" },
};

const ApiRow kCollapseSlots[] = {
    { "content", "Slot", "", "CollapseItem 的面板内容，展开时按测得高度动画展开" },
};

const char* const kCollapseTokens[] = { "color.border.light", "color.text.primary", "color.text.secondary",
                                        "color.text.disabled", "color.bg.hover", "radius.sm", "space.sm",
                                        "space.md", "space.lg", "motion.base", "font.base",
                                        "font.weight.medium", "border.width" };

// ---------------- 描述列表 ----------------

static const std::vector<DescriptionItem> kOrderItems = {
    { .label = L"订单号", .value = L"SO-2026-1147" },
    { .label = L"下单时间", .value = L"2026-11-22 20:41" },
    { .label = L"支付方式", .value = L"对公转账" },
    { .label = L"客户", .value = L"杭州云杉科技有限公司" },
    { .label = L"收货地址", .value = L"浙江省杭州市西湖区文三路 100 号 3 号楼", .span = 2 },
    { .label = L"备注", .value = L"工作日 9:00 - 18:00 送达", .span = 3 },
};

void demoDescriptionsBasic() {
    auto column = UseState(3);
    const int cols = column.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            StyledText(L"每行列数", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            for (int c = 2; c <= 4; ++c) {
                const std::wstring label = std::to_wstring(c) + L" 列";
                Button({ .label = label,
                         .type = c == cols ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [column, c] { column.set(c); } });
            }
        });
        Descriptions({ .items = &kOrderItems, .column = cols });
    });
}

static const std::vector<DescriptionItem> kNodeItems = {
    { .label = L"节点", .value = L"edge-gateway-03" },
    { .label = L"状态", .value = L"运行中" },
    { .label = L"区域", .value = L"华东 1（杭州）" },
    { .label = L"负责人", .value = L"王珂" },
    { .label = L"发布说明", .value = L"灰度 10% 流量，观察 30 分钟后全量", .span = 4 },
};

void demoDescriptionsBorder() {
    auto border = UseState(true);
    const bool framed = border.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Switch({ .checked = framed, .onChange = [border](bool on) { border.set(on); } });
            StyledText(L"border 模式：单元格线与标签底色一起出现",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        Descriptions({ .items = &kNodeItems,
                       .column = 4,
                       .border = framed,
                       .title = L"节点详情",
                       .extra = [] {
                           Button({ .label = L"导出", .size = ControlSize::Sm, .iconName = L"download" });
                       },
                       .labelWidth = 80.f,
                       .render = [](size_t index) {
                           if (index == 1) {
                               Tag({ .text = L"运行中", .type = 1 });
                               return;
                           }
                           Text(TextProps{ kNodeItems[index].value, Tk::kFontBase, Tk::kColorTextRegular,
                                           0, false, true },
                                Modifier{});
                       } });
    });
}

const Example kDescriptionsExamples[] = {
    { "基础用法与列数",
      "行优先铺格，span 跨列；列数变化时自动重排行，labelWidth 按最宽标签推导。",
      demoDescriptionsBasic,
      R"cpp(static const std::vector<DescriptionItem> kItems = {
    { .label = L"订单号", .value = L"SO-2026-1147" },
    { .label = L"客户", .value = L"杭州云杉科技有限公司" },
    { .label = L"收货地址", .value = L"文三路 100 号", .span = 2 },
};
Descriptions({ .items = &kItems, .column = 3 });
)cpp" },
    { "边框、标题与自定义内容",
      "border 打开单元格线；title / extra 组成标题行，render 接管指定项的内容。",
      demoDescriptionsBorder,
      R"cpp(Descriptions({ .items = &kItems,
               .column = 4,
               .border = true,
               .title = L"节点详情",
               .extra = [] { Button({ .label = L"导出", .size = ControlSize::Sm }); },
               .labelWidth = 80.f,
               .render = [](size_t index) {
                   if (index == 1) { Tag({ .text = L"运行中", .type = 1 }); return; }
                   Text(kItems[index].value);
               } });
)cpp" },
};

const ApiRow kDescriptionsProps[] = {
    { "items", "const std::vector<DescriptionItem>*", "nullptr", "单元格数据，按行优先顺序铺开" },
    { "column", "int", "3", "每行几列（列 = 标签 + 值一组）" },
    { "border", "bool", "false", "画单元格连线与标签底色" },
    { "direction", "Orientation", "Horizontal", "Horizontal 标签在值左侧 / Vertical 标签在值上方" },
    { "title", "wstring_view", "", "标题行文案，与 extra 一起组成表头" },
    { "labelWidth", "float", "-1", "标签列宽；<0 按最宽标签推导" },
    { "items[].label", "wstring", "", "标签文案" },
    { "items[].value", "wstring", "", "值文案；该项走 render 时被内容槽替代" },
    { "items[].span", "int", "1", "横向占几列，越界按剩余列数收敛" },
    { "items[].rowspan", "int", "1", "纵向占几行，仅在后续行留空位（不跨行合并）" },
    { "items[].labelWidth", "float", "-1", "单项标签宽；<0 取 Props::labelWidth" },
    { "items[].align", "DescriptionsAlign", "Left", "值列对齐：Left / Center / Right" },
};

const ApiRow kDescriptionsEvents[] = {
    { "render", "void(size_t)", "", "非空时该项内容交给调用方绘制，参数是 items 下标" },
};

const ApiRow kDescriptionsSlots[] = {
    { "extra", "Slot", "", "标题行右侧操作区，title 为空时也会渲染表头" },
};

const char* const kDescriptionsTokens[] = { "color.bg.card", "color.border.light", "color.text.secondary",
                                            "color.text.regular", "color.text.primary", "space.sm",
                                            "space.xs", "border.width", "font.base", "font.weight.semibold" };

// ---------------- 统计数值 ----------------

void demoStatisticValues() {
    auto round = UseState(0);
    const int step = round.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXl)).alignItems(Align::End).wrapItems(true), [&] {
            Statistic({ .value = 2841.0 + step * 37.0, .title = L"活跃会话" });
            Statistic({ .value = 1284567.891 + step * 3500.5, .precision = 2, .prefix = L"¥",
                        .title = L"本月营收" });
            Statistic({ .value = 12.6 + step * 0.4, .precision = 1, .suffix = L"%", .title = L"同比增长" });
            Statistic({ .value = 86.0 + step * 2.0, .suffix = L" ms", .title = L"平均延迟" });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"刷新数据",
                     .onClick = [round] { round.set(round.peek() + 1); },
                     .iconName = L"refresh" });
            StyledText(L"第 " + std::to_wstring(step + 1) + L" 次采样 · 千分位、小数位与前后缀都取 Props",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

void demoStatisticCountdown() {
    auto deadline = UseState(animationNowMs() + 65000.0);
    auto done = UseState(false);
    const double target = deadline.get();
    const bool finished = done.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Countdown({ .deadline = target, .format = L"{m} 分 {s} 秒", .onFinish = [done] { done.set(true); } });
        StyledText(finished ? L"本轮报名已截止" : L"距离本轮报名截止（每秒重绘，按目标时刻现算）",
                   makeFont(Tk::kFontSizeXs),
                   finished ? Tk::kColorDanger : Tk::kColorTextSecondary);
        Button({ .label = L"重新计时",
                 .size = ControlSize::Sm,
                 .onClick = [deadline, done] {
                     deadline.set(animationNowMs() + 65000.0);
                     done.set(false);
                 } });
    });
}

const Example kStatisticExamples[] = {
    { "指标与格式",
      "precision、千分位与前后缀组合出读得出的数字；小字号标题与 xl 数值都取 token。",
      demoStatisticValues,
      R"cpp(Statistic({ .value = 2841.0, .title = L"活跃会话" });
Statistic({ .value = 1284567.891, .precision = 2, .prefix = L"¥", .title = L"本月营收" });
Statistic({ .value = 12.6, .precision = 1, .suffix = L"%", .title = L"同比增长" });
)cpp" },
    { "倒计时",
      "deadline 是目标时刻（基准同 animationNowMs），归零触发一次 onFinish；format 只认 {d}{h}{m}{s}。",
      demoStatisticCountdown,
      R"cpp(auto deadline = UseState(animationNowMs() + 65000.0);
Countdown({ .deadline = deadline.get(),
            .format = L"{m} 分 {s} 秒",
            .onFinish = [] { /* 归零一次 */ } });
Button({ .label = L"重新计时", .size = ControlSize::Sm,
         .onClick = [deadline] { deadline.set(animationNowMs() + 65000.0); } });
)cpp" },
};

const ApiRow kStatisticProps[] = {
    { "value", "double", "0", "指标数值" },
    { "precision", "int", "0", "小数位数，钳在 0..10" },
    { "decimalSeparator", "wstring_view", "L\".\"", "小数点字符" },
    { "groupSeparator", "wstring_view", "L\",\"", "千分位分隔符，空串表示不分组" },
    { "prefix", "wstring_view", "", "数值前缀（货币符号等），比数值小一号" },
    { "suffix", "wstring_view", "", "数值后缀（单位等），与数值底部对齐" },
    { "title", "wstring_view", "", "指标名，画在数值上方，取 font.size.xs" },
    { "Countdown.deadline", "double", "0", "目标时刻，基准同 animationNowMs()" },
    { "Countdown.deadlineInSeconds", "bool", "false", "deadline 以秒为单位，便于直接传 time() 结果" },
    { "Countdown.format", "wstring_view", "", "文案模板：{d} 天 {h} 时 {m} 分 {s} 秒；空则按是否跨天自动选" },
};

const ApiRow kStatisticEvents[] = {
    { "formatter", "std::wstring(double)", "", "非空时整体替代默认数值格式" },
    { "Countdown.onFinish", "void()", "", "倒计时归零时触发一次（重置 deadline 后可再次触发）" },
};

const char* const kStatisticTokens[] = { "color.text.primary", "color.text.secondary", "font.base",
                                         "font.size.xl", "font.size.sm", "font.size.xs",
                                         "font.weight.semibold", "space.xs" };

// ---------------- 时间线 ----------------

static const std::vector<TimelineItem> kRolloutLog = {
    { .timestamp = L"09:12", .content = L"edg-1148 通过 312 项单元测试", .type = 2 },
    { .timestamp = L"10:05", .content = L"镜像推送至 registry.internal/edge", .type = 1 },
    { .timestamp = L"10:40", .content = L"灰度节点扩到 3 台，P99 延迟抬升 8%", .type = 3 },
    { .timestamp = L"11:02", .content = L"回滚至 edg-1147，告警解除", .type = 4, .iconName = L"rotate-ccw" },
};

void demoTimelineLog() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        StyledText(L"最近一次发布：edg-1148（已回滚）", makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextSecondary);
        Timeline({ .items = &kRolloutLog });
    });
}

static const std::vector<TimelineItem> kApprovalLog = {
    { .timestamp = L"11-20 14:02", .content = L"李楠 提交发布申请", .type = 1 },
    { .timestamp = L"11-20 15:20", .content = L"周航 一级审批通过", .type = 2 },
    { .timestamp = L"11-21 09:00", .content = L"等待运维值班审批", .hollow = true },
    { .timestamp = L"11-21 10:30", .content = L"计划窗口：11-22 22:00 - 23:00", .iconName = L"clock" },
};

void demoApprovalTimeline() {
    auto newestFirst = UseState(true);
    const bool reversed = newestFirst.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Switch({ .checked = reversed, .onChange = [newestFirst](bool on) { newestFirst.set(on); } });
            StyledText(L"reverse：最新一条排在最上面", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        Timeline({ .items = &kApprovalLog, .reverse = reversed });
    });
}

const Example kTimelineExamples[] = {
    { "发布流水",
      "timestamp 在上、content 在下；type 选语义节点色，iconName 覆盖节点图标。",
      demoTimelineLog,
      R"cpp(static const std::vector<TimelineItem> kItems = {
    { .timestamp = L"09:12", .content = L"通过单元测试", .type = 2 },
    { .timestamp = L"10:40", .content = L"延迟抬升 8%", .type = 3 },
    { .timestamp = L"11:02", .content = L"回滚完成", .type = 4, .iconName = L"rotate-ccw" },
};
Timeline({ .items = &kItems });
)cpp" },
    { "反向与空心节点",
      "reverse = true 后最新一条在最上；hollow 画空心节点，适合「等待处理」这类未完成状态。",
      demoApprovalTimeline,
      R"cpp(static const std::vector<TimelineItem> kItems = {
    { .timestamp = L"11-20 14:02", .content = L"提交发布申请", .type = 1 },
    { .timestamp = L"11-21 09:00", .content = L"等待运维审批", .hollow = true },
};
auto newestFirst = UseState(true);
Timeline({ .items = &kItems, .reverse = newestFirst.get() });
Switch({ .checked = newestFirst.get(),
         .onChange = [newestFirst](bool on) { newestFirst.set(on); } });
)cpp" },
};

const ApiRow kTimelineProps[] = {
    { "items", "const std::vector<TimelineItem>*", "nullptr", "条目数据，按顺序沿轴线铺开" },
    { "reverse", "bool", "false", "反向展示：最新一条排在最上面" },
    { "items[].timestamp", "wstring", "", "时间戳，画在内容上方，取 font.size.xs" },
    { "items[].content", "wstring", "", "正文" },
    { "items[].type", "int", "0", "节点语义色：0 默认 / 1 primary / 2 success / 3 warning / 4 danger" },
    { "items[].color", "Color", "透明", "alpha > 0 时直接覆盖 type 推出的节点色" },
    { "items[].iconName", "wstring", "", "非空时在节点里画图标" },
    { "items[].hollow", "bool", "false", "空心节点（描边 + 卡片底），用于未完成状态" },
    { "items[].placement", "TimelinePlacement", "Left", "内容在轴线右侧（Left）还是左侧（Right）" },
};

const char* const kTimelineTokens[] = { "color.border.light", "color.border.base", "color.primary",
                                        "color.success", "color.warning", "color.danger", "color.bg.card",
                                        "color.text.regular", "color.text.placeholder", "space.xs",
                                        "space.sm", "space.md", "border.width", "focus.ring.width",
                                        "font.base", "font.size.xs" };

// ---------------- 骨架屏 ----------------

void demoSkeletonLoading() {
    auto loading = UseState(true);
    const bool busy = loading.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Switch({ .checked = busy, .onChange = [loading](bool on) { loading.set(on); } });
            StyledText(busy ? L"加载中：按 rows 铺占位条" : L"已加载：渲染内容槽",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        Skeleton({ .rows = 3, .animated = true, .loading = busy }, Mod().fixedWidth(380.f), [&] {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                StyledText(L"边缘网关 v2.4 发布说明", makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                StyledText(L"补齐折叠面板与时间线组件，修复表格固定列在缩放时的漂移问题。",
                           makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular, Mod(), Align::Start, 0);
            });
        });
    });
}

void demoSkeletonTemplate() {
    auto rows = UseState(2);
    const int lines = rows.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            StyledText(L"占位行数", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            Button({ .label = L"减一行", .size = ControlSize::Sm, .disabled = lines <= 1,
                     .onClick = [rows] { rows.set(std::max(1, rows.peek() - 1)); } });
            Button({ .label = L"加一行", .size = ControlSize::Sm, .disabled = lines >= 5,
                     .onClick = [rows] { rows.set(std::min(5, rows.peek() + 1)); } });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start), [&] {
            SkeletonItem({ .variant = SkeletonVariant::Avatar, .animated = true });
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).growWeight(1.f), [&] {
                Skeleton({ .rows = lines, .animated = true, .count = 2 });
            });
        });
    });
}

const Example kSkeletonExamples[] = {
    { "加载开关",
      "loading 为真铺占位条，为假渲染内容槽；animated 的高亮带由帧时钟驱动。",
      demoSkeletonLoading,
      R"cpp(auto loading = UseState(true);
Skeleton({ .rows = 3, .animated = true, .loading = loading.get() }, Mod().fixedWidth(380.f), [&] {
    Text(L"真实内容：loading 为 false 时才渲染");
});
Switch({ .checked = loading.get(), .onChange = [loading](bool on) { loading.set(on); } });
)cpp" },
    { "自定义模板与条目数",
      "variant 换单块形状，count 重复整块模板，rows 控制文本行数。",
      demoSkeletonTemplate,
      R"cpp(Row(Mod().gapSize(12.f).alignItems(Align::Start), [&] {
    SkeletonItem({ .variant = SkeletonVariant::Avatar, .animated = true });
    Column(Mod().gapSize(4.f).growWeight(1.f), [&] {
        Skeleton({ .rows = 2, .count = 2, .animated = true });
    });
});
)cpp" },
};

const ApiRow kSkeletonProps[] = {
    { "rows", "int", "3", "Text 变体的占位行数（末行自动短一截）" },
    { "animated", "bool", "false", "渐变高亮从左扫过，按帧时钟推进" },
    { "loading", "bool", "true", "false 时改渲染内容槽" },
    { "count", "int", "1", "整块模板重复次数" },
    { "variant", "SkeletonVariant", "Text", "Text / Rect / Circle / Avatar，决定默认尺寸与圆角" },
    { "SkeletonItem.variant", "SkeletonVariant", "Text", "单块形状" },
    { "SkeletonItem.width", "float", "-1", "块宽；<0 按变体默认（Text / Rect 撑满，Circle / Avatar 定边长）" },
    { "SkeletonItem.height", "float", "-1", "块高；<0 按变体默认" },
    { "SkeletonItem.animated", "bool", "false", "单块是否带扫光" },
};

const ApiRow kSkeletonSlots[] = {
    { "content", "Slot", "", "loading = false 时渲染的内容" },
};

const char* const kSkeletonTokens[] = { "color.bg.hover", "radius.sm", "radius.lg", "space.sm" };

// ---------------- 头像 ----------------

void demoAvatarKinds() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        StyledText(L"三层兜底：图片 → 图标 → 文字（文字底色按内容取语义色，同一名字不变色）",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
            Avatar({ .src = L"images/theme-light.png", .size = 40.f });
            Avatar({ .text = L"王", .size = 40.f });
            Avatar({ .iconName = L"user", .size = 40.f });
            Avatar({ .text = L"云", .size = 24.f });
            Avatar({ .text = L"K", .size = 32.f, .shape = AvatarShape::Square });
            Avatar({ .iconName = L"user", .size = 48.f, .shape = AvatarShape::Square });
        });
    });
}

static const std::vector<AvatarItem> kTeamMembers = {
    { .src = L"images/theme-light.png" },
    { .text = L"王" },
    { .text = L"周" },
    { .text = L"李" },
    { .text = L"陈" },
    { .iconName = L"user" },
};

void demoAvatarGroup() {
    auto max = UseState(3);
    auto square = UseState(false);
    auto opened = UseState(0);
    const int shown = max.get();
    const bool boxy = square.get();
    const int openedCount = opened.get();

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
            AvatarGroup({ .items = &kTeamMembers,
                          .max = shown,
                          .size = 36.f,
                          .shape = boxy ? AvatarShape::Square : AvatarShape::Circle,
                          .overlap = 0.35f,
                          .onOverflow = [opened] { opened.set(opened.peek() + 1); } });
            StyledText(openedCount > 0 ? L"点开 +N " + std::to_wstring(openedCount) + L" 次"
                                       : L"点 +N 查看全部成员",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = shown == 0 ? L"折叠为 3 人" : L"显示全部",
                     .size = ControlSize::Sm,
                     .onClick = [max] { max.set(max.peek() == 0 ? 3 : 0); } });
            Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                Switch({ .checked = boxy, .onChange = [square](bool on) { square.set(on); } });
                StyledText(L"方块头像", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            });
        });
    });
}

const Example kAvatarExamples[] = {
    { "尺寸、形状与兜底",
      "图片缺失时退回图标或文字；size 决定直径与字号，shape 在正圆与圆角方块之间切换。",
      demoAvatarKinds,
      R"cpp(Avatar({ .src = L"images/theme-light.png", .size = 40.f });
Avatar({ .text = L"王", .size = 40.f });
Avatar({ .iconName = L"user", .size = 40.f });
Avatar({ .text = L"K", .size = 32.f, .shape = AvatarShape::Square });
)cpp" },
    { "成员堆叠",
      "AvatarGroup 按 overlap 叠放并描一圈卡片底描边；超出 max 时折叠成 +N，点击触发 onOverflow。",
      demoAvatarGroup,
      R"cpp(static const std::vector<AvatarItem> kMembers = {
    { .src = L"images/theme-light.png" }, { .text = L"王" }, { .text = L"周" }, { .text = L"李" },
};
AvatarGroup({ .items = &kMembers, .max = 3, .size = 36.f, .overlap = 0.35f,
              .onOverflow = [] { /* 展开全部 */ } });
)cpp" },
};

const ApiRow kAvatarProps[] = {
    { "src", "wstring_view", "", "本地图片路径，失败时按 iconName / text 兜底" },
    { "handle", "ImageHandle", "{}", "内存位图，优先于 src" },
    { "iconName", "wstring_view", "", "兜底图标，空且无文字时用内置 user" },
    { "text", "wstring_view", "", "兜底文字（姓名首字），底色按内容取语义色" },
    { "size", "float", "32", "边长：正方形头像的宽高，字号按 0.4×size 计算" },
    { "shape", "AvatarShape", "Circle", "Circle 正圆 / Square 圆角方块" },
    { "fit", "ImageFit", "Cover", "图片适配；正圆头像按内接正方形裁剪" },
    { "ring", "Color", "透明", "alpha > 0 时描一圈边，AvatarGroup 用它隔开重叠头像" },
    { "AvatarGroup.items", "const std::vector<AvatarItem>*", "nullptr", "成员列表" },
    { "AvatarGroup.max", "int", "0", "最多显示几个；0 表示全部，超出折叠成 +N" },
    { "AvatarGroup.size", "float", "32", "成员头像边长" },
    { "AvatarGroup.shape", "AvatarShape", "Circle", "成员头像形状，+N 同样跟随" },
    { "AvatarGroup.overlap", "float", "0.3", "相邻头像重叠比例（相对 size），钳在 0..0.9" },
};

const ApiRow kAvatarEvents[] = {
    { "onError", "void()", "", "图片加载失败时触发一次（src 变化后重新计次）" },
    { "AvatarGroup.onOverflow", "void()", "", "点击 +N 折叠头像时触发" },
};

const char* const kAvatarTokens[] = { "color.bg.hover", "color.text.secondary", "color.primary",
                                      "color.success", "color.warning", "color.danger", "color.info",
                                      "color.bg.card", "radius.md", "border.width", "font.base",
                                      "font.weight.medium" };

// ---------------- 登记 ----------------

}  // namespace

void RegisterAdditionsDisplay(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "steps", .group = "导航", .title = "步骤条",
        .desc = "向导式流程的分步进度，可点、可跳转，支持横排、竖排与简洁模式。",
        .intro = "Steps 按 items 顺序铺步骤，当前步由 active 指定；每步状态默认按 active 推导，"
                 "items[].status 非空时优先。onChange 非空即整步可点（含 Enter / Space），"
                 "点击回报下标，由调用方决定是否真的跳转。",
        .points = "状态推导：active 之前看 finishStatus，active 看 processStatus，之后是 Wait\n"
                  "固定状态：items[].status 用于灰度中、失败重试这类不随 active 变化的步骤\n"
                  "轴向选择：竖排会换成分栏布局，simple 压成一行并用箭头分隔\n"
                  "文案克制：描述用一句话讲清这一步要做什么",
        .examples = kStepsExamples, .exampleCount = std::size(kStepsExamples),
        .props = kStepsProps, .propCount = std::size(kStepsProps),
        .events = kStepsEvents, .eventCount = std::size(kStepsEvents),
        .tokens = kStepsTokens, .tokenCount = std::size(kStepsTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "collapse", .group = "数据", .title = "折叠面板",
        .desc = "按面板分组收纳内容，支持受控展开集合、手风琴与切换前拦截。",
        .intro = "values 指针非空即受控：组件只报告变更集合，展开状态由调用方回写；"
                 "非受控时用 defaultValues 给首帧展开项，之后内部自持。"
                 "展开高度取内容节点的实测高度，配上 motion.base 的动画。",
        .points = "受控成对：values 与 onChange 必须成对使用，回调里回写同一份集合\n"
                  "手风琴：accordion 只保留一项，点开新项会关掉旧项\n"
                  "切换拦截：beforeCollapse 返回 false 可挡住本次开合（权限、未保存提示）\n"
                  "禁用项：disabled 后标题置灰、箭头灰、不进入焦点链",
        .examples = kCollapseExamples, .exampleCount = std::size(kCollapseExamples),
        .props = kCollapseProps, .propCount = std::size(kCollapseProps),
        .events = kCollapseEvents, .eventCount = std::size(kCollapseEvents),
        .slots = kCollapseSlots, .slotCount = std::size(kCollapseSlots),
        .tokens = kCollapseTokens, .tokenCount = std::size(kCollapseTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "descriptions", .group = "数据", .title = "描述列表",
        .desc = "详情页的标签 + 值栅格，支持跨列、边框模式、标题操作区与自定义内容。",
        .intro = "Descriptions 按行优先铺格：每行 column 列，每列的标签宽统一按最宽标签或 labelWidth 定，"
                 "值列吃满剩余宽度。rowspan 只做纵向占位（内容留在起始行，后续行留空位），"
                 "因为布局系统没有跨行单元格。",
        .points = "列数优先：column 是每行组数，span 相加超过 column 会自动换行\n"
                  "标签定宽：labelWidth < 0 时按最宽标签推导，保证标签不换行\n"
                  "边框模式：border 用卡片底与 1px 缝隙拼出单元格线\n"
                  "自定义项：render 接管指定下标的内容，适合塞 Tag、链接或进度条",
        .examples = kDescriptionsExamples, .exampleCount = std::size(kDescriptionsExamples),
        .props = kDescriptionsProps, .propCount = std::size(kDescriptionsProps),
        .events = kDescriptionsEvents, .eventCount = std::size(kDescriptionsEvents),
        .slots = kDescriptionsSlots, .slotCount = std::size(kDescriptionsSlots),
        .tokens = kDescriptionsTokens, .tokenCount = std::size(kDescriptionsTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "statistic", .group = "数据", .title = "统计数值",
        .desc = "仪表盘指标与倒计时：千分位、定点小数、前后缀与自定义格式化。",
        .intro = "Statistic 把数值格式化成一行大号数字，标题在上、前后缀小一号并对齐数字底部；"
                 "Countdown 复用同一条格式化路径，按目标时刻每秒现算，不做累加，所以长时间运行也不会漂移。",
        .points = "格式来源：precision 控小数位，groupSeparator 空串即关闭千分位\n"
                  "整体接管：formatter 非空时完全替代默认格式化（单位换算、货币缩写）\n"
                  "倒计时基准：deadline 与 animationNowMs() 同基准；拿到秒级时间戳时开 deadlineInSeconds\n"
                  "归零回调：onFinish 只在归零瞬间触发一次，重置 deadline 后可再次触发",
        .examples = kStatisticExamples, .exampleCount = std::size(kStatisticExamples),
        .props = kStatisticProps, .propCount = std::size(kStatisticProps),
        .events = kStatisticEvents, .eventCount = std::size(kStatisticEvents),
        .tokens = kStatisticTokens, .tokenCount = std::size(kStatisticTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "timeline", .group = "数据", .title = "时间线",
        .desc = "日志与审批流的竖向排布，节点可换语义色、图标或空心样式。",
        .intro = "Timeline 自绘轴线与节点：首项轴线从节点中心起、末项到节点中心止，条目之间不断开。"
                 "内容默认在轴线右侧，placement 为 Right 时换到左侧；reverse 只是反向遍历，不改数据本身。",
        .points = "语义着色：type 取 0-4 五档语义色，color 有 alpha 时直接覆盖\n"
                  "未完成态：hollow 画空心节点，配合 iconName 表达等待、计划中\n"
                  "方向反转：reverse 用于「最新在上」的日志，不必倒序维护数据\n"
                  "时间戳：取 font.size.xs 与占位色，避免和正文抢注意力",
        .examples = kTimelineExamples, .exampleCount = std::size(kTimelineExamples),
        .props = kTimelineProps, .propCount = std::size(kTimelineProps),
        .tokens = kTimelineTokens, .tokenCount = std::size(kTimelineTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "skeleton", .group = "反馈", .title = "骨架屏",
        .desc = "加载期间的占位块，支持扫光动画、条目重复与自定义组合模板。",
        .intro = "Skeleton 是「加载中 / 已加载」的二选一：loading 为真铺占位，为假渲染内容槽。"
                 "需要头像 + 多行文字这类版式时，用 SkeletonItem 自己拼，比给 Skeleton 加参数更直接。",
        .points = "切换成本：loading 与内容槽成对给出，避免内容区高度跳动\n"
                  "扫光动画：animated 由帧时钟驱动，只在可见时推进\n"
                  "形状选择：Circle / Avatar 取固定边长，Text / Rect 撑满容器\n"
                  "条目重复：count 重复整块模板，适合列表首屏占位",
        .examples = kSkeletonExamples, .exampleCount = std::size(kSkeletonExamples),
        .props = kSkeletonProps, .propCount = std::size(kSkeletonProps),
        .slots = kSkeletonSlots, .slotCount = std::size(kSkeletonSlots),
        .tokens = kSkeletonTokens, .tokenCount = std::size(kSkeletonTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "avatar", .group = "数据", .title = "头像",
        .desc = "用户头像与成员堆叠：图片、图标、文字三层兜底，超员折叠成 +N。",
        .intro = "头像优先用内存位图 handle，其次 src 指向的本地图片，都不可用时回退图标或文字。"
                 "文字头像的底色按内容哈希取语义色，同一个名字换帧不变色；"
                 "画布只有轴对齐裁剪，所以圆形头像的图片画在内接正方形里。",
        .points = "兜底顺序：handle → src → iconName → text，至少给一项\n"
                  "尺寸口径：size 既是边长也是字号基准（0.4×size，钳在 10..22）\n"
                  "堆叠规则：AvatarGroup 按 overlap 负外边距叠放，并描一圈卡片底描边隔开\n"
                  "超员折叠：max = 0 显示全部，> 0 时超出部分折成 +N 并可点击",
        .examples = kAvatarExamples, .exampleCount = std::size(kAvatarExamples),
        .props = kAvatarProps, .propCount = std::size(kAvatarProps),
        .events = kAvatarEvents, .eventCount = std::size(kAvatarEvents),
        .tokens = kAvatarTokens, .tokenCount = std::size(kAvatarTokens), .status = "新增" });
}

}  // namespace showcase
