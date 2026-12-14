// 组件规范 · 总览：组件全集索引页的元数据描述，实际卡片网格式图在 views/showcase.cpp 渲染。
#include "content/catalog.h"

namespace showcase {

void RegisterOverview(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "overview",
        .group = "总览",
        .title = "组件总览",
        .desc = "elcpp 已实现的 UI 组件与主题基础设施全景索引，按基础、表单、数据、文档、图表、导航、反馈与其它分域组织。",
        .status = "总览",
    });
}

}  // namespace showcase
