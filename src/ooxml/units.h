// OOXML 常用长度与角度单位换算（EMU / Twip / Half-Point / 100th-Point / 60000th-Degree -> DIP / pt / deg）。
#pragma once

#include <cstdint>

namespace el::ooxml {

// 1 inch = 914400 EMU = 96 DIP -> 1 DIP = 9525 EMU
inline constexpr float emuToDip(int64_t emu) noexcept {
    return static_cast<float>(static_cast<double>(emu) / 9525.0);
}

// 1 inch = 1440 twips = 96 DIP -> 1 twip = 96/1440 DIP
inline constexpr float twipToDip(int64_t twip) noexcept {
    return static_cast<float>(static_cast<double>(twip) * (96.0 / 1440.0));
}

// 1 pt = 96/72 DIP
inline constexpr float ptToDip(float pt) noexcept {
    return pt * (96.f / 72.f);
}

// Word 字号单位 half-point (w:sz val="24" => 12pt)
inline constexpr float halfPtToPt(int halfPt) noexcept {
    return static_cast<float>(halfPt) * 0.5f;
}

// DrawingML 字号单位 1/100 pt (a:rPr sz="1800" => 18pt)
inline constexpr float hundredthPtToPt(int val) noexcept {
    return static_cast<float>(val) * 0.01f;
}

// DrawingML 角度单位 1/60000 度（顺时针）
inline constexpr float angle60kToDeg(int64_t val) noexcept {
    return static_cast<float>(static_cast<double>(val) / 60000.0);
}

// DrawingML 1/100000 百分比（如 50000 => 0.5）
inline constexpr float pct100kToRatio(int64_t val) noexcept {
    return static_cast<float>(static_cast<double>(val) / 100000.0);
}

}  // namespace el::ooxml
