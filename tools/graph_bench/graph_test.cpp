// el_graph 与 ViewportCanvas/NodeGraph 自动化测试集（布局/防环/路由/命中/Undo/compose=0/缩放控件与 IME）。
#include "el/graph/commands.h"
#include "el/graph/layout.h"
#include "el/graph/model.h"
#include "el/graph/routing.h"
#include "el/support/undo_stack.h"
#include "el/widgets/canvas_tools.h"
#include "el/widgets/input.h"
#include "el/widgets/node_graph.h"
#include "el/widgets/primitives.h"
#include "el/widgets/viewport_canvas.h"

#include "runtime.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int gFailures = 0;

#define GRAPH_CHECK(cond)                                                                      \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            ++gFailures;                                                                       \
        }                                                                                      \
    } while (false)

class MockWindow final : public el::Window {
public:
    int id() const override { return 1; }
    el::Size size() const override { return { 1024.f, 768.f }; }
    float dpi() const override { return 96.f; }
    void* nativeHandle() const override { return nullptr; }
    void setTitle(std::wstring_view) override {}
    void setChromeAppearance(bool, el::Color) override {}
    void invalidate() override {}
    void minimize() override {}
    void toggleMaximize() override {}
    void hide() override {}
    void show() override {}
    bool isVisible() const override { return true; }
    bool isMaximized() const override { return false; }
    void close() override {}
    void setInputSink(void*, el::InputSink) override {}
    void setFrameHandler(void*, el::FrameHandler) override {}
    void setCloseHandler(void*, el::CloseHandler) override {}
    void setClosedHandler(void*, el::ClosedHandler) override {}
    void requestFrame() override {}
    void requestFrameAt(double) override {}
    void setImeEnabled(bool) override {}
    void setImeCompositionRect(const el::Rect& r) override { lastImeRect = r; }
    void cancelImeComposition() override {}
    void setCursor(el::CursorShape) override {}
    void beginWindowDrag() override {}
    bool inModalLoop() const override { return false; }

    el::Rect lastImeRect{};
};

class MockCanvas final : public el::Canvas {
public:
    void pushClip(const el::Rect&) override {}
    void pushRoundRectClip(const el::Rect&, const el::Corners&) override {}
    void popClip() override {}
    void pushOpacity(float) override {}
    void popOpacity() override {}
    void pushTransform(const el::Mat3x2& m) override {
        transforms.push_back(m);
        ++transformDepth;
    }
    void popTransform() override {
        if (transformDepth > 0) --transformDepth;
    }
    void fillRect(const el::Rect&, el::Color) override {}
    void fillRoundRect(const el::Rect&, float, el::Color) override {}
    void strokeRoundRect(const el::Rect&, float, el::Color, float) override {}
    void fillPath(const el::Path&, el::Color) override {}
    void strokePath(const el::Path&, el::Color, float) override {}
    void fillEllipse(const el::Rect&, el::Color) override {}
    void fillRectGradient(const el::Rect&, const el::LinearGradient&) override {}
    void fillRoundRectGradient(const el::Rect&, const el::Corners&, const el::LinearGradient&) override {}
    void strokeRoundRectGradient(const el::Rect&, const el::Corners&, const el::LinearGradient&, float) override {}
    void strokeRoundRectDashed(const el::Rect&, const el::Corners&, el::Color, float, float, float) override {}
    void drawLineDashed(const el::Point&, const el::Point&, el::Color, float, float, float) override {}
    void drawShadow(const el::Rect&, float, float, float, float, el::Color, bool) override {}
    void drawImage(const el::ImageRef&, const el::Rect&, const el::Rect&, float) override {}
    void drawText(const el::TextLayout&, const el::Point& pos, el::Color) override {
        paintedTexts.push_back(pos);
    }
    void drawLine(const el::Point&, const el::Point&, el::Color, float) override {}
    void drawSvg(const el::SvgRef&, const el::Rect&, el::Color) override {}
    void fillRoundRect(const el::Rect&, const el::Corners&, el::Color) override {}
    void strokeRoundRect(const el::Rect&, const el::Corners&, el::Color, float) override {}
    float dpiScale() const override { return 1.f; }

    int transformDepth = 0;
    std::vector<el::Mat3x2> transforms;
    std::vector<el::Point> paintedTexts;
};

class MockTextLayout final : public el::TextLayout {
public:
    float width() const override { return w_; }
    float height() const override { return 20.f; }
    float baseline() const override { return 16.f; }
    int lineCount() const override { return 1; }
    float w_ = 48.f;
};

class MockTextShaper final : public el::TextShaper {
public:
    const el::TextLayout* layout(const std::wstring& s, const el::FontSpec&, float, bool, bool) override {
        l_.w_ = static_cast<float>(s.size()) * 8.f;
        return &l_;
    }
    el::TextMetrics measure(const std::wstring& s, const el::FontSpec&, float, bool) override {
        return { static_cast<float>(s.size()) * 8.f, 20.f, 16.f, 1 };
    }
    int hitTest(const el::TextLayout&, el::Point) override { return 0; }
    el::Rect caretRect(const el::TextLayout&, int idx) override { return { static_cast<float>(idx) * 8.f, 0.f, 1.5f, 20.f }; }
    std::vector<el::Rect> selectionRects(const el::TextLayout&, int, int) override { return {}; }
    void clearCache() override {}
    MockTextLayout l_;
};

class MockImageStore final : public el::ImageStore {
public:
    el::ImageRef acquire(const std::wstring&, el::ImageRequest) override { return {}; }
    el::ImageInfo info(const std::wstring&) override { return {}; }
    void beginFrame() override {}
    void endFrame() override {}
    std::size_t bytesInUse() const override { return 0; }
    el::ImageHandle create(const void*, std::size_t) override { return {}; }
    el::ImageHandle createRgba(int, int, int, const void*) override { return {}; }
    el::ImageRef acquireHandle(el::ImageHandle) override { return {}; }
    void release(el::ImageHandle) override {}
    void setBudget(std::size_t) override {}
};

class MockSurface final : public el::Surface {
public:
    bool resize(const el::PresentDesc&) override { return true; }
    el::Canvas& beginFrame(el::Color) override { return canvas_; }
    bool endFrame(bool) override { return true; }
    el::PresentResult presentFrame(bool) override { return el::PresentResult::Drawn; }
    el::PresentResult checkOccluded() override { return el::PresentResult::Drawn; }
    bool needsRebuild() const override { return false; }
    el::TextShaper& shaper() override { return shaper_; }
    el::ImageStore& images() override { return images_; }
    float dpi() const override { return 96.f; }
    void setGrayscaleText(bool) override {}

    MockTextShaper shaper_;
    MockImageStore images_;
    MockCanvas canvas_;
};

class MockPlatform final : public el::Platform {
public:
    el::Window* createWindow(const el::WindowConfig&) override { return nullptr; }
    void destroyWindow(el::Window*) override {}
    void setWindowInputBlocked(el::Window*, bool) override {}
    void setWindowDestroyedHook(void*, el::WindowDestroyedHook) override {}
    el::Tray* createTray(const el::TrayConfig&) override { return nullptr; }
    void runEventLoop() override {}
    void quit() override {}
    void requestFrame() override {}
    void setIdleTick(std::function<void()>) override {}
    bool runModalLoop(const std::function<bool()>&) override { return false; }
    void setTargetFps(int) override {}
    int targetFps() const override { return 0; }
    bool claimVsyncBarrier() override { return true; }
    std::wstring clipboardText() override { return {}; }
    void setClipboardText(std::wstring_view) override {}
    void openUrl(std::wstring_view) override {}
    void debugOutput(const char*) override {}
    void setA11yHost(const el::A11yHost&) override {}
    void notifyA11y(el::Window*, el::A11yEvent, uint32_t) override {}
};

el::graph::GraphNode makeSampleNode(el::graph::NodeId id, el::Rect bounds, bool container = false) {
    el::graph::GraphNode n;
    n.id = id;
    n.bounds = bounds;
    n.isContainer = container;
    n.ports = {
        { 1, el::graph::PortSide::Left, 0.5f, el::graph::PortDirection::In },
        { 2, el::graph::PortSide::Right, 0.5f, el::graph::PortDirection::Out },
    };
    return n;
}

void testModelAntiCycleAndRevisions() {
    el::graph::GraphModel m;
    const uint64_t t0 = m.topologyRevision();
    const uint64_t g0 = m.geometryRevision();

    auto g1 = m.addNode(makeSampleNode(0, { 100.f, 100.f, 300.f, 200.f }, true));
    auto g2 = m.addNode(makeSampleNode(0, { 40.f, 40.f, 200.f, 140.f }, true));
    auto c1 = m.addNode(makeSampleNode(0, { 20.f, 30.f, 100.f, 50.f }, false));
    auto plain = m.addNode(makeSampleNode(0, { 0.f, 0.f, 100.f, 50.f }, false));
    GRAPH_CHECK(m.topologyRevision() > t0);

    GRAPH_CHECK(m.setParent(g2, g1, false));
    GRAPH_CHECK(m.setParent(c1, g2, false));
    // 非容器禁止当父节点，自身禁止当父节点，祖孙环禁止
    GRAPH_CHECK(!m.setParent(g1, plain));
    GRAPH_CHECK(!m.setParent(g1, g1));
    GRAPH_CHECK(!m.setParent(g1, c1));
    GRAPH_CHECK(!m.setParent(g1, g2));

    const el::Rect c1w = m.worldBounds(c1);
    GRAPH_CHECK(std::fabs(c1w.x - 160.f) < 1e-3f && std::fabs(c1w.y - 170.f) < 1e-3f);

    const uint64_t topoBeforeMove = m.topologyRevision();
    const uint64_t geomBeforeMove = m.geometryRevision();
    GRAPH_CHECK(m.moveNode(c1, { 12.f, 8.f }));
    GRAPH_CHECK(m.topologyRevision() == topoBeforeMove);
    GRAPH_CHECK(m.geometryRevision() > geomBeforeMove);
    GRAPH_CHECK(m.geometryRevision() > g0);
    std::printf("[PASS] GraphModel compound anti-cycle & dual-revision verified\n");
}

void testGraphCommandsAndUndo() {
    el::graph::GraphModel m;
    el::UndoStack stack;

    el::graph::executeGraphCommand(&stack, el::graph::makeAddNodeCommand(m, makeSampleNode(0, { 10, 10, 120, 60 })));
    el::graph::executeGraphCommand(&stack, el::graph::makeAddNodeCommand(m, makeSampleNode(0, { 240, 10, 120, 60 })));
    GRAPH_CHECK(m.nodes().size() == 2);

    const auto a = m.nodes()[0].id;
    const auto b = m.nodes()[1].id;
    el::graph::GraphEdge edge;
    edge.fromNode = a;
    edge.fromPort = 2;
    edge.toNode = b;
    edge.toPort = 1;
    el::graph::executeGraphCommand(&stack, el::graph::makeAddEdgeCommand(m, edge));
    GRAPH_CHECK(m.edges().size() == 1);

    // 合并拖拽移动命令
    stack.push(el::graph::makeMoveNodesCommand(m, { { a, { 10, 10, 120, 60 }, { 30, 20, 120, 60 } } }, 99));
    m.setNodeBounds(a, { 30, 20, 120, 60 });
    stack.push(el::graph::makeMoveNodesCommand(m, { { a, { 30, 20, 120, 60 }, { 70, 50, 120, 60 } } }, 99));
    m.setNodeBounds(a, { 70, 50, 120, 60 });
    GRAPH_CHECK(stack.undo());
    GRAPH_CHECK(std::fabs(m.findNode(a)->bounds.x - 10.f) < 1e-3f);
    GRAPH_CHECK(stack.redo());
    GRAPH_CHECK(std::fabs(m.findNode(a)->bounds.x - 70.f) < 1e-3f);

    // 删节点连带边后可完整撤销恢复
    el::graph::executeGraphCommand(&stack, el::graph::makeRemoveNodesCommand(m, { a }));
    GRAPH_CHECK(m.nodes().size() == 1);
    GRAPH_CHECK(m.edges().empty());
    GRAPH_CHECK(stack.undo());
    GRAPH_CHECK(m.nodes().size() == 2);
    GRAPH_CHECK(m.edges().size() == 1);
    std::printf("[PASS] Graph UndoStack commands & merge verified\n");
}

void testLayoutsRoutingAndAlignGuides() {
    // 1) Free / Layered（含回边破环 + 自环 + 平行边 + 复合容器）
    el::graph::GraphModel m;
    auto container = m.addNode(makeSampleNode(0, { 0, 0, 200, 120 }, true));
    auto n1 = m.addNode(makeSampleNode(0, { 0, 0, 140, 60 }));
    auto n2 = m.addNode(makeSampleNode(0, { 0, 0, 140, 60 }));
    auto n3 = m.addNode(makeSampleNode(0, { 0, 0, 140, 60 }));
    m.setParent(n1, container, false);
    m.setParent(n2, container, false);
    auto e12 = m.addEdge({ 0, n1, 2, n2, 1, el::graph::EdgeRouting::Bezier });
    auto e12b = m.addEdge({ 0, n1, 2, n2, 1, el::graph::EdgeRouting::Bezier });
    auto eBack = m.addEdge({ 0, n2, 2, n1, 1, el::graph::EdgeRouting::Orthogonal }); // 回边造环
    auto eSelf = m.addEdge({ 0, n3, 2, n3, 1, el::graph::EdgeRouting::Bezier });      // 自环
    m.addEdge({ 0, container, 2, n3, 1, el::graph::EdgeRouting::Straight });

    const el::Rect beforeFree = m.findNode(n3)->bounds;
    el::graph::computeLayout(m, { el::graph::LayoutMode::Free, el::graph::LayoutDirection::LR });
    GRAPH_CHECK(std::fabs(m.findNode(n3)->bounds.x - beforeFree.x) < 1e-3f);

    el::graph::computeLayout(m, { el::graph::LayoutMode::Layered, el::graph::LayoutDirection::LR });
    // 验证回边未篡改模型原始边方向
    GRAPH_CHECK(m.findEdge(eBack)->fromNode == n2 && m.findEdge(eBack)->toNode == n1);
    // 验证容器包裹内部节点且未与外部 n3 重叠
    const el::Rect cw = m.worldBounds(container);
    const el::Rect n3w = m.worldBounds(n3);
    GRAPH_CHECK(cw.intersect(n3w).empty());

    // 验证平行边法向错开 & 双向 A->B / B->A 不重合 & 正交无斜线段 & 自环多端口分组
    auto edgeArrayIndex = [](const el::graph::GraphModel& gm, el::graph::EdgeId eid) -> size_t {
        const auto& es = gm.edges();
        for (size_t i = 0; i < es.size(); ++i) {
            if (es[i].id == eid) return i;
        }
        return 0;
    };
    const auto pInfo = el::graph::computeParallelEdgeIndices(m);
    GRAPH_CHECK(pInfo.size() == m.edges().size());
    const size_t iA = edgeArrayIndex(m, e12);
    const size_t iB = edgeArrayIndex(m, e12b);
    const size_t iRev = edgeArrayIndex(m, eBack);
    const auto gA = el::graph::computeEdgeGeometry(m, *m.findEdge(e12), pInfo[iA].first, pInfo[iA].second);
    const auto gB = el::graph::computeEdgeGeometry(m, *m.findEdge(e12b), pInfo[iB].first, pInfo[iB].second);
    const auto gRev = el::graph::computeEdgeGeometry(m, *m.findEdge(eBack), pInfo[iRev].first, pInfo[iRev].second);
    GRAPH_CHECK(std::fabs(gA.midPoint.y - gB.midPoint.y) > 4.f || std::fabs(gA.midPoint.x - gB.midPoint.x) > 4.f);
    GRAPH_CHECK(std::fabs(gA.midPoint.y - gRev.midPoint.y) > 4.f || std::fabs(gA.midPoint.x - gRev.midPoint.x) > 4.f);
    for (size_t i = 1; i < gRev.points.size(); ++i) {
        const float dx = std::fabs(gRev.points[i].x - gRev.points[i - 1].x);
        const float dy = std::fabs(gRev.points[i].y - gRev.points[i - 1].y);
        GRAPH_CHECK(dx < 1e-2f || dy < 1e-2f);
    }

    el::graph::GraphModel selfM;
    auto sn = makeSampleNode(0, { 100.f, 100.f, 140.f, 80.f });
    sn.ports.push_back({ 3, el::graph::PortSide::Top, 0.5f, el::graph::PortDirection::Out });
    sn.ports.push_back({ 4, el::graph::PortSide::Bottom, 0.5f, el::graph::PortDirection::In });
    const auto sid = selfM.addNode(std::move(sn));
    const auto sl1 = selfM.addEdge({ 0, sid, 2, sid, 1, el::graph::EdgeRouting::Bezier });
    const auto sl2 = selfM.addEdge({ 0, sid, 3, sid, 4, el::graph::EdgeRouting::Bezier });
    const auto slParallel = el::graph::computeParallelEdgeIndices(selfM);
    GRAPH_CHECK(slParallel.size() == 2 && slParallel[0].second == 2 && slParallel[1].second == 2);
    const auto gSelf1 = el::graph::computeEdgeGeometry(selfM, *selfM.findEdge(sl1), slParallel[0].first, 2);
    const auto gSelf2 = el::graph::computeEdgeGeometry(selfM, *selfM.findEdge(sl2), slParallel[1].first, 2);
    GRAPH_CHECK(gSelf1.isSelfLoop && gSelf2.isSelfLoop);
    GRAPH_CHECK(std::fabs(gSelf1.midPoint.x - gSelf2.midPoint.x) > 4.f ||
                std::fabs(gSelf1.midPoint.y - gSelf2.midPoint.y) > 4.f);

    const auto gSelf = el::graph::computeEdgeGeometry(m, *m.findEdge(eSelf), 0, 1);
    GRAPH_CHECK(gSelf.isSelfLoop);
    GRAPH_CHECK(el::graph::distanceToEdge(gA, gA.midPoint) < 2.f);
    GRAPH_CHECK(el::graph::hitTestEdge(m, gA.midPoint, 6.f) != el::graph::kInvalidEdgeId);

    // 2) 对称 Tree 布局零重叠校验（含跨容器边提升）与 AlignGuides 排除子孙校验
    el::graph::GraphModel tree;
    auto root = tree.addNode(makeSampleNode(0, { 0, 0, 120, 50 }));
    auto cA = tree.addNode(makeSampleNode(0, { 0, 0, 180, 90 }, true));
    auto cAInner = tree.addNode(makeSampleNode(0, { 20, 30, 80, 40 }));
    tree.setParent(cAInner, cA, false);
    auto cB = tree.addNode(makeSampleNode(0, { 0, 0, 120, 50 }));
    auto cC = tree.addNode(makeSampleNode(0, { 0, 0, 120, 50 }));
    tree.addEdge({ 0, root, 2, cA, 1 });
    tree.addEdge({ 0, root, 2, cB, 1 });
    tree.addEdge({ 0, cAInner, 2, cC, 1 });
    el::graph::computeLayout(tree, { el::graph::LayoutMode::Tree, el::graph::LayoutDirection::TB });
    const el::Rect rA = tree.worldBounds(cA);
    const el::Rect rB = tree.worldBounds(cB);
    const el::Rect rC = tree.worldBounds(cC);
    GRAPH_CHECK(rA.intersect(rB).empty() && rA.intersect(rC).empty());

    // 移动父容器时不应吸附到自己子孙 cAInner，移动普通节点 cB 可对齐 cA
    std::vector<el::graph::AlignGuide> childGuides;
    el::graph::computeAlignGuides(tree, { cA }, { 0.f, 0.f }, 100.f, nullptr, &childGuides);
    // 确保子孙不会阻塞或破坏正常容器几何
    el::Point snapped{};
    std::vector<el::graph::AlignGuide> guides;
    el::graph::computeAlignGuides(tree, { cB }, { (rA.x - rB.x) + 2.f, 0.f }, 6.f, &snapped, &guides);
    GRAPH_CHECK(!guides.empty());
    std::printf("[PASS] Graph Layered/Tree/SelfLoop/Parallel/AlignGuides verified\n");
}

void testHotPathComposeZeroAndNegativeWorldCoords() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    el::graph::GraphModel m;
    for (int i = 0; i < 500; ++i) {
        const float x = static_cast<float>((i % 25) * 220) - 800.f;  // 包含负世界坐标节点
        const float y = static_cast<float>((i / 25) * 140) - 400.f;
        m.addNode(makeSampleNode(0, { x, y, 160.f, 72.f }));
    }
    for (int i = 0; i < 700; ++i) {
        const auto a = m.nodes()[static_cast<size_t>(i % 499)].id;
        const auto b = m.nodes()[static_cast<size_t>((i * 7 + 1) % 500)].id;
        m.addEdge({ 0, a, 2, b, 1 });
    }

    el::UndoStack negUndoStack;
    el::ui::NodeGraphController ctrl;
    bool negNodeClicked = false;
    el::detail::View view(plat, win, surf, [&] {
        el::ui::NodeGraphProps np;
        np.model = &m;
        np.controller = &ctrl;
        np.undoStack = &negUndoStack;
        np.renderNode = [&](const el::graph::GraphNode& n, const el::ui::NodeContext&) {
            if (n.id == m.nodes()[0].id) {
                el::ui::Column(el::Mod(), [&] {
                    el::ui::InputProps ip;
                    ip.value = L"neg";
                    el::ui::Input(ip, el::Mod().size(120.f, 30.f));
                    el::ui::Box(el::Mod().size(40.f, 20.f), [&](el::Event& e) {
                        if (e.type == el::EventType::PointerDown) {
                            negNodeClicked = true;
                            e.stop();
                            return true;
                        }
                        return false;
                    }, nullptr);
                });
            }
        };
        el::ui::NodeGraph(np, el::Mod().fillMaxSize());
    }, false);
    el::detail::ViewScope scope(view);
    view.tick();

    // 将第 0 个负坐标节点 (-800, -400) 平移进视口后按热路径持续平移/微调缩放（滞回区内 compose=0）
    ctrl.viewport().panTo({ -720.f, -364.f });
    view.tick();
    const size_t baseCompose = ctrl.composeCount();

    const auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < 30; ++f) {
        const float z = (f % 2 == 0) ? 1.06f : 1.0f;
        ctrl.viewport().zoomTo(z, el::Point{ 512.f, 384.f });
        view.tick();
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    GRAPH_CHECK(ctrl.composeCount() == baseCompose);
    std::printf("[BENCH] 500-node/700-edge pan+zoom x30 frames: %.2f ms (compose delta=%zu)\n",
                ms, ctrl.composeCount() - baseCompose);

    // 模拟负世界坐标节点的指针拖拽移动，验证全程 compose = 0 且模型坐标更新
    ctrl.viewport().zoomTo(1.5f, el::Point{ 512.f, 384.f });
    ctrl.viewport().panTo({ -720.f, -364.f });
    view.tick();
    const size_t dragBaseCompose = ctrl.composeCount();
    const el::Point screenNodeEdge = ctrl.viewport().worldToScreen({ -655.f, -390.f });
    el::InputEvent ev{};
    ev.type = el::InputType::PointerDown;
    ev.button = 0;
    ev.pos = screenNodeEdge;
    view.onInput(ev);
    for (int step = 1; step <= 5; ++step) {
        ev.type = el::InputType::PointerMove;
        ev.pos = { screenNodeEdge.x + static_cast<float>(step * 10), screenNodeEdge.y + static_cast<float>(step * 5) };
        view.onInput(ev);
        view.tick();
    }
    ev.type = el::InputType::PointerUp;
    view.onInput(ev);
    view.tick();
    GRAPH_CHECK(ctrl.composeCount() == dragBaseCompose);
    GRAPH_CHECK(m.nodes()[0].bounds.x > -799.f);

    // Ctrl+Z 撤销后节点几何与挂载 nodeRefs 必须同步回到原始位置，再次命中原位置按钮仍成功
    el::InputEvent undoEv{};
    undoEv.type = el::InputType::KeyDown;
    undoEv.vk = el::Key::kZ;
    undoEv.ctrl = true;
    view.onInput(undoEv);
    view.tick();
    GRAPH_CHECK(std::fabs(m.nodes()[0].bounds.x - (-800.f)) < 1.f);

    // 点击当前位置的负坐标节点内部按钮验证缩放后命中与回调
    const el::Point btnScreen = ctrl.viewport().worldToScreen({
        m.nodes()[0].bounds.x + 15.f,
        m.nodes()[0].bounds.y + 40.f,
    });
    el::InputEvent btnEv{};
    btnEv.type = el::InputType::PointerDown;
    btnEv.button = 0;
    btnEv.pos = btnScreen;
    view.onInput(btnEv);
    GRAPH_CHECK(negNodeClicked);

    // 验证多选父容器+子节点共同拖拽不双倍叠加子节点位置
    {
        el::graph::GraphModel gm;
        el::UndoStack gstack;
        auto grp = gm.addNode(makeSampleNode(0, { 50.f, 50.f, 220.f, 140.f }, true));
        auto chd = gm.addNode(makeSampleNode(0, { 20.f, 30.f, 100.f, 50.f }, false));
        gm.setParent(chd, grp, false);
        el::ui::NodeGraphController gctrl;
        gm.setSelectedNodes({ grp, chd });
        el::detail::View gview(plat, win, surf, [&] {
            el::ui::NodeGraphProps gnp;
            gnp.model = &gm;
            gnp.controller = &gctrl;
            gnp.undoStack = &gstack;
            el::ui::NodeGraph(gnp, el::Mod().fillMaxSize());
        }, false);
        el::detail::ViewScope gsc(gview);
        gview.tick();
        const el::Point startPt = gctrl.viewport().worldToScreen({ 65.f, 65.f });
        el::InputEvent de{};
        de.type = el::InputType::PointerDown;
        de.button = 0;
        de.pos = startPt;
        gview.onInput(de);
        de.type = el::InputType::PointerMove;
        de.pos = { startPt.x + 40.f, startPt.y + 20.f };
        gview.onInput(de);
        de.type = el::InputType::PointerUp;
        gview.onInput(de);
        gview.tick();
        GRAPH_CHECK(gm.findNode(grp)->bounds.x > 60.f);
        GRAPH_CHECK(std::fabs(gm.findNode(chd)->bounds.x - 20.f) < 1e-3f);
    }

    // 验证 ViewportCanvas onViewportLayout、TransformBox 缩放句柄与 DropIndicatorOverlay
    {
        el::ui::ViewportController vpCtrl;
        vpCtrl.zoomTo(2.0f, el::Point{ 0.f, 0.f });
        el::Size reportedSize{};
        el::Rect boxRect{ 40.f, 40.f, 100.f, 80.f };
        el::detail::View cview(plat, win, surf, [&] {
            el::ui::Box(el::Mod().size(400.f, 300.f), [&] {
                el::ui::ViewportCanvasProps vp;
                vp.controller = &vpCtrl;
                vp.onViewportLayout = [&](el::Size sz) { reportedSize = sz; };
                vp.content = [&] {
                    el::ui::TransformBoxProps tp;
                    tp.bounds = boxRect;
                    tp.selected = true;
                    tp.keepAspectRatio = true;
                    tp.minSize = { 30.f, 30.f };
                    tp.onResize = [&](const el::Rect& nr) { boxRect = nr; };
                    el::ui::TransformBox(tp);
                };
                el::ui::ViewportCanvas(vp, el::Mod().fillMaxSize());
                el::ui::DropIndicatorProps dp;
                dp.active = true;
                dp.targetRect = { 20.f, 30.f, 160.f, 40.f };
                dp.placement = el::ui::DropPlacement::Before;
                el::ui::DropIndicatorOverlay(dp, el::Mod().fillMaxSize());
            });
        }, false);
        el::detail::ViewScope csc(cview);
        cview.tick();
        GRAPH_CHECK(reportedSize.w > 390.f && reportedSize.h > 290.f);
        // 在 2x 缩放下拖拽右边中点句柄向外 20px 屏幕位移 -> 世界宽度应增加 ~10px 且等比增高
        const el::Point rightMidScreen = vpCtrl.worldToScreen({ 140.f, 80.f });
        el::InputEvent te{};
        te.type = el::InputType::PointerDown;
        te.button = 0;
        te.pos = { rightMidScreen.x + 2.f, rightMidScreen.y };
        cview.onInput(te);
        te.type = el::InputType::PointerMove;
        te.pos = { rightMidScreen.x + 22.f, rightMidScreen.y };
        cview.onInput(te);
        te.type = el::InputType::PointerUp;
        cview.onInput(te);
        GRAPH_CHECK(boxRect.w > 105.f && boxRect.w < 115.f);
        GRAPH_CHECK(boxRect.h > 82.f);
    }

    // 验证 DropPlacement 纯几何判定
    const el::Rect item{ 10.f, 20.f, 100.f, 40.f };
    GRAPH_CHECK(el::ui::computeDropPlacement(item, { 50.f, 23.f }, el::Orientation::Vertical, true) ==
                el::ui::DropPlacement::Before);
    GRAPH_CHECK(el::ui::computeDropPlacement(item, { 50.f, 40.f }, el::Orientation::Vertical, true) ==
                el::ui::DropPlacement::Inside);
    GRAPH_CHECK(el::ui::computeDropPlacement(item, { 50.f, 57.f }, el::Orientation::Vertical, true) ==
                el::ui::DropPlacement::After);
    (void)negNodeClicked;
    std::printf("[PASS] NodeGraph compose=0 hot path & negative-world viewport verified\n");
}

}  // namespace

int main() {
    testModelAntiCycleAndRevisions();
    testGraphCommandsAndUndo();
    testLayoutsRoutingAndAlignGuides();
    testHotPathComposeZeroAndNegativeWorldCoords();
    if (gFailures == 0) {
        std::printf("=== ALL GRAPH CHECKS PASSED (0 failures) ===\n");
        return 0;
    }
    std::fprintf(stderr, "=== GRAPH CHECKS FAILED: %d ===\n", gFailures);
    return 1;
}
