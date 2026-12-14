// Renderer 的 Cairo 实现：进程级设备（RendererCairo）与每窗口双缓冲绘制目标（SurfaceCairo）。
#include "el/backends.h"
#include "el/core/log.h"
#include "el/gfx/canvas.h"
#include "el/gfx/image.h"
#include "el/gfx/renderer.h"
#include "el/gfx/text_shaper.h"
#include "linux_present.h"

#include <cairo/cairo.h>

#include <algorithm>
#include <vector>

namespace el::detail {

Canvas* createCanvasCairo(float dpi, bool grayscaleText);
void beginCanvasCairoFrame(Canvas* canvas, cairo_surface_t* surface, float dpi, Color clearColor);
void endCanvasCairoFrame(Canvas* canvas);
void setCanvasCairoGrayscale(Canvas* canvas, bool grayscale);

ImageStore* createImageStoreCairo();
TextShaper* createTextShaperPango(float dpi);
void setShaperPangoDpi(TextShaper* shaper, float dpi);
void setShaperPangoGrayscale(TextShaper* shaper, bool grayscale);

namespace {

class SurfaceCairo;

class RendererCairo final : public Renderer {
public:
    const char* backendName() const override { return "cairo"; }
    Surface* createSurface(const PresentDesc& desc) override;
    void setGrayscaleText(bool grayscale) override;
    void clearTextCache() override;
    bool deviceLost() const override { return false; }

    void attach(SurfaceCairo* s) { surfaces_.push_back(s); }
    void detach(SurfaceCairo* s);

private:
    std::vector<SurfaceCairo*> surfaces_;
};

class SurfaceCairo final : public Surface {
public:
    explicit SurfaceCairo(RendererCairo& renderer)
        : renderer_(renderer),
          canvas_(createCanvasCairo(96.f, false)),
          shaper_(createTextShaperPango(96.f)),
          images_(createImageStoreCairo()) {
        renderer_.attach(this);
    }

    ~SurfaceCairo() override {
        renderer_.detach(this);
        releaseSurfaces();
        delete canvas_;
        delete shaper_;
        delete images_;
    }

    bool resize(const PresentDesc& desc) override {
        if (!desc.nativeWindow) return false;
        const int w = std::max(1, desc.widthPx);
        const int h = std::max(1, desc.heightPx);
        const float newDpi = desc.dpi > 0.f ? desc.dpi : 96.f;
        target_ = static_cast<LinuxPresentTarget*>(desc.nativeWindow);

        if (newDpi != dpi_) {
            dpi_ = newDpi;
            setShaperPangoDpi(shaper_, dpi_);
        }
        if (w != widthPx_ || h != heightPx_) {
            releaseSurfaces();
            widthPx_ = 0;
            heightPx_ = 0;
            if (!target_->resizeBuffers(w, h)) {
                logMessage(LogLevel::Error, "gfx  ", "cairo resizeBuffers failed | w=%d h=%d", w, h);
                return false;
            }
            widthPx_ = w;
            heightPx_ = h;
        }
        return true;
    }

    Canvas& beginFrame(Color clearColor) override {
        images_->beginFrame();
        curBuf_ = LinuxPixelBuffer{};
        if (target_ && target_->acquireBackBuffer(&curBuf_) && curBuf_.data) {
            const int slot = (curBuf_.bufferIndex == 1) ? 1 : 0;
            if (!surfaces_[slot] || boundData_[slot] != curBuf_.data || boundW_[slot] != curBuf_.widthPx ||
                boundH_[slot] != curBuf_.heightPx || boundStride_[slot] != curBuf_.stride) {
                if (surfaces_[slot]) cairo_surface_destroy(surfaces_[slot]);
                surfaces_[slot] = cairo_image_surface_create_for_data(
                    curBuf_.data, CAIRO_FORMAT_ARGB32, curBuf_.widthPx, curBuf_.heightPx, curBuf_.stride);
                boundData_[slot] = curBuf_.data;
                boundW_[slot] = curBuf_.widthPx;
                boundH_[slot] = curBuf_.heightPx;
                boundStride_[slot] = curBuf_.stride;
            }
            activeSurface_ = surfaces_[slot];
        } else {
            if (!fallbackSurface_) {
                fallbackSurface_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, std::max(1, widthPx_),
                                                              std::max(1, heightPx_));
            }
            activeSurface_ = fallbackSurface_;
        }
        beginCanvasCairoFrame(canvas_, activeSurface_, dpi_, clearColor);
        return *canvas_;
    }

    bool endFrame(bool vsync) override {
        endCanvasCairoFrame(canvas_);
        images_->endFrame();
        if (activeSurface_) cairo_surface_flush(activeSurface_);
        activeSurface_ = nullptr;
        if (target_ && curBuf_.data) {
            return target_->present(curBuf_, vsync);
        }
        return true;
    }

    TextShaper& shaper() override { return *shaper_; }
    ImageStore& images() override { return *images_; }
    float dpi() const override { return dpi_; }

    void setGrayscaleText(bool grayscale) override {
        grayscale_ = grayscale;
        setCanvasCairoGrayscale(canvas_, grayscale);
        setShaperPangoGrayscale(shaper_, grayscale);
    }

private:
    void releaseSurfaces() {
        for (int i = 0; i < 2; ++i) {
            if (surfaces_[i]) {
                cairo_surface_destroy(surfaces_[i]);
                surfaces_[i] = nullptr;
            }
            boundData_[i] = nullptr;
            boundW_[i] = 0;
            boundH_[i] = 0;
            boundStride_[i] = 0;
        }
        if (fallbackSurface_) {
            cairo_surface_destroy(fallbackSurface_);
            fallbackSurface_ = nullptr;
        }
        activeSurface_ = nullptr;
    }

    RendererCairo& renderer_;
    LinuxPresentTarget* target_ = nullptr;
    Canvas* canvas_ = nullptr;
    TextShaper* shaper_ = nullptr;
    ImageStore* images_ = nullptr;
    cairo_surface_t* surfaces_[2]{ nullptr, nullptr };
    uint8_t* boundData_[2]{ nullptr, nullptr };
    int boundW_[2]{ 0, 0 };
    int boundH_[2]{ 0, 0 };
    int boundStride_[2]{ 0, 0 };
    cairo_surface_t* fallbackSurface_ = nullptr;
    cairo_surface_t* activeSurface_ = nullptr;
    LinuxPixelBuffer curBuf_{};
    int widthPx_ = 0;
    int heightPx_ = 0;
    float dpi_ = 96.f;
    bool grayscale_ = false;
};

Surface* RendererCairo::createSurface(const PresentDesc& desc) {
    auto* surface = new SurfaceCairo(*this);
    if (!surface->resize(desc)) {
        delete surface;
        return nullptr;
    }
    return surface;
}

void RendererCairo::detach(SurfaceCairo* s) {
    surfaces_.erase(std::remove(surfaces_.begin(), surfaces_.end(), s), surfaces_.end());
}

void RendererCairo::setGrayscaleText(bool grayscale) {
    for (SurfaceCairo* s : surfaces_) s->setGrayscaleText(grayscale);
}

void RendererCairo::clearTextCache() {
    for (SurfaceCairo* s : surfaces_) s->shaper().clearCache();
}

}  // namespace
}  // namespace el::detail

el::Renderer* el::createCairoRenderer() { return new el::detail::RendererCairo(); }

el::Renderer* el::createDefaultRenderer() { return createCairoRenderer(); }
