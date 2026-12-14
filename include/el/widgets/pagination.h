// 分页：Pagination。页数超过 pagerCount 时按当前页所在段折叠页码，紧凑模式只保留翻页与当前页信息。
#pragma once

#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <cstddef>
#include <functional>
#include <string_view>
#include <vector>

namespace el::ui {

// 分页的各段：layout 决定它们的先后与取舍（对应 el-plus 的 layout 字符串）
enum class PaginationPart : uint8_t { Total, Sizes, Prev, Pager, Next, Jumper };

struct PaginationProps {
    int page = 1;                       // 当前页，1 起
    int pageCount = 1;                  // 总页数
    size_t total = 0;                   // 总条数；>0 且 showTotal 时左侧显示"共 N 条"
    bool showTotal = true;
    bool compact = false;               // 紧凑：仅 上一页 / "第 X / Y 页" / 下一页
    std::function<void(int)> onChange;  // 页码变化回调

    // ---- 扩展增强 ----
    int pageSize = 0;                                // 每页条数；>0 且 pageSizes 非空时左侧显示条数下拉
    const std::vector<int>* pageSizes = nullptr;     // 可选条数列表
    std::function<void(int, int)> onPageSizeChange;  // (每页条数, 重算后的当前页)
    bool jumper = false;                             // 右侧"前往 [n] 页"输入，Enter 跳转并钳制
    bool disabled = false;                           // 整块禁用：翻页、条数、跳页都不可操作
    bool hideOnSinglePage = false;                   // 只有一页时不渲染

    // ---- 形态与编排 ----
    int pagerCount = 7;              // 页码按钮个数，规整到 5..21 的奇数（偶数补 1）
    bool background = false;         // 实心页码：浅底无描边
    bool small = false;              // 小尺寸：项高取 control.height.sm、字号降一档
    // 非空时按它排序与取舍；为空时取默认顺序（总数 / 条数 / 上一页 / 页码 / 下一页 / 跳页）
    const std::vector<PaginationPart>* layout = nullptr;
    std::wstring_view prevText{};    // 非空时上一页用文字代替图标
    std::wstring_view nextText{};    // 非空时下一页用文字代替图标
};

void Pagination(const PaginationProps& props, Modifier m = {});

}  // namespace el::ui
