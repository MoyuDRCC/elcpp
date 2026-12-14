// 组件规范 · 扩展组：自绘节点 PaintBox（EX-1）/ 内存位图（EX-2）/ 跨线程投递（EX-4）。
// 三个扩展都靠"给调用方一个口子"，页面按用法而不是按源码组织示例。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/fs/fs.h"
#include "el/gfx/image.h"
#include "ui/primitives.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace showcase {
namespace {

// ---------------- 自绘节点 PaintBox ----------------

// 取景器：三分构图线、四角标、中心准星与 LIVE 角标，全部在自身矩形内手绘
void paintViewfinder(Canvas& c, const Rect& r) {
    c.fillRect(r, Color(0xFF101216));
    // 画面区按 16:9 居中，四周留黑边（letterbox）
    const float k = std::min(r.w / 16.f, r.h / 9.f);
    const Rect frame{ r.x + (r.w - 16.f * k) * 0.5f, r.y + (r.h - 9.f * k) * 0.5f, 16.f * k, 9.f * k };
    c.fillRect(frame, Color(0xFF1B2028));

    const Color grid = Color(0x22FFFFFF);
    for (int i = 1; i < 3; ++i) {
        const float x = frame.x + frame.w * (float)i / 3.f;
        const float y = frame.y + frame.h * (float)i / 3.f;
        c.drawLine({ x, frame.y }, { x, frame.bottom() }, grid, 1.f);
        c.drawLine({ frame.x, y }, { frame.right(), y }, grid, 1.f);
    }

    // 四角标：臂长取画面短边的 18%，线宽随画面缩放
    const float len = std::min(frame.w, frame.h) * 0.18f;
    const float stroke = std::max(1.5f, len * 0.07f);
    const Color mark = Tok::color(Tk::kColorPrimary);
    c.drawLine({ frame.x, frame.y }, { frame.x + len, frame.y }, mark, stroke);
    c.drawLine({ frame.x, frame.y }, { frame.x, frame.y + len }, mark, stroke);
    c.drawLine({ frame.right(), frame.y }, { frame.right() - len, frame.y }, mark, stroke);
    c.drawLine({ frame.right(), frame.y }, { frame.right(), frame.y + len }, mark, stroke);
    c.drawLine({ frame.x, frame.bottom() }, { frame.x + len, frame.bottom() }, mark, stroke);
    c.drawLine({ frame.x, frame.bottom() }, { frame.x, frame.bottom() - len }, mark, stroke);
    c.drawLine({ frame.right(), frame.bottom() }, { frame.right() - len, frame.bottom() }, mark, stroke);
    c.drawLine({ frame.right(), frame.bottom() }, { frame.right(), frame.bottom() - len }, mark, stroke);

    // 中心准星
    const Point center = frame.center();
    const float arm = len * 0.45f;
    c.drawLine({ center.x - arm, center.y }, { center.x + arm, center.y }, mark.withAlpha(0.7f), 1.f);
    c.drawLine({ center.x, center.y - arm }, { center.x, center.y + arm }, mark.withAlpha(0.7f), 1.f);

    // LIVE 角标与分辨率说明
    c.fillEllipse(Rect{ frame.x + 10.f, frame.y + 10.f, 8.f, 8.f }, Color(0xFFE5484D));
    paintText(c, L"LIVE", makeFont(Tk::kFontSizeXs, 600), Rect{ frame.x + 24.f, frame.y + 6.f, 60.f, 16.f },
              Color(0xFFF2F4F7), Align::Start, false, true);
    paintText(c, L"1920×1080 · 10fps", makeMono(11.f),
              Rect{ frame.x + 10.f, frame.bottom() - 22.f, std::max(0.f, frame.w - 20.f), 16.f },
              Color(0x99FFFFFF), Align::End, false, true);
}

// 取景器按可用宽度定高：measure 收到的是父容器内容区约束
Size measureSixteenByNine(const Constraints& c) {
    const float w = isFinite(c.maxW) ? c.maxW : 480.f;
    return { w, w * 9.f / 16.f };
}

void demoPaintBoxViewfinder() {
    PaintBox({ .measure = measureSixteenByNine, .paint = paintViewfinder }, Mod().radius(8.f));
}

// 参与排版：固定边长的仪表盘 + 吃掉剩余宽度的柱状图
void paintGauge(Canvas& c, const Rect& r) {
    c.fillRoundRect(r, 8.f, Tok::color(Tk::kColorBgHover));
    const Point center = r.center();
    const float radius = std::min(r.w, r.h) * 0.34f;
    c.fillEllipse(Rect{ center.x - radius, center.y - radius, radius * 2.f, radius * 2.f },
                  Tok::color(Tk::kColorPrimary).withAlpha(0.16f));
    c.fillEllipse(Rect{ center.x - radius * 0.55f, center.y - radius * 0.55f, radius * 1.1f, radius * 1.1f },
                  Tok::color(Tk::kColorBgCard));
    paintText(c, L"72%", makeFont(Tk::kFontSizeLg, 600),
              Rect{ r.x, center.y - 10.f, r.w, 22.f }, Tok::color(Tk::kColorTextPrimary), Align::Center, false, true);
}

void paintBars(Canvas& c, const Rect& r) {
    c.fillRoundRect(r, 8.f, Tok::color(Tk::kColorBgHover));
    const float pad = 12.f;
    const Rect inner{ r.x + pad, r.y + pad, std::max(0.f, r.w - pad * 2.f), std::max(0.f, r.h - pad * 2.f) };
    static const float kValues[] = { 0.35f, 0.62f, 0.48f, 0.86f, 0.55f, 0.72f, 0.40f };
    const int count = static_cast<int>(std::size(kValues));
    const float gap = 8.f;
    const float barW = std::max(2.f, (inner.w - gap * (float)(count - 1)) / (float)count);
    for (int i = 0; i < count; ++i) {
        const float h = inner.h * kValues[i];
        const Rect bar{ inner.x + (float)i * (barW + gap), inner.bottom() - h, barW, h };
        c.fillRoundRect(bar, std::min(barW * 0.5f, 3.f), Tok::color(Tk::kColorPrimary).withAlpha(0.75f));
    }
}

Size measureGauge(const Constraints&) { return { 96.f, 96.f }; }
Size measureBars(const Constraints& c) { return { isFinite(c.maxW) ? c.maxW : 240.f, 96.f }; }

void demoPaintBoxLayout() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Stretch), [&] {
        PaintBox({ .measure = measureGauge, .paint = paintGauge });
        PaintBox({ .measure = measureBars, .paint = paintBars }, Mod().growWeight(1.f));
    });
}

// 裁剪：自绘内容画出边界，落笔被裁到自身矩形；点击由外层带事件的 Box 接管
void paintOverflowStripes(Canvas& c, const Rect& r) {
    c.fillRoundRect(r, 8.f, Color(0xFF14161A));
    const Color stripe = Tok::color(Tk::kColorPrimary).withAlpha(0.5f);
    for (float x = r.x - r.h; x < r.right(); x += 14.f) {
        c.drawLine({ x, r.bottom() }, { x + r.h, r.y }, stripe, 3.f);
    }
    paintText(c, L"点击整块", makeFont(Tk::kFontSizeSm, 600), r, Color(0xFFF2F4F7), Align::Center, false, true);
}

void demoPaintBoxClip() {
    auto clicks = UseState(0);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Box(Mod().size(180.f, 84.f), makeClickHandler([clicks] { clicks.set(clicks.peek() + 1); }), [&] {
            PaintBox({ .measure = [](const Constraints&) { return Size{ 180.f, 84.f }; }, .paint = paintOverflowStripes });
        });
        StyledText(L"已点击 " + std::to_wstring(clicks.get()) + L" 次（PaintBox 自己不命中，靠外层 Box）",
                   makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary, Mod(), Align::Start, 2);
    });
}

const Example kPaintBoxExamples[] = {
    { "取景器", "measure 按父容器宽度报 16:9，paint 在自身矩形内画构图线、四角标与 LIVE 角标；文字与线条都直接走 Canvas。",
      demoPaintBoxViewfinder,
      R"cpp(PaintBox({ .measure = [](const Constraints& c) {
               const float w = isFinite(c.maxW) ? c.maxW : 480.f;
               return Size{ w, w * 9.f / 16.f };
           },
           .paint = [](Canvas& c, const Rect& r) {
               c.fillRect(r, Color(0xFF101216));
               c.drawLine({ r.x, r.y }, { r.x + 40.f, r.y }, Tok::color(Tk::kColorPrimary), 2.f);
               paintText(c, L"LIVE", Tok::font(Tk::kFontBase), r, Color(0xFFF2F4F7), Align::Center, false, true);
           } }));)cpp" },
    { "参与父容器排版", "返回的尺寸就是节点尺寸：固定边长的仪表盘与 growWeight 的柱状图并排，剩余宽度由父容器分配。",
      demoPaintBoxLayout,
      R"cpp(Row(Mod().gapSize(8.f).alignItems(Align::Stretch), [&] {
    PaintBox({ .measure = [](const Constraints&) { return Size{ 96.f, 96.f }; }, .paint = paintGauge });
    PaintBox({ .measure = [](const Constraints& c) { return Size{ c.maxW, 96.f }; }, .paint = paintBars },
             Mod().growWeight(1.f));
});)cpp" },
    { "裁剪与外层点击", "paint 里画出边界的内容被裁到自身矩形；PaintBox 不参与命中测试，点击交给外套的带事件 Box。",
      demoPaintBoxClip,
      R"cpp(Box(Mod().size(180.f, 84.f), makeClickHandler([clicks] { clicks.set(clicks.peek() + 1); }), [&] {
    PaintBox({ .measure = [](const Constraints&) { return Size{ 180.f, 84.f }; }, .paint = paintOverflowStripes });
}));)cpp" },
};

const ApiRow kPaintBoxProps[] = {
    { "measure", "function<Size(const Constraints&)>", "", "按父容器内容区约束报尺寸；为空时尺寸完全交给 Modifier" },
    { "paint", "function<void(Canvas&, const Rect&)>", "", "在 rect（节点绝对矩形，窗口坐标）内自绘，已按该矩形裁剪" },
};

const char* const kPaintBoxTokens[] = { "color.primary", "color.bg.card", "color.bg.hover", "color.text.primary" };

// ---------------- 内存位图（EX-2） ----------------

// 一块 RGBA 渐变环：中心不透明、四周半透明，顺带验证 alpha 预乘
std::vector<uint8_t> makeGradientRgba(int w, int h, int seed) {
    std::vector<uint8_t> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                  static_cast<std::size_t>(x)) * 4u];
            const float u = (float)x / (float)(w - 1);
            const float v = (float)y / (float)(h - 1);
            const float phase = (float)seed * 0.9f;
            p[0] = (uint8_t)((0.5f + 0.5f * std::sin(u * 6.28f + phase)) * 255.f);
            p[1] = (uint8_t)((0.5f + 0.5f * std::sin(v * 6.28f + phase)) * 255.f);
            p[2] = (uint8_t)(255.f * (0.30f + 0.70f * v));
            const float dx = u - 0.5f, dy = v - 0.5f;
            p[3] = (dx * dx + dy * dy) < 0.16f ? 255 : 96;
        }
    }
    return pixels;
}

std::vector<uint8_t> readFileBytes(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::wstring bytesText(const wchar_t* label, std::size_t bytes) {
    return std::wstring(label) + L" " + std::to_wstring((bytes + 1023u) / 1024u) + L" KB";
}

void demoMemoryRgba() {
    // 句柄在组合期创建一次；之后每帧只 acquireHandle，不重复转换像素
    auto handle = UseState(ImageHandle{});
    const std::vector<uint8_t>& pixels = UseMemo<std::vector<uint8_t>>(1, [] { return makeGradientRgba(96, 64, 0); });
    ImageStore* store = imagesOrNull();
    if (store != nullptr && !handle.peek().valid()) {
        handle.set(store->createRgba(96, 64, 0, pixels.data()));
    }
    const ImageHandle now = handle.get();
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        // 不写尺寸：首选尺寸取自句柄（96×64）
        Image({ .handle = now, .fit = ImageFit::Cover }, Mod().radius(Tok::number(Tk::kRadiusSm)));
        Image({ .handle = now, .fit = ImageFit::Contain }, Mod().size(64.f, 64.f));
        Column(Mod().gapSize(2.f), [&] {
            StyledText(L"createRgba 96×64 · 句柄 #" + std::to_wstring(now.id),
                       makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
            StyledText(store != nullptr ? bytesText(L"位图常驻", store->bytesInUse()) : std::wstring(L"无图像存储"),
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

void demoMemoryDecode() {
    // 编码字节直接交接：PNG / JPEG / BMP 由后端解码，store 不保留原始字节
    static const std::vector<uint8_t> kPng = readFileBytes("images/theme-light.png");
    auto handle = UseState(ImageHandle{});
    ImageStore* store = imagesOrNull();
    if (store != nullptr && !handle.peek().valid() && !kPng.empty()) {
        handle.set(store->create(kPng.data(), kPng.size()));
    }
    const ImageHandle now = handle.get();
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Image({ .handle = now, .fit = ImageFit::Cover },
              Mod().size(160.f, 100.f).radius(Tok::number(Tk::kRadiusMd)));
        Column(Mod().gapSize(2.f), [&] {
            StyledText(bytesText(L"PNG 字节", kPng.size()) + L" → create() 解出 " +
                           std::to_wstring((int)now.width) + L"×" + std::to_wstring((int)now.height),
                       makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
            StyledText(now.valid() ? L"句柄有效，尺寸随句柄返回，组件不必再查 store"
                                   : L"解码失败：句柄无效，Image 显示占位块",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

void demoMemoryLive() {
    // 相机预览的写法：抓到新帧就释放上一张再提交新的，永远只驻留一张位图
    auto handle = UseState(ImageHandle{});
    auto shots = UseState(0);
    const int shot = shots.get();
    ImageStore* store = imagesOrNull();
    if (store != nullptr && !handle.peek().valid()) {
        const std::vector<uint8_t> pixels = makeGradientRgba(120, 80, shot);
        handle.set(store->createRgba(120, 80, 0, pixels.data()));
    }
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Image({ .handle = handle.get(), .fit = ImageFit::Cover },
              Mod().size(120.f, 80.f).radius(Tok::number(Tk::kRadiusSm)));
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            Button({ .label = L"抓取下一帧",
                     .onClick = [handle, shots] {
                         ImageStore* s = imagesOrNull();
                         if (s == nullptr) return;
                         const int next = shots.peek() + 1;
                         s->release(handle.peek());   // 先还旧的：谁创建谁释放
                         const std::vector<uint8_t> pixels = makeGradientRgba(120, 80, next);
                         handle.set(s->createRgba(120, 80, 0, pixels.data()));
                         shots.set(next);
                     } });
            StyledText(L"第 " + std::to_wstring(shot) + L" 帧 · 字节预算超限时后端按 LRU 回收",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

const Example kMemoryExamples[] = {
    { "RGBA 直传", "createRgba 把相机 / 解码器给的像素直接交上去：句柄尺寸随返回值带回，Image 按 fit 摆放。",
      demoMemoryRgba,
      R"cpp(const std::vector<uint8_t>& pixels = UseMemo<std::vector<uint8_t>>(1, [] {
    return makeGradientRgba(96, 64, 0);          // RGBA8888，stride 传 0 表示 width * 4
});
auto handle = UseState(ImageHandle{});
if (ImageStore* store = imagesOrNull(); store && !handle.peek().valid()) {
    handle.set(store->createRgba(96, 64, 0, pixels.data()));
}
Image({ .handle = handle.get(), .fit = ImageFit::Cover }, Mod().size(96.f, 64.f));)cpp" },
    { "内存解码", "create 收编码字节（PNG / JPEG / BMP），后端按原尺寸解码；同一句柄每帧只取位图，不重复解码。",
      demoMemoryDecode,
      R"cpp(static const std::vector<uint8_t> kPng = readFileBytes(L"images/theme-light.png");
if (ImageStore* store = imagesOrNull(); store && !handle.peek().valid()) {
    handle.set(store->create(kPng.data(), kPng.size()));
}
Image({ .handle = handle.get(), .fit = ImageFit::Cover }, Mod().size(160.f, 100.f));)cpp" },
    { "换帧与释放", "每抓一帧先 release 旧句柄再提交新句柄；预算（setBudget）超限时最久未用的位图被回收。",
      demoMemoryLive,
      R"cpp(Button({ .label = L"抓取下一帧", .onClick = [handle, shots] {
    ImageStore* s = imagesOrNull();
    const int next = shots.peek() + 1;
    s->release(handle.peek());                    // 先还旧的
    const std::vector<uint8_t> pixels = makeGradientRgba(120, 80, next);
    handle.set(s->createRgba(120, 80, 0, pixels.data()));
    shots.set(next);
} });
images()->setBudget(64u * 1024u * 1024u);          // 默认 32MB，与路径图像共用一份预算)cpp" },
};

const ApiRow kMemoryProps[] = {
    { "ImageProps::handle", "ImageHandle", "", "内存位图句柄，非空时优先于 src；尺寸取句柄，不走懒加载" },
    { "ImageStore::create", "ImageHandle(const void*, size_t)", "", "编码字节解码（PNG / JPEG / BMP，多帧取首帧）" },
    { "ImageStore::createRgba", "ImageHandle(int w, int h, int stride, const void*)", "",
      "RGBA8888 直传，stride <= 0 表示 w*4，alpha 未预乘" },
    { "ImageStore::acquireHandle", "ImageRef(ImageHandle)", "", "取本帧位图并登记使用；无效或已回收返回空" },
    { "ImageStore::release", "void(ImageHandle)", "", "立即释放并归还字节，句柄失效" },
    { "ImageStore::setBudget", "void(size_t)", "32MB", "路径图像与内存句柄共用的字节预算，超限按 LRU 回收" },
};

const char* const kMemoryTokens[] = { "color.bg.hover", "color.text.placeholder", "radius.sm" };

// ---------------- 跨线程投递（EX-4） ----------------

void demoPostDeliver() {
    auto status = UseState<std::wstring>(L"空闲");
    auto done = UseState(0);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Button({ .label = L"后台算 600ms", .type = ButtonType::Primary,
                 .onClick = [status, done] {
                     App* app = hostApp();
                     status.set(L"后台计算中…");
                     if (app == nullptr) return;
                     // 真实后台线程：算完只交值语义数据，用 post 搬运回 UI 线程
                     spawnWorker([app, status, done] {
                         std::this_thread::sleep_for(std::chrono::milliseconds(600));
                         app->post([status, done] {
                             status.set(L"结果已回到 UI 线程");
                             done.set(done.peek() + 1);
                         });
                     });
                 } });
        Column(Mod().gapSize(2.f), [&] {
            StyledText(status.get(), makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
            StyledText(L"已完成 " + std::to_wstring(done.get()) + L" 次", makeFont(Tk::kFontSizeXs),
                       Tk::kColorTextSecondary);
        });
    });
}

void demoPostBatch() {
    auto status = UseState<std::wstring>(L"空闲");
    auto count = UseState(0);
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Button({ .label = L"一次投递 5 条",
                 .onClick = [status, count] {
                     App* app = hostApp();
                     status.set(L"投递中…");
                     if (app == nullptr) return;
                     spawnWorker([app, status, count] {
                         for (int i = 0; i < 5; ++i) {
                             app->post([count] { count.set(count.peek() + 1); });
                         }
                         app->post([status] { status.set(L"5 条已按提交顺序执行，只重组一次"); });
                     });
                 } });
        Column(Mod().gapSize(2.f), [&] {
            StyledText(status.get(), makeFont(Tk::kFontSizeSm), Tk::kColorTextRegular);
            StyledText(L"累计 " + std::to_wstring(count.get()) + L" 条", makeFont(Tk::kFontSizeXs),
                       Tk::kColorTextSecondary);
        });
    });
}

const Example kPostExamples[] = {
    { "后台结果回投递", "任意线程可调用 post：回调在 UI 线程帧首执行，闭包按值捕获状态句柄，界面只重组一次。",
      demoPostDeliver,
      R"cpp(Button({ .label = L"后台算 600ms", .onClick = [status, done] {
    App* app = hostApp();
    status.set(L"后台计算中…");
    spawnWorker([app, status, done] {
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        app->post([status, done] {            // 从任意线程投递，UI 线程帧首执行
            status.set(L"结果已回到 UI 线程");
            done.set(done.peek() + 1);
        });
    });
});)cpp" },
    { "一帧内合并", "同一帧投递的多条消息按提交顺序执行，脏标记合并成一次重组；跨线程只传值语义数据。",
      demoPostBatch,
      R"cpp(for (int i = 0; i < 5; ++i) {
    app->post([count] { count.set(count.peek() + 1); });   // 5 条 → 1 次重组
}
app->post([status] { status.set(L"5 条已按提交顺序执行"); });)cpp" },
    { "窗口销毁后丢弃", "绑定窗口的投递持有该窗口的存活令牌：窗口先销毁，未执行的消息整条丢弃，不会碰到已释放的槽表。",
      demoPostDeliver,
      R"cpp(// 绑定主窗口：窗口销毁后未执行的消息被丢弃（不是延迟执行）
app->post(mainWindow, [status] { status.set(L"主窗口还活着才会执行"); });

// 进程级消息不绑定窗口，托盘 / 全局状态用它
app->post([] { /* 与窗口无关的工作 */ });)cpp" },
};

const ApiRow kPostProps[] = {
    { "App::post(fn)", "void(std::function<void()>)", "", "进程级消息：任意线程可调用，UI 线程帧首按提交顺序执行" },
    { "App::post(window, fn)", "void(Window*, std::function<void()>)", "", "窗口级消息：该窗口销毁后未执行的被丢弃" },
    { "时机", "—", "", "帧首冲洗；一帧多次投递合并为一次重组，跨线程只传值语义数据" },
};

const char* const kPostTokens[] = { "color.primary", "color.text.secondary" };


// ---------------- 文件 / 目录选择对话框 ----------------

// 小字号说明文字：在 font.base 上覆盖字号，行高交回字体自身
void note(const std::wstring& text) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.lineHeight = 0.f;
    Text(TextProps{ .content = text, .color = Tk::kColorTextSecondary, .wrap = true, .fontSpec = &font });
}

// 结果回显：一行一个绝对路径；空集合说明"取消返回空"
void emitPickedPaths(const std::vector<std::wstring>& paths) {
    if (paths.empty()) {
        note(L"尚未选择（取消时返回空 vector）");
        return;
    }
    Column(Modifier{}.fillMaxWidth().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        for (const std::wstring& path : paths) {
            Text(TextProps{ .content = path, .color = Tk::kColorTextPrimary, .ellipsis = true, .wrap = false },
                 Modifier{}.fillMaxWidth()
                     .padding(Tok::number(Tk::kSpaceSm), Tok::number(Tk::kSpaceXs))
                     .radius(Tok::number(Tk::kRadiusSm))
                     .background(Tok::color(Tk::kColorBgPage)));
        }
    });
}

// 打开文件：多选 + 两个类型过滤器，确认后把绝对路径写回状态
void demoFileDialogOpen() {
    auto picked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{});
    const std::vector<std::wstring>& paths = picked.get();

    Column(Modifier{}.fillMaxWidth().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"打开文件…",
                     .type = ButtonType::Primary,
                     .onClick = [picked] {
                         FileDialogOptions options;
                         options.mode = FileDialogMode::OpenFile;
                         options.multiple = true;
                         options.filters = { { L"图片", L".png,.jpg,.tif" }, { L"文本", L".txt,.md,.log" } };
                         options.title = L"选择要导入的文件";
                         picked.set(showFileDialog(options));   // 同步：内部跑嵌套帧循环
                     } });
            note(L"多选 · 类型过滤 · 双击文件即确认");
        });
        emitPickedPaths(paths);
    });
}

// 选择目录：未选中任何目录时按钮是「选择此目录」
void demoFileDialogDirectory() {
    auto picked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{});
    const std::vector<std::wstring>& paths = picked.get();

    Column(Modifier{}.fillMaxWidth().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"选择目录…",
                     .onClick = [picked] {
                         FileDialogOptions options;
                         options.mode = FileDialogMode::OpenDirectory;
                         options.title = L"选择导入目录";
                         picked.set(showFileDialog(options));
                     } });
            note(L"路径栏可回车跳转 · Backspace 上一级 · Esc 取消");
        });
        emitPickedPaths(paths);
    });
}

// 保存文件：带默认文件名、自动补扩展名与行内覆盖确认
void demoFileDialogSave() {
    auto picked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{});
    const std::vector<std::wstring>& paths = picked.get();

    Column(Modifier{}.fillMaxWidth().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"另存为…",
                     .onClick = [picked] {
                         FileDialogOptions options;
                         options.mode = FileDialogMode::SaveFile;
                         options.title = L"导出报告";
                         options.defaultName = L"report.png";
                         options.filters = { { L"PNG 图片", L".png" }, { L"文本文件", L".txt,.md" } };
                         options.confirmOverwrite = true;
                         picked.set(showFileDialog(options));
                     },
                     .iconName = L"save" });
            note(L"默认文件名 · 自动补扩展名 · 同名文件覆盖提示");
        });
        emitPickedPaths(paths);
    });
}

// 自定义尺寸：宽高就是窗口初始尺寸，最大化与缩放交给窗口系统
void demoFileDialogSized() {
    auto picked = UseState<std::vector<std::wstring>>(std::vector<std::wstring>{});
    const std::vector<std::wstring>& paths = picked.get();

    Column(Modifier{}.fillMaxWidth().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Modifier{}.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = L"大窗口选图…",
                     .onClick = [picked] {
                         FileDialogOptions options;
                         options.mode = FileDialogMode::OpenFile;
                         options.multiple = true;
                         options.filters = { { L"图片", L".png,.jpg,.tif" } };
                         options.width = 1100.f;    // 窗口初始尺寸（DIP）
                         options.height = 760.f;
                         picked.set(showFileDialog(options));
                     } });
            note(L"独立窗口：标题栏可最大化/还原，四边可拖拽缩放");
        });
        emitPickedPaths(paths);
    });
}

const Example kFileDialogExamples[] = {
    { "打开文件（多选 + 过滤器）",
      "showFileDialog 是同步接口：内部开一个属主子窗口并把调用线程借给 UI 跑嵌套帧循环，返回时用户已经选完或取消。",
      demoFileDialogOpen,
      R"cpp(FileDialogOptions options;
options.mode = FileDialogMode::OpenFile;
options.multiple = true;
options.filters = { { L"图片", L".png,.jpg,.tif" }, { L"文本", L".txt,.md,.log" } };
options.initialDir = L"";                     // 空 = 用户主目录，也可传入指定目录路径

std::vector<std::wstring> paths = showFileDialog(options);   // 取消返回空
for (const std::wstring& path : paths) {
    // path 是绝对路径，可直接交给文件读取
}
)cpp" },
    { "选择目录",
      "目录模式只看目录：选中目录返回它，未选中返回当前目录（按钮文案随之变成「选择此目录」）；支持就地新建文件夹。",
      demoFileDialogDirectory,
      R"cpp(FileDialogOptions options;
options.mode = FileDialogMode::OpenDirectory;
options.title = L"选择导入目录";

std::vector<std::wstring> dirs = showFileDialog(options);
const std::wstring dir = dirs.empty() ? std::wstring() : dirs.front();
)cpp" },
    { "保存文件（另存为 + 覆盖确认）",
      "SaveFile 模式提供文件名输入区：点击列表文件自动回填、无后缀时按当前过滤类型自动补全，目标已存在时在行内提示覆盖确认。",
      demoFileDialogSave,
      R"cpp(FileDialogOptions options;
options.mode = FileDialogMode::SaveFile;
options.title = L"导出报告";
options.defaultName = L"report.png";
options.filters = { { L"PNG 图片", L".png" }, { L"文本文件", L".txt,.md" } };
options.confirmOverwrite = true;

std::vector<std::wstring> paths = showFileDialog(options);
const std::wstring target = paths.empty() ? std::wstring() : paths.front();
)cpp" },
    { "自定义尺寸与最大化",
      "对话框是独立窗口：宽高即初始尺寸，标题栏双击或点按钮切最大化，四边可拖拽缩放，大小不消耗应用窗口的空间。",
      demoFileDialogSized,
      R"cpp(FileDialogOptions options;
options.mode = FileDialogMode::OpenFile;
options.filters = { { L"图片", L".png,.jpg,.tif" } };
options.width = 1100.f;      // 窗口初始尺寸（DIP），0 = 默认 860×600
options.height = 760.f;

std::vector<std::wstring> paths = showFileDialog(options);
)cpp" },
};

const ApiRow kFileDialogProps[] = {
    { "mode", "FileDialogMode", "OpenFile", "OpenFile 选文件 / OpenDirectory 选目录 / SaveFile 保存文件" },
    { "multiple", "bool", "true", "文件模式多选；单选、目录与保存模式下一次只交一项" },
    { "filters", "std::vector<FileFilter>", "{}", "类型过滤器（label + 扩展名列表），下拉末尾自动追加「所有文件」" },
    { "initialDir", "std::wstring", "空", "起始目录；空或不可读时退回用户主目录" },
    { "defaultName", "std::wstring", "空", "SaveFile 模式下的默认文件名" },
    { "confirmOverwrite", "bool", "true", "SaveFile 模式下目标已存在时给出行内覆盖确认" },
    { "title", "std::wstring", "空", "标题；空时按模式取「打开文件」/「选择目录」/「保存文件」" },
    { "showFileDialog(options)", "std::vector<std::wstring>", "", "同步入口，返回规范化绝对路径；取消返回空 vector" },
};

const ApiRow kFileDialogBehavior[] = {
    { "调用位置", "只在事件回调里", "", "按钮点击 / 快捷键 / 菜单命令；帧回调里调用直接返回空并记日志" },
    { "重入", "单层", "", "同一时刻只允许一个对话框，嵌套调用返回空" },
    { "枚举与刷新", "后台线程", "", "切目录即作废旧请求，超过 5 秒提示超时并支持重试；F5 刷新当前目录" },
    { "导航与搜索", "完整流程", "", "前进/后退历史、面包屑点击跳转、点击路径编辑、实时搜索、新建文件夹、多列排序" },
    { "键盘", "全流程可用", "", "↑↓/Home/End/PgUp/PgDn · Space 选中 · Enter 确认 · Backspace/Alt+←→↑ 导航 · Ctrl+F 搜索 · Ctrl+L 编辑路径 · Ctrl+H 隐藏文件 · Esc 分层关闭" },
    { "选择模型", "单击切换", "", "多选文件模式下单击切换、Shift+连选、Ctrl+A 全选；双击目录进入、双击文件确认" },
};

const char* const kFileDialogTokens[] = {
    "color.primary", "color.primary.subtle", "color.bg.page", "color.bg.hover", "color.border.base",
    "color.border.light", "color.text.primary", "color.text.regular", "color.text.secondary",
    "radius.sm", "radius.md", "space.xs", "space.sm", "space.md", "icon.md", "icon.chevron-down",
};

// ---------------- 毛玻璃表面与多字体回退链（EX-5） ----------------

void demoBackdropBlurSurface() {
    auto blurPreset = UseState<int>(2);    // 0: 0px, 1: 8px, 2: 16px, 3: 28px
    auto satPreset = UseState<int>(1);     // 0: 1.0, 1: 1.5, 2: 2.0
    auto tintPreset = UseState<int>(1);    // 0: 0.22, 1: 0.38, 2: 0.65
    auto lastMenuCmd = UseState<std::wstring>(L"未点击");

    static constexpr float kSigmas[] = { 0.f, 8.f, 16.f, 28.f };
    static constexpr float kSats[] = { 1.0f, 1.5f, 2.0f };
    static constexpr float kTintAlphas[] = { 0.22f, 0.38f, 0.65f };
    const float sigma = kSigmas[blurPreset.get()];
    const float sat = kSats[satPreset.get()];
    const float tintAlpha = kTintAlphas[tintPreset.get()];
    const bool dark = Theme::current().dark();

    static const std::vector<DropdownItem> kGlassMenuItems = {
        { L"blur", L"浮层菜单项（drawMenuSurface）", L"layers" },
        { L"copy", L"复制当前参数预设", L"copy" },
        { L"", L"", L"", false, true },
        { L"reset", L"恢复默认预设", L"refresh" },
    };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            StyledText(L"模糊 σ:", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            const wchar_t* sLabels[] = { L"0px", L"8px", L"16px", L"28px" };
            for (int i = 0; i < 4; ++i) {
                Button({ .label = sLabels[i],
                         .type = blurPreset.get() == i ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [blurPreset, i] { blurPreset.set(i); } });
            }
            StyledText(L"饱和度:", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            const wchar_t* satLabels[] = { L"1.0x", L"1.5x", L"2.0x" };
            for (int i = 0; i < 3; ++i) {
                Button({ .label = satLabels[i],
                         .type = satPreset.get() == i ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [satPreset, i] { satPreset.set(i); } });
            }
            StyledText(L"底色透明度:", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            const wchar_t* aLabels[] = { L"22%", L"38%", L"65%" };
            for (int i = 0; i < 3; ++i) {
                Button({ .label = aLabels[i],
                         .type = tintPreset.get() == i ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [tintPreset, i] { tintPreset.set(i); } });
            }
        });

        // 不给外层加圆角裁剪（保持 layerDepth_ == 0），确保 Direct2D 1.1 实时采样背后的彩色内容做高斯模糊
        PaintBox({
            .measure = [](const Constraints& c) -> Size {
                return { isFinite(c.maxW) ? c.maxW : 480.f, 196.f };
            },
            .paint = [sigma, sat, tintAlpha, dark](Canvas& c, const Rect& r) {
                LinearGradient bgGrad;
                bgGrad.start = { r.x, r.y };
                bgGrad.end = { r.right(), r.bottom() };
                bgGrad.count = 3;
                bgGrad.stops[0] = { 0.f, dark ? Color(0xFF1A2540u) : Color(0xFFDCEBFFu) };
                bgGrad.stops[1] = { 0.5f, dark ? Color(0xFF2E1E4Au) : Color(0xFFF3E2FFu) };
                bgGrad.stops[2] = { 1.f, dark ? Color(0xFF16383Au) : Color(0xFFD6F7EEu) };
                c.fillRoundRectGradient(r, 12.f, bgGrad);

                const float gw = std::min(380.f, std::max(220.f, r.w - 80.f));
                const float gh = 108.f;
                const Rect glass{ r.x + (r.w - gw) * 0.5f, r.y + (r.h - gh) * 0.5f, gw, gh };

                // 让高对比度色块、几何条纹与锐利文字直接横穿毛玻璃卡片边界，清晰对比卡片内外锐利/虚化差异
                c.fillEllipse(Rect{ glass.x - 42.f, r.y + 18.f, 116.f, 116.f }, Color(0xFF4F7CFFu));
                c.fillEllipse(Rect{ glass.x + gw * 0.30f, r.y + 72.f, 118.f, 118.f }, Color(0xFFEC4899u));
                c.fillEllipse(Rect{ glass.x + gw * 0.55f, r.y + 10.f, 96.f, 96.f }, Color(0xFFF59E0Bu));
                c.fillEllipse(Rect{ glass.right() - 62.f, r.y + 56.f, 116.f, 116.f }, Color(0xFF10B981u));
                for (int i = 0; i < 8; ++i) {
                    const float x = r.x + 28.f + static_cast<float>(i) * ((r.w - 56.f) / 7.f);
                    c.drawLine({ x, r.y + 12.f }, { x, r.bottom() - 12.f },
                               (dark ? Color(0x38FFFFFFu) : Color(0x2E0F172Au)), 1.5f);
                }
                paintText(c, L"FROSTED GLASS · 实时背景高斯模糊采样对比层",
                          makeFont(Tk::kFontSizeLg, 700),
                          Rect{ r.x + 20.f, glass.y - 10.f, std::max(0.f, r.w - 40.f), 28.f },
                          dark ? Color(0xF0FFFFFFu) : Color(0xDE0F172Au), Align::Center, false, true);
                paintText(c, L"1234567890 · ABCDEFG · 高对比锐利文字穿过毛玻璃边界自动虚化",
                          makeMono(13.5f),
                          Rect{ r.x + 20.f, glass.bottom() - 14.f, std::max(0.f, r.w - 40.f), 24.f },
                          dark ? Color(0xF0FFFFFFu) : Color(0xDE0F172Au), Align::Center, false, true);

                // 居中的实时毛玻璃卡片：投影跳过中心格，避免在半透明毛玻璃下方垫出黑底
                c.drawShadow(glass, 14.f, 18.f, 0.f, 6.f, Color(0xFF000000u).withAlpha(dark ? 0.36f : 0.14f));
                const Color baseTint = (dark ? Color(0xFF181A20u) : Color(0xFFFFFFFFu)).withAlpha(tintAlpha);
                c.fillBackdropBlur(glass, 14.f, sigma, sat, baseTint);
                c.strokeRoundRect(glass, 14.f,
                                  (dark ? Color(0xFFFFFFFFu) : Color(0xFF000000u)).withAlpha(dark ? 0.22f : 0.14f),
                                  1.f);
                c.drawLine({ glass.x + 16.f, glass.y + 1.f }, { glass.right() - 16.f, glass.y + 1.f },
                           Color(0xFFFFFFFFu).withAlpha(dark ? 0.22f : 0.65f), 1.f);

                paintText(c, L"Canvas::fillBackdropBlur 实时毛玻璃卡片",
                          makeFont(Tk::kFontSizeSm, 600),
                          Rect{ glass.x + 18.f, glass.y + 24.f, glass.w - 36.f, 24.f },
                          Tok::color(Tk::kColorTextPrimary), Align::Start, false, true);
                const std::wstring params = L"sigma=" + std::to_wstring(static_cast<int>(sigma)) +
                                            L"px · sat=" + std::to_wstring(static_cast<int>(sat * 10.f) / 10) +
                                            L"." + std::to_wstring(static_cast<int>(sat * 10.f) % 10) +
                                            L" · alpha=" + std::to_wstring(static_cast<int>(tintAlpha * 100.f)) + L"%";
                paintText(c, params, makeMono(12.f),
                          Rect{ glass.x + 18.f, glass.y + 56.f, glass.w - 36.f, 22.f },
                          Tok::color(Tk::kColorTextRegular), Align::Start, false, true);
            },
        });

        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            DropdownProps dp;
            dp.items = &kGlassMenuItems;
            dp.placement = Placement::BelowStart;
            dp.onCommand = [blurPreset, satPreset, tintPreset, lastMenuCmd](std::wstring cmd) {
                lastMenuCmd.set(cmd);
                if (cmd == L"reset") {
                    blurPreset.set(2);
                    satPreset.set(1);
                    tintPreset.set(1);
                }
            };
            Dropdown(dp, [&] {
                Button({ .label = L"打开浮层菜单（drawMenuSurface）", .size = ControlSize::Sm,
                         .iconName = L"chevron-down", .iconRight = true });
            });
            StyledText(L"最近命令: " + lastMenuCmd.get() + L"（主题配置 menu.backdrop.blur 后菜单自动启用毛玻璃）",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

void demoFontFallbackChain() {
    auto chainIdx = UseState<int>(0);
    struct FontChainSample {
        const wchar_t* label;
        const wchar_t* familyChain;
        const wchar_t* note;
    };
    static const FontChainSample kSamples[] = {
        { L"缺失跳过 + 无衬线回退",
          L"\"NonExistentFont\", \"Segoe UI\", \"Microsoft YaHei UI\", \"Segoe UI Emoji\"",
          L"自动跳过不存在字体，依次命中 Segoe UI（拉丁）→ 雅黑（中文）→ Emoji 彩色字库" },
        { L"等宽代码 + 中文回退",
          L"\"Cascadia Mono\", \"Consolas\", \"Microsoft YaHei UI\"",
          L"代码与数字命中等宽字形，中文注释由回退链平滑承接" },
        { L"衬线英文 + 宋体中文",
          L"Georgia, \"SimSun\", \"Microsoft YaHei UI\"",
          L"西文呈现衬线体风格，汉字自动切换至宋体并在缺字时回落雅黑" },
    };
    const int idx = std::clamp(chainIdx.get(), 0, static_cast<int>(std::size(kSamples)) - 1);
    const FontChainSample& cur = kSamples[idx];

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            for (int i = 0; i < static_cast<int>(std::size(kSamples)); ++i) {
                Button({ .label = kSamples[i].label,
                         .type = idx == i ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [chainIdx, i] { chainIdx.set(i); } });
            }
        });

        Column(Mod()
                   .fillMaxWidth()
                   .padding(14.f, 12.f)
                   .gapSize(8.f)
                   .radius(Tok::number(Tk::kRadiusMd))
                   .background(Tok::color(Tk::kColorBgPage))
                   .border(Tok::color(Tk::kColorBorderLight), 1.f),
               [&] {
                   FontSpec f = Tok::font(Tk::kFontBase);
                   f.family = cur.familyChain;
                   f.size = 16.f;
                   f.weight = 500;
                   Text(TextProps{
                       .content = L"Hello elcpp 2026 — 混合中文排版、代码 fn(x) = x² 与彩色 Emoji ✨🚀🎨",
                       .color = Tk::kColorTextPrimary,
                       .wrap = true,
                       .fontSpec = &f,
                   });
                   StyledText(std::wstring(L"FontSpec::family = ") + cur.familyChain,
                              makeMono(11.5f), Tk::kColorPrimary);
                   StyledText(cur.note, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
               });
    });
}

// ---------------- 桌面增强演示（Oklab 混色 / 系统 Flyout / 密文剪贴板 / 原子写盘） ----------------
void paintOklabCompare(Canvas& c, const Rect& r) {
    c.fillRoundRect(r, 8.f, Tok::color(Tk::kColorBgPage));
    struct Pair {
        const wchar_t* label;
        Color left;
        Color right;
    };
    constexpr Pair kPairs[] = {
        { L"蓝 → 黄 (#2563EB → #FACC15)", Color::rgb(0x2563EBu), Color::rgb(0xFACC15u) },
        { L"红 → 青 (#EF4444 → #06B6D4)", Color::rgb(0xEF4444u), Color::rgb(0x06B6D4u) },
        { L"紫 → 绿 (#7C3AED → #22C55E)", Color::rgb(0x7C3AEDu), Color::rgb(0x22C55Eu) },
    };
    const float pad = 12.f;
    const float innerW = std::max(40.f, r.w - pad * 2.f);
    const float colW = (innerW - 12.f) * 0.5f;
    const FontSpec lblFont = makeFont(Tk::kFontSizeXs, 600);
    const FontSpec subFont = makeMono(10.5f);
    const Color txt = Tok::color(Tk::kColorTextPrimary);
    const Color muted = Tok::color(Tk::kColorTextSecondary);

    float y = r.y + pad;
    paintText(c, L"sRGB 线性插值（中段发灰）", subFont, Rect{ r.x + pad, y, colW, 14.f }, muted, Align::Start, false, true);
    paintText(c, L"Oklab 4 色标感知均匀", subFont, Rect{ r.x + pad + colW + 12.f, y, colW, 14.f },
              Tok::color(Tk::kColorPrimary), Align::Start, false, true);
    y += 20.f;

    for (const auto& p : kPairs) {
        paintText(c, p.label, lblFont, Rect{ r.x + pad, y, innerW, 15.f }, txt, Align::Start, false, true);
        y += 18.f;
        const Rect leftBar{ r.x + pad, y, colW, 24.f };
        const Rect rightBar{ r.x + pad + colW + 12.f, y, colW, 24.f };
        c.fillRoundRectGradient(leftBar, Corners(6.f), LinearGradient::horizontal(leftBar, p.left, p.right));
        c.fillRoundRectGradient(rightBar, Corners(6.f), LinearGradient::horizontalOklab(rightBar, p.left, p.right));
        // 中点采样圆点对比
        const Color midSrgb = p.left.mix(p.right, 0.5f);
        const Color midLab = p.left.mixOklab(p.right, 0.5f);
        c.fillEllipse(Rect{ leftBar.center().x - 6.f, leftBar.center().y - 6.f, 12.f, 12.f }, midSrgb);
        c.strokeRoundRect(Rect{ leftBar.center().x - 6.f, leftBar.center().y - 6.f, 12.f, 12.f }, 6.f,
                          Color(0xCCFFFFFFu), 1.f);
        c.fillEllipse(Rect{ rightBar.center().x - 6.f, rightBar.center().y - 6.f, 12.f, 12.f }, midLab);
        c.strokeRoundRect(Rect{ rightBar.center().x - 6.f, rightBar.center().y - 6.f, 12.f, 12.f }, 6.f,
                          Color(0xCCFFFFFFu), 1.f);
        y += 32.f;
    }
}

void demoDesktopEnhancements() {
    auto statusMsg = UseState<std::wstring>(L"点击上方按钮体验系统级 Flyout、密文剪贴板与原子写盘校验。");
    auto flyoutRef = UseMemo<std::shared_ptr<NodeRef>>(0, [] { return std::make_shared<NodeRef>(); });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            NodeRef anchor = Box(Mod(), [&] {
                Button({ .label = L"弹出越界系统 Flyout",
                         .type = ButtonType::Primary,
                         .size = ControlSize::Sm,
                         .onClick = [statusMsg, flyoutRef] {
                             App* app = showcase::hostApp();
                             Window* cur = currentWindow();
                             if (!app || !cur) {
                                 statusMsg.set(L"宿主 App 未就绪");
                                 return;
                             }
                             const Rect winScr = cur->frameBounds();
                             Rect local{};
                             nodeWindowRect(*flyoutRef, &local);
                             const Rect anchorScr{ winScr.x + local.x, winScr.y + local.y,
                                                   std::max(1.f, local.w), std::max(1.f, local.h) };
                             Window* pop = app->openFlyout(
                                 cur, anchorScr, Placement::BelowStart, Size{ 300.f, 148.f },
                                 [] {
                                     Column(Mod().fillMaxSize().padding(14.f).gapSize(10.f)
                                                .background(Tok::color(Tk::kColorBgCard))
                                                .border(Tok::color(Tk::kColorPrimary), 1.f),
                                            [] {
                                                StyledText(L"系统级越界 Flyout",
                                                           makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary);
                                                StyledText(L"WS_POPUP | WS_EX_TOOLWINDOW，支持突破主窗边界并在多屏工作区边缘自动翻转。",
                                                           makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                                                Row(Mod().justifyContent(Justify::End), [] {
                                                    Button({ .label = L"关闭浮层", .type = ButtonType::Primary,
                                                             .size = ControlSize::Sm,
                                                             .onClick = [] { windowClose(); } });
                                                });
                                            });
                                 },
                                 /*activateOnShow=*/false);
                             statusMsg.set(pop ? L"已弹出系统级 Flyout（不抢主窗焦点，可突破主窗边界）"
                                               : L"弹出 Flyout 失败");
                         } });
            });
            *flyoutRef = anchor;

            Button({ .label = L"复制敏感口令（密文标记）",
                     .size = ControlSize::Sm,
                     .onClick = [statusMsg] {
                         platform().setClipboardTextConcealed(L"elcpp-secret-token-2026");
                         statusMsg.set(L"已通过 setClipboardTextConcealed 写入密文口令（Win+V 历史与云同步自动忽略）");
                     } });

            Button({ .label = L"验证 writeFileAtomic 原子落盘",
                     .size = ControlSize::Sm,
                     .onClick = [statusMsg] {
                         std::error_code ec;
                         const auto tmpDir = std::filesystem::temp_directory_path(ec);
                         const std::wstring target = (tmpDir / L"elcpp_atomic_write_check.txt").wstring();
                         const std::string payload = "elcpp atomic write verified\n";
                         std::wstring err;
                         if (!el::fs::writeFileAtomic(target, payload, &err)) {
                             statusMsg.set(L"原子写入失败：" + err);
                             return;
                         }
                         std::string readBack;
                         const bool readOk = el::fs::readFileBytes(target, 4096, readBack, &err);
                         el::fs::removeFile(target, nullptr);
                         if (readOk && readBack == payload) {
                             statusMsg.set(L"writeFileAtomic 校验通过：同目录临时落盘 + Flush/ReplaceFile + 字节回读 100% 一致");
                         } else {
                             statusMsg.set(L"原子回读不一致：" + err);
                         }
                     } });
        });

        StyledText(statusMsg.get(), makeFont(Tk::kFontSizeXs), Tk::kColorSuccess);

        PaintBox({ .measure = [](const Constraints& c) {
                       return Size{ isFinite(c.maxW) ? c.maxW : 560.f, 194.f };
                   },
                   .paint = paintOklabCompare },
                 Mod().fillMaxWidth().radius(8.f).border(Tok::color(Tk::kColorBorderLight), 1.f));
    });
}

const Example kBackdropFontExamples[] = {
    { "实时背景毛玻璃（fillBackdropBlur）",
      "Direct2D 1.1 下按 3×σ 外扩采样背后内容，经 Crop + GaussianBlur + Saturation 实时合成毛玻璃表面；不支持模糊的后端自动回落半透纯色。",
      demoBackdropBlurSurface,
      R"cpp(// 在 PaintBox 或自定义 draw 回调中直接绘制实时毛玻璃卡片
c.drawShadow(glass, 14.f, 18.f, 0.f, 6.f, Color(0xFF000000u).withAlpha(0.22f));
c.fillBackdropBlur(glass, 14.f, /*blurSigma=*/16.f, /*saturate=*/1.5f,
                   Color(0xFFFFFFFFu).withAlpha(0.68f));
c.strokeRoundRect(glass, 14.f, Color(0xFF000000u).withAlpha(0.10f), 1.f);
)cpp" },
    { "逗号分隔多字体回退链（DWriteFontChainCache）",
      "FontSpec::family 支持 CSS 风格逗号分隔列表与引号包裹：自动忽略缺失字体，构建 IDWriteFontFallback 链并在 D2D 与 Vulkan 后端按家族键缓存复用。",
      demoFontFallbackChain,
      R"cpp(FontSpec f = Tok::font(Tk::kFontBase);
f.family = L"\"NonExistentFont\", \"Segoe UI\", \"Microsoft YaHei UI\", \"Segoe UI Emoji\"";
f.size = 16.f;
Text(TextProps{ .content = L"Hello elcpp — 混合中文排版与彩色 Emoji ✨", .fontSpec = &f });
)cpp" },
    { "桌面增强能力（Oklab 混色 / 系统 Flyout / 密文剪贴板 / 原子写盘）",
      "零改后端 4 色标 Oklab 感知均匀渐变对照（蓝→黄、红→青、紫→绿），配系统级越界 Flyout 面板、防历史采集密文剪贴板与 ReplaceFile 原子落盘校验。",
      demoDesktopEnhancements,
      R"cpp(// Oklab 4 色标感知均匀渐变（D2D / Cairo / Vulkan 零改后端直接生效）
c.fillRoundRectGradient(bar, Corners(6.f), LinearGradient::horizontalOklab(bar, c0, c1));
// 密文剪贴板与越界 Flyout
platform().setClipboardTextConcealed(L"secret-token");
app->openFlyout(owner, anchorScreenDip, Placement::BelowStart, { 300.f, 148.f }, content);
el::fs::writeFileAtomic(targetPath, payload, &err);
)cpp" },
};

const ApiRow kBackdropFontProps[] = {
    { "Canvas::fillBackdropBlur", "void(Rect, float radius, float blurSigma, float saturate, Color tint)", "-", "采样背后已绘内容做高斯模糊与饱和度增强；无模糊能力后端自动回落 fillRoundRect" },
    { "SurfaceVisual::backdropBlur", "bool / blurSigma / saturate", "false / 16 / 1.5", "浮层表面毛玻璃开关；ContextMenu 与 Dropdown 共用 detail::drawMenuSurface" },
    { "FontSpec::family", "const wchar_t*", "Microsoft YaHei UI", "支持逗号分隔字体回退链（自动裁剪引号/空白、跳过缺失字体并去重缓存）" },
    { "Color::mixOklab / LinearGradient::oklab", "Color(Color, float) / LinearGradient(...)", "-", "Björn Ottosson Oklab 感知均匀混色与 4 色标预展开渐变，三后端零改代码即时生效" },
    { "App::openFlyout", "Window*(Window*, Rect, Placement, Size, Slot, bool)", "-", "系统级越界浮层，基于 Platform::displays() 工作区自动防越界翻转与钳制" },
    { "Platform::setClipboardTextConcealed", "void(std::wstring_view)", "-", "敏感口令写入剪贴板并附带系统隐私标记（屏蔽 Win+V 历史/云同步与 KDE 历史）" },
    { "el::fs::writeFileAtomic", "bool(wstring, string_view, wstring*)", "-", "同目录临时文件 + FlushFileBuffers/fsync + ReplaceFileW/rename 原子落盘" },
};

const char* const kBackdropFontTokens[] = {
    "menu.surface.fill", "menu.backdrop.blur", "font.base", "color.bg.card", "color.border.base",
};

}  // namespace

void RegisterExtensions(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "paintbox", .group = "其它", .title = "自绘节点",
        .desc = "measure + paint 两个回调组成的自绘节点：按返回尺寸参与父容器排版，裁剪到自身矩形，不参与命中测试。",
        .intro = "给需要直接落笔的界面留口子：取景器、图像编辑画布、缩略图网格这类内容用组件表达反而绕。"
                 "measure 收到父容器内容区的约束（maxW / maxH，kInfinity 表示不限），返回的尺寸就是节点尺寸；"
                 "paint 收到 Canvas 与节点绝对矩形，越界笔画已被裁掉。节点不参与命中测试，需要点击时外套带事件的 Box。",
        .points = "尺寸来源：measure 返回什么就是多大，Modifier 仍可覆盖\n"
                  "裁剪边界：paint 可放心画出边界，多余的笔画不会外溢\n"
                  "命中归属：自绘节点透明给指针，点击交外套的 Box\n"
                  "重绘成本：内容变化只标脏绘制，不触发重组与布局",
        .examples = kPaintBoxExamples, .exampleCount = std::size(kPaintBoxExamples),
        .props = kPaintBoxProps, .propCount = std::size(kPaintBoxProps),
        .tokens = kPaintBoxTokens, .tokenCount = std::size(kPaintBoxTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "memory-image", .group = "其它", .title = "内存位图",
        .desc = "按字节创建图像句柄：编码字节解码或 RGBA 直传，ImageProps::handle 优先于 src，字节预算按 LRU 回收。",
        .intro = "相机预览、截图缩略图、内存里合成的预览图没有文件路径，用 ImageStore 的 create / createRgba 换一个句柄。"
                 "句柄是 8 字节值类型（id + 尺寸），不拥有资源：release 立即回收，也可以留在预算里被 LRU 淘汰。"
                 "路径图像与内存位图共用一份字节预算（默认 32MB），帧内取用过的位图绝不会被回收。",
        .points = "谁创建谁释放：换帧先 release 旧句柄，再提交新句柄\n"
                  "尺寸随句柄：Image 的首选尺寸取自句柄，不必再查 store\n"
                  "同一帧复用：同一句柄多次取用只返回同一张位图，不重复解码\n"
                  "设备重建：位图随设备失效，句柄需要在重建后重新创建",
        .examples = kMemoryExamples, .exampleCount = std::size(kMemoryExamples),
        .props = kMemoryProps, .propCount = std::size(kMemoryProps),
        .tokens = kMemoryTokens, .tokenCount = std::size(kMemoryTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "frame-post", .group = "其它", .title = "跨线程投递",
        .desc = "App::post 把任意线程的结果送回 UI 线程：帧首统一执行，一帧多次投递合并为一次重组。",
        .intro = "后台线程算完只交值语义数据（字符串、字节、POD、shared_ptr<const T>），由 post 搬运回 UI 线程执行。"
                 "状态句柄是 8 字节值类型，进闭包必须按值捕获；窗口正在关闭时绑定该窗口的消息被整条丢弃，"
                 "不会落到已经释放的槽表上。投递线程必须先于 App 停止——这是应用退出顺序的责任。",
        .points = "调用即返回：post 立即返回，回调在下一个帧首执行\n"
                  "合并重组：一帧内多条消息只触发一次重组，按提交顺序执行\n"
                  "窗口令牌：窗口销毁后该窗口的待处理消息被丢弃\n"
                  "不碰视图：后台线程不得读写状态、槽表与 el::Window",
        .examples = kPostExamples, .exampleCount = std::size(kPostExamples),
        .props = kPostProps, .propCount = std::size(kPostProps),
        .tokens = kPostTokens, .tokenCount = std::size(kPostTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "file-dialog", .group = "其它", .title = "文件 / 目录选择对话框",
        .desc = "两平台共用的自绘文件 / 目录选择器：同步接口、后台枚举、主题一致，不依赖系统对话框与 portal / zenity。",
        .intro = "系统对话框在两端的过滤器语法、多选语义、取消行为与键盘约定各不相同，精简桌面系统上还常常三条外部路径全断。"
                 "这里用框架自己画一个：卷与挂载点、路径栏、类型下拉、隐藏文件开关、虚拟化列表全在同一份实现里，"
                 "Windows 与 Linux 的外观和快捷键完全一致。"
                 "枚举在后台线程做，慢速网络路径不会冻结界面：切目录即作废旧请求，超过 5 秒提示加载超时并可返回上一级。",
        .points = "同步接口：内部跑嵌套帧循环，只能在事件回调里调用\n"
                  "选择模型：单击切换、Ctrl+单击切换、Shift+连选，双击文件即确认\n"
                  "目录模式：未选目录时按钮是「选择此目录」，返回当前目录\n"
                  "键盘全流程：↑↓ / Enter / Backspace / Ctrl+A / Esc\n"
                  "失败可见：不可读目录在列表区显示原因，不弹错误框",
        .examples = kFileDialogExamples, .exampleCount = std::size(kFileDialogExamples),
        .props = kFileDialogProps, .propCount = std::size(kFileDialogProps),
        .events = kFileDialogBehavior, .eventCount = std::size(kFileDialogBehavior),
        .tokens = kFileDialogTokens, .tokenCount = std::size(kFileDialogTokens), .status = "新增" });

    out->push_back(DocSection{ .id = "backdrop-font-ext", .group = "其它", .title = "毛玻璃与多字体回退",
        .desc = "实时高斯模糊毛玻璃表面（fillBackdropBlur）与逗号分隔 DirectWrite 多字体回退链。",
        .intro = "面向桌面端高频视觉与排版诉求提供两项底层能力：一是 Direct2D 1.1 实时背景采样毛玻璃（支持模糊半径、饱和度与统一浮层菜单表面），"
                 "二是与 CSS 一致的逗号分隔字体回退链（自动跳过缺失字体、共享回退表缓存，兼顾拉丁/中文/等宽/Emoji 混排）。",
        .points = "实时采样：fillBackdropBlur 自动按 3×σ 外扩并裁剪采样区，杜绝边缘暗边与显存残影\n"
                  "投影配合：9-slice 阴影在主体完全遮挡中心格时跳过中心填充，避免毛玻璃底层发灰\n"
                  "字体回退：D2D 与 Vulkan Windows 共享 DWriteFontChainCache，避免按字号重复重建回退表",
        .examples = kBackdropFontExamples, .exampleCount = std::size(kBackdropFontExamples),
        .props = kBackdropFontProps, .propCount = std::size(kBackdropFontProps),
        .tokens = kBackdropFontTokens, .tokenCount = std::size(kBackdropFontTokens), .status = "新增" });
}

}  // namespace showcase
