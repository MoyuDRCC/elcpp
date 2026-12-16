// WordprocessingML 多级编号解析、运行时计数器状态机与各类序号/项目符号格式化实现。
#include "docx_numbering.h"

#include "ooxml_text_util.h"
#include "utf.h"
#include "xml_cursor.h"

#include <algorithm>
#include <unordered_map>

namespace el::docx {
namespace {

constexpr int kMaxNumLinkDepth = 8;

std::wstring formatLetters(int val, bool upper) {
    if (val <= 0) return std::to_wstring(val);
    std::wstring rev;
    int n = val;
    const wchar_t base = upper ? L'A' : L'a';
    while (n > 0) {
        --n;
        rev.push_back(static_cast<wchar_t>(base + (n % 26)));
        n /= 26;
    }
    std::reverse(rev.begin(), rev.end());
    return rev;
}

// 中文计数/大写法律编号（legal=false: 一二三十百千；legal=true: 壹贰叁拾佰仟）
std::wstring formatChineseNumeral(int val, bool legal) {
    static constexpr wchar_t kNormalDigits[10] = {
        L'\u96F6', L'\u4E00', L'\u4E8C', L'\u4E09', L'\u56DB',
        L'\u4E94', L'\u516D', L'\u4E03', L'\u516B', L'\u4E5D',
    };
    static constexpr wchar_t kLegalDigits[10] = {
        L'\u96F6', L'\u58F9', L'\u8D30', L'\u53C1', L'\u8086',
        L'\u4F0D', L'\u9646', L'\u67D2', L'\u634C', L'\u7396',
    };
    const wchar_t* digits = legal ? kLegalDigits : kNormalDigits;
    const wchar_t uTen = legal ? L'\u62FE' : L'\u5341';   // 拾 / 十
    const wchar_t uHund = legal ? L'\u4F70' : L'\u767E';  // 佰 / 百
    const wchar_t uThou = legal ? L'\u4EDF' : L'\u5343';  // 仟 / 千

    if (val < 0 || val >= 10000) return std::to_wstring(val);
    if (val == 0) return std::wstring(1, digits[0]);

    const int thou = val / 1000;
    const int hund = (val / 100) % 10;
    const int tens = (val / 10) % 10;
    const int ones = val % 10;

    std::wstring out;
    bool needZero = false;
    if (thou > 0) {
        out.push_back(digits[thou]);
        out.push_back(uThou);
    }
    if (hund > 0) {
        out.push_back(digits[hund]);
        out.push_back(uHund);
    } else if (thou > 0 && (tens > 0 || ones > 0)) {
        needZero = true;
    }
    if (tens > 0) {
        if (needZero) {
            out.push_back(digits[0]);
            needZero = false;
        }
        // 普通中文 10..19 简写为“十”/“十一”，法律大写保留“壹拾”
        if (legal || !(thou == 0 && hund == 0 && tens == 1)) {
            out.push_back(digits[tens]);
        }
        out.push_back(uTen);
    } else if ((thou > 0 || hund > 0) && ones > 0) {
        needZero = true;
    }
    if (ones > 0) {
        if (needZero) out.push_back(digits[0]);
        out.push_back(digits[ones]);
    }
    return out;
}

std::wstring formatNumberByFmt(int val, std::string_view fmt) {
    if (fmt == "none") return {};
    if (fmt == "decimal" || fmt.empty()) return std::to_wstring(val);
    if (fmt == "decimalZero") {
        return (val >= 0 && val < 10) ? (L"0" + std::to_wstring(val)) : std::to_wstring(val);
    }
    if (fmt == "lowerLetter") return formatLetters(val, false);
    if (fmt == "upperLetter") return formatLetters(val, true);
    if (fmt == "lowerRoman") return ooxml::toRomanNumeral(val, false);
    if (fmt == "upperRoman") return ooxml::toRomanNumeral(val, true);
    if (fmt == "chineseCounting" || fmt == "chineseCountingThousand" ||
        fmt == "japaneseCounting" || fmt == "ideographDigital") {
        return formatChineseNumeral(val, false);
    }
    if (fmt == "chineseLegalSimplified") {
        return formatChineseNumeral(val, true);
    }
    if (fmt == "ideographTraditional") {
        static constexpr wchar_t kStems[10] = {
            L'\u7532', L'\u4E59', L'\u4E19', L'\u4E01', L'\u620A',
            L'\u5DF1', L'\u5E9A', L'\u8F9B', L'\u58EC', L'\u7678',
        };
        if (val >= 1 && val <= 10) return std::wstring(1, kStems[val - 1]);
        return std::to_wstring(val);
    }
    if (fmt == "decimalEnclosedCircle" || fmt == "decimalEnclosedCircleChinese") {
        if (val >= 1 && val <= 20) {
            return std::wstring(1, static_cast<wchar_t>(0x2460u + static_cast<uint32_t>(val - 1)));
        }
        return std::to_wstring(val);
    }
    if (fmt == "ideographEnclosedCircle") {
        if (val >= 1 && val <= 10) {
            return std::wstring(1, static_cast<wchar_t>(0x3280u + static_cast<uint32_t>(val - 1)));
        }
        return std::to_wstring(val);
    }
    return std::to_wstring(val);
}

}  // namespace

void DocxNumbering::parseLevelElement(ooxml::XmlCursor& cur,
                                      const ooxml::ThemePalette& theme,
                                      LevelDef* out) {
    out->defined = true;
    ooxml::forEachXmlChild(cur, "lvl", [&](const ooxml::XmlToken& tok, bool isEmpty) {
        if (tok.name == "start") {
            out->start = static_cast<int>(ooxml::getXmlAttrInt(tok.rawAttrs, "val", 1));
        } else if (tok.name == "numFmt") {
            out->numFmt = ooxml::getXmlAttr(tok.rawAttrs, "val");
        } else if (tok.name == "lvlText") {
            out->lvlText = el::detail::utf8ToWide(ooxml::getXmlAttr(tok.rawAttrs, "val"));
        } else if (tok.name == "lvlRestart") {
            out->lvlRestart = static_cast<int>(ooxml::getXmlAttrInt(tok.rawAttrs, "val", 0));
        } else if (tok.name == "isLgl") {
            out->isLgl = ooxml::getXmlAttrBool(tok.rawAttrs, "val", true, true);
        } else if (tok.name == "pPr" && !isEmpty) {
            ParaPropsPatch p;
            parseParaProps(cur, theme, &p);
            if (p.indentLeftDip) out->indentLeftDip = p.indentLeftDip;
            if (p.firstLineIndentDip) out->firstLineIndentDip = p.firstLineIndentDip;
            return true;
        } else if (tok.name == "rPr" && !isEmpty) {
            parseRunProps(cur, theme, &out->rPr);
            return true;
        }
        return false;
    });
}

void DocxNumbering::parse(std::string_view numberingXml,
                          const ooxml::ThemePalette& theme,
                          const DocxStyleSheet* styles) {
    abstracts_.clear();
    nums_.clear();
    if (numberingXml.empty()) return;

    std::unordered_map<std::string, int, ooxml::TransparentStringHash, ooxml::TransparentStringEq> styleLinkToAbs;
    ooxml::XmlCursor cur(numberingXml);
    ooxml::XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != ooxml::XmlEventKind::StartTag) continue;

        if (tok.name == "abstractNum") {
            const int absId = static_cast<int>(ooxml::getXmlAttrInt(tok.rawAttrs, "abstractNumId", -1));
            AbstractNum abs;
            ooxml::forEachXmlChild(cur, "abstractNum", [&](const ooxml::XmlToken& at, bool isEmpty) {
                if (at.name == "lvl" && !isEmpty) {
                    const int ilvl = static_cast<int>(ooxml::getXmlAttrInt(at.rawAttrs, "ilvl", -1));
                    if (ilvl >= 0 && ilvl < 9) {
                        parseLevelElement(cur, theme, &abs.levels[static_cast<size_t>(ilvl)]);
                        return true;
                    }
                    return false;
                }
                if (at.name == "styleLink") {
                    abs.styleLink = ooxml::getXmlAttr(at.rawAttrs, "val");
                } else if (at.name == "numStyleLink") {
                    abs.numStyleLink = ooxml::getXmlAttr(at.rawAttrs, "val");
                }
                return false;
            });
            if (absId >= 0) {
                if (!abs.styleLink.empty()) styleLinkToAbs.insert_or_assign(abs.styleLink, absId);
                abstracts_.insert_or_assign(absId, std::move(abs));
            }
        } else if (tok.name == "num") {
            const int numId = static_cast<int>(ooxml::getXmlAttrInt(tok.rawAttrs, "numId", -1));
            NumInstance inst;
            ooxml::forEachXmlChild(cur, "num", [&](const ooxml::XmlToken& nt, bool isEmpty) {
                if (nt.name == "abstractNumId") {
                    inst.abstractNumId = static_cast<int>(ooxml::getXmlAttrInt(nt.rawAttrs, "val", -1));
                } else if (nt.name == "lvlOverride" && !isEmpty) {
                    const int ilvl = static_cast<int>(ooxml::getXmlAttrInt(nt.rawAttrs, "ilvl", -1));
                    ooxml::forEachXmlChild(cur, "lvlOverride", [&](const ooxml::XmlToken& ot, bool oEmpty) {
                        if (ilvl >= 0 && ilvl < 9) {
                            auto& ov = inst.overrides[static_cast<size_t>(ilvl)];
                            if (ot.name == "startOverride") {
                                ov.startOverride = static_cast<int>(ooxml::getXmlAttrInt(ot.rawAttrs, "val", 1));
                            } else if (ot.name == "lvl" && !oEmpty) {
                                LevelDef ld;
                                parseLevelElement(cur, theme, &ld);
                                ov.lvlOverride = std::move(ld);
                                return true;
                            }
                        }
                        return false;
                    });
                    return true;
                }
                return false;
            });
            if (numId > 0 && inst.abstractNumId >= 0) {
                nums_.insert_or_assign(numId, std::move(inst));
            }
        }
    }

    // 解析 <w:numStyleLink> 重定向：优先查样式表 numbering 样式的 numId，回退匹配 abstractNum 的 styleLink
    for (auto& [absId, abs] : abstracts_) {
        if (abs.numStyleLink.empty()) continue;
        if (styles) {
            if (const auto linkedNumId = styles->findStyleNumId(abs.numStyleLink)) {
                if (const auto nit = nums_.find(*linkedNumId); nit != nums_.end() && nit->second.abstractNumId != absId) {
                    abs.linkedAbstractId = nit->second.abstractNumId;
                    continue;
                }
            }
        }
        if (const auto sit = styleLinkToAbs.find(abs.numStyleLink); sit != styleLinkToAbs.end() && sit->second != absId) {
            abs.linkedAbstractId = sit->second;
        }
    }
}

const DocxNumbering::AbstractNum* DocxNumbering::resolveAbstract(int absId) const noexcept {
    int curId = absId;
    for (int depth = 0; depth < kMaxNumLinkDepth; ++depth) {
        const auto ait = abstracts_.find(curId);
        if (ait == abstracts_.end()) return nullptr;
        if (ait->second.linkedAbstractId < 0 || ait->second.linkedAbstractId == curId) {
            return &ait->second;
        }
        curId = ait->second.linkedAbstractId;
    }
    return nullptr;
}

const DocxNumbering::LevelDef* DocxNumbering::resolveLevel(const NumInstance& inst,
                                                           const AbstractNum& abs,
                                                           int level,
                                                           int* outStart) const noexcept {
    if (level < 0 || level >= 9) return nullptr;
    const size_t idx = static_cast<size_t>(level);
    const LevelDef* def = inst.overrides[idx].lvlOverride.has_value()
                              ? &(*inst.overrides[idx].lvlOverride)
                              : (abs.levels[idx].defined ? &abs.levels[idx] : nullptr);
    if (!def) return nullptr;
    if (outStart) {
        *outStart = inst.overrides[idx].startOverride.value_or(def->start);
    }
    return def;
}

bool DocxNumbering::nextMarker(int numId, int ilvl, NumberingMarker* out) {
    if (!out || numId <= 0) return false;
    *out = {};
    const auto nit = nums_.find(numId);
    if (nit == nums_.end()) return false;
    NumInstance& inst = nit->second;
    const AbstractNum* absPtr = resolveAbstract(inst.abstractNumId);
    if (!absPtr) return false;
    const AbstractNum& abs = *absPtr;

    const int level = std::clamp<int>(ilvl, 0, 8);
    int curStart = 1;
    const LevelDef* curDef = resolveLevel(inst, abs, level, &curStart);
    if (!curDef) return false;

    // 跳级时补齐未初始化的上级计数器，避免 %1.%2 出现 0
    for (int k = 0; k < level; ++k) {
        const size_t ku = static_cast<size_t>(k);
        if (!inst.initialized[ku]) {
            int s = 1;
            resolveLevel(inst, abs, k, &s);
            inst.counters[ku] = s;
            inst.initialized[ku] = true;
        }
    }

    const size_t lu = static_cast<size_t>(level);
    if (!inst.initialized[lu]) {
        inst.counters[lu] = curStart;
        inst.initialized[lu] = true;
    } else {
        ++inst.counters[lu];
    }

    // 高级别递增时按各下级 <w:lvlRestart> 规则重置计数器（0=永不重置，k=当 1-based 上级 <= k 时重置）
    for (int k = level + 1; k < 9; ++k) {
        const LevelDef* kDef = resolveLevel(inst, abs, k, nullptr);
        bool shouldRestart = true;
        if (kDef && kDef->lvlRestart.has_value()) {
            const int restartLv = *kDef->lvlRestart;
            shouldRestart = (restartLv > 0) && ((level + 1) <= restartLv);
        }
        if (shouldRestart) {
            const size_t ku = static_cast<size_t>(k);
            inst.initialized[ku] = false;
            inst.counters[ku] = 0;
        }
    }

    out->runPatch = curDef->rPr;
    out->indentLeftDip = curDef->indentLeftDip;
    out->firstLineIndentDip = curDef->firstLineIndentDip;

    if (curDef->numFmt == "none") return true;

    if (curDef->numFmt == "bullet") {
        out->text = curDef->lvlText.empty() ? std::wstring(L"\u2022") : curDef->lvlText;
        std::wstring fam = out->runPatch.family.value_or(L"");
        const bool hadFam = out->runPatch.family.has_value();
        ooxml::normalizeOfficeBulletChar(&out->text, &fam);
        if (hadFam && fam.empty()) out->runPatch.family.reset();
        return true;
    }

    // 按 lvlText 占位符 %1..%9 合成最终编号文本（<w:isLgl/> 强制上级占位符采用阿拉伯数字）
    std::wstring result;
    const std::wstring& tpl = curDef->lvlText;
    for (size_t i = 0; i < tpl.size(); ++i) {
        if (tpl[i] == L'%' && i + 1u < tpl.size() && tpl[i + 1u] >= L'1' && tpl[i + 1u] <= L'9') {
            const int refLv = static_cast<int>(tpl[i + 1u] - L'1');
            int refStart = 1;
            const LevelDef* refDef = resolveLevel(inst, abs, refLv, &refStart);
            const size_t rlu = static_cast<size_t>(refLv);
            const int refVal = inst.initialized[rlu] ? inst.counters[rlu] : refStart;
            std::string_view fmt = refDef ? std::string_view(refDef->numFmt) : std::string_view("decimal");
            if (curDef->isLgl && refLv < level && fmt != "none" && fmt != "bullet") {
                fmt = "decimal";
            }
            result.append(formatNumberByFmt(refVal, fmt));
            ++i;
        } else {
            result.push_back(tpl[i]);
        }
    }
    if (result.empty()) {
        result = formatNumberByFmt(inst.counters[lu], curDef->numFmt);
    }
    out->text = std::move(result);
    return true;
}

}  // namespace el::docx
