// DocumentView 声明式 Word 阅读组件：顶部工具栏、左侧大纲目录抽屉、虚拟化自适应阅读画布与交互控制。
#include "el/widgets/docx_viewer.h"

#include "docx_viewer_internal.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

namespace el::ui {
namespace {

using docx::BlockKind;
using docx::Document;
using namespace docx_detail;

// 仅允许安全外部协议（http/https/mailto），杜绝恶意 .docx 通过 file:// 或 UNC 路径触发任意命令执行
bool isSafeExternalUrl(std::wstring_view url) noexcept {
    if (url.empty() || url.size() > 8192u) return false;
    auto startsCi = [&](std::wstring_view prefix) noexcept {
        if (url.size() < prefix.size()) return false;
        for (size_t i = 0; i < prefix.size(); ++i) {
            wchar_t ch = url[i];
            if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
            if (ch != prefix[i]) return false;
        }
        return true;
    };
    return startsCi(L"http://") || startsCi(L"https://") || startsCi(L"mailto:");
}

void applyCursor(DocViewState& st, CursorShape shape) {
    // View::updateHover 每帧会将未设 kModCursor 的画布重置为 Arrow，因此此处必须无条件同步系统光标
    st.lastCursor = shape;
    if (Window* win = currentWindow()) {
        win->setCursor(shape);
    }
}

// 缩放并尽量保持视口顶部的阅读块锚定，减少跳动感
bool applyDocZoom(const Document& doc, DocViewState& st, float nextZoom) {
    const float clamped = std::clamp(std::round(nextZoom * 20.f) / 20.f, kMinZoom, kMaxZoom);
    if (std::fabs(clamped - st.zoom) < 0.005f) return false;

    size_t anchorBlk = 0u;
    float anchorFrac = 0.f;
    if (!st.blockBottoms.empty() && st.blocks.size() == doc.blocks.size()) {
        const auto it = std::upper_bound(st.blockBottoms.begin(), st.blockBottoms.end(), st.scrollY);
        anchorBlk = std::min(doc.blocks.size() - 1u, static_cast<size_t>(it - st.blockBottoms.begin()));
        const float h = std::max(1.f, st.blockBottoms[anchorBlk] - st.blockTops[anchorBlk]);
        anchorFrac = std::clamp((st.scrollY - st.blockTops[anchorBlk]) / h, 0.f, 1.f);
    }

    st.smoothScrolling = false;
    st.targetBlockIndex = SIZE_MAX;
    st.zoom = clamped;
    st.invalidateLayout();

    if (!st.lastViewport.empty()) {
        ensureDocLayout(doc, st, st.lastViewport.w);
        if (anchorBlk < st.blockTops.size()) {
            ensureBlocksMeasuredRange(doc, st, anchorBlk, std::min(doc.blocks.size(), anchorBlk + 16u));
            const float h = std::max(0.f, st.blockBottoms[anchorBlk] - st.blockTops[anchorBlk]);
            st.scrollY = st.blockTops[anchorBlk] + anchorFrac * h;
        }
        clampDocScroll(st, st.lastViewport);
    }
    return true;
}

bool handleDocCanvasEvent(Event& e,
                          const std::shared_ptr<Document>& doc,
                          const std::shared_ptr<DocViewState>& st,
                          State<uint64_t> uiRev,
                          const DocumentViewProps& props) {
    if (!doc || !st) return false;
    const Rect box = e.bounds;
    // 统一使用与 e.bounds 同坐标系的布局坐标，避免 DockSpace translate 祖先导致滚动条/选区/链接偏移
    const Point pos = e.layoutPos();
    if (!box.empty()) {
        st->lastViewport = box;
        ensureDocLayout(*doc, *st, box.w);
    }

    auto syncOutlineHighlight = [&] {
        if (!st->lastDrawerVisible || doc->outline.empty()) return;
        const size_t nextIdx = findActiveOutlineIndex(*doc, *st);
        if (nextIdx != st->activeOutlineIdx) {
            st->activeOutlineIdx = nextIdx;
            if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
        }
    };

    if (e.type == EventType::Wheel) {
        st->smoothScrolling = false;
        if (e.ctrl && props.allowZoom) {
            const float delta = (e.wheel > 0.f) ? 0.1f : -0.1f;
            if (applyDocZoom(*doc, *st, st->zoom + delta)) {
                if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                requestRedraw();
            }
            e.stop();
            return true;
        }
        const float stepDip = (platformOrNull() ? platformOrNull()->wheelStepDip() : 96.f) * 0.72f;
        const float prevX = st->scrollX;
        const float prevY = st->scrollY;
        if (e.shift && std::fabs(e.wheel) > 0.001f) {
            st->scrollX -= e.wheel * stepDip;
        } else {
            st->scrollY -= e.wheel * stepDip;
            st->scrollX += e.wheelX * stepDip;
        }
        clampDocScroll(*st, box);
        if (std::fabs(st->scrollX - prevX) < 0.01f && std::fabs(st->scrollY - prevY) < 0.01f) {
            return false;
        }
        syncOutlineHighlight();
        requestRedraw();
        e.stop();
        return true;
    }

    if (e.type == EventType::PointerDown && e.button == 0) {
        st->smoothScrolling = false;
        float maxX = 0.f;
        float maxY = 0.f;
        syncDocScrollbars(*st, box, &maxX, &maxY);

        if (st->vBar.beginPress(pos, true, box, st->scrollY, maxY, true, box.h * 0.85f)) {
            st->dragMode = st->vBar.dragging ? DragMode::ScrollV : DragMode::None;
            clampDocScroll(*st, box);
            syncOutlineHighlight();
            requestRedraw();
            e.stop();
            return true;
        }
        if (st->hBar.beginPress(pos, false, box, st->scrollX, maxX, true, box.w * 0.85f)) {
            st->dragMode = st->hBar.dragging ? DragMode::ScrollH : DragMode::None;
            clampDocScroll(*st, box);
            requestRedraw();
            e.stop();
            return true;
        }

        st->dragMode = DragMode::SelectText;
        st->pressWinPos = pos;
        st->pointerMoved = false;
        const DocPos hit = hitTestDocPoint(*doc, *st, box, pos);
        st->selAnchor = hit;
        st->selFocus = hit;
        requestRedraw();
        e.stop();
        return true;
    }

    if (e.type == EventType::PointerMove) {
        float maxX = 0.f;
        float maxY = 0.f;
        syncDocScrollbars(*st, box, &maxX, &maxY);

        if (st->dragMode == DragMode::ScrollV) {
            const float vTrack = std::max(1.f, box.h - 4.f - (st->hBar.active() ? detail::kCodeScrollHot : 4.f));
            if (st->vBar.updateDrag(pos, true, vTrack, st->scrollY, maxY)) {
                clampDocScroll(*st, box);
                syncOutlineHighlight();
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::ScrollH) {
            const float hTrack = std::max(1.f, box.w - 4.f - (st->vBar.active() ? detail::kCodeScrollHot : 4.f));
            if (st->hBar.updateDrag(pos, false, hTrack, st->scrollX, maxX)) {
                clampDocScroll(*st, box);
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::SelectText) {
            if (!st->pointerMoved &&
                std::hypot(pos.x - st->pressWinPos.x, pos.y - st->pressWinPos.y) >= 3.f) {
                st->pointerMoved = true;
            }
            st->selFocus = hitTestDocPoint(*doc, *st, box, pos);
            applyCursor(*st, CursorShape::IBeam);
            requestRedraw();
            e.stop();
            return true;
        }

        const bool onV = st->vBar.active() && st->vBar.trackRect.contains(pos);
        const bool onH = !onV && st->hBar.active() && st->hBar.trackRect.contains(pos);
        const bool vChanged = st->vBar.setHovered(onV);
        const bool hChanged = st->hBar.setHovered(onH);
        if (vChanged || hChanged) requestRedraw();

        if (onV || onH) {
            st->hoveredLink.clear();
            applyCursor(*st, CursorShape::Arrow);
            return false;
        }

        std::wstring url;
        if (hitTestDocLink(*doc, *st, box, pos, &url)) {
            st->hoveredLink = std::move(url);
            applyCursor(*st, CursorShape::Hand);
        } else {
            st->hoveredLink.clear();
            const float cardX = pageOriginX(*st, box);
            const bool insidePage = (pos.x >= cardX && pos.x <= cardX + st->metrics.pageWidth);
            applyCursor(*st, insidePage ? CursorShape::IBeam : CursorShape::Arrow);
        }
        return false;
    }

    if (e.type == EventType::PointerUp && e.button == 0) {
        const bool canceled = (e.windowPos.x < -1e5f || e.windowPos.y < -1e5f);
        if (st->dragMode == DragMode::ScrollV || st->dragMode == DragMode::ScrollH) {
            st->vBar.setDragging(false);
            st->hBar.setDragging(false);
            st->vBar.setHovered(!canceled && st->vBar.active() && st->vBar.trackRect.contains(pos));
            st->hBar.setHovered(!canceled && st->hBar.active() && st->hBar.trackRect.contains(pos));
            st->dragMode = DragMode::None;
            requestRedraw();
            e.stop();
            return true;
        }
        if (st->dragMode == DragMode::SelectText) {
            st->dragMode = DragMode::None;
            // 窗口失焦触发的合成 PointerUp（极小负坐标）仅取消拖拽，不清空选区也不误触发链接点击
            if (canceled) {
                e.stop();
                return true;
            }
            if (!st->pointerMoved) {
                st->clearSelection();
                std::wstring url;
                if (hitTestDocLink(*doc, *st, box, pos, &url) && !url.empty()) {
                    // 优先处理文档内部 #bookmark 书签跳转
                    if (url.size() > 1u && url[0] == L'#') {
                        const std::wstring target = url.substr(1u);
                        for (size_t bi = 0u; bi < doc->blocks.size(); ++bi) {
                            if (const auto* para = doc->blocks[bi].asParagraph();
                                para && para->bookmarkId == target) {
                                scrollToBlock(*doc, *st, bi, true);
                                break;
                            }
                        }
                    } else if (isSafeExternalUrl(url)) {
                        if (props.onOpenLink) {
                            props.onOpenLink(url);
                        } else if (Platform* p = platformOrNull()) {
                            p->openUrl(url);
                        }
                    }
                }
            }
            requestRedraw();
            e.stop();
            return true;
        }
        return false;
    }

    if (e.type == EventType::PointerLeave) {
        if (st->dragMode == DragMode::None) {
            const bool vChanged = st->vBar.setHovered(false);
            const bool hChanged = st->hBar.setHovered(false);
            st->hoveredLink.clear();
            applyCursor(*st, CursorShape::Arrow);
            if (vChanged || hChanged) requestRedraw();
        }
        return false;
    }

    if (e.type == EventType::KeyDown) {
        if (e.ctrl && e.vk == Key::kC) {
            if (st->hasSelection()) {
                const std::wstring text = extractSelectedText(*doc, *st);
                if (!text.empty()) {
                    if (Platform* p = platformOrNull()) p->setClipboardText(text);
                }
                e.stop();
                return true;
            }
            return false;
        }
        if (e.ctrl && e.vk == Key::kA) {
            if (!st->blocks.empty()) {
                const size_t last = st->blocks.size() - 1u;
                size_t endOff = 0u;
                if (const auto* para = doc->blocks[last].asParagraph()) {
                    endOff = st->blocks[last].measured
                        ? st->blocks[last].para.plainText.size()
                        : doc_detail::extractParagraphPlainText(*para).size();
                } else if (st->blocks[last].kind == BlockKind::Table) {
                    endOff = 1u;
                }
                st->selAnchor = DocPos{ 0u, 0u };
                st->selFocus = DocPos{ last, endOff };
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (e.ctrl && props.allowZoom) {
            if (e.vk == Key::k0 || e.vk == 0x60) {
                if (applyDocZoom(*doc, *st, 1.f)) {
                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                    requestRedraw();
                }
                e.stop();
                return true;
            }
            if (e.vk == Key::kPlus || e.vk == 0x6B) {
                if (applyDocZoom(*doc, *st, st->zoom + 0.1f)) {
                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                    requestRedraw();
                }
                e.stop();
                return true;
            }
            if (e.vk == Key::kMinus || e.vk == 0x6D) {
                if (applyDocZoom(*doc, *st, st->zoom - 0.1f)) {
                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                    requestRedraw();
                }
                e.stop();
                return true;
            }
        }
        if (e.vk == Key::kEscape && st->hasSelection()) {
            st->clearSelection();
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.vk == Key::kPageDown || e.vk == Key::kPageUp ||
            e.vk == Key::kDown || e.vk == Key::kUp ||
            e.vk == Key::kHome || e.vk == Key::kEnd) {
            st->smoothScrolling = false;
            const float pageStep = std::max(120.f, st->lastViewport.h * 0.85f);
            if (e.vk == Key::kPageDown) st->scrollY += pageStep;
            else if (e.vk == Key::kPageUp) st->scrollY -= pageStep;
            else if (e.vk == Key::kDown) st->scrollY += 56.f;
            else if (e.vk == Key::kUp) st->scrollY -= 56.f;
            else if (e.vk == Key::kHome) st->scrollY = 0.f;
            else if (e.vk == Key::kEnd) st->scrollY = st->metrics.totalHeight;
            clampDocScroll(*st, st->lastViewport);
            syncOutlineHighlight();
            requestRedraw();
            e.stop();
            return true;
        }
    }

    return false;
}

// 统计文档段落数与逻辑页数（按显式分页符及段前分页计数）
void computeDocStats(const Document& doc, size_t* outParas, size_t* outPages) {
    size_t paras = 0u;
    size_t pages = 1u;
    bool seenOnPage = false;
    for (const auto& blk : doc.blocks) {
        if (blk.kind == BlockKind::PageBreak) {
            ++pages;
            seenOnPage = false;
        } else if (const auto* para = blk.asParagraph()) {
            if (para->pageBreakBefore && seenOnPage) ++pages;
            ++paras;
            seenOnPage = true;
        } else {
            seenOnPage = true;
        }
    }
    *outParas = paras;
    *outPages = doc.blocks.empty() ? 0u : pages;
}

struct DocxRootVisual : VisualBase {
    std::shared_ptr<DocViewState> st;
};

// 根布局宽度变化时仅做阈值跨越重组，不破坏性修改用户的 outlineOpen 偏好
void onDocxRootLayout(const VisualBase& base, Size size) {
    const auto& v = static_cast<const DocxRootVisual&>(base);
    if (!v.st || size.w <= 1.f) return;
    const float prevW = v.st->lastRootWidth;
    v.st->lastRootWidth = size.w;
    if (size.w >= kOutlineAutoCollapseWidth) {
        v.st->outlineUserExpandedInNarrow = false;
    }
    const bool crossedAuto =
        (prevW <= 1.f) ? (size.w < kOutlineAutoCollapseWidth)
                       : ((prevW < kOutlineAutoCollapseWidth) != (size.w < kOutlineAutoCollapseWidth));
    const bool crossedMin =
        (prevW <= 1.f) ? (size.w < kOutlineMinContainerWidth)
                       : ((prevW < kOutlineMinContainerWidth) != (size.w < kOutlineMinContainerWidth));
    if (crossedAuto || crossedMin) {
        requestCompose();
    }
}

}  // namespace

void DocumentView(const DocumentViewProps& props, Modifier m) {
    auto st = UseMemo<std::shared_ptr<DocViewState>>(1, [] { return std::make_shared<DocViewState>(); });
    UseEffectCleanup(1, [weak = std::weak_ptr<DocViewState>(st)] {
        return [weak] {
            if (auto s = weak.lock()) s->mediaCache.clear();
        };
    });
    auto uiRev = UseState<uint64_t>(0);
    (void)uiRev.get();

    const std::shared_ptr<Document> doc = props.document;
    const bool docChanged = (st->boundDoc.lock().get() != doc.get()) || (st->hasBoundDoc && !doc);
    if (docChanged || !st->outlineInitialized) {
        if (docChanged) {
            st->boundDoc = doc;
            st->hasBoundDoc = (doc != nullptr);
            st->mediaCache.bindMedia(doc ? doc->media : nullptr);
            st->scrollX = 0.f;
            st->scrollY = 0.f;
            st->zoom = 1.f;
            st->smoothScrolling = false;
            st->targetBlockIndex = SIZE_MAX;
            st->dragMode = DragMode::None;
            st->activeOutlineIdx = 0u;
            st->hoveredLink.clear();
            st->clearSelection();
            st->invalidateLayout();
            st->vBar.resetGeometry();
            st->hBar.resetGeometry();
            st->outlineUserExpandedInNarrow = false;
            st->cachedParaCount = 0u;
            st->cachedPageCount = 0u;
            st->lastDisplayedPageCount = 0u;
            if (doc) computeDocStats(*doc, &st->cachedParaCount, &st->cachedPageCount);
        }
        st->outlineOpen = props.showOutline && doc && !doc->outline.empty();
        st->outlineInitialized = true;
    }

    // 窄容器按派生状态自动折叠大纲：拉宽窗口时自动恢复用户已开启的大纲，极窄宽度下禁用目录按钮
    const float containerW = (st->lastRootWidth > 1.f)
        ? st->lastRootWidth
        : (st->lastViewport.empty() ? 0.f : (st->lastViewport.w + (st->lastDrawerVisible ? kOutlineWidthDip : 0.f)));
    const bool hasOutline = doc && !doc->outline.empty();
    const bool knownWidth = (containerW > 1.f);
    const bool canShowOutline = hasOutline && (!knownWidth || containerW >= kOutlineMinContainerWidth);
    const bool autoCollapsed = knownWidth && (containerW < kOutlineAutoCollapseWidth);
    const bool showDrawer = canShowOutline && st->outlineOpen &&
                            (!autoCollapsed || st->outlineUserExpandedInNarrow);
    st->lastDrawerVisible = showDrawer;

    Modifier rootMod = std::move(m);
    if (!(rootMod.set & kModBorder)) rootMod.border(Tok::color(Tk::kColorBorderBase), 1.f);
    if (!(rootMod.set & kModRadius)) rootMod.radius(Tok::number(Tk::kRadiusMd));
    rootMod.clipContent();

    const bool dark = Theme::current().dark();
    const Locale& loc = locale();
    const Color barBg = dark ? Color(0xFF151822u) : Color(0xFFF6F8FCu);
    const Color sideBg = dark ? Color(0xFF131620u) : Color(0xFFFAFBFDu);
    const Color dividerCol = Tok::color(Tk::kColorBorderLight);

    auto rootVis = std::make_shared<DocxRootVisual>();
    rootVis->st = st;
    EmitSpec rootSpec;
    rootSpec.kind = ComponentKind::DocxViewer;
    rootSpec.visual = rootVis;
    rootSpec.layout = LayoutKind::Column;
    rootSpec.onLayout = onDocxRootLayout;

    Emit(rootSpec, std::move(rootMod), [&] {
        // 1. 顶部轻量阅读工具栏（目录开关、文档标题、缩放控制与段落/页数统计）
        if (props.showToolbar) {
            const size_t paraCount = st->cachedParaCount;
            const size_t pageCount = doc ? computeDisplayPageCount(*doc, *st) : 0u;
            st->lastDisplayedPageCount = pageCount;
            const int zoomPct = static_cast<int>(std::lround(st->zoom * 100.f));

            Row(Mod().fixedHeight(kToolbarHeightDip).fillMaxWidth()
                     .padding(Edges{ 10.f, 0.f, 10.f, 0.f })
                     .background(barBg)
                     .alignItems(Align::Center)
                     .gapSize(8.f),
                [&] {
                    if (hasOutline) {
                        Button(ButtonProps{
                            .label = loc.docOutline,
                            .type = showDrawer ? ButtonType::Primary : ButtonType::Text,
                            .size = ControlSize::Sm,
                            .disabled = !canShowOutline,
                            .onClick = [st, uiRev, showDrawer, autoCollapsed] {
                                if (showDrawer) {
                                    st->outlineOpen = false;
                                    st->outlineUserExpandedInNarrow = false;
                                } else {
                                    st->outlineOpen = true;
                                    if (autoCollapsed) st->outlineUserExpandedInNarrow = true;
                                }
                                if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                            },
                            .plain = showDrawer,
                        });
                    }

                    FontSpec titleFont = Tok::font(Tk::kFontBase);
                    titleFont.size = Tok::number(Tk::kFontSizeXs);
                    titleFont.weight = 600;
                    const std::wstring titleStr =
                        (doc && !doc->title.empty()) ? doc->title : loc.docDefaultTitle;
                    Text(TextProps{ .content = titleStr,
                                    .color = Tk::kColorTextPrimary,
                                    .ellipsis = true,
                                    .wrap = false,
                                    .fontSpec = &titleFont },
                         Mod().growWeight(1.f));

                    FontSpec metaFont = Tok::font(Tk::kFontBase);
                    metaFont.size = Tok::number(Tk::kFontSizeXs);
                    if (doc && !doc->empty()) {
                        const std::wstring stats = localeFormat(
                            loc.docStats, { std::to_wstring(paraCount), std::to_wstring(pageCount) });
                        Text(TextProps{ .content = stats,
                                        .color = Tk::kColorTextSecondary,
                                        .wrap = false,
                                        .fontSpec = &metaFont });
                    }

                    if (props.allowZoom && doc && !doc->empty()) {
                        Button(ButtonProps{
                            .label = L"−",
                            .type = ButtonType::Text,
                            .size = ControlSize::Sm,
                            .disabled = (st->zoom <= kMinZoom + 0.01f),
                            .onClick = [doc, st, uiRev] {
                                if (applyDocZoom(*doc, *st, st->zoom - 0.1f)) {
                                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                                    requestRedraw();
                                }
                            },
                        });
                        Button(ButtonProps{
                            .label = std::to_wstring(zoomPct) + L"%",
                            .type = ButtonType::Text,
                            .size = ControlSize::Sm,
                            .onClick = [doc, st, uiRev] {
                                if (applyDocZoom(*doc, *st, 1.f)) {
                                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                                    requestRedraw();
                                }
                            },
                        });
                        Button(ButtonProps{
                            .label = L"+",
                            .type = ButtonType::Text,
                            .size = ControlSize::Sm,
                            .disabled = (st->zoom >= kMaxZoom - 0.01f),
                            .onClick = [doc, st, uiRev] {
                                if (applyDocZoom(*doc, *st, st->zoom + 0.1f)) {
                                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                                    requestRedraw();
                                }
                            },
                        });
                    }
                });
            Box(Mod().fillMaxWidth().fixedHeight(1.f).background(dividerCol));
        }

        // 2. 主阅读体：左侧可选大纲目录抽屉 + 右侧虚拟化阅读画布
        Row(Mod().growWeight(1.f).fillMaxWidth().clipContent(), [&] {
            if (showDrawer) {
                Column(Mod().fixedWidth(kOutlineWidthDip).fillMaxHeight().background(sideBg).clipContent(), [&] {
                    FontSpec hdrFont = Tok::font(Tk::kFontBase);
                    hdrFont.size = Tok::number(Tk::kFontSizeXs);
                    hdrFont.weight = 600;
                    Box(Mod().fillMaxWidth().padding(Edges{ 12.f, 9.f, 10.f, 7.f }), [&] {
                        Text(TextProps{ .content = loc.docOutlineTitle,
                                        .color = Tk::kColorTextSecondary,
                                        .wrap = false,
                                        .fontSpec = &hdrFont });
                    });
                    Box(Mod().fillMaxWidth().fixedHeight(1.f).background(dividerCol));

                    ScrollProps sp;
                    sp.axis = Orientation::Vertical;
                    sp.showBar = true;
                    sp.gutter = ScrollbarGutter::Overlay;
                    Scroll(sp, Mod().growWeight(1.f).fillMaxWidth(), [&] {
                        Column(Mod().fillMaxWidth().padding(Edges{ 6.f, 6.f, 6.f, 10.f }).gapSize(2.f), [&] {
                            const Color activeBg = Tok::color(Tk::kColorPrimary).withAlpha(dark ? 0.22f : 0.12f);
                            FontSpec itemFont = Tok::font(Tk::kFontBase);
                            itemFont.size = Tok::number(Tk::kFontSizeXs);

                            for (size_t i = 0; i < doc->outline.size(); ++i) {
                                const auto& entry = doc->outline[i];
                                const bool active = (i == st->activeOutlineIdx);
                                const uint8_t lvl = std::clamp<uint8_t>(entry.level, 1u, 6u);
                                const float indent = 8.f + static_cast<float>(lvl - 1u) * 12.f;
                                FontSpec rowFont = itemFont;
                                rowFont.weight = (lvl == 1u || active) ? 600 : 400;

                                Modifier itemMod = Mod().fillMaxWidth()
                                                       .padding(Edges{ indent, 6.f, 8.f, 6.f })
                                                       .radius(Tok::number(Tk::kRadiusSm))
                                                       .cursorShape(CursorShape::Hand);
                                if (active) itemMod.background(activeBg);

                                Box(std::move(itemMod),
                                    [doc, st, uiRev, i, blkIdx = entry.blockIndex](Event& ev) -> bool {
                                        if (ev.type == EventType::PointerUp && ev.button == 0) {
                                            st->activeOutlineIdx = i;
                                            scrollToBlock(*doc, *st, blkIdx, true);
                                            if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                                            ev.stop();
                                            return true;
                                        }
                                        return false;
                                    },
                                    [&] {
                                        Text(TextProps{
                                            .content = entry.title,
                                            .color = active ? Tk::kColorPrimary : Tk::kColorTextPrimary,
                                            .ellipsis = true,
                                            .wrap = false,
                                            .fontSpec = &rowFont,
                                        });
                                    });
                            }
                        });
                    });
                });
                Box(Mod().fixedWidth(1.f).fillMaxHeight().background(dividerCol));
            }

            auto vis = std::make_shared<DocxVisual>();
            vis->doc = doc;
            vis->st = st;
            vis->paperWhite = props.paperWhite;
            vis->showToolbar = props.showToolbar;
            vis->emptyLabel = loc.noData;

            EmitSpec canvasSpec;
            canvasSpec.kind = ComponentKind::DocxViewer;
            canvasSpec.visual = vis;
            canvasSpec.draw = drawDocxCanvas;
            canvasSpec.focusable = true;
            canvasSpec.customFocusRing = true;
            canvasSpec.captureKeys = true;
            canvasSpec.onEvent = [doc, st, uiRev, props](Event& e) -> bool {
                return handleDocCanvasEvent(e, doc, st, uiRev, props);
            };
            Emit(canvasSpec, Mod().growWeight(1.f).fillMaxHeight().clipContent());
        });
    });
}

}  // namespace el::ui
