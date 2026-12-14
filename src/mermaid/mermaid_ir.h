// el_mermaid 内部公共数据结构、预处理/解析/布局/渲染内部声明（纯 C++20，零平台头，无 RTTI）。
#pragma once

#include "el/mermaid/diagram.h"

#if defined(EL_HAS_MATH)
#include "el/math/formula.h"
#endif

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::mermaid::detail {

// ---- 富文本标签（多行 + 轻 Markdown 粗/斜/代码 + $$...$$ el_math 公式混排） ----
struct LabelRun {
    enum class Kind : uint8_t { Text, Bold, Italic, Code, Math };
    Kind kind = Kind::Text;
    std::wstring text;
    float width = 0.f;
    float height = 0.f;
    float ascent = 0.f;
    float descent = 0.f;
#if defined(EL_HAS_MATH)
    el::math::CompiledFormula formula;
#endif
};

struct LabelLine {
    std::vector<LabelRun> runs;
    float width = 0.f;
    float height = 0.f;
    float ascent = 0.f;
    float descent = 0.f;
};

struct RichLabel {
    std::wstring raw;
    std::vector<LabelLine> lines;
    float width = 0.f;
    float height = 0.f;
    size_t formulaCount = 0;
    bool empty() const { return lines.empty() || (width <= 0.f && height <= 0.f); }
};

RichLabel buildRichLabel(std::wstring_view text, const FontSpec& baseFont, float maxWidth,
                         TextShaper* shaper);
void paintRichLabel(Canvas& canvas, TextShaper& shaper, const RichLabel& label,
                    const Rect& box, Color color, const FontSpec& baseFont,
                    Align hAlign = Align::Center);

// ---- 预处理结果 ----
struct PreprocessedCode {
    std::wstring title;
    std::wstring cleaned;            // 去除了 frontmatter / %%{init}%% / %% 注释的源码
    std::vector<int> lineMap;        // cleaned 每行对应的原始 1-based 行号
    DiagramType type = DiagramType::Unknown;
    std::wstring detectedKeyword;    // 供不支持图种错误提示使用
    std::wstring initDirection;      // %%{init}%% 或 frontmatter 可选覆盖
};

PreprocessedCode preprocessMermaid(std::wstring_view raw);

// 字符串与颜色工具
std::wstring trimWs(std::wstring_view s);
std::wstring toLowerAscii(std::wstring_view s);
bool startsWithNoCase(std::wstring_view s, std::wstring_view prefix);
std::wstring decodeHtmlEntities(std::wstring_view s);
bool parseCssColor(std::wstring_view text, Color* out);

// ---- 1. 统一图 IR（Flowchart / State / Class / ER 共用） ----
enum class FlowDir : uint8_t { TB, BT, LR, RL };

enum class NodeShape : uint8_t {
    Rect,
    RoundRect,
    Stadium,
    Subroutine,
    Cylinder,
    Circle,
    DoubleCircle,
    Diamond,
    Hexagon,
    Parallelogram,
    ParallelogramAlt,
    Trapezoid,
    TrapezoidAlt,
    Asymmetric,
    // UML / State / ER 专用语义节点
    StateStart,
    StateEnd,
    ForkJoin,
    ClassBox,
    ErEntityBox,
    NoteBox,
};

enum class EdgeLineStyle : uint8_t { Solid, Dashed, Thick, Invisible };

enum class ArrowHead : uint8_t {
    None,
    Normal,
    Open,
    Dot,
    Cross,
    UmlInherit,         // 空心三角
    UmlDiamondOpen,     // 聚合空心菱形
    UmlDiamondFilled,   // 组合实心菱形
    ErZeroOrOne,        // |o
    ErOnlyOne,          // ||
    ErZeroOrMore,       // }o
    ErOneOrMore,        // }|
};

struct RoutePoint {
    float x = 0.f;
    float y = 0.f;
    uint8_t axis = 0;   // 0 = vertical entry/flow, 1 = horizontal
};

struct StyleClass {
    Color fill{ 0u };
    Color stroke{ 0u };
    Color color{ 0u };
    float strokeWidth = 0.f;
    bool strokeDashed = false;
};

struct ErAttributeRow {
    std::wstring type;
    std::wstring name;
    std::wstring keyTag;   // PK / FK / UK
    std::wstring comment;
};

struct GraphNode {
    std::wstring id;
    std::wstring labelText;
    RichLabel label;
    NodeShape shape = NodeShape::Rect;
    int parentCluster = -1;
    bool isCluster = false;
    bool hasDirOverride = false;
    FlowDir dirOverride = FlowDir::TB;

    // Class / ER 扩展数据（普通节点为空，零开销）
    std::wstring stereotype;
    std::vector<std::wstring> classAttrs;
    std::vector<std::wstring> classMethods;
    std::vector<RichLabel> attrLabels;
    std::vector<RichLabel> methodLabels;
    std::vector<ErAttributeRow> erRows;
    float erColW[3] = { 0.f, 0.f, 0.f };
    float headerH = 0.f;
    float section1H = 0.f;
    float section2H = 0.f;

    // 样式覆盖（alpha == 0 时走主题缺省）
    Color fill{ 0u };
    Color stroke{ 0u };
    Color textColor{ 0u };
    float strokeWidth = 0.f;
    bool strokeDashed = false;
    std::vector<std::wstring> cssClasses;

    // 布局输入与结果
    float w = 0.f;
    float h = 0.f;
    float x = 0.f;      // 中心 X
    float y = 0.f;      // 中心 Y
    float padX = 20.f;
    float padTop = 20.f;
    float padBottom = 20.f;
    float minW = 0.f;
    float span = 0.f;

    // 编译后的矢量轮廓（本地坐标以 (x, y) 为中心或直接世界坐标）
    Path cachedShapePath;
};

struct GraphEdge {
    int src = -1;
    int dst = -1;
    std::wstring labelText;
    RichLabel label;
    std::wstring startLabel;
    std::wstring endLabel;
    EdgeLineStyle lineStyle = EdgeLineStyle::Solid;
    ArrowHead startArrow = ArrowHead::None;
    ArrowHead endArrow = ArrowHead::Normal;
    int minlen = 1;
    Color stroke{ 0u };
    float strokeWidth = 0.f;

    // 布局产物
    std::vector<RoutePoint> route;
    Point labelPos{};
    Path cachedPath;
    Point startTip{}, startDir{};
    Point endTip{}, endDir{};
};

struct GraphIR {
    FlowDir direction = FlowDir::TB;
    std::vector<GraphNode> nodes;
    std::vector<GraphEdge> edges;
    std::unordered_map<std::wstring, int> idToIndex;
    std::unordered_map<std::wstring, StyleClass> classDefs;
    float width = 0.f;
    float height = 0.f;

    int ensureNode(const std::wstring& id, int currentCluster = -1);
    void applyClassDefs();
};

// ---- 2. 时序图 IR ----
struct SeqParticipant {
    std::wstring id;
    std::wstring labelText;
    RichLabel label;
    bool isActor = false;
    float x = 0.f;       // 生命线中心 X
    float boxW = 0.f;
    float boxH = 0.f;
};

enum class SeqArrowKind : uint8_t {
    SolidArrow,          // ->>
    DottedArrow,         // -->>
    SolidLine,           // ->
    DottedLine,          // -->
    SolidCross,          // -x
    DottedCross,         // --x
    SolidAsync,          // -)
    DottedAsync,         // --)
};

enum class SeqNotePos : uint8_t { LeftOf, RightOf, Over };

enum class SeqEventKind : uint8_t {
    Message,
    Note,
    BlockStart,
    BlockSection,        // else / and
    BlockEnd,
    RectStart,
    RectEnd,
};

struct SeqEvent {
    SeqEventKind kind = SeqEventKind::Message;
    int fromIdx = -1;
    int toIdx = -1;
    SeqArrowKind arrow = SeqArrowKind::SolidArrow;
    SeqNotePos notePos = SeqNotePos::Over;
    std::wstring keyword;       // loop / alt / else / opt / par / and / critical / break
    std::wstring text;
    RichLabel label;
    int activateDelta = 0;      // +1 = activate target, -1 = deactivate source
    Color rectColor{ 0u };
    int msgNumber = 0;          // autonumber
    // 布局产物
    float y = 0.f;
    float rowH = 0.f;
    Rect box{};                 // Note 矩形或 Block 包围盒
};

struct SeqActivationBar {
    int participantIdx = -1;
    int depth = 0;
    float yStart = 0.f;
    float yEnd = 0.f;
};

struct SeqBlockBox {
    std::wstring keyword;
    std::wstring title;
    Rect rect{};
    std::vector<std::pair<float, std::wstring>> dividers; // else / and 水平分隔线 Y + 标题
    bool isRectHighlight = false;
    Color fillColor{ 0u };
};

struct SequenceIR {
    bool autonumber = false;
    std::vector<SeqParticipant> participants;
    std::unordered_map<std::wstring, int> idToIndex;
    std::vector<SeqEvent> events;
    std::vector<SeqActivationBar> activations;
    std::vector<SeqBlockBox> blocks;
    float headerBottomY = 0.f;
    float lifelineBottomY = 0.f;
    float width = 0.f;
    float height = 0.f;

    int ensureParticipant(const std::wstring& id, const std::wstring& alias = L"", bool isActor = false);
};

// ---- 3. 甘特图 IR ----
enum class GanttTaskStatus : uint8_t { Normal, Done, Active, Crit, Milestone };

struct GanttTask {
    std::wstring id;
    std::wstring name;
    std::wstring section;
    int sectionIdx = 0;
    GanttTaskStatus status = GanttTaskStatus::Normal;
    bool isCrit = false;
    bool hasStart = false;
    double startDay = 0.0;       // 相对基准日的连续天数
    double durationDays = 1.0;
    std::wstring afterId;
    bool hasEndDate = false;
    double endDay = 0.0;
    // 布局产物
    Rect barRect{};
    float rowY = 0.f;
};

struct GanttSection {
    std::wstring name;
    int firstRow = 0;
    int rowCount = 0;
};

struct GanttIR {
    std::wstring title;
    std::wstring dateFormat = L"YYYY-MM-DD";
    std::vector<GanttSection> sections;
    std::vector<GanttTask> tasks;
    double minDay = 0.0;
    double maxDay = 1.0;
    float labelColW = 140.f;
    float headerH = 44.f;
    float rowH = 30.f;
    float chartLeft = 0.f;
    float chartWidth = 0.f;
    float width = 0.f;
    float height = 0.f;
};

// ---- 通用解析状态 ----
struct ParseResult {
    bool ok = true;
    int line = 0;
    int column = 0;
    std::wstring message;
};

// ---- 各图种解析器声明 ----
ParseResult parseFlowchart(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out);
ParseResult parseStateDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out);
ParseResult parseClassDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out);
ParseResult parseErDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out);
ParseResult parseSequenceDiagram(const PreprocessedCode& pre, const CompileOptions& opt, SequenceIR& out);
ParseResult parseGanttDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GanttIR& out);
ParseResult parseChartBridge(const PreprocessedCode& pre, const CompileOptions& opt, ChartBridgeData& out);

// ---- 布局与几何构建声明 ----
void measureGraphNodesAndEdges(GraphIR& g, const CompileOptions& opt, size_t* outFormulas);
void layoutGraphCompound(GraphIR& g, const CompileOptions& opt);
void buildGraphPathsAndMarkers(GraphIR& g);

void layoutSequenceDiagram(SequenceIR& seq, const CompileOptions& opt, size_t* outFormulas);
void layoutGanttDiagram(GanttIR& gantt, const CompileOptions& opt);

// 节点形状路径与外轮廓求交
Path buildNodeShapePath(NodeShape shape, float cx, float cy, float w, float h);
Point intersectNodeShape(const GraphNode& node, Point outside, Point inside);
void drawArrowHead(Canvas& canvas, ArrowHead head, Point tip, Point dir, Color stroke, Color fillBg,
                   float lineWidth);

}  // namespace el::mermaid::detail

// CompiledDiagram::Impl 完整定义
struct el::mermaid::CompiledDiagram::Impl {
    DiagramType type = DiagramType::Unknown;
    FontSpec uiFont{};
    float baseFontSize = 13.f;
    detail::GraphIR graph;
    detail::SequenceIR sequence;
    detail::GanttIR gantt;
    ChartBridgeData chartBridge;
    bool hasChartBridge = false;
};
