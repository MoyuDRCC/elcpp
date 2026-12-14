// 双色面性图标（16×16 网格）几何描述与动效求值器。
// 几何由离线脚本 tools/icons/import_duotone.py 生成为静态表，运行时零堆分配。
#pragma once

#include "el/base.h"
#include "el/gfx/path.h"

#include <cstddef>
#include <cstdint>

namespace el::detail {

struct DuotoneCmd {
    Path::Kind kind;
    Point pts[3];
};

struct DuotoneCut {
    uint32_t cmdOffset;
    uint16_t cmdCount;
    float strokeWidth;  // > 0 表示描边挖空，== 0 表示填充挖空
};

struct DuotoneLayer {
    uint32_t cmdOffset;
    uint16_t cmdCount;
    uint32_t clipOffset;
    uint16_t clipCount;     // 0 表示无 clip
    uint16_t cutOffset;
    uint16_t cutCount;      // 0 表示无 cut
    float strokeWidth;      // > 0 表示描边层，== 0 表示填充层
    float gap;              // > 0 表示向下方非同 part 层切除宽 gap 的隔离缝
    uint8_t tone;           // 0 = 主色 (a)，1 = 辅色 (b)
    uint8_t partId;         // 同 partId 的层互不切除 gap
    bool motionOnly;        // true 表示 c* / a* 仅动效期间参与的层
    int8_t layerTag;        // 静态/动效匹配标识（对应 JSON 中的 n：0..5 或编码后的 c0/a0）
};

struct DuotoneTrack {
    static constexpr uint8_t kMaxKeys = 7;
    float values[kMaxKeys];
    uint8_t count;          // 0 表示未设置该属性
};

enum DuotoneMoveFlag : uint16_t {
    kMoveHasRestA = 1u << 0,
    kMoveHasRestW = 1u << 1,
    kMoveHasRestY = 1u << 2,
};

struct DuotoneMove {
    int16_t targetLayer;    // -1 表示 "all"，否则为 layers[] 中的下标
    float ox;
    float oy;
    uint16_t flags;
    float restA;
    float restW;
    float restY;
    DuotoneTrack x;
    DuotoneTrack y;
    DuotoneTrack r;
    DuotoneTrack s;
    DuotoneTrack sx;
    DuotoneTrack sy;
    DuotoneTrack a;
    DuotoneTrack w;
};

struct DuotoneIconDef {
    const wchar_t* name;
    float scale;            // 1.0f 或 square keyline 的 13.f/12.f（以 (8,8) 为中心）
    uint16_t layerOffset;
    uint16_t layerCount;
    uint16_t moveOffset;
    uint16_t moveCount;
    uint16_t durationMs;
    uint8_t category;       // 0..7 分类索引
};

struct DuotonePose {
    Mat3x2 transform{};
    float opacity = 1.f;
    float strokeProgress = 1.f;
    bool hasStrokeProgress = false;
};

// 全局静态存储表（由 duotone_icons_data.cpp 定义）
extern const DuotoneCmd kDuotoneCmds[];
extern const DuotoneCut kDuotoneCuts[];
extern const DuotoneLayer kDuotoneLayers[];
extern const DuotoneMove kDuotoneMoves[];
extern const DuotoneIconDef kDuotoneIcons[];
extern const std::size_t kDuotoneIconCount;

// 按名字二分查找（数据表按 name 字典序排序）；未注册返回 nullptr
const DuotoneIconDef* lookupDuotoneIcon(const wchar_t* name);
std::size_t duotoneIconCount();
const DuotoneIconDef* duotoneIconAt(std::size_t index);

// 构造某条指令片段的 el::Path
void appendDuotoneCmds(Path& out, uint32_t offset, uint16_t count);

// 按双色面性规则推导默认辅色（主色以 40% 叠加到背景色；浅色模式默认白底）
Color deriveDuotoneSecondary(Color primary, Color backdrop = Color::rgb(0xFFFFFF), float alpha = 0.4f);

// 计算动效进度 t ∈ [0, 1] 下指定目标层（targetLayer = -1 为 all，或 0..layerCount-1）的姿态
// returning = true 时使用单调缓出直接退回静止态，避免过冲与多段关键帧倒放抖动
DuotonePose evalDuotonePose(const DuotoneIconDef& icon, int16_t targetLayer, float progress,
                            bool returning = false);

}  // namespace el::detail
