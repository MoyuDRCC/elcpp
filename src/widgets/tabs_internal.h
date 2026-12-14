// Tabs 与 Segmented 共享的键盘焦点环形导航元数据。
#pragma once

#include <string>
#include <vector>

namespace el::ui::detail {

struct NavMeta {
    std::wstring key;
    bool disabled = false;
};

inline int nextEnabledMeta(const std::vector<NavMeta>& items, int from, int step) {
    const int n = static_cast<int>(items.size());
    for (int k = 1; k <= n; ++k) {
        const int idx = ((from + step * k) % n + n) % n;
        if (!items[static_cast<size_t>(idx)].disabled) return idx;
    }
    return -1;
}

inline int edgeEnabledMeta(const std::vector<NavMeta>& items, bool last) {
    const int n = static_cast<int>(items.size());
    for (int k = 0; k < n; ++k) {
        const int idx = last ? n - 1 - k : k;
        if (!items[static_cast<size_t>(idx)].disabled) return idx;
    }
    return -1;
}

}  // namespace el::ui::detail
