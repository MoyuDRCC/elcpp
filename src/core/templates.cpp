// 模板注册表与全局宿主槽位注册（14 §2 / 05 §6 / 06 §10）。
#include "el/core/templates.h"

#include "composer_impl.h"
#include "el/core/composer.h"
#include "el/core/log.h"
#include "el/core/modal_window.h"

#include <array>
#include <utility>

namespace el {
namespace {
constexpr int kKindCount = (int)ComponentKind::Count_;
std::array<DrawFn, kKindCount> gTemplates{};

TextSpanHost& textSpanSlot() {
    static TextSpanHost host;
    return host;
}

ModalWindowHost& modalHostSlot() {
    static ModalWindowHost host;
    return host;
}
}  // namespace

void Templates::override(ComponentKind kind, DrawFn fn) {
    const int i = (int)kind;
    if (i <= 0 || i >= kKindCount) {
        logMessage(LogLevel::Warn, "tpl  ", "override with invalid kind %d", i);
        return;
    }
    if (gTemplates[i] && gTemplates[i] != fn) {
        logMessage(LogLevel::Warn, "tpl  ", "template overridden again | kind=%d old=%p", i,
                   (void*)gTemplates[i]);
    }
    gTemplates[i] = fn;
}

DrawFn Templates::get(ComponentKind kind) {
    const int i = (int)kind;
    if (i <= 0 || i >= kKindCount) return nullptr;
    return gTemplates[i];
}

bool Templates::has(ComponentKind kind) { return get(kind) != nullptr; }

void setTextSpanHost(const TextSpanHost& host) { textSpanSlot() = host; }

namespace detail {
const TextSpanHost& textSpanHost() { return textSpanSlot(); }
}  // namespace detail

void setModalWindowHost(const ModalWindowHost& host) { modalHostSlot() = host; }

bool runModalWindow(ModalWindowRequest request) {
    const ModalWindowHost& host = modalHostSlot();
    if (host.run == nullptr) return false;
    return host.run(host.user, std::move(request));
}

}  // namespace el
