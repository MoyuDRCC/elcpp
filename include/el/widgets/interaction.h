// 交互小工具：点击判定与禁用守卫，保证各组件行为一致（08 §3）。
#pragma once

#include "el/core/composer.h"

#include <utility>

namespace el::ui {

// 先拷贝到栈上再调用：避免回调期间触发重组（如 showFileDialog 嵌套模态循环）
// 原地覆写持久上下文（UseMemo/Node）里的 std::function，导致正在执行的闭包被析构
template <class Fn, class... Args>
auto invokeCopy(const Fn& fn, Args&&... args) {
    const Fn copy = fn;
    return copy(std::forward<Args>(args)...);
}

// 点击：仅响应主按键（左键），按下在节点内、抬起也在节点内才算一次点击（引擎在按下时已捕获指针）
inline EventFn makeClickHandler(std::function<void()> onClick) {
    return [onClick = std::move(onClick)](Event& e) {
        if (e.type == EventType::PointerUp) {
            if (e.button != 0) return false;
            if (e.insideBounds() && onClick) onClick();
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerDown) {
            if (e.button != 0) return false;
            e.stop();
            return true;
        }
        return false;
    };
}

// 按钮级激活：鼠标左键点击 + 键盘聚焦后按 Enter / Space 均可触发（关闭按钮等可聚焦控件复用）
inline EventFn makeActivatableHandler(std::function<void()> onActivate) {
    return [onActivate = std::move(onActivate)](Event& e) {
        if (e.type == EventType::PointerUp) {
            if (e.button != 0) return false;
            if (e.insideBounds() && onActivate) onActivate();
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerDown) {
            if (e.button != 0) return false;
            e.stop();
            return true;
        }
        if (e.type == EventType::KeyDown && (e.vk == Key::kEnter || e.vk == Key::kSpace)) {
            if (!e.repeat && onActivate) onActivate();
            e.stop();
            return true;
        }
        return false;
    };
}

// 禁用态：吞掉点击/键盘等主动操作，但放行 Wheel 以免卡死外层滚动容器
inline EventFn disabledGuard(bool disabled, EventFn inner) {
    if (!disabled) return inner;
    return [](Event& e) {
        if (e.type == EventType::Wheel) return false;
        if (e.type == EventType::PointerDown) e.stop();
        return true;
    };
}

// 按可用/禁用态统一适配指针形状（未显式覆盖时生效）
inline void applyCursor(Modifier& m, bool disabled, CursorShape activeShape = CursorShape::Hand) {
    if (m.set & kModCursor) return;
    m.cursorShape(disabled ? CursorShape::NotAllowed : activeShape);
}

}  // namespace el::ui
