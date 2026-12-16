// 组件规范内容模型：一节 = 说明 + 若干示例 + 用法源码 + API 表 + 关联 token。
#pragma once

#include <cstddef>
#include <memory>
#include <vector>

namespace el::spreadsheet {
struct Workbook;
}
namespace el::docx {
struct Document;
}
namespace el::pptx {
struct Presentation;
}

namespace showcase {

// API 表的一行：属性名 / 类型 / 默认值 / 说明（默认值空串表示"必须由调用方给出"）
struct ApiRow {
    const char* name = "";
    const char* type = "";
    const char* def = "";
    const char* desc = "";
};

// 一个示例：标题 + 一句说明 + 在线渲染 + 最小源码
struct Example {
    const char* title = "";
    const char* desc = "";
    void (*render)() = nullptr;
    const char* code = "";
};

struct DocSection {
    const char* id = "";        // 稳定 id，搜索与地址用（如 "button"）
    const char* group = "";     // 总览 / 基础 / 表单 / 数据 / 导航 / 反馈 / 其它
    const char* title = "";     // 中文名
    const char* desc = "";      // 一句话：做什么
    const char* intro = nullptr;   // 使用说明，多段以 \n 分隔
    const char* points = nullptr;  // 要点，每条一行，页面上加"· "前缀渲染
    const Example* examples = nullptr;
    size_t exampleCount = 0;
    const ApiRow* props = nullptr;
    size_t propCount = 0;
    const ApiRow* events = nullptr;
    size_t eventCount = 0;
    const ApiRow* slots = nullptr;
    size_t slotCount = 0;
    const char* const* tokens = nullptr;  // 关联主题 token，右侧速览展示
    size_t tokenCount = 0;
    const char* status = "";              // 实现状态，如 "稳定" / "总览"
};

// 每组的登记入口：按 Element Plus 文档七大分类组织
void RegisterOverview(std::vector<DocSection>* out);
void RegisterBasic(std::vector<DocSection>* out);
#if !defined(EL_NO_MATH)
void RegisterMath(std::vector<DocSection>* out);
#endif
void RegisterAnimation(std::vector<DocSection>* out);
void RegisterForm(std::vector<DocSection>* out);
void RegisterData(std::vector<DocSection>* out);
void RegisterCharts(std::vector<DocSection>* out);
void RegisterMermaid(std::vector<DocSection>* out);
void RegisterCanvas(std::vector<DocSection>* out);
void RegisterMarkdown(std::vector<DocSection>* out);
void RegisterNavigation(std::vector<DocSection>* out);
void RegisterFeedback(std::vector<DocSection>* out);
void RegisterOthers(std::vector<DocSection>* out);
void RegisterTerminal(std::vector<DocSection>* out);
void RegisterCodeEditor(std::vector<DocSection>* out);
void RegisterExtensions(std::vector<DocSection>* out);
void RegisterAgentKit(std::vector<DocSection>* out);
void RegisterAiAgent(std::vector<DocSection>* out);
#if !defined(EL_NO_SPREADSHEET)
void RegisterSpreadsheet(std::vector<DocSection>* out);
std::shared_ptr<el::spreadsheet::Workbook> buildSpreadsheetDemoWorkbook();
#endif
#if !defined(EL_NO_DOCX)
void RegisterDocx(std::vector<DocSection>* out);
std::shared_ptr<el::docx::Document> buildDocxDemoDocument();
#endif
#if !defined(EL_NO_PPTX)
void RegisterPptx(std::vector<DocSection>* out);
std::shared_ptr<el::pptx::Presentation> buildPptxDemoPresentation();
#endif
void RegisterIde(std::vector<DocSection>* out);
void RegisterIdeExt(std::vector<DocSection>* out);

// 第二轮组件（element-plus 对照清单新增）
void RegisterAdditionsDisplay(std::vector<DocSection>* out);
void RegisterAdditionsInteraction(std::vector<DocSection>* out);
void RegisterAdditionsPickers(std::vector<DocSection>* out);
void RegisterAdditionsDateTime(std::vector<DocSection>* out);
void RegisterAdditionsLongtail(std::vector<DocSection>* out);
void RegisterEnhancements(std::vector<DocSection>* out);

// 全部节，按 总览 → 基础 → 表单 → 数据 → 导航 → 反馈 → 其它 顺序
const DocSection* sections(std::size_t* count);

}  // namespace showcase
