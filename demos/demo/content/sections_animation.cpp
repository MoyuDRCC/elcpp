// 组件规范 · 动画引擎：物理弹簧（保速中断）、缓动与三次贝塞尔曲线、几何/颜色/交错动效与 Presence 进出场。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/core/animation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace showcase {
namespace {

// 通用轨道绘制：左侧标签 + 扁平槽道 + 目标基准点 + 运动滑块（支持弹簧微超 0..1 区间）
void drawMotionTrack(Canvas& c, const Rect& r, const wchar_t* label, float value, float target, Color accent) {
    const float labelW = 116.f;
    const float padR = 14.f;
    const float trackX = r.x + labelW;
    const float trackW = std::max(40.f, r.w - labelW - padR);
    const float midY = r.y + r.h * 0.5f;

    paintText(c, label, makeMono(11.5f), Rect{ r.x, r.y, labelW - 8.f, r.h },
              Tok::color(Tk::kColorTextSecondary), Align::Start, false, true);

    const float railH = 4.f;
    const Rect rail{ trackX, midY - railH * 0.5f, trackW, railH };
    c.fillRoundRect(rail, railH * 0.5f, Tok::color(Tk::kColorBgHover));

    // 目标落点细刻度
    const float tgtX = trackX + trackW * std::clamp(target, 0.f, 1.f);
    c.fillRoundRect(Rect{ tgtX - 1.f, midY - 7.f, 2.f, 14.f }, 1.f, Tok::color(Tk::kColorBorderBase));

    // 柔和尾迹与扁平滑块（允许弹簧在合理范围内弹性微超）
    const float clampedVal = std::clamp(value, -0.15f, 1.15f);
    const float orbX = trackX + trackW * clampedVal;
    const float fillX0 = std::min(trackX, orbX);
    const float fillW = std::max(0.f, std::min(trackX + trackW, orbX) - fillX0);
    if (fillW > 1.f) {
        c.fillRoundRect(Rect{ fillX0, rail.y, fillW, railH }, railH * 0.5f, accent.withAlpha(0.35f));
    }

    const float orbSz = 14.f;
    const Rect orb{ orbX - orbSz * 0.5f, midY - orbSz * 0.5f, orbSz, orbSz };
    c.fillEllipse(orb, accent);
    c.fillEllipse(orb.inset(4.f), Tok::color(Tk::kColorTextOnPrimary));
}

// ---------------- 1. 物理弹簧实时沙盒 ----------------

void demoSpringPlayground() {
    auto targetState = UseState<float>(0.f);
    const float target = targetState.get();

    const float vSnappy = UseSpringFloat(target, SpringSpec::snappy());
    const float vStiff  = UseSpringFloat(target, SpringSpec::stiff());
    const float vGentle = UseSpringFloat(target, SpringSpec::gentle());
    const float vBouncy = UseSpringFloat(target, SpringSpec::bouncy());
    const float vSmooth = UseSpringFloat(target, SpringSpec::smooth());
    const float vWobbly = UseSpringFloat(target, SpringSpec::wobbly());

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"往返触发（快速连点体验保速中断）",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [targetState] {
                         targetState.set(targetState.peek() > 0.5f ? 0.f : 1.f);
                     } });
            Button({ .label = L"0%", .size = ControlSize::Sm,
                     .onClick = [targetState] { targetState.set(0.f); } });
            Button({ .label = L"50%", .size = ControlSize::Sm,
                     .onClick = [targetState] { targetState.set(0.5f); } });
            Button({ .label = L"100%", .size = ControlSize::Sm,
                     .onClick = [targetState] { targetState.set(1.f); } });
        });

        struct RowSpec {
            const wchar_t* name;
            float val;
            TokenId color;
        };
        const std::array<RowSpec, 6> rows = {{
            { L"snappy (利落)", vSnappy, Tk::kColorPrimary },
            { L"stiff (紧致)",  vStiff,  Tk::kColorPrimary },
            { L"gentle (从容)", vGentle, Tk::kColorSuccess },
            { L"bouncy (微弹)", vBouncy, Tk::kColorWarning },
            { L"smooth (临界)", vSmooth, Tk::kColorInfo },
            { L"wobbly (Q弹)",  vWobbly, Tk::kColorDanger },
        }};
        PaintBox({
            .measure = [](const Constraints& c) -> Size {
                return { isFinite(c.maxW) ? c.maxW : 420.f, 176.f };
            },
            .paint = [rows, target](Canvas& c, const Rect& box) {
                c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);
                const float padY = 10.f;
                const float rowH = (box.h - padY * 2.f) / static_cast<float>(rows.size());
                for (size_t i = 0; i < rows.size(); ++i) {
                    const Rect r{ box.x + 12.f, box.y + padY + rowH * static_cast<float>(i),
                                  std::max(0.f, box.w - 24.f), rowH };
                    drawMotionTrack(c, r, rows[i].name, rows[i].val, target, Tok::color(rows[i].color));
                }
            },
        });
    });
}

// ---------------- 2. 缓动与三次贝塞尔曲线竞速 ----------------

void demoEasingRace() {
    auto dirState = UseState<float>(0.f);
    const float target = dirState.get();
    constexpr int kDur = 540;

    const float vLinear   = UseTweenFloat(target, { .durationMs = kDur, .curve = Easing::Linear });
    const float vEaseOut  = UseTweenFloat(target, { .durationMs = kDur, .curve = Easing::EaseOut });
    const float vStandard = UseTweenFloat(target, { .durationMs = kDur, .curve = Easing::Standard });
    const float vEmph     = UseTweenFloat(target, { .durationMs = kDur, .curve = Easing::EmphasizedDecel });
    const float vSnappy   = UseTweenFloat(target, { .durationMs = kDur, .curve = Easing::Snappy });
    const float vBack     = UseTweenFloat(target, { .durationMs = kDur, .curve = Easing::EaseOutBack });
    const float vCustom   = UseTweenFloat(target, { .durationMs = kDur, .curve = CubicBezier{ 0.22f, 1.f, 0.36f, 1.f } });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = target > 0.5f ? L"返回起点" : L"发射竞速 (540ms)",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [dirState] { dirState.set(dirState.peek() > 0.5f ? 0.f : 1.f); } });
            Text(TextProps{ .content = L"同为 540ms 时长，对比不同曲线的启动加速度与落位质感",
                            .color = Tk::kColorTextSecondary });
        });

        struct CurveRow {
            const wchar_t* name;
            float val;
            TokenId color;
        };
        const std::array<CurveRow, 7> rows = {{
            { L"Linear",          vLinear,   Tk::kColorInfo },
            { L"EaseOut",         vEaseOut,  Tk::kColorPrimary },
            { L"Standard",        vStandard, Tk::kColorPrimary },
            { L"EmphasizedDecel", vEmph,     Tk::kColorSuccess },
            { L"Snappy",          vSnappy,   Tk::kColorSuccess },
            { L"EaseOutBack",     vBack,     Tk::kColorWarning },
            { L"Bezier(custom)",  vCustom,   Tk::kColorDanger },
        }};
        PaintBox({
            .measure = [](const Constraints& c) -> Size {
                return { isFinite(c.maxW) ? c.maxW : 420.f, 204.f };
            },
            .paint = [rows, target](Canvas& c, const Rect& box) {
                c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);
                const float padY = 10.f;
                const float rowH = (box.h - padY * 2.f) / static_cast<float>(rows.size());
                for (size_t i = 0; i < rows.size(); ++i) {
                    const Rect r{ box.x + 12.f, box.y + padY + rowH * static_cast<float>(i),
                                  std::max(0.f, box.w - 24.f), rowH };
                    drawMotionTrack(c, r, rows[i].name, rows[i].val, target, Tok::color(rows[i].color));
                }
            },
        });
    });
}

// ---------------- 3. 几何变形、颜色渐变与交错入场 ----------------

void demoMorphColorStagger() {
    auto layoutMode = UseState<int>(0);
    auto toneIdx = UseState<int>(0);
    auto staggerOpen = UseState<bool>(true);

    const int mode = layoutMode.get();
    const int tone = toneIdx.get();
    const bool shown = staggerOpen.get();

    static const TokenId kTones[] = { Tk::kColorPrimary, Tk::kColorSuccess, Tk::kColorWarning, Tk::kColorDanger };
    const Color targetColor = Tok::color(kTones[tone % 4]);
    const Color animColor = UseAnimatedColor(targetColor, 260, Easing::Standard);

    const Rect morphTargets[3] = {
        Rect{ 14.f, 18.f, 96.f, 44.f },
        Rect{ 118.f, 12.f, 186.f, 56.f },
        Rect{ 14.f, 10.f, 340.f, 60.f },
    };
    const Rect morphBox = UseSpringRect(morphTargets[mode % 3], SpringSpec::gentle());

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"变形形态",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [layoutMode] { layoutMode.set((layoutMode.peek() + 1) % 3); } });
            Button({ .label = L"切换语义色",
                     .size = ControlSize::Sm,
                     .onClick = [toneIdx] { toneIdx.set((toneIdx.peek() + 1) % 4); } });
            Button({ .label = shown ? L"收起交错列表" : L"展开交错列表",
                     .size = ControlSize::Sm,
                     .onClick = [staggerOpen] { staggerOpen.set(!staggerOpen.peek()); } });
        });

        PaintBox({
            .measure = [](const Constraints& c) -> Size {
                return { isFinite(c.maxW) ? c.maxW : 380.f, 80.f };
            },
            .paint = [morphBox, animColor, mode](Canvas& c, const Rect& box) {
                c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);
                const Rect r{ box.x + morphBox.x, box.y + morphBox.y,
                              std::min(morphBox.w, std::max(0.f, box.w - morphBox.x - 14.f)), morphBox.h };
                c.fillRoundRect(r, Tok::number(Tk::kRadiusMd), animColor.withAlpha(0.14f));
                c.strokeRoundRect(r, Tok::number(Tk::kRadiusMd), animColor, 1.5f);
                static const wchar_t* kNames[] = { L"紧凑胶囊", L"标准浮卡", L"通栏横幅" };
                paintText(c, kNames[mode % 3], makeFont(Tk::kFontSizeSm, 600), r, animColor,
                          Align::Center, false, true);
            },
        });

        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            static const wchar_t* kItems[] = { L"01 弹簧内核", L"02 曲线解析", L"03 几何插值",
                                               L"04 零布局重排", L"05 存在态管理" };
            for (int i = 0; i < 5; ++i) {
                TweenOptions opt;
                opt.durationMs = 260;
                opt.delayMs = shown ? staggerDelayMs(i, 42, 220) : staggerDelayMs(4 - i, 24, 120);
                opt.curve = shown ? Curve(Easing::EmphasizedDecel) : Curve(Easing::EmphasizedAccel);
                const float t = UseTweenFloat(shown ? 1.f : 0.f, opt);
                const float op = std::clamp(t, 0.f, 1.f);
                Box(Mod()
                        .padding(10.f, 6.f)
                        .radius(Tok::number(Tk::kRadiusMd))
                        .background(Tok::color(Tk::kColorBgCard))
                        .border(animColor.withAlpha(0.45f), 1.f)
                        .opacity(op)
                        .translate(0.f, (1.f - op) * 10.f)
                        .scale(0.94f + 0.06f * op),
                    [i] {
                        StyledText(kItems[i], makeFont(Tk::kFontSizeXs, 500), Tk::kColorTextPrimary);
                    });
            }
        });
    });
}

// ---------------- 4. UsePresence 非对称进出场 ----------------

void demoPresenceCard() {
    auto openState = UseState<bool>(true);
    auto placeIdx = UseState<int>(0);
    const bool open = openState.get();
    const int dir = placeIdx.get();

    static const Placement kPlaces[] = { Placement::BelowStart, Placement::AboveCenter,
                                         Placement::RightStart, Placement::LeftStart };
    static const wchar_t* kPlaceNames[] = { L"下方展开", L"上方展开", L"右侧滑入", L"左侧滑入" };

    PresenceSpec spec;
    spec.enterMs = 210;
    spec.exitMs = 120;
    spec.useSpringEnter = true;
    spec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(open, spec);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = open ? L"收起卡片" : L"弹出卡片",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [openState] { openState.set(!openState.peek()); } });
            for (int i = 0; i < 4; ++i) {
                Button({ .label = kPlaceNames[i],
                         .type = dir == i ? ButtonType::Primary : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [placeIdx, i] { placeIdx.set(i); },
                         .plain = dir == i });
            }
        });

        Box(Mod().fixedHeight(76.f).alignItems(Align::Center).justifyContent(Justify::Start), [&] {
            if (!ps.mounted) return;
            Modifier cardMod = Mod()
                                   .padding(14.f, 10.f)
                                   .radius(Tok::number(Tk::kRadiusLg))
                                   .background(Tok::color(Tk::kColorBgCard))
                                   .border(Tok::color(Tk::kColorBorderBase), 1.f);
            applyPresenceMotion(cardMod, ps, kPlaces[dir % 4], 10.f, 0.94f);
                    Box(std::move(cardMod), [&] {
                        Column(Mod().gapSize(2.f), [&] {
                            StyledText(L"UsePresence + applyPresenceMotion", makeFont(Tk::kFontSizeSm, 600),
                                       Tk::kColorTextPrimary);
                            StyledText(L"入场弹性舒展、退场加速收束，并根据方位自动对齐缩放原点",
                                       makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);
                        });
                    });
        });
    });
}

// ---------------- 5. SpringSpec::fromResponse 物理弹簧调参实验室 ----------------

void demoSpringFromResponse() {
    auto targetState = UseState<float>(0.f);
    auto respState = UseState<float>(0.32f);
    auto dampState = UseState<float>(0.65f);

    const float target = targetState.get();
    const float resp = respState.get();
    const float damp = dampState.get();
    const SpringSpec spec = SpringSpec::fromResponse(resp, damp);
    const float liveVal = UseSpringFloat(target, spec);

    auto fmtFloat = [](const wchar_t* prefix, float v) {
        wchar_t buf[32];
        std::swprintf(buf, std::size(buf), L"%ls%.2f", prefix, v);
        return std::wstring(buf);
    };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"触发阶跃",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [targetState] {
                         targetState.set(targetState.peek() > 0.5f ? 0.f : 1.f);
                     } });
            Button({ .label = L"欠阻尼 (0.42)",
                     .size = ControlSize::Sm,
                     .onClick = [respState, dampState] {
                         respState.set(0.36f);
                         dampState.set(0.42f);
                     } });
            Button({ .label = L"临界阻尼 (1.00)",
                     .size = ControlSize::Sm,
                     .onClick = [respState, dampState] {
                         respState.set(0.30f);
                         dampState.set(1.00f);
                     } });
            Button({ .label = L"过阻尼 (1.35)",
                     .size = ControlSize::Sm,
                     .onClick = [respState, dampState] {
                         respState.set(0.28f);
                         dampState.set(1.35f);
                     } });
        });

        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center).wrapItems(true), [&] {
            Column(Mod().gapSize(4.f).growWeight(1.f), [&] {
                StyledText(fmtFloat(L"响应周期 responseSec: ", resp) + L"s",
                           makeMono(11.5f), Tk::kColorTextSecondary);
                Slider({ .value = resp,
                         .min = 0.10f,
                         .max = 0.80f,
                         .step = 0.02f,
                         .onChange = [respState](float v, float) { respState.set(v); } });
            });
            Column(Mod().gapSize(4.f).growWeight(1.f), [&] {
                StyledText(fmtFloat(L"阻尼比 dampingRatio: ", damp),
                           makeMono(11.5f), Tk::kColorTextSecondary);
                Slider({ .value = damp,
                         .min = 0.20f,
                         .max = 1.40f,
                         .step = 0.05f,
                         .onChange = [dampState](float v, float) { dampState.set(v); } });
            });
        });

        PaintBox({
            .measure = [](const Constraints& c) -> Size {
                return { isFinite(c.maxW) ? c.maxW : 420.f, 136.f };
            },
            .paint = [spec, liveVal, target](Canvas& c, const Rect& box) {
                c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);

                const Rect trackRect{ box.x + 12.f, box.y + 8.f, std::max(0.f, box.w - 24.f), 28.f };
                drawMotionTrack(c, trackRect, L"fromResponse", liveVal, target, Tok::color(Tk::kColorPrimary));

                // 绘制 0..1.0s 解析阶跃响应曲线
                const Rect graph{ box.x + 16.f, box.y + 44.f, std::max(40.f, box.w - 32.f), box.h - 56.f };
                const float baseY = graph.bottom() - 10.f;
                const float topY = graph.y + 12.f;
                const float spanY = std::max(10.f, baseY - topY);

                c.drawLine({ graph.x, baseY }, { graph.right(), baseY }, Tok::color(Tk::kColorBorderLight), 1.f);
                c.drawLineDashed({ graph.x, topY }, { graph.right(), topY },
                                 Tok::color(Tk::kColorBorderBase), 1.f, 4.f, 3.f);

                SpringState sim{};
                constexpr int kSamples = 90;
                constexpr float kDt = 1.0f / 90.0f;
                Path curve;
                curve.moveTo(graph.x, baseY);
                for (int i = 1; i <= kSamples; ++i) {
                    sim.step(1.f, spec, kDt);
                    const float px = graph.x + graph.w * (static_cast<float>(i) / static_cast<float>(kSamples));
                    const float py = baseY - spanY * sim.value;
                    curve.lineTo(px, py);
                }
                c.strokePath(curve, Tok::color(Tk::kColorPrimary), 2.f);
                paintText(c, L"阶跃响应曲线 (0 ~ 1.0s)", makeMono(10.5f),
                          Rect{ graph.x, graph.y, graph.w, 14.f }, Tok::color(Tk::kColorTextPlaceholder),
                          Align::End, false, true);
            },
        });
    });
}

// ---------------- 6. UseSpringPoint 二维弹性追踪 ----------------

void demoSpringPoint2D() {
    auto targetNorm = UseState<Point>(Point{ 0.20f, 0.50f });
    auto dragging = UseState<bool>(false);
    const Point target = targetNorm.get();
    const Point current = UseSpringPoint(target, SpringSpec::fromResponse(0.36f, 0.62f));

    auto updateFromEvent = [targetNorm](const Event& e) {
        if (e.bounds.w <= 0.f || e.bounds.h <= 0.f) return;
        const float nx = std::clamp((e.windowPos.x - e.bounds.x) / e.bounds.w, 0.06f, 0.94f);
        const float ny = std::clamp((e.windowPos.y - e.bounds.y) / e.bounds.h, 0.12f, 0.88f);
        targetNorm.set(Point{ nx, ny });
    };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"左上", .size = ControlSize::Sm,
                     .onClick = [targetNorm] { targetNorm.set(Point{ 0.14f, 0.24f }); } });
            Button({ .label = L"右上", .size = ControlSize::Sm,
                     .onClick = [targetNorm] { targetNorm.set(Point{ 0.86f, 0.24f }); } });
            Button({ .label = L"中心", .size = ControlSize::Sm,
                     .onClick = [targetNorm] { targetNorm.set(Point{ 0.50f, 0.50f }); } });
            Button({ .label = L"右下", .size = ControlSize::Sm,
                     .onClick = [targetNorm] { targetNorm.set(Point{ 0.86f, 0.78f }); } });
            StyledText(L"点击或拖动画布任意位置，体验 X/Y 双轴保速弧线追逐",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        Box(Mod().fillMaxWidth().fixedHeight(148.f).cursorShape(CursorShape::Hand),
            [dragging, updateFromEvent](Event& e) {
                if (e.type == EventType::PointerDown && e.button == 0) {
                    dragging.set(true);
                    updateFromEvent(e);
                    e.stop();
                    return true;
                }
                if (e.type == EventType::PointerMove && dragging.peek()) {
                    updateFromEvent(e);
                    e.stop();
                    return true;
                }
                if (e.type == EventType::PointerUp && e.button == 0) {
                    dragging.set(false);
                    e.stop();
                    return true;
                }
                return false;
            },
            [target, current] {
                PaintBox({
                    .measure = [](const Constraints& c) -> Size {
                        return { isFinite(c.maxW) ? c.maxW : 420.f, 148.f };
                    },
                    .paint = [target, current](Canvas& c, const Rect& box) {
                        c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                        c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);

                        // 辅助参考十字线
                        const Point tPt{ box.x + box.w * target.x, box.y + box.h * target.y };
                        const Point cPt{ box.x + box.w * std::clamp(current.x, -0.05f, 1.05f),
                                         box.y + box.h * std::clamp(current.y, -0.05f, 1.05f) };

                        c.drawLineDashed({ cPt.x, cPt.y }, { tPt.x, tPt.y },
                                         Tok::color(Tk::kColorPrimary).withAlpha(0.45f), 1.5f, 4.f, 3.f);

                        // 目标十字准星
                        c.drawLine({ tPt.x - 8.f, tPt.y }, { tPt.x + 8.f, tPt.y }, Tok::color(Tk::kColorBorderBase), 1.2f);
                        c.drawLine({ tPt.x, tPt.y - 8.f }, { tPt.x, tPt.y + 8.f }, Tok::color(Tk::kColorBorderBase), 1.2f);
                        c.fillEllipse(Rect{ tPt.x - 4.f, tPt.y - 4.f, 8.f, 8.f }, Tok::color(Tk::kColorSuccess));

                        // 弹性追踪球体
                        const Color accent = Tok::color(Tk::kColorPrimary);
                        c.fillEllipse(Rect{ cPt.x - 16.f, cPt.y - 16.f, 32.f, 32.f }, accent.withAlpha(0.16f));
                        c.fillEllipse(Rect{ cPt.x - 9.f, cPt.y - 9.f, 18.f, 18.f }, accent);
                        c.fillEllipse(Rect{ cPt.x - 3.5f, cPt.y - 3.5f, 7.f, 7.f },
                                      Tok::color(Tk::kColorTextOnPrimary));
                    },
                }, Mod().fillMaxSize());
            });
    });
}

// ---------------- 7. KeyframeTrack 多段关键帧编排 ----------------

void demoKeyframeTrack() {
    auto phaseTarget = UseState<float>(0.f);
    const float t = UseTweenFloat(phaseTarget.get(), { .durationMs = 1100, .curve = Easing::Linear });

    // 4 段复合节奏：蓄力回缩 → 加速冲刺过冲 → 微幅回弹 → 精准落位
    static const KeyframeTrack kPosTrack = [] {
        KeyframeTrack tr;
        tr.add(0.00f, 0.00f, Easing::EaseInOut)
          .add(0.18f, -0.07f, Easing::EmphasizedDecel)
          .add(0.62f, 1.07f, Easing::EaseInOut)
          .add(0.84f, 0.97f, Easing::Snappy)
          .add(1.00f, 1.00f);
        return tr;
    }();
    static const KeyframeTrack kScaleTrack = [] {
        KeyframeTrack tr;
        tr.add(0.00f, 1.00f, Easing::EaseInOut)
          .add(0.18f, 0.82f, Easing::EmphasizedDecel)
          .add(0.55f, 1.24f, Easing::EaseInOut)
          .add(1.00f, 1.00f);
        return tr;
    }();
    static const KeyframeTrack kRotTrack = [] {
        KeyframeTrack tr;
        tr.add(0.00f, 0.f, Easing::EaseInOut)
          .add(0.18f, -14.f, Easing::EmphasizedDecel)
          .add(0.62f, 16.f, Easing::Snappy)
          .add(1.00f, 0.f);
        return tr;
    }();

    const float posVal = kPosTrack.eval(t);
    const float scaleVal = kScaleTrack.eval(t);
    const float rotVal = kRotTrack.eval(t);

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            Button({ .label = phaseTarget.get() > 0.5f ? L"重置起点" : L"播放关键帧序列 (1.1s)",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [phaseTarget] { phaseTarget.set(phaseTarget.peek() > 0.5f ? 0.f : 1.f); } });
            StyledText(L"多停靠点编排：0% 蓄力 → 18% 回缩 → 62% 过冲 → 84% 回弹 → 100% 落位",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        PaintBox({
            .measure = [](const Constraints& c) -> Size {
                return { isFinite(c.maxW) ? c.maxW : 420.f, 118.f };
            },
            .paint = [posVal, scaleVal, rotVal, t](Canvas& c, const Rect& box) {
                c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);

                const float padX = 28.f;
                const float railW = std::max(60.f, box.w - padX * 2.f);
                const float railY = box.y + 32.f;

                c.fillRoundRect(Rect{ box.x + padX, railY - 2.f, railW, 4.f }, 2.f, Tok::color(Tk::kColorBgHover));
                // 关键帧停靠刻度
                for (float stop : { 0.f, 0.18f, 0.62f, 0.84f, 1.f }) {
                    const float sx = box.x + padX + railW * stop;
                    c.fillRoundRect(Rect{ sx - 1.f, railY - 7.f, 2.f, 14.f }, 1.f, Tok::color(Tk::kColorBorderBase));
                }

                // 旋转缩放滑块
                const float cx = box.x + padX + railW * posVal;
                const Rect pill{ cx - 14.f, railY - 14.f, 28.f, 28.f };
                c.pushTransform(Mat3x2::rotateAbout(rotVal, { cx, railY }));
                c.pushTransform(Mat3x2::scaleAbout(scaleVal, scaleVal, { cx, railY }));
                c.fillRoundRect(pill, 7.f, Tok::color(Tk::kColorPrimary));
                c.fillRoundRect(pill.inset(7.f), 3.f, Tok::color(Tk::kColorTextOnPrimary));
                c.popTransform();
                c.popTransform();

                // 底部绘制 KeyframeTrack 曲线与实时游标
                const Rect graph{ box.x + padX, box.y + 58.f, railW, box.h - 68.f };
                const float y0 = graph.bottom() - 8.f;
                const float y1 = graph.y + 8.f;
                const float span = std::max(8.f, y0 - y1);
                c.drawLine({ graph.x, y0 }, { graph.right(), y0 }, Tok::color(Tk::kColorBorderLight), 1.f);
                c.drawLineDashed({ graph.x, y1 }, { graph.right(), y1 }, Tok::color(Tk::kColorBorderBase), 1.f, 4.f, 3.f);

                Path p;
                constexpr int kSteps = 80;
                p.moveTo(graph.x, y0 - span * kPosTrack.eval(0.f));
                for (int i = 1; i <= kSteps; ++i) {
                    const float u = static_cast<float>(i) / static_cast<float>(kSteps);
                    p.lineTo(graph.x + graph.w * u, y0 - span * kPosTrack.eval(u));
                }
                c.strokePath(p, Tok::color(Tk::kColorSuccess), 2.f);

                const float playX = graph.x + graph.w * std::clamp(t, 0.f, 1.f);
                const float playY = y0 - span * posVal;
                c.drawLine({ playX, graph.y }, { playX, graph.bottom() },
                           Tok::color(Tk::kColorPrimary).withAlpha(0.35f), 1.f);
                c.fillEllipse(Rect{ playX - 4.f, playY - 4.f, 8.f, 8.f }, Tok::color(Tk::kColorPrimary));
            },
        });
    });
}

// ---------------- 8. 周期循环（绘制期采样）与主题 Token 解析 ----------------

void demoLoopAndToken() {
    auto activeState = UseState<bool>(true);
    auto modeIdx = UseState<int>(1);   // 0 Loop / 1 PingPong
    auto curveIdx = UseState<int>(0);  // 0 Smooth / 1 Linear / 2 ThemeEnterToken
    auto startMsState = UseState<double>(-1.0);
    auto pausedMsState = UseState<double>(0.0);

    const bool active = activeState.get();
    const int mode = modeIdx.get();
    const int cIdx = curveIdx.get();
    if (startMsState.peek() < 0.0) startMsState.set(animationNowMs());

    const double startMs = startMsState.get();
    const double pausedMs = pausedMsState.get();
    const RepeatMode rmode = mode == 0 ? RepeatMode::Loop : RepeatMode::PingPong;
    const CubicBezier tokenCurve = CubicBezier::parse(Tok::text(Tk::kMotionEasingEnter));
    const Curve curve = cIdx == 0 ? Curve(Easing::Smooth)
                      : cIdx == 1 ? Curve(Easing::Linear)
                                  : Curve(tokenCurve);

    // 绘制期现算相位 + requestPaintFrame()：只触发重绘不重跑 compose/layout，滚出视口即自动停帧
    auto sampleNow = [active, startMs, pausedMs, rmode, curve]() -> float {
        const double elapsed = active ? std::max(0.0, animationNowMs() - startMs) : pausedMs;
        if (active) requestPaintFrame();
        return sampleLoop(elapsed, 1600.0, rmode, curve);
    };

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = active ? L"暂停循环" : L"继续循环",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [activeState, startMsState, pausedMsState] {
                         const double now = animationNowMs();
                         if (activeState.peek()) {
                             pausedMsState.set(std::max(0.0, now - startMsState.peek()));
                             activeState.set(false);
                         } else {
                             startMsState.set(now - pausedMsState.peek());
                             activeState.set(true);
                         }
                     } });
            Button({ .label = L"Loop 单向",
                     .type = mode == 0 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [modeIdx] { modeIdx.set(0); },
                     .plain = mode == 0 });
            Button({ .label = L"PingPong 往返",
                     .type = mode == 1 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [modeIdx] { modeIdx.set(1); },
                     .plain = mode == 1 });
            static const wchar_t* kCurveLabels[] = { L"Smooth", L"Linear", L"Theme Token" };
            for (int i = 0; i < 3; ++i) {
                Button({ .label = kCurveLabels[i],
                         .type = cIdx == i ? ButtonType::Success : ButtonType::Default,
                         .size = ControlSize::Sm,
                         .onClick = [curveIdx, i] { curveIdx.set(i); },
                         .plain = cIdx == i });
            }
        });

        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center), [&] {
            // 呼吸脉冲雷达环
            PaintBox({
                .measure = [](const Constraints&) -> Size { return { 84.f, 76.f }; },
                .paint = [sampleNow](Canvas& c, const Rect& box) {
                    const float phase = sampleNow();
                    c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                    c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);
                    const Point cen = box.center();
                    const Color accent = Tok::color(Tk::kColorPrimary);
                    const float rOuter = 10.f + 22.f * phase;
                    c.fillEllipse(Rect{ cen.x - rOuter, cen.y - rOuter, rOuter * 2.f, rOuter * 2.f },
                                  accent.withAlpha((1.f - phase) * 0.36f));
                    const float rCore = 7.f + 4.f * std::sin(phase * 3.14159265f);
                    c.fillEllipse(Rect{ cen.x - rCore, cen.y - rCore, rCore * 2.f, rCore * 2.f }, accent);
                },
            });

            // 同步进度轨道 + 旋转缩放展示块（全部留在绘制期采样）
            Column(Mod().gapSize(8.f).growWeight(1.f), [&] {
                PaintBox({
                    .measure = [](const Constraints& c) -> Size {
                        return { isFinite(c.maxW) ? c.maxW : 260.f, 34.f };
                    },
                    .paint = [sampleNow](Canvas& c, const Rect& box) {
                        const float phase = sampleNow();
                        c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                        c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);
                        drawMotionTrack(c, box.inset(6.f), L"sampleLoop", phase, 1.f,
                                        Tok::color(Tk::kColorSuccess));
                    },
                });
                Row(Mod().gapSize(12.f).alignItems(Align::Center), [&] {
                    PaintBox({
                        .measure = [](const Constraints&) -> Size { return { 36.f, 36.f }; },
                        .paint = [sampleNow](Canvas& c, const Rect& box) {
                            const float phase = sampleNow();
                            const Point cen = box.center();
                            const Rect sq{ cen.x - 12.f, cen.y - 12.f, 24.f, 24.f };
                            const float sc = 0.88f + 0.22f * phase;
                            c.pushTransform(Mat3x2::rotateAbout(phase * 180.f, cen));
                            c.pushTransform(Mat3x2::scaleAbout(sc, sc, cen));
                            c.fillRoundRect(sq, 6.f, Tok::color(Tk::kColorPrimarySubtle));
                            c.strokeRoundRect(sq, 6.f, Tok::color(Tk::kColorPrimary), 1.5f);
                            c.popTransform();
                            c.popTransform();
                        },
                    });
                    StyledText(L"CubicBezier::parse(motion.easing.enter) + 离屏自动停帧",
                               makeMono(11.f), Tk::kColorTextSecondary);
                });
            });
        });
    });
}

// ---------------- 9. 减弱动态效果（Reduced Motion） ----------------

void demoReducedMotion() {
    auto modeState = UseState<int>(0);  // 0: 跟随系统, 1: 完整动效, 2: 减弱动态
    auto openState = UseState<bool>(true);
    const int mode = modeState.get();
    const bool open = openState.get();
    const bool reduced = el::isReducedMotion();

    const float springX = UseSpringFloat(open ? 1.f : 0.f, SpringSpec::bouncy());
    const float loopVal = UseLoopFloat(1400, RepeatMode::PingPong, Easing::EaseInOut, true);
    const PresenceState ps = UsePresence(open, {
        .enterMs = 260,
        .exitMs = 160,
        .useSpringEnter = true,
        .enterSpring = SpringSpec::snappy(),
    });

    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Stretch), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"跟随系统",
                     .type = mode == 0 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [modeState] {
                         el::resetReducedMotionToSystem();
                         modeState.set(0);
                     } });
            Button({ .label = L"完整动效",
                     .type = mode == 1 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [modeState] {
                         el::setReducedMotion(false);
                         modeState.set(1);
                     } });
            Button({ .label = L"减弱动态",
                     .type = mode == 2 ? ButtonType::Primary : ButtonType::Default,
                     .size = ControlSize::Sm,
                     .onClick = [modeState] {
                         el::setReducedMotion(true);
                         modeState.set(2);
                     } });
            Button({ .label = open ? L"收起预览" : L"展开预览",
                     .size = ControlSize::Sm,
                     .onClick = [openState] { openState.set(!openState.peek()); } });
            Tag({ .text = reduced ? L"isReducedMotion() = true" : L"isReducedMotion() = false",
                  .type = reduced ? 2 : 1,
                  .size = ControlSize::Sm });
        });

        PaintBox({
            .measure = [](const Constraints& c) -> Size {
                return { isFinite(c.maxW) ? c.maxW : 420.f, 74.f };
            },
            .paint = [springX, loopVal, open](Canvas& c, const Rect& box) {
                c.fillRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBgPage));
                c.strokeRoundRect(box, Tok::number(Tk::kRadiusMd), Tok::color(Tk::kColorBorderLight), 1.f);
                const Rect r1{ box.x + 12.f, box.y + 8.f, std::max(0.f, box.w - 24.f), 28.f };
                const Rect r2{ box.x + 12.f, box.y + 38.f, std::max(0.f, box.w - 24.f), 28.f };
                drawMotionTrack(c, r1, L"UseSpringFloat", springX, open ? 1.f : 0.f, Tok::color(Tk::kColorPrimary));
                drawMotionTrack(c, r2, L"UseLoopFloat", loopVal, loopVal, Tok::color(Tk::kColorSuccess));
            },
        });

        Box(Mod().fillMaxWidth().minSize(0.f, 52.f), [&] {
            if (ps.mounted) {
                Modifier cardMod = Mod()
                    .fillMaxWidth()
                    .padding(12.f, 10.f)
                    .radius(Tok::number(Tk::kRadiusMd))
                    .background(Tok::color(Tk::kColorBgCard))
                    .border(Tok::color(Tk::kColorBorderBase), 1.f);
                applyPresenceMotion(cardMod, ps, Placement::BelowStart, 10.f, 0.96f);
                Row(cardMod.gapSize(8.f).alignItems(Align::Center), [&] {
                    Icon({ .size = 16.f, .color = Tk::kColorPrimary, .name = L"sparkles" });
                    StyledText(L"UsePresence 存在态预览：开启减弱动态时立即贴合目标态，不在过渡中途冻结。",
                               makeFont(Tk::kFontSizeXs), Tk::kColorTextRegular);
                });
            }
        });
    });
}

// ---------------- 示例 10：节点级零重组位姿与 FLIP 布局过渡 ----------------

void demoNodeMotionAndFlip() {
    auto posed = UseState<bool>(false);
    auto instantNext = UseState<bool>(false);
    auto order = UseState<std::vector<int>>({ 0, 1, 2, 3, 4 });

    const FrameWorkStats stats = currentFrameWorkStats();
    const bool p = posed.get();
    const std::vector<int> items = order.get();

    const wchar_t* labels[5] = { L"A · 内核瘦身", L"B · 双区图集", L"C · 零重组位姿", L"D · FLIP 重排", L"E · 局部重绘" };
    const TokenId accents[5] = { Tk::kColorPrimary, Tk::kColorSuccess, Tk::kColorWarning, Tk::kColorDanger, Tk::kColorInfo };

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).wrapItems(true).alignItems(Align::Center), [&] {
            Button({ .label = p ? L"复位位姿" : L"触发零重组位姿变换",
                     .type = ButtonType::Primary,
                     .size = ControlSize::Sm,
                     .onClick = [posed, instantNext]() mutable {
                         if (instantNext.peek()) el::disableAnimationsForNextFrame();
                         posed.set(!posed.peek());
                     } },
                   Mod().fixedWidth(156.f));
            Button({ .label = L"反转 FLIP 列表",
                     .size = ControlSize::Sm,
                     .onClick = [order, instantNext]() mutable {
                         if (instantNext.peek()) el::disableAnimationsForNextFrame();
                         auto next = order.peek();
                         std::reverse(next.begin(), next.end());
                         order.set(std::move(next));
                     } });
            Button({ .label = L"轮换顺移",
                     .size = ControlSize::Sm,
                     .onClick = [order, instantNext]() mutable {
                         if (instantNext.peek()) el::disableAnimationsForNextFrame();
                         auto next = order.peek();
                         if (next.size() > 1) std::rotate(next.begin(), next.begin() + 1, next.end());
                         order.set(std::move(next));
                     } });
            SwitchProps sw;
            sw.checked = instantNext.get();
            sw.activeText = L"瞬切 (disableAnimationsForNextFrame)";
            sw.inactiveText = L"弹簧平滑";
            sw.onChange = [instantNext](bool v) mutable { instantNext.set(v); };
            Switch(sw);
            Box(Mod().growWeight(1.f));
            Tag({ .text = L"composeRuns=" + std::to_wstring(stats.composeRuns) +
                          L" · layoutRuns=" + std::to_wstring(stats.layoutRuns),
                  .type = 1,
                  .size = ControlSize::Sm });
        });

        // 1) 零重组位姿/透明度演示盒：动效步进全程 compose=0、layout=0
        Box(Mod().fillMaxWidth().fixedHeight(76.f).padding(12.f, 10.f).radius(Tok::number(Tk::kRadiusMd))
                .background(Tok::color(Tk::kColorBgPage))
                .border(Tok::color(Tk::kColorBorderLight), 1.f),
            [&] {
                TransitionSpec poseSpec;
                poseSpec.mask = kTransOpacity | kTransTransform;
                poseSpec.spring = SpringSpec::bouncy();
                Modifier m = Mod().size(180.f, 52.f).radius(8.f).padding(12.f, 8.f)
                                 .background(Tok::color(Tk::kColorPrimary))
                                 .translate(p ? 240.f : 0.f, 0.f)
                                 .scale(p ? 1.08f : 1.f)
                                 .rotate(p ? 3.5f : 0.f)
                                 .opacity(p ? 0.82f : 1.f);
                AnimatedBox(poseSpec, m, [&] {
                    Row(Mod().fillMaxSize().alignItems(Align::Center).justifyContent(Justify::Center), [&] {
                        StyledText(p ? L"位姿已偏移 (compose +0)" : L"节点零重组位姿盒",
                                   makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextOnPrimary);
                    });
                });
            });

        // 2) FLIP 列表重排：同 Key 节点在布局坐标变更时自动弹簧滑移归零
        Row(Mod().fillMaxWidth().gapSize(8.f).wrapItems(true), [&] {
            TransitionSpec flipSpec;
            flipSpec.mask = kTransPosition;
            flipSpec.spring = SpringSpec::snappy();
            for (int id : items) {
                el::ui::Key(static_cast<uint64_t>(0xF110u + id), [&] {
                    AnimatedBox(
                        flipSpec,
                        Mod().fixedWidth(118.f).fixedHeight(44.f).radius(6.f).padding(8.f, 6.f)
                            .background(Tok::color(Tk::kColorBgCard))
                            .border(Tok::color(accents[id]), 1.5f),
                        [&] {
                            Row(Mod().fillMaxSize().alignItems(Align::Center).justifyContent(Justify::Center), [&] {
                                StyledText(labels[id], makeFont(Tk::kFontSizeXs, 600), accents[id]);
                            });
                        });
                });
            }
        });
    });
}

const Example kAnimationExamples[] = {
    {
        "物理弹簧（保速中断）",
        "基于解析解阻尼谐振子：在任意刷新率下稳定收敛，运动途中改变目标天然保留当前速度，无顿挫。",
        demoSpringPlayground,
        "float x = UseSpringFloat(target, SpringSpec::snappy());\n"
        "float pop = UseSpringFloat(checked ? 1.f : 0.f, SpringSpec::bouncy());\n"
        "SpringSpec custom = SpringSpec::fromResponse(0.28f, 0.75f);",
    },
    {
        "缓动与三次贝塞尔曲线",
        "内置 Standard / EmphasizedDecel / EmphasizedAccel / Snappy / Back 等语义曲线，并支持任意 CubicBezier。",
        demoEasingRace,
        "float t = UseTweenFloat(target, {\n"
        "    .durationMs = 240,\n"
        "    .curve = Easing::EmphasizedDecel,\n"
        "});\n"
        "float custom = UseTweenFloat(target, {\n"
        "    .durationMs = 300,\n"
        "    .curve = CubicBezier{ 0.22f, 1.f, 0.36f, 1.f },\n"
        "});",
    },
    {
        "几何变形、颜色插值与交错入场",
        "UseSpringRect 驱动边界变形、UseAnimatedColor 平滑切色、staggerDelayMs 生成错峰延迟；绘制期变换跳过重排。",
        demoMorphColorStagger,
        "Rect box = UseSpringRect(targetRect, SpringSpec::gentle());\n"
        "Color accent = UseAnimatedColor(targetColor, 260, Easing::Standard);\n"
        "float itemT = UseTweenFloat(open ? 1.f : 0.f, {\n"
        "    .durationMs = 260, .delayMs = staggerDelayMs(i, 42),\n"
        "});",
    },
    {
        "非对称进出场 Presence",
        "UsePresence 托管卸载延迟，支持入场弹簧与更利落的退场曲线；applyPresenceMotion 自动按方位设定滑入轴与缩放锚点。",
        demoPresenceCard,
        "PresenceState ps = UsePresence(open, {\n"
        "    .enterMs = 200, .exitMs = 120,\n"
        "    .useSpringEnter = true, .enterSpring = SpringSpec::stiff(),\n"
        "});\n"
        "if (ps.mounted) {\n"
        "    Modifier m; applyPresenceMotion(m, ps, Placement::BelowStart);\n"
        "}",
    },
    {
        "物理弹簧调参（fromResponse）",
        "通过 responseSec（响应周期）与 dampingRatio（阻尼比）实时调节欠阻尼、临界阻尼与过阻尼状态，并绘制阶跃响应曲线。",
        demoSpringFromResponse,
        "SpringSpec spec = SpringSpec::fromResponse(responseSec, dampingRatio);\n"
        "float val = UseSpringFloat(target, spec);",
    },
    {
        "二维坐标弹簧追踪（UseSpringPoint）",
        "X/Y 双轴独立物理弹簧追踪点击与拖拽目标点，中途改变方向时保留原速度并形成平滑惯性弧线。",
        demoSpringPoint2D,
        "Point cur = UseSpringPoint(target, SpringSpec::fromResponse(0.36f, 0.62f));",
    },
    {
        "多段关键帧轨道（KeyframeTrack）",
        "支持最多 8 个关键帧停靠点，每段可独立指定缓动曲线，适合蓄力回缩、冲刺过冲与回弹落位等复合动效。",
        demoKeyframeTrack,
        "KeyframeTrack track;\n"
        "track.add(0.f, 0.f, Easing::EaseInOut)\n"
        "     .add(0.18f, -0.07f, Easing::EmphasizedDecel)\n"
        "     .add(0.62f, 1.07f, Easing::Snappy)\n"
        "     .add(1.f, 1.f);",
    },
    {
        "周期循环与主题 Token 驱动（绘制期零重组）",
        "支持 Loop / PingPong 与暂停保位，并在绘制回调内通过 sampleLoop + requestPaintFrame 采样：贴合 VSync 且滚出视口自动停帧。",
        demoLoopAndToken,
        "CubicBezier curve = CubicBezier::parse(Tok::text(Tk::kMotionEasingEnter));\n"
        "// 在 PaintBox::paint 内按当前时钟采样：仅重绘、离屏自动裁剪停帧\n"
        "float phase = sampleLoop(animationNowMs() - startMs, 1600.0, RepeatMode::PingPong, curve);\n"
        "if (active) requestPaintFrame();",
    },
    {
        "减弱动态效果（Reduced Motion）",
        "统一遵循系统无障碍动效偏好，支持运行时切换与重新同步系统设置；开启后弹簧/补间/Presence 立即贴合终态，UseLoopFloat 自动静止。",
        demoReducedMotion,
        "el::setReducedMotion(true);           // 强制减弱动态\n"
        "el::setReducedMotion(false);          // 强制完整动效\n"
        "el::resetReducedMotionToSystem();     // 恢复跟随系统 SPI_GETCLIENTAREAANIMATION\n"
        "bool reduced = el::isReducedMotion();",
    },
    {
        "节点级零重组位姿与 FLIP 布局过渡",
        "通过 EmitSpec::transition / AnimatedBox 接管 opacity/transform 与同 Key 节点 FLIP 布局滑移；动效步进帧 composeRuns 与 layoutRuns 均保持 +0。",
        demoNodeMotionAndFlip,
        "TransitionSpec trans{ .mask = kTransOpacity | kTransTransform, .spring = SpringSpec::bouncy() };\n"
        "AnimatedBox(trans, Mod().translate(x, 0).scale(s).opacity(a), content);\n"
        "// 切页或瞬切时单帧抑制隐式过渡：\n"
        "el::disableAnimationsForNextFrame();",
    },
};

const ApiRow kAnimationProps[] = {
    { "UseSpringFloat", "float(float, SpringSpec, SpringOptions)", "snappy()", "解析物理弹簧，支持中途变目标保速衔接" },
    { "SpringSpec::fromResponse", "SpringSpec(float sec, float ratio)", "0.32s / 1.0", "按感知响应周期与阻尼比构造物理弹簧参数" },
    { "UseSpringPoint / Rect", "Point / Rect(...)", "snappy / gentle", "二维坐标与矩形平滑弹簧变形（如分段胶囊、聚光灯）" },
    { "UseTweenFloat", "float(float, TweenOptions)", "motion.base", "定时补间，支持延迟、自定义曲线、首帧落位与免布局标记" },
    { "KeyframeTrack", "add(at, value, curve) / eval(t)", "8 stops", "多段关键帧轨道，每段独立缓动曲线" },
    { "UseAnimatedColor", "Color(Color, int, Curve)", "160ms", "颜色分量平滑过渡" },
    { "UsePresence", "PresenceState(bool, PresenceSpec)", "Emphasized", "统一进出场存在态：卸载保活、非对称入退场与退场防重入" },
    { "applyPresenceMotion", "void(Modifier&, PresenceState, Placement, ...)", "BelowStart", "按弹层方位自动匹配滑入方向与 transformOrigin 缩放原点" },
    { "sampleLoop / requestPaintFrame", "float(...) / void()", "Loop", "绘制期周期采样与原生 VSync 续帧（零重组、滚出视口自动停帧）" },
    { "UseLoopFloat", "float(int, RepeatMode, Curve, bool)", "Loop", "Compose 期周期循环值，用于需要驱动组件树结构的连续动效" },
    { "CubicBezier::parse", "CubicBezier(wstring_view)", "-", "从主题文本 token（如 motion.easing.enter）解析贝塞尔曲线" },
    { "staggerDelayMs", "int(int index, int stepMs, int maxMs)", "28ms / 220ms", "列表交错入场延迟计算，带上限封顶" },
    { "isReducedMotion / setReducedMotion", "bool() / void(bool) / resetReducedMotionToSystem()", "跟随系统", "全局减弱动态偏好查询、覆写与系统重同步" },
};

const char* const kAnimationTokens[] = {
    "motion.fast", "motion.base", "motion.slow",
    "motion.easing.standard", "motion.easing.enter", "motion.easing.exit",
};

}  // namespace

void RegisterAnimation(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "animation",
        .group = "其它",
        .title = "动画引擎",
        .desc = "解析物理弹簧、三次贝塞尔缓动曲线、几何/颜色插值与统一 Presence 进出场体系。",
        .intro = "elcpp 内置零堆分配、零 RTTI 的声明式动画引擎，与原生 VSync 帧驱动及免布局重排快路径协同工作。\n"
                 "纯视觉变换（opacity / scale / rotate / translate）在动画期自动跳过布局重算，保持高刷新率流畅体验。",
        .points = "解析解阻尼谐振子：60Hz / 120Hz / 240Hz 表现一致，中途反向天然保速\n"
                  "非对称 Presence：入场舒展弹性，退场干脆利落，并内置 exiting 标记避免误点重入\n"
                  "方向感知缩放原点（transformOrigin）：弹层总是从触发锚点一侧自然展开",
        .examples = kAnimationExamples,
        .exampleCount = std::size(kAnimationExamples),
        .props = kAnimationProps,
        .propCount = std::size(kAnimationProps),
        .tokens = kAnimationTokens,
        .tokenCount = std::size(kAnimationTokens),
        .status = "稳定",
    });
}

}  // namespace showcase
