// 日志：极简实现 + 环形缓冲 + 5 秒去重（18 §5）。core 不包含 windows.h，调试输出走平台接缝。
#include "el/core/log.h"

#include "el/core/composer.h"
#include "os_compat.h"
#include "utf.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>

namespace el {
namespace {

std::mutex gLogMutex;
LogLevel gLevel = LogLevel::Info;
std::ofstream gFile;

struct RingEntry {
    LogLevel level;
    char text[240];
    double stamp = 0.0;
};
RingEntry gRing[512];
int gRingPos = 0;

struct DedupEntry {
    unsigned hash = 0;
    double stamp = 0.0;
    int count = 0;
};
DedupEntry gDedup[64];

double nowSeconds() {
    static const auto origin = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(now - origin).count();
}

bool shouldLog(LogLevel level) { return (int)level <= (int)gLevel; }

const char* levelTag(LogLevel level) {
    switch (level) {
        case LogLevel::Error: return "E";
        case LogLevel::Warn: return "W";
        case LogLevel::Info: return "I";
        default: return "T";
    }
}

}  // namespace

void setLogLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(gLogMutex);
    gLevel = level;
}

void logMessage(LogLevel level, const char* module, const char* fmt, ...) {
    if (!shouldLog(level)) return;
    char body[220];
    va_list args;
    va_start(args, fmt);
    vsnprintf(body, sizeof(body), fmt, args);
    va_end(args);

    std::lock_guard<std::mutex> lock(gLogMutex);
    // 同一"模块+正文"在 5 秒内只输出一次，窗口到期后输出累计抑制次数（18 §5.4）
    unsigned hash = 2166136261u;
    for (const char* p = module ? module : ""; *p; ++p) hash = (hash ^ (unsigned char)*p) * 16777619u;
    for (const char* p = body; *p; ++p) hash = (hash ^ (unsigned char)*p) * 16777619u;
    if (hash == 0) hash = 1;
    const double t = nowSeconds();
    DedupEntry* slot = nullptr;
    DedupEntry* oldest = &gDedup[0];
    int suppressed = 0;
    for (auto& d : gDedup) {
        if (d.hash == hash) {
            if (t - d.stamp < 5.0) {
                d.count++;
                return;
            }
            suppressed = d.count > 1 ? (d.count - 1) : 0;
            d.stamp = t;
            d.count = 1;
            slot = &d;
            break;
        }
        if (d.hash == 0 && !slot) slot = &d;
        if (d.stamp < oldest->stamp) oldest = &d;
    }
    if (!slot) slot = oldest;
    if (slot->hash != hash) {
        slot->hash = hash;
        slot->stamp = t;
        slot->count = 1;
    }

    char line[300];
    if (suppressed > 0) {
        snprintf(line, sizeof(line), "[%.3f][%s][%s] %s (x%d)", t, levelTag(level), module ? module : "core ",
                 body, suppressed + 1);
    } else {
        snprintf(line, sizeof(line), "[%.3f][%s][%s] %s", t, levelTag(level), module ? module : "core ", body);
    }

    RingEntry& e = gRing[gRingPos];
    gRingPos = (gRingPos + 1) % 512;
    e.level = level;
    e.stamp = t;
    const size_t len = std::min(std::strlen(line), sizeof(e.text) - 1);
    std::memcpy(e.text, line, len);
    e.text[len] = '\0';

    if (Platform* p = platformOrNull()) p->debugOutput(line);
    if (gFile.is_open()) {
        gFile << line << '\n';
        gFile.flush();
    }
}

void logSetFile(const wchar_t* path) {
    std::lock_guard<std::mutex> lock(gLogMutex);
    if (gFile.is_open()) gFile.close();
    if (path && *path) gFile.open(el::detail::pathFromWide(path), std::ios::out | std::ios::trunc);
}

void onAssertFailed(const char* expr, const char* file, int line) {
    char buf[216];
    snprintf(buf, sizeof(buf), "assert failed: %s (%s:%d)", expr, file, line);
    logMessage(LogLevel::Error, "core ", "%s", buf);
    el::detail::debugBreak();
}

}  // namespace el