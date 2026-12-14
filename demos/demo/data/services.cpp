// 示例业务数据实现：列定义、筛选项与单元格文本全部按 id 现算。
#include "data/services.h"

#include "ui/primitives.h"

namespace demo {

const std::vector<TableColumn>& ServiceColumns() {
    static const std::vector<TableColumn> kColumns = {
        { L"服务节点", -1.f, 2.2f },
        { L"运行状态", 92.f, 0.f },
        { L"副本", 72.f, 0.f },
        { L"区域", 114.f, 0.f },
        { L"最近部署", -1.f, 1.4f },
    };
    return kColumns;
}

const std::vector<SelectOption>& StatusFilterOptions() {
    static const std::vector<SelectOption> kOptions = {
        { L"全部状态", L"all" },
        { L"运行中", L"running" },
        { L"重启中", L"restarting" },
        { L"已停止", L"stopped" },
    };
    return kOptions;
}

const std::vector<SelectOption>& RoleOptions() {
    static const std::vector<SelectOption> kOptions = {
        { L"平台架构师", L"architect" },
        { L"系统管理员", L"admin" },
        { L"发布工程师", L"release" },
        { L"只读审计员", L"auditor" },
    };
    return kOptions;
}

std::wstring ServiceName(size_t id) {
    static const wchar_t* kPrefixes[] = { L"edge-gateway", L"auth-broker", L"metrics-ingest", L"search-index",
                                          L"billing-worker" };
    return std::wstring(kPrefixes[id % 5]) + L"-" + std::to_wstring(id + 1);
}

int ServiceStatusKind(size_t id) { return static_cast<int>(id % 3); }

const wchar_t* ServiceStatusLabel(size_t id) {
    const int kind = ServiceStatusKind(id);
    return kind == 0 ? L"● 运行中" : (kind == 1 ? L"● 重启中" : L"○ 已停止");
}

const wchar_t* ServiceRegion(size_t id) {
    static const wchar_t* kRegions[] = { L"cn-east-1", L"cn-north-2", L"ap-sg-1", L"us-west-2" };
    return kRegions[id % 4];
}

std::wstring ServiceCell(size_t id, size_t col) {
    switch (col) {
        case 0: return ServiceName(id);
        case 1: return ServiceStatusLabel(id);
        case 2: return std::to_wstring(2 + (id % 6)) + L" / " + std::to_wstring(2 + (id % 6));
        case 3: return ServiceRegion(id);
        default:
            return L"2026-11-" + std::to_wstring(10 + (id % 10)) + L" 14:" +
                   ((id % 60 < 10) ? L"0" : L"") + std::to_wstring(id % 60);
    }
}

ServiceFilter FilterServices(const std::wstring& query, const std::wstring& status) {
    ServiceFilter result;
    const bool allStatus = status == L"all" || status.empty();
    result.directAll = query.empty() && allStatus;
    if (result.directAll) return result;

    const int wantStatus = status == L"running" ? 0 : (status == L"restarting" ? 1 : 2);
    result.ids.reserve(1024);
    for (size_t i = 0; i < kServiceTotal; ++i) {
        if (!allStatus && ServiceStatusKind(i) != wantStatus) continue;
        if (!query.empty() && !containsIgnoreCase(ServiceName(i), query) &&
            !containsIgnoreCase(ServiceRegion(i), query)) {
            continue;
        }
        result.ids.push_back(i);
    }
    result.total = result.ids.size();
    return result;
}

}  // namespace demo
