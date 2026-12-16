// 组件规范目录装配：按 Element Plus 分类（总览 / 基础 / 表单 / 数据 / 导航 / 反馈 / 其它）顺序拼装；
// 框架扩展（自绘节点 / 内存位图 / 跨线程投递）排在最后，归入"其它"。
#include "content/catalog.h"

namespace showcase {
namespace {

std::vector<DocSection> build() {
    std::vector<DocSection> all;
    all.reserve(64);
    RegisterOverview(&all);
    RegisterBasic(&all);
    RegisterForm(&all);
    RegisterData(&all);
    RegisterMarkdown(&all);
#if !defined(EL_NO_MATH)
    RegisterMath(&all);
#endif
    RegisterCodeEditor(&all);
    RegisterCharts(&all);
    RegisterMermaid(&all);
    RegisterCanvas(&all);
    RegisterNavigation(&all);
    RegisterFeedback(&all);
    RegisterAnimation(&all);
    RegisterOthers(&all);
    RegisterTerminal(&all);
    RegisterExtensions(&all);
    RegisterAgentKit(&all);
    RegisterAiAgent(&all);
#if !defined(EL_NO_SPREADSHEET)
    RegisterSpreadsheet(&all);
#endif
#if !defined(EL_NO_DOCX)
    RegisterDocx(&all);
#endif
#if !defined(EL_NO_PPTX)
    RegisterPptx(&all);
#endif
    RegisterIde(&all);
    RegisterIdeExt(&all);
    // 新增组件按分组追加；分组标题由 showcase 按 group 变化绘制
    RegisterAdditionsDisplay(&all);
    RegisterAdditionsInteraction(&all);
    RegisterAdditionsPickers(&all);
    RegisterAdditionsDateTime(&all);
    RegisterAdditionsLongtail(&all);
    RegisterEnhancements(&all);
    return all;
}

}  // namespace

const DocSection* sections(std::size_t* count) {
    static const std::vector<DocSection> kAll = build();
    if (count) *count = kAll.size();
    return kAll.data();
}

}  // namespace showcase
