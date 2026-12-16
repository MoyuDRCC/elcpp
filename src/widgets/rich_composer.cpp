// RichComposer 统一富输入组合框实现：圆角容器聚焦反馈、拖入文件接收与 Mention + 胶囊无缝融合。
#include "el/widgets/rich_composer.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <memory>

namespace el::ui {
namespace {

struct ComposerFrameVisual : VisualBase {
    bool focused = false;
    bool disabled = false;
    float radius = 12.f;
};

void drawComposerFrame(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const ComposerFrameVisual*>(vp);
    const Rect r = v.bounds;
    const Color bg = v.disabled ? Tok::color(Tk::kColorBgHover) : Tok::color(Tk::kColorBgCard);
    const Color border =
        v.focused ? Tok::color(Tk::kColorPrimary)
                  : ((v.state & kHover) ? Tok::color(Tk::kColorBorderFocus) : Tok::color(Tk::kColorBorderBase));
    c.drawShadow(r, v.radius, 8.f, 0.f, 2.f, Color(0x14000000u), bg.a() == 255);
    c.fillRoundRect(r, v.radius, bg);
    const float bw = v.focused ? Tok::number(Tk::kInputBorderWidthFocus) : Tok::number(Tk::kInputBorderWidth);
    c.strokeRoundRect(r, v.radius, border, bw);
}

}  // namespace

void RichComposer(const RichComposerProps& props, Modifier m) {
    auto focusedState = UseState<bool>(false);
    const bool isFocused = focusedState.get();

    auto vis = std::make_shared<ComposerFrameVisual>();
    vis->focused = isFocused;
    vis->disabled = props.disabled;
    vis->radius = std::max(10.f, Tok::number(Tk::kRadiusLg));

    EmitSpec frameSpec;
    frameSpec.kind = ComponentKind::RichComposer;
    frameSpec.interactionPaint = InteractionPaintPolicy::InstantOnly;
    frameSpec.layout = LayoutKind::Column;
    frameSpec.visual = vis;
    frameSpec.draw = drawComposerFrame;
    frameSpec.onEvent = [onDrop = props.onDropFiles](Event& e) -> bool {
        if (e.type == EventType::DropFiles && onDrop && e.files && e.fileCount > 0) {
            std::vector<std::wstring> list;
            list.reserve(static_cast<size_t>(e.fileCount));
            for (int i = 0; i < e.fileCount; ++i) {
                if (e.files[i]) list.emplace_back(e.files[i]);
            }
            if (!list.empty()) onDrop(list);
            e.stop();
            return true;
        }
        return false;
    };

    Modifier frameMod = std::move(m);
    if (!(frameMod.set & kModPadding)) frameMod.padding(Edges{ 12.f, 10.f, 12.f, 10.f });
    if (!(frameMod.set & kModGap)) frameMod.gapSize(8.f);

    Emit(frameSpec, std::move(frameMod), [&] {
        if (props.header) {
            props.header();
        }
        if (props.attachments) {
            props.attachments();
        }

        MentionProps mp;
        mp.value = props.value;
        mp.placeholder = props.placeholder;
        mp.disabled = props.disabled;
        mp.readonly = props.readonly;
        mp.multiline = true;
        mp.minLines = props.minLines;
        mp.maxLines = props.maxLines;
        mp.maxLength = props.maxLength;
        mp.prefixes = props.prefixes;
        mp.whole = props.wholeChipDelete;
        mp.loading = props.loadingSuggestions;
        mp.suggestions = props.suggestions;
        mp.onSearch = props.onSearch;
        mp.onSelectWithPrefix = props.onSelectSuggestion;
        mp.onChange = props.onChange;
        mp.anchorAtCaret = true;
        mp.placement = Placement::AboveStart;
        mp.borderless = true;
        mp.transparent = true;
        mp.focusRing = false;
        mp.autoFocus = props.autoFocus;
        mp.autosize = true;
        mp.undoLimit = props.undoLimit;
        mp.chipPrefixes = props.chipPrefixes;
        mp.chips = props.chips;
        mp.onChipRemove = props.onChipRemove;
        mp.onChipClick = props.onChipClick;
        mp.onPasteImage = props.onPasteImage;
        mp.onPasteFiles = props.onPasteFiles;
        mp.onDropFiles = props.onDropFiles;
        mp.onKeyDown = [submitMode = props.submitMode, onSend = props.onSend, userKey = props.onKeyDown](Event& e) -> bool {
            if (userKey && userKey(e)) return true;
            if (e.type == EventType::KeyDown && e.vk == Key::kEnter) {
                const bool fireSend = (submitMode == ComposerSubmitMode::EnterToSend)
                                          ? (!e.shift && !e.ctrl && !e.alt)
                                          : (e.ctrl && !e.shift && !e.alt);
                if (fireSend && onSend) {
                    onSend();
                    e.stop();
                    return true;
                }
            }
            return false;
        };

        // 借用焦点变化同步外框聚焦光晕
        EmitSpec focusWatcher;
        focusWatcher.layout = LayoutKind::Column;
        focusWatcher.onEvent = [focusedState](Event& e) -> bool {
            if (e.type == EventType::FocusIn) focusedState.set(true);
            else if (e.type == EventType::FocusOut) focusedState.set(false);
            return false;
        };
        Emit(focusWatcher, Modifier{}, [&] { Mention(mp, Modifier{}); });

        if (props.footerLeft || props.footerRight) {
            Row(Mod().alignItems(Align::Center).gapSize(8.f), [&] {
                if (props.footerLeft) {
                    Row(Mod().gapSize(6.f).alignItems(Align::Center).growWeight(1.f), props.footerLeft);
                } else {
                    Box(Mod().growWeight(1.f));
                }
                if (props.footerRight) {
                    Row(Mod().gapSize(6.f).alignItems(Align::Center), props.footerRight);
                }
            });
        }
    });
}

}  // namespace el::ui
