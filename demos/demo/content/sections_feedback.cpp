// 组件规范 · 反馈组：对话框 / 消息提示 / 文字提示 / 气泡卡片 / 警告提示 / 抽屉 / 加载遮罩 / 消息框。
#include "content/catalog.h"
#include "content/demo_support.h"

namespace showcase {
namespace {

// 通用 12 向定位展示块：上 3 / 左 3 + 右 3 / 下 3（对标 Element Plus 官方 12 向九宫格）
void placementMatrix12(const std::function<void(Placement, const wchar_t*)>& emitCell) {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            emitCell(Placement::AboveStart, L"上左");
            emitCell(Placement::AboveCenter, L"上方");
            emitCell(Placement::AboveEnd, L"上右");
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXl)).alignItems(Align::Center), [&] {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                emitCell(Placement::LeftStart, L"左上");
                emitCell(Placement::LeftCenter, L"左侧");
                emitCell(Placement::LeftEnd, L"左下");
            });
            Box(Mod().fixedWidth(72.f));
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                emitCell(Placement::RightStart, L"右上");
                emitCell(Placement::RightCenter, L"右侧");
                emitCell(Placement::RightEnd, L"右下");
            });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            emitCell(Placement::BelowStart, L"下左");
            emitCell(Placement::BelowCenter, L"下方");
            emitCell(Placement::BelowEnd, L"下右");
        });
    });
}

// ============================================================================
// 1. Dialog 对话框（9 个示例，对标 Element Plus 官方全量场景）
// ============================================================================

// 模态确认：遮罩铺满窗口，Esc 与右上角关闭图标都落到 onClose
void demoDialogModal() {
    auto open = UseState(false);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Button({ .label = L"删除边缘节点", .type = ButtonType::Danger, .onClick = [open] { open.set(true); } });
        Text(TextProps{ .content = open.get() ? L"遮罩已铺满窗口，按 Esc 关闭" : L"点击后在窗口中央弹出",
                        .color = Tk::kColorTextSecondary });
    });
    Dialog({ .title = L"确认删除", .width = 380.f, .modal = true, .closeOnEsc = true,
             .onClose = [open] { open.set(false); } },
           [&] {
               Text(L"节点删除后不可恢复，正在运行的实例会立即下线。");
           },
           open.get(),
           [open] {
               Button({ .label = L"取消", .onClick = [open] { open.set(false); } });
               Button({ .label = L"删除", .type = ButtonType::Danger,
                        .onClick = [open] { open.set(false); } });
           });
}

// 自定义内容与自定义头部：内嵌表单 + header 整块替代标题栏
void demoDialogCustom() {
    auto formOpen = UseState(false);
    auto headerOpen = UseState(false);
    auto nodeName = UseState<std::wstring>(L"edge-shanghai-04");
    auto region = UseState<std::wstring>(L"华东一区");

    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"打开表单弹窗", .type = ButtonType::Primary,
                 .onClick = [formOpen] { formOpen.set(true); } });
        Button({ .label = L"自定义 Header 弹窗", .onClick = [headerOpen] { headerOpen.set(true); } });
    });

    Dialog({ .title = L"新建边缘节点", .width = 440.f,
             .onClose = [formOpen] { formOpen.set(false); } },
           [&] {
               Form({ .labelWidth = 76.f }, Mod(), [&] {
                   FormItem({ .label = L"节点名称" }, [&] {
                       Input({ .value = nodeName.get(),
                               .onChange = [nodeName](std::wstring v) { nodeName.set(std::move(v)); } });
                   });
                   FormItem({ .label = L"所属区域" }, [&] {
                       Input({ .value = region.get(),
                               .onChange = [region](std::wstring v) { region.set(std::move(v)); } });
                   });
               });
           },
           formOpen.get(),
           [formOpen, nodeName] {
               Button({ .label = L"取消", .onClick = [formOpen] { formOpen.set(false); } });
               Button({ .label = L"提交", .type = ButtonType::Primary, .onClick = [formOpen, nodeName] {
                            formOpen.set(false);
                            toastSuccess(L"已提交节点：" + nodeName.peek());
                        } });
           });

    Dialog({ .width = 420.f,
             .onClose = [headerOpen] { headerOpen.set(false); },
             .header = [headerOpen] {
                 Row(Mod().alignItems(Align::Center).gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                     Icon({ .size = 18.f, .color = Tk::kColorWarning, .name = L"alert-triangle" });
                     StyledText(L"自定义标题区", makeFont(Tk::kFontSizeLg, 600), Tk::kColorTextPrimary,
                                Mod().growWeight(1.f));
                     Tag({ .text = L"高危操作", .type = 3, .size = ControlSize::Sm });
                     Button({ .label = L"关闭", .type = ButtonType::Text, .size = ControlSize::Sm,
                              .onClick = [headerOpen] { headerOpen.set(false); } });
                 });
             } },
           [&] {
               Text(L"header 插槽整块替代默认「标题 + 关闭按钮」，适合在顶部放状态徽章或操作组。");
           },
           headerOpen.get());
}

// 嵌套对话框：外层弹窗内再打开第二层确认弹窗
void demoDialogNested() {
    auto outer = UseState(false);
    auto inner = UseState(false);
    Button({ .label = L"打开外层弹窗", .onClick = [outer] { outer.set(true); } });

    Dialog({ .title = L"外层对话框", .width = 440.f, .onClose = [outer] { outer.set(false); } },
           [&] {
               Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                   Text(L"可在外层弹层内继续叠加第二层确认弹窗，按 Esc 按栈序逐层关闭。");
               });
           },
           outer.get(),
           [outer, inner] {
               Button({ .label = L"关闭", .onClick = [outer] { outer.set(false); } });
               Button({ .label = L"打开内层对话框", .type = ButtonType::Primary,
                        .onClick = [inner] { inner.set(true); } });
           });

    Dialog({ .title = L"内层二次确认", .width = 320.f, .onClose = [inner] { inner.set(false); } },
           [&] { Text(L"这是叠加在外层对话框之上的内层模态弹窗。"); },
           inner.get(),
           [inner] {
               Button({ .label = L"知道了", .type = ButtonType::Primary,
                        .onClick = [inner] { inner.set(false); } });
           });
}

// 居中布局、顶部偏移、全屏与长内容自动滚动
void demoDialogLayoutModes() {
    auto centerOpen = UseState(false);
    auto topOpen = UseState(false);
    auto fullOpen = UseState(false);
    auto longOpen = UseState(false);

    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"标题/底栏居中", .onClick = [centerOpen] { centerOpen.set(true); } });
        Button({ .label = L"贴顶偏移 48px", .onClick = [topOpen] { topOpen.set(true); } });
        Button({ .label = L"长内容自动滚动", .onClick = [longOpen] { longOpen.set(true); } });
        Button({ .label = L"全屏对话框", .type = ButtonType::Primary, .onClick = [fullOpen] { fullOpen.set(true); } });
    });

    Dialog({ .title = L"居中排版对话框", .width = 380.f, .onClose = [centerOpen] { centerOpen.set(false); },
             .center = true },
           [&] { Text(L"center = true 时标题与底部按钮行水平居中，正文仍保持自然排布。"); },
           centerOpen.get(),
           [centerOpen] {
               Button({ .label = L"取消", .onClick = [centerOpen] { centerOpen.set(false); } });
               Button({ .label = L"确认", .type = ButtonType::Primary,
                        .onClick = [centerOpen] { centerOpen.set(false); } });
           });

    Dialog({ .title = L"顶部偏移 48 DIP", .width = 380.f, .onClose = [topOpen] { topOpen.set(false); },
             .draggable = true, .alignCenter = false, .top = 48.f },
           [&] { Text(L"alignCenter = false 时贴窗口上沿并下移 top；可拖动且边界严格按 top 钳制。"); },
           topOpen.get());

    Dialog({ .title = L"长内容自动限高滚动", .width = 460.f, .onClose = [longOpen] { longOpen.set(false); },
             .maxBodyHeight = 220.f },
           [&] {
               Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                   for (int i = 1; i <= 18; ++i) {
                       Text(L"第 " + std::to_wstring(i) + L" 条变更日志：同步边缘节点安全组与健康检查策略。");
                   }
               });
           },
           longOpen.get(),
           [longOpen] {
               Button({ .label = L"关闭", .type = ButtonType::Primary,
                        .onClick = [longOpen] { longOpen.set(false); } });
           });

    Dialog({ .title = L"全屏配置视图", .onClose = [fullOpen] { fullOpen.set(false); }, .fullscreen = true },
           [&] {
               Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
                   Alert({ .title = L"全屏模式下圆角与阴影让位，正文自动撑满并滚动，底栏固定。",
                           .type = AlertType::Info });
                   for (int i = 1; i <= 12; ++i) {
                       chip(L"集群分组巡检条目 · 全部健康", Tk::kColorBgHover);
                   }
               });
           },
           fullOpen.get(),
           [fullOpen] {
               Button({ .label = L"退出全屏", .type = ButtonType::Primary,
                        .onClick = [fullOpen] { fullOpen.set(false); } });
           });
}

// 非模态：不画遮罩也不拦指针，只剩关闭图标一个出口
void demoDialogPlain() {
    auto open = UseState(false);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Button({ .label = L"打开运行日志", .onClick = [open] { open.set(true); } });
        Text(TextProps{ .content = open.get() ? L"面板打开时页面其余部分照常可点" : L"没有遮罩的非模态面板",
                        .color = Tk::kColorTextSecondary });
    });
    Dialog({ .title = L"运行日志", .modal = false, .closeOnEsc = false,
             .onClose = [open] { open.set(false); }, .draggable = true },
           [&] {
               Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                   Text(L"没有遮罩，Tab 也不会被关进这张卡片，且可按住标题栏自由拖动。");
                   Text(TextProps{ .content = L"closeOnEsc 为假，Esc 不会关它，只能点右上角。",
                                   .color = Tk::kColorTextPlaceholder });
               });
           },
           open.get());
}

// 点击遮罩关闭：closeOnClickModal 与关闭按钮、Esc 走同一条 onClose
void demoDialogClickModal() {
    auto open = UseState(false);
    auto closed = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"打开弹窗", .type = ButtonType::Primary, .onClick = [open] { open.set(true); } });
            Text(TextProps{ .content = L"已关闭 " + std::to_wstring(closed.get()) + L" 次",
                            .color = Tk::kColorTextSecondary });
        });
        Dialog({ .title = L"点击遮罩关闭", .width = 360.f,
                 .onClose = [open, closed] {
                     closed.set(closed.peek() + 1);
                     open.set(false);
                 },
                 .closeOnClickModal = true },
               [&] {
                   Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                       Text(L"点对话框外的遮罩、按 Esc、点右上角 × 都会关闭并计数。");
                       Text(TextProps{ .content = L"closeOnClickModal 默认关闭，打开后才把点遮罩接到 onClose。",
                                       .color = Tk::kColorTextPlaceholder });
                   });
               },
               open.get());
    });
}

// beforeClose：关闭前先问调用方，返回 false 则这次关闭作废，并在弹层里给出提示
void demoDialogBeforeClose() {
    auto open = UseState(false);
    auto dirty = UseState(true);
    auto hint = UseState(std::wstring());
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"编辑节点配置", .type = ButtonType::Primary,
                     .onClick = [open] { open.set(true); } });
            Switch({ .checked = dirty.get(), .onChange = [dirty](bool v) { dirty.set(v); },
                     .activeText = L"有未保存修改", .inactiveText = L"已保存" });
        });
        Dialog({ .title = L"编辑节点配置", .width = 380.f,
                 .onClose = [open] { open.set(false); },
                 .closeOnClickModal = true,
                 .beforeClose = [dirty, hint] {
                     if (!dirty.peek()) return true;
                     hint.set(L"有未保存修改，关闭已取消");
                     return false;
                 } },
               [&] {
                   Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                       Text(L"关闭图标、Esc、点遮罩都会先问 beforeClose。");
                       if (!hint.get().empty()) {
                           Text(TextProps{ .content = hint.get(), .color = Tk::kColorDanger });
                       }
                       Button({ .label = L"保存并关闭", .type = ButtonType::Primary,
                                .onClick = [dirty, open, hint] {
                                    dirty.set(false);
                                    hint.set(std::wstring());
                                    open.set(false);
                                } });
                   });
               },
               open.get());
    });
}

// draggable + overflow：标题行显示 Move 光标，overflow 允许拖出窗口边缘（仍保留标题栏可抓回）
void demoDialogDraggable() {
    auto open = UseState(false);
    auto overflow = UseState(false);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"打开可拖动弹窗", .onClick = [open, overflow] {
                        overflow.set(false);
                        open.set(true);
                    } });
            Button({ .label = L"打开越界可拖弹窗 (overflow)", .onClick = [open, overflow] {
                        overflow.set(true);
                        open.set(true);
                    } });
        });
        Dialog({ .title = overflow.get() ? L"越界可拖动窗口 (overflow)" : L"拖动标题移动窗口",
                 .width = 380.f,
                 .onClose = [open] { open.set(false); },
                 .draggable = true,
                 .overflow = overflow.get() },
               [&] {
                   Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                       Text(overflow.get() ? L"overflow = true 时可拖出左右和下边缘，仍保留 48px 可抓回。"
                                           : L"按住标题行（显示四向移动光标）拖动，位移钳制在窗口内。");
                       Text(TextProps{ .content = L"窗口缩放时也会自动重新钳制；关闭后再开回到居中。",
                                       .color = Tk::kColorTextPlaceholder });
                   });
               },
               open.get());
    });
}

// 延时开合、destroyOnClose 与生命周期事件
void demoDialogLifecycle() {
    auto open = UseState(false);
    auto log = UseState<std::wstring>(L"点击按钮观察 onOpen → onOpened → onClosed 顺序");
    auto destroyMode = UseState(false);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"打开弹窗（观察生命周期）", .type = ButtonType::Primary,
                     .onClick = [open] { open.set(true); } });
            Switch({ .checked = destroyMode.get(),
                     .onChange = [destroyMode](bool v) { destroyMode.set(v); },
                     .activeText = L"destroyOnClose", .inactiveText = L"保留退场过渡" });
        });
        StyledText(log.get(), makeMono(11.5f), Tk::kColorTextSecondary);
    });

    Dialog({ .title = L"生命周期与销毁控制", .width = 380.f,
             .onClose = [open] { open.set(false); },
             .destroyOnClose = destroyMode.get(),
             .onOpen = [log] { log.set(L"事件：onOpen（开始挂载）"); },
             .onOpened = [log] { log.set(L"事件：onOpen → onOpened（进场完成）"); },
             .onClosed = [log] { log.set(L"事件：onClosed（退场彻底卸载）"); } },
           [&] {
               auto innerCount = UseState(0);
               Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
                   Button({ .label = L"内部计数 +1",
                            .onClick = [innerCount] { innerCount.set(innerCount.peek() + 1); } });
                   StyledText(L"当前计数：" + std::to_wstring(innerCount.get()), makeFont(Tk::kFontSizeSm),
                              Tk::kColorTextPrimary);
               });
           },
           open.get());
}

// ============================================================================
// 2. Message 消息提示（6 个示例）
// ============================================================================

const wchar_t* messageText(int type) {
    switch (type) {
        case 1: return L"保存成功，配置已即时生效";
        case 2: return L"配额即将用尽，扩容入口在设置页";
        case 3: return L"发布失败，已自动回滚到上一版本";
        case 4: return L"主要通知：检测到新版本 v2.15 可用";
        default: return L"已同步 3 个边缘节点状态";
    }
}

// 五种语义类型：同一位置复用切换类型会自动重置倒计时
void demoMessageTypes() {
    auto kind = UseState(-1);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"信息", .onClick = [kind] { kind.set(0); } });
        Button({ .label = L"主要", .type = ButtonType::Primary, .onClick = [kind] { kind.set(4); } });
        Button({ .label = L"成功", .type = ButtonType::Success, .onClick = [kind] { kind.set(1); } });
        Button({ .label = L"警告", .type = ButtonType::Warning, .onClick = [kind] { kind.set(2); } });
        Button({ .label = L"危险", .type = ButtonType::Danger, .onClick = [kind] { kind.set(3); } });
    });
    const int type = kind.get();
    Message({ .type = type < 0 ? 0 : type,
              .content = messageText(type < 0 ? 0 : type),
              .duration = 2500,
              .onClose = [kind] { kind.set(-1); },
              .pauseOnHover = true },
            type >= 0);
}

// 朴素样式（plain = true）
void demoMessagePlain() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"朴素信息",
                 .onClick = [] {
                     showMessage({ .content = L"这是一条朴素信息提示", .type = MessageType::Info, .plain = true });
                 },
                 .plain = true });
        Button({ .label = L"朴素成功", .type = ButtonType::Success,
                 .onClick = [] {
                     showMessage({ .content = L"操作成功完成", .type = MessageType::Success, .plain = true });
                 },
                 .plain = true });
        Button({ .label = L"朴素警告", .type = ButtonType::Warning,
                 .onClick = [] {
                     showMessage({ .content = L"请注意当前流量接近阈值", .type = MessageType::Warning, .plain = true });
                 },
                 .plain = true });
        Button({ .label = L"朴素错误", .type = ButtonType::Danger,
                 .onClick = [] {
                     showMessage({ .content = L"连接网关超时，请重试", .type = MessageType::Error, .plain = true });
                 },
                 .plain = true });
    });
}

// 常驻与可关闭 + 悬停暂停
void demoMessageSticky() {
    auto open = UseState(false);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"常驻提示", .onClick = [open] { open.set(true); } });
        Button({ .label = L"可关闭 + 悬停暂停 (3s)",
                 .onClick = [] {
                     showMessage({ .content = L"把鼠标移到本提示上可暂停倒计时，移出后继续",
                                   .type = MessageType::Primary,
                                   .duration = 3000,
                                   .closable = true,
                                   .pauseOnHover = true });
                 } });
        Text(TextProps{ .content = open.get() ? L"duration 为 0，一直等到用户点关闭" : L"支持 duration = 0 常驻与悬停暂停",
                        .color = Tk::kColorTextSecondary });
    });
    Message({ .type = 2, .content = L"配额已用到 92%，扩容入口在设置页。", .duration = 0, .closable = true,
              .onClose = [open] { open.set(false); } },
            open.get());
}

// 6 方位弹出（Top / TopLeft / TopRight / Bottom / BottomLeft / BottomRight）
void demoMessagePlacement() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        auto btn = [](const wchar_t* label, MessagePosition pos) {
            Button({ .label = label, .size = ControlSize::Sm, .onClick = [label, pos] {
                         showMessage({ .content = std::wstring(L"弹出位置：") + label,
                                       .type = MessageType::Info,
                                       .closable = true,
                                       .position = pos });
                     } });
        };
        btn(L"顶部居中", MessagePosition::Top);
        btn(L"左上角", MessagePosition::TopLeft);
        btn(L"右上角", MessagePosition::TopRight);
        btn(L"底部居中", MessagePosition::Bottom);
        btn(L"左下角", MessagePosition::BottomLeft);
        btn(L"右下角", MessagePosition::BottomRight);
    });
}

// 分组计数徽章 & 命令式队列管理
void demoMessageImperative() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"成功提示", .type = ButtonType::Primary,
                 .onClick = [] { toastSuccess(L"配置已热更新到 12 个节点"); } });
        Button({ .label = L"分组计数 +1（连点合并）",
                 .onClick = [] {
                     showMessage({ .content = L"收到重复心跳告警，已自动合并",
                                   .type = MessageType::Warning,
                                   .closable = true,
                                   .grouping = true });
                 } });
        Button({ .label = L"自定义图标",
                 .onClick = [] {
                     showMessage({ .content = L"已同步最新镜像清单",
                                   .type = MessageType::Primary,
                                   .iconName = L"sparkles" });
                 } });
        Button({ .label = L"全部关闭", .onClick = [] { closeAllMessages(); } });
    });
}

// ============================================================================
// 3. Tooltip 文字提示（5 个示例）
// ============================================================================

// 12 向定位矩阵
void demoTooltipPlacement() {
    placementMatrix12([](Placement p, const wchar_t* label) {
        Tooltip({ .text = std::wstring(label) + L" · 越界自动翻转", .placement = p },
                [label] { Button({ .label = label, .size = ControlSize::Sm }); });
    });
}

// 主题对比：Dark vs Light
void demoTooltipTheme() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Tooltip({ .text = L"Dark 深色气泡（默认）", .effect = TooltipEffect::Dark },
                [] { Button({ .label = L"Dark 深色" }); });
        Tooltip({ .text = L"Light 浅色气泡（带描边）", .effect = TooltipEffect::Light },
                [] { Button({ .label = L"Light 浅色" }); });
        Tooltip({ .text = L"无箭头简洁气泡", .showArrow = false },
                [] { Button({ .label = L"无箭头 (showArrow=false)" }); });
    });
}

// 富内容插槽与多行限宽
void demoTooltipRichContent() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Tooltip({ .text = L"这是一段较长的文字说明，配置 maxWidth 后会自动折行展示而不会撑爆屏幕边界。",
                  .maxWidth = 220.f },
                [] { Button({ .label = L"多行自动换行 (maxWidth)" }); });
        Tooltip({ .enterable = true,
                  .effect = TooltipEffect::Light,
                  .content = [] {
                      Column(Mod().gapSize(4.f), [] {
                          Row(Mod().gapSize(6.f).alignItems(Align::Center), [] {
                              Icon({ .size = 14.f, .color = Tk::kColorPrimary, .name = L"sparkles" });
                              StyledText(L"命令面板", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
                              Tag({ .text = L"Ctrl+K", .type = 4, .size = ControlSize::Sm });
                          });
                          StyledText(L"支持任意组合组件与可移入悬停查看。", makeFont(Tk::kFontSizeXs),
                                     Tk::kColorTextSecondary);
                      });
                  } },
                [] { Button({ .label = L"富内容插槽 (#content)", .type = ButtonType::Primary, .plain = true }); });
    });
}

// 延时开合与可移入（enterable / showAfter / hideAfter）
void demoTooltipDelay() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Tooltip({ .text = L"0ms 立即弹出，离开延迟 300ms 收起", .showAfter = 0, .hideAfter = 300 },
                [] { Button({ .label = L"立即弹出 · 延迟收起" }); });
        Tooltip({ .text = L"悬停 600ms 才弹出，防止快速划过误触", .showAfter = 600 },
                [] { Button({ .label = L"慢速延时 600ms" }); });
        Tooltip({ .text = L"enterable=true：鼠标可移入提示气泡本身而不消失", .showAfter = 100, .enterable = true },
                [] { Button({ .label = L"可移入气泡 (enterable)" }); });
    });
}

// 受控、键盘聚焦触发与动态禁用
void demoTooltipControlled() {
    auto open = UseState(false);
    auto disabled = UseState(false);
    const bool& openVal = open.get();

    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Tooltip({ .text = L"受控模式：点击右侧按钮开关", .open = &openVal,
                  .onOpenChange = [open](bool v) { open.set(v); } },
                [] { Tag({ .text = L"受控锚点", .type = 4 }); });
        Button({ .label = openVal ? L"隐藏受控提示" : L"显示受控提示", .size = ControlSize::Sm,
                 .onClick = [open] { open.set(!open.peek()); } });
        Tooltip({ .text = L"按 Tab 聚焦此区域同样显示提示", .triggerFocus = true },
                [] { Button({ .label = L"支持键盘聚焦 (triggerFocus)", .size = ControlSize::Sm }); });
        Tooltip({ .text = L"当前已启用提示", .disabled = disabled.get() },
                [disabled] {
                    Button({ .label = disabled.get() ? L"提示已禁用（点我启用）" : L"提示已启用（点我禁用）",
                             .size = ControlSize::Sm,
                             .onClick = [disabled] { disabled.set(!disabled.peek()); } });
                });
    });
}

// ============================================================================
// 4. Popover 气泡卡片（5 个示例）
// ============================================================================

// 12 向定位矩阵
void demoPopoverPlacement() {
    placementMatrix12([](Placement p, const wchar_t* label) {
        Popover({ .title = label, .placement = p, .trigger = PopoverTrigger::Hover },
                [label] { Button({ .label = label, .size = ControlSize::Sm }); },
                [label] {
                    Text(TextProps{ .content = std::wstring(L"方向：") + label + L"，越界自动翻转",
                                    .color = Tk::kColorTextSecondary });
                });
    });
}

// 四种触发方式：Click / Hover / Focus / ContextMenu
void demoPopoverTriggers() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Popover({ .title = L"点击触发 (Click)", .trigger = PopoverTrigger::Click },
                [] { Button({ .label = L"点击激活", .type = ButtonType::Primary }); },
                [] {
                    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(200.f), [] {
                        Text(L"直接放标准 Button 作触发器，按压态完整保留；点外部或 Esc 收起。");
                    });
                });
        Popover({ .title = L"悬停触发 (Hover)", .trigger = PopoverTrigger::Hover },
                [] { Button({ .label = L"悬停激活" }); },
                [] {
                    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(190.f), [] {
                        Text(L"移入 150ms 弹出，指针可进入面板内部交互而不收起。");
                    });
                });
        Popover({ .title = L"聚焦触发 (Focus)", .trigger = PopoverTrigger::Focus },
                [] { Button({ .label = L"聚焦激活" }); },
                [] {
                    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(190.f), [] {
                        Text(L"通过鼠标点击或键盘 Tab 聚焦即可弹出，失焦自动收起。");
                    });
                });
        Popover({ .title = L"右键触发 (ContextMenu)", .trigger = PopoverTrigger::ContextMenu },
                [] { Button({ .label = L"右键点击我" }); },
                [] {
                    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(190.f), [] {
                        Text(L"鼠标右键即可弹出自定义气泡卡片，适合轻交互面板。");
                    });
                });
    });
}

// 丰富内容与深色主题
void demoPopoverRich() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Popover({ .title = L"节点健康明细", .width = 280.f },
                [] { Button({ .label = L"查看节点详情" }); },
                [] {
                    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fillMaxWidth(), [] {
                        Row(Mod().fillMaxWidth().alignItems(Align::Center), [] {
                            StyledText(L"edge-shanghai-01", makeMono(12.f), Tk::kColorTextPrimary,
                                       Mod().growWeight(1.f));
                            Tag({ .text = L"正常", .type = 1, .size = ControlSize::Sm });
                        });
                        Row(Mod().fillMaxWidth().alignItems(Align::Center), [] {
                            StyledText(L"edge-beijing-02", makeMono(12.f), Tk::kColorTextPrimary,
                                       Mod().growWeight(1.f));
                            Tag({ .text = L"告警", .type = 2, .size = ControlSize::Sm });
                        });
                        Divider({});
                        Row(Mod().fillMaxWidth().justifyContent(Justify::End), [] {
                            Link({ .text = L"查看全部监控 →", .type = 1 });
                        });
                    });
                });
        Popover({ .title = L"深色卡片 (Dark)", .width = 220.f, .effect = TooltipEffect::Dark },
                [] { Button({ .label = L"深色气泡卡片" }); },
                [] {
                    Text(TextProps{ .content = L"effect = TooltipEffect::Dark 呈现高对比深色卡片。",
                                    .color = Tk::kTooltipText });
                });
    });
}

// 嵌套操作：通过 onReady 获取命令式 hide 句柄在面板内自行收起
void demoPopoverNestedOp() {
    auto hideFn = UseState<std::function<void()>>(std::function<void()>{});
    auto status = UseState<std::wstring>(L"点击按钮在气泡内执行确认或取消");

    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Popover({ .title = L"确定清理缓存吗？", .width = 220.f,
                  .onReady = [hideFn](std::function<void()> hide) { hideFn.set(std::move(hide)); } },
                [] { Button({ .label = L"清理缓存", .type = ButtonType::Danger, .plain = true }); },
                [hideFn, status] {
                    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fillMaxWidth(), [&] {
                        Text(L"将清除本地静态缓存，不会影响远程数据。");
                        Row(Mod().fillMaxWidth().justifyContent(Justify::End).gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                            Button({ .label = L"取消", .type = ButtonType::Text, .size = ControlSize::Sm,
                                     .onClick = [hideFn, status] {
                                         status.set(L"已取消清理");
                                         if (auto fn = hideFn.peek()) fn();
                                     } });
                            Button({ .label = L"确定", .type = ButtonType::Primary, .size = ControlSize::Sm,
                                     .onClick = [hideFn, status] {
                                         status.set(L"缓存清理完成");
                                         if (auto fn = hideFn.peek()) fn();
                                     } });
                        });
                    });
                });
        StyledText(status.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

// 受控开合与禁用
void demoPopoverControlled() {
    auto open = UseState(false);
    auto disabled = UseState(false);
    const bool& openVal = open.get();

    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Popover({ .title = L"受控卡片", .open = &openVal,
                  .onOpenChange = [open](bool v) { open.set(v); }, .autoClose = false },
                [] { Button({ .label = L"受控锚点 (autoClose=false)" }); },
                [open] {
                    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(200.f), [&] {
                        Text(L"点击外部不会关闭，需点按钮或按 Esc 收起。");
                        Button({ .label = L"收起", .size = ControlSize::Sm,
                                 .onClick = [open] { open.set(false); } });
                    });
                });
        Button({ .label = openVal ? L"外部关闭" : L"外部打开", .size = ControlSize::Sm,
                 .onClick = [open] { open.set(!open.peek()); } });
        Popover({ .title = L"已启用", .disabled = disabled.get() },
                [disabled] {
                    Button({ .label = disabled.get() ? L"已禁用（点右侧切换）" : L"点击可展开",
                             .size = ControlSize::Sm });
                },
                [] { Text(L"未禁用时正常展开"); });
        Switch({ .checked = disabled.get(), .onChange = [disabled](bool v) { disabled.set(v); },
                 .activeText = L"禁用", .inactiveText = L"启用" });
    });
}

// ============================================================================
// 5. Alert 警告提示（6 个示例）
// ============================================================================

// 基础五种类型
void demoAlertBasic() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [] {
        Alert({ .title = L"主要提示（Primary）", .type = AlertType::Primary });
        Alert({ .title = L"成功提示（Success）", .type = AlertType::Success });
        Alert({ .title = L"信息提示（Info）", .type = AlertType::Info });
        Alert({ .title = L"警告提示（Warning）", .type = AlertType::Warning });
        Alert({ .title = L"错误提示（Error）", .type = AlertType::Error });
    });
}

// 明暗主题对比（Light / Dark）
void demoAlertTheme() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [] {
        Alert({ .title = L"Dark 成功提示", .type = AlertType::Success, .effect = AlertEffect::Dark });
        Alert({ .title = L"Dark 警告提示", .type = AlertType::Warning, .effect = AlertEffect::Dark });
        Alert({ .title = L"Dark 错误提示", .type = AlertType::Error, .effect = AlertEffect::Dark });
        Alert({ .title = L"Dark 主要提示", .type = AlertType::Primary, .effect = AlertEffect::Dark });
    });
}

// 自定义关闭按钮与平滑淡出
void demoAlertClosable() {
    auto visible = UseState(true);
    auto closeCount = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Alert({ .title = L"不可关闭的提示（closable = false）", .type = AlertType::Info, .closable = false });
        Alert({ .title = L"自定义关闭文本按钮（点关闭自动淡出）", .type = AlertType::Success,
                .closable = true, .closeText = L"知道了", .autoDismiss = true });
        Alert({ .title = L"受控平滑淡出（带关闭回调）",
                .description = L"使用 Alert(props, open) 重载时，关闭自动播淡出动画再卸载。",
                .type = AlertType::Error, .closable = true,
                .onClose = [visible, closeCount] {
                    closeCount.set(closeCount.peek() + 1);
                    visible.set(false);
                } },
              visible.get());
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            if (!visible.get()) {
                Button({ .label = L"重新显示受控横幅", .size = ControlSize::Sm,
                         .onClick = [visible] { visible.set(true); } });
            }
            StyledText(L"受控关闭回调触发 " + std::to_wstring(closeCount.get()) + L" 次",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

// 图标开关与自定义图标插槽
void demoAlertIcon() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [] {
        Alert({ .title = L"不显示图标（showIcon = false）", .type = AlertType::Info, .showIcon = false });
        Alert({ .title = L"自定义图标插槽（icon Slot）",
                .description = L"通过 icon 插槽可替换为任意图标或自定义徽章。",
                .type = AlertType::Primary,
                .icon = [] { Icon({ .size = 18.f, .color = Tk::kColorPrimary, .name = L"sparkles" }); } });
    });
}

// 文字居中（验证 center=true 且 closable=true 时关闭按钮仍稳贴右侧边缘）
void demoAlertCenter() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [] {
        Alert({ .title = L"居中成功提示（无关闭按钮）", .type = AlertType::Success, .center = true });
        Alert({ .title = L"居中警告提示 + 右侧贴边关闭按钮", .type = AlertType::Warning,
                .closable = true, .center = true, .autoDismiss = true });
    });
}

// 详述与富内容插槽
void demoAlertDescription() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [] {
        Alert({ .title = L"集群巡检通过",
                .description = L"12 个可用区健康检查全部正常，P99 响应耗时 8.4 ms，无异常告警。",
                .type = AlertType::Success });
        Alert({ .type = AlertType::Warning,
                .titleContent = [] {
                    Row(Mod().gapSize(6.f).alignItems(Align::Center), [] {
                        StyledText(L"自定义标题插槽", makeFont(Tk::kFontSizeBase, 600), Tk::kColorWarning);
                        Tag({ .text = L"Beta", .type = 2, .size = ControlSize::Sm });
                    });
                },
                .descriptionContent = [] {
                    Row(Mod().gapSize(8.f).alignItems(Align::Center), [] {
                        Text(L"发现 2 项待升级配置，请及时处理。");
                        Link({ .text = L"立即查看", .type = 1 });
                    });
                } });
    });
}

// ============================================================================
// 6. Drawer 抽屉（6 个示例）
// ============================================================================

void demoDrawer() {
    auto open = UseState(false);
    auto dir = UseState(DrawerDirection::Right);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"右侧抽屉", .type = ButtonType::Primary,
                 .onClick = [open, dir] { dir.set(DrawerDirection::Right); open.set(true); } });
        Button({ .label = L"左侧抽屉",
                 .onClick = [open, dir] { dir.set(DrawerDirection::Left); open.set(true); } });
        Button({ .label = L"顶部抽屉",
                 .onClick = [open, dir] { dir.set(DrawerDirection::Top); open.set(true); } });
        Button({ .label = L"底部抽屉",
                 .onClick = [open, dir] { dir.set(DrawerDirection::Bottom); open.set(true); } });
    });
    Drawer({ .title = L"节点运维参数面板", .direction = dir.get(),
             .size = (dir.get() == DrawerDirection::Top || dir.get() == DrawerDirection::Bottom) ? 280.f : 380.f,
             .onClose = [open] { open.set(false); } },
           [&] {
               Alert({ .title = L"修改配置后需手动执行滚动发布生效", .type = AlertType::Info });
               Text(L"抽屉内容区域默认带 Scroll 容器，超出视口高度自动滚动，底部操作栏固定不随正文滚动。");
               Form({ .labelWidth = 84.f }, Mod(), [&] {
                   FormItem({ .label = L"环境标识" }, [] { Input({ .value = L"prod-cn-east", .readonly = true }); });
                   FormItem({ .label = L"最大并发" }, [] { Input({ .value = L"256" }); });
               });
           },
           open.get(),
           [open] {
               Button({ .label = L"取消", .onClick = [open] { open.set(false); } });
               Button({ .label = L"保存配置", .type = ButtonType::Primary, .onClick = [open] { open.set(false); } });
           });
}

// 无标题栏与自定义 Header
void demoDrawerHeaderless() {
    auto plainOpen = UseState(false);
    auto customOpen = UseState(false);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"无标题栏抽屉", .onClick = [plainOpen] { plainOpen.set(true); } });
        Button({ .label = L"自定义 Header 抽屉", .onClick = [customOpen] { customOpen.set(true); } });
    });

    Drawer({ .direction = DrawerDirection::Right, .size = 320.f,
             .onClose = [plainOpen] { plainOpen.set(false); }, .withHeader = false },
           [&] {
               StyledText(L"发布记录", makeFont(Tk::kFontSizeLg, 600), Tk::kColorTextPrimary);
               chip(L"v2.4.0 · 12:40 · 已完成", Tk::kColorPrimarySubtle);
               chip(L"v2.3.1 · 09:12 · 已回滚", Tk::kColorBgHover);
               Text(L"withHeader = false 时不画标题栏，正文从面板顶端铺开。");
           },
           plainOpen.get(),
           [plainOpen] {
               Button({ .label = L"关闭抽屉", .type = ButtonType::Primary,
                        .onClick = [plainOpen] { plainOpen.set(false); } });
           });

    Drawer({ .direction = DrawerDirection::Right, .size = 380.f,
             .onClose = [customOpen] { customOpen.set(false); },
             .header = [customOpen] {
                 Row(Mod().alignItems(Align::Center).gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                     Icon({ .size = 18.f, .color = Tk::kColorPrimary, .name = L"layers" });
                     StyledText(L"自定义抽屉头", makeFont(Tk::kFontSizeLg, 600), Tk::kColorTextPrimary,
                                Mod().growWeight(1.f));
                     Tag({ .text = L"实时", .type = 1, .size = ControlSize::Sm });
                     Button({ .label = L"收起", .type = ButtonType::Text, .size = ControlSize::Sm,
                              .onClick = [customOpen] { customOpen.set(false); } });
                 });
             } },
           [] { Text(L"通过 header 插槽整块自定义头部区域，也可使用 titleContent 仅替换标题文字。"); },
           customOpen.get());
}

// 四向可调尺寸（左右拖宽 + 底部拖高 + onResize 回调）
void demoDrawerResizable() {
    auto open = UseState(false);
    auto dir = UseState(DrawerDirection::Right);
    auto curSize = UseState(360.f);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"右侧拖宽抽屉", .onClick = [open, dir, curSize] {
                        dir.set(DrawerDirection::Right);
                        curSize.set(360.f);
                        open.set(true);
                    } });
            Button({ .label = L"底部拖高抽屉", .onClick = [open, dir, curSize] {
                        dir.set(DrawerDirection::Bottom);
                        curSize.set(240.f);
                        open.set(true);
                    } });
            StyledText(L"最近尺寸：" + std::to_wstring(static_cast<int>(curSize.get())) + L" DIP",
                       makeMono(11.5f), Tk::kColorTextSecondary);
        });
        Drawer({ .title = dir.get() == DrawerDirection::Bottom ? L"拖动上边缘调整高度" : L"拖动左边缘调整宽度",
                 .direction = dir.get(),
                 .size = dir.get() == DrawerDirection::Bottom ? 240.f : 360.f,
                 .onClose = [open] { open.set(false); },
                 .resizable = true,
                 .onResize = [curSize](float sz) { curSize.set(sz); } },
               [&] {
                   Text(L"resizable 支持全部四个方向（左右显示 SizeWE、上下显示 SizeNS 光标）。");
                   StyledText(L"当前尺寸：" + std::to_wstring(static_cast<int>(curSize.get())) + L" DIP",
                              makeMono(12.f), Tk::kColorPrimary);
               },
               open.get());
    });
}

// 关闭前拦截（beforeClose）与嵌套抽屉
void demoDrawerBeforeCloseAndNested() {
    auto outer = UseState(false);
    auto inner = UseState(false);
    auto dirty = UseState(true);
    auto hint = UseState<std::wstring>(L"");

    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"打开带拦截与嵌套的抽屉", .type = ButtonType::Primary,
                 .onClick = [outer, dirty, hint] {
                     dirty.set(true);
                     hint.set(L"");
                     outer.set(true);
                 } });
    });

    Drawer({ .title = L"外层配置抽屉（含 beforeClose）", .size = 420.f,
             .onClose = [outer] { outer.set(false); },
             .beforeClose = [dirty, hint] {
                 if (!dirty.peek()) return true;
                 hint.set(L"检测到未保存修改，已由 beforeClose 拦截关闭");
                 return false;
             } },
           [&] {
               Text(L"点遮罩、按 Esc 或点右上角关闭都会先过 beforeClose。");
               if (!hint.get().empty()) {
                   Alert({ .title = hint.get(), .type = AlertType::Warning });
               }
               Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
                   Button({ .label = L"打开内层嵌套抽屉", .onClick = [inner] { inner.set(true); } });
                   Button({ .label = L"标记为已保存", .type = ButtonType::Success,
                            .onClick = [dirty, hint] {
                                dirty.set(false);
                                hint.set(L"");
                                toastSuccess(L"已保存，现在可以正常关闭抽屉");
                            },
                            .plain = true });
               });
           },
           outer.get());

    Drawer({ .title = L"内层嵌套抽屉", .size = 300.f, .onClose = [inner] { inner.set(false); } },
           [] { Text(L"这是叠在外层抽屉之上的子抽屉，关闭互不干扰。"); },
           inner.get());
}

// 非模态抽屉
void demoDrawerNonModal() {
    auto open = UseState(false);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Button({ .label = L"非模态侧边抽屉", .onClick = [open] { open.set(true); } });
        StyledText(L"modal = false 时不画遮罩，页面其它控件照常交互", makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextSecondary);
    });
    Drawer({ .title = L"实时监控侧栏（非模态）", .size = 320.f, .modal = false, .closeOnClickModal = false,
             .onClose = [open] { open.set(false); } },
           [] {
               Text(L"没有背景遮罩，可一边操作左侧主页面，一边对照查看此抽屉中的指标。");
           },
           open.get());
}

// ============================================================================
// 7. Loading 加载遮罩（5 个示例）
// ============================================================================

void loadingBlock(const wchar_t* note) {
    Column(Mod().padding(Tok::number(Tk::kSpaceMd))
               .gapSize(Tok::number(Tk::kSpaceXs))
               .background(Tok::color(Tk::kColorBgPage)),
           [&] {
               Text(L"edge-gateway-01 · 华东 · 12 实例");
               Text(TextProps{ .content = note, .color = Tk::kColorTextSecondary });
           });
}

void demoLoadingArea() {
    auto busy = UseState(false);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"同步区域数据", .type = ButtonType::Primary, .onClick = [busy] {
                        busy.set(true);
                        postDelayed(2.0, [busy] {
                            if (busy.valid()) busy.set(false);
                        });
                    } });
            Text(TextProps{ .content = L"遮罩只盖住下面这块内容，滚动裁剪精准不越界",
                            .color = Tk::kColorTextSecondary });
        });
        Loading({ .text = L"同步中…" }, [&] { loadingBlock(L"遮罩随内容尺寸覆盖，底色取卡片底色的 82%"); },
                busy.get());
    });
}

void demoLoadingFullscreen() {
    auto busy = UseState(false);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Button({ .label = L"发起全量发布", .type = ButtonType::Primary, .onClick = [busy] {
                    busy.set(true);
                    postDelayed(1.5, [busy] {
                        if (busy.valid()) busy.set(false);
                    });
                } });
        Text(TextProps{ .content = busy.get() ? L"全屏遮罩期间整窗点不动，1.5 秒后自动结束"
                                              : L"覆盖整窗，层序比对话框低一档",
                        .color = Tk::kColorTextSecondary });
    });
    Loading({ .text = L"正在发布…" }, busy.get());
}

void demoLoadingSpinner() {
    auto busy = UseState(false);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Button({ .label = busy.get() ? L"结束遮罩" : L"显示遮罩",
                 .onClick = [busy] { busy.set(!busy.peek()); } });
        Loading({}, [&] { loadingBlock(L"只有转圈：text 为空"); }, busy.get());
        Loading({ .text = L"带文字说明" }, [&] { loadingBlock(L"文字在转圈下方 8px"); }, busy.get());
    });
}

void demoLoadingLock() {
    auto busy = UseState(false);
    auto hits = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = busy.get() ? L"结束遮罩" : L"盖住两块内容",
                     .onClick = [busy] { busy.set(!busy.peek()); } });
            Text(TextProps{ .content = L"点中下方可点区域会计数：" + std::to_wstring(hits.get()),
                            .color = Tk::kColorTextSecondary });
        });
        Loading({ .lock = true }, [&] {
            Box(Mod().padding(Tok::number(Tk::kSpaceMd))
                    .background(Tok::color(Tk::kColorBgPage))
                    .cursorShape(CursorShape::Hand),
                makeClickHandler([hits] { hits.set(hits.peek() + 1); }),
                [] { Text(L"lock = true：置子树 inert，吞掉点击 / 滚轮 / 键盘焦点"); });
        }, busy.get());
        Loading({ .lock = false }, [&] {
            Box(Mod().padding(Tok::number(Tk::kSpaceMd))
                    .background(Tok::color(Tk::kColorBgPage))
                    .cursorShape(CursorShape::Hand),
                makeClickHandler([hits] { hits.set(hits.peek() + 1); }),
                [] { Text(L"lock = false：只画不挡，这块照常可点"); });
        }, busy.get());
    });
}

// 自定义图标、颜色、遮罩底色与 onClosed 回调
void demoLoadingCustom() {
    auto busy = UseState(false);
    auto closedCount = UseState(0);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = busy.get() ? L"停止加载" : L"启动自定义遮罩", .type = ButtonType::Primary,
                     .onClick = [busy] { busy.set(!busy.peek()); } });
            StyledText(L"onClosed 触发 " + std::to_wstring(closedCount.get()) + L" 次",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        Loading({ .text = L"正在拉取远端镜像…",
                  .radius = 8.f,
                  .mask = Color(0xCC111827u),
                  .spinnerName = L"refresh",
                  .spinnerSize = 26.f,
                  .spinnerColor = Tok::color(Tk::kColorSuccess),
                  .onClosed = [closedCount] { closedCount.set(closedCount.peek() + 1); } },
                [&] {
                    Column(Mod().padding(Tok::number(Tk::kSpaceMd))
                               .radius(8.f)
                               .background(Tok::color(Tk::kColorBgPage))
                               .gapSize(4.f),
                           [] {
                               Text(L"支持自定义 spinnerName 旋转图标、spinnerColor、深色 mask 与圆角贴合。");
                               StyledText(L"退场动画结束后会派发一次 onClosed。", makeFont(Tk::kFontSizeXs),
                                          Tk::kColorTextSecondary);
                           });
                },
                busy.get());
    });
}

// ============================================================================
// 8. MessageBox 消息框（8 个示例）
// ============================================================================

// Alert：只有确认按钮，且不传 onCancel 时关闭按钮 / Esc 自动回退到 onConfirm
void demoMessageBoxAlert() {
    auto open = UseState(false);
    Button({ .label = L"发布完成提示", .onClick = [open] { open.set(true); } });
    MessageBoxAlert({ .title = L"发布成功", .message = L"配置已下发到 12 个边缘节点，滚动发布会在 30 秒内完成。",
                      .type = MessageBoxType::Success,
                      .onConfirm = [open](std::wstring_view) { open.set(false); } },
                    open.get());
}

// Confirm：默认按钮 + 确认按钮，danger 只是把确认按钮换成危险色
void demoMessageBoxConfirm() {
    auto open = UseState(false);
    auto danger = UseState(false);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"删除节点", .type = ButtonType::Danger,
                 .onClick = [open, danger] { danger.set(true); open.set(true); } });
        Button({ .label = L"退出会话", .onClick = [open, danger] { danger.set(false); open.set(true); } });
        Text(TextProps{ .content = L"两个入口共用同一个消息框，只换类型与按钮文案",
                        .color = Tk::kColorTextSecondary });
    });
    MessageBoxConfirm({ .title = danger.get() ? L"确认删除" : L"确认退出",
                        .message = danger.get() ? L"节点删除后不可恢复，正在运行的实例会立即下线。"
                                                : L"退出后未保存的草稿会保留 7 天。",
                        .type = danger.get() ? MessageBoxType::Error : MessageBoxType::Warning,
                        .confirmText = danger.get() ? L"删除" : L"退出",
                        .danger = danger.get(),
                        .onConfirm = [open](std::wstring_view) { open.set(false); },
                        .onCancel = [open] { open.set(false); } },
                      open.get());
}

// Prompt：输入与多规则动态校验（inputValidatorMessage 返回具体错误文案并点亮红框）
void demoMessageBoxValidator() {
    auto open = UseState(false);
    auto text = UseState(std::wstring());
    auto saved = UseState<std::wstring>(L"未保存");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"新建环境（动态校验）", .type = ButtonType::Primary,
                     .onClick = [open] { open.set(true); } });
            Text(TextProps{ .content = L"最近保存：" + saved.get(), .color = Tk::kColorTextSecondary });
        });
        MessageBoxPrompt({ .title = L"新建环境", .message = L"打开即自动聚焦输入框；按规则实时给出具体错误原因。",
                           .type = MessageBoxType::Info,
                           .inputValue = text.get(), .inputPlaceholder = L"例如 staging-cn",
                           .onInputChange = [text](std::wstring v) { text.set(std::move(v)); },
                           .onConfirm = [open, saved, text](std::wstring_view v) {
                               saved.set(std::wstring(v));
                               text.set(std::wstring());
                               open.set(false);
                           },
                           .onCancel = [open] { open.set(false); },
                           .inputValidatorMessage = [](std::wstring_view v) -> std::wstring {
                               if (v.empty()) return L"环境名称不能为空";
                               if (v.find(L' ') != std::wstring_view::npos) return L"名称不能包含空格";
                               if (v.size() < 3 || v.size() > 16) return L"长度需在 3 ~ 16 个字符之间";
                               return {};
                           } },
                         open.get());
    });
}

// 密码输入与多行文本域（多行 Enter 换行，Ctrl+Enter 提交）
void demoMessageBoxInputTypes() {
    auto open = UseState(false);
    auto mode = UseState(MessageBoxInputType::Password);
    auto text = UseState(std::wstring());

    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"密码验证框", .onClick = [open, mode, text] {
                    mode.set(MessageBoxInputType::Password);
                    text.set(L"");
                    open.set(true);
                } });
        Button({ .label = L"多行备注输入框", .onClick = [open, mode, text] {
                    mode.set(MessageBoxInputType::Textarea);
                    text.set(L"");
                    open.set(true);
                } });
    });

    const bool isPwd = mode.get() == MessageBoxInputType::Password;
    MessageBoxPrompt({ .title = isPwd ? L"管理员鉴权" : L"填写发布备注",
                       .message = isPwd ? L"请输入管理员口令以继续敏感操作。"
                                        : L"支持多行输入：按 Enter 换行，按 Ctrl+Enter 快速提交。",
                       .type = MessageBoxType::Info,
                       .inputValue = text.get(),
                       .inputPlaceholder = isPwd ? L"请输入密码" : L"请输入本次发布说明…",
                       .onInputChange = [text](std::wstring v) { text.set(std::move(v)); },
                       .onConfirm = [open](std::wstring_view v) {
                           open.set(false);
                           toastSuccess(L"已提交，长度 " + std::to_wstring(v.size()) + L" 字符");
                       },
                       .onCancel = [open] { open.set(false); },
                       .inputType = mode.get() },
                     open.get());
}

// 自定义正文插槽、自定义图标、居中排版与可拖动
void demoMessageBoxCustomAndDrag() {
    auto open = UseState(false);
    auto center = UseState(false);

    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
        Button({ .label = L"自定义正文 + 可拖动", .onClick = [open, center] {
                    center.set(false);
                    open.set(true);
                } });
        Button({ .label = L"居中排版 + 自定义图标", .onClick = [open, center] {
                    center.set(true);
                    open.set(true);
                } });
    });

    MessageBoxConfirm({ .title = center.get() ? L"居中确认框" : L"节点下线清单",
                        .type = MessageBoxType::Primary,
                        .confirmText = L"确认执行",
                        .cancelText = L"再想想",
                        .closeOnClickModal = true,
                        .onConfirm = [open](std::wstring_view) { open.set(false); },
                        .onCancel = [open] { open.set(false); },
                        .draggable = true,
                        .center = center.get(),
                        .iconName = L"sparkles",
                        .overflow = true,
                        .messageContent = [center] {
                            Column(Mod().gapSize(4.f).alignItems(center.get() ? Align::Center : Align::Start), [] {
                                Text(L"messageContent 插槽可放任意组合内容：");
                                Row(Mod().gapSize(6.f), [] {
                                    Tag({ .text = L"edge-01", .type = 4, .size = ControlSize::Sm });
                                    Tag({ .text = L"edge-02", .type = 2, .size = ControlSize::Sm });
                                });
                            });
                        } },
                      open.get());
}

// distinguishCancelAndClose + 异步提交按钮 Loading
void demoMessageBoxDistinguishAndLoading() {
    auto open = UseState(false);
    auto submitting = UseState(false);
    auto seq = UseState<uint64_t>(0);
    auto result = UseState<std::wstring>(L"还没有操作");

    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"提交变更（区分取消/关闭 + 异步 Loading）",
                     .onClick = [open, submitting, seq] {
                         submitting.set(false);
                         seq.mutate()++;
                         open.set(true);
                     } });
            Text(TextProps{ .content = result.get(), .color = Tk::kColorTextSecondary });
        });
        MessageBoxConfirm({ .title = L"提交变更",
                            .message = L"点「确定」会模拟 800ms 异步提交（按钮转圈防连点）；取消与右上角 × 走不同回调。",
                            .type = MessageBoxType::Warning,
                            .closeOnClickModal = true,
                            .onConfirm = [open, submitting, seq, result](std::wstring_view) {
                                const uint64_t token = seq.peek() + 1;
                                seq.set(token);
                                submitting.set(true);
                                result.set(L"提交中…");
                                postDelayed(0.8, [open, submitting, seq, result, token] {
                                    if (!open.valid() || !submitting.valid() || !seq.valid() || !result.valid()) return;
                                    if (seq.peek() != token) return;
                                    submitting.set(false);
                                    open.set(false);
                                    result.set(L"异步提交完成 → onConfirm");
                                });
                            },
                            .onCancel = [open, submitting, seq, result] {
                                seq.mutate()++;
                                submitting.set(false);
                                result.set(L"点「取消」→ onCancel");
                                open.set(false);
                            },
                            .distinguishCancelAndClose = true,
                            .onClose = [open, submitting, seq, result] {
                                seq.mutate()++;
                                submitting.set(false);
                                result.set(L"点 × / Esc / 遮罩 → onClose");
                                open.set(false);
                            },
                            .confirmButtonLoading = submitting.get() },
                          open.get());
    });
}

// 命令式一行调用：showAlert / showConfirm / showPrompt
void demoMessageBoxImperative() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [] {
        Button({ .label = L"showAlert",
                 .onClick = [] {
                     showAlert(L"系统通知", L"已通过 FeedbackHost 命令式呼出 Alert，无需在组件内声明 UseState。",
                               MessageBoxType::Success);
                 } });
        Button({ .label = L"showConfirm（危险）", .type = ButtonType::Danger,
                 .onClick = [] {
                     showConfirm(L"确认销毁实例", L"该操作不可恢复，是否继续？",
                                 [] { toastSuccess(L"已确认销毁"); },
                                 [] { toastInfo(L"已取消操作"); }, true);
                 },
                 .plain = true });
        Button({ .label = L"showPrompt", .type = ButtonType::Primary,
                 .onClick = [] {
                     showPrompt(L"快速重命名", L"请输入新的服务名称（至少 3 字符）：", L"例如 api-gateway",
                                [](std::wstring_view v) { toastSuccess(L"已重命名为：" + std::wstring(v)); },
                                [] { toastInfo(L"已取消重命名"); },
                                [](std::wstring_view v) -> std::wstring {
                                    return v.size() < 3 ? L"至少输入 3 个字符" : L"";
                                });
                 } });
    });
}

// ============================================================================
// 示例清单与 API 文档表
// ============================================================================

const Example kDialogExamples[] = {
    { "模态确认与底栏", "遮罩铺满窗口并吞掉外部点击，打开自动聚焦，Esc 与关闭图标统一走 onClose。", demoDialogModal,
      R"cpp(Dialog({ .title = L"确认删除", .width = 380.f, .modal = true,
         .onClose = [open] { open.set(false); } },
       [&] { Text(L"节点删除后不可恢复。"); },
       open.get(),
       [open] {
           Button({ .label = L"取消", .onClick = [open] { open.set(false); } });
           Button({ .label = L"删除", .type = ButtonType::Danger, .onClick = [open] { open.set(false); } });
       });
)cpp" },
    { "自定义内容与自定义 Header", "正文可内嵌表单/表格，header 插槽整块替换标题与关闭按钮。", demoDialogCustom,
      R"cpp(Dialog({ .width = 420.f, .onClose = [open] { open.set(false); },
         .header = [open] {
             Row(Mod().alignItems(Align::Center), [&] {
                 StyledText(L"自定义标题区", font, Tk::kColorTextPrimary, Mod().growWeight(1.f));
                 Tag({ .text = L"高危操作", .type = 3 });
             });
         } },
       [&] { Form(...); }, open.get());
)cpp" },
    { "嵌套对话框", "多个 Dialog 可按栈序叠加打开，Esc 逐层关闭。", demoDialogNested,
      R"cpp(Dialog({ .title = L"外层对话框", .onClose = [outer] { outer.set(false); } },
       body, outer.get(),
       [inner] { Button({ .label = L"打开内层", .onClick = [inner] { inner.set(true); } }); });
Dialog({ .title = L"内层二次确认", .onClose = [inner] { inner.set(false); } },
       innerBody, inner.get());
)cpp" },
    { "居中、顶部偏移、长内容滚动与全屏", "覆盖 center、alignCenter=false+top、maxBodyHeight 自动滚动与 fullscreen。",
      demoDialogLayoutModes,
      R"cpp(Dialog({ .title = L"长内容自动限高", .maxBodyHeight = 220.f, .onClose = close }, longBody, open);
Dialog({ .title = L"全屏配置视图", .fullscreen = true, .onClose = close }, body, open);
)cpp" },
    { "非模态浮层", "modal = false 不画遮罩、不拦指针，适合边看边点的日志面板。", demoDialogPlain,
      R"cpp(Dialog({ .title = L"运行日志", .modal = false, .closeOnEsc = false, .draggable = true,
         .onClose = [open] { open.set(false); } }, body, open.get());
)cpp" },
    { "点击遮罩关闭", "closeOnClickModal 打开后，点对话框外的遮罩与关闭图标、Esc 走同一条 onClose。",
      demoDialogClickModal,
      R"cpp(Dialog({ .title = L"点击遮罩关闭", .onClose = close, .closeOnClickModal = true }, body, open);
)cpp" },
    { "关闭前拦截", "beforeClose 返回 false 时关闭图标 / Esc / 点遮罩全部作废。", demoDialogBeforeClose,
      R"cpp(Dialog({ .title = L"编辑配置", .onClose = close, .beforeClose = [dirty] { return !dirty.peek(); } },
       body, open);
)cpp" },
    { "标题区拖动与越界拖动", "draggable 标题栏自动切换 Move 光标；overflow 允许部分拖出窗口并保留抓回区。",
      demoDialogDraggable,
      R"cpp(Dialog({ .title = L"可拖动窗口", .onClose = close, .draggable = true, .overflow = true }, body, open);
)cpp" },
    { "销毁重建与生命周期回调", "支持 destroyOnClose 与 onOpen / onOpened / onClosed 全链路回调。",
      demoDialogLifecycle,
      R"cpp(Dialog({ .title = L"生命周期", .onClose = close, .destroyOnClose = true,
         .onOpen = onOpen, .onOpened = onOpened, .onClosed = onClosed }, body, open);
)cpp" },
};

const Example kMessageExamples[] = {
    { "五种语义类型", "同一位置复用切换类型会自动重置倒计时，避免被上一条提前关闭。", demoMessageTypes,
      R"cpp(Message({ .type = type, .content = L"保存成功", .duration = 2500,
          .onClose = [kind] { kind.set(-1); }, .pauseOnHover = true }, type >= 0);
)cpp" },
    { "朴素样式 (Plain)", "plain = true 采用卡片底 + 常规边框，文字取语义色。", demoMessagePlain,
      R"cpp(showMessage({ .content = L"操作成功完成", .type = MessageType::Success, .plain = true });
)cpp" },
    { "常驻、可关闭与悬停暂停", "duration = 0 常驻；pauseOnHover = true 鼠标移入暂停倒计时，移出后继续。",
      demoMessageSticky,
      R"cpp(showMessage({ .content = L"悬停可暂停倒计时", .duration = 3000, .closable = true, .pauseOnHover = true });
)cpp" },
    { "6 方位弹出", "支持 Top / TopLeft / TopRight / Bottom / BottomLeft / BottomRight 全部 6 方位。",
      demoMessagePlacement,
      R"cpp(showMessage({ .content = L"右下角提示", .position = MessagePosition::BottomRight });
)cpp" },
    { "分组计数徽章与命令式队列", "grouping = true 合并同类消息并显示计数徽章、自动续期，支持 closeAllMessages。",
      demoMessageImperative,
      R"cpp(toastSuccess(L"配置已热更新");
showMessage({ .content = L"重复心跳告警", .type = MessageType::Warning, .grouping = true });
closeAllMessages();
)cpp" },
};

const Example kTooltipExamples[] = {
    { "12 向定位与自动翻转", "完整支持 Above/Below/Left/Right × Start/Center/End 共 12 个方位，越界自动翻转。",
      demoTooltipPlacement,
      R"cpp(Tooltip({ .text = L"左上提示", .placement = Placement::LeftStart }, [] { Button({ .label = L"左上" }); });
Tooltip({ .text = L"左下提示", .placement = Placement::LeftEnd },   [] { Button({ .label = L"左下" }); });
)cpp" },
    { "深浅主题与箭头开关", "effect 支持 Dark（默认）/ Light，showArrow 可关闭小三角。", demoTooltipTheme,
      R"cpp(Tooltip({ .text = L"浅色气泡", .effect = TooltipEffect::Light }, child);
Tooltip({ .text = L"无箭头", .showArrow = false }, child);
)cpp" },
    { "富内容插槽与多行换行", "content 插槽支持任意组合排版；纯文本可配 maxWidth 自动换行。",
      demoTooltipRichContent,
      R"cpp(Tooltip({ .enterable = true, .effect = TooltipEffect::Light,
          .content = [] { Row(...); } }, [] { Button({ .label = L"富内容" }); });
)cpp" },
    { "延时开合与可移入", "showAfter / hideAfter 精细控制显隐节奏，enterable 允许指针移入提示框。",
      demoTooltipDelay,
      R"cpp(Tooltip({ .text = L"可移入", .showAfter = 100, .enterable = true }, child);
)cpp" },
    { "受控、键盘聚焦与动态禁用", "支持受控 open、triggerFocus 键盘聚焦触发以及动态切换 disabled。",
      demoTooltipControlled,
      R"cpp(Tooltip({ .text = L"受控提示", .open = &openVal, .onOpenChange = onChange }, child);
Tooltip({ .text = L"聚焦显示", .triggerFocus = true }, child);
)cpp" },
};

const Example kPopoverExamples[] = {
    { "12 向定位", "与 Tooltip 共享完整 12 方位与越界翻转箭头。", demoPopoverPlacement,
      R"cpp(Popover({ .title = L"右下", .placement = Placement::RightEnd, .trigger = PopoverTrigger::Hover },
        trigger, content);
)cpp" },
    { "四种触发方式", "支持 Click（直接包裹标准 Button）、Hover、Focus 与 ContextMenu 右键触发。",
      demoPopoverTriggers,
      R"cpp(Popover({ .title = L"点击触发" }, [] { Button({ .label = L"点击激活" }); }, content);
Popover({ .title = L"右键卡片", .trigger = PopoverTrigger::ContextMenu }, trigger, content);
)cpp" },
    { "丰富内容与深色卡片", "可内嵌状态列表、分隔线、链接，并支持 Dark 气泡风格。", demoPopoverRich,
      R"cpp(Popover({ .title = L"深色卡片", .width = 220.f, .effect = TooltipEffect::Dark }, trigger, content);
)cpp" },
    { "嵌套操作与命令式收起", "通过 onReady 获取 hide 句柄，在卡片内部操作完成后自行收起。", demoPopoverNestedOp,
      R"cpp(Popover({ .title = L"清理缓存？", .onReady = [hideFn](auto hide) { hideFn.set(hide); } },
        trigger, [hideFn] { Button({ .label = L"确定", .onClick = [hideFn] { hideFn.peek()(); } }); });
)cpp" },
    { "受控开合与禁用", "open 受控、autoClose = false 禁用点外部关闭、disabled 禁用弹出。", demoPopoverControlled,
      R"cpp(Popover({ .title = L"受控卡片", .open = &openVal, .onOpenChange = onChange, .autoClose = false },
        trigger, content);
)cpp" },
};

const Example kAlertExamples[] = {
    { "五种语义类型", "Primary / Success / Info / Warning / Error 五档语义色与内置图标。", demoAlertBasic,
      R"cpp(Alert({ .title = L"主要提示", .type = AlertType::Primary });
Alert({ .title = L"成功提示", .type = AlertType::Success });
)cpp" },
    { "深色主题 (Dark)", "effect = AlertEffect::Dark 提供实心反白高对比提醒。", demoAlertTheme,
      R"cpp(Alert({ .title = L"Dark 警告提示", .type = AlertType::Warning, .effect = AlertEffect::Dark });
)cpp" },
    { "自定义关闭按钮与平滑淡出", "支持 closeText 文本关闭、autoDismiss 自管理淡出以及 Alert(props, open) 受控淡出。",
      demoAlertClosable,
      R"cpp(Alert({ .title = L"自定义关闭文本", .closable = true, .closeText = L"知道了", .autoDismiss = true });
Alert({ .title = L"受控淡出", .closable = true, .onClose = [v] { v.set(false); } }, v.get());
)cpp" },
    { "图标开关与自定义图标插槽", "showIcon = false 隐藏图标；icon 插槽可替换为任意自定义视觉。", demoAlertIcon,
      R"cpp(Alert({ .title = L"自定义图标", .icon = [] { Icon({ .name = L"sparkles" }); } });
)cpp" },
    { "文字居中", "center = true 仅居中图标与文案，右侧关闭按钮始终稳贴右边缘。", demoAlertCenter,
      R"cpp(Alert({ .title = L"居中警告", .type = AlertType::Warning, .closable = true, .center = true });
)cpp" },
    { "详述与富内容插槽", "支持 description 详述文本以及 titleContent / descriptionContent 插槽。",
      demoAlertDescription,
      R"cpp(Alert({ .type = AlertType::Warning, .titleContent = titleSlot, .descriptionContent = descSlot });
)cpp" },
};

const Example kDrawerExamples[] = {
    { "四向滑出抽屉与固定底栏", "支持 Right / Left / Top / Bottom，带自动滚动主体与固定 footer 操作栏。", demoDrawer,
      R"cpp(Drawer({ .title = L"节点参数面板", .direction = DrawerDirection::Right, .size = 380.f,
         .onClose = [open] { open.set(false); } }, content, open.get(), footer);
)cpp" },
    { "无标题栏与自定义 Header", "withHeader = false 隐藏标题栏，header / titleContent 插槽支持完全定制。",
      demoDrawerHeaderless,
      R"cpp(Drawer({ .direction = DrawerDirection::Right, .withHeader = false, .onClose = close }, body, open);
Drawer({ .header = customHeader, .onClose = close }, body, open);
)cpp" },
    { "四向拖拽改尺寸与回调", "resizable 支持左右拖宽与上下拖高，配合 onResize 实时回传尺寸。",
      demoDrawerResizable,
      R"cpp(Drawer({ .title = L"底部拖高", .direction = DrawerDirection::Bottom, .size = 240.f,
         .resizable = true, .onResize = [sz](float v) { sz.set(v); }, .onClose = close }, body, open);
)cpp" },
    { "关闭前拦截与嵌套抽屉", "beforeClose 拦截未保存关闭，同时支持多层抽屉嵌套叠放。",
      demoDrawerBeforeCloseAndNested,
      R"cpp(Drawer({ .title = L"外层抽屉", .beforeClose = [dirty] { return !dirty.peek(); }, .onClose = close },
       body, open);
)cpp" },
    { "非模态抽屉", "modal = false 时不画遮罩，允许边操作主界面边对照侧栏内容。", demoDrawerNonModal,
      R"cpp(Drawer({ .title = L"非模态侧栏", .modal = false, .closeOnClickModal = false, .onClose = close },
       body, open);
)cpp" },
};

const Example kLoadingExamples[] = {
    { "区域遮罩", "只盖住被包裹内容，惰性子树严格服从滚动裁剪且零帧延迟。", demoLoadingArea,
      R"cpp(Loading({ .text = L"同步中…" }, [&] { ContentBlock(); }, busy.get());
)cpp" },
    { "全屏遮罩", "覆盖整窗并吞掉全部指针与键盘事件，层序比对话框低一档。", demoLoadingFullscreen,
      R"cpp(Loading({ .text = L"正在发布…" }, busy.get());
)cpp" },
    { "有文字与无文字", "text 为空只显示呼吸式转圈；非空时文字排在转圈下方 8px。", demoLoadingSpinner,
      R"cpp(Loading({}, content, busy);
Loading({ .text = L"带文字说明" }, content, busy);
)cpp" },
    { "lock 锁定与穿透对比", "lock = true 置子树 inert 屏蔽点击/滚轮/焦点；lock = false 只画不挡。", demoLoadingLock,
      R"cpp(Loading({ .lock = true }, clickable, busy);
Loading({ .lock = false }, clickable, busy);
)cpp" },
    { "自定义图标、颜色与收起回调", "支持 spinnerName、spinnerColor、mask、radius 以及退场完成后的 onClosed。",
      demoLoadingCustom,
      R"cpp(Loading({ .text = L"拉取镜像…", .radius = 8.f, .mask = Color(0xCC111827u),
          .spinnerName = L"refresh", .spinnerColor = Tok::color(Tk::kColorSuccess),
          .onClosed = onClosed }, content, busy.get());
)cpp" },
};

const Example kMessageBoxExamples[] = {
    { "Alert 单向告知", "只有确认按钮；未传 onCancel 时关闭图标与 Esc 自动回退到 onConfirm。", demoMessageBoxAlert,
      R"cpp(MessageBoxAlert({ .title = L"发布成功", .message = L"配置已下发到 12 个节点。",
                  .type = MessageBoxType::Success,
                  .onConfirm = [open](std::wstring_view) { open.set(false); } }, open.get());
)cpp" },
    { "Confirm 与危险色", "取消 + 确认两个按钮；danger 把确认按钮换成危险色，用于删除类操作。", demoMessageBoxConfirm,
      R"cpp(MessageBoxConfirm({ .title = L"确认删除", .message = L"删除后不可恢复。",
                    .type = MessageBoxType::Error, .confirmText = L"删除", .danger = true,
                    .onConfirm = onConfirm, .onCancel = onCancel }, open.get());
)cpp" },
    { "Prompt 与动态校验文案", "打开即自动聚焦；inputValidatorMessage 按不同规则返回动态错误文案并红框高亮。",
      demoMessageBoxValidator,
      R"cpp(MessageBoxPrompt({ .title = L"新建环境", .inputValue = text.get(),
                   .onInputChange = onChange, .onConfirm = onConfirm, .onCancel = onCancel,
                   .inputValidatorMessage = [](std::wstring_view v) -> std::wstring {
                       if (v.empty()) return L"不能为空";
                       return v.size() < 3 ? L"至少 3 字符" : L"";
                   } }, open.get());
)cpp" },
    { "密码框与多行文本域", "inputType 支持 Text / Password / Textarea；多行按 Enter 换行、Ctrl+Enter 提交。",
      demoMessageBoxInputTypes,
      R"cpp(MessageBoxPrompt({ .title = L"填写备注", .inputType = MessageBoxInputType::Textarea, ... }, open);
)cpp" },
    { "自定义内容、图标、居中与拖动", "支持 messageContent 插槽、iconName、center 以及 draggable + overflow。",
      demoMessageBoxCustomAndDrag,
      R"cpp(MessageBoxConfirm({ .title = L"节点下线", .draggable = true, .center = true,
                    .iconName = L"sparkles", .overflow = true, .messageContent = slot }, open);
)cpp" },
    { "区分取消/关闭与异步按钮 Loading", "distinguishCancelAndClose 区分取消与关闭；confirmButtonLoading 防止异步重复提交。",
      demoMessageBoxDistinguishAndLoading,
      R"cpp(MessageBoxConfirm({ .distinguishCancelAndClose = true, .onCancel = onCancel,
                    .onClose = onClose, .confirmButtonLoading = submitting.get(), ... }, open);
)cpp" },
    { "命令式一行呼出", "配合 FeedbackHost()，任意回调直接调用 showAlert / showConfirm / showPrompt。",
      demoMessageBoxImperative,
      R"cpp(showAlert(L"系统通知", L"命令式呼出", MessageBoxType::Success);
showConfirm(L"确认销毁", L"不可恢复，继续？", onOk, onCancel, true);
showPrompt(L"重命名", L"请输入名称：", L"api-gateway", onOk);
)cpp" },
};

const ApiRow kDialogProps[] = {
    { "title", "wstring_view", "", "标题栏文本；为空时标题行照常保留高度" },
    { "width", "float", "-1", "小于 0 取 dialog.width（440）" },
    { "modal", "bool", "true", "画遮罩、吞外部指针，并把 Tab 收窄到本弹层" },
    { "closeOnEsc", "bool", "true", "Esc 触发关闭" },
    { "showClose", "bool", "true", "是否显示右上角关闭按钮（支持键盘 Tab/Enter/Space）" },
    { "center", "bool", "false", "标题及底部 footer 操作区居中对齐" },
    { "alignCenter", "bool", "true", "垂直居中；为假时贴窗口上沿并下移 top" },
    { "top", "float", "0", "alignCenter 为假时距窗口上沿间距" },
    { "fullscreen", "bool", "false", "全屏模式：正文自动滚动，圆角与阴影让位" },
    { "maxBodyHeight", "float", "-1", "非全屏正文限高滚动；<0 按视口余量自动限高，0 不限" },
    { "closeOnClickModal", "bool", "false", "点击遮罩是否关闭（含 beforeClose）" },
    { "beforeClose", "bool()", "nullptr", "关闭前询问：返回 false 则本次关闭作废" },
    { "draggable / overflow", "bool", "false", "标题栏显示 Move 光标拖动；overflow 允许部分拖出窗外" },
    { "openDelay / closeDelay", "int", "0", "打开 / 关闭前的延时毫秒数" },
    { "destroyOnClose", "bool", "false", "关闭时立即卸载内容并跳过退场动画" },
    { "autoFocus", "bool", "true", "模态打开自动聚焦首控件，关闭后归还焦点" },
    { "closeIconName", "wstring_view", "", "自定义关闭图标名（覆盖 closeIcon token）" },
};

const ApiRow kDialogEvents[] = {
    { "onClose", "void()", "", "关闭图标、Esc 与点击遮罩共用" },
    { "onOpen / onOpened / onClosed", "void()", "", "开始挂载 / 进场完成 / 退场彻底卸载回调" },
};

const ApiRow kDialogSlots[] = {
    { "content / footer", "Slot", "", "对话框主体与可选底部操作栏" },
    { "header / titleContent", "Slot", "", "整块替换标题栏 / 仅替换标题文字（保留关闭按钮）" },
};

const ApiRow kMessageProps[] = {
    { "type / messageType", "int / MessageType", "Info", "Info / Success / Warning / Error / Primary（messageType 优先）" },
    { "content", "wstring_view", "", "提示文案；复用期间内容或类型变化会自动重置倒计时" },
    { "duration", "int", "-1", "毫秒；<0 取 message.duration（3000），0 不自动关闭" },
    { "position", "MessagePosition", "Top", "Top / TopLeft / TopRight / Bottom / BottomLeft / BottomRight" },
    { "plain", "bool", "false", "朴素样式：卡片底 + 常规边框，文字取语义色" },
    { "closable / closeIconName", "bool / wstring_view", "false", "右侧关闭图标及自定义图标名" },
    { "pauseOnHover", "bool", "true", "鼠标悬停暂停自动关闭倒计时，移出继续" },
    { "groupKey / iconName", "wstring_view", "", "MessageStack 内同键合并为计数徽章 / 自定义图标名" },
    { "MessageStackProps::maxCount", "int", "-1", "<0 自动读取 config().maxNotification；0 不限" },
};

const ApiRow kMessageEvents[] = {
    { "onClose", "void()", "", "到期、点关闭图标或按 Esc 时回调" },
    { "showMessage / toast* / closeAllMessages", "命令式 API", "", "配合 FeedbackHost() 在任意回调一行呼出与批量关闭" },
};

const ApiRow kTooltipProps[] = {
    { "text", "wstring_view", "", "纯文本提示（未传 content 插槽时使用）" },
    { "placement", "Placement", "AboveCenter", "支持完整 12 方位与越界自动对侧翻转" },
    { "effect", "TooltipEffect", "Dark", "Dark 深色气泡 / Light 浅色气泡" },
    { "showAfter / hideAfter", "int", "-1", "显隐延时毫秒（默认 300ms / 0ms，enterable 宽限 180ms）" },
    { "enterable / showArrow", "bool", "false / true", "允许指针移入提示内容 / 显示指向箭头" },
    { "maxWidth", "float", "-1", ">0 时按该宽度自动换行" },
    { "triggerFocus / disabled", "bool", "false", "支持键盘聚焦显示 / 禁用提示" },
    { "open", "const bool*", "nullptr", "受控显示指针" },
};

const ApiRow kTooltipSlots[] = {
    { "child", "Slot", "", "被提示的触发节点" },
    { "content", "Slot", "", "自定义富内容插槽，非空时替代纯文本 text" },
};

const ApiRow kPopoverProps[] = {
    { "title", "wstring_view", "", "面板标题，为空则不占标题行" },
    { "placement", "Placement", "BelowStart", "完整 12 方位，越界自动翻转" },
    { "trigger", "PopoverTrigger", "Click", "Click / Hover / Focus / ContextMenu 四种触发方式" },
    { "effect", "TooltipEffect", "Light", "Light 浅色卡片 / Dark 深色气泡" },
    { "width / maxWidth", "float", "-1", "固定宽 / 自适应上限" },
    { "autoClose / showArrow / disabled", "bool", "true / true / false", "点外部关闭 / 显示箭头 / 禁用弹出" },
    { "open / onOpenChange / onReady", "受控与句柄", "", "受控开合与命令式 hide 句柄交付" },
};

const ApiRow kPopoverSlots[] = {
    { "trigger", "Slot", "", "触发节点（支持直接包裹标准 Button 并完整保留按压态）" },
    { "content", "Slot", "", "面板内容插槽" },
};

const ApiRow kAlertProps[] = {
    { "title / description", "wstring_view", "", "主标题与可选多行描述" },
    { "type", "AlertType", "Info", "Info / Success / Warning / Error / Primary" },
    { "effect", "AlertEffect", "Light", "Light 浅底 / Dark 实心反白" },
    { "showIcon / center", "bool", "true / false", "显示语义图标 / 居中内容（关闭按钮仍贴右边缘）" },
    { "closable / autoDismiss", "bool", "false", "显示关闭按钮（支持键盘触发）/ 内置平滑淡出隐藏" },
    { "closeText / closeIcon", "wstring_view", "", "自定义关闭文本或图标名" },
    { "Alert(props, open, m)", "受控重载", "", "open 切为 false 时自动播放平滑淡出后再卸载" },
};

const ApiRow kAlertEvents[] = {
    { "onClose", "void()", "", "点击关闭按钮或键盘激活关闭时触发" },
};

const ApiRow kDrawerProps[] = {
    { "title", "wstring_view", "", "抽屉头部标题" },
    { "direction", "DrawerDirection", "Right", "Right / Left / Top / Bottom" },
    { "size / minSize / maxSize", "float", "380 / 0 / 0", "初始尺寸及拖拽上下限" },
    { "modal / showClose", "bool", "true", "模态遮罩 / 右上角关闭按钮" },
    { "closeOnClickModal / closeOnEsc", "bool", "true", "点遮罩关闭 / 按 Esc 关闭" },
    { "beforeClose", "bool()", "nullptr", "关闭前拦截（返回 false 阻止关闭）" },
    { "withHeader / headerDivider", "bool", "true", "标题栏开关与自定义头部下分隔线" },
    { "resizable", "bool", "false", "四向抽屉均可拖内边缘改宽或改高" },
    { "openDelay / closeDelay / destroyOnClose", "int / bool", "0 / false", "延时开合与关闭即卸载" },
    { "autoFocus / closeIconName", "bool / wstring_view", "true / 空", "自动聚焦与归还 / 自定义关闭图标" },
};

const ApiRow kDrawerEvents[] = {
    { "onClose", "void()", "", "关闭按钮、点击遮罩或按 Esc 触发" },
    { "onResizeStart / onResize / onResizeEnd", "void(float)", "", "拖拽调整尺寸过程中的实时回调" },
    { "onOpen / onOpened / onClosed", "void()", "", "抽屉挂载、滑入完成、滑出卸载回调" },
};

const ApiRow kDrawerSlots[] = {
    { "content / footer", "Slot", "", "自动滚动主体与固定底部操作栏" },
    { "header / titleContent", "Slot", "", "整块替换头部 / 仅替换标题文字" },
};

const ApiRow kLoadingProps[] = {
    { "text", "wstring_view", "", "转圈下方的说明文字（无障碍缺省读 locale().loading）" },
    { "lock", "bool", "true", "区域模式置子树 inert，全屏模式模态阻断键鼠与滚轮" },
    { "spinner / size / radius", "bool / float", "true / -1 / 0", "转圈开关、直径与区域圆角" },
    { "mask / spinnerName / spinnerColor", "Color / wstring_view", "", "遮罩底色、自定义旋转图标与颜色" },
    { "onClosed", "void()", "", "退场动画彻底结束后回调一次" },
};

const ApiRow kLoadingSlots[] = {
    { "content", "Slot", "", "被遮罩的区域内容；遮罩开合不丢内部状态，严格服从滚动裁剪" },
};

const ApiRow kMessageBoxProps[] = {
    { "kind", "MessageBoxKind", "Confirm", "Alert / Confirm / Prompt 三种形态" },
    { "type", "MessageBoxType", "Warning", "Info / Success / Warning / Error / Primary" },
    { "title / confirmText / cancelText", "wstring_view", "locale()", "空串自动回退 locale() 本地化文案" },
    { "message / messageContent", "wstring_view / Slot", "", "正文文本或自定义正文插槽" },
    { "danger / confirmButtonLoading / cancelButtonLoading", "bool", "false", "危险确认色与异步提交按钮加载态" },
    { "showClose / showConfirmButton / showCancelButton", "bool", "true", "控制关闭图标与底部按钮显示" },
    { "iconName / hideIcon / closeIconName", "wstring_view / bool", "", "自定义状态图标、隐藏图标、自定义关闭图标" },
    { "inputType / inputValue / inputPlaceholder", "枚举 / wstring_view", "", "Text / Password / Textarea（多行 Ctrl+Enter 提交）" },
    { "inputValidatorMessage / inputValidator / inputPattern", "回调 / 正则", "", "支持返回动态错误文案并高亮红框" },
    { "draggable / overflow / center / autofocus", "bool", "false / false / false / true", "标题拖动、越界拖动、居中与自动聚焦" },
    { "distinguishCancelAndClose / beforeClose", "bool / 回调", "", "区分取消与关闭出口，支持 confirm/cancel/close 拦截" },
};

const ApiRow kMessageBoxEvents[] = {
    { "onConfirm / onCancel / onClose", "回调", "", "确认、取消、关闭回调（Alert 未传 onCancel 自动回退 onConfirm）" },
    { "onOpen / onOpened / onClosed", "void()", "", "弹层生命周期回调" },
    { "showAlert / showConfirm / showPrompt", "命令式 API", "", "配合 FeedbackHost() 在任意回调一行呼出" },
};

const char* const kAlertTokens[] = { "color.primary.subtle", "color.success.subtle", "color.warning.subtle",
                                      "color.danger.subtle", "radius.lg", "space.md" };
const char* const kDrawerTokens[] = { "z.dialog", "color.mask", "dialog.padding", "dialog.title.height",
                                       "color.bg.card", "color.border.base" };
const char* const kDialogTokens[] = { "z.dialog", "color.mask", "dialog.width", "dialog.padding",
                                      "dialog.title.height", "radius.lg", "color.bg.card", "color.border.base" };
const char* const kMessageTokens[] = { "z.message", "message.padding", "message.gap", "message.duration", "radius.lg",
                                       "color.bg.card", "color.success", "color.warning", "color.danger" };
const char* const kTooltipTokens[] = { "z.tooltip", "motion.slow", "tooltip.bg", "tooltip.text", "tooltip.padding",
                                       "tooltip.radius", "space.xs", "font.size.xs" };
const char* const kPopoverTokens[] = { "z.dropdown", "radius.lg", "color.bg.card", "color.border.base", "space.md",
                                       "space.sm", "space.xs", "font.weight.semibold" };
const char* const kLoadingTokens[] = { "z.overlay", "color.primary", "color.bg.card", "color.text.secondary",
                                       "font.size.sm", "space.sm" };
const char* const kMessageBoxTokens[] = { "z.dialog", "dialog.width", "dialog.padding", "radius.lg", "color.bg.card",
                                          "color.border.base", "font.size.lg" };

}  // namespace

void RegisterFeedback(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "dialog", .group = "反馈", .title = "对话框",
        .desc = "窗口中央的浮层，支持模态/非模态、自定义头部、嵌套、拖动、限高滚动与完整生命周期。",
        .intro = "承接不可逆操作的二次确认或轻量短表单；打开时自动聚焦首控件，关闭后自动归还焦点。",
        .points = "模态与焦点：modal = true 时阻塞外部点击、限制 Tab 循环并自动聚焦/归还焦点\n"
                  "丰富形态：支持 fullscreen、center、alignCenter=false+top 以及非全屏长内容自动滚动\n"
                  "拖动交互：draggable 标题栏显示 Move 光标，支持 overflow 越界拖动与缩窗自动钳制\n"
                  "完整生命周期：beforeClose 拦截、destroyOnClose、openDelay/closeDelay 与 onOpen/onOpened/onClosed",
        .examples = kDialogExamples, .exampleCount = std::size(kDialogExamples),
        .props = kDialogProps, .propCount = std::size(kDialogProps),
        .events = kDialogEvents, .eventCount = std::size(kDialogEvents),
        .slots = kDialogSlots, .slotCount = std::size(kDialogSlots),
        .tokens = kDialogTokens, .tokenCount = std::size(kDialogTokens), .status = "完善" });

    out->push_back(DocSection{ .id = "message", .group = "反馈", .title = "消息提示",
        .desc = "6 方位轻提示，支持悬停暂停倒计时、朴素样式、分组计数徽章与命令式队列。",
        .intro = "轻量级全局操作反馈，不抢焦点；支持声明式 Message / MessageStack 与命令式 showMessage / toast* 双入口。",
        .points = "悬停暂停：pauseOnHover 默认开启，鼠标移入暂停自动关闭，移出按剩余时间继续\n"
                  "6 方位与朴素：支持上/下 × 左/中/右 6 个位置及 plain 朴素样式\n"
                  "分组与限额：grouping 合并同类消息并显示胶囊计数徽章，队列默认遵循 config().maxNotification\n"
                  "命令式门面：挂载 FeedbackHost() 后可在任意回调一行调用 toastSuccess / closeAllMessages",
        .examples = kMessageExamples, .exampleCount = std::size(kMessageExamples),
        .props = kMessageProps, .propCount = std::size(kMessageProps),
        .events = kMessageEvents, .eventCount = std::size(kMessageEvents),
        .tokens = kMessageTokens, .tokenCount = std::size(kMessageTokens), .status = "完善" });

    out->push_back(DocSection{ .id = "tooltip", .group = "反馈", .title = "文字提示",
        .desc = "支持 12 向定位、深浅主题、富内容插槽、延时开合与受控/聚焦触发的提示气泡。",
        .intro = "默认悬停 300ms 浮出并自动越界翻转箭头；需要复杂排版时可使用 content 富内容插槽与 enterable 移入续期。",
        .points = "完整 12 方位：Above/Below/Left/Right × Start/Center/End，越界自动翻转\n"
                  "富内容与换行：支持 content 插槽与纯文本 maxWidth 自动换行\n"
                  "交互可配：支持 Dark/Light、showAfter/hideAfter、enterable、triggerFocus 与受控 open",
        .examples = kTooltipExamples, .exampleCount = std::size(kTooltipExamples),
        .props = kTooltipProps, .propCount = std::size(kTooltipProps),
        .slots = kTooltipSlots, .slotCount = std::size(kTooltipSlots),
        .tokens = kTooltipTokens, .tokenCount = std::size(kTooltipTokens), .status = "完善" });

    out->push_back(DocSection{ .id = "popover", .group = "反馈", .title = "气泡卡片",
        .desc = "支持 Click / Hover / Focus / ContextMenu 四种触发方式与深浅主题的气泡面板。",
        .intro = "非模态浮出面板，可直接包裹标准 Button 作触发器并完整保留按钮按压态，点击外部或按 Esc 自动收起。",
        .points = "四种触发：Click / Hover / Focus / ContextMenu（右键），支持受控 open 与 disabled\n"
                  "无损触发器：捕获阶段不吞子按钮事件，标准 Button 按压与点击反馈完整保留\n"
                  "命令式收起：onReady 交付 hide 句柄，便于在面板内嵌确认/取消按钮",
        .examples = kPopoverExamples, .exampleCount = std::size(kPopoverExamples),
        .props = kPopoverProps, .propCount = std::size(kPopoverProps),
        .slots = kPopoverSlots, .slotCount = std::size(kPopoverSlots),
        .tokens = kPopoverTokens, .tokenCount = std::size(kPopoverTokens), .status = "完善" });

    out->push_back(DocSection{ .id = "alert", .group = "反馈", .title = "警告提示",
        .desc = "页内静态语义提示横幅，支持五种语义、深浅主题、插槽定制、键盘关闭与平滑淡出。",
        .intro = "用于在页面或表单区块内展示重要状态或前置告警，支持 Alert(props, open) 受控淡出与 autoDismiss 自管理关闭。",
        .points = "五档语义：Primary / Success / Info / Warning / Error，均支持 Light / Dark\n"
                  "居中不偏位：center = true 仅居中内容，右侧关闭按钮始终贴右边缘并支持键盘激活\n"
                  "平滑退场：内置淡出过渡，消除点击关闭时的突兀跳变",
        .examples = kAlertExamples, .exampleCount = std::size(kAlertExamples),
        .props = kAlertProps, .propCount = std::size(kAlertProps),
        .events = kAlertEvents, .eventCount = std::size(kAlertEvents),
        .tokens = kAlertTokens, .tokenCount = std::size(kAlertTokens), .status = "完善" });

    out->push_back(DocSection{ .id = "drawer", .group = "反馈", .title = "抽屉",
        .desc = "四向边缘滑出覆盖层，支持四向拖拽改尺寸、beforeClose 拦截、自定义头部与嵌套。",
        .intro = "拥有更大视口面积，适合详情查看、长表单配置与运维侧栏；内嵌滚动主体与固定底栏。",
        .points = "四向可缩放：Right/Left 拖宽（SizeWE）、Top/Bottom 拖高（SizeNS），带 onResize 系列回调\n"
                  "对齐 Dialog：支持 beforeClose、header/titleContent 插槽、openDelay/closeDelay 与生命周期事件\n"
                  "焦点完备：模态打开自动聚焦，关闭自动归还焦点",
        .examples = kDrawerExamples, .exampleCount = std::size(kDrawerExamples),
        .props = kDrawerProps, .propCount = std::size(kDrawerProps),
        .events = kDrawerEvents, .eventCount = std::size(kDrawerEvents),
        .slots = kDrawerSlots, .slotCount = std::size(kDrawerSlots),
        .tokens = kDrawerTokens, .tokenCount = std::size(kDrawerTokens), .status = "完善" });

    out->push_back(DocSection{ .id = "loading", .group = "反馈", .title = "加载遮罩",
        .desc = "区域惰性锁定或全屏遮罩，呼吸式有机转圈并支持自定义图标、颜色与收起回调。",
        .intro = "等价 v-loading：区域遮罩通过引擎 inert 惰性子树锁定交互，严格服从父滚动容器裁剪且零首帧延迟。",
        .points = "惰性锁定：lock = true 时同时阻断点击、悬停、滚轮与键盘焦点，绝不越界挡住外部控件\n"
                  "高定制性：支持 spinnerName、spinnerColor、mask、radius 与 onClosed 回调\n"
                  "按需出帧：绘制期贴合 VSync 续帧，离屏被裁剪后自动停止",
        .examples = kLoadingExamples, .exampleCount = std::size(kLoadingExamples),
        .props = kLoadingProps, .propCount = std::size(kLoadingProps),
        .slots = kLoadingSlots, .slotCount = std::size(kLoadingSlots),
        .tokens = kLoadingTokens, .tokenCount = std::size(kLoadingTokens), .status = "完善" });

    out->push_back(DocSection{ .id = "messagebox", .group = "反馈", .title = "消息框",
        .desc = "Alert / Confirm / Prompt 模态消息框，支持动态校验文案、多形态输入、异步加载与命令式呼出。",
        .intro = "等价 ElMessageBox：默认文案自动接入 Locale，支持声明式组件与 showAlert / showConfirm / showPrompt 命令式调用。",
        .points = "智能键盘：Prompt 自动聚焦输入框，单行 Enter 提交、多行 Textarea 按 Enter 换行 / Ctrl+Enter 提交\n"
                  "动态校验：inputValidatorMessage 返回具体错误文案并同步点亮输入框红框\n"
                  "高阶定制：支持 messageContent 插槽、confirmButtonLoading、draggable+overflow 与居中排版",
        .examples = kMessageBoxExamples, .exampleCount = std::size(kMessageBoxExamples),
        .props = kMessageBoxProps, .propCount = std::size(kMessageBoxProps),
        .events = kMessageBoxEvents, .eventCount = std::size(kMessageBoxEvents),
        .tokens = kMessageBoxTokens, .tokenCount = std::size(kMessageBoxTokens), .status = "完善" });
}

}  // namespace showcase
