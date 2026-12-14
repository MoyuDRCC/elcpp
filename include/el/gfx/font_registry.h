// 进程级内存字体登记接缝：无平台头、线程安全、惰性生效。
// 数学公式等子系统通过本接口登记内嵌 TTF；各图形后端按版本号懒加载，未调用时零开销。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace el {

struct MemoryFontDesc {
    const char* uniqueId = nullptr;  // 唯一标识（如 "KaTeX_Main-Regular"），用于去重与缓存命名
    const wchar_t* family = nullptr; // OpenType 家族名（如 L"KaTeX_Main"）
    const uint8_t* data = nullptr;   // 指向静态生命周期 TTF/OTF 字节数据
    size_t size = 0;
};

// 幂等登记一批内存字体（按 uniqueId 去重）；仅更新登记表与版本号，不立即触发 OS 字体解析
void registerMemoryFonts(const MemoryFontDesc* fonts, size_t count);

// 当前登记版本号（初始为 0；每有新字体登记时单调递增）
uint32_t memoryFontGeneration();

// 判断家族名是否属于已登记的进程私有内存字体
bool isRegisteredMemoryFontFamily(const wchar_t* family);

// 供图形后端读取当前已登记的全部内存字体快照
std::vector<MemoryFontDesc> snapshotMemoryFonts();

}  // namespace el
