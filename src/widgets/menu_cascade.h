// Dropdown 与 ContextMenu 共享的多级级联子菜单状态、延时收起与键盘导航工具。
#pragma once

#include "el/core/composer.h"
#include "el/core/input.h"
#include "el/core/state.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace el::ui::detail {

inline constexpr int kMenuMaxSubDepth = 4;  // 级联子菜单最大展开深度（不含根菜单）

struct MenuCascadeState {
    int active = -1;
    std::vector<int> subPath;       // 各级已展开子菜单项下标链
    std::vector<int> subActive;     // 各级已展开子菜单的键盘高亮下标
    std::vector<float> subOffsets;  // 各级子菜单独立纵向滚动偏移
    uint32_t subToken = 0;          // 使延迟收起定时器失效的代次计数
    float offset = 0.f;             // 根面板内部滚动偏移
};

inline void clearCascadeSubPath(MenuCascadeState& s) {
    s.subPath.clear();
    s.subActive.clear();
    s.subOffsets.clear();
    ++s.subToken;
}

inline int cascadeSubOpenAt(const MenuCascadeState& s, int depth) {
    const size_t d = static_cast<size_t>(depth);
    return (depth >= 0 && d < s.subPath.size()) ? s.subPath[d] : -1;
}

template <typename ItemT, typename InteractiveFn>
int firstInteractiveMenuItem(const std::vector<ItemT>& list, InteractiveFn&& isInteractive) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (isInteractive(list[i])) return static_cast<int>(i);
    }
    return -1;
}

// 切换 depth 层展开的子菜单项（index < 0 收起该层及更深层级）
template <typename StateT>
void setCascadeSubAt(State<StateT> st, int depth, int index) {
    if (depth < 0 || depth >= kMenuMaxSubDepth) return;
    StateT s = st.peek();
    const size_t d = static_cast<size_t>(depth);
    if (index < 0) {
        if (s.subPath.size() <= d) return;
        s.subPath.resize(d);
        s.subActive.resize(d);
        s.subOffsets.resize(d);
        ++s.subToken;
        st.set(std::move(s));
        return;
    }
    if (s.subPath.size() == d + 1 && s.subPath[d] == index) {
        ++s.subToken;
        st.mutate() = s;
        return;
    }
    s.subPath.resize(d + 1);
    s.subActive.resize(d + 1, -1);
    s.subOffsets.resize(d + 1, 0.f);
    s.subPath[d] = index;
    s.subActive[d] = -1;
    s.subOffsets[d] = 0.f;
    ++s.subToken;
    st.set(std::move(s));
}

// 鼠标悬停菜单行时同步当前层焦点索引与子菜单展开状态，确保随后按 ← / ↓ 键与悬停位置一致
template <typename StateT>
void setCascadeHoverAt(State<StateT> st, int depth, int hoverIndex, bool openChild) {
    if (depth < 0 || depth >= kMenuMaxSubDepth) return;
    StateT s = st.peek();
    if (depth == 0) {
        s.active = hoverIndex;
    } else if (static_cast<size_t>(depth - 1) < s.subActive.size()) {
        s.subActive[static_cast<size_t>(depth - 1)] = hoverIndex;
    }
    st.mutate() = s;
    setCascadeSubAt(st, depth, openChild ? hoverIndex : -1);
}

// 延时收起全部级联子菜单，指针进入任意子面板或切换行时刷新 token 取消
template <typename StateT>
void scheduleCascadeSubClose(State<StateT> st, double seconds) {
    StateT s = st.peek();
    if (s.subPath.empty()) return;
    const uint32_t token = ++s.subToken;
    st.mutate() = s;
    postDelayed(seconds, [st, token] {
        if (!st.valid()) return;
        StateT cur = st.peek();
        if (cur.subToken != token || cur.subPath.empty()) return;
        clearCascadeSubPath(cur);
        st.set(std::move(cur));
    });
}

template <typename StateT>
void cancelCascadeSubClose(State<StateT> st) {
    StateT s = st.peek();
    if (s.subPath.empty()) return;
    ++s.subToken;
    st.mutate() = s;
}

// 按 subPath 解析当前最深层展开子菜单的数据列表
template <typename ItemT>
const std::vector<ItemT>* resolveCascadeSubList(const std::vector<ItemT>& root,
                                                const std::vector<int>& subPath, size_t& validDepth) {
    const std::vector<ItemT>* cur = &root;
    validDepth = 0;
    for (int idx : subPath) {
        if (idx < 0 || static_cast<size_t>(idx) >= cur->size()) break;
        const auto& kids = (*cur)[static_cast<size_t>(idx)].children;
        if (kids.empty()) break;
        cur = &kids;
        ++validDepth;
    }
    return cur;
}

// 统一处理已开启面板上的 ↓↑ / → / ← / Enter 级联键盘导航
template <typename StateT, typename ItemT, typename InteractiveFn, typename FollowFn, typename CommandFn>
bool handleCascadeMenuKey(State<StateT> st, const std::vector<ItemT>& rootItems, Event& e,
                          InteractiveFn&& isInteractive, FollowFn&& followActiveFn, CommandFn&& invokeCmd) {
    StateT s = st.peek();
    size_t depth = 0;
    const std::vector<ItemT>* curList = resolveCascadeSubList(rootItems, s.subPath, depth);
    if (depth < s.subPath.size()) {
        s.subPath.resize(depth);
        s.subActive.resize(depth);
        s.subOffsets.resize(depth);
    }
    const int n = static_cast<int>(curList->size());
    int& curActive = (depth == 0) ? s.active : s.subActive[depth - 1];
    float& curOffset = (depth == 0) ? s.offset : s.subOffsets[depth - 1];

    if ((e.vk == Key::kDown || e.vk == Key::kUp) && n > 0) {
        const int step = e.vk == Key::kDown ? 1 : -1;
        int cur = curActive;
        for (int tries = 0; tries < n; ++tries) {
            cur = cur < 0 ? (step > 0 ? 0 : n - 1) : (cur + step + n) % n;
            if (isInteractive((*curList)[static_cast<size_t>(cur)])) {
                curActive = cur;
                if (depth == 0) clearCascadeSubPath(s);
                curOffset = followActiveFn(curOffset, *curList, cur);
                st.set(std::move(s));
                break;
            }
        }
        e.stop();
        return true;
    }

    auto openChild = [&](const ItemT& branch) {
        if (depth >= static_cast<size_t>(kMenuMaxSubDepth) || branch.children.empty()) return false;
        const int firstIdx = firstInteractiveMenuItem(branch.children, isInteractive);
        const float initOff = (firstIdx >= 0) ? followActiveFn(0.f, branch.children, firstIdx) : 0.f;
        s.subPath.push_back(curActive);
        s.subActive.push_back(firstIdx);
        s.subOffsets.push_back(initOff);
        ++s.subToken;
        st.set(std::move(s));
        return true;
    };

    if (e.vk == Key::kRight && curActive >= 0 && curActive < n &&
        isInteractive((*curList)[static_cast<size_t>(curActive)]) &&
        openChild((*curList)[static_cast<size_t>(curActive)])) {
        e.stop();
        return true;
    }
    if (e.vk == Key::kLeft && depth > 0) {
        s.subPath.pop_back();
        s.subActive.pop_back();
        s.subOffsets.pop_back();
        ++s.subToken;
        st.set(std::move(s));
        e.stop();
        return true;
    }
    if (e.vk == Key::kEnter && curActive >= 0 && curActive < n &&
        isInteractive((*curList)[static_cast<size_t>(curActive)])) {
        const ItemT& it = (*curList)[static_cast<size_t>(curActive)];
        if (!it.children.empty() && openChild(it)) {
            e.stop();
            return true;
        }
        invokeCmd(it.key);
        e.stop();
        return true;
    }
    return false;
}

}  // namespace el::ui::detail
