// Windows 下的工作目录锚定与内存预算采样。
#include "app/options.h"
#include "el/core/composer.h"

#include <cstdio>
#include <string>

#include <windows.h>
#include <psapi.h>

namespace demo {

void AnchorWorkingDirectory() {
    wchar_t path[MAX_PATH * 2]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
    if (length == 0 || length >= MAX_PATH * 2) return;
    std::wstring dir(path, length);
    const std::size_t slash = dir.find_last_of(L'\\');
    if (slash == std::wstring::npos) return;
    dir.resize(slash);
    SetCurrentDirectoryW(dir.c_str());
}

namespace {
std::string gBackendName = "d2d";
}

void SetRuntimeBackendName(const char* name) {
    gBackendName = (name && *name) ? name : "d2d";
}

el::GraphicsBackend RuntimeBackend() {
    if (gBackendName == "vulkan") return el::GraphicsBackend::Vulkan;
    if (gBackendName == "d2d-soft") return el::GraphicsBackend::D2DSoftware;
    return el::GraphicsBackend::D2D;
}

std::wstring RuntimeBackendLabel() {
    if (gBackendName == "vulkan") return L"Vulkan · 硬件加速";
    if (gBackendName == "d2d-soft") return L"D2D · WIC 软件";
    return L"Direct2D · 硬件加速";
}

namespace {

std::wstring multiByteToWide(const std::string& s) {
    if (s.empty()) return {};
    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    UINT cp = CP_UTF8;
    if (need <= 0) {
        cp = CP_ACP;
        need = MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    }
    if (need <= 0) return {};
    std::wstring out(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(cp, 0, s.c_str(), static_cast<int>(s.size()), out.data(), need);
    return out;
}

void appendQuotedArg(std::wstring& cmd, const std::wstring& arg) {
    cmd.push_back(L' ');
    const bool needQuotes = arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring::npos;
    if (!needQuotes) {
        cmd += arg;
        return;
    }
    cmd.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            cmd.append(backslashes * 2 + 1, L'\\');
            cmd.push_back(L'"');
            backslashes = 0;
        } else {
            cmd.append(backslashes, L'\\');
            cmd.push_back(ch);
            backslashes = 0;
        }
    }
    cmd.append(backslashes * 2, L'\\');
    cmd.push_back(L'"');
}

}  // namespace

bool RelaunchWithOptions(const Options& opt) {
    wchar_t exePath[MAX_PATH * 2]{};
    const DWORD length = GetModuleFileNameW(nullptr, exePath, MAX_PATH * 2);
    if (length == 0 || length >= MAX_PATH * 2) return false;

    std::wstring cmdLine = L"\"" + std::wstring(exePath, length) + L"\"";
    for (const std::string& a : BuildRelaunchArgs(opt)) {
        appendQuotedArg(cmdLine, multiByteToWide(a));
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exePath, cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void PrintBudget() {
    PROCESS_MEMORY_COUNTERS_EX pmc{ sizeof(pmc) };
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
    const el::FrameWorkStats st = el::currentFrameWorkStats();
    std::printf("private_bytes=%.0f\n", static_cast<double>(pmc.PrivateUsage));
    std::printf("working_set_bytes=%.0f\n", static_cast<double>(pmc.WorkingSetSize));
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
