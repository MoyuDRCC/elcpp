// Mermaid 原生图表引擎公开接口（纯 C++20，零平台头）：
// 编译 Mermaid DSL 为布局完备的不可变几何产物，并直接绘制到 el::Canvas；
// 启用 EL_ENABLE_MATH 时自动联动 el_math 渲染节点/边/消息中的 $$...$$ 数学公式。
#pragma once

#include "el/base.h"
#include "el/gfx/canvas.h"
#include "el/gfx/text_shaper.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace el::mermaid {

enum class DiagramType : uint8_t {
    Unknown = 0,
    Flowchart,
    Sequence,
    State,
    Class,
    Er,
    Gantt,
    // 以下 6 类在引擎层输出结构化 ChartBridgeData，由组件层直接桥接 elcpp 既有 Chart 内核
    Pie,
    XYChart,
    Radar,
    Sankey,
    Treemap,
    Mindmap,
};

const wchar_t* diagramTypeName(DiagramType type);
bool isChartBridgeType(DiagramType type);

struct CompileOptions {
    float baseFontSize = 13.f;        // 节点正文基础字号（DIP）
    float wrappingWidth = 210.f;      // 节点文本自动折行宽度上限（DIP）
    float nodeSpacing = 44.f;         // 同层节点间距（DIP）
    float rankSpacing = 52.f;         // 跨层间距（DIP）
    size_t maxInputBytes = 65536;     // 单次 DSL 最大输入长度（字符数）
    size_t maxNodes = 400;            // 最大节点数护栏
    size_t maxEdges = 1500;           // 最大边数护栏
    int maxSubgraphDepth = 8;         // 最大嵌套子图深度
    TextShaper* shaper = nullptr;     // 用于精确测量节点/边标签与 $$...$$ 公式尺寸
    FontSpec uiFont{};                // 主题正文字体
};

// 语义配色板：绘制期动态注入，切换亮/暗主题无需重新编译图表
struct MermaidPalette {
    bool dark = false;
    Color canvasBg{ 0u };
    Color nodeBg{ 0u };
    Color nodeBorder{ 0u };
    Color nodeText{ 0u };
    Color nodeHoverBg{ 0u };
    Color clusterBg{ 0u };
    Color clusterBorder{ 0u };
    Color clusterTitle{ 0u };
    Color edgeLine{ 0u };
    Color edgeLabelBg{ 0u };
    Color edgeLabelText{ 0u };
    Color accent{ 0u };               // 高亮 / 选中 / 激活条 / 关键路径
    Color accentSoft{ 0u };
    Color noteBg{ 0u };
    Color noteBorder{ 0u };
    Color noteText{ 0u };
    Color ganttGrid{ 0u };
    Color ganttDone{ 0u };
    Color ganttActive{ 0u };
    Color ganttCrit{ 0u };
    Color ganttDefault{ 0u };
    Color errorBg{ 0u };
    Color errorBorder{ 0u };
    Color errorText{ 0u };
};

MermaidPalette defaultPalette(bool dark);

struct PaintState {
    std::wstring hoveredNodeId;       // 非空时高亮该节点及其一跳邻接边
    std::wstring selectedNodeId;
    Rect visibleLogicRect{};          // 若非空，用于逻辑坐标系视口裁剪
    float zoom = 1.f;
};

struct HitResult {
    bool hit = false;
    std::wstring nodeId;
    std::wstring label;
    Rect logicBounds{};
};

// 统计与树图桥接数据（供 Mermaid 组件层直接映射到 PieChart / ComboChart / RadarChart / SankeyChart / TreemapChart / TreeChart）
struct BridgePieSlice {
    std::wstring label;
    double value = 0.0;
};

struct BridgeXYSeries {
    bool isBar = true;
    std::wstring name;
    std::vector<double> values;
};

struct BridgeRadarSeries {
    std::wstring name;
    std::vector<double> values;
};

struct BridgeSankeyLink {
    std::wstring source;
    std::wstring target;
    double value = 0.0;
};

struct BridgeTreeNode {
    std::wstring name;
    double value = 0.0;
    std::vector<BridgeTreeNode> children;
};

struct ChartBridgeData {
    std::wstring title;
    bool pieShowData = false;
    std::vector<BridgePieSlice> pieSlices;

    std::wstring xAxisTitle;
    std::wstring yAxisTitle;
    std::vector<std::wstring> xCategories;
    double yMin = 0.0, yMax = 0.0;
    bool hasYRange = false;
    std::vector<BridgeXYSeries> xySeries;

    std::vector<std::wstring> radarAxes;
    double radarMax = 0.0;
    bool hasRadarMax = false;
    std::vector<BridgeRadarSeries> radarSeries;

    std::vector<BridgeSankeyLink> sankeyLinks;

    BridgeTreeNode treeRoot;          // Treemap 与 Mindmap 共用树结构
};

struct CompiledDiagram {
    DiagramType type = DiagramType::Unknown;
    bool ok = true;
    bool unsupported = false;
    int errorLine = 0;                // 1-based
    int errorColumn = 0;              // 1-based
    std::wstring errorMessage;
    std::wstring title;               // frontmatter / title 声明

    float width = 0.f;                // 原生渲染逻辑宽度（DIP）
    float height = 0.f;               // 原生渲染逻辑高度（DIP）
    size_t nodeCount = 0;
    size_t edgeCount = 0;
    size_t formulaCount = 0;          // 含 $$...$$ 公式数量

    struct Impl;
    std::shared_ptr<const Impl> impl;

    const ChartBridgeData* chartBridge() const;
};

// 编译 Mermaid 源码（宽字符 / UTF-8；失败不抛异常，返回 ok=false 与错误行列）
CompiledDiagram compileDiagram(std::wstring_view code, const CompileOptions& opt = {});
CompiledDiagram compileDiagramUtf8(std::string_view codeUtf8, const CompileOptions& opt = {});

// 在当前 Canvas 坐标系（原点为图表左上角 (0, 0)）直接绘制原生图表
void paintDiagram(Canvas& canvas, TextShaper& shaper, const CompiledDiagram& diagram,
                  const MermaidPalette& palette, const PaintState& state = {});

// 逻辑坐标命中检测（返回最顶层非分组节点）
HitResult hitTestDiagram(const CompiledDiagram& diagram, Point logicPos);

// 无损矢量导出：通过纯 C++ SvgCanvas 重放 paintDiagram 输出标准 UTF-8 SVG（含内嵌 KaTeX 公式路径）
std::string exportDiagramSvg(const CompiledDiagram& diagram, TextShaper& shaper,
                             const MermaidPalette& palette, float padding = 16.f);

}  // namespace el::mermaid
