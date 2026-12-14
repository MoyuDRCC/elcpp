#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace el::ui::virtual_list_detail {

// ---- 动态前缀和（Fenwick Tree / Binary Indexed Tree）：O(log N) 单点更新与前缀二分定位 ----
class HeightIndex {
public:
    void resize(size_t count, float defaultHeight, float gap,
                const std::function<float(size_t)>& estFn,
                const std::function<uint64_t(size_t)>& keyFn,
                bool trustKeysUnchanged = false) {
        const bool gapChanged = std::fabs(gap - gap_) > 1e-4f;
        const size_t oldCount = heights_.size();
        auto evalEst = [&](size_t idx) -> float {
            float est = estFn ? estFn(idx) : defaultHeight;
            if (!std::isfinite(est) || est < 1.f) est = std::max(1.f, defaultHeight);
            return est;
        };

        if (keyFn) {
            if (trustKeysUnchanged && !gapChanged && count == oldCount && keys_.size() == oldCount) {
                return;
            }
            bool prefixSame = !gapChanged && (count >= oldCount) && (keys_.size() == oldCount);
            if (prefixSame && !trustKeysUnchanged) {
                for (size_t i = 0; i < oldCount; ++i) {
                    if (keys_[i] != keyFn(i)) {
                        prefixSame = false;
                        break;
                    }
                }
            }
            if (prefixSame && count == oldCount) return;
            if (!prefixSame) {
                // 中部折叠/过滤增删行：按稳定业务键迁移已实测高度，仅对新露出未测行回退估算值
                std::unordered_map<uint64_t, float> measuredByKey;
                measuredByKey.reserve(oldCount);
                for (size_t i = 0; i < oldCount && i < keys_.size(); ++i) {
                    if (measured_[i] && keys_[i] != 0) measuredByKey.emplace(keys_[i], heights_[i]);
                }
                gap_ = gap;
                keys_.resize(count);
                heights_.resize(count);
                measured_.resize(count);
                for (size_t i = 0; i < count; ++i) {
                    const uint64_t k = keyFn(i);
                    keys_[i] = k;
                    if (k != 0) {
                        if (auto it = measuredByKey.find(k); it != measuredByKey.end()) {
                            heights_[i] = it->second;
                            measured_[i] = 1;
                            continue;
                        }
                    }
                    heights_[i] = evalEst(i);
                    measured_[i] = 0;
                }
                rebuildBit();
                return;
            }
            keys_.resize(count);
            for (size_t i = oldCount; i < count; ++i) keys_[i] = keyFn(i);
        } else {
            keys_.clear();
            if (count == oldCount && !gapChanged) return;
        }

        gap_ = gap;
        heights_.resize(count);
        measured_.resize(count, 0);
        for (size_t i = oldCount; i < count; ++i) {
            heights_[i] = evalEst(i);
            measured_[i] = 0;
        }
        // 流式尾部追加快径：仅增量扩展树状数组，避免每次新增 1 条消息都做 O(N) 全表重建
        if (!gapChanged && count > oldCount && bit_.size() == oldCount + 1) {
            bit_.resize(count + 1, 0.0);
            for (size_t idx = oldCount + 1; idx <= count; ++idx) {
                const size_t lowbit = idx & (~idx + 1);
                const size_t prevParentStart = idx - lowbit;
                // 若子区间完全落在旧范围内，复用已有前缀和快速构建新树节点
                if (idx == oldCount + 1 && oldCount > 0 && gap_ > 0.f) {
                    // 旧末行 oldCount-1 变为非末行，补上行间距 gap_
                    const double gDelta = static_cast<double>(gap_);
                    total_ += gDelta;
                    bit_[oldCount] += gDelta;
                }
                double sum = 0.0;
                // 计算 (prevParentStart, idx] 区间和：对 < idx 的已就绪子块用 O(log N) 汇总
                size_t cur = idx - 1;
                while (cur > prevParentStart) {
                    sum += bit_[cur];
                    cur -= cur & (~cur + 1);
                }
                const double selfStride = strideOf(idx - 1);
                sum += selfStride;
                bit_[idx] = sum;
                total_ += selfStride;
            }
            return;
        }
        rebuildBit();
    }

    void resetAll(float defaultHeight, float gap, const std::function<float(size_t)>& estFn) {
        gap_ = gap;
        for (size_t i = 0; i < heights_.size(); ++i) {
            float est = estFn ? estFn(i) : defaultHeight;
            if (!std::isfinite(est) || est < 1.f) est = std::max(1.f, defaultHeight);
            heights_[i] = est;
            measured_[i] = 0;
        }
        rebuildBit();
    }

    void invalidate(size_t index, float defaultHeight, const std::function<float(size_t)>& estFn) {
        if (index >= heights_.size()) return;
        float est = estFn ? estFn(index) : defaultHeight;
        if (!std::isfinite(est) || est < 1.f) est = std::max(1.f, defaultHeight);
        measured_[index] = 0;
        setHeightInternal(index, est);
    }

    // 更新第 index 行实测高度，返回高度增量（newH - oldH）
    float updateMeasured(size_t index, float newHeight) {
        if (index >= heights_.size() || !std::isfinite(newHeight) || newHeight < 1.f) return 0.f;
        const float oldH = heights_[index];
        measured_[index] = 1;
        if (std::fabs(newHeight - oldH) <= 0.5f) return 0.f;
        return setHeightInternal(index, newHeight);
    }

    size_t count() const { return heights_.size(); }
    float heightOf(size_t index) const { return index < heights_.size() ? heights_[index] : 0.f; }
    uint64_t keyOf(size_t index) const { return index < keys_.size() ? keys_[index] : 0u; }
    std::optional<size_t> findIndexByKey(uint64_t key) const {
        if (key == 0u) return std::nullopt;
        for (size_t i = 0; i < keys_.size(); ++i) {
            if (keys_[i] == key) return i;
        }
        return std::nullopt;
    }
    float totalHeight() const { return static_cast<float>(total_); }

    // 第 index 行的顶部偏移（含前序所有行与 gap）
    float offsetOf(size_t index) const {
        if (index == 0 || heights_.empty()) return 0.f;
        const size_t n = std::min(index, heights_.size());
        return static_cast<float>(prefixSum(n));
    }

    // 首个底边 > y 的行下标（O(log N) 树状数组倍增查找）
    size_t findIndexAt(float y) const {
        const size_t n = heights_.size();
        if (n == 0 || y <= 0.f) return 0;
        if (static_cast<double>(y) >= total_) return n - 1;
        size_t pos = 0;
        double acc = 0.0;
        size_t step = 1;
        while ((step << 1) <= n) step <<= 1;
        const double target = static_cast<double>(y);
        for (; step > 0; step >>= 1) {
            const size_t next = pos + step;
            if (next <= n && acc + bit_[next] <= target) {
                acc += bit_[next];
                pos = next;
            }
        }
        return std::min(pos, n - 1);
    }

private:
    double strideOf(size_t index) const {
        const double g = (index + 1 < heights_.size()) ? static_cast<double>(gap_) : 0.0;
        return static_cast<double>(heights_[index]) + g;
    }

    void rebuildBit() {
        const size_t n = heights_.size();
        bit_.assign(n + 1, 0.0);
        double sum = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double v = strideOf(i);
            sum += v;
            bit_[i + 1] += v;
            const size_t parent = (i + 1) + ((i + 1) & (~(i + 1) + 1));
            if (parent <= n) bit_[parent] += bit_[i + 1];
        }
        total_ = sum;
    }

    float setHeightInternal(size_t index, float newHeight) {
        const double delta = static_cast<double>(newHeight) - static_cast<double>(heights_[index]);
        heights_[index] = newHeight;
        total_ = std::max(0.0, total_ + delta);
        const size_t n = heights_.size();
        for (size_t i = index + 1; i <= n; i += i & (~i + 1)) {
            bit_[i] += delta;
        }
        return static_cast<float>(delta);
    }

    double prefixSum(size_t count) const {
        double sum = 0.0;
        for (size_t i = count; i > 0; i -= i & (~i + 1)) sum += bit_[i];
        return sum;
    }

    std::vector<uint64_t> keys_;
    std::vector<float> heights_;
    std::vector<uint8_t> measured_;
    std::vector<double> bit_;
    float gap_ = 0.f;
    double total_ = 0.0;
};

}  // namespace el::ui::virtual_list_detail
