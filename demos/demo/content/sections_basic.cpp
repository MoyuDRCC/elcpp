// 组件规范 · 基础组：按钮 / 链接 / 文本 / 图标 / 布局容器 / 24 栅格布局 / 栅格轨道 / 滚动容器 / 间距 / 图片。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/gfx/image.h"
#include "ui/primitives.h"

#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace showcase {
namespace {

// ---------------- 按钮 ----------------

void demoButtonTypes() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceSm)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"默认" });
            Button({ .label = L"主要", .type = ButtonType::Primary });
            Button({ .label = L"成功", .type = ButtonType::Success });
            Button({ .label = L"警告", .type = ButtonType::Warning });
            Button({ .label = L"危险", .type = ButtonType::Danger });
            Button({ .label = L"信息", .type = ButtonType::Info });
            Button({ .label = L"文字", .type = ButtonType::Text });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"朴素默认", .plain = true });
            Button({ .label = L"朴素主要", .type = ButtonType::Primary, .plain = true });
            Button({ .label = L"朴素成功", .type = ButtonType::Success, .plain = true });
            Button({ .label = L"胶囊圆角", .type = ButtonType::Primary, .round = true });
            Button({ .type = ButtonType::Primary, .iconName = L"search", .circle = true });
            Button({ .type = ButtonType::Success, .iconName = L"check", .plain = true, .circle = true });
            Button({ .label = L"下一步", .iconName = L"chevron-right", .iconRight = true });
        });
    });
}

void demoButtonStates() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Button({ .label = L"小号", .size = ControlSize::Sm });
        Button({ .label = L"中号", .size = ControlSize::Md });
        Button({ .label = L"大号", .size = ControlSize::Lg });
        Button({ .label = L"加载中", .loading = true });
        Button({ .label = L"禁用", .disabled = true });
        Button({ .label = L"上传", .iconName = L"upload" });
    });
}

const Example kButtonExamples[] = {
    { "语义类型与外观变体", "七种按钮类型配朴素(plain)、胶囊(round)、正圆(circle)与图标后置(iconRight)。", demoButtonTypes,
      R"cpp(Button({ .label = L"主要", .type = ButtonType::Primary });
Button({ .label = L"成功", .type = ButtonType::Success });
Button({ .label = L"朴素主要", .type = ButtonType::Primary, .plain = true });
Button({ .label = L"胶囊圆角", .type = ButtonType::Primary, .round = true });
Button({ .type = ButtonType::Primary, .iconName = L"search", .circle = true });
Button({ .label = L"下一步", .iconName = L"chevron-right", .iconRight = true });
)cpp" },
    { "尺寸与状态", "三档尺寸对齐控件高度 token；加载与禁用保留原尺寸不跳动。", demoButtonStates, R"cpp(Button({ .label = L"小号", .size = ControlSize::Sm });
Button({ .label = L"大号", .size = ControlSize::Lg });
Button({ .label = L"加载中", .loading = true });
Button({ .label = L"禁用", .disabled = true });
Button({ .label = L"上传", .iconName = L"upload" });
)cpp" },
};

const ApiRow kButtonProps[] = {
    { "label", "wstring_view", "", "按钮文本；与 iconName 同时给出时按 iconRight 排左右" },
    { "type", "ButtonType", "Default", "Default / Primary / Success / Warning / Danger / Info / Text" },
    { "size", "ControlSize", "Md", "Sm / Md / Lg，对应 control.height.*" },
    { "disabled", "bool", "false", "禁用：置灰、禁用光标且不响应指针与键盘" },
    { "loading", "bool", "false", "加载：显示指示器，保留尺寸并屏蔽命中" },
    { "block", "bool", "false", "撑满父容器宽度" },
    { "iconName", "wstring_view", "", "内置图标名，优先于 icon token" },
    { "icon", "TokenId", "kInvalidToken", "字符串 token 形式的图标名" },
    { "plain", "bool", "false", "朴素风：浅底语义描边，悬停反色实心" },
    { "round", "bool", "false", "胶囊圆角（radius = height / 2）" },
    { "circle", "bool", "false", "正圆图标按钮（宽高均取 height）" },
    { "iconRight", "bool", "false", "把图标放到文字右侧" },
};

const ApiRow kButtonEvents[] = {
    { "onClick", "void()", "", "点击或 Enter/Space 触发" },
};

const char* const kButtonTokens[] = { "color.primary", "color.primary.hover", "color.bg.card",
                                      "color.border.base", "button.min.width", "button.radius", "button.gap" };

// ---------------- 链接 ----------------

void demoLink() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Link({ .text = L"默认链接" });
        Link({ .text = L"主要链接", .type = 1 });
        Link({ .text = L"危险链接", .type = 2 });
        Link({ .text = L"禁用链接", .disabled = true });
    });
}

const Example kLinkExamples[] = {
    { "基础用法", "三种类型对应默认、主要与破坏性语义；禁用后不进入焦点链。", demoLink, R"cpp(Link({ .text = L"默认链接" });
Link({ .text = L"主要链接", .type = 1 });
Link({ .text = L"危险链接", .type = 2 });
Link({ .text = L"禁用链接", .disabled = true });
)cpp" },
};

const ApiRow kLinkProps[] = {
    { "text", "wstring_view", "", "链接文本" },
    { "type", "int", "0", "0 默认 / 1 主要 / 2 危险" },
    { "disabled", "bool", "false", "禁用后不可点、不进入焦点链" },
    { "underlineOnHover", "bool", "true", "悬停时画下划线" },
};

const char* const kLinkTokens[] = { "color.text.link", "color.primary", "color.text.disabled" };

// ---------------- 文本 ----------------

void demoTextLevels() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Text(TextProps{ .content = L"主要文字：区块标题与关键数值", .color = Tk::kColorTextPrimary });
        Text(L"常规文字：Text 的默认色，正文都走这一档");
        Text(TextProps{ .content = L"次要文字：时间、数量单位这类辅助信息", .color = Tk::kColorTextSecondary });
        Text(TextProps{ .content = L"占位文字：只用于空态与输入提示", .color = Tk::kColorTextPlaceholder });
    });
}

void demoTextEllipsis() {
    FontSpec small = Tok::font(Tk::kFontBase);
    small.size = Tok::number(Tk::kFontSizeSm);
    small.lineHeight = 0.f;
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Text(TextProps{ .content = L"单行省略：这段文字超出两百四十像素后会被截断，末尾补省略号", .maxLines = 1 },
             Mod().fixedWidth(240.f));
        Text(TextProps{ .content = L"小字号：复制 font.base 后只改 size", .fontSpec = &small });
    });
}

const Example kTextExamples[] = {
    { "文字层级", "四档文字色对应标题、正文、辅助信息与占位；缺省取 color.text.regular。", demoTextLevels, R"cpp(Text(TextProps{ .content = L"标题", .color = Tk::kColorTextPrimary });
Text(L"正文：走默认色 color.text.regular");
Text(TextProps{ .content = L"辅助信息", .color = Tk::kColorTextSecondary });
)cpp" },
    { "单行省略与字体覆盖", "maxLines = 1 关掉换行并补省略号；fontSpec 应从 font.base 拷贝修改。", demoTextEllipsis, R"cpp(FontSpec small = Tok::font(Tk::kFontBase);
small.size = Tok::number(Tk::kFontSizeSm);
Text(TextProps{ .content = L"超长文本", .maxLines = 1 }, Mod().fixedWidth(240.f));
Text(TextProps{ .content = L"小字号", .fontSpec = &small });
)cpp" },
};

const ApiRow kTextProps[] = {
    { "content", "wstring_view", "", "文本内容；发射时立即拷贝进 visual，可传临时字符串" },
    { "font", "TokenId", "font.base", "字体组合 token：family / size / weight / lineHeight" },
    { "color", "TokenId", "color.text.regular", "文字色 token" },
    { "maxLines", "int", "0", "0 不限；1 单行省略（同时关掉换行），其余取值按不限处理" },
    { "ellipsis", "bool", "false", "超宽补省略号；maxLines = 1 时自动开启" },
    { "wrap", "bool", "true", "软换行；maxLines = 1 时强制关闭" },
    { "align", "Align", "Start", "文本在内容区内的水平对齐：Start / Center / End" },
    { "fontSpec", "const FontSpec*", "nullptr", "非空时整份替换 font token（等宽、小字号等）" },
};

const char* const kTextTokens[] = { "font.base", "font.size.sm", "color.text.regular",
                                    "color.text.primary", "color.text.secondary" };

// ---------------- 图标 ----------------

void demoIconSemantic() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center), [&] {
            Icon({ .icon = Tk::kIconSuccess, .size = 20.f, .color = Tk::kColorSuccess });
            Icon({ .icon = Tk::kIconWarning, .size = 20.f, .color = Tk::kColorWarning });
            Icon({ .icon = Tk::kIconError, .size = 20.f, .color = Tk::kColorDanger });
            Icon({ .icon = Tk::kIconInfo, .size = 20.f, .color = Tk::kColorPrimary });
            Button({ .label = L"系统设置", .iconName = L"settings" });
            Button({ .label = L"分支对比", .iconName = L"git-branch" });
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
            Icon({ .size = Tok::number(Tk::kIconSm), .name = L"sparkles" });
            Icon({ .size = Tok::number(Tk::kIconMd), .name = L"sparkles" });
            Icon({ .size = Tok::number(Tk::kIconLg), .name = L"sparkles" });
            StyledText(L"icon.sm (12) · icon.md (16) · icon.lg (20)", makeMono(11.5f), Tk::kColorTextSecondary);
        });
    });
}

void demoIconDuotone() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center).wrapItems(true), [&] {
            const wchar_t* samples[] = {
                L"folder", L"mail", L"lock", L"calendar", L"bell",
                L"camera", L"cloud", L"wifi", L"star", L"sparkles",
            };
            const TokenId colors[] = {
                Tk::kColorPrimary, Tk::kColorSuccess, Tk::kColorWarning, Tk::kColorDanger, Tk::kColorPrimary,
                Tk::kColorPrimary, Tk::kColorSuccess, Tk::kColorPrimary, Tk::kColorWarning, Tk::kColorPrimary,
            };
            for (size_t i = 0; i < std::size(samples); ++i) {
                Column(Mod().gapSize(4.f).alignItems(Align::Center), [&] {
                    Icon({ .size = 24.f,
                           .color = colors[i],
                           .name = samples[i],
                           .style = IconStyle::Duotone,
                           .animated = true });
                    StyledText(samples[i], makeMono(10.f), Tk::kColorTextSecondary);
                });
            }
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).wrapItems(true), [&] {
            Button({ .label = L"打开文件夹", .iconName = L"folder", .iconStyle = IconStyle::Duotone, .iconAnimated = true });
            Button({ .label = L"发送邮件", .type = ButtonType::Primary, .iconName = L"mail", .iconStyle = IconStyle::Duotone, .iconAnimated = true });
            Button({ .label = L"安全校验", .type = ButtonType::Success, .iconName = L"shield", .plain = true, .iconStyle = IconStyle::Duotone, .iconAnimated = true });
            Button({ .label = L"同步数据", .iconName = L"sync", .iconStyle = IconStyle::Duotone, .iconAnimated = true });
        });
    });
}

// 扁平分类图标单元格：无常驻卡片框，仅悬停/已复制时给轻反馈，并由整格统一驱动双色图标微动效
struct IconTileVisual : VisualBase {
    bool copied = false;
    std::wstring iconName;
    IconStyle style = IconStyle::Outline;
    Color primary;
    Color secondary = Color(0u);
    std::shared_ptr<IconMotionState> motion;
};

void drawIconTile(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const IconTileVisual*>(raw);
    const bool hover = (v.state & kHover) != 0;
    const float r = Tok::number(Tk::kRadiusMd);
    if (v.copied) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorPrimarySubtle));
        c.strokeRoundRect(v.bounds, r, Tok::color(Tk::kColorPrimary), 1.f);
    } else if (hover) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover));
    }

    constexpr float kTileIconSize = 20.f;
    const Rect iconBox{ v.content.x + (v.content.w - kTileIconSize) * 0.5f, v.content.y,
                        kTileIconSize, kTileIconSize };
    float anim = 0.f;
    bool returning = false;
    if (v.style == IconStyle::Duotone && v.motion) {
        advanceIconMotion(*v.motion, hover);
        anim = v.motion->progress;
        returning = v.motion->returning;
    }
    c.drawSvg(SvgRef{ v.iconName.c_str(), v.style, v.secondary, anim, returning }, iconBox, v.primary);
}

void IconTile(const wchar_t* name, bool copied, std::function<void()> onClick,
              IconStyle style = IconStyle::Outline,
              std::shared_ptr<IconMotionState> motion = nullptr) {
    auto v = std::make_shared<IconTileVisual>();
    v->copied = copied;
    v->iconName = name;
    v->style = style;
    v->primary = Tok::color((copied || style == IconStyle::Duotone) ? Tk::kColorPrimary : Tk::kColorTextPrimary);
    if (style == IconStyle::Duotone) {
        const Color bg = copied ? Tok::color(Tk::kColorPrimarySubtle) : Tok::color(Tk::kColorBgCard);
        const Color mixed = bg.mix(v->primary, 0.4f);
        v->secondary = Color((v->primary.a() << 24) | (mixed.argb & 0x00FFFFFFu));
    }
    v->motion = std::move(motion);

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Column;
    spec.visual = std::move(v);
    spec.draw = drawIconTile;
    spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
    spec.onEvent = makeClickHandler(std::move(onClick));

    Column(Mod(), [&] {
        Emit(spec,
             Mod().padding(6.f, 10.f).gapSize(6.f).alignItems(Align::Center).cursorShape(CursorShape::Hand),
             [name, copied] {
                 // 图标由 drawIconTile 统一按整格 hover 状态绘制，避免子元素抢占悬停
                 Box(Mod().size(20.f, 20.f));
                 StyledText(name, makeMono(10.5f), copied ? Tk::kColorPrimary : Tk::kColorTextSecondary,
                            Mod(), Align::Center, 1);
             });
    });
}

struct CatPillVisual : VisualBase {
    bool active = false;
};

void drawCatPill(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CatPillVisual*>(raw);
    const bool hover = (v.state & kHover) != 0;
    const float r = Tok::number(Tk::kRadiusSm);
    if (v.active) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorPrimarySubtle));
    } else if (hover) {
        c.fillRoundRect(v.bounds, r, Tok::color(Tk::kColorBgHover));
    }
}

void CategoryPill(const wchar_t* label, bool active, std::function<void()> onClick) {
    auto v = std::make_shared<CatPillVisual>();
    v->active = active;

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Row;
    spec.visual = std::move(v);
    spec.draw = drawCatPill;
    spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
    spec.onEvent = makeClickHandler(std::move(onClick));

    Emit(spec,
         Mod().fixedHeight(24.f).padding(7.f, 0.f).alignItems(Align::Center).cursorShape(CursorShape::Hand),
         [label, active] {
             StyledText(label, makeFont(Tk::kFontSizeXs, active ? 600 : 400),
                        active ? Tk::kColorPrimary : Tk::kColorTextSecondary);
         });
}

void demoIconGallery() {
    struct IconCategory {
        const wchar_t* title;
        const wchar_t* const* names;
        size_t count;
    };

    static const wchar_t* const kDirIcons[] = {
        L"chevron-down", L"chevron-right", L"chevron-up", L"chevron-left", L"chevrons-left",
        L"chevrons-right", L"chevrons-up-down", L"arrow-left", L"arrow-right", L"arrow-up",
        L"arrow-down", L"arrow-left-right", L"corner-down-left", L"corner-up-right", L"refresh",
        L"rotate-ccw", L"external-link", L"move", L"move-horizontal", L"navigation",
        L"compass", L"map-pin", L"route", L"anchor", L"square-chevron-down",
    };
    static const wchar_t* const kEditIcons[] = {
        L"check", L"minus", L"close", L"plus", L"search", L"zoom-in", L"zoom-out",
        L"rotate-cw", L"undo-2", L"redo-2", L"copy", L"clipboard", L"clipboard-check",
        L"edit", L"scissors", L"eraser", L"save", L"trash", L"download", L"upload",
        L"share", L"link", L"paperclip", L"pin", L"bookmark", L"tag", L"tags", L"filter",
        L"archive", L"arrow-up-down", L"check-square", L"mouse-pointer", L"type",
        L"text-cursor-input", L"paintbrush", L"stamp",
    };
    static const wchar_t* const kStatusIcons[] = {
        L"check-circle", L"check-circle-outline", L"warning", L"error", L"info",
        L"alert-circle", L"help-circle", L"plus-circle", L"minus-circle", L"x-circle",
        L"shield", L"shield-check", L"shield-alert", L"loading", L"ban",
        L"zap", L"flame", L"bug", L"activity", L"gauge", L"wifi",
    };
    static const wchar_t* const kUiIcons[] = {
        L"home", L"monitor", L"menu", L"more-horizontal", L"more-vertical", L"settings",
        L"sliders", L"sliders-vertical", L"maximize", L"minimize", L"layout-grid",
        L"layout-dashboard", L"grid", L"list", L"list-collapse", L"list-ordered",
        L"layout-list", L"columns", L"columns-3", L"panel-left", L"panel-right",
        L"panel-top", L"panel-bottom", L"tabs", L"app-window", L"table",
        L"gallery-horizontal", L"separator-horizontal", L"circle-dot", L"toggle-right",
        L"command", L"layers", L"align-left", L"align-center", L"align-right",
    };
    static const wchar_t* const kFileIcons[] = {
        L"folder", L"folder-open", L"folder-plus", L"folder-check", L"folder-symlink",
        L"folder-tree", L"file", L"file-text", L"file-code", L"file-image", L"file-video",
        L"file-audio", L"file-archive", L"file-symlink", L"file-plus", L"file-check",
        L"file-search", L"markdown", L"book-open", L"notebook", L"inbox", L"hard-drive",
        L"cloud-upload", L"cloud-download",
    };
    static const wchar_t* const kDevIcons[] = {
        L"code", L"terminal", L"braces", L"brackets", L"hash", L"sigma",
        L"database", L"server", L"cpu", L"git-branch", L"git-commit",
        L"git-merge", L"git-pull-request", L"workflow", L"package", L"globe",
        L"cloud", L"bar-chart-2", L"line-chart", L"pie-chart", L"rocket",
    };
    static const wchar_t* const kMediaIcons[] = {
        L"bot", L"wand", L"sparkles", L"mail", L"at-sign",
        L"message-square", L"message-circle", L"send", L"mic", L"video", L"camera",
        L"image", L"music", L"headphones", L"play", L"pause",
        L"skip-back", L"skip-forward", L"volume-2", L"volume-x", L"palette",
    };
    static const wchar_t* const kAccountIcons[] = {
        L"user", L"users", L"bell", L"bell-off", L"lock",
        L"unlock", L"key", L"eye", L"eye-off", L"calendar", L"calendar-days",
        L"clock", L"timer", L"star", L"heart", L"award",
        L"flag", L"coffee", L"lightbulb", L"sun", L"moon",
    };

    static const IconCategory kCategories[8] = {
        { L"方向与导航", kDirIcons, std::size(kDirIcons) },
        { L"操作与编辑", kEditIcons, std::size(kEditIcons) },
        { L"状态与诊断", kStatusIcons, std::size(kStatusIcons) },
        { L"界面与排版", kUiIcons, std::size(kUiIcons) },
        { L"文件与存储", kFileIcons, std::size(kFileIcons) },
        { L"开发与数据", kDevIcons, std::size(kDevIcons) },
        { L"通讯与媒体", kMediaIcons, std::size(kMediaIcons) },
        { L"账号与徽章", kAccountIcons, std::size(kAccountIcons) },
    };

    auto styleIdx = UseState(1);  // 默认展示 Duotone (502)，可点击切换 Outline (202)
    auto catIdx = UseState(0);    // 0 全部 / 1..8 分类
    auto filter = UseState<std::wstring>(L"");
    auto copied = UseState<std::wstring>(L"");
    using TileMotionMap = std::unordered_map<std::wstring, std::shared_ptr<IconMotionState>>;
    auto& tileMotions = UseMemo<TileMotionMap>(1u, [] { return TileMotionMap{}; });

    const int curStyle = styleIdx.get();
    const int curCat = catIdx.get();
    const std::wstring query = filter.get();
    const std::wstring copiedName = copied.get();

    static constexpr GridTrack kCols[5] = {
        { 1.f, true }, { 1.f, true }, { 1.f, true }, { 1.f, true }, { 1.f, true },
    };

    Column(Mod().gapSize(12.f), [&] {
        // 第 1 行：复制提示 + 风格切换 + 搜索筛选框
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            if (copiedName.empty()) {
                StyledText(L"点击任意图标复制名称（支持 Outline 与 Duotone 双风格）",
                           makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder, Mod().growWeight(1.f));
            } else {
                Row(Mod().gapSize(6.f).alignItems(Align::Center).growWeight(1.f), [&] {
                    Box(Mod().size(6.f, 6.f).radius(3.f).background(Tok::color(Tk::kColorSuccess)));
                    StyledText(L"已复制图标名：" + copiedName, makeMono(11.5f), Tk::kColorPrimary);
                });
            }
            CategoryPill(L"Outline (202)", curStyle == 0, [styleIdx, catIdx] {
                styleIdx.set(0);
                catIdx.set(0);
            });
            CategoryPill(L"Duotone (502)", curStyle == 1, [styleIdx, catIdx] {
                styleIdx.set(1);
                catIdx.set(0);
            });
            Input({ .value = query,
                    .placeholder = L"筛选图标名...",
                    .onChange = [filter](std::wstring v) { filter.set(std::move(v)); } },
                  Mod().fixedWidth(176.f));
        });

        int totalMatched = 0;
        if (curStyle == 1) {
            const size_t catCount = duotoneCategoryCount();
            Row(Mod().gapSize(3.f).alignItems(Align::Center).wrapItems(true), [&] {
                CategoryPill(L"全部 502", curCat == 0, [catIdx] { catIdx.set(0); });
                for (size_t c = 0; c < catCount; ++c) {
                    const wchar_t* catTitle = duotoneCategoryName(static_cast<uint8_t>(c));
                    CategoryPill(catTitle, curCat == static_cast<int>(c) + 1, [catIdx, c] {
                        catIdx.set(static_cast<int>(c) + 1);
                    });
                }
            });

            demo::HairlineH(Tk::kColorBorderLighter);

            const size_t total = duotoneIconCount();
            std::vector<std::vector<const wchar_t*>> grouped(catCount);
            for (size_t i = 0; i < total; ++i) {
                const uint8_t cat = duotoneIconCategory(i);
                if (cat >= catCount) continue;
                if (curCat != 0 && curCat != static_cast<int>(cat) + 1) continue;
                const wchar_t* name = duotoneIconName(i);
                if (name && (query.empty() || demo::containsIgnoreCase(name, query))) {
                    grouped[cat].push_back(name);
                }
            }

            bool printedGroup = false;
            for (size_t c = 0; c < catCount; ++c) {
                const auto& visible = grouped[c];
                if (visible.empty()) continue;
                totalMatched += static_cast<int>(visible.size());

                if (printedGroup) demo::HairlineH(Tk::kColorBorderLighter);
                printedGroup = true;

                Column(Mod().gapSize(8.f), [&] {
                    Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
                        StyledText(duotoneCategoryName(static_cast<uint8_t>(c)), makeFont(Tk::kFontSizeSm, 600),
                                   Tk::kColorTextPrimary);
                        StyledText(std::to_wstring(visible.size()) + L" 个", makeMono(11.f),
                                   Tk::kColorTextPlaceholder);
                    });
                    Grid({ .tracks = kCols, .count = 5, .gap = 4.f }, Mod(), [&] {
                        for (const wchar_t* name : visible) {
                            const std::wstring wname(name);
                            auto& motion = tileMotions[wname];
                            if (!motion) motion = std::make_shared<IconMotionState>();
                            IconTile(name, copiedName == wname, [copied, wname] {
                                platform().setClipboardText(wname);
                                copied.set(wname);
                            }, IconStyle::Duotone, motion);
                        }
                    });
                });
            }
        } else {
            // 第 2 行：扁平分类切换标签
            Row(Mod().gapSize(3.f).alignItems(Align::Center).wrapItems(true), [&] {
                CategoryPill(L"全部 202", curCat == 0, [catIdx] { catIdx.set(0); });
                for (int c = 0; c < 8; ++c) {
                    CategoryPill(kCategories[c].title, curCat == c + 1, [catIdx, c] { catIdx.set(c + 1); });
                }
            });

            demo::HairlineH(Tk::kColorBorderLighter);

            bool printedGroup = false;
            for (int c = 0; c < 8; ++c) {
                if (curCat != 0 && curCat != c + 1) continue;
                std::vector<const wchar_t*> visible;
                for (size_t i = 0; i < kCategories[c].count; ++i) {
                    const wchar_t* name = kCategories[c].names[i];
                    if (query.empty() || demo::containsIgnoreCase(name, query)) visible.push_back(name);
                }
                if (visible.empty()) continue;
                totalMatched += static_cast<int>(visible.size());

                if (printedGroup) demo::HairlineH(Tk::kColorBorderLighter);
                printedGroup = true;

                Column(Mod().gapSize(8.f), [&] {
                    Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
                        StyledText(kCategories[c].title, makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                        StyledText(std::to_wstring(visible.size()) + L" 个", makeMono(11.f), Tk::kColorTextPlaceholder);
                    });
                    Grid({ .tracks = kCols, .count = 5, .gap = 4.f }, Mod(), [&] {
                        for (const wchar_t* name : visible) {
                            const std::wstring wname(name);
                            IconTile(name, copiedName == wname, [copied, wname] {
                                platform().setClipboardText(wname);
                                copied.set(wname);
                            });
                        }
                    });
                });
            }
        }

        if (totalMatched == 0) {
            StyledText(L"没有匹配的图标，试试 git、chart、bot 或 shield",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
        }
    });
}

const Example kIconExamples[] = {
    { "双色面性动效与按钮联动（精选示例）", "16×16 网格双色填充与白缝遮挡，支持独立悬停微动效与按钮悬停联动；下方 02 可浏览全部 502 枚分类图标。", demoIconDuotone, R"cpp(Icon({ .size = 24.f, .color = Tk::kColorPrimary, .name = L"folder",
       .style = IconStyle::Duotone, .animated = true });
Button({ .label = L"发送邮件", .type = ButtonType::Primary,
         .iconName = L"mail", .iconStyle = IconStyle::Duotone, .iconAnimated = true });
)cpp" },
    { "分类图标库（Outline 204 / Duotone 502）", "支持双风格切换、名称筛选与单击复制；纯矢量着色随主题明暗自适应。", demoIconGallery, R"cpp(Icon({ .size = 20.f, .name = L"git-pull-request" });
Icon({ .size = 20.f, .color = Tk::kColorPrimary, .name = L"folder", .style = IconStyle::Duotone });
)cpp" },
    { "语义与尺寸", "语义状态图标走 token（主题可整体重映射），具体图形直接传 name。", demoIconSemantic, R"cpp(Icon({ .icon = Tk::kIconSuccess, .size = 20.f, .color = Tk::kColorSuccess });
Icon({ .size = Tok::number(Tk::kIconMd), .name = L"sparkles" });
Button({ .label = L"分支对比", .iconName = L"git-branch" });
)cpp" },
};

const ApiRow kIconProps[] = {
    { "icon", "TokenId", "icon.info", "字符串 token 形式的图标名，主题可整体改指向" },
    { "size", "float", "-1", "边长；<0 取 icon.md（16）" },
    { "color", "TokenId", "color.text.regular", "图标主色 token" },
    { "name", "wstring_view", "", "直写内置图标名（如 git-branch），非空时优先于 icon" },
    { "style", "IconStyle", "Outline", "Outline（24×24 线性）或 Duotone（16×16 双色面性）" },
    { "secondaryColor", "TokenId", "kInvalidToken", "Duotone 辅色 token；未指定时按背景色 40% 自动推导" },
    { "animated", "bool", "false", "开启独立悬停动效（仅 Duotone 等动态风格生效）" },
};

const char* const kIconTokens[] = { "icon.md", "icon.sm", "icon.lg", "icon.success",
                                    "icon.error", "color.text.regular" };

// ---------------- 布局容器 ----------------

void demoLayoutThree() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceLg)).alignItems(Align::Center), [&] {
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            chip(L"列 1", Tk::kColorPrimarySubtle);
            chip(L"列 2", Tk::kColorBgHover);
        });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            chip(L"行 1", Tk::kColorPrimarySubtle);
            chip(L"行 2", Tk::kColorBgHover);
            chip(L"行 3", Tk::kColorPrimarySubtle);
        });
        Stack(Mod().size(96.f, 44.f).justifyContent(Justify::Center), [&] {
            Box(Mod().size(96.f, 44.f).radius(Tok::number(Tk::kRadiusMd))
                    .background(Tok::color(Tk::kColorPrimarySubtle)));
            Text(TextProps{ .content = L"Stack", .color = Tk::kColorPrimary }, Mod().alignItems(Align::Center));
        });
    });
}

void demoLayoutAlign() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Row(Mod().fixedWidth(360.f).fixedHeight(48.f).padding(Tok::number(Tk::kSpaceSm))
                .gapSize(Tok::number(Tk::kSpaceSm)).justifyContent(Justify::SpaceBetween)
                .radius(Tok::number(Tk::kRadiusSm)).background(Tok::color(Tk::kColorBgHover)),
            [&] { chip(L"左", Tk::kColorPrimarySubtle); chip(L"中", Tk::kColorBgCard); chip(L"右", Tk::kColorPrimarySubtle); });
        Row(Mod().fixedWidth(360.f).fixedHeight(56.f).gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::End),
            [&] {
                chip(L"高块", Tk::kColorPrimarySubtle);
                Text(TextProps{ .content = L"贴底对齐", .color = Tk::kColorTextSecondary });
            });
    });
}

const Example kLayoutExamples[] = {
    { "三种排布", "Column 竖直、Row 水平、Stack 叠放；方向由函数名定，其余交给修饰符。", demoLayoutThree, R"cpp(Row(Mod().gapSize(16.f).alignItems(Align::Center), [&] {
    Column(Mod().gapSize(4.f), [&] { Text(L"列 1"); Text(L"列 2"); });
    Row(Mod().gapSize(4.f), [&] { Text(L"行 1"); Text(L"行 2"); });
    Stack(Mod().justifyContent(Justify::Center), [&] { /* 叠放子项 */ });
});
)cpp" },
    { "主轴与交叉轴", "justifyContent 分配主轴留白，alignItems 控制交叉轴对齐；主轴无界时前者不生效。", demoLayoutAlign, R"cpp(Row(Mod().fixedWidth(360.f).padding(8.f).justifyContent(Justify::SpaceBetween), [&] {
    Text(L"左"); Text(L"中"); Text(L"右");
});
Row(Mod().fixedWidth(360.f).fixedHeight(56.f).alignItems(Align::End), [&] { Text(L"贴底对齐"); });
)cpp" },
};

const ApiRow kLayoutProps[] = {
    { "gapSize", "float", "0", "子项间距；填 Tok::number(Tk::kSpaceSm) 之类的 token 值" },
    { "alignItems", "Align", "Row 居中 / Column 拉伸", "交叉轴对齐；Column 默认 Stretch 是子项占满整行的原因" },
    { "justifyContent", "Justify", "Start", "主轴剩余空间分配：Start / Center / End / SpaceBetween" },
    { "wrapItems", "bool", "false", "主轴放不下时折行，行距同样取 gap" },
};

const ApiRow kLayoutSlots[] = {
    { "content", "Slot", "", "子节点；Row 与 Column 按发射顺序排列，Stack 按顺序叠放" },
};

const char* const kLayoutTokens[] = { "space.xs", "space.sm", "space.md", "space.lg" };

// ---------------- 24 栅格 ----------------

void demoGrid24Basic() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        GridRow({ .gutter = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
            Col({ .span = 24 }, Mod(), [&] { chip(L"span 24", Tk::kColorPrimarySubtle); });
        });
        GridRow({ .gutter = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
            Col({ .span = 8 }, Mod(), [&] { chip(L"span 8", Tk::kColorPrimarySubtle); });
            Col({ .span = 8 }, Mod(), [&] { chip(L"span 8", Tk::kColorBgHover); });
            Col({ .span = 8 }, Mod(), [&] { chip(L"span 8", Tk::kColorPrimarySubtle); });
        });
    });
}

void demoGrid24Offset() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        GridRow({ .gutter = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
            Col({ .span = 6, .offset = 6 }, Mod(), [&] { chip(L"offset 6 + span 6", Tk::kColorBgHover); });
            Col({ .span = 12 }, Mod(), [&] { chip(L"span 12", Tk::kColorPrimarySubtle); });
        });
        GridRow({ .gutter = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
            Col({ .span = 4 }, Mod(), [&] { chip(L"4", Tk::kColorPrimarySubtle); });
            Col({ .span = 4, .offset = 8 }, Mod(), [&] { chip(L"4 + offset 8", Tk::kColorBgHover); });
            Col({ .span = 8 }, Mod(), [&] { chip(L"8", Tk::kColorPrimarySubtle); });
        });
    });
}

const Example kGrid24Examples[] = {
    { "基础分栏", "span 之和为 24 即铺满一行，列宽按权重随容器换算。", demoGrid24Basic, R"cpp(GridRow({ .gutter = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
    Col({ .span = 8 }, Mod(), [&] { Text(L"span 8"); });
    Col({ .span = 8 }, Mod(), [&] { Text(L"span 8"); });
    Col({ .span = 8 }, Mod(), [&] { Text(L"span 8"); });
});
)cpp" },
    { "偏移与混排", "offset 前置换算成占位，与列共用 grow 权重。", demoGrid24Offset, R"cpp(GridRow({ .gutter = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
    Col({ .span = 6, .offset = 6 }, Mod(), [&] { Text(L"offset 6 + span 6"); });
    Col({ .span = 12 }, Mod(), [&] { Text(L"span 12"); });
});
)cpp" },
};

const ApiRow kGrid24Props[] = {
    { "gutter", "float", "0", "GridRow：列间距，建议取 space.* token" },
    { "align", "Align", "Start", "GridRow：行内纵向对齐" },
    { "span", "int", "24", "Col：占的份数，越界归一到 1..24" },
    { "offset", "int", "0", "Col：左侧占位列数，> 0 时前置占位" },
};

const ApiRow kGrid24Slots[] = {
    { "content", "Slot", "", "GridRow：行内的一组 Col；间距由行统一给出" },
    { "content", "Slot", "", "Col：列内容，高度由内容决定" },
};

const char* const kGrid24Tokens[] = { "space.xs", "space.md", "color.primary.subtle", "color.bg.hover" };

// ---------------- 栅格轨道 ----------------

void demoGridTracks() {
    static constexpr GridTrack kTracks[3] = { { 1.f, true }, { 2.f, true }, { 120.f, false } };
    Grid({ .tracks = kTracks, .count = 3, .gap = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
        for (const wchar_t* label : { L"1fr", L"2fr", L"120px" })
            Column(Mod(), [label] { chip(label, Tk::kColorPrimarySubtle); });
    });
}

void demoGridWrap() {
    static constexpr GridTrack kCols[3] = { { 1.f, true }, { 1.f, true }, { 1.f, true } };
    Grid({ .tracks = kCols, .count = 3, .gap = Tok::number(Tk::kSpaceXs) }, Mod(), [&] {
        for (int i = 1; i <= 7; ++i) {
            const std::wstring label = L"格 " + std::to_wstring(i);
            Column(Mod(), [label] { chip(label.c_str(), Tk::kColorBgHover); });
        }
    });
}

const Example kGridExamples[] = {
    { "星号与固定轨道", "固定列先扣，剩下按星号权重分；全星号时等价于按比例分整行。", demoGridTracks, R"cpp(static constexpr GridTrack kTracks[3] = { { 1.f, true }, { 2.f, true }, { 120.f, false } };
Grid({ .tracks = kTracks, .count = 3, .gap = 8.f }, Mod(), [&] {
    for (const wchar_t* label : { L"1fr", L"2fr", L"120px" })
        Column(Mod(), [label] { Text(L"内容"); });
});
)cpp" },
    { "自动换行", "count 是列数，子项按发射顺序填充，满一行自动换行。", demoGridWrap, R"cpp(static constexpr GridTrack kCols[3] = { { 1.f, true }, { 1.f, true }, { 1.f, true } };
Grid({ .tracks = kCols, .count = 3, .gap = 8.f }, Mod(), [&] {
    for (int i = 1; i <= 7; ++i)
        Column(Mod(), [i] { Text(TextProps{ .content = L"格 " + std::to_wstring(i) }); });
});
)cpp" },
};

const ApiRow kGridProps[] = {
    { "tracks", "const GridTrack*", "nullptr", "轨道数组：value 是权重或 DIP，star 区分两种解释" },
    { "count", "uint16_t", "1", "列数，必须与轨道数组长度一致；发射时按 count 个元素拷贝" },
    { "gap", "float", "0", "列间距与行间距同值，外沿不加间距" },
};

const ApiRow kGridSlots[] = {
    { "content", "Slot", "", "单元格；按发射顺序从左到右、从上到下填充" },
};

const char* const kGridTokens[] = { "space.xs", "space.sm", "space.md" };

// ---------------- 滚动容器 ----------------

void demoScrollVertical() {
    Scroll(ScrollProps{ .axis = Orientation::Vertical }, Mod().fixedHeight(120.f), [&] {
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            for (int i = 1; i <= 10; ++i) {
                const std::wstring label = L"可滚动内容 · 第 " + std::to_wstring(i) + L" 项";
                chip(label.c_str(), i % 2 == 0 ? Tk::kColorBgHover : Tk::kColorPrimarySubtle);
            }
        });
    });
}

void demoScrollControlled() {
    auto offset = UseState<float>(0.f);
    const float current = offset.get();
    Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
        Scroll(ScrollProps{ .axis = Orientation::Vertical,
                            .offset = current,
                            .onScroll = [offset](float v) { offset.set(v); } },
               Mod().fixedHeight(96.f), [&] {
                   Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                       for (int i = 1; i <= 8; ++i) chip((L"受控行 " + std::to_wstring(i)).c_str(), Tk::kColorBgHover);
                   });
               });
        Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
            const std::wstring caption = L"当前偏移 " + std::to_wstring(static_cast<int>(current)) + L" DIP";
            Text(TextProps{ .content = caption, .color = Tk::kColorTextSecondary });
            Button({ .label = L"回到顶部", .size = ControlSize::Sm, .onClick = [offset] { offset.set(0.f); } });
        });
    });
}

const Example kScrollExamples[] = {
    { "纵向滚动", "视口高度由 fixedHeight 给出，内容超出后滚轮与滚动条才生效。", demoScrollVertical, R"cpp(Scroll(ScrollProps{ .axis = Orientation::Vertical }, Mod().fixedHeight(120.f), [&] {
    Column(Mod().gapSize(4.f), [&] {
        for (int i = 1; i <= 10; ++i) Text(L"第 " + std::to_wstring(i) + L" 项");
    });
});
)cpp" },
    { "受控偏移", "offset >= 0 时容器不再自己移动：把 onScroll 的值写回 offset，画面才会滚。", demoScrollControlled, R"cpp(auto offset = UseState<float>(0.f);
Scroll(ScrollProps{ .axis = Orientation::Vertical,
                    .offset = offset.get(),
                    .onScroll = [offset](float v) { offset.set(v); } },
       Mod().fixedHeight(96.f), [&] { /* 滚动内容 */ });
)cpp" },
};

const ApiRow kScrollProps[] = {
    { "axis", "Orientation", "Vertical", "滚动方向；主轴方向的内容不受约束" },
    { "offset", "float", "-1", "<0 由节点内部维护；>= 0 为受控，容器不自行动手" },
    { "showBar", "bool", "true", "内容超出视口时才绘制滚动条；false 只是不画，滚轮照旧" },
};

const ApiRow kScrollEvents[] = {
    { "onScroll", "void(float)", "", "受控模式下的偏移变更回调，值已钳制到 0..最大值" },
};

const ApiRow kScrollSlots[] = {
    { "content", "Slot", "", "滚动内容；不会按可视区裁剪节点，虚拟化由调用方截取" },
};

const char* const kScrollTokens[] = { "color.text.secondary", "color.bg.hover", "color.primary.subtle" };

// ---------------- 间距 ----------------

void demoSpace() {
    Column(Mod().gapSize(Tok::number(Tk::kSpaceMd)), [&] {
        Space(SpaceProps{ .direction = Orientation::Horizontal, .size = Tk::kSpaceMd }, Mod(), [&] {
            Button({ .label = L"一", .size = ControlSize::Sm });
            Button({ .label = L"二", .size = ControlSize::Sm });
            Button({ .label = L"三", .size = ControlSize::Sm });
        });
        Space(SpaceProps{ .direction = Orientation::Vertical, .size = Tk::kSpaceXs }, Mod(), [&] {
            StyledText(L"纵向间距取 space.xs，两侧不加 padding。", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
            StyledText(L"第二行同样只按 size 分开。", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

const Example kSpaceExamples[] = {
    { "方向与间距", "direction 决定插入方向，size 取 space.* token。", demoSpace, R"cpp(Space(SpaceProps{ .direction = Orientation::Horizontal, .size = Tk::kSpaceMd }, Mod(), [&] {
    Button({ .label = L"一", .size = ControlSize::Sm });
    Button({ .label = L"二", .size = ControlSize::Sm });
});
)cpp" },
};

const ApiRow kSpaceProps[] = {
    { "direction", "Orientation", "Horizontal", "间距方向" },
    { "size", "TokenId", "space.sm", "子项之间的间隔 token" },
    { "wrap", "bool", "false", "允许折行" },
    { "content", "Slot", "", "被间距分隔的子项" },
};

const char* const kSpaceTokens[] = { "space.xs", "space.sm", "space.md", "space.lg" };

// ---------------- 图片 ----------------

// 预览用图：demo 运行时工作目录即 exe 目录，CMake 已把 docs/images 复制到 images/
const std::vector<std::wstring>& samplePreviews() {
    static const std::vector<std::wstring> kPreviews = { L"images/theme-light.png", L"images/theme-dark.png" };
    return kPreviews;
}

void demoImageFit() {
    struct FitItem {
        const wchar_t* label;
        ImageFit fit;
    };
    static const FitItem kItems[] = {
        { L"Fill", ImageFit::Fill },     { L"Contain", ImageFit::Contain },  { L"Cover", ImageFit::Cover },
        { L"None", ImageFit::None },     { L"ScaleDown", ImageFit::ScaleDown },
    };
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Start).wrapItems(true), [&] {
        for (const FitItem& item : kItems) {
            Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                Image({ .src = L"images/theme-light.png", .fit = item.fit },
                      Mod().size(120.f, 80.f).radius(Tok::number(Tk::kRadiusSm)));
                StyledText(item.label, makeMono(11.f), Tk::kColorTextSecondary);
            });
        }
    });
}

void demoImageShape() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Image({ .src = L"images/theme-dark.png", .fit = ImageFit::Cover },
              Mod().size(160.f, 100.f).radius(Tok::number(Tk::kRadiusLg)));
        Image({ .src = L"images/theme-dark.png", .fit = ImageFit::Cover },
              Mod().size(72.f, 72.f).radius(Tok::number(Tk::kRadiusRound)));
        Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover },
              Mod().fixedHeight(96.f).growWeight(1.f).radius(Tok::number(Tk::kRadiusMd)));
    });
}

void demoImageFallback() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Image({ .src = L"images/not-found.png", .errorText = L"图片不存在" }, Mod().size(160.f, 100.f));
        Image({ .src = L"images/not-found.png" }, Mod().size(72.f, 72.f));
        StyledText(L"失败态给 warning 图标与 errorText；容器太窄时只留图标。",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod().growWeight(1.f));
    });
}

void demoImagePreview() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center), [&] {
        Image({ .src = L"images/theme-light.png",
                .fit = ImageFit::Cover,
                .previewList = &samplePreviews(),
                .initialIndex = 0,
                .hideOnClickModal = true },
              Mod().size(160.f, 100.f).radius(Tok::number(Tk::kRadiusMd)));
        Image({ .src = L"images/theme-dark.png",
                .fit = ImageFit::Cover,
                .previewList = &samplePreviews(),
                .initialIndex = 1,
                .hideOnClickModal = true },
              Mod().size(160.f, 100.f).radius(Tok::number(Tk::kRadiusMd)));
        StyledText(L"点击图片打开查看器：滚轮或 +/- 缩放、← → 切换、R 旋转、拖拽平移、Esc 关闭",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod().growWeight(1.f), Align::Start, 2);
    });
}

void demoImageLazy() {
    Row(Mod().gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center), [&] {
        Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover, .lazy = true },
              Mod().size(140.f, 88.f).radius(Tok::number(Tk::kRadiusSm)));
        Image({ .src = L"images/theme-dark.png", .fit = ImageFit::Cover, .lazy = true },
              Mod().size(140.f, 88.f).radius(Tok::number(Tk::kRadiusSm)));
        StyledText(L"lazy 只在图片首次进入窗口可视区域时解码：滚动到这里之前一直是占位块。",
                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod().growWeight(1.f), Align::Start, 2);
    });
}

// 常驻内存读数：字节数只在绘制期变化，静止画面下靠 200ms 轮询刷新
struct ImageMemoryProbe {
    std::size_t bytes = 0;
    bool polling = false;
};

void pollImageMemory(State<ImageMemoryProbe> probe) {
    postDelayed(0.2, [probe] {
        if (!probe.valid()) return;  // 示例已离组：轮询链到此为止
        ImageStore* store = imagesOrNull();
        const std::size_t bytes = store != nullptr ? store->bytesInUse() : 0;
        if (bytes != probe.peek().bytes) probe.set(ImageMemoryProbe{ bytes, true });  // 值变了才重组
        pollImageMemory(probe);
    });
}

// 常驻内存按 KB / MB 显示，几百 KB 的差别一眼能看出来
std::wstring formatBytes(std::size_t bytes) {
    if (bytes < 1024u * 1024u) return std::to_wstring((bytes + 512u) / 1024u) + L" KB";
    const std::size_t tenth = (bytes * 10u + 512u * 1024u) / (1024u * 1024u);
    return std::to_wstring(tenth / 10u) + L"." + std::to_wstring(tenth % 10u) + L" MB";
}

void demoImageMemory() {
    auto probe = UseState(ImageMemoryProbe{});
    const std::size_t bytes = probe.get().bytes;
    if (!probe.peek().polling) {
        probe.mutate().polling = true;  // 只起一条轮询链，置位本身不需要重组
        pollImageMemory(probe);
    }
    Row(Mod().gapSize(Tok::number(Tk::kSpaceMd)).alignItems(Align::Center).wrapItems(true), [&] {
        Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover },
              Mod().size(120.f, 80.f).radius(Tok::number(Tk::kRadiusSm)));
        Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover },
              Mod().size(600.f, 400.f).radius(Tok::number(Tk::kRadiusMd)));
        Column(Mod().gapSize(Tok::number(Tk::kSpaceXs)).growWeight(1.f), [&] {
            StyledText(L"ImageStore 常驻 " + formatBytes(bytes) + L"（整页图片合计）", makeFont(Tk::kFontSizeSm, 600),
                       Tk::kColorTextPrimary);
            StyledText(L"1200×1280 的原图在 600×400 的容器里按 0.5 倍解码（600×640，约 1.5 MB）；"
                       L"120×80 的容器复用同一条缓存，不另占内存。",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
            StyledText(L"位图按请求最大的那个容器走，超出 32 MB 预算后只回收上一帧就没再出现的位图，"
                       L"正在画的那张不会被收走。",
                       makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
        });
    });
}

const Example kImageExamples[] = {
    { "五种适配", "Fill 拉伸、Contain 全图内接、Cover 居中裁剪、None 原尺寸居中、ScaleDown 只缩不放。", demoImageFit,
      R"cpp(Row(Mod().gapSize(16.f), [&] {
    Image({ .src = L"images/theme-light.png", .fit = ImageFit::Contain }, Mod().size(120.f, 80.f));
    Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover }, Mod().size(120.f, 80.f));
    Image({ .src = L"images/theme-light.png", .fit = ImageFit::None }, Mod().size(120.f, 80.f));
});
)cpp" },
    { "尺寸与圆角", "首选尺寸等于原图像素尺寸；给了 size/fixedHeight 后按 Modifier 拉伸，圆角作用于底板与占位块。",
      demoImageShape, R"cpp(Image({ .src = L"images/theme-dark.png", .fit = ImageFit::Cover },
      Mod().size(160.f, 100.f).radius(Tok::number(Tk::kRadiusLg)));
Image({ .src = L"images/theme-dark.png", .fit = ImageFit::Cover },
      Mod().size(72.f, 72.f).radius(Tok::number(Tk::kRadiusRound)));
Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover },
      Mod().fixedHeight(96.f).growWeight(1.f).radius(Tok::number(Tk::kRadiusMd)));
)cpp" },
    { "失败兜底", "路径不存在或格式不支持时显示 warning 图标与 errorText，并记录 6003 日志。", demoImageFallback,
      R"cpp(Image({ .src = L"images/not-found.png", .errorText = L"图片不存在" },
      Mod().size(160.f, 100.f));
Image({ .src = L"images/not-found.png" }, Mod().size(72.f, 72.f));  // 窄容器只留图标
)cpp" },
    { "点击预览", "previewList 非空即可点开全窗查看器，initialIndex 决定起始图，多图时显示进度与左右切换。",
      demoImagePreview, R"cpp(static const std::vector<std::wstring> kImages = {
    L"images/theme-light.png", L"images/theme-dark.png",
};
Image({ .src = kImages[0], .fit = ImageFit::Cover, .previewList = &kImages, .initialIndex = 0,
        .hideOnClickModal = true, .zoomRate = 1.2f, .minScale = 0.2f, .maxScale = 7.f },
      Mod().size(160.f, 100.f));
)cpp" },
    { "懒加载", "lazy 打开后要等节点首次与窗口可视区域相交才解码；未就绪时按占位块绘制。", demoImageLazy,
      R"cpp(Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover, .lazy = true },
      Mod().size(140.f, 88.f).radius(Tok::number(Tk::kRadiusSm)));
)cpp" },
    { "内存与解码尺寸", "位图按显示尺寸解码，整页常驻内存受 32MB 字节预算约束；同一路径只解到最大的那次请求，帧级回收。",
      demoImageMemory, R"cpp(Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover },
      Mod().size(120.f, 80.f));
Image({ .src = L"images/theme-light.png", .fit = ImageFit::Cover },
      Mod().size(600.f, 400.f));  // 两条 Image 共用同一条缓存，位图按 600×400 请求解码
Text(L"ImageStore 常驻 " + std::to_wstring(imagesOrNull()->bytesInUse() / 1024) + L" KB");
)cpp" },
};

const ApiRow kImageProps[] = {
    { "src", "wstring_view", "", "本地路径（PNG / JPEG / BMP / GIF 首帧）；相对路径按工作目录解析" },
    { "handle", "ImageHandle", "", "内存位图句柄（EX-2），非空时优先于 src；尺寸取句柄，详见“内存位图”" },
    { "fit", "ImageFit", "Fill", "Fill / Contain / Cover / None / ScaleDown" },
    { "lazy", "bool", "false", "首次进入窗口可视区域才解码" },
    { "errorText", "wstring_view", "加载失败", "失败态文案；容器放不下时只留图标" },
    { "previewList", "const vector<wstring>*", "nullptr", "非空时点击图片打开查看器，指针需比组件活得久" },
    { "initialIndex", "size_t", "0", "打开查看器时的起始图下标" },
    { "hideOnClickModal", "bool", "false", "点击图像之外的遮罩关闭查看器" },
    { "closeOnPressEscape", "bool", "true", "Esc 关闭查看器" },
    { "showProgress", "bool", "true", "多图时在工具栏上方显示“当前 / 总数”" },
    { "zoomRate", "float", "1.2", "查看器每档缩放倍率" },
    { "minScale", "float", "0.2", "查看器缩放下限" },
    { "maxScale", "float", "7", "查看器缩放上限" },
};

const ApiRow kImageEvents[] = {
    { "onLoad", "void()", "", "解码就绪后触发一次，src 变化后重新计一次" },
    { "onError", "void()", "", "解码失败后触发一次，src 变化后重新计一次" },
    { "onPreviewShow", "void()", "", "点击图片打开查看器" },
    { "onPreviewClose", "void()", "", "查看器关闭（Esc / 关闭按钮 / 点击遮罩）" },
    { "onSwitch", "void(size_t)", "", "独立 ImageViewer：多图切换后回调新下标" },
    { "onClose", "void()", "", "独立 ImageViewer：请求关闭，由调用方把 open 置回 false" },
};

const char* const kImageTokens[] = { "color.bg.hover", "color.text.placeholder", "color.text.secondary",
                                     "color.mask",    "z.dialog",              "radius.sm" };

}  // namespace

void RegisterBasic(std::vector<DocSection>* out) {
    out->push_back(DocSection{ .id = "button", .group = "基础", .title = "按钮",
        .desc = "触发一次操作的入口，四种类型覆盖主次与破坏性动作。",
        .intro = "主要按钮每个区块只保留一个，其余动作降级为默认或文字按钮；宽度随内容自适应，整行使用 block。",
        .points = "主动作唯一：每个操作区只突出一个 Primary\n"
                  "危险确认：删除/下线用 Danger 并配二次确认\n"
                  "尺寸对齐：表单行内按钮与输入框保持 Md 高度\n"
                  "加载稳定：loading 态保持原尺寸防止抖动",
        .examples = kButtonExamples, .exampleCount = std::size(kButtonExamples),
        .props = kButtonProps, .propCount = std::size(kButtonProps),
        .events = kButtonEvents, .eventCount = std::size(kButtonEvents),
        .tokens = kButtonTokens, .tokenCount = std::size(kButtonTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "link", .group = "基础", .title = "链接",
        .desc = "行内跳转与轻量操作，悬停显示下划线。",
        .intro = "用于文内跳转或次要操作；成块触发动作请使用 Button。",
        .points = "语义克制：同段正文内不混用多种链接色\n轻量替代：关闭弹层等轻操作可用 Text 按钮",
        .examples = kLinkExamples, .exampleCount = std::size(kLinkExamples),
        .props = kLinkProps, .propCount = std::size(kLinkProps),
        .tokens = kLinkTokens, .tokenCount = std::size(kLinkTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "text", .group = "基础", .title = "文本",
        .desc = "纯展示文本单元，支持色阶、软换行、单行省略与字体覆盖。",
        .intro = "颜色与字形全部来自主题 token；需要局部调整字号或等宽时，从 font.base 拷贝 fontSpec 再覆盖字段。",
        .points = "单行省略：maxLines = 1 同时关闭换行并补省略号\n"
                  "宽度边界：省略生效前提是 fixedWidth 或父容器有界\n"
                  "四档色阶：正文用 regular，辅助信息用 secondary\n"
                  "分段排布：段落间距用 Column + gapSize 控制",
        .examples = kTextExamples, .exampleCount = std::size(kTextExamples),
        .props = kTextProps, .propCount = std::size(kTextProps),
        .tokens = kTextTokens, .tokenCount = std::size(kTextTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "icon", .group = "基础", .title = "图标",
        .desc = "204 枚内置矢量图标（24×24 多层设计空间），支持名称直写与主题 token 映射。",
        .intro = "内置 204 个双层矢量图标，不参与指针命中；可交互操作请包入 Button(iconName) 或带事件的 Box。",
        .points = "两种引用：语义走 icon token，具体图形直写 name\n"
                  "三档尺寸：优先取 icon.sm / md / lg 对齐文字\n"
                  "图文间距：图标与文字之间留一个 space.xs\n"
                  "错名告警：未命中时绘占位方块并记录 6002 日志",
        .examples = kIconExamples, .exampleCount = std::size(kIconExamples),
        .props = kIconProps, .propCount = std::size(kIconProps),
        .tokens = kIconTokens, .tokenCount = std::size(kIconTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "layout", .group = "基础", .title = "布局容器",
        .desc = "Row / Column / Stack 三种排布：主轴排列、交叉轴对齐与层叠。",
        .intro = "Row 默认交叉轴居中，Column 默认交叉轴拉伸，Stack 默认按发射顺序叠放；其余排布规则均由 Modifier 指定。",
        .points = "间距职责：子项间隔用 gapSize，容器内留白用 padding\n"
                  "弹性分配：用 growWeight 分摊剩余主轴空间\n"
                  "层叠顺序：Stack 后发射的子节点覆盖在上方\n"
                  "链式语义：Modifier 原地修改，派生需先拷贝",
        .examples = kLayoutExamples, .exampleCount = std::size(kLayoutExamples),
        .props = kLayoutProps, .propCount = std::size(kLayoutProps),
        .slots = kLayoutSlots, .slotCount = std::size(kLayoutSlots),
        .tokens = kLayoutTokens, .tokenCount = std::size(kLayoutTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "grid24", .group = "基础", .title = "24 栅格布局",
        .desc = "24 等分响应式栅格：GridRow 管列间距，Col 按 span 与 offset 分配比例。",
        .intro = "Col 按 span/24 权重自适应分配行宽；如需超 24 格自动换行，给 GridRow 加上 wrapItems(true)。",
        .points = "铺满规则：同行 span 之和为 24 铺满，不足右侧留白\n"
                  "等高对齐：GridRow 加 Align::Stretch 使同行等高\n"
                  "统一间距：gutter 取 space.* token，行距交外层 Column",
        .examples = kGrid24Examples, .exampleCount = std::size(kGrid24Examples),
        .props = kGrid24Props, .propCount = std::size(kGrid24Props),
        .slots = kGrid24Slots, .slotCount = std::size(kGrid24Slots),
        .tokens = kGrid24Tokens, .tokenCount = std::size(kGrid24Tokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "grid", .group = "基础", .title = "栅格轨道",
        .desc = "按轨道定义列宽（固定 DIP + 星号权重），子项满一行自动换行。",
        .intro = "先扣除固定列与间距，剩余宽度按 star 权重分摊；单元格外包一层 Column 即可自动撑满整列宽。",
        .points = "比例混排：star 与固定 DIP 轨道可自由组合\n"
                  "铺满轨道：单元格外包 Column 触发交叉轴拉伸\n"
                  "外沿留白：gap 只作用于内部行列间，外边靠 padding\n"
                  "长度一致：count 必须与 tracks 数组实际元素数一致",
        .examples = kGridExamples, .exampleCount = std::size(kGridExamples),
        .props = kGridProps, .propCount = std::size(kGridProps),
        .slots = kGridSlots, .slotCount = std::size(kGridSlots),
        .tokens = kGridTokens, .tokenCount = std::size(kGridTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "scroll", .group = "基础", .title = "滚动容器",
        .desc = "固定视口内滚动内容，偏移支持自持或受控模式。",
        .intro = "offset < 0 时容器自维护滚动；offset >= 0 进入受控模式，需在 onScroll 回调中回写状态。",
        .points = "视口约束：必须给 fixedHeight 或父约束才会触发滚动\n"
                  "主轴放开：不要对滚动内容强加 maxSize\n"
                  "受控成对：offset >= 0 必须配合 onScroll 回写\n"
                  "极细滚动条：默认 4px，悬停扩至 6px 并切换光标",
        .examples = kScrollExamples, .exampleCount = std::size(kScrollExamples),
        .props = kScrollProps, .propCount = std::size(kScrollProps),
        .events = kScrollEvents, .eventCount = std::size(kScrollEvents),
        .slots = kScrollSlots, .slotCount = std::size(kScrollSlots),
        .tokens = kScrollTokens, .tokenCount = std::size(kScrollTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "space", .group = "基础", .title = "间距",
        .desc = "纯间距容器，按 token 在子项之间插入均匀间隔。",
        .intro = "仅在子项之间插入间距且不增加外侧 padding，适合放进行内或局部工具条中组合。",
        .points = "Token 驱动：间距统一使用 space.* token\n场景分工：行内成组用 Space，网格/纵向多用 gapSize",
        .examples = kSpaceExamples, .exampleCount = std::size(kSpaceExamples),
        .props = kSpaceProps, .propCount = std::size(kSpaceProps),
        .tokens = kSpaceTokens, .tokenCount = std::size(kSpaceTokens), .status = "稳定" });

    out->push_back(DocSection{ .id = "image", .group = "基础", .title = "图片",
        .desc = "图片展示：fit 适配、懒加载、失败兜底与全窗预览查看器。",
        .intro = "图片由 ImageStore 统一解码：组合期只读帧头拿原始尺寸，绘制期按屏上尺寸降采样，位图受 32MB 字节预算约束逐帧回收；"
                 "组件只声明路径与 fit，未就绪与失败各有独立视觉。previewList 非空时点击打开全窗查看器，缩放、旋转、多图切换与拖动平移都在查看器内完成。",
        .points = "fit 取舍：缩略图用 Cover 不留白，要看全图用 Contain\n"
                  "占位与兜底：未解码画占位块，失败给 warning 图标与 errorText\n"
                  "懒加载：lazy 只在进入可视区域时解码，长列表能显著降低首帧开销\n"
                  "预览入口：previewList 非空即开查看器，无需调用方维护开合状态\n"
                  "尺寸来源：首选尺寸取原图尺寸、不依赖解码；懒加载进入视口前为 0，此时用 Modifier 给宽高",
        .examples = kImageExamples, .exampleCount = std::size(kImageExamples),
        .props = kImageProps, .propCount = std::size(kImageProps),
        .events = kImageEvents, .eventCount = std::size(kImageEvents),
        .tokens = kImageTokens, .tokenCount = std::size(kImageTokens), .status = "新增" });
}

}  // namespace showcase
