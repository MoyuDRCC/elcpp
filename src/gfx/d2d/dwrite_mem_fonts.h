// Windows DirectWrite 1.0 进程内只读内存字体集加载器（零临时文件，Win7–Win11 全兼容）。
// 仅限 Windows 图形后端（el_gfx_d2d / el_gfx_vulkan）内部包含。
#pragma once

#include <dwrite.h>
#include <dwrite_2.h>
#include <wrl/client.h>

#include "el/gfx/font_registry.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el::detail {

// 共享的逗号分隔 DWrite 字体回退链缓存（供 D2D 与 Vulkan Windows 文本塑形器复用，避免按字号重复重建回退表）
struct DWriteResolvedFontChain {
    std::wstring primaryFamily;
    IDWriteFontCollection* primaryCollection = nullptr;
    Microsoft::WRL::ComPtr<IDWriteFontFallback> fallback;
};

class DWriteFontChainCache {
public:
    const DWriteResolvedFontChain& resolve(IDWriteFactory* factory,
                                           IDWriteFontCollection* memColl,
                                           const wchar_t* rawFamily) {
        const std::wstring key = (rawFamily && *rawFamily) ? std::wstring(rawFamily) : std::wstring(L"Microsoft YaHei UI");
        if (auto it = cache_.find(key); it != cache_.end()) return it->second;
        if (cache_.size() >= 64) cache_.clear();

        auto trimFontToken = [](std::wstring_view part) -> std::wstring_view {
            while (!part.empty() && (part.front() == L' ' || part.front() == L'\t')) part.remove_prefix(1);
            while (!part.empty() && (part.back() == L' ' || part.back() == L'\t')) part.remove_suffix(1);
            if (part.size() >= 2 && ((part.front() == L'"' && part.back() == L'"') ||
                                     (part.front() == L'\'' && part.back() == L'\''))) {
                part = part.substr(1, part.size() - 2);
            }
            return part;
        };

        DWriteResolvedFontChain out;
        const std::wstring_view raw(key);
        if (raw.find(L',') == std::wstring_view::npos) {
            const std::wstring_view clean = trimFontToken(raw);
            out.primaryFamily = clean.empty() ? std::wstring(L"Microsoft YaHei UI") : std::wstring(clean);
            if (el::isRegisteredMemoryFontFamily(out.primaryFamily.c_str())) out.primaryCollection = memColl;
            return cache_.emplace(key, std::move(out)).first->second;
        }

        Microsoft::WRL::ComPtr<IDWriteFontCollection> sysColl;
        if (factory) factory->GetSystemFontCollection(&sysColl);

        auto findInColl = [&](const std::wstring& name, IDWriteFontCollection*& matchedColl) -> bool {
            if (memColl && el::isRegisteredMemoryFontFamily(name.c_str())) {
                matchedColl = memColl;
                return true;
            }
            if (sysColl) {
                UINT32 idx = 0;
                BOOL exists = FALSE;
                if (SUCCEEDED(sysColl->FindFamilyName(name.c_str(), &idx, &exists)) && exists) {
                    matchedColl = nullptr;
                    return true;
                }
            }
            return false;
        };

        std::vector<std::pair<std::wstring, IDWriteFontCollection*>> resolved;
        size_t pos = 0;
        while (pos <= raw.size()) {
            size_t comma = raw.find(L',', pos);
            if (comma == std::wstring_view::npos) comma = raw.size();
            const std::wstring_view part = trimFontToken(raw.substr(pos, comma - pos));
            if (!part.empty()) {
                std::wstring cand(part);
                IDWriteFontCollection* coll = nullptr;
                if (findInColl(cand, coll)) {
                    bool dup = false;
                    for (const auto& existing : resolved) {
                        if (existing.first == cand && existing.second == coll) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) resolved.emplace_back(std::move(cand), coll);
                }
            }
            if (comma == raw.size()) break;
            pos = comma + 1;
        }

        if (resolved.empty()) {
            out.primaryFamily = L"Microsoft YaHei UI";
            return cache_.emplace(key, std::move(out)).first->second;
        }
        out.primaryFamily = resolved[0].first;
        out.primaryCollection = resolved[0].second;
        if (resolved.size() > 1 && factory) {
            Microsoft::WRL::ComPtr<IDWriteFactory2> f2;
            Microsoft::WRL::ComPtr<IDWriteFontFallbackBuilder> builder;
            if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&f2))) && f2 &&
                SUCCEEDED(f2->CreateFontFallbackBuilder(&builder)) && builder) {
                const DWRITE_UNICODE_RANGE fullRange{ 0x0000u, 0x10FFFFu };
                for (size_t i = 1; i < resolved.size(); ++i) {
                    const wchar_t* fam = resolved[i].first.c_str();
                    builder->AddMapping(&fullRange, 1, &fam, 1, resolved[i].second, nullptr, nullptr, 1.f);
                }
                Microsoft::WRL::ComPtr<IDWriteFontFallback> sysFb;
                if (SUCCEEDED(f2->GetSystemFontFallback(&sysFb)) && sysFb) {
                    builder->AddMappings(sysFb.Get());
                }
                builder->CreateFontFallback(&out.fallback);
            }
        }
        return cache_.emplace(key, std::move(out)).first->second;
    }

    void clear() { cache_.clear(); }

private:
    std::unordered_map<std::wstring, DWriteResolvedFontChain> cache_;
};

class DWriteMemoryFontSet {
public:
    DWriteMemoryFontSet() = default;
    ~DWriteMemoryFontSet();

    DWriteMemoryFontSet(const DWriteMemoryFontSet&) = delete;
    DWriteMemoryFontSet& operator=(const DWriteMemoryFontSet&) = delete;

    // 检查全局内存字体版本号；若有更新则重建私有 IDWriteFontCollection 并返回 true
    bool sync(IDWriteFactory* factory);

    // 显式注销 COM 加载器（必须在 factory 释放前调用）
    void reset();

    IDWriteFontCollection* collection() const { return collection_.Get(); }

private:
    Microsoft::WRL::ComPtr<IDWriteFactory> factory_;
    Microsoft::WRL::ComPtr<IDWriteFontFileLoader> fileLoader_;
    Microsoft::WRL::ComPtr<IDWriteFontCollectionLoader> collectionLoader_;
    Microsoft::WRL::ComPtr<IDWriteFontCollection> collection_;
    uint32_t syncedGen_ = 0u;
};

}  // namespace el::detail
