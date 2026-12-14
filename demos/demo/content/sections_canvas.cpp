// 组件规范 · 交互式 2D 画布、通用编排原语、NodeGraph 节点图与桌面系统集成示例。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/ui.h"

#if !defined(EL_NO_GRAPH)
#include "el/graph/commands.h"
#include "el/graph/layout.h"
#include "el/graph/model.h"
#include "el/widgets/node_graph.h"
#endif

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace showcase {
namespace {

using namespace el;
using namespace el::ui;

void demoViewportCanvasWithWidgets() {
    struct State {
        ViewportController vp;
        std::wstring text = L"200% 缩放中文输入";
        Rect itemBounds{ -120.f, -60.f, 250.f, 118.f };
        bool selected = true;
        bool keepAspect = false;
        int clicks = 0;
    };
    auto st = UseMemo<std::shared_ptr<State>>(0, [] {
        auto s = std::make_shared<State>();
        s->vp.zoomTo(1.25f);
        return s;
    });
    auto zoomTick = UseState(0);

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"50%", .size = ControlSize::Sm, .onClick = [st, zoomTick] {
                st->vp.zoomTo(0.5f);
                zoomTick.set(zoomTick.get() + 1);
            } });
            Button({ .label = L"100%", .size = ControlSize::Sm, .onClick = [st, zoomTick] {
                st->vp.zoomTo(1.0f);
                zoomTick.set(zoomTick.get() + 1);
            } });
            Button({ .label = L"200%", .size = ControlSize::Sm, .onClick = [st, zoomTick] {
                st->vp.zoomTo(2.0f);
                zoomTick.set(zoomTick.get() + 1);
            } });
            Button({ .label = L"居中", .size = ControlSize::Sm, .onClick = [st, zoomTick] {
                st->vp.fitRect(st->itemBounds, 48.f);
                zoomTick.set(zoomTick.get() + 1);
            } });
            Button({ .label = L"等比锁",
                     .type = st->keepAspect ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [st, zoomTick] {
                         st->keepAspect = !st->keepAspect;
                         zoomTick.set(zoomTick.get() + 1);
                     },
                     .plain = st->keepAspect });
            Text(L"点击手柄缩放、测试负坐标内嵌 Input 与 IME · 点击次数: " + std::to_wstring(st->clicks),
                 Mod());
        });

        ViewportCanvasProps vpProps;
        vpProps.controller = &st->vp;
        vpProps.gridStyle = ViewportGridStyle::Adaptive;
        vpProps.panOnEmptyDrag = true;
        vpProps.content = [&] {
            TransformBoxProps tb;
            tb.bounds = st->itemBounds;
            tb.selected = st->selected;
            tb.badgeText = L"负世界坐标节点 (-120, -60)";
            tb.handles = TransformHandleMode::EightWay;
            tb.minSize = { 180.f, 96.f };
            tb.keepAspectRatio = st->keepAspect;
            tb.onResize = [st](const Rect& next) {
                st->itemBounds = next;
                requestCompose();
            };
            tb.onResizeEnd = [st](const Rect& finalB) {
                st->itemBounds = finalB;
                requestCompose();
            };
            tb.toolbarSlot = [&] {
                Row(Mod().gapSize(4.f).padding(4.f).background(Tok::color(Tk::kColorBgCard))
                        .border(Tok::color(Tk::kColorBorderBase), 1.f).radius(4.f),
                    [&] {
                        Button({ .label = L"+1", .size = ControlSize::Sm, .onClick = [st] {
                            ++st->clicks;
                            requestCompose();
                        } });
                    });
            };
            TransformBox(tb);

            Box(Mod().translate(st->itemBounds.x + 14.f, st->itemBounds.y + 18.f)
                    .size(std::max(140.f, st->itemBounds.w - 28.f), 78.f),
                [&] {
                    Column(Mod().gapSize(6.f), [&] {
                        Input(InputProps{
                            .value = st->text,
                            .placeholder = L"输入中文测试 IME 候选框对齐",
                            .onChange = [st](std::wstring v) {
                                st->text = std::move(v);
                                requestCompose();
                            },
                        }, Mod().fillMaxWidth());
                        Button({ .label = L"画布内原生按钮", .type = ButtonType::Primary, .size = ControlSize::Sm,
                                 .onClick = [st] {
                                     ++st->clicks;
                                     requestCompose();
                                 } });
                    });
                });
        };
        ViewportCanvas(vpProps, Mod().fillMaxWidth().fixedHeight(280.f)
                                    .border(Tok::color(Tk::kColorBorderBase), 1.f).radius(6.f));
    });
    (void)zoomTick.get();
}

void demoMarqueeAndDropPrimitives() {
    struct BoardState {
        std::vector<std::wstring> items = {
            L"卡片 A · 支持拖拽幽灵图与边缘自动滚动",
            L"卡片 B · 拖放落点自动区分 Before / Inside / After",
            L"卡片 C · MarqueeBox 空白橡皮筋框选（支持 Shift/Ctrl）",
            L"卡片 D · 滚出容器边缘触发单帧 <= 2ms 自动滚动",
            L"卡片 E · 释放后零残影清除",
            L"卡片 F · 组合容器内嵌重排示例",
        };
        std::vector<int> selectedIndices;
        int dropIdx = -1;
        DropPlacement dropPlace = DropPlacement::Before;
        bool dropActive = false;
        std::vector<NodeRef> cardRefs;
    };
    auto st = UseMemo<std::shared_ptr<BoardState>>(0, [] { return std::make_shared<BoardState>(); });
    auto rev = UseState(0);
    (void)rev.get();

    st->cardRefs.resize(st->items.size());

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Text(L"已框选 " + std::to_wstring(st->selectedIndices.size()) +
                 L" 项（左键拖空白框选，按住卡面拖曳展示 DragGhost + DropIndicator + 自动滚动）",
             Mod());

        MarqueeBoxProps mp;
        mp.onSelectionEnd = [st, rev](const Rect& rect, bool additive, bool toggle) {
            std::vector<int> next = (additive || toggle) ? st->selectedIndices : std::vector<int>{};
            for (int i = 0; i < static_cast<int>(st->items.size()); ++i) {
                const Rect cr{ 12.f, 12.f + static_cast<float>(i) * 52.f, 420.f, 44.f };
                if (cr.intersect(rect).empty()) continue;
                auto it = std::find(next.begin(), next.end(), i);
                if (toggle) {
                    if (it != next.end()) next.erase(it);
                    else next.push_back(i);
                } else if (it == next.end()) {
                    next.push_back(i);
                }
            }
            st->selectedIndices = std::move(next);
            rev.set(rev.peek() + 1);
        };
        mp.content = [&] {
            Scroll(ScrollProps{ .axis = Orientation::Vertical }, Mod().fillMaxSize().padding(12.f), [&] {
                Box(Mod().fillMaxWidth(), [&] {
                    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
                        for (int i = 0; i < static_cast<int>(st->items.size()); ++i) {
                            const bool sel = std::find(st->selectedIndices.begin(), st->selectedIndices.end(), i) !=
                                             st->selectedIndices.end();
                            Modifier cardMod = Mod()
                                                   .fillMaxWidth()
                                                   .fixedHeight(44.f)
                                                   .padding(12.f, 8.f)
                                                   .radius(6.f)
                                                   .background(Tok::color(sel ? Tk::kColorPrimarySubtle : Tk::kColorBgCard))
                                                   .border(Tok::color(sel ? Tk::kColorPrimary : Tk::kColorBorderBase), 1.f);
                            auto onCardEvent = [st, rev, i](Event& e) -> bool {
                                if (e.type == EventType::PointerDown && e.button == 0) {
                                    DragPayload payload;
                                    payload.mimeType = "application/x-elcpp-demo-card";
                                    payload.data = std::make_shared<int>(i);
                                    payload.summary = st->items[static_cast<size_t>(i)];
                                    payload.ghostSize = { 260.f, 38.f };
                                    el::beginDrag(std::move(payload), st->cardRefs[static_cast<size_t>(i)]);
                                    e.stop();
                                    return true;
                                }
                                if (e.type == EventType::DragOver) {
                                    const Rect local{ 0.f, 0.f, e.bounds.w, e.bounds.h };
                                    st->dropIdx = i;
                                    st->dropPlace = computeDropPlacement(local, e.pos, Orientation::Vertical, true, 0.25f);
                                    st->dropActive = true;
                                    e.dropEffect = DropEffect::Move;
                                    e.stop();
                                    requestCompose();
                                    return true;
                                }
                                if (e.type == EventType::DragLeave || e.type == EventType::DragEnd) {
                                    st->dropActive = false;
                                    requestCompose();
                                    return false;
                                }
                                if (e.type == EventType::Drop && e.drag && e.drag->mimeType == "application/x-elcpp-demo-card" &&
                                    e.drag->data) {
                                    const int src = *static_cast<const int*>(e.drag->data.get());
                                    if (src >= 0 && src < static_cast<int>(st->items.size()) && src != i) {
                                        std::wstring moved = std::move(st->items[static_cast<size_t>(src)]);
                                        st->items.erase(st->items.begin() + src);
                                        int dst = i - (src < i ? 1 : 0);
                                        if (st->dropPlace == DropPlacement::After) ++dst;
                                        dst = std::clamp(dst, 0, static_cast<int>(st->items.size()));
                                        st->items.insert(st->items.begin() + dst, std::move(moved));
                                    }
                                    st->dropActive = false;
                                    e.dropEffect = DropEffect::Move;
                                    rev.set(rev.peek() + 1);
                                    e.stop();
                                    return true;
                                }
                                return false;
                            };
                            st->cardRefs[static_cast<size_t>(i)] = Box(cardMod, std::move(onCardEvent), [&] {
                                Text(st->items[static_cast<size_t>(i)], Mod());
                            });
                        }
                    });
                    if (st->dropActive && st->dropIdx >= 0 && st->dropIdx < static_cast<int>(st->items.size())) {
                        DropIndicatorOverlay({
                            .active = true,
                            .targetRect = { 0.f, static_cast<float>(st->dropIdx) * 52.f, 440.f, 44.f },
                            .axis = Orientation::Vertical,
                            .placement = st->dropPlace,
                        });
                    }
                });
            });
        };
        MarqueeBox(mp, Mod().fillMaxWidth().fixedHeight(210.f)
                           .background(Tok::color(Tk::kColorBgPage))
                           .border(Tok::color(Tk::kColorBorderBase), 1.f)
                           .radius(6.f));
    });
}

#if !defined(EL_NO_GRAPH)
void buildRichSampleGraph(el::graph::GraphModel& m, el::graph::NodeId& outGroupId) {
    m.clear();
    el::graph::GraphNode grp;
    grp.isContainer = true;
    grp.bounds = { 30.f, 30.f, 290.f, 220.f };
    grp.ports = {
        { 1, el::graph::PortSide::Right, 0.5f, el::graph::PortDirection::Out },
    };
    outGroupId = m.addNode(grp);

    auto makeNode = [&](float x, float y, el::graph::NodeId parent = el::graph::kInvalidNodeId) {
        el::graph::GraphNode n;
        n.parentId = parent;
        n.bounds = { x, y, 160.f, 68.f };
        n.ports = {
            { 1, el::graph::PortSide::Left, 0.5f, el::graph::PortDirection::In },
            { 2, el::graph::PortSide::Right, 0.5f, el::graph::PortDirection::Out },
        };
        return m.addNode(n);
    };
    const auto a = makeNode(20.f, 46.f, outGroupId);
    const auto b = makeNode(20.f, 134.f, outGroupId);
    const auto c = makeNode(380.f, 60.f);
    const auto d = makeNode(380.f, 175.f);

    // 涵盖前向边、反向平行边、自环以及跨容器连线
    m.addEdge({ 0, a, 2, c, 1 });
    m.addEdge({ 0, c, 2, a, 1, el::graph::EdgeRouting::Bezier, true });
    m.addEdge({ 0, b, 2, d, 1, el::graph::EdgeRouting::Orthogonal });
    m.addEdge({ 0, c, 2, c, 1 });
    el::graph::GraphEdge flowEdge{ 0, c, 2, d, 1 };
    flowEdge.animated = true;
    m.addEdge(flowEdge);
}

void buildStress500Graph(el::graph::GraphModel& m, el::graph::NodeId& outGroupId) {
    m.clear();
    outGroupId = el::graph::kInvalidNodeId;
    std::vector<el::graph::NodeId> ids;
    ids.reserve(500);
    for (int i = 0; i < 500; ++i) {
        el::graph::GraphNode n;
        n.bounds = { static_cast<float>((i % 25) * 210), static_cast<float>((i / 25) * 115), 160.f, 64.f };
        n.ports = {
            { 1, el::graph::PortSide::Left, 0.5f, el::graph::PortDirection::In },
            { 2, el::graph::PortSide::Right, 0.5f, el::graph::PortDirection::Out },
        };
        ids.push_back(m.addNode(n));
    }
    for (int i = 0; i < 499; ++i) m.addEdge({ 0, ids[static_cast<size_t>(i)], 2, ids[static_cast<size_t>(i + 1)], 1 });
    for (int i = 0; i < 201; ++i) {
        m.addEdge({ 0, ids[static_cast<size_t>(i)], 2, ids[static_cast<size_t>((i + 19) % 500)], 1 });
    }
}

void demoInteractiveNodeGraph() {
    struct GraphState {
        el::graph::GraphModel model;
        el::UndoStack undo;
        NodeGraphController ctrl;
        el::graph::NodeId groupId = el::graph::kInvalidNodeId;
        bool stressMode = false;
    };
    auto st = UseMemo<std::shared_ptr<GraphState>>(0, [] {
        auto s = std::make_shared<GraphState>();
        buildRichSampleGraph(s->model, s->groupId);
        return s;
    });
    auto rev = UseState(0);

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
            Button({ .label = L"分层排布", .size = ControlSize::Sm, .onClick = [st, rev] {
                st->ctrl.autoLayout({ el::graph::LayoutMode::Layered, el::graph::LayoutDirection::LR });
                st->ctrl.fitAll(36.f);
                rev.set(rev.get() + 1);
            } });
            Button({ .label = L"对称树排布", .size = ControlSize::Sm, .onClick = [st, rev] {
                st->ctrl.autoLayout({ el::graph::LayoutMode::Tree, el::graph::LayoutDirection::TB });
                st->ctrl.fitAll(36.f);
                rev.set(rev.get() + 1);
            } });
            Button({ .label = L"折叠/展开容器", .size = ControlSize::Sm,
                     .disabled = st->stressMode || st->groupId == el::graph::kInvalidNodeId,
                     .onClick = [st, rev] {
                         if (auto* g = st->model.findNode(st->groupId)) {
                             g->collapsed = !g->collapsed;
                             st->model.bumpTopology();
                             rev.set(rev.get() + 1);
                         }
                     } });
            Button({ .label = L"撤销", .size = ControlSize::Sm, .disabled = !st->undo.canUndo(), .onClick = [st, rev] {
                st->undo.undo();
                rev.set(rev.get() + 1);
            } });
            Button({ .label = L"重做", .size = ControlSize::Sm, .disabled = !st->undo.canRedo(), .onClick = [st, rev] {
                st->undo.redo();
                rev.set(rev.get() + 1);
            } });
            Button({ .label = st->stressMode ? L"恢复复合示例图" : L"500 节点 / 700 边压测",
                     .type = st->stressMode ? ButtonType::Primary : ButtonType::Warning,
                     .size = ControlSize::Sm,
                     .onClick = [st, rev] {
                         st->stressMode = !st->stressMode;
                         st->undo.clear();
                         if (st->stressMode) buildStress500Graph(st->model, st->groupId);
                         else buildRichSampleGraph(st->model, st->groupId);
                         st->ctrl.fitAll(36.f);
                         rev.set(rev.get() + 1);
                     },
                     .plain = true });
            Text(L"节点: " + std::to_wstring(st->model.nodes().size()) + L" · 边: " +
                     std::to_wstring(st->model.edges().size()) + L" · compose: " +
                     std::to_wstring(st->ctrl.composeCount()),
                 Mod());
        });

        NodeGraphProps gp;
        gp.model = &st->model;
        gp.undoStack = &st->undo;
        gp.controller = &st->ctrl;
        gp.showMiniMap = true;
        gp.renderNode = [st](const el::graph::GraphNode& node, const NodeContext& ctx) {
            if (node.isContainer) {
                Box(Mod().fillMaxSize().padding(10.f, 6.f).alignItems(Align::Start), [&] {
                    Text(TextProps{
                        .content = node.collapsed ? L"复合容器（已折叠）" : L"复合容器（可折叠/整体拖拽）",
                        .font = Tk::kFontSizeXs,
                        .color = Tk::kColorPrimary,
                    });
                });
                return;
            }
            Column(Mod().fillMaxSize().padding(10.f).justifyContent(Justify::Center).gapSize(2.f), [&] {
                Text(TextProps{
                    .content = L"节点 #" + std::to_wstring(node.id),
                    .color = ctx.selected ? Tk::kColorPrimary : Tk::kColorTextPrimary,
                });
                Text(TextProps{
                    .content = ctx.hovered ? L"拖端口连线 / Esc 取消" : L"拖移吸着 · Ctrl+Z 撤销",
                    .font = Tk::kFontSizeXs,
                    .color = Tk::kColorTextSecondary,
                });
            });
        };
        NodeGraph(gp, Mod().fillMaxWidth().fixedHeight(340.f)
                          .border(Tok::color(Tk::kColorBorderBase), 1.f).radius(6.f));
    });
    (void)rev.get();
}
#endif

void demoDesktopCapabilities() {
    auto idleMs = UseState<uint64_t>(0);
    auto schemeStatus = UseState<std::wstring>(L"未查询");
    auto hiddenStatus = UseState<std::wstring>(L"空闲");

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button({ .label = L"查询闲置时长与协议", .size = ControlSize::Sm, .onClick = [idleMs, schemeStatus] {
                idleMs.set(platform().systemIdleMs());
                const auto info = platform().queryUriScheme(L"elcpp-demo");
                schemeStatus.set(info.registered ? (L"已注册: " + info.command) : L"尚未注册用户级 elcpp-demo://");
            } });
            Button({ .label = L"依附式模态窗", .type = ButtonType::Primary, .size = ControlSize::Sm, .onClick = [] {
                App* app = showcase::hostApp();
                if (!app) return;
                WindowConfig cfg;
                cfg.title = L"依附式模态窗口（modalToOwner）";
                cfg.size = { 380.f, 200.f };
                cfg.minSize = { 320.f, 180.f };
                cfg.owner = currentWindow();
                cfg.modalToOwner = true;
                app->openWindow(cfg, [] {
                    Column(Mod().padding(20.f).gapSize(12.f), [] {
                        Text(L"打开期间阻塞主窗输入；点击关闭将激活并交还焦点给主窗。");
                        Button({ .label = L"确认关闭", .type = ButtonType::Primary,
                                 .onClick = [] { windowClose(); } });
                    });
                });
            } });
            Button({ .label = L"预热隐藏窗后显示", .size = ControlSize::Sm, .onClick = [hiddenStatus] {
                App* app = showcase::hostApp();
                if (!app) return;
                WindowConfig cfg;
                cfg.title = L"零闪烁预热窗（initiallyHidden）";
                cfg.size = { 360.f, 180.f };
                cfg.owner = currentWindow();
                cfg.initiallyHidden = true;
                Window* hiddenWin = app->openWindow(cfg, [] {
                    Column(Mod().padding(20.f).gapSize(12.f), [] {
                        Text(L"以 initiallyHidden 构造完成后再显式 show()，首帧零白闪。");
                        Button({ .label = L"关闭", .onClick = [] { windowClose(); } });
                    });
                });
                if (hiddenWin) {
                    hiddenStatus.set(L"已创建隐藏窗，200ms 后显式 show()");
                    postDelayed(0.2, [hiddenWin, hiddenStatus] {
                        hiddenWin->show();
                        hiddenStatus.set(L"已显示 pre-warmed 窗口");
                    });
                }
            } });
        });
        Text(L"systemIdleMs = " + std::to_wstring(idleMs.get()) + L" ms  |  URI Scheme: " +
                 schemeStatus.get() + L"  |  预热窗状态: " + hiddenStatus.get(),
             Mod());
    });
}

const Example kCanvasExamples[] = {
    { "无限视口、缩放控件与变换框",
      "外层裁剪网格视口 + 内层 WorldBox 承载负世界坐标原生控件，支持 25%-300% 无损缩放、等比锁手柄与 IME 零漂移。",
      demoViewportCanvasWithWidgets,
      R"code(ViewportCanvas({ .controller = &vp, .gridStyle = ViewportGridStyle::Adaptive, .content = ... });)code" },
    { "橡皮筋框选、拖放指示与边缘自动滚动",
      "MarqueeBox 支持 Shift/Ctrl 多选，拖拽卡面呈现 DragGhost 幽灵图、DropIndicatorOverlay（Before/Inside/After）与滚边自动滚动。",
      demoMarqueeAndDropPrimitives,
      R"code(MarqueeBox({ .onSelectionEnd = ... }); DropIndicatorOverlay({ .placement = place });)code" },
#if !defined(EL_NO_GRAPH)
    { "原生节点图（复合容器 / 环 / 自环 / 平行边 / 500 节点压测）",
      "支持复合容器折叠与防环、有环回边、自环与双向平行边、端口连线、Ctrl+Z/Y 撤销重做以及 500 节点热路径 compose=0。",
      demoInteractiveNodeGraph,
      R"code(NodeGraph({ .model = &graph, .undoStack = &undo, .controller = &ctrl, .showMiniMap = true });)code" },
#endif
    { "桌面窗口与系统集成（模态阻断 / 隐藏预热 / 闲置时长 / URI）",
      "演示 modalToOwner 依附式模态焦点归还、initiallyHidden 零闪烁预热展示、systemIdleMs 及用户级 URI Scheme 查询。",
      demoDesktopCapabilities,
      R"code(app.openWindow({ .owner = main, .modalToOwner = true, .initiallyHidden = false }, root);)code" },
};

const ApiRow kCanvasProps[] = {
    { "ViewportCanvas", "ViewportCanvasProps", "", "无限二维画布视口（平移/缩放/分级网格/WorldBox）" },
    { "TransformBox",   "TransformBoxProps",   "", "通用选中边框、徽章、浮动工具条与 4/8 向缩放手柄" },
    { "DropIndicatorOverlay", "DropIndicatorProps", "", "容器拖放前后插入线与内部嵌合高亮指示" },
    { "MarqueeBox",     "MarqueeBoxProps",     "", "通用橡皮筋框选容器（自动识别 Shift/Ctrl 修饰键）" },
    { "NodeGraph",      "NodeGraphProps",      "", "原生复合有向节点图组件（仅 EL_ENABLE_GRAPH 开启时可用）" },
};

}  // namespace

void RegisterCanvas(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "canvas",
        .group = "图表",
        .title = "二维画布、节点图与桌面能力",
        .desc = "通用无限视口、交互选框/拖放原语、原生复合节点图引擎（el_graph）以及桌面窗口/系统集成能力。",
        .intro = "依托全链路统一坐标变换与 LayoutKind::World 双层视口结构，画布内任意原生控件与输入法候选框在任意缩放倍率下零漂移，拖拽与平移热路径保持 compose = 0。",
        .examples = kCanvasExamples,
        .exampleCount = std::size(kCanvasExamples),
        .props = kCanvasProps,
        .propCount = std::size(kCanvasProps),
        .status = "稳定",
    });
}

}  // namespace showcase
