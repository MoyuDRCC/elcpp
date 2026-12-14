// 布局基准页数据：11 §3 的 L01–L17，按四组归类供统一演示程序内的布局基准模块渲染。
#pragma once

#include <cstddef>

namespace bench {

struct PageInfo {
    const wchar_t* id;
    const wchar_t* group;
    const wchar_t* title;
    const wchar_t* expect;
    void (*build)();
};

const PageInfo* pages(std::size_t* count);

}  // namespace bench
