// Mermaid 图表声明式组件：
// 原生渲染 Flowchart / Sequence / State / Class / ER / Gantt（支持 $$...$$ 数学公式联动 el_math），
// 并无缝桥接 Pie / XYChart / Radar / Sankey / Treemap / Mindmap 至 elcpp 既有图表内核。
#pragma once

#include "el/core/composer.h"
#include "el/mermaid/diagram.h"

#include <functional>
#include <string>
#include <string_view>

namespace el::ui {

// 配色覆写表：alpha == 0 的项自动取 elcpp 当前亮/暗主题 token
struct MermaidTheme {
    Color canvasBg{ 0u };
    Color nodeBg{ 0u };
    Color nodeBorder{ 0u };
    Color nodeText{ 0u };
    Color clusterBg{ 0u };
    Color clusterBorder{ 0u };
    Color edgeLine{ 0u };
    Color edgeLabelBg{ 0u };
    Color accentColor{ 0u };
    Color errorBg{ 0u };
    Color errorBorder{ 0u };
};

struct MermaidParseStatus {
    mermaid::DiagramType type = mermaid::DiagramType::Unknown;
    bool ok = true;
    bool unsupported = false;
    int line = 0;
    int column = 0;
    std::wstring message;
    size_t nodeCount = 0;
    size_t edgeCount = 0;
    size_t formulaCount = 0;
};

struct MermaidProps {
    std::wstring_view code;           // Mermaid DSL 源码（零拷贝入参，内部按内容哈希缓存）
    MermaidTheme theme{};             // 全零自动跟随亮/暗主题
    float fontSize = 13.f;            // 节点正文基础字号（<=0 取主题基础字号）
    float wrappingWidth = 210.f;      // 节点文本自动折行宽度（DIP）
    float padding = 16.f;             // 内边距（DIP）
    bool framed = true;               // 是否绘制圆角底框与描边
    bool interactive = true;          // 开启缩放、平移（Roam）与节点悬停高亮
    bool ctrlWheelZoom = true;        // true: Ctrl+滚轮缩放（避免劫持外层 Scroll）；false: 直接滚轮缩放
    bool fitToView = true;            // 首次或源码变更时自动等比居中适配画布
    bool showToolbar = true;          // 悬停右上角显示轻量工具栏（缩放/适应/1:1/复制源码）
    bool showErrorDetail = true;      // 语法错或未支持图种时绘制错误提示卡片
    float minZoom = 0.25f;
    float maxZoom = 4.0f;
    std::function<void(const std::wstring& nodeId, const std::wstring& label)> onNodeClick;
    std::function<void(const std::wstring& nodeId)> onNodeHover;
    std::function<void(const MermaidParseStatus& status)> onParsed;
};

void Mermaid(const MermaidProps& props, Modifier m = {});

inline void Mermaid(std::wstring_view code, Modifier m = {}) {
    Mermaid(MermaidProps{ .code = code }, m);
}

void MermaidUtf8(std::string_view codeUtf8, Modifier m = {});

}  // namespace el::ui
