// 进程级内存字体登记表（平台无关，归属 el_gfx_common）。
#include "el/gfx/font_registry.h"

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_set>

namespace el {
namespace {

struct RegistryState {
    std::mutex mu;
    std::vector<MemoryFontDesc> fonts;
    std::unordered_set<std::string> ids;
    std::unordered_set<std::wstring> families;
    std::atomic<uint32_t> generation{ 0u };
};

RegistryState& registry() {
    static RegistryState s;
    return s;
}

}  // namespace

void registerMemoryFonts(const MemoryFontDesc* fonts, size_t count) {
    if (!fonts || count == 0) return;
    RegistryState& r = registry();
    std::lock_guard<std::mutex> lock(r.mu);
    bool added = false;
    for (size_t i = 0; i < count; ++i) {
        const MemoryFontDesc& d = fonts[i];
        if (!d.uniqueId || !*d.uniqueId || !d.family || !*d.family || !d.data || d.size == 0) continue;
        if (r.ids.insert(d.uniqueId).second) {
            r.fonts.push_back(d);
            r.families.insert(d.family);
            added = true;
        }
    }
    if (added) {
        r.generation.fetch_add(1u, std::memory_order_release);
    }
}

uint32_t memoryFontGeneration() {
    return registry().generation.load(std::memory_order_acquire);
}

bool isRegisteredMemoryFontFamily(const wchar_t* family) {
    if (!family || !*family) return false;
    RegistryState& r = registry();
    if (r.generation.load(std::memory_order_acquire) == 0u) return false;
    std::lock_guard<std::mutex> lock(r.mu);
    return r.families.find(family) != r.families.end();
}

std::vector<MemoryFontDesc> snapshotMemoryFonts() {
    RegistryState& r = registry();
    std::lock_guard<std::mutex> lock(r.mu);
    return r.fonts;
}

}  // namespace el
