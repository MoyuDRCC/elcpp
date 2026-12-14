// 组件规范 · Mermaid 图表（原生引擎 + el_math 公式联动 + 既有图表桥接 + 实时演练场）。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "ui/primitives.h"

#include <string>

namespace showcase {
namespace {

constexpr const wchar_t* kFlowWithMath = LR"(---
title: AI 推理与梯度优化流水线（含 KaTeX 公式联动）
---
flowchart LR
    X([输入特征 $$\mathbf{x} \in \mathbb{R}^d$$]) --> E[线性投影<br/>$$\mathbf{z} = W\mathbf{x} + \mathbf{b}$$]
    subgraph Encoder [核心变换层]
        direction TB
        E --> A((激活<br/>$$\sigma(\mathbf{z})$$))
        A --> N[(LayerNorm<br/>$$\frac{x-\mu}{\sqrt{\sigma^2+\epsilon}}$$)]
    end
    N --> D{Loss 是否收敛<br/>$$\mathcal{L} < \varepsilon$$}
    D -->|是| Out(((输出预测 $$\hat{y}$$)))
    D -.->|否 · 反向传播| Grad[梯度更新<br/>$$\theta \leftarrow \theta - \eta \nabla_\theta \mathcal{L}$$]
    Grad ==> E
    classDef accent fill:#ebf0f5,stroke:#4a6682,color:#141a21,stroke-width:2px
    classDef warn fill:#fef3c7,stroke:#d97706,color:#92400e
    class Out accent
    class D warn
)";

constexpr const wchar_t* kFlowAllShapes = LR"(flowchart TB
    A[矩形 Rect] --> B(圆角 Round)
    B --> C([胶囊 Stadium])
    C --> D[[子程序 Subroutine]]
    D --> E[(数据库 Cylinder)]
    E --> F{{六边形 Hexagon}}
    F --> G[/平行四边形/] & H[\反平行四边形\]
    G & H --> I[/正梯形\]
    I --> J[\倒梯形/]
    J --> K>非对称旗帜]
    K <-->|双向| L((圆形))
    L --o|圆点| M{菱形判断}
    M --x|叉号| N(((双圆终点)))
    M -.->|自环重试| M
    style A fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style N fill:#dcfce7,stroke:#16a34a,color:#14532d,stroke-width:2px
)";

constexpr const wchar_t* kSequenceDemo = LR"(sequenceDiagram
    autonumber
    actor U as 客户端
    participant G as API 网关
    participant S as 推理服务
    participant DB as 向量库
    Note over U,G: TLS 1.3 双向鉴权会话
    U->>+G: POST /v1/infer (JWT)
    G->>G: 校验签名与限流
    alt 命中缓存
        G-->>U: 200 OK (Cached)
    else 未命中缓存
        rect rgba(80, 92, 224, 0.14)
            G->>+S: Forward Request
            Note right of S: 计算注意力得分<br/>$$\text{softmax}\left(\frac{QK^T}{\sqrt{d_k}}\right)V$$
            loop Top-K 召回重试
                S->>+DB: 向量近邻检索
                DB-->>-S: 返回上下文切片
            end
            S-)U: SSE 异步流式推送
            S-->>-G: 汇总指标上报
        end
        G-->>-U: 200 OK (Done)
    end
)";

constexpr const wchar_t* kStateDemo = LR"(stateDiagram-v2
    direction LR
    [*] --> Idle
    Idle --> Connecting : 发起握手
    state AuthCheck <<choice>>
    Connecting --> AuthCheck : 校验令牌
    state ActiveSession {
        [*] --> Syncing
        Syncing --> Ready : 同步完成
        Ready --> Streaming : 订阅数据流
        Streaming --> Ready : 暂停
    }
    AuthCheck --> ActiveSession : 通过
    AuthCheck --> Failed : 拒绝
    note right of ActiveSession : 复合状态内独立流转
    ActiveSession --> [*] : 断开连接
    Failed --> Idle : 重置
)";

constexpr const wchar_t* kClassDemo = LR"(classDiagram
    direction TB
    namespace Graphics {
        class Renderer {
            <<interface>>
            +beginFrame() void
            +drawPath(Path p) void
        }
        class CanvasD2D {
            -ID2D1DeviceContext* ctx
            +fillPath(Path p) void
        }
        class CanvasVulkan {
            -VkDevice device
            +flushBatch() void
        }
    }
    class PathCache {
        -vector~Path~ paths
        +clear() void
    }
    class MermaidEngine {
        +compileDiagram(wstring code) CompiledDiagram
        +paintDiagram(Canvas c) void
    }
    Renderer <|.. CanvasD2D : implements
    Renderer <|.. CanvasVulkan : implements
    MermaidEngine *-- "1" PathCache : owns
    MermaidEngine o-- "1" Renderer : uses
)";

constexpr const wchar_t* kErDemo = LR"(erDiagram
    USER ||--o{ ORDER : places
    USER |o..o| PROFILE : optional_ext
    ORDER ||--|{ ORDER_ITEM : contains
    PRODUCT ||--o{ ORDER_ITEM : referenced_by
    USER {
        bigint id PK
        varchar name
        varchar email UK
    }
    PROFILE {
        bigint user_id PK
        varchar bio
    }
    ORDER {
        bigint id PK
        bigint user_id FK
        decimal total
    }
    ORDER_ITEM {
        bigint id PK
        bigint order_id FK
        bigint product_id FK
        int qty
    }
    PRODUCT {
        bigint id PK
        varchar sku UK
        decimal price
    }
)";

constexpr const wchar_t* kGanttDemo = LR"(gantt
    title elcpp 原生 Mermaid 引擎里程碑排期
    dateFormat YYYY-MM-DD
    section 引擎内核
    预处理与 RichLabel 联动 el_math :done, m1, 2026-11-01, 3d
    Sugiyama 分层复合布局移植      :done, m2, after m1, 5d
    形状求交与 routePath 渲染      :active, m3, after m2, 4d
    section 图种与组件
    Flowchart / UML / Sequence 解析 :crit, m4, after m2, 5d
    既有图表 6 类桥接与 Roam 交互   :m5, after m3, 3d
    版本发布验收                    :milestone, m6, after m5, 0d
)";

constexpr const wchar_t* kBridgePie = LR"(pie showData
    title 研发时间分布（桥接 PieChart）
    "图形与渲染引擎" : 38
    "布局与解析算法" : 27
    "交互与组件体系" : 21
    "性能基准与测试" : 14
)";

constexpr const wchar_t* kBridgeXY = LR"mmd(xychart-beta
    title "季度吞吐与 P99 趋势（桥接 ComboChart）"
    x-axis [Q1, Q2, Q3, Q4, Q5, Q6]
    y-axis "请求数 (k)" 0 --> 120
    bar [42, 58, 76, 88, 95, 112]
    line [35, 50, 68, 82, 91, 108]
)mmd";

constexpr const wchar_t* kBridgeRadar = LR"(radar-beta
    title 跨平台 UI 框架能力评估（桥接 RadarChart）
    axis 渲染性能, 内存占用, 文本排版, 跨平台一致, 静态体积
    curve elcpp{96, 94, 92, 95, 97}
    curve Electron{70, 38, 96, 94, 25}
    max 100
)";

constexpr const wchar_t* kBridgeSankey = LR"(sankey-beta
流量入口, 首页展示, 120
流量入口, 搜索直达, 80
首页展示, 详情查看, 75
搜索直达, 详情查看, 65
详情查看, 立即试用, 55
详情查看, 收藏留存, 42
)";

constexpr const wchar_t* kBridgeTreemap = LR"(treemap-beta
"elcpp 代码模块"
    "图形后端": 42
    "核心运行时": 28
    "组件体系": 48
    "数学公式 el_math": 22
    "Mermaid 引擎": 18
)";

constexpr const wchar_t* kBridgeMindmap = LR"(mindmap
  ((elcpp 组件生态))
    可视化
      18 类原生图表
      KaTeX 数学公式
      Mermaid 图表引擎
    图形后端
      Windows Direct2D
      Linux Cairo + Pango
      自研零依赖 Vulkan
    工程交付
      单库静态 SDK
      Windows 交叉编译 Linux
)";

void demoFlowchartAndMath() {
    auto mode = UseState<int>(0);
    auto clicked = UseState<std::wstring>(L"点击任意节点或悬停查看一跳邻接高亮（Ctrl+滚轮缩放，左键拖拽平移，双击复位）");
    Column(Mod().gapSize(8.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"AI 公式流水线 (LR)", .type = mode.get() == 0 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm, .onClick = [mode]() mutable { mode.set(0); } });
            Button({ .label = L"14 形状与全连线图谱 (TB)", .type = mode.get() == 1 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm, .onClick = [mode]() mutable { mode.set(1); } });
        });
        Text({ .content = clicked.get(), .color = Tk::kColorTextSecondary });
        Mermaid({ .code = mode.get() == 0 ? kFlowWithMath : kFlowAllShapes,
                  .onNodeClick = [clicked](const std::wstring& id, const std::wstring& label) mutable {
                      clicked.set(L"选中节点 [" + id + L"]：" + label);
                  } },
                Mod().fillMaxWidth().fixedHeight(mode.get() == 0 ? 340.f : 420.f));
    });
}

void demoSequence() {
    Mermaid({ .code = kSequenceDemo }, Mod().fillMaxWidth().fixedHeight(460.f));
}

void demoUmlSuite() {
    auto tab = UseState<int>(0);
    Column(Mod().gapSize(10.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(8.f), [&] {
            Button({ .label = L"State 状态图", .type = tab.get() == 0 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm, .onClick = [tab]() mutable { tab.set(0); } });
            Button({ .label = L"Class 类图", .type = tab.get() == 1 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm, .onClick = [tab]() mutable { tab.set(1); } });
            Button({ .label = L"ER 实体关系图", .type = tab.get() == 2 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm, .onClick = [tab]() mutable { tab.set(2); } });
        });
        const wchar_t* code = (tab.get() == 0) ? kStateDemo : (tab.get() == 1 ? kClassDemo : kErDemo);
        Mermaid({ .code = code }, Mod().fillMaxWidth().fixedHeight(380.f));
    });
}

void demoGantt() {
    auto picked = UseState<std::wstring>(L"悬停或点击任务条查看任务详情");
    Column(Mod().gapSize(6.f).fillMaxWidth(), [&] {
        Text({ .content = picked.get(), .color = Tk::kColorTextSecondary });
        Mermaid({ .code = kGanttDemo,
                  .onNodeClick = [picked](const std::wstring& id, const std::wstring& label) mutable {
                      picked.set(L"选中任务 [" + id + L"]：" + label);
                  } },
                Mod().fillMaxWidth().fixedHeight(270.f));
    });
}

void demoChartBridgeSuite() {
    auto kind = UseState<int>(0);
    static const wchar_t* kNames[] = { L"Pie 饼图", L"XYChart 折柱", L"Radar 雷达",
                                       L"Sankey 桑基", L"Treemap 树图", L"Mindmap 脑图" };
    static const wchar_t* kCodes[] = { kBridgePie, kBridgeXY, kBridgeRadar,
                                       kBridgeSankey, kBridgeTreemap, kBridgeMindmap };
    Column(Mod().gapSize(10.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(6.f).wrapItems(true), [&] {
            for (int i = 0; i < 6; ++i) {
                Button({ .label = kNames[i],
                         .type = kind.get() == i ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [kind, i]() mutable { kind.set(i); } });
            }
        });
        Mermaid({ .code = kCodes[kind.get()] }, Mod().fillMaxWidth().fixedHeight(320.f));
    });
}

void demoPlayground() {
    auto src = UseState<std::wstring>(kFlowWithMath);
    auto statusText = UseState<std::wstring>(L"就绪");

    Column(Mod().gapSize(10.f).fillMaxWidth(), [&] {
        Row(Mod().gapSize(6.f).wrapItems(true), [&] {
            Button({ .label = L"流程图+公式", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(kFlowWithMath); } });
            Button({ .label = L"时序图", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(kSequenceDemo); } });
            Button({ .label = L"类图", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(kClassDemo); } });
            Button({ .label = L"ER 图", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(kErDemo); } });
            Button({ .label = L"甘特图", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(kGanttDemo); } });
            Button({ .label = L"饼图桥接", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(kBridgePie); } });
            Button({ .label = L"思维导图桥接", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(kBridgeMindmap); } });
            Button({ .label = L"语法错误容错", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(L"flowchart LR\n  A --> "); } });
            Button({ .label = L"未支持图种提示", .size = ControlSize::Sm,
                     .onClick = [src]() mutable { src.set(L"wardley-beta\n  title Demo"); } });
        });

        Input({ .value = src.get(),
                .placeholder = L"输入任意 Mermaid DSL，实时零闪烁渲染...",
                .multiline = true,
                .minLines = 5,
                .maxLines = 9,
                .onChange = [src](std::wstring v) mutable { src.set(std::move(v)); } },
              Mod().fillMaxWidth());

        Text({ .content = statusText.get(), .color = Tk::kColorTextSecondary });

        Mermaid({ .code = src.get(),
                  .onParsed = [statusText](const MermaidParseStatus& st) mutable {
                      if (st.ok) {
                          statusText.set(std::wstring(mermaid::diagramTypeName(st.type)) +
                                         L" · 节点 " + std::to_wstring(st.nodeCount) +
                                         L" · 边/事件 " + std::to_wstring(st.edgeCount) +
                                         L" · 内嵌公式 " + std::to_wstring(st.formulaCount));
                      } else {
                          statusText.set(L"解析状态: " + st.message);
                      }
                  } },
                Mod().fillMaxWidth().fixedHeight(340.f));
    });
}

const Example kMermaidExamples[] = {
    { "流程图 + 嵌套 Subgraph + KaTeX 公式联动",
      "自研 Sugiyama 分层复合布局，支持 14 种节点形状、自定义样式类、一跳邻接高亮，并无缝调用 el_math 渲染节点内 $$...$$ 公式。",
      demoFlowchartAndMath,
      R"code(Mermaid({ .code = LR"(flowchart LR
    X([输入 $$\mathbf{x}$$]) --> E[线性层 $$\mathbf{z}=W\mathbf{x}+b$$]
    E --> D{收敛?})" }, Mod().fillMaxWidth().fixedHeight(340.f));)code" },
    { "时序图（Sequence Diagram）",
      "支持 participant/actor、autonumber、激活条、alt/else/loop/opt 嵌套块、自调用与含公式 Note。",
      demoSequence,
      R"code(Mermaid(LR"(sequenceDiagram
    autonumber
    actor U as 客户端
    U->>+S: 请求
    S-->>-U: 响应)", Mod().fillMaxWidth().fixedHeight(360.f));)code" },
    { "工程建模三联（State / Class / ER）",
      "复用分层复合布局引擎，原生绘制复合状态、UML 三段式类卡片与继承/组合/聚合箭头、ER 属性表与乌鸦脚基数。",
      demoUmlSuite,
      R"code(Mermaid(LR"(classDiagram
    Renderer <|.. CanvasVulkan
    MermaidEngine --> "1" Renderer)", Mod().fillMaxWidth().fixedHeight(340.f));)code" },
    { "甘特图（Gantt）",
      "纯整数公历日期时间轴，支持 section 分组、after 任务依赖、done/active/crit 状态与里程碑菱形。",
      demoGantt,
      R"code(Mermaid(LR"(gantt
    title 里程碑
    section 开发
    核心引擎 :done, m1, 2026-11-01, 3d
    验收发布 :milestone, after m1, 0d)", Mod().fillMaxWidth().fixedHeight(260.f));)code" },
    { "统计与树图桥接（Pie / XY / Radar / Sankey / Treemap / Mindmap）",
      "6 类常见统计/层级 Mermaid 语法自动解析并直连 elcpp 既有 ECharts 对标图表内核，保留全部交互动画与 Tooltip。",
      demoChartBridgeSuite,
      R"code(Mermaid(LR"(pie showData
    "渲染" : 38
    "布局" : 27
    "组件" : 35)", Mod().fillMaxWidth().fixedHeight(300.f));)code" },
    { "实时演练场与错误容错",
      "支持实时编辑源码、亮/暗主题瞬切零重编译，语法错误或未支持图种自动给出清晰行号提示。",
      demoPlayground,
      R"code(Mermaid({ .code = src.get(), .onParsed = [](const MermaidParseStatus& st) { ... } });)code" },
};

const ApiRow kMermaidProps[] = {
    { "code",          "wstring_view", "",      "Mermaid DSL 源码（亦提供 MermaidUtf8 便捷重载）" },
    { "theme",         "MermaidTheme", "0",     "语义色覆写，alpha==0 项自动跟随 elcpp 亮/暗主题" },
    { "fontSize",      "float",        "13",    "节点正文基础字号 DIP" },
    { "wrappingWidth", "float",        "210",   "节点文本自动折行宽度上限 DIP" },
    { "interactive",   "bool",         "true",  "开启平移缩放、悬停一跳高亮与节点点击" },
    { "ctrlWheelZoom", "bool",         "true",  "true 时需 Ctrl+滚轮缩放，避免劫持外层 Scroll" },
    { "fitToView",     "bool",         "true",  "首次或源码变更时自动等比居中适配画布" },
    { "showToolbar",   "bool",         "true",  "悬停右上角显示缩放 / 适应 / 1:1 / 复制工具条" },
};

const ApiRow kMermaidEvents[] = {
    { "onNodeClick", "fn(id, label)", "", "点击节点或时序图参与者时触发" },
    { "onNodeHover", "fn(id)",        "", "悬停节点变更时触发（离开传空串）" },
    { "onParsed",    "fn(status)",    "", "源码编译完成或出错时上报图种、节点/边/公式数与诊断信息" },
};

const char* const kMermaidTokens[] = {
    "color.primary", "color.bg.card", "color.bg.hover", "color.border.light", "color.text.primary", "font.base",
};

}  // namespace

void RegisterMermaid(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "mermaid",
        .group = "图表",
        .title = "流程图表",
        .desc = "原生 C++20 Mermaid 引擎（零外部依赖），覆盖 12 类常见图种并与 el_math 公式引擎无缝联动。",
        .intro = "内置自研 Sugiyama 分层复合布局、时序泳道与甘特时间轴，同时将 Pie / XY / Radar / Sankey / Treemap / Mindmap 桥接至既有图表内核；支持三后端（D2D/Cairo/Vulkan）与亮暗主题瞬切。",
        .points = "节点、边标签与时序消息原生支持 $$...$$ KaTeX 公式混排，直接调用 el_math 零重编译换色\n"
                  "逻辑布局缓存与容器尺寸/主题彻底解耦，窗口缩放仅重算 2D 仿射矩阵，静止零重绘\n"
                  "默认 Ctrl+滚轮缩放与左键拖拽平移，内置悬停工具条与一跳邻接高亮",
        .examples = kMermaidExamples,
        .exampleCount = std::size(kMermaidExamples),
        .props = kMermaidProps,
        .propCount = std::size(kMermaidProps),
        .events = kMermaidEvents,
        .eventCount = std::size(kMermaidEvents),
        .tokens = kMermaidTokens,
        .tokenCount = std::size(kMermaidTokens),
        .status = "稳定",
    });
}

}  // namespace showcase
