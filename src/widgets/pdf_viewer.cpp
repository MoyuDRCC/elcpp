// PdfViewer 声明式组件实现：后台单工作线程异步光栅 + WindowPostToken(RedrawOnly) + 文本拖选 Ctrl+C。
#include "el/widgets/pdf_viewer.h"

#include "code_scrollbar.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/image.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"
#include "pdf_zoom_controls.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace el::ui {
namespace {

constexpr float kPageGap = 12.f;
constexpr float kPagePad = 12.f;
// PDF 标准 72 pt/in 到桌面逻辑像素 96 DIP/in 的自然换算（zoom=1.0 时为真实 100% 尺寸）
constexpr float kPtToDip = 96.f / 72.f;
constexpr float kMinZoom = detail::kPdfMinZoom;
constexpr float kMaxZoom = detail::kPdfMaxZoom;
constexpr float kRevealZoneHeight = 72.f;
constexpr double kControlsHideDelaySec = 0.42;
constexpr double kWheelPulseHideDelaySec = 0.65;

struct CachedPage {
    ImageHandle handle{};
    bool failed = false;
    float renderedScale = 0.f;
    float requestedScale = 0.f;
    uint64_t lastUse = 0;
};

struct PdfViewerState;

enum class PdfJobKind : uint8_t { Raster, ExtractText };

struct PdfWorkItem {
    PdfJobKind kind = PdfJobKind::Raster;
    uint64_t ownerId = 0;
    std::weak_ptr<PdfViewerState> owner;
    std::shared_ptr<pdf::PdfDocument> doc;
    int pageIndex = 0;
    float scale = 1.f;
    uint64_t generation = 0;
    uint64_t copyGen = 0;
    bool needText = false;
    WindowPostToken postToken;
};

struct ReadyPageItem {
    uint64_t generation = 0;
    int pageIndex = 0;
    float requestedScale = 1.f;
    pdf::RasterPage raster;
    bool hasText = false;
    std::vector<pdf::TextSpan> spans;
};

// 按需共享的后台单工作线程：与 PDFium 全局锁自然串行匹配；无活跃视图时线程自主退出，
// 卸载组件仅取消本视图未执行任务并递减 activeOwners，绝不在 UI 线程 join 阻塞，也不在进程退出时死锁
struct PdfWorker : std::enable_shared_from_this<PdfWorker> {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<PdfWorkItem> jobs;
    std::atomic<int> activeOwners{ 0 };

    void start();
    void enqueue(PdfWorkItem item, bool highPriority) {
        {
            std::lock_guard<std::mutex> lk(mu);
            if (highPriority) {
                jobs.push_front(std::move(item));
            } else {
                // 限制同视图光栅积压上限，丢弃最旧的非高优任务
                if (jobs.size() >= 24) {
                    for (auto it = jobs.begin(); it != jobs.end(); ++it) {
                        if (it->kind == PdfJobKind::Raster) {
                            jobs.erase(it);
                            break;
                        }
                    }
                }
                jobs.push_back(std::move(item));
            }
        }
        cv.notify_one();
    }
    void cancelOwner(uint64_t ownerId) {
        std::lock_guard<std::mutex> lk(mu);
        jobs.erase(std::remove_if(jobs.begin(), jobs.end(),
                                  [ownerId](const PdfWorkItem& j) { return j.ownerId == ownerId; }),
                   jobs.end());
    }
};

std::mutex gPdfWorkerMu;
std::weak_ptr<PdfWorker> gSharedPdfWorker;
std::atomic<uint64_t> gNextPdfOwnerId{ 1 };

std::shared_ptr<PdfWorker> acquirePdfWorker() {
    std::lock_guard<std::mutex> lk(gPdfWorkerMu);
    if (auto existing = gSharedPdfWorker.lock()) {
        existing->activeOwners.fetch_add(1, std::memory_order_acq_rel);
        return existing;
    }
    auto worker = std::make_shared<PdfWorker>();
    worker->activeOwners.store(1, std::memory_order_release);
    gSharedPdfWorker = worker;
    worker->start();
    return worker;
}

struct PendingCopyRequest {
    uint64_t copyGen = 0;
    uint64_t docGen = 0;
    Rect selDoc{};
    float viewW = 1.f;
    float zoom = 1.f;
    int startIdx = 0;
    int endIdx = -1;
    std::vector<float> pageTops;
    std::vector<int> remainingPages;
};

struct PdfViewerState : std::enable_shared_from_this<PdfViewerState> {
    uint64_t ownerId = gNextPdfOwnerId.fetch_add(1, std::memory_order_relaxed);
    std::shared_ptr<pdf::PdfDocument> doc;
    float zoom = 1.f;
    bool fitWidthMode = false;
    float lastFitViewportW = 0.f;
    float scrollY = 0.f;
    float scrollX = 0.f;
    int currentPage = 0;
    int firstVisiblePage = 0;
    int lastVisiblePage = -1;
    int maxCachedPages = 6;
    uint64_t useClock = 1;
    Rect lastViewport{};
    std::function<void()> onFitZoomSynced;

    // 底部悬浮缩放栏显隐状态机（对齐原版 ZoomViewport：进入即显，离开延时 420ms 隐藏）
    bool pointerInRevealZone = false;
    bool controlsHovered = false;
    bool menuOpen = false;
    bool controlsVisible = false;
    uint64_t controlsHideToken = 0;

    void revealControls(const std::function<void()>& bump) {
        ++controlsHideToken;
        if (!controlsVisible) {
            controlsVisible = true;
            if (bump) bump();
        }
    }

    void scheduleControlsHide(double delaySec, const std::function<void()>& bump) {
        if (!controlsVisible || pointerInRevealZone || controlsHovered || menuOpen) return;
        const uint64_t tok = ++controlsHideToken;
        std::weak_ptr<PdfViewerState> weak = weak_from_this();
        postDelayed(delaySec, [weak, tok, bump] {
            if (auto s = weak.lock()) {
                if (s->controlsHideToken != tok) return;
                if (s->pointerInRevealZone || s->controlsHovered || s->menuOpen) return;
                if (s->controlsVisible) {
                    s->controlsVisible = false;
                    if (bump) bump();
                }
            }
        });
    }

    // O(1)/O(log N) 预计算页面纵向偏移表（size = pageCount + 1）与最大页宽
    std::vector<float> pageTops;
    float maxPageWidthPt = 0.f;
    float builtLayoutZoom = -1.f;

    // 文本拖选（矩形框选交叠 Span）
    bool selecting = false;
    Point selStartDoc{};
    Point selEndDoc{};
    bool hasSelection = false;
    detail::CodeScrollBarAxis vBar;
    detail::CodeScrollBarAxis hBar;

    void syncScrollBars(const Rect& box, float* outMaxX = nullptr, float* outMaxY = nullptr) {
        ensurePageMetrics();
        const float dipScale = kPtToDip * zoom;
        const float totalH = totalHeight();
        const float totalW = maxPageWidthPt * dipScale + kPagePad * 2.f;
        const float maxX = std::max(0.f, totalW - box.w);
        const float maxY = std::max(0.f, totalH - box.h);
        if (outMaxX) *outMaxX = maxX;
        if (outMaxY) *outMaxY = maxY;
        const bool willNeedH = (box.w > 24.f && totalW > box.w + 1.f);
        vBar.computeVertical(box, 4.f, willNeedH ? detail::kCodeScrollHot : 4.f, scrollY, totalH, box.h, 28.f);
        const float hRightInset = vBar.active() ? detail::kCodeScrollHot : 4.f;
        hBar.computeHorizontal(box, 4.f, hRightInset, vBar.active(), scrollX, totalW, box.w, 28.f);
    }

    // UI 线程持有的纹理缓存与独立文本缓存（缩放不丢弃文本 Span）
    std::unordered_map<int, CachedPage> cache;
    std::unordered_map<int, std::vector<pdf::TextSpan>> textCache;
    std::unordered_map<int, uint64_t> pendingGen;
    WindowPostToken postToken;

    std::mutex readyMu;
    std::vector<ReadyPageItem> readyPages;

    std::atomic<uint64_t> generation{ 1 };
    std::atomic<bool> disposed{ false };
    uint64_t copyRequestGen = 0;
    std::optional<PendingCopyRequest> pendingCopy;
    std::shared_ptr<PdfWorker> worker;

    void ensureWorker() {
        if (!worker && !disposed.load(std::memory_order_acquire)) {
            worker = acquirePdfWorker();
        }
    }

    void dispose() {
        if (disposed.exchange(true, std::memory_order_acq_rel)) return;
        generation.fetch_add(1, std::memory_order_relaxed);
        ++controlsHideToken;
        ++copyRequestGen;
        pendingCopy.reset();
        if (worker) {
            worker->cancelOwner(ownerId);
            if (worker->activeOwners.fetch_sub(1, std::memory_order_acq_rel) <= 1) {
                worker->cv.notify_all();
            }
            worker.reset();
        }
        {
            std::lock_guard<std::mutex> lk(readyMu);
            readyPages.clear();
        }
        if (ImageStore* store = imagesOrNull()) {
            for (auto& kv : cache) {
                if (kv.second.handle.valid()) store->release(kv.second.handle);
            }
        }
        cache.clear();
    }

    void ensurePageMetrics() {
        if (!doc) {
            pageTops.clear();
            maxPageWidthPt = 0.f;
            builtLayoutZoom = -1.f;
            return;
        }
        const int n = doc->pageCount();
        if (std::fabs(builtLayoutZoom - zoom) < 1e-5f &&
            pageTops.size() == static_cast<size_t>(n + 1)) {
            return;
        }
        pageTops.resize(static_cast<size_t>(n + 1));
        double y = static_cast<double>(kPagePad);
        float maxW = 0.f;
        const double dipScale = static_cast<double>(kPtToDip) * static_cast<double>(zoom);
        for (int i = 0; i < n; ++i) {
            pageTops[static_cast<size_t>(i)] = static_cast<float>(y);
            const auto pi = doc->pageInfo(i);
            maxW = std::max(maxW, pi.widthPt);
            y += static_cast<double>(pi.heightPt) * dipScale + static_cast<double>(kPageGap);
        }
        pageTops[static_cast<size_t>(n)] = static_cast<float>(y);
        maxPageWidthPt = maxW;
        builtLayoutZoom = zoom;
    }

    // 对齐原版 ZoomViewport.tsx fitWidthZoom：仅缩小超出视口宽度的文档，宽屏不盲目放大超过 100%
    float computeFitWidthZoom(float viewportW) const {
        if (!doc || doc->pageCount() <= 0 || viewportW <= kPagePad * 2.f + 16.f) return 1.f;
        const float intrinsicDip = std::max(72.f, doc->pageInfo(0).widthPt) * kPtToDip;
        const float availW = std::max(1.f, viewportW - kPagePad * 2.f);
        return std::clamp(availW / intrinsicDip, kMinZoom, 1.f);
    }

    void resetForDoc(const std::shared_ptr<pdf::PdfDocument>& newDoc, bool wantFitWidth, float initZoom) {
        doc = newDoc;
        scrollY = 0.f;
        scrollX = 0.f;
        currentPage = 0;
        firstVisiblePage = 0;
        lastVisiblePage = -1;
        hasSelection = false;
        selecting = false;
        vBar.resetGeometry();
        vBar.setHovered(false);
        vBar.setDragging(false);
        hBar.resetGeometry();
        hBar.setHovered(false);
        hBar.setDragging(false);
        pointerInRevealZone = false;
        controlsHovered = false;
        menuOpen = false;
        controlsVisible = false;
        ++controlsHideToken;
        fitWidthMode = wantFitWidth;
        lastFitViewportW = 0.f;
        zoom = wantFitWidth ? 1.f : std::clamp(initZoom, kMinZoom, kMaxZoom);
        textCache.clear();
        builtLayoutZoom = -1.f;
        invalidatePages(true);
        ensurePageMetrics();
    }

    // releaseTextures=false 用于缩放：取消旧倍率队列但保留旧纹理拉伸过渡，新倍率就绪后无白屏替换
    void invalidatePages(bool releaseTextures) {
        generation.fetch_add(1, std::memory_order_relaxed);
        if (releaseTextures) {
            ++copyRequestGen;
            pendingCopy.reset();
        }
        if (worker) worker->cancelOwner(ownerId);
        {
            std::lock_guard<std::mutex> lk(readyMu);
            readyPages.clear();
        }
        pendingGen.clear();
        builtLayoutZoom = -1.f;
        if (releaseTextures) {
            if (ImageStore* store = imagesOrNull()) {
                for (auto& kv : cache) {
                    if (kv.second.handle.valid()) store->release(kv.second.handle);
                }
            }
            cache.clear();
        }
    }

    void requestPageRaster(int pageIndex, float scale) {
        if (!doc || disposed.load(std::memory_order_acquire)) return;
        const uint64_t gen = generation.load(std::memory_order_relaxed);
        if (auto it = pendingGen.find(pageIndex); it != pendingGen.end() && it->second == gen) return;
        pendingGen[pageIndex] = gen;
        ensureWorker();
        if (!worker) return;
        PdfWorkItem job;
        job.kind = PdfJobKind::Raster;
        job.ownerId = ownerId;
        job.owner = weak_from_this();
        job.doc = doc;
        job.pageIndex = pageIndex;
        job.scale = scale;
        job.generation = gen;
        job.needText = (textCache.find(pageIndex) == textCache.end());
        job.postToken = postToken.valid() ? postToken : currentWindowPostToken();
        worker->enqueue(std::move(job), false);
    }

    void drainReadyPages(ImageStore* store) {
        if (!store) return;
        std::vector<ReadyPageItem> batch;
        {
            std::lock_guard<std::mutex> lk(readyMu);
            batch.swap(readyPages);
        }
        const uint64_t curGen = generation.load(std::memory_order_relaxed);
        for (auto& item : batch) {
            if (item.generation == curGen) {
                pendingGen.erase(item.pageIndex);
            }
            if (item.hasText && textCache.find(item.pageIndex) == textCache.end()) {
                textCache.emplace(item.pageIndex, std::move(item.spans));
            }
            if (item.generation != curGen) continue;
            auto& entry = cache[item.pageIndex];
            if (!item.raster.valid()) {
                if (entry.handle.valid()) store->release(entry.handle);
                entry.handle = {};
                entry.failed = true;
                entry.requestedScale = item.requestedScale;
                entry.lastUse = ++useClock;
                continue;
            }
            const auto& rp = item.raster;
            if (entry.handle.valid()) store->release(entry.handle);
            entry.handle = store->createRgba(rp.pixelWidth, rp.pixelHeight, rp.pixelWidth * 4, rp.rgba.data());
            entry.failed = !entry.handle.valid();
            entry.renderedScale = rp.scale;
            entry.requestedScale = item.requestedScale;
            entry.lastUse = ++useClock;
        }
        // 按 LRU 回收超出预算的离屏页（保护当前视口可见页不被抖动驱逐）
        const int visibleCount = (lastVisiblePage >= firstVisiblePage) ? (lastVisiblePage - firstVisiblePage + 1) : 0;
        const int budget = std::max({ 2, maxCachedPages, visibleCount + 1 });
        while (static_cast<int>(cache.size()) > budget) {
            int victim = -1;
            uint64_t oldest = ~0ull;
            for (const auto& kv : cache) {
                if (kv.first >= firstVisiblePage && kv.first <= lastVisiblePage) continue;
                if (kv.second.lastUse < oldest) {
                    oldest = kv.second.lastUse;
                    victim = kv.first;
                }
            }
            if (victim < 0) break;
            if (cache[victim].handle.valid()) store->release(cache[victim].handle);
            cache.erase(victim);
            pendingGen.erase(victim);
        }
    }

    float totalHeight() {
        ensurePageMetrics();
        if (pageTops.empty()) return 0.f;
        return pageTops.back() + kPagePad;
    }

    float pageTopY(int idx) {
        ensurePageMetrics();
        if (pageTops.empty()) return kPagePad;
        const int clamped = std::clamp(idx, 0, static_cast<int>(pageTops.size()) - 1);
        return pageTops[static_cast<size_t>(clamped)];
    }

    int pageAtDocY(float docY) {
        ensurePageMetrics();
        if (!doc || doc->pageCount() <= 0 || pageTops.size() < 2) return 0;
        const int n = doc->pageCount();
        auto it = std::upper_bound(pageTops.begin(), pageTops.begin() + n, docY);
        int idx = (it == pageTops.begin()) ? 0 : static_cast<int>(it - pageTops.begin()) - 1;
        return std::clamp(idx, 0, n - 1);
    }

    int computeVisibleCurrentPage(const Rect& viewport) {
        if (!doc || doc->pageCount() <= 0) return 0;
        const float probeY = scrollY + std::max(24.f, viewport.h * 0.2f);
        return pageAtDocY(probeY);
    }

    void clampScroll(const Rect& box) {
        const float maxY = std::max(0.f, totalHeight() - box.h);
        scrollY = std::clamp(scrollY, 0.f, maxY);
        const float maxW = maxPageWidthPt * kPtToDip * zoom;
        const float maxX = std::max(0.f, maxW + kPagePad * 2.f - box.w);
        scrollX = std::clamp(scrollX, 0.f, maxX);
    }

    bool applyZoom(float next, const Rect& viewport, bool keepFitWidth = false) {
        next = std::clamp(next, kMinZoom, kMaxZoom);
        const bool modeChanged = (!keepFitWidth && fitWidthMode);
        if (!keepFitWidth) fitWidthMode = false;
        if (std::fabs(next - zoom) < 0.005f) return modeChanged;
        const int anchorPage = pageAtDocY(scrollY);
        const float relPt = (scrollY - pageTopY(anchorPage)) / std::max(0.05f, zoom * kPtToDip);
        zoom = next;
        hasSelection = false;
        selecting = false;
        vBar.resetGeometry();
        vBar.setHovered(false);
        vBar.setDragging(false);
        hBar.resetGeometry();
        hBar.setHovered(false);
        hBar.setDragging(false);
        invalidatePages(false);
        ensurePageMetrics();
        scrollY = pageTopY(anchorPage) + relPt * (zoom * kPtToDip);
        clampScroll(viewport);
        return true;
    }

    const std::vector<pdf::TextSpan>* spansForPageUI(int pageIndex) {
        auto it = textCache.find(pageIndex);
        if (it != textCache.end()) return &it->second;
        // 内置矢量文档无磁盘/互斥开销，可直接取内存 Span；真实 PDF（PDFium/WinRT）由后台线程异步提取，绝不阻塞 UI 线程
        if (doc && doc->overlaysTextLines()) {
            auto [ins, _] = textCache.emplace(pageIndex, doc->extractText(pageIndex));
            return &ins->second;
        }
        return nullptr;
    }

    Rect selectionDocRect() const {
        const float x0 = std::min(selStartDoc.x, selEndDoc.x);
        const float y0 = std::min(selStartDoc.y, selEndDoc.y);
        const float x1 = std::max(selStartDoc.x, selEndDoc.x);
        const float y1 = std::max(selStartDoc.y, selEndDoc.y);
        return Rect{ x0, y0, x1 - x0, y1 - y0 };
    }

    std::wstring assembleSelectionFromCache(const Rect& sel, float viewW, float curZoom,
                                            int startIdx, int endIdx, const std::vector<float>& tops) const {
        if (!doc) return {};
        std::wstring out;
        const float dipScale = kPtToDip * curZoom;
        const int n = doc->pageCount();
        for (int i = startIdx; i <= endIdx && i < n && static_cast<size_t>(i) < tops.size(); ++i) {
            const auto pi = doc->pageInfo(i);
            const float pw = pi.widthPt * dipScale;
            const float ph = pi.heightPt * dipScale;
            const float px = std::max(kPagePad, (viewW - pw) * 0.5f);
            const float py = tops[static_cast<size_t>(i)];
            const Rect pageDocRect{ px, py, pw, ph };
            if (pageDocRect.intersect(sel).empty()) continue;
            const auto it = textCache.find(i);
            if (it == textCache.end()) continue;
            for (const auto& sp : it->second) {
                const Rect r{ px + sp.pageRect.x * dipScale, py + sp.pageRect.y * dipScale,
                              sp.pageRect.w * dipScale, sp.pageRect.h * dipScale };
                if (!r.intersect(sel).empty() && !sp.text.empty()) {
                    if (!out.empty()) out.push_back(L'\n');
                    out += sp.text;
                }
            }
        }
        return out;
    }

    // 复制选区：已缓存页或内置矢量文档立即写入剪贴板；缺失的 PDFium 页高优先级异步提取，绝不阻塞 UI 线程
    void requestCopySelectedText() {
        if (!doc || !hasSelection || disposed.load(std::memory_order_acquire)) return;
        const Rect sel = selectionDocRect();
        if (sel.w < 2.f && sel.h < 2.f) return;
        ensurePageMetrics();
        const float viewW = std::max(1.f, lastViewport.w);
        const float dipScale = kPtToDip * zoom;
        const int n = doc->pageCount();
        const int startIdx = pageAtDocY(std::max(0.f, sel.y));
        const int endIdx = pageAtDocY(std::max(0.f, sel.bottom()));

        std::vector<int> missing;
        for (int i = startIdx; i <= endIdx && i < n; ++i) {
            const auto pi = doc->pageInfo(i);
            const float pw = pi.widthPt * dipScale;
            const float ph = pi.heightPt * dipScale;
            const float px = std::max(kPagePad, (viewW - pw) * 0.5f);
            const float py = pageTops[static_cast<size_t>(i)];
            const Rect pageDocRect{ px, py, pw, ph };
            if (pageDocRect.intersect(sel).empty()) continue;
            if (textCache.find(i) == textCache.end()) {
                if (doc->overlaysTextLines()) {
                    textCache.emplace(i, doc->extractText(i));
                } else if (doc->usesPdfium()) {
                    missing.push_back(i);
                }
            }
        }

        if (missing.empty()) {
            const std::wstring txt = assembleSelectionFromCache(sel, viewW, zoom, startIdx, endIdx, pageTops);
            if (!txt.empty()) {
                if (Platform* p = platformOrNull()) p->setClipboardText(txt);
            }
            return;
        }

        // 存在未缓存的 PDFium 页：高优先级异步提取，完成后在 UI 线程交付剪贴板
        const uint64_t cGen = ++copyRequestGen;
        const uint64_t dGen = generation.load(std::memory_order_relaxed);
        PendingCopyRequest req;
        req.copyGen = cGen;
        req.docGen = dGen;
        req.selDoc = sel;
        req.viewW = viewW;
        req.zoom = zoom;
        req.startIdx = startIdx;
        req.endIdx = endIdx;
        req.pageTops = pageTops;
        req.remainingPages = missing;
        pendingCopy = std::move(req);

        ensureWorker();
        if (!worker) return;
        const WindowPostToken token = postToken.valid() ? postToken : currentWindowPostToken();
        // 逆序 push_front 保持页码升序优先执行
        for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
            PdfWorkItem job;
            job.kind = PdfJobKind::ExtractText;
            job.ownerId = ownerId;
            job.owner = weak_from_this();
            job.doc = doc;
            job.pageIndex = *it;
            job.generation = dGen;
            job.copyGen = cGen;
            job.postToken = token;
            worker->enqueue(std::move(job), true);
        }
    }

    void onAsyncTextExtracted(uint64_t docGen, int pageIndex, std::vector<pdf::TextSpan> spans, uint64_t cGen) {
        if (disposed.load(std::memory_order_acquire)) return;
        if (docGen != generation.load(std::memory_order_relaxed)) return;
        textCache[pageIndex] = std::move(spans);
        if (pendingCopy && pendingCopy->copyGen == cGen && pendingCopy->docGen == docGen) {
            auto& rem = pendingCopy->remainingPages;
            rem.erase(std::remove(rem.begin(), rem.end(), pageIndex), rem.end());
            if (rem.empty()) {
                const PendingCopyRequest done = std::move(*pendingCopy);
                pendingCopy.reset();
                const std::wstring txt =
                    assembleSelectionFromCache(done.selDoc, done.viewW, done.zoom, done.startIdx, done.endIdx, done.pageTops);
                if (!txt.empty()) {
                    if (Platform* p = platformOrNull()) p->setClipboardText(txt);
                }
            }
        }
        requestRedraw();
    }

    ~PdfViewerState() {
        dispose();
    }
};

void PdfWorker::start() {
    auto self = shared_from_this();
    std::thread([self = std::move(self)] {
        for (;;) {
            PdfWorkItem job;
            {
                std::unique_lock<std::mutex> lk(self->mu);
                self->cv.wait(lk, [&] {
                    return !self->jobs.empty() || self->activeOwners.load(std::memory_order_acquire) <= 0;
                });
                if (self->jobs.empty()) {
                    if (self->activeOwners.load(std::memory_order_acquire) <= 0) return;
                    continue;
                }
                job = std::move(self->jobs.front());
                self->jobs.pop_front();
            }
            if (!job.doc) continue;
            auto ownerCheck = job.owner.lock();
            if (!ownerCheck || ownerCheck->disposed.load(std::memory_order_acquire) ||
                job.generation != ownerCheck->generation.load(std::memory_order_relaxed)) {
                continue;
            }
            // 执行耗时 PDFium 工作前释放强引用，避免延长已卸载 PdfViewerState 的生命周期
            ownerCheck.reset();

            if (job.kind == PdfJobKind::ExtractText) {
                auto spans = job.doc->extractText(job.pageIndex);
                if (job.postToken.valid()) {
                    auto weakOwner = job.owner;
                    const uint64_t gen = job.generation;
                    const uint64_t copyGen = job.copyGen;
                    const int pageIndex = job.pageIndex;
                    auto sharedSpans = std::make_shared<std::vector<pdf::TextSpan>>(std::move(spans));
                    postToWindow(job.postToken,
                                 [weakOwner, gen, pageIndex, copyGen, sharedSpans] {
                                     if (auto st = weakOwner.lock()) {
                                         st->onAsyncTextExtracted(gen, pageIndex, std::move(*sharedSpans), copyGen);
                                     }
                                 },
                                 PostScope::RedrawOnly);
                }
                continue;
            }

            ReadyPageItem ready;
            ready.generation = job.generation;
            ready.pageIndex = job.pageIndex;
            ready.requestedScale = job.scale;
            ready.raster = job.doc->renderPage(job.pageIndex, job.scale);
            auto stAfter = job.owner.lock();
            if (!stAfter || stAfter->disposed.load(std::memory_order_acquire) ||
                job.generation != stAfter->generation.load(std::memory_order_relaxed)) {
                continue;
            }
            if (job.needText && ready.raster.valid()) {
                stAfter.reset();
                ready.spans = job.doc->extractText(job.pageIndex);
                ready.hasText = true;
                stAfter = job.owner.lock();
                if (!stAfter || stAfter->disposed.load(std::memory_order_acquire) ||
                    job.generation != stAfter->generation.load(std::memory_order_relaxed)) {
                    continue;
                }
            }
            {
                std::lock_guard<std::mutex> lk(stAfter->readyMu);
                stAfter->readyPages.push_back(std::move(ready));
            }
            stAfter.reset();
            if (job.postToken.valid()) {
                postToWindow(job.postToken, [] { requestRedraw(); }, PostScope::RedrawOnly);
            }
        }
    }).detach();
}

struct PdfCanvasVisual : VisualBase {
    std::shared_ptr<PdfViewerState> st;
};

void drawPdfCanvas(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PdfCanvasVisual*>(raw);
    const Rect box = v.bounds;
    if (box.empty() || !v.st) return;
    auto& st = *v.st;
    st.lastViewport = box;

    const bool dark = Theme::current().dark();
    // 对齐文档预览标准底色（--dsw-alias-bg-document-preview: #EBEEF2 / #151517）
    c.fillRect(box, dark ? Color(0xFF151517u) : Color(0xFFEBEEF2u));
    if (!st.doc || st.doc->pageCount() == 0) {
        FontSpec f = Tok::font(Tk::kFontBase);
        paintText(c, L"No PDF document loaded", f, box, Tok::color(Tk::kColorTextSecondary), Align::Center, false, true);
        return;
    }

    // fit-width 模式下随视口宽度实时自适应（保持左右各 12px 留白，且宽屏不超过 100%）
    if (st.fitWidthMode && box.w > 60.f && std::fabs(box.w - st.lastFitViewportW) > 1.f) {
        st.lastFitViewportW = box.w;
        const float fitZ = st.computeFitWidthZoom(box.w);
        if (st.applyZoom(fitZ, box, true) && st.postToken.valid() && st.onFitZoomSynced) {
            auto cb = st.onFitZoomSynced;
            postToWindow(st.postToken, [cb] { cb(); }, PostScope::Recompose);
        }
    }

    ImageStore* store = imagesOrNull();
    st.ensurePageMetrics();
    st.clampScroll(box);

    const float dpi = std::max(1.f, c.dpiScale());
    const float dipScale = kPtToDip * st.zoom;
    const float rasterScale = dipScale * dpi;
    const int n = st.doc->pageCount();
    const Rect selDoc = st.hasSelection ? st.selectionDocRect() : Rect{};
    const Color selHighlight(0x593B82F6u);

    const int startPage = st.pageAtDocY(std::max(0.f, st.scrollY - 120.f));
    st.firstVisiblePage = startPage;
    st.lastVisiblePage = startPage - 1;
    st.drainReadyPages(store);

    c.pushClip(box);
    for (int i = startPage; i < n; ++i) {
        const float y = st.pageTops[static_cast<size_t>(i)];
        const auto pi = st.doc->pageInfo(i);
        const float pw = pi.widthPt * dipScale;
        const float ph = pi.heightPt * dipScale;
        const float pxDoc = std::max(kPagePad, (box.w - pw) * 0.5f);
        const Rect pageWin{ box.x + pxDoc - st.scrollX, box.y + y - st.scrollY, pw, ph };
        if (pageWin.y > box.bottom() + 120.f) break;
        if (pageWin.bottom() >= box.y - 120.f) {
            st.lastVisiblePage = i;
            // 柔和纸张投影与极淡发丝描边（对齐 --dsw-elevation-prominent）
            c.drawShadow(pageWin, 0.f, 16.f, 0.f, 3.f, dark ? Color(0x40000000u) : Color(0x14000000u));
            c.fillRect(pageWin, Color(0xFFFFFFFFu));

            auto it = st.cache.find(i);
            const bool scaleMismatch =
                (it == st.cache.end() || std::fabs(it->second.requestedScale - rasterScale) > 0.08f);
            const bool needsRaster = scaleMismatch || (!it->second.handle.valid() && !it->second.failed);
            if (it != st.cache.end() && it->second.handle.valid() && store) {
                it->second.lastUse = ++st.useClock;
                const ImageRef img = store->acquireHandle(it->second.handle);
                if (img.valid()) c.drawImage(img, pageWin, Rect{}, 1.f);
            }
            if (needsRaster) {
                st.requestPageRaster(i, rasterScale);
            }

            // 异步文本盒：内置矢量页直接清晰叠加矢量文字；PDFium 页由后台线程提取后画选区高亮
            if (const auto* spans = st.spansForPageUI(i)) {
                const bool drawOverlayText = st.doc->overlaysTextLines();
                for (const auto& sp : *spans) {
                    const Rect spDoc{ pxDoc + sp.pageRect.x * dipScale, y + sp.pageRect.y * dipScale,
                                      sp.pageRect.w * dipScale, sp.pageRect.h * dipScale };
                    const Rect spWin{ box.x + spDoc.x - st.scrollX, box.y + spDoc.y - st.scrollY, spDoc.w, spDoc.h };
                    if (st.hasSelection && !spDoc.intersect(selDoc).empty()) {
                        c.fillRoundRect(spWin, 2.f, selHighlight);
                    }
                    if (drawOverlayText && !sp.text.empty()) {
                        FontSpec tf = Tok::font(Tk::kFontBase);
                        tf.size = std::max(7.f, sp.fontSizePt * dipScale);
                        tf.weight = sp.bold ? 600 : 400;
                        paintText(c, sp.text, tf, spWin, Color(sp.colorArgb), Align::Start, false, true);
                    }
                }
            }

            c.strokeRoundRect(pageWin, 0.f, dark ? Color(0x1EFFFFFFu) : Color(0x14000000u), 0.5f);
        }
    }
    st.currentPage = st.computeVisibleCurrentPage(box);

    // 框选虚线指示框
    if (st.selecting && (selDoc.w > 2.f || selDoc.h > 2.f)) {
        const Rect selWin{ box.x + selDoc.x - st.scrollX, box.y + selDoc.y - st.scrollY, selDoc.w, selDoc.h };
        c.fillRect(selWin, Tok::color(Tk::kColorPrimary).withAlpha(0.10f));
        c.strokeRoundRectDashed(selWin, Corners(2.f), Tok::color(Tk::kColorPrimary), 1.f, 4.f, 3.f);
    }

    // 交互式叠加滚动条（与 Word / Excel / PPT / CodeEditor 统一 4px 透明细条 -> 8px 悬停加粗）
    const double animNow = animationNowMs();
    const bool vAnim = st.vBar.advance(animNow);
    const bool hAnim = st.hBar.advance(animNow);
    const Color barBase = dark ? Color(0xFFE2E8F0u) : Color(0xFF334155u);
    st.syncScrollBars(box);
    st.vBar.paint(c, barBase, true, vAnim);
    st.hBar.paint(c, barBase, false, hAnim);
    c.popClip();
}

}  // namespace

void PdfViewer(const PdfViewerProps& props, Modifier m) {
    auto st = UseMemo<std::shared_ptr<PdfViewerState>>(1, [&] {
        auto s = std::make_shared<PdfViewerState>();
        s->fitWidthMode = props.fitWidth;
        s->zoom = props.fitWidth ? 1.f : std::clamp(props.initialZoom, kMinZoom, kMaxZoom);
        return s;
    });
    UseEffectCleanup(0, [weak = std::weak_ptr<PdfViewerState>(st)] {
        return [weak] {
            if (auto s = weak.lock()) s->dispose();
        };
    });
    auto uiRev = UseState<uint64_t>(0);
    (void)uiRev.get();

    auto bumpUi = [uiRev] {
        if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
    };
    st->onFitZoomSynced = bumpUi;
    st->maxCachedPages = props.maxCachedPages;
    if (!st->postToken.valid()) st->postToken = currentWindowPostToken();
    if (st->doc != props.document) {
        st->resetForDoc(props.document, props.fitWidth, props.initialZoom);
    }

    const int totalPages = st->doc ? st->doc->pageCount() : 0;
    const int zoomPct = static_cast<int>(std::round(st->zoom * 100.f));
    const bool dark = Theme::current().dark();

    auto applyFixedZoom = [st, bumpUi, onZoom = props.onZoomChange](float next) {
        if (!st->applyZoom(next, st->lastViewport, false)) return;
        bumpUi();
        if (onZoom) onZoom(st->zoom);
    };
    auto applyFitWidth = [st, bumpUi, onZoom = props.onZoomChange]() {
        st->fitWidthMode = true;
        st->lastFitViewportW = st->lastViewport.w;
        const float target = st->computeFitWidthZoom(st->lastViewport.w);
        st->applyZoom(target, st->lastViewport, true);
        bumpUi();
        if (onZoom) onZoom(st->zoom);
    };

    Modifier rootMod = std::move(m);
    rootMod.clipContent();

    Column(std::move(rootMod), [&] {
        if (props.showToolbar) {
            Row(Mod().fixedHeight(38.f).padding(Edges{ 10.f, 0.f, 10.f, 0.f })
                     .background(dark ? Color(0xFF151822u) : Color(0xFFF6F8FCu))
                     .alignItems(Align::Center).gapSize(6.f),
                [&] {
                    FontSpec titleF = Tok::font(Tk::kFontBase);
                    titleF.size = Tok::number(Tk::kFontSizeXs);
                    titleF.weight = 600;
                    Text(TextProps{ .content = st->doc ? st->doc->title() : L"PDF",
                                    .color = Tk::kColorTextPrimary,
                                    .ellipsis = true,
                                    .wrap = false,
                                    .fontSpec = &titleF },
                         Mod().growWeight(1.f));

                    auto jumpPage = [st, bumpUi, onPage = props.onPageChange](int target) {
                        if (!st->doc || st->doc->pageCount() <= 0) return;
                        target = std::clamp(target, 0, st->doc->pageCount() - 1);
                        st->currentPage = target;
                        st->scrollY = std::max(0.f, st->pageTopY(target) - kPagePad * 0.5f);
                        bumpUi();
                        if (onPage) onPage(target + 1, st->doc->pageCount());
                    };

                    // 语言无关翻页与缩放控件
                    Button(ButtonProps{
                        .label = L"‹",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .disabled = (totalPages <= 1 || st->currentPage <= 0),
                        .onClick = [st, jumpPage] { jumpPage(st->currentPage - 1); },
                    });
                    FontSpec mono = Tok::font(Tk::kFontMono);
                    mono.size = Tok::number(Tk::kFontSizeXs);
                    Text(TextProps{ .content = totalPages > 0
                                                   ? (std::to_wstring(st->currentPage + 1) + L" / " +
                                                      std::to_wstring(totalPages))
                                                   : L"0 / 0",
                                    .color = Tk::kColorTextSecondary,
                                    .wrap = false,
                                    .fontSpec = &mono });
                    Button(ButtonProps{
                        .label = L"›",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .disabled = (totalPages <= 1 || st->currentPage + 1 >= totalPages),
                        .onClick = [st, jumpPage] { jumpPage(st->currentPage + 1); },
                    });

                    Button(ButtonProps{
                        .label = L"−",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .onClick = [st, applyFixedZoom] { applyFixedZoom(detail::steppedPdfZoom(st->zoom, -1)); },
                    });
                    Text(TextProps{ .content = std::to_wstring(zoomPct) + L"%",
                                    .color = Tk::kColorTextPrimary,
                                    .wrap = false,
                                    .fontSpec = &mono });
                    Button(ButtonProps{
                        .label = L"+",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .onClick = [st, applyFixedZoom] { applyFixedZoom(detail::steppedPdfZoom(st->zoom, +1)); },
                    });
                    Button(ButtonProps{
                        .label = L"Fit",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .onClick = applyFitWidth,
                    });
                });
            Box(Mod().fillMaxWidth().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLight)));
        }

        const bool wantControls = props.floatingZoomControls && st->doc && totalPages > 0 && st->controlsVisible;
        PresenceSpec pSpec;
        pSpec.enterMs = 150;
        pSpec.exitMs = 160;
        pSpec.enterCurve = Easing::EaseOut;
        pSpec.exitCurve = Easing::EaseIn;
        pSpec.closeDelaySec = 0.0;
        pSpec.animateOnMount = false;
        const PresenceState pillPresence = UsePresence(wantControls, pSpec);

        Stack(Mod().growWeight(1.f).fillMaxSize().clipContent(), [&] {
            Column(Mod().fillMaxSize(), [&] {
                auto vis = std::make_shared<PdfCanvasVisual>();
                vis->st = st;

                EmitSpec spec;
                spec.kind = ComponentKind::PdfViewer;
                spec.visual = vis;
                spec.draw = drawPdfCanvas;
                spec.focusable = true;
                spec.customFocusRing = true;  // PDF 视口画布不绘外沿根焦环
                spec.captureKeys = true;
                spec.onEvent = [st, bumpUi, floating = props.floatingZoomControls, onZoom = props.onZoomChange,
                                onPage = props.onPageChange](Event& e) -> bool {
                    if (!st->doc) return false;
                    const Point pos = e.layoutPos();
                    auto syncVisiblePage = [&](const Rect& vp) {
                        const int nextPage = st->computeVisibleCurrentPage(vp);
                        if (nextPage != st->currentPage) {
                            st->currentPage = nextPage;
                            bumpUi();
                            if (onPage) onPage(nextPage + 1, st->doc->pageCount());
                        }
                    };
                    if (e.type == EventType::PointerMove) {
                        if (st->vBar.dragging) {
                            float maxX = 0.f, maxY = 0.f;
                            st->syncScrollBars(e.bounds, &maxX, &maxY);
                            if (Window* w = currentWindow()) w->setCursor(CursorShape::Arrow);
                            const float vTrack = std::max(1.f, e.bounds.h - 4.f - (st->hBar.active() ? detail::kCodeScrollHot : 4.f));
                            if (st->vBar.updateDrag(pos, true, vTrack, st->scrollY, maxY)) {
                                st->clampScroll(e.bounds);
                                syncVisiblePage(e.bounds);
                                requestRedraw();
                            }
                            e.stop();
                            return true;
                        }
                        if (st->hBar.dragging) {
                            float maxX = 0.f, maxY = 0.f;
                            st->syncScrollBars(e.bounds, &maxX, &maxY);
                            if (Window* w = currentWindow()) w->setCursor(CursorShape::Arrow);
                            const float hTrack = std::max(1.f, e.bounds.w - 4.f - (st->vBar.active() ? detail::kCodeScrollHot : 4.f));
                            if (st->hBar.updateDrag(pos, false, hTrack, st->scrollX, maxX)) {
                                st->clampScroll(e.bounds);
                                requestRedraw();
                            }
                            e.stop();
                            return true;
                        }
                        if (floating && !st->selecting) {
                            const bool inZone = (e.pos.y >= e.bounds.h - kRevealZoneHeight);
                            if (inZone) {
                                st->pointerInRevealZone = true;
                                st->revealControls(bumpUi);
                            } else if (st->pointerInRevealZone) {
                                st->pointerInRevealZone = false;
                                st->scheduleControlsHide(kControlsHideDelaySec, bumpUi);
                            }
                        }
                        if (st->selecting) {
                            st->selEndDoc = { e.pos.x + st->scrollX, e.pos.y + st->scrollY };
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                        st->syncScrollBars(e.bounds);
                        const bool overV = st->vBar.active() && st->vBar.trackRect.contains(pos);
                        const bool overH = !overV && st->hBar.active() && st->hBar.trackRect.contains(pos);
                        if (st->vBar.setHovered(overV) | st->hBar.setHovered(overH)) requestRedraw();
                        if (Window* w = currentWindow()) {
                            w->setCursor((overV || overH) ? CursorShape::Arrow : CursorShape::IBeam);
                        }
                        return false;
                    }
                    if (e.type == EventType::PointerLeave) {
                        if (!st->vBar.dragging && !st->hBar.dragging) {
                            if (st->vBar.setHovered(false) | st->hBar.setHovered(false)) requestRedraw();
                        }
                        if (floating && st->pointerInRevealZone) {
                            st->pointerInRevealZone = false;
                            st->scheduleControlsHide(kControlsHideDelaySec, bumpUi);
                        }
                        return false;
                    }
                    if (e.type == EventType::Wheel) {
                        if (e.ctrl) {
                            const float next =
                                std::clamp(st->zoom * (e.wheel > 0.f ? 1.15f : (1.f / 1.15f)), kMinZoom, kMaxZoom);
                            if (st->applyZoom(next, e.bounds, false)) {
                                st->currentPage = st->computeVisibleCurrentPage(e.bounds);
                                bumpUi();
                                if (onZoom) onZoom(st->zoom);
                            }
                            if (floating) {
                                st->revealControls(bumpUi);
                                st->scheduleControlsHide(kWheelPulseHideDelaySec, bumpUi);
                            }
                            e.stop();
                            return true;
                        }
                        const float prevY = st->scrollY;
                        const float prevX = st->scrollX;
                        if (e.shift && std::fabs(e.wheel) > 0.001f) {
                            st->scrollX -= e.wheel * 72.f;
                        } else {
                            st->scrollY -= e.wheel * 72.f;
                            st->scrollX += e.wheelX * 72.f;
                        }
                        st->clampScroll(e.bounds);
                        if (std::fabs(st->scrollY - prevY) < 0.01f && std::fabs(st->scrollX - prevX) < 0.01f) {
                            return false;
                        }
                        syncVisiblePage(e.bounds);
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    if (e.type == EventType::PointerDown && e.button == 0) {
                        float maxX = 0.f, maxY = 0.f;
                        st->syncScrollBars(e.bounds, &maxX, &maxY);
                        if (st->vBar.beginPress(pos, true, e.bounds, st->scrollY, maxY, true, e.bounds.h * 0.85f)) {
                            st->clampScroll(e.bounds);
                            syncVisiblePage(e.bounds);
                            if (Window* w = currentWindow()) w->setCursor(CursorShape::Arrow);
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                        if (st->hBar.beginPress(pos, false, e.bounds, st->scrollX, maxX, true, e.bounds.w * 0.85f)) {
                            st->clampScroll(e.bounds);
                            if (Window* w = currentWindow()) w->setCursor(CursorShape::Arrow);
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                        st->selecting = true;
                        st->hasSelection = true;
                        st->selStartDoc = { e.pos.x + st->scrollX, e.pos.y + st->scrollY };
                        st->selEndDoc = st->selStartDoc;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    if (e.type == EventType::PointerUp && e.button == 0) {
                        const bool canceled = (e.windowPos.x < -1e5f || e.windowPos.y < -1e5f);
                        if (st->vBar.dragging || st->hBar.dragging) {
                            st->vBar.setDragging(false);
                            st->hBar.setDragging(false);
                            const bool overV = !canceled && st->vBar.active() && st->vBar.trackRect.contains(pos);
                            const bool overH = !canceled && !overV && st->hBar.active() && st->hBar.trackRect.contains(pos);
                            st->vBar.setHovered(overV);
                            st->hBar.setHovered(overH);
                            if (Window* w = currentWindow()) {
                                w->setCursor((overV || overH) ? CursorShape::Arrow : CursorShape::IBeam);
                            }
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                        if (st->selecting) {
                            st->selecting = false;
                            if (canceled || std::hypot(st->selEndDoc.x - st->selStartDoc.x,
                                                       st->selEndDoc.y - st->selStartDoc.y) < 3.f) {
                                st->hasSelection = false;
                            }
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                    }
                    if (e.type == EventType::KeyDown) {
                        if (e.ctrl && (e.vk == 'C' || e.vk == 'c')) {
                            st->requestCopySelectedText();
                            e.stop();
                            return true;
                        }
                        if (e.vk == Key::kPageDown || e.vk == Key::kDown) {
                            st->scrollY += (e.vk == Key::kPageDown ? 420.f : 64.f);
                            st->clampScroll(st->lastViewport);
                            syncVisiblePage(st->lastViewport);
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                        if (e.vk == Key::kPageUp || e.vk == Key::kUp) {
                            st->scrollY -= (e.vk == Key::kPageUp ? 420.f : 64.f);
                            st->clampScroll(st->lastViewport);
                            syncVisiblePage(st->lastViewport);
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                    }
                    return false;
                };
                Emit(spec, Mod().growWeight(1.f).fillMaxWidth().clipContent().cursorShape(CursorShape::IBeam));
            });

            if (props.floatingZoomControls && pillPresence.mounted) {
                detail::PdfZoomPillProps zp;
                zp.zoom = st->zoom;
                zp.fitWidthMode = st->fitWidthMode;
                zp.englishLabels = props.englishLabels;
                zp.dark = dark;
                zp.menuOpen = &st->menuOpen;
                zp.presence = pillPresence;
                zp.onHoverChange = [st, bumpUi](bool hovered) {
                    if (st->controlsHovered == hovered) return;
                    st->controlsHovered = hovered;
                    if (hovered) st->revealControls(bumpUi);
                    else st->scheduleControlsHide(kControlsHideDelaySec, bumpUi);
                };
                zp.onMenuOpenChange = [st, bumpUi](bool open) {
                    if (st->menuOpen != open) {
                        st->menuOpen = open;
                        if (open) st->revealControls(bumpUi);
                        else st->scheduleControlsHide(kControlsHideDelaySec, bumpUi);
                        bumpUi();
                    }
                };
                zp.onFitWidth = applyFitWidth;
                zp.onFixedZoom = applyFixedZoom;
                detail::emitPdfFloatingZoomPill(zp);
            }
        });
    });
}

}  // namespace el::ui
