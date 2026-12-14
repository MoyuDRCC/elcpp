// Mermaid 预处理：YAML frontmatter、%%{init}%%、%% 注释剥离、图类型识别与颜色/实体解析。
#include "mermaid_ir.h"

#include <algorithm>
#include <cctype>
#include <cwctype>

namespace el::mermaid::detail {

std::wstring trimWs(std::wstring_view s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == L' ' || s[b] == L'\t' || s[b] == L'\r' || s[b] == L'\n')) ++b;
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t' || s[e - 1] == L'\r' || s[e - 1] == L'\n')) --e;
    return std::wstring(s.substr(b, e - b));
}

std::wstring toLowerAscii(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        out.push_back((c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c);
    }
    return out;
}

bool startsWithNoCase(std::wstring_view s, std::wstring_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        wchar_t a = s[i];
        wchar_t b = prefix[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b - L'A' + L'a');
        if (a != b) return false;
    }
    return true;
}

std::wstring decodeHtmlEntities(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    const size_t n = s.size();
    for (size_t i = 0; i < n; ++i) {
        if (s[i] == L'&') {
            auto match = [&](std::wstring_view ent, wchar_t rep) -> bool {
                if (i + ent.size() <= n && s.substr(i, ent.size()) == ent) {
                    out.push_back(rep);
                    i += ent.size() - 1;
                    return true;
                }
                return false;
            };
            if (match(L"&lt;", L'<') || match(L"&gt;", L'>') || match(L"&amp;", L'&') ||
                match(L"&quot;", L'"') || match(L"&apos;", L'\'') || match(L"&nbsp;", L' ')) {
                continue;
            }
            if (i + 3 < n && s[i + 1] == L'#') {
                size_t semi = s.find(L';', i + 2);
                if (semi != std::wstring_view::npos && semi - i <= 8) {
                    unsigned int code = 0;
                    bool ok = true;
                    size_t p = i + 2;
                    int base = 10;
                    if (p < semi && (s[p] == L'x' || s[p] == L'X')) {
                        base = 16;
                        ++p;
                    }
                    if (p == semi) ok = false;
                    for (; p < semi && ok; ++p) {
                        wchar_t c = s[p];
                        if (c >= L'0' && c <= L'9') code = code * base + static_cast<unsigned>(c - L'0');
                        else if (base == 16 && c >= L'a' && c <= L'f') code = code * 16 + static_cast<unsigned>(c - L'a' + 10);
                        else if (base == 16 && c >= L'A' && c <= L'F') code = code * 16 + static_cast<unsigned>(c - L'A' + 10);
                        else ok = false;
                    }
                    if (ok && code > 0 && code < 0x10000u) {
                        out.push_back(static_cast<wchar_t>(code));
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

static int hexVal(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

bool parseCssColor(std::wstring_view text, Color* out) {
    if (!out) return false;
    std::wstring s = toLowerAscii(trimWs(text));
    if (s.empty() || s == L"none" || s == L"transparent") {
        *out = Color(0u);
        return s == L"transparent" || s == L"none";
    }
    if (s[0] == L'#') {
        if (s.size() == 4) {
            int r = hexVal(s[1]), g = hexVal(s[2]), b = hexVal(s[3]);
            if (r < 0 || g < 0 || b < 0) return false;
            *out = Color::rgb((static_cast<uint32_t>(r * 17) << 16) |
                              (static_cast<uint32_t>(g * 17) << 8) |
                              static_cast<uint32_t>(b * 17));
            return true;
        }
        if (s.size() == 7 || s.size() == 9) {
            uint32_t v = 0;
            for (size_t i = 1; i < 7; ++i) {
                int d = hexVal(s[i]);
                if (d < 0) return false;
                v = (v << 4) | static_cast<uint32_t>(d);
            }
            uint32_t a = 255;
            if (s.size() == 9) {
                int a1 = hexVal(s[7]), a2 = hexVal(s[8]);
                if (a1 < 0 || a2 < 0) return false;
                a = static_cast<uint32_t>((a1 << 4) | a2);
            }
            *out = Color::argbV(a, v);
            return true;
        }
        return false;
    }
    if (s.rfind(L"rgb(", 0) == 0 || s.rfind(L"rgba(", 0) == 0) {
        const size_t open = s.find(L'(');
        const size_t close = s.rfind(L')');
        if (open == std::wstring::npos || close == std::wstring::npos || close <= open) return false;
        double nums[4] = { 0, 0, 0, 1.0 };
        int count = 0;
        size_t p = open + 1;
        while (p < close && count < 4) {
            while (p < close && (s[p] == L' ' || s[p] == L',')) ++p;
            size_t st = p;
            while (p < close && s[p] != L',' && s[p] != L' ') ++p;
            if (p > st) {
                try {
                    nums[count++] = std::stod(s.substr(st, p - st));
                } catch (...) {
                    return false;
                }
            }
        }
        if (count < 3) return false;
        const uint32_t r = static_cast<uint32_t>(std::clamp(nums[0], 0.0, 255.0));
        const uint32_t g = static_cast<uint32_t>(std::clamp(nums[1], 0.0, 255.0));
        const uint32_t b = static_cast<uint32_t>(std::clamp(nums[2], 0.0, 255.0));
        const uint32_t a = count >= 4
            ? static_cast<uint32_t>(std::clamp(nums[3], 0.0, 1.0) * 255.0 + 0.5)
            : 255u;
        *out = Color::argbV(a, (r << 16) | (g << 8) | b);
        return true;
    }

    static const std::pair<const wchar_t*, uint32_t> kNamed[] = {
        { L"white", 0xFFFFFF }, { L"black", 0x000000 }, { L"red", 0xEF4444 },
        { L"green", 0x22C55E }, { L"blue", 0x3B82F6 }, { L"yellow", 0xEAB308 },
        { L"orange", 0xF97316 }, { L"purple", 0xA855F7 }, { L"pink", 0xEC4899 },
        { L"cyan", 0x06B6D4 }, { L"teal", 0x14B8A6 }, { L"indigo", 0x6366F1 },
        { L"gray", 0x6B7280 }, { L"grey", 0x6B7280 }, { L"lightgray", 0xD1D5DB },
        { L"lightblue", 0xBFDBFE }, { L"lightgreen", 0xBBF7D0 }, { L"gold", 0xF59E0B },
        { L"navy", 0x1E3A8A }, { L"maroon", 0x991B1B }, { L"olive", 0x84CC16 },
        { L"silver", 0xCBD5E1 }, { L"violet", 0x8B5CF6 }, { L"coral", 0xFB7185 },
    };
    for (const auto& kv : kNamed) {
        if (s == kv.first) {
            *out = Color::rgb(kv.second);
            return true;
        }
    }
    return false;
}

static bool matchKeyword(std::wstring_view trimmed, std::wstring_view kw) {
    if (!startsWithNoCase(trimmed, kw)) return false;
    if (trimmed.size() == kw.size()) return true;
    wchar_t next = trimmed[kw.size()];
    return next == L' ' || next == L'\t' || next == L';' || next == L':' || next == L'\r' || next == L'\n';
}

static DiagramType detectDiagramType(std::wstring_view firstLine, std::wstring* outKeyword) {
    std::wstring t = trimWs(firstLine);
    if (outKeyword) {
        size_t sp = t.find_first_of(L" \t;:");
        *outKeyword = (sp == std::wstring::npos) ? t : t.substr(0, sp);
    }
    if (matchKeyword(t, L"flowchart") || matchKeyword(t, L"flowchart-v2") ||
        matchKeyword(t, L"flowchart-elk") || matchKeyword(t, L"graph")) {
        return DiagramType::Flowchart;
    }
    if (matchKeyword(t, L"sequenceDiagram")) return DiagramType::Sequence;
    if (matchKeyword(t, L"stateDiagram-v2") || matchKeyword(t, L"stateDiagram")) return DiagramType::State;
    if (matchKeyword(t, L"classDiagram-v2") || matchKeyword(t, L"classDiagram")) return DiagramType::Class;
    if (matchKeyword(t, L"erDiagram")) return DiagramType::Er;
    if (matchKeyword(t, L"gantt")) return DiagramType::Gantt;
    if (matchKeyword(t, L"pie")) return DiagramType::Pie;
    if (matchKeyword(t, L"xychart-beta") || matchKeyword(t, L"xychart")) return DiagramType::XYChart;
    if (matchKeyword(t, L"radar-beta") || matchKeyword(t, L"radar")) return DiagramType::Radar;
    if (matchKeyword(t, L"sankey-beta") || matchKeyword(t, L"sankey")) return DiagramType::Sankey;
    if (matchKeyword(t, L"treemap-beta") || matchKeyword(t, L"treemap")) return DiagramType::Treemap;
    if (matchKeyword(t, L"mindmap")) return DiagramType::Mindmap;
    return DiagramType::Unknown;
}

PreprocessedCode preprocessMermaid(std::wstring_view raw) {
    PreprocessedCode res;
    std::vector<std::wstring> rawLines;
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t nl = raw.find(L'\n', pos);
        std::wstring line = (nl == std::wstring_view::npos)
            ? std::wstring(raw.substr(pos))
            : std::wstring(raw.substr(pos, nl - pos));
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        rawLines.push_back(std::move(line));
        if (nl == std::wstring_view::npos) break;
        pos = nl + 1;
    }

    size_t idx = 0;
    while (idx < rawLines.size() && trimWs(rawLines[idx]).empty()) ++idx;

    // 1. 解析 YAML frontmatter (--- ... ---)
    if (idx < rawLines.size() && trimWs(rawLines[idx]) == L"---") {
        size_t endIdx = idx + 1;
        while (endIdx < rawLines.size() && trimWs(rawLines[endIdx]) != L"---") ++endIdx;
        if (endIdx < rawLines.size()) {
            for (size_t k = idx + 1; k < endIdx; ++k) {
                std::wstring t = trimWs(rawLines[k]);
                if (startsWithNoCase(t, L"title:")) {
                    std::wstring val = trimWs(t.substr(6));
                    if (val.size() >= 2 && ((val.front() == L'"' && val.back() == L'"') ||
                                            (val.front() == L'\'' && val.back() == L'\''))) {
                        val = val.substr(1, val.size() - 2);
                    }
                    res.title = std::move(val);
                }
            }
            idx = endIdx + 1;
        }
    }

    // 2. 剥离 %%{init:...}%% 指令与 %% 行注释，同时保留精确的 1-based 原行号映射
    bool inDirective = false;
    bool foundFirst = false;
    for (size_t i = idx; i < rawLines.size(); ++i) {
        const std::wstring& line = rawLines[i];
        std::wstring t = trimWs(line);
        if (inDirective) {
            if (t.find(L"}%%") != std::wstring::npos) inDirective = false;
            continue;
        }
        if (t.rfind(L"%%{", 0) == 0) {
            if (t.find(L"}%%") == std::wstring::npos) inDirective = true;
            continue;
        }
        if (t.rfind(L"%%", 0) == 0) {
            continue;
        }

        // 去掉行尾非引号内的 %% 注释
        std::wstring kept = line;
        bool inQuote = false;
        for (size_t c = 0; c + 1 < kept.size(); ++c) {
            if (kept[c] == L'"') inQuote = !inQuote;
            if (!inQuote && kept[c] == L'%' && kept[c + 1] == L'%') {
                kept.resize(c);
                break;
            }
        }

        if (!foundFirst) {
            std::wstring kt = trimWs(kept);
            if (kt.empty()) continue;
            res.type = detectDiagramType(kt, &res.detectedKeyword);
            foundFirst = true;
        }

        if (!res.cleaned.empty()) res.cleaned.push_back(L'\n');
        res.cleaned += kept;
        res.lineMap.push_back(static_cast<int>(i + 1));
    }

    return res;
}

}  // namespace el::mermaid::detail
