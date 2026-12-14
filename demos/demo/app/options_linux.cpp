// Linux 下的工作目录锚定与内存预算采样。
#include "app/options.h"
#include "el/core/composer.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include <limits.h>
#include <unistd.h>

namespace demo {

void AnchorWorkingDirectory() {
    char path[PATH_MAX]{};
    const ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0) return;
    path[length] = '\0';
    std::string dir(path, static_cast<size_t>(length));
    const std::size_t slash = dir.find_last_of('/');
    if (slash == std::string::npos) return;
    dir.resize(slash);
    if (chdir(dir.c_str()) != 0) return;
}

namespace {
std::string gBackendName = "cairo";
}

void SetRuntimeBackendName(const char* name) {
    gBackendName = (name && *name) ? name : "cairo";
}

el::GraphicsBackend RuntimeBackend() {
    return (gBackendName == "vulkan") ? el::GraphicsBackend::Vulkan : el::GraphicsBackend::Cairo;
}

std::wstring RuntimeBackendLabel() {
    if (gBackendName == "vulkan") return L"Vulkan · 硬件加速";
    return L"Cairo · X11 SHM";
}

bool RelaunchWithOptions(const Options& opt) {
    char path[PATH_MAX]{};
    const ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0) return false;
    path[length] = '\0';

    std::vector<std::string> storage = BuildRelaunchArgs(opt);
    std::vector<char*> argv;
    argv.reserve(storage.size() + 2);
    argv.push_back(path);
    for (std::string& s : storage) argv.push_back(s.data());
    argv.push_back(nullptr);
    execv(path, argv.data());
    return false;
}

void PrintBudget() {
    double vmRssKb = 0.0;
    double rssAnonKb = 0.0;
    std::ifstream in("/proc/self/status");
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            vmRssKb = std::strtod(line.c_str() + 6, nullptr);
        } else if (line.rfind("RssAnon:", 0) == 0) {
            rssAnonKb = std::strtod(line.c_str() + 8, nullptr);
        }
    }
    const double privateBytes = (rssAnonKb > 0.0 ? rssAnonKb : vmRssKb) * 1024.0;
    const double workingSetBytes = vmRssKb * 1024.0;
    const el::FrameWorkStats st = el::currentFrameWorkStats();
    std::printf("private_bytes=%.0f\n", privateBytes);
    std::printf("working_set_bytes=%.0f\n", workingSetBytes);
    std::printf("node_bytes=%zu\n", el::detail::nodeByteSize());
    std::printf("frames_rendered=%llu\n", static_cast<unsigned long long>(st.framesRendered));
    std::printf("compose_runs=%llu\n", static_cast<unsigned long long>(st.composeRuns));
    std::printf("memo_skips=%llu\n", static_cast<unsigned long long>(st.memoSkips));
    std::printf("layout_runs=%llu\n", static_cast<unsigned long long>(st.layoutRuns));
    std::printf("nodes_created=%llu\n", static_cast<unsigned long long>(st.nodesCreated));
    std::printf("full_paint_frames=%llu\n", static_cast<unsigned long long>(st.fullPaintFrames));
    std::printf("partial_paint_frames=%llu\n", static_cast<unsigned long long>(st.partialPaintFrames));
}

}  // namespace demo
