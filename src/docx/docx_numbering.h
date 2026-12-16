// WordprocessingML (word/numbering.xml) 多级编号定义解析与运行时计数器状态机。
#pragma once

#include "docx_styles.h"
#include "drawing_theme.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace el::docx {

struct NumberingMarker {
    std::wstring text;
    RunPropsPatch runPatch;
    std::optional<float> indentLeftDip;
    std::optional<float> firstLineIndentDip;
};

class DocxNumbering {
public:
    void parse(std::string_view numberingXml,
               const ooxml::ThemePalette& theme,
               const DocxStyleSheet* styles = nullptr);

    // 按 numId / ilvl 推进计数器并生成最终 listMarker 与缩进；未找到有效定义返回 false
    bool nextMarker(int numId, int ilvl, NumberingMarker* out);

private:
    struct LevelDef {
        bool defined = false;
        int start = 1;
        std::optional<int> lvlRestart;  // 未声明表示按任意上级重置；0=永不重置；k(>=1)=上级 1-based<=k 时重置
        bool isLgl = false;             // 法律编号：强制所引用的上级编号按阿拉伯数字显示
        std::string numFmt;
        std::wstring lvlText;
        std::optional<float> indentLeftDip;
        std::optional<float> firstLineIndentDip;
        RunPropsPatch rPr;
    };

    struct AbstractNum {
        std::array<LevelDef, 9> levels;
        std::string styleLink;
        std::string numStyleLink;
        int linkedAbstractId = -1;      // 解析 numStyleLink 后的目标 abstractNumId
    };

    struct LevelOverride {
        std::optional<int> startOverride;
        std::optional<LevelDef> lvlOverride;
    };

    struct NumInstance {
        int abstractNumId = -1;
        std::array<LevelOverride, 9> overrides;
        std::array<int, 9> counters{};
        std::array<bool, 9> initialized{};
    };

    static void parseLevelElement(ooxml::XmlCursor& cur,
                                  const ooxml::ThemePalette& theme,
                                  LevelDef* out);

    const AbstractNum* resolveAbstract(int absId) const noexcept;
    const LevelDef* resolveLevel(const NumInstance& inst,
                                 const AbstractNum& abs,
                                 int level,
                                 int* outStart) const noexcept;

    std::unordered_map<int, AbstractNum> abstracts_;
    std::unordered_map<int, NumInstance> nums_;
};

}  // namespace el::docx
