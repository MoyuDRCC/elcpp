// 内嵌 DevTools Inspector 实现：
// - 右侧停靠独立覆盖层（F12 / Ctrl+Shift+I 开关，Ctrl+Shift+C 拾取），标记 uncounted 不污染统计
// - 元素树浏览 + 盒模型/Flex 间隙画布叠加层 + 强制伪状态 + 零解析器原生控件 Modifier 微调 + 复制 C++ Mod()
// - 复用 MemoCallSite file:line 与 DebugTag，内建反模式 Issues 与 FrameWorkStats 监控
#include "el/devtools/inspector.h"

#ifdef EL_ENABLE_INSPECTOR

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/canvas.h"
#include "el/plat/platform.h"
#include "el/widgets/button.h"
#include "el/widgets/input.h"
#include "el/widgets/input_number.h"
#include "el/widgets/primitives.h"

#include "../core/debug_bridge.h"
#include "../core/runtime.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <string>
#include <vector>

namespace el::devtools {

namespace {

using namespace el::ui;
namespace dbg = el::detail::debug;

// 进程内检查器状态（支持多处快捷键/顶栏按钮同步开关）
struct InspectorState {
    bool open = false;
    bool picker = false;
    int tab = 0;               // 0: 元素树与微调, 1: 统计与问题
    uint32_t selectedId = 0;
    uint32_t hoveredId = 0;
    std::wstring filter;
    std::wstring copyFeedback;
};

InspectorState& state() {
    static InspectorState s;
    return s;
}

void triggerRepaintCurrentView() {
    if (el::detail::View* v = el::detail::currentViewOrNull()) {
        v->composer().dirtyCompose = true;
        v->composer().fullComposeDirty = true;
        v->composer().dirtyPaint = true;
        v->composer().paintDirtyFull = true;
        if (Window* w = v->windowOrNull()) w->requestFrame();
    }
}

std::wstring asciiToWide(const char* s) {
    std::wstring out;
    if (!s) return out;
    for (; *s; ++s) out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*s)));
    return out;
}

std::wstring baseFileName(const char* path) {
    if (!path || !*path) return {};
    const char* last = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') last = p + 1;
    }
    return asciiToWide(last);
}

std::wstring toLowerW(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    return out;
}

std::wstring formatFloat(float v) {
    wchar_t buf[32];
    if (std::fabs(v - std::round(v)) < 0.01f) {
        std::swprintf(buf, 32, L"%.0f", v);
    } else {
        std::swprintf(buf, 32, L"%.2f", v);
    }
    return buf;
}

// 将选中节点当前覆盖后的关键 Modifier 拼成可直接粘贴的 C++ Mod() 片段
std::wstring buildModSnippet(const dbg::NodeSnapshot& sn, const Modifier* overrideMod) {
    std::wstring out = L"Mod()";
    auto appendF = [&](const wchar_t* name, float v) {
        out += L".";
        out += name;
        out += L"(" + formatFloat(v) + L".f)";
    };
    const float w = (overrideMod && (overrideMod->set & kModWidth)) ? overrideMod->width : sn.width;
    const float h = (overrideMod && (overrideMod->set & kModHeight)) ? overrideMod->height : sn.height;
    const Edges pad = (overrideMod && (overrideMod->set & kModPadding)) ? overrideMod->pad : sn.pad;
    const float gap = (overrideMod && (overrideMod->set & kModGap)) ? overrideMod->gap : sn.gap;
    const float rad = (overrideMod && (overrideMod->set & kModRadius)) ? overrideMod->corner : sn.radius;
    const float op = (overrideMod && (overrideMod->set & kModOpacity)) ? overrideMod->opacityValue : sn.opacity;
    const Color bg = (overrideMod && (overrideMod->set & kModBackground)) ? overrideMod->bg : sn.bg;

    if (w > 0.f && h > 0.f) {
        out += L".size(" + formatFloat(w) + L".f, " + formatFloat(h) + L".f)";
    } else {
        if (w > 0.f) appendF(L"fixedWidth", w);
        if (h > 0.f) appendF(L"fixedHeight", h);
    }
    if (pad.l > 0.f || pad.t > 0.f || pad.r > 0.f || pad.b > 0.f) {
        if (pad.l == pad.r && pad.t == pad.b && pad.l == pad.t) {
            appendF(L"padding", pad.l);
        } else if (pad.l == pad.r && pad.t == pad.b) {
            out += L".padding(" + formatFloat(pad.l) + L".f, " + formatFloat(pad.t) + L".f)";
        } else {
            out += L".padding(" + formatFloat(pad.l) + L".f, " + formatFloat(pad.t) + L".f, " +
                   formatFloat(pad.r) + L".f, " + formatFloat(pad.b) + L".f)";
        }
    }
    if (gap > 0.f) appendF(L"gapSize", gap);
    if (rad > 0.f) appendF(L"radius", rad);
    if (op < 0.999f) appendF(L"opacity", op);
    if (bg.a() > 0) {
        wchar_t hex[32];
        std::swprintf(hex, 32, L".background(Color(0x%08Xu))", bg.argb);
        out += hex;
    }
    return out;
}

FontSpec makeXsFont() {
    FontSpec s = Tok::font(Tk::kFontBase);
    s.size = 11.5f;
    return s;
}

FontSpec makeSmBoldFont() {
    FontSpec s = Tok::font(Tk::kFontBase);
    s.size = 13.f;
    s.weight = 600;
    return s;
}

void SmallText(std::wstring_view s, TokenId color, Modifier m = {}, bool ellipsis = false) {
    const FontSpec f = makeXsFont();
    TextProps tp;
    tp.content = s;
    tp.color = color;
    tp.fontSpec = &f;
    tp.maxLines = ellipsis ? 1 : 0;
    tp.ellipsis = ellipsis;
    tp.wrap = !ellipsis;
    Text(tp, m);
}

// 绘制盒模型（内容蓝 / 内边距绿 / Flex 间隙紫）与元素尺寸角标
void paintBoxModelOverlay(Canvas& c, const Rect& bounds, el::detail::View& view, uint32_t targetId) {
    (void)bounds;
    if (targetId == 0) return;
    el::detail::Node* n = view.findNodeByElement(targetId);
    if (!n || n->abs.empty()) return;

    const Rect r = n->abs;
    const Edges p = n->mod.pad;
    const Rect content{
        r.x + p.l,
        r.y + p.t,
        std::max(0.f, r.w - p.l - p.r),
        std::max(0.f, r.h - p.t - p.b),
    };

    // Padding 绿色带（四条互不重叠）
    const Color padFill = Color(0x4022C55Eu);
    if (p.t > 0.f) c.fillRect(Rect{ r.x, r.y, r.w, std::min(p.t, r.h) }, padFill);
    if (p.b > 0.f) c.fillRect(Rect{ r.x, r.bottom() - std::min(p.b, r.h), r.w, std::min(p.b, r.h) }, padFill);
    if (p.l > 0.f) c.fillRect(Rect{ r.x, content.y, std::min(p.l, r.w), content.h }, padFill);
    if (p.r > 0.f) c.fillRect(Rect{ r.right() - std::min(p.r, r.w), content.y, std::min(p.r, r.w), content.h }, padFill);

    // 内容区蓝色半透明 + 实线边框
    if (!content.empty()) {
        c.fillRect(content, Color(0x383B82F6u));
    }
    c.strokeRoundRect(r, n->mod.corner, Color(0xFF3B82F6u), 1.5f);

    // Flex Row/Column 间隙紫色高亮条
    if ((n->layout == LayoutKind::Row || n->layout == LayoutKind::Column) && n->children.size() > 1) {
        const Color gapFill = Color(0x4CA855F7u);
        for (size_t i = 0; i + 1 < n->children.size(); ++i) {
            const Rect a = n->children[i]->abs;
            const Rect b = n->children[i + 1]->abs;
            if (a.empty() || b.empty()) continue;
            if (n->layout == LayoutKind::Row && b.x > a.right() + 0.5f) {
                c.fillRect(Rect{ a.right(), content.y, b.x - a.right(), content.h }, gapFill);
            } else if (n->layout == LayoutKind::Column && b.y > a.bottom() + 0.5f) {
                c.fillRect(Rect{ content.x, a.bottom(), content.w, b.y - a.bottom() }, gapFill);
            }
        }
    }

    // 顶部角标：Kind#id · W×H
    wchar_t tagBuf[128];
    std::swprintf(tagBuf, 128, L"%hs#%u · %.0f×%.0f",
                  dbg::componentKindName(n->kind), n->elementId, r.w, r.h);
    const std::wstring badge(tagBuf);
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = 11.f;
    font.weight = 600;
    const TextLayout* tl = view.surface().shaper().layout(badge, font, kInfinity, false, false);
    const float bw = tl ? (tl->width() + 14.f) : std::max(96.f, static_cast<float>(badge.size()) * 6.8f + 14.f);
    const float bh = 20.f;
    const float bx = std::clamp(r.x, 4.f, std::max(4.f, view.windowSize().w - bw - 4.f));
    const float by = (r.y >= bh + 6.f) ? (r.y - bh - 4.f) : std::min(r.bottom() + 4.f, view.windowSize().h - bh - 4.f);
    const Rect pill{ bx, by, bw, bh };
    c.fillRoundRect(pill, 4.f, Color(0xEA1D4ED8u));
    if (tl) {
        c.drawText(*tl, Point{ pill.x + 7.f, pill.y + std::max(1.f, (bh - tl->height()) * 0.5f) }, Color(0xFFFFFFFFu));
    }
}

void renderHighlightOverlay(el::detail::View& view) {
    const auto& st = state();
    const uint32_t targetId = (st.picker && st.hoveredId != 0) ? st.hoveredId : st.selectedId;
    if (!st.picker && targetId == 0) return;

    const Size ws = view.windowSize();
    OverlaySpec ov;
    ov.z = 9990;
    ov.placement = Placement::AtPoint;
    ov.at = Point{ 0.f, 0.f };
    ov.margin = 0.f;
    ov.modal = false;

    EmitSpec node;
    node.kind = ComponentKind::Box;
    node.layout = LayoutKind::Stack;
    node.hitTestable = st.picker;
    if (st.picker) {
        node.onEvent = [&view](Event& e) -> bool {
            if (e.type == EventType::PointerMove) {
                const uint32_t hit = dbg::hitTestElementId(view, e.windowPos);
                if (state().hoveredId != hit) {
                    state().hoveredId = hit;
                    triggerRepaintCurrentView();
                }
                e.stop();
                return true;
            } else if (e.type == EventType::PointerDown && e.button == 0) {
                const uint32_t hit = dbg::hitTestElementId(view, e.windowPos);
                if (hit != 0) state().selectedId = hit;
                state().picker = false;
                state().hoveredId = 0;
                state().open = true;
                triggerRepaintCurrentView();
                e.stop();
                return true;
            }
            return false;
        };
    }

    EmitOverlay(ov, node, Mod().size(ws.w, ws.h), [&view, targetId]() {
        PaintBoxProps pb;
        pb.paint = [&view, targetId](Canvas& c, const Rect& r) {
            paintBoxModelOverlay(c, r, view, targetId);
        };
        PaintBox(pb, Mod().size(view.windowSize().w, view.windowSize().h));
    });
}

void renderPseudoToggles(el::detail::View& view, const dbg::NodeSnapshot& sel) {
    struct PseudoItem {
        const wchar_t* label;
        uint8_t bit;
    };
    constexpr PseudoItem kItems[] = {
        { L":hover", kHover },
        { L":active", kActive },
        { L":focus", kFocus },
        { L":disabled", kDisabled },
    };
    Row(Mod().gapSize(6.f).wrapItems(true), [&] {
        for (const auto& item : kItems) {
            const bool on = (sel.forcedPseudo & item.bit) != 0;
            ButtonProps bp;
            bp.label = item.label;
            bp.size = ControlSize::Sm;
            bp.type = on ? ButtonType::Primary : ButtonType::Default;
            bp.onClick = [&view, id = sel.elementId, cur = sel.forcedPseudo, bit = item.bit] {
                const uint8_t next = (cur & bit) ? static_cast<uint8_t>(cur & ~bit) : static_cast<uint8_t>(cur | bit);
                dbg::setForcedPseudo(view, id, next);
                triggerRepaintCurrentView();
            };
            Button(bp);
        }
    });
}

void renderModifierTweaker(el::detail::View& view, const dbg::NodeSnapshot& sel) {
    Modifier patch{};
    const bool hasPatch = dbg::getModifierOverride(view, sel.elementId, &patch);
    const float curPad = (hasPatch && (patch.set & kModPadding)) ? patch.pad.l : sel.pad.l;
    const float curGap = (hasPatch && (patch.set & kModGap)) ? patch.gap : sel.gap;
    const float curRad = (hasPatch && (patch.set & kModRadius)) ? patch.corner : sel.radius;
    const float curOp = (hasPatch && (patch.set & kModOpacity)) ? patch.opacityValue : sel.opacity;
    const float curW = (hasPatch && (patch.set & kModWidth)) ? patch.width : sel.abs.w;
    const float curH = (hasPatch && (patch.set & kModHeight)) ? patch.height : sel.abs.h;

    auto applyPatch = [&view, id = sel.elementId](auto mutator) {
        Modifier m{};
        dbg::getModifierOverride(view, id, &m);
        mutator(m);
        dbg::setModifierOverride(view, id, m);
        triggerRepaintCurrentView();
    };

    auto numField = [&](const wchar_t* name, float val, float minV, float maxV, float step, int prec, auto onEdit) {
        Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
            SmallText(name, Tk::kColorTextSecondary, Mod().fixedWidth(56.f));
            InputNumberProps inp;
            inp.value = val;
            inp.min = minV;
            inp.max = maxV;
            inp.step = step;
            inp.precision = prec;
            inp.size = ControlSize::Sm;
            inp.onChange = onEdit;
            InputNumber(inp, Mod().growWeight(1.f));
        });
    };

    Column(Mod().gapSize(6.f), [&] {
        numField(L"padding", curPad, 0.f, 128.f, 2.f, 0, [&](float v) {
            applyPatch([v](Modifier& m) { m.padding(v); });
        });
        numField(L"gap", curGap, 0.f, 96.f, 2.f, 0, [&](float v) {
            applyPatch([v](Modifier& m) { m.gapSize(v); });
        });
        numField(L"width", curW, 0.f, 2400.f, 8.f, 0, [&](float v) {
            applyPatch([v](Modifier& m) { m.fixedWidth(v); });
        });
        numField(L"height", curH, 0.f, 1600.f, 8.f, 0, [&](float v) {
            applyPatch([v](Modifier& m) { m.fixedHeight(v); });
        });
        numField(L"radius", curRad, 0.f, 64.f, 1.f, 0, [&](float v) {
            applyPatch([v](Modifier& m) { m.radius(v); });
        });
        numField(L"opacity", curOp, 0.f, 1.f, 0.05f, 2, [&](float v) {
            applyPatch([v](Modifier& m) { m.opacity(v); });
        });

        // 常用背景色快捷覆盖色块
        Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
            SmallText(L"bg", Tk::kColorTextSecondary, Mod().fixedWidth(56.f));
            constexpr Color kSwatches[] = {
                Color(0xFF1E293Bu), Color(0xFF0F766Eu), Color(0xFF1D4ED8u),
                Color(0xFFB45309u), Color(0xFFBE123Cu), Color(0x00000000u),
            };
            for (Color sw : kSwatches) {
                Box(Mod().size(20.f, 20.f).radius(4.f)
                        .background(sw.a() ? sw : Tok::color(Tk::kColorBgPage))
                        .border(Tok::color(Tk::kColorBorderBase), 1.f),
                    [&applyPatch, sw](Event& e) -> bool {
                        if (e.type == EventType::PointerDown && e.button == 0) {
                            applyPatch([sw](Modifier& m) { m.background(sw); });
                            e.stop();
                            return true;
                        }
                        return false;
                    });
            }
        });

        Row(Mod().gapSize(6.f), [&] {
            ButtonProps copyBtn;
            copyBtn.label = L"复制 C++ Mod()";
            copyBtn.size = ControlSize::Sm;
            copyBtn.type = ButtonType::Primary;
            copyBtn.onClick = [sel, hasPatch, patch] {
                const std::wstring code = buildModSnippet(sel, hasPatch ? &patch : nullptr);
                platform().setClipboardText(code);
                state().copyFeedback = L"已复制: " + code;
                triggerRepaintCurrentView();
            };
            Button(copyBtn);

            if (hasPatch) {
                ButtonProps resetBtn;
                resetBtn.label = L"重置覆盖";
                resetBtn.size = ControlSize::Sm;
                resetBtn.onClick = [&view, id = sel.elementId] {
                    dbg::clearModifierOverride(view, id);
                    triggerRepaintCurrentView();
                };
                Button(resetBtn);
            }
        });
        if (!state().copyFeedback.empty()) {
            SmallText(state().copyFeedback, Tk::kColorSuccess);
        }
    });
}

void renderElementsTab(el::detail::View& view) {
    auto& st = state();
    std::vector<dbg::NodeSnapshot> tree;
    dbg::collectNodeTree(view, tree, false);

    InputProps filterInp;
    filterInp.value = st.filter;
    filterInp.placeholder = L"过滤 Kind / #id / Label / Tag...";
    filterInp.clearable = true;
    filterInp.onChange = [](std::wstring v) {
        state().filter = std::move(v);
        triggerRepaintCurrentView();
    };
    Input(filterInp, Mod().fillMaxWidth());

    const std::wstring filterLower = toLowerW(st.filter);
    // 树列表滚动区
    Scroll(ScrollProps{ .axis = Orientation::Vertical },
           Mod().fillMaxWidth().fixedHeight(250.f).radius(6.f)
                .background(Tok::color(Tk::kColorBgPage))
                .border(Tok::color(Tk::kColorBorderLight), 1.f)
                .padding(4.f),
           [&] {
               Column(Mod().fillMaxWidth().gapSize(2.f), [&] {
                   int shown = 0;
                   for (const auto& sn : tree) {
                       if (sn.elementId == 0) continue;
                       wchar_t lineBuf[160];
                       std::swprintf(lineBuf, 160, L"%hs#%u", dbg::componentKindName(sn.kind), sn.elementId);
                       std::wstring title(lineBuf);
                       if (sn.tag && *sn.tag) title += L" [" + asciiToWide(sn.tag) + L"]";
                       if (!sn.label.empty()) {
                           std::wstring shortLbl = sn.label.size() > 18 ? (sn.label.substr(0, 18) + L"…") : sn.label;
                           title += L" \"" + shortLbl + L"\"";
                       }
                       if (!filterLower.empty() && toLowerW(title).find(filterLower) == std::wstring::npos) {
                           continue;
                       }
                       if (++shown > 240) break;

                       const bool selected = (st.selectedId == sn.elementId);
                       const float indent = std::min(static_cast<float>(sn.depth) * 10.f, 110.f);
                       const Color rowBg = selected ? Tok::color(Tk::kColorPrimary).withAlpha(0.18f) : Color{ 0u };
                       Box(Mod().fillMaxWidth().padding(4.f + indent, 3.f, 6.f, 3.f).radius(4.f).background(rowBg),
                           [id = sn.elementId](Event& e) -> bool {
                               if (e.type == EventType::PointerDown && e.button == 0) {
                                   state().selectedId = id;
                                   state().copyFeedback.clear();
                                   triggerRepaintCurrentView();
                                   e.stop();
                                   return true;
                               }
                               return false;
                           },
                           [&] {
                               Row(Mod().fillMaxWidth().gapSize(6.f).alignItems(Align::Center), [&] {
                                   SmallText(title, selected ? Tk::kColorPrimary : Tk::kColorTextRegular,
                                             Mod().growWeight(1.f), true);
                                   wchar_t szBuf[40];
                                   std::swprintf(szBuf, 40, L"%.0f×%.0f", sn.abs.w, sn.abs.h);
                                   SmallText(szBuf, Tk::kColorTextPlaceholder, Mod(), true);
                               });
                           });
                   }
               });
           });

    // 选中节点详情与微调面板
    dbg::NodeSnapshot sel;
    if (st.selectedId != 0 && dbg::findNodeSnapshot(view, st.selectedId, &sel)) {
        Column(Mod().fillMaxWidth().padding(8.f).gapSize(8.f).radius(6.f)
                   .background(Tok::color(Tk::kColorBgPage))
                   .border(Tok::color(Tk::kColorBorderLight), 1.f),
               [&] {
                   wchar_t head[160];
                   std::swprintf(head, 160, L"%hs #%u · %hs · (%.0f, %.0f) %.0f×%.0f",
                                 dbg::componentKindName(sel.kind), sel.elementId, dbg::layoutKindName(sel.layout),
                                 sel.abs.x, sel.abs.y, sel.abs.w, sel.abs.h);
                   SmallText(head, Tk::kColorTextPrimary);
                   if (sel.file && *sel.file) {
                       const std::wstring shortLoc = L"源码定位: " + baseFileName(sel.file) + L":" + std::to_wstring(sel.line);
                       const std::wstring fullLoc = asciiToWide(sel.file) + L":" + std::to_wstring(sel.line);
                       Row(Mod().fillMaxWidth().gapSize(6.f).alignItems(Align::Center), [&] {
                           SmallText(shortLoc, Tk::kColorPrimary, Mod().growWeight(1.f), true);
                           ButtonProps locBtn;
                           locBtn.label = L"复制路径";
                           locBtn.size = ControlSize::Sm;
                           locBtn.onClick = [fullLoc] {
                               platform().setClipboardText(fullLoc);
                               state().copyFeedback = L"已复制源码位置: " + fullLoc;
                               triggerRepaintCurrentView();
                           };
                           Button(locBtn);
                       });
                   }
                   if (sel.tag && *sel.tag) {
                       SmallText(L"DebugTag: " + asciiToWide(sel.tag), Tk::kColorWarning);
                   }
                   SmallText(L"强制伪状态", Tk::kColorTextSecondary);
                   renderPseudoToggles(view, sel);
                   SmallText(L"实时 Modifier 微调", Tk::kColorTextSecondary);
                   renderModifierTweaker(view, sel);
               });
    } else {
        SmallText(L"点击上方节点或按 Ctrl+Shift+C 在画布拾取元素以检查与微调样式。", Tk::kColorTextPlaceholder);
    }
}

void renderPerfAndIssuesTab(el::detail::View& view) {
    const FrameWorkStats& s = view.workStats();
    auto metricRow = [](const wchar_t* name, uint64_t val) {
        Row(Mod().fillMaxWidth().justifyContent(Justify::SpaceBetween).padding(6.f, 2.f), [&] {
            SmallText(name, Tk::kColorTextSecondary);
            SmallText(std::to_wstring(val), Tk::kColorTextPrimary);
        });
    };

    Column(Mod().fillMaxWidth().padding(8.f).gapSize(4.f).radius(6.f)
               .background(Tok::color(Tk::kColorBgPage))
               .border(Tok::color(Tk::kColorBorderLight), 1.f),
           [&] {
               SmallText(L"FrameWorkStats（单帧/累计工作量）", Tk::kColorTextPrimary);
               metricRow(L"sizeof(Node) 字节", static_cast<uint64_t>(el::detail::nodeByteSize()));
               metricRow(L"composeRuns", s.composeRuns);
               metricRow(L"memoSkips", s.memoSkips);
               metricRow(L"layoutRuns", s.layoutRuns);
               metricRow(L"partialPaintFrames", s.partialPaintFrames);
               metricRow(L"fullPaintFrames", s.fullPaintFrames);
               metricRow(L"nodesCreated", s.nodesCreated);
               metricRow(L"nodesDestroyed", s.nodesDestroyed);
               metricRow(L"framesRendered", s.framesRendered);
               ButtonProps reset;
               reset.label = L"清零计数器";
               reset.size = ControlSize::Sm;
               reset.onClick = [&view] {
                   view.resetWorkStats();
                   triggerRepaintCurrentView();
               };
               Button(reset);
           });

    std::vector<dbg::DebugIssue> issues;
    dbg::collectIssues(view, issues);
    Column(Mod().fillMaxWidth().padding(8.f).gapSize(6.f).radius(6.f)
               .background(Tok::color(Tk::kColorBgPage))
               .border(Tok::color(Tk::kColorBorderLight), 1.f),
           [&] {
               SmallText(L"反模式诊断 Issues (" + std::to_wstring(issues.size()) + L")", Tk::kColorTextPrimary);
               if (issues.empty()) {
                   SmallText(L"当前视图未检出重复 Key、击穿 MemoScope 或异常续帧问题。", Tk::kColorSuccess);
               } else {
                   for (const auto& iss : issues) {
                       Row(Mod().fillMaxWidth().gapSize(6.f).padding(4.f).radius(4.f)
                               .background(Tok::color(Tk::kColorWarning).withAlpha(0.10f)),
                           [&] {
                               SmallText(asciiToWide(iss.code), Tk::kColorWarning);
                               SmallText(iss.detail, Tk::kColorTextRegular, Mod().growWeight(1.f));
                           });
                   }
               }
           });
}

void renderDockedPanel(el::detail::View& view) {
    auto& st = state();
    if (!st.open) return;

    constexpr float kPanelW = 368.f;
    const Size ws = view.windowSize();
    const float panelH = std::max(240.f, ws.h);
    const float panelX = std::max(0.f, ws.w - kPanelW);

    OverlaySpec ov;
    ov.z = 9995;
    ov.placement = Placement::AtPoint;
    ov.at = Point{ panelX, 0.f };
    ov.margin = 0.f;
    ov.modal = false;

    EmitSpec node;
    node.kind = ComponentKind::Drawer;
    node.layout = LayoutKind::Column;
    node.hitTestable = true;

    EmitOverlay(ov, node,
                Mod().size(kPanelW, panelH)
                    .background(Tok::color(Tk::kColorBgCard))
                    .border(Tok::color(Tk::kColorBorderBase), 1.f),
                [&] {
                    // 顶栏：标题、拾取、刷新、关闭
                    Row(Mod().fillMaxWidth().padding(10.f, 8.f).gapSize(6.f).alignItems(Align::Center)
                            .background(Tok::color(Tk::kColorBgPage)),
                        [&] {
                            const FontSpec titleFont = makeSmBoldFont();
                            TextProps titleProps;
                            titleProps.content = L"DevTools Inspector";
                            titleProps.color = Tk::kColorTextPrimary;
                            titleProps.fontSpec = &titleFont;
                            Text(titleProps, Mod().growWeight(1.f));
                            ButtonProps pickBtn;
                            pickBtn.label = st.picker ? L"拾取中..." : L"拾取";
                            pickBtn.size = ControlSize::Sm;
                            pickBtn.type = st.picker ? ButtonType::Primary : ButtonType::Default;
                            pickBtn.onClick = [] { setPickerActive(!isPickerActive()); };
                            Button(pickBtn);

                            ButtonProps closeBtn;
                            closeBtn.label = L"×";
                            closeBtn.size = ControlSize::Sm;
                            closeBtn.onClick = [] { setInspectorOpen(false); };
                            Button(closeBtn);
                        });

                    // 页签切换
                    Row(Mod().fillMaxWidth().padding(10.f, 6.f).gapSize(6.f), [&] {
                        ButtonProps t0;
                        t0.label = L"元素树与微调";
                        t0.size = ControlSize::Sm;
                        t0.type = st.tab == 0 ? ButtonType::Primary : ButtonType::Default;
                        t0.onClick = [] {
                            state().tab = 0;
                            triggerRepaintCurrentView();
                        };
                        Button(t0);

                        ButtonProps t1;
                        t1.label = L"统计与 Issues";
                        t1.size = ControlSize::Sm;
                        t1.type = st.tab == 1 ? ButtonType::Primary : ButtonType::Default;
                        t1.onClick = [] {
                            state().tab = 1;
                            triggerRepaintCurrentView();
                        };
                        Button(t1);
                    });

                    // 内容滚动区
                    Scroll(ScrollProps{ .axis = Orientation::Vertical },
                           Mod().fillMaxWidth().growWeight(1.f).padding(10.f),
                           [&] {
                               Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
                                   if (st.tab == 0) renderElementsTab(view);
                                   else renderPerfAndIssuesTab(view);
                               });
                           });
                });
}

}  // namespace

void InspectorOverlay() {
    el::detail::View* view = el::detail::currentViewOrNull();
    if (!view) return;
    if (!state().open && !state().picker) return;
    // 所有检查器覆盖层节点均在 UncountedScopeGuard 内发射，绝不污染业务统计与节点树
    dbg::UncountedScopeGuard uncounted;
    renderHighlightOverlay(*view);
    renderDockedPanel(*view);
}

bool handleInspectorShortcut(Event& e) {
    if (e.type != EventType::KeyDown) return false;
    if (e.vk == Key::kF12 || (e.ctrl && e.shift && (e.vk == 'I' || e.vk == 'i'))) {
        toggleInspector();
        return true;
    }
    if (e.ctrl && e.shift && (e.vk == 'C' || e.vk == 'c')) {
        setPickerActive(!isPickerActive());
        return true;
    }
    if (e.vk == Key::kEscape && isPickerActive()) {
        setPickerActive(false);
        return true;
    }
    return false;
}

bool isInspectorOpen() { return state().open; }

void setInspectorOpen(bool open) {
    state().open = open;
    if (!open) {
        state().picker = false;
        state().hoveredId = 0;
    }
    triggerRepaintCurrentView();
}

void toggleInspector() { setInspectorOpen(!state().open); }

bool isPickerActive() { return state().picker; }

void setPickerActive(bool active) {
    state().picker = active;
    if (active) state().open = true;
    else state().hoveredId = 0;
    triggerRepaintCurrentView();
}

}  // namespace el::devtools

#endif  // EL_ENABLE_INSPECTOR
