// 弹层与提示：Dialog / Drawer / Tooltip / Popover / Loading / MessageBox / Message / MessageStack（08 §5.4、§5.7，17 §11）。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// ---- 对话框 ----
struct DialogProps {
    std::wstring_view title;
    float width = -1.f;              // <0 取 dialog.width
    bool modal = true;
    bool closeOnEsc = true;
    std::function<void()> onClose;
    bool showClose = true;           // 右上角关闭按钮
    bool center = false;             // 标题与底部对齐居中
    // 自定义标题区：非空时整块替代默认的"标题 + 关闭按钮"，
    // 关闭按钮改由调用方在 header 内自行摆放（与 el-dialog 的 #header 插槽等价）
    Slot header;
    bool headerDivider = true;       // 自定义标题区下方的 1px 分隔线
    // ---- 交互增强 ----
    bool closeOnClickModal = false;  // 点击遮罩关闭（与关闭按钮同一条路径）
    std::function<bool()> beforeClose;  // 返回 false 阻止关闭：关闭按钮 / Esc / 点遮罩都先问它
    bool draggable = false;          // 按住标题区拖动对话框，越界时限制在窗口内
    // ---- 形态与过渡 ----
    bool fullscreen = false;         // 铺满窗口，圆角与阴影让位，正文区自己滚动
    bool alignCenter = true;         // 垂直居中；为假时贴窗口上沿并下移 top（默认保持原有摆放）
    float top = 0.f;                 // alignCenter 为假时距窗口上沿的间距
    int openDelay = 0;               // 打开前的延时（毫秒），延时结束后才开始进场过渡
    int closeDelay = 0;              // 关闭前的延时（毫秒），延时结束后才开始退场过渡
    // 为真：open 落下立即卸载内容（跳过延时与退场过渡）；为假：播完退场过渡再卸载
    bool destroyOnClose = false;
    TokenId closeIcon = Tk::kIconClose;  // 右上角关闭图标 token
    // 标题区插槽：只替换标题文字，关闭按钮与分隔线保持默认（与 header 的整块替代区分）
    Slot titleContent;
    // ---- 完善扩展 ----
    std::wstring_view closeIconName{};   // 非空时以自定义内置图标名覆盖 closeIcon
    bool overflow = false;               // draggable 时允许部分拖出窗口边缘（仍保留标题栏可抓回）
    bool autoFocus = true;               // 模态打开时自动聚焦首个可聚焦控件，关闭后归还焦点
    float maxBodyHeight = -1.f;          // 非全屏正文最大高度；<0 自动按视口余量限高并启用内部滚动，0 不限
    float radius = -1.f;                 // 非全屏圆角；<0 优先取主题 dialog.radius 覆写，否则回退 radius.lg
    int titleWeight = 0;                 // 标题字重；<=0 跟随主题 font.weight.semibold
    std::function<void()> onOpen;        // 开始挂载显示时回调
    std::function<void()> onOpened;      // 进场动画完成后回调
    std::function<void()> onClosed;      // 退场动画完成彻底卸载后回调
};

// open=false 时先播退场过渡再卸载；内容为对话框主体
void Dialog(const DialogProps& props, Slot content, bool open);
void Dialog(const DialogProps& props, Slot content, bool open, Slot footer);

// ---- Drawer 抽屉 ----
enum class DrawerDirection : uint8_t { Right, Left, Top, Bottom };

struct DrawerProps {
    std::wstring_view title;
    DrawerDirection direction = DrawerDirection::Right;
    float size = 380.f;              // Right/Left 为宽，Top/Bottom 为高
    bool modal = true;
    bool showClose = true;
    bool closeOnClickModal = true;
    bool closeOnEsc = true;
    std::function<void()> onClose;
    // ---- 增强 ----
    bool withHeader = true;          // 为假时不画标题栏，内容直接铺满
    bool resizable = false;          // 四向抽屉均可拖内边缘改尺寸（左右改宽、上下改高），props.size 只作初值
    float minSize = 0.f;             // 拖尺寸下限，0 取 220（水平）/ 160（竖直）
    float maxSize = 0.f;             // 拖尺寸上限，0 取「窗宽或窗高 - 40」
    bool destroyOnClose = false;     // 为真：open 落下立即卸载内容（跳过滑出过渡）
    TokenId closeIcon = Tk::kIconClose;
    // ---- 完善扩展 ----
    std::wstring_view closeIconName{};   // 非空时覆盖 closeIcon
    std::function<bool()> beforeClose;   // 关闭前拦截：返回 false 阻止本次关闭
    Slot header;                         // 自定义标题区（整块替代默认标题 + 关闭按钮）
    bool headerDivider = true;           // 自定义 header 下方的 1px 分隔线
    Slot titleContent;                   // 标题文字插槽（保留关闭按钮）
    int titleWeight = 0;                 // 标题字重；<=0 跟随主题 font.weight.semibold
    int openDelay = 0;                   // 打开延时（毫秒）
    int closeDelay = 0;                  // 关闭延时（毫秒）
    bool autoFocus = true;               // 模态打开时自动聚焦，关闭后归还焦点
    std::function<void(float)> onResizeStart;
    std::function<void(float)> onResize;
    std::function<void(float)> onResizeEnd;
    std::function<void()> onOpen;
    std::function<void()> onOpened;
    std::function<void()> onClosed;
};

// 打开时从对应视口边滑入，关闭时滑出后再卸载
void Drawer(const DrawerProps& props, Slot content, bool open, Slot footer = {});

// ---- 文字提示 ----
enum class TooltipEffect : uint8_t { Dark, Light };   // 深色气泡 / 浅色气泡（与 el-tooltip 的 effect 对应）

struct TooltipProps {
    std::wstring_view text;
    Placement placement = Placement::AboveCenter;  // 默认上方居中，越界自动翻转
    bool disabled = false;                         // 为真时完全不探测指针，也不弹提示
    // ---- 增强 ----
    const bool* open = nullptr;                    // 非空为受控：显示与否以它为准（指针须在组件存活期内有效）
    std::function<void(bool)> onOpenChange;        // 每次开合请求都回调，受控时由调用方落地
    int showAfter = -1;                            // 悬停多久后显示（毫秒），<0 取 300
    int hideAfter = -1;                            // 离开多久后收起（毫秒），<0 取 0（enterable 时取 180ms 穿行宽限）
    bool triggerFocus = false;                     // 键盘聚焦时同样显示（默认只响应悬停）
    bool enterable = false;                        // 指针可移入提示内容而不收起
    bool showArrow = true;                         // 画指向触发器的小三角
    TooltipEffect effect = TooltipEffect::Dark;    // 深色气泡（默认）/ 浅色气泡
    float maxWidth = -1.f;                         // >0 时按该宽度换行
    Point offset{};                                // 放置后的微调偏移
    std::function<bool()> onBeforeShow;            // 返回 false 取消本次显示
    std::function<void()> onShow;
    std::function<void()> onHide;
    // ---- 完善扩展 ----
    Slot content;                                  // 自定义富内容插槽：非空时替代纯文本 text
};

// 悬停 300ms 后显示，不进焦点链
void Tooltip(const TooltipProps& props, Slot child);

// ---- 气泡卡片 ----
enum class PopoverTrigger : uint8_t { Click, Hover, Focus, ContextMenu };

// 同组悬停气泡卡片协调器：共享首次悬停延迟（warm 热切换）、组内互斥立即关闭旧卡，并自动回收已卸载行
class HoverCardGroup {
public:
    enum class PointerZone : uint8_t { Outside, List, Card };

    bool isWarm() const noexcept;
    void enterList() noexcept;
    void leaveList() noexcept;
    void setPanelHovered(uint64_t owner, bool hovered) noexcept;
    void shown(uint64_t owner, std::function<void()> dismiss, std::function<bool()> alive);
    void release(uint64_t owner) noexcept;
    void dismissActive();
    void reset() noexcept;

private:
    struct ActiveEntry {
        uint64_t owner = 0;
        std::function<void()> dismiss;
        std::function<bool()> alive;
    };
    void pruneDead() const noexcept;

    PointerZone pointer_ = PointerZone::Outside;
    mutable bool warm_ = false;
    mutable std::optional<ActiveEntry> active_;
};

// 为分组悬浮卡的列表容器绑定指针进出监听（不消费事件，不影响子节点交互）
EventFn makeHoverCardListHandler(std::shared_ptr<HoverCardGroup> group);

struct PopoverProps {
    std::wstring_view title;
    Placement placement = Placement::BelowStart;   // 默认下方左对齐，越界自动翻转
    float width = -1.f;                            // >0 固定宽度
    PopoverTrigger trigger = PopoverTrigger::Click;  // Hover：指针进入 150ms 弹出、离开 200ms 收起
    // ---- 增强 ----
    const bool* open = nullptr;                    // 非空为受控（指针须在组件存活期内有效）
    std::function<void(bool)> onOpenChange;
    int showAfter = -1;                            // <0 取 150（Hover）/ 0（Click、Focus、ContextMenu）
    int hideAfter = -1;                            // <0 取 200（Hover）/ 0（Click、Focus、ContextMenu）
    bool showArrow = true;
    bool autoClose = true;                         // 点击外部关闭（Click / ContextMenu 触发时生效）
    float maxWidth = -1.f;                         // width 未指定时的宽度上限，<0 取 popover.maxWidth
    Point offset{};
    std::function<bool()> onBeforeShow;
    std::function<void()> onShow;
    std::function<void()> onHide;
    // 面板打开时交付一次 hide 句柄（命令式关闭）
    std::function<void(std::function<void()>)> onReady;
    // ---- 完善扩展 ----
    bool disabled = false;                         // 为真时不弹面板，触发器照常工作
    TooltipEffect effect = TooltipEffect::Light;   // Light 浅色卡片（默认）/ Dark 深色气泡
    float paddingX = -1.f;                         // >=0 时覆盖默认水平内边距
    float paddingY = -1.f;                         // >=0 时覆盖默认垂直内边距
    float anchorMargin = -1.f;                     // >=0 时覆盖面板距锚点的间距
    bool showBorder = true;                        // 为假时不绘制外描边（纯投影悬浮卡片）
    bool autoFocus = false;                        // 为真时打开后自动聚焦卡片内首个可聚焦控件，关闭时归还焦点
    bool animate = true;                           // 为假时跳过弹簧缩放与退场过渡（干脆现隐）
    Color customBg{ 0u };                          // alpha > 0 时优先作为表面底色
    float radius = -1.f;                           // >=0 时覆盖默认圆角（<0 取 radius.lg）
    bool menuSurface = false;                      // 为真时复用菜单毛玻璃表面与阴影发丝线
    std::function<void(bool)> onPanelHoverChange;  // Hover 触发时通知指针进出弹框面板
    std::shared_ptr<HoverCardGroup> group;         // 非空时加入同组悬浮卡协调（共享热态延迟与互斥切换）
};

// Click / ContextMenu：点击或右键触发，点击外部 / Esc 关闭；Hover：悬停触发，触发器与面板自身进出都会续期
void Popover(const PopoverProps& props, Slot trigger, Slot content);
// 矩形锚点受控重载：直接锚定窗口客户区逻辑矩形（如编辑器光标/悬停词位置），复用同一套翻转/点击外部关闭/阴影管线
void Popover(const PopoverProps& props, Rect anchorRect, Slot content);

// ---- Loading 加载遮罩（等价 v-loading / 全屏 loading）----
struct LoadingProps {
    std::wstring_view text;
    bool lock = true;                // 遮罩吞掉指针 / 滚轮 / 键盘事件并置子树 inert，防止误操作
    bool spinner = true;             // 只变暗、不画转圈时置 false
    float size = -1.f;               // 转圈直径，<0 取 32
    float radius = 0.f;              // 区域遮罩的圆角，跟随被覆盖块的圆角
    Color mask{ 0u };                // alpha 为 0 时按亮暗主题取默认遮罩
    // ---- 增强 ----
    std::wstring_view spinnerName{};  // 自定义 spinner 图标名（内置 SVG 名称），空则画转圈弧线
    float spinnerSize = -1.f;         // spinner 直径，<0 取 size
    Color spinnerColor{ 0u };         // alpha 为 0 时取 color.primary
    std::function<void()> onClosed;   // loading 退场完成后回调一次
};

// 区域遮罩：包住 content，loading 为真时在其上盖一层遮罩（等价 v-loading 绑定容器）
void Loading(const LoadingProps& props, Slot content, bool loading);
// 全屏遮罩：覆盖整个窗口（等价 v-loading.fullscreen）
void Loading(const LoadingProps& props, bool loading);

// ---- MessageBox 消息框（等价 ElMessageBox 的 alert / confirm / prompt）----
enum class MessageBoxKind : uint8_t { Alert, Confirm, Prompt };
enum class MessageBoxType : uint8_t { Info, Success, Warning, Error, Primary };
enum class MessageBoxInputType : uint8_t { Text, Password, Textarea };

struct MessageBoxProps {
    std::wstring_view title{};       // 为空时取 locale().promptTitle
    std::wstring_view message;
    MessageBoxKind kind = MessageBoxKind::Confirm;
    MessageBoxType type = MessageBoxType::Warning;
    std::wstring_view confirmText{}; // 为空时取 locale().confirm
    std::wstring_view cancelText{};  // 为空时取 locale().cancel
    bool danger = false;             // 确认按钮危险色（删除类操作）
    bool showClose = true;
    bool closeOnClickModal = false;
    bool closeOnPressEscape = true;
    // Prompt 专用：受控输入
    std::wstring_view inputValue;
    std::wstring_view inputPlaceholder;
    std::function<void(std::wstring)> onInputChange;
    std::function<void(std::wstring_view)> onConfirm;   // Prompt 回传输入内容
    std::function<void()> onCancel;
    // ---- 增强 ----
    std::function<bool(std::wstring_view)> inputValidator;  // Prompt 确认前校验，返回 false 则不关闭
    std::wstring_view inputErrorMessage{};                  // 校验失败默认文案；为空取 locale().invalidInput
    bool distinguishCancelAndClose = false;                 // 为真时关闭按钮 / Esc / 点遮罩走 onClose
    std::function<void()> onClose;
    MessageBoxInputType inputType = MessageBoxInputType::Text;  // 输入框形态
    std::wstring_view inputPattern{};        // 非空时按 ECMAScript 正则校验，不匹配则不关闭
    bool showInput = false;                  // 非 Prompt 也显示输入框（仍回传 onConfirm）
    bool draggable = false;                  // 按住标题区拖动，越界钳制在窗口内
    bool center = false;                     // 正文与底部按钮居中
    ButtonType confirmButtonType = ButtonType::Primary;  // 确认按钮类型（danger 为真时强制危险色）
    ButtonType cancelButtonType = ButtonType::Default;
    ControlSize buttonSize = ControlSize::Md;            // 底部按钮尺寸档
    std::function<bool(std::wstring_view)> beforeClose;  // 参数为 confirm / cancel / close，返回 false 阻止本次关闭
    TokenId closeIcon = Tk::kIconClose;                  // 右上角关闭图标 token
    // ---- 完善扩展 ----
    std::wstring_view closeIconName{};       // 非空时覆盖 closeIcon
    std::wstring_view iconName{};            // 非空时覆盖状态图标
    bool hideIcon = false;                   // 隐藏标题前置状态图标
    bool showConfirmButton = true;
    bool showCancelButton = true;            // Alert 模式默认仍隐藏取消按钮
    bool confirmButtonLoading = false;       // 确认按钮加载态（异步提交防重复点击）
    bool cancelButtonLoading = false;
    bool autofocus = true;                   // 打开自动聚焦（Prompt 聚焦输入框），关闭归还焦点
    bool overflow = false;                   // draggable 时允许部分拖出窗口
    Slot messageContent;                     // 自定义正文插槽：非空时替代纯文本 message
    // 动态校验器：返回空串表示通过，返回非空串直接作为错误文案显示（优先级高于 inputValidator）
    std::function<std::wstring(std::wstring_view)> inputValidatorMessage;
    std::function<void()> onOpen;
    std::function<void()> onOpened;
    std::function<void()> onClosed;
};

// 打开时居中弹出；取消走 onCancel，确认按钮走 onConfirm；
// distinguishCancelAndClose 为真时，关闭按钮 / Esc / 点遮罩改走 onClose；
// Alert 模式下若未传 onCancel / onClose，关闭出口自动回退到 onConfirm 避免无法关闭
void MessageBox(const MessageBoxProps& props, bool open);

// 三个包装：只预设 kind 与按钮组合，回调语义与 MessageBox 一致
void MessageBoxAlert(const MessageBoxProps& props, bool open);
void MessageBoxConfirm(const MessageBoxProps& props, bool open);
void MessageBoxPrompt(const MessageBoxProps& props, bool open);

// ---- Message 顶部/角落轻提示 ----
enum class MessageType : uint8_t { Info = 0, Success = 1, Warning = 2, Error = 3, Primary = 4, Auto = 255 };
enum class MessagePosition : uint8_t { Top, TopRight, TopLeft, Bottom, BottomRight, BottomLeft };

struct MessageProps {
    int type = 0;                    // 兼容写法：0 信息 / 1 成功 / 2 警告 / 3 危险 / 4 主要
    std::wstring_view content;
    int duration = -1;               // <0 取 message.duration；0 不自动关闭
    bool closable = false;
    std::function<void()> onClose;
    // ---- 增强 ----
    MessagePosition position = MessagePosition::Top;
    bool plain = false;              // 朴素样式：卡片底 + 常规描边，正文取类型色
    std::wstring_view iconName{};    // 非空时替代类型图标
    float offset = 0.f;              // 距顶/底的额外偏移（标题栏让位、堆叠错位）
    std::wstring_view groupKey{};    // MessageStack 内非空时同键合并成一条并显示计数徽章
    // ---- 完善扩展 ----
    bool pauseOnHover = true;        // 指针悬停时暂停自动关闭倒计时，移出后继续
    std::wstring_view closeIconName{};  // 非空时覆盖关闭图标名
    MessageType messageType = MessageType::Auto;  // 强类型语义：非 Auto 时优先于 int type
    uint64_t id = 0;                 // MessageStack 内的稳定身份键，用于进出场过渡
};

// 轻提示，不进焦点链；自动关闭走 message.duration，内容/类型变化自动重置倒计时
void Message(const MessageProps& props, bool open);

// 受控消息队列：items 的增删与自动消失都由调用方负责，
// 组件负责贴角堆叠、同 groupKey 合并计数徽章、单条进场动效及 maxCount 限额（默认读 config().maxNotification）
struct MessageStackProps {
    const std::vector<MessageProps>* items = nullptr;
    MessagePosition position = MessagePosition::Top;
    float offset = 0.f;              // 距顶/底的额外偏移（被标题栏遮挡时下移）
    int maxCount = -1;               // <0 取 config().maxNotification；0 不限
    bool autoClose = false;          // 为真时由组件托管每条消息的自动关闭与 pauseOnHover（到期调用 item.onClose）
};

void MessageStack(const MessageStackProps& props);

}  // namespace el::ui
