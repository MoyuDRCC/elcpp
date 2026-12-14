// 工作台视图实现：左侧表格与右侧检查器共用一份过滤结果，避免重复扫描。
#include "views/workspace.h"

#include "ui/nav.h"
#include "ui/primitives.h"

#include <algorithm>

namespace demo {
namespace {

// 分页窗口：表格只持有当前页，行号在页内换算
struct PageWindow {
    int count = 1;
    int current = 1;
    size_t offset = 0;
    size_t rows = 0;
};

PageWindow ResolvePage(const AppState& st, const ServiceFilter& data) {
    PageWindow page;
    page.count = std::max(1, (int)((data.total + kServicePageSize - 1) / kServicePageSize));
    page.current = std::clamp(st.wsPage.get(), 1, page.count);
    page.offset = (size_t)(page.current - 1) * kServicePageSize;
    page.rows = data.total > page.offset ? std::min(kServicePageSize, data.total - page.offset) : 0;
    return page;
}

// KPI 指标带：四等分 + 1px 竖线分隔
void KpiBand(const AppState& st) {
    auto cell = [](const wchar_t* label, std::wstring value, const wchar_t* tagText, int tagType) {
        Column(Mod().growWeight(1.f).padding(18.f, 12.f).gapSize(4.f).justifyContent(Justify::Center), [&] {
            StyledText(label, makeFont(Tk::kFontSizeXs, 500), Tk::kColorTextSecondary);
            Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
                StyledText(value, makeFont(Tk::kFontSizeXl, 600), Tk::kColorTextPrimary);
                Tag({ .text = tagText, .type = tagType });
            });
        });
    };
    Row(Mod().fixedHeight(68.f).alignItems(Align::Stretch), [&] {
        cell(L"在线服务", L"3,334", L"+12.4%", 1);
        HairlineV();
        cell(L"重启中", L"3,333", L"滚动更新", 2);
        HairlineV();
        cell(L"已停止", L"3,333", L"待释放", 0);
        HairlineV();
        cell(L"目标负载阈值", std::to_wstring((int)st.loadTarget.get()) + L"%", L"自动调度", 4);
    });
}

// 紧凑工具条：筛选 + 密度开关 + 主动作
void Toolbar(const AppState& st) {
    static const std::vector<DropdownItem> kBatchOps = {
        { L"ping", L"心跳探测全部节点", L"activity" },
        { L"sync", L"下发最新配置快照", L"refresh" },
        { L"drain", L"启用灰度限流", L"shield-alert", false, true, true },
    };
    Row(Mod().fixedHeight(46.f).padding(16.f, 0.f).gapSize(10.f).alignItems(Align::Center), [&] {
        Input({ .value = st.searchQuery.get(),
                .placeholder = L"过滤服务名或区域（如 cn-east）...",
                .onChange = [q = st.searchQuery](std::wstring v) { q.set(std::move(v)); },
                .clearable = true,
                .prefixIcon = L"search" },
              Mod().fixedWidth(256.f));
        Select({ .value = st.statusFilter.get(),
                 .options = &StatusFilterOptions(),
                 .placeholder = L"状态筛选",
                 .onChange = [f = st.statusFilter](std::wstring v) { f.set(std::move(v)); } },
               Mod().fixedWidth(116.f));
        Row(Mod().gapSize(6.f).alignItems(Align::Center).padding(6.f, 0.f), [&] {
            Switch({ .checked = st.striped.peek(), .onChange = [z = st.striped](bool v) { z.set(v); } });
            StyledText(L"斑马纹", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        Box(Mod().growWeight(1.f));
        Dropdown({ .items = &kBatchOps,
                   .placement = Placement::BelowEnd,
                   .onCommand = [st](std::wstring key) {
                       if (key == L"ping") ShowToast(st, 1, L"已向 10,000 个节点广播心跳探测");
                       else if (key == L"sync") ShowToast(st, 0, L"配置快照已同步到全部节点");
                       else if (key == L"drain") OpenDialog(st, L"启用全集群灰度限流策略");
                   } },
                 [] {
                     Button({ .label = L"批量运维",
                              .size = ControlSize::Sm,
                              .iconName = L"chevron-down",
                              .iconRight = true });
                 });
        Button({ .label = L"发送通知",
                 .type = ButtonType::Primary,
                 .size = ControlSize::Sm,
                 .onClick = [st] { ShowToast(st, 1, L"已向 10,000 个节点广播心跳探测"); },
                 .iconName = L"bell",
                 .plain = true });
    });
}

// 表格 + 分页脚
void TablePanel(const AppState& st, const ServiceFilter& data) {
    const PageWindow page = ResolvePage(st, data);
    const size_t selId = st.selectedServiceId.get();
    int selectedRow = -1;
    for (size_t r = 0; r < page.rows; ++r) {
        if (ServiceIdAt(data, page.offset + r) == selId) {
            selectedRow = static_cast<int>(r);
            break;
        }
    }
    Table({ .columns = &ServiceColumns(),
            .rowCount = page.rows,
            .cellText = [&data, page](size_t row, size_t col) {
                return ServiceCell(ServiceIdAt(data, page.offset + row), col);
            },
            .striped = st.striped.get(),
            .onRowClick = [sel = st.selectedServiceId, &data, page](size_t row) {
                sel.set(ServiceIdAt(data, page.offset + row));
            },
            .scrollOffset = st.wsPageScroll.get(),
            .onScroll = [sc = st.wsPageScroll](float v) { sc.set(v); },
            .selectedRow = selectedRow },
          Mod().growWeight(1.f));
    HairlineH(Tk::kColorBorderLighter);
    Row(Mod().fixedHeight(48.f).padding(16.f, 0.f).gapSize(12.f).alignItems(Align::Center), [&] {
        Pagination({ .page = page.current,
                     .pageCount = page.count,
                     .total = data.total,
                     .onChange = [p = st.wsPage, sc = st.wsPageScroll](int next) {
                         p.set(next);
                         sc.set(0.f);  // 换页回到行体顶部
                     } });
        StyledText(L"每页 " + std::to_wstring(kServicePageSize) + L" 行", makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextPlaceholder);
    });
}

// 右侧检查器：选中节点的元信息与运行控制
void Inspector(const AppState& st) {
    const size_t id = st.selectedServiceId.get();
    const int kind = ServiceStatusKind(id);
    Scroll(ScrollProps{}, Mod().fixedWidth(kInspectorWidth), [&] {
        Column(Mod().padding(18.f, 16.f).gapSize(14.f), [&] {
            Column(Mod().gapSize(6.f), [&] {
                Row(Mod().alignItems(Align::Center).gapSize(8.f), [&] {
                    StyledText(ServiceName(id), makeFont(Tk::kFontSizeLg, 600), Tk::kColorTextPrimary,
                               Mod().growWeight(1.f));
                    Badge({ .count = (int)(id % 5) + 1, .child = [] {
                               Box(Mod().size(34.f, 26.f).padding(Edges{ 2.f, 4.f, 12.f, 2.f })
                                       .alignItems(Align::Center).justifyContent(Justify::Start),
                                   [] { Icon({ .size = 16.f, .color = Tk::kColorTextSecondary, .name = L"bell" }); });
                           } });
                });
                Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
                    Tag({ .text = kind == 0 ? L"运行中" : (kind == 1 ? L"重启中" : L"已停止"),
                          .type = kind == 0 ? 1 : (kind == 1 ? 2 : 3) });
                    Tag({ .text = ServiceRegion(id), .type = 0 });
                });
            });
            HairlineH(Tk::kColorBorderLighter);

            Column(Mod().gapSize(8.f), [&] {
                StyledText(L"实例规格", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary);
                auto metaRow = [](const wchar_t* key, std::wstring value) {
                    Row(Mod().justifyContent(Justify::SpaceBetween), [&] {
                        StyledText(key, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        StyledText(value, makeMono(12.f), Tk::kColorTextPrimary);
                    });
                };
                metaRow(L"副本数", std::to_wstring(2 + (id % 6)) + L" pods");
                metaRow(L"区域节点", ServiceRegion(id));
                metaRow(L"协议版本", L"HTTP/3 · QUIC");
            });
            HairlineH(Tk::kColorBorderLighter);

            Column(Mod().gapSize(12.f), [&] {
                StyledText(L"运行控制", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextSecondary);
                Row(Mod().justifyContent(Justify::SpaceBetween).alignItems(Align::Center), [&] {
                    StyledText(L"自动弹性伸缩", makeFont(Tk::kFontSizeBase), Tk::kColorTextRegular);
                    Switch({ .checked = st.autoScale.peek(), .onChange = [a = st.autoScale](bool v) { a.set(v); } });
                });
                Column(Mod().gapSize(6.f), [&] {
                    Row(Mod().justifyContent(Justify::SpaceBetween), [&] {
                        StyledText(L"目标 CPU 阈值", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        StyledText(std::to_wstring((int)st.loadTarget.get()) + L"%", makeMono(12.f),
                                   Tk::kColorPrimary);
                    });
                    Progress({ .percentage = st.loadTarget.get(),
                               .status = st.loadTarget.get() >= 85.f ? ProgressStatus::Warning : ProgressStatus::Normal,
                               .strokeWidth = 5.f,
                               .showText = false });
                    Slider({ .value = st.loadTarget.get(), .min = 10.f, .max = 95.f, .step = 1.f,
                             .onChange = [t = st.loadTarget](float v, float) { t.set(v); } });
                });
                Checkbox({ .checked = st.tracing.peek(),
                           .label = L"启用分布式链路追踪",
                           .onChange = [t = st.tracing](bool v) { t.set(v); } });
                Row(Mod().gapSize(14.f), [&] {
                    Radio({ .checked = st.alertChannel.peek() == 0,
                            .label = L"站内告警",
                            .onChange = [c = st.alertChannel] { c.set(0); } });
                    Radio({ .checked = st.alertChannel.peek() == 1,
                            .label = L"邮件告警",
                            .onChange = [c = st.alertChannel] { c.set(1); } });
                });
            });
            HairlineH(Tk::kColorBorderLighter);

            Column(Mod().gapSize(8.f), [&] {
                const size_t sel = id;
                Button({ .label = L"应用节点配置",
                         .type = ButtonType::Primary,
                         .block = true,
                         .onClick = [st, sel] { ShowToast(st, 1, L"已更新 " + ServiceName(sel) + L" 的运行参数"); },
                         .iconName = L"check" });
                Row(Mod().gapSize(8.f), [&] {
                    Button({ .label = L"重启",
                             .onClick = [st, sel] { ShowToast(st, 2, L"正在滚动重启 " + ServiceName(sel)); },
                             .iconName = L"refresh" },
                           Mod().growWeight(1.f));
                    Button({ .label = L"下线",
                             .type = ButtonType::Danger,
                             .onClick = [st, sel] { OpenDialog(st, L"下线并回收 " + ServiceName(sel)); },
                             .iconName = L"trash" },
                           Mod().growWeight(1.f));
                });
            });
        });
    });
}

// 设置行：标题 + 说明 + 右侧控件，底部 1px 分隔
void SettingRow(const wchar_t* title, const wchar_t* desc, Slot control) {
    Row(Mod().padding(0.f, 14.f).gapSize(20.f).alignItems(Align::Center), [&] {
        Column(Mod().growWeight(1.f).gapSize(2.f), [&] {
            StyledText(title, makeFont(Tk::kFontSizeBase, 500), Tk::kColorTextPrimary);
            StyledText(desc, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
        });
        if (control) control();
    });
    HairlineH(Tk::kColorBorderLighter);
}

// 配置中心：居中呼吸宽的设置流
void SettingsFlow(const AppState& st) {
    Scroll(ScrollProps{}, Mod().growWeight(1.f), [&] {
        Column(Mod().padding(32.f, 24.f).gapSize(20.f).maxSize(740.f, kInfinity), [&] {
            Column(Mod().gapSize(4.f), [] {
                StyledText(L"工作区与部署设置", makeFont(Tk::kFontSizeXl, 600), Tk::kColorTextPrimary);
                StyledText(L"去卡片化分隔线驱动的设置流，聚焦表单输入、实时校验与偏好控制。",
                           makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
            });
            HairlineH();

            Alert({ .title = L"修改访问密钥或阈值策略将在下一次心跳周期自动同步至全部边缘节点",
                    .type = AlertType::Info });
            StyledText(L"基本资料", makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextSecondary);
            const std::wstring nameError = st.workspaceName.get().empty() ? L"工作区名称不能为空" : L"";
            Form({ .labelWidth = 96.f, .labelAlign = Align::Start }, Mod(), [&] {
                FormItem({ .label = L"工作区名称", .error = nameError }, [&] {
                    Input({ .value = st.workspaceName.get(),
                            .placeholder = L"输入工作区标识",
                            .onChange = [n = st.workspaceName](std::wstring v) { n.set(std::move(v)); },
                            .clearable = true },
                          Mod().growWeight(1.f));
                });
                FormItem({ .label = L"访问密钥" }, [&] {
                    Input({ .value = st.apiSecret.get(),
                            .placeholder = L"请输入 API Secret",
                            .password = true,
                            .onChange = [s = st.apiSecret](std::wstring v) { s.set(std::move(v)); },
                            .showPassword = true,
                            .prefixIcon = L"key" },
                          Mod().growWeight(1.f));
                });
                FormItem({ .label = L"默认角色" }, [&] {
                    Select({ .value = st.role.get(),
                             .options = &RoleOptions(),
                             .filterable = true,
                             .placeholder = L"选择默认角色",
                             .onChange = [r = st.role](std::wstring v) { r.set(std::move(v)); },
                             .clearable = true },
                           Mod().growWeight(1.f));
                });
                FormItem({ .label = L"发布备注" }, [&] {
                    Input({ .value = st.notes.get(),
                            .placeholder = L"多行说明，完整支持中文 IME 与剪贴板",
                            .maxLength = 200,
                            .multiline = true,
                            .minLines = 3,
                            .maxLines = 6,
                            .onChange = [n = st.notes](std::wstring v) { n.set(std::move(v)); },
                            .showWordLimit = true },
                          Mod().growWeight(1.f));
                });
            });

            HairlineH();
            StyledText(L"运行偏好", makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextSecondary);
            Column(Mod(), [&] {
                SettingRow(L"自动弹性伸缩", L"当区域集群负载超过阈值时自动扩充边缘副本。", [&] {
                    Switch({ .checked = st.autoScale.peek(), .onChange = [a = st.autoScale](bool v) { a.set(v); } });
                });
                SettingRow(L"分布式链路追踪", L"采集全链路延迟指标并关联实时日志流。", [&] {
                    Checkbox({ .checked = st.tracing.peek(), .label = L"已启用",
                               .onChange = [t = st.tracing](bool v) { t.set(v); } });
                });
                SettingRow(L"告警推送通道", L"选择服务异常时的优先触达方式。", [&] {
                    Row(Mod().gapSize(16.f), [&] {
                        Radio({ .checked = st.alertChannel.peek() == 0, .label = L"站内消息",
                                .onChange = [c = st.alertChannel] { c.set(0); } });
                        Radio({ .checked = st.alertChannel.peek() == 1, .label = L"邮件摘要",
                                .onChange = [c = st.alertChannel] { c.set(1); } });
                    });
                });
                SettingRow(L"目标负载水位", L"拖动滑块调节自动扩容触发百分比。", [&] {
                    Row(Mod().fixedWidth(220.f).gapSize(10.f).alignItems(Align::Center), [&] {
                        Slider({ .value = st.loadTarget.get(), .min = 10.f, .max = 95.f, .step = 1.f,
                                 .onChange = [t = st.loadTarget](float v, float) { t.set(v); } },
                               Mod().growWeight(1.f));
                        StyledText(std::to_wstring((int)st.loadTarget.get()) + L"%", makeMono(12.f),
                                   Tk::kColorPrimary, Mod().fixedWidth(36.f), Align::End);
                    });
                });
            });

            Row(Mod().gapSize(10.f).justifyContent(Justify::End), [&] {
                Button({ .label = L"重置默认", .onClick = [st] {
                           st.workspaceName.set(L"elcpp-prod");
                           st.loadTarget.set(64.f);
                           ShowToast(st, 0, L"已恢复工作区默认配置");
                       } });
                Button({ .label = L"保存设置",
                         .type = ButtonType::Primary,
                         .onClick = [st] {
                             if (st.workspaceName.peek().empty()) {
                                 ShowToast(st, 3, L"保存失败：请填写工作区名称");
                             } else {
                                 ShowToast(st, 1, L"工作区设置已保存");
                             }
                         },
                         .iconName = L"check" });
            });
        });
    });
}

}  // namespace

ShellContent WorkspaceChrome(const AppState& st, const ServiceFilter& data) {
    const bool overview = st.wsTab.get() == 0;
    const std::wstring status = st.statusFilter.get();

    ShellContent content;
    content.drawerTitle = L"工作台";
    content.drawerBadge = L"Studio";
    content.drawerNav = [st, status, overview] {
        Scroll(ScrollProps{}, Mod().growWeight(1.f).padding(8.f, 6.f), [&] {
            Column(Mod().gapSize(2.f), [&] {
                DrawerGroupTitle(L"核心视图");
                DrawerNavItem(L"layers", L"服务总览", L"10k", overview, [t = st.wsTab] { t.set(0); });
                DrawerNavItem(L"settings", L"配置中心", L"", !overview, [t = st.wsTab] { t.set(1); });

                // 状态筛选只在总览页有意义，直接写回筛选值与页签
                DrawerGroupTitle(L"状态筛选");
                auto filterItem = [&](TokenId dot, const wchar_t* label, const wchar_t* count, const wchar_t* value) {
                    DrawerFilterItem(dot, label, count, overview && status == value,
                                     [st, value] {
                                         st.statusFilter.set(value);
                                         st.wsTab.set(0);
                                     });
                };
                filterItem(Tk::kColorPrimary, L"全部节点", L"10000", L"all");
                filterItem(Tk::kColorSuccess, L"运行中", L"3334", L"running");
                filterItem(Tk::kColorWarning, L"重启中", L"3333", L"restarting");
                filterItem(Tk::kColorDanger, L"已停止", L"3333", L"stopped");
            });
        });
    };
    content.breadcrumb = [st] {
        static const std::vector<BreadcrumbItem> kWsCrumb0 = { { L"工作台", L"layout-dashboard" }, { L"服务总览" } };
        static const std::vector<BreadcrumbItem> kWsCrumb1 = { { L"工作台", L"layout-dashboard" }, { L"配置中心" } };
        Breadcrumb({ .items = st.wsTab.get() == 0 ? &kWsCrumb0 : &kWsCrumb1,
                     .separatorIcon = L"chevron-right",
                     .onClick = [t = st.wsTab](size_t) { t.set(0); } });
    };
    const size_t total = data.total;
    content.titleActions = [st, total] {
        if (st.wsTab.get() == 0) Tag({ .text = std::to_wstring(total) + L" 节点", .type = 4 });
    };
    content.statusLeft = [st, total] {
        StyledText(L"当前选中 " + ServiceName(st.selectedServiceId.get()) + L"  ·  可见 " +
                       std::to_wstring(total) + L" / 10,000 行",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    };
    return content;
}

void WorkspaceCanvas(const AppState& st, const ServiceFilter& data) {
    if (st.wsTab.get() != 0) {
        SettingsFlow(st);
        return;
    }
    Column(Mod().growWeight(1.f), [&] {
        KpiBand(st);
        HairlineH();
        Toolbar(st);
        HairlineH();
        Row(Mod().growWeight(1.f).alignItems(Align::Stretch), [&] {
            Column(Mod().growWeight(1.f), [&] { TablePanel(st, data); });
            HairlineV();
            Inspector(st);
        });
    });
}

}  // namespace demo
