// demo 通用原语：文本助手与 1px 极细分隔线（去卡片化骨架的地基）。
#pragma once

#include "el/ui.h"

#include <string>

namespace demo {

using namespace el;
using namespace el::ui;

// ---------------- 文本 ----------------

std::wstring widen(const char* text);        // UTF-8 → 宽字符（源码块与节标题用）
std::wstring trimCode(const char* text);     // 去掉源码首尾空行，便于整块复制
bool containsIgnoreCase(const std::wstring& hay, const std::wstring& needle);

// 字号 token + 字重 → 字体；行高交给字体自身，避免小字号在大行高里下坠
FontSpec makeFont(TokenId sizeTok, int weight = 400, float lineH = 0.f);
FontSpec makeMono(float size = 12.f, float lineH = 0.f);

// 单行（默认）或多行样式的文本；maxLines == 1 时自动省略
void StyledText(std::wstring_view text, FontSpec font, TokenId color, Modifier m = {},
                Align align = Align::Start, int maxLines = 1);

// ---------------- 分隔线 ----------------

void HairlineH(TokenId color = Tk::kColorBorderLight);                    // 撑满可用宽的 1px 横线
void HairlineV(TokenId color = Tk::kColorBorderLight, float height = -1.f);  // 1px 竖线，height > 0 时定高

}  // namespace demo
