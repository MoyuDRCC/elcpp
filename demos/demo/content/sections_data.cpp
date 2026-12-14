// 组件规范 · 数据组：虚拟表格 / 分页 / 标签 / 徽标 / 卡片。
#include "content/catalog.h"
#include "content/demo_support.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

namespace showcase {
namespace {

// 受控集合的增删：展开 / 勾选回写时按 open 插入或删除
std::vector<std::wstring> withKey(std::vector<std::wstring> keys, const std::wstring& key, bool on) {
    const auto it = std::find(keys.begin(), keys.end(), key);
    if (on && it == keys.end()) keys.push_back(key);
    else if (!on && it != keys.end()) keys.erase(it);
    return keys;
}

std::vector<size_t> withRow(std::vector<size_t> rows, size_t row, bool on) {
    const auto it = std::find(rows.begin(), rows.end(), row);
    if (on && it == rows.end()) rows.push_back(row);
    else if (!on && it != rows.end()) rows.erase(it);
    return rows;
}

// 多选行 id 只有 ASCII 字符，逐字节搬成 UTF-8 交给 selectedIds（std::string）
std::string utf8Of(const std::wstring& text) {
    std::string out;
    out.reserve(text.size());
    for (wchar_t ch : text) out.push_back(static_cast<char>(ch));
    return out;
}

std::vector<std::string> utf8Ids(const std::vector<std::wstring>& ids) {
    std::vector<std::string> out;
    out.reserve(ids.size());
    for (const std::wstring& id : ids) out.push_back(utf8Of(id));
    return out;
}

// 勾选键拼成一行文案，空集合给占位
std::wstring joinKeys(const std::vector<std::wstring>& keys) {
    std::wstring out;
    for (const std::wstring& key : keys) {
        if (!out.empty()) out += L" / ";
        out += key;
    }
    return out.empty() ? L"（无）" : out;
}

// ---------------- 虚拟表格 ----------------

void demoTable() {
    auto picked = UseState(-1);
    std::wstring tip = L"50 行数据 · 斑马纹 · 点击行查看";
    if (picked.get() >= 0) tip = L"选中第 " + std::to_wstring(picked.get() + 1) + L" 行";
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Text(TextProps{ .content = tip, .color = Tk::kColorTextSecondary });
        Table({ .columns = &sampleColumns(), .rowCount = 50, .cellText = sampleCell, .striped = true,
                .onRowClick = [picked](size_t row) { picked.set(static_cast<int>(row)); } },
              Mod().fixedHeight(160.f));
    });
}

void demoTableScroll() {
    static const std::vector<TableColumn> kCols = {
        { L"服务节点", -1.f, 2.f, true },
        { L"运行状态", 110.f, 0.f, true, Align::Center },
        { L"操作", 96.f, 0.f, false, Align::End },
    };
    struct RowItem { std::wstring name; int state; };
    static const std::vector<RowItem> kSeed = {
        { L"api-gateway-01", 1 },
        { L"edge-proxy-02", 2 },
        { L"auth-worker-03", 1 },
        { L"metrics-sink-04", 3 },
    };
    auto sortCol = UseState(-1);
    auto sortOrd = UseState(SortOrder::None);

    std::vector<size_t> order = { 0, 1, 2, 3 };
    if (sortCol.get() >= 0 && sortOrd.get() != SortOrder::None) {
        const int sc = sortCol.get();
        const bool asc = sortOrd.get() == SortOrder::Asc;
        std::sort(order.begin(), order.end(), [sc, asc](size_t a, size_t b) {
            if (sc == 1) return asc ? (kSeed[a].state < kSeed[b].state) : (kSeed[a].state > kSeed[b].state);
            return asc ? (kSeed[a].name < kSeed[b].name) : (kSeed[a].name > kSeed[b].name);
        });
    }

    Table({ .columns = &kCols,
            .rowCount = order.size(),
            .cellText = [order](size_t r, size_t c) -> std::wstring {
                if (c == 0) return kSeed[order[r]].name;
                return L"";
            },
            .striped = true,
            .sortCol = sortCol.get(),
            .sortOrder = sortOrd.get(),
            .onSortChange = [sortCol, sortOrd](int col, SortOrder ord) {
                sortCol.set(col);
                sortOrd.set(ord);
            },
            .cellSlot = [order](size_t r, size_t c) -> bool {
                const RowItem& it = kSeed[order[r]];
                if (c == 1) {
                    Tag({ .text = it.state == 1 ? L"健康" : (it.state == 2 ? L"告警" : L"离线"),
                          .type = it.state == 1 ? 1 : (it.state == 2 ? 2 : 3) });
                    return true;
                }
                if (c == 2) {
                    Button({ .label = L"重启", .type = ButtonType::Text, .size = ControlSize::Sm });
                    return true;
                }
                return false;
            } },
          Mod().fixedHeight(168.f));
}

// 多选列：勾选框由 selection 列渲染，行 id 走 rowId，selectedIds 非空即受控
void demoTableSelection() {
    static const std::vector<TableColumn> kCols = {
        { .title = L"", .width = 44.f, .selection = true },
        { .title = L"服务名", .width = -1.f, .grow = 2.f },
        { .title = L"状态", .width = 96.f },
        { .title = L"实例", .width = 72.f },
    };
    auto selected = UseState<std::vector<std::string>>(std::vector<std::string>{ "svc-1", "svc-3" });
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        StyledText(L"已选 " + std::to_wstring(selected.get().size()) +
                       L" 行 · 每 5 行的最后一行禁选，表头全选只覆盖可选的 40 行",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Table({ .columns = &kCols,
                .rowCount = 50,
                .cellText = [](size_t row, size_t col) -> std::wstring {
                    if (col == 1) return L"edge-gateway-" + std::to_wstring(row + 1);
                    if (col == 2) return row % 3 == 0 ? L"运行中" : (row % 3 == 1 ? L"已停止" : L"重启中");
                    return std::to_wstring(2 + row % 5) + L" 个";
                },
                .rowId = [](size_t row) { return L"svc-" + std::to_wstring(row + 1); },
                .selectedIds = &selected.get(),
                .onSelectionChange = [selected](const std::vector<std::wstring>& ids) {
                    selected.set(utf8Ids(ids));
                },
                .isRowSelectable = [](size_t row) { return row % 5 != 4; } },
              Mod().fixedHeight(220.f));
    });
}

// 溢出提示：窄列里的长文本先省略，悬停满 600ms 再弹出完整内容
void demoTableOverflow() {
    static const std::vector<TableColumn> kCols = {
        { .title = L"服务名", .width = 150.f },
        { .title = L"变更说明", .width = 140.f },
        { .title = L"操作人", .width = -1.f, .grow = 1.f },
    };
    static const std::wstring kNotes[] = {
        L"灰度批次 3 升级到 v2.14.0，观察 30 分钟后放量到全量集群",
        L"回滚到 v2.13.6，修复连接池泄漏导致的超时",
        L"扩容 4 个副本，配合网关权重从 20% 提到 40%",
        L"例行巡检：清理镜像缓存与过期日志",
    };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        StyledText(L"column 宽度不够时长文本先省略，指针停在单元格上 600ms 弹出完整内容",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Table({ .columns = &kCols,
                .rowCount = std::size(kNotes),
                .cellText = [](size_t row, size_t col) -> std::wstring {
                    if (col == 0) return L"edge-gateway-" + std::to_wstring(row + 1);
                    if (col == 1) return kNotes[row];
                    return L"alice";
                },
                .showOverflowTooltip = true },
              Mod().fixedHeight(200.f));
    });
}

// 行样式：rowClassName 返回语义名，行底色与文字色随语义切换
void demoTableRowClass() {
    static const std::vector<TableColumn> kCols = {
        { .title = L"服务名", .width = -1.f, .grow = 2.f },
        { .title = L"状态", .width = 90.f },
        { .title = L"说明", .width = -1.f, .grow = 2.f },
    };
    static const wchar_t* const kClasses[] = { L"success", L"warning", L"danger", L"muted" };
    static const wchar_t* const kStates[] = { L"运行中", L"重启中", L"异常", L"已下线" };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        StyledText(L"success / warning / danger 给行底色，muted 只把文字降级；未知名字按默认行渲染",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Table({ .columns = &kCols,
                .rowCount = 8,
                .cellText = [](size_t row, size_t col) -> std::wstring {
                    if (col == 0) return L"edge-gateway-" + std::to_wstring(row + 1);
                    if (col == 1) return kStates[row % 4];
                    return L"最近一次健康检查结果见事件日志";
                },
                .rowClassName = [](size_t row) { return std::wstring(kClasses[row % 4]); } },
              Mod().fixedHeight(260.f));
    });
}

// 展开行：expand 列渲染箭头，展开内容由 expandSlot 在 expandHeight 内自绘
void demoTableExpand() {
    static const std::vector<TableColumn> kCols = {
        { .title = L"", .width = 36.f, .expand = true },
        { .title = L"服务名", .width = -1.f, .grow = 2.f },
        { .title = L"状态", .width = 96.f },
    };
    auto expanded = UseState<std::vector<size_t>>(std::vector<size_t>{ 0 });
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        StyledText(L"展开 " + std::to_wstring(expanded.get().size()) + L" 行 · 展开区高 120",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Table({ .columns = &kCols,
                .rowCount = 6,
                .cellText = [](size_t row, size_t col) -> std::wstring {
                    if (col == 1) return L"edge-gateway-" + std::to_wstring(row + 1);
                    return row % 2 == 0 ? L"运行中" : L"重启中";
                },
                .expandSlot = [](size_t row) {
                    Column(Mod().padding(16.f).gapSize(6.f), [&] {
                        StyledText(L"部署详情 · edge-gateway-" + std::to_wstring(row + 1),
                                   makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
                        StyledText(L"镜像 registry.internal/edge:" + std::to_wstring(2140 + row) + L" · 副本 " +
                                       std::to_wstring(2 + row % 5) + L" 个 · 更新于 2026-11-2" +
                                       std::to_wstring(row % 9),
                                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
                            Tag({ .text = L"灰度", .type = 2 });
                            Tag({ .text = L"健康检查通过", .type = 1 });
                        });
                    });
                    return true;
                },
                .expandedRows = &expanded.get(),
                .onExpandChange = [expanded](size_t row, bool open) {
                    expanded.set(withRow(expanded.peek(), row, open));
                },
                .expandHeight = 120.f },
              Mod().fixedHeight(320.f));
    });
}

// ---------------- 分页 ----------------

void demoPagination() {
    auto page = UseState(1);
    Pagination({ .page = page.get(), .pageCount = 24, .total = 2380,
                 .onChange = [page](int next) { page.set(next); } });
}

void demoPaginationCompact() {
    auto page = UseState(9);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Pagination({ .page = page.get(), .pageCount = 24, .showTotal = false, .compact = true,
                     .onChange = [page](int next) { page.set(next); } });
        Text(TextProps{ .content = L"窄容器里只保留翻页与第 X / Y 页",
                        .color = Tk::kColorTextSecondary });
    });
}

// 每页条数：pageSize + pageSizes 左侧出下拉，切条数后页码按新页数重算
void demoPaginationPageSize() {
    static const std::vector<int> kSizes = { 10, 20, 50 };
    auto page = UseState(1);
    auto size = UseState(20);
    const int pageCount = static_cast<int>((2380 + size.get() - 1) / size.get());
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Pagination({ .page = page.get(),
                     .pageCount = pageCount,
                     .total = 2380,
                     .onChange = [page](int next) { page.set(next); },
                     .pageSize = size.get(),
                     .pageSizes = &kSizes,
                     .onPageSizeChange = [page, size](int nextSize, int nextPage) {
                         size.set(nextSize);
                         page.set(nextPage);
                     } });
        StyledText(L"每页 " + std::to_wstring(size.get()) + L" 条 · 当前第 " + std::to_wstring(page.get()) + L" 页",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

// 跳页：jumper 在右侧给"前往 [n] 页"，回车提交并钳制到 1..pageCount
void demoPaginationJumper() {
    auto page = UseState(3);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Pagination({ .page = page.get(), .pageCount = 60, .total = 1200,
                     .onChange = [page](int next) { page.set(next); }, .jumper = true });
        StyledText(L"当前第 " + std::to_wstring(page.get()) + L" 页 · 输入越界页码会钳制到首尾",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

// 禁用：整块不可操作，翻页 / 条数 / 跳页一律置灰（紧凑形态同样禁用）
void demoPaginationDisabled() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Pagination({ .page = 2, .pageCount = 12, .total = 240, .disabled = true });
        Pagination({ .page = 2, .pageCount = 12, .total = 240, .showTotal = false, .compact = true,
                     .disabled = true });
        StyledText(L"disabled：翻页、每页条数与跳页输入都不响应", makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextPlaceholder);
    });
}

// 单页：默认仍渲染完整分页，hideOnSinglePage 时整条不渲染
void demoPaginationSinglePage() {
    const size_t total = 6;
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Pagination({ .page = 1, .pageCount = 1, .total = total });
        Pagination({ .page = 1, .pageCount = 1, .total = total, .hideOnSinglePage = true });
        StyledText(L"上一条只有一页仍然渲染，最后一条 hideOnSinglePage = true 不占位", makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextPlaceholder);
    });
}

// ---------------- 标签 ----------------

void demoTag() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Tag({ .text = L"默认" });
            Tag({ .text = L"成功", .type = 1 });
            Tag({ .text = L"警告", .type = 2 });
            Tag({ .text = L"危险", .type = 3 });
            Tag({ .text = L"信息", .type = 4 });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Tag({ .text = L"实心成功", .type = 1, .effect = TagEffect::Dark, .round = true });
            Tag({ .text = L"实心危险", .type = 3, .effect = TagEffect::Dark, .round = true });
            Tag({ .text = L"线框主题", .type = 4, .effect = TagEffect::Plain, .round = true });
            Tag({ .text = L"线框警告", .type = 2, .effect = TagEffect::Plain });
        });
    });
}

void demoTagClosable() {
    auto tags = UseState<std::vector<std::wstring>>({ L"cn-east-1", L"cn-north-2", L"ap-sg-1" });
    Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
        for (size_t i = 0; i < tags.get().size(); ++i) {
            const std::wstring label = tags.get()[i];
            Tag({ .text = label,
                  .type = 4,
                  .closable = true,
                  .onClose = [tags, label] {
                      std::vector<std::wstring> next;
                      for (const auto& t : tags.peek()) {
                          if (t != label) next.push_back(t);
                      }
                      tags.set(std::move(next));
                  } });
        }
        if (tags.get().empty()) StyledText(L"全部已移除", makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

// ---------------- 徽标 ----------------

void demoBadge() {
    Row(Mod().gapSize(36.f).padding(0.f, 6.f).alignItems(Align::Center), [&] {
        Badge({ .count = 5, .child = [] { Button({ .label = L"评论", .type = ButtonType::Text }); } });
        Badge({ .count = 120, .max = 99, .child = [] { Button({ .label = L"通知", .type = ButtonType::Text }); }, .type = 1 });
        Badge({ .child = [] { Button({ .label = L"插件", .type = ButtonType::Text }); }, .type = 2, .value = L"New" });
        Badge({ .dot = true, .child = [] { Icon({ .size = 18.f, .name = L"bell" }); } });
    });
}

// ---------------- 进度条 ----------------

void demoProgressLine() {
    auto pct = UseState(65.f);
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)).fixedWidth(360.f), [&] {
        Progress({ .percentage = pct.get() });
        Progress({ .percentage = 100.f, .status = ProgressStatus::Success });
        Progress({ .percentage = 78.f, .strokeWidth = 20.f, .textInside = true, .striped = true });
        Progress({ .type = ProgressType::Line, .showText = false, .indeterminate = true });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Button({ .label = L"-10%", .size = ControlSize::Sm,
                     .onClick = [pct] { pct.set(std::max(0.f, pct.peek() - 10.f)); } });
            Button({ .label = L"+10%", .size = ControlSize::Sm,
                     .onClick = [pct] { pct.set(std::min(100.f, pct.peek() + 10.f)); } });
        });
    });
}

void demoProgressCircle() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center), [&] {
        Progress({ .percentage = 68.f, .type = ProgressType::Circle, .width = 88.f });
        Progress({ .percentage = 100.f, .type = ProgressType::Circle, .status = ProgressStatus::Success, .width = 88.f });
        Progress({ .percentage = 82.f, .type = ProgressType::Dashboard, .status = ProgressStatus::Warning, .width = 96.f });
    });
}

// ---------------- 空状态 ----------------

void demoEmpty() {
    Empty({ .description = L"暂无匹配的部署记录", .iconName = L"inbox" },
          Mod().border(Tok::color(Tk::kColorBorderLighter), 1.f).radius(Tok::number(Tk::kRadiusMd)),
          [] { Button({ .label = L"创建部署", .type = ButtonType::Primary, .size = ControlSize::Sm }); });
}

// ---------------- 卡片 ----------------

void demoCard() {
    auto likes = UseState(0);
    Card({ .title = L"边缘节点",
           .extra = [likes] {
               Button({ .label = L"赞", .type = ButtonType::Text,
                        .onClick = [likes] { likes.set(likes.peek() + 1); },
                        .iconName = L"star" });
           },
           .hoverable = true },
         Mod().fixedWidth(320.f), [&] {
             Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                 StyledText(L"卡片内容区默认 padding 16，标题与操作区各占一侧。", makeFont(Tk::kFontSizeSm),
                            Tk::kColorTextSecondary, Mod(), Align::Start, 0);
                 StyledText(L"累计点赞 " + std::to_wstring(likes.get()) + L" 次", makeFont(Tk::kFontSizeXs),
                            Tk::kColorTextPlaceholder);
             });
         });
}

// 固定列 + 汇总行 + 树形数据：左侧列固定、右侧操作列固定，中间横向滚动
void demoTableFixed() {
    struct AdvRow {
        const wchar_t* name;
        const wchar_t* owner;
        const wchar_t* status;
        const wchar_t* region;
        const wchar_t* cost;
        int depth;
    };
    static const AdvRow kRows[] = {
        { L"全部服务", L"—", L"—", L"—", L"—", 0 },
        { L"edge-gateway", L"张伟", L"运行中", L"华东", L"12,400", 1 },
        { L"edge-cache", L"李娜", L"运行中", L"华北", L"8,600", 1 },
        { L"edge-waf", L"王强", L"已停止", L"华南", L"5,200", 1 },
        { L"数据平台", L"—", L"—", L"—", L"—", 0 },
        { L"data-sync", L"赵敏", L"运行中", L"华东", L"9,800", 1 },
        { L"data-warehouse", L"孙磊", L"重启中", L"华北", L"15,600", 1 },
        { L"运维工具", L"—", L"—", L"—", L"—", 0 },
        { L"ops-console", L"周涛", L"运行中", L"华南", L"3,900", 1 },
    };
    static const std::vector<TableColumn> kColumns = {
        { .title = L"服务", .width = 280.f, .fixed = TableFixed::Left, .resizable = true },
        { .title = L"负责人", .width = 140.f },
        { .title = L"状态", .width = 120.f },
        { .title = L"区域", .width = 120.f },
        { .title = L"月成本", .width = 160.f, .align = Align::End },
        { .title = L"操作", .width = 120.f, .fixed = TableFixed::Right },
    };
    static const TableTreeProps kTree = {
        .children = [](size_t row) {
            std::vector<size_t> out;
            const int depth = kRows[row].depth;
            for (size_t i = row + 1; i < std::size(kRows); ++i) {
                if (kRows[i].depth <= depth) break;
                if (kRows[i].depth == depth + 1) out.push_back(i);
            }
            return out;
        },
    };
    Table({ .columns = &kColumns,
            .rowCount = std::size(kRows),
            .cellText = [](size_t row, size_t col) -> std::wstring {
                const AdvRow& r = kRows[row];
                switch (col) {
                    case 0: return r.name;
                    case 1: return r.owner;
                    case 2: return r.status;
                    case 3: return r.region;
                    case 4: return r.cost;
                    default: return L"管理";
                }
            },
            .border = true,
            .showSummary = true,
            .summaryMethod = [](int col, const std::vector<size_t>&) -> std::wstring {
                if (col == 0) return L"合计（可见行）";
                if (col == 4) return L"55,500";
                return L"";
            },
            .treeProps = &kTree },
          Mod().fixedHeight(360.f));
}

// ---------------- 示例表 ----------------

const Example kTableExamples[] = {
    { "虚拟滚动与行选中", "只发射可视区行，行数只影响滚动距离；点击行把行号交给调用方。", demoTable, R"cpp(static const std::vector<TableColumn> kColumns = {
    { L"服务名", -1.f, 2.f },   // width < 0：按 grow 权重自适应
    { L"状态", 96.f, 0.f },     // width >= 0：固定像素宽
};
auto picked = UseState(-1);
Table({ .columns = &kColumns, .rowCount = 50, .striped = true,
        .cellText = [](size_t row, size_t col) {
            return col == 0 ? L"edge-gateway-" + std::to_wstring(row + 1) : L"运行中";
        },
        .onRowClick = [picked](size_t row) { picked.set(static_cast<int>(row)); } },
      Mod().fixedHeight(160.f));   // 高度决定可视行数
)cpp" },
    { "表头排序与自定义单元格插槽", "column.sortable 开启点击升降序，cellSlot 可直接嵌 Tag / Button。", demoTableScroll, R"cpp(static const std::vector<TableColumn> kCols = {
    { L"服务节点", -1.f, 2.f, true },
    { L"状态", 110.f, 0.f, true, Align::Center },
    { L"操作", 96.f, 0.f, false, Align::End },
};
Table({ .columns = &kCols, .rowCount = rows.size(), .sortCol = sortCol.get(), .sortOrder = sortOrd.get(),
        .onSortChange = [sortCol, sortOrd](int c, SortOrder o) { sortCol.set(c); sortOrd.set(o); },
        .cellSlot = [](size_t row, size_t col) {
            if (col == 1) { Tag({ .text = L"健康", .type = 1 }); return true; }
            if (col == 2) { Button({ .label = L"重启", .type = ButtonType::Text, .size = ControlSize::Sm }); return true; }
            return false;
        } },
      Mod().fixedHeight(168.f));
)cpp" },
    { "多选列与受控选中", "selection 列渲染勾选框，rowId 决定行 id；selectedIds 非空即受控，勾选结果只回调。", demoTableSelection,
      R"cpp(static const std::vector<TableColumn> kCols = {
    { .title = L"", .width = 44.f, .selection = true },   // 多选列（缺省宽 44）
    { .title = L"服务名", .width = -1.f, .grow = 2.f },
    { .title = L"状态", .width = 96.f },
};
auto selected = UseState<std::vector<std::string>>({ "svc-1", "svc-3" });   // 受控集合（UTF-8 行 id）
Table({ .columns = &kCols, .rowCount = 50,
        .rowId = [](size_t row) { return L"svc-" + std::to_wstring(row + 1); },
        .selectedIds = &selected.get(),                    // 非空即受控：只回调不回写
        .onSelectionChange = [selected](const std::vector<std::wstring>& ids) {
            selected.set(utf8Ids(ids));                    // 调用方回写选中集合
        },
        .isRowSelectable = [](size_t row) { return row % 5 != 4; } },   // 返回 false 渲染禁用框
      Mod().fixedHeight(220.f));
)cpp" },
    { "单元格溢出提示", "showOverflowTooltip 打开后，被省略的单元格悬停 600ms 弹出完整文本。", demoTableOverflow,
      R"cpp(static const std::vector<TableColumn> kCols = {
    { .title = L"服务名", .width = 150.f },     // 固定窄列
    { .title = L"变更说明", .width = 140.f },   // 长文本被省略
    { .title = L"操作人", .width = -1.f, .grow = 1.f },
};
static const std::wstring kNotes[] = { L"灰度批次 3 升级到 v2.14.0，观察 30 分钟后放量到全量集群",
                                       L"回滚到 v2.13.6，修复连接池泄漏导致的超时" };
Table({ .columns = &kCols, .rowCount = std::size(kNotes),
        .cellText = [](size_t row, size_t col) {
            if (col == 1) return kNotes[row];   // 超出列宽 → 省略号
            return col == 0 ? L"edge-gateway-" + std::to_wstring(row + 1) : L"alice";
        },
        .showOverflowTooltip = true },          // 悬停 600ms 弹提示
      Mod().fixedHeight(200.f));
)cpp" },
    { "语义行样式", "rowClassName 按行返回 danger / warning / success / muted，未知名字按默认行渲染。", demoTableRowClass,
      R"cpp(static const std::vector<TableColumn> kCols = {
    { .title = L"服务名", .width = -1.f, .grow = 2.f }, { .title = L"状态", .width = 90.f },
    { .title = L"说明", .width = -1.f, .grow = 2.f },
};
static const wchar_t* const kClasses[] = { L"success", L"warning", L"danger", L"muted" };
static const wchar_t* const kStates[] = { L"运行中", L"重启中", L"异常", L"已下线" };
Table({ .columns = &kCols, .rowCount = 8,
        .cellText = [](size_t row, size_t col) {
            if (col == 1) return std::wstring(kStates[row % 4]);
            return col == 0 ? L"edge-gateway-" + std::to_wstring(row + 1) : L"见事件日志";
        },
        .rowClassName = [](size_t row) { return std::wstring(kClasses[row % 4]); } },
      Mod().fixedHeight(260.f));
)cpp" },
    { "展开行", "expand 列渲染展开箭头；expandedRows 受控，内容由 expandSlot 在 expandHeight 内自绘。", demoTableExpand,
      R"cpp(static const std::vector<TableColumn> kCols = {
    { .title = L"", .width = 36.f, .expand = true },     // 展开列（缺省宽 36）
    { .title = L"服务名", .width = -1.f, .grow = 2.f },
    { .title = L"状态", .width = 96.f },
};
auto expanded = UseState<std::vector<size_t>>({ 0 });    // 受控展开行下标
Table({ .columns = &kCols, .rowCount = 6,
        .cellText = [](size_t row, size_t col) {
            return col == 1 ? L"edge-gateway-" + std::to_wstring(row + 1) : L"运行中";
        },
        .expandSlot = [](size_t row) {                   // 行内自绘展开区
            Column(Mod().padding(16.f), [&] {
                Text(TextProps{ .content = L"部署详情 · edge-gateway-" + std::to_wstring(row + 1) });
            });
            return true;                                 // false 表示该行没有展开内容
        },
        .expandedRows = &expanded.get(),
        .onExpandChange = [expanded](size_t row, bool open) { expanded.set(withRow(expanded.peek(), row, open)); },
        .expandHeight = 120.f },
      Mod().fixedHeight(320.f));
)cpp" },
    { "固定列、汇总与树形数据",
      "左右固定列不随横向滚动移动；汇总行固定在表尾；树形行按 children 展开。", demoTableFixed,
      R"cpp(static const std::vector<TableColumn> kColumns = {
    { .title = L"服务", .width = 220.f, .fixed = TableFixed::Left, .resizable = true },
    { .title = L"负责人", .width = 96.f },
    { .title = L"区域", .width = 96.f },
    { .title = L"月成本", .width = 110.f, .align = Align::End },
    { .title = L"操作", .width = 96.f, .fixed = TableFixed::Right },
};
static const TableTreeProps kTree = {
    .children = [](size_t row) { /* 返回直接子行下标 */ return std::vector<size_t>{}; },
};
Table({ .columns = &kColumns, .rowCount = rows.size(),
        .cellText = cellText,
        .border = true,
        .showSummary = true,
        .summaryMethod = [](int col, const std::vector<size_t>&) -> std::wstring {
            return col == 0 ? L"合计（可见行）" : L"";
        },
        .treeProps = &kTree },
      Mod().fixedHeight(360.f));
)cpp" },
};

const Example kPaginationExamples[] = {
    { "基础用法", "页码超过 7 页时按当前段折叠，首尾恒显示，边界翻页置灰。", demoPagination, R"cpp(auto page = UseState(1);
Pagination({ .page = page.get(), .pageCount = 24, .total = 2380,   // total > 0 才显示"共 N 条"
             .onChange = [page](int next) { page.set(next); } });
)cpp" },
    { "紧凑模式", "只保留上一页 / 第 X / Y 页 / 下一页，适合窄容器与工具栏。", demoPaginationCompact, R"cpp(auto page = UseState(9);
Pagination({ .page = page.get(), .pageCount = 24, .showTotal = false, .compact = true,
             .onChange = [page](int next) { page.set(next); } });
)cpp" },
    { "每页条数", "pageSize + pageSizes 在左侧出条数下拉，切换后按新条数重算并钳制页码。", demoPaginationPageSize,
      R"cpp(static const std::vector<int> kSizes = { 10, 20, 50 };
auto page = UseState(1);
auto size = UseState(20);
const int pageCount = static_cast<int>((2380 + size.get() - 1) / size.get());   // 总页数随条数重算
Pagination({ .page = page.get(), .pageCount = pageCount, .total = 2380,
             .onChange = [page](int next) { page.set(next); },
             .pageSize = size.get(),          // 当前每页条数（受控）
             .pageSizes = &kSizes,            // 下拉候选：非空且 pageSize > 0 才显示
             .onPageSizeChange = [page, size](int nextSize, int nextPage) {
                 size.set(nextSize);          // 第二参数是按新条数重算后的页码
                 page.set(nextPage);
             } });
)cpp" },
    { "跳页输入", "jumper 在右侧追加「前往 N 页」输入框，Enter 提交并钳制到 1..pageCount。", demoPaginationJumper,
      R"cpp(auto page = UseState(3);
Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
    Pagination({ .page = page.get(), .pageCount = 60, .total = 1200,
                 .onChange = [page](int next) { page.set(next); },
                 .jumper = true });   // 右侧「前往 N 页」输入，Enter 生效
    StyledText(L"当前第 " + std::to_wstring(page.get()) + L" 页", makeFont(Tk::kFontSizeXs),
               Tk::kColorTextPlaceholder);
});
)cpp" },
    { "禁用态", "disabled 让翻页、每页条数与跳页输入一起置灰，紧凑形态同样不可操作。", demoPaginationDisabled,
      R"cpp(Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
    Pagination({ .page = 2, .pageCount = 12, .total = 240, .disabled = true });
    Pagination({ .page = 2, .pageCount = 12, .total = 240, .showTotal = false,
                 .compact = true, .disabled = true });
    StyledText(L"disabled 只影响自己，不影响相邻分页", makeFont(Tk::kFontSizeXs),
               Tk::kColorTextPlaceholder);
});
)cpp" },
    { "单页隐藏", "hideOnSinglePage 在 pageCount <= 1 时整条不渲染，适合列表页只有一页数据的场景。",
      demoPaginationSinglePage,
      R"cpp(const size_t total = 6;   // 6 条数据 → pageCount = 1
Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
    Pagination({ .page = 1, .pageCount = 1, .total = total });                           // 仍渲染
    Pagination({ .page = 1, .pageCount = 1, .total = total, .hideOnSinglePage = true });  // 不渲染
    StyledText(L"前者保留完整分页，后者整条不占位", makeFont(Tk::kFontSizeXs),
               Tk::kColorTextPlaceholder);
});
)cpp" },
};

const Example kTagExamples[] = {
    { "语义色", "五种类型覆盖默认、成功、警告、危险与信息。", demoTag, R"cpp(Tag({ .text = L"成功", .type = 1 });
Tag({ .text = L"警告", .type = 2 });
Tag({ .text = L"信息", .type = 4 });
)cpp" },
    { "可关闭", "关闭图标只负责移除自己；数据由调用方持有（这里用 vector 演示）。", demoTagClosable, R"cpp(auto tags = UseState<std::vector<std::wstring>>({ L"cn-east-1", L"ap-sg-1" }));
for (const auto& name : tags.get()) {
    Tag({ .text = name, .type = 4, .closable = true,
          .onClose = [tags, name] { /* 从 tags 里删除 name */ } });
}
)cpp" },
};

const Example kBadgeExamples[] = {
    { "数字与圆点", "count 超过 max 时显示 max+；dot 只要提醒不要数字。", demoBadge, R"cpp(Badge({ .count = 5, .child = [] { Button({ .label = L"评论", .type = ButtonType::Text }); } });
Badge({ .count = 120, .max = 99, .child = [..] { ... } });   // 显示 99+
Badge({ .dot = true, .child = [] { Icon({ .size = 18.f, .name = L"bell" }); } });
)cpp" },
};

const Example kCardExamples[] = {
    { "标题与操作区", "extra 放在标题右侧；hoverable 让边框在悬停时转主色。", demoCard, R"cpp(auto likes = UseState(0);
Card({ .title = L"边缘节点",
       .extra = [likes] { Button({ .label = L"赞", .onClick = [likes] { likes.set(likes.peek() + 1); } }); },
       .hoverable = true },
     Mod().fixedWidth(320.f), [&] { Text(L"卡片内容"); });
)cpp" },
};

const Example kProgressExamples[] = {
    { "线形、条纹与不定进度", "支持百分比内嵌(textInside)、流光条纹(striped)与不确定态滚动(indeterminate)。", demoProgressLine,
      R"cpp(Progress({ .percentage = 65.f });
Progress({ .percentage = 100.f, .status = ProgressStatus::Success });
Progress({ .percentage = 78.f, .strokeWidth = 20.f, .textInside = true, .striped = true });
Progress({ .showText = false, .indeterminate = true });
)cpp" },
    { "环形与仪表盘", "ProgressType::Circle 绘 360° 圆环，Dashboard 绘 270° 底部开口仪表盘。", demoProgressCircle,
      R"cpp(Progress({ .percentage = 68.f, .type = ProgressType::Circle, .width = 88.f });
Progress({ .percentage = 82.f, .type = ProgressType::Dashboard, .status = ProgressStatus::Warning });
)cpp" },
};

const Example kEmptyExamples[] = {
    { "空状态与底部操作", "自定义内置矢量图标、说明文案与底部引导按钮槽位。", demoEmpty,
      R"cpp(Empty({ .description = L"暂无匹配的部署记录", .iconName = L"inbox" },
      Mod(), [] { Button({ .label = L"创建部署", .type = ButtonType::Primary, .size = ControlSize::Sm }); });
)cpp" },
};

// ---------------- API 表 ----------------

const ApiRow kTableProps[] = {
    { "columns", "const std::vector<TableColumn>*", "nullptr", "列定义；支持 width / grow / sortable / align" },
    { "columns[].selection", "bool", "false", "多选列：渲染行勾选框与表头全选（列宽缺省 44）" },
    { "columns[].expand", "bool", "false", "展开列：渲染展开箭头（列宽缺省 36）" },
    { "rowCount", "size_t", "0", "行数；为 0 时显示居中图标与 emptyText" },
    { "cellText", "function<std::wstring(size_t, size_t)>", "", "按行列现算单元格文本，缺省为空串" },
    { "cellSlot", "function<bool(size_t, size_t)>", "", "自定义单元格组件槽，返回 true 表示已自行发射" },
    { "rowHeight", "float", "-1", "行高，<= 0 取 table.row.height" },
    { "striped", "bool", "false", "奇数行垫 table.stripe" },
    { "selectedRow", "int", "-1", "当前高亮选中行下标，<0 表示不选中" },
    { "sortCol / sortOrder", "int / SortOrder", "-1 / None", "当前受控排序列下标与方向（None/Asc/Desc）" },
    { "scrollOffset", "float", "-1", ">= 0 受控；< 0 由组件内部维护" },
    { "emptyText", "wstring_view", "暂无数据", "空表占位文案" },
    { "rowId", "function<std::wstring(size_t)>", "", "多选行 id；缺省用行下标" },
    { "selectedIds", "const std::vector<std::string>*", "nullptr", "受控选中集合（行 id 的 UTF-8 形式）；非空时只回调 onSelectionChange" },
    { "isRowSelectable", "function<bool(size_t)>", "", "行是否可勾选；返回 false 渲染禁用框且不计入表头全选" },
    { "showOverflowTooltip", "bool", "false", "单元格文本被省略后悬停 600ms 弹出完整文本（普通文本列）" },
    { "rowClassName", "function<std::wstring(size_t)>", "", "行语义样式：danger / warning / success / muted，未知名字忽略" },
    { "expandSlot", "function<void(size_t)>", "", "展开行内容槽：在 expandHeight 高度内自绘该行内容" },
    { "expandedRows", "const std::vector<size_t>*", "nullptr", "受控展开行下标集合；非空时由调用方回写" },
    { "expandHeight", "float", "120", "展开行高度；<= 0 取 120" },
};

const ApiRow kTableEvents[] = {
    { "onRowClick", "void(size_t row)", "", "点击行；不挂此回调时行不消费指针事件，只保留悬停反馈" },
    { "onSortChange", "void(int col, SortOrder)", "", "点击 sortable 表头切换 None -> Asc -> Desc" },
    { "onScroll", "void(float offset)", "", "行体滚动偏移变化；受控模式下必须回写 scrollOffset" },
    { "onSelectionChange", "void(const vector<wstring>& ids)", "", "勾选变化（含表头全选）后的行 id 全量；受控时须回写 selectedIds" },
    { "onExpandChange", "void(size_t row, bool expanded)", "", "展开箭头点击；受控时须回写 expandedRows" },
};

const ApiRow kPaginationProps[] = {
    { "page", "int", "1", "当前页，1 起；越界时归一到 1..pageCount" },
    { "pageCount", "int", "1", "总页数，<= 0 时按 1 处理" },
    { "total", "size_t", "0", "总条数；> 0 且 showTotal 时左侧显示「共 N 条」" },
    { "showTotal", "bool", "true", "是否显示总数文本" },
    { "compact", "bool", "false", "紧凑模式：只留上一页 / 第 X / Y 页 / 下一页" },
    { "pageSize", "int", "0", "每页条数；> 0 且 pageSizes 非空时左侧显示条数下拉" },
    { "pageSizes", "const std::vector<int>*", "nullptr", "可选条数列表，如 { 10, 20, 50 }" },
    { "jumper", "bool", "false", "右侧「前往 N 页」输入，Enter 提交并钳制到 1..pageCount" },
    { "disabled", "bool", "false", "整块禁用：翻页、条数下拉与跳页都不响应" },
    { "hideOnSinglePage", "bool", "false", "pageCount <= 1 时整条不渲染" },
};

const ApiRow kPaginationEvents[] = {
    { "onChange", "void(int page)", "", "目标页（1 起）；由调用方回写 page" },
    { "onPageSizeChange", "void(int pageSize, int page)", "", "切换每页条数；第二参数为按新条数重算并钳制后的页码" },
};

const ApiRow kTagProps[] = {
    { "text", "wstring_view", "", "标签文本" },
    { "type", "int", "0", "0 默认 / 1 成功 / 2 警告 / 3 危险 / 4 信息" },
    { "effect", "TagEffect", "Light", "Light 浅底 / Dark 实心 / Plain 线框" },
    { "round", "bool", "false", "胶囊圆角样式" },
    { "closable", "bool", "false", "显示右侧关闭图标（命中区外扩到 icon.sm）" },
};

const ApiRow kBadgeProps[] = {
    { "count", "int", "0", "角标数字，0 不显示" },
    { "max", "int", "99", "超过后显示为 max+" },
    { "dot", "bool", "false", "只要红点不要数字" },
    { "type", "int", "0", "0 Danger / 1 Primary / 2 Success / 3 Warning / 4 Info" },
    { "value", "wstring_view", "", "非空时替代 count，适合显示 New / Beta" },
    { "child", "Slot", "", "被标注的元素；角标叠在其右上角，不参与布局" },
};

const ApiRow kProgressProps[] = {
    { "percentage", "float", "0", "进度百分比 [0, 100]" },
    { "type", "ProgressType", "Line", "Line 线形 / Circle 环形 / Dashboard 仪表盘" },
    { "status", "ProgressStatus", "Normal", "Normal / Success / Warning / Exception" },
    { "strokeWidth", "float", "-1", "线宽，<0 自动按 textInside 取 18 或默认 6" },
    { "width", "float", "108", "Circle / Dashboard 直径" },
    { "textInside", "bool", "false", "Line 模式将百分比嵌入进度条内" },
    { "striped", "bool", "false", "条纹流光动画" },
    { "indeterminate", "bool", "false", "不定长巡航动画" },
    { "format", "wstring_view", "", "自定义文案（替换百分比/状态图标）" },
};

const ApiRow kEmptyProps[] = {
    { "description", "wstring_view", "暂无数据", "居中提示文案" },
    { "iconName", "wstring_view", "inbox", "圆徽内展示的内置图标名" },
    { "imageSize", "float", "52", "图标徽章直径（DIP）" },
};

const ApiRow kCardProps[] = {
    { "title", "wstring_view", "", "标题区文本，高 44" },
    { "extra", "Slot", "", "标题右侧操作区" },
    { "shadow", "bool", "true", "两层柔和阴影" },
    { "hoverable", "bool", "false", "悬停时边框转主色" },
    { "padding", "float", "-1", "内容区内边距，<0 取 card.padding" },
    { "content", "Slot", "", "卡片主体" },
};

// ---------------- 关联 token ----------------

const char* const kTableTokens[] = { "table.header.height", "table.row.height", "table.cell.padding.x",
                                     "table.stripe", "table.border", "color.bg.page", "color.bg.hover",
                                     "color.border.lighter" };
const char* const kPaginationTokens[] = { "pagination.item.size", "pagination.item.gap", "radius.md",
                                          "color.primary", "color.text.onPrimary", "color.text.disabled",
                                          "color.bg.hover", "font.size.sm", "icon.sm" };
const char* const kTagTokens[] = { "tag.height", "tag.padding.x", "tag.radius", "color.bg.page" };
const char* const kBadgeTokens[] = { "badge.size", "color.danger", "color.text.onPrimary" };
const char* const kCardTokens[] = { "card.padding", "card.radius", "color.bg.card", "color.border.light" };
const char* const kProgressTokens[] = { "color.primary", "color.success", "color.warning", "color.danger",
                                        "color.border.light", "color.text.primary" };
const char* const kEmptyTokens[] = { "color.bg.hover", "color.bg.card", "color.border.light", "color.text.secondary" };

// ---------------- 树形控件 ----------------

// 部门 / 服务层级：基础树与过滤树共用
const std::vector<TreeNode>& orgTree() {
    static const std::vector<TreeNode> kData = {
        { L"edge", L"边缘平台", L"globe", {
            { L"edge-cdn", L"CDN 调度", L"cloud", {
                { L"edge-cdn-cn", L"cn-east-1", L"" },
                { L"edge-cdn-sg", L"ap-sg-1", L"" },
            } },
            { L"edge-waf", L"WAF 集群", L"shield" },
        } },
        { L"data", L"数据平台", L"database", {
            { L"data-etl", L"ETL 调度", L"" },
            { L"data-report", L"报表服务", L"" },
        } },
        { L"ops", L"运维工具", L"settings" },
    };
    return kData;
}

void demoTreeBasic() {
    auto picked = UseState<std::wstring>(L"");
    static const std::vector<std::wstring> kExpanded = { L"edge", L"edge-cdn" };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        const std::wstring tip = picked.get().empty() ? L"默认展开两层，点击任意节点切换当前节点"
                                                     : L"当前节点 key：" + picked.get();
        StyledText(tip, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        Tree({ .data = &orgTree(),
               .defaultExpandedKeys = &kExpanded,
               .highlightCurrent = true,
               .currentKey = picked.get(),
               .onCurrentChange = [picked](const std::wstring& key) { picked.set(key); } },
             Mod().fixedWidth(360.f));
    });
}

// 权限树：勾选树与半选统计共用，含一个 disabled 节点
const std::vector<TreeNode>& permTree() {
    static const std::vector<TreeNode> kData = {
        { L"ops", L"运维权限", L"shield", {
            { L"ops-deploy", L"发布部署", L"" },
            { L"ops-rollback", L"回滚", L"" },
            { L"ops-scale", L"扩缩容", L"" },
        } },
        { L"data", L"数据权限", L"database", {
            { L"data-read", L"只读查询", L"" },
            { L"data-export", L"导出", L"" },
        } },
        { L"audit", L"审计日志", L"list", {}, true },
    };
    return kData;
}

void demoTreeCheckbox() {
    auto full = UseState(-1);
    auto half = UseState(0);
    static const std::vector<std::wstring> kDefaultChecked = { L"ops-deploy", L"data-read" };
    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Start), [&] {
        Tree({ .data = &permTree(),
               .defaultCheckedKeys = &kDefaultChecked,
               .showCheckbox = true,
               .onCheckChange = [full, half](const std::vector<std::wstring>& checked,
                                             const std::vector<std::wstring>& halfChecked) {
                   full.set(static_cast<int>(checked.size()));
                   half.set(static_cast<int>(halfChecked.size()));
               } },
             Mod().fixedWidth(300.f));
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).fixedWidth(220.f), [&] {
            const std::wstring summary = full.get() < 0
                                             ? std::wstring(L"勾选任意节点，这里实时显示统计")
                                             : L"已选 " + std::to_wstring(full.get()) + L" 项 / 半选 " +
                                                   std::to_wstring(half.get()) + L" 项";
            StyledText(summary, makeFont(Tk::kFontSizeSm, 500), Tk::kColorTextPrimary);
            StyledText(L"勾选父节点连带整个子树，祖先按全选 / 半选自动重算；灰显节点不参与统计。",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
        });
    });
}

void demoTreeFilter() {
    auto query = UseState<std::wstring>(L"");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Input({ .value = query.get(),
                .placeholder = L"过滤节点（试试 data / cdn）",
                .onChange = [query](std::wstring v) { query.set(std::move(v)); },
                .clearable = true },
              Mod().fixedWidth(360.f));
        Tree({ .data = &orgTree(),
               .defaultExpandAll = true,
               .filterText = query.get(),
               .emptyText = L"没有匹配的节点" },
             Mod().fixedWidth(360.f));
    });
}

void demoTreeLazy() {
    auto loads = UseState(0);
    static const std::vector<TreeNode> kClusters = {
        { L"cluster-prod", L"生产集群（展开加载节点）", L"server" },
        { L"cluster-gray", L"灰度集群（展开加载节点）", L"server" },
    };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Tree({ .data = &kClusters,
               .lazy = true,
               .loadChildren = [loads](const TreeNode& node, std::vector<TreeNode>& out) {
                   for (int i = 1; i <= 3; ++i) {
                       const std::wstring suffix = std::to_wstring(i);
                       out.push_back(TreeNode{ node.key + L"-node" + suffix, L"节点 " + suffix, L"cpu" });
                   }
                   loads.set(loads.peek() + 1);
               } },
             Mod().fixedWidth(360.f));
        StyledText(L"loadChildren 已调用 " + std::to_wstring(loads.get()) + L" 次；同一节点只加载一次",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

// 拖拽示例：节点数据由组件外持有，落点由 onDrop 真正搬到新位置
const std::vector<TreeNode>& teamSeed() {
    static const std::vector<TreeNode> kSeed = {
        { L"front", L"前端组", L"package", {
            { L"fe-web", L"Web 控制台", L"" },
            { L"fe-doc", L"文档站", L"" },
        } },
        { L"back", L"后端组", L"server", {
            { L"be-api", L"API 服务", L"" },
            { L"be-job", L"定时任务", L"" },
        } },
        { L"qa", L"质量组", L"shield-check" },
    };
    return kSeed;
}

// 从树中取出节点（含子树）
bool detachNode(std::vector<TreeNode>& nodes, const std::wstring& key, TreeNode& out) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].key == key) {
            out = std::move(nodes[i]);
            nodes.erase(nodes.begin() + static_cast<ptrdiff_t>(i));
            return true;
        }
        if (detachNode(nodes[i].children, key, out)) return true;
    }
    return false;
}

// 把节点挂到目标的同级（Before / After）或子节点末尾（Inner）
bool attachNode(std::vector<TreeNode>& nodes, const std::wstring& key, TreeDropType type, TreeNode&& moved) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].key == key) {
            if (type == TreeDropType::Inner) {
                nodes[i].children.push_back(std::move(moved));
            } else {
                const size_t at = type == TreeDropType::Before ? i : i + 1;
                nodes.insert(nodes.begin() + static_cast<ptrdiff_t>(at), std::move(moved));
            }
            return true;
        }
        if (attachNode(nodes[i].children, key, type, std::move(moved))) return true;
    }
    return false;
}

void demoTreeDrag() {
    auto nodes = UseState<std::vector<TreeNode>>(teamSeed());
    auto last = UseState<std::wstring>(L"拖到行的上下 1/4 插入同级，中部放进目标子节点");
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Tree({ .data = &nodes.get(),
               .defaultExpandAll = true,
               .draggable = true,
               .onDrop = [nodes, last](const std::wstring& dragKey, const std::wstring& dropKey, TreeDropType type) {
                   std::vector<TreeNode> next = nodes.peek();
                   TreeNode moved;
                   if (!detachNode(next, dragKey, moved)) return;
                   if (!attachNode(next, dropKey, type, std::move(moved))) return;
                   nodes.set(std::move(next));
                   const wchar_t* where = type == TreeDropType::Before ? L"之前"
                                         : (type == TreeDropType::After ? L"之后" : L"内部");
                   last.set(L"把 " + dragKey + L" 移到 " + dropKey + L" " + where);
               } },
             Mod().fixedWidth(380.f));
        StyledText(last.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

const std::vector<TreeNode>& serviceTree() {
    static const std::vector<TreeNode> kData = {
        { L"svc-order", L"订单服务", L"package", {
            { L"order-prod", L"order-prod-01", L"" },
            { L"order-canary", L"order-canary-01", L"" },
        } },
        { L"svc-pay", L"支付服务", L"package", {
            { L"pay-prod", L"pay-prod-01", L"" },
            { L"pay-canary", L"pay-canary-01", L"" },
        } },
    };
    return kData;
}

void demoTreeSlot() {
    Tree({ .data = &serviceTree(),
           .defaultExpandAll = true,
           .nodeSlot = [](const TreeNode& node) {
               Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
                   StyledText(node.label, makeFont(Tk::kFontSizeSm), Tk::kColorTextPrimary);
                   const bool prod = node.key.find(L"prod") != std::wstring::npos;
                   Tag({ .text = prod ? L"生产" : L"灰度", .type = prod ? 1 : 2 });
               });
           } },
         Mod().fixedWidth(380.f));
}

// 受控展开与勾选：集合由外部 UseState 持有，用户操作只触发回调
void demoTreeControlled() {
    auto expanded = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"ops" });
    auto checked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{ L"ops-deploy", L"data-read" });
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        StyledText(L"外部持有：展开 " + std::to_wstring(expanded.get().size()) + L" 个 / 勾选 " +
                       std::to_wstring(checked.get().size()) + L" 项",
                   makeFont(Tk::kFontSizeSm, 500), Tk::kColorTextPrimary);
        Tree({ .data = &permTree(),
               .showCheckbox = true,
               .onExpand = [expanded](const TreeNode& node, bool open) {
                   expanded.set(withKey(expanded.peek(), node.key, open));
               },
               .onCheckChange = [checked](const std::vector<std::wstring>& full,
                                          const std::vector<std::wstring>&) { checked.set(full); },
               .expandedKeys = &expanded.get(),
               .checkedKeys = &checked.get() },
             Mod().fixedWidth(320.f));
        StyledText(L"受控时组件只回调不落库：不回写集合，展开与勾选会立刻弹回", makeFont(Tk::kFontSizeXs),
                   Tk::kColorTextPlaceholder);
    });
}

// 命令式：onReady 交付 TreeApi，按钮直接下发展开 / 勾选命令，再读回结果
void demoTreeImperative() {
    auto api = UseState<TreeProps::TreeApi>(TreeProps::TreeApi{});
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Tree({ .data = &permTree(),
               .showCheckbox = true,
               .onReady = [api](const TreeProps::TreeApi& handle) { api.set(handle); } },
             Mod().fixedWidth(320.f));
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Button({ .label = L"全部展开", .size = ControlSize::Sm,
                     .onClick = [api] { api.peek().expandAll(); } });
            Button({ .label = L"全部收起", .size = ControlSize::Sm,
                     .onClick = [api] { api.peek().collapseAll(); } });
            Button({ .label = L"选中前 3 项", .size = ControlSize::Sm,
                     .onClick = [api] {
                         api.peek().setCheckedKeys({ L"ops-deploy", L"ops-rollback", L"ops-scale" });
                     } });
        });
        // getCheckedKeys 读的是本帧生效集合：放在 Tree 之后组合才能拿到刚下发的结果
        const TreeProps::TreeApi& handle = api.get();
        StyledText(handle.getCheckedKeys ? L"getCheckedKeys：" + joinKeys(handle.getCheckedKeys()) : L"",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

// 声明式一次性全展开：只在置 true 的那次组合展开，之后手工收起不会被重置
void demoTreeExpandAllOnce() {
    auto once = UseState(false);
    static const std::vector<std::wstring> kSeed = { L"edge" };
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center), [&] {
            Button({ .label = L"一次性全展开", .size = ControlSize::Sm, .onClick = [once] { once.set(true); } });
            Button({ .label = L"复位为 false", .size = ControlSize::Sm, .onClick = [once] { once.set(false); } });
        });
        Tree({ .data = &orgTree(), .defaultExpandedKeys = &kSeed, .expandAllOnce = once.get() },
             Mod().fixedWidth(360.f));
        StyledText(once.get() ? L"expandAllOnce = true：那一帧展开全部，手工收起后不会被重置"
                              : L"expandAllOnce = false：首帧只展开 defaultExpandedKeys 里的 edge",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
    });
}

// ---------------- 示例表 ----------------

const Example kTreeExamples[] = {
    { "基础层级与当前节点", "任意深度嵌套；箭头只切展开，点击行切当前节点并高亮。", demoTreeBasic,
      R"cpp(static const std::vector<std::wstring> kExpanded = { L"edge", L"edge-cdn" };
auto picked = UseState<std::wstring>(L"");
Tree({ .data = &orgTree(),                    // 节点数据即模型
       .defaultExpandedKeys = &kExpanded,     // 只在首次挂载生效
       .highlightCurrent = true,
       .currentKey = picked.get(),
       .onCurrentChange = [picked](const std::wstring& key) { picked.set(key); } },
     Mod().fixedWidth(360.f));                // 行高取 control.height.sm
)cpp" },
    { "勾选与半选", "父子联动推导三态，disabled 节点与禁用子树不参与统计。", demoTreeCheckbox,
      R"cpp(auto full = UseState(0);
auto half = UseState(0);
Tree({ .data = &permTree(),
       .defaultCheckedKeys = &kDefaultChecked,   // 首帧勾选
       .showCheckbox = true,
       .onCheckChange = [full, half](const std::vector<std::wstring>& checked,
                                     const std::vector<std::wstring>& halfChecked) {
           full.set(static_cast<int>(checked.size()));   // 完全选中
           half.set(static_cast<int>(halfChecked.size()));  // 半选父节点
       } },
     Mod().fixedWidth(300.f));
)cpp" },
    { "过滤命中路径", "filterText 只保留命中节点与祖先，并自动展开命中路径。", demoTreeFilter,
      R"cpp(auto query = UseState<std::wstring>(L"");
Input({ .value = query.get(), .placeholder = L"过滤节点（试试 data / cdn）",
        .onChange = [query](std::wstring v) { query.set(std::move(v)); }, .clearable = true },
      Mod().fixedWidth(360.f));
Tree({ .data = &orgTree(),
       .defaultExpandAll = true,
       .filterText = query.get(),          // 清空后恢复手工展开状态
       .emptyText = L"没有匹配的节点" },
     Mod().fixedWidth(360.f));
)cpp" },
    { "懒加载子节点", "lazy 节点的子节点在首次展开时才加载，结果按节点 key 缓存。", demoTreeLazy,
      R"cpp(auto loads = UseState(0);
Tree({ .data = &kClusters(),
       .lazy = true,                   // 无 children 且非 isLeaf 才走回调
       .loadChildren = [loads](const TreeNode& node, std::vector<TreeNode>& out) {
           for (int i = 1; i <= 3; ++i) {
               const std::wstring suffix = std::to_wstring(i);
               out.push_back(TreeNode{ node.key + L"-node" + suffix, L"节点 " + suffix });
           }
           loads.set(loads.peek() + 1);
       } },
     Mod().fixedWidth(360.f));
)cpp" },
    { "拖拽调整层级", "上 / 下 1/4 插入同级，中部放进目标子节点；数据移动由 onDrop 完成。", demoTreeDrag,
      R"cpp(auto nodes = UseState<std::vector<TreeNode>>(teamSeed());
Tree({ .data = &nodes.get(),
       .defaultExpandAll = true,
       .draggable = true,
       .onDrop = [nodes](const std::wstring& dragKey, const std::wstring& dropKey, TreeDropType type) {
           std::vector<TreeNode> next = nodes.peek();
           TreeNode moved;
           if (!detachNode(next, dragKey, moved)) return;   // 取出被拖节点
           if (!attachNode(next, dropKey, type, std::move(moved))) return;
           nodes.set(std::move(next));                     // 真正搬家
       } },
     Mod().fixedWidth(380.f));
)cpp" },
    { "自定义节点内容", "nodeSlot 替代默认的图标与文本，可放标签、状态等信息。", demoTreeSlot,
      R"cpp(Tree({ .data = &serviceTree(),
       .defaultExpandAll = true,
       .nodeSlot = [](const TreeNode& node) {
           Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
               StyledText(node.label, makeFont(Tk::kFontSizeSm), Tk::kColorTextPrimary);
               const bool prod = node.key.find(L"prod") != std::wstring::npos;
               Tag({ .text = prod ? L"生产" : L"灰度", .type = prod ? 1 : 2 });
           });
       } },
     Mod().fixedWidth(380.f));
)cpp" },
    { "受控展开与勾选", "expandedKeys / checkedKeys 非空即受控：组件只回调，集合由调用方回写。", demoTreeControlled,
      R"cpp(auto expanded = UseState<std::vector<std::wstring>>({ L"ops" });
auto checked = UseState<std::vector<std::wstring>>({ L"ops-deploy", L"data-read" });
Tree({ .data = &permTree(),
       .showCheckbox = true,
       .onExpand = [expanded](const TreeNode& node, bool open) {
           expanded.set(withKey(expanded.peek(), node.key, open));   // 回写展开集合
       },
       .onCheckChange = [checked](const std::vector<std::wstring>& full,
                                  const std::vector<std::wstring>&) {
           checked.set(full);               // 回写完全选中的键
       },
       .expandedKeys = &expanded.get(),     // 非空即受控
       .checkedKeys = &checked.get() },
     Mod().fixedWidth(320.f));
)cpp" },
    { "命令式操作", "onReady 交付 TreeApi：expandAll / collapseAll / setCheckedKeys，get* 读当前生效集合。",
      demoTreeImperative,
      R"cpp(auto api = UseState<TreeProps::TreeApi>(TreeProps::TreeApi{});
Tree({ .data = &permTree(), .showCheckbox = true,
       .onReady = [api](const TreeProps::TreeApi& handle) { api.set(handle); } },   // 只交付一次
     Mod().fixedWidth(320.f));
Button({ .label = L"全部展开", .onClick = [api] { api.peek().expandAll(); } });
Button({ .label = L"全部收起", .onClick = [api] { api.peek().collapseAll(); } });
Button({ .label = L"选中前 3 项", .onClick = [api] {
    api.peek().setCheckedKeys({ L"ops-deploy", L"ops-rollback", L"ops-scale" });
} });
StyledText(L"getCheckedKeys：" + joinKeys(api.get().getCheckedKeys()), makeFont(Tk::kFontSizeXs),
           Tk::kColorTextPlaceholder);   // get* 读本帧生效集合，放在 Tree 之后组合
)cpp" },
    { "一次性全展开", "expandAllOnce 只在置 true 的那次组合展开全部节点，之后交回内部状态。", demoTreeExpandAllOnce,
      R"cpp(auto once = UseState(false);
static const std::vector<std::wstring> kSeed = { L"edge" };
Button({ .label = L"一次性全展开", .onClick = [once] { once.set(true); } });
Button({ .label = L"复位为 false", .onClick = [once] { once.set(false); } });
Tree({ .data = &orgTree(),
       .defaultExpandedKeys = &kSeed,   // 首帧只展开 edge
       .expandAllOnce = once.get() },   // true 的那一帧展开全部，再手工收起不会被重置
     Mod().fixedWidth(360.f));
)cpp" },
};

// ---------------- API 表 ----------------

const ApiRow kTreeProps[] = {
    { "data", "const std::vector<TreeNode>*", "nullptr", "节点数据；children 为空且非 isLeaf 时按可懒加载处理" },
    { "defaultExpandedKeys", "const std::vector<std::wstring>*", "nullptr", "初始展开键，只在首次挂载生效" },
    { "defaultCheckedKeys", "const std::vector<std::wstring>*", "nullptr", "初始勾选键，首帧生效（非严格模式连子树）" },
    { "defaultExpandAll", "bool", "false", "首次挂载展开全部节点" },
    { "showCheckbox", "bool", "false", "显示三态勾选框并启用父子联动" },
    { "checkStrictly", "bool", "false", "父子不联动，只切当前节点" },
    { "checkOnClickNode", "bool", "false", "点击整行即切换勾选" },
    { "expandOnClickNode", "bool", "true", "点击整行切换展开；箭头始终只切展开" },
    { "accordion", "bool", "false", "同级只保留一个展开" },
    { "indent", "float", "18", "每层缩进（作用于行内容左侧）" },
    { "highlightCurrent", "bool", "false", "高亮当前节点：浅主色底 + 主色文字" },
    { "currentKey", "wstring_view", "", "非空时作为当前节点键，覆盖内部点击结果" },
    { "filterText", "wstring_view", "", "非空时只显示命中节点与其祖先，并展开命中路径" },
    { "filterMethod", "function<bool(const TreeNode&, wstring_view)>", "", "自定义匹配；缺省按标签不区分大小写子串" },
    { "lazy", "bool", "false", "首次展开时才向 loadChildren 取子节点" },
    { "loadChildren", "function<void(const TreeNode&, std::vector<TreeNode>&)>", "", "懒加载回调，结果按节点 key 缓存" },
    { "draggable", "bool", "false", "开启行拖拽，位移超过 4 DIP 才生效" },
    { "allowDrag / allowDrop", "function<bool(...)>", "", "逐级过滤可拖节点与落点（Before / After / Inner）" },
    { "emptyText", "wstring_view", "暂无数据", "无可见节点时的居中占位文案" },
    { "nodeSlot", "function<void(const TreeNode&)>", "", "自定义节点内容，替代默认的图标 + 文本" },
    { "expandedKeys", "const std::vector<std::wstring>*", "nullptr", "受控展开集合；非空时用户操作只触发 onExpand，由调用方回写" },
    { "checkedKeys", "const std::vector<std::wstring>*", "nullptr", "受控勾选集合；非空时只触发 onCheckChange，由调用方回写" },
    { "expandAllOnce", "bool", "false", "置 true 的那次组合展开全部节点，之后交回内部状态" },
    { "onReady", "function<void(const TreeApi&)>", "", "首次挂载交付命令句柄：set/get 展开与勾选、expandAll / collapseAll" },
};

const ApiRow kTreeEvents[] = {
    { "onNodeClick", "void(const TreeNode&)", "", "点击节点文本区；disabled 行不触发" },
    { "onExpand", "void(const TreeNode&, bool expanded)", "", "展开 / 收起，第二参数为操作后的状态" },
    { "onCheckChange", "void(const vector<wstring>& checked, const vector<wstring>& halfChecked)", "", "完全选中与半选父节点的键表（数据顺序）" },
    { "onCurrentChange", "void(const wstring& key)", "", "点击行改变当前节点；由调用方回写 currentKey" },
    { "onDrop", "void(const wstring& dragKey, const wstring& dropKey, TreeDropType)", "", "落在合法目标上触发，数据移动由调用方完成" },
};

const char* const kTreeTokens[] = { "control.height.sm", "radius.sm", "color.bg.hover", "color.primary.subtle",
                                    "color.primary", "color.text.regular", "color.text.disabled",
                                    "color.text.placeholder", "color.border.base", "checkbox.size",
                                    "checkbox.radius", "focus.ring.width" };

}  // namespace

void RegisterData(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "table", .group = "数据", .title = "虚拟表格",
        .desc = "虚拟滚动表格：支持表头升降序排序、多选、展开行、自定义单元格插槽与空状态兜底。",
        .intro = "按可视区上下各一行缓冲做虚拟渲染，万行数据也能恒定帧耗时；支持表头排序与按列注入交互组件。",
        .points = "等高行体：统一 rowHeight 是虚拟滚动准确计算的前提\n"
                  "表头排序：sortable 列点击触发 None -> Asc -> Desc 切换\n"
                  "组件插槽：cellSlot 可向指定列直接嵌入 Tag / Button 等组件\n"
                  "多选与展开：selection / expand 列各自渲染勾选框与箭头，selectedIds / expandedRows 非空即受控\n"
                  "受控偏移：scrollOffset >= 0 时须在 onScroll 回写",
        .examples = kTableExamples, .exampleCount = std::size(kTableExamples),
        .props = kTableProps, .propCount = std::size(kTableProps),
        .events = kTableEvents, .eventCount = std::size(kTableEvents),
        .tokens = kTableTokens, .tokenCount = std::size(kTableTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "pagination", .group = "数据", .title = "分页",
        .desc = "受控分页条：页码按当前段折叠，边界翻页置灰，支持每页条数、跳页、禁用与紧凑模式。",
        .intro = "受控页码指示器，超过 7 页自动折叠中间段并保留首尾页码，窄容器支持 compact 模式。",
        .points = "页码归一：越界页码自动钳制到 1..pageCount\n"
                  "紧凑形态：工具栏或窄栏可用 compact 隐藏页码序列\n"
                  "条数与跳页：pageSizes 非空才出条数下拉，jumper 打开\"前往 N 页\"输入",
        .examples = kPaginationExamples, .exampleCount = std::size(kPaginationExamples),
        .props = kPaginationProps, .propCount = std::size(kPaginationProps),
        .events = kPaginationEvents, .eventCount = std::size(kPaginationEvents),
        .tokens = kPaginationTokens, .tokenCount = std::size(kPaginationTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "tag", .group = "数据", .title = "标签",
        .desc = "标注分类、状态或可移除筛选项，支持 Light / Dark / Plain 主题与胶囊圆角。",
        .intro = "轻量静态状态与分类标签，支持五种语义色、三种主题变体及可关闭按钮。",
        .points = "主题变体：effect 控制浅底 / 实心 / 线框三种对比度\n关闭热区：关闭图标命中区自动外扩到 icon.sm",
        .examples = kTagExamples, .exampleCount = std::size(kTagExamples),
        .props = kTagProps, .propCount = std::size(kTagProps),
        .tokens = kTagTokens, .tokenCount = std::size(kTagTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "badge", .group = "数据", .title = "徽标",
        .desc = "数字、文本或圆点角标，叠在被标注元素的右上角。",
        .intro = "叠加在目标元素右上角的角标，支持多语义底色与自定义文本标签，不改变目标节点占位。",
        .points = "阈值折叠：超过 max 自动显示为 max+\n小红点与文案：dot 显示红点，value 支持显示 New 等短字",
        .examples = kBadgeExamples, .exampleCount = std::size(kBadgeExamples),
        .props = kBadgeProps, .propCount = std::size(kBadgeProps),
        .tokens = kBadgeTokens, .tokenCount = std::size(kBadgeTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "progress", .group = "数据", .title = "进度条",
        .desc = "线形、环形与仪表盘进度展示，支持百分比内嵌、条纹流光与不定态动画。",
        .intro = "统一覆盖静态进度、不定巡航加载（indeterminate）与仪表盘式量化占比显示。",
        .points = "三种形态：Line / Circle(360°) / Dashboard(270°)\n语义状态：Success / Warning / Exception 自动切换色彩与完成图标",
        .examples = kProgressExamples, .exampleCount = std::size(kProgressExamples),
        .props = kProgressProps, .propCount = std::size(kProgressProps),
        .tokens = kProgressTokens, .tokenCount = std::size(kProgressTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "empty", .group = "数据", .title = "空状态",
        .desc = "当列表、表格或搜索结果为空时展示的居中占位引导视图。",
        .intro = "通过双层图标圆徽、说明文字和可选操作按钮槽位，为空白区域提供清晰视觉锚点。",
        .points = "居中填充：适合放到定高/自适应空白容器内\n操作引导：footer 可附带「创建」或「重置筛选」按钮",
        .examples = kEmptyExamples, .exampleCount = std::size(kEmptyExamples),
        .props = kEmptyProps, .propCount = std::size(kEmptyProps),
        .tokens = kEmptyTokens, .tokenCount = std::size(kEmptyTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "card", .group = "数据", .title = "卡片",
        .desc = "带标题与操作区的容器，可开阴影与悬停反馈。",
        .intro = "用于收拢独立操作语义的信息分组；常规页面层级优先使用 1px 分割线。",
        .points = "克制使用：同屏少用重卡片，优先 1px 分割线分组\n禁止嵌套：卡片内部不再嵌套卡片",
        .examples = kCardExamples, .exampleCount = std::size(kCardExamples),
        .props = kCardProps, .propCount = std::size(kCardProps),
        .tokens = kCardTokens, .tokenCount = std::size(kCardTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "tree", .group = "数据", .title = "树形控件",
        .desc = "层级数据的展开、勾选、过滤、懒加载与拖拽，支持受控集合、命令式句柄、自定义节点内容与键盘导航。",
        .intro = "节点数据即模型：展开、勾选与懒加载结果默认由组件内部维护，通过回调交给调用方；"
                 "expandedKeys / checkedKeys 非空时集合改由调用方持有，命令式操作走 onReady 交付的 TreeApi。"
                 "适合部门层级、权限树、文件目录等需要任意深度的场景。",
        .points = "三态勾选：非严格模式下父节点按子树推导全选 / 半选，disabled 子树不参与\n"
                  "受控与命令：expandedKeys / checkedKeys 非空即受控，onReady 交付 TreeApi 做命令式展开与勾选\n"
                  "过滤路径：filterText 只留命中节点与祖先，并自动展开命中路径\n"
                  "懒加载：无 children 且非 isLeaf 的节点首次展开时才取子节点\n"
                  "拖拽落点：行上下 1/4 为 Before / After，中部为 Inner（叶子自动退化为上下半区）\n"
                  "键盘：↑↓ 移动活动行，→ 展开或进子节点，← 收起或回父节点，Enter / Space 切勾选或展开",
        .examples = kTreeExamples, .exampleCount = std::size(kTreeExamples),
        .props = kTreeProps, .propCount = std::size(kTreeProps),
        .events = kTreeEvents, .eventCount = std::size(kTreeEvents),
        .tokens = kTreeTokens, .tokenCount = std::size(kTreeTokens), .status = "新增" });
}

}  // namespace showcase
