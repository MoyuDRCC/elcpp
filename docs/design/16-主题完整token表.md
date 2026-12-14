# 16 主题完整 token 表

> 组件里出现一个字面量颜色或尺寸，L1 换肤就多了一个黑洞。本表是"允许出现的全部常量"。

## 1. 使用规则

| 规则 | 说明 |
|---|---|
| 唯一来源 | 组件必须通过 `Tok::Color("...")` / `Tok::Number("...")` 取值，禁止字面量 |
| 值可引用 | 组件 token 的值可以指向基础 token，只允许一层间接 |
| 未知键即错误 | 主题文件出现表中不存在的键，启动失败并输出键名 |
| 组合 token | `font.base` 这类组合 token 只能被 `Tok::Font` 读取，不能当尺寸用 |
| 新增流程 | 先在本表登记（名称、类型、亮暗值、用途），再改代码与生成脚本 |

## 2. 品牌与语义色

| token | 亮色 | 暗色 | 用途 |
|---|---|---|---|
| `color.primary` | #4E7CF6 | #5B8DEF | 主操作、选中态、焦点 |
| `color.primary.hover` | #6B92F8 | #7BA6F5 | 悬停 |
| `color.primary.active` | #3D66D9 | #4A73D6 | 按下 |
| `color.primary.subtle` | #EDF2FE | #1B2740 | 浅底（标签、选中行） |
| `color.success` | #67C23A | #67C23A | 成功 |
| `color.success.subtle` | #F0F9EB | #1E2B16 | 成功浅底 |
| `color.warning` | #E6A23C | #E6A23C | 警告 |
| `color.warning.subtle` | #FDF6EC | #2E2417 | 警告浅底 |
| `color.danger` | #F56C6C | #F56C6C | 危险、错误 |
| `color.danger.subtle` | #FEF0F0 | #2E1A1A | 危险浅底 |
| `color.info` | #909399 | #A3A6AD | 中性提示 |

## 3. 文字

| token | 亮色 | 暗色 | 用途 |
|---|---|---|---|
| `color.text.primary` | #303133 | #E5EAF3 | 标题、正文强调 |
| `color.text.regular` | #606266 | #CFD3DC | 正文 |
| `color.text.secondary` | #909399 | #A3A6AD | 辅助说明 |
| `color.text.placeholder` | #A8ABB2 | #8D9095 | 占位符 |
| `color.text.disabled` | #C0C4CC | #6C6E72 | 禁用 |
| `color.text.onPrimary` | #FFFFFF | #FFFFFF | 主色底上的文字 |
| `color.text.link` | `color.primary` | `color.primary` | 链接 |

## 4. 背景与边框

| token | 亮色 | 暗色 | 用途 |
|---|---|---|---|
| `color.bg.page` | #F5F7FA | #141414 | 页面底 |
| `color.bg.card` | #FFFFFF | #1D1E1F | 卡片、输入框、弹层 |
| `color.bg.hover` | #F5F7FA | #262727 | 悬停底 |
| `color.bg.active` | #EBEEF5 | #2B2B2B | 按下底 |
| `color.mask` | #00000066 | #00000099 | 模态遮罩 |
| `color.border.base` | #DCDFE6 | #414243 | 常规边框 |
| `color.border.light` | #E4E7ED | #333333 | 分割线、表格线 |
| `color.border.lighter` | #EBEEF5 | #2B2B2B | 极浅分隔 |
| `color.border.focus` | `color.primary` | `color.primary` | 聚焦边框 |
| `color.selection.bg` | #CCE0FF | #2A3F66 | 文本选区 |
| `color.composition.underline` | `color.primary` | `color.primary` | 输入法组合串下划线 |

## 5. 尺寸与间距

| token | 值 | 用途 |
|---|---|---|
| `space.xs` | 4 | 紧凑间距 |
| `space.sm` | 8 | 默认间距 |
| `space.md` | 12 | 表单项间距 |
| `space.lg` | 16 | 区块间距 |
| `space.xl` | 24 | 页面边距 |
| `radius.sm` | 2 | 标签、小控件 |
| `radius.md` | 4 | 按钮、输入框 |
| `radius.lg` | 6 | 卡片、对话框 |
| `radius.round` | 999 | 胶囊、头像 |
| `control.height.sm` | 24 | 小号控件 |
| `control.height.md` | 32 | 默认控件 |
| `control.height.lg` | 40 | 大号控件 |
| `control.padding.x.sm` | 8 | 小号控件内边距 |
| `control.padding.x.md` | 12 | 默认内边距 |
| `control.padding.x.lg` | 16 | 大号控件内边距 |
| `icon.sm` | 16 | 行内图标 |
| `icon.md` | 20 | 默认图标 |
| `icon.lg` | 24 | 大图标 |
| `border.width` | 1 | 描边宽度 |
| `focus.ring.width` | 2 | 焦点环外扩 |

## 6. 字体

| token | 值 | 用途 |
|---|---|---|
| `font.family.base` | Microsoft YaHei UI | 界面字体 |
| `font.family.mono` | Cascadia Mono | 代码、数字对齐 |
| `font.mono` | `font.family.mono` 复合 | 等宽字体整体（字号/行高同 `font.base`） |
| `font.size.xs` | 12 | 辅助文字 |
| `font.size.sm` | 13 | 次要文字 |
| `font.size.base` | 14 | 正文 |
| `font.size.lg` | 16 | 小标题 |
| `font.size.xl` | 20 | 标题 |
| `font.weight.normal` | 400 | 正文 |
| `font.weight.medium` | 500 | 强调 |
| `font.weight.semibold` | 600 | 标题 |
| `font.lineHeight.sm` | 20 | 小字号行高 |
| `font.lineHeight.base` | 22 | 正文行高 |
| `font.lineHeight.lg` | 24 | 大字号行高 |
| `font.base` | 组合：family.base + size.base + weight.normal | 正文默认 |
| `text.antialias` | `clearType`（亮）/ `grayscale`（暗） | 文本抗锯齿策略，见 03 §8 |

## 7. 动效与层级

| token | 值 | 用途 |
|---|---|---|
| `motion.fast` | 120 ms | 悬停、按下 |
| `motion.base` | 200 ms | 弹层、展开 |
| `motion.slow` | 300 ms | 页面切换 |
| `motion.easing.standard` | (0.4, 0, 0.2, 1) | 常规过渡 |
| `motion.easing.enter` | (0, 0, 0.2, 1) | 弹层出现 |
| `motion.easing.exit` | (0.4, 0, 1, 1) | 弹层消失 |
| `z.dropdown` | 1000 | 下拉、Popover |
| `z.overlay` | 2000 | 遮罩 |
| `z.dialog` | 2100 | 对话框 |
| `z.message` | 3000 | 全局提示 |
| `z.tooltip` | 3100 | 提示气泡 |

## 8. 组件 token

### 8.1 Button / Link

| token | 值 |
|---|---|
| `button.height.sm` | `control.height.sm` |
| `button.height.md` | `control.height.md` |
| `button.height.lg` | `control.height.lg` |
| `button.padding.x` | 16 |
| `button.min.width` | 64 |
| `button.radius` | `radius.md` |
| `button.gap` | 6（图标与文字） |
| `link.underline.onHover` | 1（布尔） |

### 8.2 Input / TextArea

| token | 值 |
|---|---|
| `input.height` | `control.height.md` |
| `input.padding.x` | 12 |
| `input.radius` | `radius.md` |
| `input.border.width` | `border.width` |
| `input.border.width.focus` | 1.5 |
| `input.textarea.minHeight` | 72 |

### 8.3 Checkbox / Radio / Switch

| token | 值 |
|---|---|
| `checkbox.size` | 14 |
| `checkbox.radius` | `radius.sm` |
| `checkbox.gap` | 8 |
| `radio.size` | 14 |
| `switch.width` | 40 |
| `switch.height` | 20 |
| `switch.knob` | 16 |

### 8.4 Select

| token | 值 |
|---|---|
| `select.dropdown.maxHeight` | 240 |
| `select.option.height` | 32 |
| `select.option.padding.x` | 12 |
| `select.tag.gap` | 4 |

### 8.5 Form

| token | 值 |
|---|---|
| `form.label.width` | 88 |
| `form.label.gap` | 8 |
| `form.item.gap` | 16 |
| `form.error.fontSize` | `font.size.xs` |

### 8.6 Table

| token | 值 |
|---|---|
| `table.header.height` | 36 |
| `table.row.height` | 36 |
| `table.cell.padding.x` | 12 |
| `table.stripe` | `color.bg.page` |
| `table.border` | `color.border.light` |

### 8.7 Dialog / Tooltip / Message

| token | 亮色 | 暗色 |
|---|---|---|
| `dialog.width` | 420 | 同 |
| `dialog.padding` | 20 | 同 |
| `dialog.title.height` | 44 | 同 |
| `tooltip.padding` | 8 | 同 |
| `tooltip.radius` | `radius.sm` | 同 |
| `tooltip.bg` | #303133 | #E5EAF3 |
| `tooltip.text` | #FFFFFF | #141414 |
| `message.padding` | 12 | 同 |
| `message.gap` | 8 | 同 |
| `message.duration` | 3000 | 同 |

### 8.8 展示类

| token | 值 |
|---|---|
| `tag.height` | 20 |
| `tag.padding.x` | 6 |
| `tag.radius` | `radius.sm` |
| `badge.size` | 16 |
| `card.padding` | 16 |
| `card.radius` | `radius.lg` |
| `slider.track.height` | 4 |
| `slider.thumb.size` | 14 |

### 8.9 Pagination

| token | 值 |
|---|---|
| `pagination.item.size` | 32（页码项高与最小宽） |
| `pagination.item.gap` | 6（页码项间距） |

### 8.10 CodeBlock（代码块）

代码高亮另有独立调色板 `CodeTheme`（内置 `vs` / `vs-dark`，见 08 §5.9），不占用 UI token：
UI token 只描述界面本身的颜色，代码块底色与语法色由高亮主题决定，两者互不牵制。

| 项目 | 亮色 | 暗色 | 用途 |
|---|---|---|---|
| `vs` / `vs-dark` 背景 | #FFFFFF | #1E1E1E | 代码块底色（`framed = true` 时） |
| 关键字 | #0000FF | #569CD6 | if / return / const… |
| 类型 | #2B91AF | #4EC9B0 | int / std / TokenId… |
| 字符串 | #A31515 | #CE9178 | 字符串与字符 |
| 数字 | #098658 | #B5CEA8 | 数字字面量 |
| 注释 | #008000 | #6A9955 | 注释与行号 |
| 预处理 | #808080 | #C586C0 | #include / #define |

新增配色：填一张 `CodeTheme` 并 `RegisterCodeTheme`，同名覆盖；不指定 `theme` 时按界面亮暗自动取 `vs` / `vs-dark`。

### 8.11 新增组件的 token 映射原则

22 个必备之外的组件（见 08 §1.1、21）不携带自己的 token 条目，视觉一律由既有 token 组合得到：

| 场景 | 复用 token | 说明 |
|---|---|---|
| 输入类选择器与触发器（InputNumber / Autocomplete / Mention / InputTag / TreeSelect / Cascader / DatePicker / TimePicker / ColorPicker） | `input.height`、`input.padding.x`、`input.radius`、`input.border.width`、`input.border.width.focus` | 触发器与 Input 同外观；`ControlSize` 三档映射 `control.height.*` |
| 面板行与面板高度（Select / Cascader / Autocomplete / Mention / TreeSelect） | `select.dropdown.maxHeight`、`select.option.height`、`select.option.padding.x`、`select.tag.gap` | 行高统一决定虚拟化阈值与滚动步长 |
| 浮层（Popover / Popconfirm / Tooltip / Dropdown / ContextMenu / Notification / Tour / ColorPicker 面板） | `tooltip.padding`、`tooltip.radius`、`tooltip.bg`、`tooltip.text`、`popover.maxWidth`、`z.dropdown` / `z.tooltip` / `z.message` / `z.overlay` / `z.dialog` | 卡片底 + 描边 + 柔和阴影沿用浮层视觉，层级只取 z token |
| 数据展示（Table / Tree / Descriptions / Timeline / Statistic / Calendar / Transfer / VirtualList） | `table.header.height`、`table.row.height`、`table.cell.padding.x`、`table.border`、`table.stripe` | 行高一套；VirtualList 的缺省行高也取 `table.row.height` |
| 间距、圆角、字号 | `space.xs/sm/md/lg/xl`、`radius.sm/md/lg/round`、`font.size.xs/sm/base/lg/xl`、`font.lineHeight.*`、`font.base`、`font.mono` | 组件内不出现间距与字号常量 |
| 语义色 | `color.primary` 及其 `.hover` / `.active` / `.subtle`、`color.success` / `color.warning` / `color.danger` / `color.info`、`color.text.*`、`color.bg.*`、`color.border.*`、`color.mask` | 状态、告警、占位、遮罩与文字层 |
| 控件尺寸与焦点 | `control.height.sm/md/lg`、`control.padding.x.*`、`icon.sm/md/lg`、`border.width`、`focus.ring.width` | 尺寸档与焦点环的唯一来源 |
| 动效 | `motion.fast`、`motion.base`、`motion.slow`、`motion.easing.standard` / `.enter` / `.exit` | 展开、弹层、轮播切换与骨架扫光 |

取值约定：

| 约定 | 内容 |
|---|---|
| 哨兵值 | Props 里 `<=0` / `<0` 的尺寸字段表示"取 token 缺省"；`Color` 的 alpha 为 0 表示"未设置"，此时取 `type` 推出的语义色或 token 缺省 |
| 组合而非扩展 | 组件级差异用上表的组合表达（行高取 `control.height.*`、内边距取 `space.*`），不改 token 表 |
| 候选登记 | 确有必要独立的组件级 token 在 21 §10.3 登记为候选，评审通过后再按 §1 的新增流程进本表 |

## 9. 字符串 token（图标名）

图标通过名称查找，名称本身也是 token，便于整体替换图标集。

| token | 默认名 | 用途 |
|---|---|---|
| `icon.check` | check | 复选框选中 |
| `icon.minus` | minus | 半选、折叠 |
| `icon.close` | close | 关闭、清除 |
| `icon.search` | search | 搜索框 |
| `icon.chevron-left` | chevron-left | 上一页、返回 |
| `icon.chevron-down` | chevron-down | 下拉、展开 |
| `icon.chevron-right` | chevron-right | 折叠、面包屑分隔 |
| `icon.chevron-up` | chevron-up | 收起 |
| `icon.plus` | plus | 新增 |
| `icon.success` | check-circle | 成功提示 |
| `icon.warning` | warning | 警告提示 |
| `icon.error` | error | 错误提示 |
| `icon.info` | info | 中性提示 |
| `icon.loading` | loading | 加载指示 |

## 10. 校验规则

```
tools/gen_tokens 在生成 tokens.h 时执行三项检查：
1. token 名用点分小写段；段内多词用 camelCase（如 `font.lineHeight.base`、`color.text.onPrimary`）；图标名允许连字符（如 `icon.chevron-down`），因为它是字符串值而不是数值 token
2. 组件 token 引用的基础 token 必须存在（一层间接，不允许链式）
3. 亮/暗两套必须键集完全一致（缺一个就报错）
```

另外，代码评审时检查：组件实现文件中不得出现 `#RRGGBB` 字面量与裸数字（除 0/1/2 这类结构性常量）。

## 11. 相关文档

| 文档 | 关系 |
|---|---|
| 07-主题与样式 | 定义 token 的类型、解析、四级覆盖与热重载 |
| 08-组件规范 | 组件视觉描述引用本表名称 |
| 17-组件详规 | 其余 11 个组件的 token 引用 |
| 14-模板注册约定 | 模板通过 `Tok::*` 取值，不自行计算颜色 |
