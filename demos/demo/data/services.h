// 示例业务数据：一万个服务节点，全部字段由节点 id 推导，不额外维护数据表。
#pragma once

#include "el/ui.h"

#include <cstddef>
#include <string>
#include <vector>

namespace demo {

using namespace el;
using namespace el::ui;

inline constexpr size_t kServiceTotal = 10000;      // 虚拟表规模
inline constexpr size_t kServicePageSize = 100;     // 分页视图每页行数

const std::vector<TableColumn>& ServiceColumns();
const std::vector<SelectOption>& StatusFilterOptions();
const std::vector<SelectOption>& RoleOptions();

std::wstring ServiceName(size_t id);
int ServiceStatusKind(size_t id);            // 0 运行中 / 1 重启中 / 2 已停止
const wchar_t* ServiceStatusLabel(size_t id);
const wchar_t* ServiceRegion(size_t id);
std::wstring ServiceCell(size_t id, size_t col);

// 过滤结果：没有筛选条件时按行号直出，省掉一万次 push（表格虚拟滚动也只取当前页）
struct ServiceFilter {
    bool directAll = true;
    size_t total = kServiceTotal;
    std::vector<size_t> ids;
};

ServiceFilter FilterServices(const std::wstring& query, const std::wstring& status);

// 第 index 个可见行对应的节点 id
inline size_t ServiceIdAt(const ServiceFilter& f, size_t index) {
    return f.directAll ? index : f.ids[index];
}

}  // namespace demo
