// 命令行解析（平台无关）。工作目录固定与内存采样分在 options_win.cpp / options_linux.cpp。
#include "app/options.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace demo {

Options ParseOptions(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--budget") == 0) {
            opt.budget = true;
        } else if (std::strcmp(argv[i], "--stats") == 0) {
            opt.stats = true;
        } else if (std::strcmp(argv[i], "--no-stats") == 0) {
            opt.stats = false;
        } else if (std::strcmp(argv[i], "--light") == 0) {
            opt.light = true;
        } else if (std::strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            opt.targetFps = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            opt.themePath = argv[++i];
        } else if (std::strcmp(argv[i], "--section") == 0 && i + 1 < argc) {
            opt.startSection = argv[++i];
        } else if (std::strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            opt.startBench = std::max(0, std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--backend") == 0 && i + 1 < argc) {
            const char* b = argv[++i];
            if (std::strcmp(b, "vulkan") == 0) opt.backend = el::GraphicsBackend::Vulkan;
            else if (std::strcmp(b, "d2d-soft") == 0 || std::strcmp(b, "d2d_soft") == 0 ||
                     std::strcmp(b, "d2dsoftware") == 0)
                opt.backend = el::GraphicsBackend::D2DSoftware;
            else if (std::strcmp(b, "auto") == 0) opt.backend = el::GraphicsBackend::Auto;
            else if (std::strcmp(b, "d2d") == 0) opt.backend = el::GraphicsBackend::D2D;
            else if (std::strcmp(b, "cairo") == 0) opt.backend = el::GraphicsBackend::Cairo;
            else opt.backend = el::GraphicsBackend::Default;
        } else if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            const char* name = argv[++i];
            opt.startMode = std::strcmp(name, "workspace") == 0 ? 0 : (std::strcmp(name, "bench") == 0 ? 2 : 1);
        } else if (std::strcmp(argv[i], "--tray-backend") == 0 && i + 1 < argc) {
            const char* name = argv[++i];
            if (std::strcmp(name, "sni") == 0 || std::strcmp(name, "xembed") == 0) opt.trayBackend = name;
        } else if (std::strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            opt.screenshotPath = argv[++i];
        } else if (std::strcmp(argv[i], "--scroll") == 0 && i + 1 < argc) {
            opt.initialScroll = std::max(0.f, static_cast<float>(std::atof(argv[++i])));
        }
    }
    return opt;
}

std::vector<std::string> BuildRelaunchArgs(const Options& opt) {
    std::vector<std::string> args;
    args.emplace_back("--mode");
    args.emplace_back(opt.startMode == 0 ? "workspace" : (opt.startMode == 2 ? "bench" : "showcase"));
    if (opt.startMode == 1 && !opt.startSection.empty()) {
        args.emplace_back("--section");
        args.emplace_back(opt.startSection);
    }
    if (opt.startMode == 2 && opt.startBench > 0) {
        args.emplace_back("--bench");
        args.emplace_back(std::to_string(opt.startBench));
    }
    if (opt.light) args.emplace_back("--light");
    if (!opt.stats) args.emplace_back("--no-stats");
    if (opt.targetFps > 0) {
        args.emplace_back("--fps");
        args.emplace_back(std::to_string(opt.targetFps));
    }
    if (!opt.themePath.empty()) {
        args.emplace_back("--theme");
        args.emplace_back(opt.themePath);
    }
    const char* backendStr = nullptr;
    switch (opt.backend) {
        case el::GraphicsBackend::Vulkan: backendStr = "vulkan"; break;
        case el::GraphicsBackend::D2DSoftware: backendStr = "d2d-soft"; break;
        case el::GraphicsBackend::Auto: backendStr = "auto"; break;
        case el::GraphicsBackend::D2D: backendStr = "d2d"; break;
        case el::GraphicsBackend::Cairo: backendStr = "cairo"; break;
        default: break;
    }
    if (backendStr) {
        args.emplace_back("--backend");
        args.emplace_back(backendStr);
    }
    if (!opt.trayBackend.empty()) {
        args.emplace_back("--tray-backend");
        args.emplace_back(opt.trayBackend);
    }
    return args;
}

}  // namespace demo
