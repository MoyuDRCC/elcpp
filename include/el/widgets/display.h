// 展示类组件：Link / Tag / Badge / Divider / Space / Card / GridRow / Col（17 §2、§4–§9）。
// 全部是"函数 + Props"：视觉走 token，逻辑只碰 VisualBase 与 EmitSpec。
#pragma once

#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <functional>
#include <initializer_list>
#include <string>

namespace el::ui {

// ---- Link（17 §2）----
// 下划线时机：Always 常显 / Hover 悬停 / Never 不画（underlineOnHover 为假时等价 Never）
enum class LinkUnderline : uint8_t { Always, Hover, Never };

struct LinkProps {
    std::wstring_view text;
    int type = 0;                    // 0 Default / 1 Primary / 2 Danger / 3 Success / 4 Warning / 5 Info
    bool disabled = false;
    bool underlineOnHover = true;
    std::function<void()> onClick;
    std::wstring_view iconName{};    // 前置（iconRight 时为后置）图标名
    bool iconRight = false;
    LinkUnderline underline = LinkUnderline::Hover;
    std::wstring_view href{};        // 非空且无 onClick 时，点击交给平台 openUrl
};
void Link(const LinkProps& props, Modifier m = {});

// ---- Tag（17 §4）----
enum class TagEffect : uint8_t { Light, Dark, Plain };

struct TagProps {
    std::wstring_view text;
    int type = 0;                    // 0 Default 1 Success 2 Warning 3 Danger 4 Info(Primary)
    bool closable = false;
    std::function<void()> onClose;
    TagEffect effect = TagEffect::Light;  // Light 浅底 / Dark 实心 / Plain 透明边框
    bool round = false;                   // 胶囊圆角
    Color color{ 0u };                    // alpha>0 时作主色，替代 type 推出的主色（底色 0.12、文字实色）
    ControlSize size = ControlSize::Md;   // 高度按 tag.height 的 0.8 / 1 / 1.2 倍
    bool bordered = true;                 // 1px 描边
    bool hit = false;                     // 无关闭按钮时也参与命中（配合 onClick 整块可点）
    std::function<void()> onClick;
    std::wstring_view iconName{};         // 前置图标
};
void Tag(const TagProps& props, Modifier m = {});

// ---- Badge（17 §5）----
// child 是被标注的元素；角标叠在它右上角，不参与布局
struct BadgeProps {
    int count = 0;
    int max = 99;
    bool dot = false;
    Slot child;
    int type = 0;                    // 0 Danger(默认红点) / 1 Primary / 2 Success / 3 Warning / 4 Info
    std::wstring_view value{};       // 非空时覆盖 count 数字（如 L"New" / L"Hot"）
    bool hidden = false;             // 为真时完全不画角标
    bool showZero = false;           // 计数为 0 时仍显示（"0"）
    Point offset;                    // 角标平移：正值向右/向下
    Color color{ 0u };               // alpha>0 时替代 type 推出的底色
    Slot content;                    // 自定义角标内容，非空时替代数字
};
void Badge(const BadgeProps& props, Modifier m = {});

// ---- Divider（17 §6）----
enum class DividerPosition : uint8_t { Center, Left, Right };
// 线型：实线 / 虚线 / 点线（横竖通用）
enum class BorderStyle : uint8_t { Solid, Dashed, Dotted };

struct DividerProps {
    Orientation orientation = Orientation::Horizontal;
    std::wstring_view text;          // 仅水平可用
    DividerPosition contentPosition = DividerPosition::Center;
    bool dashed = false;             // 兼容写法：等价 borderStyle = Dashed
    BorderStyle borderStyle = BorderStyle::Solid;
};
void Divider(const DividerProps& props, Modifier m = {});

// ---- Space（17 §7）----
// 纯间距容器：子项之间插入 size，两侧不加 padding
struct SpaceProps {
    Orientation direction = Orientation::Horizontal;
    TokenId size = Tk::kSpaceSm;
    bool wrap = false;
    Align alignment = Align::Center; // 交叉轴对齐；容器在交叉轴只取最大子项，不拉伸
    bool fill = false;               // 主轴吃满容器，子项按 fillRatio 分配（多子项重载生效）
    float fillRatio = 1.f;           // fill 时每个子项的主轴权重
    Slot spacer;                     // 相邻子项之间的自定义分隔（多子项重载生效）
};
void Space(const SpaceProps& props, Modifier m = {}, Slot content = {});
// 多子项：按顺序排布，相邻项之间插入 spacer；fill 时每项套一层等权占位盒
void Space(const SpaceProps& props, Modifier m, std::initializer_list<Slot> items);

// ---- Card（17 §8）----
// 阴影时机：Always 常驻 / Hover 悬停显现 / Never 无（shadow = false 等价 Never）
enum class ShadowMode : uint8_t { Always, Hover, Never };

struct CardProps {
    std::wstring_view title;
    Slot extra;                      // 右上角操作区
    bool shadow = true;
    bool hoverable = false;
    float padding = -1.f;            // <0 表示取 card.padding
    Slot footer;                     // 底部操作区：上方 1px 分隔线 + 内边距，内容靠右；为空不占位
    Slot header;                     // 自定义头部：非空时替代 title + extra
    ShadowMode shadowMode = ShadowMode::Always;
};
void Card(const CardProps& props, Modifier m = {}, Slot content = {});

// ---- 24 栅格：GridRow / Col（17 §9）----
// 行名不能叫 Row：primitives 已占用。
// 列宽 = grow 权重（权重即 span），offset 用前置占位表达。
// 折行：核心布局在 wrap 模式下行内不再分配 grow（11 §3.1 L16），所以默认不折行；
// 需要"span 之和超 24 折行"时由调用方加 Modifier.wrapItems(true)。
struct GridRowProps {
    float gutter = 0.f;
    Align align = Align::Start;
    Justify justify = Justify::Start;  // 主轴对齐，转发到 Row 的 justifyContent
};
void GridRow(const GridRowProps& props, Modifier m = {}, Slot content = {});

struct ColProps {
    int span = 24;                   // 1..24，作为 grow 权重
    int offset = 0;                  // 左侧占位列数
};
void Col(const ColProps& props, Modifier m = {}, Slot content = {});

// ---- Empty 空状态 ----
struct EmptyProps {
    std::wstring_view description = L"暂无数据";
    std::wstring_view iconName = L"inbox";
    float imageSize = 52.f;
    Slot image;                      // 自定义占位图：非空时替代图标徽章
};
void Empty(const EmptyProps& props, Modifier m = {}, Slot footer = {});

// ---- TextShimmer 高光扫过文本（AI 思考/工具运行状态行，active=false 时严格 0 出帧）----
struct TextShimmerProps {
    std::wstring_view text;
    bool active = true;              // false 时退化为普通静态文本（0 CPU）
    float fontSize = 0.f;            // <= 0 取 theme.font.size.sm
    int weight = 500;
    Color baseColor{ 0u };           // alpha == 0 取 color.text.secondary
    Color highlightColor{ 0u };      // alpha == 0 取 color.primary / 亮白混合
    int periodMs = 1500;             // 单次扫光周期（毫秒）
    float bandWidth = 0.32f;         // 高光带宽占文本宽比例（0.15..0.6）
    bool ellipsis = true;
};
void TextShimmer(const TextShimmerProps& props, Modifier m = {});

}  // namespace el::ui
