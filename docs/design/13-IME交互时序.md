# 13 IME 交互时序

> 中文输入是这个框架里唯一"做错了产品就废了"的子系统。它有三个参与者：Windows 消息、输入法管理器、我们自己的文本编辑器。

## 1. 参与者与状态

| 参与者 | 职责 |
|---|---|
| `Window`（plat_win） | 接收 `WM_IME_*`，把光标矩形换算成客户区物理像素 |
| `ImmContext` | 调用 `ImmSetCompositionWindow` / `ImmSetCandidateWindow` |
| `TextEditor` | 维护组合串、提交文本、重排、标脏 |
| `TextShaper` | 组合串的布局与光标几何 |

编辑器状态机只有三个状态：

```
Idle ──收到 STARTCOMPOSITION──► Composing ──收到 RESULTSTR / END──► Idle
                                   │
                                   └──取消（失焦/切输入法/Esc）──► Idle
```

## 2. 主时序

```
用户按键
   │
   ▼
Window: WM_KEYDOWN ──► ImmTranslateMessage? 否，直接走消息链
   │
   ▼
Window: WM_IME_STARTCOMPOSITION
   │   editor.beginComposition()  → 记录 anchor，暂停光标闪烁
   ▼
Window: WM_IME_COMPOSITION (GCS_COMPSTR)
   │   读取组合串 → editor.setComposition(text)
   │   → 以"临时文本"方式重排（不进正式缓冲）
   │   → 计算 caret 矩形 → ImmSetCompositionWindow + ImmSetCandidateWindow
   │   → 标脏重绘（只重绘，不重组）
   ▼
   … 组合串变化，重复上一步 …
   │
   ▼
Window: WM_IME_COMPOSITION (GCS_RESULTSTR)
   │   读取结果串 → editor.commit(text) → 清组合态 → 光标恢复闪烁
   ▼
Window: WM_IME_ENDCOMPOSITION → editor.endComposition()
```

## 3. 关键数据

| 数据 | 来源 | 用途 |
|---|---|---|
| 组合串 | `ImmGetCompositionStringW(GCS_COMPSTR)` | 临时文本，带下划线绘制 |
| 结果串 | `ImmGetCompositionStringW(GCS_RESULTSTR)` | 提交到 `TextBuffer` |
| 光标矩形 | `TextShaper::caretRect` → 转客户区物理像素 | 候选窗与组合窗定位 |
| 输入法上下文 | `ImmGetContext(hwnd)` | 每次组合结束 `ImmReleaseContext` |

候选窗定位（每次组合串变化或光标移动都要重设）：

```cpp
// caret 是 DIP 客户区坐标；先转物理像素，再直接交给 IMM32
const float s = dpi / 96.f;
POINT pt{ (LONG)lround(caret.x * s), (LONG)lround((caret.y + caret.h) * s) };

COMPOSITIONFORM cf{ CFS_POINT, { pt.x, pt.y } };
ImmSetCompositionWindow(imm, &cf);
CANDIDATEFORM cand{ CFS_CANDIDATEPOS, { pt.x, pt.y } };
ImmSetCandidateWindow(imm, &cand);
```

**坐标系**（最容易写错的一处）：`COMPOSITIONFORM` 与 `CANDIDATEFORM` 的 `ptCurrentPos` 都相对**窗口客户区左上角**，不是屏幕坐标。传屏幕坐标会让候选窗整体偏移一个窗口原点的距离；但坐标必须是**物理像素**（乘 DPI 缩放），否则 200% 下会飘。

| 误区 | 结果 |
|---|---|
| 用 `ClientToScreen` 转屏幕坐标 | 候选窗偏移一个窗口原点，窗口越靠右下偏得越多 |
| 直接用 DIP 不乘 DPI | 200% 下偏移约一倍光标位置 |
| 设了 `rcArea` 但不用 `CFS_EXCLUDE` | 候选窗遮挡输入框，部分输入法不会自动避让 |

## 4. 四个异常场景

| 场景 | 触发 | 处理 |
|---|---|---|
| A 组合中切换输入法 | `WM_INPUTLANGCHANGE` | 先 `commit` 已上屏内容，再丢弃未上屏组合串；重建 `ImmContext` |
| B 组合中失焦 | `WM_KILLFOCUS` / 点击别处 | `ImmNotifyIME(NI_COMPOSITIONSTR, CPS_CANCEL)`，清组合态，光标停闪 |
| C 组合中移动/缩放窗口 | `WM_MOVE` / `WM_SIZE` / 滚动 | 重新计算 caret 客户区物理坐标并重设候选窗；组合串内容不变 |
| D 组合中关闭窗口 | `WM_CLOSE` / 程序退出 | 先 `CPS_CANCEL`，再 `DestroyWindow`；否则输入法进程可能残留组合态 |

### 4.1 字符输入与非 IME 路径

IME 只覆盖"经过输入法"的输入；普通 ASCII 字符走 `WM_CHAR`。两条路径必须互斥，否则会双倍上屏。

| 消息 | 处理 | 是否继续派发 |
|---|---|---|
| `WM_CHAR` | 非组合态插入字符；组合态丢弃 | 处理后返回 0，不再 `DefWindowProc` |
| `WM_IME_CHAR` | 丢弃（已由 `GCS_RESULTSTR` 提交） | 返回 0 |
| `WM_IME_COMPOSITION`（含 `GCS_RESULTSTR`） | 提交结果串 | 处理后返回 0，**不调 `DefWindowProc`**，否则系统会再发 `WM_IME_CHAR` |

焦点离开文本控件时必须关闭 IME，否则按字母键会弹出拼音候选窗：

```cpp
ImmAssociateContextEx(hwnd, nullptr, IACE_DEFAULT);   // 文本控件获得焦点
ImmAssociateContextEx(hwnd, nullptr, 0);              // 按钮等非文本控件获得焦点
```

## 5. 与快捷键的关系

- 组合态下**只允许** `Esc`（取消组合）与 `Enter`（提交组合串）；
- 其余按键交给输入法，框架不拦截（否则 "zhong" 会被当成 z/h/o/n/g 快捷键）；
- 全局快捷键（如 `Ctrl+S`）在组合态下不触发，应在 `Composing` 时直接返回。

## 6. 绘制规则

| 元素 | 规则 |
|---|---|
| 组合串 | 正常文字 + 1px 下划线，颜色 `color.text.primary`，下划线 `color.primary` |
| 光标 | 组合态下隐藏（由输入法自带 UI 指示），提交后恢复 |
| 预编辑占位 | 组合串插入位置即光标位置，不额外留空 |

## 7. 验证清单（手工）

| 编号 | 步骤 | 通过标准 |
|---|---|---|
| I01 | 输入 "zhongwen"，不按空格 | 组合串带下划线显示，候选窗贴光标下方 |
| I02 | 选择候选词 | 文本提交，下划线消失，光标在词后 |
| I03 | 组合中按 Esc | 组合串清空，无字符入库 |
| I04 | 组合中点击另一个输入框 | 旧框组合取消，新框获得焦点，无残留 |
| I05 | 组合中拖动窗口 | 候选窗跟随，位置误差 ≤ 2px |
| I06 | 200% DPI 下重复 I01 | 候选窗位置正确，不偏移 |
| I07 | 组合中关闭窗口 | 无崩溃、无残留组合态 |
| I08 | 切换中英文输入法后立即输入 | 正常上屏，无丢字 |

## 7.1 Linux 平台差异（Fcitx5 / IBus / XIM）

| 项 | Windows (IMM32) | Linux (`src/plat/linux/ime_linux.cpp`) |
|---|---|---|
| 适配层级 | 单层 IMM32 | 三级探测：`Fcitx5 D-Bus` → `IBus D-Bus`（Portal 优先）→ `Xlib XIM` |
| 候选窗坐标系 | **窗口客户区物理像素**（不调 `ClientToScreen`） | **屏幕物理像素**（经 `XTranslateCoordinates` 转根窗口坐标） |
| 按键放行 | `WM_KEYDOWN` 走消息链 | 全量按键送 `ProcessKeyEvent`（不拦截 `Ctrl+Space` 切换热键），150ms 超时自动退回防卡死 |
| 失焦 / 禁用 | `ImmNotifyIME(CPS_CANCEL)` + `ImmAssociateContextEx(0)` | `Reset` + `FocusOut` + 强制发 `ImeEnd` 清空组合态 |

## 8. 与其它文档的关系

| 文档 | 关系 |
|---|---|
| 04-文本与输入法 | 本文件是其第 6 节的时序展开 |
| 06-窗口与平台层 | 提供 `WM_IME_*` 与坐标换算 |
| 05-输入焦点 | 焦点变化直接影响场景 B |
| 03-绘制与后端 | 组合串下划线的绘制由 Canvas 提供 |
