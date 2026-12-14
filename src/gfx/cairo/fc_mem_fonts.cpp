// Linux Fontconfig 私有内存字体注册：原子写入用户私有运行时目录后调用 FcConfigAppFontAddFile，
// 并通知 PangoFcFontMap 刷新配置缓存，避免多进程竞态且无需任何新增系统依赖。
#include "fc_mem_fonts.h"
#include "el/gfx/font_registry.h"

#include <dlfcn.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>

#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>

namespace el::detail {
namespace {

uint64_t fnv1a64(const uint8_t* data, size_t size) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ull;
    }
    return h;
}

std::string ensureFontCacheDir() {
    std::string base;
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
        base = std::string(xdg) + "/elcpp_fonts";
    } else {
        base = "/tmp/elcpp_fonts_" + std::to_string(static_cast<unsigned long>(getuid()));
    }
    mkdir(base.c_str(), 0700);
    return base;
}

bool writeFileAtomicIfMissing(const std::string& path, const uint8_t* data, size_t size) {
    struct stat st{};
    if (stat(path.c_str(), &st) == 0 && static_cast<size_t>(st.st_size) == size) {
        return true;
    }
    const std::string tmp = path + ".tmp." + std::to_string(static_cast<unsigned long>(getpid()));
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    size_t written = 0;
    while (written < size) {
        const ssize_t n = write(fd, data + written, size - written);
        if (n <= 0) {
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        written += static_cast<size_t>(n);
    }
    close(fd);
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return stat(path.c_str(), &st) == 0;
    }
    return true;
}

}  // namespace

bool syncFcMemoryFonts(uint32_t& syncedGen) {
    const uint32_t gen = memoryFontGeneration();
    if (gen == 0u || gen == syncedGen) return false;

    static std::mutex sMu;
    static std::unordered_set<std::string> sRegisteredPaths;
    std::lock_guard<std::mutex> lock(sMu);

    const std::string dir = ensureFontCacheDir();
    const auto fonts = snapshotMemoryFonts();
    bool addedAny = false;
    for (const MemoryFontDesc& d : fonts) {
        if (!d.uniqueId || !d.data || d.size == 0) continue;
        char hex[32];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(fnv1a64(d.data, d.size)));
        const std::string filePath = dir + "/" + d.uniqueId + "_" + hex + ".ttf";
        if (sRegisteredPaths.count(filePath) > 0) continue;
        if (!writeFileAtomicIfMissing(filePath, d.data, d.size)) continue;
        if (FcConfigAppFontAddFile(nullptr, reinterpret_cast<const FcChar8*>(filePath.c_str()))) {
            sRegisteredPaths.insert(filePath);
            addedAny = true;
        }
    }

    if (addedAny) {
        // libpangocairo 在 Linux 运行期已加载 libpangoft2；通过 dlsym 动态调用避免给 SDK 增加额外 link 依赖
        PangoFontMap* fm = pango_cairo_font_map_get_default();
        if (fm) {
            using GetTypeFn = GType (*)();
            using ConfigChangedFn = void (*)(void*);
            auto getType = reinterpret_cast<GetTypeFn>(dlsym(RTLD_DEFAULT, "pango_fc_font_map_get_type"));
            auto cfgChanged = reinterpret_cast<ConfigChangedFn>(dlsym(RTLD_DEFAULT, "pango_fc_font_map_config_changed"));
            if (getType && cfgChanged &&
                g_type_check_instance_is_a(reinterpret_cast<GTypeInstance*>(fm), getType())) {
                cfgChanged(fm);
            } else {
                pango_font_map_changed(fm);
            }
        }
    }
    syncedGen = gen;
    return true;
}

}  // namespace el::detail
